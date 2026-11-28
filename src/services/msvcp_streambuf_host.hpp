#pragma once
#include "msvcp_streambuf_io.hpp"
#include "x64arm/memory.hpp"
#include <bit>

namespace x64arm::msvcp_streambuf {
struct HostMemory {
    using Word=std::uint64_t;
    GuestMemory& guest;
    std::uint8_t bits;
    Word pointer(Word at)const{return guest.load(GuestAddress{at},bits);}
    void put_pointer(Word at,Word n)const{guest.store(GuestAddress{at},bits,n);}
    int count(Word at)const{return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(guest.load(GuestAddress{at},32)));}
    void put_count(Word at,unsigned n)const{guest.store(GuestAddress{at},32,n);}
    Word number(Word at,unsigned size)const{return guest.load(GuestAddress{at},static_cast<std::uint8_t>(8*size));}
    void put_number(Word at,unsigned size,Word value)const{guest.store(GuestAddress{at},static_cast<std::uint8_t>(8*size),value);}
    unsigned read_unit(Word at,unsigned width)const{return static_cast<unsigned>(guest.load(GuestAddress{at},static_cast<std::uint8_t>(width*8)));}
    void write_unit(Word at,unsigned width,unsigned n)const{guest.store(GuestAddress{at},static_cast<std::uint8_t>(width*8),n);}
    void move(Word dst,Word src,Word bytes)const{guest.move(GuestAddress{dst},GuestAddress{src},static_cast<std::size_t>(bytes));}
};
// 舊 facet 的參考計數是 size_t，最大值代表永久持有。與其他客體執行緒共用同一格。
inline bool adjust_legacy_reference(const HostMemory& mem,std::uint64_t facet,bool acquire){
    const auto at=GuestAddress{facet+mem.bits/8U};
    const auto maximum=mem.bits==32?std::uint64_t{UINT32_MAX}:UINT64_MAX;
    auto n=mem.guest.load(at,mem.bits);
    for(;;){
        if(n==maximum)return false;
        if(!n && !acquire)return true;
        const auto next=acquire?n+1:n-1;
        const auto seen=mem.guest.atomic_rmw(at,mem.bits,GuestMemory::AtomicRmw::CompareExchange,next,n);
        if(seen==n)return next==0;
        n=seen;
    }
}

}
