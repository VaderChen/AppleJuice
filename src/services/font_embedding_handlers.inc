    if(service.family=="t2embed.dll"){
        auto name=service.symbol;
        if(name.starts_with('_')){name.remove_prefix(1);name=name.substr(0,name.find('@'));} // stdcall 的 _名稱@N 別名
#include "font_embedding_streams.inc"
        const bool privilege=name=="TTGetEmbeddingType";
        const bool set=name=="TTEnableEmbeddingForFacename";
        const bool from_dc=privilege || name=="TTIsEmbeddingEnabled";
        constexpr std::uint32_t invalid_dc=6, no_memory=7, not_truetype=0xa, invalid_face=0x113;
        constexpr std::uint32_t list_error=0x112, invalid_output=0x118, invalid_privilege=0x117;
        if(!arg(0))return finish(from_dc?invalid_dc:invalid_face);
        std::u16string face_name;
        try{
            if(from_dc){
                if(!valid_dc(arg(0)))return finish(privilege?not_truetype:0xd);
                const auto model=selected_font(gui_.contexts.find(arg(0)));
                const auto face=native_resolve_font(model);
                if(!face || !(face->type&4U))return finish(privilege?not_truetype:0xd);
                if(privilege){
                    if(!arg(1))return finish(invalid_privilege);
                    const auto os2=native_font_table(*face,0x4f532f32U);
                    if(os2.empty())return finish(0x109); // E_NOOS2
                    if(os2.size()<10)return finish(0x102); // E_FONTDATAINVALID
                    memory.store(GuestAddress{arg(1)},32,font_embedding::privilege(
                        static_cast<std::uint16_t>((std::uint16_t{os2[8]}<<8)|os2[9])));
                    return finish(0);
                }
                face_name=outline_face_name(model,*face);
                if(face_name.empty())return finish(0xd); // E_ERRORACCESSINGFACENAME
            }else{
                try{face_name=ansi_to_utf16(read_ansi(memory,arg(0),4*16383));}
                catch(const MemoryFault&){return finish(invalid_face);}
                catch(const HostCallFault&){return finish(invalid_face);}
                catch(const std::invalid_argument&){return finish(invalid_face);}
                if(face_name.empty() || face_name.size()>16383)return finish(invalid_face);
            }
            if(!set && !arg(1))return finish(invalid_output);
            GuestScratch scratch(*this,memory,state);
            const auto key=scratch.text(font_embedding::registry_path), value=scratch.text(face_name);
            const auto data=scratch.allocate(4);
            if(!key || !value || !data)return finish(no_memory);
            constexpr std::uint64_t machine=0x80000002U;
            if(set){
                const bool enable=static_cast<std::uint32_t>(arg(1))!=0;
                memory.store(GuestAddress{data},32,0);
                const auto status=enable?nested_service(state,memory,"advapi32.dll","RegDeleteKeyValueW",{machine,key,value}):
                                         nested_service(state,memory,"advapi32.dll","RegSetKeyValueW",{machine,key,value,4,data,4});
                return finish(status && !(enable && (status==2 || status==3))?list_error:0);
            }
            const auto size=scratch.allocate(4);
            if(!size)return finish(no_memory);
            memory.store(GuestAddress{size},32,4);
            const auto status=nested_service(state,memory,"advapi32.dll","RegGetValueW",{machine,key,value,0x10,0,data,size});
            bool enabled=true;
            if(!status && memory.load(GuestAddress{size},32)==4)enabled=memory.load(GuestAddress{data},32)!=0;
            else if(status && status!=2 && status!=3 && status!=234 && status!=1630)return finish(list_error);
            memory.store(GuestAddress{arg(1)},32,enabled);
            return finish(0);
        }catch(const MemoryFault&){return finish(privilege?invalid_privilege:invalid_output);}
         catch(const std::bad_alloc&){return finish(no_memory);}
    }
