// 客體建構子直接指向 CRT 公開虛擬表；建立 PE 時複製同一組槽位及 RTTI。
{
    const auto base=msvcp_collate::image_address(x86_);
    const auto& entries=runtime_.builtin_images.at(base).export_names;
    const auto bind=[&](const char* label,unsigned index,std::uint64_t value){
        const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(value);
        memory.initialize_readonly(GuestAddress{base+entries.at(label)+index*l.p},std::span(bytes).first(l.p));
    };
    for(const auto dll:msvcp_time_lifetime::families){
        const auto ver=msvcp_detail::stream_version(dll);
        if(dll=="msvcp120_app.dll" || dll=="msvcp_win.dll" || (!x86_ && (ver==70 || ver==71)))continue;
        const unsigned row=msvcp_facet_base::row(ver);
        for(unsigned k=0;k<(ver>=110?2U:1U);++k){
            const unsigned first=(row*2+k)*4;
            const auto storage=base+entries.at("facet_vtables")+first*l.p;
            const auto address=msvcp_facet_base::owning(ver)?builtin_constant_address(dll,msvcp_facet_base::tables[k]).value:storage+l.p;
            bind("facet_public",row*2+k,address);
            msvc_rtti::Shape shape;
            if(k)shape.bases={{".?AV_Facet_base@std@@",0}};
            else if(ver==140)shape=msvcp_detail::facet_shape(".?AVfacet@locale@std@@",l.p);
            else if(ver>=110)shape.bases={{".?AVfacet@locale@std@@",1},{".?AV_Facet_base@std@@",0}};
            else shape.bases={{".?AVfacet@locale@std@@",0}};
            readonly_rtti_tables.emplace_back(storage,rtti.add(shape));
            bind("facet_vtables",first+1,base+entries.at(std::string(k?"facet_base_erase_":"facet_erase_")+std::to_string(row)));
            if(ver>=110){
                const auto pure=resolve("crt","_purecall").value;
                bind("facet_vtables",first+2,k?pure:base+entries.at("facet_retain32"));
                bind("facet_vtables",first+3,k?pure:base+entries.at("facet_release32"));
            }
        }
    }
    bind("coll_base",0,s.old_facet_table);
    bind("coll_classic",0,s.global);
    for(unsigned row=0;row<2;++row){
        namespace cv=msvcp_conversion_facets;
        const unsigned ver=row?110:100;
        const std::string_view dll=row?"msvcp110.dll":"msvcp100.dll";
        const auto facet=row?s.runtimes[1].facet_table14:s.old_facet_table;
        bind("cvt_parent",row,facet);
        for(unsigned k=row?0U:2U;k<4;++k){
            const auto kind=static_cast<cv::Kind>(k);
            const unsigned start=(row*4+k)*11;
            bind("cvt_public",row*4+k,builtin_constant_address(dll,msvcp_legacy_cvt::tables[k]).value);
            msvc_rtti::Shape hierarchy;
            if(k){
                const auto unit=k==1?"D":k==2?"G":"_W";
                hierarchy.bases.push_back({std::string(".?AV?$codecvt@")+unit+"DH@std@@",2+row});
            }
            hierarchy.bases.push_back({".?AVcodecvt_base@std@@",1+row});
            hierarchy.bases.push_back({".?AVfacet@locale@std@@",row});
            if(row)hierarchy.bases.push_back({".?AV_Facet_base@std@@",0});
            readonly_rtti_tables.emplace_back(base+entries.at("cvt_tables")+start*l.p,rtti.add(hierarchy));
            unsigned slot=start+1;
            bind("cvt_tables",slot++,base+entries.at(row?(k<2?"cvt_delete11_plain":"cvt_delete11_wide"):"cvt_delete10_wide"));
            if(row)for(unsigned i=1;i<=2;++i)bind("cvt_tables",slot++,memory.load(GuestAddress{facet+i*l.p},bits));
            for(auto op:{cv::Op::Noconv,cv::Op::Max,cv::Op::Encoding,cv::Op::In,cv::Op::Out,cv::Op::Unshift,cv::Op::Length}){
                if(!k && cv::transfer(op))break;
                const auto routine=cv::routine(ver,kind,op);
                const auto code=cv::image_address(routine,x86_);
                bind("cvt_tables",slot++,code+runtime_.builtin_images.at(code).export_names.at(routine));
            }
        }
        for(const auto& e:cv::entries())if(e.kind==cv::Kind::Wide && cv::supports(ver,e) && cv::transfer(e.op))
            bind("cvt_slow",row*4+static_cast<unsigned>(e.op)-static_cast<unsigned>(cv::Op::In),host_service_stub(dll,e.name(x86_)).value);
    }
    for(unsigned row=0;row<std::size(msvcp_time_lifetime::families);++row){
        const auto dll=msvcp_time_lifetime::families[row];
        const auto ver=msvcp_detail::stream_version(dll);
        if(dll=="msvcp120_app.dll" || (!x86_ && (ver==70 || ver==71)))continue;
        const auto parent=msvcp_time_lifetime::base_parent(ver);
        const auto facet=parent?s.runtimes[ver<140].facet_table14:s.old_facet_table;
        const auto time_table=base+entries.at("time_base_tables")+row*4*l.p;
        msvc_rtti::Shape hierarchy;
        if(ver==140)hierarchy=msvcp_detail::facet_shape(".?AUtime_base@std@@",l.p);
        else if(parent)hierarchy.bases={{".?AUtime_base@std@@",2},{".?AVfacet@locale@std@@",1},{".?AV_Facet_base@std@@",0}};
        else hierarchy.bases={{".?AUtime_base@std@@",1},{".?AVfacet@locale@std@@",0}};
        readonly_rtti_tables.emplace_back(time_table,rtti.add(hierarchy));
        bind("time_base_parent",parent,facet);
        bind("time_base_public",row,dll=="msvcp_win.dll"?builtin_constant_address(dll,msvcp_time_lifetime::base_table).value:time_table+l.p);
        bind("time_base_tables",row*4+1,base+entries.at("time_erase_"+std::to_string(parent)));
        if(parent)for(unsigned slot=1;slot<=2;++slot)
            bind("time_base_tables",row*4+1+slot,memory.load(GuestAddress{facet+slot*l.p},bits));
    }
    for(unsigned row=0;row<5;++row){
        const auto ver=msvcp_numeric_lifetime::versions[row];
        if(!x86_ && (ver==70 || ver==71))continue;
        const auto module="msvcp"+std::to_string(ver)+".dll";
        for(unsigned kind=0;kind<(ver==60?2U:3U);++kind){
            const auto index=row*3+kind;
            const auto start=index*5;
            const auto stem=std::to_string(ver)+"_"+std::to_string(kind);
            bind("coll_public",index,builtin_constant_address(module,msvcp_collate::tables[kind]).value);
            msvc_rtti::Shape shape;
            shape.bases={{".?AV?$collate@"+std::string(msvcp_streambuf::unit_codes[kind])+"@std@@",1},{".?AVfacet@locale@std@@",0}};
            readonly_rtti_tables.emplace_back(base+entries.at("coll_tables")+start*l.p,rtti.add(shape));
            bind("coll_tables",start+1,base+entries.at("coll_erase"));
            bind("coll_tables",start+2,base+entries.at("coll_order_"+stem));
            bind("coll_tables",start+3,base+entries.at("coll_key_"+stem));
            bind("coll_tables",start+4,base+entries.at(kind?"coll_hash16":"coll_hash8"));
        }
    }
}
