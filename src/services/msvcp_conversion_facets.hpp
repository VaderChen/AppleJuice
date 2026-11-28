#pragma once
#include "msvcp_legacy_codecvt.hpp"
#include "msvcp_legacy_codecvt_wide.hpp"
#include "msvcp_collate.hpp"
#include "msvcp_numeric_dispatch.hpp"
#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <utility>
#include <string>
#include <vector>

namespace x64arm::msvcp_conversion_facets {
using Kind=msvcp_legacy_cvt::Kind;
enum class Op {Refs,Info,Default,Destroy,Init,Category,Noconv,Max,Encoding,In,Out,Unshift,Length,
               QueryNoconv,QueryMax,QueryEncoding,CallIn,CallOut,CallUnshift,CallLength};
struct Entry {
    std::string_view x86,x64;
    Kind kind;
    Op op;
    unsigned arguments;
    std::string_view name(bool win32)const{return win32?x86:x64;}
};
inline constexpr bool handles(unsigned ver,Kind k){return ver==110 || (ver==100 && k>=Kind::Ushort);}
inline constexpr bool supports(unsigned ver,const Entry& e){
    if(e.op==Op::Length || e.op==Op::CallLength){
        const bool mutable_state=e.x86.find("HAAHPBD")!=e.x86.npos;
        if(mutable_state!=(ver==110))return false;
    }
    return handles(ver,e.kind) && !(ver==100 && e.op==Op::Encoding && e.kind>=Kind::Ushort);
}
inline constexpr unsigned size(unsigned ver,Kind kind,unsigned p){
    const unsigned vector=kind<Kind::Ushort?0U:ver==100?8U:44U;
    return (2*p+vector+p-1)/p*p;
}
inline constexpr unsigned slot_count(unsigned ver,Kind kind){return (kind==Kind::Base?4U:8U)+(ver==110?2U:0U);}
inline constexpr unsigned table_offset(Kind kind,unsigned p){return 8192+static_cast<unsigned>(kind)*11*8+p;}
inline const auto& entries(){
    static const auto result=[]{
        std::vector<Entry> out;
        using Legacy=msvcp_legacy_cvt::Op;
        for(const auto& e:msvcp_legacy_cvt::entries){
            const bool encoding=e.op==Legacy::Encoding && e.kind>=Kind::Ushort;
            if(!(msvcp_legacy_cvt::supports(e,90) || encoding) || e.op==Legacy::Named)continue;
            Op op;
            switch(e.op){
            case Legacy::Construct:op=Op::Refs;break;case Legacy::Info:op=Op::Info;break;
            case Legacy::Closure:op=Op::Default;break;case Legacy::Destroy:op=Op::Destroy;break;
            case Legacy::Init:op=Op::Init;break;case Legacy::Category:op=Op::Category;break;
            case Legacy::Noconv:op=Op::Noconv;break;case Legacy::Encoding:op=Op::Encoding;break;
            case Legacy::Max:op=Op::Max;break;case Legacy::In:op=Op::In;break;
            case Legacy::Out:op=Op::Out;break;case Legacy::Unshift:op=Op::Unshift;break;
            case Legacy::Length:op=Op::Length;break;case Legacy::Named:continue;
            }
            out.push_back({e.win32,e.win64,e.kind,op,e.arguments});
        }
        msvcp_legacy_codecvt::each(90,[&](const auto& e){
            const bool base=e.x86.find("codecvt_base@")!=e.x86.npos;
            const auto kind=base?Kind::Base:e.x86.find("@DDH@")!=e.x86.npos?Kind::Char:
                e.x86.find("@GDH@")!=e.x86.npos?Kind::Ushort:Kind::Wide;
            using Pair=std::pair<std::string_view,Op>;
            static constexpr Pair methods[]={{"identity_true",Op::Noconv},{"identity_one",Op::Max},
                {"identity_transfer",Op::In},{"identity_length",Op::Length},{"identity_unshift",Op::Unshift},
                {"dispatch_noconv",Op::QueryNoconv},{"dispatch_max",Op::QueryMax},{"dispatch_encoding",Op::QueryEncoding},
                {"dispatch_in",Op::CallIn},{"dispatch_out",Op::CallOut},{"dispatch_unshift",Op::CallUnshift},{"dispatch_length",Op::CallLength}};
            const auto it=std::ranges::find(methods,e.resident,&Pair::first);
            if(it==std::end(methods))throw std::logic_error("codecvt 缺少成員操作");
            const auto op=e.x86.starts_with("?do_encoding@")?Op::Encoding:e.x86.starts_with("?do_out@")?Op::Out:it->second;
            out.push_back({e.x86,e.x64,kind,op,e.args32});
        });
        out.push_back({"?do_always_noconv@?$codecvt@DDH@std@@MBE_NXZ","?do_always_noconv@?$codecvt@DDH@std@@MEBA_NXZ",Kind::Char,Op::Noconv,0});
        out.push_back({"?do_length@?$codecvt@DDH@std@@MBEHAAHPBD1I@Z","?do_length@?$codecvt@DDH@std@@MEBAHAEAHPEBD1_K@Z",Kind::Char,Op::Length,4});
        out.push_back({"?length@?$codecvt@DDH@std@@QBEHAAHPBD1I@Z","?length@?$codecvt@DDH@std@@QEBAHAEAHPEBD1_K@Z",Kind::Char,Op::CallLength,4});
        out.push_back({"?do_length@?$codecvt@GDH@std@@MBEHAAHPBD1I@Z","?do_length@?$codecvt@GDH@std@@MEBAHAEAHPEBD1_K@Z",Kind::Ushort,Op::Length,4});
        out.push_back({"?length@?$codecvt@GDH@std@@QBEHAAHPBD1I@Z","?length@?$codecvt@GDH@std@@QEBAHAEAHPEBD1_K@Z",Kind::Ushort,Op::CallLength,4});
        out.push_back({"?do_length@?$codecvt@_WDH@std@@MBEHAAHPBD1I@Z","?do_length@?$codecvt@_WDH@std@@MEBAHAEAHPEBD1_K@Z",Kind::Wide,Op::Length,4});
        out.push_back({"?length@?$codecvt@_WDH@std@@QBEHAAHPBD1I@Z","?length@?$codecvt@_WDH@std@@QEBAHAEAHPEBD1_K@Z",Kind::Wide,Op::CallLength,4});
        return out;
    }();
    return result;
}
inline const Entry* find(unsigned ver,std::string_view symbol,bool win32){
    if((ver!=100 && ver!=110) || symbol.find("codecvt")==symbol.npos)return nullptr;
    for(const auto& e:entries())if(e.name(win32)==symbol && supports(ver,e))return &e;
    return nullptr;
}
inline constexpr bool transfer(Op op){return op>=Op::In && op<=Op::Length;}
inline std::string routine(unsigned ver,Kind k,Op op){
    if(op==Op::Refs || op==Op::Default)
        return std::string(op==Op::Refs?"cvt_refs_":"cvt_default_")+std::to_string(ver)+"_"+std::to_string(static_cast<unsigned>(k));
    if(op==Op::Noconv)return k==Kind::Char?"identity_true":"cvt_wide_zero";
    if(op==Op::Max)return k>=Kind::Ushort?"cvt_wide_max":"identity_one";
    if(op==Op::Encoding)return k>=Kind::Ushort && ver==110?"cvt_wide_zero":"identity_one";
    if(transfer(op)){
        constexpr const char* ops[]{"in","out","unshift","length"};
        if(k==Kind::Char)return op==Op::In || op==Op::Out?"identity_transfer":op==Op::Length?"identity_length":"identity_unshift";
        return std::string(ver==110?"cvt11_":"cvt10_")+ops[static_cast<unsigned>(op)-static_cast<unsigned>(Op::In)];
    }
    if(op>=Op::QueryNoconv){
        constexpr const char* ops[]{"noconv","max","encoding","in","out","unshift","length"};
        return std::string(ver==110?"cvt_call11_":"dispatch_")+ops[static_cast<unsigned>(op)-static_cast<unsigned>(Op::QueryNoconv)];
    }
    if(op==Op::Destroy)return ver==110?"cvt_destroy11":"cvt_destroy10";
    return {};
}
inline auto image_address(std::string_view name,bool win32){
    return name.starts_with("identity_") || name.starts_with("dispatch_") || name.starts_with("cvt_wide_")
        ?msvcp_numeric_dispatch::base_image_address(win32):msvcp_collate::image_address(win32);
}
}
