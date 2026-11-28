#pragma once
#include "x64arm/windows_services.hpp"
#include "msvcp_string_capacity.hpp"
#include "msvcp_string_storage.hpp"

namespace x64arm {
// 宿主備援與常駐入口共用客體字串版面。只有更換配置須向引擎取得新的 Windows 堆空間。
struct WindowsServices::MsvcpStringMemory {
    using Word=std::uint64_t;
    WindowsServices& services;
    GuestMemory& memory;
    GuestState& state;
    unsigned word_bytes,width;
    Word largest;
    Word word(Word at) const {return memory.load(GuestAddress{at},static_cast<std::uint8_t>(8*word_bytes));}
    void put_word(Word at,Word value) const {memory.store(GuestAddress{at},static_cast<std::uint8_t>(8*word_bytes),value);}
    unsigned byte(Word at) const {return static_cast<unsigned>(memory.load(GuestAddress{at},8));}
    void put_byte(Word at,unsigned value) const {memory.store(GuestAddress{at},8,value);}
    unsigned unit(Word at) const {return static_cast<unsigned>(memory.load(GuestAddress{at},static_cast<std::uint8_t>(8*width)));}
    void put_unit(Word at,unsigned value) const {memory.store(GuestAddress{at},static_cast<std::uint8_t>(8*width),value);}
    void move(Word dst,Word src,Word bytes) const {if(bytes)memory.move(GuestAddress{dst},GuestAddress{src},bytes);}
    void fill(Word at,Word count,unsigned value) const {
        if(!count)return;
        if(width==1 || static_cast<std::uint8_t>(value)==static_cast<std::uint8_t>(value>>8))
            memory.fill(GuestAddress{at},static_cast<std::uint8_t>(value),count*width);
        else{
            memory.check(GuestAddress{at},count*width,Access::Write);
            for(Word i=0;i<count;++i)put_unit(at+i*width,value);
        }
    }
    Word allocate(Word bytes) const {return services.allocate_heap(memory,bytes);}
    void release(Word address) const {
        if(!services.free_heap(memory,address,state))throw HostCallFault("字串緩衝區不是有效的客體 CRT 配置");
    }
    void relocate(Word object,Word request,bool counted) const {
        const Word storage_slot=object+word_bytes;
        const Word length_slot=storage_slot+(counted?word_bytes:16);
        const Word previous_size=word(length_slot),previous_cap=word(length_slot+word_bytes);
        const Word local_cap=16/width-1;
        const Word previous=counted || previous_cap>local_cap?word(storage_slot):storage_slot;
        const Word limit=msvcp_string_abi::maximum(largest,width,counted);
        if(request>limit)length_error();
        memory.check(GuestAddress{storage_slot},length_slot+2*word_bytes-storage_slot,Access::Write);
        const unsigned refs=counted && previous?byte(previous-1):0;
        if(counted && refs && refs!=255)memory.check(GuestAddress{previous-1},1,Access::Write);
        Word cap=counted?msvcp_string_capacity::rounded(request,31,limit):
                         msvcp_string_capacity::grow(request,previous_cap,local_cap,limit);
        const unsigned extra=counted?2:1;
        Word allocation=services.allocate_heap(memory,(cap+extra)*width);
        if(!allocation && cap!=request){cap=request;allocation=services.allocate_heap(memory,(cap+extra)*width);}
        if(!allocation)throw MsvcExceptionKind::BadAlloc;
        const Word address=allocation+(counted?width:0);
        const Word keep=std::min(previous_size,cap);
        try{
            move(address,previous,keep*width);
            put_unit(address+keep*width,0);
            if(counted)put_byte(address-1,0);
            if(counted && previous){
                if(refs && refs!=255)put_byte(previous-1,refs-1);
                else release(previous-width);
            }else if(!counted && previous_cap>local_cap)release(previous);
        }catch(...){services.free_heap(memory,allocation,state);throw;}
        put_word(storage_slot,address);
        put_word(length_slot,keep);
        put_word(length_slot+word_bytes,cap);
    }
    [[noreturn]] static void range_error(){throw MsvcExceptionKind::OutOfRange;}
    [[noreturn]] static void length_error(){throw MsvcExceptionKind::LengthError;}
};
}
