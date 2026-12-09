#pragma once
#include "msvcp_money_ids.hpp"
#include "msvcp_lockit_exports.hpp"
#include "msvcp_position_cells.hpp"
#include "x64arm/windows_abi.hpp"
#include "msvcp_numeric_values.h"
#include "msvcp_string_abi.hpp"
#include "msvcp_stringstream_vbtables.hpp"
#include "msvcp_fstream_vbtables.hpp"
#include "msvcp_iostream_vbtables.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm::msvcp_numeric {
struct Export {std::string_view library,name;unsigned architectures;};
inline constexpr Export exported_functions[]{
#define MSVCP_NUMERIC_FUNCTION(library,name,arches) {library,name,arches},
#define MSVCP_NUMERIC_DATA(library,name,arches)
#define MSVCP_NUMERIC_FORWARD(library,name,arches,provider,target)
#include "msvcp_numeric_exports.inc"
#undef MSVCP_NUMERIC_FORWARD
#undef MSVCP_NUMERIC_DATA
#undef MSVCP_NUMERIC_FUNCTION
};
inline constexpr Export exported_data[]{
#define MSVCP_NUMERIC_FUNCTION(library,name,arches)
#define MSVCP_NUMERIC_DATA(library,name,arches) {library,name,arches},
#define MSVCP_NUMERIC_FORWARD(library,name,arches,provider,target)
#include "msvcp_numeric_exports.inc"
#undef MSVCP_NUMERIC_FORWARD
#undef MSVCP_NUMERIC_DATA
#undef MSVCP_NUMERIC_FUNCTION
};
inline constexpr bool provider(std::string_view library){
    return library=="msvcp60.dll" || library=="msvcp70.dll" || library=="msvcp71.dll" ||
           library=="msvcp90.dll" || library=="msvcp100.dll";
}
struct Type {std::string_view code;unsigned bits;bool floating,sign;unsigned digits,digits10;std::array<std::uint64_t,8> values;};
#define TYPE(C,T,B,F,S,D,D10,MIN,MAX,EPS,ROUND,INF,NAN,SNAN,DENORM) {#C,B,F,S,D,D10,{MIN,MAX,EPS,ROUND,INF,NAN,SNAN,DENORM}},
inline constexpr Type types[]{MSVCP_NUMERIC_TYPES(TYPE)};
#undef TYPE
inline constexpr std::size_t value_stride=9;
inline constexpr std::string_view operations[]{"min","max","epsilon","round_error","infinity","quiet_NaN","signaling_NaN","denorm_min"};
struct Function {std::string name,native;unsigned type,operation;bool assignment,x86;};
inline const auto& functions(){
    static const auto values=[] {
        std::vector<Function> out;
        for(unsigned t=0;t<std::size(types);++t){const auto code=std::string(types[t].code),stem="?$numeric_limits@"+code+"@std@@";
            for(unsigned op=0;op<std::size(operations);++op)out.push_back({"?"+std::string(operations[op])+"@"+stem+"SA"+code+"XZ","guest_numeric_"+code+"_"+std::string(operations[op]),t,op,false,false});
            for(const bool x86:{true,false})out.push_back({"??4"+stem+(x86?"QAEAAV01@ABV01@@Z":"QEAAAEAV01@AEBV01@@Z"),"guest_numeric_assign",t,0,true,x86});
        }
        for(const bool x86:{true,false})out.push_back({x86?"??4_Num_base@std@@QAEAAV01@ABV01@@Z":"??4_Num_base@std@@QEAAAEAV01@AEBV01@@Z","guest_numeric_assign",0,0,true,x86});
        return out;
    }();return values;
}
inline const Function* function(std::string_view name){
    static const auto index=[] {std::map<std::string_view,const Function*> out;for(const auto& f:functions())out.emplace(f.name,&f);return out;}();
    const auto it=index.find(name);return it==index.end()?nullptr:it->second;
}
// VC10 沿用 VC9 的 numeric_limits 名稱與值（不依 STL 物件版面），另加 C++11 的 lowest() 與改為 struct 的 _Num_*_base 指派。
struct Modern {std::string name;unsigned type;bool lowest,x86;};
inline const auto& modern_functions(){
    static const auto values=[] {
        std::vector<Modern> out;
        for(unsigned t=0;t<std::size(types);++t){const auto code=std::string(types[t].code);out.push_back({"?lowest@?$numeric_limits@"+code+"@std@@SA"+code+"XZ",t,true,false});}
        for(const auto base:{"_Num_base","_Num_int_base","_Num_float_base"})for(const bool x86:{true,false})
            out.push_back({"??4"+std::string(base)+(x86?"@std@@QAEAAU01@ABU01@@Z":"@std@@QEAAAEAU01@AEBU01@@Z"),0,false,x86});
        return out;
    }();return values;
}
inline const Modern* modern_function(std::string_view name){
    static const auto index=[] {std::map<std::string_view,const Modern*> out;for(const auto& f:modern_functions())out.emplace(f.name,&f);return out;}();
    const auto it=index.find(name);return it==index.end()?nullptr:it->second;
}
// lowest()：整數為 min()，浮點為 -max()（翻轉 max 的符號位元）。
inline std::uint64_t lowest_value(const Type& type){return type.floating?type.values[1]^(std::uint64_t{1}<<(type.bits-1)):type.values[0];}
inline auto descriptors(){
    std::vector<WindowsServiceDescriptor> out;
    // 原有 VC9／VC10 入口保留，固定 參考實作 規格再補齊各模組真正匯出。
    for(const auto family:{"msvcp90.dll","msvcp100.dll"}){
        for(const auto& f:functions())out.push_back({family,f.name,f.assignment?(f.x86?1U:2U):0U,0,0,0,!f.assignment});
    }
    const auto append=[&](std::string_view family,std::string_view name,bool assign,bool x86){
        if(std::ranges::none_of(out,[&](const auto& existing){return existing.family==family && existing.symbol==name;}))
            out.push_back({family,name,assign?(x86?1U:2U):0U,0,0,0,!assign});
    };
    for(const auto& f:modern_functions())append("msvcp100.dll",f.name,!f.lowest,f.x86);
    for(const auto& e:exported_functions){
        if(!provider(e.library))continue;
        if(const auto* legacy=function(e.name))append(e.library,e.name,legacy->assignment,legacy->x86);
        else if(const auto* modern=modern_function(e.name))append(e.library,e.name,!modern->lowest,modern->x86);
        else throw std::logic_error("MSVCP 數值極限缺少實作："+std::string(e.name));
    }
    return out;
}
struct Constant {
    std::string name;
    std::uint64_t value;
    unsigned bytes;
    unsigned architectures=3;
    std::optional<std::uint64_t> win64_value{};
};
inline const std::vector<Constant>& constants(){
    static const auto values=[] {
        std::vector<Constant> out;
        const auto add=[&](std::string name,std::uint64_t value,unsigned bytes=4){out.push_back({std::move(name),value,bytes});};
        for(const auto& t:types){const auto stem="@?$numeric_limits@"+std::string(t.code)+"@std@@";
            add("?digits"+stem+"2HB",t.digits);add("?digits10"+stem+"2HB",t.digits10);
            add("?max_digits10"+stem+"2HB",t.floating?(t.bits==32?9U:17U):0U);
            if(!t.floating)add("?is_signed"+stem+"2_NB",t.sign,1);
            if(t.code=="_N")add("?is_modulo"+stem+"2_NB",0,1);
            if(t.floating){const bool single=t.bits==32;
                add("?max_exponent"+stem+"2HB",single?128:1024);add("?max_exponent10"+stem+"2HB",single?38:308);
                add("?min_exponent"+stem+"2HB",static_cast<std::uint32_t>(single?-125:-1021));add("?min_exponent10"+stem+"2HB",static_cast<std::uint32_t>(single?-37:-307));
                const auto prefix=t.code=="M"?"_F":t.code=="N"?"_":"_L";
                for(const auto [name,op]:std::array<std::pair<std::string_view,unsigned>,5>{{{"Inf",4},{"Nan",5},{"Snan",6},{"Denorm",7},{"Eps",2}}})add(prefix+std::string(name),t.values[op],t.bits/8);
            }
        }
        add("_LZero",0,8);add("_Hugeval",0x7ff0000000000000ULL,8);
        // VC9 公開基底常數；不以宿主 C++ 版本的 numeric_limits 改變客體 ABI。
        for(const auto group:{0,1,2}){
            const auto stem=group==0?"@_Num_base@std@@":group==1?"@_Num_int_base@std@@":"@_Num_float_base@std@@";
            for(const auto name:{"digits","digits10","max_exponent","max_exponent10","min_exponent","min_exponent10","radix"})
                if(group==0 || std::string_view(name)=="radix")add("?"+std::string(name)+stem+"2HB",group?2:0);
            for(const auto name:{"has_denorm_loss","has_infinity","has_quiet_NaN","has_signaling_NaN","is_bounded","is_exact","is_iec559","is_integer","is_modulo","is_signed","is_specialized","tinyness_before","traps"}){
                const std::string_view n=name;const bool integer=n=="is_bounded" || n=="is_exact" || n=="is_integer" || n=="is_modulo" || n=="is_specialized";
                if(group==1 && !integer)continue;
                add("?"+std::string(name)+stem+"2_NB",group==1 || (group==2 && n!="is_exact" && n!="is_integer" && n!="is_modulo"),1);
            }
            if(group!=1){add("?has_denorm"+std::string(stem)+"2W4float_denorm_style@2@B",group==2);add("?round_style"+std::string(stem)+"2W4float_round_style@2@B",group==2);}
        }
        return out;
    }();return values;
}
inline std::span<const Constant> module_constants(std::string_view library){
    static const auto modules=[] {
        std::map<std::string_view,std::vector<Constant>> result;
        std::map<std::string_view,const Constant*> indexed;
        for(const auto& item:constants())indexed.emplace(item.name,&item);
        // App 與系統版由既有 PE 轉送表指向 VC12 與 VC14 的同一個常數。
        for(const auto& module:msvcp_lockit::modules)if(!module.managed && module.name!="msvcp120_app.dll" && module.name!="msvcp_win.dll"){
            result[module.name].push_back({"?table_size@?$ctype@D@std@@2IB",256,4,1});
            if(module.version!=70 && module.version!=71)
                result[module.name].push_back({"?table_size@?$ctype@D@std@@2_KB",256,8,2});
        }
        for(const auto& row:exported_data){
            const auto found=indexed.find(row.name);
            if(found==indexed.end())throw std::logic_error("MSVCP 數值資料缺少實作："+std::string(row.name));
            result[row.library].push_back(*found->second);
        }
        for(auto family:{"msvcp120.dll","msvcp140.dll"})
            for(const auto& values:msvcp_money::intl_constants)
                for(unsigned international=0;international<values.size();++international)
                    result[family].push_back({std::string(values[international]),international,1});
        // 保留目前 VC9／VC10 使用的相容資料名稱，仍僅由 VC10 加入新的 max_digits10。
        for(const auto library_name:{"msvcp90.dll","msvcp100.dll"}){
            auto& values=result[library_name];
            for(const auto& item:constants()){
                if(std::string_view(library_name)=="msvcp90.dll" && item.name.starts_with("?max_digits10"))continue;
                if(std::ranges::none_of(values,[&](const auto& previous){return previous.name==item.name;}))values.push_back(item);
            }
        }
        using namespace msvcp_position_cells;
        result["msvcp60.dll"].push_back({const_position_zero,0,8});
        for(const auto dll:{"msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll"}){
            result[dll].push_back({bad_offset.cell32,UINT32_MAX,4,1});
            if(has_accessors(dll))result[dll].push_back({bad_offset.cell64,UINT64_MAX,8,2});
        }
        for(const auto dll:{"msvcp100.dll","msvcp110.dll","msvcp120.dll","msvcp140.dll"})
            result[dll].push_back({bad_offset.cell64,UINT64_MAX,8});
        // 複數對數的 ln(2) 高位與幅值的 √2、1+√2 高低位，以真正的浮點資料匯出。
        for(const bool single:{true,false}){
            const std::string type=single?"M":"N";
            const auto constant=[&](std::string name,double value,unsigned architectures){
                const auto raw=single?static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(static_cast<float>(value))):std::bit_cast<std::uint64_t>(value);
                return Constant{std::move(name),raw,single?4U:8U,architectures};
            };
            const auto log_name="?_Cm@?5???$log@"+type+"@std@@YA?AV?$complex@"+type+"@1@AEBV21@@Z@4"+type+"B";
            for(const auto library_name:{"msvcp60.dll","msvcp80.dll","msvcp90.dll"})
                result[library_name].push_back(constant(log_name,22713.0/32768.0,2));
            for(const bool x86:{true,false}){
                const auto suffix="@?BN@???$_Fabs@"+type+"@std@@YA"+type+(x86?"ABV":"AEBV")+
                    "?$complex@"+type+"@1@"+(x86?"PAH":"PEAH")+"@Z@4"+type+"B";
                for(const auto& [name,value]:std::array<std::pair<const char*,double>,3>{{
                        {"?_R2",1.4142135623730950488},{"?_Xh",10125945.0/4194304.0},{"?_Xl",1.4341252375973918872e-7}}})
                    result["msvcp60.dll"].push_back(constant(name+suffix,value,x86?1U:2U));
            }
        }
        // npos 是依架構定寬的靜態資料。VC6 的空字串還有可按名稱匯入的零字元。
        for(const std::string_view dll:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll"}){
            for(const auto& t:msvcp_string_abi::types){
                if(dll=="msvcp60.dll" && t.code[0]=='_')continue;
                for(const bool x86:{true,false}){
                    if(!x86 && (dll=="msvcp70.dll" || dll=="msvcp71.dll"))continue;
                    const auto arch=x86?1U:2U;
                    result[dll].push_back({std::string("?npos@")+t.class_name+(x86?"2IB":"2_KB"),
                                           x86?UINT32_MAX:UINT64_MAX,x86?4U:8U,arch});
                    if(dll=="msvcp60.dll")
                        result[dll].push_back({msvcp_string_abi::empty_storage(t.width,x86),0,t.width,arch});
                }
            }
        }
        // vbtable 的兩格都是 32 位元。第一格為零，第二格是客體 ABI 的 basic_ios 位移。
        using msvcp_stringbuf::Owner;
        for(const auto& module:msvcp_lockit::modules){
            if(module.managed || module.name=="msvcp120_app.dll" || module.name=="msvcp_win.dll")continue;
            const unsigned arches=module.version==70 || module.version==71?1U:3U;
            for(const auto unit:{"D","G","_W"}){
                if(module.version==60 && std::string_view(unit)=="_W")continue;
                for(const auto owner:{Owner::Input,Owner::Output,Owner::Both}){
                    for(unsigned side=0;side<(owner==Owner::Both?2U:1U);++side){
                        const auto add=[&](auto name,auto displacement){
                            const auto value=[&](unsigned p){
                                return std::uint64_t{displacement(owner,side!=0,module.version,p)}<<32;
                            };
                            result[module.name].push_back({name(owner,side!=0,unit),value(4),8,arches,value(8)});
                        };
                        add(msvcp_iostream::vbtable_name,msvcp_iostream::ios_displacement);
                        if(module.version<=90){
                            add(msvcp_stringbuf::vbtable_name,msvcp_stringbuf::ios_displacement);
                            add(msvcp_fstream::vbtable_name,msvcp_fstream::ios_displacement);
                        }
                    }
                }
            }
        }
        return result;
    }();
    const auto found=modules.find(library);
    return found==modules.end()?std::span<const Constant>{}:std::span<const Constant>{found->second};
}
}
