#pragma once
#include "msvcp_numeric_dispatch.hpp"
#include "msvcp_time_get_order.hpp"

namespace x64arm::msvcp_time_get_fields {
enum class Method {Field,Clock,Date,Year,Weekday,Month,BaseSpecifier,GetSpecifier,GetRange,GetFormat,IntegerStatic,IntegerMember,IntegerCtype,PutSpecifier,PutSpecifierVC6,PutRange,PutRangeVC6};
struct Entry {
    std::string_view x86,x64;
    unsigned after_date_order;
    bool native_wchar;
    Method method=Method::Field;
};

#define TIME_ITER(T) "?$istreambuf_iterator@" T "U?$char_traits@" T "@std@@@"
#define TIME_NAME(M,T) "?" M "@?$time_get@" T "V" TIME_ITER(T) "std@@@std@@"
#define TIME_METHOD(M,T,N,A,K) {TIME_NAME(M,T) A "BE?AV" TIME_ITER(T) "2@V32@0AAVios_base@2@AAHPAUtm@@@Z", \
                                TIME_NAME(M,T) A "EBA?AV" TIME_ITER(T) "2@V32@0AEAVios_base@2@AEAHPEAUtm@@@Z",N,T[0]=='_',Method::K}
#define TIME_FIELD(M,T,N) TIME_METHOD(M,T,N,"Q",Field)
#define TIME_FIELDS(T) TIME_FIELD("get_time",T,1),TIME_FIELD("get_date",T,2),TIME_FIELD("get_weekday",T,3), \
                       TIME_FIELD("get_monthname",T,4),TIME_FIELD("get_year",T,5), \
                       TIME_METHOD("do_get_time",T,1,"M",Clock),TIME_METHOD("do_get_year",T,5,"M",Year), \
                       TIME_METHOD("do_get_weekday",T,3,"M",Weekday),TIME_METHOD("do_get_monthname",T,4,"M",Month),TIME_METHOD("do_get_date",T,2,"M",Date)
#define TIME_GET_SPEC(M,T,A,K) {TIME_NAME(M,T) A "BE?AV" TIME_ITER(T) "2@V32@0AAVios_base@2@AAHPAUtm@@DD@Z", \
                          TIME_NAME(M,T) A "EBA?AV" TIME_ITER(T) "2@V32@0AEAVios_base@2@AEAHPEAUtm@@DD@Z",6,T[0]=='_',Method::K}
#define TIME_GET_FORMAT(M,T,B,Q,P,K) {TIME_NAME(M,T) B "BE?AV" TIME_ITER(T) "2@V32@0AAVios_base@2@AAHPAUtm@@PB" P "@Z", \
                                      TIME_NAME(M,T) Q "EBA?AV" TIME_ITER(T) "2@V32@0AEAVios_base@2@AEAHPEAUtm@@PEB" P "@Z",0,T[0]=='_',Method::K}
#define TIME_INTEGER(T,X,Y,A,B,K) {TIME_NAME("_Getint",T) X "HAAV" TIME_ITER(T) "2@0HHAAH" A "@Z", \
                                   TIME_NAME("_Getint",T) Y "HAEAV" TIME_ITER(T) "2@0HHAEAH" B "@Z",0,T[0]=='_',Method::K}
#define TIME_INTEGERS(T) TIME_INTEGER(T,"CA","CA","","",IntegerStatic),TIME_INTEGER(T,"ABA","AEBA","","",IntegerMember), \
                         TIME_INTEGER(T,"ABA","AEBA","ABV?$ctype@" T "@2@","AEBV?$ctype@" T "@2@",IntegerCtype)
#define TIME_OUT(T) "?$ostreambuf_iterator@" T "U?$char_traits@" T "@std@@@"
#define TIME_PUT_NAME(T) "?put@?$time_put@" T "V" TIME_OUT(T) "std@@@std@@"
#define TIME_PUT_SPEC(T,F,K) {TIME_PUT_NAME(T) "QBE?AV" TIME_OUT(T) "2@V32@AAVios_base@2@" F "PBUtm@@DD@Z", \
                              TIME_PUT_NAME(T) "QEBA?AV" TIME_OUT(T) "2@V32@AEAVios_base@2@" F "PEBUtm@@DD@Z",0,T[0]=='_',Method::K}
#define TIME_PUT_RANGE(T,F,N,K) {TIME_PUT_NAME(T) "QBE?AV" TIME_OUT(T) "2@V32@AAVios_base@2@" F "PBUtm@@PB" T N "@Z", \
                                 TIME_PUT_NAME(T) "QEBA?AV" TIME_OUT(T) "2@V32@AEAVios_base@2@" F "PEBUtm@@PEB" T N "@Z",0,T[0]=='_',Method::K}
