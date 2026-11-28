// VC6 的 _Locinfo::_Getno／_Getyes 分別提供 "no" 及 "yes"。兩份記憶體歸 facet 所有。
if(service.family=="x64arm.msvc" && service.symbol=="PrepareMessageLabels"){
    const auto object=call(0);
    const unsigned unit=call(1)?2:1,p=x86_?4:8;
    memory.check(GuestAddress{object+2*p},2*p,Access::Write);
    std::array<std::uint64_t,2> allocated{};
    try{
        for(unsigned i=0;i<2;++i){
            const std::string_view label=i?"yes":"no";
            const auto addr=allocated[i]=allocate_heap(memory,unit*(label.size()+1));
            if(!addr)throw std::bad_alloc{};
            for(unsigned j=0;j<=label.size();++j)
                memory.store(GuestAddress{addr+j*unit},static_cast<std::uint8_t>(8*unit),j==label.size()?0U:static_cast<unsigned char>(label[j]));
        }
        for(unsigned i=0;i<2;++i)memory.store(GuestAddress{object+(2+i)*p},static_cast<std::uint8_t>(8*p),allocated[i]);
    }catch(const std::bad_alloc&){
        for(auto addr:allocated)if(addr)(void)free_heap(memory,addr,state);
        throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};
    }catch(...){
        for(auto addr:allocated)if(addr)(void)free_heap(memory,addr,state);
        throw;
    }
    call.return_to(state,object);return {};
}
