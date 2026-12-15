// webservices.dll 第三批（WS3）：訊息物件——建立／釋放／重設／初始化、屬性、標準標頭、自訂標頭、對應標頭、定址、
// 信封的讀寫、本體的讀寫與 WsFillBody／WsFlushBody。由 windows_webservices.cpp 在 webservices_types.inc 之後引入。
// 與通道相關的 WsCreateMessageForChannel、WsReadMessageStart／End、WsWriteMessageStart／End 在通道那一批。
//
// 設計決策（官方文件沒有規定的部分）：
// - 標頭存在 WS_MESSAGE_PROPERTY_HEADER_BUFFER：訊息 heap 中的 XML 緩衝區，內容為一個 Header 元素（宣告 s＝信封命名空間、
//   a＝定址命名空間），每個標頭是它的子元素；HEADER_POSITION 指向 Header 元素。訊息初始化（WsInitializeMessage）或開始讀取
//   （WsReadEnvelopeStart）時建立；之前取回 HEADER_BUFFER／HEADER_POSITION 為 WS_E_INVALID_OPERATION。
// - 訊息 heap 預設上限 1 MiB（可由 WS_MESSAGE_PROPERTY_HEAP_PROPERTIES 指定）；重設訊息時整個 heap 一起重設。
// - WsInitializeMessage 只能在 EMPTY 狀態呼叫，否則 WS_E_INVALID_OPERATION；BLANK／REQUEST 忽略 sourceMessage。
//   REQUEST 在 0.9／1.0 定址加入 MessageID（urn:uuid）；DUPLICATE 複製來源的全部標頭、對應標頭、IS_ADDRESSED 與 IS_FAULT；
//   REPLY／FAULT 以來源的 MessageID 加 RelatesTo，並以來源的 ReplyTo（FAULT 時優先 FaultTo）的 Address 為 To、
//   其參考參數加為標頭（來源沒有對應標頭時不加 To），然後視為已定址。
// - Action 與 To 標頭帶信封命名空間的 mustUnderstand="1"。WsAddressMessage 與回覆定址加入的參考參數，在 1.0 定址加上
//   a:IsReferenceParameter="true"；位址的 headers 緩衝區最上層若是 ReferenceParameters／ReferenceProperties 元素，
//   加入的是它的子元素，否則加入最上層的每個元素。
// - 自訂標頭的 WS_MUST_UNDERSTAND_HEADER_ATTRIBUTE 寫成 mustUnderstand="1"，WS_RELAY_HEADER_ATTRIBUTE 寫成 relay="1"
//   （只有 SOAP 1.2；其他版本 E_INVALIDARG）。讀取時 "1"／"true" 視為設定。
// - 「以最終接收者為目標」：沒有 role（SOAP 1.2）／actor（SOAP 1.1）屬性，或其值為 ultimateReceiver／next 角色的標頭。
// - 對應標頭（mapped header）不寫入 SOAP 信封：以「名稱→文字值」另存於訊息，由 HTTP 通道對應到 HTTP 標頭；名稱比較不分
//   ASCII 大小寫；值只允許不需要型別描述、也不需要命名空間的文字型別，不允許 NILLABLE 寫入選項。
// - TRANSPORT 定址：Action 與 To 不寫在信封中，以文字另存（通道把它們對應到傳輸層）；其他標準標頭 E_INVALIDARG。
// - ENVELOPE_VERSION_NONE：沒有信封；標頭仍可存取但不會寫出，讀取時本體就是整份輸入。
// - 安全相關屬性：USERNAME、ENCODED_CERT、SAML_ASSERTION、PROTECTION_LEVEL 可設定與取回；沒有設定過時取回
//   USERNAME／ENCODED_CERT／SAML_ASSERTION／三種 Windows token／SECURITY_CONTEXT 回 WS_E_INVALID_OPERATION，
//   PROTECTION_LEVEL 為 NONE；三種 Windows token 與 SECURITY_CONTEXT 不能設定（E_INVALIDARG）。
// - 建立時的 ENVELOPE_VERSION／ADDRESSING_VERSION 屬性與參數不同時 E_INVALIDARG；HEAP／XML_READER／XML_WRITER_PROPERTIES
//   只能在建立時指定，保存到通道為訊息建立本體讀取器／寫入器時使用。

namespace wsm {
constexpr std::uint32_t empty=1,initialized=2,reading=3,writing=4,done=5;
constexpr std::string_view ultimate_receiver="http://www.w3.org/2003/05/soap-envelope/role/ultimateReceiver";
constexpr std::string_view next12="http://www.w3.org/2003/05/soap-envelope/role/next",next11="http://schemas.xmlsoap.org/soap/actor/next";
constexpr std::array<std::string_view,8> standard{"","Action","To","MessageID","RelatesTo","From","ReplyTo","FaultTo"};
}
std::string_view envelope_namespace(std::uint32_t version){return version==1?wst::soap11:version==2?wst::soap12:std::string_view{};}
std::string_view addressing_namespace(std::uint32_t version){return version==1?wst::wsa09:version==2?wst::wsa10:std::string_view{};}
wsx::Name name_of(std::string_view s){return wsx::Name(std::string(s));}
bool same_ascii_case(std::string_view a,std::string_view b){
    if(a.size()!=b.size())return false;
    const auto lower=[](char ch){return ch>='A' && ch<='Z'?static_cast<char>(ch-'A'+'a'):ch;};
    for(std::size_t i=0;i<a.size();++i)if(lower(a[i])!=lower(b[i]))return false;
    return true;
}

// ---- 讀取器／寫入器的串流補充（WsFillReader／WsFlushWriter 與 WsFillBody／WsFlushBody 共用） ----
bool fill_pending(const Reader& r,std::uint32_t minimum){
    return !r.faulted && r.input==Reader::Input::encoded && r.stream && r.read_callback && r.source && !r.source->complete() &&
           r.source->unread()<minimum;
}
bool flush_pending(const Writer& w,std::uint32_t minimum){
    if(w.faulted || w.output!=Writer::Output::encoded || !w.stream || !w.encoder)return false;
    const auto n=w.encoder->flushable();
    return n && n>=minimum;
}
// 呼叫 WS_READ_CALLBACK 直到資料足夠或輸入結束；回呼失敗時讀取器進入錯誤狀態並回傳其 HRESULT。
Task<std::uint32_t> fill_reader(State& st,GuestMemory& m,const Guest& g,std::uint64_t handle,std::uint32_t minimum,std::uint64_t error,
                                std::function<std::uint64_t(std::uint64_t)> allocate){
    std::uint64_t buffer=0,capacity=0;const auto actual=allocate(4);
    for(;;){
        const auto found=st.readers.find(handle);
        if(found==st.readers.end() || found->second.faulted || !found->second.stream || !found->second.source)break;
        auto& r=found->second;
        if(r.source->complete() || r.source->unread()>=minimum)break;
        const auto want=std::clamp<std::uint64_t>(std::max<std::uint64_t>(r.active.stream_buffer,minimum-r.source->unread()),1,1ULL<<24);
        if(want>capacity){buffer=allocate(want);capacity=want;}
        m.store(GuestAddress{actual},32,0);
        const auto hr=co_await service_callback::call(r.read_callback,{r.read_state,buffer,want,actual,0,error});
        const auto again=st.readers.find(handle);if(again==st.readers.end())break;
        if(static_cast<std::int32_t>(hr)<0){again->second.faulted=true;co_return hr;}
        const auto got=std::min<std::uint64_t>(g.u32(actual),want);
        if(!again->second.source)break;
        if(!got)again->second.source->finish();else again->second.source->feed(g.bytes(buffer,got));
    }
    co_return 0;
}
// 把可送出的內容交給 WS_WRITE_CALLBACK；回呼失敗時寫入器進入錯誤狀態並回傳其 HRESULT。
Task<std::uint32_t> flush_writer(State& st,GuestMemory& m,const Guest& g,std::uint64_t handle,std::uint64_t error,
                                 std::function<std::uint64_t(std::uint64_t)> allocate){
    const auto unit=g.unit();const auto bits=g.bits();
    const auto found=st.writers.find(handle);
    if(found==st.writers.end() || !found->second.encoder)co_return 0;
    auto& w=found->second;const auto n=w.encoder->flushable();
    const auto data=allocate(n);g.write(data,std::string_view(w.encoder->out).substr(0,n));
    const auto bytes=allocate(2*unit);m.store(GuestAddress{bytes},32,n);m.store(GuestAddress{bytes+unit},bits,data);
    const auto callback=w.write_callback,callback_state=w.write_state;
    const auto hr=co_await service_callback::call(callback,{callback_state,bytes,1,0,error});
    const auto again=st.writers.find(handle);
    if(again!=st.writers.end()){
        if(static_cast<std::int32_t>(hr)<0){again->second.faulted=true;co_return hr;}
        if(again->second.encoder && again->second.encoder->out.size()>=n){again->second.encoder->consume(n);again->second.flushed+=n;}
    }
    co_return 0;
}

