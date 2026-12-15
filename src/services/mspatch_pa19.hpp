#pragma once
// mspatcha.dll 的 PA19 差異修補套用端（patchapi.h）：檔頭解析、舊檔比對、LZXD 解碼（舊檔預先載入為字典）、E8 呼叫位址還原、
// 保留區段與 CRC-32 核對，以及 GetFilePatchSignature 的 CRC-32／MD5 簽章。純運算；檔案、回呼與客體記憶體由 mspatcha_apply.inc 處理。
// - 數值以 little-endian 存放；可變長度整數有無號（每位元組 7 位元，最後一個位元組最高位元為 1）與有號（第一個位元組第 6 位元為正負號、
//   只有 6 位元數值）兩種。CRC 為 IEEE 802.3 CRC-32（與 RtlComputeCrc32(0, …) 相同），遮蔽的區段以 0 代入計算。
// - LZXD 是 LZX 的延伸（[MS-PATCH]）：視窗最大 8 MiB（PATCH_OPTION_USE_LZX_LARGE 為 32 MiB）、位置槽最多 290 個、第 38 號以後的槽固定 17 個額外位元，
//   長度 257 之後有延伸長度；每 32 KiB 輸出前有一個 16 位元的區塊位元組數；舊檔內容在緩衝區開頭，比對可引用舊檔。
// - 限制：32 位元 PE 特殊處理（重定基底／綁定等正規化後的差異）與交錯編碼的大檔案沒有公開規格，回 ERROR_PATCH_NEWER_FORMAT；
//   簽章不做 PE 正規化（對非 PE 檔或指定了 PATCH_OPTION_NO_* 的情形與 Windows 相同）。
#include "message_digest.hpp"
#include <zlib.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace x64arm::pa19 {
inline constexpr std::uint32_t decode_failure=0xC00E4101U,corrupt=0xC00E4102U,newer_format=0xC00E4103U,wrong_file=0xC00E4104U,
    not_necessary=0xC00E4105U,not_available=0xC00E4106U;
inline constexpr std::uint32_t option_lzx_large=0x4U,option_no_rebase=0x00040000U,option_no_timestamp=0x00800000U,option_signature_md5=0x01000000U,
    option_extra_flags=0x80000000U,option_valid=0xc0ff0007U;
// 套用端接受的選項（壓縮方式、PATCH_OPTION_NO_* 與 FAIL_IF_*、延伸旗標）；交錯編碼（0x40000000）與其他位元沒有解碼方式。
inline constexpr std::uint32_t option_supported=0x00ff0007U|option_extra_flags;
inline constexpr std::uint32_t apply_fail_if_exact=1U,apply_fail_if_close=2U,apply_test_only=4U,apply_valid=7U;
struct Failure {std::uint32_t code;};
struct Range {std::uint64_t old_offset{},length{},new_offset{};};
struct Entry {
    std::uint64_t old_size{};std::uint32_t old_crc{};
    std::vector<Range> ignore,retain; // 依舊檔位移排序
    std::uint64_t stream_offset{},stream_size{};
};
struct Header {
    std::uint32_t options{},timestamp{};bool has_timestamp{};
    std::uint64_t new_size{};std::uint32_t new_crc{};
    std::vector<Entry> entries;
    bool complete{}; // 含全部 LZXD 資料與檔頭 CRC（只有檔頭的修補檔只能測試）
};

