// 編碼器 MFT 的型別與設定（後端見 mf_media_encoder.hpp）：輸出型別清單、輸入型別、依型別建立編碼設定與補齊輸出型別。
// 編碼器匯出（mf_media_encoder_exports.inc）、MFTEnumEx、MFCreateWMAEncoderActivate／MFCreateWMVEncoderActivate 與
// MFTranscodeGetAudioOutputAvailableTypes 共用。
using EncoderAttributes=std::map<Guid,Value>;
const Guid encoder_wma=media_guid(0x161),encoder_wmv1=media_guid(0x31564d57U),encoder_wmv2=media_guid(0x32564d57U),encoder_i420=media_guid(0x30323449U);
const Guid encoder_keyframe_spacing=mf::guid(0xc16eb52b,0x73a1,0x476f,{0x8d,0x62,0x83,0x9d,0x6a,0x02,0x06,0x52}); // MF_MT_MAX_KEYFRAME_SPACING
const auto encoder_codec=[&](const Guid& subtype)->std::optional<mf::EncoderCodec>{
    if(subtype==mf::aac)return mf::EncoderCodec::Aac;
    if(subtype==encoder_wma)return mf::EncoderCodec::Wma;
    if(subtype==encoder_wmv1)return mf::EncoderCodec::Wmv1;
    if(subtype==encoder_wmv2)return mf::EncoderCodec::Wmv2;
    if(subtype==mf::h264)return mf::EncoderCodec::H264;
    return std::nullopt;
};
const auto encoder_subtype=[&](mf::EncoderCodec codec){
    switch(codec){case mf::EncoderCodec::Aac:return mf::aac;case mf::EncoderCodec::Wma:return encoder_wma;case mf::EncoderCodec::Wmv1:return encoder_wmv1;
                  case mf::EncoderCodec::Wmv2:return encoder_wmv2;case mf::EncoderCodec::H264:return mf::h264;}
    return Guid{};
};
// 編碼器 MFT 的種類以 MFT_TRANSFORM_CLSID_Attribute 表示（沿用 Windows 對應編碼器的 CLSID）：AAC、WMA、WMV（WMV8 與 WMV7）、H.264。
const Guid encoder_clsid_aac=mf::guid(0x93af0c51,0x2275,0x45d2,{0xa3,0x5b,0xf2,0xba,0x21,0xca,0xed,0x00}),
           encoder_clsid_wma=mf::guid(0x70f598e9,0xf4ab,0x495a,{0x99,0xe2,0xa7,0xc4,0xd3,0xd8,0x9a,0xbf}),
           encoder_clsid_wmv=mf::guid(0x7e320092,0x596a,0x41b2,{0xbb,0xeb,0x17,0x5d,0x10,0x50,0x4e,0xb6}),
           encoder_clsid_h264=mf::guid(0x6ca50344,0x051a,0x4ded,{0x97,0x79,0xa4,0x33,0x05,0x16,0x5e,0x35});
// 啟用物件的私有屬性（客體 CreateEncoderFromActivate 讀取，見 mf_container_mux_abi.h）。
const Guid encoder_output_key=mf::guid(0x6c1a6f0e,0x3b0e,0x4c38,{0x9e,0x7a,0x1f,0x2d,0x5a,0x8b,0x3c,0x05}),
           encoder_properties_key=mf::guid(0x6c1a6f0e,0x3b0e,0x4c38,{0x9e,0x7a,0x1f,0x2d,0x5a,0x8b,0x3c,0x06});
