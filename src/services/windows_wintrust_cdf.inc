std::optional<std::uint32_t> WindowsServices::invoke_catalog_definition(GuestState& state,GuestMemory& memory,
                                                                      const WindowsServiceDescriptor& service){
    return nested_continuation(state,memory,service.symbol,[this,service](GuestState& s,GuestMemory& m)
            ->service_callback::Task<std::optional<std::uint32_t>>{
        namespace cdf=catalog_definition;
        const WindowsCall call(s,m,service);
        const auto name=service.symbol;
        const unsigned unit=x86_?4:8,size=x86_?28:48;
        const std::uint8_t bits=x86_?32:64;
        const unsigned cursor_offset=2*unit,directory_offset=x86_?20:32,store_offset=directory_offset+unit;
        const std::uint64_t invalid=x86_?UINT32_MAX:UINT64_MAX;
        const auto get=[&](std::uint64_t at,unsigned offset,std::uint8_t width){return m.load(GuestAddress{at+offset},width);};
        const auto put=[&](std::uint64_t at,unsigned offset,std::uint8_t width,std::uint64_t value){m.store(GuestAddress{at+offset},width,value);};
        const auto result=[&](std::uint64_t value,std::uint32_t error){
            last_error_=error;call.return_to(s,value);return std::optional<std::uint32_t>{};
        };
        const auto api=[&](std::string_view symbol,std::initializer_list<std::uint64_t> args){
            return nested_service(s,m,"wintrust.dll",symbol,args);
        };
        const auto file_api=[&](std::string_view symbol,std::initializer_list<std::uint64_t> args){
            return nested_service(s,m,"kernel32.dll",symbol,args);
        };
        const auto path=[&](std::u16string_view value,std::u16string_view directory){
            return full_windows_environment_path(std::u16string(value),directory,runtime_.environment);
        };
        const auto parent=[](std::u16string_view file){
            const auto slash=file.find_last_of(u"\\/");
            return slash==file.npos?std::u16string_view{}:file.substr(0,slash+1);
        };
        const auto report=[&](std::uint64_t callback,std::uint32_t area,std::uint32_t reason,std::u16string_view line)
                ->service_callback::Task<bool>{
            if(callback){
                GuestScratch scratch(*this,m,s);
                const auto text=scratch.text(line);require(text,8);
                (void)co_await service_callback::call_value(callback,{area,reason,text});
            }
            co_return true;
        };
        const auto owned_text=[&](CatalogDocument& owner,std::u16string_view value){
            const auto bytes=utf16_bytes(value);
            const auto at=allocate_heap(m,bytes.size());require(at,8);
            try{m.write(GuestAddress{at},bytes);owner.allocations.push_back(at);}
            catch(...){(void)free_heap(m,at,s);throw;}
            return at;
        };
        try{
            if(name=="CryptCATCDFOpen"){
                require(call(0),87);
                GuestScratch scratch(*this,m,s);
                const auto source=path(read_utf16(m,GuestAddress{call(0)},32768),runtime_.current_directory);
                const auto source_at=scratch.text(source);require(source_at,8);
                const auto file=file_api("CreateFileW",{source_at,0x80000000U,1,0,3,0x80,0});
                if(file==invalid || !file)co_return result(0,last_error_);
                std::uint64_t store{};
                cdf::Input input;
                try{
                    const auto found=files_.find(file);require(found!=files_.end(),6);
                    require(found->second.metadata.size<=16U*1024U*1024U,8);
                    input=cdf::parse(trust_file_contents(m,file,0));
                    input.definition.directory=parent(source);
                    if(input.has_header && input.invalid_header.empty()){
                        auto directory=input.result_directory.empty()?input.definition.directory:path(input.result_directory,input.definition.directory);
                        if(input.name.empty()){
                            const auto leaf=std::u16string_view(source).substr(parent(source).size());
                            input.name=std::u16string(leaf.substr(0,leaf.rfind(u'.')))+u".cat";
                        }
                        const auto output=path(input.name,directory);
                        const auto output_at=scratch.text(output);require(output_at,8);
                        store=api("CryptCATOpen",{output_at,input.flags,0,input.version,input.encoding});
                        require(store && store!=invalid,last_error_);
                        auto& document=runtime_.catalog_documents.at(store);
                        const auto public_directory=owned_text(document,parent(output));
                        const auto object=allocate_heap(m,size);require(object,8);
                        try{document.allocations.push_back(object);}
                        catch(...){(void)free_heap(m,object,s);throw;}
                        m.fill(GuestAddress{object},0,size);
                        put(object,0,32,size);put(object,unit,bits,file);
                        put(object,directory_offset,bits,public_directory);put(object,store_offset,bits,store);
                        input.definition.file=file;input.definition.guest=object;
                        document.definition.emplace(std::move(input.definition));
                        co_return result(object,0);
                    }
                }catch(...){
                    if(store && store!=invalid)(void)api("CryptCATClose",{store});
                    (void)file_api("CloseHandle",{file});
                    throw;
                }
                (void)file_api("CloseHandle",{file});
                (void)co_await report(call(1),0,input.has_header?1:4,input.invalid_header);
                co_return result(0,13);
            }

            const auto object=call(0);
            require(object && get(object,0,32)==size,87);
            const auto handle=get(object,store_offset,bits);
            const auto document=[&]() -> CatalogDocument& {
                const auto found=runtime_.catalog_documents.find(handle);
                require(found!=runtime_.catalog_documents.end() && found->second.definition && found->second.definition->guest==object,87);
                return found->second;
            };
            (void)document();
            if(name=="CryptCATCDFClose"){
                const auto saved=api("CryptCATPersistStore",{handle});
                const auto error=last_error_;
                const auto closed=api("CryptCATClose",{handle});
                co_return result(saved && closed,saved?last_error_:error);
            }
            const auto advance=[&](std::uint32_t offset,bool eof){
                const auto file=document().definition->file;
                if(files_.contains(file)){
                    auto& position=runtime_.win_file_positions.at(files_.at(file).object);
                    const auto lock=position.lock();position=offset;
                }
                put(object,cursor_offset,32,offset);
                put(object,cursor_offset+8,32,eof);
            };
            const bool member_enum=name.starts_with("CryptCATCDFEnumMembers");
            if(member_enum){
                const bool by_tag=name!="CryptCATCDFEnumMembers",extended=name.ends_with("Ex");
                if(extended){require(call(3) && !call(5),87);m.check(GuestAddress{call(3)},unit,Access::Write);}
                const bool skip=by_tag && call(extended?4:3);
                const auto previous=call(1);
                std::size_t index=0;
                if(previous){
                    const auto& entries=document().definition->members;
                    const auto found=std::ranges::find(entries,previous,by_tag?&CatalogDefinitionMember::guest_tag:&CatalogDefinitionMember::guest_member);
                    require(found!=entries.end(),87);index=static_cast<std::size_t>(found-entries.begin())+1;
                }
                for(;index<document().definition->members.size();++index){
                    auto& owner=document();auto& member=owner.definition->members[index];
                    advance(member.line.next,false);
                    put(object,cursor_offset+4,32,member.line.offset);
                    std::uint32_t parse_error=member.duplicate?2:member.line.value.empty()?0x10001U:0;
                    if(!parse_error && !member.guest_member){
                        GuestScratch scratch(*this,m,s);
                        const auto filename=path(cdf::unquote(member.line.value),owner.definition->directory);
                        const auto filename_at=scratch.text(filename);require(filename_at,8);
                        try{
                            auto bytes=trust_file_contents(m,0,filename_at);
                            const bool pe=is_pe(bytes);
                            const auto standard_subject=pe?sip_pe:sip_flat;
                            const auto subject=member.subject.empty()?std::optional{standard_subject}:parse_windows_guid(member.subject,true);
                            if(!subject)parse_error=0x20001;
                            else if(*subject!=standard_subject)parse_error=1;
                            else {
                                const bool sha256=owner.definition->sha256;
                                const auto digest=catalog_file_hash(bytes,sha256?"SHA256":"SHA1");
                                std::u16string tag=member.tag;
                                if(cdf::fold(tag).starts_with(u"<hash>")){
                                    constexpr std::u16string_view hex=u"0123456789ABCDEF";
                                    tag.clear();for(const auto byte:digest){tag.push_back(hex[byte>>4]);tag.push_back(hex[byte&15]);}
                                }
                                const auto value=pe?spc_pe_image_data():catalog_codec::Bytes{};
                                CatalogMemberEntry entry;
                                entry.tag=tag;entry.file=filename;entry.subject=windows_guid_text(*subject);entry.version=owner.version==2?0x200:0x100;
                                entry.indirect=catalog_codec::encode_indirect({pe?"1.3.6.1.4.1.311.2.1.15":"1.3.6.1.4.1.311.2.1.18",
                                    value,sha256?"2.16.840.1.101.3.4.2.1":"1.3.14.3.2.26",{},digest});
                                const auto found=std::ranges::find_if(owner.members,[&](const auto& old){return cdf::fold(old.tag)==cdf::fold(tag);});
                                if(found==owner.members.end())owner.members.push_back(std::move(entry));
                                else if(found->file!=filename)parse_error=2;
                                if(!parse_error){
                                    const auto tag_at=scratch.text(tag);require(tag_at,8);
                                    member.guest_member=api("CryptCATGetMemberInfo",{handle,tag_at});require(member.guest_member,last_error_);
                                }
                            }
                        }catch(const Error& error){
                            if(error.code!=2 && error.code!=3)throw;
                            parse_error=0x10004;
                        }catch(const std::runtime_error&){parse_error=0x10002;}
                    }
                    if(parse_error){
                        const auto line=member.line.text;
                        (void)co_await report(call(2),0x10000,parse_error,line);
                        if(!skip){
                            if(extended)put(call(3),0,bits,0);
                            co_return result(0,13);
                        }
                        continue;
                    }
                    if(extended)put(call(3),0,bits,member.guest_member);
                    if(!by_tag)co_return result(member.guest_member,0);
                    if(!member.guest_tag)member.guest_tag=owned_text(owner,member.tag);
                    co_return result(member.guest_tag,0);
                }
                advance(document().definition->size,true);
                if(extended && !skip)put(call(3),0,bits,0);
                co_return result(0,0);
            }

            const bool catalog=name=="CryptCATCDFEnumCatAttributes",tagged=name.ends_with("WithCDFTag");
            const auto previous=call(catalog?1:tagged?3:2),callback=call(catalog?2:tagged?4:3);
            auto& owner=document();
            std::uint64_t member_handle=0;
            auto* attributes=&owner.definition->attributes;
            if(!catalog){
                member_handle=call(tagged?2:1);require(member_handle,87);
                auto& members=owner.definition->members;
                const auto member=std::ranges::find(members,member_handle,&CatalogDefinitionMember::guest_member);
                require(member!=members.end(),87);
                if(tagged){
                    require(call(1),87);
                    require(cdf::fold(read_utf16(m,GuestAddress{call(1)},32768))==cdf::fold(member->tag),87);
                }
                attributes=&member->attributes;
            }
            auto attribute=attributes->begin();
            if(previous){
                attribute=std::ranges::find(*attributes,previous,&CatalogDefinitionLine::guest);
                require(attribute!=attributes->end(),87);++attribute;
            }
            if(attribute==attributes->end())co_return result(0,0);
            advance(attribute->next,false);
            if(attribute->guest)co_return result(attribute->guest,0);
            const std::u16string_view value=attribute->value;
            const auto first=value.find(u':'),second=first==value.npos?value.npos:value.find(u':',first+1);
            if(second==value.npos || second==first+1){
                const auto line=attribute->text;
                (void)co_await report(callback,0x20000,0x20002,line);
                co_return result(0,13);
            }
            const auto flags=cdf::number(value.substr(0,first));
            if(!flags || (*flags&3)==0 || (*flags&3)==3 || (*flags&0x30000U)==0 || (*flags&0x30000U)==0x30000U){
                const auto line=attribute->text;
                (void)co_await report(callback,0x20000,0x20004,line);
                co_return result(0,13);
            }
            GuestScratch scratch(*this,m,s);
            const auto tag=scratch.text(cdf::trim(value.substr(first+1,second-first-1)));
            const auto data=value.substr(second+1);
            const auto data_at=scratch.text(data);
            require(tag && data_at,8);
            const auto count=(data.size()+1)*sizeof(char16_t);
            attribute->guest=catalog?api("CryptCATPutCatAttrInfo",{handle,tag,*flags,count,data_at}):
                api("CryptCATPutAttrInfo",{handle,member_handle,tag,*flags,count,data_at});
            if(!attribute->guest && last_error_!=8){
                const auto line=attribute->text;
                (void)co_await report(callback,0x20000,0x20004,line);
                co_return result(0,13);
            }
            co_return result(attribute->guest,last_error_);
        }catch(const Error& error){co_return result(0,error.code);}
        catch(const MemoryFault&){co_return result(0,87);}
        catch(const std::bad_alloc&){co_return result(0,8);}
        catch(const std::invalid_argument&){co_return result(0,87);}
    });
}
