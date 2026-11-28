#pragma once
#include "crt_locale_exports.hpp"
#include "windows_locale_data.hpp"
#include "x64arm/windows_abi.hpp"
#include "x64arm/unicode.hpp"
#include <array>
#include <span>
#include <stdexcept>
#include <vector>

namespace x64arm::crt_time {
// 43 個窄字串依序為星期、月份、上午下午、日期與時間格式。
// 系統 MSVCRT 與 VC10 仍有 LCID；VC11 起改放地區名稱指標。
struct Layout {
    unsigned version{140};
    bool lcid() const {return version<110;}
    bool wide() const {return version==0 || version>=100;}
    bool narrow_formatter() const {return version<=90;}
    unsigned calendar(unsigned p) const {return 43*p+(lcid()?4:0);}
    unsigned wide_start(unsigned p) const {return (calendar(p)+8+p-1)&~(p-1);}
    unsigned header(unsigned p) const {return wide_start(p)+(wide()?43*p:0)+(lcid()?0:p);}
};
inline Layout layout(std::string_view module){
    const auto* provider=crt_locale_exports::provider(module);
    return {provider?provider->version:140U};
}
inline std::string_view runtime(unsigned version){
    if(version==60)return "msvcrt.dll";
    for(const auto& provider:crt_locale_exports::providers)
        if(provider.version==version)return provider.module;
    return "ucrtbase.dll";
}
inline std::optional<std::u16string> decode(std::string_view text,std::uint32_t page){
    std::u16string result;const auto bytes=std::span(reinterpret_cast<const std::uint8_t*>(text.data()),text.size());
    for(std::size_t at=0;at<bytes.size();){const auto decoded=windows_crt_decode(bytes.subspan(at),page);if(decoded.status!=CrtDecodedCharacter::Status::Complete || !decoded.bytes)return {};
        if(decoded.character<=0xffff)result.push_back(static_cast<char16_t>(decoded.character));else{const auto value=decoded.character-0x10000;result.push_back(static_cast<char16_t>(0xd800+(value>>10)));result.push_back(static_cast<char16_t>(0xdc00+(value&1023)));}at+=decoded.bytes;
    }return result;
}
inline std::vector<std::uint8_t> narrow_text(std::u16string_view text,std::uint32_t page){
    if(auto converted=windows_crt_encode(text,page))return std::move(*converted);
    std::vector<std::uint8_t> result;
    for(std::size_t i=0;i<text.size();){
        const std::size_t n=text[i]>=0xd800 && text[i]<=0xdbff && i+1<text.size() && text[i+1]>=0xdc00 && text[i+1]<=0xdfff?2:1;
        if(auto part=windows_crt_encode(text.substr(i,n),page))result.insert(result.end(),part->begin(),part->end());
        else result.push_back('?');
        i+=n;
    }
    return result;
}
struct Storage {
    std::vector<std::uint8_t> bytes;
    std::vector<unsigned> pointer_cells;
    unsigned pointer_bytes{};
    void put(std::size_t at,std::uint64_t value,unsigned width){for(unsigned i=0;i<width;++i)bytes.at(at+i)=static_cast<std::uint8_t>(value>>(8*i));}
    void append(unsigned cell,std::span<const std::uint8_t> text,unsigned alignment){
        if(bytes.size()%alignment)bytes.push_back(0);
        put(cell,bytes.size(),pointer_bytes);
        pointer_cells.push_back(cell);bytes.insert(bytes.end(),text.begin(),text.end());
    }
    void relocate(std::uint64_t base){
        for(const auto at:pointer_cells){std::uint64_t offset=0;for(unsigned i=0;i<pointer_bytes;++i)offset|=std::uint64_t{bytes[at+i]}<<(8*i);
            if(offset>UINT64_MAX-base || (pointer_bytes==4 && base+offset>UINT32_MAX))throw std::overflow_error("CRT 時間快照位址溢位");
            put(at,base+offset,pointer_bytes);
        }
    }
};
inline Storage encode(const CrtTimeData& data,const CrtLocaleCategory& category,unsigned p,Layout abi,
                      std::span<const std::uint64_t> shared_wide={}){
    Storage out;out.pointer_bytes=p;out.bytes.resize(abi.header(p));out.pointer_cells.reserve(87);
    if(abi.lcid())out.put(43*p,category.lcid?category.lcid:9,4);
    out.put(abi.calendar(p),data.calendar,4);
    out.put(abi.calendar(p)+4,data.classic?UINT32_MAX:1U,4);
    for(unsigned i=0;i<43;++i){
        auto narrow=narrow_text(data.fields[i],category.codepage);narrow.push_back(0);
        out.append(i*p,narrow,1);
    }
    if(abi.wide()){
        for(unsigned i=0;i<43;++i){
            const auto at=abi.wide_start(p)+i*p;
            if(shared_wide.empty())out.append(at,utf16_bytes(data.fields[i]),2);
            else out.put(at,shared_wide[i],p);
        }
    }
    if(!abi.lcid())out.append(abi.wide_start(p)+43*p,utf16_bytes(data.fields[43]),2);
    return out;
}
inline CrtTimeData read(const GuestMemory& memory,std::uint64_t pointer,unsigned p,Layout abi,
                        bool raw_narrow=false){
    const auto bits=static_cast<std::uint8_t>(p*8);
    const auto get=[&](unsigned at){return memory.load(GuestAddress{pointer+at},bits);};
    memory.check(GuestAddress{pointer},abi.header(p),Access::Read);
    CrtTimeData data;data.calendar=static_cast<std::uint32_t>(memory.load(GuestAddress{pointer+abi.calendar(p)},32));
    std::uint32_t page=0;
    if(abi.lcid()){
        const auto id=static_cast<std::uint32_t>(memory.load(GuestAddress{pointer+43*p},32));
        if(auto category=windows_crt_locale_id(id)){data.fields[43]=category->name;page=category->codepage;}
    }else if(const auto name=get(abi.wide_start(p)+43*p))data.fields[43]=read_utf16(memory,GuestAddress{name},4096);
    for(unsigned i=0;i<43;++i){
        if(abi.narrow_formatter()){
            const auto text=read_ansi(memory,get(i*p));
            if(raw_narrow){for(const char byte:text)data.fields[i].push_back(static_cast<unsigned char>(byte));}
            else data.fields[i]=decode(text,page).value_or(std::u16string{});
        }else data.fields[i]=read_utf16(memory,GuestAddress{get(abi.wide_start(p)+i*p)},4096);
    }
    return data;
}
}
