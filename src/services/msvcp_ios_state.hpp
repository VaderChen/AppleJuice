#pragma once
#include "msvcp_ios_access.hpp"

namespace x64arm::msvcp_ios {
enum class Change {None,ClearBase,SetBase,ClearStream,SetStream,Exceptions,Buffer};
template<class Word> struct StateResult {Word previous;unsigned exception;};

// 寫回遮罩、緩衝區與狀態後才判定是否拋出；回到 catch 時可立即讀取改變後的物件。
template<class Memory>
inline StateResult<typename Memory::Word> change_state(const Memory& memory,typename Memory::Word self,
                                                       Layout layout,Change op,typename Memory::Word argument){
    using Word=typename Memory::Word;
    const unsigned mask=layout.version<71?7U:23U;
    const Word state=self+layout.state(),exceptions=state+4;
    unsigned value=static_cast<unsigned>(argument);
    Word previous=0;
    if(op==Change::SetBase || op==Change::SetStream){
        if(!value)return {0,0};
        value|=static_cast<unsigned>(memory.count(state));
    }else if(op==Change::Exceptions){
        memory.put_count(exceptions,value&mask);
        value=static_cast<unsigned>(memory.count(state));
    }else if(op==Change::Buffer){
        previous=memory.pointer(self+layout.buffer());
        memory.put_pointer(self+layout.buffer(),argument);
        value=argument?0U:4U;
    }
    if((op==Change::SetStream || op==Change::ClearStream) && !memory.pointer(self+layout.buffer()))value|=4U;
    value&=mask;
    memory.put_count(state,value);
    return {previous,value&static_cast<unsigned>(memory.count(exceptions))};
}
constexpr unsigned state_profile(unsigned version){
    return version>=120?120:version>=100?100:version>=80?90:version;
}
}
