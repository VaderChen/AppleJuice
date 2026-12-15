#pragma once
// 診斷用：依設定字串讀出客體記憶體（故障、服務追蹤共用；只讀不改狀態）。
// 格式：以逗號分隔的項目「[*…]基底[+位移][:個數]」。
//   基底：十六進位位址，或暫存器名稱（rax…r15，不分大小寫）。
//   每個前置 * 先以基底為位址讀一個 64 位元指標再繼續（可多層），最後加上位移。
//   位移後可接「@位移」多次：讀出目前位址的 64 位元指標再加上該位移（例：rbx+20@18@0 為 [[rbx+0x20]+0x18]）。
//   個數：讀出的 32 位元值數量（十進位，預設 1，上限 256）。
//   「regs」：列出 16 個通用暫存器。
//   個數後加「s」（例 rbx@0:32s）：另把範圍內每個 8 位元組對齊的值當指標，印出它指向的 ASCII／UTF-16 字串；
//   該處不是字串時，再試它前 16 個 64 位元欄位所指的字串（查物件型別名稱用）。
#include "x64arm/memory.hpp"
#include "x64arm/state.hpp"
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace x64arm::detail {

inline void trace_memory_peek(const char* tag,const GuestState& state,const GuestMemory& memory,const char* spec) noexcept {
    if(!spec || !*spec)return;
    const auto register_base=[&](std::string_view name,std::uint64_t& value){
        for(std::size_t index=0;index<gpr_names.size();++index){
            const auto candidate=gpr_names[index];
            if(candidate.size()!=name.size())continue;
            bool same=true;
            for(std::size_t at=0;at<name.size() && same;++at)same=std::toupper(static_cast<unsigned char>(name[at]))==candidate[at];
            if(same){value=state.reg(static_cast<Gpr>(index));return true;}
        }
        return false;
    };
    for(const char* cursor=spec;*cursor;){
        const char* end=cursor;while(*end && *end!=',')++end;
        const std::string_view item(cursor,static_cast<std::size_t>(end-cursor));
        cursor=*end?end+1:end;
        if(item=="regs"){
            std::fprintf(stderr,"[%s] regs rip=%llx",tag,static_cast<unsigned long long>(state.rip.value));
            for(std::size_t index=0;index<gpr_names.size();++index)
                std::fprintf(stderr," %.*s=%llx",static_cast<int>(gpr_names[index].size()),gpr_names[index].data(),static_cast<unsigned long long>(state.reg(static_cast<Gpr>(index))));
            std::fputc('\n',stderr);continue;
        }
        std::size_t at=0;unsigned stars=0;
        while(at<item.size() && item[at]=='*'){++stars;++at;}
        std::size_t base_end=at;while(base_end<item.size() && item[base_end]!='+' && item[base_end]!=':' && item[base_end]!='@')++base_end;
        const auto base_text=item.substr(at,base_end-at);
        std::uint64_t address{};
        if(!register_base(base_text,address)){
            char* parsed=nullptr;const std::string text(base_text);address=std::strtoull(text.c_str(),&parsed,16);
            if(parsed==text.c_str() || *parsed)continue;
        }
        std::uint64_t offset{};unsigned count=1;
        at=base_end;
        if(at<item.size() && item[at]=='+'){
            std::size_t next=at+1;while(next<item.size() && item[next]!=':' && item[next]!='@')++next;
            const std::string text(item.substr(at+1,next-at-1));offset=std::strtoull(text.c_str(),nullptr,16);at=next;
        }
        std::uint64_t chain[8]{};unsigned links=0;
        while(at<item.size() && item[at]=='@' && links<8){
            std::size_t next=at+1;while(next<item.size() && item[next]!=':' && item[next]!='@')++next;
            const std::string text(item.substr(at+1,next-at-1));chain[links++]=std::strtoull(text.c_str(),nullptr,16);at=next;
        }
        bool strings=false;
        if(at<item.size() && item[at]==':'){
            const std::string text(item.substr(at+1));char* parsed=nullptr;count=static_cast<unsigned>(std::strtoul(text.c_str(),&parsed,10));
            strings=parsed && *parsed=='s';
            if(!count)count=1;if(count>256)count=256;
        }
        std::fprintf(stderr,"[%s] %.*s",tag,static_cast<int>(item.size()),item.data());
        try{
            for(unsigned level=0;level<stars;++level)address=memory.load(GuestAddress{address},64);
            address+=offset;
            for(unsigned link=0;link<links;++link)address=memory.load(GuestAddress{address},64)+chain[link];
            std::fprintf(stderr," @%llx:",static_cast<unsigned long long>(address));
            for(unsigned index=0;index<count;++index){
                if(index && !(index%8))std::fprintf(stderr,"\n[%s]   +%x:",tag,index*4);
                std::fprintf(stderr," %08llx",static_cast<unsigned long long>(memory.load(GuestAddress{address+index*4ULL},32)));
            }
            if(strings){
                // 讀出位址處的可列印字串（ASCII 或 UTF-16LE，至少 4 字、最多 96 字）；不可讀或不像字串時回傳空字串。
                const auto text_at=[&](std::uint64_t where)->std::string{
                    std::string ascii,wide;
                    try{
                        for(unsigned n=0;n<96;++n){const auto c=static_cast<unsigned>(memory.load(GuestAddress{where+n},8));if(!c)break;if(c<0x20 || c>0x7e){ascii.clear();break;}ascii.push_back(static_cast<char>(c));}
                    }catch(...){ascii.clear();}
                    if(ascii.size()>=4)return ascii;
                    try{
                        for(unsigned n=0;n<96;++n){const auto c=static_cast<unsigned>(memory.load(GuestAddress{where+2ULL*n},16));if(!c)break;if(c<0x20 || c>0x7e){wide.clear();break;}wide.push_back(static_cast<char>(c));}
                    }catch(...){wide.clear();}
                    return wide.size()>=4?"u\""+wide+"\"":std::string{};
                };
                for(unsigned index=0;index+1<count;index+=2){
                    std::uint64_t pointer{};
                    try{pointer=memory.load(GuestAddress{address+index*4ULL},64);}catch(...){continue;}
                    if(pointer<0x10000)continue;
                    if(const auto text=text_at(pointer);!text.empty()){std::fprintf(stderr,"\n[%s]   +%x -> %llx '%s'",tag,index*4,static_cast<unsigned long long>(pointer),text.c_str());continue;}
                    for(unsigned field=0;field<16;++field){
                        std::uint64_t inner{};
                        try{inner=memory.load(GuestAddress{pointer+field*8ULL},64);}catch(...){break;}
                        if(inner<0x10000)continue;
                        if(const auto text=text_at(inner);!text.empty())
                            std::fprintf(stderr,"\n[%s]   +%x -> %llx @+%x -> %llx '%s'",tag,index*4,static_cast<unsigned long long>(pointer),field*8,static_cast<unsigned long long>(inner),text.c_str());
                    }
                }
            }
        }catch(...){std::fprintf(stderr," (不可讀)");}
        std::fputc('\n',stderr);
    }
}

}