State::Message& message_of(State& st,std::uint64_t handle){
    const auto found=st.messages.find(handle);if(found==st.messages.end())wsx::fail(e_invalid_argument);return found->second;
}
// WsResetHeap 的語義：區塊在本次呼叫結束時釋放，緩衝區立即移除。
void clear_heap(State& st,State::Heap& heap){
    for(const auto block:heap.blocks)st.garbage.push_back(block);
    heap.blocks.clear();heap.used=0;
    for(const auto b:heap.buffers)st.buffers.erase(b);
    heap.buffers.clear();
}

// ---- 標頭緩衝區 ----
// 建立 Header 元素，或清空既有 Header 元素的內容。
void reset_headers(Ops& ops,State::Message& m){
    if(m.header_buffer)if(auto* b=buffer_of(ops.st,m.header_buffer)){
        const auto header=buffer_node(*b,m.header_node);
        if(const auto end=b->match(header);end && std::next(header)!=*end)b->remove(std::next(header),std::prev(*end));
        return;
    }
    const auto [handle,buffer]=ops.new_buffer(ops.heap_of(m.heap),m.heap);
    wsx::Node header=wsx::Node::of(wsx::node_element);header.local=name_of("Header");
    const auto declare=[&](std::string_view prefix,std::string_view ns){
        wsx::Attribute a;a.xmlns=true;a.prefix=name_of(prefix);a.ns=name_of(ns);header.attributes.push_back(std::move(a));};
    if(const auto env=envelope_namespace(m.envelope);!env.empty()){header.prefix=name_of("s");header.ns=name_of(env);declare("s",env);}
    if(const auto ns=addressing_namespace(m.addressing);!ns.empty())declare("a",ns);
    const auto it=buffer->add(buffer->eof(),std::move(header));
    buffer->add(buffer->eof(),wsx::Node::of(wsx::node_end_element));
    m.header_buffer=handle;m.header_node=it->id;
}
wsx::Buffer& header_buffer(State& st,const State::Message& m){
    if(!m.header_buffer)wsx::fail(e_invalid_operation);
    return require_buffer(st,m.header_buffer);
}
std::uint64_t header_end(State& st,const State::Message& m){
    auto& b=header_buffer(st,m);const auto end=b.match(buffer_node(b,m.header_node));if(!end)wsx::fail(e_invalid_operation);
    return (*end)->id;
}
// Header 的子元素（依序）。
std::vector<It> header_elements(State& st,const State::Message& m){
    auto& b=header_buffer(st,m);const auto header=buffer_node(b,m.header_node);
    std::vector<It> out;
    for(auto it=std::next(header);it!=b.eof() && it->node.type!=wsx::node_end_element;it=std::next(b.closing(it)))
        if(it->node.type==wsx::node_element)out.push_back(it);
    return out;
}
std::string attribute_text(const wsx::Attribute& a){return std::string(wsx::trim(wsx::text_string(a.value)));}
bool targeted(const wsx::Node& n,std::uint32_t envelope){
    const auto env=envelope_namespace(envelope);if(env.empty())return true;
    for(const auto& a:n.attributes){
        if(a.xmlns || a.ns.bytes!=env)continue;
        if(envelope==2 && a.local.bytes=="role"){const auto v=attribute_text(a);return v.empty() || v==wsm::ultimate_receiver || v==wsm::next12;}
        if(envelope==1 && a.local.bytes=="actor"){const auto v=attribute_text(a);return v.empty() || v==wsm::next11;}
    }
    return true;
}
std::uint32_t header_flags(const wsx::Node& n,std::uint32_t envelope){
    const auto env=envelope_namespace(envelope);std::uint32_t flags=0;
    if(env.empty())return 0;
    for(const auto& a:n.attributes){
        if(a.xmlns || a.ns.bytes!=env)continue;
        const auto v=attribute_text(a);const bool set=v=="1" || v=="true";
        if(a.local.bytes=="mustUnderstand" && set)flags|=1;
        if(envelope==2 && a.local.bytes=="relay" && set)flags|=2;
    }
    return flags;
}
// 名稱相符且以最終接收者為目標的標頭；Header 的子元素超過 MAX_PROCESSED_HEADERS 時 WS_E_QUOTA_EXCEEDED。
std::vector<It> find_headers(State& st,const State::Message& m,std::string_view local,std::string_view ns){
    std::vector<It> out;std::uint32_t seen=0;
    for(const auto it:header_elements(st,m)){
        if(++seen>m.max_headers)wsx::fail(e_quota_exceeded);
        if(it->node.local.bytes==local && it->node.ns.bytes==ns && targeted(it->node,m.envelope))out.push_back(it);
    }
    return out;
}
void remove_header(State& st,const State::Message& m,std::uint64_t id){
    auto& b=header_buffer(st,m);const auto it=buffer_node(b,id);
    const auto end=b.match(it);if(!end)wsx::fail(e_invalid_operation);
    b.remove(it,*end);
}
// 元素 nodes[i] 與其子樹在 nodes 中的結束位置（不含）。
std::size_t element_end(const std::vector<wsx::Node>& nodes,std::size_t i){
    std::size_t depth=0;
    for(std::size_t k=i;k<nodes.size();++k){
        if(nodes[k].type==wsx::node_element)++depth;
        else if(nodes[k].type==wsx::node_end_element && !--depth)return k+1;
    }
    wsx::fail(e_invalid_format);
}
// 緩衝區中元素的子樹（自成一份文件：補上宣告在外的命名空間）。
std::vector<wsx::Node> subtree_of(wsx::Buffer& b,It first){
    const auto end=b.match(first);if(!end)wsx::fail(e_invalid_format);
    std::vector<wsx::Node> nodes;for(auto it=first;;++it){nodes.push_back(it->node);if(it==*end)break;}
    close_namespaces(nodes,b.scope_before(first));
    return nodes;
}
// 讀取器目前所在元素的子樹（自成一份文件），讀取器移到子樹之後。
std::vector<wsx::Node> subtree_nodes(TypeCodec& c){
    auto& st=c.ops.st;auto& r=c.rd();const auto count=subtree_size(st,r);
    std::vector<wsx::Node> nodes;for(std::size_t i=0;i<count;++i)nodes.push_back(i?peek(st,r,i):current(st,r));
    auto outer=reader_scope(st,r);outer.close();close_namespaces(nodes,outer);
    skip(st,r,count);
    return nodes;
}

