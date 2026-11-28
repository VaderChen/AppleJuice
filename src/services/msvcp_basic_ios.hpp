#pragma once
#include "msvcp_ios_access.hpp"

namespace x64arm::msvcp_basic_ios {
constexpr unsigned count(unsigned version){return version==60?2U:3U;}
constexpr unsigned table_words(unsigned version){return version==110?4U:2U;}
constexpr unsigned stride(msvcp_ios::Layout layout){
    const unsigned alignment=layout.version>=100?8U:layout.pointer_bytes;
    return (layout.fill()+2+alignment-1)&~(alignment-1);
}
// 近代 CRT 的空建構物件可直接交給共用的解構路徑；不寫入最後成員後方的衍生類別空間。
template<class Memory> inline void construct_default(const Memory& mem,typename Memory::Word self,
        msvcp_ios::Layout layout,unsigned width,typename Memory::Word table){
    if(layout.version>=110){
        for(unsigned at=layout.pointer_bytes;at<layout.fill();at+=layout.pointer_bytes)
            mem.put_pointer(self+at,0);
        mem.write_unit(self+layout.fill(),width,0);
    }
    mem.put_pointer(self,table);
}
constexpr unsigned conversion_slot(unsigned version,unsigned kind,bool narrow){
    const unsigned widen=(kind?10U:6U)+(version>=110?2U:0U);
    return widen+(narrow?(version==80 || version==90?3U:2U):0U);
}
}
