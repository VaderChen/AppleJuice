// xmllite.dll 匯出與 IXmlReader／IXmlWriter／IXmlReaderInput／IXmlWriterOutput 方法（windows_msxml.cpp 的 invoke_msxml 開頭引入）。
// - 讀取器：SetInput 經客體 COM 把 IStream／ISequentialStream 讀完（上限 128 MiB），第一次 Read 才以 libxml2 SAX2 事件解析成節點序列（致命錯誤前的
//   節點保留，錯誤在讀到該處時回報）；XML 宣告由原始位元組補出（SAX 不回報），version／encoding／standalone 為其屬性。DtdProcessing 預設 Prohibit（遇到 DOCTYPE 回
//   WC_E_DTDPROHIBITED）；不載入外部 DTD／實體（XML_PARSE_NONET，不設 DTDLOAD），內部一般實體以宣告內容當文字。ConformanceLevel_Fragment 以合成根元素解析。
// - 寫入器：文字先累積在宿主端，Flush、WriteEndDocument、切換輸出、Release 或累積超過 64K 字元時，依輸出編碼（ICU；無法表示的字元寫成 &#xHHHH;）
//   經客體 ISequentialStream::Write 寫出；ByteOrderMark 只用於 UTF-8／UTF-16。縮排以兩個空白與 CRLF。命名空間依範圍內的宣告自動補上 xmlns。
// - 未支援：IMalloc 參數只接受不使用（物件配置在客體 process heap）；WriteNode／WriteNodeShallow／WriteAttributes 只接受本模組的讀取器；
//   E_PENDING 式的漸進輸入；行列號取自 libxml2 解析位置（約略）；序言／結尾的空白節點與 DOCTYPE 的內部子集值不回報；MaxEntityExpansion 以展開的
//   字元數計算；XmlResolver／MultiLanguage 依 COM 規則持有參照，但外部資源一律不載入。
{
    namespace xl=xmllite;
    const WindowsCall xarg(state,memory,service);const auto method=service.symbol;
    const unsigned width=x86_?4U:8U;const auto width_bits=static_cast<std::uint8_t>(width*8);
    static constexpr std::string_view job_kind="xmllite 客體呼叫";
    // 客體 COM 呼叫完成後原 API 會重新進入一次：直接取回協程已寫入的結果，不重做本方法的副作用。
    if(service_callback::completed(this,threads_.current,job_kind,state)){
        try{return nested_continuation(state,memory,job_kind,[](GuestState&,GuestMemory&)->service_callback::Task<std::optional<std::uint32_t>>{co_return std::optional<std::uint32_t>{};});}
        catch(const std::bad_alloc&){xarg.return_to(state,xl::e_outofmemory);return std::nullopt;}
    }
    const auto done=[&](std::uint64_t value){xarg.return_to(state,value);return std::optional<std::uint32_t>{};};
    auto& own=xl::state_of(this);std::unique_lock lock(own.guard);
    const auto drop_cache=[&](xl::Object& o){for(const auto& [text,at]:o.cache)(void)free_heap(memory,at,state);o.cache.clear();};
    const auto destroy=[&](std::uint64_t pointer){
        const auto it=own.objects.find(pointer);if(it==own.objects.end())return;
        drop_cache(it->second);own.objects.erase(it);(void)free_heap(memory,pointer,state);
    };
    // 需要客體 COM 呼叫的收尾：依序寫出位元組、Release、AddRef、QI 出 ISequentialStream（寫入器）、讀完串流（讀取器），最後更新物件狀態。
    struct Job{
        std::uint64_t self{};std::uint32_t status{};bool keep_status{};
        std::uint64_t write_sink{};std::vector<std::uint8_t> bytes;std::vector<std::uint64_t> release;std::uint64_t addref{};
        std::uint64_t query{};std::uint64_t read{};bool destroy{};std::uint64_t failure_out{};
        int restore_property{-1};std::uint64_t restore_value{}; // SetProperty 進入前改寫的介面屬性（0 MultiLanguage、3 XmlResolver）與原值
    };
    const auto run_job=[&](Job job)->std::optional<std::uint32_t>{
        if(lock.owns_lock())lock.unlock(); // 協程可能不經客體呼叫就同步完成，屆時會自行取得狀態鎖
        const auto self=job.self,failure_out=job.failure_out;const bool destroying=job.destroy;const int restore_property=job.restore_property;const auto restore_value=job.restore_value;
        // 續行無法建立（續行數已滿或配置失敗）時本方法的宿主端修改要復原：建立中的物件移除並清空輸出指標，要銷毀的物件直接移除。
        const auto undo=[&]{
            if(!lock.owns_lock())lock.lock();
            if(failure_out){try{memory.store(GuestAddress{failure_out},width_bits,0);}catch(const MemoryFault&){}}
            if(failure_out || destroying)destroy(self);
            // SetProperty 已寫入的介面屬性還原為原值：新值沒有 AddRef，原值也還沒 Release。
            if(restore_property>=0)if(const auto it=own.objects.find(self);it!=own.objects.end())(restore_property==0?it->second.multi_language:it->second.resolver)=restore_value;
        };
        try{return nested_continuation(state,memory,job_kind,[this,service,job=std::move(job)](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const unsigned slot=x86_?4U:8U;const auto size_bits=static_cast<std::uint8_t>(slot*8);
            std::vector<std::uint64_t> blocks;
            struct Cleanup{WindowsServices& self;GuestMemory& m;GuestState& s;std::vector<std::uint64_t>& blocks;~Cleanup(){for(const auto block:blocks)(void)self.free_heap(m,block,s);}} cleanup{*this,m,s,blocks};
            const auto scratch=[&](std::size_t size)->std::uint64_t{const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};blocks.push_back(block);return block;};
            const auto com=[&](std::uint64_t object,unsigned index,std::vector<std::uint64_t> arguments)->service_callback::Task<std::uint64_t>{
                const auto target=m.load(GuestAddress{m.load(GuestAddress{object},size_bits)+std::uint64_t{index}*slot},size_bits);
                arguments.insert(arguments.begin(),object);co_return co_await service_callback::call_value(target,std::move(arguments));};
            static constexpr std::array<std::uint8_t,16> iid_stream{0x0c,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},
                iid_sequential{0x30,0x3a,0x73,0x0c,0x1c,0x2a,0xce,0x11,0xad,0xe5,0x00,0xaa,0x00,0x44,0x77,0x3d};
            const auto query=[&](std::uint64_t object,std::array<const std::array<std::uint8_t,16>*,2> order)->service_callback::Task<std::uint64_t>{
                const auto cell=scratch(slot);
                for(const auto* iid:order){const auto id=scratch(16);m.write(GuestAddress{id},std::span<const std::uint8_t>(*iid));m.store(GuestAddress{cell},size_bits,0);
                    if(!(static_cast<std::uint32_t>(co_await com(object,0,{id,cell}))&0x80000000U))if(const auto found=m.load(GuestAddress{cell},size_bits))co_return found;}
                co_return 0;};
            std::uint32_t status=job.status;const auto fail=[&](std::uint32_t code){if(!job.keep_status && !(status&0x80000000U))status=code;};
            std::uint64_t sink=0;std::vector<std::uint8_t> input;std::uint32_t read_error=0;bool faulted=false;
            try{
                if(job.write_sink && !job.bytes.empty()){
                    constexpr std::size_t chunk=64*1024;const auto buffer=scratch(chunk),written=scratch(4);
                    for(std::size_t at=0;at<job.bytes.size();){
                        const auto count=std::min(chunk,job.bytes.size()-at);
                        m.write(GuestAddress{buffer},std::span<const std::uint8_t>(job.bytes).subspan(at,count));m.store(GuestAddress{written},32,0);
                        const auto hr=static_cast<std::uint32_t>(co_await com(job.write_sink,4,{buffer,count,written}));
                        if(hr&0x80000000U){fail(hr);break;}
                        // 有些串流不填 pcbWritten：成功而回報 0 時視為全部寫入。
                        auto wrote=std::min<std::uint64_t>(m.load(GuestAddress{written},32),count);if(!wrote)wrote=count;at+=static_cast<std::size_t>(wrote);
                    }
                }
                for(const auto object:job.release)if(object)(void)co_await com(object,2,{});
                if(job.addref)(void)co_await com(job.addref,1,{});
                if(job.query){sink=co_await query(job.query,{{&iid_sequential,&iid_stream}});if(!sink)fail(xl::e_nointerface);}
                if(job.read){
                    const auto reader=co_await query(job.read,{{&iid_stream,&iid_sequential}});
                    if(!reader)fail(xl::e_nointerface);
                    else{
                        constexpr std::uint32_t chunk=64*1024;constexpr std::size_t limit=128U*1024U*1024U;const auto buffer=scratch(chunk),got=scratch(4);
                        for(;;){
                            m.store(GuestAddress{got},32,0);const auto hr=static_cast<std::uint32_t>(co_await com(reader,3,{buffer,chunk,got}));
                            if(hr&0x80000000U){read_error=hr;break;}
                            const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(m.load(GuestAddress{got},32),chunk));
                            if(input.size()+count>limit){read_error=xl::e_outofmemory;break;}
                            const auto at=input.size();input.resize(at+count);m.read(GuestAddress{buffer},std::span<std::uint8_t>(input).subspan(at,count));
                            if(!count || hr==1)break;
                        }
                        (void)co_await com(reader,2,{});
                    }
                }
            }catch(const MemoryFault&){faulted=true;fail(xl::e_invalidarg);}
             catch(const std::bad_alloc&){fail(xl::e_outofmemory);} // 客體 heap 耗盡：照常走完成區段並回傳錯誤
            std::vector<std::uint64_t> release_memory;
            {
                auto& shared=xl::state_of(this);const std::lock_guard guard(shared.guard);
                if(const auto it=shared.objects.find(job.self);it!=shared.objects.end()){
                    auto& o=it->second;
                    if(job.query){o.sink=sink;if(!sink){o.pending.clear();}}
                    if(job.read){
                        if(status&0x80000000U)o.state=4;
                        else{o.raw=std::move(input);if(read_error)o.read_error=read_error;}
                    }
                    if(job.destroy || (job.failure_out && (status&0x80000000U))){
                        for(const auto& [text,at]:o.cache)release_memory.push_back(at);shared.objects.erase(it);release_memory.push_back(job.self);
                    }
                }
            }
            for(const auto at:release_memory)(void)free_heap(m,at,s);
            if(job.failure_out && (status&0x80000000U)){try{m.store(GuestAddress{job.failure_out},size_bits,0);}catch(const MemoryFault&){}}
            (void)faulted;call.return_to(s,status);co_return std::optional<std::uint32_t>{};
        });}
        catch(const std::bad_alloc&){undo();return done(xl::e_outofmemory);}
    };
    const auto make=[&](xl::Kind kind)->std::uint64_t{
        if(own.objects.size()>=65536)throw std::bad_alloc{};
        auto table=own.vtables.find(kind);
        if(table==own.vtables.end()){
            const std::span<const WindowsServiceDescriptor> methods=kind==xl::Kind::Reader?std::span<const WindowsServiceDescriptor>(xl::reader_methods):
                kind==xl::Kind::Writer?std::span<const WindowsServiceDescriptor>(xl::writer_methods):std::span<const WindowsServiceDescriptor>(xl::unknown_methods);
            const auto address=runtime_allocate(memory,{},methods.size()*width);if(!address)throw std::bad_alloc{};
            for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{address+i*width},width_bits,resolve(methods[i].family,methods[i].symbol).value);
            table=own.vtables.emplace(kind,address).first;
        }
        const auto pointer=allocate_heap(memory,width);if(!pointer)throw std::bad_alloc{};
        memory.store(GuestAddress{pointer},width_bits,table->second);
        xl::Object object;object.kind=kind;own.objects.emplace(pointer,std::move(object));return pointer;
    };
    const auto guid_is=[&](std::uint64_t at,std::array<std::uint8_t,16> expected){std::array<std::uint8_t,16> bytes{};memory.read(GuestAddress{at},bytes);return bytes==expected;};
    constexpr std::array<std::uint8_t,16> iid_unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46},
        iid_reader{0x81,0xfc,0x79,0x72,0x9d,0x70,0x95,0x40,0xb6,0x3d,0x69,0xfe,0x4b,0x0d,0x90,0x30},
        iid_writer{0x88,0xfc,0x79,0x72,0x9d,0x70,0x95,0x40,0xb6,0x3d,0x69,0xfe,0x4b,0x0d,0x90,0x30};
    const auto text_arg=[&](unsigned index)->std::optional<std::u16string>{if(!xarg(index))return std::nullopt;return read_utf16(memory,GuestAddress{xarg(index)},16U*1024U*1024U);};
    const auto give=[&](xl::Object& o,std::u16string_view text,std::uint64_t out,std::uint64_t length)->std::uint32_t{
        if(!out)return xl::e_invalidarg;
        std::uint64_t address=0;for(const auto& [cached,at]:o.cache)if(cached==text){address=at;break;}
        if(!address){
            const auto bytes=utf16_bytes(text);address=allocate_heap(memory,bytes.size());if(!address)return xl::e_outofmemory;
            memory.write(GuestAddress{address},bytes);o.cache.emplace_back(std::u16string(text),address);
        }
        memory.store(GuestAddress{out},width_bits,address);if(length)memory.store(GuestAddress{length},32,text.size());return 0;
    };
    // ---- 讀取器輔助 ----
    const auto node_of=[](xl::Object& o)->xl::Node*{return o.index<o.nodes.size()?&o.nodes[o.index]:nullptr;};
    const auto attribute_of=[&](xl::Object& o)->xl::Attribute*{
        auto* node=node_of(o);return node && o.attribute>=0 && static_cast<std::size_t>(o.attribute)<node->attributes.size()?&node->attributes[static_cast<std::size_t>(o.attribute)]:nullptr;};
    const auto load_input=[&](xl::Object& o){
        o.loaded=true;if(o.read_error){o.error=o.read_error;o.raw.clear();return;}
        xl::ParseOptions options;options.dtd=o.dtd==1;options.max_depth=o.max_depth;options.max_expansion=o.max_expansion;options.fragment=o.conformance==1;
        auto bytes=std::move(o.raw);o.raw.clear();
        // 指定編碼（非提示，或提示但文件本身沒有 BOM／編碼宣告）：先以 ICU 轉成 UTF-8 再交給 libxml2。
        if(!o.input_encoding.empty() && (!o.input_hint || !xl::declares_encoding(bytes))){
            const auto text=xl::decode(bytes,o.input_encoding);if(!text){o.error=xl::mx_e_encoding;return;}
            const auto utf8=utf16_to_utf8_lossy(*text);bytes.assign(utf8.begin(),utf8.end());options.encoding="UTF-8";
        }
        auto result=xl::parse(bytes,options);o.nodes=std::move(result.nodes);o.error=result.error;
    };
    // Read 的語義（不寫輸出）：S_OK 移到下一個節點、S_FALSE 已到結尾、錯誤後持續回報同一錯誤。
    const auto advance=[&](xl::Object& o)->std::uint32_t{
        if(o.state==4)return xl::s_false;
        if(o.state==2)return o.error;
        if(!o.loaded)load_input(o);
        drop_cache(o);o.attribute=-1;o.chunk=0;
        const std::size_t next=o.index==SIZE_MAX?0:o.index+1;
        if(next<o.nodes.size()){o.index=next;o.state=1;return 0;}
        o.index=o.nodes.size();
        if(o.error){o.state=2;return o.error;}
        o.state=3;return xl::s_false;
    };
    const auto name_part=[&](xl::Object& o,int which)->std::u16string{ // 0 限定名稱、1 命名空間 URI、2 區域名稱、3 前置字
        std::u16string prefix,local,uri;
        if(const auto* a=attribute_of(o)){prefix=a->prefix;local=a->local;uri=a->uri;}
        else if(const auto* n=node_of(o)){
            if(n->type==1 || n->type==15){prefix=n->prefix;local=n->local;uri=n->uri;}
            else if(n->type==7 || n->type==10 || n->type==17)local=n->local;
        }
        if(which==1)return uri;if(which==2)return local;if(which==3)return prefix;
        return prefix.empty()?local:prefix+u":"+local;
    };
    const auto value_of=[&](xl::Object& o)->std::u16string_view{
        if(const auto* a=attribute_of(o))return a->value;if(const auto* n=node_of(o))return n->value;return {};
    };
    // ---- 寫入器輔助 ----
    const auto lookup=[](const xl::Object& w,std::u16string_view prefix)->std::optional<std::u16string>{
        if(prefix==u"xml")return std::u16string(xl::xml_uri);if(prefix==u"xmlns")return std::u16string(xl::xmlns_uri);
        for(auto e=w.elements.rbegin();e!=w.elements.rend();++e)for(auto b=e->bindings.rbegin();b!=e->bindings.rend();++b)if(b->first==prefix)return b->second;
        if(prefix.empty())return std::u16string{};return std::nullopt;
    };
    const auto prefix_for=[&](const xl::Object& w,std::u16string_view uri,bool allow_default)->std::optional<std::u16string>{
        if(uri==xl::xml_uri)return std::u16string(u"xml");
        for(auto e=w.elements.rbegin();e!=w.elements.rend();++e)for(auto b=e->bindings.rbegin();b!=e->bindings.rend();++b)
            if(b->second==uri && (allow_default || !b->first.empty()) && lookup(w,b->first)==uri)return b->first; // 未被內層宣告遮蔽
        return std::nullopt;
    };
    const auto close_tag=[](xl::Object& w){if(w.tag_open){w.pending+=u">";w.tag_open=false;w.attributes.clear();w.expanded.clear();}};
    const auto indent_line=[](xl::Object& w,std::size_t depth){w.pending+=u"\r\n";w.pending.append(depth*2,u' ');};
    const auto mark_text=[](xl::Object& w){if(!w.elements.empty())w.elements.back().has_text=true;w.wrote_any=true;};
    const auto text_allowed=[](const xl::Object& w){return !w.elements.empty() || w.writer_conformance!=2;}; // Document 層級不允許根元素外的文字
    const auto surrogates_ok=[](std::u16string_view text){
        for(std::size_t i=0;i<text.size();++i){
            if(text[i]>=0xd800 && text[i]<=0xdbff){if(i+1>=text.size() || text[i+1]<0xdc00 || text[i+1]>0xdfff)return false;++i;}
            else if(text[i]>=0xdc00 && text[i]<=0xdfff)return false;
        }
        return true;
    };
    const auto indent_node=[&](xl::Object& w){ // 註解、處理指示與元素：縮排時換行（父元素已有文字時不換行）
        if(!w.elements.empty())w.elements.back().element_children=true;
        if(w.indent && w.wrote_any && (w.elements.empty() || !w.elements.back().has_text))indent_line(w,w.elements.size());
    };
    const auto start_element=[&](xl::Object& w,const std::optional<std::u16string>& prefix,const std::u16string& local,const std::optional<std::u16string>& uri)->std::uint32_t{
        if(local.empty())return xl::e_invalidarg;
        if(!xl::valid_ncname(local) || (prefix && !prefix->empty() && !xl::valid_ncname(*prefix)))return xl::wc_e_namecharacter;
        if(w.writer_conformance==2 && w.elements.empty() && w.root_closed)return xl::wr_e_invalidaction;
        if(prefix && *prefix==u"xmlns")return xl::wr_e_xmlnsprefixdeclaration;
        // 保留的命名空間：xmlns URI 不能用於元素；xml URI 只能配 xml 前置字（未指定前置字時自動選 xml）。
        if(uri && *uri==xl::xmlns_uri)return prefix && !prefix->empty()?xl::wr_e_xmlnsurideclaration:xl::wr_e_xmlnsprefixdeclaration;
        if(uri && *uri==xl::xml_uri && prefix && *prefix!=u"xml")return xl::wr_e_xmlurideclaration;
        std::u16string chosen;std::vector<std::pair<std::u16string,std::u16string>> declare;
        if(prefix && !prefix->empty()){
            chosen=*prefix;
            if(!uri){if(!lookup(w,chosen))return xl::wr_e_namespaceundeclared;}
            else if(uri->empty())return xl::wr_e_nsprefixwithemptynsuri;
            else if(lookup(w,chosen)!=*uri){if(chosen==u"xml")return xl::wr_e_xmlprefixdeclaration;declare.emplace_back(chosen,*uri);}
        }else if(uri){
            if(uri->empty() || prefix){if(lookup(w,u"")!=*uri)declare.emplace_back(u"",*uri);} // 空 URI 或明確的空前置字：使用預設命名空間
            else if(auto found=prefix_for(w,*uri,true))chosen=*found;
            else declare.emplace_back(u"",*uri);
        }
        close_tag(w);indent_node(w);
        xl::Element element;element.name=chosen.empty()?local:chosen+u":"+local;w.pending+=u"<"+element.name;w.attributes.clear();w.expanded.clear();
        for(const auto& [p,u]:declare){w.pending+=(p.empty()?std::u16string(u" xmlns=\""):u" xmlns:"+p+u"=\"")+xl::escape(u,true)+u"\"";element.bindings.emplace_back(p,u);w.attributes.push_back(p.empty()?u"xmlns":u"xmlns:"+p);}
        // 元素名稱用到的前置字（明確前置字或指定了 URI 時）：同一起始標籤內不得再改綁。未指定 URI 的無前置字元素仍允許之後以 xmlns 屬性宣告預設命名空間。
        if(!chosen.empty() || uri){
            std::u16string resolved;bool found=false;for(const auto& [p,u]:declare)if(p==chosen){resolved=u;found=true;}
            if(!found)resolved=lookup(w,chosen).value_or(std::u16string{});element.used.emplace_back(chosen,resolved);
        }
        w.elements.push_back(std::move(element));w.tag_open=true;w.wrote_any=true;return 0;
    };
    const auto end_element=[&](xl::Object& w,bool full)->std::uint32_t{
        if(w.elements.empty())return xl::wr_e_invalidaction;
        const auto element=std::move(w.elements.back());w.elements.pop_back();
        if(w.tag_open){w.tag_open=false;w.attributes.clear();w.expanded.clear();w.pending+=(full || !w.compact)?u"></"+element.name+u">":std::u16string(u" />");}
        else{if(w.indent && element.element_children && !element.has_text)indent_line(w,w.elements.size());w.pending+=u"</"+element.name+u">";}
        if(w.elements.empty())w.root_closed=true;return 0;
    };
    const auto write_attribute=[&](xl::Object& w,const std::optional<std::u16string>& prefix,const std::u16string& local,const std::optional<std::u16string>& uri,const std::u16string& value)->std::uint32_t{
        if(local.empty())return xl::e_invalidarg;
        if(!xl::valid_ncname(local) || (prefix && !prefix->empty() && !xl::valid_ncname(*prefix)))return xl::wc_e_namecharacter;
        if(!w.tag_open || w.elements.empty())return xl::wr_e_invalidaction;
        auto& element=w.elements.back();
        // 本起始標籤內已宣告或已使用的前置字所對應的 URI。
        const auto in_tag=[&](std::u16string_view p)->std::optional<std::u16string>{
            for(const auto& [q,u]:element.bindings)if(q==p)return u;for(const auto& [q,u]:element.used)if(q==p)return u;return std::nullopt;};
        // 重複屬性：限定名稱相同，或命名空間 URI 與區域名稱（展開名稱）相同。
        const auto duplicate=[&](const std::u16string& name,std::u16string_view ns,std::u16string_view bare){
            if(std::find(w.attributes.begin(),w.attributes.end(),name)!=w.attributes.end())return true;
            if(!ns.empty())for(const auto& [u,l]:w.expanded)if(u==ns && l==bare)return true;return false;};
        const auto add=[&](const std::u16string& name,std::u16string_view text,std::u16string_view ns,std::u16string_view bare)->std::uint32_t{
            if(std::find(w.attributes.begin(),w.attributes.end(),name)!=w.attributes.end())return xl::wr_e_duplicateattribute;
            if(!ns.empty())for(const auto& [u,l]:w.expanded)if(u==ns && l==bare)return xl::wr_e_duplicateattribute;
            w.attributes.push_back(name);if(!ns.empty())w.expanded.emplace_back(std::u16string(ns),std::u16string(bare));
            w.pending+=u" "+name+u"=\""+xl::escape(text,true)+u"\"";return 0;};
        const bool xmlns_prefix=prefix && *prefix==u"xmlns",unprefixed=!prefix || prefix->empty();
        if(xmlns_prefix || (unprefixed && local==u"xmlns") || (unprefixed && uri && *uri==xl::xmlns_uri)){ // 命名空間宣告（含以 xmlns URI 指定者）
            if(xmlns_prefix && uri && !uri->empty() && *uri!=xl::xmlns_uri)return xl::wr_e_xmlnsprefixdeclaration;
            if(!xmlns_prefix && uri && !uri->empty() && *uri!=xl::xmlns_uri)return xl::wr_e_xmlnsurideclaration;
            const std::u16string bound=local==u"xmlns" && !xmlns_prefix?std::u16string{}:local;
            if(bound==u"xmlns")return xl::wr_e_xmlnsprefixdeclaration;
            if(!bound.empty() && value.empty())return xl::wr_e_nsprefixwithemptynsuri;
            if(bound==u"xml" && value!=xl::xml_uri)return xl::wr_e_xmlprefixdeclaration;
            if(value==xl::xml_uri && bound!=u"xml")return xl::wr_e_xmlurideclaration;
            if(value==xl::xmlns_uri)return xl::wr_e_xmlnsurideclaration;
            for(const auto& [p,u]:element.bindings)if(p==bound)return u==value?0U:xl::wr_e_nsprefixdeclared; // 起始元素已宣告：相同 URI 不重複輸出
            if(const auto used=in_tag(bound);used && *used!=value)return xl::wr_e_nsprefixdeclared; // 本標籤已以其他 URI 使用此前置字
            const auto status=add(bound.empty()?u"xmlns":u"xmlns:"+bound,value,xl::xmlns_uri,bound.empty()?std::u16string(u"xmlns"):bound);
            if(!status)element.bindings.emplace_back(bound,value);return status;
        }
        std::u16string chosen,ns;
        if(!unprefixed){
            chosen=*prefix;
            if(chosen==u"xml"){if(uri && !uri->empty() && *uri!=xl::xml_uri)return xl::wr_e_xmlprefixdeclaration;ns=xl::xml_uri;}
            else if(!uri){const auto bound=lookup(w,chosen);if(!bound)return xl::wr_e_namespaceundeclared;ns=*bound;}
            else if(uri->empty())return xl::wr_e_nsprefixwithemptynsuri;
            else if(*uri==xl::xml_uri)return xl::wr_e_xmlurideclaration;
            else if(*uri==xl::xmlns_uri)return xl::wr_e_xmlnsurideclaration; // 只有 xmlns 前置字可綁到 xmlns URI（與 WriteStartElement 相同）
            else{
                ns=*uri;
                if(const auto used=in_tag(chosen)){if(*used!=*uri)return xl::wr_e_nsprefixdeclared;} // 本標籤已把前置字綁到（或用在）別的 URI
                else if(lookup(w,chosen)!=*uri){
                    if(duplicate(chosen+u":"+local,*uri,local))return xl::wr_e_duplicateattribute; // 先檢查屬性本身，失敗時不留下自動宣告
                    if(const auto status=add(u"xmlns:"+chosen,*uri,xl::xmlns_uri,chosen))return status;element.bindings.emplace_back(chosen,*uri);}
            }
        }else if(uri && !uri->empty()){
            ns=*uri;
            if(auto found=prefix_for(w,*uri,false))chosen=*found;
            else{ // 屬性不能使用預設命名空間：產生範圍內與本標籤都未使用的前置字 p1、p2…
                do{chosen=u"p"+xl::decimal(++w.generated_prefix);}while(lookup(w,chosen) || in_tag(chosen));
                if(duplicate(chosen+u":"+local,*uri,local))return xl::wr_e_duplicateattribute;
                if(const auto status=add(u"xmlns:"+chosen,*uri,xl::xmlns_uri,chosen))return status;element.bindings.emplace_back(chosen,*uri);
            }
        }
        if(chosen==u"xml" && local==u"space" && value!=u"preserve" && value!=u"default")return xl::wr_e_invalidxmlspace;
        const auto status=add(chosen.empty()?local:chosen+u":"+local,value,ns,local);
        if(!status && !chosen.empty())element.used.emplace_back(chosen,ns);
        return status;
    };
    const auto write_text=[&](xl::Object& w,std::u16string_view text)->std::uint32_t{
        if(!text_allowed(w))return xl::wr_e_invalidaction;if(!surrogates_ok(text))return xl::wr_e_invalidsurrogatepair;
        close_tag(w);mark_text(w);w.pending+=xl::escape(text,false);return 0;
    };
    const auto write_cdata=[&](xl::Object& w,std::u16string_view text)->std::uint32_t{
        if(!text_allowed(w))return xl::wr_e_invalidaction;if(!surrogates_ok(text))return xl::wr_e_invalidsurrogatepair;
        close_tag(w);mark_text(w);std::u16string body(text);
        for(std::size_t at=0;(at=body.find(u"]]>",at))!=body.npos;at+=15)body.replace(at,3,u"]]]]><![CDATA[>"); // 分成兩段 CDATA
        w.pending+=u"<![CDATA["+body+u"]]>";return 0;
    };
    const auto write_comment=[&](xl::Object& w,std::u16string_view text)->std::uint32_t{
        if(!surrogates_ok(text))return xl::wr_e_invalidsurrogatepair;
        std::u16string body;for(const auto c:text){if(c==u'-' && !body.empty() && body.back()==u'-')body+=u' ';body.push_back(c);} // "--" 插入空白
        if(!body.empty() && body.back()==u'-')body+=u' ';
        close_tag(w);indent_node(w);w.pending+=u"<!--"+body+u"-->";w.wrote_any=true;return 0;
    };
    const auto write_pi=[&](xl::Object& w,const std::u16string& name,std::u16string_view text)->std::uint32_t{
        if(name.empty())return xl::e_invalidarg;if(!xl::valid_name(name,false))return xl::wc_e_namecharacter;
        std::u16string lower(name);for(auto& c:lower)if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
        if(lower==u"xml"){
            // 名稱為 xml 的處理指示只能是文件開頭的宣告。
            if(w.wrote_any || w.declaration || !w.elements.empty())return xl::wr_e_invalidaction;
            w.declaration=true;
        }
        std::u16string body(text);for(std::size_t at=0;(at=body.find(u"?>",at))!=body.npos;at+=3)body.replace(at,2,u"? >");
        close_tag(w);if(lower!=u"xml")indent_node(w);w.pending+=u"<?"+name+(body.empty()?std::u16string{}:u" "+body)+u"?>";w.wrote_any=true;return 0;
    };
    const auto write_doctype=[&](xl::Object& w,const std::u16string& name,const std::optional<std::u16string>& pub,const std::optional<std::u16string>& sys,const std::optional<std::u16string>& subset)->std::uint32_t{
        if(name.empty())return xl::e_invalidarg;if(w.doctype || !w.elements.empty() || w.root_closed)return xl::wr_e_invalidaction;
        if(!xl::valid_name(name,false))return xl::wc_e_namecharacter;
        if(pub && !std::all_of(pub->begin(),pub->end(),xl::pubid_char))return xl::wc_e_publicid;
        // 系統識別字依內容選引號；同時含兩種引號則無法表示。
        char16_t quote=u'"';if(sys && sys->find(u'"')!=sys->npos){if(sys->find(u'\'')!=sys->npos)return xl::wc_e_systemid;quote=u'\'';}
        const auto system_literal=[&]{return std::u16string(1,quote)+(sys?*sys:std::u16string{})+std::u16string(1,quote);};
        if(w.indent && w.wrote_any)indent_line(w,0);
        w.pending+=u"<!DOCTYPE "+name;
        if(pub)w.pending+=u" PUBLIC \""+*pub+u"\" "+system_literal();else if(sys)w.pending+=u" SYSTEM "+system_literal();
        if(subset)w.pending+=u" ["+*subset+u"]";w.pending+=u">";w.doctype=true;w.wrote_any=true;return 0;
    };
    const auto start_document=[&](xl::Object& w,std::uint32_t standalone)->std::uint32_t{
        if(standalone>2)return xl::e_invalidarg;if(w.wrote_any || w.declaration)return xl::wr_e_invalidaction;
        w.declaration=true;if(w.omit)return 0;
        w.pending+=u"<?xml version=\"1.0\" encoding=\""+utf8_to_utf16(xl::iana_name(w.output_encoding))+u"\"";
        if(standalone)w.pending+=standalone==1?u" standalone=\"yes\"":u" standalone=\"no\"";
        w.pending+=u"?>";w.wrote_any=true;return 0;
    };
    const auto take_bytes=[&](xl::Object& w,std::vector<std::uint8_t>& out)->std::uint32_t{
        out.clear();if(w.pending.empty())return 0;
        const auto encoded=xl::encode(w.pending,w.output_encoding);if(!encoded)return xl::mx_e_encoding;
        if(!w.wrote_bom){
            w.wrote_bom=true;
            if(w.bom && w.output_encoding=="UTF-8")out={0xef,0xbb,0xbf};else if(w.bom && w.output_encoding=="UTF-16LE")out={0xff,0xfe};else if(w.bom && w.output_encoding=="UTF-16BE")out={0xfe,0xff};
            else if(w.bom && w.output_encoding=="UTF-32LE")out={0xff,0xfe,0,0};else if(w.bom && w.output_encoding=="UTF-32BE")out={0,0,0xfe,0xff};
        }
        out.insert(out.end(),encoded->begin(),encoded->end());w.pending.clear();return 0;
    };
    const auto flush_job=[&](std::uint64_t self,xl::Object& w,std::uint32_t status)->std::optional<std::uint32_t>{
        Job job;job.self=self;job.status=status;
        if(const auto code=take_bytes(w,job.bytes))return done(code);
        if(!w.sink || job.bytes.empty())return done(status);
        job.write_sink=w.sink;return run_job(std::move(job));
    };
    // 讀取器的目前節點複製到寫入器（WriteNode／WriteNodeShallow）。
    const auto copy_node=[&](xl::Object& w,const xl::Node& node,bool defaults)->std::uint32_t{
        const auto optional=[](const std::u16string& text)->std::optional<std::u16string>{if(text.empty())return std::nullopt;return text;};
        switch(node.type){
        case 1:{
            const auto status=start_element(w,node.prefix.empty()?std::optional<std::u16string>(std::u16string{}):std::optional<std::u16string>(node.prefix),node.local,node.uri);
            if(status)return status;
            for(const auto& a:node.attributes){if(a.is_default && !defaults)continue;if(const auto code=write_attribute(w,optional(a.prefix),a.local,optional(a.uri),a.value))return code;}
            return node.empty?end_element(w,false):0U;}
        case 3:return write_text(w,node.value);
        case 4:return write_cdata(w,node.value);
        case 7:return write_pi(w,node.local,node.value);
        case 8:return write_comment(w,node.value);
        case 10:{
            std::optional<std::u16string> pub,sys;for(const auto& a:node.attributes){if(a.local==u"PUBLIC")pub=a.value;else if(a.local==u"SYSTEM")sys=a.value;}
            return write_doctype(w,node.local,pub,sys,std::nullopt);}
        case 13:if(!text_allowed(w)){close_tag(w);w.pending+=node.value;w.wrote_any=true;return 0;}return write_text(w,node.value);
        case 15:return end_element(w,true);
        case 17:{
            std::uint32_t standalone=0;for(const auto& a:node.attributes)if(a.local==u"standalone")standalone=a.value==u"yes"?1U:a.value==u"no"?2U:0U;
            return w.wrote_any || w.declaration?0U:start_document(w,standalone);}
        default:return 0;
        }
    };
    try{
        // ---------------- 匯出 ----------------
        if(service.family=="xmllite.dll"){
            if(method=="CreateXmlReader" || method=="CreateXmlWriter"){ // (REFIID, void**, IMalloc*)
                const bool reader=method=="CreateXmlReader";
                if(!xarg(0) || !xarg(1))return done(xl::e_invalidarg);
                memory.store(GuestAddress{xarg(1)},width_bits,0);
                if(!guid_is(xarg(0),iid_unknown) && !guid_is(xarg(0),reader?iid_reader:iid_writer))return done(xl::e_nointerface);
                const auto pointer=make(reader?xl::Kind::Reader:xl::Kind::Writer);memory.store(GuestAddress{xarg(1)},width_bits,pointer);return done(0);
            }
            if(method=="CreateXmlReaderInputWithEncodingCodePage" || method=="CreateXmlReaderInputWithEncodingName"){ // (stream, IMalloc*, codepage／name, hint, base_uri, out)
                if(!xarg(0) || !xarg(5))return done(xl::e_invalidarg);
                memory.store(GuestAddress{xarg(5)},width_bits,0);
                std::string encoding;bool bad=false;
                if(method.ends_with("CodePage")){encoding=xl::icu_name(resolve_ansi_alias(static_cast<std::uint32_t>(xarg(2))),{});bad=encoding.empty();}
                else if(const auto name=text_arg(2);name && !name->empty()){encoding=xl::icu_name(0,utf16_to_utf8_lossy(*name));bad=!xl::valid_encoding(encoding);}
                const auto base=text_arg(4);
                const auto pointer=make(xl::Kind::Input);auto& input=own.objects.at(pointer);
                input.stream=xarg(0);input.encoding=bad?std::string{}:encoding;input.bad_encoding=bad;input.hint=static_cast<std::uint32_t>(xarg(3))!=0;input.base_uri=base?*base:std::u16string{};
                memory.store(GuestAddress{xarg(5)},width_bits,pointer);
                Job job;job.self=pointer;job.addref=xarg(0);job.failure_out=xarg(5);return run_job(std::move(job));
            }
            if(method=="CreateXmlWriterOutputWithEncodingCodePage" || method=="CreateXmlWriterOutputWithEncodingName"){ // (stream, IMalloc*, codepage／name, out)
                if(!xarg(0) || !xarg(3))return done(xl::e_invalidarg);
                memory.store(GuestAddress{xarg(3)},width_bits,0);
                std::string encoding="UTF-8";
                if(method.ends_with("CodePage"))encoding=xl::icu_name(resolve_ansi_alias(static_cast<std::uint32_t>(xarg(2))),{});
                else if(const auto name=text_arg(2);name && !name->empty())encoding=xl::icu_name(0,utf16_to_utf8_lossy(*name));
                // 與 xmllite 相同：無法使用的編碼仍建立物件，寫入器以它為輸出時各 Write* 回 MX_E_ENCODING。
                const bool bad=!xl::valid_encoding(encoding);
                const auto pointer=make(xl::Kind::Output);auto& output=own.objects.at(pointer);output.stream=xarg(0);output.encoding=bad?std::string("UTF-8"):encoding;output.bad_encoding=bad;
                memory.store(GuestAddress{xarg(3)},width_bits,pointer);
                Job job;job.self=pointer;job.addref=xarg(0);job.failure_out=xarg(3);return run_job(std::move(job));
            }
            return done(xl::e_unexpected);
        }
        // ---------------- 物件方法 ----------------
        const auto self=xarg(0);const auto found=own.objects.find(self);if(found==own.objects.end())return done(xl::e_unexpected);
        auto& o=found->second;
        if(method=="QueryInterface"){
            if(!xarg(2))return done(xl::e_pointer);memory.store(GuestAddress{xarg(2)},width_bits,0);if(!xarg(1))return done(xl::e_invalidarg);
            const bool ok=guid_is(xarg(1),iid_unknown) || (o.kind==xl::Kind::Reader && guid_is(xarg(1),iid_reader)) || (o.kind==xl::Kind::Writer && guid_is(xarg(1),iid_writer));
            if(!ok)return done(xl::e_nointerface);
            if(o.references<UINT32_MAX)++o.references;memory.store(GuestAddress{xarg(2)},width_bits,self);return done(0);
        }
        if(method=="AddRef"){if(o.references<UINT32_MAX)++o.references;return done(o.references);}
        if(method=="Release"){
            if(!o.references)return done(0);if(--o.references)return done(o.references);
            Job job;job.self=self;job.status=0;job.keep_status=true;job.destroy=true;
            if(o.kind==xl::Kind::Writer && o.sink){(void)take_bytes(o,job.bytes);job.write_sink=o.sink;job.release={o.sink};return run_job(std::move(job));} // 寫出剩餘內容並放開串流
            if((o.kind==xl::Kind::Input || o.kind==xl::Kind::Output) && o.stream){job.release={o.stream};return run_job(std::move(job));}
            if(o.kind==xl::Kind::Reader && (o.resolver || o.multi_language)){job.release={o.resolver,o.multi_language};return run_job(std::move(job));}
            destroy(self);return done(0);
        }
        if(o.kind==xl::Kind::Reader){
            if(method=="SetInput"){
                drop_cache(o);o.nodes.clear();o.index=SIZE_MAX;o.attribute=-1;o.chunk=0;o.error=0;o.loaded=false;o.raw.clear();o.read_error=0;
                o.input_encoding.clear();o.input_hint=false;o.input_base.clear();o.state=4;
                if(!xarg(1))return done(0);
                auto stream=xarg(1);
                if(const auto source=own.objects.find(stream);source!=own.objects.end()){
                    if(source->second.kind!=xl::Kind::Input || !source->second.stream)return done(xl::e_nointerface);
                    const auto& input=source->second;stream=input.stream;o.input_encoding=input.encoding;o.input_hint=input.hint;o.input_base=input.base_uri;
                    if(input.bad_encoding)o.read_error=xl::mx_e_encoding;
                }
                o.state=0;Job job;job.self=self;job.read=stream;return run_job(std::move(job));
            }
            if(method=="Read"){
                const auto status=advance(o);
                if(xarg(1))memory.store(GuestAddress{xarg(1)},32,status==0?node_of(o)->type:0U);return done(status);
            }
            if(method=="GetNodeType"){
                if(!xarg(1))return done(xl::e_invalidarg);
                std::uint32_t type=0;if(attribute_of(o))type=2;else if(const auto* n=node_of(o))type=n->type;
                memory.store(GuestAddress{xarg(1)},32,type);return done(o.state==4?xl::s_false:0U);
            }
            if(method=="MoveToFirstAttribute" || method=="MoveToNextAttribute"){
                const auto* n=node_of(o);if(!n || n->attributes.empty())return done(xl::s_false);
                if(method=="MoveToFirstAttribute" || o.attribute<0){o.attribute=0;o.chunk=0;return done(0);}
                if(static_cast<std::size_t>(o.attribute)+1>=n->attributes.size())return done(xl::s_false);
                ++o.attribute;o.chunk=0;return done(0);
            }
            if(method=="MoveToAttributeByName"){
                const auto local=text_arg(1);if(!local)return done(xl::e_invalidarg);const auto uri=text_arg(2).value_or(std::u16string{});
                const auto* n=node_of(o);if(!n)return done(xl::s_false);
                for(std::size_t i=0;i<n->attributes.size();++i)if(n->attributes[i].local==*local && n->attributes[i].uri==uri){o.attribute=static_cast<int>(i);o.chunk=0;return done(0);}
                return done(xl::s_false);
            }
            if(method=="MoveToElement"){if(o.attribute<0)return done(xl::s_false);o.attribute=-1;o.chunk=0;return done(0);}
            if(method=="GetQualifiedName")return done(give(o,name_part(o,0),xarg(1),xarg(2)));
            if(method=="GetNamespaceUri")return done(give(o,name_part(o,1),xarg(1),xarg(2)));
            if(method=="GetLocalName")return done(give(o,name_part(o,2),xarg(1),xarg(2)));
            if(method=="GetPrefix")return done(give(o,name_part(o,3),xarg(1),xarg(2)));
            if(method=="GetValue"){const auto value=value_of(o);return done(give(o,value.substr(std::min(o.chunk,value.size())),xarg(1),xarg(2)));}
            if(method=="ReadValueChunk"){ // (WCHAR* buffer, UINT chunk_size, UINT* read)：逐段讀出值，之後 GetValue 回傳剩餘部分
                const auto buffer=xarg(1);const auto size=static_cast<std::uint32_t>(xarg(2));const auto read=xarg(3);
                if(!read || (size && !buffer))return done(xl::e_invalidarg);
                const auto value=value_of(o);const auto left=value.size()>o.chunk?value.size()-o.chunk:0;
                if(!left){memory.store(GuestAddress{read},32,0);return done(xl::s_false);}
                const auto count=std::min<std::size_t>(left,size);auto bytes=utf16_bytes(value.substr(o.chunk,count));bytes.resize(count*2);
                memory.write(GuestAddress{buffer},bytes);o.chunk+=count;memory.store(GuestAddress{read},32,count);return done(0);
            }
            if(method=="GetBaseUri")return done(give(o,o.input_base,xarg(1),xarg(2)));
            if(method=="IsDefault"){const auto* a=attribute_of(o);return done(a && a->is_default?1U:0U);}
            if(method=="IsEmptyElement"){const auto* n=node_of(o);return done(n && n->type==1 && n->empty?1U:0U);}
            if(method=="GetLineNumber" || method=="GetLinePosition" || method=="GetAttributeCount" || method=="GetDepth"){
                if(!xarg(1))return done(xl::e_invalidarg);
                std::uint32_t value=0;const auto* n=node_of(o);const auto* a=attribute_of(o);
                if(method=="GetLineNumber")value=a?a->line:n?n->line:0U;
                else if(method=="GetLinePosition")value=a?a->column:n?n->column:0U;
                else if(method=="GetAttributeCount")value=n?static_cast<std::uint32_t>(n->attributes.size()):0U;
                else value=n?n->depth+(a?1U:0U):0U;
                memory.store(GuestAddress{xarg(1)},32,value);return done(0);
            }
            if(method=="IsEOF")return done(o.state==3?1U:0U);
            if(method=="GetProperty"){
                if(!xarg(2))return done(xl::e_invalidarg);std::uint64_t value=0;
                switch(static_cast<std::uint32_t>(xarg(1))){
                case 0:value=o.multi_language;break;case 1:value=o.conformance;break;case 2:value=o.random_access;break;case 3:value=o.resolver;break;
                case 4:value=o.dtd;break;case 5:value=o.state;break;case 6:value=o.max_depth;break;case 7:value=o.max_expansion;break;
                default:return done(xl::e_invalidarg);
                }
                memory.store(GuestAddress{xarg(2)},width_bits,value);
                // 介面型屬性依 COM 規則交出參照（呼叫端之後 Release）。
                if(const auto property=static_cast<std::uint32_t>(xarg(1));(property==0 || property==3) && value){Job job;job.self=self;job.status=0;job.addref=value;return run_job(std::move(job));}
                return done(0);
            }
            if(method=="SetProperty"){
                const auto value=xarg(2);
                switch(static_cast<std::uint32_t>(xarg(1))){
                case 0:case 3:{ // MultiLanguage／XmlResolver：持有新值的參照並放開舊值（外部資源一律不載入，解析器只保存）
                    auto& slot=static_cast<std::uint32_t>(xarg(1))==0?o.multi_language:o.resolver;const auto old=slot;if(value==old)return done(0);
                    slot=value;Job job;job.self=self;job.status=0;job.addref=value;job.release={old};
                    job.restore_property=static_cast<int>(xarg(1));job.restore_value=old;return run_job(std::move(job));}
                case 2:o.random_access=value!=0;break;
                case 1:if(value>2)return done(xl::e_invalidarg);o.conformance=static_cast<std::uint32_t>(value);break;
                case 4:if(value>1)return done(xl::e_invalidarg);o.dtd=static_cast<std::uint32_t>(value);break;
                case 6:o.max_depth=static_cast<std::uint32_t>(value);break;case 7:o.max_expansion=static_cast<std::uint32_t>(value);break;
                default:return done(xl::e_invalidarg); // ReadState 唯讀
                }
                return done(0);
            }
            return done(xl::e_unexpected);
        }
        if(o.kind!=xl::Kind::Writer)return done(xl::e_unexpected);
        // ---------------- 寫入器 ----------------
        if(method=="SetOutput"){
            Job job;job.self=self;job.status=0;
            if(const auto code=take_bytes(o,job.bytes);code)job.bytes.clear();
            if(o.sink){job.write_sink=o.sink;job.release={o.sink};}
            o.sink=0;o.pending.clear();o.elements.clear();o.attributes.clear();o.output_encoding="UTF-8";
            o.tag_open=o.wrote_any=o.wrote_bom=o.doctype=o.root_closed=o.closed=o.declaration=o.bad_encoding=false;o.generated_prefix=0;o.expanded.clear();
            if(auto stream=xarg(1)){
                if(const auto source=own.objects.find(stream);source!=own.objects.end()){
                    if(source->second.kind!=xl::Kind::Output || !source->second.stream){job.query=0;if(!job.write_sink)return done(xl::e_nointerface);job.status=xl::e_nointerface;return run_job(std::move(job));}
                    o.output_encoding=source->second.encoding;o.bad_encoding=source->second.bad_encoding;stream=source->second.stream;
                }
                job.query=stream;
            }
            if(!job.write_sink && !job.query)return done(0);
            return run_job(std::move(job));
        }
        if(method=="GetProperty"){
            if(!xarg(2))return done(xl::e_invalidarg);std::uint64_t value=0;
            switch(static_cast<std::uint32_t>(xarg(1))){
            case 0:value=0;break;case 1:value=o.indent;break;case 2:value=o.bom;break;case 3:value=o.omit;break;case 4:value=o.writer_conformance;break;
            case 5:value=o.compact;break; // XmlWriterProperty_CompactEmptyElement（新版 SDK）
            default:return done(xl::e_invalidarg);
            }
            memory.store(GuestAddress{xarg(2)},width_bits,value);return done(0);
        }
        if(method=="SetProperty"){
            const auto value=xarg(2);
            switch(static_cast<std::uint32_t>(xarg(1))){
            case 0:break; // MultiLanguage：寫入器以 ICU 轉換，不使用
            case 1:o.indent=value!=0;break;case 2:o.bom=value!=0;break;case 3:o.omit=value!=0;break;
            case 4:if(value>2)return done(xl::e_invalidarg);o.writer_conformance=static_cast<std::uint32_t>(value);break;
            case 5:o.compact=value!=0;break;
            default:return done(xl::e_invalidarg);
            }
            return done(0);
        }
        if(!o.sink)return done(xl::e_unexpected);
        if(method=="Flush")return flush_job(self,o,0);
        if(o.bad_encoding)return done(xl::mx_e_encoding);
        if(o.closed)return done(xl::wr_e_invalidaction);
        std::uint32_t result=0;
        if(method=="WriteStartDocument")result=start_document(o,static_cast<std::uint32_t>(xarg(1)));
        else if(method=="WriteStartElement"){const auto local=text_arg(2);result=start_element(o,text_arg(1),local.value_or(std::u16string{}),text_arg(3));}
        else if(method=="WriteElementString"){
            const auto local=text_arg(2);const auto value=text_arg(4);
            result=start_element(o,text_arg(1),local.value_or(std::u16string{}),text_arg(3));
            if(!result && value)result=write_text(o,*value); // NULL 值寫成 <a />，空字串寫成 <a></a>
            if(!result)result=end_element(o,false);
        }
        else if(method=="WriteAttributeString"){const auto local=text_arg(2);result=write_attribute(o,text_arg(1),local.value_or(std::u16string{}),text_arg(3),text_arg(4).value_or(std::u16string{}));}
        else if(method=="WriteEndElement" || method=="WriteFullEndElement")result=end_element(o,method=="WriteFullEndElement");
        else if(method=="WriteEndDocument"){
            while(!o.elements.empty())(void)end_element(o,false);
            o.closed=true;return flush_job(self,o,0);
        }
        else if(method=="WriteString")result=write_text(o,text_arg(1).value_or(std::u16string{}));
        else if(method=="WriteChars" || method=="WriteRawChars"){
            const auto count=static_cast<std::uint32_t>(xarg(2));if(count && !xarg(1))return done(xl::e_invalidarg);
            const auto text=count?read_utf16_counted(memory,GuestAddress{xarg(1)},count):std::u16string{};
            if(method=="WriteChars")result=write_text(o,text);
            else if(!surrogates_ok(text))result=xl::wr_e_invalidsurrogatepair;
            else{close_tag(o);mark_text(o);o.pending+=text;}
        }
        else if(method=="WriteRaw"){const auto text=text_arg(1).value_or(std::u16string{});if(!surrogates_ok(text))result=xl::wr_e_invalidsurrogatepair;else{close_tag(o);mark_text(o);o.pending+=text;}}
        else if(method=="WriteCData")result=write_cdata(o,text_arg(1).value_or(std::u16string{}));
        else if(method=="WriteComment")result=write_comment(o,text_arg(1).value_or(std::u16string{}));
        else if(method=="WriteProcessingInstruction"){const auto name=text_arg(1);result=write_pi(o,name.value_or(std::u16string{}),text_arg(2).value_or(std::u16string{}));}
        else if(method=="WriteDocType"){const auto name=text_arg(1);result=write_doctype(o,name.value_or(std::u16string{}),text_arg(2),text_arg(3),text_arg(4));}
        else if(method=="WriteCharEntity" || method=="WriteSurrogateCharEntity"){
            std::uint32_t code=static_cast<std::uint16_t>(xarg(1));
            if(method=="WriteSurrogateCharEntity"){
                const auto low=code,high=static_cast<std::uint32_t>(static_cast<std::uint16_t>(xarg(2)));
                if(low<0xdc00 || low>0xdfff || high<0xd800 || high>0xdbff)return done(xl::wr_e_invalidsurrogatepair);
                code=0x10000U+((high-0xd800U)<<10)+(low-0xdc00U);
            }else if(code>=0xd800 && code<=0xdfff)return done(xl::wr_e_invalidsurrogatepair);
            if(!text_allowed(o))return done(xl::wr_e_invalidaction);
            close_tag(o);mark_text(o);o.pending+=u"&#x"+xl::hex(code)+u";";
        }
        else if(method=="WriteEntityRef" || method=="WriteName" || method=="WriteNmToken"){
            const auto name=text_arg(1);if(!name || name->empty())return done(xl::e_invalidarg);
            if(!xl::valid_name(*name,method=="WriteNmToken"))return done(xl::wc_e_namecharacter);
            if(!text_allowed(o))return done(xl::wr_e_invalidaction);
            close_tag(o);mark_text(o);o.pending+=method=="WriteEntityRef"?u"&"+*name+u";":*name;
        }
        else if(method=="WriteQualifiedName"){
            const auto local=text_arg(1);if(!local || local->empty())return done(xl::e_invalidarg);
            if(!xl::valid_name(*local,false) || local->find(u':')!=local->npos)return done(xl::wc_e_namecharacter);
            std::u16string prefix;
            if(const auto uri=text_arg(2);uri && !uri->empty()){const auto bound=prefix_for(o,*uri,true);if(!bound)return done(xl::wr_e_namespaceundeclared);prefix=*bound;}
            if(!text_allowed(o))return done(xl::wr_e_invalidaction);
            close_tag(o);mark_text(o);o.pending+=prefix.empty()?*local:prefix+u":"+*local;
        }
        else if(method=="WriteWhitespace"){
            const auto text=text_arg(1);if(!text)return done(xl::e_invalidarg);
            if(std::any_of(text->begin(),text->end(),[](char16_t c){return c!=u' ' && c!=u'\t' && c!=u'\r' && c!=u'\n';}))return done(xl::wr_e_nonwhitespace);
            close_tag(o);if(!o.elements.empty())o.elements.back().has_text=true;o.pending+=*text;o.wrote_any=true;
        }
        else if(method=="WriteAttributes" || method=="WriteNode" || method=="WriteNodeShallow"){
            // 只接受本模組的讀取器（客體自行實作的 IXmlReader 不經這裡逐一回呼）。
            const auto source=own.objects.find(xarg(1));if(!xarg(1) || source==own.objects.end() || source->second.kind!=xl::Kind::Reader)return done(xl::e_invalidarg);
            auto& r=source->second;const bool defaults=static_cast<std::uint32_t>(xarg(2))!=0;
            if(method=="WriteAttributes"){
                const auto* n=node_of(r);if(!n || (n->type!=1 && n->type!=17))return done(xl::wr_e_invalidaction);
                for(std::size_t i=r.attribute>0?static_cast<std::size_t>(r.attribute):0;i<n->attributes.size() && !result;++i){
                    const auto& a=n->attributes[i];if(a.is_default && !defaults)continue;
                    result=write_attribute(o,a.prefix.empty()?std::nullopt:std::optional<std::u16string>(a.prefix),a.local,a.uri.empty()?std::nullopt:std::optional<std::u16string>(a.uri),a.value);
                }
                r.attribute=-1;r.chunk=0; // 回到元素
            }else if(r.attribute>=0){
                // 讀取器停在屬性上：WriteNodeShallow 不寫也不移動；WriteNode 不寫出內容，只把讀取器移到下一個節點。
                if(method=="WriteNodeShallow")return done(0);
                return done(advance(r));
            }else if(r.state==2)return done(r.error);
            else if(r.state==0){
                // 尚未讀取（節點類型 None）：WriteNodeShallow 不做事；WriteNode 複製整份文件直到結尾，回傳最後一次 Read 的 S_FALSE 或錯誤。
                if(method=="WriteNodeShallow")return done(0);
                for(;;){
                    const auto status=advance(r);if(status){result=status;break;}
                    if(const auto code=copy_node(o,*node_of(r),defaults)){result=code;break;}
                }
            }else{
                r.chunk=0;
                const auto* n=node_of(r);if(!n)return done(xl::s_false);
                const auto depth=n->depth;const bool subtree=method=="WriteNode" && n->type==1 && !n->empty;
                result=copy_node(o,*n,defaults);
                if(subtree){ // 複製到對應的結束元素為止
                    for(;!result;){
                        if(r.index+1>=r.nodes.size()){const auto status=advance(r);result=status==xl::s_false?xl::mx_e_inputend:status;break;}
                        ++r.index;const auto& next=r.nodes[r.index];result=copy_node(o,next,defaults);
                        if(next.type==15 && next.depth==depth)break;
                    }
                }
                if(!result && method=="WriteNode")result=advance(r); // 讀取器移到下一個節點；到結尾時回 S_FALSE
            }
        }
        else return done(xl::e_unexpected);
        if((result && result!=xl::s_false) || o.pending.size()<65536)return done(result);
        return flush_job(self,o,result); // 累積過多時寫出（S_FALSE 也照常寫出並保留回傳值）
    }catch(const MemoryFault&){return done(xl::e_pointer);}
     catch(const std::invalid_argument&){return done(xl::e_invalidarg);}
     catch(const std::bad_alloc&){return done(xl::e_outofmemory);}
}