// ---- 宿主內部的暫時物件（控制代碼是 scratch 區塊，結束時移除） ----
struct TempBuffer {
    TypeCodec& c;std::uint64_t handle{};wsx::Buffer* buffer{};
    explicit TempBuffer(TypeCodec& codec):c(codec){
        handle=c.scratch_block(16);auto& entry=c.ops.st.buffers[handle];entry.heap=0;
        entry.data=std::make_unique<wsx::Buffer>(&c.ops.st.node_counter,c.g().x86?0xFFFFFFFFULL:~0ULL);buffer=entry.data.get();
    }
    TempBuffer(const TempBuffer&)=delete;TempBuffer& operator=(const TempBuffer&)=delete;
    ~TempBuffer(){c.ops.st.buffers.erase(handle);}
    std::uint64_t first_element() const{
        for(auto it=std::next(buffer->bof());it!=buffer->eof();++it)if(it->node.type==wsx::node_element)return it->id;
        return buffer->eof()->id;
    }
};
// 寫在緩衝區 buffer 的節點 before 之前。具交易語義：沒有呼叫 commit() 就結束（失敗）時，撤回本次插入的節點。
struct TempWriter {
    TypeCodec& c;std::uint64_t handle{},previous{},target{},snapshot{};bool committed{};
    TempWriter(TypeCodec& codec,std::uint64_t buffer,std::uint64_t before):c(codec),previous(codec.writer),target(buffer){
        auto* b=buffer_of(c.ops.st,buffer);if(!b)wsx::fail(e_invalid_operation);
        snapshot=c.ops.st.node_counter;
        handle=c.scratch_block(16);
        auto& w=c.ops.st.writers[handle];
        w.active=w.created;w.core.settings=w.active.settings;w.output=Writer::Output::buffer;w.buffer=buffer;
        auto sink=std::make_unique<wsx::BufferTarget>();sink->buffer=b;w.encoder=std::move(sink);w.core.sink=w.encoder.get();
        restart_at(c.ops.st,w,before);
        c.writer=handle;
    }
    TempWriter(const TempWriter&)=delete;TempWriter& operator=(const TempWriter&)=delete;
    void commit(){committed=true;}
    ~TempWriter(){
        auto& st=c.ops.st;
        if(const auto it=st.writers.find(handle);it!=st.writers.end()){for(const auto t:it->second.temporary)st.garbage.push_back(t);st.writers.erase(it);}
        c.writer=previous;
        if(!committed)if(auto* b=buffer_of(st,target))b->discard_newer(snapshot);
    }
};
// 從緩衝區 buffer 的節點 position 開始讀。
struct TempReader {
    TypeCodec& c;std::uint64_t handle{},previous{};
    TempReader(TypeCodec& codec,std::uint64_t buffer,std::uint64_t position):c(codec),previous(codec.reader){
        handle=c.scratch_block(16);
        auto& r=c.ops.st.readers[handle];r.active=r.created;r.input=Reader::Input::buffer;r.buffer=buffer;r.position=position;
        c.reader=handle;
    }
    TempReader(const TempReader&)=delete;TempReader& operator=(const TempReader&)=delete;
    ~TempReader(){
        auto& st=c.ops.st;
        if(const auto it=st.readers.find(handle);it!=st.readers.end()){moved(st,it->second);st.readers.erase(it);}
        c.reader=previous;
    }
};

