    if(name=="D3DKMTCreateBundleObject" || name=="D3DKMTExtractBundleObject" || name=="D3DKMTOpenBundleObjectNtHandleFromName"){
        const WindowsCall call(state,memory,service);
        const auto finish=[&](std::uint32_t status){call.return_to(state,status);return std::optional<std::uint32_t>{};};
        const auto p=call(0);
        if(!p)return finish(kmt_invalid);
        const auto word=[&](std::uint64_t address){return static_cast<std::uint32_t>(memory.load(GuestAddress{address},32));};
        const auto pointer=[&](std::uint64_t address){return memory.load(GuestAddress{address},bits);};
        try{
            if(name=="D3DKMTExtractBundleObject"){
                const auto count=word(p+unit);
                const auto access=pointer(p+2*unit),out=pointer(p+3*unit);
                if(!count || count>kmt_bundle::maximum_members || !access || !out)return finish(kmt_invalid);
                memory.check(GuestAddress{access},count*4,Access::Read);
                memory.check(GuestAddress{out},count*unit,Access::Write);
                const auto bundle=pointer(p);
                std::vector<std::uint8_t> bytes;
                if(const auto status=read_kmt_bundle(bundle,bytes))return finish(status);
                const auto objects=deserialize_bundle(bytes);
                if(!objects || count!=objects->size())return finish(kmt_invalid);
                std::array<std::uint32_t,kmt_bundle::maximum_members> rights{};
                for(unsigned i=0;i<count;++i)rights[i]=word(access+i*4);
                struct Handles {
                    WindowsServices& service;
                    std::array<std::uint64_t,kmt_bundle::maximum_members> values{};
                    bool committed{};
                    ~Handles(){if(!committed)for(const auto value:values)if(value){
                        service.runtime_.handle_flags.erase(value);
                        (void)service.close_mapping(value);
                    }}
                } handles{*this};
                for(unsigned i=0;i<count;++i){
                    const auto& entry=(*objects)[i];
                    const auto status=entry.fence_access?
                        extract_kmt_bundle_fence(bundle,i,entry.attributes,rights[i],*entry.fence_access,handles.values[i]):
                        kmt_bundle_section(entry.attributes,rights[i],false,entry.data,handles.values[i]);
                    if(status)return finish(status);
                }
                for(unsigned i=0;i<count;++i)memory.store(GuestAddress{out+i*unit},bits,handles.values[i]);
                handles.committed=true;
                return finish(kmt_ok);
            }

            const bool create=name=="D3DKMTCreateBundleObject";
            const auto out=p+(create?5U:2U)*unit;
            memory.check(GuestAddress{out},unit,Access::Write);
            kmt_bundle::Attributes attributes;
            if(const auto status=kmt_bundle_attributes(memory,pointer(p+(create?3U:1U)*unit),create,attributes))return finish(status);
            const auto access=word(p+(create?4*unit:0));
            std::vector<std::uint8_t> bytes;
            std::array<std::shared_ptr<const KmtNativeFence>,kmt_bundle::maximum_members> fences{};
            if(create){
                const auto count=word(p);
                const auto list=pointer(p+unit),member_attributes=pointer(p+2*unit);
                if(!count || count>kmt_bundle::maximum_members || !list)return finish(kmt_invalid);
                std::vector<BundleMember> objects(count);
                {
                    const std::lock_guard lock(graphics_mutex());
                    for(unsigned i=0;i<count;++i){
                        auto& entry=objects[i];
                        const auto attr=member_attributes?pointer(member_attributes+i*unit):0;
                        if(const auto status=kmt_bundle_attributes(memory,attr,true,entry.attributes))return finish(status);
                        const auto handle=word(list+i*4);
                        if(const auto sync=gui_.kmt_sync_handles.find(handle);sync!=gui_.kmt_sync_handles.end()){
                            const auto& object=gui_.kmt_sync_objects.at(sync->second);
                            if(const auto* fence=native_fence(object)){
                                if(!(fence->flags&KmtNativeFence::nt_security) || object.closed)return finish(kmt_invalid);
                                if(!entry.attributes.name.empty())return finish(kmt_not_supported);
                                const auto rights=fence->access.find(handle);
                                if(rights==fence->access.end())return finish(0xc0000022U);
                                entry.fence_access=rights->second&3U;
                                fences[i]=std::static_pointer_cast<const KmtNativeFence>(object.backing);
                                continue;
                            }
                        }
                        ShareBlob blob;blob.pid=process_id();
                        if(const auto status=capture_share_member(gui_,handle,blob))return finish(status);
                        if(blob.resource)blob.origin=resource_identity(blob.resource);
                        entry.data=serialize(blob);
                    }
                }
                bytes=serialize_bundle(objects);
            }
            std::uint64_t handle{};
            const auto pinned=create?std::span<const std::shared_ptr<const KmtNativeFence>>(fences):
                                     std::span<const std::shared_ptr<const KmtNativeFence>>{};
            if(const auto status=kmt_bundle_section(attributes,access,true,bytes,handle,pinned))return finish(status);
            try{memory.store(GuestAddress{out},bits,handle);}
            catch(...){runtime_.handle_flags.erase(handle);(void)close_mapping(handle);throw;}
            return finish(kmt_ok);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
         catch(const std::bad_alloc&){return finish(kmt_no_memory);}
    }
