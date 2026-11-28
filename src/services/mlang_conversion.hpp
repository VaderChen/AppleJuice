#pragma once

#include "x64arm/windows_abi.hpp"
#include <unicode/ucnv.h>
#include "nls_converter_callback.hpp"
#include <unicode/ucsdet.h>
#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::mlang {
struct CodePage { unsigned id, family; const char* encoding; };
inline constexpr CodePage pages[]{
#include "mlang_code_pages.inc"
};

inline const CodePage* find_page(unsigned id){
    const auto end=std::end(pages);
    const auto it=std::lower_bound(std::begin(pages),end,id,
        [](const CodePage& page,unsigned key){return page.id<key;});
    return it!=end && it->id==id?it:nullptr;
}

struct CloseConverter { void operator()(UConverter* p) const {ucnv_close(p);} };
using Converter=std::unique_ptr<UConverter,CloseConverter>;

inline bool available(const CodePage* page){
    // 只在這個版本內建的 ICU 確實含有字碼表時才宣告可用。
    if(!page)return false;
    static const auto installed=[]{
        std::array<bool,std::size(pages)> results{};
        for(std::size_t i=0;i<results.size();++i){
            UErrorCode error=U_ZERO_ERROR;
            Converter codec(ucnv_open(pages[i].encoding,&error));
            results[i]=U_SUCCESS(error) && codec!=nullptr;
        }
        return results;
    }();
    return installed[static_cast<std::size_t>(page-pages)];
}

inline unsigned autodetect_family(unsigned id){
    switch(id){
    case 50932:return 932;
    case 50936:return 936;
    case 50949:return 949;
    case 50950:return 950;
    default:return 0;
    }
}

inline bool is_convertible(unsigned from,unsigned to){
    const auto automatic=autodetect_family(from);
    const auto src=find_page(automatic?automatic:from),dst=find_page(to);
    return available(src) && available(dst) &&
        (src->family==dst->family || src->family==1200 || dst->family==1200);
}

inline const CodePage* detect(unsigned family,std::string_view input){
    // 短字串可能不足以統計判別；ISO-2022 的明確字集指定可直接辨認。
    if(family==932 && (input.find("\x1b$B")!=input.npos || input.find("\x1b$@")!=input.npos ||
                       input.find("\x1b(I")!=input.npos))return find_page(50221);
    if(family==949 && input.find("\x1b$)C")!=input.npos)return find_page(50225);
    if(family==936 && input.find("~{")!=input.npos)return find_page(52936);
    UErrorCode error=U_ZERO_ERROR;
    std::unique_ptr<UCharsetDetector,decltype(&ucsdet_close)> detector(ucsdet_open(&error),ucsdet_close);
    if(U_FAILURE(error))return nullptr;
    ucsdet_setText(detector.get(),input.data(),static_cast<int32_t>(std::min<std::size_t>(input.size(),INT_MAX)),&error);
    int32_t count=0;
    const auto matches=ucsdet_detectAll(detector.get(),&count,&error);
    struct Match {unsigned family,id;const char* name;};
    static constexpr Match candidates[]{
        {932,932,"Shift_JIS"},{932,51932,"EUC-JP"},{932,50220,"ISO-2022-JP"},
        {936,54936,"GB18030"},{936,50227,"ISO-2022-CN"},{950,950,"Big5"},
        {949,51949,"EUC-KR"},{949,50225,"ISO-2022-KR"}
    };
    for(int32_t i=0;U_SUCCESS(error) && i<count;++i){
        const char* name=ucsdet_getName(matches[i],&error);
        if(name)for(const auto& candidate:candidates)
            if(candidate.family==family && !ucnv_compareNames(name,candidate.name))return find_page(candidate.id);
    }
    return find_page(family);
}

// 50221 以 ESC ( I 選取單位元組片假名。ICU 的 JIS7 以 SO/SI 選取同一字集，
// 回到 G0 時必須恢復先前指定的字集，包含跨兩次呼叫的情況。
struct KanaDesignation {
    std::string g0="\x1b(B",escape;
    std::string encode(std::string_view bytes){
        std::string result;
        for(char c:bytes){
            if(c=='\x0e'){result+="\x1b(I";continue;}
            if(c=='\x0f'){result+=g0;continue;}
            result+=c;
            if(c=='\x1b'){escape.assign(1,c);continue;}
            if(escape.empty())continue;
            escape+=c;
            if(c>=0x30 || escape.size()>=4){
                if(escape.size()>=3 && (escape[1]=='(' || escape[1]=='$'))g0=escape;
                escape.clear();
            }
        }
        return result;
    }
};

struct Stream {
    unsigned source{},destination{};
    Converter decoder,encoder;
    KanaDesignation kana;

