// 編碼器 MFT 的宿主服務（applejuice-mf-mux-host.dll，客體 applejuice-mf-audio-sink.dll 的 Encoder 使用）：
//   EncoderOutputType(const GUID *subtype, DWORD index, IMFMediaType **type)
//   EncoderInputType(IMFMediaType *output, DWORD index, IMFMediaType **type)
//   CreateMediaEncoder(IMFMediaType *output, IMFMediaType *input, IUnknown **encoder, IMFMediaType **completed)
//     input 為 NULL 時只驗證並補齊輸出型別（encoder 須為 NULL）；兩者都給時建立編碼後端。
//   EncodeMediaSample(IUnknown *encoder, IMFSample *sample)：sample 為 NULL 表示串流結束（送出延遲中的封包）。
//   TakeEncodedSample(IUnknown *encoder, IMFSample **sample, IMFMediaType *output)：沒有封包時回傳 S_FALSE；
//     output 不為 NULL 且 H.264 序列標頭已產生時補上 MF_MT_MPEG_SEQUENCE_HEADER。
//   FlushMediaEncoder(IUnknown *encoder)
if(name=="EncoderOutputType"){
    out(arg(2));require(arg(0)!=0,pointer_error);
    const auto types=encoder_output_types(guid(arg(0)));
    require(d(1)<types.size(),0xc00d36b9U); // MF_E_NO_MORE_TYPES
    put(arg(2),make_encoder_type(types[d(1)]),bits);
}else if(name=="EncoderInputType"){
    out(arg(2));require(arg(0)!=0,pointer_error);
    const auto settings=encoder_settings(*object(arg(0),mf::MediaType),nullptr);
    const auto type=encoder_input_type(settings,d(1));require(type.has_value(),0xc00d36b9U);
    put(arg(2),make_encoder_type(*type),bits);
}else if(name=="CreateMediaEncoder"){
    if(arg(2))out(arg(2));if(arg(3))out(arg(3));
    require(arg(0)!=0 && (arg(1)!=0 || arg(2)==0),pointer_error);
    const auto& output=*object(arg(0),mf::MediaType);
    const Object* input=arg(1)?object(arg(1),mf::MediaType).get():nullptr;
    const auto settings=encoder_settings(output,input);
    std::shared_ptr<mf::MediaEncoder> encoder;
    try{encoder=std::make_shared<mf::MediaEncoder>(settings);}
    catch(const std::invalid_argument&){throw Failure{0xc00d36b4U};}
    catch(const std::exception&){throw Failure{0xc00d5212U};} // MF_E_TOPO_CODEC_NOT_FOUND：編碼器無法開啟
    std::uint64_t completed=0,created=0;
    try{
        if(arg(3))completed=make_encoder_type(encoder_completed_type(output,*encoder));
        if(arg(2)){created=make(mf::Attributes);object(created,mf::Attributes)->media_encoder=std::move(encoder);}
    }catch(...){if(completed)release(completed);if(created)release(created);throw;}
    if(arg(3))put(arg(3),completed,bits);
    if(arg(2))put(arg(2),created,bits);
}else if(name=="EncodeMediaSample" || name=="TakeEncodedSample" || name=="FlushMediaEncoder"){
    const auto owner=object(arg(0),mf::Attributes);require(bool(owner->media_encoder),no_interface);
    auto& encoder=*owner->media_encoder;
    if(name=="EncodeMediaSample"){
        try{
            if(!arg(1))encoder.drain();
            else{
                const auto& sample=*object(arg(1),mf::Sample);
                const bool video=mf::encoder_is_video(encoder.settings().codec);
                require(!video || sample.time.has_value(),0xc00d36c8U); // MF_E_NO_SAMPLE_TIMESTAMP
                const auto bytes=sample_bytes(sample);
                if(video)require(bytes.size()>=encoder.input_size(),0xc00d36b4U);
                const auto time=sample.time?std::bit_cast<std::int64_t>(*sample.time):INT64_MIN;
                const auto duration=sample.duration?std::bit_cast<std::int64_t>(*sample.duration):0;
                encoder.encode(bytes,time,duration,false);
            }
        }catch(const Failure&){throw;}
        catch(const std::invalid_argument&){throw Failure{0xc00d36b4U};}
        catch(const std::bad_alloc&){throw Failure{0x8007000eU};}
        catch(const std::exception&){throw Failure{0x80004005U};}
    }else if(name=="TakeEncodedSample"){
        out(arg(1));
        if(arg(2) && encoder.settings().codec==mf::EncoderCodec::H264 && !encoder.private_data().empty()){
            auto type=object(arg(2),mf::MediaType);
            if(!type->attributes.contains(mf::MF_MT_MPEG_SEQUENCE_HEADER))set(*type,mf::MF_MT_MPEG_SEQUENCE_HEADER,blob_value(encoder.private_data()));
        }
        if(encoder.output.empty())result=1; // S_FALSE
        else{
            const auto& packet=encoder.output.front();
            const auto p=bytes_sample(packet.bytes,std::bit_cast<std::uint64_t>(packet.time),
                                      packet.duration>0?std::optional<std::uint64_t>{static_cast<std::uint64_t>(packet.duration)}:std::nullopt);
            try{if(packet.key)set(*object(p,mf::Sample),mf::MFSampleExtension_CleanPoint,value32(1));}catch(...){release(p);throw;}
            encoder.output.pop_front();
            put(arg(1),p,bits);
        }
    }else encoder.flush();
}else if(name=="MFCreateWMAEncoderActivate" || name=="MFCreateWMVEncoderActivate"){
    // 以預先設定好的輸出型別啟用 WMA／WMV 編碼器 MFT；編碼設定的 IPropertyStore 只保存在啟用物件上。
    out(arg(2));require(arg(0)!=0,pointer_error);
    const bool audio=name=="MFCreateWMAEncoderActivate";
    const auto& type=*object(arg(0),mf::MediaType);
    const auto* subtype=attribute(type,mf::MF_MT_SUBTYPE);require(subtype && subtype->type==72,0xc00d36b4U);
    const auto codec=encoder_codec(subtype->id);
    require(codec.has_value() && (audio?*codec==mf::EncoderCodec::Wma:(*codec==mf::EncoderCodec::Wmv1 || *codec==mf::EncoderCodec::Wmv2)) && encoder_available(*codec),0xc00d36b4U);
    (void)encoder_settings(type,nullptr);
    const auto p=make(mf::Activate);
    try{
        auto activation=object(p,mf::Activate);activation->identifier=mf::encoder_activation;
        set(*activation,mf::MFT_TRANSFORM_CLSID_Attribute,valueguid(audio?encoder_clsid_wma:encoder_clsid_wmv));
        set(*activation,mf::MFT_FRIENDLY_NAME_Attribute,valuestring(audio?u"AppleJuice WMA 編碼器":u"AppleJuice WMV 編碼器"));
        Value output;output.type=13;output.scalar=arg(0);set(*activation,encoder_output_key,std::move(output));
        if(arg(1)){Value properties;properties.type=13;properties.scalar=arg(1);set(*activation,encoder_properties_key,std::move(properties));}
    }catch(...){release(p);throw;}
    put(arg(2),p,bits);
}else if(name=="MFTranscodeGetAudioOutputAvailableTypes"){
    // 音訊編碼器的完整輸出型別（與編碼器 MFT 的 GetOutputAvailableType 相同清單）；編碼器都是同步 MFT。
    out(arg(3));require(arg(0)!=0,pointer_error);
    if(arg(2))(void)object(arg(2),mf::Attributes);
    const auto flags=d(1);
    const auto codec=encoder_codec(guid(arg(0)));
    require(codec.has_value() && !mf::encoder_is_video(*codec) && (!(flags&7U) || (flags&1U)),0xc00da412U); // MF_E_TRANSCODE_NO_MATCHING_ENCODER
    const auto types=encoder_output_types(guid(arg(0)));require(!types.empty(),0xc00da412U);
    const auto p=make(mf::Collection);
    try{auto collection=object(p,mf::Collection);for(const auto& type:types){const auto element=make_encoder_type(type);collection->children.push_back(element);}}
    catch(...){release(p);throw;}
    put(arg(3),p,bits);
}
