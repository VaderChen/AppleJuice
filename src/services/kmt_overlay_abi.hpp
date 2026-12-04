#pragma once

#include "x64arm/windows_services.hpp"

namespace x64arm {
struct KmtOverlayAbi {
    const GuestMemory& memory;
    bool x86;

    unsigned pointer_size()const{return x86?4:8;}
    std::uint32_t word(std::uint64_t address)const{return static_cast<std::uint32_t>(memory.load(GuestAddress{address},32));}
    std::uint64_t pointer(std::uint64_t address)const{return memory.load(GuestAddress{address},x86?32:64);}
    GuiRect rect(std::uint64_t address)const{
        GuiRect result{};
        for(unsigned i=0;i<result.size();++i)result[i]=static_cast<std::int32_t>(word(address+4*i));
        return result;
    }

    struct DirtyRects {std::uint64_t address{};std::uint32_t count{};};

    bool identity_plane(std::uint64_t address,unsigned version,const GuiRect& extent,DirtyRects& dirty)const{
        // 三代結構共用三個 RECT、旋轉、混合、dirty 矩形及同一指標位置。
        const auto flags=word(address);
        dirty.count=word(address+60);
        if(dirty.count){
            dirty.address=pointer(address+64);
            if(!dirty.address || dirty.count>16384)throw std::invalid_argument("MPO 更新區域無效");
            memory.check(GuestAddress{dirty.address},dirty.count*16,Access::Read);
        }
        const auto clip=rect(address+36);
        const auto tail=address+64+pointer_size();
        if((flags & ~(version==3?7U:3U)) || (flags & 3U) || rect(address+4)!=extent ||
           rect(address+20)!=extent || (clip!=extent && clip!=GuiRect{}) ||
           word(address+52)!=1 || word(address+56))return false;
        for(unsigned i=0;i<dirty.count;++i){
            const auto rect_at=rect(dirty.address+i*16);
            if(rect_at[0]<extent[0] || rect_at[1]<extent[1] || rect_at[2]>extent[2] || rect_at[3]>extent[3] ||
               rect_at[0]>=rect_at[2] || rect_at[1]>=rect_at[3])throw std::invalid_argument("MPO 更新矩形超出來源");
        }
        if(version==3)return !word(tail) && word(tail+4)<=2;
        for(unsigned i=0;i<6;++i)if(word(tail+4*i))return false;
        return word(tail+24)<=2 && (version==1 || !word(tail+28));
    }

    bool identity_post_composition(std::uint64_t address,const GuiRect& extent)const{
        return !word(address) && rect(address+4)==extent && rect(address+20)==extent && word(address+36)==1;
    }
};
}
