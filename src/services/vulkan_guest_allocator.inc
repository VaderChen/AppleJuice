/* ICD 持有的是宿主物件，可能包含原生指標。客體配置器決定額度、對齊、
   成敗與生命週期，驅動私有的位元組由同大小、同對齊的宿主區塊保存。 */
struct GuestVulkanAllocator {
    using Storage=std::unique_ptr<void,decltype(&std::free)>;
    struct Block {Storage storage;std::size_t size;std::uint64_t guest;};
    VulkanState& owner;
    std::array<std::uint64_t,6> fields;
    VkAllocationCallbacks native;
    std::unordered_map<void*,Block> blocks;

    GuestVulkanAllocator(VulkanState& vulkan,const std::array<std::uint64_t,6>& guest)
        :owner(vulkan),fields(guest),native{this,allocate,reallocate,release,
          guest[4]?internal_allocate:nullptr,guest[5]?internal_free:nullptr} {}

    VulkanCall* call()const {
        auto* current=VulkanCall::allocator_call();
        return current && &current->vulkan()==&owner?current:nullptr;
    }
    void* resize(void* original,std::size_t size,std::size_t alignment,VkSystemAllocationScope scope,bool reallocating) {
        auto* current=call();
        if(!current || (current->small() && (size>UINT32_MAX || alignment>UINT32_MAX)))return nullptr;
        const auto old=blocks.find(original);
        if(original && old==blocks.end())return nullptr;
        const auto guest_old=original?old->second.guest:0;
        const auto old_size=original?old->second.size:0;
        if(reallocating && size==0){
            (void)current->allocator_callback(fields[2],{fields[0],guest_old,0,alignment,static_cast<unsigned>(scope)});
            blocks.erase(original);
            return nullptr;
        }
        if(!alignment || (alignment&(alignment-1)))return nullptr;
        void* backing{};
        if(posix_memalign(&backing,std::max(alignment,sizeof(void*)),std::max<std::size_t>(size,1)))return nullptr;
        // 在呼叫客體 realloc 前保留簿記空間，以便失敗時仍保有原區塊。
        blocks.emplace(backing,Block{Storage(backing,std::free),size,0});
        const auto result=reallocating?
            current->allocator_callback(fields[2],{fields[0],guest_old,size,alignment,static_cast<unsigned>(scope)}):
            current->allocator_callback(fields[1],{fields[0],size,alignment,static_cast<unsigned>(scope)});
        const auto guest=current->small()?static_cast<std::uint32_t>(result):result;
        if(!guest){blocks.erase(backing);return nullptr;}
        blocks.at(backing).guest=guest;
        if(original){
            std::memcpy(backing,original,std::min(old_size,size));
            blocks.erase(original);
        }
        return backing;
    }
    static VKAPI_ATTR void* VKAPI_CALL allocate(void* p,std::size_t size,std::size_t alignment,VkSystemAllocationScope scope) noexcept {
        try{return static_cast<GuestVulkanAllocator*>(p)->resize(nullptr,size,alignment,scope,false);}
        catch(const std::bad_alloc&){return nullptr;}
    }
    static VKAPI_ATTR void* VKAPI_CALL reallocate(void* p,void* original,std::size_t size,std::size_t alignment,VkSystemAllocationScope scope) noexcept {
        try{return static_cast<GuestVulkanAllocator*>(p)->resize(original,size,alignment,scope,true);}
        catch(const std::bad_alloc&){return nullptr;}
    }
    static VKAPI_ATTR void VKAPI_CALL release(void* p,void* pointer) noexcept {
        auto& self=*static_cast<GuestVulkanAllocator*>(p);
        const auto found=self.blocks.find(pointer);
        if(pointer && found==self.blocks.end())return;
        if(auto* current=self.call())
            (void)current->allocator_callback(self.fields[3],{self.fields[0],pointer?found->second.guest:0});
        self.blocks.erase(pointer);
    }
    void notify(unsigned slot,std::size_t size,VkInternalAllocationType type,VkSystemAllocationScope scope) noexcept {
        if(auto* current=call())
            (void)current->allocator_callback(fields[slot],{fields[0],size,static_cast<unsigned>(type),static_cast<unsigned>(scope)});
    }
    static VKAPI_ATTR void VKAPI_CALL internal_allocate(void* p,std::size_t size,VkInternalAllocationType type,VkSystemAllocationScope scope) noexcept {
        static_cast<GuestVulkanAllocator*>(p)->notify(4,size,type,scope);
    }
    static VKAPI_ATTR void VKAPI_CALL internal_free(void* p,std::size_t size,VkInternalAllocationType type,VkSystemAllocationScope scope) noexcept {
        static_cast<GuestVulkanAllocator*>(p)->notify(5,size,type,scope);
    }
};

VulkanState::Allocator VulkanCall::allocation_callbacks(unsigned index){
    const auto at=arg(index);
    if(!at)return {};
    const unsigned width=small_?4:8;
    std::array<std::uint64_t,6> fields{};
    const std::uint8_t bits=small_?32:64;
    for(unsigned i=0;i<fields.size();++i)fields[i]=memory_.load(GuestAddress{at+i*width},bits);
    if(!fields[1] || !fields[2] || !fields[3] || bool(fields[4])!=bool(fields[5]))return {};
    enable_allocator_callbacks();
    for(const auto& owner:vulkan_.allocators)if(owner->fields==fields)return owner;
    auto owner=std::make_shared<GuestVulkanAllocator>(vulkan_,fields);
    vulkan_.allocators.push_back(owner);
    return owner;
}
const VkAllocationCallbacks* native_allocator(const VulkanState::Allocator& holder){
    return holder?&holder->native:nullptr;
}
VulkanCall::~VulkanCall(){
    if(!allocator_callbacks_)return;
    current_allocator_call_=previous_allocator_call_;
    std::erase_if(vulkan_.allocators,[](const auto& item){return item.use_count()==1 && item->blocks.empty();});
}
