#pragma once
#include "sqlite_format_field.h"
#include "crt_bounded_length.hpp"
#include "x64arm/memory.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace x64arm {
inline int sqlite_library_info(GuestMemory& memory,unsigned kind,int index,std::uint64_t key,
                               std::uint64_t output,unsigned capacity){
    const char* text=nullptr;
    switch(kind){
    case SqlLibraryVersion:text=sqlite3_libversion();break;
    case SqlLibraryVersionNumber:return sqlite3_libversion_number();
    case SqlLibrarySource:text=sqlite3_sourceid();break;
    case SqlLibraryOption:text=sqlite3_compileoption_get(index);break;
    case SqlLibraryError:text=sqlite3_errstr(index);break;
    case SqlLibraryUsesOption:{
        if(!key)return 0;
        static const std::size_t maximum=[]{
            std::size_t longest=0;
            for(int i=0;const char* option=sqlite3_compileoption_get(i);++i)
                longest=std::max(longest,std::strlen(option));
            return longest+7;
        }();
        const auto n=crt_bounded_length(memory,key,maximum+1,1);
        if(n>maximum)return 0;
        std::string option(n,'\0');
        if(n)memory.read(GuestAddress{key},{reinterpret_cast<std::uint8_t*>(option.data()),option.size()});
        return sqlite3_compileoption_used(option.c_str());
    }
    default:return -1;
    }
    if(!text)return -1;
    const auto count=std::strlen(text)+1;
    if(capacity>=count && output)memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(text),count});
    return static_cast<int>(count);
}
inline void sqlite_random_bytes(GuestMemory& memory,int size,std::uint64_t output){
    if(size<=0 || !output){sqlite3_randomness(0,nullptr);return;}
    memory.check(GuestAddress{output},static_cast<unsigned>(size),Access::Write);
    std::array<std::uint8_t,1024> block;
    for(int offset=0;offset<size;){
        const int n=std::min(size-offset,static_cast<int>(block.size()));
        sqlite3_randomness(n,block.data());
        memory.write(GuestAddress{output+static_cast<unsigned>(offset)},std::span(block).first(static_cast<unsigned>(n)));
        offset+=n;
    }
}
// 客體已依 Windows va_list 擷取一個參數。只用對應的原生型別呼叫 SQLite，
// 讓 SQL 引號、浮點表示和 UTF-8 欄寬遵循同一套格式規則。
inline int sqlite_format_field(GuestMemory& memory,std::uint64_t input,std::uint64_t output,
                               unsigned capacity,bool fixed){
    static_assert(sizeof(SqlFormatField)==32);
    try{
        std::array<std::uint8_t,sizeof(SqlFormatField)> bytes;
        memory.read(GuestAddress{input},bytes);
        const auto field=std::bit_cast<SqlFormatField>(bytes);
        if(field.type>127 || field.flags>255 || field.width<0 || field.precision<0 ||
           capacity>INT32_MAX-1 || field.limit>INT32_MAX-1)return -SQLITE_MISUSE;
        const auto type=static_cast<char>(field.type);
        if(!type || !std::strchr("diuoxXprcfeEgGsqQw",type))return -SQLITE_MISUSE;
        const bool precision=(field.flags&SqlPrecision)!=0;
        if(!fixed && static_cast<unsigned>(field.width)>field.limit)return -SQLITE_TOOBIG;
        std::string format="%";
        constexpr std::string_view flags="-+ 0#!,";
        for(unsigned i=0;i<flags.size();++i)if(field.flags&(1U<<i))format+=flags[i];
        format+='*';
        if(precision)format+=".*";
        if(std::strchr("diuoxXr",type))format+="ll";
        format+=type;
        using Acc=std::unique_ptr<sqlite3_str,decltype([](sqlite3_str* s){sqlite3_free(sqlite3_str_finish(s));})>;
        Acc acc;
        std::string buffer;
        if(!fixed)acc.reset(sqlite3_str_new(nullptr));
        unsigned fixed_length=0;
        const auto write=[&](auto value){
            if(fixed){
                unsigned room=std::min(capacity,128U);
                for(;;){
                    buffer.resize(static_cast<std::size_t>(room)+1);
                    const int n=static_cast<int>(buffer.size());
                    if(precision)sqlite3_snprintf(n,buffer.data(),format.c_str(),field.width,field.precision,value);
                    else sqlite3_snprintf(n,buffer.data(),format.c_str(),field.width,value);
                    if(type=='c' && !field.value){
                        const auto repeat=precision?static_cast<unsigned>(std::max(1,field.precision)):1U;
                        fixed_length=std::min(room,std::max(static_cast<unsigned>(field.width),repeat));
                    }else fixed_length=static_cast<unsigned>(std::strlen(buffer.c_str()));
                    if(fixed_length<room || room==capacity)break;
                    room=std::min(capacity,room*2);
                }
            }else if(precision)sqlite3_str_appendf(acc.get(),format.c_str(),field.width,field.precision,value);
            else sqlite3_str_appendf(acc.get(),format.c_str(),field.width,value);
        };
        if(std::strchr("sqQw",type)){
            std::string text;
            if(field.value){
                if(field.text_bytes>INT32_MAX-1)return -SQLITE_TOOBIG;
                text.resize(field.text_bytes);
                if(!text.empty())memory.read(GuestAddress{field.value},{reinterpret_cast<std::uint8_t*>(text.data()),text.size()});
            }
            write(field.value?text.c_str():static_cast<const char*>(nullptr));
        }else if(std::strchr("feEgG",type))write(std::bit_cast<double>(field.value));
        else if(type=='p')write(reinterpret_cast<void*>(static_cast<std::uintptr_t>(field.value)));
        else if(type=='c')write(static_cast<unsigned>(field.value));
        else if(std::strchr("dir",type))write(static_cast<sqlite3_int64>(field.value));
        else write(static_cast<sqlite3_uint64>(field.value));
        const char* data;
        unsigned length;
        if(fixed){
            data=buffer.data();
            length=fixed_length;
        }else{
            const auto error=sqlite3_str_errcode(acc.get());
            if(error)return -error;
            length=static_cast<unsigned>(sqlite3_str_length(acc.get()));
            if(length>field.limit)return -SQLITE_TOOBIG;
            data=sqlite3_str_value(acc.get());
        }
        if(const auto copied=std::min(length,capacity);copied)
            memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(data),copied});
        return static_cast<int>(length);
    }catch(const std::bad_alloc&){return -SQLITE_NOMEM;}
     catch(const MemoryFault&){return -SQLITE_MISUSE;}
     catch(const std::length_error&){return -SQLITE_TOOBIG;}
}
}
