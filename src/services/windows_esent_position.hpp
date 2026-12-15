#pragma once
#include "windows_esent_data.hpp"

namespace x64arm::ese_api {

inline void set_sequential(EsentState::Cursor& cursor,std::uint32_t flags) {
    using Scan=EsentState::Scan;
    if(flags&1)cursor.scan=Scan::Forward;
    else if(flags&2)cursor.scan=Scan::Backward;
    else if(cursor.scan==Scan::Off)cursor.scan=Scan::Adaptive;
}

// 資料在記憶體中，預讀只需核對引數與鍵順序；回傳實際處理的鍵數。
inline void preread_keys(EsentState& bridge,EsentState::Cursor& cursor,GuestMemory& memory,const WindowsCall& args,std::uint8_t bits) {
    const auto pointers=args(2),sizes=args(3),result=args(5);
    const auto count=static_cast<std::uint32_t>(args(4)),flags=static_cast<std::uint32_t>(args(6));
    if(result)memory.store(GuestAddress{result},32,0);
    require(pointers && sizes && count && count<=INT32_MAX);
    require(flags==1 || flags==2,-900);
    const unsigned stride=bits/8;
    memory.check(GuestAddress{pointers},std::uint64_t{count}*stride,Access::Read);
    memory.check(GuestAddress{sizes},std::uint64_t{count}*4,Access::Read);
    const auto& table=table_of(bridge,cursor);
    const auto* primary=table.def.primary();const auto most=primary?primary->key_most:4U;
    esent::Binary previous,key;
    for(std::uint64_t i=0;i<count;++i){
        const auto pointer=memory.load(GuestAddress{pointers+i*stride},bits);
        const auto length=memory.load(GuestAddress{sizes+i*4},32);
        require(pointer!=0);
        require(length && length<=most,-1047);
        key.resize(length);
        memory.read(GuestAddress{pointer},key);
        require(i==0 || (flags==1?previous<=key:previous>=key));
        previous.swap(key);
    }
    if(result)memory.store(GuestAddress{result},32,count);
}

// 游標保存依目前索引排序的可見項目，因此以精確位置表示 ESE 的位置估計。
inline void get_record_position(EsentState& bridge,EsentState::Cursor& cursor,GuestMemory& memory,
                                std::uint64_t buffer,std::uint32_t capacity) {
    require(capacity>=16);
    (void)current(bridge,cursor);
    const auto count=cursor.entries.size();
    const auto index=static_cast<std::uint64_t>(cursor.position);
    const unsigned size=capacity>=32?32:16;
    writable(memory,buffer,size);
    memory.store(GuestAddress{buffer},32,size);
    memory.store(GuestAddress{buffer+4},32,index);
    memory.store(GuestAddress{buffer+8},32,1);
    memory.store(GuestAddress{buffer+12},32,count);
    if(size==32){
        memory.store(GuestAddress{buffer+16},64,index);
        memory.store(GuestAddress{buffer+24},64,count);
    }
}

inline void goto_position(EsentState& bridge,EsentState::Cursor& cursor,const GuestMemory& memory,std::uint64_t buffer) {
    require(buffer!=0);
    const auto size=memory.load(GuestAddress{buffer},32);
    require(size==16 || size==32);
    memory.check(GuestAddress{buffer},size,Access::Read);
    auto before=memory.load(GuestAddress{buffer+4},32);
    auto total=memory.load(GuestAddress{buffer+12},32);
    if(size==32){
        require(!before && !total);
        before=memory.load(GuestAddress{buffer+16},64);
        total=memory.load(GuestAddress{buffer+24},64);
    }
    require(before<=total);
    refresh(bridge,cursor);cursor.range.reset();
    require(!cursor.entries.empty(),-1601);
    const auto count=cursor.entries.size();
    // 以完整乘積計算樓板值，避免 64 位元分子在接近索引尾端時溢位或失去精度。
    const auto row=total?static_cast<std::uint64_t>((static_cast<__uint128_t>(before)*count)/total):0;
    place(cursor,static_cast<std::int64_t>(std::min<std::uint64_t>(row,count-1)));
}

// 從目前位置往後計數，遵守索引範圍。
inline void index_record_count(EsentState& bridge,EsentState::Cursor& cursor,GuestMemory& memory,std::uint64_t buffer,
                               std::uint64_t limit,bool extended) {
    const std::uint8_t width=extended?64:32;
    writable(memory,buffer,width/8);
    memory.store(GuestAddress{buffer},width,0);
    refresh(bridge,cursor);
    if(cursor.entries.empty())return;
    require(cursor.where==EsentState::Where::At,-1603);
    std::uint64_t result=0;
    for(auto p=static_cast<std::size_t>(cursor.position);p<cursor.entries.size() && (!limit || result<limit);++p){
        if(!in_range(cursor,cursor.entries[p]))break;++result;
    }
    require(extended || result<=UINT32_MAX,-1094);
    memory.store(GuestAddress{buffer},width,result);
}

}
