#pragma once
#include "ansi_codepage.hpp"
#include "x64arm/readonly_files.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_fonts.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

namespace x64arm::scalable_font {
inline void put(std::vector<std::uint8_t>& bytes,std::size_t at,std::uint64_t value,unsigned width=2){
    for(unsigned i=0;i<width;++i)bytes.at(at+i)=static_cast<std::uint8_t>(value>>(8*i));
}
struct Directory {std::vector<std::uint8_t> bytes;std::size_t used;};
inline Directory directory(const NativeFontFace& face,bool hidden){
    // FONTDIR 的 FONTINFO 欄位採單位元組對齊，隨後依序為裝置、家族、全名與樣式。
    Directory d{std::vector<std::uint8_t>(251),118};
    auto& b=d.bytes;
    put(b,0,1);put(b,4,0x200);put(b,6,149,4);put(b,70,hidden?0x4083:0x4003);
    const auto scaled=[&](int units){return static_cast<unsigned>(std::clamp(std::lround(100.0*units/std::max(1,face.em)),0L,65535L));};
    put(b,72,static_cast<unsigned>(face.em));put(b,74,72);put(b,76,72);
    put(b,78,scaled(face.ascent));put(b,80,scaled(face.ascent+face.descent-face.em));put(b,82,scaled(face.line_gap));
    b[84]=face.italic;put(b,87,static_cast<unsigned>(face.weight));b[89]=face.signature[4]&1U?0:1;
    put(b,92,scaled(face.ascent+face.descent));b[94]=static_cast<std::uint8_t>(face.family_class|4U|(face.fixed_pitch?0U:1U));
    put(b,95,scaled(face.average_width));put(b,97,scaled(face.maximum_width));
    b[99]=static_cast<std::uint8_t>(std::min<unsigned>(face.first_character,255));
    b[100]=static_cast<std::uint8_t>(std::min<unsigned>(face.last_character,255));
    b[101]=static_cast<std::uint8_t>(face.default_character);b[102]=static_cast<std::uint8_t>(face.break_character);put(b,109,118,4);
    for(const auto* field:{&face.family,&face.full_name,&face.style}){
        auto name=*field;
        auto text=utf16_to_ansi(name);
        while(text.size()>31 && !name.empty()){
            const auto last=name.back();name.pop_back();
            if(last>=0xdc00 && last<=0xdfff && !name.empty())name.pop_back();
            text=utf16_to_ansi(name);
        }
        std::copy(text.begin(),text.end(),b.begin()+static_cast<std::ptrdiff_t>(d.used));d.used+=text.size()+1;
    }
    return d;
}
inline std::vector<std::uint8_t> image(const Directory& d,std::string_view path,std::string_view face){
    // 無程式碼的 Windows NE library，兩筆真正的 NE 資源。位址及長度以 16 bytes 為單位。
    constexpr unsigned ne=64,table=ne+64,restab=table+52;
    std::vector<std::uint8_t> b(restab);
    const auto append=[&](std::string_view text){b.insert(b.end(),text.begin(),text.end());};
    const auto name=[&](std::string_view str){const auto n=std::min<std::size_t>(str.size(),255);b.push_back(static_cast<std::uint8_t>(n));append(str.substr(0,n));};
    const auto zeros=[&](unsigned n){b.resize(b.size()+n);};
    const auto leaf=path.substr(path.find_last_of("\\/")+1);const auto stem=leaf.substr(0,leaf.find_last_of('.'));
    put(b,0,0x5a4d);put(b,8,4);put(b,24,0x40);put(b,60,ne,4);
    put(b,ne,0x454e);b[ne+2]=5;put(b,ne+12,0x8000);put(b,ne+34,64);put(b,ne+36,64);
    put(b,ne+38,restab-ne);put(b,ne+50,4);put(b,ne+52,2);b[ne+54]=2;put(b,ne+62,0x300);
    name(stem);zeros(3);
    put(b,ne+40,b.size()-ne);put(b,ne+42,b.size()-ne);name(leaf);
    put(b,ne+4,b.size()-ne);put(b,ne+6,2);zeros(2);
    const auto nonresident=b.size();put(b,ne+44,nonresident,4);name(std::string("FONTRES:")+std::string(face));zeros(3);
    put(b,ne+32,b.size()-nonresident);
    put(b,table,4);put(b,table+2,0x8007);put(b,table+4,1);put(b,table+16,44);
    put(b,table+22,0x80cc);put(b,table+24,1);put(b,table+36,0x8001);
    b[table+44]=7;constexpr std::string_view fontdir="FONTDIR";std::copy(fontdir.begin(),fontdir.end(),b.begin()+table+45);
    const auto add=[&](unsigned row,std::span<const std::uint8_t> payload){
        b.resize((b.size()+15)&~std::size_t{15});put(b,row,b.size()/16);put(b,row+2,(payload.size()+15)/16);put(b,row+4,0x0c50);
        b.insert(b.end(),payload.begin(),payload.end());
    };
    std::vector<std::uint8_t> target(path.begin(),path.end());target.push_back(0);
    add(table+30,target);add(table+10,d.bytes);b.resize((b.size()+15)&~std::size_t{15});
    put(b,2,b.size()%512);put(b,4,(b.size()+511)/512);return b;
}
struct Reference {std::string path;bool hidden{};};
inline std::optional<Reference> reference(std::span<const std::uint8_t> b){
    const auto word=[&](std::size_t i)->unsigned{return b[i]|(unsigned(b[i+1])<<8);};
    if(b.size()<64 || word(0)!=0x5a4d)return {};
    const std::size_t ne=word(60)|(std::uint32_t(word(62))<<16);
    if(ne>b.size()-64 || word(ne)!=0x454e)return {};
    const auto table=ne+word(ne+36),end=ne+word(ne+38);
    if(end>b.size() || table+2>end || word(table)>16)return {};
    const auto shift=word(table);Reference ref;bool directory_found=false;
    for(auto at=table+2;at+2<=end;){
        const auto type=word(at);if(!type)break;
        if(at+8>end)return {};
        const auto n=word(at+2);at+=8;if(n>(end-at)/12)return {};
        for(unsigned i=0;i<n;++i,at+=12){
            const std::size_t offset=std::size_t(word(at))<<shift,length=std::size_t(word(at+2))<<shift;
            if(offset>b.size() || length>b.size()-offset)return {};
            auto payload=b.subspan(offset,length);
            if(type==0x8007 && length>=72){directory_found=true;ref.hidden=(payload[70]&0x80)!=0;}
            if(type==0x80cc && word(at+6)==0x8001){
                const auto zero=std::ranges::find(payload,0);
                if(zero==payload.end() || zero==payload.begin())return {};
                ref.path.assign(payload.begin(),zero);
            }
        }
    }
    if(!directory_found || ref.path.empty())return {};
    return ref;
}
inline FileSnapshot open_target(ReadOnlyFiles& files,const Reference& ref){
    auto path=ansi_to_utf8(ref.path);
    if(path.find_first_of("\\/:")!=path.npos)return files.open(path);
    FileSnapshot file;
    for(const auto* dir:{"C:\\Windows\\Fonts\\","C:\\Windows\\System\\","C:\\Windows\\System32\\","C:\\Windows\\"}){
        file=files.open(dir+path);if(file.error!=2 && file.error!=3)break;
    }
    return file;
}
}
