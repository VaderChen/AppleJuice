// msctf 的內容、範圍、屬性、檢視、組字、編輯紀錄與範圍備份（由 windows_msctf.cpp 的方法分派引入，在協程內）。
// 內容以 ITextStoreACP 為文件來源；編輯工作階段經 RequestLock／OnLockGranted 取得鎖定後呼叫 ITfEditSession::DoEditSession，
// 寫入或選取變更在工作階段結束時以 ITfTextEditSink::OnEndEdit 通知（附 ITfEditRecord）。沒有文字存放區的內容是唯讀空文件，
// 檢視資訊改向 ITfContextOwner 查詢。範圍以 ACP 位置與重力記錄，文字變更（工作階段寫入或 OnTextChange）時依重力調整。
constexpr std::uint32_t ts_e_synchronous=0x80040208U;
const auto context_of=[&](std::uint64_t block)->ContextData*{auto* o=find(block,Kind::Context);return o?&o->context:nullptr;};
const auto range_of=[&](std::uint64_t block)->RangeData*{auto* o=find(block,Kind::Range);return o?&o->range:nullptr;};
// 編輯 Cookie：應用程式的 Cookie 一律有效；其他須為目前工作階段的 Cookie，寫入須有讀寫鎖定。
const auto check_cookie=[&](std::uint64_t context,std::uint32_t ec,bool write){
    auto* c=context_of(context);need(c!=nullptr,e_unexpected);
    if(ec==app_cookie)return;
    need(c->lock!=0 && ec==c->cookie,tf_e_nolock);
    if(write)need((c->lock&4U)!=0,tf_e_nolock);
};
const auto store_of=[&](std::uint64_t context)->std::uint64_t{auto* c=context_of(context);return c?c->store:0;};
const auto end_acp=[&](std::uint64_t context,std::int32_t& value)->Task{
    value=0;const auto store=store_of(context);
    if(!store)co_return std::uint64_t{0};
    if(const auto error=code_of([&]{ensure();store32(slot(at_u32),0);}))co_return std::uint64_t{error};
    const auto hr=co_await com(store,23,{slot(at_u32)});
    if(!failed(hr))value=std::max(0,static_cast<std::int32_t>(m.load(GuestAddress{slot(at_u32)},32)));
    co_return hr;
};
// 新範圍（呼叫端取得建立時的參考）；範圍持有內容的參考。
const auto new_range=[&](std::uint64_t context,std::int32_t start,std::int32_t end)->std::uint64_t{
    Object o;o.kind=Kind::Range;o.range.context=context;o.range.start=std::max(0,std::min(start,end));o.range.end=std::max(0,std::max(start,end));
    const auto block=create(std::move(o));hold(context);
    if(auto* c=context_of(context))c->ranges.push_back(block);
    return block;
};
// 文字變更：依重力調整範圍、屬性區段（向內收縮）與組字範圍，並記錄到編輯紀錄。
const auto adjust=[&](std::uint64_t context,std::int32_t start,std::int32_t old_end,std::int32_t new_end){
    auto* c=context_of(context);if(!c || old_end<start || new_end<start)return;
    const auto move=[&](std::int32_t p,bool forward){
        if(p<start)return p;
        if(p>old_end)return p+(new_end-old_end);
        return forward?new_end:start;
    };
    for(const auto r:c->ranges)if(auto* x=range_of(r)){
        x->start=move(x->start,x->gravity_start==1);x->end=move(x->end,x->gravity_end==1);
        if(x->end<x->start)x->end=x->start;
    }
    for(const auto& [g,p]:c->properties)if(auto* o=find(p,Kind::Property)){
        for(auto& span:o->property.spans){span.start=move(span.start,true);span.end=move(span.end,false);}
    }
    c->edits.push_back({start,old_end,new_end});
};
// 屬性區段：移除收縮為空的區段（值稍後釋放）。
const auto prune_spans=[&](std::uint64_t context)->Task{
    std::vector<std::uint64_t> values;
    if(auto* c=context_of(context))for(const auto& [g,p]:c->properties)if(auto* o=find(p,Kind::Property)){
        std::erase_if(o->property.spans,[&](const Span& span){if(span.end<=span.start){values.push_back(span.value);return true;}return false;});
    }
    for(const auto v:values)(void)co_await variant_free(v);
    co_return std::uint64_t{0};
};
// 寫入結束：OnEndEdit(內容, 唯讀 Cookie, 編輯紀錄) 通知每個 ITfTextEditSink（鎖定暫降為讀取）。
const auto notify_end_edit=[&](std::uint64_t context)->Task{
    auto* c=context_of(context);
    if(!c || (c->edits.empty() && !c->selection_changed))co_return std::uint64_t{0};
    Object o;o.kind=Kind::EditRecord;o.record.context=context;o.record.selection=c->selection_changed;o.record.edits=std::move(c->edits);
    c->edits.clear();c->selection_changed=false;
    (void)co_await prune_spans(context);
    c=context_of(context);if(!c)co_return std::uint64_t{0};
    const auto sinks=sinks_of(context,iid_text_edit_sink);
    if(sinks.empty())co_return std::uint64_t{0};
    std::uint64_t record=0;
    if(const auto error=code_of([&]{record=create(std::move(o));}))co_return std::uint64_t{error};
    hold(context);
    const auto saved=c->lock;const auto cookie=c->cookie;c->lock=2;
    (void)co_await notify(sinks,3,{context,cookie,record});
    if(auto* x=context_of(context))x->lock=saved;
    (void)co_await drop(record);
    co_return std::uint64_t{0};
};
// 取得鎖定後依序執行等待中的工作階段（讀取鎖定只執行讀取工作階段），結束後通知編輯並釋放鎖定。
std::function<Task(std::uint64_t,std::uint32_t)> grant;
grant=[&](std::uint64_t context,std::uint32_t granted)->Task{
    auto* c=context_of(context);if(!c)co_return std::uint64_t{0};
    hold(context);
    // 工作階段 Cookie 不可與應用程式的 Cookie 相同（回繞時跳過 0～app_cookie）。
    if(c->next_cookie<=app_cookie)c->next_cookie=app_cookie+1;
    c->lock=granted&6U;c->cookie=c->next_cookie++;
    c->notify_pending=false;
    // 等待讀寫鎖定的組字終止（TerminateComposition／彈出內容）。
    if(c->lock&4U){
        auto list=std::move(c->terminations);c->terminations.clear();
        const auto cookie=c->cookie;
        for(const auto x:list){(void)co_await end_composition(x,true,cookie);(void)co_await drop(x);}
    }
    for(;;){
        c=context_of(context);if(!c)break;
        const auto at=std::find_if(c->queue.begin(),c->queue.end(),[&](std::uint64_t id){
            const auto f=c->requests.find(id);return f!=c->requests.end() && ((f->second.flags&6U)==2U || (c->lock&4U));});
        if(at==c->queue.end())break;
        const auto id=*at;c->queue.erase(at);
        const auto request=c->requests.at(id);
        c->session_client=request.client;
        const auto hr=co_await com(request.session,3,{c->cookie});
        c=context_of(context);
        if(c){if(const auto f=c->requests.find(id);f!=c->requests.end()){f->second.done=true;f->second.result=hr;}}
    }
    (void)co_await notify_end_edit(context);
    c=context_of(context);
    std::vector<std::uint64_t> finished;
    std::uint32_t pending=0;std::uint64_t store=0;
    if(c){
        c->lock=0;c->cookie=0;c->session_client=0;
        // 完成且沒有 RequestEditSession 等待的工作階段在此釋放；等待者自行讀取結果後釋放。
        for(auto it=c->requests.begin();it!=c->requests.end();){
            if(it->second.done && !it->second.waiting){finished.push_back(it->second.session);it=c->requests.erase(it);}
            else ++it;
        }
        for(const auto id:c->queue)if(const auto f=c->requests.find(id);f!=c->requests.end())pending|=f->second.flags&6U;
        if(!c->terminations.empty())pending|=6U;
        store=c->store;
    }
    (void)co_await release_all(finished);
    // 讀取鎖定期間無法執行的寫入工作階段：再要求一次非同步讀寫鎖定。
    if(pending && store){
        if(!code_of([&]{ensure();store32(slot(at_u32d),0);}))(void)co_await com(store,5,{pending,slot(at_u32d)});
    }else if(pending)(void)co_await grant(context,pending); // 沒有存放區的內容不經 RequestLock：直接以所需鎖定再執行一次
    (void)co_await drop(context);
    co_return std::uint64_t{0};
};
// 範圍參數 → 範圍區塊（須屬於同一內容）。
const auto range_arg=[&](std::uint64_t pointer,std::uint64_t context)->std::uint64_t{
    // 其他內容的範圍：TF_E_NOTOWNEDRANGE。
    const auto block=owner_of(pointer,Kind::Range);need(block!=0,e_invalidarg);
    if(context)need(range_of(block)->context==context,tf_e_notownedrange);
    return block;
};
// composition_owner、end_composition 與 terminate_compositions 在 windows_msctf.cpp（彈出內容時共用）。
// 範圍文字長度與存放區讀取：GetText(acpStart, acpEnd, pch, cch, &cchRet, NULL, 0, &runRet, &acpNext)。
const auto store_text=[&](std::uint64_t context,std::int32_t start,std::int32_t end,std::uint64_t buffer,std::uint32_t capacity,std::uint32_t& got)->Task{
    got=0;const auto store=store_of(context);
    if(!store || !capacity || end<=start)co_return std::uint64_t{0};
    if(const auto error=code_of([&]{ensure();store32(slot(at_u32),0);store32(slot(at_u32b),0);store32(slot(at_u32c),0);}))co_return std::uint64_t{error};
    const auto hr=co_await com(store,10,{static_cast<std::uint32_t>(start),static_cast<std::uint32_t>(end),buffer,capacity,slot(at_u32),0,0,slot(at_u32b),slot(at_u32c)});
    if(!failed(hr))got=std::min(capacity,static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32)},32)));
    co_return hr;
};
// 存放區寫入：SetText(flags, start, end, pch, cch, &TS_TEXTCHANGE)，成功後調整範圍。
const auto store_set_text=[&](std::uint64_t context,std::uint32_t flags,std::int32_t start,std::int32_t end,std::uint64_t text,std::uint32_t count)->Task{
    const auto store=store_of(context);
    if(!store)co_return std::uint64_t{tf_e_readonly};
    if(const auto error=code_of([&]{ensure();m.fill(GuestAddress{slot(at_rect)},0,12);}))co_return std::uint64_t{error};
    const auto hr=co_await com(store,11,{flags,static_cast<std::uint32_t>(start),static_cast<std::uint32_t>(end),text,count,slot(at_rect)});
    if(failed(hr))co_return hr;
    std::int32_t a=0,b=0,c2=0;
    if(const auto error=code_of([&]{a=static_cast<std::int32_t>(m.load(GuestAddress{slot(at_rect)},32));b=static_cast<std::int32_t>(m.load(GuestAddress{slot(at_rect+4)},32));
        c2=static_cast<std::int32_t>(m.load(GuestAddress{slot(at_rect+8)},32));}))co_return std::uint64_t{error};
    adjust(context,a,b,c2);
    co_return hr;
};
// 範圍的錨點位置（aPos：0 起點、1 終點）。
const auto anchor=[&](std::uint64_t range,std::uint32_t position){auto* r=range_of(range);need(r!=nullptr,e_invalidarg);return position?r->end:r->start;};