inline std::uint32_t crc(std::uint32_t value,std::span<const std::uint8_t> bytes){
    while(!bytes.empty()){const auto n=std::min<std::size_t>(bytes.size(),std::size_t{1}<<30);value=static_cast<std::uint32_t>(::crc32(value,bytes.data(),static_cast<uInt>(n)));bytes=bytes.subspan(n);}
    return value;
}
// CRC-32，zero 中的 (位移, 長度) 區段以 0 代入；區段可重疊、可超出資料（截斷）。
inline std::uint32_t masked_crc(std::span<const std::uint8_t> data,std::vector<std::pair<std::uint64_t,std::uint64_t>> zero){
    std::sort(zero.begin(),zero.end());static constexpr std::array<std::uint8_t,1024> zeros{};
    std::uint32_t value=0;std::uint64_t at=0;
    for(const auto& [offset,length]:zero){
        const auto start=std::max(offset,at),end=std::min<std::uint64_t>(data.size(),offset+std::min<std::uint64_t>(length,data.size()));
        if(start>=end)continue;
        value=crc(value,data.subspan(static_cast<std::size_t>(at),static_cast<std::size_t>(start-at)));
        for(auto left=end-start;left;){const auto n=std::min<std::uint64_t>(left,zeros.size());value=crc(value,std::span(zeros).first(static_cast<std::size_t>(n)));left-=n;}
        at=end;
    }
    return crc(value,data.subspan(static_cast<std::size_t>(at)));
}
inline std::array<std::uint8_t,16> md5(std::span<const std::uint8_t> data){
    auto state=digest::md_initial;std::size_t offset=0;
    for(;data.size()-offset>=64;offset+=64)digest::md5_block(state,data.data()+offset);
    std::uint8_t tail[128]{};const auto rest=data.size()-offset;if(rest)std::memcpy(tail,data.data()+offset,rest);tail[rest]=0x80;
    const std::size_t blocks=rest<56?1:2;const auto length=static_cast<std::uint64_t>(data.size())*8;
    for(unsigned i=0;i<8;++i)tail[blocks*64-8+i]=static_cast<std::uint8_t>(length>>(8*i));
    for(std::size_t i=0;i<blocks;++i)digest::md5_block(state,tail+i*64);
    std::array<std::uint8_t,16> result{};
    for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)result[i*4+j]=static_cast<std::uint8_t>(state[i]>>(8*j));
    return result;
}

class HeaderReader {
    std::span<const std::uint8_t> data_;std::size_t at_{};
public:
    explicit HeaderReader(std::span<const std::uint8_t> data):data_(data){}
    std::size_t position() const {return at_;}
    std::uint8_t byte(){if(at_>=data_.size())throw Failure{corrupt};return data_[at_++];}
    std::uint32_t u32(){std::uint32_t value=0;for(unsigned i=0;i<4;++i)value|=static_cast<std::uint32_t>(byte())<<(8*i);return value;}
    std::uint64_t unsigned_number(){
        std::uint64_t value=0;
        for(unsigned k=0;k<9;++k){const auto b=byte();value|=static_cast<std::uint64_t>(b&0x7fU)<<(7*k);if(b&0x80U)return value;}
        throw Failure{corrupt};
    }
    std::int64_t signed_number(){
        const auto first=byte();std::uint64_t magnitude=first&0x3fU;const bool negative=(first&0x40U)!=0;
        if(!(first&0x80U)){
            bool ended=false;
            for(unsigned k=1;k<9 && !ended;++k){const auto b=byte();magnitude|=static_cast<std::uint64_t>(b&0x7fU)<<(7*k-1);ended=(b&0x80U)!=0;}
            if(!ended)throw Failure{corrupt};
        }
        const auto value=static_cast<std::int64_t>(magnitude);return negative?-value:value;
    }
};

