// mf.dll 的 ASF 設定檔建立函式；物件與方法見 mf_asf_profile_helpers.inc／mf_asf_profile_methods.inc。
if(name=="MFCreateASFContentInfo"){out(arg(0));put(arg(0),make(mf::AsfContentInfo),bits);}
else if(name=="MFCreateASFProfile"){out(arg(0));put(arg(0),make(mf::AsfProfile),bits);}
else if(name=="MFCreateASFProfileFromPresentationDescriptor"){
    out(arg(1));require(arg(0)!=0,pointer_error);put(arg(1),asf_profile_from_presentation(*object(arg(0),mf::Presentation)),bits);
}else if(name=="MFCreatePresentationDescriptorFromASFProfile"){
    out(arg(1));require(arg(0)!=0,pointer_error);put(arg(1),asf_presentation(*object(arg(0),mf::AsfProfile),nullptr),bits);
}else if(name=="MFCreateASFSplitter"){out(arg(0));put(arg(0),make(mf::AsfSplitter),bits);}
else if(name=="MFCreateASFStreamSelector"){
    out(arg(1));require(arg(0)!=0,pointer_error);put(arg(1),asf_selector_create(*object(arg(0),mf::AsfProfile)),bits);
}else if(name=="MFCreateASFIndexer"){out(arg(0));put(arg(0),make(mf::AsfIndexer),bits);}
else if(name=="MFCreateASFIndexerByteStream"){
    // (pIContentByteStream, cbIndexStartOffset, ppIIndexByteStream)：從索引開始處起算的唯讀子範圍。宿主 byte stream 直接共用
    // 其檔案或 IStream 後端；客體實作的 IMFByteStream 先包成 IStream（與 MFCreateStreamOnMFByteStream 同一個包裝）。
    out(arg(2));require(arg(0)!=0,pointer_error);
    // 位移超出內容長度時回報 MF_E_UNEXPECTED；長度由後端取得（IStream／客體 byte stream 各一次客體呼叫，在持有引用之前完成）。
    auto range=std::make_shared<ByteStreamState>();range->capabilities=5U;range->read_only=true;std::uint64_t parent=arg(0);
    if(const auto found=bridge.objects.find(arg(0));found!=bridge.objects.end()){
        const auto inner=object(arg(0),mf::ByteStream);require(inner->byte_stream!=nullptr && !inner->byte_stream->closed,no_interface);
        range->file=inner->byte_stream->file;range->guest_stream=inner->byte_stream->guest_stream;
        require(arg(1)<=UINT64_MAX-inner->byte_stream->base,0xc00d36bbU);range->base=inner->byte_stream->base+arg(1);
        std::uint64_t size=0;
        if(range->file){const auto info=range->file->information();require(!info.error,sink_io_error(info.error));size=info.metadata.size;}
        else{const auto r=guest_stream_io(range->guest_stream,StreamOp::Stat);require(!(r.status&0x80000000U),r.status);size=r.value;}
        require(range->base<=size,0xc00d36bbU);
        hold(arg(0));
    }else{
        (void)foreign_method(arg(0),3);require(arg(1)<=wrapped_stream_io(arg(0),WrapOp::Stat).value,0xc00d36bbU);
        const auto wrapper=make(mf::ComStream);object(wrapper,mf::ComStream)->parent=arg(0);hold(arg(0));
        range->guest_stream=wrapper;range->base=arg(1);parent=wrapper;
    }
    std::uint64_t p=0;try{p=make(mf::ByteStream);}catch(...){release(parent);throw;}
    auto stream=object(p,mf::ByteStream);stream->parent=parent;stream->byte_stream=std::move(range);put(arg(2),p,bits);
}else if(name=="MFCreateASFMultiplexer"){out(arg(0));put(arg(0),make(mf::AsfMultiplexer),bits);}else if(name=="MFCreateASFMediaSinkActivate" || name=="MFCreateASFStreamingMediaSinkActivate"){
    // 檔案接收端以檔名、串流接收端以建立 byte stream 的 IMFActivate 啟用；兩者都帶已設定好的內容資訊。ActivateObject 由
    // applejuice-mf-audio-sink.dll 的 CreateASFSinkFromActivate 讀回這些私有屬性建立接收端（與渲染器啟用同一條路）。
    const bool streaming=name=="MFCreateASFStreamingMediaSinkActivate";out(arg(2));require(arg(0)!=0 && arg(1)!=0,pointer_error);
    (void)object(arg(1),mf::AsfContentInfo);
    std::u16string url;if(!streaming){url=read_utf16(memory,GuestAddress{arg(0)});require(!url.empty(),invalid);}
    const auto p=make(mf::Activate);
    put(arg(2),asf_guard(p,[&]{
        auto activation=object(p,mf::Activate);activation->identifier=mf::asf_sink_activation;
        const auto key=[](std::uint8_t last){return mf::guid(0x6c1a6f0e,0x3b0e,0x4c38,{0x9e,0x7a,0x1f,0x2d,0x5a,0x8b,0x3c,last});};
        Value content;content.type=13;content.scalar=arg(1);set(*activation,key(2),std::move(content));
        if(streaming){Value creator;creator.type=13;creator.scalar=arg(0);set(*activation,key(3),std::move(creator));set(*activation,key(4),value32(1));}
        else{Value file;file.type=31;file.text=std::move(url);set(*activation,key(1),std::move(file));}}),bits);
}