    bool needs_context() const {
        const auto stateful=[](UConverter* c){
            switch(ucnv_getType(c)){
            case UCNV_EBCDIC_STATEFUL:case UCNV_ISO_2022:case UCNV_HZ:case UCNV_UTF7:case UCNV_ISCII:return true;
            default:return false;
            }
        };
        UErrorCode error=U_ZERO_ERROR;
        return autodetect_family(source) || stateful(decoder.get()) || stateful(encoder.get()) ||
               ucnv_toUCountPending(decoder.get(),&error)>0 || ucnv_fromUCountPending(encoder.get(),&error)>0;
    }
};

struct ConversionState {
    std::map<std::uint32_t,Stream> streams;
    std::map<std::uint64_t,std::uint32_t> owned;
    std::uint32_t next_id{};

    std::uint32_t publish(std::uint64_t address,Stream stream){
        const auto old=owned.find(address);
        if(!stream.needs_context()){
            if(old!=owned.end()){streams.erase(old->second);owned.erase(old);}
            return 0;
        }
        if(old!=owned.end()){
            streams.at(old->second)=std::move(stream);
            return old->second;
        }
        do{++next_id;}while(!next_id || streams.contains(next_id));
        streams.emplace(next_id,std::move(stream));
        try{owned.emplace(address,next_id);}
        catch(...){streams.erase(next_id);throw;}
        return next_id;
    }
};

// 短緩衝區可保留已轉完的字元，但不能寫入半個 DBCS 或 UTF-8 字元。
inline void trim_prefix(const CodePage& target,std::vector<std::uint8_t>& prefix){
    if(prefix.empty())return;
    if(target.id==1200 || target.id==1201){prefix.resize(prefix.size()&~std::size_t{1});return;}
    if(target.id==12000 || target.id==12001){prefix.resize(prefix.size()&~std::size_t{3});return;}
    UErrorCode error=U_ZERO_ERROR;
    Converter decoder(ucnv_open(target.encoding,&error));
    if(U_FAILURE(error))return;
    const auto type=ucnv_getType(decoder.get());
    if(type!=UCNV_DBCS && type!=UCNV_MBCS && type!=UCNV_UTF8)return;
    // 轉碼器保留最後尚缺的位元組。以固定暫存區讀完前綴，不複製整份結果。
    const char* cursor=reinterpret_cast<const char*>(prefix.data());
    const char* end=cursor+prefix.size();
    do{
        error=U_ZERO_ERROR;
        UChar scratch[256];
        auto write=scratch;
        ucnv_toUnicode(decoder.get(),&write,scratch+256,&cursor,end,nullptr,false,&error);
    }while(error==U_BUFFER_OVERFLOW_ERROR);
    const auto pending=ucnv_toUCountPending(decoder.get(),&error);
    if(U_SUCCESS(error) && pending>0)prefix.resize(prefix.size()-static_cast<std::size_t>(pending));
}

