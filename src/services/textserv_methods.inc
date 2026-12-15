// textserv_methods.inc：ITextServices 的方法與訊息處理（由 windows_textserv.cpp 引入，位於 namespace x64arm 內）。
// 需要呼叫主機（ITextHost）、EDITSTREAM 回呼或彙總外部物件的方法以服務續行執行；純查詢訊息直接在宿主端完成。
std::optional<std::uint32_t> WindowsServices::invoke_textserv(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const std::string_view family=service.family,name=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!textserv_)textserv_=std::make_shared<TextServicesState>();
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    // 續行完成後以進入點狀態重入一次取回結果；不重做前置副作用。
    if(service_callback::completed(this,threads_.current,"TextServ",state))
        return nested_continuation(state,memory,"TextServ",[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{
            throw HostCallFault("文字服務續行不應重新開始");});

    // 單次方法呼叫的工作環境：主機回呼、GDI 巢狀服務、繪製與編輯操作。
    struct Ctx {
        WindowsServices& self;GuestState& s;GuestMemory& m;std::shared_ptr<TextObject> o;unsigned unit;std::uint8_t bits;
        struct Colors {std::uint32_t window{0xffffffU},text{},highlight{0xd77800U},highlight_text{0xffffffU},gray{0x808080U};};
        bool alive() const {return o->block!=0;}
        bool x86() const {return unit==4;}
        std::uint64_t load(std::uint64_t p) const {return m.load(GuestAddress{p},bits);}
        std::uint32_t load32(std::uint64_t p) const {return static_cast<std::uint32_t>(m.load(GuestAddress{p},32));}
        void store32(std::uint64_t p,std::uint64_t v){m.store(GuestAddress{p},32,static_cast<std::uint32_t>(v));}
        void store_ptr(std::uint64_t p,std::uint64_t v){m.store(GuestAddress{p},bits,v);}
        std::array<std::int32_t,4> read_rect(std::uint64_t p) const {
            return {s32(m.load(GuestAddress{p},32)),s32(m.load(GuestAddress{p+4},32)),s32(m.load(GuestAddress{p+8},32)),s32(m.load(GuestAddress{p+12},32))};
        }
        void write_rect(std::uint64_t p,const std::array<std::int32_t,4>& r){for(unsigned i=0;i<4;++i)store32(p+4U*i,static_cast<std::uint32_t>(r[i]));}
        void write_units(std::uint64_t p,std::u16string_view text,bool nul){
            std::vector<std::uint8_t> bytes;bytes.reserve(2*text.size()+2);
            for(const auto c:text){bytes.push_back(static_cast<std::uint8_t>(c));bytes.push_back(static_cast<std::uint8_t>(c>>8));}
            if(nul){bytes.push_back(0);bytes.push_back(0);}
            if(!bytes.empty())m.write(GuestAddress{p},bytes);
        }
        std::u16string read_text(std::uint64_t p) const {return p?read_utf16(m,GuestAddress{p},std::size_t{1}<<24):std::u16string{};}
        std::string read_narrow(std::uint64_t p) const {
            std::string out;if(!p)return out;
            for(std::size_t i=0;i<(std::size_t{1}<<26);++i){const auto c=static_cast<char>(m.load(GuestAddress{p+i},8));if(!c)break;out.push_back(c);}
            return out;
        }
        std::uint64_t gdi(std::string_view f,std::initializer_list<std::uint64_t> a){return self.nested_service(s,m,"gdi32.dll",f,a);}
        std::uint64_t user(std::string_view f,std::initializer_list<std::uint64_t> a){return self.nested_service(s,m,"user32.dll",f,a);}
        std::uint64_t kernel(std::string_view f,std::initializer_list<std::uint64_t> a){return self.nested_service(s,m,"kernel32.dll",f,a);}
        void layout(){ensure_layout(*o,self.native_gui_.get());}
        // 以客體可見的匯出呼叫（可回呼客體，例如 WM_DESTROYCLIPBOARD、延遲轉譯）；結果依位元數截斷
        service_callback::BasicCall<std::uint64_t> api(std::string_view dll,std::string_view f,std::vector<std::uint64_t> a){
            return service_callback::call_value(self.resolve(dll,f).value,std::move(a));
        }
        std::uint64_t value(std::uint64_t v) const {return bits==32?(v&0xffffffffU):v;}
        // ITextHost 方法（vtable 索引；x86 thiscall）
        service_callback::BasicCall<std::uint64_t> host(unsigned index,std::vector<std::uint64_t> args){
            GuestCallback cb;cb.target=load(load(o->host)+index*unit);
            cb.arguments.reserve(args.size()+1);cb.arguments.push_back(o->host);cb.arguments.insert(cb.arguments.end(),args.begin(),args.end());
            cb.x86_register_arguments=x86()?1U:0U;
            return service_callback::call_native(std::move(cb));
        }
        // TxNotify：header 時前置 NMHDR（hwndFrom、idFrom 為 0，code 為通知碼）
        service_callback::Task<std::uint64_t> notify(std::uint32_t code,std::vector<std::uint8_t> payload,bool header){
            GuestScratch scratch(self,m,s);std::uint64_t block=0;
            if(header || !payload.empty()){
                const auto nm=header?3U*unit:0U;
                block=scratch.allocate(nm+payload.size()+8);
                if(!block)co_return e_outofmemory;
                if(header)store32(block+2U*unit,code);
                if(!payload.empty())m.write(GuestAddress{block+nm},payload);
            }
            const auto hr=co_await host(38,{code,block});
            co_return hr&0xffffffffU;
        }
        void put(std::vector<std::uint8_t>& out,unsigned offset,std::uint64_t value,unsigned width) const {
            for(unsigned i=0;i<width && offset+i<out.size();++i)out[offset+i]=static_cast<std::uint8_t>(value>>(8*i));
        }
        // ENPROTECTED／ENLINK 在 NMHDR 之後的欄位：msg、wParam、lParam、CHARRANGE（richedit.h 以 4 位元組封裝）
        std::vector<std::uint8_t> range_payload(std::uint32_t msg,std::uint64_t w,std::uint64_t l,std::size_t first,std::size_t last) const {
            std::vector<std::uint8_t> out(4U+2U*unit+8U,0);
            put(out,0,msg,4);put(out,4,w,unit);put(out,4+unit,l,unit);put(out,4+2*unit,first,4);put(out,4+2*unit+4,last,4);
            return out;
        }
        service_callback::Task<bool> allowed(std::uint32_t msg,std::uint64_t w,std::uint64_t l,std::size_t first,std::size_t last){
            auto& t=*o;
            if(!(t.event_mask&enm_protected))co_return true;
            const auto size=t.doc.size();first=std::min(first,size);last=std::min(last,size);
            const bool touches=first<last?t.doc.range_has(first,last,rt::cfe_protected):
                (first>0 && first<size && (t.doc.format_at(first-1).effects&rt::cfe_protected) && (t.doc.format_at(first).effects&rt::cfe_protected));
            if(!touches)co_return true;
            const auto hr=co_await notify(en_protected,range_payload(msg,w,l,first,last),true);
            co_return alive() && hr==0;
        }
        service_callback::Task<Colors> colors(){
            Colors c;
            c.window=static_cast<std::uint32_t>(co_await host(28,{5}));
            c.text=static_cast<std::uint32_t>(co_await host(28,{8}));
            c.highlight=static_cast<std::uint32_t>(co_await host(28,{13}));
            c.highlight_text=static_cast<std::uint32_t>(co_await host(28,{14}));
            c.gray=static_cast<std::uint32_t>(co_await host(28,{17}));
            co_return c;
        }
        // 向主機重新取得屬性（建立時與 OnTxPropertyBitsChange）
        service_callback::Task<int> refresh(std::uint32_t mask,bool password){
            GuestScratch scratch(self,m,s);const auto cell=scratch.allocate(32);if(!cell)co_return 0;
            const auto ansi=process_ansi_codepage();
            if(mask&1U){
                store32(cell,0);const auto hr=co_await host(37,{property_bits,cell});if(!alive())co_return 0;
                if(!failed(hr))o->props=load32(cell)&property_bits;
            }
            if(password){
                m.store(GuestAddress{cell},16,0);const auto hr=co_await host(32,{cell});if(!alive())co_return 0;
                if(hr==s_ok){const auto c=static_cast<char16_t>(m.load(GuestAddress{cell},16));if(c)o->password=c;}
            }
            if(mask&txt_maxlengthchange){
                store32(cell,UINT32_MAX);const auto hr=co_await host(30,{cell});if(!alive())co_return 0;
                if(!failed(hr))o->max_length=load32(cell);
            }
            if(mask&txt_scrollbarchange){
                store32(cell,0);const auto hr=co_await host(31,{cell});if(!alive())co_return 0;
                if(!failed(hr)){o->scrollbars=load32(cell);o->bars.fill(-1);}
            }
            if(mask&txt_charformatchange){
                store_ptr(cell,0);const auto hr=co_await host(26,{cell});if(!alive())co_return 0;
                if(!failed(hr))if(const auto f=read_char_format(m,load(cell),ansi)){
                    o->doc.set_default_format(f->first,f->second);
                    if(!rich(*o))o->doc.set_char_format(0,o->doc.size(),f->first,f->second);
                    o->typing_format.reset();
                }
            }
            if(mask&txt_paraformatchange){
                store_ptr(cell,0);const auto hr=co_await host(27,{cell});if(!alive())co_return 0;
                if(!failed(hr))if(const auto f=read_para_format(m,load(cell))){
                    o->doc.set_default_paragraph(f->first,f->second);
                    if(!rich(*o))o->doc.set_para_format(0,o->doc.size(),f->first,f->second);
                }
            }
            if(mask&txt_selbarchange){
                store32(cell,0);const auto hr=co_await host(41,{cell});if(!alive())co_return 0;
                if(!failed(hr)){o->selbar_himetric=s32(load32(cell));o->selbar=std::max(0,himetric_to_pixels(o->selbar_himetric,o->dpi));}
            }
            if(mask&txt_viewinsetchange){
                m.fill(GuestAddress{cell},0,16);const auto hr=co_await host(25,{cell});if(!alive())co_return 0;
                if(!failed(hr)){o->inset_himetric=read_rect(cell);for(unsigned i=0;i<4;++i)o->inset[i]=std::max(0,himetric_to_pixels(o->inset_himetric[i],o->dpi));}
            }
            if(mask&txt_backstylechange){
                store32(cell,1);const auto hr=co_await host(29,{cell});if(!alive())co_return 0;
                if(!failed(hr))o->back_style=load32(cell);
            }
            if(mask&txt_clientrectchange){
                m.fill(GuestAddress{cell},0,16);const auto hr=co_await host(24,{cell});if(!alive())co_return 0;
                if(!failed(hr)){o->client=read_rect(cell);o->client_known=true;}
            }
            o->dirty=true;
            co_return 0;
        }
        service_callback::Task<int> update_bars(){
            auto& t=*o;
            for(std::uint32_t bar=0;bar<2;++bar){ // SB_HORZ 0、SB_VERT 1
                if(!alive())co_return 0;
                if(!(t.scrollbars&(bar?ws_vscroll:ws_hscroll)))continue;
                const auto content=bar?t.layout.height:content_width(t);const auto page=bar?view_height(t):view_width(t);
                const auto maximum=std::max(0,content-page);const auto position=bar?t.scroll_y:t.scroll_x;
                const bool need=maximum>0,keep=(t.scrollbars&es_disablenoscroll)!=0;
                const auto base=static_cast<std::size_t>(bar*3);
                const auto shown=(need || keep)?(need?2:1):0;
                if(t.bars[base]!=shown){
                    const bool was_shown=t.bars[base]>0;t.bars[base]=shown;
                    if((shown>0)!=was_shown || t.bars[base+1]<0)(void)co_await host(5,{bar,shown>0?1U:0U});
                    if(!alive())co_return 0;
                    if(keep)(void)co_await host(6,{bar,need?0U:3U}); // ESB_ENABLE_BOTH／ESB_DISABLE_BOTH
                    if(!alive())co_return 0;
                }
                if(!shown)continue;
                if(t.bars[base+1]!=maximum){t.bars[base+1]=maximum;(void)co_await host(7,{bar,0,sx(maximum),1});if(!alive())co_return 0;}
                if(t.bars[base+2]!=position){t.bars[base+2]=position;(void)co_await host(8,{bar,sx(position),1});if(!alive())co_return 0;}
            }
            co_return 0;
        }
        service_callback::Task<int> update_caret(){
            auto& t=*o;
            const bool want=t.focused && t.in_place && smin(t)==smax(t);
            if(!want){
                if(t.caret_shown){t.caret_shown=false;(void)co_await host(12,{0});}
                co_return 0;
            }
            const auto c=rt::caret_at(t.layout,t.active);const auto p=point_of(t,t.active);const auto h=std::max(c.height,1);
            if(!t.caret_shown || t.caret_height!=h){
                (void)co_await host(11,{0,1,sx(h)});if(!alive())co_return 0; // TxCreateCaret(NULL, 1, h)：新插入點為隱藏狀態
                t.caret_height=h;
                (void)co_await host(13,{sx(p[0]),sx(p[1])});if(!alive())co_return 0;
                (void)co_await host(12,{1});t.caret_shown=true;
            }else (void)co_await host(13,{sx(p[0]),sx(p[1])});
            co_return 0;
        }
        // 處理結果通知主機：捲動、重繪、捲軸、插入點與 EN_* 通知
        service_callback::Task<int> apply(Effects fx){
            if(!alive())co_return 0;
            auto& t=*o;
            if(fx.request_focus){(void)co_await host(18,{});if(!alive())co_return 0;}
            if(fx.capture_on){(void)co_await host(17,{1});if(!alive())co_return 0;}
            if(fx.capture_off){(void)co_await host(17,{0});if(!alive())co_return 0;}
            layout();
            const auto before_x=t.scroll_x,before_y=t.scroll_y;
            if(fx.scroll)scroll_to_caret(t);else clamp_scroll(t);
            const bool scrolled=before_x!=t.scroll_x || before_y!=t.scroll_y;
            if(fx.text && (t.event_mask&enm_update)){(void)co_await notify(en_update,{},false);if(!alive())co_return 0;layout();}
            if(fx.redraw || fx.text || fx.selection || scrolled){
                (void)co_await host(9,{0,1});if(!alive())co_return 0; // TxInvalidateRect(NULL, TRUE)
                (void)co_await host(10,{1});if(!alive())co_return 0;  // TxViewChange(TRUE)
            }
            if(fx.bars || fx.text || scrolled){(void)co_await update_bars();if(!alive())co_return 0;}
            if(fx.caret || fx.focus_in || fx.focus_out || scrolled || fx.text){(void)co_await update_caret();if(!alive())co_return 0;}
            if(fx.focus_in){(void)co_await notify(en_setfocus,{},false);if(!alive())co_return 0;}
            if(fx.focus_out){(void)co_await notify(en_killfocus,{},false);if(!alive())co_return 0;}
            const std::pair current{smin(t),smax(t)};
            if(current!=t.notified){
                t.notified=current;
                if(t.event_mask&enm_selchange){
                    std::vector<std::uint8_t> payload(12,0); // SELCHANGE 在 NMHDR 之後：CHARRANGE、seltyp
                    put(payload,0,current.first,4);put(payload,4,current.second,4);
                    std::uint32_t type=0;if(current.second>current.first)type=current.second-current.first>1?5U:1U; // SEL_TEXT|SEL_MULTICHAR
                    put(payload,8,type,2);
                    (void)co_await notify(en_selchange,std::move(payload),true);if(!alive())co_return 0;
                }
            }
            if(fx.text && (t.event_mask&enm_change)){
                std::vector<std::uint8_t> payload(4U+unit,0);put(payload,0,1,4); // CHANGENOTIFY{CN_TEXTCHANGED, NULL}（4 位元組封裝）
                // 與 RichEdit 相同：回呼期間暫時移除 ENM_CHANGE，回呼內查詢遮罩不含它，回呼內改文字也不再觸發 EN_CHANGE
                t.event_mask&=~enm_change;
                (void)co_await notify(en_change,std::move(payload),false);if(!alive())co_return 0;
                t.event_mask|=enm_change;
            }
            if(fx.maxtext){(void)co_await notify(en_maxtext,{},false);if(!alive())co_return 0;}
            if((t.event_mask&enm_requestresize) && (fx.resize || fx.force_resize)){
                layout();
                const auto height=t.layout.height+t.inset[1]+t.inset[3];
                if(fx.force_resize || height!=t.requested_height){
                    t.requested_height=height;
                    std::vector<std::uint8_t> payload(16,0);
                    put(payload,0,static_cast<std::uint32_t>(t.client[0]),4);put(payload,4,static_cast<std::uint32_t>(t.client[1]),4);
                    put(payload,8,static_cast<std::uint32_t>(t.client[2]),4);put(payload,12,static_cast<std::uint32_t>(t.client[1]+height),4);
                    (void)co_await notify(en_requestresize,std::move(payload),true);
                }
            }
            co_return 0;
        }
        // ── 繪製 ──
        void release_fonts(){for(const auto& [key,font]:o->fonts){(void)key;(void)gdi("DeleteObject",{font});}o->fonts.clear();}
        std::uint64_t font_for(const rt::CharFormat& f,bool link,std::int32_t dpi,std::uint64_t logfont){
            const auto g=gui_font_of(f,*o,dpi,link);
            const std::uint32_t flags=(g.italic?1U:0U)|(g.underline?2U:0U)|(g.strikeout?4U:0U);
            const FontKey key{g.face,g.height,static_cast<std::uint16_t>(g.weight),flags,g.charset,g.pitch_family};
            if(const auto found=o->fonts.find(key);found!=o->fonts.end())return found->second;
            m.fill(GuestAddress{logfont},0,92);
            store32(logfont,static_cast<std::uint32_t>(g.height));store32(logfont+16,static_cast<std::uint32_t>(g.weight));
            m.store(GuestAddress{logfont+20},8,g.italic?1U:0U);m.store(GuestAddress{logfont+21},8,g.underline?1U:0U);
            m.store(GuestAddress{logfont+22},8,g.strikeout?1U:0U);m.store(GuestAddress{logfont+23},8,g.charset);
            m.store(GuestAddress{logfont+27},8,g.pitch_family);
            write_units(logfont+28,std::u16string_view(g.face).substr(0,31),true);
            const auto font=gdi("CreateFontIndirectW",{logfont});
            if(font)o->fonts.emplace(key,font);
            return font;
        }
        // 逐行逐段輸出：origin 是版面座標 (0,0) 對應的裝置座標；clip 外的行略過
        void draw_text(std::uint64_t hdc,const rt::Layout& l,std::int32_t ox,std::int32_t oy,const std::array<std::int32_t,4>& clip,const Colors& c,
                       std::size_t sel_first,std::size_t sel_last,std::int32_t dpi,std::size_t line_first,std::size_t line_last,
                       std::size_t range_first=0,std::size_t range_last=SIZE_MAX){
            auto& t=*o;const auto& text=t.doc.text();
            if(l.x.size()!=text.size()+1 || l.advance.size()!=text.size())return; // 版面與目前文件不一致
            line_last=std::min(line_last,l.lines.size());
            std::size_t longest=1;
            for(auto i=line_first;i<line_last;++i)longest=std::max(longest,l.lines[i].last-l.lines[i].first);
            GuestScratch scratch(self,m,s);
            const auto rect=scratch.allocate(16),chars=scratch.allocate(2*longest+2),dx=scratch.allocate(4*longest+4),logfont=scratch.allocate(96);
            if(!rect || !chars || !dx || !logfont)return;
            for(auto i=line_first;i<line_last;++i){
                const auto& line=l.lines[i];const auto top=oy+line.top,bottom=top+line.height;
                if(bottom<=clip[1] || top>=clip[3])continue;
                const auto base=top+line.ascent;
                const auto end=std::min(line.last,range_last); // EM_FORMATRANGE 只輸出 chrg 範圍內的字元
                for(auto k=std::max(line.first,range_first);k<end;){
                    if(text[k]==cr){++k;continue;}
                    const bool sel=k>=sel_first && k<sel_last;const bool link=is_link(t,k);
                    auto j=k+1;
                    if(text[k]!=u'\t')
                        while(j<end && text[j]!=cr && text[j]!=u'\t' && t.doc.format_id(j)==t.doc.format_id(k) &&
                              (j>=sel_first && j<sel_last)==sel && is_link(t,j)==link)++j;
                    const auto& f=t.doc.format_at(k);
                    std::int32_t width=0;for(auto q=k;q<j;++q)width+=l.advance[q];
                    const auto x=ox+line.left+l.x[k];
                    if(x>=clip[2] || x+width<=clip[0]){k=j;continue;}
                    std::optional<std::uint32_t> back;
                    if(sel)back=c.highlight;else if(!(f.effects&rt::cfe_autobackcolor))back=f.back;
                    write_rect(rect,{x,top,x+width,bottom});
                    if(text[k]==u'\t' || (f.effects&rt::cfe_hidden)){
                        if(back && width>0){(void)gdi("SetBkColor",{hdc,*back});(void)gdi("ExtTextOutW",{hdc,sx(x),sx(top),2,rect,0,0,0});}
                        k=j;continue;
                    }
                    std::uint32_t color=(f.effects&rt::cfe_autocolor)?c.text:f.color;
                    if(link && (f.effects&rt::cfe_autocolor))color=0xff0000U; // RGB(0,0,255)
                    if(f.effects&rt::cfe_disabled)color=c.gray;
                    if(sel)color=c.highlight_text;
                    std::u16string run=(t.props&txt_usepassword)?std::u16string(j-k,t.password):std::u16string(text.substr(k,j-k));
                    if(f.effects&(rt::cfe_allcaps|rt::cfe_smallcaps))for(auto& ch:run)ch=unicode_case_unit(ch,true);
                    write_units(chars,run,false);
                    std::vector<std::uint8_t> widths(4*run.size());
                    for(std::size_t q=0;q<run.size();++q){const auto w=static_cast<std::uint32_t>(l.advance[k+q]);for(unsigned b=0;b<4;++b)widths[4*q+b]=static_cast<std::uint8_t>(w>>(8*b));}
                    if(!widths.empty())m.write(GuestAddress{dx},widths);
                    if(const auto font=font_for(f,link,dpi,logfont))(void)gdi("SelectObject",{hdc,font});
                    (void)gdi("SetTextColor",{hdc,color});
                    std::uint64_t options=0;if(back){(void)gdi("SetBkColor",{hdc,*back});options=2;} // ETO_OPAQUE
                    const auto y=base-script_shift(f,t,dpi)-rt::twips_to_pixels(f.offset,dpi);
                    (void)gdi("ExtTextOutW",{hdc,sx(x),sx(y),options,options?rect:0,chars,run.size(),dx});
                    k=j;
                }
            }
        }
        // TxDraw：client 為用戶端區域（裝置座標），update 為需要重繪的範圍
        void paint(std::uint64_t hdc,const std::optional<std::array<std::int32_t,4>>& update,const Colors& c){
            auto& t=*o;layout();clamp_scroll(t);
            (void)self.nested_service(s,m,"gdi32.dll","GdiFlush",std::span<const std::uint64_t>{});
            if(t.fonts.size()>48)release_fonts();
            const auto saved=gdi("SaveDC",{hdc});
            {
                GuestScratch scratch(self,m,s);const auto rect=scratch.allocate(16);
                auto clip=t.client;
                if(update){clip={std::max(clip[0],(*update)[0]),std::max(clip[1],(*update)[1]),std::min(clip[2],(*update)[2]),std::min(clip[3],(*update)[3])};}
                if(rect && clip[0]<clip[2] && clip[1]<clip[3]){
                    (void)gdi("IntersectClipRect",{hdc,sx(clip[0]),sx(clip[1]),sx(clip[2]),sx(clip[3])});
                    if(t.back_style==1){ // TXTBACK_OPAQUE
                        write_rect(rect,t.client);
                        (void)gdi("SetBkColor",{hdc,t.background.value_or(c.window)});(void)gdi("ExtTextOutW",{hdc,0,0,2,rect,0,0,0});
                    }
                    const auto v=view_rect(t);
                    const std::array<std::int32_t,4> text_clip{std::max(clip[0],v[0]),std::max(clip[1],v[1]),std::min(clip[2],v[2]),std::min(clip[3],v[3])};
                    if(text_clip[0]<text_clip[2] && text_clip[1]<text_clip[3]){
                        (void)gdi("IntersectClipRect",{hdc,sx(v[0]),sx(v[1]),sx(v[2]),sx(v[3])});
                        (void)gdi("SetBkMode",{hdc,1});(void)gdi("SetTextAlign",{hdc,24}); // TRANSPARENT、TA_BASELINE
                        const bool show=!t.hide_selection && (t.focused || (t.options&eco_nohidesel) || !(t.props&txt_hideselection));
                        draw_text(hdc,t.layout,v[0]-t.scroll_x,v[1]-t.scroll_y,text_clip,c,show?smin(t):0,show?smax(t):0,t.dpi,0,t.layout.lines.size());
                    }
                }
            }
            if(saved)(void)gdi("RestoreDC",{hdc,saved});
        }
        // ── 剪貼簿 ──
        std::uint32_t rtf_clipboard_format(){
            GuestScratch scratch(self,m,s);const auto name=scratch.text(u"Rich Text Format");
            return name?static_cast<std::uint32_t>(user("RegisterClipboardFormatW",{name})&0xffffU):0U;
        }
        // 剪貼簿擁有者：每個執行緒／視窗站一個隱藏的訊息視窗（與 AVIPutFileOnClipboard 共用同一張表）。
        // OpenClipboard(NULL) 之後 EmptyClipboard 會讓擁有者成為 NULL，SetClipboardData 必然失敗，所以不能用 NULL。
        service_callback::Task<std::uint64_t> clipboard_owner(){
            const auto station=self.gui_.user_handles.find(self.gui_.station_handle);
            const auto key=std::make_pair(self.threads_.current,station==self.gui_.user_handles.end()?1ULL:station->second.object);
            if(const auto known=self.gui_.clipboard_windows.find(key);known!=self.gui_.clipboard_windows.end() && self.gui_.windows.contains(known->second))
                co_return known->second;
            GuestScratch scratch(self,m,s);const auto cls=scratch.text(u"Static");if(!cls)co_return 0;
            const auto owner=value(co_await api("user32.dll","CreateWindowExW",{0,cls,0,0x80000000U,0,0,0,0,UINT64_MAX-2,0,0,0})); // HWND_MESSAGE
            if(owner)self.gui_.clipboard_windows[key]=owner;
            co_return owner;
        }
        service_callback::Task<int> put_data(std::uint32_t format,std::vector<std::uint8_t> bytes){
            const auto handle=value(kernel("GlobalAlloc",{2,bytes.size()}));if(!handle)co_return 0;
            const auto p=value(kernel("GlobalLock",{handle}));if(!p){(void)kernel("GlobalFree",{handle});co_return 0;}
            m.write(GuestAddress{p},bytes);(void)kernel("GlobalUnlock",{handle});
            if(value(co_await api("user32.dll","SetClipboardData",{format,handle})))co_return 1;
            (void)kernel("GlobalFree",{handle});co_return 0;
        }
        // 回傳 1 表示至少寫入一種格式；剪下只在成功時才刪除文字
        service_callback::Task<int> copy(std::size_t first,std::size_t last){
            if(!alive())co_return 0;
            // 先在交出控制前取好資料：之後的回呼可能改動文件
            std::vector<std::uint8_t> unicode,rtf_bytes;std::uint32_t rtf_format=0;
            {
                auto& t=*o;if(first>=last || last>t.doc.size() || (t.props&txt_usepassword))co_return 0;
                unicode=utf16_bytes(rt::text_range(t.doc,first,last,true));
                if(rich(t) && (rtf_format=rtf_clipboard_format())!=0){
                    const auto rtf=rt::write_rtf(t.doc,first,last,false,make_codec());
                    rtf_bytes.assign(rtf.begin(),rtf.end());rtf_bytes.push_back(0);
                }
            }
            const auto owner=co_await clipboard_owner();
            if(!owner || !value(co_await api("user32.dll","OpenClipboard",{owner})))co_return 0;
            int written=0;
            if(value(co_await api("user32.dll","EmptyClipboard",{}))){
                written+=co_await put_data(13,std::move(unicode)); // CF_UNICODETEXT
                if(rtf_format)written+=co_await put_data(rtf_format,std::move(rtf_bytes));
            }
            (void)co_await api("user32.dll","CloseClipboard",{}); // 開啟成功後一定關閉
            co_return written?1:0;
        }
        struct Clip {bool ok{},rtf{};std::string bytes;std::u16string text;};
        service_callback::Task<std::optional<std::vector<std::uint8_t>>> read_clipboard(std::uint32_t format){
            if(!format || !value(user("IsClipboardFormatAvailable",{format})))co_return std::nullopt;
            const auto handle=value(co_await api("user32.dll","GetClipboardData",{format})); // 延遲轉譯／OLE 剪貼簿會回呼客體
            if(!handle)co_return std::nullopt;
            const auto size=std::min<std::uint64_t>(kernel("GlobalSize",{handle}),std::uint64_t{1}<<26);
            const auto p=value(kernel("GlobalLock",{handle}));if(!p)co_return std::nullopt;
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
            if(!bytes.empty())m.read(GuestAddress{p},bytes);
            (void)kernel("GlobalUnlock",{handle});
            co_return bytes;
        }
        service_callback::Task<Clip> clipboard(std::uint32_t wanted){
            Clip c;if(!alive())co_return c;
            const auto rtf_format=rich(*o)?rtf_clipboard_format():0U;
            if(!value(co_await api("user32.dll","OpenClipboard",{0})))co_return c;
            if(rtf_format && (!wanted || wanted==rtf_format))if(const auto b=co_await read_clipboard(rtf_format)){
                c.bytes.assign(b->begin(),std::find(b->begin(),b->end(),std::uint8_t{0}));c.rtf=c.ok=rt::looks_like_rtf(c.bytes);
            }
            if(!c.ok && (!wanted || wanted==13 || wanted==1)){
                if(const auto b=co_await read_clipboard(13)){
                    c.text=utf16le(std::string_view(reinterpret_cast<const char*>(b->data()),b->size()));
                    if(const auto nul=c.text.find(u'\0');nul!=std::u16string::npos)c.text.resize(nul);
                    c.ok=true;
                }else if(const auto a=co_await read_clipboard(1)){
                    std::string raw(a->begin(),std::find(a->begin(),a->end(),std::uint8_t{0}));
                    c.text=decode_page(raw,process_ansi_codepage());c.ok=true;
                }
            }
            (void)co_await api("user32.dll","CloseClipboard",{});
            co_return c;
        }
        bool can_paste(std::uint32_t wanted){
            const auto rtf_format=rich(*o)?rtf_clipboard_format():0U;
            if(wanted)return (wanted==13 || wanted==1 || (rtf_format && wanted==rtf_format)) && user("IsClipboardFormatAvailable",{wanted});
            return user("IsClipboardFormatAvailable",{13}) || user("IsClipboardFormatAvailable",{1}) ||
                (rtf_format && user("IsClipboardFormatAvailable",{rtf_format}));
        }
        std::size_t paste(const Clip& c,Effects& fx){
            auto& t=*o;
            if(c.rtf && rich(t)){
                const auto f=rt::read_rtf(c.bytes,make_codec(),insertion(t),t.doc.paragraph(t.doc.paragraph_of(smin(t))));
                return put_fragment(t,smin(t),smax(t),f,false,uid_paste,fx);
            }
            return put_text(t,smin(t),smax(t),c.text,uid_paste,fx);
        }
        // ── 文字設定 ──
        static bool rtf_prefix(std::u16string_view text){return text.starts_with(u"{\\rtf") || text.starts_with(u"{\\urtf");}
        static std::string narrow(std::u16string_view text){
            // RTF 只含 ASCII；非 ASCII 字元以 UTF-8 保留（\urtf 讀取時使用）。代理字組合併成 4 位元組，孤立的代理單位換成 U+FFFD。
            return utf16_to_utf8_lossy(text);
        }
        // 取代整份文件（WM_SETTEXT、TxSetText、EM_SETTEXTEX 全文、EM_STREAMIN 全文）；回傳插入長度
        std::size_t replace_all(const std::optional<std::string>& rtf,std::u16string_view text,bool keep_undo,Effects& fx){
            auto& t=*o;
            if(keep_undo)remember(t,uid_unknown);
            t.doc.clear();t.anchor=t.active=0;t.typing_format.reset();
            std::size_t n=0;
            if(rtf && rich(t))n=put_fragment(t,0,0,rt::read_rtf(*rtf,make_codec(),t.doc.default_format(),t.doc.default_paragraph()),true,uid_unknown,fx,false,false);
            else if(rtf)n=put_text(t,0,0,rt::read_rtf(*rtf,make_codec(),t.doc.default_format(),t.doc.default_paragraph()).text,uid_unknown,fx,false,false);
            else n=put_text(t,0,0,text,uid_unknown,fx,false,false);
            if(!keep_undo){t.undo.clear();t.redo.clear();}
            t.anchor=t.active=0;t.typing=false;t.scroll_x=t.scroll_y=0;changed(t,fx);fx.scroll=false;
            return n;
        }
        std::optional<std::string> rtf_of(std::u16string_view text){return rtf_prefix(text)?std::optional<std::string>{narrow(text)}:std::nullopt;}
        // ── 鍵盤 ──
        bool key_down(std::uint32_t key) {return (user("GetKeyState",{key})&0x8000U)!=0;}
        bool navigate(std::uint32_t key,bool shift,bool ctrl,Effects& fx){
            auto& t=*o;layout();const auto& d=t.doc;const auto size=d.size();
            auto pos=t.active;bool keep=false;
            const bool collapse=!shift && smin(t)!=smax(t);
            const auto& lines=t.layout.lines;
            switch(key){
            case 0x25:pos=collapse?smin(t):(ctrl?rt::word_start(d,pos):previous_position(d,pos));break;
            case 0x27:pos=collapse?smax(t):(ctrl?rt::word_end(d,pos):next_position(d,pos));break;
            case 0x26:case 0x28:case 0x21:case 0x22:{
                if(!multiline(t))return false;
                if(lines.empty())break;
                const auto caret=rt::caret_at(t.layout,pos);
                if(t.target_x<0)t.target_x=caret.x;
                keep=true;
                const auto index=rt::line_of(t.layout,pos);
                if(key==0x26){if(index==0)break;pos=rt::hit_test(d,t.layout,t.target_x,lines[index-1].top);}
                else if(key==0x28){if(index+1>=lines.size()){pos=size;break;}pos=rt::hit_test(d,t.layout,t.target_x,lines[index+1].top);}
                else{
                    const auto page=std::max(view_height(t),1);
                    const auto y=key==0x21?caret.y-page:caret.y+page;
                    t.scroll_y+=key==0x21?-page:page;clamp_scroll(t);
                    if(y<0)pos=key==0x21?rt::hit_test(d,t.layout,t.target_x,0):pos;
                    else if(y>=t.layout.height)pos=size;
                    else pos=rt::hit_test(d,t.layout,t.target_x,y);
                }
                break;
            }
            case 0x24:pos=ctrl?0:lines[rt::line_of(t.layout,pos)].first;break;
            case 0x23:pos=ctrl?size:rt::line_end(d,t.layout,rt::line_of(t.layout,pos));break;
            default:return false;
            }
            select(t,shift?t.anchor:pos,pos,fx,keep);
            fx.scroll=true;return true;
        }
        std::pair<std::size_t,std::size_t> delete_range(bool back,bool ctrl) const {
            const auto& t=*o;const auto& d=t.doc;
            if(smin(t)!=smax(t))return {smin(t),smax(t)};
            const auto p=t.active;
            if(back)return {ctrl?rt::word_start(d,p):previous_position(d,p),p};
            return {p,ctrl?rt::word_end(d,p):next_position(d,p)};
        }
        // ── 純查詢（不通知主機）；不屬於此類時回空 ──
        std::optional<std::pair<std::uint32_t,std::uint64_t>> query(std::uint32_t msg,std::uint64_t w,std::uint64_t l){
            auto& t=*o;const auto& d=t.doc;
            using R=std::optional<std::pair<std::uint32_t,std::uint64_t>>;
            const auto ok=[](std::uint64_t v)->R{return std::pair{s_ok,v};};
            const auto ansi=process_ansi_codepage();
            const auto range_end=[&](std::int32_t v){return v<0?d.size():std::min<std::size_t>(static_cast<std::size_t>(v),d.size());};
            switch(msg){
            case 0x0D:{ // WM_GETTEXT（CRLF）
                if(!l || !w)return ok(0);
                const auto text=rt::text_range(d,0,d.size(),true);
                const auto n=std::min<std::size_t>(text.size(),static_cast<std::size_t>(std::min<std::uint64_t>(w,text_limit))-1);
                write_units(l,std::u16string_view(text).substr(0,n),true);return ok(n);
            }
            case 0x0E:return ok(d.size()+static_cast<std::size_t>(std::count(d.text().begin(),d.text().end(),cr))); // WM_GETTEXTLENGTH
            case 0x31:return ok(0);                                     // WM_GETFONT
            case 0x87:return ok(0x89U|(multiline(t)?4U:0U));           // WM_GETDLGCODE
            case 0xB0:{                                                   // EM_GETSEL
                if(w)store32(w,smin(t));if(l)store32(l,smax(t));
                return ok(smax(t)>0xffff?sx(-1):(smin(t)|(smax(t)<<16)));
            }
            case 0x434:if(l){store32(l,smin(t));store32(l+4,smax(t));}return ok(0); // EM_EXGETSEL
            case 0xB2:if(l)write_rect(l,view_rect(t));return ok(0);    // EM_GETRECT
            case 0xB8:return ok(t.modified?1U:0U);                      // EM_GETMODIFY
            case 0xBA:layout();return ok(std::max<std::size_t>(t.layout.lines.size(),1)); // EM_GETLINECOUNT
            case 0xBB:{                                                   // EM_LINEINDEX
                layout();const auto line=s32(w)==-1?rt::line_of(t.layout,t.active):static_cast<std::size_t>(static_cast<std::uint32_t>(w));
                return ok(line<t.layout.lines.size()?t.layout.lines[line].first:sx(-1));
            }
            case 0xC1:{                                                   // EM_LINELENGTH
                layout();if(t.layout.lines.empty())return ok(0);
                if(s32(w)==-1){
                    const auto& a=t.layout.lines[rt::line_of(t.layout,smin(t))];const auto& b=t.layout.lines[rt::line_of(t.layout,smax(t))];
                    return ok((smin(t)-a.first)+(b.last>smax(t)?b.last-smax(t):0));
                }
                const auto& line=t.layout.lines[rt::line_of(t.layout,std::min<std::size_t>(static_cast<std::size_t>(std::min<std::uint64_t>(w,d.size())),d.size()))];
                return ok(line.last-line.first);
            }
            case 0xC9:case 0x436:{                                        // EM_LINEFROMCHAR／EM_EXLINEFROMCHAR
                layout();const auto value=msg==0xC9?w:l;
                const auto p=s32(value)==-1?smin(t):std::min<std::size_t>(static_cast<std::size_t>(std::min<std::uint64_t>(value&0xffffffffU,d.size())),d.size());
                return ok(rt::line_of(t.layout,p));
            }
            case 0xC4:{                                                   // EM_GETLINE（段落結尾含 CR）
                layout();if(!l || w>=t.layout.lines.size())return ok(0);
                const auto capacity=static_cast<std::size_t>(m.load(GuestAddress{l},16));
                const auto& line=t.layout.lines[static_cast<std::size_t>(w)];
                std::u16string text=d.text().substr(line.first,line.last-line.first);
                if(line.paragraph_end && line.last<d.size())text.push_back(cr);
                const auto n=std::min(capacity,text.size());
                write_units(l,std::u16string_view(text).substr(0,n),n<capacity);return ok(n);
            }
            case 0xC6:return ok(t.undo.empty()?0U:1U);                  // EM_CANUNDO
            case 0x455:return ok(t.redo.empty()?0U:1U);                 // EM_CANREDO
            case 0xCE:layout();return ok(first_visible_line(t));        // EM_GETFIRSTVISIBLELINE
            case 0xD1:return ok(t.word_break);                           // EM_GETWORDBREAKPROC
            case 0x450:return ok(t.word_break_ex);                       // EM_GETWORDBREAKPROCEX
            case 0xD2:return ok((t.props&txt_usepassword)?t.password:0U); // EM_GETPASSWORDCHAR
            case 0xD4:return ok((static_cast<std::uint32_t>(t.margin_left)&0xffffU)|((static_cast<std::uint32_t>(t.margin_right)&0xffffU)<<16)); // EM_GETMARGINS
            case 0xD5:return ok(t.max_length);                           // EM_GETLIMITTEXT
            case 0xD6:{                                                   // EM_POSFROMCHAR
                layout();
                if(w>=0x10000){ // RichEdit 2.0+：wParam 為 POINTL*
                    const auto p=point_of(t,static_cast<std::size_t>(std::min<std::uint64_t>(l&0xffffffffU,d.size())));
                    store32(w,static_cast<std::uint32_t>(p[0]));store32(w+4,static_cast<std::uint32_t>(p[1]));return ok(0);
                }
                const auto p=point_of(t,static_cast<std::size_t>(std::min<std::uint64_t>(w,d.size())));
                return ok((static_cast<std::uint32_t>(p[0])&0xffffU)|((static_cast<std::uint32_t>(p[1])&0xffffU)<<16));
            }
            case 0xD7:{                                                   // EM_CHARFROMPOS（POINTL*）
                layout();if(!l)return ok(0);
                return ok(position_at(t,s32(load32(l)),s32(load32(l+4))));
            }
            case 0x432:return ok(can_paste(static_cast<std::uint32_t>(w))?1U:0U); // EM_CANPASTE
            case 0x43A:{                                                  // EM_GETCHARFORMAT
                rt::CharFormat f;std::uint32_t mask=rt::cfm_all2;
                if(w&1){if(smin(t)==smax(t))f=insertion(t);else mask=d.char_format(smin(t),smax(t),f);}
                else f=d.default_format();
                if(!write_char_format(m,l,f,mask,ansi))return ok(0);
                return ok(load32(l+4));
            }
            case 0x43D:{                                                  // EM_GETPARAFORMAT
                rt::ParaFormat f;const auto mask=d.para_format(smin(t),smax(t),f);
                if(!write_para_format(m,l,f,mask))return ok(0);
                return ok(load32(l+4));
            }
            case 0x43B:return ok(t.event_mask);                          // EM_GETEVENTMASK
            case 0x43C:if(l)store_ptr(l,0);return ok(0);                 // EM_GETOLEINTERFACE
            case 0x43E:{                                                  // EM_GETSELTEXT
                const auto text=rt::text_range(d,smin(t),smax(t),false);
                if(l)write_units(l,text,true);return ok(text.size());
            }
            case 0x442:{                                                  // EM_SELECTIONTYPE
                const auto n=smax(t)-smin(t);return ok(n==0?0U:(n>1?5U:1U));
            }
            case 0x44B:{                                                  // EM_GETTEXTRANGE（TEXTRANGEW）
                if(!l)return ok(0);
                const auto first=s32(load32(l)),last=s32(load32(l+4));const auto buffer=load(l+8);
                if(!buffer || first<0)return ok(0);
                const auto a=std::min<std::size_t>(static_cast<std::size_t>(first),d.size()),b=range_end(last);
                if(a>b){write_units(buffer,{},true);return ok(0);}
                const auto text=rt::text_range(d,a,b,false);write_units(buffer,text,true);return ok(text.size());
            }
            case 0x44C:return ok(word_break(d,static_cast<std::uint32_t>(w),static_cast<std::size_t>(std::min<std::uint64_t>(l&0xffffffffU,d.size())))); // EM_FINDWORDBREAK
            case 0x44E:return ok(t.options);                             // EM_GETOPTIONS
            case 0x438:case 0x47B:case 0x44F:case 0x47C:{               // EM_FINDTEXT[EX][W]（文字服務一律為 Unicode）
                if(!l)return ok(sx(-1));
                const auto first=s32(load32(l)),last=s32(load32(l+4));const auto what=read_text(load(l+8));
                std::size_t a=0,b=0;
                if(w&1){a=first<0?0:std::min<std::size_t>(static_cast<std::size_t>(first),d.size());b=range_end(last);}
                else{b=first<0?d.size():std::min<std::size_t>(static_cast<std::size_t>(first),d.size());a=last<0?0:std::min<std::size_t>(static_cast<std::size_t>(last),d.size());if(a>b)std::swap(a,b);}
                const auto found=find_text(d,a,b,what,static_cast<std::uint32_t>(w));
                if(msg==0x44F || msg==0x47C){
                    const auto at=l+8+unit;
                    store32(at,found?*found:sx(-1));store32(at+4,found?*found+what.size():sx(-1));
                }
                return ok(found?*found:sx(-1));
            }
            case 0x456:return ok(t.undo.empty()?uid_unknown:t.undo.back().action); // EM_GETUNDONAME
            case 0x457:return ok(t.redo.empty()?uid_unknown:t.redo.back().action); // EM_GETREDONAME
            case 0x45A:return ok(t.text_mode);                           // EM_GETTEXTMODE
            case 0x45C:return ok(t.auto_url);                            // EM_GETAUTOURLDETECT
            case 0x45E:{                                                  // EM_GETTEXTEX
                if(!w || !l)return ok(0);
                const auto cb=load32(w),flags=load32(w+4);auto page=load32(w+8);
                const auto default_char=load(w+12),used=load(w+12+unit); // GETTEXTEX 以 4 位元組封裝
                if(!cb)return ok(0);
                const auto text=(flags&2)?rt::text_range(d,smin(t),smax(t),(flags&1)!=0):rt::text_range(d,0,d.size(),(flags&1)!=0);
                if(page==1200){
                    const auto n=std::min<std::size_t>(text.size(),cb/2?cb/2-1:0);
                    if(cb>=2)write_units(l,std::u16string_view(text).substr(0,n),true);
                    return ok(n);
                }
                std::string replacement="?";if(default_char){const auto c=static_cast<char>(m.load(GuestAddress{default_char},8));replacement=std::string(1,c);}
                bool used_default=false;auto bytes=encode_page(text,page?page:ansi,&used_default,replacement);
                if(bytes.size()>cb-1)bytes.resize(cb-1);
                std::vector<std::uint8_t> out(bytes.begin(),bytes.end());out.push_back(0);m.write(GuestAddress{l},out);
                if(used)store32(used,used_default?1U:0U);
                return ok(bytes.size());
            }
            case 0x45F:{                                                  // EM_GETTEXTLENGTHEX
                const auto flags=w?load32(w):0U;const auto page=w?load32(w+4):1200U;
                if(((flags&2) && (flags&4)) || ((flags&8) && (flags&16)))return ok(e_invalidarg);
                const auto text=rt::text_range(d,0,d.size(),(flags&1)!=0);
                if((flags&16) && page!=1200)return ok(encode_page(text,page?page:ansi).size());
                if(flags&16)return ok(2*text.size());
                return ok(text.size());
            }
            case 0x465:{                                                  // EM_GETPUNCTUATION
                if(!l)return ok(0);const auto found=t.punctuation.find(static_cast<std::uint32_t>(w));if(found==t.punctuation.end())return ok(0);
                const auto size=load32(l);const auto buffer=load(l+4);if(!buffer || !size)return ok(0); // PUNCTUATION 以 4 位元組封裝
                std::vector<std::uint8_t> out(found->second.begin(),found->second.end());if(out.size()>size-1)out.resize(size-1);out.push_back(0);
                m.write(GuestAddress{buffer},out);return ok(1);
            }
            case 0x467:return ok(t.wrap_mode);                           // EM_GETWORDWRAPMODE
            case 0x469:if(l)m.write(GuestAddress{l},t.ime_colors);return ok(1); // EM_GETIMECOLOR
            case 0x46B:return ok(t.ime_options);                         // EM_GETIMEOPTIONS
            case 0x479:return ok(t.lang_options);                        // EM_GETLANGOPTIONS
            case 0x47A:return ok(0);                                     // EM_GETIMECOMPMODE：ICM_NOTOPEN
            case 0x47F:return ok(t.ime_bias);                            // EM_GETIMEMODEBIAS
            case 0x4C9:if(l){const auto mask=static_cast<std::uint16_t>(m.load(GuestAddress{l+4},16));m.store(GuestAddress{l+6},16,t.bidi_options&mask);}return ok(0); // EM_GETBIDIOPTIONS
            case 0x4CB:return ok(t.typography);                          // EM_GETTYPOGRAPHYOPTIONS
            case 0x4CD:return ok(t.edit_style);                          // EM_GETEDITSTYLE
            case 0x4DD:if(l){store32(l,static_cast<std::uint32_t>(t.scroll_x));store32(l+4,static_cast<std::uint32_t>(t.scroll_y));}return ok(1); // EM_GETSCROLLPOS
            case 0x4E0:if(w)store32(w,static_cast<std::uint32_t>(t.zoom_num));if(l)store32(l,static_cast<std::uint32_t>(t.zoom_den));return ok(1); // EM_GETZOOM
            case 0x4E2:return ok(t.view_kind);                           // EM_GETVIEWKIND
            case 0x4EB:return ok(t.page_rotate);                         // EM_GETPAGEROTATE
            case 0x4ED:return ok(t.ctf_bias);                            // EM_GETCTFMODEBIAS
            case 0x4F0:case 0x4F2:case 0x4F3:case 0x4F4:return ok(0);   // EM_GETCTFOPENSTATUS／EM_GETIMECOMPTEXT／EM_ISIME／EM_GETIMEPROPERTY
            // 只改內部狀態、不需通知主機
            case 0x445:{const auto previous=t.event_mask;t.event_mask=static_cast<std::uint32_t>(l);return ok(previous);} // EM_SETEVENTMASK
            case 0x452:{                                                  // EM_SETUNDOLIMIT
                t.undo_limit=(t.text_mode&tm_singlelevelundo)?std::min<std::uint32_t>(static_cast<std::uint32_t>(w),1):static_cast<std::uint32_t>(w);
                if(t.undo.size()>t.undo_limit)t.undo.erase(t.undo.begin(),t.undo.begin()+static_cast<std::ptrdiff_t>(t.undo.size()-t.undo_limit));
                if(!t.undo_limit)t.redo.clear();
                return ok(t.undo_limit);
            }
            case 0x458:t.typing=false;return ok(0);                      // EM_STOPGROUPTYPING
            case 0xCD:t.undo.clear();t.redo.clear();t.typing=false;return ok(0); // EM_EMPTYUNDOBUFFER
            case 0xB9:t.modified=w!=0;return ok(0);                      // EM_SETMODIFY
            case 0xD0:t.word_break=l;return ok(0);                       // EM_SETWORDBREAKPROC
            case 0x451:{const auto previous=t.word_break_ex;t.word_break_ex=l;return ok(previous);} // EM_SETWORDBREAKPROCEX
            case 0x446:t.ole_callback=l;return ok(1);                    // EM_SETOLECALLBACK
            case 0x45D:return ok(0);                                     // EM_SETPALETTE
            case 0x464:{                                                  // EM_SETPUNCTUATION
                if(!l)return ok(0);const auto size=load32(l);const auto buffer=load(l+4);
                std::string value;if(buffer)value=read_narrow(buffer).substr(0,size);
                t.punctuation[static_cast<std::uint32_t>(w)]=value;return ok(1);
            }
            case 0x466:{const auto previous=t.wrap_mode;t.wrap_mode=static_cast<std::uint32_t>(w);return ok(previous);} // EM_SETWORDWRAPMODE
            case 0x468:if(l){std::array<std::uint8_t,48> c{};m.read(GuestAddress{l},c);t.ime_colors=c;}return ok(1); // EM_SETIMECOLOR
            case 0x46A:{                                                  // EM_SETIMEOPTIONS（ECOOP_*）
                const auto v=static_cast<std::uint32_t>(l);
                switch(w){case 1:t.ime_options=v;break;case 2:t.ime_options|=v;break;case 3:t.ime_options&=v;break;case 4:t.ime_options^=v;break;default:return ok(0);}
                return ok(1);
            }
            case 0x478:t.lang_options=static_cast<std::uint32_t>(l);return ok(1); // EM_SETLANGOPTIONS
            case 0x47E:t.ime_bias=static_cast<std::uint32_t>(l);return ok(t.ime_bias); // EM_SETIMEMODEBIAS
            case 0x4C8:if(l){const auto mask=static_cast<std::uint16_t>(m.load(GuestAddress{l+4},16)),effects=static_cast<std::uint16_t>(m.load(GuestAddress{l+6},16));
                t.bidi_options=(t.bidi_options&~static_cast<std::uint32_t>(mask))|static_cast<std::uint32_t>(effects&mask);}return ok(0); // EM_SETBIDIOPTIONS
            case 0x4CA:t.typography=(t.typography&~static_cast<std::uint32_t>(l))|(static_cast<std::uint32_t>(w)&static_cast<std::uint32_t>(l));return ok(1); // EM_SETTYPOGRAPHYOPTIONS
            case 0x4CC:t.edit_style=(t.edit_style&~static_cast<std::uint32_t>(l))|(static_cast<std::uint32_t>(w)&static_cast<std::uint32_t>(l));return ok(t.edit_style); // EM_SETEDITSTYLE
            case 0x4E3:t.view_kind=static_cast<std::uint32_t>(w);return ok(0); // EM_SETVIEWKIND
            case 0x4EC:t.page_rotate=static_cast<std::uint32_t>(w);return ok(t.page_rotate); // EM_SETPAGEROTATE
            case 0x4EE:t.ctf_bias=static_cast<std::uint32_t>(w);return ok(t.ctf_bias); // EM_SETCTFMODEBIAS
            case 0x4F1:return ok(0);                                     // EM_SETCTFOPENSTATUS
            default:return std::nullopt;
            }
        }
    };

    const auto lookup=[&](std::uint64_t self)->std::shared_ptr<TextObject>{
        const auto found=textserv_->objects.find(self);return found==textserv_->objects.end()?nullptr:found->second;
    };
    const auto ensure_vtables=[&]{
        if(textserv_->vtable)return;
        static constexpr const char* methods[]{"TxSendMessage","TxDraw","TxGetHScroll","TxGetVScroll","OnTxSetCursor","TxQueryHitPoint",
            "OnTxInPlaceActivate","OnTxInPlaceDeactivate","OnTxUIActivate","OnTxUIDeactivate","TxGetText","TxSetText","TxGetCurTargetX",
            "TxGetBaseLinePos","TxGetNaturalSize","TxGetDropTarget","OnTxPropertyBitsChange","TxGetCachedSize"};
        const auto table=runtime_allocate(memory,{},(3+std::size(methods))*unit,unit);unsigned slot=0;
        for(const auto* method:{"QueryInterface","AddRef","Release"})memory.store(GuestAddress{table+slot++*unit},bits,resolve("internal-textserv",method).value);
        for(const auto* method:methods)memory.store(GuestAddress{table+slot++*unit},bits,resolve("internal-textserv",std::string(method)+(x86_?"32":"64")).value);
        const auto inner=runtime_allocate(memory,{},3*unit,unit);slot=0;
        for(const auto* method:{"QueryInterface","AddRef","Release"})memory.store(GuestAddress{inner+slot++*unit},bits,resolve("internal-textserv-inner",method).value);
        textserv_->vtable=table;textserv_->inner_vtable=inner;
    };
    const auto destroy=[&](const std::shared_ptr<TextObject>& o){
        Ctx c{*this,state,memory,o,unit,bits};c.release_fonts();
        const auto block=o->block;o->block=0;textserv_->objects.erase(block);
        (void)free_heap(memory,block,state);
    };
    const auto read_iid=[&](std::uint64_t p){GuidBytes iid{};memory.read(GuestAddress{p},iid);return iid;};

    // ── CreateTextServices(punkOuter, pITextHost, ppUnk) ──
    if(name=="CreateTextServices"){
        const auto outer=arg(0),host=arg(1),out=arg(2);
        if(!host || !out)return finish(e_invalidarg);
        ensure_vtables();
        const auto block=allocate_heap(memory,2ULL*unit);
        if(!block)return finish(e_outofmemory);
        memory.store(GuestAddress{block},bits,textserv_->vtable);memory.store(GuestAddress{block+unit},bits,textserv_->inner_vtable);
        auto object=std::make_shared<TextObject>();object->block=block;object->host=host;object->outer=outer;
        textserv_->objects[block]=object;
        return nested_continuation(state,memory,"TextServ",[this,service,object,unit,bits,out](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            Ctx c{*this,s,m,object,unit,bits};
            (void)co_await c.refresh(1U|txt_maxlengthchange|txt_scrollbarchange|txt_charformatchange|txt_paraformatchange|txt_selbarchange|
                txt_viewinsetchange|txt_backstylechange|txt_clientrectchange,true);
            if(!c.alive()){call.return_to(s,e_fail);co_return std::optional<std::uint32_t>{};}
            object->doc.clear();object->dirty=true;
            m.store(GuestAddress{out},bits,object->block+unit);
            call.return_to(s,s_ok);co_return std::optional<std::uint32_t>{};
        });
    }

    // ── IUnknown ──
    if(name=="QueryInterface" || name=="AddRef" || name=="Release"){
        const bool inner=family=="internal-textserv-inner";
        const auto object=lookup(inner?arg(0)-unit:arg(0));
        if(!object)return finish(name=="QueryInterface"?e_pointer:0);
        // 彙總時 ITextServices 的 IUnknown 轉給外部物件
        if(!inner && object->outer){
            const auto outer=object->outer;const auto index=name=="QueryInterface"?0U:(name=="AddRef"?1U:2U);
            const auto riid=index==0?arg(1):0,ppv=index==0?arg(2):0;
            return nested_continuation(state,memory,"TextServ",[service,outer,index,riid,ppv,unit,bits](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);
                const auto table=m.load(GuestAddress{outer},bits);const auto target=m.load(GuestAddress{table+index*unit},bits);
                std::vector<std::uint64_t> args{outer};if(index==0){args.push_back(riid);args.push_back(ppv);}
                const auto r=co_await service_callback::call_value(target,std::move(args));
                call.return_to(s,r&0xffffffffU);co_return std::optional<std::uint32_t>{};
            });
        }
        if(name=="AddRef")return finish(++object->refs);
        if(name=="Release"){
            const auto refs=object->refs?--object->refs:0U;
            if(!refs)destroy(object);
            return finish(refs);
        }
        const auto riid=arg(1),ppv=arg(2);
        if(!ppv)return finish(e_pointer);
        memory.store(GuestAddress{ppv},bits,0);
        if(!riid)return finish(e_invalidarg);
        const auto iid=read_iid(riid);
        std::uint64_t result=0;
        if(iid==iid_unknown)result=object->block+unit;
        else if(iid==iid_text_services)result=object->block;
        if(!result)return finish(e_nointerface);
        memory.store(GuestAddress{ppv},bits,result);
        // 透過私有 IUnknown 取得 ITextServices 時，參考計數屬於外部物件
        if(inner && object->outer && result==object->block){
            const auto outer=object->outer;
            return nested_continuation(state,memory,"TextServ",[service,outer,unit,bits](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(s,m,service);
                const auto table=m.load(GuestAddress{outer},bits);
                (void)co_await service_callback::call_value(m.load(GuestAddress{table+unit},bits),{outer});
                call.return_to(s,s_ok);co_return std::optional<std::uint32_t>{};
            });
        }
        ++object->refs;
        return finish(s_ok);
    }

    // ── ITextServices 方法（x86 thiscall：this 在 ECX） ──
    if(family!="internal-textserv" || name.size()<3)throw HostCallFault("文字服務方法不明");
    const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0);
    const auto a=[&](unsigned index){return arg(index+(x86_?0U:1U));};
    const std::string method(name.substr(0,name.size()-2));
    const auto object=lookup(self);
    if(!object)return finish(e_fail);
    Ctx sync{*this,state,memory,object,unit,bits};
    auto& t=*object;

    if(method=="TxSendMessage"){
        const auto msg=static_cast<std::uint32_t>(a(0));const auto w=a(1),l=a(2),result=a(3);
        if(const auto answer=sync.query(msg,w,l)){
            if(result)memory.store(GuestAddress{result},bits,answer->second);
            return finish(answer->first);
        }
        return nested_continuation(state,memory,"TextServ",[this,service,object,unit,bits,msg,w,l,result](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            Ctx c{*this,s,m,object,unit,bits};auto& t=*object;
            Effects fx;std::uint64_t lresult=0;std::uint32_t hr=s_ok;
            const auto done=[&](std::uint32_t code,std::uint64_t value){
                if(result && c.alive())m.store(GuestAddress{result},bits,value);
                call.return_to(s,code);return std::optional<std::uint32_t>{};
            };
            if(!t.client_known){(void)co_await c.refresh(txt_clientrectchange,false);if(!c.alive())co_return done(e_fail,0);}
            c.layout();
            const auto x=static_cast<std::int32_t>(static_cast<std::int16_t>(l&0xffffU)),y=static_cast<std::int32_t>(static_cast<std::int16_t>((l>>16)&0xffffU));
            const bool mouse=msg>=0x200 && msg<=0x209;
            // EN_LINK：滑鼠在連結上時先通知主機；主機回非 0 表示已處理
            if(mouse && (t.event_mask&enm_link)){
                if(const auto at=char_at(t,x,y))if(const auto range=link_range(t,*at)){
                    const auto r=co_await c.notify(en_link,c.range_payload(msg,w,l,range->first,range->second),true);
                    if(!c.alive())co_return done(e_fail,0);
                    if(r)co_return done(s_ok,0);
                }
            }
            switch(msg){
            case 0x0C:{ // WM_SETTEXT
                const auto text=c.read_text(l);
                (void)c.replace_all(c.rtf_of(text),text,false,fx);t.modified=false;lresult=1;break;
            }
            case 0x461:{ // EM_SETTEXTEX
                const auto flags=w?c.load32(w):0U;auto page=w?c.load32(w+4):1200U;if(flags&8)page=1200;
                std::optional<std::string> rtf;std::u16string text;
                if(page==1200){text=c.read_text(l);rtf=c.rtf_of(text);}
                else{const auto raw=c.read_narrow(l);if(rt::looks_like_rtf(raw))rtf=raw;else text=decode_page(raw,page?page:process_ansi_codepage());}
                if(flags&2){ // ST_SELECTION
                    if(!co_await c.allowed(msg,w,l,smin(t),smax(t))){lresult=0;break;}
                    if(!c.alive())co_return done(e_fail,0);
                    std::size_t n=0;
                    if(rtf && rich(t))n=put_fragment(t,smin(t),smax(t),rt::read_rtf(*rtf,make_codec(),insertion(t),t.doc.paragraph(t.doc.paragraph_of(smin(t)))),false,uid_unknown,fx,(flags&1)!=0);
                    else n=put_text(t,smin(t),smax(t),rtf?rt::read_rtf(*rtf,make_codec(),insertion(t),t.doc.default_paragraph()).text:text,uid_unknown,fx,(flags&1)!=0);
                    if(!(flags&1)){t.undo.clear();t.redo.clear();}
                    lresult=n;
                }else{(void)c.replace_all(rtf,text,(flags&1)!=0,fx);t.modified=(flags&1)!=0;lresult=1;}
                break;
            }
            case 0xC2:{ // EM_REPLACESEL
                const auto text=c.read_text(l);
                if(!co_await c.allowed(msg,w,l,smin(t),smax(t)))break;
                if(!c.alive())co_return done(e_fail,0);
                (void)put_text(t,smin(t),smax(t),text,uid_unknown,fx,w!=0);
                if(!w){t.undo.clear();t.redo.clear();}
                break;
            }
            case 0x102:case 0x286:case 0x109:{ // WM_CHAR／WM_IME_CHAR／WM_UNICHAR
                std::u16string value;
                if(msg==0x109){
                    if(w==0xffff){lresult=1;break;} // UNICODE_NOCHAR：表示支援 WM_UNICHAR
                    const auto code=static_cast<std::uint32_t>(w);
                    if(code>0x10ffff || (code>=0xd800 && code<0xe000))break;
                    if(code>=0x10000){value.push_back(static_cast<char16_t>(0xd800+((code-0x10000)>>10)));value.push_back(static_cast<char16_t>(0xdc00+((code-0x10000)&0x3ff)));}
                    else value.push_back(static_cast<char16_t>(code));
                }else value.push_back(static_cast<char16_t>(w&0xffffU));
                const auto ch=value.front();
                if((ch<0x20 && ch!=u'\t' && ch!=cr) || ch==0x7f){hr=ch==8?s_ok:s_msg_key_ignored;break;}
                if((ch==cr || ch==u'\t') && !multiline(t)){hr=s_msg_key_ignored;break;}
                if(read_only(t))break;
                if(t.overtype && smin(t)==smax(t) && t.active<t.doc.size() && t.doc.text()[t.active]!=cr)
                    select(t,t.active,next_position(t.doc,t.active),fx);
                if(!co_await c.allowed(msg,w,l,smin(t),smax(t)))break;
                if(!c.alive())co_return done(e_fail,0);
                (void)put_text(t,smin(t),smax(t),value,uid_typing,fx);
                break;
            }
            case 0x100:{ // WM_KEYDOWN
                const auto key=static_cast<std::uint32_t>(w&0xffffU);
                const bool shift=c.key_down(0x10),ctrl=c.key_down(0x11);
                if(c.navigate(key,shift,ctrl,fx))break;
                const auto edit_range=[&](bool back){return c.delete_range(back,ctrl);};
                if(key==0x2E && shift && !ctrl)goto cut;          // Shift+Delete
                if(key==0x2D && ctrl && !shift){(void)co_await c.copy(smin(t),smax(t));if(!c.alive())co_return done(e_fail,0);break;} // Ctrl+Insert
                if(key==0x2D && shift && !ctrl)goto paste;        // Shift+Insert
                if(key==0x2D){t.overtype=!t.overtype;break;}
                if(key==0x08 || key==0x2E){
                    if(read_only(t))break;
                    const auto [first,last]=edit_range(key==0x08);
                    if(!co_await c.allowed(msg,w,l,first,last))break;
                    if(!c.alive())co_return done(e_fail,0);
                    // EN_PROTECTED 回呼期間主機可能改動文件或選取：範圍不同就放棄這次刪除（避免刪到未經核准的範圍）
                    if(const auto [now_first,now_last]=edit_range(key==0x08);now_first!=first || now_last!=last)break;
                    (void)erase(t,first,last,uid_delete,fx);
                    break;
                }
                if(!ctrl){hr=s_msg_key_ignored;break;}
                switch(key){
                case 0x41:select(t,0,t.doc.size(),fx);break;     // Ctrl+A
                case 0x43:(void)co_await c.copy(smin(t),smax(t));if(!c.alive())co_return done(e_fail,0);break; // Ctrl+C
                case 0x58:goto cut;                              // Ctrl+X
                case 0x56:goto paste;                            // Ctrl+V
                case 0x5A:if(!read_only(t))(void)restore(t,t.undo,t.redo,fx);break; // Ctrl+Z
                case 0x59:if(!read_only(t))(void)restore(t,t.redo,t.undo,fx);break; // Ctrl+Y
                case 0x42:case 0x49:case 0x55:{                   // Ctrl+B／I／U
                    if(read_only(t) || !rich(t))break;
                    const auto effect=key==0x42?rt::cfe_bold:(key==0x49?rt::cfe_italic:rt::cfe_underline);
                    const auto current=smin(t)==smax(t)?insertion(t):t.doc.format_at(smin(t));
                    rt::CharFormat f;f.effects=(current.effects&effect)?0U:effect;if(effect==rt::cfe_bold)f.weight=static_cast<std::uint16_t>(f.effects?700U:400U);
                    if(!co_await c.allowed(msg,w,l,smin(t),smax(t)))break;
                    if(!c.alive())co_return done(e_fail,0);
                    apply_char(t,1,f,effect,fx);break;
                }
                case 0x4C:case 0x45:case 0x52:case 0x4A:{         // Ctrl+L／E／R／J
                    if(read_only(t) || !rich(t))break;
                    rt::ParaFormat f;f.alignment=key==0x4C?rt::pfa_left:(key==0x45?rt::pfa_center:(key==0x52?rt::pfa_right:rt::pfa_justify));
                    apply_para(t,f,rt::pfm_alignment,fx);break;
                }
                default:hr=s_msg_key_ignored;break;
                }
                break;
            cut:
                if(read_only(t) || smin(t)==smax(t) || (t.props&txt_usepassword))break;
                if(!co_await c.allowed(msg,w,l,smin(t),smax(t)))break;
                if(!c.alive())co_return done(e_fail,0);
                {
                    const auto first=smin(t),last=smax(t);
                    const auto copied=co_await c.copy(first,last);if(!c.alive())co_return done(e_fail,0);
                    if(copied && smin(t)==first && smax(t)==last)(void)erase(t,first,last,uid_cut,fx);
                }
                break;
            paste:
                if(read_only(t))break;
                {
                    const auto clip=co_await c.clipboard(0);if(!c.alive())co_return done(e_fail,0);if(!clip.ok)break;
                    if(!co_await c.allowed(msg,w,l,smin(t),smax(t)))break;
                    if(!c.alive())co_return done(e_fail,0);
                    (void)c.paste(clip,fx);
                }
                break;
            }
            case 0x101:case 0x104:case 0x105:hr=s_msg_key_ignored;break; // WM_KEYUP／WM_SYSKEYDOWN／WM_SYSKEYUP
            case 0x300:{ // WM_CUT
                if(read_only(t) || smin(t)==smax(t) || (t.props&txt_usepassword))break;
                if(!co_await c.allowed(msg,w,l,smin(t),smax(t)))break;
                if(!c.alive())co_return done(e_fail,0);
                const auto first=smin(t),last=smax(t);
                const auto copied=co_await c.copy(first,last);if(!c.alive())co_return done(e_fail,0);
                if(copied && smin(t)==first && smax(t)==last)(void)erase(t,first,last,uid_cut,fx);
                break;
            }
            case 0x301:(void)co_await c.copy(smin(t),smax(t));if(!c.alive())co_return done(e_fail,0);break; // WM_COPY
            case 0x302:case 0x440:{ // WM_PASTE／EM_PASTESPECIAL
                if(read_only(t))break;
                const auto clip=co_await c.clipboard(msg==0x440?static_cast<std::uint32_t>(w):0U);if(!c.alive())co_return done(e_fail,0);if(!clip.ok)break;
                if(!co_await c.allowed(msg,w,l,smin(t),smax(t)))break;
                if(!c.alive())co_return done(e_fail,0);
                (void)c.paste(clip,fx);break;
            }
            case 0x303:{ // WM_CLEAR
                if(read_only(t) || smin(t)==smax(t))break;
                if(!co_await c.allowed(msg,w,l,smin(t),smax(t)))break;
                if(!c.alive())co_return done(e_fail,0);
                (void)erase(t,smin(t),smax(t),uid_delete,fx);break;
            }
            case 0x304:case 0xC7:lresult=restore(t,t.undo,t.redo,fx)?1U:0U;break; // WM_UNDO／EM_UNDO
            case 0x454:lresult=restore(t,t.redo,t.undo,fx)?1U:0U;break;          // EM_REDO
            case 0xB1:case 0x437:{ // EM_SETSEL／EM_EXSETSEL
                std::int32_t start=0,end=0;
                if(msg==0xB1){start=s32(w);end=s32(l);}else if(l){start=s32(c.load32(l));end=s32(c.load32(l+4));}else break;
                const auto size=t.doc.size();
                if(start<0)start=-1; // 所有負值都等同 -1
                if(end<0)end=-1;
                if(start==0 && end==-1)select(t,0,size,fx);
                // 兩端相等且超出範圍（含 {-1,-1}）：插入點移到文件結尾，常用於附加文字
                else if(start==end && (start<0 || static_cast<std::size_t>(start)>size))select(t,size,size,fx);
                // 起點為負、終點不同：取消選取，插入點停在目前選取的結尾
                else if(start<0){const auto e=smax(t);select(t,e,e,fx);}
                else{
                    const auto a0=std::min<std::size_t>(static_cast<std::size_t>(std::max(start,0)),size);
                    const auto b0=end<0?size:std::min<std::size_t>(static_cast<std::size_t>(end),size);
                    select(t,a0,b0,fx);
                }
                lresult=smax(t);break;
            }
            case 0x43F:t.hide_selection=w!=0;fx.redraw=true;break; // EM_HIDESELECTION
            case 0x444:{ // EM_SETCHARFORMAT
                const auto f=read_char_format(m,l,process_ansi_codepage());
                if(!f){lresult=0;break;}
                const auto scope=static_cast<std::uint32_t>(w);
                if(scope&0x50U){lresult=1;break;} // SCF_ASSOCIATEFONT[2]：字型關聯表不影響文字
                if((scope&1) && smin(t)!=smax(t)){
                    if(!co_await c.allowed(msg,w,l,smin(t),smax(t))){lresult=0;break;}
                    if(!c.alive())co_return done(e_fail,0);
                }
                apply_char(t,scope,f->first,f->second,fx);lresult=1;break;
            }
            case 0x447:{ // EM_SETPARAFORMAT
                const auto f=read_para_format(m,l);if(!f){lresult=0;break;}
                apply_para(t,f->first,f->second,fx);lresult=1;break;
            }
            case 0x443:{ // EM_SETBKGNDCOLOR
                std::uint32_t previous=0;
                if(t.background)previous=*t.background;
                else{previous=static_cast<std::uint32_t>(co_await c.host(28,{5}));if(!c.alive())co_return done(e_fail,0);}
                if(w)t.background.reset();else t.background=static_cast<std::uint32_t>(l);
                fx.redraw=true;lresult=previous;break;
            }
            case 0x44D:{ // EM_SETOPTIONS（ECOOP_SET 1、OR 2、AND 3、XOR 4）
                const auto v=static_cast<std::uint32_t>(l);
                switch(w){case 1:t.options=v;break;case 2:t.options|=v;break;case 3:t.options&=v;break;case 4:t.options^=v;break;default:break;}
                fx.redraw=fx.caret=true;lresult=t.options;break;
            }
            case 0xCF:if(w)t.options|=eco_readonly;else t.options&=~eco_readonly;fx.redraw=fx.caret=true;lresult=1;break; // EM_SETREADONLY
            case 0xC5:case 0x435:{ // EM_LIMITTEXT／EM_EXLIMITTEXT
                const auto value=static_cast<std::uint32_t>(msg==0xC5?w:l);t.max_length=value?value:65536U;break;
            }
            case 0xCC:{ // EM_SETPASSWORDCHAR
                t.password=static_cast<char16_t>(w&0xffffU);
                if(t.password)t.props|=txt_usepassword;else t.props&=~txt_usepassword;
                t.dirty=true;fx.redraw=fx.caret=fx.bars=true;break;
            }
            case 0xB3:case 0xB4:{ // EM_SETRECT／EM_SETRECTNP
                if(!l)t.has_format_rect=false;
                else{
                    auto r=c.read_rect(l);
                    if(w==1){const auto v=view_rect(t);for(unsigned i=0;i<4;++i)r[i]+=v[i];}
                    t.format_rect=r;t.has_format_rect=true;
                }
                t.dirty=true;fx.caret=fx.bars=true;if(msg==0xB3)fx.redraw=true;break;
            }
            case 0xD3:{ // EM_SETMARGINS
                const auto flags=static_cast<std::uint32_t>(w&0xffffU);
                if(flags==0xffffU){t.margin_left=t.margin_right=0;}
                else{
                    if(flags&1)t.margin_left=static_cast<std::int16_t>(l&0xffffU);
                    if(flags&2)t.margin_right=static_cast<std::int16_t>((l>>16)&0xffffU);
                }
                t.dirty=true;fx.redraw=fx.caret=fx.bars=true;break;
            }
            case 0x448:t.target_width=s32(l);t.dirty=true;fx.redraw=fx.caret=fx.bars=fx.resize=true;lresult=1;break; // EM_SETTARGETDEVICE
            case 0x4E1:{ // EM_SETZOOM
                const auto num=s32(w),den=s32(l);
                if(num==0 && den==0){t.zoom_num=t.zoom_den=0;}
                else if(num<=0 || den<=0 || static_cast<std::int64_t>(num)*64<=den || static_cast<std::int64_t>(den)*64<=num){lresult=0;break;}
                else{t.zoom_num=num;t.zoom_den=den;}
                t.dirty=true;fx.redraw=fx.caret=fx.bars=fx.resize=true;lresult=1;break;
            }
            case 0x4DF:{ // EM_SETFONTSIZE（點數增減；依段套用）
                const auto delta=s32(w)*20;
                if(!rich(t) || smin(t)==smax(t)){
                    auto f=insertion(t);f.height=std::clamp(f.height+delta,20,1638*20);
                    apply_char(t,rich(t)?1U:4U,f,rt::cfm_size,fx);lresult=1;break;
                }
                remember(t,uid_unknown);
                for(auto k=smin(t);k<smax(t);){
                    auto j=k+1;while(j<smax(t) && t.doc.format_id(j)==t.doc.format_id(k))++j;
                    auto f=t.doc.format_at(k);f.height=std::clamp(f.height+delta,20,1638*20);
                    t.doc.set_char_format(k,j,f,rt::cfm_size);k=j;
                }
                t.modified=true;t.dirty=true;fx.redraw=fx.caret=fx.bars=fx.resize=true;lresult=1;break;
            }
            case 0x459:{ // EM_SETTEXTMODE：只在沒有文字時可改
                if(t.doc.size() || !t.undo.empty()){lresult=1;break;}
                auto mode=static_cast<std::uint32_t>(w);
                if(!(mode&(tm_plaintext|tm_richtext)))mode|=t.text_mode&(tm_plaintext|tm_richtext);
                if(!(mode&(tm_singlelevelundo|tm_multilevelundo)))mode|=t.text_mode&(tm_singlelevelundo|tm_multilevelundo);
                if(!(mode&(tm_singlecodepage|tm_multicodepage)))mode|=t.text_mode&(tm_singlecodepage|tm_multicodepage);
                if((mode&tm_plaintext) && (mode&tm_richtext)){lresult=e_invalidarg;break;}
                t.text_mode=mode;if(mode&tm_singlelevelundo)t.undo_limit=std::min<std::uint32_t>(t.undo_limit,1);
                t.dirty=true;fx.redraw=true;lresult=0;break;
            }
            case 0x45B:t.auto_url=static_cast<std::uint32_t>(w);t.dirty=true;fx.redraw=true;lresult=0;break; // EM_AUTOURLDETECT
            case 0x460:{ // EM_SHOWSCROLLBAR
                (void)co_await c.host(5,{w,l?1U:0U});if(!c.alive())co_return done(e_fail,0);
                t.bars[w?3U:0U]=-1;break;
            }
            case 0x4DE:{ // EM_SETSCROLLPOS
                if(l){t.scroll_x=s32(c.load32(l));t.scroll_y=s32(c.load32(l+4));clamp_scroll(t);}
                fx.redraw=fx.bars=fx.caret=true;lresult=1;break;
            }
            case 0xB5:{ // EM_SCROLL
                std::int32_t lines=0;
                switch(w){
                case 0:lines=scroll_lines(t,-1);break;case 1:lines=scroll_lines(t,1);break;
                case 2:case 3:{
                    const auto before=first_visible_line(t);
                    t.scroll_y+=w==2?-view_height(t):view_height(t);clamp_scroll(t);
                    lines=static_cast<std::int32_t>(static_cast<std::int64_t>(first_visible_line(t))-static_cast<std::int64_t>(before));break;
                }
                default:hr=s_ok;lresult=0;break;
                }
                if(w<=3)lresult=(static_cast<std::uint32_t>(lines)&0xffffU)|0x10000U;
                fx.redraw=fx.bars=fx.caret=true;break;
            }
            case 0xB6:{ // EM_LINESCROLL
                (void)scroll_lines(t,s32(l));
                if(!wraps(t)){t.scroll_x+=s32(w)*8;clamp_scroll(t);}
                fx.redraw=fx.bars=fx.caret=true;lresult=multiline(t)?1U:0U;break;
            }
            case 0xB7:fx.scroll=true;fx.caret=true;break; // EM_SCROLLCARET
            case 0x115:case 0x114:{ // WM_VSCROLL／WM_HSCROLL
                const bool vertical=msg==0x115;const auto code=w&0xffffU;const auto position=static_cast<std::int32_t>((w>>16)&0xffffU);
                auto& value=vertical?t.scroll_y:t.scroll_x;const auto page=vertical?view_height(t):view_width(t);
                switch(code){
                case 0:if(vertical)(void)scroll_lines(t,-1);else value-=16;break;
                case 1:if(vertical)(void)scroll_lines(t,1);else value+=16;break;
                case 2:value-=page;break;case 3:value+=page;break;
                case 4:case 5:value=position;break;
                case 6:value=0;break;case 7:value=INT32_MAX/2;break;
                default:break;
                }
                clamp_scroll(t);fx.redraw=fx.bars=fx.caret=true;break;
            }
            case 0x20A:{ // WM_MOUSEWHEEL
                const auto delta=static_cast<std::int16_t>((w>>16)&0xffffU);
                (void)scroll_lines(t,-delta*3/120);fx.redraw=fx.bars=fx.caret=true;break;
            }
            case 0x441:fx.force_resize=fx.resize=true;break; // EM_REQUESTRESIZE
            case 0x30:{ // WM_SETFONT
                if(!w)break;
                GuestScratch scratch(*this,m,s);const auto logfont=scratch.allocate(96);if(!logfont)break;
                if(!c.gdi("GetObjectW",{w,92,logfont}))break;
                rt::CharFormat f;const auto height=s32(c.load32(logfont));
                const auto pixels=height<0?-height:height*4/5;
                f.height=std::max(20,static_cast<std::int32_t>(static_cast<std::int64_t>(pixels)*1440/std::max(t.dpi,1)));
                f.weight=static_cast<std::uint16_t>(std::clamp<std::int32_t>(s32(c.load32(logfont+16)),0,1000));if(!f.weight)f.weight=400;
                f.effects=(f.weight>=700?rt::cfe_bold:0U)|(m.load(GuestAddress{logfont+20},8)?rt::cfe_italic:0U)|
                    (m.load(GuestAddress{logfont+21},8)?rt::cfe_underline:0U)|(m.load(GuestAddress{logfont+22},8)?rt::cfe_strikeout:0U);
                f.charset=static_cast<std::uint8_t>(m.load(GuestAddress{logfont+23},8));f.pitch_family=static_cast<std::uint8_t>(m.load(GuestAddress{logfont+27},8));
                f.face=read_utf16_truncated(m,GuestAddress{logfont+28},31);
                apply_char(t,4,f,rt::cfm_size|rt::cfm_weight|rt::cfe_bold|rt::cfe_italic|rt::cfe_underline|rt::cfe_strikeout|rt::cfm_charset|rt::cfm_face,fx);
                break;
            }
            case 0x07: // WM_SETFOCUS
                if(!t.focused){t.focused=true;fx.focus_in=true;}
                fx.caret=fx.redraw=true;break;
            case 0x08: // WM_KILLFOCUS
                if(t.focused){t.focused=false;fx.focus_out=true;}
                if(t.capturing){t.capturing=false;fx.capture_off=true;}
                fx.caret=fx.redraw=true;break;
            case 0x201:case 0x203:{ // WM_LBUTTONDOWN／WM_LBUTTONDBLCLK
                if(!t.focused)fx.request_focus=true;
                const auto v=view_rect(t);const auto pos=position_at(t,x,y);
                if(msg==0x201 && t.selbar>0 && x<v[0] && x>=t.client[0] && !t.layout.lines.empty()){ // 選取列：整行
                    const auto& line=t.layout.lines[rt::line_of(t.layout,pos)];
                    select(t,line.first,line.paragraph_end && line.last<t.doc.size()?line.last+1:line.last,fx);
                }else if(msg==0x203){const auto [first,last]=word_at(t.doc,pos);select(t,first,last,fx);}
                else select(t,(w&4)?t.anchor:pos,pos,fx); // MK_SHIFT 延伸選取
                t.capturing=true;fx.capture_on=true;break;
            }
            case 0x200: // WM_MOUSEMOVE
                if(t.capturing){select(t,t.anchor,position_at(t,x,y),fx);fx.scroll=true;}
                break;
            case 0x202: // WM_LBUTTONUP
                if(t.capturing){t.capturing=false;fx.capture_off=true;}
                break;
            case 0x449:{ // EM_STREAMIN
                if(!l)break;
                const auto flags=static_cast<std::uint32_t>(w);
                const auto cookie=c.load(l),callback=c.load(l+unit+4U);const auto error=l+unit; // EDITSTREAM 以 4 位元組封裝
                c.store32(error,0);
                if(!callback)break;
                std::string data;
                {
                    GuestScratch scratch(*this,m,s);const auto buffer=scratch.allocate(4096),cell=scratch.allocate(8);
                    if(!buffer || !cell){c.store32(error,0xffffffffU);break;}
                    while(data.size()<(std::size_t{1}<<26)){
                        c.store32(cell,0);
                        const auto r=static_cast<std::uint32_t>(co_await service_callback::call_value(callback,{cookie,buffer,4096,cell}));
                        if(!c.alive())co_return done(e_fail,0);
                        if(r){c.store32(error,r);break;}
                        const auto n=std::min<std::uint32_t>(c.load32(cell),4096);if(!n)break;
                        std::vector<std::uint8_t> chunk(n);m.read(GuestAddress{buffer},chunk);data.append(chunk.begin(),chunk.end());
                    }
                }
                const bool selection=(flags&0x8000U)!=0,want_rtf=(flags&0xfU)==2 || (flags&0xfU)==3;
                std::optional<std::string> rtf;std::u16string text;
                if(want_rtf && rt::looks_like_rtf(data))rtf=data;
                else if(flags&0x10U)text=utf16le(data);
                else text=decode_page(data,(flags&0x20U)?static_cast<std::uint32_t>((w>>16)&0xffffU):process_ansi_codepage());
                if(selection){
                    if(!co_await c.allowed(msg,w,l,smin(t),smax(t)))break;
                    if(!c.alive())co_return done(e_fail,0);
                    if(rtf && rich(t))lresult=put_fragment(t,smin(t),smax(t),rt::read_rtf(*rtf,make_codec(),insertion(t),t.doc.paragraph(t.doc.paragraph_of(smin(t)))),false,uid_unknown,fx,true,false);
                    else lresult=put_text(t,smin(t),smax(t),rtf?rt::read_rtf(*rtf,make_codec(),insertion(t),t.doc.default_paragraph()).text:text,uid_unknown,fx,true,false);
                }else{lresult=c.replace_all(rtf,text,false,fx);t.modified=false;}
                break;
            }
            case 0x44A:{ // EM_STREAMOUT
                if(!l)break;
                const auto flags=static_cast<std::uint32_t>(w);
                const auto cookie=c.load(l),callback=c.load(l+unit+4U);const auto error=l+unit; // EDITSTREAM 以 4 位元組封裝
                c.store32(error,0);
                if(!callback)break;
                const bool selection=(flags&0x8000U)!=0,want_rtf=(flags&0xfU)==2 || (flags&0xfU)==3;
                const auto first=selection?smin(t):0,last=selection?smax(t):t.doc.size();
                std::string data;
                if(want_rtf)data=rt::write_rtf(t.doc,first,last,!selection,make_codec());
                else{
                    const auto text=rt::text_range(t.doc,first,last,true);
                    if(flags&0x10U){for(const auto ch:text){data.push_back(static_cast<char>(ch&0xff));data.push_back(static_cast<char>(ch>>8));}}
                    else data=encode_page(text,(flags&0x20U)?static_cast<std::uint32_t>((w>>16)&0xffffU):process_ansi_codepage());
                }
                GuestScratch scratch(*this,m,s);const auto buffer=scratch.allocate(4096),cell=scratch.allocate(8);
                if(!buffer || !cell){c.store32(error,0xffffffffU);break;}
                std::size_t offset=0;
                while(offset<data.size()){
                    const auto n=std::min<std::size_t>(data.size()-offset,4096);
                    m.write(GuestAddress{buffer},std::span(reinterpret_cast<const std::uint8_t*>(data.data()+offset),n));
                    c.store32(cell,0);
                    const auto r=static_cast<std::uint32_t>(co_await service_callback::call_value(callback,{cookie,buffer,n,cell}));
                    if(!c.alive())co_return done(e_fail,0);
                    if(r){c.store32(error,r);break;}
                    const auto written=std::min<std::size_t>(c.load32(cell),n);if(!written)break;
                    offset+=written;
                }
                lresult=(flags&0x10U) && !want_rtf?offset/2:offset;
                break;
            }
            case 0x439:{ // EM_FORMATRANGE
                if(!l){t.band_valid=false;break;}
                const auto hdc=c.load(l);
                const auto rc=c.read_rect(l+2U*unit);const auto range=l+2U*unit+32;
                const auto cp_min=s32(c.load32(range)),cp_max=s32(c.load32(range+4));
                auto dpi_x=static_cast<std::int32_t>(c.gdi("GetDeviceCaps",{hdc,88})),dpi_y=static_cast<std::int32_t>(c.gdi("GetDeviceCaps",{hdc,90}));
                if(dpi_x<=0)dpi_x=96;if(dpi_y<=0)dpi_y=96;
                const auto px=[](std::int32_t twips,std::int32_t dpi){return static_cast<std::int32_t>(static_cast<std::int64_t>(twips)*dpi/1440);};
                const std::array<std::int32_t,4> area{px(rc[0],dpi_x),px(rc[1],dpi_y),px(rc[2],dpi_x),px(rc[3],dpi_y)};
                std::optional<Ctx::Colors> colors;
                if(w && hdc){colors=co_await c.colors();if(!c.alive())co_return done(e_fail,0);} // 先取顏色，之後到繪製前不再交出控制
                auto band=make_layout(t,native_gui_.get(),std::max(area[2]-area[0],1),dpi_y);
                const auto size=t.doc.size();
                const auto start=std::min<std::size_t>(static_cast<std::size_t>(std::max(cp_min,0)),size);
                const auto stop=cp_max<0?size:std::min<std::size_t>(static_cast<std::size_t>(cp_max),size);
                const auto first_line=band.lines.empty()?0:rt::line_of(band,start);
                const auto top=band.lines.empty()?0:band.lines[first_line].top;
                auto last_line=first_line;
                while(last_line<band.lines.size() && band.lines[last_line].first<std::max(stop,start+1) &&
                      (last_line==first_line || band.lines[last_line].top-top+band.lines[last_line].height<=area[3]-area[1]))++last_line;
                const auto next=start>=size?start:(last_line<band.lines.size()?std::min(band.lines[last_line].first,stop):stop);
                const auto range_last=std::min(next,stop);
                if(colors && start<size){
                    const auto saved=c.gdi("SaveDC",{hdc});
                    (void)c.gdi("IntersectClipRect",{hdc,sx(area[0]),sx(area[1]),sx(area[2]),sx(area[3])});
                    (void)c.gdi("SetBkMode",{hdc,1});(void)c.gdi("SetTextAlign",{hdc,24});
                    c.draw_text(hdc,band,area[0],area[1]-top,area,*colors,0,0,dpi_y,first_line,last_line,start,range_last);
                    if(saved)(void)c.gdi("RestoreDC",{hdc,saved});
                }
                t.band=std::move(band);t.band_first=first_line;t.band_last=start<size?last_line:first_line;t.band_dpi=dpi_y;t.band_top=top;t.band_hdc=hdc;
                t.band_from=start;t.band_to=range_last;t.band_valid=true;
                lresult=next;break;
            }
            case 0x433:{ // EM_DISPLAYBAND
                if(!l || !t.band_valid || !t.band_hdc){lresult=0;break;}
                const auto area=c.read_rect(l);const auto hdc=t.band_hdc;
                const auto colors=co_await c.colors();if(!c.alive())co_return done(e_fail,0);
                const auto saved=c.gdi("SaveDC",{hdc});
                (void)c.gdi("IntersectClipRect",{hdc,sx(area[0]),sx(area[1]),sx(area[2]),sx(area[3])});
                (void)c.gdi("SetBkMode",{hdc,1});(void)c.gdi("SetTextAlign",{hdc,24});
                if(t.band_valid)c.draw_text(hdc,t.band,area[0],area[1]-t.band_top,area,colors,0,0,t.band_dpi,t.band_first,t.band_last,t.band_from,t.band_to);
                if(saved)(void)c.gdi("RestoreDC",{hdc,saved});
                lresult=1;break;
            }
            default:hr=s_false;break;
            }
            if(!c.alive())co_return done(hr,lresult);
            (void)co_await c.apply(fx);
            co_return done(hr,lresult);
        });
    }

    if(method=="TxDraw"){
        const auto hdc=a(4),bounds=a(6),update=a(8);const auto view=s32(a(11)); // TXTVIEW_ACTIVE 0／TXTVIEW_INACTIVE -1
        if(!hdc)return finish(e_invalidarg);
        return nested_continuation(state,memory,"TextServ",[this,service,object,unit,bits,hdc,bounds,update,view](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            Ctx c{*this,s,m,object,unit,bits};
            if(!object->client_known && !bounds){(void)co_await c.refresh(txt_clientrectchange,false);}
            if(!c.alive()){call.return_to(s,e_fail);co_return std::optional<std::uint32_t>{};}
            const auto colors=co_await c.colors();
            if(!c.alive()){call.return_to(s,e_fail);co_return std::optional<std::uint32_t>{};}
            auto& t=*object;
            std::optional<std::array<std::int32_t,4>> area;if(update)area=c.read_rect(update);
            std::optional<std::array<std::int32_t,4>> rect;if(bounds)rect=c.read_rect(bounds);
            auto dpi=static_cast<std::int32_t>(c.gdi("GetDeviceCaps",{hdc,90}));if(dpi<=0)dpi=t.dpi;
            if(view==0 && dpi==t.dpi){
                // 就地作用中檢視：邊界即用戶端矩形，沿用捲動與選取狀態
                if(rect && (*rect!=t.client || !t.client_known)){t.client=*rect;t.client_known=true;t.dirty=true;}
                c.paint(hdc,area,colors);
            }else{
                // 非作用中檢視或不同 DPI 的裝置（例如列印、縮圖）：以暫時的矩形、DPI 與版面繪製，繪製後還原，
                // 不改動就地檢視的用戶端矩形、捲動位置與版面
                const auto saved_client=t.client;const auto saved_known=t.client_known;const auto saved_dpi=t.dpi;
                const auto saved_inset=t.inset;const auto saved_selbar=t.selbar;const auto saved_x=t.scroll_x,saved_y=t.scroll_y;
                auto saved_layout=t.layout;const auto saved_dirty=t.dirty;const auto saved_width=t.layout_width,saved_layout_dpi=t.layout_dpi;
                if(rect){t.client=*rect;t.client_known=true;}
                if(dpi!=t.dpi){
                    t.dpi=dpi;
                    for(unsigned i=0;i<4;++i)t.inset[i]=std::max(0,himetric_to_pixels(t.inset_himetric[i],dpi));
                    t.selbar=std::max(0,himetric_to_pixels(t.selbar_himetric,dpi));
                }
                if(view!=0){t.scroll_x=0;t.scroll_y=0;}
                else{t.scroll_x=static_cast<std::int32_t>(static_cast<std::int64_t>(t.scroll_x)*dpi/std::max(saved_dpi,1));
                     t.scroll_y=static_cast<std::int32_t>(static_cast<std::int64_t>(t.scroll_y)*dpi/std::max(saved_dpi,1));}
                t.dirty=true;
                c.paint(hdc,area,colors);
                t.client=saved_client;t.client_known=saved_known;t.dpi=saved_dpi;t.inset=saved_inset;t.selbar=saved_selbar;
                t.scroll_x=saved_x;t.scroll_y=saved_y;t.layout=std::move(saved_layout);t.dirty=saved_dirty;
                t.layout_width=saved_width;t.layout_dpi=saved_layout_dpi;
            }
            call.return_to(s,s_ok);co_return std::optional<std::uint32_t>{};
        });
    }
    if(method=="TxGetHScroll" || method=="TxGetVScroll"){
        sync.layout();clamp_scroll(t);
        const bool vertical=method=="TxGetVScroll";
        const auto content=vertical?t.layout.height:content_width(t);const auto page=vertical?view_height(t):view_width(t);
        const std::array<std::uint64_t,4> values{0,sx(content),sx(vertical?t.scroll_y:t.scroll_x),sx(page)};
        for(unsigned i=0;i<4;++i)if(const auto p=a(i))memory.store(GuestAddress{p},32,values[i]&0xffffffffU);
        if(const auto p=a(4))memory.store(GuestAddress{p},32,content>page?1U:0U);
        return finish(s_ok);
    }
    if(method=="TxQueryHitPoint"){
        const auto client=a(6),out=a(9);const auto x=s32(a(7)),y=s32(a(8));
        if(!out)return finish(e_invalidarg);
        const auto r=client?sync.read_rect(client):t.client;
        std::uint32_t hit=0; // TXTHITRESULT_NOHIT
        if(x>=r[0] && x<r[2] && y>=r[1] && y<r[3]){
            if(r!=t.client){
                // 以呼叫端的矩形暫時排版判斷，之後還原就地檢視的狀態
                const auto saved_client=t.client;auto saved_layout=t.layout;const auto saved_dirty=t.dirty;
                const auto saved_width=t.layout_width,saved_dpi=t.layout_dpi;
                t.client=r;t.dirty=true;sync.layout();
                hit=char_at(t,x,y)?3U:(t.back_style==0?1U:3U);
                t.client=saved_client;t.layout=std::move(saved_layout);t.dirty=saved_dirty;t.layout_width=saved_width;t.layout_dpi=saved_dpi;
            }else{
                sync.layout();
                hit=char_at(t,x,y)?3U:(t.back_style==0?1U:3U); // HIT／TRANSPARENT
            }
        }
        memory.store(GuestAddress{out},32,hit);
        return finish(s_ok);
    }
    if(method=="OnTxSetCursor"){
        const auto client=a(6);const auto x=s32(a(7)),y=s32(a(8));
        return nested_continuation(state,memory,"TextServ",[this,service,object,unit,bits,client,x,y](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            Ctx c{*this,s,m,object,unit,bits};auto& t=*object;
            if(client){const auto r=c.read_rect(client);if(r!=t.client || !t.client_known){t.client=r;t.client_known=true;}}
            c.layout();
            const auto v=view_rect(t);
            std::uint64_t id=32513;bool text=true; // IDC_IBEAM
            const auto at=char_at(t,x,y);
            if(at && is_link(t,*at)){
                id=32649;text=false; // IDC_HAND
                if(const auto range=link_range(t,*at);range && (t.event_mask&enm_link)){
                    const auto r=co_await c.notify(en_link,c.range_payload(0x20,0,(static_cast<std::uint32_t>(x)&0xffffU)|((static_cast<std::uint32_t>(y)&0xffffU)<<16),range->first,range->second),true);
                    if(!c.alive() || r){call.return_to(s,s_ok);co_return std::optional<std::uint32_t>{};}
                }
            }else if(x<v[0] || x>=v[2] || y<v[1] || y>=v[3] || (at && *at>=smin(t) && *at<smax(t))){id=32512;text=false;} // IDC_ARROW
            const auto cursor=c.user("LoadCursorW",{0,id});
            (void)co_await c.host(19,{cursor,text?1U:0U});
            call.return_to(s,s_ok);co_return std::optional<std::uint32_t>{};
        });
    }
    if(method=="OnTxInPlaceActivate"){
        const auto client=a(0);
        return nested_continuation(state,memory,"TextServ",[this,service,object,unit,bits,client](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            Ctx c{*this,s,m,object,unit,bits};auto& t=*object;
            t.in_place=true;
            if(client){t.client=c.read_rect(client);t.client_known=true;}
            else (void)co_await c.refresh(txt_clientrectchange,false);
            if(!c.alive()){call.return_to(s,e_fail);co_return std::optional<std::uint32_t>{};}
            Effects fx;fx.redraw=fx.caret=fx.bars=true;t.bars.fill(-1);
            (void)co_await c.apply(fx);
            call.return_to(s,s_ok);co_return std::optional<std::uint32_t>{};
        });
    }
    if(method=="OnTxInPlaceDeactivate"){
        if(!t.caret_shown && !t.capturing){t.in_place=false;return finish(s_ok);}
        return nested_continuation(state,memory,"TextServ",[this,service,object,unit,bits](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            Ctx c{*this,s,m,object,unit,bits};auto& t=*object;
            t.in_place=false;
            if(t.caret_shown){t.caret_shown=false;(void)co_await c.host(12,{0});}
            if(c.alive() && t.capturing){t.capturing=false;(void)co_await c.host(17,{0});}
            call.return_to(s,s_ok);co_return std::optional<std::uint32_t>{};
        });
    }
    if(method=="OnTxUIActivate"){t.ui_active=true;return finish(s_ok);}
    if(method=="OnTxUIDeactivate"){t.ui_active=false;return finish(s_ok);}
    if(method=="TxGetText"){
        const auto out=a(0);if(!out)return finish(e_invalidarg);
        const auto& text=t.doc.text();
        if(text.empty()){memory.store(GuestAddress{out},bits,0);return finish(s_ok);}
        const auto bstr=nested_service(state,memory,"oleaut32.dll","SysAllocStringLen",{0,text.size()});
        memory.store(GuestAddress{out},bits,bstr);
        if(!bstr)return finish(e_outofmemory);
        sync.write_units(bstr,text,true);
        return finish(s_ok);
    }
    if(method=="TxSetText"){
        const auto p=a(0);
        return nested_continuation(state,memory,"TextServ",[this,service,object,unit,bits,p](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            Ctx c{*this,s,m,object,unit,bits};
            if(!object->client_known)(void)co_await c.refresh(txt_clientrectchange,false);
            if(!c.alive()){call.return_to(s,e_fail);co_return std::optional<std::uint32_t>{};}
            const auto text=c.read_text(p);Effects fx;
            (void)c.replace_all(c.rtf_of(text),text,false,fx);object->modified=false;
            (void)co_await c.apply(fx);
            call.return_to(s,s_ok);co_return std::optional<std::uint32_t>{};
        });
    }
    if(method=="TxGetCurTargetX"){
        const auto out=a(0);if(!out)return finish(e_invalidarg);
        sync.layout();
        const auto x=t.target_x>=0?t.target_x:rt::caret_at(t.layout,t.active).x;
        memory.store(GuestAddress{out},32,static_cast<std::uint32_t>(x));
        return finish(s_ok);
    }
    if(method=="TxGetBaseLinePos")return finish(e_notimpl);
    if(method=="TxGetNaturalSize"){
        const auto hdc=a(1),pw=a(6),ph=a(7);const auto mode=static_cast<std::uint32_t>(a(4));
        if(!pw || !ph)return finish(e_invalidarg);
        auto dpi=t.dpi;
        if(hdc)if(const auto value=static_cast<std::int32_t>(nested_service(state,memory,"gdi32.dll","GetDeviceCaps",{hdc,90}));value>0)dpi=value;
        const auto width_in=s32(memory.load(GuestAddress{pw},32)),height_in=s32(memory.load(GuestAddress{ph},32));
        const auto extra_w=t.inset[0]+t.inset[2]+t.selbar+t.margin_left+t.margin_right,extra_h=t.inset[1]+t.inset[3];
        const auto l=make_layout(t,native_gui_.get(),std::max(width_in-extra_w,0),dpi);
        std::int32_t width=width_in,height=l.height+extra_h;
        if((mode&0xfU)==2){ // TXTNS_ROUNDTOLINE：不超過提議高度的整行
            std::int32_t fit=l.lines.empty()?0:l.lines.front().height;
            for(const auto& line:l.lines)if(line.top+line.height<=height_in-extra_h)fit=line.top+line.height;
            height=fit+extra_h;
        }else width=wraps(t)?std::min(width_in,l.width+1+extra_w):l.width+1+extra_w;
        memory.store(GuestAddress{pw},32,static_cast<std::uint32_t>(width));memory.store(GuestAddress{ph},32,static_cast<std::uint32_t>(height));
        return finish(s_ok);
    }
    if(method=="TxGetDropTarget"){
        if(const auto out=a(0))memory.store(GuestAddress{out},bits,0);
        return finish(e_notimpl);
    }
    if(method=="OnTxPropertyBitsChange"){
        const auto mask=static_cast<std::uint32_t>(a(0)),value=static_cast<std::uint32_t>(a(1));
        return nested_continuation(state,memory,"TextServ",[this,service,object,unit,bits,mask,value](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);
            Ctx c{*this,s,m,object,unit,bits};auto& t=*object;
            const auto state_mask=mask&property_bits;
            t.props=(t.props&~state_mask)|(value&state_mask);
            const auto changes=mask&(txt_maxlengthchange|txt_scrollbarchange|txt_charformatchange|txt_paraformatchange|txt_selbarchange|
                txt_viewinsetchange|txt_backstylechange|txt_clientrectchange);
            (void)co_await c.refresh(changes,(mask&txt_usepassword) && (value&txt_usepassword));
            if(!c.alive()){call.return_to(s,e_fail);co_return std::optional<std::uint32_t>{};}
            t.dirty=true;
            if(!multiline(t))if(const auto p=t.doc.text().find(cr);p!=std::u16string::npos){ // 改為單行：截在第一個段落標記
                t.doc.replace(p,t.doc.size(),std::u16string_view{},t.doc.format_at(p));t.anchor=std::min(t.anchor,p);t.active=std::min(t.active,p);
                t.band_valid=false;
            }
            Effects fx;fx.redraw=fx.caret=fx.bars=fx.resize=true;
            (void)co_await c.apply(fx);
            call.return_to(s,s_ok);co_return std::optional<std::uint32_t>{};
        });
    }
    if(method=="TxGetCachedSize"){
        const auto pw=a(0),ph=a(1);
        if(pw)memory.store(GuestAddress{pw},32,static_cast<std::uint32_t>(std::max(0,t.client[2]-t.client[0])));
        if(ph)memory.store(GuestAddress{ph},32,static_cast<std::uint32_t>(std::max(0,t.client[3]-t.client[1])));
        return finish(s_ok);
    }
    throw HostCallFault("文字服務方法不明");
}
