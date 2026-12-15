// 包含於 windows_ole_wrappers.cpp 的 ole32 包裝函式協程：OLE Automation 與資料傳輸的 user marshal 常式
// （oleaut32 VARIANT／LPSAFEARRAY、ole32 STGMEDIUM 的 *_UserSize／_UserMarshal／_UserUnmarshal／_UserFree）。
// 線路型別依 Windows SDK 的 oaidl.idl（wireVARIANT、wireSAFEARRAY）與 objidl.idl（userSTGMEDIUM）：NDR 小端、依絕對位置對齊，
// Size 從 StartingSize、Marshal 從 pBuffer 起算，兩者走同一份編碼。內含的 BSTR、HGLOBAL、HBITMAP、HPALETTE、HMETAFILEPICT、
// HENHMETAFILE 與子 VARIANT／SAFEARRAY 交給各自的 *_User* 入口；介面指標以 WdtpInterfacePointer_User*（CoMarshalInterface）傳送。
// - VARIANT：8 位元組對齊的 20 位元組標頭（clSize〔以 8 位元組為單位的總長〕、rpcReserved、vt、wReserved1～3、union 判別值；
//   VT_ARRAY 的判別值去掉基本型別），接著依值大小對齊的值。BYREF 先寫值大小（至少 4），VT_VARIANT|VT_BYREF 改寫 'User' 標記再接子 VARIANT；
//   BSTR 與 SAFEARRAY 的值欄位是指標 referent，介面先寫指標 referent、非 NULL 再接 MInterfacePointer。
//   接收端的 BYREF 以 CoTaskMemAlloc 配置（UserFree 釋放），重複 Unmarshal 到同型別的 BYREF 時沿用原本的區塊。
// - SAFEARRAY：指標 referent、維度、wireSAFEARRAY 欄位（cLocks 的高 16 位元帶 VARTYPE）、SF_TYPE、元素數、資料 referent、
//   FADF_HAVEIID 的 IID、由左而右的維度界限、再一次元素數，之後依 SF_TYPE 傳元素；介面陣列先寫全部指標 referent 再接各介面。
//   線路上的元素大小只有 BSTR 改為 4，其他為傳送端的 cbElements。
//   接收端以 SafeArrayCreateEx（有 VARTYPE）或 AllocDescriptor＋AllocData 重建，SF_TYPE、VARTYPE、元素大小與元素數都必須一致，
//   避免把線路資料當成指標或越界寫入；只採用線路上的 FADF_FIXEDSIZE，不採用記憶體擁有權旗標（AUTO／STATIC／EMBEDDED）與鎖定計數。
//   既有陣列先以 SafeArrayDestroy 釋放（鎖定中的陣列回報其 HRESULT）。
// - STGMEDIUM：tymed、內容 referent（TYMED_NULL 沒有）、pUnkForRelease referent，接著內容與 pUnkForRelease 介面。TYMED_GDI 依
//   GDI_OBJECT 先寫物件型別（OBJ_BITMAP／OBJ_PAL；其他 GDI 物件只能在同程序以 handle 傳）。TYMED_FILE 為 conformant varying 字串。
//   接收端沿用同一 tymed 的 HGLOBAL（GetDataHere 的 [in,out] 語義：重新配置原 handle）與介面槽位（釋放原引用後取代），其他內容另外建立；
//   線路上的 pUnkForRelease 為 NULL 時保留原值（與 Windows 相同）。UserFree 與 Windows 相同交給 ReleaseStgMedium，
//   同程序以 handle 值傳的 HGLOBAL／GDI／中繼檔改為 TYMED_NULL，不釋放傳送端的物件；TYMED_FILE 只釋放檔名、不刪檔。
// 限制：VT_RECORD 與記錄陣列需要 IRecordInfo 依型別資訊逐欄位封送，回報 DISP_E_BADVARTYPE；NDR64 版本（*_User*64）沒有提供。
// 錯誤依 RPC 契約以不可繼續例外丟出（RPC_X_BAD_STUB_DATA、RPC_X_NULL_REF_POINTER、RPC_S_INVALID_TAG／BOUND、E_OUTOFMEMORY）。
if(name.starts_with("VARIANT_User") || name.starts_with("LPSAFEARRAY_User") || name.starts_with("STGMEDIUM_User")){
    const auto split=name.find("_User");const auto kind=name.substr(0,split);const auto operation=name.substr(split+5);
    constexpr std::uint32_t null_ref=1780,bad_stub=1783,invalid_tag=1733,invalid_bound=1734,bad_vartype=0x80020008U,bad_tymed=0x80040069U,marshal_failed=0x80004005U;
    static constexpr std::array<std::uint8_t,16> iid_unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},iid_dispatch{0,4,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    static constexpr std::array<std::uint8_t,16> iid_stream{0x0c,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},iid_storage{0x0b,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    struct WireFailure {std::uint32_t code;};
    const bool sizing=operation=="Size",writing=operation=="Marshal",reading=operation=="Unmarshal",freeing=operation=="Free";
    const auto flags=call(0),value=call(freeing?1:2);
    std::uint64_t pos=sizing?static_cast<std::uint32_t>(call(1)):freeing?0:call(1);
    std::uint32_t failure=0,context=0;
    const auto align=[&](unsigned n){const auto next=(pos+n-1)&~std::uint64_t(n-1);if(writing && next>pos)m.fill(GuestAddress{pos},0,static_cast<std::size_t>(next-pos));pos=next;};
    const auto put=[&](std::uint64_t field,unsigned size){align(size);if(writing)m.store(GuestAddress{pos},static_cast<std::uint8_t>(size*8),field);pos+=size;};
    const auto get=[&](unsigned size){pos=(pos+size-1)&~std::uint64_t(size-1);const auto field=m.load(GuestAddress{pos},static_cast<std::uint8_t>(size*8));pos+=size;return field;};
    const auto copy=[&](std::uint64_t source,std::uint64_t size){
        if(size>256U*1024U*1024U)throw WireFailure{bad_stub};
        if(writing && size)m.move(GuestAddress{pos},GuestAddress{source},static_cast<std::size_t>(size));pos+=size;};
    const auto take=[&](std::uint64_t target,std::uint64_t size){
        if(size>256U*1024U*1024U)throw WireFailure{bad_stub};
        if(size){m.check(GuestAddress{pos},size,Access::Read);m.move(GuestAddress{target},GuestAddress{pos},static_cast<std::size_t>(size));}pos+=size;};
    // 指標 referent 只表示是否為 NULL（截斷成 DWORD 時低 32 位元為 0 的非 NULL 指標改用固定值）。
    const auto referent=[](std::uint64_t pointer)->std::uint32_t{return !pointer?0U:static_cast<std::uint32_t>(pointer)?static_cast<std::uint32_t>(pointer):0x20000U;};
    // 子型別交給對應的 *_User* 入口；Size 的起點與回傳值是 ULONG。兩個輔助協程更新 pos，回傳值不使用（Task 不支援 void）。
    const auto nested=[&](std::string_view dll,std::string_view type,std::uint64_t object)->service_callback::Task<std::uint32_t>{
        const auto symbol=std::string(type)+(sizing?"_UserSize":writing?"_UserMarshal":reading?"_UserUnmarshal":"_UserFree");
        if(freeing){(void)co_await api(dll,symbol,{flags,object});co_return 0U;}
        if(sizing && pos>UINT32_MAX)throw WireFailure{bad_stub};
        const auto result=co_await api(dll,symbol,{flags,pos,object});
        pos=sizing?static_cast<std::uint32_t>(result):result;
        co_return 0U;
    };
    // 介面資料（MInterfacePointer）；referent 由呼叫端寫。接收端先清空槽位（release_old 時釋放原本的引用）。
    const auto interface_data=[&](std::uint64_t slot,std::uint64_t iid,bool release_old)->service_callback::Task<std::uint32_t>{
        if(reading){
            if(const auto old=m.load(GuestAddress{slot},bits);old && release_old)(void)co_await com(old,2,{});
            m.store(GuestAddress{slot},bits,0);
            pos=co_await api("ole32.dll","WdtpInterfacePointer_UserUnmarshal",{flags,pos,slot,iid});co_return 0U;
        }
        const auto object=m.load(GuestAddress{slot},bits);const auto start=pos;
        if(sizing){
            if(pos>UINT32_MAX)throw WireFailure{bad_stub};
            pos=static_cast<std::uint32_t>(co_await api("ole32.dll","WdtpInterfacePointer_UserSize",{flags,context,pos,object,iid}));
        }else pos=co_await api("ole32.dll","WdtpInterfacePointer_UserMarshal",{flags,context,pos,object,iid});
        if(writing && (pos==start || !pos))throw WireFailure{marshal_failed}; // CoMarshalInterface 失敗時不寫任何資料（或回 NULL）
        co_return 0U;
    };
    // 例外不能在 catch 內 co_await：先記下錯誤碼，離開 try 後再丟出。
    try{
        context=static_cast<std::uint32_t>(m.load(GuestAddress{flags},32))&0xffffU;
        if(kind=="VARIANT"){
            const unsigned variant_size=x86_?16U:24U;
            // 值在線路上的大小：VT_ARRAY 是 4 位元組 referent，BSTR 是 4 位元組 referent 再接 FLAGGED_WORD_BLOB，介面之後另外傳。
            const auto wire_size=[&](std::uint32_t vt)->std::int32_t{
                if(vt&0x2000U)return 4;
                switch(vt&0xfffU){
                case 0:case 1:case 9:case 13:return 0;
                case 16:case 17:return 1;
                case 2:case 11:case 18:return 2;
                case 3:case 4:case 8:case 10:case 19:case 22:case 23:return 4;
                case 5:case 6:case 7:case 20:case 21:return 8;
                case 14:return 16;
                case 12:return static_cast<std::int32_t>(variant_size);
                default:return -1;}
            };
            const auto supported=[&](std::uint32_t vt){
                const auto base=vt&0xfffU;const bool byref=(vt&0x4000U)!=0,array=(vt&0x2000U)!=0;
                if(vt&0x9000U)return false; // VT_VECTOR／VT_RESERVED 不屬於 VARIANT
                if(array)return base>1 && base!=36;
                if(base==12)return byref;
                if(base<=1)return !byref;
                return wire_size(vt)>=0;
            };
            const auto value_align=[](std::uint32_t vt,std::uint32_t size)->unsigned{return (vt&0x4000U)?4U:size==0?1U:size<=4?size:8U;};
            if(sizing || writing){
                m.check(GuestAddress{value},variant_size,Access::Read);
                const auto vt=static_cast<std::uint32_t>(m.load(GuestAddress{value},16));
                if(!supported(vt))throw WireFailure{bad_vartype};
                const auto base=vt&0xfffU;const bool byref=(vt&0x4000U)!=0,array=(vt&0x2000U)!=0;
                const auto size=static_cast<std::uint32_t>(wire_size(vt));const auto data=m.load(GuestAddress{value+8},bits);
                align(8);const auto header=pos;
                put(0,4);put(0,4);put(vt,2);for(unsigned i=1;i<4;++i)put(m.load(GuestAddress{value+i*2},16),2);
                put(array?(vt&~0xfffU):vt,4);
                if(byref){
                    if(!data)throw WireFailure{null_ref};
                    put(std::max(size,4U),4);
                    if(!array && base==12){if(data==value)throw WireFailure{bad_stub};put(0x72657355U,4);} // 'User'
                    else copy(data,size);
                }else {align(value_align(vt,size));copy(base==14?value:value+8,size);}
                const auto target=byref?data:value+8;
                if(array)(void)co_await nested("oleaut32.dll","LPSAFEARRAY",target);
                else if(base==8)(void)co_await nested("oleaut32.dll","BSTR",target);
                else if(base==12)(void)co_await nested("oleaut32.dll","VARIANT",target);
                else if(base==9 || base==13){
                    const auto object=m.load(GuestAddress{target},bits);put(referent(object),4);
                    if(object)(void)co_await interface_data(target,bytes(base==9?iid_dispatch:iid_unknown),false);
                }
                if(writing)m.store(GuestAddress{header},32,(pos-header+7)>>3);
                co_return finish(sizing?static_cast<std::uint32_t>(pos):pos);
            }
            if(reading){
                m.check(GuestAddress{value},variant_size,Access::Write);
                align(8);(void)get(4);(void)get(4);
                const auto vt=static_cast<std::uint32_t>(get(2));const std::array<std::uint64_t,3> reserved{get(2),get(2),get(2)};const auto discriminant=get(4);
                if(!supported(vt))throw WireFailure{(vt&0xfffU)==36?bad_vartype:bad_stub};
                const auto base=vt&0xfffU;const bool byref=(vt&0x4000U)!=0,array=(vt&0x2000U)!=0;
                if(discriminant!=(array?(vt&~0xfffU):vt))throw WireFailure{invalid_tag};
                const auto size=static_cast<std::uint32_t>(wire_size(vt));const bool pointer_cell=array || base==8 || base==9 || base==13;
                std::uint64_t target=value+8;
                if(byref){
                    (void)get(4); // 指標 referent（非 NULL 標記，值不固定）
                    const auto memory_size=pointer_cell?unit:size;
                    auto reference=m.load(GuestAddress{value+8},bits);
                    if(m.load(GuestAddress{value},16)!=vt){(void)co_await api("oleaut32.dll","VariantClear",{value});reference=0;}
                    if(!reference){
                        reference=co_await api("ole32.dll","CoTaskMemAlloc",{memory_size});if(!reference)throw WireFailure{e_outofmemory};
                        m.fill(GuestAddress{reference},0,memory_size);m.store(GuestAddress{value+8},bits,reference);
                    }
                    target=reference;
                    if(!pointer_cell && base!=12)take(reference,size);else pos+=base==12 && !array?4U:size;
                }else {
                    (void)co_await api("oleaut32.dll","VariantClear",{value});
                    m.fill(GuestAddress{value+8},0,variant_size-8);
                    align(value_align(vt,size));
                    if(pointer_cell)pos+=size;else take(base==14?value:value+8,size);
                }
                m.store(GuestAddress{value},16,vt);for(unsigned i=0;i<3;++i)m.store(GuestAddress{value+2+i*2},16,reserved[i]);
                if(array)(void)co_await nested("oleaut32.dll","LPSAFEARRAY",target);
                else if(base==8)(void)co_await nested("oleaut32.dll","BSTR",target);
                else if(base==12)(void)co_await nested("oleaut32.dll","VARIANT",target);
                else if(base==9 || base==13){
                    if(get(4))(void)co_await interface_data(target,bytes(base==9?iid_dispatch:iid_unknown),true);
                    else if(const auto old=m.load(GuestAddress{target},bits)){(void)co_await com(old,2,{});m.store(GuestAddress{target},bits,0);}
                }
                co_return finish(pos);
            }
            const auto vt=static_cast<std::uint32_t>(m.load(GuestAddress{value},16));
            const auto reference=(vt&0x4000U)?m.load(GuestAddress{value+8},bits):0;
            (void)co_await api("oleaut32.dll","VariantClear",{value});
            if(reference){
                const auto base=vt&0xfffU;
                if(vt&0x2000U)(void)co_await nested("oleaut32.dll","LPSAFEARRAY",reference);
                else if(base==8)(void)co_await nested("oleaut32.dll","BSTR",reference);
                else if(base==12)(void)co_await nested("oleaut32.dll","VARIANT",reference);
                else if(base==9 || base==13){if(const auto object=m.load(GuestAddress{reference},bits))(void)co_await com(object,2,{});}
                (void)co_await api("ole32.dll","CoTaskMemFree",{reference});
            }
            co_return finish(0);
        }
        if(kind=="LPSAFEARRAY"){
            const unsigned data_at=x86_?12U:16U,bounds_at=x86_?16U:24U,variant_size=x86_?16U:24U;
            constexpr std::uint32_t have_iid=0x800dU;
            const auto union_type=[&](std::uint32_t vt)->std::uint32_t{
                switch(vt){
                case 16:case 17:return 16;
                case 2:case 11:case 18:return 2;
                case 3:case 4:case 10:case 19:case 22:case 23:return 3;
                case 5:case 6:case 7:case 14:case 20:case 21:return 20;
                case 37:case 38:return x86_?3U:20U;
                case 8:case 9:case 12:case 13:case 36:return vt;
                default:return 0;}
            };
            const auto interfaces=[](std::uint32_t type){return type==9 || type==13 || type==have_iid;};
            // 線路上的元素大小：BSTR 是 4（FLAGGED_WORD_BLOB 的 referent），其他為傳送端的 cbElements（介面與 VARIANT 依傳送端位元數）。
            const auto wire_element=[&](std::uint32_t type,std::uint32_t element)->std::uint32_t{return type==8?4U:element;};
            const auto wire_element_valid=[&](std::uint32_t type,std::uint32_t wire,std::uint32_t memory)->bool{
                if(type==8)return wire==4;
                if(interfaces(type))return wire==4 || wire==8;
                if(type==12)return wire==16 || wire==24;
                return wire==memory;
            };
            if(sizing || writing){
                const auto array=m.load(GuestAddress{value},bits);put(array?1:0,4);
                if(array){
                    m.check(GuestAddress{array},bounds_at,Access::Read);
                    const auto dims=static_cast<std::uint32_t>(m.load(GuestAddress{array},16)),features=static_cast<std::uint32_t>(m.load(GuestAddress{array+2},16));
                    const auto element=static_cast<std::uint32_t>(m.load(GuestAddress{array+4},32)),locks=static_cast<std::uint32_t>(m.load(GuestAddress{array+8},32));
                    const auto data=m.load(GuestAddress{array+data_at},bits);
                    if(!dims)throw WireFailure{invalid_bound};
                    m.check(GuestAddress{array+bounds_at},std::uint64_t{dims}*8,Access::Read);
                    std::uint64_t cells=1;
                    for(std::uint32_t i=0;i<dims;++i){cells*=m.load(GuestAddress{array+bounds_at+std::uint64_t{i}*8},32);if(cells>UINT32_MAX)throw WireFailure{bad_stub};}
                    const auto vt_at=scratch(4);
                    const auto vt=static_cast<std::uint32_t>(co_await api("oleaut32.dll","SafeArrayGetVartype",{array,vt_at}))?0U:static_cast<std::uint32_t>(m.load(GuestAddress{vt_at},16));
                    std::uint32_t type=0;
                    if(features&0x40U)type=have_iid;
                    else if(vt)type=union_type(vt);
                    else if(features&0x800U)type=12;else if(features&0x100U)type=8;else if(features&0x200U)type=13;else if(features&0x400U)type=9;else if(features&0x20U)type=36;
                    else type=element==1?16U:element==2?2U:element==4?3U:element==8?20U:0U;
                    if(!type || type==36)throw WireFailure{bad_vartype};
                    if(((type==8 || interfaces(type)) && element!=unit) || (type==12 && element!=variant_size))throw WireFailure{bad_stub};
                    put(dims,4);put(dims,2);put(features,2);put(wire_element(type,element),4);put((locks&0xffffU)|(vt<<16),4);
                    put(type,4);put(cells,4);put(data?2:0,4);
                    std::uint64_t iid=0;
                    if(type==have_iid){iid=scratch(16);if(co_await api("oleaut32.dll","SafeArrayGetIID",{array,iid}))throw WireFailure{bad_stub};copy(iid,16);}
                    else if(interfaces(type))iid=bytes(type==9?iid_dispatch:iid_unknown);
                    // SAFEARRAY 內的界限是反序存放（最右維在前）；線路與 SafeArrayCreate 的參數同為由左而右。
                    for(std::uint32_t i=0;i<dims;++i){const auto bound=array+bounds_at+std::uint64_t{dims-1-i}*8;put(m.load(GuestAddress{bound},32),4);put(m.load(GuestAddress{bound+4},32),4);}
                    put(cells,4);
                    if(data && cells){
                        // SAFEARR_BSTR 的 aBstr 是 wireBSTR（unique 指標）的 conformant 陣列：先寫各元素的 referent，再寫 FLAGGED_WORD_BLOB。
                        // BSTR_UserMarshal 本身以 blob 表示 NULL，因此 referent 一律非零。
                        if(type==8){
                            for(std::uint64_t i=0;i<cells;++i)put(0x20000U+static_cast<std::uint32_t>(i&0xffffU)*4U,4);
                            for(std::uint64_t i=0;i<cells;++i)(void)co_await nested("oleaut32.dll","BSTR",data+i*unit);
                        }
                        else if(type==12)for(std::uint64_t i=0;i<cells;++i)(void)co_await nested("oleaut32.dll","VARIANT",data+i*variant_size);
                        else if(interfaces(type)){
                            for(std::uint64_t i=0;i<cells;++i)put(referent(m.load(GuestAddress{data+i*unit},bits)),4);
                            for(std::uint64_t i=0;i<cells;++i)if(m.load(GuestAddress{data+i*unit},bits))(void)co_await interface_data(data+i*unit,iid,false);
                        }else {if(type==20)align(8);copy(data,cells*element);}
                    }
                }
                co_return finish(sizing?static_cast<std::uint32_t>(pos):pos);
            }
            if(reading){
                m.check(GuestAddress{value},unit,Access::Write);
                const auto present=get(4);const auto old=m.load(GuestAddress{value},bits);
                if(!present){if(old)(void)co_await api("oleaut32.dll","SafeArrayDestroy",{old});m.store(GuestAddress{value},bits,0);co_return finish(pos);}
                const auto dims=static_cast<std::uint32_t>(get(4)),wire_dims=static_cast<std::uint32_t>(get(2)),features=static_cast<std::uint32_t>(get(2));
                const auto element=static_cast<std::uint32_t>(get(4)),locks=static_cast<std::uint32_t>(get(4)),type=static_cast<std::uint32_t>(get(4));
                const auto cells=get(4),data_present=get(4);
                if(!dims || dims!=wire_dims)throw WireFailure{invalid_bound};
                auto vt=locks>>16;
                std::uint64_t iid=0;if(type==have_iid){iid=scratch(16);take(iid,16);}else if(interfaces(type))iid=bytes(type==9?iid_dispatch:iid_unknown);
                const auto bounds=scratch(std::size_t{dims}*8);take(bounds,std::uint64_t{dims}*8);
                std::uint64_t product=1;
                for(std::uint32_t i=0;i<dims;++i){product*=m.load(GuestAddress{bounds+std::uint64_t{i}*8},32);if(product>UINT32_MAX)throw WireFailure{bad_stub};}
                if(product!=cells)throw WireFailure{invalid_bound};
                // SF_TYPE、VARTYPE 與元素大小必須一致。沒有 VARTYPE 的 BSTR／VARIANT／介面陣列依 SF_TYPE 補上，讓陣列擁有正確的釋放旗標。
                if(!vt && (type==8 || type==9 || type==12 || type==13))vt=type;
                if(!vt && type==have_iid)vt=13;
                if(type==36 || vt==36)throw WireFailure{bad_vartype};
                if(type==have_iid){if(vt!=9 && vt!=13)throw WireFailure{bad_stub};}
                else if(vt){if(union_type(vt)!=type)throw WireFailure{bad_stub};}
                else if((type!=16 && type!=2 && type!=3 && type!=20) || !element || element>0x10000U)throw WireFailure{bad_stub};
                if(cells*std::uint64_t{type==8 || interfaces(type)?unit:type==12?variant_size:element}>256U*1024U*1024U)throw WireFailure{bad_stub};
                if(old){const auto hr=static_cast<std::uint32_t>(co_await api("oleaut32.dll","SafeArrayDestroy",{old}));if(hr)throw WireFailure{hr};m.store(GuestAddress{value},bits,0);}
                std::uint64_t array=0;
                if(vt){
                    array=co_await api("oleaut32.dll","SafeArrayCreateEx",{vt,dims,bounds,type==have_iid?iid:0});
                    if(!array)throw WireFailure{e_outofmemory};
                }else {
                    const auto out=scratch(unit);
                    if(co_await api("oleaut32.dll","SafeArrayAllocDescriptor",{dims,out}))throw WireFailure{e_outofmemory};
                    array=m.load(GuestAddress{out},bits);m.store(GuestAddress{array+4},32,element);
                    for(std::uint32_t i=0;i<dims;++i)m.move(GuestAddress{array+bounds_at+std::uint64_t{dims-1-i}*8},GuestAddress{bounds+std::uint64_t{i}*8},8);
                    if(co_await api("oleaut32.dll","SafeArrayAllocData",{array})){(void)co_await api("oleaut32.dll","SafeArrayDestroyDescriptor",{array});throw WireFailure{e_outofmemory};}
                }
                m.store(GuestAddress{value},bits,array);
                const auto memory_element=static_cast<std::uint32_t>(m.load(GuestAddress{array+4},32));
                if(!wire_element_valid(type,element,memory_element))throw WireFailure{bad_stub};
                m.store(GuestAddress{array+2},16,(m.load(GuestAddress{array+2},16)&~std::uint64_t{0x10})|(features&0x10U));
                if(get(4)!=cells)throw WireFailure{invalid_bound};
                const auto data=m.load(GuestAddress{array+data_at},bits);
                if(data_present && cells){
                    if(!data)throw WireFailure{e_outofmemory};
                    if(type==8){
                        // referent 為 0 的元素是 NULL BSTR（沒有 blob）。
                        std::vector<std::uint32_t> present_cells(static_cast<std::size_t>(cells));
                        for(auto& cell:present_cells)cell=static_cast<std::uint32_t>(get(4));
                        for(std::uint64_t i=0;i<cells;++i){
                            if(present_cells[static_cast<std::size_t>(i)])(void)co_await nested("oleaut32.dll","BSTR",data+i*unit);
                            else m.store(GuestAddress{data+i*unit},bits,0);
                        }
                    }
                    else if(type==12)for(std::uint64_t i=0;i<cells;++i)(void)co_await nested("oleaut32.dll","VARIANT",data+i*variant_size);
                    else if(interfaces(type)){
                        std::vector<std::uint32_t> present_cells(static_cast<std::size_t>(cells));
                        for(auto& cell:present_cells)cell=static_cast<std::uint32_t>(get(4));
                        for(std::uint64_t i=0;i<cells;++i)if(present_cells[static_cast<std::size_t>(i)])(void)co_await interface_data(data+i*unit,iid,false);
                    }else {if(type==20)align(8);take(data,cells*memory_element);}
                }
                co_return finish(pos);
            }
            if(const auto array=m.load(GuestAddress{value},bits))(void)co_await api("oleaut32.dll","SafeArrayDestroy",{array});
            m.store(GuestAddress{value},bits,0);
            co_return finish(0);
        }
        // STGMEDIUM：tymed 在位移 0，union 與 pUnkForRelease 依指標大小排列。
        const unsigned union_at=unit,release_at=2*unit;
        const auto valid_tymed=[](std::uint32_t tymed){return tymed==0 || tymed==1 || tymed==2 || tymed==4 || tymed==8 || tymed==16 || tymed==32 || tymed==64;};
        // TYMED_GDI 的 GDI_OBJECT：OBJ_BITMAP（7）、OBJ_PAL（5），其他為 hGeneric（HGLOBAL 表示）。
        const auto gdi_type=[&](std::uint32_t object_type)->std::string_view{return object_type==7?"HBITMAP":object_type==5?"HPALETTE":"HGLOBAL";};
        if(sizing || writing){
            m.check(GuestAddress{value},3*unit,Access::Read);
            const auto tymed=static_cast<std::uint32_t>(m.load(GuestAddress{value},32));
            const auto content=m.load(GuestAddress{value+union_at},bits),owner=m.load(GuestAddress{value+release_at},bits);
            if(!valid_tymed(tymed))throw WireFailure{bad_tymed};
            put(tymed,4);if(tymed)put(referent(content),4);put(referent(owner),4);
            if(content)switch(tymed){
            case 1:(void)co_await nested("combase.dll","HGLOBAL",value+union_at);break;
            case 2:{
                const auto text=read_utf16(m,GuestAddress{content},32768);if(text.size()>=32767)throw WireFailure{bad_stub};
                const auto count=text.size()+1;put(count,4);put(0,4);put(count,4);copy(content,count*2);break;}
            case 4:(void)co_await interface_data(value+union_at,bytes(iid_stream),false);break;
            case 8:(void)co_await interface_data(value+union_at,bytes(iid_storage),false);break;
            case 16:{
                const auto object_type=static_cast<std::uint32_t>(co_await api("gdi32.dll","GetObjectType",{content}));
                if(object_type!=7 && object_type!=5 && context!=3 && context!=4)throw WireFailure{bad_tymed};
                put(object_type,4);(void)co_await nested("combase.dll",gdi_type(object_type),value+union_at);break;}
            case 32:(void)co_await nested("ole32.dll","HMETAFILEPICT",value+union_at);break;
            case 64:(void)co_await nested("ole32.dll","HENHMETAFILE",value+union_at);break;
            }
            if(owner)(void)co_await interface_data(value+release_at,bytes(iid_unknown),false);
            co_return finish(sizing?static_cast<std::uint32_t>(pos):pos);
        }
        if(reading){
            m.check(GuestAddress{value},3*unit,Access::Write);
            const auto tymed=static_cast<std::uint32_t>(get(4));const auto content=tymed?get(4):0;const auto owner=get(4);
            if(!valid_tymed(tymed))throw WireFailure{bad_tymed};
            // 同一 tymed 的 HGLOBAL 沿用原 handle（重新配置）、同一 tymed 的介面先釋放原引用；其他情況槽位內容不屬於這個 tymed，清為 NULL。
            const bool same=m.load(GuestAddress{value},32)==tymed;
            if(!same || (tymed!=1 && tymed!=4 && tymed!=8))m.store(GuestAddress{value+union_at},bits,0);
            m.store(GuestAddress{value},32,tymed);
            if(!content && same && (tymed==4 || tymed==8))
                if(const auto old=m.load(GuestAddress{value+union_at},bits)){(void)co_await com(old,2,{});m.store(GuestAddress{value+union_at},bits,0);}
            if(content)switch(tymed){
            case 1:(void)co_await nested("combase.dll","HGLOBAL",value+union_at);break;
            case 2:{
                const auto maximum=get(4),offset=get(4),count=get(4);
                if(offset)throw WireFailure{invalid_bound};
                if(!count || count!=maximum || count>32768)throw WireFailure{bad_stub};
                const auto text=co_await api("ole32.dll","CoTaskMemAlloc",{count*2});if(!text)throw WireFailure{e_outofmemory};
                m.store(GuestAddress{value+union_at},bits,text);take(text,count*2);m.store(GuestAddress{text+count*2-2},16,0);break;}
            case 4:(void)co_await interface_data(value+union_at,bytes(iid_stream),true);break;
            case 8:(void)co_await interface_data(value+union_at,bytes(iid_storage),true);break;
            case 16:{const auto object_type=static_cast<std::uint32_t>(get(4));(void)co_await nested("combase.dll",gdi_type(object_type),value+union_at);break;}
            case 32:(void)co_await nested("ole32.dll","HMETAFILEPICT",value+union_at);break;
            case 64:(void)co_await nested("ole32.dll","HENHMETAFILE",value+union_at);break;
            }
            else if(tymed==1)m.store(GuestAddress{value+union_at},bits,0);
            // pUnkForRelease：線路上有物件時取代（釋放原引用）；NULL 時保留原值，與 Windows 相同。
            if(owner)(void)co_await interface_data(value+release_at,bytes(iid_unknown),true);
            co_return finish(pos);
        }
        // 與 Windows 相同交給 ReleaseStgMedium（含 pUnkForRelease 的擁有權規則）；同程序（MSHCTX_INPROC／MSHCTX_CROSSCTX，與巢狀
        // HGLOBAL／GDI／中繼檔 *_UserMarshal 的判斷相同）以 handle 值傳的物件仍屬傳送端，改為 TYMED_NULL 只釋放 pUnkForRelease。
        // TYMED_FILE 的檔名以值傳送、檔案屬於接收端：任何 context 都只釋放檔名字串，不刪除檔案。
        const auto tymed=static_cast<std::uint32_t>(m.load(GuestAddress{value},32));
        if(!valid_tymed(tymed))throw WireFailure{bad_tymed};
        if(tymed==2){
            if(const auto file_name=m.load(GuestAddress{value+union_at},bits))(void)co_await api("ole32.dll","CoTaskMemFree",{file_name});
            m.store(GuestAddress{value+union_at},bits,0);m.store(GuestAddress{value},32,0);
        }else if((context==3 || context==4) && (tymed==1 || tymed==16 || tymed==32 || tymed==64))m.store(GuestAddress{value},32,0);
        (void)co_await api("ole32.dll","ReleaseStgMedium",{value});
        co_return finish(0);
    }catch(const WireFailure& error){failure=error.code;}
    catch(const MemoryFault&){failure=0xc0000005U;}
    catch(const std::bad_alloc&){failure=e_outofmemory;}
    start_callbacks(s,m,{{resolve("kernel32.dll","RaiseException").value,{failure,1,0,0}}},Continuation::Return,0);
    co_return std::optional<std::uint32_t>{};
}