// 解析檔頭；資料不足以涵蓋全部 LZXD 資料與檔頭 CRC 時 complete 為 false。
inline Header parse(std::span<const std::uint8_t> patch){
    HeaderReader reader(patch);Header header;
    if(reader.u32()!=0x39314150U)throw Failure{corrupt}; // "PA19"
    header.options=reader.u32();
    if(header.options&~option_supported)throw Failure{newer_format};
    if(header.options&option_extra_flags)(void)reader.u32(); // PATCH_TRANSFORM_* 延伸旗標：只影響 PE 特殊處理
    // 解碼時此位元的意義相反：設定時檔頭帶有新檔時間（UNIX 秒）。
    if(header.options&option_no_timestamp){header.timestamp=reader.u32();header.has_timestamp=true;}
    if(!(header.options&option_no_rebase))(void)reader.unsigned_number(); // 新檔映像基底（PE 特殊處理用）
    header.new_size=reader.unsigned_number();if(header.new_size>UINT32_MAX)throw Failure{corrupt};
    header.new_crc=reader.u32();
    const auto count=reader.byte();if(!count)throw Failure{corrupt};
    const auto in_range=[](std::int64_t offset,std::uint64_t length,std::uint64_t size){
        return offset>=0 && static_cast<std::uint64_t>(offset)<=size && length<=size && static_cast<std::uint64_t>(offset)+length<=size;};
    for(unsigned index=0;index<count;++index){
        Entry entry;
        const auto delta=reader.signed_number();const auto old_size=static_cast<std::int64_t>(header.new_size)+delta;
        if(old_size<0 || old_size>static_cast<std::int64_t>(UINT32_MAX))throw Failure{corrupt};
        entry.old_size=static_cast<std::uint64_t>(old_size);entry.old_crc=reader.u32();
        // 忽略區段：第二個起的位移相對於前一個區段的結尾。
        std::int64_t previous_end=0;
        for(unsigned n=reader.byte();n;--n){
            const auto offset=reader.signed_number()+previous_end;const auto length=reader.unsigned_number();
            if(!in_range(offset,length,entry.old_size))throw Failure{corrupt};
            entry.ignore.push_back({static_cast<std::uint64_t>(offset),length,0});previous_end=offset+static_cast<std::int64_t>(length);
        }
        // 保留區段：舊檔位移同上；新檔位移相對於同一區段的舊檔位移。
        previous_end=0;
        for(unsigned n=reader.byte();n;--n){
            const auto old_offset=reader.signed_number()+previous_end;const auto new_offset=old_offset+reader.signed_number();const auto length=reader.unsigned_number();
            if(!in_range(old_offset,length,entry.old_size) || !in_range(new_offset,length,header.new_size))throw Failure{corrupt};
            entry.retain.push_back({static_cast<std::uint64_t>(old_offset),length,static_cast<std::uint64_t>(new_offset)});previous_end=old_offset+static_cast<std::int64_t>(length);
        }
        if(reader.unsigned_number())throw Failure{newer_format}; // 32 位元 PE 特殊處理的項目數
        entry.stream_size=reader.unsigned_number();if(entry.stream_size>UINT32_MAX)throw Failure{corrupt};
        // 保留區段在新檔中的位置必須與第一個舊檔相同（依編碼順序）。
        if(index){
            const auto& first=header.entries.front().retain;if(first.size()!=entry.retain.size())throw Failure{corrupt};
            for(std::size_t i=0;i<first.size();++i)if(first[i].new_offset!=entry.retain[i].new_offset || first[i].length!=entry.retain[i].length)throw Failure{corrupt};
        }
        header.entries.push_back(std::move(entry));
    }
    // 編碼順序已用於比對；之後依舊檔位移排序（第一項的順序保留給上面的比對）。
    for(auto& entry:header.entries){
        const auto by_old=[](const Range& a,const Range& b){return a.old_offset<b.old_offset;};
        std::sort(entry.ignore.begin(),entry.ignore.end(),by_old);std::sort(entry.retain.begin(),entry.retain.end(),by_old);
    }
    std::uint64_t at=reader.position();
    for(auto& entry:header.entries){entry.stream_offset=at;at+=entry.stream_size;}
    // 檔頭 CRC 涵蓋檔頭、全部 LZXD 資料與最後 4 位元組的調整值，結果為 0xFFFFFFFF。資料不足時對現有的全部位元組核對：
    // 只有檔頭的修補檔（header test extract）本身帶有使整檔 CRC 成立的調整值，被截斷或損毀的修補檔則回 ERROR_PATCH_CORRUPT。
    const auto end=std::min<std::uint64_t>(at+4,patch.size());
    if(crc(0,patch.first(static_cast<std::size_t>(end)))!=0xffffffffU)throw Failure{corrupt};
    header.complete=at+4<=patch.size();
    return header;
}

