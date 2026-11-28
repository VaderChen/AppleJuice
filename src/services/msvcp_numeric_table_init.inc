    {
        namespace life=msvcp_numeric_lifetime;
        const auto base=life::image_address(x86_);
        const auto& exports=runtime_.builtin_images.at(base).export_names;
        const auto bind=[&](const char* name,unsigned index,std::uint64_t value){
            const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(value);
            memory.initialize_readonly(GuestAddress{base+exports.at(name)+index*l.p},std::span(bytes).first(l.p));
        };
        bind("message_classic",0,s.global);
        bind("facet_bases",0,s.old_facet_table);
        bind("facet_bases",1,s.runtimes[1].facet_table14);
        for(unsigned row=0;row<life::versions.size();++row){
            const auto ver=life::versions[row];
            if(!x86_ && (ver==70 || ver==71))continue;
            const auto dll="msvcp"+std::to_string(ver)+".dll";
            const auto* module=msvcp_lockit::module(dll);
            if(ver<=90){
                for(unsigned kind=0;kind<=3;++kind){
                    if(ver==60 && kind==2)continue;
                    const unsigned at=(row*4+kind)*5;
                    msvc_rtti::Shape hierarchy;
                    if(kind!=3)hierarchy.bases.push_back({".?AV?$messages@"+std::string(msvcp_streambuf::unit_codes[kind])+"@std@@",2});
                    hierarchy.bases.push_back({".?AUmessages_base@std@@",1});
                    hierarchy.bases.push_back({".?AVfacet@locale@std@@",0});
                    readonly_rtti_tables.emplace_back(base+exports.at("message_tables")+at*l.p,rtti.add(hierarchy));
                    bind("message_tables",at+1,base+exports.at(ver==60 && kind!=3?"msg_delete60":"erase_short"));
                    if(kind==3)continue;
                    bind("message_tables",at+2,base+exports.at(ver<80?"msg_open_old":"msg_open_new"));
                    bind("message_tables",at+3,base+exports.at("msg_value_"+std::to_string(ver)+"_"+std::to_string(kind)));
                    bind("message_tables",at+4,base+exports.at("msg_do_close"));
                }
                bind("money_base_tables",row*2+1,base+exports.at("erase_short"));
                msvc_rtti::Shape shape;
                shape.bases={{".?AUmoney_base@std@@",1},{".?AVfacet@locale@std@@",0}};
                readonly_rtti_tables.emplace_back(base+exports.at("money_base_tables")+row*2*l.p,rtti.add(shape));
                for(unsigned kind=0;kind<life::types(ver)/2;++kind){
                    const std::string unit(msvcp_streambuf::unit_codes[kind]);
                    const auto money_image=life::money_image_address(x86_);
                    const auto& methods=runtime_.builtin_images.at(money_image).export_names;
                    const auto stem=std::to_string(ver)+"_"+std::to_string(kind);
                    for(bool input:{false,true}){
                        const auto tables=input?"money_input_tables":"money_tables";
                        const auto storage=money_image+methods.at(tables)+(row*3+kind)*4*l.p;
                        const std::string owner=input?"money_get":"money_put";
                        const std::string iterator=input?"istreambuf_iterator":"ostreambuf_iterator";
                        const auto facet_name=".?AV?$"+owner+"@"+unit+"V?$"+iterator+"@"+unit+"U?$char_traits@"+unit+"@std@@@std@@@std@@";
                        msvc_rtti::Shape money_shape;money_shape.bases={{facet_name,1},{".?AVfacet@locale@std@@",0}};
                        readonly_rtti_tables.emplace_back(storage,rtti.add(money_shape));
                        const std::uint64_t slots[]{base+exports.at(ver>=71?"erase_cvt":"erase_short"),
                            money_image+methods.at((input?"gstring":"mstring")+stem),money_image+methods.at((input?"gamount":"mamount")+stem)};
                        for(unsigned i=0;i<3;++i){
                            const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(slots[i]);
                            memory.initialize_readonly(GuestAddress{storage+(i+1)*l.p},std::span(bytes).first(l.p));
                        }
                    }
                    const std::string parent=".?AV?$_Mpunct@"+unit+"@std@@";
                    for(unsigned family=0;family<3;++family){
                        const unsigned start=(row*9+kind*3+family)*11;
                        const auto storage=base+exports.at("money_punct_tables")+start*l.p;
                        msvc_rtti::Shape hierarchy;
                        if(family)hierarchy.bases.push_back({".?AV?$moneypunct@"+unit+(family==1?"$0A@@std@@":"$00@std@@"),3});
                        hierarchy.bases.push_back({parent,2});
                        hierarchy.bases.push_back({".?AUmoney_base@std@@",1});
                        hierarchy.bases.push_back({".?AVfacet@locale@std@@",0});
                        readonly_rtti_tables.emplace_back(storage,rtti.add(hierarchy));
                        bind("money_punct_tables",start+1,base+exports.at(ver>=71?"mp_delete_cvt":"mp_delete_short"));
                        unsigned slot=1;
                        for(const auto& method:msvcp_numpunct::money_entries){
                            if(!method.x86.starts_with("?do_") || method.x86.find("@?$_Mpunct@"+unit+"@")==method.x86.npos)continue;
                            bind("money_punct_tables",start+1+slot++,facet_image+facet_exports.at(std::string(ver==60?method.shared:method.small)));
                        }
                        if(slot!=10)throw std::logic_error("貨幣標點虛擬表槽數不符");
                    }
                }
            }
            for(unsigned type=0;type<life::types(ver);++type){
                const auto symbol=life::vtables[type];
                const bool writing=type%2!=0;
                const auto slots=1U+(writing?8U:11U)+(ver==110?2U:0U)-(ver==60 && x86_?2U:0U);
                const auto numeric_table=runtime_allocate(memory,{},(slots+1)*l.p)+l.p;
                s.numeric_tables[ver][type]=numeric_table;
                bind("numeric_tables",row*6+type,builtin_constant_address(dll,symbol).value);
                const auto root=".?AV"+std::string(symbol.substr(4,symbol.size()-7));
                msvc_rtti::Shape shape;shape.bases={{root,ver==110?2U:1U},{".?AVfacet@locale@std@@",ver==110?1U:0U}};
                if(ver==110)shape.bases.push_back({".?AV_Facet_base@std@@",0});
                rtti_tables.emplace_back(numeric_table-l.p,rtti.add(shape));
                put(numeric_table,base+exports.at(ver==110?"erase11":ver>=71?"erase_cvt":"erase_short"));
                if(ver==110)memory.move(GuestAddress{numeric_table+l.p},GuestAddress{s.runtimes[1].facet_table14+l.p},2*l.p);
                for(const auto& entry:msvcp_numeric_dispatch::entries){
                    if(entry.kind!=type/2 || writing!=!entry.value_abi.empty() || !msvcp_numeric_dispatch::base_supports(*module,entry,x86_))continue;
                    const auto target=writing?msvcp_numeric_dispatch::base_image_address(x86_):msvcp_iostream::image_address(x86_);
                    const auto slot=msvcp_numeric_dispatch::virtual_slot(*module,entry,x86_);
                    put(numeric_table+slot*l.p,target+runtime_.builtin_images.at(target).export_names.at(msvcp_numeric_dispatch::base_routine(*module,entry)));
                }
            }
        }
    }
