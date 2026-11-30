#pragma once
#include "windows_esent_state.hpp"

namespace x64arm::ese_api {

inline void set_sequential(EsentState::Cursor& cursor,std::uint32_t flags) {
    using Scan=EsentState::Scan;
    if(flags&1)cursor.scan=Scan::Forward;
    else if(flags&2)cursor.scan=Scan::Backward;
    else if(cursor.scan==Scan::Off)cursor.scan=Scan::Adaptive;
}

// rows 已保留索引順序與資料偏移，預讀下一列時只接觸已驗證的資料庫映像。
inline void preread_next(const EsentState::Cursor& cursor,const esent::Database& database,int direction) {
    using Scan=EsentState::Scan;
    const auto count=static_cast<std::int64_t>(cursor.rows.size());
    if(cursor.scan==Scan::Off || cursor.position<0 || cursor.position>=count)return;
    if(!direction)direction=cursor.scan==Scan::Backward?-1:1;
    const auto next=cursor.position+direction;
    if(next>=0 && next<count)
        __builtin_prefetch(database.bytes->data()+cursor.rows[static_cast<std::size_t>(next)].offset,0,1);
}

inline void preread_keys(const EsentState::Cursor& cursor,const esent::Database& database,GuestMemory& memory,
                         const WindowsCall& args,std::uint8_t bits) {
    const auto pointers=args(2),sizes=args(3),result=args(5);
    const auto count=static_cast<std::uint32_t>(args(4)),flags=static_cast<std::uint32_t>(args(6));
    if(result)memory.store(GuestAddress{result},32,0);
    require(pointers && sizes && count && count<=INT32_MAX);
    require(flags==1 || flags==2,-900);
    const unsigned stride=bits/8;
    memory.check(GuestAddress{pointers},std::uint64_t{count}*stride,Access::Read);
    memory.check(GuestAddress{sizes},std::uint64_t{count}*4,Access::Read);
    const auto& table=esent::table(database,cursor.table);
    esent::Binary previous,key;
    for(std::uint64_t i=0;i<count;++i){
        const auto pointer=memory.load(GuestAddress{pointers+i*stride},bits);
        const auto length=memory.load(GuestAddress{sizes+i*4},32);
        require(pointer!=0);
        require(length && length<=table.primary_key_max,-1047);
        key.resize(length);
        memory.read(GuestAddress{pointer},key);
        require(i==0 || (flags==1?previous<=key:previous>=key));
        // 列依正規化鍵排序。鍵落在最後一列之後時仍預讀最右葉頁。
        const auto row=std::lower_bound(cursor.rows.begin(),cursor.rows.end(),key,
            [](const esent::Row& item,const esent::Binary& target){return item.key<target;});
        const auto offset=cursor.rows.empty()?(std::uint64_t{table.root}+1)*database.page_size:
                          (row==cursor.rows.end()?cursor.rows.back():*row).offset;
        __builtin_prefetch(database.bytes->data()+offset,0,1);
        previous.swap(key);
    }
    if(result)memory.store(GuestAddress{result},32,count);
}

// 游標保存依目前索引排序的可見資料列，因此可直接用精確列數表示 ESE 的位置估計。
inline void get_record_position(const EsentState::Cursor& cursor,GuestMemory& memory,
                                std::uint64_t buffer,std::uint32_t capacity) {
    require(capacity>=16);
    const auto count=cursor.rows.size();
    require(cursor.position>=0 && static_cast<std::uint64_t>(cursor.position)<count,-1603);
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

inline void goto_position(EsentState::Cursor& cursor,const GuestMemory& memory,std::uint64_t buffer) {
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
    require(!cursor.rows.empty(),-1601);
    const auto count=cursor.rows.size();
    // 以完整乘積計算樓板值，避免 64 位元分子在接近索引尾端時溢位或失去精度。
    const auto row=total?static_cast<std::uint64_t>((static_cast<__uint128_t>(before)*count)/total):0;
    cursor.position=static_cast<std::int64_t>(std::min<std::uint64_t>(row,count-1));
}

inline void index_record_count(const EsentState::Cursor& cursor,GuestMemory& memory,std::uint64_t buffer,
                               std::uint64_t limit,bool extended) {
    const std::uint8_t width=extended?64:32;
    writable(memory,buffer,width/8);
    memory.store(GuestAddress{buffer},width,0);
    if(cursor.rows.empty())return;
    const auto count=cursor.rows.size();
    require(cursor.position>=0 && static_cast<std::uint64_t>(cursor.position)<count,-1603);
    const auto remaining=count-static_cast<std::uint64_t>(cursor.position);
    const auto result=limit?std::min(limit,remaining):remaining;
    require(extended || result<=UINT32_MAX,-1094);
    memory.store(GuestAddress{buffer},width,result);
}

}
