// IHTMLWindow2（ShowModelessHTMLDialog、IHTMLWindow2::open 傳回）：由 windows_mshtml.cpp 的協程內含入。
// 可用：arg、finish、s、unit、bits、mask、vsize、load_pointer、put_pointer、method、user32、valid、scratch、bstr_text、bstr_alloc、
// variant_text、variant_js、write_variant、dialog_view、modal_dialog、modeless_dialog、web_dialog。
// 物件只持有檢視鍵與序號：對話框關閉（WM_DESTROY）後檢視即回收，closed 為 true，需要頁面的操作傳回 E_ACCESSDENIED。
{
    const auto self=arg(0);
    const auto oleaut=[&](std::string_view symbol){return resolve("oleaut32.dll",symbol).value;};
    if(name=="AddRef" || name=="Release"){
        const auto found=s.windows.find(self);if(found==s.windows.end())co_return finish(0);
        if(name=="AddRef")co_return finish(++found->second.refs);
        const auto left=--found->second.refs;if(left)co_return finish(left);
        // 最後一次 Release：清除值槽（處理常式等介面引用）並釋放物件；不關閉對話框（與 Windows 相同）。
        const auto slots=found->second.slots;s.windows.erase(found);
        for(unsigned i=0;i<window_slots;++i)(void)co_await service_callback::call(oleaut("VariantClear"),{slots+std::uint64_t{i}*vsize});
        (void)free_heap(memory,slots,state);(void)free_heap(memory,self,state);co_return finish(0);
    }
    if(!s.windows.contains(self))co_return finish(e_unexpected);
    const auto object=[&]()->MshtmlWindow*{const auto f=s.windows.find(self);return f==s.windows.end()?nullptr:&f->second;};
    // 物件仍開啟的檢視（序號相符、視窗存在且未進入關閉）；已關閉時為 {0,nullptr}。co_await 之後須重新取得。
    const auto live_of=[&](std::uint64_t target)->std::pair<std::uint64_t,MshtmlView*>{
        const auto o=s.windows.find(target);if(o==s.windows.end())return {0,nullptr};const auto f=s.views.find(o->second.view);
        if(f==s.views.end() || f->second.serial!=o->second.serial || !f->second.window || f->second.ended)return {0,nullptr};
        return {f->first,&f->second};
    };
    const auto live=[&]{return live_of(self);};
    // 腳本排入檢視的待執行佇列（頁面提交前呼叫也不會遺失）；文件已就緒時立即送出這一段。傳回 HRESULT。
    // 上限只計算尚未送出者；已送出但尚未 ack 的腳本只為頁面自行導覽時重送而保留，超過上限時從最舊的捨棄。
    const auto script_for=[&](std::uint64_t target,const std::u16string& code)->std::uint32_t{
        const auto [key,view]=live_of(target);if(!view || !view->native || !native_gui_)return e_accessdenied;
        std::size_t pending=0,pending_chars=0;
        for(auto it=view->scripts.rbegin();it!=view->scripts.rend() && it->first>view->sent;++it){++pending;pending_chars+=it->second.size();}
        if(pending>=script_count_limit || pending_chars+code.size()>script_char_limit)return e_outofmemory;
        view->scripts.emplace_back(++view->next_script,code);view->script_chars+=code.size();
        while(view->scripts.size()>1 && view->scripts.front().first<=view->sent &&
              (view->scripts.size()>script_count_limit || view->script_chars>script_char_limit)){
            view->script_chars-=view->scripts.front().second.size();view->scripts.pop_front();
        }
        if(view->ready){flush_scripts(*native_gui_,key,*view,s,false,view->sent);view->sent=view->next_script;}
        return 0;
    };
    const auto script=[&](const std::u16string& code){return script_for(self,code);};
    // 宿主導覽（navigate、open 的目標視窗）：res: 模組換成新網址的計數；舊文件標記為離開中，尚未執行的腳本屬於舊文件而丟棄。
    const auto navigate_window=[&](std::uint64_t target,const std::u16string& url)->service_callback::Task<std::uint32_t>{
        auto module_key=co_await acquire_module(url);
        const auto [key,view]=live_of(target);
        if(!view){(void)co_await release_module(module_key);co_return e_accessdenied;}
        auto previous=std::exchange(view->module,std::move(module_key));
        view->url=url;view->ready=false;view->scripts.clear();view->script_chars=0;view->sent=view->next_script;
        if(view->native && native_gui_){
            native_gui_->webview_script(key,u"if(window.__x64armBoot)window.__x64armBoot.leave();");
            native_gui_->webview_navigate(key,url);
        }
        (void)co_await release_module(previous);
        co_return 0U;
    };
    // javascript: 網址的程式碼（百分比解碼）；不是 javascript: 時為 nullopt。
    const auto javascript_url=[](std::u16string_view raw)->std::optional<std::u16string>{
        const auto text=trimmed(raw);if(scheme_of(text)!=u"javascript")return std::nullopt;
        return unpercent_lenient(text.substr(text.find(u':')+1));
    };
    const auto language_ok=[](std::u16string_view language){
        const auto l=lowered(trimmed(language));return l.empty() || l==u"javascript" || l==u"jscript" || l==u"ecmascript" || l.starts_with(u"javascript1.");
    };
    const auto zero=[&](std::uint64_t p,std::size_t n)->bool{if(!valid(p,n,Access::Write))return false;memory.write(GuestAddress{p},Bytes(n,0));return true;};
    const auto number=[](std::int64_t value){return ascii(std::to_string(value));};
    // 關閉要求：與關閉按鈕相同，由 DialogProc 的頁面訊息協程呼叫 onbeforeunload／onunload 後銷毀視窗。
    const auto request_close=[&](MshtmlView& view){
        view.close_requested=true;
        if(!view.signaled){view.signaled=true;GuiMessage notice;notice.window=view.window;notice.message=wm_web;enqueue_gui_message(notice);}
    };
    static constexpr std::array<std::string_view,window_slots> slot_names{"opener","offscreenBuffering","onfocus","onblur","onload",
        "onbeforeunload","onunload","onhelp","onerror","onresize","onscroll"};

    if(name=="QueryInterface"){
        if(!valid(arg(2),unit,Access::Write))co_return finish(e_pointer);
        put_pointer(arg(2),0);if(!valid(arg(1),16,Access::Read))co_return finish(e_invalidarg);
        std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{arg(1)},iid);
        if(iid!=iid_unknown && iid!=iid_dispatch && iid!=iid_frames2 && iid!=iid_window2)co_return finish(e_nointerface);
        ++object()->refs;put_pointer(arg(2),self);co_return finish(0);
    }
    if(name=="GetTypeInfoCount"){if(!zero(arg(1),4))co_return finish(e_invalidarg);co_return finish(0);}
    if(name=="GetTypeInfo"){if(arg(3) && valid(arg(3),unit,Access::Write))put_pointer(arg(3),0);co_return finish(disp_bad_index);}
    if(name=="GetIDsOfNames"){
        const auto names=arg(2),ids=arg(5);const auto count=static_cast<std::uint32_t>(arg(3));
        if(!count)co_return finish(0);
        if(count>64 || !valid(names,std::size_t{unit}*count,Access::Read) || !valid(ids,4ULL*count,Access::Write))co_return finish(e_invalidarg);
        std::uint32_t id=0xFFFFFFFFU;
        if(const auto first=load_pointer(names)&mask){
            const auto text=lowered(read_utf16_truncated(memory,GuestAddress{first},256));
            for(const auto& [member,dispid]:window_members)if(member==text){id=dispid;break;}
        }
        memory.store(GuestAddress{ids},32,id);for(std::uint32_t i=1;i<count;++i)memory.store(GuestAddress{ids+4ULL*i},32,0xFFFFFFFFU);
        co_return finish(id==0xFFFFFFFFU || count>1?disp_unknown_name:0U);
    }
    // ==== IDispatch::Invoke：依 window_invoke 轉為呼叫本物件的 vtable 方法（同一份實作）====
    if(name=="Invoke"){
        const auto dispid=static_cast<std::uint32_t>(arg(1));const auto flags=static_cast<std::uint32_t>(arg(4))&0xFFFFU;
        const auto params=arg(5),result=arg(6),arg_error=arg(8);
        if(!valid(arg(2),16,Access::Read) || !valid(params,2ULL*unit+8,Access::Read))co_return finish(e_invalidarg);
        {std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{arg(2)},iid);if(iid!=std::array<std::uint8_t,16>{})co_return finish(disp_unknown_interface);}
        const WindowMember* member=nullptr;for(const auto& m:window_invoke)if(m.dispid==dispid){member=&m;break;}
        if(!member)co_return finish(disp_member_not_found);
        const auto rgvarg=load_pointer(params)&mask,named=load_pointer(params+unit)&mask;
        const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{params+2ULL*unit},32));
        const auto named_count=static_cast<std::uint32_t>(memory.load(GuestAddress{params+2ULL*unit+4},32));
        if(count>32 || named_count>count || (count && !valid(rgvarg,std::size_t{count}*vsize,Access::Read)) ||
           (named_count && !valid(named,4ULL*named_count,Access::Read)))co_return finish(e_invalidarg);
        if(result && !zero(result,vsize))co_return finish(e_pointer);
        const auto positional=count-named_count;
        // 第 i 個位置引數（rgvarg 反序）；缺少或為 VT_ERROR＝DISP_E_PARAMNOTFOUND（省略的選用引數）時為 0。
        const auto parameter=[&](std::uint32_t i)->std::uint64_t{
            if(i>=positional)return 0;const auto at=rgvarg+std::uint64_t{count-1-i}*vsize;
            if(memory.load(GuestAddress{at},16)==10 && static_cast<std::uint32_t>(memory.load(GuestAddress{at+8},32))==disp_param_not_found)return 0;
            return at;
        };
        std::vector<std::uint64_t> temps;std::uint32_t hr=disp_member_not_found,bad=UINT32_MAX;bool failed=false;
        const auto temporary=[&]()->std::uint64_t{const auto t=scratch.allocate(vsize);if(t){memory.write(GuestAddress{t},Bytes(vsize,0));temps.push_back(t);}return t;};
        // 位置引數 i 以 VariantChangeType 轉型；傳回暫存 VARIANT（0＝省略或失敗，失敗時設定 hr）。
        const auto convert=[&](std::uint32_t i,std::uint16_t vt,bool optional)->service_callback::Task<std::uint64_t>{
            const auto source=parameter(i);
            if(!source){if(!optional){failed=true;hr=disp_param_not_optional;}co_return 0;}
            const auto tmp=temporary();if(!tmp){failed=true;hr=e_outofmemory;co_return 0;}
            if(static_cast<std::uint32_t>(co_await service_callback::call(oleaut("VariantChangeType"),{tmp,source,0,vt}))){
                failed=true;hr=disp_type_mismatch;bad=count-1-i;co_return 0;
            }
            co_return tmp;
        };
        const auto text_arg=[&](std::uint32_t i,bool optional)->service_callback::Task<std::uint64_t>{
            const auto tmp=co_await convert(i,8,optional);co_return tmp?load_pointer(tmp+8)&mask:0;
        };
        const auto long_arg=[&](std::uint32_t i,bool optional)->service_callback::Task<std::uint64_t>{
            const auto tmp=co_await convert(i,3,optional);co_return tmp?memory.load(GuestAddress{tmp+8},32):0;
        };
        // 取得的單一值（型別 kind：1 BSTR、3 LONG、4 VARIANT_BOOL、5 IDispatch、6 IUnknown）放入 pVarResult；沒有結果位置時釋放。
        const auto deliver=[&](std::uint8_t kind,std::uint64_t value)->service_callback::Task<bool>{
            const std::uint16_t vt=kind==1?8:kind==3?3:kind==4?11:kind==5?9:13;
            if(result){
                memory.store(GuestAddress{result},16,vt);
                if(kind==3)memory.store(GuestAddress{result+8},32,memory.load(GuestAddress{value},32));
                else if(kind==4)memory.store(GuestAddress{result+8},16,memory.load(GuestAddress{value},16));
                else put_pointer(result+8,load_pointer(value)&mask);
                co_return true;
            }
            if(kind==1)(void)co_await service_callback::call(oleaut("SysFreeString"),{load_pointer(value)&mask});
            else if(kind>=5)if(const auto p=load_pointer(value)&mask)(void)co_await service_callback::call(method(p,2),{p});
            co_return false;
        };
        const auto out_value=[&]()->std::uint64_t{const auto t=scratch.allocate(8);if(t)memory.write(GuestAddress{t},Bytes(8,0));return t;};
        const auto out_variant=[&]()->std::uint64_t{return result?result:temporary();};
        if(flags&(4U|8U)){
            // 屬性設定：唯一的具名引數必須是 DISPID_PROPERTYPUT。
            if(member->put<0)hr=disp_member_not_found;
            else if(named_count!=1 || static_cast<std::int32_t>(memory.load(GuestAddress{named},32))!=-3)hr=disp_param_not_found;
            else if(count!=1)hr=disp_bad_param_count;
            else if(member->put_kind==1){
                const auto tmp=temporary();
                if(!tmp)hr=e_outofmemory;
                else if(static_cast<std::uint32_t>(co_await service_callback::call(oleaut("VariantChangeType"),{tmp,rgvarg,0,8}))){hr=disp_type_mismatch;bad=0;}
                else hr=static_cast<std::uint32_t>(co_await service_callback::call(method(self,static_cast<unsigned>(member->put)),{self,load_pointer(tmp+8)&mask}));
            }else{
                // VARIANT 傳值：先解參考；x64 傳暫存位址，x86 以 4 個 DWORD 放在堆疊。
                const auto tmp=temporary();
                if(!tmp)hr=e_outofmemory;
                else if(!(hr=static_cast<std::uint32_t>(co_await service_callback::call(oleaut("VariantCopyInd"),{tmp,rgvarg})))){
                    std::vector<std::uint64_t> values{self};
                    if(x86_)for(unsigned k=0;k<4;++k)values.push_back(memory.load(GuestAddress{tmp+4ULL*k},32));else values.push_back(tmp);
                    hr=static_cast<std::uint32_t>(co_await service_callback::call(method(self,static_cast<unsigned>(member->put)),std::move(values)));
                }
            }
        }else if((flags&2U) && member->get>=0){
            const auto getter=method(self,static_cast<unsigned>(member->get));
            if(positional)hr=disp_bad_param_count;
            else if(member->get_kind==2){
                const auto target=out_variant();
                hr=target?static_cast<std::uint32_t>(co_await service_callback::call(getter,{self,target})):e_outofmemory;
            }else if(const auto value=out_value();!value)hr=e_outofmemory;
            else if(!(hr=static_cast<std::uint32_t>(co_await service_callback::call(getter,{self,value}))))(void)co_await deliver(member->get_kind,value);
        }else if((flags&1U) && member->call>=0){
            static constexpr std::array<std::uint32_t,13> limits{0,1,1,2,1,2,3,2,0,3,1,4,3};
            const auto target=method(self,static_cast<unsigned>(member->call));const auto kind=member->call_kind;
            if(named_count)hr=disp_no_named_args;
            else if(positional>limits[kind])hr=disp_bad_param_count;
            else switch(kind){
            case 0:hr=static_cast<std::uint32_t>(co_await service_callback::call(target,{self}));break;
            case 1:{   // alert(訊息可省略)、navigate(url)
                const auto text=co_await text_arg(0,dispid==1105);
                if(!failed)hr=static_cast<std::uint32_t>(co_await service_callback::call(target,{self,text}));
                break;
            }
            case 2:{
                const auto id=co_await long_arg(0,false);
                if(!failed)hr=static_cast<std::uint32_t>(co_await service_callback::call(target,{self,id}));
                break;
            }
            case 3:{
                const auto x=co_await long_arg(0,false);if(failed)break;const auto y=co_await long_arg(1,false);if(failed)break;
                hr=static_cast<std::uint32_t>(co_await service_callback::call(target,{self,x,y}));break;
            }
            case 4:case 8:{   // confirm(message) → VARIANT_BOOL；toString() → BSTR
                const auto text=kind==4?co_await text_arg(0,true):0;if(failed)break;
                const auto value=out_value();if(!value){hr=e_outofmemory;break;}
                hr=static_cast<std::uint32_t>(co_await service_callback::call(target,kind==4?std::vector<std::uint64_t>{self,text,value}:std::vector<std::uint64_t>{self,value}));
                if(!hr)(void)co_await deliver(kind==4?4:1,value);break;
            }
            case 5:case 7:{   // prompt(message, default) → VARIANT；execScript(code, language) → VARIANT
                const auto first=co_await text_arg(0,kind==5);if(failed)break;const auto second=co_await text_arg(1,true);if(failed)break;
                const auto target_variant=out_variant();if(!target_variant){hr=e_outofmemory;break;}
                hr=static_cast<std::uint32_t>(co_await service_callback::call(target,{self,first,second,target_variant}));break;
            }
            case 6:{   // setTimeout／setInterval(expression, msec, language) → LONG
                const auto code=co_await text_arg(0,false);if(failed)break;const auto delay=co_await long_arg(1,true);if(failed)break;
                const auto value=out_value();if(!value){hr=e_outofmemory;break;}
                hr=static_cast<std::uint32_t>(co_await service_callback::call(target,{self,code,delay,parameter(2),value}));
                if(!hr)(void)co_await deliver(3,value);break;
            }
            case 9:{   // showModalDialog(url, arguments, options) → VARIANT
                const auto url=co_await text_arg(0,false);if(failed)break;
                const auto target_variant=out_variant();if(!target_variant){hr=e_outofmemory;break;}
                hr=static_cast<std::uint32_t>(co_await service_callback::call(target,{self,url,parameter(1),parameter(2),target_variant}));break;
            }
            case 10:{   // item(index) → VARIANT
                const auto target_variant=out_variant();if(!target_variant){hr=e_outofmemory;break;}
                hr=static_cast<std::uint32_t>(co_await service_callback::call(target,{self,parameter(0),target_variant}));break;
            }
            case 11:{   // open(url, name, features, replace) → IHTMLWindow2
                const auto url=co_await text_arg(0,true);if(failed)break;const auto window_name=co_await text_arg(1,true);if(failed)break;
                const auto features=co_await text_arg(2,true);if(failed)break;
                const auto replace_value=co_await convert(3,11,true);if(failed)break;
                const auto value=out_value();if(!value){hr=e_outofmemory;break;}
                hr=static_cast<std::uint32_t>(co_await service_callback::call(target,{self,url,window_name,features,
                    replace_value?memory.load(GuestAddress{replace_value+8},16):0,value}));
                if(!hr)(void)co_await deliver(5,value);break;
            }
            case 12:{   // showHelp(url, helpArg, features)
                const auto url=co_await text_arg(0,false);if(failed)break;const auto features=co_await text_arg(2,true);if(failed)break;
                const auto help=temporary();if(!help){hr=e_outofmemory;break;}
                if(const auto source=parameter(1))(void)co_await service_callback::call(oleaut("VariantCopyInd"),{help,source});
                std::vector<std::uint64_t> values{self,url};
                if(x86_)for(unsigned k=0;k<4;++k)values.push_back(memory.load(GuestAddress{help+4ULL*k},32));else values.push_back(help);
                values.push_back(features);
                hr=static_cast<std::uint32_t>(co_await service_callback::call(target,std::move(values)));break;
            }
            default:hr=disp_member_not_found;break;
            }
        }
        for(const auto t:temps)(void)co_await service_callback::call(oleaut("VariantClear"),{t});
        if(bad!=UINT32_MAX && arg_error && valid(arg_error,4,Access::Write))memory.store(GuestAddress{arg_error},32,bad);
        co_return finish(hr);
    }

    // ==== 屬性 ====
    if(name.starts_with("put_") || name.starts_with("get_")){
        const bool put=name.starts_with("put_");const auto member=name.substr(4);
        // 值槽屬性（VARIANT）：opener、offscreenBuffering、9 個事件處理常式。
        if(const auto at=std::find(slot_names.begin(),slot_names.end(),member);at!=slot_names.end()){
            const auto index=static_cast<unsigned>(at-slot_names.begin());
            if(put){
                // 新值先複製到暫存，再與值槽交換後清除舊值（處理常式釋放時可能重新進入本物件）。
                const auto fresh=scratch.allocate(vsize),old=scratch.allocate(vsize);if(!fresh || !old)co_return finish(e_outofmemory);
                memory.write(GuestAddress{fresh},Bytes(vsize,0));
                if(const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(oleaut("VariantCopy"),{fresh,arg(1)})))co_return finish(hr);
                const auto* o=object();
                if(!o){(void)co_await service_callback::call(oleaut("VariantClear"),{fresh});co_return finish(e_unexpected);}
                const auto target=o->slots+std::uint64_t{index}*vsize;
                Bytes previous(vsize),next(vsize);memory.read(GuestAddress{target},previous);memory.read(GuestAddress{fresh},next);
                memory.write(GuestAddress{old},previous);memory.write(GuestAddress{target},next);
                (void)co_await service_callback::call(oleaut("VariantClear"),{old});
                co_return finish(0);
            }
            if(!zero(arg(1),vsize))co_return finish(e_pointer);
            const auto target=object()->slots+std::uint64_t{index}*vsize;
            if(member=="offscreenBuffering" && memory.load(GuestAddress{target},16)==0){   // 預設值 "auto"
                const auto bstr=bstr_alloc(u"auto");if(!bstr)co_return finish(e_outofmemory);
                memory.store(GuestAddress{arg(1)},16,8);put_pointer(arg(1)+8,bstr);co_return finish(0);
            }
            co_return finish(static_cast<std::uint32_t>(co_await service_callback::call(oleaut("VariantCopy"),{arg(1),target})));
        }
        if(member=="name" || member=="status" || member=="defaultStatus"){
            auto* o=object();auto& field=member=="name"?o->name:member=="status"?o->status:o->default_status;
            if(put){
                field=bstr_text(arg(1)&mask,4096);o->pushed|=member=="name"?1U:member=="status"?2U:4U;
                // 已就緒的文件立即套用；尚未就緒時在文件 'ready' 時套用（之後每份新文件也會重新套用）。
                if(const auto [key,view]=live();view && view->ready && view->native && native_gui_)flush_scripts(*native_gui_,key,*view,s,true,view->next_script);
                co_return finish(0);
            }
            if(!valid(arg(1),unit,Access::Write))co_return finish(e_pointer);
            const auto bstr=field.empty()?0:bstr_alloc(field);if(!field.empty() && !bstr)co_return finish(e_outofmemory);
            put_pointer(arg(1),bstr);co_return finish(0);
        }
        if(put)co_return finish(e_notimpl);
        if(member=="frames" || member=="parent" || member=="self" || member=="top" || member=="window"){
            // 非模態對話框是頂層視窗：frames、parent、self、top、window 都是本物件。
            if(!valid(arg(1),unit,Access::Write))co_return finish(e_pointer);
            ++object()->refs;put_pointer(arg(1),self);co_return finish(0);
        }
        if(member=="length"){if(!zero(arg(1),4))co_return finish(e_pointer);co_return finish(0);}   // frames 集合為空
        if(member=="closed"){
            if(!zero(arg(1),2))co_return finish(e_pointer);
            memory.store(GuestAddress{arg(1)},16,live().second?0U:0xFFFFU);co_return finish(0);
        }
        if(!valid(arg(1),unit,Access::Write))co_return finish(e_pointer);
        put_pointer(arg(1),0);
        if(member=="event")co_return finish(0);   // 不在事件處理期間：NULL
        // document、location、history、navigator、screen、Image、Option、clientInformation、external、_newEnum：無法取得。
        co_return finish(e_notimpl);
    }

    // ==== 方法 ====
    if(name=="item"){if(arg(2) && !zero(arg(2),vsize))co_return finish(e_pointer);co_return finish(e_invalidarg);}   // frames 集合為空
    if(name=="toString"){
        if(!valid(arg(1),unit,Access::Write))co_return finish(e_pointer);
        const auto bstr=bstr_alloc(u"[object Window]");if(!bstr)co_return finish(e_outofmemory);put_pointer(arg(1),bstr);co_return finish(0);
    }
    if(name=="close"){
        if(const auto [key,view]=live();view){(void)key;request_close(*view);}
        co_return finish(0);
    }
    if(name=="setTimeout" || name=="setInterval"){
        // (expression, msec, language VARIANT*, timerID*)：計時器在頁面內執行（間接 eval，全域範圍），識別碼由宿主配置。
        if(!zero(arg(4),4))co_return finish(e_pointer);
        std::u16string language;bool readable=true;
        try{if(arg(3)){const auto vt=memory.load(GuestAddress{arg(3)},16);if(vt!=0 && vt!=10 && vt!=8 && vt!=(0x4000|8))readable=false;else language=variant_text(arg(3),64);}}
        catch(const MemoryFault&){readable=false;}
        if(!readable || !language_ok(language))co_return finish(e_invalidarg);
        auto* o=object();o->next_timer=o->next_timer>=0x7FFFFFFEU?1U:o->next_timer+1U;const auto id=number(o->next_timer);
        const auto code=js_string(bstr_text(arg(1)&mask,1U<<20));const auto delay=number(std::max<std::int32_t>(static_cast<std::int32_t>(arg(2)),0));
        const bool interval=name=="setInterval";
        const auto body=interval?u"t["+id+u"]=setInterval(function(){(0,eval)("+code+u");},"+delay+u");"
                                :u"t["+id+u"]=setTimeout(function(){delete t["+id+u"];(0,eval)("+code+u");},"+delay+u");";
        if(const auto hr=script(u"(function(){var t=window.__x64armTimers||(window.__x64armTimers={});"+body+u"})();"))co_return finish(hr);
        memory.store(GuestAddress{arg(4)},32,o->next_timer);co_return finish(0);
    }
    if(name=="clearTimeout" || name=="clearInterval"){
        const auto id=number(static_cast<std::int32_t>(arg(1)));const auto clear=name=="clearTimeout"?u"clearTimeout":u"clearInterval";
        (void)script(u"(function(){var t=window.__x64armTimers;if(t&&t["+id+u"]!==undefined){"+std::u16string(clear)+u"(t["+id+u"]);delete t["+id+u"];}})();");
        co_return finish(0);
    }
    if(name=="execScript"){
        // (code, language, pvarRet)：只支援 JavaScript／JScript；結果固定為 VT_EMPTY（網頁檢視不同步傳回結果）。
        if(arg(3) && !zero(arg(3),vsize))co_return finish(e_pointer);
        if(!language_ok(bstr_text(arg(2)&mask,64)))co_return finish(e_invalidarg);
        if(const auto hr=script(bstr_text(arg(1)&mask,1U<<22)))co_return finish(hr);
        co_return finish(0);
    }
    if(name=="scroll" || name=="scrollTo" || name=="scrollBy"){
        const auto x=number(static_cast<std::int32_t>(arg(1))),y=number(static_cast<std::int32_t>(arg(2)));
        if(const auto hr=script(u"window."+std::u16string(name=="scrollBy"?u"scrollBy":u"scrollTo")+u"("+x+u","+y+u");"))co_return finish(hr);
        co_return finish(0);
    }
    if(name=="alert" || name=="confirm" || name=="prompt"){
        const std::uint32_t kind=name=="alert"?0U:name=="confirm"?1U:2U;
        const auto output=kind==1?arg(2):kind==2?arg(3):0;
        if(kind==1 && !zero(output,2))co_return finish(e_pointer);
        if(kind==2 && !zero(output,vsize))co_return finish(e_pointer);
        const auto [key,view]=live();(void)key;if(!view)co_return finish(e_accessdenied);
        const auto owner=view->window;
        auto answer=co_await web_dialog(state,memory,scratch,owner,kind,bstr_text(arg(1)&mask,dialog_text_limit),kind==2?bstr_text(arg(2)&mask,dialog_text_limit):std::u16string{});
        if(kind==1 && answer.first)memory.store(GuestAddress{output},16,0xFFFFU);
        if(kind==2){
            if(!answer.first){memory.store(GuestAddress{output},16,1);co_return finish(0);}   // 取消：VT_NULL
            const auto bstr=bstr_alloc(answer.second);if(!bstr)co_return finish(e_outofmemory);
            memory.store(GuestAddress{output},16,8);put_pointer(output+8,bstr);
        }
        co_return finish(0);
    }
    if(name=="navigate"){
        // 相對網址依目前文件的網址（頁面 'ready' 回報）解析；javascript: 在目前文件執行。
        const auto [key,view]=live();(void)key;if(!view)co_return finish(e_accessdenied);
        const auto text=bstr_text(arg(1)&mask,32767);
        if(const auto code=javascript_url(text))co_return finish(script(*code));
        const auto url=resolve_url(view->url,text,runtime_.current_directory);if(!url)co_return finish(e_invalidarg);
        co_return finish(co_await navigate_window(self,*url));
    }
    if(name=="focus" || name=="blur"){
        const auto [key,view]=live();if(!view)co_return finish(0);
        const auto window=view->window;const bool focus=name=="focus";
        if(focus)(void)co_await service_callback::call(user32("SetActiveWindow"),{window});
        else (void)co_await service_callback::call(user32("SetWindowPos"),{window,1,0,0,0,0,0x13});   // HWND_BOTTOM｜NOSIZE｜NOMOVE｜NOACTIVATE
        if(focus)if(const auto [again,current]=live();current && current->native && native_gui_)native_gui_->webview_focus(again);
        co_return finish(0);
    }
    if(name=="moveTo" || name=="moveBy" || name=="resizeTo" || name=="resizeBy"){
        const auto [key,view]=live();(void)key;if(!view)co_return finish(e_accessdenied);
        const auto window=view->window;const auto w=gui_.windows.find(window);if(w==gui_.windows.end())co_return finish(e_accessdenied);
        const auto insets=gui_frame_insets(w->second);
        const double a=static_cast<std::int32_t>(arg(1)),b=static_cast<std::int32_t>(arg(2));
        double x=w->second.x,y=w->second.y,cx=static_cast<double>(w->second.width)+insets.left+insets.right,cy=static_cast<double>(w->second.height)+insets.top+insets.bottom;
        std::uint32_t flags=0x14U;
        if(name=="moveTo"){x=a;y=b;flags|=1U;}else if(name=="moveBy"){x+=a;y+=b;flags|=1U;}
        else if(name=="resizeTo"){cx=a;cy=b;flags|=2U;}else{cx+=a;cy+=b;flags|=2U;}
        (void)co_await service_callback::call(user32("SetWindowPos"),{window,0,static_cast<std::uint32_t>(pixels(x,-32768,32767)),static_cast<std::uint32_t>(pixels(y,-32768,32767)),
            static_cast<std::uint32_t>(pixels(cx,1,32767)),static_cast<std::uint32_t>(pixels(cy,1,32767)),flags});
        co_return finish(0);
    }
    if(name=="open"){
        // (url, name, features, replace, ppWindow)：_self／_top／_parent 在本對話框導覽；其他另開非模態網頁對話框（features 的 width／height／left／top）。
        // 目標名稱：_self／_top／_parent＝本視窗；與開啟中視窗的 name 相同＝該視窗（區分大小寫）；其他（含 _blank）另開新視窗，
        // 新視窗的 name 為目標名稱、opener 為本視窗。javascript: 網址在目標視窗的文件執行。
        if(!valid(arg(5),unit,Access::Write))co_return finish(e_pointer);
        put_pointer(arg(5),0);
        const auto [key,view]=live();(void)key;if(!view)co_return finish(e_accessdenied);
        const auto text=bstr_text(arg(1)&mask,32767),target_name=bstr_text(arg(2)&mask,256),features=bstr_text(arg(3)&mask,4096);
        const auto code=javascript_url(text);
        std::optional<std::u16string> url;
        if(!code){url=resolve_url(view->url,text.empty()?std::u16string(u"about:blank"):text,runtime_.current_directory);if(!url)co_return finish(e_invalidarg);}
        const auto target=lowered(trimmed(target_name));
        std::uint64_t existing=0;
        if(target==u"_self" || target==u"_top" || target==u"_parent")existing=self;
        else if(!target_name.empty() && target_name.front()!=u'_')
            for(const auto& [candidate,w]:s.windows)if(w.name==target_name && live_of(candidate).second){existing=candidate;break;}
        if(existing){
            // URL 為空：只傳回既有視窗，不導覽。
            std::uint32_t hr=0;
            if(code)hr=script_for(existing,*code);else if(!trimmed(text).empty())hr=co_await navigate_window(existing,*url);
            if(hr)co_return finish(hr);
            const auto o=s.windows.find(existing);if(o==s.windows.end())co_return finish(e_accessdenied);
            ++o->second.refs;put_pointer(arg(5),existing);co_return finish(0);
        }
        auto [opened,style]=dialog_view(url?*url:std::u16string(u"about:blank"),u"undefined",parse_options(features,true),true);
        const auto [hr,created]=co_await modeless_dialog(0,runtime_.image.base,std::move(opened),style,true);
        if(hr)co_return finish(hr);
        if(const auto fresh=s.windows.find(created);fresh!=s.windows.end()){
            if(!target_name.empty() && target_name.front()!=u'_'){fresh->second.name=target_name;fresh->second.pushed|=1U;}
            // opener：新視窗值槽 0＝VT_DISPATCH 本物件（持有一個參考，清除值槽時以 Release 釋放）。
            if(const auto me=s.windows.find(self);me!=s.windows.end()){
                memory.store(GuestAddress{fresh->second.slots},16,9);put_pointer(fresh->second.slots+8,self);++me->second.refs;
            }
            if(code)(void)script_for(created,*code);
        }
        put_pointer(arg(5),created);
        co_return finish(0);
    }
    if(name=="showModalDialog"){
        // (url, varArgIn*, varOptions*, varArgOut*)：以本對話框為擁有者的模態網頁對話框。
        const auto [key,view]=live();(void)key;if(!view)co_return finish(e_accessdenied);
        const auto owner=view->window;
        const auto url=resolve_url(view->url,bstr_text(arg(1)&mask,32767),runtime_.current_directory);if(!url)co_return finish(e_invalidarg);
        std::u16string arguments,options;bool readable=true;
        try{arguments=variant_js(arg(2));options=variant_text(arg(3),4096);}catch(const MemoryFault&){readable=false;}
        if(!readable)co_return finish(e_invalidarg);
        if(arg(4) && !zero(arg(4),vsize))co_return finish(e_pointer);
        auto [opened,style]=dialog_view(*url,arguments,parse_options(options),false);
        const auto [hr,returned]=co_await modal_dialog(owner,runtime_.image.base,std::move(opened),style,0);
        if(hr || !arg(4))co_return finish(hr);
        std::uint32_t status=0;
        try{status=write_variant(arg(4),returned);}catch(const MemoryFault&){status=e_pointer;}
        co_return finish(status);
    }
    if(name=="showHelp"){
        // (helpURL, helpArg, features)：說明頁以非模態網頁對話框顯示（helpArg 不使用；CHM 說明檔不支援）。
        const auto [key,view]=live();(void)key;
        const auto base=view?view->url:std::u16string{};
        const auto url=resolve_url(base,bstr_text(arg(1)&mask,32767),runtime_.current_directory);if(!url)co_return finish(e_invalidarg);
        const auto features=bstr_text(arg(3)&mask,4096);   // WindowsCall 已計入 helpArg 的 x86 堆疊大小
        auto [opened,style]=dialog_view(*url,u"undefined",parse_options(features),false);
        const auto [hr,created]=co_await modeless_dialog(0,runtime_.image.base,std::move(opened),style,false);(void)created;
        co_return finish(hr);
    }
    co_return finish(e_notimpl);
}