#define TIME_MEMBERS(T) TIME_INTEGERS(T),TIME_FIELDS(T),TIME_GET_SPEC("get",T,"Q",GetSpecifier),TIME_GET_SPEC("do_get",T,"M",BaseSpecifier),TIME_PUT_SPEC(T,T,PutSpecifier), \
                        TIME_GET_FORMAT("get",T,"Q","Q",T "4",GetRange),TIME_GET_FORMAT("_Getfmt",T,"I","I","D",GetFormat)
inline constexpr Entry entries[]{TIME_MEMBERS("D"),TIME_MEMBERS("G"),TIME_MEMBERS("_W"),
                                TIME_PUT_RANGE("D","D","3",PutRange),TIME_PUT_RANGE("G","G","3",PutRange),TIME_PUT_RANGE("_W","_W","4",PutRange),
                                TIME_PUT_RANGE("D","","3",PutRangeVC6),TIME_PUT_RANGE("G","","3",PutRangeVC6),
                                TIME_PUT_SPEC("D","",PutSpecifierVC6),TIME_PUT_SPEC("G","",PutSpecifierVC6)};
#undef TIME_PUT_RANGE
#undef TIME_MEMBERS
#undef TIME_PUT_SPEC
#undef TIME_PUT_NAME
#undef TIME_OUT
#undef TIME_INTEGERS
#undef TIME_INTEGER
#undef TIME_GET_FORMAT
#undef TIME_GET_SPEC
#undef TIME_FIELDS
#undef TIME_FIELD
#undef TIME_METHOD
#undef TIME_NAME
#undef TIME_ITER

inline bool supports(const msvcp_lockit::Module& module,const Entry& entry,bool win32){
    if(module.managed || (!win32 && (module.version==70 || module.version==71)))return false;
    switch(entry.method){
    case Method::PutRange:return module.version>=70;
    case Method::PutRangeVC6:return module.version==60;
    case Method::IntegerStatic:return module.version<=70 && (module.version!=60 || !entry.native_wchar);
    case Method::IntegerMember:return module.version>=71 && module.version<=100;
    case Method::IntegerCtype:return module.version>=110;
    case Method::GetRange:case Method::GetFormat:return module.version>=100;
    case Method::BaseSpecifier:case Method::GetSpecifier:return module.version>=100;
    case Method::PutSpecifier:return module.version>=70;
    case Method::PutSpecifierVC6:return module.version==60;
    case Method::Field:case Method::Clock:case Method::Date:case Method::Year:case Method::Weekday:case Method::Month:
        return module.version!=60 || !entry.native_wchar;
    }
    return false;
}
inline std::string component_routine(Method method,unsigned version,char unit){
    if(method==Method::BaseSpecifier)return "spec"+std::to_string(version)+unit;
    if(method==Method::Weekday || method==Method::Month){
        if(version==70 || version==71)version=90;
        if(version==120)version=110;
        if(unit=='g' && version!=140)unit='w';
        return std::string(method==Method::Weekday?"weekday":"month")+std::to_string(version)+unit;
    }
    if(unit=='g' && version<110)unit='w';
    return std::string(method==Method::Clock?"clock":method==Method::Date?"date":"year")+std::to_string(version)+unit;
}
inline std::string routine(const msvcp_lockit::Module& module,const Entry& entry){
    const auto slot=msvcp_time_get_order::virtual_slot(module.name)+entry.after_date_order;
    switch(entry.method){
    case Method::BaseSpecifier:case Method::Clock:case Method::Date:case Method::Year:case Method::Weekday:case Method::Month:
        return component_routine(entry.method,module.version,entry.native_wchar?'w':entry.x86.find("@?$time_get@D")!=entry.x86.npos?'d':'g');
    case Method::PutRange:
    case Method::PutRangeVC6:{
        const bool byte=entry.x86.starts_with("?put@?$time_put@D");
        const auto unit=byte?"d":module.version>=110 && !entry.native_wchar?"g":"w";
        return "tr"+std::to_string(module.version==71?90:module.version)+unit;
    }
    case Method::IntegerStatic:case Method::IntegerMember:case Method::IntegerCtype:
        return "ti"+std::to_string(module.version==120?110:module.version)+(entry.x86.starts_with("?_Getint@?$time_get@D")?"d":"w");
    case Method::GetRange:case Method::GetFormat:{
        const auto unit=entry.native_wchar?"w":entry.x86.find("@?$time_get@D")!=entry.x86.npos?"d":"g";
        return std::string(entry.method==Method::GetRange?"tir":"tif")+std::to_string(module.version)+unit;
    }
    case Method::GetSpecifier:return "tg"+std::to_string(slot);
    case Method::PutSpecifier:return std::string(module.version==80?"tp3_":"tp2_")+std::to_string(slot);
    case Method::PutSpecifierVC6:return "tp60";
    case Method::Field:return msvcp_numeric_dispatch::input_routine(module,slot);
    }
    return {};
}
}