// 所有輸出先寫到呼叫私有的轉碼狀態。查大小、容量不足、客體記憶體故障均可重試。
inline std::uint32_t convert(ConversionState& state,GuestMemory& memory,const WindowsCall& arg,std::string_view entry){
    const bool generic=entry=="ConvertINetString";
    const bool wide_source=entry=="ConvertINetUnicodeToMultiByte";
    const bool wide_target=!generic && !wide_source;
    const unsigned from=wide_source?1200U:static_cast<unsigned>(arg(1));
    const unsigned to=wide_target?1200U:static_cast<unsigned>(arg(generic?2:1));
    const auto mode=arg(0);
    const unsigned first=generic?3U:2U;
    const auto src=arg(first),src_count=arg(first+1),dst=arg(first+2),dst_count=arg(first+3);
    constexpr std::uint32_t failed=0x80004005;
    if(!dst_count)return wide_source?0:failed;
    const auto read_count=[&](std::uint64_t at){return static_cast<std::int32_t>(memory.load(GuestAddress{at},32));};
    auto input_count=src_count?read_count(src_count):-1;
    const auto capacity=dst?read_count(dst_count):0;
    const auto finish=[&](std::uint32_t hr,std::int32_t consumed,std::int32_t written){
        if(src_count)memory.store(GuestAddress{src_count},32,static_cast<std::uint32_t>(consumed));
        memory.store(GuestAddress{dst_count},32,static_cast<std::uint32_t>(written));
        return hr;
    };
    if(input_count< -1 || capacity<0)return finish(failed,0,0);
    if(!input_count)return finish(0,0,0);
    if(!src)return wide_source?finish(0,input_count,0):finish(failed,0,0);
    const auto* target=find_page(to);
    const auto automatic=autodetect_family(from);
    const auto* source=find_page(automatic?automatic:from);
    if(!available(source) || !available(target))return finish(generic?1:failed,0,0);
    if(input_count==-1){
        const unsigned unit=(from==1200 || from==1201)?2U:(from==12000 || from==12001)?4U:1U;
        std::uint64_t length=0;
        while(memory.load(GuestAddress{src+length},static_cast<std::uint8_t>(unit*8))){
            length+=unit;
            if(length/(wide_source?2:1)>INT_MAX)return finish(failed,0,0);
        }
        input_count=static_cast<std::int32_t>(length/(wide_source?2:1));
    }
    // 一般入口的 UTF-16 長度以 byte 計。一次性轉換只消耗完整碼元。
    if(generic && from==1200 && !mode)input_count-=input_count%2;
    const auto bytes=static_cast<std::size_t>(input_count)*(wide_source?2:1);
    if(!bytes)return finish(0,0,0);
    memory.check(GuestAddress{src},bytes,Access::Read);
    std::string input(bytes,'\0');
    memory.read(GuestAddress{src},{reinterpret_cast<std::uint8_t*>(input.data()),bytes});
    const auto mode_id=mode?static_cast<std::uint32_t>(memory.load(GuestAddress{mode},32)):0;
    if(from==1200 && to==1200 && !(bytes%2) && !mode_id){
        // UTF-16 對 UTF-16 是碼元複製，包含未成對代理碼。先讀來源也允許原地轉換。
        const std::size_t capacity_bytes=static_cast<std::size_t>(capacity)*(wide_target?2:1);
        const auto written=std::min(bytes,capacity_bytes)&~std::size_t{1};
        if(bytes/(wide_target?2:1)>INT_MAX)return finish(failed,0,0);
        if(written)memory.write(GuestAddress{dst},{reinterpret_cast<const std::uint8_t*>(input.data()),written});
        if(capacity && written<bytes)return finish(failed,wide_target?input_count:0,0);
        return finish(0,input_count,static_cast<std::int32_t>(bytes/(wide_target?2:1)));
    }
    UErrorCode error=U_ZERO_ERROR;
    Stream stream{from,to,{},{},{}};
    const auto saved=state.streams.find(mode_id);
    if(mode_id){
        if(saved==state.streams.end() || from!=saved->second.source || to!=saved->second.destination)return finish(failed,0,0);
        stream.kana=saved->second.kana;
        stream.decoder.reset(ucnv_clone(saved->second.decoder.get(),&error));
        stream.encoder.reset(ucnv_clone(saved->second.encoder.get(),&error));
    }else{
        if(automatic)source=detect(automatic,input);
        if(!source)return finish(failed,0,0);
        stream.decoder.reset(ucnv_open(source->encoding,&error));
        stream.encoder.reset(ucnv_open(to==50221?"JIS7":target->encoding,&error));
        if(U_SUCCESS(error)){
            ucnv_setToUCallBack(stream.decoder.get(),nls_replacement_callback,nullptr,nullptr,nullptr,&error);
            ucnv_setFallback(stream.encoder.get(),true);
            if(target->family!=1200)ucnv_setSubstString(stream.encoder.get(),u"?",1,&error);
        }
    }
    if(U_FAILURE(error))return finish(failed,0,0);

    const bool sizing=capacity==0;
    const std::size_t limit=static_cast<std::size_t>(capacity)*(wide_target?2:1);
    std::vector<std::uint8_t> prefix;
    std::size_t total=0;
    std::array<UChar,512> pivot{};
    auto pivot_read=pivot.data(),pivot_write=pivot.data();
    const char* cursor=input.data();
    do{
        std::array<char,2048> buffer;
        auto output=buffer.data();
        error=U_ZERO_ERROR;
        ucnv_convertEx(stream.encoder.get(),stream.decoder.get(),&output,buffer.data()+buffer.size(),
            &cursor,input.data()+bytes,pivot.data(),&pivot_read,&pivot_write,pivot.data()+pivot.size(),
            false,mode==0,&error);
        std::string_view produced(buffer.data(),static_cast<std::size_t>(output-buffer.data()));
        std::string kana_bytes;
        if(to==50221){kana_bytes=stream.kana.encode(produced);produced=kana_bytes;}
        const auto keep=std::min(produced.size(),limit-prefix.size());
        prefix.insert(prefix.end(),produced.begin(),produced.begin()+keep);
        total+=produced.size();
        if(total/(wide_target?2:1)>INT_MAX)return finish(failed,0,0);
    }while(error==U_BUFFER_OVERFLOW_ERROR);
    if(U_FAILURE(error))return finish(failed,0,0);
    memory.check(GuestAddress{dst_count},4,Access::Write);
    if(src_count)memory.check(GuestAddress{src_count},4,Access::Write);
    if(mode && !sizing)memory.check(GuestAddress{mode},4,Access::Write);
    if(!sizing && total>limit)trim_prefix(*target,prefix);
    if(!prefix.empty())memory.write(GuestAddress{dst},prefix);
    if(!sizing && total>limit)return finish(failed,wide_target?input_count:0,0);
    if(mode && !sizing){
        const auto id=state.publish(mode,std::move(stream));
        memory.store(GuestAddress{mode},32,id);
    }
    return finish(0,input_count,static_cast<std::int32_t>(total/(wide_target?2:1)));
}
}
