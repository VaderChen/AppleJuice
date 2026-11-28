// 以已驗證的逐版成員簽章建立 PE 虛擬表，直接指向同一個常駐客體入口或宿主備援。
{
    using namespace msvcp_streambuf;
    using Methods=std::array<std::string_view,15>;
    using Key=std::tuple<unsigned,bool,unsigned>;
    static const auto virtuals=[]{
        std::map<Key,Methods> out;
        constexpr std::array<std::string_view,15> order{"","?_Lock","?_Unlock","?overflow","?pbackfail","?showmanyc","?underflow",
            "?uflow","?xsgetn","?xsputn","?seekoff","?seekpos","?setbuf","?sync","?imbue"};
        for(const auto* group:{&position_bindings(),&io_bindings(),&lifetime_bindings()}){
            for(const auto& [key,binding]:*group){
                const auto [ver,symbol]=std::pair{key.first,std::string_view(key.second)};
                const auto method=symbol.substr(0,symbol.find('@'));
                const auto where=std::find(order.begin()+1,order.end(),method);
                unsigned slot;
                if(method=="?_Xsgetn_s")slot=7;
                else{
                    if(where==order.end())continue;
                    const auto index=static_cast<unsigned>(where-order.begin());
                    if(ver<100 && index<=2)continue;
                    slot=virtual_slot(ver,index);
                }
                auto& target=out[{ver,binding.x86,lifetime_unit(symbol)}][slot];
                if(!target.empty())throw std::logic_error("串流虛擬表的槽重複");
                target=symbol;
            }
        }
        return out;
    }();
    for(const auto& [label,entry]:vector_deletes()){
        if(entry.x86!=x86_)continue;
        const auto ver=msvcp_detail::stream_version(entry.dll),unit=entry.unit;
        auto& words=s.stream_tables[ver][unit];
        const auto count=virtual_slot(ver,14)+1;
        const auto& methods=virtuals.at({ver,x86_,unit});
        msvc_rtti::Shape shape;
        const std::string type(unit_codes[unit]);
        shape.bases.push_back({".?AV?$basic_streambuf@"+type+"U?$char_traits@"+type+"@std@@@std@@",0});
        words[0]=rtti.add(shape);
        words[1]=resolve(delete_family,label).value;
        for(unsigned slot=1;slot<count;++slot){
            if(methods[slot].empty())throw std::logic_error("串流虛擬表缺少方法");
            words[slot+1]=resolve(entry.dll,methods[slot]).value;
        }
    }
}
