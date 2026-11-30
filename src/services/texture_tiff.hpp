// TIFF 6.0 的 IFD 偏移相對於檔頭。每頁只寫一個 strip，保留非預乘 RGBA。
#pragma once
#include <cstdint>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace x64arm::texture_image {
struct TiffPage {
    std::vector<std::uint8_t> bytes;
    std::uint32_t directory{},next_field{};
};

// TIFF LZW 以 MSB 優先封裝。碼寬依讀取端已收到的碼字數更新，包含最後的 EOI。
inline std::vector<std::uint8_t> tiff_lzw(std::span<const std::uint8_t> pixels){
    std::vector<std::uint8_t> result;
    std::unordered_map<std::uint32_t,unsigned> dictionary;
    dictionary.reserve(4096);
    unsigned width=9,next=258,decoder_next=258,pending=0,nbits=0;
    bool previous=false;
    const auto emit=[&](unsigned code){
        pending=(pending<<width)|code;nbits+=width;
        while(nbits>=8){nbits-=8;result.push_back(static_cast<std::uint8_t>(pending>>nbits));}
        pending&=(1U<<nbits)-1;
    };
    const auto data=[&](unsigned code){
        emit(code);
        if(previous && ++decoder_next==(1U<<width)-1 && width<12)++width;
        previous=true;
    };
    emit(256);
    if(!pixels.empty()){
        unsigned prefix=pixels.front();
        for(auto byte:pixels.subspan(1)){
            const auto key=(prefix<<8)|byte;
            const auto match=dictionary.find(key);
            if(match!=dictionary.end()){prefix=match->second;continue;}
            data(prefix);
            if(next<4095)dictionary.emplace(key,next++);
            else{
                emit(256);dictionary.clear();next=decoder_next=258;width=9;previous=false;
            }
            prefix=byte;
        }
        data(prefix);
    }
    emit(257);
    if(nbits)result.push_back(static_cast<std::uint8_t>(pending<<(8-nbits)));
    return result;
}
inline TiffPage tiff_page(std::uint32_t width,std::uint32_t height,std::span<const std::uint8_t> rgba,
                          std::uint32_t offset,unsigned compression){
    constexpr unsigned entries=11;
    const unsigned dir=offset?offset%2:8,link=dir+2+entries*12,bits=link+4,pixels=bits+8;
    const auto compressed=compression==5?tiff_lzw(rgba):std::vector<std::uint8_t>{};
    const auto strip=compression==5?std::span<const std::uint8_t>(compressed):rgba;
    if(std::uint64_t(offset)+pixels+strip.size()>UINT32_MAX)throw std::length_error("TIFF 超過 32 位元偏移範圍");
    TiffPage page{{},offset+dir,offset+link};
    auto& out=page.bytes;out.resize(pixels);
    const auto word=[&](unsigned at,unsigned value){out[at]=value&255;out[at+1]=(value>>8)&255;};
    const auto dword=[&](unsigned at,unsigned value){word(at,value);word(at+2,value>>16);};
    if(!offset){word(0,0x4949);word(2,42);dword(4,dir);}
    word(dir,entries);
    unsigned at=dir+2;
    const auto tag=[&](unsigned id,unsigned type,unsigned count,unsigned value){
        word(at,id);word(at+2,type);dword(at+4,count);dword(at+8,value);at+=12;
    };
    tag(256,4,1,width);tag(257,4,1,height);tag(258,3,4,offset+bits);
    tag(259,3,1,compression);tag(262,3,1,2);tag(273,4,1,offset+pixels);
    tag(277,3,1,4);tag(278,4,1,height);tag(279,4,1,static_cast<unsigned>(strip.size()));
    tag(284,3,1,1);tag(338,3,1,2);
    for(unsigned i=0;i<4;++i)word(bits+2*i,8);
    out.insert(out.end(),strip.begin(),strip.end());
    return page;
}
}
