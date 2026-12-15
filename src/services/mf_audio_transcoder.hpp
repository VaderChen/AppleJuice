#pragma once
#include <cstdint>
#include <span>
#include <stdexcept>
#include <iterator>
#include <utility>
#include <vector>
#ifdef __APPLE__
#include <AudioToolbox/AudioToolbox.h>
#endif

namespace x64arm::mf {
// 由 sink 要求的 PCM 決定輸出；AAC 解碼、重取樣與聲道對應都交給宿主 AudioConverter，保留立體聲資料。
struct AudioInput {bool aac{};std::vector<std::uint8_t> config;unsigned rate{},channels{},bits{},align{};bool floating{};};
struct AudioOutput {
    unsigned rate{},channels{},bits{16};bool floating{};
    unsigned frame_bytes()const{return channels*(bits/8U);}
    bool operator==(const AudioOutput&)const=default;
};
class AudioTranscoder {
public:
#ifdef __APPLE__
    AudioTranscoder(const AudioInput& input,const AudioOutput& output):input_(input),output_(output){
        if(!output.rate || !output.channels || !output.frame_bytes())throw std::invalid_argument("音訊輸出格式無效");
        AudioStreamBasicDescription source{},target{};
        target.mSampleRate=output.rate;target.mFormatID=kAudioFormatLinearPCM;target.mChannelsPerFrame=output.channels;target.mBitsPerChannel=output.bits;target.mFramesPerPacket=1;
        target.mBytesPerFrame=target.mBytesPerPacket=output.frame_bytes();target.mFormatFlags=kAudioFormatFlagIsPacked|(output.floating?kAudioFormatFlagIsFloat:output.bits>8?kAudioFormatFlagIsSignedInteger:0);
        std::vector<std::uint8_t> cookie;
        if(input.aac){
            if(input.config.empty())throw std::invalid_argument("AAC 缺少 AudioSpecificConfig");
            cookie=esds_cookie(input.config);source.mFormatID=kAudioFormatMPEG4AAC;source.mSampleRate=input.rate;source.mChannelsPerFrame=input.channels;source.mFramesPerPacket=1024;
            UInt32 size=sizeof(source);
            if(AudioFormatGetProperty(kAudioFormatProperty_FormatInfo,static_cast<UInt32>(cookie.size()),cookie.data(),&size,&source)!=noErr)throw std::runtime_error("AAC 設定無法解析");
        }else{
            source.mSampleRate=input.rate;source.mFormatID=kAudioFormatLinearPCM;source.mChannelsPerFrame=input.channels;source.mBitsPerChannel=input.bits;source.mFramesPerPacket=1;
            source.mBytesPerFrame=source.mBytesPerPacket=input.align;source.mFormatFlags=kAudioFormatFlagIsPacked|(input.floating?kAudioFormatFlagIsFloat:input.bits>8?kAudioFormatFlagIsSignedInteger:0);
        }
        if(AudioConverterNew(&source,&target,&converter_)!=noErr)throw std::runtime_error("無法建立音訊轉換器");
        if(!cookie.empty() && AudioConverterSetProperty(converter_,kAudioConverterDecompressionMagicCookie,static_cast<UInt32>(cookie.size()),cookie.data())!=noErr){AudioConverterDispose(converter_);converter_=nullptr;throw std::runtime_error("無法套用 AAC 設定");}
    }
    ~AudioTranscoder(){if(converter_)AudioConverterDispose(converter_);}
    AudioTranscoder(const AudioTranscoder&)=delete;
    AudioTranscoder& operator=(const AudioTranscoder&)=delete;
    std::vector<std::uint8_t> push(std::span<const std::uint8_t> packet){pending_.assign(packet.begin(),packet.end());retained_.clear();return pull();}
    std::vector<std::uint8_t> drain(){pending_.clear();retained_.clear();draining_=true;auto bytes=pull();draining_=false;return bytes;}
    void reset(){pending_.clear();retained_.clear();draining_=false;if(converter_ && AudioConverterReset(converter_)!=noErr)throw std::runtime_error("音訊轉換器重設失敗");}
private:
    static constexpr OSStatus more_input=1;
    static std::vector<std::uint8_t> esds_cookie(std::span<const std::uint8_t> config){
        const auto size=static_cast<unsigned>(config.size());std::vector<std::uint8_t> bytes;
        const auto tag=[&](std::uint8_t id,unsigned length){bytes.push_back(id);for(int shift=21;shift>0;shift-=7)bytes.push_back(static_cast<std::uint8_t>(((length>>shift)&0x7fU)|0x80U));bytes.push_back(static_cast<std::uint8_t>(length&0x7fU));};
        tag(3,3+5+13+5+size);bytes.insert(bytes.end(),{0,0,0});
        tag(4,13+5+size);bytes.insert(bytes.end(),{0x40,0x15,0,0,0,0,0,0,0,0,0,0,0});
        tag(5,size);bytes.insert(bytes.end(),config.begin(),config.end());return bytes;
    }
    static OSStatus supply(AudioConverterRef,UInt32* count,AudioBufferList* buffers,AudioStreamPacketDescription** packets,void* opaque){
        auto& self=*static_cast<AudioTranscoder*>(opaque);
        buffers->mNumberBuffers=1;buffers->mBuffers[0].mNumberChannels=self.input_.channels;
        if(self.pending_.empty()){*count=0;buffers->mBuffers[0].mData=nullptr;buffers->mBuffers[0].mDataByteSize=0;return self.draining_?noErr:more_input;}
        // 回呼傳回的資料須存活到下一次回呼。
        self.retained_=std::exchange(self.pending_,{});buffers->mBuffers[0].mData=self.retained_.data();buffers->mBuffers[0].mDataByteSize=static_cast<UInt32>(self.retained_.size());
        if(self.input_.aac){
            *count=1;self.description_={0,0,static_cast<UInt32>(self.retained_.size())};if(packets)*packets=&self.description_;
        }else *count=static_cast<UInt32>(self.retained_.size()/self.input_.align);
        return noErr;
    }
    std::vector<std::uint8_t> pull(){
        std::vector<std::uint8_t> result,chunk(8192U*output_.frame_bytes());
        for(;;){
            UInt32 frames=8192;AudioBufferList list{};list.mNumberBuffers=1;list.mBuffers[0].mNumberChannels=output_.channels;list.mBuffers[0].mData=chunk.data();list.mBuffers[0].mDataByteSize=static_cast<UInt32>(chunk.size());
            const auto status=AudioConverterFillComplexBuffer(converter_,supply,this,&frames,&list,nullptr);
            if(status!=noErr && status!=more_input)throw std::runtime_error("音訊轉換失敗");
            result.insert(result.end(),chunk.begin(),chunk.begin()+static_cast<std::ptrdiff_t>(frames*output_.frame_bytes()));
            if(status==more_input || !frames)return result;
        }
    }
    AudioInput input_;AudioOutput output_;AudioConverterRef converter_{};
    std::vector<std::uint8_t> pending_,retained_;AudioStreamPacketDescription description_{};bool draining_{};
#else
    AudioTranscoder(const AudioInput&,const AudioOutput&){throw std::runtime_error("此平台沒有音訊轉換器");}
    std::vector<std::uint8_t> push(std::span<const std::uint8_t>){return {};}
    std::vector<std::uint8_t> drain(){return {};}
    void reset(){}
#endif
};

// PCM → AAC-LC 原始框（每框 1024 個樣本），由 AudioToolbox 的 AAC 編碼器產生（系統可用硬體編碼器時自行選用）。
// 時間依送入的第一個樣本時間加上已輸出的框數計算，單位 100 ns。
struct AacPacket {std::vector<std::uint8_t> bytes;std::int64_t time{},duration{};};
class AacEncoder {
public:
    static constexpr unsigned frame_samples=1024;
    // AudioSpecificConfig（AAC-LC、取樣率索引、聲道設定）；不支援的取樣率回傳空陣列。
    static std::vector<std::uint8_t> specific_config(unsigned rate,unsigned channels){
        static constexpr unsigned rates[]{96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350};
        for(unsigned index=0;index<std::size(rates);++index)if(rates[index]==rate && channels>=1 && channels<=7){
            const unsigned bits=(2U<<11)|(index<<7)|(channels<<3);
            return {static_cast<std::uint8_t>(bits>>8),static_cast<std::uint8_t>(bits)};
        }
        return {};
    }
#ifdef __APPLE__
    AacEncoder(unsigned rate,unsigned channels,unsigned bitrate,unsigned bits,bool floating):rate_(rate),channels_(channels),align_(channels*(bits/8U)){
        if(specific_config(rate,channels).empty() || channels>2 || !(floating?bits==32:(bits==16)) || !bitrate)throw std::invalid_argument("AAC 編碼參數無效");
        AudioStreamBasicDescription source{},target{};
        source.mSampleRate=rate;source.mFormatID=kAudioFormatLinearPCM;source.mChannelsPerFrame=channels;source.mBitsPerChannel=bits;source.mFramesPerPacket=1;
        source.mBytesPerFrame=source.mBytesPerPacket=align_;source.mFormatFlags=kAudioFormatFlagIsPacked|(floating?kAudioFormatFlagIsFloat:kAudioFormatFlagIsSignedInteger);
        target.mSampleRate=rate;target.mFormatID=kAudioFormatMPEG4AAC;target.mChannelsPerFrame=channels;target.mFramesPerPacket=frame_samples;
        if(AudioConverterNew(&source,&target,&converter_)!=noErr)throw std::invalid_argument("無法建立 AAC 編碼器");
        UInt32 value=bitrate;
        if(AudioConverterSetProperty(converter_,kAudioConverterEncodeBitRate,sizeof(value),&value)!=noErr){AudioConverterDispose(converter_);converter_=nullptr;throw std::invalid_argument("AAC 位元率不受支援");}
        UInt32 size=sizeof(value);
        if(AudioConverterGetProperty(converter_,kAudioConverterPropertyMaximumOutputPacketSize,&size,&value)!=noErr || !value)value=6144U*channels;
        max_packet_=value;
    }
    ~AacEncoder(){if(converter_)AudioConverterDispose(converter_);}
    AacEncoder(const AacEncoder&)=delete;
    AacEncoder& operator=(const AacEncoder&)=delete;
    std::vector<AacPacket> encode(std::span<const std::uint8_t> samples,std::int64_t start){
        if(samples.size()%align_)throw std::invalid_argument("PCM 資料不是完整的樣本框");
        if(!started_){origin_=start==INT64_MIN?0:start;started_=true;}
        pending_.insert(pending_.end(),samples.begin(),samples.end());
        return pull();
    }
    std::vector<AacPacket> drain(){
        if(!started_)return {};
        draining_=true;auto packets=pull();draining_=false;reset();return packets;
    }
    void flush(){reset();}
private:
    static constexpr OSStatus more_input=1;
    void reset(){
        pending_.clear();retained_.clear();produced_=0;started_=false;
        if(AudioConverterReset(converter_)!=noErr)throw std::runtime_error("AAC 編碼器重設失敗");
    }
    static OSStatus supply(AudioConverterRef,UInt32* count,AudioBufferList* buffers,AudioStreamPacketDescription**,void* opaque){
        auto& self=*static_cast<AacEncoder*>(opaque);
        buffers->mNumberBuffers=1;buffers->mBuffers[0].mNumberChannels=self.channels_;
        if(self.pending_.empty()){*count=0;buffers->mBuffers[0].mData=nullptr;buffers->mBuffers[0].mDataByteSize=0;return self.draining_?noErr:more_input;}
        // 回呼傳回的資料須存活到下一次回呼。
        self.retained_=std::exchange(self.pending_,{});
        buffers->mBuffers[0].mData=self.retained_.data();buffers->mBuffers[0].mDataByteSize=static_cast<UInt32>(self.retained_.size());
        *count=static_cast<UInt32>(self.retained_.size()/self.align_);
        return noErr;
    }
    std::vector<AacPacket> pull(){
        std::vector<AacPacket> result;
        constexpr UInt32 batch=16;
        std::vector<std::uint8_t> chunk(std::size_t{max_packet_}*batch);
        std::vector<AudioStreamPacketDescription> descriptions(batch);
        const auto step=static_cast<std::int64_t>(frame_samples)*10000000/static_cast<std::int64_t>(rate_);
        for(;;){
            UInt32 packets=batch;AudioBufferList list{};list.mNumberBuffers=1;list.mBuffers[0].mNumberChannels=channels_;
            list.mBuffers[0].mData=chunk.data();list.mBuffers[0].mDataByteSize=static_cast<UInt32>(chunk.size());
            const auto status=AudioConverterFillComplexBuffer(converter_,supply,this,&packets,&list,descriptions.data());
            if(status!=noErr && status!=more_input)throw std::runtime_error("AAC 編碼失敗");
            for(UInt32 n=0;n<packets;++n){
                const auto& d=descriptions[n];
                if(d.mStartOffset+d.mDataByteSize>list.mBuffers[0].mDataByteSize)throw std::runtime_error("AAC 封包超出輸出範圍");
                AacPacket packet;packet.bytes.assign(chunk.begin()+static_cast<std::ptrdiff_t>(d.mStartOffset),chunk.begin()+static_cast<std::ptrdiff_t>(d.mStartOffset+d.mDataByteSize));
                packet.time=origin_+static_cast<std::int64_t>(static_cast<__int128>(produced_)*frame_samples*10000000/rate_);packet.duration=step;
                ++produced_;result.push_back(std::move(packet));
            }
            if(status==more_input || !packets)return result;
        }
    }
    unsigned rate_{},channels_{},align_{};UInt32 max_packet_{};
    AudioConverterRef converter_{};
    std::vector<std::uint8_t> pending_,retained_;
    std::int64_t origin_{};std::uint64_t produced_{};bool started_{},draining_{};
#else
    AacEncoder(unsigned,unsigned,unsigned,unsigned,bool){throw std::invalid_argument("此平台沒有 AAC 編碼器");}
    std::vector<AacPacket> encode(std::span<const std::uint8_t>,std::int64_t){return {};}
    std::vector<AacPacket> drain(){return {};}
    void flush(){}
#endif
};
}
