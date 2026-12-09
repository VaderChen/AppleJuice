// wsdapi.dll 的 XML 元素輔助函式（wsdxml.h）：WSDXMLAddChild、WSDXMLAddSibling、WSDXMLBuildAnyForSingleElement、WSDXMLCleanupElement、WSDXMLGetValueFromAny。
// 元素與文字節點放在連結記憶體（wsd_linked_memory.inc），釋放根元素時整棵樹一起釋放。
// WSDXML_NODE｛Type（0 元素、1 文字）, Parent, Next｝；WSDXML_ELEMENT｛Node, Name, PrefixMappings, FirstAttribute, FirstChild｝；WSDXML_TEXT｛Node, Text｝；
// WSDXML_NAME｛Space, LocalName｝；WSDXML_NAMESPACE｛Uri, …｝。
if(service.family=="wsdapi.dll" && service.symbol.starts_with("WSDXML") && service.symbol!="WSDXMLCreateContext"){
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    constexpr std::uint32_t invalid_argument=0x80070057U,out_of_memory=0x8007000eU,failed=0x80004005U;
    const auto pointer=[&](std::uint64_t at,unsigned slot){return memory.load(GuestAddress{at+slot*unit},bits);};
    const auto put=[&](std::uint64_t at,unsigned slot,std::uint64_t value){memory.store(GuestAddress{at+slot*unit},bits,value);};
    // 欄位以指標大小為單位：Type 0、Parent 1、Next 2、Name／Text 3、PrefixMappings 4、FirstAttribute 5、FirstChild 6。
    const auto allocate=[&](std::uint64_t parent,std::size_t size){return nested_service(state,memory,"wsdapi.dll","WSDAllocateLinkedMemory",{parent,size});};
    const auto duplicate=[&](std::uint64_t parent,const std::u16string& text)->std::uint64_t{
        const auto bytes=utf16_bytes(text);const auto copy=allocate(parent,bytes.size());if(copy)memory.write(GuestAddress{copy},bytes);return copy;};
    const auto append=[&](std::uint64_t first,std::uint64_t added){auto last=first;for(unsigned guard=0;guard<65536;++guard){const auto next=pointer(last,2);if(!next)break;last=next;}put(last,2,added);};
    try{
        if(symbol=="WSDXMLAddChild"){
            // (WSDXML_ELEMENT* pParent, WSDXML_ELEMENT* pChild)：子元素不能已有父元素。
            if(!arg(0) || !arg(1) || pointer(arg(1),1))return finish(invalid_argument);
            put(arg(1),1,arg(0));const auto first=pointer(arg(0),6);if(first)append(first,arg(1));else put(arg(0),6,arg(1));
            (void)nested_service(state,memory,"wsdapi.dll","WSDAttachLinkedMemory",{arg(0),arg(1)});return finish(0);
        }
        if(symbol=="WSDXMLAddSibling"){
            // (WSDXML_ELEMENT* pFirst, WSDXML_ELEMENT* pSecond)：接到兄弟串列尾端，父元素與 pFirst 相同。
            if(!arg(0) || !arg(1))return finish(invalid_argument);
            const auto parent=pointer(arg(0),1);put(arg(1),1,parent);append(arg(0),arg(1));
            (void)nested_service(state,memory,"wsdapi.dll","WSDAttachLinkedMemory",{parent?parent:arg(0),arg(1)});return finish(0);
        }
        if(symbol=="WSDXMLBuildAnyForSingleElement"){
            // (WSDXML_NAME* pElementName, LPCWSTR pszText, WSDXML_ELEMENT** ppAny)：文字上限 8192 字元。
            if(!arg(2))return finish(invalid_argument);put(arg(2),0,0);if(!arg(0))return finish(invalid_argument);
            std::u16string text;if(arg(1)){text=read_utf16(memory,GuestAddress{arg(1)},8193);if(text.size()>8192)return finish(invalid_argument);}
            const auto local=pointer(arg(0),1);if(!local)return finish(invalid_argument);
            const auto element=allocate(0,7*unit);if(!element)return finish(out_of_memory);
            const auto release=[&]{(void)nested_service(state,memory,"wsdapi.dll","WSDFreeLinkedMemory",{element});return finish(out_of_memory);};
            for(unsigned slot=0;slot<7;++slot)put(element,slot,0);
            const auto name_copy=allocate(element,2*unit);if(!name_copy)return release();
            put(name_copy,0,pointer(arg(0),0));const auto local_copy=duplicate(element,read_utf16(memory,GuestAddress{local},1024));if(!local_copy)return release();
            put(name_copy,1,local_copy);put(element,3,name_copy);
            if(arg(1)){
                const auto node=allocate(element,4*unit);if(!node)return release();
                put(node,0,0);memory.store(GuestAddress{node},32,1);put(node,1,element);put(node,2,0);
                const auto text_copy=duplicate(node,text);if(!text_copy)return release();
                put(node,3,text_copy);put(element,6,node);
            }
            put(arg(2),0,element);return finish(0);
        }
        if(symbol=="WSDXMLCleanupElement"){
            if(!arg(0))return finish(invalid_argument);(void)nested_service(state,memory,"wsdapi.dll","WSDFreeLinkedMemory",{arg(0)});return finish(0);
        }
        if(symbol=="WSDXMLGetValueFromAny"){
            // (LPCWSTR pszNamespace, LPCWSTR pszName, WSDXML_ELEMENT* pAny, LPCWSTR* ppszValue)：在兄弟串列找符合的元素，回傳它的文字子節點（不複製）。
            if(!arg(0) || !arg(1) || !arg(2) || !arg(3))return finish(invalid_argument);put(arg(3),0,0);
            const auto space=read_utf16(memory,GuestAddress{arg(0)},2049),wanted=read_utf16(memory,GuestAddress{arg(1)},2049);
            if(space.size()>2048 || wanted.size()>2048)return finish(invalid_argument);
            auto element=arg(2);
            for(unsigned guard=0;element && guard<65536;++guard,element=pointer(element,2)){
                if(memory.load(GuestAddress{element},32)!=0)continue;
                const auto element_name=pointer(element,3);if(!element_name)continue;
                const auto name_space=pointer(element_name,0),local=pointer(element_name,1);if(!name_space || !local)continue;
                const auto uri=pointer(name_space,0);if(!uri)continue;
                if(read_utf16(memory,GuestAddress{local},2049)!=wanted || read_utf16(memory,GuestAddress{uri},2049)!=space)continue;
                const auto child=pointer(element,6);if(!child || memory.load(GuestAddress{child},32)!=1)return finish(failed);
                put(arg(3),0,pointer(child,3));return finish(0);
            }
            return finish(failed);
        }
    }catch(const MemoryFault&){return finish(invalid_argument);}
}
