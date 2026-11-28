#pragma once

namespace x64arm::msvcp_ios {
struct Layout {
    unsigned pointer_bytes,version;
    constexpr unsigned state()const{
        if(version<71)return pointer_bytes;
        return pointer_bytes==8?16U:version<100?8U:12U;
    }
    constexpr unsigned buffer()const{
        return pointer_bytes==8?72U:version<100?40U:56U;
    }
    constexpr unsigned flags()const{return state()+8;}
    constexpr unsigned format_mask()const{return version<71?0x7fffU:0xffffU;}
    constexpr unsigned count_bytes()const{return version<100?pointer_bytes:8U;}
    constexpr unsigned precision()const{return (flags()+4+count_bytes()-1)&~(count_bytes()-1);}
    constexpr unsigned width()const{return precision()+count_bytes();}
    constexpr unsigned locale()const{
        if(version<71)return width()+3*pointer_bytes;
        return pointer_bytes==8?64U:version<100?36U:48U;
    }
    constexpr unsigned tie()const{return buffer()+pointer_bytes;}
    constexpr unsigned fill()const{return tie()+pointer_bytes;}
};

enum class FlagManip {Base,Set,Reset};
constexpr unsigned apply_flags(Layout layout,FlagManip op,unsigned old,unsigned value){
    if(op==FlagManip::Reset)return old&~value;
    if(op==FlagManip::Set)return (old&~value)|(value&layout.format_mask());
    const unsigned base=value==8?0x400U:value==10?0x200U:value==16?0x800U:0;
    return (old&~0xe00U)|base;
}

enum class Accessor {
    None,Buffer,SetBuffer,Tie,ExchangeTie,Fill,ExchangeFill,
    State,Exceptions,Good,Eof,Fail,Bad,Valid,ValidPointer,InputCount,
    Flags,ExchangeFlags,OrFlags,MaskFlags,UnsetFlags,Precision,ExchangePrecision,Width,ExchangeWidth
};
constexpr bool formatting(Accessor op){return op>=Accessor::Flags;}
constexpr bool returns_count(Accessor op){return op>=Accessor::Precision;}

// basic_istream 的虛擬基底指標後方，_Chcount 依 streamsize 對齊。
template<class Memory>
inline unsigned long long input_count(const Memory& memory,typename Memory::Word self,Layout layout){
    const unsigned size=layout.count_bytes();
    return memory.number(self+size,size);
}

template<class Memory>
inline unsigned long long format(const Memory& memory,typename Memory::Word self,Layout layout,
                                 Accessor member,unsigned long long value,unsigned mask=0){
    if(returns_count(member)){
        const bool precision=member==Accessor::Precision || member==Accessor::ExchangePrecision;
        const auto at=self+(precision?layout.precision():layout.width());
        const unsigned size=layout.count_bytes();
        const auto old=memory.number(at,size);
        if(member==Accessor::ExchangePrecision || member==Accessor::ExchangeWidth){
            // VC6 的 precision 接受有號 int，即使 streamsize 是 64 位。
            if(precision && layout.version==60 && size==8)
                value=static_cast<unsigned long long>(static_cast<long long>(static_cast<int>(value)));
            memory.put_number(at,size,value);
        }
        return old;
    }
    const auto at=self+layout.flags();
    const unsigned old=static_cast<unsigned>(memory.count(at));
    const unsigned bits=static_cast<unsigned>(value),accepted=bits&layout.format_mask();
    switch(member){
    case Accessor::Flags:return old;
    case Accessor::ExchangeFlags:memory.put_count(at,accepted);break;
    case Accessor::OrFlags:memory.put_count(at,old|accepted);break;
    case Accessor::MaskFlags:memory.put_count(at,(old&~mask)|(accepted&mask));break;
    case Accessor::UnsetFlags:memory.put_count(at,old&~bits);return 0;
    default:__builtin_unreachable();
    }
    return old;
}

// set_rdbuf 只寫指標。更換 tie 或 fill 要先讀回舊值，兩種寬字元都只讀寫 16 位。
template<class Memory>
inline typename Memory::Word access(const Memory& memory,typename Memory::Word self,Layout layout,
                                    unsigned width,Accessor member,typename Memory::Word argument){
    using Word=typename Memory::Word;
    switch(member){
    case Accessor::Buffer:return memory.pointer(self+layout.buffer());
    case Accessor::SetBuffer:memory.put_pointer(self+layout.buffer(),argument);return 0;
    case Accessor::Tie:return memory.pointer(self+layout.tie());
    case Accessor::ExchangeTie:{
        const Word old=memory.pointer(self+layout.tie());
        memory.put_pointer(self+layout.tie(),argument);
        return old;
    }
    case Accessor::Fill:return memory.read_unit(self+layout.fill(),width);
    case Accessor::ExchangeFill:{
        const auto old=memory.read_unit(self+layout.fill(),width);
        memory.write_unit(self+layout.fill(),width,static_cast<unsigned>(argument));
        return old;
    }
    case Accessor::Exceptions:return static_cast<unsigned>(memory.count(self+layout.state()+4));
    default:break;
    }
    const unsigned state=static_cast<unsigned>(memory.count(self+layout.state()));
    switch(member){
    case Accessor::State:return state;
    case Accessor::Good:return state==0;
    case Accessor::Eof:return (state&1)!=0;
    case Accessor::Fail:return (state&6)!=0;
    case Accessor::Bad:return (state&4)!=0;
    case Accessor::Valid:return (state&6)==0;
    case Accessor::ValidPointer:return (state&6)==0?self:0;
    default:__builtin_unreachable();
    }
}
}