// 舊檔的比對用 CRC：保留區段一律以 0 代入；有 LZXD 資料時忽略區段也以 0 代入。
inline std::uint32_t old_crc(const Entry& entry,std::span<const std::uint8_t> old){
    std::vector<std::pair<std::uint64_t,std::uint64_t>> zero;
    for(const auto& range:entry.retain)zero.emplace_back(range.old_offset,range.length);
    if(entry.stream_size)for(const auto& range:entry.ignore)zero.emplace_back(range.old_offset,range.length);
    return masked_crc(old,std::move(zero));
}
// 第一個大小與 CRC 都符合的舊檔項目。
inline std::size_t select(const Header& header,std::span<const std::uint8_t> old){
    for(std::size_t i=0;i<header.entries.size();++i){const auto& entry=header.entries[i];if(entry.old_size==old.size() && entry.old_crc==old_crc(entry,old))return i;}
    throw Failure{wrong_file};
}
// 選定舊檔後、解碼前的檢查：沒有差異資料表示新舊檔相同；超過視窗的舊檔需要交錯編碼。
inline std::uint32_t precheck(const Header& header,std::size_t index,std::uint32_t apply_flags){
    const auto& entry=header.entries[index];
    if(!entry.stream_size && (apply_flags&(apply_fail_if_exact|apply_fail_if_close)))return not_necessary;
    if(entry.stream_size && entry.old_size>((header.options&option_lzx_large)?(std::uint64_t{32}<<20):(std::uint64_t{8}<<20)))return newer_format;
    return 0;
}

// 解碼使用的標準 Huffman 碼（短碼在前、同長度依符號順序），由高位元讀起。
class Tree {
    std::array<std::uint32_t,17> count_{},first_{},offset_{};
    std::vector<std::uint16_t> symbols_;unsigned longest_{};
public:
    void build(std::span<const std::uint8_t> lengths,unsigned limit){
        count_.fill(0);longest_=0;
        for(const auto length:lengths){if(length>limit)throw Failure{decode_failure};if(length){++count_[length];longest_=std::max<unsigned>(longest_,length);}}
        std::int64_t left=1;
        for(unsigned length=1;length<=16;++length){left=left*2-count_[length];if(left<0)throw Failure{decode_failure};} // 超額配置
        std::uint32_t code=0,index=0;
        for(unsigned length=1;length<=16;++length){first_[length]=code;offset_[length]=index;index+=count_[length];code=(code+count_[length])<<1;}
        symbols_.assign(index,0);auto next=offset_;
        for(std::size_t symbol=0;symbol<lengths.size();++symbol)if(lengths[symbol])symbols_[next[lengths[symbol]]++]=static_cast<std::uint16_t>(symbol);
    }
    template<class Bits> unsigned decode(Bits& bits) const {
        std::uint32_t code=0;
        for(unsigned length=1;length<=longest_;++length){
            code=(code<<1)|bits.read(1);
            if(code-first_[length]<count_[length])return symbols_[offset_[length]+code-first_[length]];
        }
        throw Failure{decode_failure}; // 未配置的碼
    }
};

// LZXD 串流解碼：buffer 前 predef 位元組是舊檔（已遮蔽），之後 output 位元組由串流產生。一次解一個區塊，讓呼叫端在區塊之間回報進度。
class Lzxd {
    std::span<const std::uint8_t> stream_;std::vector<std::uint8_t>& buffer_;
    std::size_t pos_{},chunk_end_{},index_{},end_{},boundary_{};
    std::uint16_t word_{};unsigned available_{};bool tail_{};
    std::uint32_t e8_size_{};bool e8_{};
    std::array<std::uint64_t,3> recent_{1,1,1};
    std::vector<std::uint8_t> main_lengths_;std::array<std::uint8_t,249> length_lengths_{};
    Tree main_,length_,aligned_;unsigned slots_{};

