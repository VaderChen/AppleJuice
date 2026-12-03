#pragma once
#include "ansi_codepage.hpp"
#include "x64arm/readonly_files.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace x64arm::msi {
// MS-SHLLINK 2.1 至 2.5。沿用沙箱開啟的檔案描述元，只讀取區段標頭及 Darwin 的定長資料。
inline std::optional<std::u16string> shortcut_descriptor(const HostFile& file,std::uint64_t size) {
    std::array<std::uint8_t,8192> cache;
    std::uint64_t cursor=0,cache_start=0;
    std::size_t cached=0;
    const auto take=[&](std::span<std::uint8_t> out){
        if(out.size()>size-cursor)return false;
        while(!out.empty()){
            if(cursor-cache_start>=cached){
                cache_start=cursor;
                const auto bytes=static_cast<std::size_t>(std::min<std::uint64_t>(cache.size(),size-cursor));
                const auto io=file.read(std::span{cache}.first(bytes),cursor);
                if(io.error || !io.bytes || io.bytes>bytes)return false;
                cached=static_cast<std::size_t>(io.bytes);
            }
            const auto offset=static_cast<std::size_t>(cursor-cache_start);
            const auto bytes=std::min(out.size(),cached-offset);
            std::copy_n(cache.data()+offset,bytes,out.data());
            cursor+=bytes;
            out=out.subspan(bytes);
        }
        return true;
    };
    const auto skip=[&](std::uint64_t bytes){
        if(bytes>size-cursor)return false;
        cursor+=bytes;return true;
    };
    const auto word=[](const std::uint8_t* p){return std::uint32_t(p[0])|(std::uint32_t(p[1])<<8);};
    const auto dword=[&](const std::uint8_t* p){return word(p)|(word(p+2)<<16);};
    constexpr std::array<std::uint8_t,16> shell_link_clsid{
        1,0x14,2,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
    std::array<std::uint8_t,76> header;
    if(!take(header) || dword(header.data())!=header.size() ||
       !std::equal(shell_link_clsid.begin(),shell_link_clsid.end(),header.begin()+4))return {};
    const auto flags=dword(header.data()+20);
    std::array<std::uint8_t,2> length;
    if(flags&1u){ // LinkTargetIDList 的長度含末尾的 TerminalID。
        if(!take(length))return {};
        const auto bytes=word(length.data());
        if(bytes<2 || !skip(bytes-2) || !take(length) || word(length.data()))return {};
    }
    if(flags&2u){
        std::array<std::uint8_t,8> info;
        if(!take(info))return {};
        const auto bytes=dword(info.data()),header_size=dword(info.data()+4);
        if((header_size!=0x1c && header_size<0x24) || header_size>bytes || !skip(bytes-info.size()))return {};
    }
    const unsigned unit=(flags&0x80u)?2u:1u;
    for(unsigned field:{4u,8u,16u,32u,64u}){ // Name、RelativePath、WorkingDir、Arguments、IconLocation
        if((flags&field) && (!take(length) || !skip(word(length.data())*unit)))return {};
    }

    std::optional<std::u16string> result;
    std::array<std::uint8_t,4> field;
    // 每個非終止區塊至少前進 8 bytes；連續的小區塊共用上述讀取快取。
    while(cursor<size){
        if(!take(field))return {};
        const auto bytes=dword(field.data());
        if(bytes<4)return result; // TerminalBlock
        if(bytes<8 || bytes-4>size-cursor || !take(field))return {};
        if(dword(field.data())!=0xa0000006u){
            if(!skip(bytes-8))return {};
            continue;
        }
        if(result || bytes!=0x314)return {};
        std::array<std::uint8_t,260> ansi;
        std::array<std::uint8_t,520> wide;
        if(!take(ansi) || !take(wide))return {};
        std::u16string value;
        std::size_t at=0;
        for(;at<wide.size();at+=2){
            const auto c=word(wide.data()+at);
            if(!c)break;
            value.push_back(static_cast<char16_t>(c));
        }
        if(at==wide.size())return {};
        if(value.empty()){
            const auto end=std::find(ansi.begin(),ansi.end(),0);
            if(end==ansi.end() || end==ansi.begin())return {};
            value=ansi_to_utf16_lossy({reinterpret_cast<const char*>(ansi.data()),static_cast<std::size_t>(end-ansi.begin())});
        }
        result=std::move(value);
    }
    return {};
}
}
