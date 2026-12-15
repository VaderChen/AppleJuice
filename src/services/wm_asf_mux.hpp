#pragma once
#include "wm_asf_write.hpp"
#include <map>
#include <optional>

namespace x64arm::wm {
// ASF 多工器（WMCreateWriter）與檔案接收端的索引：固定大小的資料封包（每個封包可含多個 payload，媒體物件可跨封包切段）、
// Data Object 開頭、Header Object，以及由封包內容建立的 Simple Index。只處理資料，不含檔案 I/O 與客體 ABI；壓縮由呼叫端負責
// （本引擎沒有 Windows Media 編碼器，寫入原樣的樣本）。
// 時間：API 的樣本時間為不含 Preroll 的 100 奈秒；payload 的呈現時間（Replicated Data）為含 Preroll 的毫秒；封包送出時間為不含
// Preroll 的毫秒並保持遞增（本引擎讀取器沒有索引時以送出時間二分搜尋定位）。結構或數值超出容器欄位時以 std::invalid_argument 回報。
// 標頭（Header Object 接續 Data Object 開頭 50 位元組，即接收端 OnHeader 收到的內容）在開始寫入與結束時各產生一次，兩者大小相同
// （只有數值欄位不同），接收端可以原地改寫：開始時設定 Broadcast 旗標、封包數與長度為 0（未完成的檔案仍可依實際長度讀取），
// 結束時填入實際值並改設 Seekable。
struct MuxStream {
    std::uint16_t number{};Id type{};std::vector<std::uint8_t> specific; // ASF 串流類型 GUID 與 Type-Specific Data
    bool video{};std::uint32_t bitrate{},buffer_window{};std::uint64_t frame_time{};
    std::u16string name,language;bool reliable{};
};
// 標頭的描述內容（寫入器的 IWMHeaderInfo）：屬性、標記、腳本、編解碼器清單與互斥群組。
struct MuxContent {
    std::vector<Attribute> attributes;std::vector<Marker> markers;std::vector<Script> scripts;std::vector<Codec> codecs;std::vector<Exclusion> exclusions;
    std::vector<GroupExclusion> groups;
};
namespace mux_detail {
using namespace write_detail;
constexpr Id no_error_correction=id(0x20fb5700,0x5b55,0x11cf,{0xa8,0xfd,0x00,0x80,0x5f,0x5c,0x44,0x2b});
constexpr Id mutex_bitrate_type=id(0xd6e22a01,0x35da,0x11d1,{0x90,0x34,0x00,0xa0,0xc9,0x03,0x49,0xbe});
constexpr std::size_t packet_header=14,payload_header=17; // 封包標頭（含 Error Correction 與多重 payload 旗標）、每個 payload 的欄位
constexpr std::uint64_t index_interval=10000000U;          // Simple Index 的間隔：1 秒
inline std::vector<std::uint8_t> exclusion_bytes(const Id& kind,const Exclusion& e){
    std::vector<std::uint8_t> body;put_id(body,e.type);put(body,word_size(e.streams.size()),2);for(const auto n:e.streams)put(body,n,2);
    return object(kind,body);
}
// Header Object 中第一個指定類型物件的位置（物件標頭起點）；沒有時回空值。
inline std::optional<std::size_t> find_object(std::span<const std::uint8_t> header,const Id& type){
    if(header.size()<30)return std::nullopt;
    const auto size=std::min<std::uint64_t>(le(header,16,8),header.size());
    for(std::size_t at=30;size>=at+24;){
        const auto object_size=le(header,at+16,8);if(object_size<24 || object_size>size-at)return std::nullopt;
        if(is(header,at,type))return at;
        at+=static_cast<std::size_t>(object_size);
    }
    return std::nullopt;
}
}
// 串流語言 → Language List（依串流順序、不重複；沒有語言的串流不加入）。寫入器的 IWMHeaderInfo 以相同清單解讀屬性的語言索引。
inline std::vector<std::u16string> mux_languages(std::span<const MuxStream> streams){
    std::vector<std::u16string> out;
    for(const auto& s:streams)if(!s.language.empty() && std::find(out.begin(),out.end(),s.language)==out.end())out.push_back(s.language);
    return out;
}
class AsfMuxer {
public:
    // packet_size：64～65535 位元組；preroll：毫秒；creation：FILETIME。
    AsfMuxer(std::vector<MuxStream> streams,std::uint32_t packet_size,std::uint64_t preroll,const Id& file_id,std::uint64_t creation)
        :streams_(std::move(streams)),packet_size_(packet_size),preroll_(preroll),file_id_(file_id),creation_(creation){
        if(packet_size_<64 || packet_size_>0xffff)header_detail::bad("ASF 封包大小無效");
        if(preroll_>UINT32_MAX)header_detail::bad("ASF Preroll 超出範圍");
        if(streams_.empty() || streams_.size()>127)header_detail::bad("ASF 串流數無效");
        for(const auto& s:streams_)if(!s.number || s.number>127)header_detail::bad("ASF 串流編號無效");
    }
    const MuxStream* find(std::uint16_t number)const{for(const auto& s:streams_)if(s.number==number)return &s;return nullptr;}
    std::span<const MuxStream> streams()const{return streams_;}
    std::uint32_t packet_size()const{return packet_size_;}
    std::uint64_t packets()const{return packets_;}
    std::uint64_t preroll()const{return preroll_;}
    // 已寫入內容的呈現結尾（不含 Preroll 的 100 奈秒）。
    std::uint64_t written_end()const{const auto p=preroll_*10000U;return play_end_>p?play_end_-p:0;}
    // 一個媒體物件（樣本）：time／duration 為不含 Preroll 的 100 奈秒；完成的封包附加到 out。失敗時不改變狀態。
    void write(std::uint16_t number,std::uint64_t time,std::uint64_t duration,bool key,std::span<const std::uint8_t> data,std::vector<std::vector<std::uint8_t>>& out){
        using namespace mux_detail;
        if(!find(number))header_detail::bad("ASF 串流不存在");
        if(data.size()>UINT32_MAX)header_detail::bad("ASF 媒體物件過大");
        const auto preroll=preroll_*10000U;
        if(time>UINT64_MAX-preroll)header_detail::bad("ASF 樣本時間超出範圍");
        const auto presentation=time+preroll;const auto milliseconds=presentation/10000U;if(milliseconds>UINT32_MAX)header_detail::bad("ASF 樣本時間超出範圍");
        const auto send=static_cast<std::uint32_t>(std::min<std::uint64_t>(time/10000U,UINT32_MAX));
        const auto object=objects_[number]++;
        std::size_t offset=0;bool wrote=false;
        // 空的媒體物件同樣寫出一個長度 0 的 payload。開新封包後一定放得下至少一個 payload（封包至少 64 位元組）。
        while(!wrote || offset<data.size()){
            if(current_.empty())start(send);
            if(payloads_==63 || current_.size()+payload_header+(data.empty()?0U:1U)>packet_size_){close(out);continue;}
            const auto room=packet_size_-current_.size()-payload_header;
            const auto length=std::min<std::size_t>({room,data.size()-offset,std::size_t{0xffff}});
            current_.push_back(static_cast<std::uint8_t>((number&0x7fU)|(key?0x80U:0U)));current_.push_back(object);
            put(current_,offset,4);current_.push_back(8);put(current_,data.size(),4);put(current_,milliseconds,4);put(current_,length,2);
            current_.insert(current_.end(),data.begin()+static_cast<std::ptrdiff_t>(offset),data.begin()+static_cast<std::ptrdiff_t>(offset+length));
            ++payloads_;offset+=length;wrote=true;
        }
        const auto end=duration>UINT64_MAX-presentation?UINT64_MAX:presentation+duration;play_end_=std::max(play_end_,end);
        auto& largest=max_object_[number];largest=std::max<std::uint32_t>(largest,static_cast<std::uint32_t>(data.size()));
        if(key)keyed_[number]=true;
    }
    // 結束目前的封包（EndWriting）：剩餘空間補 0。
    void close(std::vector<std::vector<std::uint8_t>>& out){
        if(current_.empty())return;
        const auto padding=packet_size_-current_.size();
        current_[0]=0x82;current_[1]=0;current_[2]=0;   // Error Correction：2 位元組、型別 0
        current_[3]=0x11;                                // 多重 payload、Padding Length 為 WORD、沒有 Packet Length 與 Sequence
        current_[4]=0x5d;                                // Replicated Data 長度 BYTE、Offset DWORD、Media Object Number BYTE、Stream Number BYTE
        for(unsigned n=0;n<2;++n)current_[5+n]=static_cast<std::uint8_t>(padding>>(n*8));
        for(unsigned n=0;n<4;++n)current_[7+n]=static_cast<std::uint8_t>(send_>>(n*8));
        current_[11]=current_[12]=0;                     // Duration
        current_[13]=static_cast<std::uint8_t>(0x80U|payloads_); // payload 長度為 WORD
        current_.resize(packet_size_,0);out.push_back(std::move(current_));current_.clear();++packets_;
    }
    // Header Object 接續 Data Object 開頭。final 時填入封包數、長度、檔案大小（標頭＋資料＋index_size）與最大位元率。
    std::vector<std::uint8_t> header(const MuxContent& content,bool final,std::uint64_t index_size)const{
        using namespace mux_detail;
        const auto languages=mux_languages(streams_);
        const auto language_of=[&](const std::u16string& language)->std::uint16_t{
            const auto found=std::find(languages.begin(),languages.end(),language);return found==languages.end()?0:static_cast<std::uint16_t>(found-languages.begin());};
        std::vector<std::vector<std::uint8_t>> objects;
        std::uint64_t declared=0;for(const auto& s:streams_)declared+=s.bitrate;
        const auto send_duration=static_cast<std::uint64_t>(last_send_)*10000U;
        const auto data_size=50U+packets_*packet_size_;
        std::uint64_t max_bitrate=declared;
        if(!max_bitrate && final && last_send_)max_bitrate=data_size*8U*1000U/last_send_;
        {
            // File Properties（檔案大小在最後填入）。
            std::vector<std::uint8_t> body;put_id(body,file_id_);put(body,0,8);put(body,creation_,8);put(body,final?packets_:0U,8);
            put(body,final?play_end_:0U,8);put(body,final?send_duration:0U,8);put(body,preroll_,8);put(body,final?(seekable()?2U:0U):1U,4); // Seekable（每條視訊串流都有關鍵畫面＝都有索引）／Broadcast
            put(body,packet_size_,4);put(body,packet_size_,4);put(body,std::min<std::uint64_t>(max_bitrate,UINT32_MAX),4);
            objects.push_back(object(file_properties,body));
        }
        for(const auto& s:streams_){
            std::vector<std::uint8_t> body;put_id(body,s.type);put_id(body,no_error_correction);put(body,0,8);
            if(s.specific.size()>UINT32_MAX)header_detail::bad("ASF Type-Specific Data 過長");
            put(body,s.specific.size(),4);put(body,0,4);put(body,s.number,2);put(body,0,4);put_bytes(body,s.specific);
            objects.push_back(object(stream_properties,body));
        }
        const auto place=places(content.attributes);
        {
            // Header Extension：Extended Stream Properties、Language List、Metadata／Metadata Library、非位元率的互斥群組。
            std::vector<std::uint8_t> inner;
            for(const auto& s:streams_){
                std::vector<std::uint8_t> body;put(body,0,8);put(body,0,8);
                put(body,s.bitrate,4);put(body,s.buffer_window,4);put(body,s.buffer_window,4);put(body,s.bitrate,4);put(body,s.buffer_window,4);put(body,s.buffer_window,4);
                const auto found=max_object_.find(s.number);put(body,final && found!=max_object_.end()?found->second:0U,4);
                put(body,(s.reliable?1U:0U)|2U,4);put(body,s.number,2);put(body,language_of(s.language),2);put(body,s.frame_time,8);
                put(body,s.name.empty()?0U:1U,2);put(body,0,2); // 名稱數、payload 延伸系統數（不寫入資料單元延伸）
                if(!s.name.empty()){const auto name=utf16(s.name);put(body,0,2);put(body,word_size(name.size()),2);put_bytes(body,name);}
                put_bytes(inner,object(extended_stream_properties,body));
            }
            if(!languages.empty()){
                std::vector<std::uint8_t> body;put(body,word_size(languages.size()),2);
                for(const auto& language:languages){const auto text=utf16(language);if(text.size()>0xff)header_detail::bad("ASF 語言字串過長");body.push_back(static_cast<std::uint8_t>(text.size()));put_bytes(body,text);}
                put_bytes(inner,object(header_detail::language_list,body));
            }
            put_bytes(inner,metadata_object_bytes(content.attributes,place,false));put_bytes(inner,metadata_object_bytes(content.attributes,place,true));
            for(const auto& e:content.exclusions)if(e.type!=mutex_bitrate_type)put_bytes(inner,exclusion_bytes(header_detail::advanced_mutual_exclusion,e));
            for(const auto& g:content.groups){
                std::vector<std::uint8_t> body;put_id(body,g.type);put(body,word_size(g.records.size()),2);
                for(const auto& record:g.records){put(body,word_size(record.size()),2);for(const auto n:record)put(body,n,2);}
                put_bytes(inner,object(header_detail::group_mutual_exclusion,body));
            }
            if(inner.size()>UINT32_MAX)header_detail::bad("ASF Header Extension 過長");
            std::vector<std::uint8_t> body;put_id(body,header_extension_reserved);put(body,6,2);put(body,inner.size(),4);put_bytes(body,inner);
            objects.push_back(object(header_extension,body));
        }
        for(const auto& e:content.exclusions)if(e.type==mutex_bitrate_type)objects.push_back(exclusion_bytes(header_detail::bitrate_mutual_exclusion,e));
        if(auto bytes=description_object(content.attributes,place);!bytes.empty())objects.push_back(std::move(bytes));
        if(auto bytes=extended_object(content.attributes,place);!bytes.empty())objects.push_back(std::move(bytes));
        {
            std::vector<std::uint8_t> body;put(body,word_size(streams_.size()),2);
            for(const auto& s:streams_){put(body,s.number,2);put(body,s.bitrate,4);}
            objects.push_back(object(stream_bitrate_properties,body));
        }
        Header extra;extra.preroll=preroll_;extra.markers=content.markers;extra.scripts=content.scripts;extra.codecs=content.codecs;
        if(auto bytes=codec_bytes(extra);!bytes.empty())objects.push_back(std::move(bytes));
        if(auto bytes=script_bytes(extra);!bytes.empty())objects.push_back(std::move(bytes));
        if(auto bytes=marker_bytes(extra);!bytes.empty())objects.push_back(std::move(bytes));
        std::size_t size=30;for(const auto& o:objects)size+=o.size();
        std::vector<std::uint8_t> out;out.reserve(size+50);put_id(out,header_object);put(out,size,8);put(out,objects.size(),4);out.push_back(1);out.push_back(2);
        for(const auto& o:objects)put_bytes(out,o);
        if(final){
            if(data_size>UINT64_MAX-size || index_size>UINT64_MAX-size-data_size)header_detail::bad("ASF 檔案大小溢位");
            patch_file_size(out,size+data_size+index_size);
        }
        // Data Object 開頭：開始寫入時大小與封包數為 0（讀取端以實際長度為準）。
        put_id(out,mf::asf_detail::data_object);put(out,final?data_size:0U,8);put_id(out,file_id_);put(out,final?packets_:0U,8);out.push_back(1);out.push_back(1);
        return out;
    }
private:
    bool seekable()const{return std::all_of(streams_.begin(),streams_.end(),[&](const MuxStream& s){return !s.video || keyed_.count(s.number);});}
    void start(std::uint32_t send){current_.assign(mux_detail::packet_header,0);payloads_=0;send_=std::max(last_send_,send);last_send_=send_;}
    std::vector<MuxStream> streams_;std::uint32_t packet_size_;std::uint64_t preroll_;Id file_id_;std::uint64_t creation_;
    std::vector<std::uint8_t> current_;unsigned payloads_{};std::uint32_t send_{},last_send_{};
    std::uint64_t packets_{},play_end_{};
    std::map<std::uint16_t,std::uint8_t> objects_;std::map<std::uint16_t,std::uint32_t> max_object_;std::map<std::uint16_t,bool> keyed_;
};
// 接收端收到的標頭只有 Header Object 時補上 Data Object 開頭（大小與封包數 0，File ID 取自 File Properties）；已有 Data Object 開頭
// 時去掉其後多餘的位元組。結構不符時以 std::invalid_argument 回報。
inline void ensure_data_prefix(std::vector<std::uint8_t>& header){
    using namespace mux_detail;
    if(header.size()<30 || !is(header,0,header_object))header_detail::bad("ASF Header Object 無效");
    const auto size=le(header,16,8);if(size<30 || size>header.size())header_detail::bad("ASF Header Object 大小無效");
    if(header.size()-size>=50 && is(header,static_cast<std::size_t>(size),mf::asf_detail::data_object)){header.resize(static_cast<std::size_t>(size)+50);return;}
    if(header.size()!=size)header_detail::bad("ASF 標頭之後的內容無效");
    const auto file=find_object(header,file_properties);if(!file || le(header,*file+16,8)<24+80)header_detail::bad("ASF 缺少 File Properties");
    Id file_id{};std::copy_n(header.begin()+static_cast<std::ptrdiff_t>(*file+24),16,file_id.begin());
    put_id(header,mf::asf_detail::data_object);put(header,0,8);put_id(header,file_id);put(header,0,8);header.push_back(1);header.push_back(1);
}
// 檔案接收端的收尾：由 OnHeader 收到的標頭與 OnDataUnit 收到的封包建立各視訊串流的 Simple Index（間隔 1 秒，每個項目指向不晚於
// 該時間的最後一個關鍵畫面開始的封包與它跨越的封包數），並在結束時修正標頭的數值欄位。標頭必須含 File Properties；封包解析失敗
// 只略過該封包的索引資訊。
class AsfIndexer {
public:
    // 標頭（可接續 Data Object 開頭）：取得 File ID、Preroll、封包大小與視訊串流。
    void header(std::span<const std::uint8_t> bytes){
        using namespace mux_detail;
        const auto file=find_object(bytes,file_properties);if(!file || le(bytes,*file+16,8)<24+80)header_detail::bad("ASF 缺少 File Properties");
        std::copy_n(bytes.begin()+static_cast<std::ptrdiff_t>(*file+24),16,file_id_.begin());
        preroll_=le(bytes,*file+24+56,8);packet_size_=le32(bytes,*file+24+68);
        video_.clear();intervals_.clear();
        const auto size=std::min<std::uint64_t>(le(bytes,16,8),bytes.size());
        for(std::size_t at=30;size>=at+24;){
            const auto object_size=le(bytes,at+16,8);if(object_size<24 || object_size>size-at)break;
            if(is(bytes,at,stream_properties) && object_size>=24+54 && is(bytes,at+24,mf::asf_detail::video_media))video_.push_back(static_cast<std::uint16_t>(le(bytes,at+24+48,2)&0x7fU));
            at+=static_cast<std::size_t>(object_size);
        }
    }
    // 一個資料單元（Data Object 中第 packets() 個封包）。
    void packet(std::span<const std::uint8_t> bytes){
        const auto index=packets_++;
        try{
            mf::asf_detail::each_payload(bytes,[&](const mf::asf_detail::Payload& p){
                if(p.sized)play_end_=std::max<std::uint64_t>(play_end_,static_cast<std::uint64_t>(p.time)*10000U);
                if(std::find(video_.begin(),video_.end(),p.stream)==video_.end())return;
                auto& keys=keys_[p.stream];
                // 關鍵畫面從 offset 0 的片段開始，同一媒體物件的後續片段延伸它跨越的封包；同串流出現新的媒體物件（offset 0）或物件
                // 已完整時結束（Media Object Number 只有 1 位元組，會重複）。
                const bool complete=p.whole || std::uint64_t{p.offset}+p.data.size()>=p.size;
                if(!p.offset){
                    if(!keys.empty())keys.back().open=false;
                    if(p.key)keys.push_back({static_cast<std::uint64_t>(p.time)*10000U,index,index,p.object,!complete});
                    return;
                }
                if(!keys.empty() && keys.back().open && keys.back().object==p.object){keys.back().last=index;if(complete)keys.back().open=false;}
            });
        }catch(const std::invalid_argument&){}
    }
    std::uint64_t packets()const{return packets_;}
    // 建立 Simple Index 的視訊串流（標頭中的順序，index() 的物件依此排列）與 Preroll（毫秒）。
    const std::vector<std::uint16_t>& video_streams()const{return video_;}
    std::uint64_t preroll()const{return preroll_;}
    // 改設建立索引的串流與各自的間隔（100 奈秒，0 為預設 1 秒），依給定順序輸出；須在 header() 之後、packet() 之前設定。
    // 音訊等非視訊串流也可建立：其 payload 的關鍵畫面旗標即索引點。
    void configure(const std::vector<std::pair<std::uint16_t,std::uint64_t>>& streams){
        video_.clear();intervals_.clear();
        for(const auto& [number,interval]:streams){video_.push_back(number);if(interval)intervals_[number]=interval;}
    }
    // Simple Index 物件（每個視訊串流一個，依標頭中的順序）；play_duration 為含 Preroll 的播放長度（100 奈秒）。
    std::vector<std::uint8_t> index(std::uint64_t play_duration)const{
        using namespace mux_detail;
        std::vector<std::uint8_t> out;const auto end=std::max(play_duration,play_end_);
        for(const auto number:video_){
            const auto found=keys_.find(number);
            const auto interval=interval_of(number);
            if(found==keys_.end() || found->second.empty()){
                // 沒有關鍵畫面的視訊串流：沒有項目的 Simple Index，維持與標頭中視訊串流的對應順序（檔案不設 Seekable）。
                std::vector<std::uint8_t> body;put_id(body,file_id_);put(body,interval,8);put(body,0,4);put(body,0,4);
                put_bytes(out,object(mf::asf_detail::simple_index_object,body));continue;
            }
            const auto& keys=found->second;const auto count=std::min<std::uint64_t>(end/interval+1,1U<<24);
            std::vector<std::uint8_t> entries;std::uint32_t widest=0;std::size_t at=0;
            for(std::uint64_t n=0;n<count;++n){
                const auto time=n*interval;while(at+1<keys.size() && keys[at+1].time<=time)++at;
                const auto& key=keys[at];const auto span=static_cast<std::uint32_t>(std::min<std::uint64_t>(key.last-key.first+1,0xffff));
                put(entries,std::min<std::uint64_t>(key.first,UINT32_MAX),4);put(entries,span,2);widest=std::max(widest,span);
            }
            std::vector<std::uint8_t> body;put_id(body,file_id_);put(body,interval,8);put(body,widest,4);put(body,count,4);put_bytes(body,entries);
            put_bytes(out,object(mf::asf_detail::simple_index_object,body));
        }
        return out;
    }
    // Index Object（ASF 2.0，每個指定子帶串流編號）：依間隔分組，每組一個物件；項目是 Nearest Past Cleanpoint，值為關鍵畫面
    // 第一個封包在資料區中的位元組位移（固定封包大小），超過 32 位元時另起區塊。沒有關鍵畫面的串流不列入。
    std::vector<std::uint8_t> index_objects(std::uint64_t play_duration)const{
        using namespace mux_detail;
        constexpr Id index_object=id(0xd6e229d3,0x35da,0x11d1,{0x90,0x34,0x00,0xa0,0xc9,0x03,0x49,0xbe});
        std::vector<std::uint8_t> out;const auto end=std::max(play_duration,play_end_);
        std::map<std::uint64_t,std::vector<std::uint16_t>> groups;
        for(const auto number:video_){const auto found=keys_.find(number);if(found!=keys_.end() && !found->second.empty())groups[interval_of(number)].push_back(number);}
        for(const auto& [interval,numbers]:groups){
            const auto ms=std::max<std::uint64_t>(interval/10000U,1U);const auto step=ms*10000U;
            const auto count=std::min<std::uint64_t>(end/step+1,1U<<24);
            // 每個時間點、每個串流的絕對位移。
            std::vector<std::vector<std::uint64_t>> rows(static_cast<std::size_t>(count),std::vector<std::uint64_t>(numbers.size()));
            for(std::size_t s=0;s<numbers.size();++s){
                const auto& keys=keys_.at(numbers[s]);std::size_t at=0;
                for(std::uint64_t n=0;n<count;++n){
                    const auto time=n*step;while(at+1<keys.size() && keys[at+1].time<=time)++at;
                    rows[static_cast<std::size_t>(n)][s]=keys[at].first*packet_size_;
                }
            }
            std::vector<std::uint8_t> blocks;std::uint32_t block_count=0;std::size_t row=0;
            while(row<rows.size()){
                const auto& base=rows[row];std::size_t last=row;
                while(last<rows.size()){
                    bool fits=true;for(std::size_t s=0;s<numbers.size();++s)fits=fits && rows[last][s]>=base[s] && rows[last][s]-base[s]<=UINT32_MAX;
                    if(!fits)break;++last;
                }
                put(blocks,last-row,4);for(const auto position:base)put(blocks,position,8);
                for(std::size_t r=row;r<last;++r)for(std::size_t s=0;s<numbers.size();++s)put(blocks,rows[r][s]-base[s],4);
                ++block_count;row=last;
            }
            std::vector<std::uint8_t> body;put(body,std::min<std::uint64_t>(ms,UINT32_MAX),4);put(body,numbers.size(),2);put(body,block_count,4);
            for(const auto number:numbers){put(body,number,2);put(body,3,2);}
            put_bytes(body,blocks);put_bytes(out,object(index_object,body));
        }
        return out;
    }
    // 標頭中 File Properties 的播放長度（含 Preroll；Broadcast 時以封包內容推算）。
    std::uint64_t play_duration(std::span<const std::uint8_t> header)const{
        using namespace mux_detail;
        const auto file=find_object(header,file_properties);if(!file || le(header,*file+16,8)<24+80)return play_end_;
        return le32(header,*file+24+64)&1U?play_end_:le(header,*file+24+40,8);
    }
    // 收尾：header 為標頭（Header Object 接續 Data Object 開頭）、data_bytes 為已寫入的資料單元位元組數；填入檔案大小、封包數與
    // Data Object 大小。標頭仍是 Broadcast（寫入端沒有送出最終標頭）時，另以封包內容推算播放長度並改設 Seekable。
    void finish(std::vector<std::uint8_t>& header,std::uint64_t data_bytes,std::uint64_t index_size)const{
        using namespace mux_detail;
        const auto file=find_object(header,file_properties);const auto header_size=header.size()>=30?le(header,16,8):0U;
        if(!file || le(header,*file+16,8)<24+80 || header_size>header.size() || header.size()-header_size<50 || !is(header,static_cast<std::size_t>(header_size),mf::asf_detail::data_object))
            header_detail::bad("ASF 標頭無效");
        const auto set=[&](std::size_t at,std::uint64_t value,unsigned width){for(unsigned n=0;n<width;++n)header[at+n]=static_cast<std::uint8_t>(value>>(n*8));};
        const auto body=*file+24;
        if(data_bytes>UINT64_MAX-50U)header_detail::bad("ASF 檔案大小溢位");
        const auto data_size=50U+data_bytes;
        if(le32(header,body+64)&1U){
            const auto preroll=preroll_<=UINT64_MAX/10000U?preroll_*10000U:UINT64_MAX;
            set(body+40,std::max(play_end_,preroll),8);set(body+48,play_end_>preroll?play_end_-preroll:0U,8);
            set(body+64,(le32(header,body+64)&~1U)|2U,4);
        }
        if(!indexed_all())set(body+64,le32(header,body+64)&~2U,4); // 有視訊串流沒有關鍵畫面（索引沒有項目）：不設 Seekable
        set(body+32,packets_,8);
        if(data_size>UINT64_MAX-header_size || index_size>UINT64_MAX-header_size-data_size)header_detail::bad("ASF 檔案大小溢位");
        set(body+16,header_size+data_size+index_size,8);
        set(static_cast<std::size_t>(header_size)+16,data_size,8);set(static_cast<std::size_t>(header_size)+40,packets_,8);
    }
private:
    bool indexed_all()const{return std::all_of(video_.begin(),video_.end(),[&](std::uint16_t n){const auto f=keys_.find(n);return f!=keys_.end() && !f->second.empty();});}
    // 呈現時間（含 Preroll 的 100 奈秒）、第一個與最後一個封包；open 為仍可能有後續片段。
    struct Key {std::uint64_t time{},first{},last{};std::uint32_t object{};bool open{};};
    Id file_id_{};std::uint64_t preroll_{},packets_{},play_end_{};
    std::uint64_t interval_of(std::uint16_t number)const{const auto found=intervals_.find(number);return found==intervals_.end()?mux_detail::index_interval:found->second;}
    std::vector<std::uint16_t> video_;std::map<std::uint16_t,std::vector<Key>> keys_;std::map<std::uint16_t,std::uint64_t> intervals_;std::uint64_t packet_size_{};
};
}
