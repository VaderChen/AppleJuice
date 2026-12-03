#pragma once
#include <cstdint>

namespace x64arm {
// 配接器公布一個 UMA aperture。WDDM 區段編號從 1 開始，偏好清單每欄有 5 位元 ID 與 1 位元方向。
struct KmtAllocationPlacement {
    bool aperture{true},physical{},unmoveable{},top_down{};

    bool update(std::uint32_t segments,std::uint32_t preference,std::uint32_t flags,std::uint32_t mask){
        if((mask&~15U) || (flags&~3U))return false;
        auto next=*this;
        if(mask&1U)next.physical=flags&1U;
        if(mask&8U)next.unmoveable=flags&2U;
        if(mask&2U){
            if(segments>1)return false;
            next.aperture=segments!=0;
        }
        if(mask&4U){
            if(preference>>30)return false;
            bool selected=false;
            next.top_down=false;
            for(unsigned shift=0;shift<30;shift+=6){
                const auto slot=preference>>shift;
                const auto id=slot&31U;
                if(!id)continue;
                if(id!=1 || !next.aperture)return false;
                if(!selected)next.top_down=(slot&32U)!=0;
                selected=true;
            }
            next.prefer_aperture=selected;
        }
        if(!next.aperture && (next.physical || next.prefer_aperture))return false;
        *this=next;
        return true;
    }
    bool operator==(const KmtAllocationPlacement&)const=default;
private:
    bool prefer_aperture{};
};
}
