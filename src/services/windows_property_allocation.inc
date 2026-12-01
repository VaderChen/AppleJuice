// 單獨轉換沒有 IPropertyStorage 擁有結果。先記錄配置來源，失敗時依相同 ABI 逆序回收。
enum class WireOwner { Raw, Bstr, Array };
struct WireAllocation { WireOwner owner; std::uint64_t pointer; };
std::vector<WireAllocation> wire_allocations;
unsigned array_depth=0;
const bool standalone=name=="StgDeserializePropVariant" || name=="StgConvertPropertyToVariant";
const auto allocator=name=="StgConvertPropertyToVariant"?arg(3):0;
const auto allocator_call=[&](unsigned slot,std::uint64_t value){
    GuestCallback cb{storage::method(m,allocator,slot),{allocator,value}};
    cb.x86_register_arguments=x86_?1:0;
    return service_callback::call_native(std::move(cb));
};
const auto prepare_wire=[&]{
    if(standalone && !array_depth && wire_allocations.size()==wire_allocations.capacity())
        wire_allocations.reserve(std::max<size_t>(8,2*wire_allocations.size()));
};
const auto remember_wire=[&](WireOwner owner,std::uint64_t address){
    if(address && standalone && !array_depth)wire_allocations.push_back({owner,address});
    return address;
};
const auto allocate_value=[&](size_t bytes)->service_callback::Task<std::uint64_t>{
    if(bytes>UINT32_MAX)throw std::bad_alloc{};
    if(!standalone)co_return allocate_heap(m,bytes);
    prepare_wire();
    auto block=allocator?co_await allocator_call(0,bytes):
        co_await service_callback::call_value(resolve("ole32.dll","CoTaskMemAlloc").value,{bytes});
    if(x86_)block&=UINT32_MAX;
    co_return remember_wire(WireOwner::Raw,block);
};
const auto release_wire=[&]()->service_callback::Task<bool>{
    for(auto it=wire_allocations.rbegin();it!=wire_allocations.rend();++it){
        const auto address=it->pointer;
        if(it->owner==WireOwner::Array)
            (void)co_await service_callback::call(resolve("oleaut32.dll","SafeArrayDestroy").value,{address});
        else if(it->owner==WireOwner::Bstr)
            (void)co_await service_callback::call(resolve("oleaut32.dll","SysFreeString").value,{address});
        else if(allocator)(void)co_await allocator_call(1,address);
        else (void)co_await service_callback::call(resolve("ole32.dll","CoTaskMemFree").value,{address});
    }
    wire_allocations.clear();
    co_return true;
};
