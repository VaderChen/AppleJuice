#pragma once
#include "x64arm/host_services.hpp"
#include "x64arm/memory.hpp"
#include <algorithm>

namespace x64arm::crt_exit {
// 啟動時靜態匯入與客體 CRT 呼叫共用這三個指標。載入器登記不需要已建立的 TEB。
struct Table {
    GuestMemory& memory;
    GuestAddress address;
    std::uint8_t bits;
    unsigned stride;
    std::uint64_t begin,end,limit,budget;

    Table(GuestMemory& guest,GuestAddress at,bool win32)
        :memory(guest),address(at),bits(win32?32:64),stride(bits/8){
        memory.check(address,3*stride,Access::Write);
        begin=read(0);end=read(1);limit=read(2);
        budget=std::min<std::uint64_t>(memory.limit(),win32?UINT32_MAX:UINT64_MAX)/stride*stride;
        if(end<begin || limit<end || (end-begin)%stride || (limit-begin)%stride || limit-begin>budget)
            throw HostCallFault("CRT 退出表範圍無效");
    }
    std::uint64_t read(unsigned i)const{return memory.load(GuestAddress{address.value+i*stride},bits);}
    void write(unsigned i,std::uint64_t value)const{memory.store(GuestAddress{address.value+i*stride},bits,value);}

    template<class Allocate,class Free> bool append(std::uint64_t callback,Allocate allocate,Free release){
        if(end==limit){
            const auto size=end-begin;
            const auto capacity=std::min(budget,std::max<std::uint64_t>(16U*stride,size+std::min(size,budget-size)));
            if(capacity<=size)return false;
            if(size)memory.check(GuestAddress{begin},size,Access::Read);
            const auto next=allocate(capacity);
            if(!next)return false;
            if(size)memory.move(GuestAddress{next},GuestAddress{begin},size);
            const auto old=begin;
            begin=next;end=next+size;limit=next+capacity;
            write(0,begin);write(2,limit);
            if(old)release(old);
        }
        memory.store(GuestAddress{end},bits,callback);
        end+=stride;write(1,end);
        return true;
    }
};
}