if(kind==Kind::Context){
    const auto context=self;
    if(family==f_context){
        auto* c=context_of(context);
        if(name=="RequestEditSession"){
            need(arg(2)!=0 && arg(4)!=0,e_invalidarg);store32(arg(4),e_fail);
            const auto flags=u32(3);const auto access=flags&6U;need(access==2U || access==6U,e_invalidarg);
            need(c->pushed,tf_e_disconnected);
            const bool sync=(flags&1U)!=0,async=(flags&8U)!=0;
            need(!(sync && async),e_invalidarg);
            if(c->lock && !async && (access==2U || (c->lock&4U))){
                // 已在足夠的鎖定內：同步重入。
                const auto saved=c->session_client;c->session_client=u32(1);
                const auto hr=co_await com(arg(2),3,{c->cookie});
                if(auto* x=context_of(context))x->session_client=saved;
                store32(arg(4),static_cast<std::uint32_t>(hr));
            }else if(c->lock && sync){
                store32(arg(4),tf_e_synchronous);
            }else{
                need(c->requests.size()<1024,e_outofmemory);
                (void)co_await add_ref(arg(2));
                c=context_of(context);if(!c){(void)co_await release(arg(2));fail(e_unexpected);}
                const auto id=c->next_request++;
                c->requests.emplace(id,Request{arg(2),flags,u32(1),false,0,true});c->queue.push_back(id);
                const auto store=c->store;const bool locked=c->lock!=0;
                if(!locked){
                    if(!store)(void)co_await grant(context,access);
                    else{
                        ensure();store32(slot(at_u32d),0);
                        const auto hr=co_await com(store,5,{(sync?1U:0U)|access,slot(at_u32d)});
                        const auto session=static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32d)},32));
                        if(failed(hr) || session==ts_e_synchronous){
                            // 存放區拒絕：撤回請求。
                            std::uint64_t session_object=0;
                            if(auto* x=context_of(context)){
                                if(const auto f=x->requests.find(id);f!=x->requests.end() && !f->second.done){
                                    session_object=f->second.session;x->requests.erase(f);std::erase(x->queue,id);
                                }
                            }
                            if(session_object){
                                (void)co_await release(session_object);
                                store32(arg(4),failed(hr)?static_cast<std::uint32_t>(hr):tf_e_synchronous);
                                co_return (call.return_to(gs,0),std::optional<std::uint32_t>{});
                            }
                        }
                    }
                }
                auto* x=context_of(context);
                std::uint64_t finished=0;
                if(x){
                    if(const auto f=x->requests.find(id);f!=x->requests.end()){
                        if(f->second.done){store32(arg(4),static_cast<std::uint32_t>(f->second.result));finished=f->second.session;x->requests.erase(f);}
                        else{f->second.waiting=false;store32(arg(4),tf_s_async);}
                    }else store32(arg(4),0);
                }
                (void)co_await release(finished);
            }
        }else if(name=="InWriteSession"){
            need(arg(2)!=0,e_invalidarg);store32(arg(2),(c->lock&4U) && c->session_client==u32(1)?1U:0U);
        }else if(name=="GetSelection"){
            // (ec, ulIndex, ulCount, TF_SELECTION*, pcFetched)
            need(arg(4)!=0 && arg(5)!=0,e_invalidarg);store32(arg(5),0);check_cookie(context,u32(1),false);
            const auto count=std::min<std::uint32_t>(u32(3),64U);
            const std::uint64_t record=x86_?12U:16U;
            const auto store=c->store;
            std::vector<std::array<std::int32_t,4>> selections;
            if(!store){if(count && (u32(2)==0 || u32(2)==0xffffffffU))selections.push_back({0,0,0,0});}
            else if(count){
                const auto buffer=allocate_heap(m,std::uint64_t{count}*16U);need(buffer!=0,e_outofmemory);
                ensure();store32(slot(at_u32),0);
                const auto hr=co_await com(store,8,{u32(2),count,buffer,slot(at_u32)});
                std::uint32_t fetched=0;
                if(!failed(hr)){
                    fetched=std::min(count,static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32)},32)));
                    for(std::uint32_t i=0;i<fetched;++i){
                        std::array<std::int32_t,4> v{};for(int j=0;j<4;++j)v[static_cast<std::size_t>(j)]=static_cast<std::int32_t>(m.load(GuestAddress{buffer+i*16U+static_cast<std::uint64_t>(j)*4U},32));
                        selections.push_back(v);
                    }
                }
                (void)free_heap(m,buffer,gs);
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
            }
            for(std::size_t i=0;i<selections.size();++i){
                const auto& v=selections[i];
                const auto range=new_range(context,v[0],v[1]);
                const auto at=arg(4)+i*record;
                put_pointer(at,range);store32(at+unit,static_cast<std::uint32_t>(v[2]));store32(at+unit+4,static_cast<std::uint32_t>(v[3]));
            }
            store32(arg(5),static_cast<std::uint32_t>(selections.size()));
            if(selections.empty() && count)result=store?0U:tf_e_noselection;
        }else if(name=="SetSelection"){
            // (ec, ulCount, const TF_SELECTION*)
            check_cookie(context,u32(1),true);
            const auto count=u32(2);need(count<=64 && (count==0 || arg(3)!=0),e_invalidarg);
            const std::uint64_t record=x86_?12U:16U;
            const auto store=c->store;need(store!=0,tf_e_readonly);
            const auto buffer=allocate_heap(m,std::max<std::uint64_t>(1,std::uint64_t{count}*16U));need(buffer!=0,e_outofmemory);
            const auto error=code_of([&]{
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=arg(3)+i*record;
                    const auto range=range_arg(get_pointer(at),context);auto* r=range_of(range);
                    store32(buffer+i*16U,static_cast<std::uint32_t>(r->start));store32(buffer+i*16U+4,static_cast<std::uint32_t>(r->end));
                    store32(buffer+i*16U+8,static_cast<std::uint32_t>(m.load(GuestAddress{at+unit},32)));
                    store32(buffer+i*16U+12,static_cast<std::uint32_t>(m.load(GuestAddress{at+unit+4},32)));
                }
            });
            if(error){(void)free_heap(m,buffer,gs);fail(error);}
            const auto hr=co_await com(store,9,{count,buffer});
            (void)free_heap(m,buffer,gs);
            if(failed(hr))fail(static_cast<std::uint32_t>(hr));
            if(auto* x=context_of(context))x->selection_changed=true;
        }else if(name=="GetStart" || name=="GetEnd"){
            out(arg(2));check_cookie(context,u32(1),false);
            std::int32_t end=0;if(name=="GetEnd"){const auto hr=co_await end_acp(context,end);if(failed(hr))fail(static_cast<std::uint32_t>(hr));}
            put_pointer(arg(2),new_range(context,end,end));
        }else if(name=="GetActiveView" || name=="EnumViews"){
            out(arg(1));
            if(!c->view){Object o;o.kind=Kind::View;o.range.context=context;const auto view=create(std::move(o));if(auto* x=context_of(context))x->view=view;}
            const auto view=context_of(context)->view;
            if(name=="GetActiveView")give_slot(view,0,arg(1));
            else{
                hold(view);
                Object o;o.kind=Kind::Enum;o.enumeration.iid=iid_enum_context_views;o.enumeration.interfaces=true;o.enumeration.pointers={view};
                // 介面列舉持有的參考以 add_ref 計，這裡直接使用 hold 取得的那一個。
                if(const auto error=code_of([&]{hand_out(std::move(o),0,arg(1));})){(void)co_await drop(view);fail(error);}
            }
        }else if(name=="GetStatus"){
            need(arg(1)!=0,e_invalidarg);m.fill(GuestAddress{arg(1)},0,8);
            if(c->store)result=co_await com(c->store,6,{arg(1)});
            else if(c->owner)result=co_await com(c->owner,6,{arg(1)});
            else store32(arg(1),1); // 沒有文件來源：唯讀
            if(!failed(result) && (c=context_of(context)) && (c->flags&1U))store32(arg(1)+4,static_cast<std::uint32_t>(m.load(GuestAddress{arg(1)+4},32))|1U);
        }else if(name=="GetProperty" || name=="GetAppProperty"){
            out(arg(2));const auto g=read_guid(arg(1));const int mode=name=="GetProperty"?0:1;
            std::uint64_t property=0;
            if(mode==0){if(const auto f=c->properties.find(g);f!=c->properties.end())property=f->second;}
            if(!property){
                Object o;o.kind=Kind::Property;o.property.context=context;o.property.guid=g;o.property.mode=mode;
                property=create(std::move(o));
                if(mode==0)context_of(context)->properties.emplace(g,property);
                else{ // 應用程式屬性每次新建，持有內容的參考（內容不持有它，不成循環）
                    hold(context);put_pointer(arg(2),property);co_return (call.return_to(gs,0),std::optional<std::uint32_t>{});
                }
            }
            give_slot(property,0,arg(2));
        }else if(name=="TrackProperties"){
            // (const GUID** prgProp, ULONG cProp, const GUID** prgAppProp, ULONG cAppProp, ITfReadOnlyProperty**)
            out(arg(5));need(u32(2)<=64 && u32(4)<=64,e_invalidarg);
            need((u32(2)==0 || arg(1)) && (u32(4)==0 || arg(3)),e_invalidarg);
            Object o;o.kind=Kind::Property;o.property.context=context;o.property.mode=2;
            std::vector<Guid> guids;
            for(std::uint32_t i=0;i<u32(2);++i)guids.push_back(read_guid(get_pointer(arg(1)+std::uint64_t{i}*unit)));
            for(std::uint32_t i=0;i<u32(4);++i)o.property.app_tracked.push_back(read_guid(get_pointer(arg(3)+std::uint64_t{i}*unit)));
            for(const auto& g:guids){
                auto* x=context_of(context);
                std::uint64_t property=0;
                if(const auto f=x->properties.find(g);f!=x->properties.end())property=f->second;
                else{Object p;p.kind=Kind::Property;p.property.context=context;p.property.guid=g;property=create(std::move(p));context_of(context)->properties.emplace(g,property);}
                hold(property);o.property.tracked.push_back(property);
            }
            hold(context);put_pointer(arg(5),create(std::move(o))); // 追蹤屬性持有內容的參考
        }else if(name=="EnumProperties"){
            out(arg(1));std::vector<std::uint64_t> list;for(const auto& [g,p]:c->properties)list.push_back(p);
            for(const auto p:list)hold(p);
            Object o;o.kind=Kind::Enum;o.enumeration.iid=iid_enum_properties;o.enumeration.interfaces=true;o.enumeration.pointers=list;
            if(const auto error=code_of([&]{hand_out(std::move(o),0,arg(1));})){for(const auto p:list)(void)co_await drop(p);fail(error);}
        }else if(name=="GetDocumentMgr"){
            out(arg(1));
            if(c->pushed && find(c->document,Kind::DocumentMgr))give_slot(c->document,0,arg(1));else result=s_false;
        }else{ // CreateRangeBackup(ec, pRange, &backup)
            out(arg(3));check_cookie(context,u32(1),false);
            const auto range=range_arg(arg(2),context);auto* r=range_of(range);
            const auto start=r->start,end=r->end;
            Object o;o.kind=Kind::Backup;o.backup.context=context;
            if(end>start){
                const auto length=static_cast<std::uint32_t>(std::min(end-start,1<<20));
                const auto buffer=allocate_heap(m,std::uint64_t{length}*2U);need(buffer!=0,e_outofmemory);
                std::uint32_t got=0;auto hr=co_await store_text(context,start,end,buffer,length,got);
                // GetText 的輸出沒有 NUL 結尾：依回傳的字元數讀取。
                if(!failed(hr) && got){if(const auto error=code_of([&]{o.backup.text=read_utf16_counted(m,GuestAddress{buffer},got);}))hr=error;}
                (void)free_heap(m,buffer,gs);
                if(failed(hr))fail(static_cast<std::uint32_t>(hr));
            }
            // 備份記住一個會隨編輯移動的範圍，Restore(NULL) 寫回它目前的位置。
            o.backup.range=new_range(context,start,end);
            hold(context);put_pointer(arg(3),create(std::move(o)));
        }
    }else if(family==f_composition_services){
        if(name=="StartComposition"){
            // (ec, ITfRange* pCompositionRange, ITfCompositionSink* pSink, ITfComposition** ppComposition)
            out(arg(4));check_cookie(context,u32(1),true);
            const auto source=range_arg(arg(2),context);auto* r=range_of(source);
            const auto start=r->start,end=r->end;
            const auto range=new_range(context,start,end);
            Object o;o.kind=Kind::Composition;o.composition.context=context;o.composition.range=range;o.composition.client=context_of(context)->session_client;
            if(arg(3)){(void)co_await add_ref(arg(3));o.composition.sink=arg(3);}
            hold(context);
            const auto composition=create(std::move(o));
            // 組字擁有者可拒絕：OnStartComposition(view, &fOk)。
            std::uint64_t owner=0;(void)co_await composition_owner(context,owner);
            std::uint32_t ok=1;
            if(owner){
                ensure();store32(slot(at_u32),1);
                const auto hr=co_await com(owner,3,{composition+unit,slot(at_u32)});
                ok=failed(hr)?0U:static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32)},32));
                (void)co_await release(owner);
            }
            if(!ok){
                if(auto* x=find(composition,Kind::Composition))x->composition.ended=true;
                (void)co_await drop(composition);(void)co_await drop(context);
                result=0; // 被拒絕：*ppComposition＝NULL
            }else{
                auto* x=context_of(context);
                if(x){hold(composition);x->compositions.push_back(composition);}
                (void)co_await drop(context);
                put_pointer(arg(4),composition);
            }
        }else if(name=="EnumCompositions" || name=="FindComposition"){
            const bool all=name=="EnumCompositions";const auto out_at=all?arg(1):arg(3);out(out_at);
            if(!all)check_cookie(context,u32(1),false);
            std::int32_t start=0,end=0;bool filter=false;
            if(!all && arg(2)){const auto range=range_arg(arg(2),context);start=range_of(range)->start;end=range_of(range)->end;filter=true;}
            std::vector<std::uint64_t> list;
            for(const auto composition:context_of(context)->compositions)if(auto* x=find(composition,Kind::Composition)){
                auto* r=range_of(x->composition.range);
                if(!filter || (r && r->start<=end && r->end>=start))list.push_back(composition+unit);
            }
            const auto hr=co_await make_enum(iid_enum_composition_views,list,out_at);if(hr)fail(static_cast<std::uint32_t>(hr));
        }else if(name=="TakeOwnership"){
            // (ec, ITfCompositionView*, ITfCompositionSink*, ITfComposition**)
            out(arg(4));check_cookie(context,u32(1),true);
            const auto composition=owner_of(arg(2),Kind::Composition);need(composition!=0,e_invalidarg);
            auto* x=find(composition,Kind::Composition);need(x->composition.context==context && !x->composition.ended && !x->composition.ending,e_invalidarg);
            const auto old_sink=x->composition.sink;
            if(arg(3))(void)co_await add_ref(arg(3));
            x=find(composition,Kind::Composition);
            if(!x){(void)co_await release(arg(3));fail(e_unexpected);}
            x->composition.sink=arg(3);x->composition.client=context_of(context)->session_client;
            // 舊擁有者收到終止通知。
            if(old_sink){(void)co_await com(old_sink,3,{u32(1),composition});(void)co_await release(old_sink);} // ITfComposition（第 0 槽）
            give_slot(composition,0,arg(4));
        }else{ // TerminateComposition(ITfCompositionView* 或 NULL＝全部)
            std::vector<std::uint64_t> list;
            if(arg(1)){const auto composition=owner_of(arg(1),Kind::Composition);need(composition!=0,e_invalidarg);list.push_back(composition);}
            else list=context_of(context)->compositions;
            (void)co_await terminate_compositions(context,list,true);
        }
    }else if(family==f_insert){
        // InsertTextAtSelection(ec, dwFlags, pchText, cch, ITfRange**)／InsertEmbeddedAtSelection(ec, dwFlags, IDataObject*, ITfRange**)
        const bool text=name=="InsertTextAtSelection";const auto out_at=text?arg(5):arg(4);
        const auto flags=u32(2);const bool query_only=(flags&2U)!=0,no_query=(flags&1U)!=0;
        // TF_IAS_NOQUERY：不回傳範圍（ppRange 可為 NULL，回傳時設為 NULL）。
        if(no_query && !query_only){if(out_at)put_pointer(out_at,0);}else out(out_at);
        check_cookie(context,u32(1),!query_only);
        const auto store=store_of(context);need(store!=0,tf_e_readonly);
        std::uint32_t count=0;
        if(text){
            const auto cch=i32(4);
            if(cch<0){need(arg(3)!=0,e_invalidarg);count=static_cast<std::uint32_t>(read_utf16(m,GuestAddress{arg(3)},1U<<20).size());}
            else count=static_cast<std::uint32_t>(cch);
            need(count==0 || arg(3)!=0 || query_only,e_invalidarg);
        }
        ensure();store32(slot(at_u32),0);store32(slot(at_u32b),0);m.fill(GuestAddress{slot(at_rect)},0,12);
        const std::uint32_t store_flags=flags&3U;
        const auto hr=text?co_await com(store,16,{store_flags,arg(3),count,slot(at_u32),slot(at_u32b),slot(at_rect)})
                          :co_await com(store,17,{store_flags,arg(3),slot(at_u32),slot(at_u32b),slot(at_rect)});
        if(failed(hr))fail(static_cast<std::uint32_t>(hr));
        const auto start=static_cast<std::int32_t>(m.load(GuestAddress{slot(at_u32)},32));
        const auto end=static_cast<std::int32_t>(m.load(GuestAddress{slot(at_u32b)},32));
        if(!query_only){
            adjust(context,static_cast<std::int32_t>(m.load(GuestAddress{slot(at_rect)},32)),static_cast<std::int32_t>(m.load(GuestAddress{slot(at_rect+4)},32)),
                   static_cast<std::int32_t>(m.load(GuestAddress{slot(at_rect+8)},32)));
            if(auto* x=context_of(context))x->selection_changed=true;
        }
        if(!no_query || query_only)put_pointer(out_at,new_range(context,start,end));
    }else if(family==f_store_sink){
        // ITextStoreACPSink：文字存放區的通知。
        auto* c=context_of(context);
        if(name=="OnLockGranted"){
            need(!c->lock,e_unexpected);
            (void)co_await grant(context,u32(1));
        }else if(name=="OnTextChange" || name=="OnSelectionChange"){
            if(name=="OnTextChange"){
                need(arg(2)!=0,e_invalidarg);
                adjust(context,static_cast<std::int32_t>(m.load(GuestAddress{arg(2)},32)),static_cast<std::int32_t>(m.load(GuestAddress{arg(2)+4},32)),
                       static_cast<std::int32_t>(m.load(GuestAddress{arg(2)+8},32)));
            }else c->selection_changed=true;
            // 應用程式自行修改：要求非同步讀取鎖定，在其中送出 OnEndEdit。
            c=context_of(context);
            if(c && !c->lock && !c->notify_pending && c->store){
                c->notify_pending=true;
                ensure();store32(slot(at_u32d),0);
                (void)co_await com(c->store,5,{2U,slot(at_u32d)});
            }
        }else if(name=="OnLayoutChange"){
            // ITfTextLayoutSink::OnLayoutChange(context, lcode, view)
            auto* x=context_of(context);
            if(!x->view){Object o;o.kind=Kind::View;o.range.context=context;x->view=create(std::move(o));}
            const auto view=context_of(context)->view;
            (void)co_await notify(sinks_of(context,iid_text_layout_sink),3,{context,u32(1),view});
        }else if(name=="OnStatusChange"){
            (void)co_await notify(sinks_of(context,iid_status_sink),3,{context,u32(1)});
        }
        // OnAttrsChange、OnStartEditTransaction、OnEndEditTransaction：沒有需要轉送的狀態。
    }else if(family==f_single){
        // ITfSourceSingle：每個用戶端識別碼一個接收器（例如 ITfCleanupContextSink）。
        auto* o=&s.objects.at(context);
        const auto client=u32(1);const auto iid=read_guid(arg(2));
        if(name=="AdviseSingleSink"){
            need(arg(3)!=0,e_invalidarg);
            for(const auto& sink:o->sinks)need(!(sink.cookie==(client|0x80000000U) && sink.iid==iid),connect_e_advise_limit);
            std::uint64_t sink=0;(void)co_await query(arg(3),iid,sink);need(sink!=0,connect_e_cannotconnect);
            o=find(context,Kind::Context);if(!o){(void)co_await release(sink);fail(e_unexpected);}
            o->sinks.push_back({client|0x80000000U,iid,sink});
        }else{
            const auto at=std::find_if(o->sinks.begin(),o->sinks.end(),[&](const Sink& sink){return sink.cookie==(client|0x80000000U) && sink.iid==iid;});
            need(at!=o->sinks.end(),connect_e_noconnection);
            const auto sink=at->unknown;o->sinks.erase(at);(void)co_await release(sink);
        }
    }else{ // ITextStoreACPServices
        if(name=="CreateRange"){out(arg(3));put_pointer(arg(3),new_range(context,i32(1),i32(2)));}
        else result=e_notimpl; // 屬性序列化（Serialize／Unserialize／ForceLoadProperty）
    }
}else if(kind==Kind::Range){
    auto* r=range_of(self);const auto context=r->context;
    need(context!=0 && context_of(context)!=nullptr,tf_e_disconnected);
    if(name=="GetText"){
        // (ec, dwFlags, WCHAR* pchText, ULONG cchMax, ULONG* pcch)
        need(arg(5)!=0,e_invalidarg);store32(arg(5),0);check_cookie(context,u32(1),false);
        need(arg(3)!=0 || u32(4)==0,e_invalidarg);
        const auto flags=u32(2);const auto start=r->start;
        std::int32_t end=r->end;
        if(flags&2U){const auto hr=co_await end_acp(context,end);if(failed(hr))fail(static_cast<std::uint32_t>(hr));} // TF_TF_IGNOREEND
        std::uint32_t got=0;
        const auto hr=co_await store_text(context,start,end,arg(3),u32(4),got);
        if(failed(hr))fail(static_cast<std::uint32_t>(hr));
        store32(arg(5),got);
        if((flags&1U) && (r=range_of(self))){r->start+=static_cast<std::int32_t>(got);if(r->end<r->start)r->end=r->start;} // TF_TF_MOVESTART
    }else if(name=="SetText"){
        // (ec, dwFlags, const WCHAR* pchText, LONG cch)
        check_cookie(context,u32(1),true);
        auto count=i32(4);
        if(count<0){need(arg(3)!=0,e_invalidarg);count=static_cast<std::int32_t>(read_utf16(m,GuestAddress{arg(3)},1U<<20).size());}
        need(count==0 || arg(3)!=0,e_invalidarg);
        const auto start=r->start,end=r->end;
        const auto hr=co_await store_set_text(context,u32(2)&1U,start,end,arg(3),static_cast<std::uint32_t>(count));
        if(failed(hr))fail(static_cast<std::uint32_t>(hr));
        // 範圍涵蓋新文字。
        if((r=range_of(self))){r->start=start;r->end=start+count;}
    }else if(name=="GetFormattedText"){
        out(arg(2));check_cookie(context,u32(1),false);result=e_notimpl; // IDataObject 格式化文字
    }else if(name=="GetEmbedded"){
        // (ec, REFGUID rguidService, REFIID riid, IUnknown** ppunk)
        out(arg(4));check_cookie(context,u32(1),false);
        const auto store=store_of(context);need(store!=0,tf_e_noobject);
        result=co_await com(store,13,{static_cast<std::uint32_t>(r->start),arg(2),arg(3),arg(4)});
    }else if(name=="InsertEmbedded"){
        // (ec, dwFlags, IDataObject*)
        check_cookie(context,u32(1),true);need(arg(3)!=0,e_invalidarg);
        const auto store=store_of(context);need(store!=0,tf_e_readonly);
        ensure();m.fill(GuestAddress{slot(at_rect)},0,12);
        const auto start=r->start,end=r->end;
        const auto hr=co_await com(store,15,{u32(2),static_cast<std::uint32_t>(start),static_cast<std::uint32_t>(end),arg(3),slot(at_rect)});
        if(failed(hr))fail(static_cast<std::uint32_t>(hr));
        adjust(context,static_cast<std::int32_t>(m.load(GuestAddress{slot(at_rect)},32)),static_cast<std::int32_t>(m.load(GuestAddress{slot(at_rect+4)},32)),
               static_cast<std::int32_t>(m.load(GuestAddress{slot(at_rect+8)},32)));
    }else if(name=="ShiftStart" || name=="ShiftEnd"){
        // (ec, LONG cchReq, LONG* pcch, const TF_HALTCOND* pHalt)
        need(arg(3)!=0,e_invalidarg);store32(arg(3),0);check_cookie(context,u32(1),false);
        std::int32_t length=0;const auto hr=co_await end_acp(context,length);if(failed(hr))fail(static_cast<std::uint32_t>(hr));
        r=range_of(self);need(r!=nullptr,e_unexpected);
        const bool start_side=name=="ShiftStart";
        const auto from=start_side?r->start:r->end;
        auto target=static_cast<std::int32_t>(std::clamp<std::int64_t>(std::int64_t{from}+i32(2),0,length));
        if(arg(4)){
            const auto halt_range=get_pointer(arg(4));
            if(halt_range){
                const auto halt=anchor(range_arg(halt_range,context),static_cast<std::uint32_t>(m.load(GuestAddress{arg(4)+unit},32)));
                if(target>from && halt>from && halt<target)target=halt;
                if(target<from && halt<from && halt>target)target=halt;
            }
        }
        r=range_of(self);
        if(start_side){r->start=target;if(r->end<r->start)r->end=r->start;}
        else{r->end=target;if(r->start>r->end)r->start=r->end;}
        store32(arg(3),static_cast<std::uint32_t>(target-from));
    }else if(name=="ShiftStartToRange" || name=="ShiftEndToRange"){
        check_cookie(context,u32(1),false);
        const auto position=anchor(range_arg(arg(2),context),u32(3));
        if(name=="ShiftStartToRange"){r->start=position;if(r->end<r->start)r->end=r->start;}
        else{r->end=position;if(r->start>r->end)r->start=r->end;}
    }else if(name=="ShiftStartRegion" || name=="ShiftEndRegion"){
        // 沒有隱藏文字區域。
        need(arg(3)!=0,e_invalidarg);check_cookie(context,u32(1),false);store32(arg(3),1);
    }else if(name=="IsEmpty"){
        need(arg(2)!=0,e_invalidarg);check_cookie(context,u32(1),false);store32(arg(2),r->start==r->end?1U:0U);
    }else if(name=="Collapse"){
        check_cookie(context,u32(1),false);need(u32(2)<=1,e_invalidarg);
        if(u32(2))r->start=r->end;else r->end=r->start;
    }else if(name=="IsEqualStart" || name=="IsEqualEnd" || name=="CompareStart" || name=="CompareEnd"){
        // (ec, ITfRange* pWith, TfAnchor aPos, BOOL*／LONG*)
        need(arg(4)!=0,e_invalidarg);check_cookie(context,u32(1),false);
        const auto other=anchor(range_arg(arg(2),context),u32(3));
        const auto mine=name.ends_with("Start")?r->start:r->end;
        if(name.starts_with("IsEqual"))store32(arg(4),mine==other?1U:0U);
        else store32(arg(4),static_cast<std::uint32_t>(mine<other?-1:mine>other?1:0));
    }else if(name=="AdjustForInsert"){
        // (ec, ULONG cchInsert, BOOL* pfInsertOk)
        need(arg(3)!=0,e_invalidarg);store32(arg(3),0);check_cookie(context,u32(1),false);
        const auto store=store_of(context);
        if(store){
            ensure();store32(slot(at_u32),0);store32(slot(at_u32b),0);
            const auto start=r->start,end=r->end;
            const auto hr=co_await com(store,7,{static_cast<std::uint32_t>(start),static_cast<std::uint32_t>(end),u32(2),slot(at_u32),slot(at_u32b)});
            if(failed(hr))fail(static_cast<std::uint32_t>(hr));
            const auto first=static_cast<std::int32_t>(m.load(GuestAddress{slot(at_u32)},32)),last=static_cast<std::int32_t>(m.load(GuestAddress{slot(at_u32b)},32));
            // 結果為 -1 表示不可插入。
            if(first>=0 && last>=first){if((r=range_of(self))){r->start=first;r->end=last;}store32(arg(3),1);}
        }
    }else if(name=="GetGravity"){
        need(arg(1)!=0 && arg(2)!=0,e_invalidarg);store32(arg(1),r->gravity_start);store32(arg(2),r->gravity_end);
    }else if(name=="SetGravity"){
        check_cookie(context,u32(1),false);need(u32(2)<=1 && u32(3)<=1,e_invalidarg);r->gravity_start=u32(2);r->gravity_end=u32(3);
    }else if(name=="Clone"){
        out(arg(1));const auto copy=*r;
        const auto clone=new_range(context,copy.start,copy.end);
        if(auto* x=range_of(clone)){x->gravity_start=copy.gravity_start;x->gravity_end=copy.gravity_end;}
        put_pointer(arg(1),clone);
    }else if(name=="GetContext"){
        out(arg(1));give_slot(context,0,arg(1));
    }else if(name=="GetExtent"){
        need(arg(1)!=0 && arg(2)!=0,e_invalidarg);store32(arg(1),static_cast<std::uint32_t>(r->start));store32(arg(2),static_cast<std::uint32_t>(r->end-r->start));
    }else{ // SetExtent(acpAnchor, cch)
        need(i32(1)>=0 && i32(2)>=0,e_invalidarg);
        std::int32_t length=0;const auto hr=co_await end_acp(context,length);if(failed(hr))fail(static_cast<std::uint32_t>(hr));
        need(std::int64_t{i32(1)}+i32(2)<=length,tf_e_invalidpos);
        if((r=range_of(self))){r->start=i32(1);r->end=i32(1)+i32(2);}
    }
}else if(kind==Kind::Property){
    auto* p=&s.objects.at(self).property;const auto context=p->context;
    need(context_of(context)!=nullptr,tf_e_disconnected);
    const int mode=p->mode;
    // 範圍參數的起訖（NULL 表示整份文件）。
    const auto extent_of=[&](std::uint64_t pointer,std::int32_t& start,std::int32_t& end)->Task{
        if(pointer){
            std::uint32_t error=code_of([&]{const auto range=range_arg(pointer,context);start=range_of(range)->start;end=range_of(range)->end;});
            co_return std::uint64_t{error};
        }
        start=0;co_return co_await end_acp(context,end);
    };
    if(name=="GetType"){need(arg(1)!=0,e_invalidarg);write_guid(arg(1),p->guid);}
    else if(name=="GetContext"){out(arg(1));give_slot(context,0,arg(1));}
    else if(name=="EnumRanges"){
        // (ec, IEnumTfRanges**, ITfRange* pTargetRange)
        out(arg(2));check_cookie(context,u32(1),false);
        std::int32_t start=0,end=0;
        if(const auto hr=co_await extent_of(arg(3),start,end);failed(hr))fail(static_cast<std::uint32_t>(hr));
        p=&s.objects.at(self).property;
        std::vector<std::pair<std::int32_t,std::int32_t>> pieces;
        if(mode==0){for(const auto& span:p->spans)if(span.end>start && span.start<end)pieces.emplace_back(std::max(span.start,start),std::min(span.end,end));}
        else pieces.emplace_back(start,end);
        std::vector<std::uint64_t> ranges;for(const auto& [first,last]:pieces)ranges.push_back(new_range(context,first,last));
        Object o;o.kind=Kind::Enum;o.enumeration.iid=iid_enum_ranges;o.enumeration.interfaces=true;o.enumeration.pointers=ranges;
        if(const auto error=code_of([&]{hand_out(std::move(o),0,arg(2));})){for(const auto x:ranges)(void)co_await drop(x);fail(error);}
    }else if(name=="GetValue"){
        // (ec, ITfRange*, VARIANT*)
        need(arg(3)!=0,e_invalidarg);m.fill(GuestAddress{arg(3)},0,variant_size);check_cookie(context,u32(1),false);
        std::int32_t start=0,end=0;
        {const auto range=range_arg(arg(2),context);start=range_of(range)->start;end=range_of(range)->end;}
        if(mode==0){
            // 單一區段完整涵蓋範圍才有值；否則 VT_EMPTY。
            std::uint64_t value=0;
            for(const auto& span:p->spans)if(span.start<=start && span.end>=end && span.start<span.end){value=span.value;break;}
            if(value)result=co_await variant_copy(arg(3),value);
        }else if(mode==1){
            // 應用程式屬性：RequestAttrsAtPosition(acp, 1, &guid, 0) → RetrieveRequestedAttrs(1, TS_ATTRVAL*, &fetched)。
            const auto store=store_of(context);
            if(store){
                ensure();m.write(GuestAddress{slot(at_guid)},p->guid);
                auto hr=co_await com(store,19,{static_cast<std::uint32_t>(start),1,slot(at_guid),0});
                if(!failed(hr)){
                    const std::uint64_t record=x86_?40U:48U;
                    const auto buffer=allocate_heap(m,record);need(buffer!=0,e_outofmemory);m.fill(GuestAddress{buffer},0,record);
                    store32(slot(at_u32),0);
                    hr=co_await com(store,22,{1,buffer,slot(at_u32)});
                    if(!failed(hr) && m.load(GuestAddress{slot(at_u32)},32)){
                        Guid id{};m.read(GuestAddress{buffer},id);
                        // 值的擁有權移交給呼叫端（逐位元複製 VARIANT）。
                        std::vector<std::uint8_t> bytes(variant_size);m.read(GuestAddress{buffer+24},std::span(bytes));
                        if(id==p->guid)m.write(GuestAddress{arg(3)},bytes);
                        else (void)co_await api("oleaut32.dll","VariantClear",{buffer+24});
                    }
                    (void)free_heap(m,buffer,gs);
                }
                if(failed(hr))result=hr;
            }
        }else{
            // 追蹤屬性：VT_UNKNOWN＝IEnumTfPropertyValue（TF_PROPERTYVAL：guidId、varValue）。
            const std::size_t element=x86_?32U:40U;
            std::vector<std::vector<std::uint8_t>> records;std::vector<std::uint64_t> values;
            const auto tracked=p->tracked;const auto app=p->app_tracked;
            for(const auto property:tracked){
                auto* q=find(property,Kind::Property);if(!q)continue;
                std::vector<std::uint8_t> record(element,0);std::copy(q->property.guid.begin(),q->property.guid.end(),record.begin());
                const auto v=variant_alloc();values.push_back(v);records.push_back(record);
                std::uint64_t value=0;
                for(const auto& span:q->property.spans)if(span.start<=start && span.end>=end && span.start<span.end){value=span.value;break;}
                if(value)(void)co_await variant_copy(v,value);
            }
            for(const auto& g:app){
                std::vector<std::uint8_t> record(element,0);std::copy(g.begin(),g.end(),record.begin());
                values.push_back(variant_alloc());records.push_back(record);
            }
            Object o;o.kind=Kind::Enum;o.enumeration.iid=iid_enum_property_values;o.enumeration.element=element;o.enumeration.records=std::move(records);
            o.enumeration.variants=values;o.enumeration.variant_offset=16;
            std::uint64_t enumerator=0;
            if(const auto error=code_of([&]{enumerator=create(std::move(o));})){for(const auto v:values)(void)co_await variant_free(v);fail(error);}
            m.store(GuestAddress{arg(3)},16,vt_unknown);put_pointer(arg(3)+8,enumerator);
        }
    }else{
        need(mode==0,e_notimpl);
        if(name=="FindRange"){
            // (ec, ITfRange* pRange, ITfRange** ppRange, TfAnchor aPos)
            out(arg(3));check_cookie(context,u32(1),false);
            const auto position=anchor(range_arg(arg(2),context),u32(4));
            p=&s.objects.at(self).property;
            const auto at=std::find_if(p->spans.begin(),p->spans.end(),[&](const Span& span){
                return u32(4)?span.start<position && span.end>=position:span.start<=position && span.end>position;});
            if(at==p->spans.end())result=s_false;
            else put_pointer(arg(3),new_range(context,at->start,at->end));
        }else if(name=="SetValueStore"){
            check_cookie(context,u32(1),true);result=e_notimpl; // ITfPropertyStore（文字服務自訂的值儲存）
        }else if(name=="SetValue" || name=="Clear"){
            // SetValue(ec, ITfRange*, const VARIANT*)／Clear(ec, ITfRange* 或 NULL)
            check_cookie(context,u32(1),true);
            std::int32_t start=0,end=0;
            if(const auto hr=co_await extent_of(arg(2),start,end);failed(hr))fail(static_cast<std::uint32_t>(hr));
            std::uint64_t value=0;
            if(name=="SetValue"){
                need(arg(3)!=0 && arg(2)!=0,e_invalidarg);
                const auto type=static_cast<std::uint16_t>(m.load(GuestAddress{arg(3)},16));
                need(type==vt_i4 || type==vt_bstr || type==vt_unknown || type==vt_empty,e_invalidarg);
                need(start<end || type==vt_empty,e_invalidarg);
                if(type!=vt_empty){
                    value=variant_alloc();
                    const auto hr=co_await variant_copy(value,arg(3));
                    if(failed(hr)){(void)co_await variant_free(value);fail(static_cast<std::uint32_t>(hr));}
                }
            }
            p=&find(self,Kind::Property)->property;
            // 移除與 [start,end) 重疊的部分（切開跨越邊界的區段）。
            std::vector<Span> kept;std::vector<std::uint64_t> freed,copies;
            for(const auto& span:p->spans){
                if(span.end<=start || span.start>=end){kept.push_back(span);continue;}
                if(span.start<start)kept.push_back({span.start,start,span.value});
                if(span.end>end){
                    if(span.start<start)copies.push_back(kept.size());
                    kept.push_back({end,span.end,span.value});
                }
                if(span.start>=start && span.end<=end)freed.push_back(span.value);
            }
            // 同一區段被切成兩段：後段要有自己的 VARIANT。
            std::vector<std::uint64_t> pending_copies;
            for(std::size_t i=0;i<copies.size();++i)pending_copies.push_back(variant_alloc());
            for(std::size_t i=0;i<copies.size();++i){
                const auto source=kept[copies[i]].value;
                (void)co_await variant_copy(pending_copies[i],source);
                kept[copies[i]].value=pending_copies[i];
            }
            if(value)kept.push_back({start,end,value});
            std::sort(kept.begin(),kept.end(),[](const Span& a,const Span& b){return a.start<b.start;});
            if(auto* x=find(self,Kind::Property))x->property.spans=std::move(kept);
            for(const auto v:freed)(void)co_await variant_free(v);
        }
    }
}else if(kind==Kind::View){
    const auto context=s.objects.at(self).range.context;
    auto* c=context_of(context);need(c!=nullptr,tf_e_disconnected);
    const auto store=c->store,owner=c->owner;
    // 檢視 Cookie：ITextStoreACP::GetActiveView。
    std::uint32_t view=0;
    if(store){ensure();store32(slot(at_u32c),0);if(!failed(co_await com(store,24,{slot(at_u32c)})))view=static_cast<std::uint32_t>(m.load(GuestAddress{slot(at_u32c)},32));}
    if(name=="GetRangeFromPoint"){
        // (ec, const POINT*, DWORD dwFlags, ITfRange**)
        out(arg(4));check_cookie(context,u32(1),false);need(arg(2)!=0,e_invalidarg);
        ensure();store32(slot(at_u32),0);
        const auto hr=store?co_await com(store,25,{view,arg(2),u32(3),slot(at_u32)}):owner?co_await com(owner,3,{arg(2),u32(3),slot(at_u32)}):std::uint64_t{tf_e_nolayout};
        if(failed(hr))fail(static_cast<std::uint32_t>(hr));
        const auto acp=static_cast<std::int32_t>(m.load(GuestAddress{slot(at_u32)},32));
        put_pointer(arg(4),new_range(context,acp,acp));
    }else if(name=="GetTextExt"){
        // (ec, ITfRange*, RECT*, BOOL* pfClipped)
        need(arg(3)!=0 && arg(4)!=0,e_invalidarg);check_cookie(context,u32(1),false);
        const auto range=range_arg(arg(2),context);const auto start=range_of(range)->start,end=range_of(range)->end;
        result=store?co_await com(store,26,{view,static_cast<std::uint32_t>(start),static_cast<std::uint32_t>(end),arg(3),arg(4)})
              :owner?co_await com(owner,4,{static_cast<std::uint32_t>(start),static_cast<std::uint32_t>(end),arg(3),arg(4)}):std::uint64_t{tf_e_nolayout};
    }else if(name=="GetScreenExt"){
        need(arg(1)!=0,e_invalidarg);
        result=store?co_await com(store,27,{view,arg(1)}):owner?co_await com(owner,5,{arg(1)}):std::uint64_t{tf_e_nolayout};
    }else{ // GetWnd
        need(arg(1)!=0,e_invalidarg);put_pointer(arg(1),0);
        result=store?co_await com(store,28,{view,arg(1)}):owner?co_await com(owner,7,{arg(1)}):std::uint64_t{s_false};
    }
}else if(kind==Kind::Composition){
    auto* o=&s.objects.at(self).composition;const auto context=o->context;
    if(name=="GetRange"){
        out(arg(1));need(!o->ended,e_unexpected);
        auto* r=range_of(o->range);need(r!=nullptr,e_unexpected);
        const auto start=r->start,end=r->end;
        put_pointer(arg(1),new_range(context,start,end));
    }else if(name=="GetOwnerClsid"){
        need(arg(1)!=0,e_invalidarg);Guid clsid{};
        for(const auto& [g,id]:s.client_ids)if(id==o->client)clsid=g;
        write_guid(arg(1),clsid);
    }else if(name=="ShiftStart" || name=="ShiftEnd"){
        // (ec, ITfRange* pNewStart／pNewEnd)
        check_cookie(context,u32(1),true);need(!o->ended,e_unexpected);
        const auto source=range_arg(arg(2),context);const auto range=o->range;auto* r=range_of(range);need(r!=nullptr,e_unexpected);
        auto start=r->start,end=r->end;
        if(name=="ShiftStart")start=range_of(source)->start;else end=range_of(source)->end;
        need(start<=end,e_invalidarg);
        // 變更前通知組字擁有者 OnUpdateComposition(ITfCompositionView, 組字更新後涵蓋的範圍)。
        std::uint64_t owner=0;(void)co_await composition_owner(context,owner);
        if(owner){
            const auto updated=new_range(context,start,end);
            (void)co_await com(owner,4,{self+unit,updated});(void)co_await release(owner);
            (void)co_await drop(updated);
        }
        if(auto* x=range_of(range)){x->start=start;x->end=end;}
    }else{ // EndComposition(ec)
        check_cookie(context,u32(1),true);
        (void)co_await end_composition(self,false,u32(1));
    }
}else if(kind==Kind::EditRecord){
    const auto record=s.objects.at(self).record;
    if(name=="GetSelectionStatus"){need(arg(1)!=0,e_invalidarg);store32(arg(1),record.selection?1U:0U);}
    else{
        // GetTextAndPropertyUpdates(dwFlags, const GUID** prgProperties, ULONG cProperties, IEnumTfRanges**)：
        // 文字更新以變更後的範圍回報（TF_GTP_INCL_TEXT＝1 或無屬性時包含文字；屬性的值變更未個別追蹤，同樣回報文字變更處）。
        out(arg(4));need(u32(3)==0 || arg(2)!=0,e_invalidarg);
        need(context_of(record.context)!=nullptr,tf_e_disconnected);
        std::vector<std::uint64_t> ranges;
        for(const auto& edit:record.edits)ranges.push_back(new_range(record.context,edit.start,edit.new_end));
        Object o;o.kind=Kind::Enum;o.enumeration.iid=iid_enum_ranges;o.enumeration.interfaces=true;o.enumeration.pointers=ranges;
        if(const auto error=code_of([&]{hand_out(std::move(o),0,arg(4));})){for(const auto x:ranges)(void)co_await drop(x);fail(error);}
    }
}else if(kind==Kind::Backup){
    // Restore(ec, ITfRange* 或 NULL)：把備份的文字寫回（NULL 時寫回原範圍）。
    const auto backup=s.objects.at(self).backup;const auto context=backup.context;
    check_cookie(context,u32(1),true);
    std::int32_t start=0,end=0;
    if(auto* own=range_of(backup.range)){start=own->start;end=own->end;}
    if(arg(2)){const auto range=range_arg(arg(2),context);start=range_of(range)->start;end=range_of(range)->end;}
    const auto bytes=utf16_bytes(backup.text);
    const auto buffer=allocate_heap(m,std::max<std::size_t>(bytes.size(),2));need(buffer!=0,e_outofmemory);
    m.write(GuestAddress{buffer},bytes);
    const auto hr=co_await store_set_text(context,0,start,end,buffer,static_cast<std::uint32_t>(backup.text.size()));
    (void)free_heap(m,buffer,gs);
    if(failed(hr))fail(static_cast<std::uint32_t>(hr));
}
