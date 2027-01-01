#pragma once
#include "mf_asf_demux.hpp"
#include "mf_mp4_demux.hpp"
#include "mf_h264.hpp"

namespace x64arm::mf {
// Source Reader 讀取 MP4 時整個來源共用的游標。媒體物件沿用 AsfObject，串流編號為軌道索引加一，
// 之後的選取、解碼與交付流程就與 ASF 相同。
struct Mp4Demux {
    std::vector<std::size_t> next;std::vector<bool> selected;bool busy{};
    explicit Mp4Demux(std::size_t tracks):next(tracks),selected(tracks,true){}
    void select(std::size_t track,bool enabled){selected.at(track)=enabled;}
    // 各軌道分別回到不晚於 time 的最近一個關鍵取樣。
    void seek(const Mp4Movie& movie,std::int64_t time){
        for(std::size_t track=0;track<next.size();++track){
            const auto& samples=movie.tracks.at(track).samples;std::size_t key=0;
            for(std::size_t n=0;n<samples.size();++n)if(samples[n].key && samples[n].time<=time)key=n;
            next[track]=key;
        }
    }
};
// 取出指定軌道（stream＝0 表示任一已選取軌道，取時間最早者）的下一個取樣；讀到結尾回空值。游標在讀取完成後才前進。
template<class Read> service_callback::Task<std::optional<AsfObject>> mp4_next_object_async(const Mp4Movie& movie,Mp4Demux& demux,std::uint8_t stream,Read read){
    struct Busy {
        Mp4Demux& demux;
        explicit Busy(Mp4Demux& d):demux(d){if(demux.busy)throw AsfBusy{};demux.busy=true;}
        Busy(const Busy&)=delete;
        ~Busy(){demux.busy=false;}
    } scope(demux);
    std::optional<std::size_t> track;
    for(std::size_t n=0;n<movie.tracks.size();++n){
        const auto& samples=movie.tracks[n].samples;
        if((stream?n+1!=stream:!demux.selected[n]) || demux.next[n]>=samples.size())continue;
        if(!track || samples[demux.next[n]].time<movie.tracks[*track].samples[demux.next[*track]].time)track=n;
    }
    if(!track)co_return std::nullopt;
    const auto& sample=movie.tracks[*track].samples[demux.next[*track]];
    AsfObject object;object.stream=static_cast<std::uint8_t>(*track+1);object.key=sample.key;object.time=sample.time;object.duration=sample.duration;object.bytes.resize(sample.size);
    if(!object.bytes.empty())co_await read(sample.offset,std::span<std::uint8_t>(object.bytes));
    ++demux.next[*track];co_return object;
}
inline bool avc_track(const Mp4Track& track){return track.codec==fourcc('a','v','c','1') || track.codec==fourcc('a','v','c','3');}
// 原生 H.264 型別的樣本以 start code 分隔 NAL；MP4 檔案內為長度欄位。其他編碼原樣交付。
inline std::vector<std::uint8_t> mp4_native_sample(const Mp4Track& track,std::vector<std::uint8_t> bytes){
    if(!track.video || !avc_track(track) || track.avcc.size()<7)return bytes;
    return h264_annex_sample(bytes,(track.avcc[4]&3U)+1U);
}
}
