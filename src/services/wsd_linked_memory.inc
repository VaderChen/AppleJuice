// wsdapi.dll 的連結記憶體：WSDAllocateLinkedMemory(pParent, cbSize)、WSDAttachLinkedMemory(pParent, pChild)、WSDDetachLinkedMemory(pVoid)、
// WSDFreeLinkedMemory(pVoid)。每個區塊可掛在一個父區塊下，釋放父區塊時連同整棵子樹一起釋放。
// 區塊前置 48 位元組標頭：+0 簽章、+8 父、+16 第一個子、+24 下一個兄弟、+32 上一個兄弟（都是使用者指標，64 位元欄位）。
if(service.family=="wsdapi.dll"){
    const WindowsCall call(state,memory,service);const auto name=service.symbol;
    const auto done=[&](std::uint64_t value){call.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint64_t header=48,signature=0x4d454d4c44535721ULL;
    const auto field=[&](std::uint64_t block,unsigned index){return memory.load(GuestAddress{block-header+8*index},64);};
    const auto set=[&](std::uint64_t block,unsigned index,std::uint64_t value){memory.store(GuestAddress{block-header+8*index},64,value);};
    const auto valid=[&](std::uint64_t block){return block>header && memory.query(GuestAddress{block-header}) && field(block,0)==signature;};
    const auto detach=[&](std::uint64_t block){
        const auto parent=field(block,1),next=field(block,3),previous=field(block,4);
        if(previous)set(previous,3,next);else if(parent)set(parent,2,next);
        if(next)set(next,4,previous);
        set(block,1,0);set(block,3,0);set(block,4,0);};
    const auto attach=[&](std::uint64_t parent,std::uint64_t block){
        const auto first=field(parent,2);set(block,1,parent);set(block,3,first);set(block,4,0);if(first)set(first,4,block);set(parent,2,block);};
    try{
        if(name=="WSDAllocateLinkedMemory"){
            const auto size=call(1);if(size>(1ULL<<31) || (call(0) && !valid(call(0))))return done(0);
            const auto base=allocate_heap(memory,header+std::max<std::uint64_t>(size,1));if(!base)return done(0);
            memory.write(GuestAddress{base},std::vector<std::uint8_t>(header));const auto block=base+header;set(block,0,signature);
            if(call(0))attach(call(0),block);
            return done(block);
        }
        if(name=="WSDAttachLinkedMemory"){
            // 子區塊先離開原本的父區塊；不可把區塊掛到自己的子孫下。
            const auto parent=call(0),child=call(1);if(!valid(parent) || !valid(child) || parent==child)return done(0);
            for(auto at=parent;at;at=field(at,1))if(at==child)return done(0);
            detach(child);attach(parent,child);return done(0);
        }
        if(name=="WSDDetachLinkedMemory"){if(valid(call(0)))detach(call(0));return done(0);}
        if(name=="WSDFreeLinkedMemory"){
            if(!valid(call(0)))return done(0);
            detach(call(0));std::vector<std::uint64_t> pending{call(0)};std::size_t freed=0;
            while(!pending.empty() && freed<(1U<<24)){
                const auto block=pending.back();pending.pop_back();
                for(auto child=field(block,2);child && valid(child);child=field(child,3))pending.push_back(child);
                set(block,0,0);(void)free_heap(memory,block-header,state);++freed;
            }
            return done(0);
        }
        throw HostCallFault("未知的 wsdapi 入口");
    }catch(const MemoryFault&){return done(0);}catch(const std::bad_alloc&){return done(0);}
}
