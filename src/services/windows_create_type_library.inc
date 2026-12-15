// oleaut32 CreateTypeLib／CreateTypeLib2：ICreateTypeLib2 與 ICreateTypeInfo2（include 於 invoke_type_library 的 try 區塊，沿用其區域輔助
// 與 windows_type_library.cpp 匿名命名空間的函式）。
// - 編輯中的程式庫是 typelib::Library 模型（TypeLibraryBridge::Builder::data）。SaveAllChanges 對每個型別執行 LayOut，再以
//   type_library_write.hpp 寫成 MSFT 格式，先以本引擎的讀取器讀回確認才寫檔。CreateTypeLib（舊版建立介面）同樣寫 MSFT 格式。
// - QueryInterface：ICreateTypeLib／2 可取得 ITypeLib（本引擎既有的 internal-type-library 檢視，建立時一併建立），ICreateTypeInfo／2 可取得
//   ITypeInfo，反向亦可。檢視是模型的快照，模型修改後在下一次經檢視呼叫（以及 RegisterTypeLib、IRecordInfo、最後釋放建立物件）時
//   更新。限制：檢視與建立物件是不同的 COM 物件（IUnknown 身分
//   不同）；ITypeLib2／ITypeInfo2 不提供（與本引擎載入的型別庫相同）。
// - HREFTYPE：本程式庫的型別為建立順序×100（刪除後不重用），AddRefTypeInfo 匯入的外部型別從 0x80000001 起每次加 4；寫檔時依 MSFT 重新
//   編號。AddRefTypeInfo 接受本程式庫型別的 ITypeInfo（或 ICreateTypeInfo）與本引擎從檔案載入的型別庫的 ITypeInfo；記憶體中的型別庫
//   （CreateDispTypeInfo、其他未存檔的建立中程式庫）與客體自行實作的 ITypeInfo 回 E_INVALIDARG。
// - 雙重介面：TKIND_INTERFACE 加 TYPEFLAG_FDUAL 時轉成 TKIND_DISPATCH（雙重），介面函式保留 vtable 位移，ITypeInfo 依本引擎既有規則提供
//   分派與介面兩種檢視；同時加上 FOLEAUTOMATION 與 FDISPATCHABLE。沙盒沒有 stdole2.tlb：沒有基底的雙重介面與分派介面在 LayOut 時視為
//   繼承 IDispatch（vtable 從 7 個指標開始、識別碼層數 2），但不加入實作記錄。分派介面只支援單一基底（AddImplType 索引 0）。
// - LayOut：介面依基底 vtable 大小指定函式位移（AddFuncDesc 指定的 oVft 保留）；識別碼為 MEMBERID_NIL 的函式指定 0x60000000｜層數<<16｜索引、
//   變數指定 0x40000000｜索引；記錄、聯集依成員型別計算位移、大小與對齊（SetAlignment 為上限，預設 8）；別名取被別名型別的大小。檢查未定義
//   的使用者型別（TYPE_E_UNDEFINEDTYPE）、同一識別碼與呼叫種類重複（TYPE_E_DUPLICATEID）與基底或記錄循環（TYPE_E_CIRCULARTYPE）。
//   本程式庫內未 LayOut 的基底型別一併 LayOut。
// - SetSchema、SetMops、SetTypeIdldesc 保存在編輯狀態，不寫入檔案（MSFT 沒有對應欄位）。Invalidate（官方文件頁面已移除）清除 LayOut 的
//   計算結果（大小、vtable 大小、成員位移），下一次 LayOut 或 SaveAllChanges 重新計算。
// - 名稱以 UTF-8 保存（與本引擎讀取型別庫的方式一致）；識別碼名稱最多 255 位元組、說明字串最多 65535 位元組。
{
    constexpr WindowsGuid create_library_iid{6,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},create_library2_iid{0x0f,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},
        create_info_iid{5,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},create_info2_iid{0x0e,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},
        dispatch_iid{0,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    constexpr std::uint32_t wrong_kind=0x8002802aU,bad_module_kind=0x800288bdU,name_conflict=0x8002802dU,ambiguous_name=0x8002802cU,
        undefined_type=0x80028027U,duplicate_id=0x800288c6U,circular_type=0x80029c84U,invalid_state=0x80028029U,io_error=0x80028ca2U,
        size_too_big=0x800288c5U,unexpected=0x8000ffffU;
    using Builder=TypeLibraryBridge::Builder;
    const TypeLibraryHost view_host{
        [&](std::size_t size){if(runtime_.arena_next+size>1024U*1024U)failure(nomemory);return runtime_allocate(memory,{},size);},
        [&](const WindowsServiceDescriptor& d){return resolve(d.family,d.symbol).value;},
        [&](std::size_t size){return allocate_heap(memory,size);},[&](std::uint64_t at){(void)free_heap(memory,at,state);}};
    const auto ensure_tables=[&]{
        const auto make=[&](std::string_view family,std::uint64_t& target){
            if(target)return;std::vector<const WindowsServiceDescriptor*> entries;
            for(const auto& d:type_library_service_descriptors())if(d.family==family)entries.push_back(&d);
            const auto at=view_host.table_memory(entries.size()*unit);
            for(std::size_t i=0;i<entries.size();++i)memory.store(GuestAddress{at+i*unit},bits,view_host.entry(*entries[i]));
            target=at;};
        make("internal-create-type-library",bridge.builder_table);make("internal-create-type-info",bridge.builder_info_table);};
    // 檢視（ITypeLib／ITypeInfo）→ 所屬的建立中程式庫；模型同步到檢視（windows_type_library.cpp 的共用函式，RegisterTypeLib 與 IRecordInfo 也使用）。
    const auto builder_of=[&](std::uint64_t object){return type_library_builder(bridge,object);};
    const auto sync_views=[&](Builder& b,std::optional<std::size_t> removed){sync_type_library_builder(bridge,b,removed);};
    // OLE 字串（NUL 結尾）：NULL、超過 limit 個 UTF-8 位元組時回空值。
    const auto ole_text=[&](std::uint64_t pointer,std::size_t limit)->std::optional<std::string>{
        if(!pointer)return std::nullopt;const auto value=read_utf16_truncated(memory,GuestAddress{pointer},limit+1);
        if(value.size()>limit)return std::nullopt;auto converted=utf16_to_utf8_lossy(value);if(converted.size()>limit)return std::nullopt;return converted;};
    const auto ole_name=[&](std::uint64_t pointer)->std::optional<std::string>{auto value=ole_text(pointer,255);if(value && value->empty())return std::nullopt;return value;};
    // TYPEDESC（x86 8、x64 16 位元組）：lptdesc／lpadesc／hreftype 在 0、vt 在指標寬處；ARRAYDESC 的 cDims 在 2 個指標寬、邊界接在其後 4 位元組。
    const auto read_typedesc=[&](const auto& self,std::uint64_t at,unsigned depth)->typelib::Type{
        if(depth>64)failure(invalid);typelib::Type value;value.vartype=static_cast<std::uint16_t>(memory.load(GuestAddress{at+unit},16));
        const auto pointer=memory.load(GuestAddress{at},bits);
        if(value.vartype==26 || value.vartype==27){if(!pointer)failure(invalid);value.element=std::make_shared<typelib::Type>(self(self,pointer,depth+1));}
        else if(value.vartype==28){
            if(!pointer)failure(invalid);value.element=std::make_shared<typelib::Type>(self(self,pointer,depth+1));
            const auto dims=static_cast<std::uint16_t>(memory.load(GuestAddress{pointer+unit*2},16));if(!dims || dims>64)failure(invalid);
            for(unsigned i=0;i<dims;++i){
                const auto entry=pointer+unit*2+4+std::uint64_t{i}*8;
                value.bounds.push_back({static_cast<std::uint32_t>(memory.load(GuestAddress{entry},32)),static_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{entry+4},32)))});
            }
        }else if(value.vartype==29)value.reference=static_cast<std::uint32_t>(pointer);
        else if(value.vartype>31 || value.vartype==15)failure(invalid);
        return value;};
    // VARIANT（預設值、常數、自訂資料）：只接受 MSFT 可保存的純量與 BSTR。
    const auto read_constant=[&](std::uint64_t at)->typelib::Constant{
        typelib::Constant value;value.vartype=static_cast<std::uint16_t>(memory.load(GuestAddress{at},16));const auto data=GuestAddress{at+8};
        switch(value.vartype){
        case 0:case 1:break;
        case 16:case 17:value.bits=memory.load(data,16)&0xffU;break;
        case 2:case 11:case 18:value.bits=memory.load(data,16);break;
        case 3:case 4:case 10:case 19:case 22:case 23:case 25:value.bits=memory.load(data,32);break;
        case 5:case 6:case 7:case 20:case 21:value.bits=memory.load(data,64);break;
        case 8:{
            const auto string_at=memory.load(data,bits);
            if(string_at){
                const auto length=memory.load(GuestAddress{string_at-4},32);if(length>(1U<<24))failure(invalid);
                value.text=utf16_to_utf8_lossy(read_utf16_counted(memory,GuestAddress{string_at},static_cast<std::size_t>(length/2)));
            }
            break;
        }
        default:failure(invalid);
        }
        return value;};
    const auto set_custom=[&](std::vector<typelib::CustomData>& list,std::uint64_t guid_at,std::uint64_t variant_at)->std::uint32_t{
        if(!guid_at || !variant_at)return invalid;
        typelib::Guid key{};memory.read(GuestAddress{guid_at},key);const auto value=read_constant(variant_at);
        for(auto& item:list)if(item.guid==key){item.value=value;return 0;}
        if(list.size()>=4096)return nomemory;list.push_back({key,value});return 0;};
    const auto type_index=[&](const Builder& b,std::uint32_t reference)->std::optional<std::size_t>{
        for(std::size_t i=0;i<b.data->types.size();++i)if(b.data->types[i].reference==reference)return i;return std::nullopt;};
    const auto defined=[&](const Builder& b,std::uint32_t reference){
        return type_index(b,reference).has_value() || std::any_of(b.data->external_references.begin(),b.data->external_references.end(),[&](const auto& e){return e.reference==reference;});};
    const auto undefined_in=[&](const auto& self,const Builder& b,const typelib::Type& value,unsigned depth)->bool{
        if(depth>64)return true;if(value.vartype==29 && !defined(b,value.reference))return true;return value.element && self(self,b,*value.element,depth+1);};
    // LayOut：visiting 為遞迴中的型別（偵測循環），finished 為本輪已完成者。回傳 HRESULT。
    struct LayoutPass {std::set<std::size_t> visiting,finished;};
    const auto lay=[&](const auto& self,Builder& b,std::size_t position,LayoutPass& pass)->std::uint32_t{
        if(pass.finished.count(position))return 0;
        if(!pass.visiting.insert(position).second)return circular_type;
        b.dirty=true;
        auto& types=b.data->types;auto& t=types[position];auto& extra=b.types[t.reference];
        const std::uint32_t pointer_size=b.data->system==3?8U:4U;std::uint32_t status=0;
        // 型別的大小與自然對齊（記錄、聯集、別名成員）。
        const auto shape=[&](const auto& again,const typelib::Type& value,unsigned depth)->std::pair<std::uint64_t,std::uint32_t>{
            if(depth>64){status=circular_type;return {0,1};}
            switch(value.vartype){
            case 16:case 17:return {1,1};
            case 2:case 11:case 18:return {2,2};
            case 3:case 4:case 10:case 19:case 22:case 23:case 25:return {4,4};
            case 5:case 6:case 7:case 20:case 21:return {8,8};
            case 14:return {16,8};
            case 12:return {pointer_size==8?24U:16U,8};
            case 8:case 9:case 13:case 26:case 27:case 30:case 31:return {pointer_size,pointer_size};
            case 28:{
                if(!value.element)return {0,1};const auto element=again(again,*value.element,depth+1);std::uint64_t total=element.first;
                for(const auto& bound:value.bounds){total*=bound.count;if(total>0xffffffffU){status=size_too_big;return {0,1};}}
                return {total,element.second};
            }
            case 29:{
                if(const auto target=type_index(b,value.reference)){
                    const auto kind=types[*target].kind;
                    if(kind==0)return {4,4};
                    if(kind!=1 && kind!=6 && kind!=7)return {pointer_size,pointer_size};
                    if(const auto result=self(self,b,*target,pass)){status=result;return {0,1};}
                    return {types[*target].size,std::max<std::uint32_t>(1,types[*target].alignment)};
                }
                if(const auto e=b.externals.find(value.reference);e!=b.externals.end()){
                    if(e->second.kind==0)return {4,4};
                    if(e->second.kind!=1 && e->second.kind!=6 && e->second.kind!=7)return {pointer_size,pointer_size};
                    return {e->second.size,std::max<std::uint32_t>(1,e->second.alignment)};
                }
                status=undefined_type;return {0,1};
            }
            default:return {0,1};
            }
        };
        // 所有成員型別都必須已定義。
        for(const auto& f:t.functions){
            if(undefined_in(undefined_in,b,f.result,0))return undefined_type;
            for(const auto& p:f.parameters)if(undefined_in(undefined_in,b,p.type,0))return undefined_type;
        }
        for(const auto& v:t.variables)if(undefined_in(undefined_in,b,v.type,0))return undefined_type;
        if(t.alias && undefined_in(undefined_in,b,*t.alias,0))return undefined_type;
        for(const auto& impl:t.implementations)if(!defined(b,impl.reference))return undefined_type;
        const auto variable_ids=[&]{for(std::size_t i=0;i<t.variables.size();++i)if(t.variables[i].id==-1)t.variables[i].id=static_cast<std::int32_t>(0x40000000U|(i&0xffffU));};
        if(t.kind==3 || t.kind==4){
            const bool dual=t.kind==4 && (t.flags&0x40U),dispatch_only=t.kind==4 && !dual;
            std::uint32_t base_size=0,levels=0;bool dispatchable=t.guid==dispatch_iid;
            if(!t.implementations.empty()){
                const auto base=t.implementations.front().reference;
                if(const auto target=type_index(b,base)){
                    if(*target==position)return circular_type;
                    if(const auto result=self(self,b,*target,pass))return result;
                    const auto& bt=types[*target];if(bt.kind!=3 && bt.kind!=4)return wrong_kind;
                    const auto& base_extra=b.types[bt.reference];
                    base_size=bt.kind==4 && !(bt.flags&0x40U)?7*pointer_size:bt.vtable_size;levels=base_extra.levels+1;dispatchable=dispatchable || base_extra.dispatchable;
                }else{
                    const auto e=b.externals.find(base);if(e==b.externals.end())return undefined_type;
                    if(e->second.kind!=3 && e->second.kind!=4)return wrong_kind;
                    base_size=e->second.vtable_size;levels=e->second.levels+1;dispatchable=dispatchable || e->second.dispatchable;
                }
            }else if(t.kind==4){base_size=7*pointer_size;levels=2;dispatchable=true;}
            if(dispatch_only){
                t.vtable_size=static_cast<std::uint16_t>(7*pointer_size);
                for(auto& f:t.functions){f.kind=4;f.vtable_offset=0;}
            }else{
                std::set<std::uint32_t> used;std::uint32_t next=base_size;
                for(auto& f:t.functions){
                    const std::uint32_t offset=f.vtable_offset;
                    const bool keep=offset>=base_size && offset%pointer_size==0 && !used.count(offset) && (offset!=0 || base_size==0);
                    if(!keep){while(used.count(next))next+=pointer_size;f.vtable_offset=static_cast<std::uint16_t>(std::min<std::uint32_t>(next,0xffff));}
                    if(std::uint32_t{f.vtable_offset}+pointer_size>0xffffU)return size_too_big;
                    used.insert(f.vtable_offset);next=std::max(next,std::uint32_t{f.vtable_offset}+pointer_size);
                }
                if(next>0xffffU)return size_too_big;
                t.vtable_size=static_cast<std::uint16_t>(std::max(next,base_size));
            }
            if(t.functions.size()>0xffff || levels>0xfff)return size_too_big;
            for(std::size_t i=0;i<t.functions.size();++i)if(t.functions[i].id==-1)t.functions[i].id=static_cast<std::int32_t>(0x60000000U|(levels<<16)|static_cast<std::uint32_t>(i));
            variable_ids();
            for(std::size_t i=0;i<t.functions.size();++i)for(std::size_t j=i+1;j<t.functions.size();++j)
                if(t.functions[i].id==t.functions[j].id && (t.functions[i].invocation&t.functions[j].invocation))return duplicate_id;
            if(dispatchable)t.flags|=0x1000U;
            t.size=pointer_size;t.alignment=static_cast<std::uint16_t>(pointer_size);extra.levels=levels;extra.dispatchable=dispatchable;
        }else if(t.kind==1 || t.kind==7){
            const std::uint32_t cap=std::max<std::uint32_t>(1,extra.alignment);std::uint64_t offset=0,largest=0;std::uint32_t alignment=1;
            for(auto& v:t.variables){
                if(v.kind!=0)continue;
                const auto [size,natural]=shape(shape,v.type,0);if(status)return status;
                const auto align=std::max<std::uint32_t>(1,std::min(natural,cap));alignment=std::max(alignment,align);
                if(t.kind==7){v.instance_offset=0;largest=std::max(largest,size);}
                else{offset=(offset+align-1)/align*align;if(offset>0xffffffffU)return size_too_big;v.instance_offset=static_cast<std::uint32_t>(offset);offset+=size;}
            }
            std::uint64_t total=t.kind==7?largest:offset;total=(total+alignment-1)/alignment*alignment;if(total>0xffffffffU)return size_too_big;
            t.size=static_cast<std::uint32_t>(total);t.alignment=static_cast<std::uint16_t>(std::min<std::uint32_t>(alignment,31));variable_ids();
        }else if(t.kind==0){t.size=4;t.alignment=4;variable_ids();}
        else if(t.kind==6){
            if(!t.alias)return invalid_state;
            const auto [size,natural]=shape(shape,*t.alias,0);if(status)return status;if(size>0xffffffffU)return size_too_big;
            t.size=static_cast<std::uint32_t>(size);t.alignment=static_cast<std::uint16_t>(std::min<std::uint32_t>(natural,31));
        }else if(t.kind==2){
            t.size=2;t.alignment=1;variable_ids();
            for(std::size_t i=0;i<t.functions.size();++i)if(t.functions[i].id==-1)t.functions[i].id=static_cast<std::int32_t>(0x60000000U|(i&0xffffU));
        }else{t.size=pointer_size;t.alignment=static_cast<std::uint16_t>(pointer_size);}
        pass.visiting.erase(position);pass.finished.insert(position);b.dirty=true;return 0;
    };
    const auto new_handle=[&](std::uint64_t builder_address,std::uint32_t reference,std::uint64_t held_view)->std::uint64_t{
        ensure_tables();
        if(bridge.builder_infos.size()>=65536)failure(nomemory);
        auto& b=bridge.builders.at(builder_address);if(b.references==UINT32_MAX)failure(nomemory);
        const auto object=allocate_heap(memory,unit);if(!object)failure(nomemory);
        try{put(object,bridge.builder_info_table);bridge.builder_infos.emplace(object,TypeLibraryBridge::BuilderInfo{builder_address,reference,1,held_view});}
        catch(...){(void)free_heap(memory,object,state);throw;}
        ++b.references;return object;
    };
    const auto release_builder=[&](std::uint64_t address)->std::uint32_t{
        const auto found=bridge.builders.find(address);if(found==bridge.builders.end())return 0;
        if(--found->second.references)return found->second.references;
        try{sync_views(found->second,std::nullopt);}catch(const std::bad_alloc&){}
        const auto held=found->second.view;bridge.builders.erase(found);(void)free_heap(memory,address,state);
        if(held)(void)release_type_library(state,memory,held);return 0;
    };
    const auto release_handle=[&](std::uint64_t object)->std::uint32_t{
        const auto found=bridge.builder_infos.find(object);if(found==bridge.builder_infos.end())return 0;
        if(--found->second.references)return found->second.references;
        const auto owner=found->second.builder;const auto held=found->second.view;
        bridge.builder_infos.erase(found);(void)free_heap(memory,object,state);
        if(held)(void)release_type_library(state,memory,held);
        (void)release_builder(owner);return 0;
    };

    // 經 ITypeLib／ITypeInfo 檢視的呼叫：先同步模型；QueryInterface 可回到建立介面。
    if(service.family=="internal-type-library" || service.family=="internal-type-info" || service.family=="internal-type-compiler"){
        std::uint64_t object=arg(0);
        if(service.family=="internal-type-compiler"){const auto c=bridge.compilers.find(object);object=c==bridge.compilers.end()?0:c->second.owner;}
        const auto [owner_address,owner]=builder_of(object);
        if(owner && name!="AddRef" && name!="Release"){
            sync_views(*owner,std::nullopt);
            if(name=="QueryInterface" && service.family!="internal-type-compiler" && arg(1) && arg(2)){
                WindowsGuid iid{};memory.read(GuestAddress{arg(1)},iid);
                if(service.family=="internal-type-library" && (iid==create_library_iid || iid==create_library2_iid)){
                    output(arg(2),unit);if(owner->references==UINT32_MAX)return done(nomemory);++owner->references;put(arg(2),owner_address);return done(0);
                }
                if(service.family=="internal-type-info" && (iid==create_info_iid || iid==create_info2_iid)){
                    output(arg(2),unit);
                    for(auto& [handle,h]:bridge.builder_infos)if(h.view==arg(0)){if(h.references==UINT32_MAX)return done(nomemory);++h.references;put(arg(2),handle);return done(0);}
                    // 經 ITypeLib::GetTypeInfo 等取得的檢視：建立一個持有它的 ICreateTypeInfo。
                    auto& v=bridge.views.at(arg(0));const auto position=static_cast<std::size_t>(v.index);
                    if(position>=owner->data->types.size() || v.references==UINT32_MAX)return done(nointerface);
                    const auto handle=new_handle(owner_address,owner->data->types[position].reference,arg(0));++v.references;
                    put(arg(2),handle);return done(0);
                }
            }
        }
    }
    if(service.family=="oleaut32.dll" && (name=="CreateTypeLib" || name=="CreateTypeLib2")){
        // (SYSKIND syskind, LPCOLESTR szFile, ICreateTypeLib(2)** ppctlib)：檔案在 SaveAllChanges 時建立。
        if(!arg(2))return done(invalid);output(arg(2),unit);put(arg(2),0);
        const auto syskind=static_cast<std::uint32_t>(arg(0));if(!arg(1))return done(invalid);
        const auto file=read_utf16_truncated(memory,GuestAddress{arg(1)},32768);
        if(syskind>3 || file.empty() || file.size()>32767)return done(invalid);
        ensure_tables();if(bridge.builders.size()>=4096)return done(nomemory);
        auto data=std::make_shared<typelib::Library>();data->system=static_cast<std::uint16_t>(syskind);data->dispatch_reference=UINT32_MAX;
        const auto library_view=adopt_type_library(bridge,memory,unit,view_host,std::make_shared<const typelib::Library>(*data),"*CreateTypeLib",{});
        const auto object=allocate_heap(memory,unit);if(!object){(void)release_type_library(state,memory,library_view);return done(nomemory);}
        try{put(object,bridge.builder_table);Builder b;b.data=std::move(data);b.file=file;b.view=library_view;bridge.builders.emplace(object,std::move(b));}
        catch(...){(void)free_heap(memory,object,state);(void)release_type_library(state,memory,library_view);throw;}
        put(arg(2),object);return done(0);
    }
    if(service.family=="internal-create-type-library"){
        const auto found=bridge.builders.find(arg(0));if(found==bridge.builders.end())return done(name=="AddRef" || name=="Release"?0U:unexpected);
        auto& b=found->second;auto& model=*b.data;
        if(name=="QueryInterface"){
            output(arg(2),unit);put(arg(2),0);if(!arg(1))return done(pointer_error);WindowsGuid iid{};memory.read(GuestAddress{arg(1)},iid);
            if(iid==unknown_iid || iid==create_library_iid || iid==create_library2_iid){if(b.references==UINT32_MAX)return done(nomemory);++b.references;put(arg(2),arg(0));return done(0);}
            if(iid==library_iid){
                sync_views(b,std::nullopt);auto& v=bridge.views.at(b.view);if(v.references==UINT32_MAX)return done(nomemory);++v.references;put(arg(2),b.view);return done(0);
            }
            return done(nointerface);
        }
        if(name=="AddRef"){if(b.references==UINT32_MAX)return done(nomemory);return done(++b.references);}
        if(name=="Release")return done(release_builder(arg(0)));
        if(name=="CreateTypeInfo"){
            // (LPOLESTR szName, TYPEKIND tkind, ICreateTypeInfo** ppCTInfo)
            output(arg(3),unit);put(arg(3),0);
            const auto label=ole_name(arg(1));if(!label)return done(invalid);
            const auto kind=static_cast<std::uint32_t>(arg(2));if(kind>7)return done(wrong_kind);
            for(const auto& t:model.types)if(matches(t.doc.name,wide(*label)))return done(name_conflict);
            if(model.types.size()>=0xffff || b.next_reference>0x7fffff00U)return done(nomemory);
            const std::uint16_t pointer_size=model.system==3?8:4;
            typelib::TypeInfo t;t.kind=static_cast<std::uint16_t>(kind);t.doc.name=*label;t.reference=b.next_reference;
            t.size=kind==0?4U:kind==3 || kind==4 || kind==5?pointer_size:0U;t.alignment=kind==0?4:kind==3 || kind==4 || kind==5?pointer_size:1;
            if(kind==4)t.vtable_size=static_cast<std::uint16_t>(7*pointer_size);
            model.types.push_back(std::move(t));
            std::uint64_t handle{};
            try{
                b.types[b.next_reference]=TypeLibraryBridge::BuilderType{};b.types[b.next_reference].original_kind=static_cast<std::uint16_t>(kind);
                handle=new_handle(arg(0),b.next_reference,0);
            }catch(...){b.types.erase(model.types.back().reference);model.types.pop_back();throw;}
            b.next_reference+=100;b.dirty=true;put(arg(3),handle);return done(0);
        }
        if(name=="SetName" || name=="SetDocString" || name=="SetHelpFileName" || name=="SetHelpStringDll"){
            const bool identifier=name=="SetName";const auto value=identifier?ole_name(arg(1)):ole_text(arg(1),0xffff);if(!value)return done(invalid);
            if(identifier)model.doc.name=*value;else if(name=="SetDocString")model.doc.help=*value;else if(name=="SetHelpFileName")model.help_file=*value;else model.help_dll=*value;
            b.dirty=true;return done(0);
        }
        if(name=="SetVersion"){model.major=static_cast<std::uint16_t>(arg(1));model.minor=static_cast<std::uint16_t>(arg(2));b.dirty=true;return done(0);}
        if(name=="SetGuid"){if(!arg(1))return done(invalid);memory.read(GuestAddress{arg(1)},model.guid);b.dirty=true;return done(0);}
        if(name=="SetHelpContext"){model.doc.context=static_cast<std::uint32_t>(arg(1));b.dirty=true;return done(0);}
        if(name=="SetHelpStringContext"){model.doc.string_context=static_cast<std::uint32_t>(arg(1));b.dirty=true;return done(0);}
        if(name=="SetLcid"){model.lcid=model.locale=static_cast<std::uint32_t>(arg(1));b.dirty=true;return done(0);}
        if(name=="SetLibFlags"){
            // LIBFLAGS：FRESTRICTED 1、FCONTROL 2、FHIDDEN 4、FHASDISKIMAGE 8。
            const auto flags=static_cast<std::uint32_t>(arg(1));if(flags&~0xfU)return done(invalid);model.flags=static_cast<std::uint16_t>(flags);b.dirty=true;return done(0);
        }
        if(name=="SetCustData"){const auto status=set_custom(model.custom,arg(1),arg(2));if(!status)b.dirty=true;return done(status);}
        if(name=="DeleteTypeInfo"){
            // 型別的 ITypeInfo 檢視改掛在一份獨立的程式庫快照上（仍可使用，不再隨模型更新）；ICreateTypeInfo 之後回 TYPE_E_ELEMENTNOTFOUND。
            const auto label=ole_name(arg(1));if(!label)return done(invalid);
            const auto target=std::find_if(model.types.begin(),model.types.end(),[&](const auto& t){return matches(t.doc.name,wide(*label));});
            if(target==model.types.end())return done(invalid);
            const auto position=static_cast<std::size_t>(target-model.types.begin());const auto reference=target->reference;
            sync_views(b,std::nullopt);
            std::vector<std::uint64_t> moving;for(const auto& [pointer,v]:bridge.views)if(v.library==b.view && v.index==static_cast<std::int32_t>(position) && pointer!=b.view)moving.push_back(pointer);
            std::vector<std::uint64_t> parents;
            try{for(std::size_t i=0;i<moving.size();++i)parents.push_back(adopt_type_library(bridge,memory,unit,view_host,bridge.views.at(b.view).data,"*CreateTypeLib",{}));}
            catch(...){for(const auto parent:parents)(void)release_type_library(state,memory,parent);throw;}
            for(std::size_t i=0;i<moving.size();++i){--bridge.views.at(b.view).references;bridge.views.at(moving[i]).library=parents[i];}
            model.types.erase(target);b.types.erase(reference);b.dirty=true;sync_views(b,position);return done(0);
        }
        if(name=="SaveAllChanges"){
            LayoutPass pass;
            for(std::size_t i=0;i<model.types.size();++i)if(const auto status=lay(lay,b,i,pass))return done(status);
            std::vector<std::uint8_t> bytes;
            try{bytes=typelib::write(model);(void)typelib::read(bytes);}catch(const typelib::Error&){return done(invalid_state);}
            std::string path;try{path=utf16_to_utf8(b.file);}catch(const std::invalid_argument&){return done(io_error);}
            auto opened=filesystem_.open_host(path,0xc0000000U,2,0x80,0);if(opened.error || !opened.file)return done(io_error);
            for(std::size_t at=0;at<bytes.size();){
                const auto written=opened.file->write(std::span<const std::uint8_t>(bytes).subspan(at),at);
                if(written.error || !written.bytes || written.bytes>bytes.size()-at)return done(io_error);at+=static_cast<std::size_t>(written.bytes);
            }
            if(opened.file->truncate(bytes.size()) || opened.file->flush())return done(io_error);
            return done(0);
        }
        return done(notimpl);
    }
    if(service.family=="internal-create-type-info"){
        const auto hf=bridge.builder_infos.find(arg(0));if(hf==bridge.builder_infos.end())return done(name=="AddRef" || name=="Release"?0U:unexpected);
        auto& h=hf->second;
        if(name=="AddRef"){if(h.references==UINT32_MAX)return done(nomemory);return done(++h.references);}
        if(name=="Release")return done(release_handle(arg(0)));
        const auto owner_address=h.builder;auto& b=bridge.builders.at(owner_address);auto& model=*b.data;
        const auto position=type_index(b,h.reference);
        if(name=="QueryInterface"){
            output(arg(2),unit);put(arg(2),0);if(!arg(1))return done(pointer_error);WindowsGuid iid{};memory.read(GuestAddress{arg(1)},iid);
            if(iid==unknown_iid || iid==create_info_iid || iid==create_info2_iid){if(h.references==UINT32_MAX)return done(nomemory);++h.references;put(arg(2),arg(0));return done(0);}
            if(iid!=info_iid || !position)return done(nointerface);
            sync_views(b,std::nullopt);
            if(!h.view)h.view=type_library_info(memory,b.view,static_cast<std::uint32_t>(*position));
            auto& v=bridge.views.at(h.view);if(v.references==UINT32_MAX)return done(nomemory);++v.references;put(arg(2),h.view);return done(0);
        }
        if(!position)return done(element_missing);
        auto& t=model.types[*position];auto& extra=b.types[t.reference];
        const auto changed=[&](std::uint32_t status){if(!status)b.dirty=true;return done(status);};
        const auto function_at=[&](std::uint64_t value)->typelib::Function*{const auto i=static_cast<std::uint32_t>(value);return i<t.functions.size()?&t.functions[i]:nullptr;};
        const auto variable_at=[&](std::uint64_t value)->typelib::Variable*{const auto i=static_cast<std::uint32_t>(value);return i<t.variables.size()?&t.variables[i]:nullptr;};
        // 屬性的所有存取函式：官方文件以名稱識別同一屬性的 get／put／putref；尚未命名時以明確指定的識別碼判定（MEMBERID_NIL 不算），
        // 兩者都沒有時只有自己。一般函式只有自己。
        const auto accessors=[&](typelib::Function& f){
            std::vector<typelib::Function*> all;
            if(f.invocation&14U){
                const auto query=wide(f.doc.name);
                for(auto& g:t.functions)if((g.invocation&14U) && (&g==&f || (!f.doc.name.empty()?matches(g.doc.name,query):f.id!=-1 && g.id==f.id)))all.push_back(&g);
            }
            if(all.empty())all.push_back(&f);return all;};
        if(name=="SetGuid"){if(!arg(1))return done(invalid);memory.read(GuestAddress{arg(1)},t.guid);return changed(0);}
        if(name=="SetTypeFlags"){
            // TYPEFLAGS 0x0001～0x4000。FDUAL 只適用介面與分派介面：介面轉成雙重（TKIND_DISPATCH），清除時回到原本的介面。
            auto flags=static_cast<std::uint32_t>(arg(1));if(flags&~0x7fffU)return done(invalid);
            if(flags&0x40U){
                if(t.kind!=3 && t.kind!=4)return done(wrong_kind);
                flags|=0x1100U;if(t.kind==3)t.kind=4;
            }else if(t.kind==4 && extra.original_kind==3)t.kind=3;
            t.flags=static_cast<std::uint16_t>(flags);return changed(0);
        }
        if(name=="SetDocString"){const auto value=ole_text(arg(1),0xffff);if(!value)return done(invalid);t.doc.help=*value;return changed(0);}
        if(name=="SetHelpContext"){t.doc.context=static_cast<std::uint32_t>(arg(1));return changed(0);}
        if(name=="SetHelpStringContext"){t.doc.string_context=static_cast<std::uint32_t>(arg(1));return changed(0);}
        if(name=="SetVersion"){t.major=static_cast<std::uint16_t>(arg(1));t.minor=static_cast<std::uint16_t>(arg(2));return changed(0);}
        if(name=="SetName"){
            const auto label=ole_name(arg(1));if(!label)return done(invalid);
            for(const auto& other:model.types)if(&other!=&t && matches(other.doc.name,wide(*label)))return done(name_conflict);
            t.doc.name=*label;return changed(0);
        }
        if(name=="SetAlignment"){const auto value=static_cast<std::uint16_t>(arg(1));extra.alignment=value?value:65536U;return changed(0);} // 0 表示 64K、1 表示不對齊
        if(name=="SetSchema"){const auto value=arg(1)?ole_text(arg(1),0xffff):std::optional<std::string>{std::string{}};if(!value)return done(invalid);extra.schema=*value;return done(0);}
        if(name=="SetTypeIdldesc"){if(!arg(1))return done(invalid);extra.idl_flags=static_cast<std::uint16_t>(memory.load(GuestAddress{arg(1)+unit},16));return done(0);}
        if(name=="SetMops"){
            // (index（-1 為型別本身）, BSTR bstrMops)
            const auto i=static_cast<std::uint32_t>(arg(1));if(i!=UINT32_MAX && i>=t.functions.size())return done(element_missing);
            const auto value=arg(2)?ole_text(arg(2),0xffff):std::optional<std::string>{std::string{}};if(!value)return done(invalid);
            extra.mops[i]=*value;return done(0);
        }
        if(name=="Invalidate"){
            t.vtable_size=t.kind==4 && !(t.flags&0x40U)?t.vtable_size:0;if(t.kind==1 || t.kind==7 || t.kind==6)t.size=0;
            for(auto& v:t.variables)if(v.kind==0)v.instance_offset=0;
            return changed(0);
        }
        if(name=="LayOut"){LayoutPass pass;return done(lay(lay,b,*position,pass));}
        if(name=="AddRefTypeInfo"){
            // (ITypeInfo* pTInfo, HREFTYPE* phRefType)
            if(!arg(1) || !arg(2))return done(invalid);memory.check(GuestAddress{arg(2)},4,Access::Write);
            const auto source=arg(1);
            if(const auto other=bridge.builder_infos.find(source);other!=bridge.builder_infos.end()){
                if(other->second.builder!=owner_address || !type_index(b,other->second.reference))return done(invalid);
                memory.store(GuestAddress{arg(2)},32,other->second.reference);return done(0);
            }
            const auto v=bridge.views.find(source);if(v==bridge.views.end() || v->second.index<0)return done(invalid);
            const auto source_index=static_cast<std::size_t>(v->second.index);
            if(v->second.library==b.view){
                sync_views(b,std::nullopt);if(source_index>=model.types.size())return done(invalid);
                memory.store(GuestAddress{arg(2)},32,model.types[source_index].reference);return done(0);
            }
            const auto& parent=bridge.views.at(v->second.library);if(parent.path.empty() || parent.path.front()=='*')return done(invalid);
            const auto& source_library=*v->second.data;if(source_index>=source_library.types.size())return done(invalid);
            const auto& st=source_library.types[source_index];
            auto imported=std::find_if(model.imports.begin(),model.imports.end(),[&](const auto& item){
                return item.guid==source_library.guid && item.major==source_library.major && item.minor==source_library.minor && item.lcid==source_library.lcid;});
            std::uint32_t import_index{};
            if(imported==model.imports.end()){
                if(model.imports.size()>=4096 || parent.path.size()>0x3fff)return done(nomemory);
                typelib::Import item;item.guid=source_library.guid;item.lcid=source_library.lcid;item.major=source_library.major;item.minor=source_library.minor;
                item.file=parent.path;std::replace(item.file.begin(),item.file.end(),'/','\\'); // 載入索引鍵（c:/dir/x.tlb）改成 Windows 路徑
                import_index=static_cast<std::uint32_t>(model.imports.size());model.imports.push_back(std::move(item));
            }else import_index=static_cast<std::uint32_t>(imported-model.imports.begin());
            const bool has_guid=std::any_of(st.guid.begin(),st.guid.end(),[](auto byte){return byte!=0;});
            const auto prior=std::find_if(model.external_references.begin(),model.external_references.end(),[&](const auto& e){
                return e.import_index==import_index && (has_guid?e.guid==st.guid:!e.guid && e.type_index==source_index);});
            std::uint32_t reference{};
            if(prior!=model.external_references.end())reference=prior->reference;
            else{
                if(model.external_references.size()>=0xffff || b.next_external>=0xfffffff0U)return done(nomemory);
                reference=b.next_external;b.next_external+=4;
                typelib::ExternalReference entry;entry.reference=reference;entry.import_index=import_index;entry.type_index=static_cast<std::uint32_t>(source_index);
                entry.kind=static_cast<std::uint8_t>(st.kind);if(has_guid)entry.guid=st.guid;model.external_references.push_back(entry);
            }
            // LayOut 需要的外部型別資訊：大小、對齊、vtable 大小與繼承層數。基底在其他程式庫時依 GetRefTypeInfo 的規則載入後繼續（最多 64 層）；
            // 外部參考指向 IDispatch／IUnknown 時直接以已知層數結束（沙盒不一定有 stdole2.tlb）。分派介面、雙重介面與已標 FDISPATCHABLE 者可分派。
            TypeLibraryBridge::ExternalType info;info.kind=st.kind;info.size=st.size;info.alignment=st.alignment;
            info.vtable_size=st.kind==4 && !(st.flags&0x40U)?static_cast<std::uint16_t>(7*(model.system==3?8:4)):st.vtable_size;
            const auto dispatching=[&](const typelib::TypeInfo& type){return type.guid==dispatch_iid || (type.flags&0x1000U) || type.kind==4;};
            info.dispatchable=dispatching(st);
            {
                ReferenceLeases chain{{},[&](std::uint64_t owner){(void)release_type_library(state,memory,owner);}};
                std::uint64_t holder=source;const typelib::Library* walking=&source_library;const typelib::TypeInfo* current=&st;
                while(current && !current->implementations.empty() && info.levels<64){
                    ++info.levels;const auto base=current->implementations.front().reference;
                    const typelib::TypeInfo* next=by_reference(*walking,base);
                    if(!next){
                        const auto e=std::find_if(walking->external_references.begin(),walking->external_references.end(),[&](const auto& r){return r.reference==base;});
                        if(e==walking->external_references.end())break;
                        if(e->guid==dispatch_iid){++info.levels;info.dispatchable=true;break;} // IDispatch : IUnknown
                        if(e->guid==unknown_iid)break;
                        std::uint64_t loaded{};
                        try{loaded=reference_type_library(state,memory,holder,base);}catch(const typelib::Error&){break;}
                        try{chain.owners.push_back(loaded);}catch(...){(void)release_type_library(state,memory,loaded);throw;}
                        const auto& found_view=bridge.views.at(loaded);
                        if(found_view.index<0 || static_cast<std::size_t>(found_view.index)>=found_view.data->types.size())break;
                        walking=found_view.data.get();next=&walking->types[static_cast<std::size_t>(found_view.index)];holder=loaded;
                    }
                    if(dispatching(*next))info.dispatchable=true;
                    current=next;
                }
            }
            b.externals[reference]=info;
            if(st.guid==dispatch_iid)model.dispatch_reference=reference;
            memory.store(GuestAddress{arg(2)},32,reference);return changed(0);
        }
        if(name=="AddFuncDesc"){
            // (UINT index, FUNCDESC* pFuncDesc)：FUNCDESC 欄位位移見 type_library_guest.cpp 的 function_description。
            if(!arg(2))return done(invalid);
            const auto at=static_cast<std::uint32_t>(arg(1));if(at>t.functions.size())return done(element_missing);
            if(t.kind!=2 && t.kind!=3 && t.kind!=4)return done(bad_module_kind);
            if(t.functions.size()>=0xffff)return done(size_too_big);
            const auto fd=arg(2);const auto field=[&](unsigned x86,unsigned x64){return GuestAddress{fd+(unit==4?x86:x64)};};
            typelib::Function f;f.id=t.kind==3 || t.kind==4?static_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{fd},32))):-1; // TKIND_MODULE 忽略 memid
            const auto parameters=memory.load(field(8,16),bits);
            const auto funckind=static_cast<std::uint32_t>(memory.load(field(12,24),32)),invkind=static_cast<std::uint32_t>(memory.load(field(16,28),32)),
                callconv=static_cast<std::uint32_t>(memory.load(field(20,32),32));
            const auto count=static_cast<std::int16_t>(memory.load(field(24,36),16)),optional_count=static_cast<std::int16_t>(memory.load(field(26,38),16)),
                vtable=static_cast<std::int16_t>(memory.load(field(28,40),16));
            if(funckind>4 || !invkind || invkind>8 || (invkind&(invkind-1)) || callconv>8 || count<0 || optional_count<-1 || optional_count>count || (count && !parameters))return done(invalid);
            const bool dispatch_only=t.kind==4 && !(t.flags&0x40U);
            if((t.kind==2)!=(funckind==3) || (t.kind==3 && funckind==4))return done(bad_module_kind);
            f.kind=static_cast<std::uint16_t>(dispatch_only?4U:funckind);f.invocation=static_cast<std::uint16_t>(invkind);f.calling_convention=static_cast<std::uint16_t>(callconv);
            f.optional_parameters=optional_count;f.flags=static_cast<std::uint16_t>(memory.load(field(48,80),16));
            if(t.kind!=2 && !dispatch_only && vtable!=0 && vtable!=-1){
                const auto pointer_size=model.system==3?8:4;if(vtable<0 || vtable%pointer_size)return done(invalid);f.vtable_offset=static_cast<std::uint16_t>(vtable);
            }
            f.result=read_typedesc(read_typedesc,fd+(unit==4?32U:48U),0);
            for(std::int16_t i=0;i<count;++i){
                const auto entry=parameters+std::uint64_t(static_cast<std::uint16_t>(i))*unit*4;typelib::Parameter p;
                p.type=read_typedesc(read_typedesc,entry,0);p.flags=static_cast<std::uint16_t>(memory.load(GuestAddress{entry+unit*3},16));
                if(p.flags&~0x7fU)return done(invalid);
                if(p.flags&0x20U){const auto ext=memory.load(GuestAddress{entry+unit*2},bits);if(!ext)return done(invalid);p.default_value=read_constant(ext+8);}
                f.parameters.push_back(std::move(p));
            }
            if(f.id!=-1)for(const auto& g:t.functions)if(g.id==f.id && (g.invocation&f.invocation))return done(duplicate_id);
            t.functions.insert(t.functions.begin()+at,std::move(f));return changed(0);
        }
        if(name=="AddVarDesc"){
            // (UINT index, VARDESC* pVarDesc)：識別碼只有分派介面採用，oInst 由 LayOut 指定。
            if(!arg(2))return done(invalid);
            const auto at=static_cast<std::uint32_t>(arg(1));if(at>t.variables.size())return done(element_missing);
            if(t.kind!=0 && t.kind!=1 && t.kind!=2 && t.kind!=4 && t.kind!=7)return done(bad_module_kind);
            if(t.variables.size()>=0xffff)return done(size_too_big);
            const auto vd=arg(2);typelib::Variable v;
            v.id=t.kind==4?static_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{vd},32))):-1;
            const auto varkind=static_cast<std::uint32_t>(memory.load(GuestAddress{vd+(unit==4?32U:60U)},32));if(varkind>3)return done(invalid);
            if((t.kind==0 && varkind!=2) || ((t.kind==1 || t.kind==7) && varkind!=0) || (t.kind==2 && varkind!=1 && varkind!=2) || (t.kind==4 && varkind!=3))return done(bad_module_kind);
            v.kind=static_cast<std::uint16_t>(varkind);v.flags=static_cast<std::uint16_t>(memory.load(GuestAddress{vd+(unit==4?28U:56U)},16));
            v.type=read_typedesc(read_typedesc,vd+(unit==4?12U:24U),0);
            if(varkind==2){const auto value=memory.load(GuestAddress{vd+(unit==4?8U:16U)},bits);if(!value)return done(invalid);v.value=read_constant(value);}
            t.variables.insert(t.variables.begin()+at,std::move(v));return changed(0);
        }
        if(name=="AddImplType"){
            // (UINT index, HREFTYPE hRefType)：coclass 可有多個；介面與分派介面只有基底（索引 0）。
            const auto at=static_cast<std::uint32_t>(arg(1));const auto reference=static_cast<std::uint32_t>(arg(2));
            if(t.kind!=3 && t.kind!=4 && t.kind!=5)return done(wrong_kind);
            if(!defined(b,reference) || reference==t.reference)return done(invalid);
            if(t.kind==5){
                if(at>t.implementations.size())return done(element_missing);if(t.implementations.size()>=0xffff)return done(size_too_big);
                t.implementations.insert(t.implementations.begin()+at,typelib::Implementation{reference,0,{}});return changed(0);
            }
            if(at!=0 || !t.implementations.empty())return done(invalid);
            t.implementations.push_back({reference,0,{}});return changed(0);
        }
        if(name=="SetImplTypeFlags"){
            // IMPLTYPEFLAGS：FDEFAULT 1、FSOURCE 2、FRESTRICTED 4、FDEFAULTVTABLE 8。
            if(t.kind!=5)return done(bad_module_kind);const auto at=static_cast<std::uint32_t>(arg(1));if(at>=t.implementations.size())return done(element_missing);
            const auto flags=static_cast<std::uint32_t>(arg(2));if(flags&~0xfU)return done(invalid);t.implementations[at].flags=flags;return changed(0);
        }
        if(name=="SetFuncAndParamNames"){
            // (UINT index, LPOLESTR* rgszNames, UINT cNames)：第一個為函式名稱；put／putref 的最後一個參數可不具名。
            auto* f=function_at(arg(1));if(!f)return done(element_missing);
            const auto count=static_cast<std::uint32_t>(arg(3));const auto expected=f->parameters.size()+1;
            if(!arg(2) || !count || (count!=expected && !((f->invocation&12U) && count+1==expected)))return done(invalid);
            std::vector<std::string> labels;
            for(std::uint32_t i=0;i<count;++i){const auto label=ole_name(memory.load(GuestAddress{arg(2)+std::uint64_t{i}*unit},bits));if(!label)return done(invalid);labels.push_back(*label);}
            const auto query=wide(labels.front());
            for(const auto& g:t.functions)if(&g!=f && matches(g.doc.name,query) && !(g.id==f->id && (g.invocation&14U) && (f->invocation&14U) && g.invocation!=f->invocation))return done(ambiguous_name);
            for(const auto& v:t.variables)if(matches(v.doc.name,query))return done(ambiguous_name);
            f->doc.name=labels.front();for(std::size_t i=1;i<labels.size();++i)f->parameters[i-1].name=labels[i];return changed(0);
        }
        if(name=="SetVarName"){
            auto* v=variable_at(arg(1));if(!v)return done(element_missing);const auto label=ole_name(arg(2));if(!label)return done(invalid);
            const auto query=wide(*label);
            for(const auto& other:t.variables)if(&other!=v && matches(other.doc.name,query))return done(ambiguous_name);
            for(const auto& g:t.functions)if(matches(g.doc.name,query))return done(ambiguous_name);
            v->doc.name=*label;return changed(0);
        }
        if(name=="SetTypeDescAlias"){
            if(t.kind!=6)return done(wrong_kind);if(!arg(1))return done(invalid);t.alias=read_typedesc(read_typedesc,arg(1),0);return changed(0);
        }
        if(name=="DefineFuncAsDllEntry"){
            // (UINT index, LPOLESTR szDllName, LPOLESTR szProcName)：szProcName 高字組為 0 時低字組是序數。
            if(t.kind!=2)return done(wrong_kind);auto* f=function_at(arg(1));if(!f)return done(element_missing);
            const auto dll=ole_text(arg(2),0xffff);if(!dll || dll->empty() || !arg(3))return done(invalid);
            if(arg(3)<0x10000U){f->entry_ordinal=static_cast<std::uint16_t>(arg(3));f->entry_name.reset();}
            else{const auto entry=ole_text(arg(3),0xffff);if(!entry || entry->empty())return done(invalid);f->entry_name=*entry;f->entry_ordinal.reset();}
            t.dll=*dll;return changed(0);
        }
        if(name=="SetFuncDocString" || name=="SetFuncHelpContext" || name=="SetFuncHelpStringContext"){
            // 屬性只需設定一次，套用到所有存取函式。
            auto* f=function_at(arg(1));if(!f)return done(element_missing);
            std::optional<std::string> help;if(name=="SetFuncDocString"){help=ole_text(arg(2),0xffff);if(!help)return done(invalid);}
            for(auto* g:accessors(*f)){if(help)g->doc.help=*help;else if(name=="SetFuncHelpContext")g->doc.context=static_cast<std::uint32_t>(arg(2));else g->doc.string_context=static_cast<std::uint32_t>(arg(2));}
            return changed(0);
        }
        if(name=="SetVarDocString" || name=="SetVarHelpContext" || name=="SetVarHelpStringContext"){
            auto* v=variable_at(arg(1));if(!v)return done(element_missing);
            if(name=="SetVarDocString"){const auto help=ole_text(arg(2),0xffff);if(!help)return done(invalid);v->doc.help=*help;}
            else if(name=="SetVarHelpContext")v->doc.context=static_cast<std::uint32_t>(arg(2));else v->doc.string_context=static_cast<std::uint32_t>(arg(2));
            return changed(0);
        }
        if(name=="DeleteFuncDesc"){if(!function_at(arg(1)))return done(invalid);t.functions.erase(t.functions.begin()+static_cast<std::ptrdiff_t>(static_cast<std::uint32_t>(arg(1))));return changed(0);}
        if(name=="DeleteFuncDescByMemId"){
            const auto id=static_cast<std::int32_t>(static_cast<std::uint32_t>(arg(1)));const auto invkind=static_cast<std::uint32_t>(arg(2));
            const auto target=std::find_if(t.functions.begin(),t.functions.end(),[&](const auto& g){return g.id==id && g.invocation==invkind;});
            if(target==t.functions.end())return done(invalid);t.functions.erase(target);return changed(0);
        }
        if(name=="DeleteVarDesc"){if(!variable_at(arg(1)))return done(invalid);t.variables.erase(t.variables.begin()+static_cast<std::ptrdiff_t>(static_cast<std::uint32_t>(arg(1))));return changed(0);}
        if(name=="DeleteVarDescByMemId"){
            const auto id=static_cast<std::int32_t>(static_cast<std::uint32_t>(arg(1)));
            const auto target=std::find_if(t.variables.begin(),t.variables.end(),[&](const auto& v){return v.id==id;});
            if(target==t.variables.end())return done(invalid);t.variables.erase(target);return changed(0);
        }
        if(name=="DeleteImplType"){
            const auto at=static_cast<std::uint32_t>(arg(1));if(at>=t.implementations.size())return done(invalid);
            t.implementations.erase(t.implementations.begin()+at);return changed(0);
        }
        if(name=="SetCustData")return changed(set_custom(t.custom,arg(1),arg(2)));
        if(name=="SetFuncCustData"){auto* f=function_at(arg(1));if(!f)return done(invalid);return changed(set_custom(f->custom,arg(2),arg(3)));}
        if(name=="SetParamCustData"){
            auto* f=function_at(arg(1));const auto p=static_cast<std::uint32_t>(arg(2));if(!f || p>=f->parameters.size())return done(invalid);
            const auto status=set_custom(f->parameters[p].custom,arg(3),arg(4));if(!status)f->parameters[p].flags|=0x40U; // PARAMFLAG_FHASCUSTDATA
            return changed(status);
        }
        if(name=="SetVarCustData"){auto* v=variable_at(arg(1));if(!v)return done(invalid);return changed(set_custom(v->custom,arg(2),arg(3)));}
        if(name=="SetImplTypeCustData"){
            const auto at=static_cast<std::uint32_t>(arg(1));if(at>=t.implementations.size())return done(invalid);
            return changed(set_custom(t.implementations[at].custom,arg(2),arg(3)));
        }
        return done(notimpl);
    }
}