const auto encoder_available=[&](mf::EncoderCodec codec){
    switch(codec){
    case mf::EncoderCodec::Aac:return true;
    case mf::EncoderCodec::Wma:return media::audio_encoder_available(0x0161);
    case mf::EncoderCodec::Wmv1:return media::video_encoder_available(0x31564d57U);
    case mf::EncoderCodec::Wmv2:return media::video_encoder_available(0x32564d57U);
    case mf::EncoderCodec::H264:return video::hardware_encode_supported(video::Codec::H264);
    }
    return false;
};
const auto blob_value=[](std::vector<std::uint8_t> bytes){Value value;value.type=0x1011;value.blob=std::move(bytes);return value;};
// HEAACWAVEINFO 在 WAVEFORMATEX 之後的 12 位元組（payload 0、profile level 0x29）與 AudioSpecificConfig。
// 內建編碼器 MFT 的登錄資訊（同步軟體 MFT，旗標 1；category 為空 GUID 時列出全部）：MFTEnumEx／MFTEnum2 以啟用物件列出，
// 舊式 MFTEnum 與 MFTGetInfo 以 CLSID 查詢；CoCreateInstance 經 system_registry_defaults.hpp 登錄的 COM 伺服器建立同一個客體 MFT。
const auto encoder_registrations=[&](const Guid& category){
    using Codec=mf::EncoderCodec;
    struct Family {Guid clsid,category;std::u16string_view label;std::array<Codec,2> codecs;unsigned count;};
    const std::array<Family,4> families{{
        {encoder_clsid_aac,mf::MFT_CATEGORY_AUDIO_ENCODER,u"AppleJuice AAC 編碼器（AudioToolbox）",{Codec::Aac,Codec::Aac},1},
        {encoder_clsid_wma,mf::MFT_CATEGORY_AUDIO_ENCODER,u"AppleJuice WMA 編碼器",{Codec::Wma,Codec::Wma},1},
        {encoder_clsid_h264,mf::MFT_CATEGORY_VIDEO_ENCODER,u"AppleJuice H.264 編碼器（VideoToolbox）",{Codec::H264,Codec::H264},1},
        {encoder_clsid_wmv,mf::MFT_CATEGORY_VIDEO_ENCODER,u"AppleJuice WMV 編碼器",{Codec::Wmv2,Codec::Wmv1},2}}};
    std::vector<MediaFoundationState::LocalTransform> list;
    for(const auto& family:families){
        if(category!=Guid{} && family.category!=category)continue;
        const bool audio=family.category==mf::MFT_CATEGORY_AUDIO_ENCODER;const auto major=audio?mf::MFMediaType_Audio:mf::MFMediaType_Video;
        MediaFoundationState::LocalTransform entry;entry.clsid=family.clsid;entry.category=family.category;entry.name=std::u16string(family.label);entry.flags=1;
        const auto add=[&](std::vector<std::uint8_t>& types,const Guid& subtype){types.insert(types.end(),major.begin(),major.end());types.insert(types.end(),subtype.begin(),subtype.end());};
        for(unsigned n=0;n<family.count;++n)if(encoder_available(family.codecs[n]))add(entry.outputs,encoder_subtype(family.codecs[n]));
        if(entry.outputs.empty())continue;
        if(audio){add(entry.inputs,mf::pcm);add(entry.inputs,mf::ieee);}else{add(entry.inputs,mf::nv12);add(entry.inputs,mf::iyuv);}
        list.push_back(std::move(entry));
    }
    return list;
};
// HEAACWAVEINFO 的延伸部分（wPayloadType、wAudioProfileLevelIndication、…）加上 AudioSpecificConfig。
const auto aac_user_data=[](unsigned rate,unsigned channels,unsigned payload=0,unsigned level=0x29){
    std::vector<std::uint8_t> bytes(12,0);bytes[0]=static_cast<std::uint8_t>(payload);bytes[2]=static_cast<std::uint8_t>(level);
    const auto config=mf::AacEncoder::specific_config(rate,channels);bytes.insert(bytes.end(),config.begin(),config.end());return bytes;
};
const auto audio_encoder_type=[&](const Guid& subtype,unsigned rate,unsigned channels,unsigned bytes,unsigned align){
    EncoderAttributes type;
    type[mf::MF_MT_MAJOR_TYPE]=valueguid(mf::MFMediaType_Audio);type[mf::MF_MT_SUBTYPE]=valueguid(subtype);
    type[mf::MF_MT_AUDIO_SAMPLES_PER_SECOND]=value32(rate);type[mf::MF_MT_AUDIO_NUM_CHANNELS]=value32(channels);
    type[mf::MF_MT_AUDIO_AVG_BYTES_PER_SECOND]=value32(bytes);type[mf::MF_MT_AUDIO_BLOCK_ALIGNMENT]=value32(align);
    type[mf::MF_MT_AUDIO_BITS_PER_SAMPLE]=value32(16);type[mf::MF_MT_ALL_SAMPLES_INDEPENDENT]=value32(1);
    return type;
};
// 音訊編碼器的完整輸出型別清單（AAC 依 Windows AAC 編碼器的 44.1／48 kHz、1／2 聲道與四種位元率；WMA 以實際開啟的編碼器取得
// nBlockAlign 與私有資料，開不起來的組合略過）。視訊編碼器只列一個只含子型別的部分型別。
const auto encoder_output_types=[&](const Guid& subtype){
    std::vector<EncoderAttributes> types;
    const auto codec=encoder_codec(subtype);
    if(!codec || !encoder_available(*codec))return types;
    if(*codec==mf::EncoderCodec::Aac){
        for(const unsigned rate:{44100U,48000U})for(const unsigned channels:{1U,2U})for(const unsigned bytes:{12000U,16000U,20000U,24000U}){
            auto type=audio_encoder_type(subtype,rate,channels,bytes,1);
            type[mf::MF_MT_AAC_PAYLOAD_TYPE]=value32(0);type[mf::MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION]=value32(0x29);
            type[mf::MF_MT_USER_DATA]=blob_value(aac_user_data(rate,channels));types.push_back(std::move(type));
        }
    }else if(*codec==mf::EncoderCodec::Wma){
        static constexpr std::array<std::array<unsigned,3>,14> candidates{{{48000,2,192000},{48000,2,160000},{48000,2,128000},{44100,2,192000},
            {44100,2,160000},{44100,2,128000},{44100,2,96000},{44100,2,64000},{44100,2,48000},{44100,1,48000},{44100,1,32000},{32000,2,48000},
            {32000,1,32000},{22050,1,20000}}};
        for(const auto& [rate,channels,bitrate]:candidates){
            try{
                media::AudioEncoder encoder(0x0161,rate,channels,bitrate);
                auto type=audio_encoder_type(subtype,rate,channels,encoder.bitrate()/8U,encoder.block_align());
                type[mf::MF_MT_USER_DATA]=blob_value(encoder.extra());types.push_back(std::move(type));
            }catch(const std::invalid_argument&){}
        }
    }else{
        EncoderAttributes type;type[mf::MF_MT_MAJOR_TYPE]=valueguid(mf::MFMediaType_Video);type[mf::MF_MT_SUBTYPE]=valueguid(subtype);
        types.push_back(std::move(type));
    }
    return types;
};
// 依輸出型別（與可選的輸入型別）建立編碼設定；不支援時回報 MF_E_INVALIDMEDIATYPE。
const auto encoder_settings=[&](const Object& output,const Object* input){
    constexpr auto bad=0xc00d36b4U;
    const auto* subtype=attribute(output,mf::MF_MT_SUBTYPE);require(subtype && subtype->type==72,bad);
    const auto codec=encoder_codec(subtype->id);require(codec.has_value() && encoder_available(*codec),bad);
    mf::EncoderSettings settings;settings.codec=*codec;
    const auto major=[&](const Object& type,const Guid& expected){const auto* value=attribute(type,mf::MF_MT_MAJOR_TYPE);require(!value || (value->type==72 && value->id==expected),bad);};
    if(!mf::encoder_is_video(settings.codec)){
        major(output,mf::MFMediaType_Audio);
        const auto rate=attribute_scalar(output,mf::MF_MT_AUDIO_SAMPLES_PER_SECOND),channels=attribute_scalar(output,mf::MF_MT_AUDIO_NUM_CHANNELS);
        auto bytes=attribute_scalar(output,mf::MF_MT_AUDIO_AVG_BYTES_PER_SECOND);
        if(settings.codec==mf::EncoderCodec::Aac && !bytes)bytes=12000;
        require(rate>=8000 && rate<=48000 && channels>=1 && channels<=2 && bytes && bytes<=UINT32_MAX/8U,bad);
        if(settings.codec==mf::EncoderCodec::Aac){
            require((rate==44100 || rate==48000) && (bytes==12000 || bytes==16000 || bytes==20000 || bytes==24000),bad);
            // Windows AAC 編碼器：payload 0（raw）或 1（ADTS）；profile level 0x29～0x2C、0x2E～0x33。
            if(const auto* payload=attribute(output,mf::MF_MT_AAC_PAYLOAD_TYPE)){require(payload->type==19 && payload->scalar<=1,bad);settings.adts=payload->scalar==1;}
            if(const auto* level=attribute(output,mf::MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION)){
                require(level->type==19 && ((level->scalar>=0x29 && level->scalar<=0x2c) || (level->scalar>=0x2e && level->scalar<=0x33)),bad);
                settings.aac_level=static_cast<unsigned>(level->scalar);
            }
        }
        if(const auto* bits=attribute(output,mf::MF_MT_AUDIO_BITS_PER_SAMPLE))require(bits->type==19 && bits->scalar==16,bad);
        settings.rate=static_cast<unsigned>(rate);settings.channels=static_cast<unsigned>(channels);settings.bitrate=static_cast<unsigned>(bytes*8U);
        if(input){
            major(*input,mf::MFMediaType_Audio);
            const auto* kind=attribute(*input,mf::MF_MT_SUBTYPE);require(kind && kind->type==72 && (kind->id==mf::pcm || kind->id==mf::ieee),bad);
            settings.floating=kind->id==mf::ieee;settings.bits=settings.floating?32U:16U;
            require(attribute_scalar(*input,mf::MF_MT_AUDIO_SAMPLES_PER_SECOND)==rate && attribute_scalar(*input,mf::MF_MT_AUDIO_NUM_CHANNELS)==channels,bad);
            require(attribute_scalar(*input,mf::MF_MT_AUDIO_BITS_PER_SAMPLE,settings.bits)==settings.bits,bad);
            if(const auto* align=attribute(*input,mf::MF_MT_AUDIO_BLOCK_ALIGNMENT))require(align->type==19 && align->scalar==channels*settings.bits/8U,bad);
        }
    }else{
        major(output,mf::MFMediaType_Video);
        const auto extent=attribute_scalar(output,mf::MF_MT_FRAME_SIZE);
        settings.width=static_cast<unsigned>(extent>>32);settings.height=static_cast<unsigned>(extent&0xffffffffU);
        require(settings.width && settings.height && !(settings.width&1U) && !(settings.height&1U) && settings.width<=4096 && settings.height<=4096,bad);
        const auto rate=attribute_scalar(output,mf::MF_MT_FRAME_RATE,(std::uint64_t{30}<<32)|1U);
        settings.numerator=static_cast<unsigned>(rate>>32);settings.denominator=static_cast<unsigned>(rate&0xffffffffU);
        require(settings.numerator && settings.denominator && settings.numerator<=INT32_MAX && settings.denominator<=INT32_MAX,bad);
        const auto bitrate=attribute_scalar(output,mf::MF_MT_AVG_BITRATE);require(bitrate && bitrate<=INT32_MAX,bad);settings.bitrate=static_cast<unsigned>(bitrate);
        if(const auto* mode=attribute(output,mf::MF_MT_INTERLACE_MODE))require(mode->type==19 && mode->scalar==2,bad); // 只支援逐行
        if(settings.codec==mf::EncoderCodec::H264){
            settings.profile=static_cast<unsigned>(attribute_scalar(output,mf::MF_MT_MPEG2_PROFILE,66));
            require(settings.profile==66 || settings.profile==77 || settings.profile==100,bad);
        }
        const auto spacing=attribute_scalar(output,encoder_keyframe_spacing,0);
        settings.key_interval=spacing?static_cast<unsigned>(std::min<std::uint64_t>(spacing,600)):
            std::clamp(2U*settings.numerator/settings.denominator,1U,600U);
        if(input){
            major(*input,mf::MFMediaType_Video);
            const auto* kind=attribute(*input,mf::MF_MT_SUBTYPE);require(kind && kind->type==72 && (kind->id==mf::nv12 || kind->id==mf::iyuv || kind->id==encoder_i420),bad);
            settings.nv12=kind->id==mf::nv12;
            require(attribute_scalar(*input,mf::MF_MT_FRAME_SIZE)==extent,bad);
            if(const auto* mode=attribute(*input,mf::MF_MT_INTERLACE_MODE))require(mode->type==19 && mode->scalar==2,bad);
        }
    }
    return settings;
};
// 編碼器可接受的輸入型別：音訊為同取樣率與聲道的 16 位元 PCM、32 位元浮點；視訊為同大小與幀率的 NV12、IYUV。
const auto encoder_input_type=[&](const mf::EncoderSettings& settings,unsigned index)->std::optional<EncoderAttributes>{
    if(index>1)return std::nullopt;
    EncoderAttributes type;
    if(!mf::encoder_is_video(settings.codec)){
        const unsigned bits=index?32U:16U,align=settings.channels*bits/8U;
        type[mf::MF_MT_MAJOR_TYPE]=valueguid(mf::MFMediaType_Audio);type[mf::MF_MT_SUBTYPE]=valueguid(index?mf::ieee:mf::pcm);
        type[mf::MF_MT_AUDIO_SAMPLES_PER_SECOND]=value32(settings.rate);type[mf::MF_MT_AUDIO_NUM_CHANNELS]=value32(settings.channels);
        type[mf::MF_MT_AUDIO_BITS_PER_SAMPLE]=value32(bits);type[mf::MF_MT_AUDIO_BLOCK_ALIGNMENT]=value32(align);
        type[mf::MF_MT_AUDIO_AVG_BYTES_PER_SECOND]=value32(settings.rate*align);type[mf::MF_MT_ALL_SAMPLES_INDEPENDENT]=value32(1);
    }else{
        type[mf::MF_MT_MAJOR_TYPE]=valueguid(mf::MFMediaType_Video);type[mf::MF_MT_SUBTYPE]=valueguid(index?mf::iyuv:mf::nv12);
        type[mf::MF_MT_FRAME_SIZE]=value64((std::uint64_t{settings.width}<<32)|settings.height);
        type[mf::MF_MT_FRAME_RATE]=value64((std::uint64_t{settings.numerator}<<32)|settings.denominator);
        type[mf::MF_MT_INTERLACE_MODE]=value32(2);type[mf::MF_MT_DEFAULT_STRIDE]=value32(settings.width);
        type[mf::MF_MT_ALL_SAMPLES_INDEPENDENT]=value32(1);type[mf::MF_MT_FIXED_SIZE_SAMPLES]=value32(1);
        type[mf::MF_MT_SAMPLE_SIZE]=value32(settings.width*settings.height*3U/2U);
    }
    return type;
};
// 補齊輸出型別：保留呼叫端設定的屬性，加上編碼器決定的區塊大小、實際位元率與私有資料（H.264 的序列標頭在第一個關鍵畫格後補上）。
const auto encoder_completed_type=[&](const Object& output,const mf::MediaEncoder& encoder){
    EncoderAttributes type=output.attributes;
    const auto& settings=encoder.settings();
    if(!mf::encoder_is_video(settings.codec)){
        type[mf::MF_MT_AUDIO_BLOCK_ALIGNMENT]=value32(encoder.block_align());type[mf::MF_MT_AUDIO_BITS_PER_SAMPLE]=value32(16);
        type[mf::MF_MT_AUDIO_AVG_BYTES_PER_SECOND]=value32(settings.bitrate/8U);type[mf::MF_MT_ALL_SAMPLES_INDEPENDENT]=value32(1);
        if(settings.codec==mf::EncoderCodec::Aac){
            type[mf::MF_MT_AAC_PAYLOAD_TYPE]=value32(settings.adts?1:0);type[mf::MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION]=value32(settings.aac_level);
            type[mf::MF_MT_USER_DATA]=blob_value(aac_user_data(settings.rate,settings.channels,settings.adts?1:0,settings.aac_level));
        }else type[mf::MF_MT_USER_DATA]=blob_value(encoder.private_data());
    }else{
        type[mf::MF_MT_INTERLACE_MODE]=value32(2);type[mf::MF_MT_FRAME_RATE]=value64((std::uint64_t{settings.numerator}<<32)|settings.denominator);
        type[mf::MF_MT_ALL_SAMPLES_INDEPENDENT]=value32(0);
        if(!encoder.private_data().empty())
            type[settings.codec==mf::EncoderCodec::H264?mf::MF_MT_MPEG_SEQUENCE_HEADER:mf::MF_MT_USER_DATA]=blob_value(encoder.private_data());
    }
    return type;
};
const auto make_encoder_type=[&](const EncoderAttributes& attributes){
    const auto p=make(mf::MediaType);
    try{auto type=object(p,mf::MediaType);for(const auto& [key,value]:attributes)set(*type,key,value);}catch(...){release(p);throw;}
    return p;
};
