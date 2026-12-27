#pragma once
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <algorithm>
#include <atomic>
#include <bitset>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm {
// 貼圖型別的精簡宣告。Metal 標準庫的 texture2d<float> 等類別由十多個基底類別組成（取樣、讀、寫、收集、各種原子運算……），
// 並為每種位址空間組合宣告複製建構與指派；前端每具現化一種型別、或把它放進參數緩衝結構，就要對全部基底逐一做多載解析
//（成本與著色器大小無關）。這裡在原文前面為實際用到的型別加上明確特化：控制代碼不變，只繼承原文
// 真正呼叫到的方法所在的基底，get_*／fence 直接轉呼叫同一個內建函式，複製改用隱含的平凡複製；用到其他方法時繼承完整基底。
// 型別名稱相同，產生的中介碼除宣告順序與編號外相同（以 -emit-llvm 比對）。
// 用到標準庫的內部名稱，因此只在已驗證的 3.1 與 4.0 使用；編譯失敗一律以原文重編，連續失敗而從未成功時（標準庫改版）整個程序
// 停用。X64ARM_METAL_TEXTURE_PRELUDE=0 關閉。
inline constexpr const char* metal_prelude_head="#include <metal_stdlib>\n#pragma METAL internals : enable\n#if defined(__HAVE_DEVICE_COHERENT_READ_WRITE_TEXTURES__)\n#define X64ARM_TEXTURE_COHERENCE memory_coherence_threadgroup,\n#else\n#define X64ARM_TEXTURE_COHERENCE\n#endif\n";
inline std::string metal_texture_prelude(std::string_view source){
    enum Shape:unsigned {Color=1,Samples=2,Buffer=4,Line=8,Volume=16,Layers=32};
    struct Kind {std::string_view name,handle;unsigned shape;};
    static constexpr Kind kinds[]={{"texture1d","texture_1d",Color|Line},{"texture1d_array","texture_1d_array",Color|Line|Layers},{"texture2d","texture_2d",Color},
        {"texture2d_array","texture_2d_array",Color|Layers},{"texture3d","texture_3d",Color|Volume},{"texturecube","texture_cube",Color},{"texturecube_array","texture_cube_array",Color|Layers},
        {"texture2d_ms","texture_2d_ms",Color|Samples},{"texture2d_ms_array","texture_2d_ms_array",Color|Samples|Layers},{"texture_buffer","texture_buffer_1d",Color|Buffer|Line},{"depth2d","depth_2d",0},
        {"depth2d_array","depth_2d_array",Layers},{"depthcube","depth_cube",0},{"depthcube_array","depth_cube_array",Layers},{"depth2d_ms","depth_2d_ms",Samples},{"depth2d_ms_array","depth_2d_ms_array",Samples|Layers}};
    static constexpr std::string_view types[]={"float","half","int","uint","short","ushort"},accesses[]={"sample","read","write","read_write"};
    struct Query {std::string_view name;unsigned required,excluded;bool lod;};
    static constexpr Query queries[]={{"get_width",0,0,true},{"get_height",0,Line,true},{"get_depth",Volume,0,true},{"get_array_size",Layers,0,false},{"get_num_mip_levels",0,Samples|Buffer,false},{"get_num_samples",Samples,0,false}};
    static constexpr struct {std::string_view name;unsigned required,excluded;} bases[]={{"sample",0,Samples|Buffer},{"gather",0,Samples|Line|Volume},{"read",0,0},{"write",Color,Samples}};
    const auto letter=[](char c){return std::isalnum(static_cast<unsigned char>(c)) || c=='_';};
    const auto blank=[](char c){return c==' ' || c=='\t' || c=='\n' || c=='\r';};
    std::size_t at=0;
    const auto skip=[&]{while(at<source.size() && blank(source[at]))++at;};
    const auto next=[&]{skip();const auto from=at;while(at<source.size() && letter(source[at]))++at;return source.substr(from,at-from);};
    const auto symbol=[&](std::string_view text){skip();if(source.compare(at,text.size(),text)!=0)return false;at+=text.size();return true;};
    struct Use {const Kind* kind;std::string_view type,access;};
    std::bitset<std::size(kinds)*std::size(types)*std::size(accesses)> seen;std::vector<Use> uses;
    for(auto open=source.find('<');open!=std::string_view::npos;open=source.find('<',open+1)){
        std::size_t begin=open;while(begin && letter(source[begin-1]))--begin;
        const auto name=source.substr(begin,open-begin);if(name.size()<7 || (name[0]!='t' && name[0]!='d'))continue;
        const auto kind=std::find_if(std::begin(kinds),std::end(kinds),[&](const Kind& k){return k.name==name;});if(kind==std::end(kinds))continue;
        at=open+1;auto type=next();if(type=="metal" && symbol("::"))type=next();
        const auto channel=std::find(std::begin(types),std::end(types),type);if(channel==std::end(types))continue;
        std::string_view access=(kind->shape&(Samples|Buffer))?"read":"sample";
        if(symbol(",")){auto scope=next();if(scope=="metal" && symbol("::"))scope=next();if(scope!="access" || !symbol("::"))continue;access=next();}
        if(!symbol(">"))continue;
        const auto mode=std::find(std::begin(accesses),std::end(accesses),access);if(mode==std::end(accesses))continue;
        const auto index=(static_cast<std::size_t>(kind-std::begin(kinds))*std::size(types)+static_cast<std::size_t>(channel-std::begin(types)))*std::size(accesses)+static_cast<std::size_t>(mode-std::begin(accesses));
        if(!seen[index]){seen[index]=true;uses.push_back({kind,*channel,*mode});}
    }
    if(uses.empty())return {};
    // 原文呼叫到的方法（不分變數）；多算只是多繼承一個基底，少算會編譯失敗而退回原文。
    unsigned base=0,query=0;bool fence=false,complete=false;
    for(auto dot=source.find('.');dot!=std::string_view::npos && !complete;dot=source.find('.',dot+1)){
        at=dot+1;const auto name=next();if(name.size()<4 || !symbol("("))continue;
        if(name=="sample" || name=="sample_compare")base|=1;
        else if(name=="gather" || name=="gather_compare")base|=2;
        else if(name=="read")base|=4;
        else if(name=="write")base|=8;
        else if(name=="fence")fence=true;
        else if(name.starts_with("get_")){
            const auto found=std::find_if(std::begin(queries),std::end(queries),[&](const Query& q){return q.name==name;});
            if(found==std::end(queries))complete=true;else query|=1U<<(found-std::begin(queries));
        }else if(name.starts_with("calculate_") || name.starts_with("sparse_") || name.starts_with("atomic_"))complete=true;
    }
    std::string out=metal_prelude_head;out+="namespace metal{\n";
    for(const auto& use:uses){
        const auto shape=use.kind->shape;const auto fits=[&](unsigned required,unsigned excluded){return (shape&required)==required && !(shape&excluded);};
        const std::string name(use.kind->name),head="<"+std::string(use.type)+",access::"+std::string(use.access)+",",arguments=head+"__memory_coherence_threadgroup>",handle=std::string(use.kind->handle)+"_t(t";
        out+="template<> struct "+name+head+"X64ARM_TEXTURE_COHERENCE void>";
        if(complete)out+=":_"+name+arguments+"{";
        else{
            char separator=':';
            for(unsigned i=0;i<std::size(bases);++i)if((base&(1U<<i)) && fits(bases[i].required,bases[i].excluded)){out+=separator;out+="_"+name+"_"+std::string(bases[i].name)+arguments;separator=',';}
            out+="{";
            for(unsigned i=0;i<std::size(queries);++i)if((query&(1U<<i)) && fits(queries[i].required,queries[i].excluded))
                for(const char* space:{"thread","device","constant"}){
                    const bool lod=queries[i].lod && !(shape&(Samples|Buffer));const std::string method(queries[i].name);
                    out+="METAL_FUNC uint "+method+(lod?"(uint lod=0) const ":"() const ")+space+"{return __metal_"+method+"_"+handle+(lod?",lod);}":");}");
                }
            if(fence && fits(Color,Samples))for(const char* space:{"thread","device","constant"})out+=std::string("METAL_FUNC void fence() ")+space+"{__metal_fence_"+handle+");}";
        }
        out+="__metal_"+std::string(use.kind->handle)+"_t t;};\n";
    }
    return out+"}\n#undef X64ARM_TEXTURE_COHERENCE\n#pragma METAL internals : disable\n";
}
inline std::atomic<unsigned> metal_prelude_built{0},metal_prelude_failed{0};
inline NSString* metal_prelude_source(NSString* source,MTLCompileOptions* options){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_TEXTURE_PRELUDE");return !value || std::string_view(value)!="0";}();
    if(!enabled || !options)return nil;
    if(@available(macOS 14.0,*)){
        const auto version=static_cast<unsigned long>(options.languageVersion);if((version!=0x30001UL && version!=0x40000UL) || (!metal_prelude_built.load(std::memory_order_relaxed) && metal_prelude_failed.load(std::memory_order_relaxed)>=4))return nil;
        @autoreleasepool{
            const char* text=source.UTF8String;if(!text || std::string_view(text).starts_with(metal_prelude_head))return nil; // Vulkan 掛接點會再收到已加過的原文。
            const auto prelude=metal_texture_prelude(text);
            return prelude.empty()?nil:[[NSString stringWithUTF8String:prelude.c_str()] stringByAppendingString:source];
        }
    }
    return nil;
}
// 只在原文可以編譯時才算精簡宣告的失敗；原文本身有錯（或需要較新語法）與它無關。
inline void metal_prelude_result(bool built,bool original){
    if(built)metal_prelude_built.fetch_add(1,std::memory_order_relaxed);
    else if(original && metal_prelude_failed.fetch_add(1,std::memory_order_relaxed)<4 && std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"metal_texture_prelude fallback=1\n");
}
}
