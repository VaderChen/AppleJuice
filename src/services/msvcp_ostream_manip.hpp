#pragma once
#include <string_view>

namespace x64arm::msvcp_ostream_manip {
enum Operation : unsigned {EndLine, EndString, Flush, PutMember, FlushMember};
struct Entry {
    std::string_view x86,x64;
    Operation op;
    unsigned character;
};
#define STREAM_METHOD(unit) "?$basic_ostream@" unit "U?$char_traits@" unit "@std@@@"
#define STATIC_STREAM(op,kind,unit,i) {"?" op "@std@@YAAAV" STREAM_METHOD(unit) "1@AAV21@@Z","?" op "@std@@YAAEAV" STREAM_METHOD(unit) "1@AEAV21@@Z",kind,i}
#define STREAM_SET(unit,i) \
    STATIC_STREAM("endl",EndLine,unit,i),STATIC_STREAM("ends",EndString,unit,i),STATIC_STREAM("flush",Flush,unit,i), \
    {"?put@" STREAM_METHOD(unit) "std@@QAEAAV12@" unit "@Z","?put@" STREAM_METHOD(unit) "std@@QEAAAEAV12@" unit "@Z",PutMember,i}, \
    {"?flush@" STREAM_METHOD(unit) "std@@QAEAAV12@XZ","?flush@" STREAM_METHOD(unit) "std@@QEAAAEAV12@XZ",FlushMember,i}
inline constexpr Entry entries[]{STREAM_SET("D",0),STREAM_SET("G",1),STREAM_SET("_W",2)};
#undef STREAM_SET
#undef STATIC_STREAM
#undef STREAM_METHOD
inline constexpr unsigned profile(unsigned version){
    switch(version){
#define NUM_BASE_PROFILE(ver,row) case ver:return row;
#include "msvcp_num_base_profiles.inc"
#undef NUM_BASE_PROFILE
    default:throw "未知的 ostream 操控函式版本";
    }
}
inline constexpr const Entry& member(unsigned character,Operation op){return entries[character*5+op];}
}
