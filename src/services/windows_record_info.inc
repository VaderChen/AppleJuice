// IRecordInfo：GetRecordInfoFromTypeInfo、GetRecordInfoFromGuids 與 internal-record-info 方法（include 於 invoke_type_library）。
// 記錄型別取自本引擎型別庫的 TKIND_RECORD：欄位為 VAR_PERINSTANCE 變數，位移與記錄大小沿用型別庫（載入時已核對 SYSKIND 與程序位元數相符）。
// 欄位資源（BSTR、介面、VARIANT、SAFEARRAY，含巢狀記錄與 C 陣列裡的元素）一律經 oleaut32／COM 既有服務釋放與複製；
// RecordCreate 的記憶體與 Windows 相同取自程序 heap，RecordDestroy 歸還。
return nested_continuation(state,memory,"RecordInfo",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall call_arg(s,m,service);const auto symbol=service.symbol;auto& store_of=runtime_.type_libraries;
    const unsigned width=x86_?4U:8U,variant_bytes=x86_?16U:24U;const auto word=static_cast<std::uint8_t>(width*8);
    constexpr std::uint32_t field_missing=0x80028017U,mismatch=0x80020005U,bad_type=0x80020008U;
    const bool returns_value=symbol=="RecordCreate" || symbol=="IsMatchingType";
    const auto finish=[&](std::uint64_t value){call_arg.return_to(s,value);return std::optional<std::uint32_t>{};};
    const auto load=[&](std::uint64_t at){return m.load(GuestAddress{at},word);};
    const auto store=[&](std::uint64_t at,std::uint64_t value){m.store(GuestAddress{at},word,value);};
    const auto api=[&](std::string_view dll,std::string_view function){return resolve(dll,function).value;};
    const auto method=[&](std::uint64_t object,unsigned slot){return load(load(object)+slot*width);};
    const auto bstr=[&](std::string_view utf8){const auto value=wide(utf8);auto data=utf16_bytes(value);data.resize(value.size()*2);
        const auto pointer=allocate_bstr(m,data.size(),data);if(!pointer)failure(nomemory);return pointer;};
    GuestScratch scratch(*this,m,s);
    ReferenceLeases leases{{},[&](std::uint64_t owner){(void)release_type_library(s,m,owner);}};
    const auto described=[&](std::uint64_t view)->const typelib::TypeInfo&{const auto& v=store_of.views.at(view);return v.data->types.at(static_cast<std::size_t>(v.index));};
    // VT_USERDEFINED 參考：回傳持有到本次呼叫結束的檢視。
    const auto referenced=[&](std::uint64_t owner,std::uint32_t reference)->std::uint64_t{
        const auto target=reference_type_library(s,m,owner,reference);
        try{leases.owners.push_back(target);}catch(...){(void)release_type_library(s,m,target);throw;}
        return target;
    };
    // 建立 IRecordInfo；view 為 TKIND_RECORD 或指向記錄的 TKIND_ALIAS。物件自行持有一個 ITypeInfo 參考。
    const auto create_record=[&](std::uint64_t view)->std::uint64_t{
        auto target=view;
        for(unsigned depth=0;described(target).kind!=1;++depth){
            const auto& type=described(target);
            if(type.kind!=6 || !type.alias || type.alias->vartype!=29 || depth>16)failure(invalid);
            target=referenced(target,type.alias->reference);
        }
        auto& held=store_of.views.at(target);if(held.references==UINT32_MAX || store_of.records.size()>=4096)failure(nomemory);
        const auto object=allocate_heap(m,width);if(!object)failure(nomemory);
        try{store(object,store_of.record_table);store_of.records.emplace(object,TypeLibraryBridge::Record{target,1});}catch(...){(void)free_heap(m,object,s);throw;}
        ++held.references;return object;
    };
    // 欄位對應的 VARIANT 型別；巢狀記錄回 VT_RECORD 與其型別檢視。
    struct FieldKind {std::uint16_t vt{};std::uint64_t record{};};
    std::function<FieldKind(const typelib::Type&,std::uint64_t,unsigned)> field_kind=[&](const typelib::Type& type,std::uint64_t owner,unsigned depth)->FieldKind{
        if(depth>32)failure(typelib::invalid_data);const auto vt=type.vartype;
        if((vt>=2 && vt<=14) || (vt>=16 && vt<=23))return {vt,0};
        if(vt==27 && type.element){const auto inner=field_kind(*type.element,owner,depth+1);if(!(inner.vt&0x6000))return {static_cast<std::uint16_t>(0x2000U|inner.vt),0};}
        if(vt==26 && type.element && type.element->vartype==29){
            const auto& info=described(referenced(owner,type.element->reference));
            if(info.kind==4 || (info.kind==3 && (info.flags&0x40U)))return {9,0};if(info.kind==3)return {13,0};
        }
        if(vt==29){
            const auto target=referenced(owner,type.reference);const auto& info=described(target);
            if(info.kind==0)return {3,0};if(info.kind==1)return {36,target};if(info.kind==6 && info.alias)return field_kind(*info.alias,target,depth+1);
        }
        failure(bad_type);
    };
    // 釋放資源欄位並清為 0（RecordClear）；先清欄位再釋放，避免釋放過程重入時重複釋放。
    const auto clear_slots=[&](std::uint64_t base,const std::vector<RecordSlot>& slots)->service_callback::Task<std::uint32_t>{
        for(const auto& slot:slots){
            const auto at=base+slot.offset;
            if(slot.kind==3){(void)co_await service_callback::call_value(api("oleaut32.dll","VariantClear"),{at});continue;}
            const auto value=load(at);if(!value)continue;store(at,0);
            if(slot.kind==1)(void)co_await service_callback::call_value(api("oleaut32.dll","SysFreeString"),{value});
            else if(slot.kind==2)(void)co_await service_callback::call_value(method(value,2),{value});
            else (void)co_await service_callback::call_value(api("oleaut32.dll","SafeArrayDestroy"),{value});
        }
        co_return 0U;
    };
    // target 已整塊複製 source 的位元組：資源欄位先清為 0，再各自建立複本。任一失敗回傳該 HRESULT，已複製者留給 RecordClear 釋放。
    const auto copy_slots=[&](std::uint64_t source,std::uint64_t target,const std::vector<RecordSlot>& slots)->service_callback::Task<std::uint32_t>{
        for(const auto& slot:slots){if(slot.kind==3)m.fill(GuestAddress{target+slot.offset},0,variant_bytes);else store(target+slot.offset,0);}
        std::uint32_t status=0;
        for(const auto& slot:slots){
            const auto from=source+slot.offset,to=target+slot.offset;
            if(slot.kind==3){const auto hr=static_cast<std::uint32_t>(co_await service_callback::call_value(api("oleaut32.dll","VariantCopy"),{to,from}));if((hr&0x80000000U) && !status)status=hr;continue;}
            const auto value=load(from);if(!value)continue;
            if(slot.kind==1){
                const auto bytes=static_cast<std::uint32_t>(m.load(GuestAddress{value-4},32));
                const auto copy=co_await service_callback::call_value(api("oleaut32.dll","SysAllocStringByteLen"),{value,bytes});
                if(!copy){if(!status)status=nomemory;continue;}store(to,copy);
            }else if(slot.kind==2){(void)co_await service_callback::call_value(method(value,1),{value});store(to,value);}
            else{const auto hr=static_cast<std::uint32_t>(co_await service_callback::call_value(api("oleaut32.dll","SafeArrayCopy"),{value,to}));if((hr&0x80000000U) && !status)status=hr;}
        }
        co_return status;
    };
    // 欄位舊值的釋放（依欄位的 VARIANT 型別）。
    const auto release_value=[&](std::uint64_t field,std::uint16_t vt)->service_callback::Task<std::uint32_t>{
        if(vt==12){(void)co_await service_callback::call_value(api("oleaut32.dll","VariantClear"),{field});co_return 0U;}
        if(vt!=8 && vt!=9 && vt!=13 && !(vt&0x2000U))co_return 0U;
        const auto value=load(field);if(!value)co_return 0U;store(field,0);
        if(vt==8)(void)co_await service_callback::call_value(api("oleaut32.dll","SysFreeString"),{value});
        else if(vt&0x2000U)(void)co_await service_callback::call_value(api("oleaut32.dll","SafeArrayDestroy"),{value});
        else (void)co_await service_callback::call_value(method(value,2),{value});
        co_return 0U;
    };
    // 把 VARIANT 的值放進欄位（不另外複製資源；所有權移到欄位）。VT_DECIMAL 佔整個 VARIANT 前 16 位元組。
    const auto place=[&](std::uint64_t variant,std::uint64_t field,std::uint16_t vt){
        if(vt==14){std::array<std::uint8_t,16> bytes{};m.read(GuestAddress{variant},bytes);bytes[0]=bytes[1]=0;m.write(GuestAddress{field},bytes);return;}
        const unsigned size=((vt&0x2000U) || vt==8 || vt==9 || vt==13)?width:(vt==16 || vt==17)?1U:(vt==2 || vt==11 || vt==18)?2U:(vt==5 || vt==6 || vt==7 || vt==20 || vt==21)?8U:4U;
        m.store(GuestAddress{field},static_cast<std::uint8_t>(size*8),m.load(GuestAddress{variant+8},static_cast<std::uint8_t>(size*8)));
    };
    std::uint32_t status=0;
    try{
        if(symbol=="GetRecordInfoFromTypeInfo"){
            // (ITypeInfo*, IRecordInfo**)：接受本引擎型別庫的 ITypeInfo（LoadTypeLib 系列、CreateDispTypeInfo、GetRefTypeInfo 傳回者）；
            // 其他實作的 ITypeInfo 讀不到記錄配置，目前回 E_NOTIMPL。非記錄型別回 E_INVALIDARG。
            if(!call_arg(0) || !call_arg(1))co_return finish(invalid);store(call_arg(1),0);
            const auto found=store_of.views.find(call_arg(0));if(found==store_of.views.end())co_return finish(notimpl);if(found->second.index<0)co_return finish(invalid);
            sync_type_library_view(store_of,call_arg(0)); // CreateTypeLib 建立中的型別先同步到檢視
            store(call_arg(1),create_record(call_arg(0)));co_return finish(0);
        }
        if(symbol=="GetRecordInfoFromGuids"){
            // (rGuidTypeLib, uVerMajor, uVerMinor, lcid, rGuidTypeInfo, IRecordInfo**)：依登錄載入型別庫（與 LoadRegTypeLib 相同的版本選擇），
            // 以 GUID 找到型別後同 GetRecordInfoFromTypeInfo。
            if(!call_arg(0) || !call_arg(4) || !call_arg(5))co_return finish(invalid);store(call_arg(5),0);
            WindowsGuid library_id{},type_id{};m.read(GuestAddress{call_arg(0)},library_id);m.read(GuestAddress{call_arg(4)},type_id);
            const auto path=registered_type_library(library_id,static_cast<std::uint16_t>(call_arg(1)),static_cast<std::uint16_t>(call_arg(2)),static_cast<std::uint32_t>(call_arg(3)));
            const auto library=load_type_library(s,m,path);leases.owners.push_back(library);
            const auto& data=*store_of.views.at(library).data;
            const auto match=std::find_if(data.types.begin(),data.types.end(),[&](const auto& item){return item.guid==type_id;});if(match==data.types.end())co_return finish(element_missing);
            const auto info=type_library_info(m,library,static_cast<std::uint32_t>(match-data.types.begin()));leases.owners.push_back(info);
            store(call_arg(5),create_record(info));co_return finish(0);
        }
        const auto self=call_arg(0);const auto found=store_of.records.find(self);if(found==store_of.records.end())co_return finish(returns_value?0U:invalid);
        if(symbol=="AddRef"){if(found->second.references<UINT32_MAX)++found->second.references;co_return finish(found->second.references);}
        if(symbol=="Release"){
            const auto remaining=--found->second.references;if(remaining)co_return finish(remaining);
            const auto view=found->second.info;store_of.records.erase(found);(void)free_heap(m,self,s);(void)release_type_library(s,m,view);co_return finish(0);
        }
        if(symbol=="QueryInterface"){
            // IUnknown 與 IID_IRecordInfo {0000002F-0000-0000-C000-000000000046}。
            if(!call_arg(2))co_return finish(pointer_error);store(call_arg(2),0);if(!call_arg(1))co_return finish(invalid);
            WindowsGuid iid{};m.read(GuestAddress{call_arg(1)},iid);constexpr WindowsGuid record_iid{0x2f,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
            if(iid!=unknown_iid && iid!=record_iid)co_return finish(nointerface);
            if(found->second.references<UINT32_MAX)++found->second.references;store(call_arg(2),self);co_return finish(0);
        }
        // 呼叫期間另持一個 ITypeInfo 參考：欄位資源釋放時即使記錄物件被釋放，型別資料仍有效。
        const auto view=found->second.info;{auto& held=store_of.views.at(view);if(held.references==UINT32_MAX)failure(nomemory);++held.references;leases.owners.push_back(view);}
        // 建立中的型別先同步；型別資料另持一份（客體回呼中修改建立中的程式庫會替換檢視資料，續行仍讀這一份）。
        sync_type_library_view(store_of,view);
        const auto pinned=store_of.views.at(view).data;const auto& type=pinned->types.at(static_cast<std::size_t>(store_of.views.at(view).index));const auto size=type.size;
        const auto slots_of=[&](){auto value=record_layout(s,m,self);if(!value)failure(invalid);return std::move(value->slots);};
        const auto field_of=[&](std::uint64_t text)->const typelib::Variable*{
            const auto wanted=read_utf16(m,GuestAddress{text});
            for(const auto& variable:type.variables)if(variable.kind==0 && matches(variable.doc.name,wanted))return &variable;return nullptr;
        };
        if(symbol=="RecordInit"){if(!call_arg(1))co_return finish(invalid);m.fill(GuestAddress{call_arg(1)},0,size);co_return finish(0);}
        if(symbol=="RecordClear"){if(!call_arg(1))co_return finish(invalid);(void)co_await clear_slots(call_arg(1),slots_of());co_return finish(0);}
        if(symbol=="RecordCopy"){
            // (pvExisting, pvNew)：先釋放 pvNew 原有資源，再整塊複製並深複製資源欄位。
            const auto source=call_arg(1),target=call_arg(2);if(!source || !target)co_return finish(invalid);if(source==target)co_return finish(0);
            const auto slots=slots_of();(void)co_await clear_slots(target,slots);m.move(GuestAddress{target},GuestAddress{source},size);
            co_return finish(co_await copy_slots(source,target,slots));
        }
        if(symbol=="GetGuid"){if(!call_arg(1))co_return finish(invalid);m.write(GuestAddress{call_arg(1)},type.guid);co_return finish(0);}
        if(symbol=="GetName"){if(!call_arg(1))co_return finish(invalid);store(call_arg(1),0);store(call_arg(1),bstr(type.doc.name));co_return finish(0);}
        if(symbol=="GetSize"){if(!call_arg(1))co_return finish(invalid);m.store(GuestAddress{call_arg(1)},32,size);co_return finish(0);}
        if(symbol=="GetTypeInfo"){
            if(!call_arg(1))co_return finish(invalid);auto& held=store_of.views.at(view);if(held.references==UINT32_MAX)failure(nomemory);
            ++held.references;store(call_arg(1),view);co_return finish(0);
        }
        if(symbol=="GetFieldNames"){
            // (pcNames, rgBstrNames)：rgBstrNames 為 NULL 時只回欄位數；否則填入不超過 *pcNames 個名稱並回寫實際數量。
            if(!call_arg(1))co_return finish(invalid);const auto total=static_cast<std::uint32_t>(type.variables.size());
            if(!call_arg(2)){m.store(GuestAddress{call_arg(1)},32,total);co_return finish(0);}
            const auto count=std::min(total,static_cast<std::uint32_t>(m.load(GuestAddress{call_arg(1)},32)));
            for(std::uint32_t i=0;i<count;++i)store(call_arg(2)+std::uint64_t{i}*width,bstr(type.variables[i].doc.name));
            m.store(GuestAddress{call_arg(1)},32,count);co_return finish(0);
        }
        if(symbol=="IsMatchingType"){
            // (IRecordInfo*)：回傳 BOOL。同一物件或 GUID 相同即相符；兩者都沒有 GUID 時（本引擎物件）改比型別名稱。
            const auto other=call_arg(1);if(!other)co_return finish(0);if(other==self)co_return finish(1);
            if(const auto peer=store_of.records.find(other);peer!=store_of.records.end()){
                const auto& them=described(peer->second.info);
                if(them.guid==typelib::Guid{} && type.guid==typelib::Guid{})co_return finish(folded(wide(them.doc.name))==folded(wide(type.doc.name))?1U:0U);
                co_return finish(them.guid==type.guid?1U:0U);
            }
            const auto guid=scratch.allocate(16);if(!guid)co_return finish(0);m.fill(GuestAddress{guid},0,16);
            if(static_cast<std::uint32_t>(co_await service_callback::call_value(method(other,6),{other,guid}))&0x80000000U)co_return finish(0);
            typelib::Guid value{};m.read(GuestAddress{guid},value);co_return finish(value==type.guid?1U:0U);
        }
        if(symbol=="RecordCreate"){
            // 傳回 PVOID：程序 heap 上已初始化（全 0）的記錄；失敗回 NULL。
            const auto record=allocate_heap(m,std::max<std::uint64_t>(size,1));if(!record)co_return finish(0);m.fill(GuestAddress{record},0,std::max<std::uint64_t>(size,1));co_return finish(record);
        }
        if(symbol=="RecordCreateCopy"){
            const auto source=call_arg(1),output=call_arg(2);if(!source || !output)co_return finish(invalid);store(output,0);
            const auto record=allocate_heap(m,std::max<std::uint64_t>(size,1));if(!record)co_return finish(nomemory);
            const auto slots=slots_of();m.move(GuestAddress{record},GuestAddress{source},size);
            const auto copied=co_await copy_slots(source,record,slots);
            if(copied){(void)co_await clear_slots(record,slots);(void)free_heap(m,record,s);co_return finish(copied);}
            store(output,record);co_return finish(0);
        }
        if(symbol=="RecordDestroy"){
            if(!call_arg(1))co_return finish(0);(void)co_await clear_slots(call_arg(1),slots_of());(void)free_heap(m,call_arg(1),s);co_return finish(0);
        }
        const bool no_copy=symbol.ends_with("NoCopy");
        if(symbol=="GetField" || symbol=="GetFieldNoCopy"){
            // (pvData, szFieldName, pvarField[, ppvDataCArray])：先 VariantClear(pvarField)。
            // GetField 回傳複本（巢狀記錄為 VT_RECORD 的新複本）；NoCopy 回傳 VT_BYREF 指向欄位本身（巢狀記錄為 VT_BYREF|VT_RECORD）。
            const auto data=call_arg(1),label=call_arg(2),variant=call_arg(3);if(!data || !label || !variant)co_return finish(invalid);
            const auto* field=field_of(label);if(!field)co_return finish(field_missing);
            const auto kind=field_kind(field->type,view,0);const auto at=data+field->instance_offset;
            (void)co_await service_callback::call_value(api("oleaut32.dll","VariantClear"),{variant});m.fill(GuestAddress{variant},0,variant_bytes);
            if(no_copy){
                if(call_arg(4))store(call_arg(4),0);
                if(kind.vt==36){const auto nested=create_record(kind.record);m.store(GuestAddress{variant},16,0x4024);store(variant+8,at);store(variant+8+width,nested);}
                else{m.store(GuestAddress{variant},16,static_cast<std::uint16_t>(kind.vt|0x4000U));store(variant+8,at);}
                co_return finish(0);
            }
            if(kind.vt==12)co_return finish(static_cast<std::uint32_t>(co_await service_callback::call_value(api("oleaut32.dll","VariantCopy"),{variant,at})));
            if(kind.vt==36){
                const auto nested=create_record(kind.record);const auto slot=scratch.allocate(width);if(!slot)failure(nomemory);store(slot,0);
                const auto hr=static_cast<std::uint32_t>(co_await service_callback::call_value(method(nested,17),{nested,at,slot})); // RecordCreateCopy
                if(hr&0x80000000U){(void)co_await service_callback::call_value(method(nested,2),{nested});co_return finish(hr);}
                m.store(GuestAddress{variant},16,36);store(variant+8,load(slot));store(variant+8+width,nested);co_return finish(0);
            }
            const auto reference=scratch.allocate(variant_bytes);if(!reference)failure(nomemory);m.fill(GuestAddress{reference},0,variant_bytes);
            m.store(GuestAddress{reference},16,static_cast<std::uint16_t>(kind.vt|0x4000U));store(reference+8,at);
            co_return finish(static_cast<std::uint32_t>(co_await service_callback::call_value(api("oleaut32.dll","VariantCopyInd"),{variant,reference})));
        }
        if(symbol=="PutField" || symbol=="PutFieldNoCopy"){
            // (wFlags, pvData, szFieldName, pvarField)：wFlags 為 INVOKE_PROPERTYPUT 或 INVOKE_PROPERTYPUTREF。
            // PutField 依欄位型別轉換（VariantChangeType）後存入複本；NoCopy 在型別相同時直接移交值的所有權。巢狀記錄需 VT_RECORD。
            const auto flags=static_cast<std::uint32_t>(call_arg(1));const auto data=call_arg(2),label=call_arg(3),variant=call_arg(4);
            if(!data || !label || !variant || (flags!=4 && flags!=8))co_return finish(invalid);
            const auto* field=field_of(label);if(!field)co_return finish(field_missing);
            const auto kind=field_kind(field->type,view,0);const auto at=data+field->instance_offset;const auto source_vt=static_cast<std::uint16_t>(m.load(GuestAddress{variant},16));
            if(kind.vt==12){
                if(!no_copy)co_return finish(static_cast<std::uint32_t>(co_await service_callback::call_value(api("oleaut32.dll","VariantCopy"),{at,variant})));
                (void)co_await service_callback::call_value(api("oleaut32.dll","VariantClear"),{at});m.move(GuestAddress{at},GuestAddress{variant},variant_bytes);co_return finish(0);
            }
            if(kind.vt==36){
                if((source_vt&0xfffU)!=36)co_return finish(mismatch);const auto record=load(variant+8);if(!record)co_return finish(invalid);
                const auto nested=create_record(kind.record);std::uint32_t hr=0;
                if(no_copy){
                    const auto nested_size=described(store_of.records.at(nested).info).size;
                    (void)co_await service_callback::call_value(method(nested,4),{nested,at}); // RecordClear
                    m.move(GuestAddress{at},GuestAddress{record},nested_size);
                }else hr=static_cast<std::uint32_t>(co_await service_callback::call_value(method(nested,5),{nested,record,at})); // RecordCopy
                (void)co_await service_callback::call_value(method(nested,2),{nested});co_return finish(hr);
            }
            if(no_copy && source_vt==kind.vt){(void)co_await release_value(at,kind.vt);place(variant,at,kind.vt);co_return finish(0);}
            const auto converted=scratch.allocate(variant_bytes);if(!converted)failure(nomemory);m.fill(GuestAddress{converted},0,variant_bytes);
            const auto hr=static_cast<std::uint32_t>(co_await service_callback::call_value(api("oleaut32.dll","VariantChangeType"),{converted,variant,0,kind.vt}));
            if(hr&0x80000000U)co_return finish(hr);
            (void)co_await release_value(at,kind.vt);place(converted,at,kind.vt);co_return finish(0);
        }
        co_return finish(notimpl);
    }catch(const typelib::Error& error){status=error.code;}
    catch(const MemoryFault&){status=pointer_error;}catch(const HostCallFault&){status=pointer_error;}catch(const std::bad_alloc&){status=nomemory;}
    co_return finish(returns_value?0U:status);
});
