#pragma once
#include <array>
#include <span>
#include <string_view>

namespace x64arm::msvcp_num_get {
struct Name {
    std::string_view x86,x64;
    constexpr std::string_view symbol(bool win32) const { return win32?x86:x64; }
};
struct Table {
    Name name;
    std::string_view bytes;
    std::size_t offset;
};

#define NG_ITER(T) "?$istreambuf_iterator@" T "U?$char_traits@" T "@std@@@"
#define NG_OWNER(T) "@?$num_get@" T "V" NG_ITER(T) "std@@@std@@"
#define NG_TABLE(M,T,A,B) {M NG_OWNER(T) "ABAHPADAAV" NG_ITER(T) "3@1" A "@Z@4QBDB", \
                            M NG_OWNER(T) "AEBAHPEADAEAV" NG_ITER(T) "3@1" B "@Z@4QBDB"}
constexpr auto make_tables(bool vc14) {
#define NG_UNIT(T) \
    Table{NG_TABLE("?_Src@?1??_Getifld",T,"HABVlocale@3@","HAEBVlocale@3@"),"0123456789ABCDEFabcdef-+Xx",0}, \
    Table{vc14?Name NG_TABLE("?_Src@?1??_Getffld",T,"AAVios_base@3@PAH","AEAVios_base@3@PEAH"): \
               Name NG_TABLE("?_Src@?3??_Getffld",T,"AAVios_base@3@PAH","AEAVios_base@3@PEAH"),"0123456789-+Ee",0}, \
    Table{NG_TABLE("?_Src@?1??_Getffldx",T,"AAVios_base@3@PAH","AEAVios_base@3@PEAH"),"0123456789ABCDEFabcdef-+XxPp",0}
    std::array result{NG_UNIT("D"),NG_UNIT("G"),NG_UNIT("_W")};
#undef NG_UNIT
    std::size_t end=0;
    for(auto& table:result){table.offset=end;end+=table.bytes.size()+1;}
    return result;
}
inline constexpr auto vc11_tables=make_tables(false),vc14_tables=make_tables(true);
inline constexpr std::span<const Table> tables(std::string_view module) {
    if(module=="msvcp110.dll" || module=="msvcp120.dll" || module=="msvcp120_app.dll")return vc11_tables;
    if(module=="msvcp140.dll" || module=="msvcp_win.dll")return vc14_tables;
    return {};
}

struct IntegerField {Name name;unsigned kind;bool stat;};
#define NG_FIELD(T,K,X,Y,S) IntegerField{{"?_Getifld" NG_OWNER(T) X "HPADAAV" NG_ITER(T) "2@1HABVlocale@2@@Z", \
                                        "?_Getifld" NG_OWNER(T) Y "HPEADAEAV" NG_ITER(T) "2@1HAEBVlocale@2@@Z"},K,S}
#define NG_FIELDS(T,K) NG_FIELD(T,K,"CA","CA",true),NG_FIELD(T,K,"ABA","AEBA",false)
inline constexpr std::array integer_fields{NG_FIELDS("D",0),NG_FIELDS("G",1),NG_FIELDS("_W",2)};
#undef NG_FIELDS
#undef NG_FIELD
inline constexpr bool supports(const IntegerField& f,unsigned version,bool win32){
    return version && f.stat==(version<=70) && (version!=60 || f.kind!=2) && (win32 || (version!=70 && version!=71));
}

struct FloatField {Name name;unsigned kind,first,last;bool hex;};
#define NG_FLOAT(M,T,K,X,Y,A,B,V,W,H) FloatField{{M NG_OWNER(T) X "HPADAAV" NG_ITER(T) "2@1" A "@Z", \
                                                   M NG_OWNER(T) Y "HPEADAEAV" NG_ITER(T) "2@1" B "@Z"},K,V,W,H}
#define NG_FLOATS(T,K) \
    NG_FLOAT("?_Getffld",T,K,"CA","CA","ABVlocale@2@","AEBVlocale@2@",60,70,false), \
    NG_FLOAT("?_Getffld",T,K,"ABA","AEBA","ABVlocale@2@","AEBVlocale@2@",71,90,false), \
    NG_FLOAT("?_Getffld",T,K,"ABA","AEBA","AAVios_base@2@PAH","AEAVios_base@2@PEAH",100,140,false), \
    NG_FLOAT("?_Getffldx",T,K,"ABA","AEBA","AAVios_base@2@PAH","AEAVios_base@2@PEAH",90,140,true)
inline constexpr std::array float_fields{NG_FLOATS("D",0),NG_FLOATS("G",1),NG_FLOATS("_W",2)};
#undef NG_FLOATS
#undef NG_FLOAT
inline constexpr bool supports(const FloatField& f,unsigned version,bool win32){
    return version>=f.first && version<=f.last && (version!=60 || f.kind!=2) && (win32 || (version!=70 && version!=71));
}

struct HexDigit { Name name; const char* routine; };
#define NG_HEX(T,ARGS,ACCESS,FN) HexDigit{{"?_Hexdig" NG_OWNER(T) ACCESS "H" ARGS "@Z", \
                                          "?_Hexdig" NG_OWNER(T) "AEBAH" ARGS "@Z"},FN}
#define NG_HEX_SET(ACCESS,PREFIX) std::array{NG_HEX("D","DDDD",ACCESS,PREFIX "8"), \
    NG_HEX("G","GGGG",ACCESS,PREFIX "16"),NG_HEX("_W","_W000",ACCESS,PREFIX "16")}
inline constexpr auto vc9_hex=NG_HEX_SET("ABE","ng9_hex"),vc10_hex=NG_HEX_SET("ABA","ng10_hex");
inline constexpr std::span<const HexDigit> hex_digits(std::string_view module) {
    if(module=="msvcp90.dll")return vc9_hex;
    if(module=="msvcp100.dll")return vc10_hex;
    return {};
}
#undef NG_HEX_SET
#undef NG_HEX
#undef NG_TABLE
#undef NG_OWNER
#undef NG_ITER
}
