    constexpr std::uint32_t bad_object=0x88760352U,bad_input=0x88760353U,bad_type=0x88760354U;
    constexpr std::uint32_t bad_alloc=0x88760356U,missing=0x88760357U,bad_parse=0x88760362U;
    constexpr std::uint32_t no_template=0x88760363U,bad_reference=0x88760365U,no_more_objects=0x88760367U;
    constexpr std::size_t maximum_data=512U*1024U*1024U;
    using namespace d3d9_xfile;
    const auto publish=[&](Kind kind,unsigned slot,const auto& initialize,std::uint64_t parent=0){
        auto instance=create(kind,parent);
        try{initialize(instance);store_pointer(arg(slot),instance->root);}
        catch(...){release(instance->root);throw;}
    };
    const auto new_file=[&](unsigned slot){
        publish(Kind::LegacyXFile,slot,[](const auto& object){object->x_templates=std::make_shared<Templates>();});
    };
    const auto parse_legacy=[&](const auto& bytes,const Templates& templates){
        try{return std::make_shared<Document>(DocumentParser(bytes,templates).parse());}
        catch(const std::invalid_argument&){throw Failure{bad_parse};}
    };
    const auto find_node=[](const Document& doc,std::string_view name,const std::optional<Guid>& id){
        const auto found=std::ranges::find_if(doc.nodes,[&](const auto& node){
            return node.reference.empty() && (id?node.id==*id:node.name==name);
        });
        return found==doc.nodes.end()?UINT32_MAX:static_cast<unsigned>(found-doc.nodes.begin());
    };
    const auto reference_target=[&](const Document& doc,const DataNode& node){
        if(node.reference.empty() || node.target!=UINT32_MAX)return node.target;
        return find_node(doc,node.reference,node.reference=="@guid"?std::optional<Guid>{node.id}:std::nullopt);
    };
    const auto same_template=[](const Template& a,const Template& b){
        return a.id==b.id && a.open==b.open && a.children==b.children &&
            std::ranges::equal(a.members,b.members,[](const Member& left,const Member& right){
                return left.type==right.type && left.name==right.name &&
                    std::ranges::equal(left.dimensions,right.dimensions,[](const Token& x,const Token& y){
                        return x.numeric==y.numeric && (x.numeric?x.number==y.number:x.text==y.text);
                    });
            });
    };
    const auto transfer_data=[&](Document& dest,const Document& source,unsigned root,const auto& append){
        if(&dest==&source){append(root);return;}
        const auto start=dest.nodes.size();
        std::vector<std::string> inserted_templates;
        std::set<std::string> checked_templates;
        std::map<unsigned,unsigned> indices;
        const auto copy_template=[&](auto&& self,const std::string& type,unsigned depth)->void{
            if(!checked_templates.insert(type).second)return;
            require(depth<128 && source.templates.contains(type),no_template);
            const auto& original=source.templates.at(type);
            const auto found=dest.templates.find(type);
            if(found==dest.templates.end()){
                inserted_templates.push_back(type);
                dest.templates.emplace(type,original);
            }else require(same_template(found->second,original),bad_type);
            for(const auto& member:original.members)
                if(!scalar_type(member.type))self(self,member.type,depth+1);
        };
        const auto copy_node=[&](auto&& self,unsigned index,unsigned depth)->unsigned{
            require(depth<128,bad_input);
            if(const auto found=indices.find(index);found!=indices.end())return found->second;
            require(dest.nodes.size()<1048576,bad_input);
            auto copy=source.nodes.at(index);
            if(copy.reference.empty())copy_template(copy_template,copy.type,0);
            copy.guest=0;
            copy.target=UINT32_MAX;
            const auto copied=static_cast<unsigned>(dest.nodes.size());
            indices.emplace(index,copied);
            dest.nodes.push_back({});
            for(auto& child:copy.children)child=self(self,child,depth+1);
            dest.nodes[copied]=std::move(copy);
            return copied;
        };
        try{
            const auto copied=copy_node(copy_node,root,0);
            for(const auto& [original,index]:indices){
                const auto target=reference_target(source,source.nodes[original]);
                if(const auto found=indices.find(target);found!=indices.end())dest.nodes[index].target=found->second;
            }
            // 子樹外的名稱／GUID 參照保留給目的檔的物件解析。
            append(copied);
        }catch(...){
            dest.nodes.resize(start);
            for(const auto& type:inserted_templates)dest.templates.erase(type);
            throw;
        }
    };
    const auto child_object=[&](const auto& owner,unsigned index){
        auto& node=owner->x_document->nodes.at(index);
        const auto kind=node.reference.empty()?Kind::LegacyXData:Kind::LegacyXReference;
        if(const auto existing=bridge.objects.find(node.guest);existing!=bridge.objects.end()){
            const auto& object=existing->second;
            if(object->kind==kind && object->parent==owner->root && object->x_index==index){
                hold(object);
                return object;
            }
        }
        auto child=create(kind,owner->root);
        child->x_document=owner->x_document;
        child->x_index=index;
        node.guest=child->root;
        return child;
    };
    const auto output_child=[&](unsigned slot,const auto& owner,unsigned index){
        auto child=child_object(owner,index);
        try{store_pointer(arg(slot),child->root);}
        catch(...){release(child->root);throw;}
    };
    const auto legacy_get=[&](std::uint64_t address,Kind kind){
        const auto found=bridge.objects.find(address);
        require(found!=bridge.objects.end() && found->second->kind==kind,bad_object);
        return found->second;
    };
    const auto write_file=[&](const auto& save,const auto& selected){
        try{save_bytes(save->x_save_path,save_document(*save->x_document,save->flags,&selected));}
        catch(const std::invalid_argument&){throw Failure{bad_input};}
    };
    try{
        if(symbol=="DirectXFileCreate"){
            require(arg(0),bad_input);output(0);new_file(0);
        }else if(symbol=="DllCanUnloadNow"){
            result=bridge.legacy_x_locks || std::ranges::any_of(bridge.objects,[](const auto& entry){
                return legacy_x_index(entry.second->kind)<legacy_x_kinds.size();
            })?1U:0U;
        }else if(symbol=="DllGetClassObject"){
            require(arg(2),0x80004003U);output(2);
            Guid cls{},requested{};
            if(arg(0))memory.read(GuestAddress{arg(0)},cls);
            require(cls==legacy_x_class,0x80040111U);
            if(arg(1))memory.read(GuestAddress{arg(1)},requested);
            require(supports(Kind::LegacyXFactory,requested),no_interface);
            publish(Kind::LegacyXFactory,2,[](const auto&){});
        }else{
            const auto prefix=std::ranges::find_if(legacy_x_prefixes,[&](auto value){return symbol.starts_with(value);});
            require(prefix!=legacy_x_prefixes.end(),bad_object);
            const auto kind=legacy_x_kinds[static_cast<std::size_t>(prefix-legacy_x_prefixes.begin())];
            const auto object=legacy_get(arg(0),kind);
            const auto name=symbol.substr(prefix->size());
            if(name=="QueryInterface"){
                require(arg(2),0x80004003U);output(2);
                Guid requested{};
                if(arg(1))memory.read(GuestAddress{arg(1)},requested);
                const bool base=(kind==Kind::LegacyXData || kind==Kind::LegacyXReference) && requested==legacy_x_guid(0x43);
                require(base || supports(kind,requested),no_interface);
                store_pointer(arg(2),object->root);hold(object);
            }else if(name=="AddRef")result=hold(object);
            else if(name=="Release")result=release(object->root);
            else if(kind==Kind::LegacyXFactory){
                if(name=="CreateInstance"){
                    require(arg(3),0x80004003U);output(3);
                    require(!arg(1),0x80040110U);
                    Guid requested{};
                    if(arg(2))memory.read(GuestAddress{arg(2)},requested);
                    require(supports(Kind::LegacyXFile,requested),no_interface);
                    new_file(3);
                }else if(u(1)){
                    require(bridge.legacy_x_locks<UINT32_MAX,bad_input);++bridge.legacy_x_locks;
                }else{
                    require(bridge.legacy_x_locks,0x8000ffffU);--bridge.legacy_x_locks;
                }
            }else if(kind==Kind::LegacyXFile){
                if(name=="RegisterTemplates"){
                    require(arg(1) && u(2)<=maximum_data,bad_input);
                    const auto doc=parse_legacy(read(arg(1),u(2)),*object->x_templates);
                    *object->x_templates=std::move(doc->templates);
                }else if(name=="CreateEnumObject"){
                    require(arg(3),bad_input);output(3);
                    constexpr std::array<unsigned,3> modes{0,2,3}; // 檔案、資源、記憶體。
                    require(u(2)<modes.size(),0x80004001U);
                    const auto doc=parse_legacy(xfile_source(arg(1),modes[u(2)],true),*object->x_templates);
                    publish(Kind::LegacyXEnum,3,[&](const auto& child){child->x_document=doc;},object->root);
                }else{
                    require(arg(3),bad_input);output(3);
                    require(arg(1) && u(2)<=2,bad_input);
                    const auto path=ansi_to_utf8(read_ansi(memory,arg(1)));
                    require(!path.empty(),bad_input);
                    publish(Kind::LegacyXSave,3,[&](const auto& save){
                        save->x_document=std::make_shared<Document>();
                        save->x_document->templates=*object->x_templates;
                        save->x_saved_templates=std::make_shared<std::set<std::string>>();
                        save->flags=u(2);save->x_save_path=d3dx_path(path);
                        write_file(save,*save->x_saved_templates);
                    },object->root);
                }
            }else if(kind==Kind::LegacyXEnum){
                const auto& doc=*object->x_document;
                if(name=="GetNextDataObject"){
                    require(arg(1),bad_input);output(1);
                    require(object->x_cursor<doc.roots.size(),no_more_objects);
                    output_child(1,object,doc.roots[object->x_cursor]);
                    ++object->x_cursor;
                }else{
                    require(arg(2),bad_input);output(2);
                    require(arg(1),bad_input);
                    std::optional<Guid> id;
                    std::string label;
                    if(name.ends_with("Id"))memory.read(GuestAddress{arg(1)},id.emplace());
                    else label=read_ansi(memory,arg(1));
                    const auto index=find_node(doc,label,id);
                    require(index!=UINT32_MAX,missing);
                    output_child(2,object,index);
                }
            }else if(kind==Kind::LegacyXSave){
                auto& doc=*object->x_document;
                if(name=="SaveTemplates"){
                    const auto count=u(1);
                    require((!count || arg(2)) && count<=1048576,bad_input);
                    if(count)memory.check(GuestAddress{arg(2)},std::size_t{count}*ps,Access::Read);
                    auto selected=*object->x_saved_templates;
                    for(std::uint32_t i=0;i<count;++i){
                        const auto pointer=memory.load(GuestAddress{arg(2)+std::uint64_t{i}*ps},pb);
                        Guid id{};memory.read(GuestAddress{pointer},id);
                        const auto found=std::ranges::find_if(doc.templates,[&](const auto& entry){return entry.second.id==id;});
                        require(found!=doc.templates.end(),no_template);
                        selected.insert(found->first);
                    }
                    write_file(object,selected);
                    *object->x_saved_templates=std::move(selected);
                }else if(name=="SaveData"){
                    const auto child=legacy_get(arg(1),Kind::LegacyXData);
                    transfer_data(doc,*child->x_document,child->x_index,[&](unsigned index){
                        doc.roots.push_back(index);
                        try{write_file(object,*object->x_saved_templates);}
                        catch(...){doc.roots.pop_back();throw;}
                    });
                }else{
                    require(arg(6),bad_input);output(6);
                    require(arg(1) && (arg(5) || !u(4)) && u(4)<=maximum_data,bad_input);
                    DataNode node;
                    memory.read(GuestAddress{arg(1)},node.type_id);
                    const auto definition=std::ranges::find_if(doc.templates,[&](const auto& entry){return entry.second.id==node.type_id;});
                    require(definition!=doc.templates.end(),no_template);
                    node.type=definition->first;
                    if(arg(2))node.name=read_ansi(memory,arg(2));
                    if(arg(3))memory.read(GuestAddress{arg(3)},node.id);
                    const auto bytes=u(4)?read(arg(5),u(4)):std::vector<std::uint8_t>{};
                    node.bytes=import_payload(doc.templates,node,bytes,ps,[&](auto pointer){return read_ansi(memory,pointer);});
                    require(doc.nodes.size()<1048576,bad_input);
                    const auto index=static_cast<unsigned>(doc.nodes.size());
                    doc.nodes.push_back(std::move(node));
                    try{output_child(6,object,index);}
                    catch(...){doc.nodes.pop_back();throw;}
                }
            }else{
                auto& doc=*object->x_document;
                const auto owner=bridge.objects.at(object->parent);
                auto& node=doc.nodes.at(object->x_index);
                if(name=="GetName"){
                    require(arg(2),bad_input);
                    const auto target=reference_target(doc,node);
                    const auto label=node.reference.empty()?std::string_view(node.name):
                        target!=UINT32_MAX?std::string_view(doc.nodes.at(target).name):
                        node.reference=="@guid"?std::string_view{}:std::string_view(node.reference);
                    const auto capacity=arg(1)?memory.load(GuestAddress{arg(2)},32):0;
                    memory.store(GuestAddress{arg(2)},32,label.size()+1);
                    if(arg(1)){
                        require(capacity>label.size(),bad_input);
                        const auto address=GuestAddress{arg(1)};
                        memory.check(address,label.size()+1,Access::Write);
                        if(!label.empty())memory.write(address,{reinterpret_cast<const std::uint8_t*>(label.data()),label.size()});
                        memory.store(GuestAddress{arg(1)+label.size()},8,0);
                    }
                }else if(name=="GetId"){
                    require(arg(1),bad_input);
                    const auto target=reference_target(doc,node);
                    memory.write(GuestAddress{arg(1)},target==UINT32_MAX?node.id:doc.nodes.at(target).id);
                }else if(name=="Resolve"){
                    require(arg(1),bad_input);output(1);
                    const auto target=reference_target(doc,node);
                    require(target!=UINT32_MAX,bad_reference);
                    output_child(1,owner,target);
                }else if(name=="GetType"){
                    require(arg(1),bad_input);output(1);
                    const auto address=object->root+ps;
                    memory.write(GuestAddress{address},node.type_id);
                    store_pointer(arg(1),address);
                }else if(name=="GetData"){
                    require(arg(2) && arg(3),bad_input);output(3);
                    memory.store(GuestAddress{arg(2)},32,0);
                    if(!object->mapped){
                        auto fields=std::make_shared<PayloadMembers>();
                        auto payload=export_payload(doc.templates,node,ps,fields.get());
                        const auto address=allocate_heap(memory,std::max<std::size_t>(payload.bytes.size(),8));
                        require(address,bad_alloc);
                        for(const auto& [slot,offset]:payload.strings){
                            const auto pointer=address+payload.packed_size+offset;
                            std::memcpy(payload.bytes.data()+slot,&pointer,ps);
                        }
                        try{if(!payload.bytes.empty())memory.write(GuestAddress{address},payload.bytes);}
                        catch(...){(void)free_heap(memory,address,state);throw;}
                        object->mapped=address;object->width=static_cast<unsigned>(payload.packed_size);
                        object->x_members=std::move(fields);
                    }
                    std::pair<std::size_t,std::size_t> range{0,object->width};
                    if(arg(1)){
                        const auto found=object->x_members->find(read_ansi(memory,arg(1)));
                        require(found!=object->x_members->end(),bad_input);
                        range=found->second;
                    }
                    memory.store(GuestAddress{arg(2)},32,range.second);
                    store_pointer(arg(3),object->mapped+range.first);
                }else if(name=="GetNextObject"){
                    require(arg(1),bad_input);output(1);
                    require(object->x_cursor<node.children.size(),no_more_objects);
                    output_child(1,owner,node.children[object->x_cursor]);
                    ++object->x_cursor;
                }else if(name=="AddDataObject"){
                    require(owner->kind==Kind::LegacyXSave,bad_object);
                    const auto child=legacy_get(arg(1),Kind::LegacyXData);
                    const auto& definition=doc.templates.at(node.type);
                    require(definition.open || definition.children.contains(child->x_document->nodes.at(child->x_index).type),bad_type);
                    if(child->x_document!=object->x_document){
                        transfer_data(doc,*child->x_document,child->x_index,[&](unsigned index){
                            doc.nodes.at(object->x_index).children.push_back(index);
                        });
                    }else{
                        std::vector<unsigned> pending{child->x_index};
                        std::set<unsigned> visited;
                        while(!pending.empty()){
                            const auto index=pending.back();pending.pop_back();
                            require(index!=object->x_index,bad_reference);
                            if(visited.insert(index).second){
                                const auto& children=doc.nodes.at(index).children;
                                pending.insert(pending.end(),children.begin(),children.end());
                            }
                        }
                        node.children.push_back(child->x_index);
                    }
                }else if(name=="AddDataReference"){
                    require(owner->kind==Kind::LegacyXSave && (arg(1) || arg(2)),bad_input);
                    DataNode reference;
                    if(arg(2)){
                        memory.read(GuestAddress{arg(2)},reference.id);
                        reference.reference="@guid";
                    }else reference.reference=read_ansi(memory,arg(1));
                    require(!reference.reference.empty(),bad_input);
                    require(doc.nodes.size()<1048576,bad_input);
                    const auto index=static_cast<unsigned>(doc.nodes.size());
                    doc.nodes.push_back(std::move(reference));
                    try{doc.nodes.at(object->x_index).children.push_back(index);}
                    catch(...){doc.nodes.pop_back();throw;}
                }else require(false,0x80004001U);
            }
        }
    }catch(const MemoryFault&){result=bad_input;}
    catch(const std::invalid_argument&){result=bad_input;}
    catch(const std::bad_alloc&){result=bad_alloc;}
