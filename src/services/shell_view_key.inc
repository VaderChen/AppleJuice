// 這個宿主入口僅解析 sandbox 登錄。客體 IPropertyBag 自行持有 PIDL 並處理 VARIANT／串流。
if(service.family=="internal-shell-view"){
    const auto flags=u32(2);
    const bool write=u32(4)!=0,per_user=flags&1,all=flags&8,inherit=flags&16;
    const bool defaults=!write && !inherit && !(flags&0x80000000U);
    const auto out=arg(5);
    if(!out || !arg(1) || !arg(3))return done(87);
    memory.store(GuestAddress{out},pointer_bits,0);
    const auto bag=read_utf16(memory,GuestAddress{arg(1)},32768);
    const auto root=handle(per_user?UINT64_C(0xffffffff80000001):UINT64_C(0xffffffff80000002));
    const auto machine=handle(UINT64_C(0xffffffff80000002));
    const std::u16string local=u"Software\\Microsoft\\Windows\\ShellNoRoam",roaming=u"Software\\Microsoft\\Windows\\Shell";
    GuestScratch scratch(*this,memory,state);
    const auto hslot=scratch.allocate(8),bytes=scratch.allocate(4);
    if(!hslot || !bytes)return done(8);
    const auto open=[&](std::uint64_t hive,const std::u16string& path,bool create,std::uint32_t rights){
        const auto text=scratch.text(path);if(!text)return UINT32_C(8);
        rights|=0x100; // Shell 的設定由兩種客體架構共用。
        return static_cast<std::uint32_t>(create?
            host("advapi32.dll","RegCreateKeyExW",{hive,text,0,0,0,rights,0,hslot,0}):
            host("advapi32.dll","RegOpenKeyExW",{hive,text,0,rights,hslot}));
    };
    const auto missing=[](std::uint32_t status){return status==2 || status==3;};
    const auto try_bag=[&](std::uint64_t hive,const std::u16string& path){
        auto status=open(hive,path,write,write?3:1);
        if(status)return status;
        const auto key=memory.load(GuestAddress{hslot},pointer_bits);
        if(!write)status=static_cast<std::uint32_t>(host("advapi32.dll","RegQueryValueExW",{key,arg(3),0,0,0,bytes}));
        if(status)(void)host("advapi32.dll","RegCloseKey",{key});
        else memory.store(GuestAddress{out},pointer_bits,key);
        return status;
    };
    if(!all){
        std::vector<shell_view::Item> items;
        if(arg(0))for(std::uint64_t offset=0;;){
            const auto size=memory.load(GuestAddress{arg(0)+offset},16);
            if(!size)break;
            if(size<2 || offset+size+2>UINT32_MAX)return done(87);
            auto& item=items.emplace_back(size);
            memory.read(GuestAddress{arg(0)+offset},item);offset+=size;
        }
        const auto& branch=(flags&0x20) || !per_user?roaming:local;
        auto status=open(root,branch,write,write?7:1);
        std::vector<std::uint32_t> slots;
        std::u16string leaf;
        if(!status){
            const auto key=memory.load(GuestAddress{hslot},pointer_bits);
            const auto physical=runtime_.registry.handles.at(key).path;
            (void)host("advapi32.dll","RegCloseKey",{key});
            RegistryTransaction tx(runtime_.registry,registry_file_,&registry_store_cache_,!write);
            if(tx.error)return done(tx.error);
            auto& reg=runtime_.registry;
            auto access=[&](std::u16string path,std::uint32_t rights){
                while(!reg.keys.contains(path)){
                    const auto split=path.rfind(u'\\');if(split==path.npos)break;
                    path.resize(split);
                }
                return (registry_security_access(path,rights)&rights)==rights;
            };
            std::optional<RegistryState> previous;
            if(write)previous.emplace(reg);
            try{
                status=shell_view::folder_slots(reg,physical,items,write,runtime_.system_filetime(),access,slots,leaf);
                if(write && !status){
                    if(reg.keys.size()>65536 || reg.bytes>64U*1024U*1024U)status=8;
                    else status=tx.commit();
                }
            }catch(...){if(previous)reg=std::move(*previous);tx.unchanged();throw;}
            if(status && previous){reg=std::move(*previous);tx.unchanged();}
        }
        if(status && !missing(status))return done(status);
        for(auto i=slots.size();i>0;--i){
            if(i!=slots.size() && !defaults)break;
            if(!slots[i-1])continue;
            const auto path=branch+u"\\Bags\\"+shell_view::decimal(slots[i-1]);
            const auto subkey=inherit || i!=slots.size()?bag+u"\\Inherit":bag;
            if(write){
                // 槽位可能已被另一程序淘汰。從仍存在的父機碼建立屬性袋，避免重建已淘汰的槽位。
                status=open(root,path,false,4);
                if(!status){
                    const auto parent=memory.load(GuestAddress{hslot},pointer_bits);
                    status=try_bag(parent,subkey);
                    (void)host("advapi32.dll","RegCloseKey",{parent});
                }
                return done(status);
            }
            status=try_bag(root,path+u"\\"+subkey);
            if(!status && !write && i==slots.size() && !leaf.empty()){
                // 讀到自己的設定也算造訪。重新核對槽位，避免更新剛被其他程序淘汰的目錄。
                auto& reg=runtime_.registry;
                RegistryTransaction visit(reg,registry_file_,&registry_store_cache_);
                if(!visit.error){
                    const auto* node=registry_direct::find_value(reg,leaf,u"NodeSlot");
                    auto stamp=reg.modified_times.find(leaf);
                    if(node && node->type==4 && node->bytes.size()==4 && shell_view::word(node->bytes,0)==slots.back() &&
                       stamp!=reg.modified_times.end() && (registry_security_access(leaf,2)&2)){
                        const auto previous=stamp->second;
                        stamp->second=runtime_.system_filetime();
                        if(visit.commit())stamp->second=previous;
                    }else visit.unchanged();
                }
            }
            if(!missing(status))return done(status);
        }
        if(!defaults)return done(status?status:2);
    }
    if(per_user){
        const auto status=try_bag(root,local+u"\\Bags\\AllFolders\\"+bag);
        if(!missing(status) || !defaults)return done(status);
    }
    return done(try_bag(machine,roaming+u"\\Bags\\AllFolders\\"+bag));
}