void write_attribute(TypeCodec& c,std::string_view local,std::string_view ns,std::string_view value){
    auto& w=c.wr();w.core.start_attribute(nullptr,name_of(local),name_of(ns),false);
    w.core.text(wsx::Text::from_utf8(std::string(value)),wsx::write_value);w.core.end_attribute();
}
// 寫出元素 nodes[i] 的複本；reference_ns 不為空時加上 1.0 定址的 IsReferenceParameter="true"。
void write_element_copy(TypeCodec& c,const std::vector<wsx::Node>& nodes,std::size_t i,std::string_view reference_ns){
    const auto end=element_end(nodes,i);
    c.wr().core.node(nodes[i],false);
    if(!reference_ns.empty())write_attribute(c,"IsReferenceParameter",reference_ns,"true");
    c.write_nodes(std::vector<wsx::Node>(nodes.begin()+static_cast<std::ptrdiff_t>(i)+1,nodes.begin()+static_cast<std::ptrdiff_t>(end)));
}
// 參考參數：最上層的 ReferenceParameters／ReferenceProperties 展開成子元素，其他最上層元素直接加入。
void add_reference_parameters(TypeCodec& c,const State::Message& m,std::vector<wsx::Node> nodes){
    const auto ns=addressing_namespace(m.addressing);
    const std::string_view mark=m.addressing==2?wst::wsa10:std::string_view{};
    TempWriter tw(c,m.header_buffer,header_end(c.ops.st,m));
    for(std::size_t i=0;i<nodes.size();){
        if(nodes[i].type!=wsx::node_element){++i;continue;}
        const auto stop=element_end(nodes,i);
        const auto& n=nodes[i];
        if(n.ns.bytes==ns && (n.local.bytes=="ReferenceParameters" || n.local.bytes=="ReferenceProperties")){
            std::vector<wsx::Node> inner(nodes.begin()+static_cast<std::ptrdiff_t>(i)+1,nodes.begin()+static_cast<std::ptrdiff_t>(stop)-1);
            wsx::Scope scope;scope.open();
            for(const auto& a:n.attributes)if(a.xmlns)scope.bindings.push_back({a.prefix.bytes,a.ns});
            close_namespaces(inner,scope);
            for(std::size_t k=0;k<inner.size();){
                if(inner[k].type!=wsx::node_element){++k;continue;}
                const auto child=element_end(inner,k);
                write_element_copy(c,inner,k,mark);k=child;
            }
        }else write_element_copy(c,nodes,i,mark);
        i=stop;
    }
    tw.commit();
}
// 標準標頭元素開頭（Action 與 To 帶 mustUnderstand）。
void start_standard(TypeCodec& c,const State::Message& m,std::uint32_t kind){
    c.wr().core.start_element(nullptr,name_of(wsm::standard[kind]),name_of(addressing_namespace(m.addressing)));
    if(kind<=2 && m.envelope!=3)write_attribute(c,"mustUnderstand",envelope_namespace(m.envelope),"1");
}
// 既有的同類標準標頭（多於一個 WS_E_INVALID_FORMAT）。
std::optional<std::uint64_t> standard_header(State& st,const State::Message& m,std::uint32_t kind){
    const auto list=find_headers(st,m,wsm::standard[kind],addressing_namespace(m.addressing));
    if(list.size()>1)wsx::fail(e_invalid_format);
    if(list.empty())return std::nullopt;
    return list[0]->id;
}
// 以文字設定標準標頭（取代既有的同類標頭）。
void put_text_header(TypeCodec& c,std::uint64_t message,std::uint32_t kind,const wsx::Text& text){
    auto& st=c.ops.st;auto& m=message_of(st,message);
    if(m.addressing==3){if(kind>2)wsx::fail(e_invalid_argument);m.transport[kind]=wsx::text_string(text);return;}
    const auto replaced=standard_header(st,m,kind);
    {
        TempWriter tw(c,m.header_buffer,replaced.value_or(header_end(st,m)));
        start_standard(c,m,kind);c.wr().core.text(text,wsx::write_value);c.wr().core.end_element();
        tw.commit();
    }
    if(replaced)remove_header(st,message_of(st,message),*replaced);
}
std::string element_text(const std::vector<wsx::Node>& nodes){
    std::string s;for(const auto& n:nodes)if(n.type==wsx::node_text)s+=wsx::text_string(n.text);
    return std::string(wsx::trim(s));
}
// 值序列化成文字（暫時元素的文字內容）：TRANSPORT 標頭與對應標頭。
Task<std::string> value_text(TypeCodec& c,std::uint32_t type,std::uint64_t desc,std::uint32_t option,std::uint64_t value,std::uint32_t size){
    TempBuffer tb(c);
    {
        TempWriter tw(c,tb.handle,tb.buffer->eof()->id);
        c.wr().core.start_element(nullptr,name_of("v"),wsx::Name{});
        co_await c.write_top(wst::m_element,type,desc,option,value,size);
        c.wr().core.end_element();
        tw.commit(); // 成功路徑一律 commit，否則解構會撤回剛寫入的節點
    }
    std::string s;for(auto it=tb.buffer->bof();it!=tb.buffer->eof();++it)if(it->node.type==wsx::node_text)s+=wsx::text_string(it->node.text,c.bias());
    co_return s;
}
// 文字反序列化；text 為空表示不存在。
Task<int> read_text_value(TypeCodec& c,std::optional<std::string> text,std::uint32_t type,std::uint64_t desc,std::uint32_t option,
                          std::uint64_t value,std::uint32_t size){
    if(!text){co_await c.read_top(wst::m_element,type,desc,option,value,size,false);co_return 0;}
    TempBuffer tb(c);
    wsx::Node e=wsx::Node::of(wsx::node_element);e.local=name_of("v");
    tb.buffer->add(tb.buffer->eof(),std::move(e));
    if(!text->empty()){wsx::Node t=wsx::Node::of(wsx::node_text);t.text=wsx::Text::from_utf8(*text);tb.buffer->add(tb.buffer->eof(),std::move(t));}
    tb.buffer->add(tb.buffer->eof(),wsx::Node::of(wsx::node_end_element));
    TempReader tr(c,tb.handle,tb.first_element());
    co_await c.read_top(wst::m_element,type,desc,option,value,size,true);
    co_return 0;
}
// 回覆／fault 訊息：以來源的 MessageID 加 RelatesTo，以 ReplyTo（fault 時優先 FaultTo）定址。
Task<int> address_reply(TypeCodec& c,std::uint64_t message,std::uint64_t source,bool fault){
    auto& st=c.ops.st;
    {
        const auto& src=message_of(st,source);const auto& m=message_of(st,message);
        if(!src.header_buffer || m.addressing==3 || src.addressing!=m.addressing)co_return 0;
    }
    const auto version=message_of(st,message).addressing;const auto ns=addressing_namespace(version);
    if(const auto id=find_headers(st,message_of(st,source),"MessageID",ns);id.size()==1){
        const auto text=element_text(subtree_of(header_buffer(st,message_of(st,source)),id[0]));
        put_text_header(c,message,4,wsx::Text::from_utf8(text));
    }
    auto target=fault?find_headers(st,message_of(st,source),"FaultTo",ns):std::vector<It>{};
    if(target.empty())target=find_headers(st,message_of(st,source),"ReplyTo",ns);
    if(target.size()!=1)co_return 0;
    const auto u=c.unit();const auto value=c.alloc(5*u);const auto desc=c.scratch_block(4);
    c.ops.memory.store(GuestAddress{desc},32,version);
    {
        TempReader tr(c,message_of(st,source).header_buffer,target[0]->id);
        co_await c.read_top(wst::m_element,wst::t_endpoint,desc,wst::r_value,value,static_cast<std::uint32_t>(5*u),true);
    }
    auto url=TypeCodec::to_utf8(c.g().wide(value));
    if(url.empty())url=TypeCodec::anonymous_uri(version);
    put_text_header(c,message,2,wsx::Text::from_utf8(std::move(url)));
    if(const auto headers=c.g().ptr(value+2*u))add_reference_parameters(c,message_of(st,message),c.ops.buffer_nodes(headers));
    co_return 0;
}
// 在目前寫入器寫出一個以 ELEMENT 對應的標頭元素。
Task<int> write_header_element(TypeCodec& c,const wsx::Name& local,const wsx::Name& ns,std::uint32_t flags,std::uint32_t envelope,
                               std::uint32_t type,std::uint64_t desc,std::uint32_t option,std::uint64_t value,std::uint32_t size){
    c.wr().core.start_element(nullptr,local,ns);
    const auto env=envelope_namespace(envelope);
    if(flags&1)write_attribute(c,"mustUnderstand",env,"1");
    if(flags&2)write_attribute(c,"relay",env,"1");
    co_await c.write_top(wst::m_element,type,desc,option,value,size);
    c.wr().core.end_element();
    co_return 0;
}

// ---- 入口 ----
bool message_symbol(std::string_view s){
    static constexpr std::array<std::string_view,24> names{"WsCreateMessage","WsFreeMessage","WsResetMessage","WsInitializeMessage",
        "WsGetMessageProperty","WsSetMessageProperty","WsAddressMessage","WsSetHeader","WsGetHeader","WsRemoveHeader","WsAddCustomHeader",
        "WsGetCustomHeader","WsRemoveCustomHeader","WsAddMappedHeader","WsGetMappedHeader","WsRemoveMappedHeader","WsWriteEnvelopeStart",
        "WsWriteEnvelopeEnd","WsReadEnvelopeStart","WsReadEnvelopeEnd","WsWriteBody","WsReadBody","WsFillBody","WsFlushBody"};
    return std::find(names.begin(),names.end(),s)!=names.end();
}
unsigned message_argument_count(std::string_view s){
    if(s=="WsFreeMessage")return 1;
    if(s=="WsResetMessage" || s=="WsWriteEnvelopeEnd" || s=="WsReadEnvelopeEnd")return 2;
    if(s=="WsAddressMessage" || s=="WsRemoveHeader" || s=="WsRemoveMappedHeader")return 3;
    if(s=="WsInitializeMessage" || s=="WsRemoveCustomHeader" || s=="WsFillBody" || s=="WsFlushBody")return 4;
    if(s=="WsGetMessageProperty" || s=="WsSetMessageProperty" || s=="WsWriteEnvelopeStart" || s=="WsReadEnvelopeStart")return 5;
    if(s=="WsCreateMessage" || s=="WsWriteBody")return 6;
    if(s=="WsSetHeader" || s=="WsAddCustomHeader" || s=="WsAddMappedHeader" || s=="WsReadBody")return 7;
    if(s=="WsGetHeader")return 8;
    return 10; // WsGetCustomHeader、WsGetMappedHeader
}
// 本體的 WS_ELEMENT_DESCRIPTION：名稱可為 NULL（STRUCT 的欄位直接對應 Body 內容）；FAULT／ENDPOINT_ADDRESS 的名稱與描述可省略。
struct BodyType {std::optional<wsx::Name> local;wsx::Name ns;std::uint32_t type{};std::uint64_t description{};};
BodyType body_type(TypeCodec& c,const State::Message& m,std::uint64_t desc){
    const auto& G=c.g();const auto u=G.unit();
    if(!desc)wsx::fail(e_invalid_argument);
    BodyType t{G.name(G.ptr(desc)),G.name(G.ptr(desc+u)).value_or(wsx::Name{}),G.u32(desc+2*u),G.ptr(desc+3*u)};
    if(t.type==wst::t_fault || t.type==wst::t_endpoint){
        const bool fault=t.type==wst::t_fault;
        if(!t.description){
            const auto version=fault?m.envelope:m.addressing;
            if(version>2)wsx::fail(e_invalid_argument);
            t.description=c.scratch_block(4);c.ops.memory.store(GuestAddress{t.description},32,version);
        }
        if(!t.local){
            const auto v=G.u32(t.description);if(v<1 || v>2)wsx::fail(e_invalid_argument);
            t.local=name_of(fault?"Fault":"EndpointReference");t.ns=name_of(fault?envelope_namespace(v):addressing_namespace(v));
        }
    }
    if(!t.local && t.type!=wst::t_struct)wsx::fail(e_invalid_argument);
    return t;
}
// 需要經續行呼叫客體回呼的訊息呼叫。
bool message_call_async(State& st,const Guest& g,std::string_view s,const WindowsCall& arg){
    const std::uint64_t mask=g.x86?0xffffffffULL:~0ULL;
    const auto found=st.messages.find(arg(0)&mask);if(found==st.messages.end())return false;
    const auto& m=found->second;const auto u=g.unit();
    std::set<std::uint64_t> seen;
    if(s=="WsFreeMessage" || s=="WsResetMessage")return m.done_callback!=0;
    if(s=="WsAddCustomHeader" || s=="WsGetCustomHeader" || s=="WsWriteBody" || s=="WsReadBody"){
        const auto desc=arg(1)&mask;if(!desc)return false;
        return needs_callback(g,g.u32(desc+2*u),g.ptr(desc+3*u),seen);
    }
    if(s=="WsFillBody"){
        if(m.state!=wsm::reading)return false;
        const auto r=st.readers.find(m.reader);return r!=st.readers.end() && fill_pending(r->second,static_cast<std::uint32_t>(arg(1)));
    }
    if(s=="WsFlushBody"){
        if(m.state!=wsm::writing)return false;
        const auto w=st.writers.find(m.writer);return w!=st.writers.end() && flush_pending(w->second,static_cast<std::uint32_t>(arg(1)));
    }
    return false;
}