    std::uint16_t next_word(){
        if(pos_+2<=chunk_end_){const auto value=static_cast<std::uint16_t>(stream_[pos_]|(stream_[pos_+1]<<8));pos_+=2;return value;}
        tail_=true;return 0xffffU; // 讀過區塊結尾：補位，之後的檢查點視為解碼失敗
    }
    void next_chunk(){
        if(tail_)throw Failure{decode_failure};
        if(pos_<chunk_end_)pos_=chunk_end_; // 未讀完的位元為補位
        if(pos_+2>stream_.size())throw Failure{decode_failure};
        const auto size=static_cast<std::size_t>(stream_[pos_]|(stream_[pos_+1]<<8));pos_+=2;
        if(pos_+size>stream_.size())throw Failure{decode_failure};
        chunk_end_=pos_+size;available_=0;
    }
    void chunk_boundary(){if(index_>=boundary_){next_chunk();boundary_+=0x8000;}}
    void read_lengths(std::span<std::uint8_t> lengths){
        std::array<std::uint8_t,20> pre_lengths{};for(auto& length:pre_lengths)length=static_cast<std::uint8_t>(read(4));
        Tree pre;pre.build(pre_lengths,15);unsigned repeat=0;
        for(std::size_t i=0;i<lengths.size();){
            const auto symbol=pre.decode(*this);
            if(symbol==17 || symbol==18){
                auto run=symbol==17?4+read(4):20+read(5);
                for(;run && i<lengths.size();--run)lengths[i++]=0;
                continue; // 前面的 19 號重複次數保留給下一個差值符號
            }
            if(symbol==19){repeat=4+read(1);continue;}
            const auto value=static_cast<std::uint8_t>((lengths[i]+17U-symbol)%17U);
            for(auto run=repeat?repeat:1U;run && i<lengths.size();--run)lengths[i++]=value;
            repeat=0;
        }
    }
    static std::uint64_t position_base(unsigned slot){
        if(slot<4)return slot;
        if(slot<38){const unsigned width=(slot>>1)-1;return static_cast<std::uint64_t>(2+(slot&1))<<width;}
        return (std::uint64_t{1}<<19)+(std::uint64_t{1}<<17)*(slot-38);
    }
    static unsigned position_bits(unsigned slot){return slot<4?0U:slot<38?(slot>>1)-1:17U;}
    void raw_block(std::size_t size){
        // 對齊 16 位元；剛好對齊時，若下一個字為 0 視為補位（編碼器在對齊時補一個字）。
        if(!available_ && pos_+2<=chunk_end_ && !stream_[pos_] && !stream_[pos_+1])pos_+=2;
        available_=0;
        if(pos_+12>chunk_end_)throw Failure{decode_failure};
        for(auto& offset:recent_){
            offset=static_cast<std::uint32_t>(stream_[pos_])|(static_cast<std::uint32_t>(stream_[pos_+1])<<8)|(static_cast<std::uint32_t>(stream_[pos_+2])<<16)|(static_cast<std::uint32_t>(stream_[pos_+3])<<24);pos_+=4;
            if(!offset)throw Failure{decode_failure};
        }
        if(size>end_-index_)throw Failure{decode_failure};
        for(auto left=size;left;){
            chunk_boundary();
            const auto n=std::min(left,boundary_-index_);
            if(pos_+n>chunk_end_)throw Failure{decode_failure};
            std::memcpy(buffer_.data()+index_,stream_.data()+pos_,n);pos_+=n;index_+=n;left-=n;
        }
        if((pos_&1) && pos_<chunk_end_)++pos_; // 奇數長度補一個位元組（相對串流開頭對齊）
        available_=0;
    }
public:
    Lzxd(std::span<const std::uint8_t> stream,std::vector<std::uint8_t>& buffer,std::size_t predef,bool large):stream_(stream),buffer_(buffer){
        index_=predef;end_=buffer.size();boundary_=predef+0x8000;
        // 視窗：舊檔大小進位到 32 KiB 加上新檔大小，取 2 的冪（最小 2^17，上限 2^23 或 2^25）；位置槽數隨之增加。
        const std::uint64_t total=(static_cast<std::uint64_t>(predef)+0x7fffU)/0x8000U*0x8000U+(end_-predef);
        const std::uint64_t cap=std::uint64_t{1}<<(large?25:23);
        std::uint64_t window=std::uint64_t{1}<<17;slots_=34;
        while(window<total && window<(std::uint64_t{1}<<19)){slots_+=2;window<<=1;}
        for(unsigned delta=4;window<total && window<cap;delta<<=1){slots_+=delta;window<<=1;}
        main_lengths_.assign(256+8*slots_,0);
        if(index_<end_){
            next_chunk();
            if(read(1)){e8_=true;e8_size_=read(16)<<16;e8_size_|=read(16);}
        }
    }
    unsigned read(unsigned count){
        unsigned result=0;
        while(count){
            if(!available_){word_=next_word();available_=16;}
            const auto take=std::min(count,available_);available_-=take;count-=take;
            result=(result<<take)|((static_cast<unsigned>(word_)>>available_)&((1U<<take)-1U));
        }
        return result;
    }
    std::size_t produced(std::size_t predef) const {return index_-predef;}
    // 解碼一個區塊；輸出完成或串流用完時回傳 false（不完整的輸出由 CRC 核對發現）。
    bool block(){
        if(index_>=end_ || (pos_>=stream_.size() && !available_))return false;
        chunk_boundary();
        const auto type=read(3);
        std::size_t size=read(8)<<16;size|=read(8)<<8;size|=read(8);
        if(type<1 || type>3)throw Failure{decode_failure};
        if(type==3){raw_block(size);if(tail_)throw Failure{decode_failure};return true;}
        if(type==2){std::array<std::uint8_t,8> lengths{};for(auto& length:lengths)length=static_cast<std::uint8_t>(read(3));aligned_.build(lengths,7);}
        read_lengths(std::span(main_lengths_).first(256));read_lengths(std::span(main_lengths_).subspan(256));main_.build(main_lengths_,16);
        read_lengths(length_lengths_);length_.build(length_lengths_,16);
        const auto block_end=std::min(end_,index_+size);
        while(index_<block_end){
            chunk_boundary();
            const auto symbol=main_.decode(*this);
            if(symbol<256){buffer_[index_++]=static_cast<std::uint8_t>(symbol);continue;}
            const auto match=symbol-256;const auto slot=match>>3;
            std::uint64_t length=(match&7U)+2;
            if((match&7U)==7){
                length=9+length_.decode(*this);
                if(length==257){ // 延伸長度：前置碼 0 → 8 位元、10 → 10 位元（基底 0x201）、110 → 12 位元（基底 0x601）、111 → 15 位元
                    unsigned width=15;std::uint64_t base=0x101;
                    if(!read(1)){width=8;}else if(!read(1)){width=10;base=0x201;}else if(!read(1)){width=12;base=0x601;}
                    length=base+read(width);
                }
            }
            std::uint64_t value=position_base(slot);const auto width=position_bits(slot);
            if(type==2 && width>=3)value+=(static_cast<std::uint64_t>(read(width-3))<<3)+aligned_.decode(*this);
            else value+=read(width);
            std::uint64_t distance;
            if(value<3){distance=recent_[value];recent_[value]=recent_[0];recent_[0]=distance;}
            else {distance=value-2;recent_={distance,recent_[0],recent_[1]};}
            // 位於緩衝區開頭之前的位元組為 0；複製在區塊結尾截斷。
            const auto n=std::min<std::uint64_t>(length,block_end-index_);
            for(std::uint64_t i=0;i<n;++i,++index_)buffer_[index_]=distance>index_?0:buffer_[index_-distance];
        }
        if(tail_)throw Failure{decode_failure};
        return true;
    }
    // E8 呼叫位址還原：只處理新檔區域的前 2^30 位元組，每 32 KiB 的最後 10 位元組不處理。
    void translate(std::span<std::uint8_t> output) const {
        if(!e8_)return;
        const auto limit=std::min<std::size_t>(std::size_t{1}<<30,output.size());if(limit<=10)return;
        for(std::size_t segment=0;segment<limit-10;segment+=0x8000){
            const auto stop=std::min(segment+0x8000-10,limit-10);
            for(std::size_t i=segment;i<stop;++i){
                if(output[i]!=0xe8)continue;
                std::uint32_t raw=0;for(unsigned n=0;n<4;++n)raw|=static_cast<std::uint32_t>(output[i+1+n])<<(8*n);
                const auto absolute=static_cast<std::int64_t>(static_cast<std::int32_t>(raw)),here=static_cast<std::int64_t>(i);
                if(absolute>=-here && absolute<static_cast<std::int64_t>(e8_size_)){
                    const auto relative=static_cast<std::uint32_t>(absolute>=0?absolute-here:absolute+static_cast<std::int64_t>(e8_size_));
                    for(unsigned n=0;n<4;++n)output[i+1+n]=static_cast<std::uint8_t>(relative>>(8*n));
                }
                i+=4;
            }
        }
    }
};

