using namespace msvcp_legacy_cvt;
constexpr std::string_view members[]{"?do_always_noconv@","?do_max_length@","?do_encoding@","?do_in@","?do_out@","?do_unshift@","?do_length@"};
constexpr Op operations[]{Op::Noconv,Op::Max,Op::Encoding,Op::In,Op::Out,Op::Unshift,Op::Length};
for(unsigned i=0;i<kind_count(ver);++i){
    const auto k=static_cast<Kind>(i);
    const auto address=runtime_allocate(memory,{},(slots(ver,k)+1)*l.p)+l.p;
    s.conversion_tables[ver][i]=address;
    put(address,resolve(deleters[i][!x86_],dll).value);
    unsigned slot=1;
    for(unsigned j=0;j<std::size(members);++j){
        if(k==Kind::Base && j>=3)break;
        if(ver==60 && operations[j]==Op::Unshift)continue;
        std::string_view symbol;
        if(k==Kind::Wide || k==Kind::Ushort){
            for(const auto& entry:entries)if(entry.op==operations[j] && entry.kind==k && supports(entry,ver))
                symbol=x86_?entry.win32:entry.win64;
        }
        if(symbol.empty()){
            msvcp_legacy_codecvt::each(ver,[&](const auto& entry){
                if(entry.x86.starts_with(members[j]))symbol=x86_?entry.x86:entry.x64;
            });
        }
        if(symbol.empty())throw std::logic_error("舊版 codecvt 虛擬表缺少函式");
        put(address+l.p*slot++,resolve(dll,symbol).value);
    }
    msvc_rtti::Shape shape;
    if(k!=Kind::Base){
        const auto unit=k==Kind::Char?"D":k==Kind::Ushort?"G":"_W";
        shape.bases.emplace_back(std::string(".?AV?$codecvt@")+unit+"DH@std@@",2);
    }
    shape.bases.emplace_back(".?AVcodecvt_base@std@@",1);
    shape.bases.emplace_back(".?AVfacet@locale@std@@",0);
    rtti_tables.emplace_back(address-l.p,rtti.add(shape));
}
