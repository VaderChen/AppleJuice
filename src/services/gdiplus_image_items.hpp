#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace x64arm::gdiplus_items {
using Bytes=std::span<const std::uint8_t>;
struct Item {
    std::array<std::uint8_t,11> description{};
    std::uint32_t position{};
    std::vector<std::uint8_t> data;
};
using Items=std::vector<Item>;

inline unsigned description_size(unsigned format){
    switch(format){case 0xae:return 1;case 0xaf:return 4;case 0xb0:return 11;default:return 0;}
}
inline Bytes take(Bytes& source,std::size_t size){
    if(size>source.size())throw std::invalid_argument("GDI+ 影像中繼資料的區塊越界");
    const auto result=source.first(size);
    source=source.subspan(size);
    return result;
}
inline Item& add(Items& items,Bytes description,unsigned position){
    auto& item=items.emplace_back();
    std::ranges::copy(description,item.description.begin());
    item.position=position;
    return item;
}
inline void png(Items& items,Bytes source){
    take(source,8);
    unsigned position=0;
    while(!source.empty()){
        const auto length=take(source,4);
        const auto size=(std::uint32_t{length[0]}<<24)|(std::uint32_t{length[1]}<<16)|
                        (std::uint32_t{length[2]}<<8)|length[3];
        const auto name=take(source,4),data=take(source,size);
        take(source,4); // CRC；像素解碼已經由原生解碼器完成。
        const std::string_view type{reinterpret_cast<const char*>(name.data()),4};
        if(type=="IEND")return;
        if(type=="PLTE")position=1;
        else if(type=="IDAT")position=2;
        else if(name[0]&0x20)add(items,name,position).data.assign(data.begin(),data.end());
    }
    throw std::invalid_argument("PNG 缺少結尾區塊");
}
inline void jpeg(Items& items,Bytes source){
    take(source,2);
    bool in_scan=false;
    while(!source.empty()){
        if(in_scan){
            const auto marker=std::find(source.begin(),source.end(),0xff);
            source=source.subspan(static_cast<std::size_t>(marker-source.begin()));
        }
        if(take(source,1)[0]!=0xff)throw std::invalid_argument("JPEG 標記無效");
        while(!source.empty() && source.front()==0xff)take(source,1);
        const auto name=take(source,1);
        const auto marker=name[0];
        if(marker==0xd9)return;
        if((!marker || (marker>=0xd0 && marker<=0xd7)) && in_scan)continue;
        if(marker==1)continue;
        const auto length=take(source,2);
        const unsigned size=(unsigned{length[0]}<<8)|length[1];
        if(size<2)throw std::invalid_argument("JPEG 標記長度無效");
        const auto data=take(source,size-2);
        if((marker>=0xe0 && marker<=0xef) || marker==0xfe)add(items,name,0).data.assign(data.begin(),data.end());
        in_scan=marker==0xda || (in_scan && marker==0xdc);
    }
    throw std::invalid_argument("JPEG 缺少結尾標記");
}
inline void gif_blocks(Bytes& source,Item* item=nullptr){
    for(;;){
        const auto size=take(source,1)[0];
        if(!size)return;
        const auto data=take(source,size);
        if(item)item->data.insert(item->data.end(),data.begin(),data.end());
    }
}
inline void gif(Items& items,Bytes source){
    const auto palette=[&](unsigned flags){
        if(flags&0x80)take(source,std::size_t{6}<<(flags&7));
    };
    const auto header=take(source,13);
    palette(header[10]);
    unsigned position=0;
    while(!source.empty()){
        switch(take(source,1)[0]){
        case 0x3b:return;
        case 0x2c:{
            const auto descriptor=take(source,9);
            palette(descriptor[8]);
            take(source,1); // LZW 最小碼長。
            gif_blocks(source);
            position=2;
            break;
        }
        case 0x21:{
            const auto label=take(source,1)[0];
            if(label==0xff){
                const auto size=take(source,1)[0];
                const auto name=take(source,size);
                if(size!=11)throw std::invalid_argument("GIF 應用程式識別碼長度無效");
                gif_blocks(source,&add(items,name,position));
            }else gif_blocks(source);
            break;
        }
        default:throw std::invalid_argument("GIF 區塊種類無效");
        }
    }
    throw std::invalid_argument("GIF 缺少結尾標記");
}
inline Items read(unsigned format,Bytes source){
    Items items;
    switch(format){case 0xae:jpeg(items,source);break;case 0xaf:png(items,source);break;case 0xb0:gif(items,source);break;}
    return items;
}
}