// 一次套用：建立「舊檔＋新檔」緩衝區、逐區塊解碼，最後還原 E8、複製保留區段並核對 CRC。
class Application {
    const Header& header_;const Entry& entry_;std::span<const std::uint8_t> old_;
    std::vector<std::uint8_t> buffer_;std::size_t predef_{};
    std::unique_ptr<Lzxd> decoder_;
public:
    Application(std::span<const std::uint8_t> patch,const Header& header,std::size_t index,std::span<const std::uint8_t> old)
        :header_(header),entry_(header.entries[index]),old_(old){
        if(!header.complete)throw Failure{not_available};
        if(entry_.stream_size>patch.size() || entry_.stream_offset>patch.size()-entry_.stream_size)throw Failure{not_available};
        predef_=old.size();buffer_.resize(old.size()+static_cast<std::size_t>(header.new_size));
        if(!old.empty())std::memcpy(buffer_.data(),old.data(),old.size());
        for(const auto* ranges:{&entry_.ignore,&entry_.retain})for(const auto& range:*ranges)std::fill_n(buffer_.begin()+static_cast<std::ptrdiff_t>(range.old_offset),range.length,0);
        if(entry_.stream_size){
            const auto stream=patch.subspan(static_cast<std::size_t>(entry_.stream_offset),static_cast<std::size_t>(entry_.stream_size));
            decoder_=std::make_unique<Lzxd>(stream,buffer_,predef_,(header.options&option_lzx_large)!=0);
        }else if(entry_.old_size!=header.new_size)throw Failure{corrupt};
        else if(!old.empty())std::memcpy(buffer_.data()+predef_,old.data(),old.size()); // 沒有差異資料：新檔即舊檔（保留區段之後照樣覆寫）
    }
    bool decodes() const {return decoder_!=nullptr;}
    bool step(){return decoder_ && decoder_->block();}
    std::uint32_t produced() const {return decoder_?static_cast<std::uint32_t>(decoder_->produced(predef_)):static_cast<std::uint32_t>(header_.new_size);}
    // 回傳新檔內容；CRC 不符為 ERROR_PATCH_CORRUPT，與舊檔相同且要求 FAIL_IF_EXACT／CLOSE 為 ERROR_PATCH_NOT_NECESSARY。
    std::vector<std::uint8_t> finish(std::uint32_t apply_flags){
        const auto output=std::span(buffer_).subspan(predef_);
        if(decoder_)decoder_->translate(output);
        for(const auto& range:entry_.retain)if(range.length)std::memcpy(output.data()+range.new_offset,old_.data()+range.old_offset,static_cast<std::size_t>(range.length));
        std::vector<std::pair<std::uint64_t,std::uint64_t>> zero;for(const auto& range:entry_.retain)zero.emplace_back(range.new_offset,range.length);
        if(masked_crc(output,std::move(zero))!=header_.new_crc)throw Failure{corrupt};
        // 沒有 PE 正規化時「相近」即完全相同。
        if(decoder_ && (apply_flags&(apply_fail_if_exact|apply_fail_if_close)) && old_.size()==output.size() && std::equal(old_.begin(),old_.end(),output.begin()))
            throw Failure{not_necessary};
        return std::vector<std::uint8_t>(output.begin(),output.end());
    }
};

// 新檔時間：UNIX 秒轉成 FILETIME（1601 年起的 100 奈秒）。
inline std::uint64_t file_time(const Header& header){return header.has_timestamp?(static_cast<std::uint64_t>(header.timestamp)+11644473600ULL)*10000000ULL:0;}

// GetFilePatchSignature：忽略與保留區段以 0 代入後的 CRC-32（8 個十六進位字元）或 MD5（32 個），小寫。
inline std::string signature(std::span<const std::uint8_t> file,bool use_md5,const std::vector<std::pair<std::uint64_t,std::uint64_t>>& zero){
    static constexpr char digits[]="0123456789abcdef";std::string text;
    if(!use_md5){const auto value=masked_crc(file,zero);for(int shift=28;shift>=0;shift-=4)text.push_back(digits[(value>>shift)&15U]);return text;}
    std::vector<std::uint8_t> copy(file.begin(),file.end());
    for(const auto& [offset,length]:zero)if(offset<copy.size())std::fill_n(copy.begin()+static_cast<std::ptrdiff_t>(offset),std::min<std::uint64_t>(length,copy.size()-offset),0);
    for(const auto b:md5(copy)){text.push_back(digits[b>>4]);text.push_back(digits[b&15U]);}
    return text;
}
}