// a：呼叫引數（依 message_argument_count 取齊）；回傳 HRESULT。
Task<std::uint32_t> message_call(TypeCodec& c,std::string_view symbol,std::vector<std::uint64_t> a){
    auto& st=c.ops.st;const auto& G=c.g();const auto mask=c.ops.mask();const auto u=c.unit();
    const auto d=[&](std::size_t i){return static_cast<std::uint32_t>(a[i]);};
    const auto p=[&](std::size_t i){return a[i]&mask;};
    const auto handle=p(0);
    std::uint32_t result=0;
    try{
        if(symbol=="WsCreateMessage"){
            // (envelopeVersion, addressingVersion, const WS_MESSAGE_PROPERTY*｛id, value, valueSize｝, count, WS_MESSAGE**, error)
            State::Message created;created.envelope=d(0);created.addressing=d(1);
            std::uint64_t heap_max=1U<<20,heap_trim=0;
            const auto list=p(2);const auto count=d(3);
            if((count && !list) || count>64 || !p(4))wsx::fail(e_invalid_argument);
            if(created.envelope<1 || created.envelope>3 || created.addressing<1 || created.addressing>3)wsx::fail(e_invalid_argument);
            c.ops.memory.check(GuestAddress{p(4)},u,Access::Write);
            // WS_*_PROPERTIES｛properties, count｝的每一項
            const auto each=[&](std::uint64_t value,std::uint32_t size,const std::function<void(std::uint32_t,std::uint64_t,std::uint32_t)>& apply){
                if(size!=2*u || !value)wsx::fail(e_invalid_argument);
                const auto items=G.ptr(value);const auto n=G.u32(value+u);
                if(n>64 || (n && !items))wsx::fail(e_invalid_argument);
                for(std::uint32_t i=0;i<n;++i){const auto at=items+std::uint64_t{i}*3*u;apply(G.u32(at),G.ptr(at+u),G.u32(at+2*u));}
            };
            for(std::uint32_t i=0;i<count;++i){
                const auto at=list+std::uint64_t{i}*3*u;const auto id=G.u32(at);const auto value=G.ptr(at+u);const auto size=G.u32(at+2*u);
                const auto ulong=[&]{if(size!=4 || !value)wsx::fail(e_invalid_argument);return G.u32(value);};
                switch(id){
                case 2:if(ulong()!=created.envelope)wsx::fail(e_invalid_argument);break;
                case 3:if(ulong()!=created.addressing)wsx::fail(e_invalid_argument);break;
                case 9:each(value,size,[&](std::uint32_t hid,std::uint64_t hvalue,std::uint32_t hsize){
                    if(hid>1 || hsize!=u || !hvalue)wsx::fail(e_invalid_argument); // MAX_SIZE、TRIM_SIZE（SIZE_T）
                    (hid?heap_trim:heap_max)=G.ptr(hvalue);});break;
                case 10:each(value,size,[&](std::uint32_t pid,std::uint64_t pvalue,std::uint32_t psize){apply_reader_property(G,created.reader_config,pid,pvalue,psize);});break;
                case 11:each(value,size,[&](std::uint32_t pid,std::uint64_t pvalue,std::uint32_t psize){apply_writer_property(G,created.writer_config,pid,pvalue,psize);});break;
                case 13:created.max_headers=ulong();break;
                default:wsx::fail(e_invalid_argument);
                }
            }
            const auto heap=c.ops.allocate(16);if(!heap)wsx::fail(e_out_of_memory);
            const auto message=c.ops.allocate(16);
            if(!message){st.garbage.push_back(heap);wsx::fail(e_out_of_memory);}
            st.heaps.emplace(heap,State::Heap{heap_max,heap_trim,0,{},{}});
            created.heap=heap;st.messages.emplace(message,std::move(created));
            c.store_ptr(p(4),message);
            co_return 0;
        }
        if(symbol=="WsFreeMessage" || symbol=="WsResetMessage"){
            const auto found=st.messages.find(handle);
            if(found==st.messages.end())co_return symbol=="WsFreeMessage"?0U:e_invalid_argument;
            auto& m=found->second;
            const auto callback=m.done_callback,callback_state=m.done_state;
            if(const auto heap=st.heaps.find(m.heap);heap!=st.heaps.end())clear_heap(st,heap->second);
            m.header_buffer=m.header_node=0;m.state=wsm::empty;m.addressed=m.fault=false;m.reader=m.writer=0;m.body_depth=0;
            m.done_callback=m.done_state=0;m.transport.clear();m.mapped.clear();m.understood.clear();
            m.username.reset();m.certificate.reset();m.saml.reset();m.protection=1;
            if(callback)co_await service_callback::call(callback,{callback_state}); // WS_MESSAGE_DONE_CALLBACK(doneCallbackState)
            if(symbol=="WsFreeMessage"){
                if(const auto again=st.messages.find(handle);again!=st.messages.end()){
                    if(const auto heap=st.heaps.find(again->second.heap);heap!=st.heaps.end()){
                        clear_heap(st,heap->second);st.garbage.push_back(heap->first);st.heaps.erase(heap);
                    }
                    st.messages.erase(again);st.garbage.push_back(handle);
                }
            }
            co_return 0;
        }
        const auto msg=[&]()->State::Message&{return message_of(st,handle);}; // co_await 之後重新查找
        c.heap=msg().heap;
        if(symbol=="WsGetMessageProperty" || symbol=="WsSetMessageProperty"){
            // (message, id, value, valueSize, error)
            auto& m=msg();const auto id=d(1),size=d(3);const auto value=p(2);
            if(!value)wsx::fail(e_invalid_argument);
            const auto expect=[&](std::uint32_t n){if(size!=n)wsx::fail(e_invalid_argument);};
            if(symbol=="WsSetMessageProperty"){
                switch(id){
                case 12:expect(4);m.fault=G.u32(value)!=0;break;
                case 14:expect(2*u);m.username=G.wide(value);break;
                case 15:{
                    expect(2*u);const auto length=G.u32(value);const auto bytes=G.ptr(value+u);
                    if(length>(1U<<24) || (length && !bytes))wsx::fail(e_invalid_argument);
                    m.certificate=G.bytes(bytes,length);break;
                }
                case 19:{expect(u);const auto buffer=G.ptr(value);if(!buffer)wsx::fail(e_invalid_argument);m.saml=c.ops.buffer_nodes(buffer);break;}
                case 21:{expect(4);const auto level=G.u32(value);if(level<1 || level>3)wsx::fail(e_invalid_argument);m.protection=level;break;}
                default:wsx::fail(e_invalid_argument);
                }
                co_return 0;
            }
            switch(id){
            case 0:expect(4);c.ops.memory.store(GuestAddress{value},32,m.state);break;
            case 1:expect(u);c.store_ptr(value,m.heap);break;
            case 2:expect(4);c.ops.memory.store(GuestAddress{value},32,m.envelope);break;
            case 3:expect(4);c.ops.memory.store(GuestAddress{value},32,m.addressing);break;
            case 4:expect(u);if(!m.header_buffer)wsx::fail(e_invalid_operation);c.store_ptr(value,m.header_buffer);break;
            case 5:{
                expect(2*u);if(!m.header_buffer)wsx::fail(e_invalid_operation);
                c.ops.memory.check(GuestAddress{value},2*u,Access::Write);c.store_ptr(value,m.header_buffer);c.store_ptr(value+u,m.header_node);break;
            }
            case 6:expect(u);if(m.state!=wsm::reading)wsx::fail(e_invalid_operation);c.store_ptr(value,m.reader);break;
            case 7:expect(u);if(m.state!=wsm::writing)wsx::fail(e_invalid_operation);c.store_ptr(value,m.writer);break;
            case 8:expect(4);c.ops.memory.store(GuestAddress{value},32,m.addressed?1:0);break;
            case 12:expect(4);c.ops.memory.store(GuestAddress{value},32,m.fault?1:0);break;
            case 13:expect(4);c.ops.memory.store(GuestAddress{value},32,m.max_headers);break;
            case 14:{
                expect(2*u);if(!m.username)wsx::fail(e_invalid_operation);
                const auto name=*m.username;
                c.ops.memory.check(GuestAddress{value},2*u,Access::Write);
                const auto block=c.alloc(name.size()*2);
                for(std::size_t i=0;i<name.size();++i)c.ops.memory.store(GuestAddress{block+2*i},16,name[i]);
                c.ops.memory.store(GuestAddress{value},32,name.size());c.store_ptr(value+u,block);break;
            }
            case 15:{
                expect(2*u);if(!m.certificate)wsx::fail(e_invalid_operation);
                const auto data=*m.certificate;
                c.ops.memory.check(GuestAddress{value},2*u,Access::Write);
                const auto block=c.alloc(data.size());G.write(block,data);
                c.ops.memory.store(GuestAddress{value},32,data.size());c.store_ptr(value+u,block);break;
            }
            case 19:{expect(u);if(!m.saml)wsx::fail(e_invalid_operation);const auto saml=*m.saml;c.store_ptr(value,c.nodes_buffer(saml));break;}
            case 21:expect(4);c.ops.memory.store(GuestAddress{value},32,m.protection);break;
            case 16:case 17:case 18:case 20:wsx::fail(e_invalid_operation); // 沒有傳輸／訊息安全時沒有 token
            default:wsx::fail(e_invalid_argument); // HEAP／XML_READER／XML_WRITER_PROPERTIES 只能在建立時指定
            }
            co_return 0;
        }
        if(symbol=="WsInitializeMessage"){
            // (message, WS_MESSAGE_INITIALIZATION, sourceMessage, error)
            const auto kind=d(1);const auto source=p(2);
            if(kind>4)wsx::fail(e_invalid_argument);
            if(msg().state!=wsm::empty)wsx::fail(e_invalid_operation);
            if((kind==1 || kind>=3) && (!source || source==handle || !st.messages.count(source)))wsx::fail(e_invalid_argument);
            const bool had_headers=msg().header_buffer!=0;
            try{
                reset_headers(c.ops,msg());
                {auto& m=msg();m.addressed=false;m.fault=kind==4;m.transport.clear();m.mapped.clear();}
                if(kind==1){
                    auto& src=message_of(st,source);auto& m=msg();
                    if(src.header_buffer){
                        auto& from=header_buffer(st,src);
                        std::vector<wsx::Node> nodes;
                        for(const auto it:header_elements(st,src)){auto sub=subtree_of(from,it);nodes.insert(nodes.end(),sub.begin(),sub.end());}
                        auto& to=header_buffer(st,m);const auto end=buffer_node(to,header_end(st,m));
                        for(auto& n:nodes)to.add(end,std::move(n));
                    }
                    m.transport=src.transport;m.mapped=src.mapped;m.addressed=src.addressed;m.fault=src.fault;
                }else if(kind==2 && (msg().addressing==1 || msg().addressing==2)){
                    std::array<std::uint8_t,16> id{};if(!c.ops.random(id))wsx::fail(e_out_of_memory);
                    id[7]=static_cast<std::uint8_t>((id[7]&0x0f)|0x40);id[8]=static_cast<std::uint8_t>((id[8]&0x3f)|0x80); // GUID 第 4 版
                    wsx::Text text;text.type=wsx::TextType::unique_id;text.raw=id;
                    put_text_header(c,handle,3,text);
                }else if(kind>=3){
                    co_await address_reply(c,handle,source,kind==4);
                    msg().addressed=true;
                }
                msg().state=wsm::initialized;
            }catch(...){
                // 沒有狀態轉移：清空已加入的標頭
                if(const auto again=st.messages.find(handle);again!=st.messages.end()){
                    auto& m=again->second;
                    if(m.header_buffer && !had_headers){
                        // 本次呼叫建立的標頭緩衝區移除（EMPTY 訊息沒有 HEADER_BUFFER）；區塊留在訊息堆積，重設時釋放
                        st.buffers.erase(m.header_buffer);
                        if(const auto heap=st.heaps.find(m.heap);heap!=st.heaps.end())std::erase(heap->second.buffers,m.header_buffer);
                        m.header_buffer=m.header_node=0;
                    }else if(m.header_buffer)try{reset_headers(c.ops,m);}catch(...){}
                    m.addressed=m.fault=false;m.transport.clear();m.mapped.clear();
                }
                throw;
            }
            co_return 0;
        }
        if(symbol=="WsAddressMessage"){
            // (message, const WS_ENDPOINT_ADDRESS*｛url, headers, extensions, identity｝, error)
            const auto& m=msg();
            if(m.state==wsm::empty || m.addressed)wsx::fail(e_invalid_operation);
            if(const auto address=p(1)){
                if(G.ptr(address+4*u))wsx::fail(e_not_supported); // 端點識別
                const auto headers=G.ptr(address+2*u);
                if(headers && m.addressing==3)wsx::fail(e_invalid_argument);
                auto url=TypeCodec::to_utf8(G.wide(address));
                if(url.empty() && m.addressing!=3)url=TypeCodec::anonymous_uri(m.addressing);
                // 先取得參考參數（無效緩衝區在寫入任何標頭之前失敗）
                std::optional<std::vector<wsx::Node>> references;if(headers)references=c.ops.buffer_nodes(headers);
                put_text_header(c,handle,2,wsx::Text::from_utf8(std::move(url)));
                if(references)add_reference_parameters(c,msg(),std::move(*references));
            }
            msg().addressed=true;
            co_return 0;
        }
        if(symbol=="WsSetHeader" || symbol=="WsGetHeader" || symbol=="WsRemoveHeader"){
            // WsSetHeader(message, headerType, valueType, writeOption, value, valueSize, error)
            // WsGetHeader(message, headerType, valueType, readOption, heap, value, valueSize, error)
            // WsRemoveHeader(message, headerType, error)
            const auto& m=msg();const auto kind=d(1);
            if(m.state==wsm::empty)wsx::fail(e_invalid_operation);
            if(kind<1 || kind>7 || (m.addressing==3 && kind>2))wsx::fail(e_invalid_argument);
            if(symbol=="WsRemoveHeader"){
                if(m.addressing==3){msg().transport.erase(kind);co_return 0;}
                if(const auto existing=standard_header(st,m,kind))remove_header(st,m,*existing);
                co_return 0;
            }
            const auto type=d(2),option=d(3);
            const bool text=type==wst::t_string || type==wst::t_xml_string || type==wst::t_wsz;
            const bool ok=kind<=2?text:kind<=4?text || type==wst::t_unique_id:type==wst::t_endpoint;
            if(!ok)wsx::fail(e_invalid_argument);
            std::uint64_t desc=0;
            if(type==wst::t_endpoint){desc=c.scratch_block(4);c.ops.memory.store(GuestAddress{desc},32,m.addressing);}
            if(symbol=="WsSetHeader"){
                if(option==wst::w_nillable_value || option==wst::w_nillable_pointer)wsx::fail(e_invalid_argument);
                if(m.addressing==3){
                    auto value=co_await value_text(c,type,desc,option,p(4),d(5));
                    msg().transport[kind]=std::move(value);
                    co_return 0;
                }
                const auto replaced=standard_header(st,m,kind);
                {
                    TempWriter tw(c,m.header_buffer,replaced.value_or(header_end(st,m)));
                    start_standard(c,m,kind);
                    co_await c.write_top(wst::m_element,type,desc,option,p(4),d(5));
                    c.wr().core.end_element();
                    tw.commit();
                }
                if(replaced)remove_header(st,msg(),*replaced);
                co_return 0;
            }
            if(option==wst::r_nillable_value || option==wst::r_nillable_pointer)wsx::fail(e_invalid_argument);
            if(p(4))c.heap=p(4);
            if(m.addressing==3){
                const auto found=m.transport.find(kind);
                std::optional<std::string> value;if(found!=m.transport.end())value=found->second;
                co_await read_text_value(c,std::move(value),type,desc,option,p(5),d(6));
                co_return 0;
            }
            const auto existing=standard_header(st,m,kind);
            if(!existing){co_await c.read_top(wst::m_element,type,desc,option,p(5),d(6),false);co_return 0;}
            TempReader tr(c,m.header_buffer,*existing);
            co_await c.read_top(wst::m_element,type,desc,option,p(5),d(6),true);
            co_return 0;
        }
        if(symbol=="WsAddCustomHeader"){
            // (message, const WS_ELEMENT_DESCRIPTION*, writeOption, value, valueSize, headerAttributes, error)
            const auto& m=msg();
            if(m.state==wsm::empty)wsx::fail(e_invalid_operation);
            const auto t=named_type(G,p(1));const auto flags=d(5);
            if(flags&~3U || (flags && m.envelope==3) || ((flags&2) && m.envelope!=2))wsx::fail(e_invalid_argument);
            (void)find_headers(st,m,t.local.bytes,t.ns.bytes); // 同名標頭可重複（WS_REPEATING_HEADER）；只套用 MAX_PROCESSED_HEADERS
            TempWriter tw(c,m.header_buffer,header_end(st,m));
            co_await write_header_element(c,t.local,t.ns,flags,m.envelope,t.type,t.description,d(2),p(3),d(4));
            tw.commit();
            co_return 0;
        }
        if(symbol=="WsGetCustomHeader"){
            // (message, const WS_ELEMENT_DESCRIPTION*, repeatingOption, headerIndex, readOption, heap, value, valueSize,
            //  ULONG* headerAttributes, error)
            const auto& m=msg();
            if(m.state==wsm::empty)wsx::fail(e_invalid_operation);
            const auto t=named_type(G,p(1));const auto repeating=d(2),index=d(3);const auto attributes=p(8);
            if(repeating!=1 && repeating!=2)wsx::fail(e_invalid_argument);
            if(repeating==2 && index)wsx::fail(e_invalid_argument);
            const auto list=find_headers(st,m,t.local.bytes,t.ns.bytes);
            if(repeating==2 && list.size()>1)wsx::fail(e_invalid_format);
            const bool present=index<list.size();
            if(attributes){
                c.ops.memory.check(GuestAddress{attributes},4,Access::Write);
                c.ops.memory.store(GuestAddress{attributes},32,present?header_flags(list[index]->node,m.envelope):0);
            }
            if(p(5))c.heap=p(5);
            if(!present){co_await c.read_top(wst::m_element,t.type,t.description,d(4),p(6),d(7),false);co_return 0;}
            const auto header_id=list[index]->id;
            {
                TempReader tr(c,m.header_buffer,header_id);
                co_await c.read_top(wst::m_element,t.type,t.description,d(4),p(6),d(7),true);
            }
            // 讀過的標頭視為已理解（WsCall 的 mustUnderstand 檢查）
            if(const auto found=st.messages.find(p(0));found!=st.messages.end())found->second.understood.insert(header_id);
            co_return 0;
        }
        if(symbol=="WsRemoveCustomHeader"){
            // (message, const WS_XML_STRING* name, const WS_XML_STRING* ns, error)：同名（以最終接收者為目標）的全部移除
            const auto& m=msg();
            if(m.state==wsm::empty)wsx::fail(e_invalid_operation);
            const auto local=G.required(p(1));const auto ns=G.required(p(2));
            std::vector<std::uint64_t> ids;
            for(const auto it:find_headers(st,m,local.bytes,ns.bytes))ids.push_back(it->id);
            for(const auto id:ids)remove_header(st,m,id);
            co_return 0;
        }
        if(symbol=="WsAddMappedHeader" || symbol=="WsGetMappedHeader" || symbol=="WsRemoveMappedHeader"){
            // WsAddMappedHeader(message, const WS_XML_STRING* name, valueType, writeOption, value, valueSize, error)
            // WsGetMappedHeader(message, name, repeatingOption, headerIndex, valueType, readOption, heap, value, valueSize, error)
            // WsRemoveMappedHeader(message, name, error)：同名的全部移除
            const auto& m=msg();
            if(m.state==wsm::empty)wsx::fail(e_invalid_operation);
            const auto name=G.required(p(1));
            if(name.empty())wsx::fail(e_invalid_argument);
            if(symbol=="WsRemoveMappedHeader"){
                std::erase_if(msg().mapped,[&](const std::pair<std::string,std::string>& h){return same_ascii_case(h.first,name.bytes);});
                co_return 0;
            }
            const bool add=symbol=="WsAddMappedHeader";
            const auto type=add?d(2):d(4);const auto option=add?d(3):d(5);
            if(!text_type(type) || type==wst::t_enum || type==wst::t_xml_qname)wsx::fail(e_invalid_argument);
            if(add){
                if(option==wst::w_nillable_value || option==wst::w_nillable_pointer)wsx::fail(e_invalid_argument);
                auto value=co_await value_text(c,type,0,option,p(4),d(5));
                msg().mapped.emplace_back(name.bytes,std::move(value));
                co_return 0;
            }
            if(option==wst::r_nillable_value || option==wst::r_nillable_pointer)wsx::fail(e_invalid_argument);
            const auto repeating=d(2),index=d(3);
            if(repeating!=1 && repeating!=2)wsx::fail(e_invalid_argument);
            if(repeating==2 && index)wsx::fail(e_invalid_argument);
            std::vector<std::string> values;
            for(const auto& [key,value]:m.mapped)if(same_ascii_case(key,name.bytes))values.push_back(value);
            if(repeating==2 && values.size()>1)wsx::fail(e_invalid_format);
            if(p(6))c.heap=p(6);
            std::optional<std::string> value;if(index<values.size())value=values[index];
            co_await read_text_value(c,std::move(value),type,0,option,p(7),d(8));
            co_return 0;
        }
        if(symbol=="WsWriteEnvelopeStart" || symbol=="WsReadEnvelopeStart"){
            // (message, writer／reader, WS_MESSAGE_DONE_CALLBACK, doneCallbackState, error)
            auto& m=msg();const auto io=p(1);
            const bool write=symbol=="WsWriteEnvelopeStart";
            if(m.state!=(write?wsm::initialized:wsm::empty))wsx::fail(e_invalid_operation);
            if(write?!st.writers.count(io):!st.readers.count(io))wsx::fail(e_invalid_argument);
            const auto env=name_of(envelope_namespace(m.envelope));
            if(write){
                c.writer=io;
                if(m.envelope!=3){
                    const wsx::Name s("s");
                    c.wr().core.start_element(&s,name_of("Envelope"),env);
                    if(const auto ns=addressing_namespace(m.addressing);!ns.empty()){const wsx::Name a_prefix("a");c.wr().core.xmlns_attribute(&a_prefix,name_of(ns),false);}
                    if(!header_elements(st,m).empty()){
                        auto& b=header_buffer(st,m);
                        auto nodes=subtree_of(b,buffer_node(b,m.header_node));
                        const auto ans=addressing_namespace(m.addressing);
                        std::erase_if(nodes.front().attributes,[&](const wsx::Attribute& x){ // 與 Envelope 相同的宣告不重複
                            return x.xmlns && ((x.prefix.bytes=="s" && x.ns.bytes==env.bytes) || (x.prefix.bytes=="a" && x.ns.bytes==ans));});
                        c.write_nodes(nodes);
                    }
                    c.wr().core.start_element(&s,name_of("Body"),env);
                }
                m.body_depth=static_cast<std::uint32_t>(c.wr().core.depth());
                m.writer=io;m.state=wsm::writing;
            }else{
                c.reader=io;(void)c.rd();
                bool fault=false;
                std::optional<std::vector<wsx::Node>> header;
                if(m.envelope!=3){
                    if(!c.at_element(name_of("Envelope"),env))wsx::fail(e_invalid_format);
                    advance(st,c.rd());
                    if(c.at_element(name_of("Header"),env))header=subtree_nodes(c);
                    if(!c.at_element(name_of("Body"),env))wsx::fail(e_invalid_format);
                    advance(st,c.rd());
                    fault=c.at_element(name_of("Fault"),env);
                }
                reset_headers(c.ops,m);
                if(header && !header->empty()){
                    auto& b=header_buffer(st,m);const auto old=buffer_node(b,m.header_node);
                    const auto end=b.match(old);if(!end)wsx::fail(e_invalid_format);
                    b.remove(old,*end);
                    std::uint64_t first=0;
                    for(auto& n:*header){const auto it=b.add(b.eof(),std::move(n));if(!first)first=it->id;}
                    m.header_node=first;
                }
                m.reader=io;m.addressed=true;m.fault=fault;m.state=wsm::reading;
            }
            m.done_callback=p(2);m.done_state=p(3);
            co_return 0;
        }
        if(symbol=="WsWriteEnvelopeEnd" || symbol=="WsReadEnvelopeEnd"){
            // (message, error)：狀態正確時不論成敗都進入 DONE。
            auto& m=msg();const bool write=symbol=="WsWriteEnvelopeEnd";
            if(m.state!=(write?wsm::writing:wsm::reading))wsx::fail(e_invalid_operation);
            m.state=wsm::done;
            const auto envelope=m.envelope,body_depth=m.body_depth;
            if(write){
                c.writer=m.writer;auto& w=c.wr();
                if(w.core.depth()!=body_depth || w.core.in_attribute())wsx::fail(e_invalid_operation);
                if(envelope!=3){w.core.end_element();w.core.end_element();}
            }else if(envelope!=3){c.reader=m.reader;c.expect_end();c.expect_end();}
            co_return 0;
        }
        if(symbol=="WsWriteBody" || symbol=="WsReadBody"){
            // WsWriteBody(message, const WS_ELEMENT_DESCRIPTION*, writeOption, value, valueSize, error)
            // WsReadBody(message, const WS_ELEMENT_DESCRIPTION*, readOption, heap, value, valueSize, error)
            const auto& m=msg();const bool write=symbol=="WsWriteBody";
            if(m.state!=(write?wsm::writing:wsm::reading))wsx::fail(e_invalid_operation);
            const auto t=body_type(c,m,p(1));
            if(write){
                c.writer=m.writer;(void)c.wr();
                if(!t.local){co_await c.write_top(wst::m_content,t.type,t.description,d(2),p(3),d(4));co_return 0;}
                (void)c.check_write(wst::m_element,t.type,t.description,d(2),p(3),d(4));c.started=true;
                c.wr().core.start_element(nullptr,*t.local,t.ns);
                co_await c.write_top(wst::m_element,t.type,t.description,d(2),p(3),d(4));
                c.wr().core.end_element();
                co_return 0;
            }
            c.reader=m.reader;(void)c.rd();
            if(p(3))c.heap=p(3);
            if(!t.local){co_await c.read_top(wst::m_content,t.type,t.description,d(2),p(4),d(5),true);co_return 0;}
            const bool present=c.at_element(*t.local,t.ns);
            co_await c.read_top(wst::m_element,t.type,t.description,d(2),p(4),d(5),present);
            co_return 0;
        }
        if(symbol=="WsFillBody" || symbol=="WsFlushBody"){
            // (message, minSize, asyncContext, error)：本體讀取器／寫入器的 WsFillReader／WsFlushWriter。
            const auto& m=msg();const bool fill=symbol=="WsFillBody";
            if(m.state!=(fill?wsm::reading:wsm::writing))wsx::fail(e_invalid_operation);
            const auto allocate=[&c](std::uint64_t n){return c.scratch_block(n);};
            if(fill){
                c.reader=m.reader;auto& r=c.rd();
                if(r.input==Reader::Input::unset)wsx::fail(e_invalid_operation);
                if(!fill_pending(r,d(1)))co_return 0;
                result=co_await fill_reader(st,c.ops.memory,G,m.reader,d(1),c.error,allocate);
            }else{
                c.writer=m.writer;auto& w=c.wr();
                if(w.output==Writer::Output::unset)wsx::fail(e_invalid_operation);
                if(!flush_pending(w,d(1)))co_return 0;
                result=co_await flush_writer(st,c.ops.memory,G,m.writer,c.error,allocate);
            }
            co_return result;
        }
        wsx::fail(e_invalid_operation);
    }catch(const MemoryFault&){result=e_invalid_argument;}
    catch(const wsxml::Failure& f){result=f.code;}
    // 本體／信封讀寫開始之後失敗：使用者的讀取器／寫入器進入錯誤狀態（與 WsReadType／WsWriteType 相同）。暫時物件已移除。
    if(result && result!=object_faulted && (result!=e_invalid_argument || c.started)){
        if(const auto r=st.readers.find(c.reader);c.reader && r!=st.readers.end())r->second.faulted=true;
        if(const auto w=st.writers.find(c.writer);c.writer && w!=st.writers.end())w->second.faulted=true;
    }
    co_return result;
}
