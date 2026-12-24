#pragma once

// 需要 spv::HasResultAndType：引入端必須在第一次引入 spirv.hpp 之前定義 SPV_ENABLE_UTILITY_CODE。
#include <spirv.hpp>
#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace x64arm {
// HLSL 的 WaveReadLaneAt(x, f(WaveGetLaneIndex())) 常以固定樣式向鄰近 lane 取值，例如 ((lane+1)&31)|(lane&~31)、lane^4、(lane&30)|1。
// 轉譯後是任意索引的 simd_shuffle，Apple GPU 的成本約為固定距離旋轉的 8 倍。
// 索引只由 lane 編號與常數算出時，在 32 個 lane 上逐一求值，把它分解成「往後旋轉 d 個 lane」：
// - 全部 lane 的 d 相同：換成一次 OpGroupNonUniformRotateKHR（d 為 0 時是原值）。
// - 恰有兩種 d：兩次旋轉，再依 lane 編號的常數位元遮罩選取。
// 其餘（距離種類更多、索引含執行期資料、某個 lane 讀 32 以上）保持原樣。
// SIMD 寬度小於 32 時，原式讀到範圍外 lane 的結果本來就未定義；範圍內的結果與旋轉相同。
struct SpirvLaneShuffleStats {unsigned copies{},rotates{},pairs{},dynamic{};};

inline std::vector<std::uint32_t> spirv_lane_shuffle(std::span<const std::uint32_t> module,SpirvLaneShuffleStats* stats=nullptr){
    if(module.size()<5 || module[0]!=spv::MagicNumber)throw std::invalid_argument("lane 交換：SPIR-V 標頭不合法");
    SpirvLaneShuffleStats local{};auto& count=stats?*stats:local;
    using Lanes=std::array<std::uint32_t,32>;
    std::unordered_map<std::uint32_t,Lanes> lanes;                   // 只由 lane 編號與常數決定的 32 位元值
    std::unordered_set<std::uint32_t> lane_variables,ints,scalars;
    std::unordered_map<std::uint32_t,std::uint32_t> types;
    std::uint32_t uint_type=0,bool_type=0,bound=module[3];std::size_t first_function=module.size();
    struct Rewrite {std::size_t at;std::uint32_t first,second,mask;bool pair;};
    std::vector<Rewrite> rewrites;
    const auto fresh=[&]{return bound++;};
    for(std::size_t at=5;at<module.size();){
        const auto* w=module.data()+at;const auto length=w[0]>>16;const auto op=static_cast<spv::Op>(w[0]&0xffffU);
        if(!length || length>module.size()-at)throw std::invalid_argument("lane 交換：SPIR-V 指令越界");
        const auto binary=[&](auto calculate){
            if(length!=5 || !ints.count(w[1]))return;
            const auto a=lanes.find(w[3]),b=lanes.find(w[4]);if(a==lanes.end() || b==lanes.end())return;
            Lanes value;for(unsigned k=0;k<32;++k)value[k]=calculate(a->second[k],b->second[k]);
            lanes[w[2]]=value;
        };
        switch(op){
        case spv::OpDecorate:if(length==4 && w[2]==spv::DecorationBuiltIn && w[3]==spv::BuiltInSubgroupLocalInvocationId)lane_variables.insert(w[1]);break;
        case spv::OpTypeInt:if(length==4 && w[2]==32){ints.insert(w[1]);scalars.insert(w[1]);if(!w[3] && !uint_type)uint_type=w[1];}else if(length==4 && w[2]==16)scalars.insert(w[1]);break;
        case spv::OpTypeFloat:if(length>=3 && (w[2]==32 || w[2]==16))scalars.insert(w[1]);break;
        case spv::OpTypeBool:if(!bool_type)bool_type=w[1];break;
        case spv::OpConstant:if(length==4 && ints.count(w[1])){Lanes value;value.fill(w[3]);lanes[w[2]]=value;}break;
        case spv::OpConstantNull:if(length==3 && ints.count(w[1]))lanes[w[2]]={};break;
        case spv::OpLoad:if(length>=4 && lane_variables.count(w[3]) && ints.count(w[1])){Lanes value;for(unsigned k=0;k<32;++k)value[k]=k;lanes[w[2]]=value;}break;
        case spv::OpBitcast:case spv::OpCopyObject:if(length==4 && ints.count(w[1]))if(const auto from=lanes.find(w[3]);from!=lanes.end()){const auto value=from->second;lanes[w[2]]=value;}break;
        case spv::OpIAdd:binary([](std::uint32_t a,std::uint32_t b){return a+b;});break;
        case spv::OpISub:binary([](std::uint32_t a,std::uint32_t b){return a-b;});break;
        case spv::OpIMul:binary([](std::uint32_t a,std::uint32_t b){return a*b;});break;
        case spv::OpBitwiseAnd:binary([](std::uint32_t a,std::uint32_t b){return a&b;});break;
        case spv::OpBitwiseOr:binary([](std::uint32_t a,std::uint32_t b){return a|b;});break;
        case spv::OpBitwiseXor:binary([](std::uint32_t a,std::uint32_t b){return a^b;});break;
        case spv::OpFunction:if(first_function==module.size())first_function=at;break;
        case spv::OpGroupNonUniformShuffle:
            if(length==6){
                const auto index=lanes.find(w[5]);
                if(index==lanes.end()){++count.dynamic;break;}
                std::vector<std::uint32_t> distances;std::uint32_t mask=0;bool usable=true;
                for(std::uint32_t lane=0;lane<32 && usable;++lane){
                    if(index->second[lane]>=32){usable=false;break;}
                    const auto distance=(index->second[lane]-lane)&31U;
                    std::size_t slot=0;while(slot<distances.size() && distances[slot]!=distance)++slot;
                    if(slot==distances.size())distances.push_back(distance);
                    if(slot==1)mask|=1U<<lane;
                    if(distances.size()>2)usable=false;
                }
                if(!usable || (distances.size()==2 && !scalars.count(w[1]))){++count.dynamic;break;}
                const bool pair=distances.size()==2;
                rewrites.push_back({at,distances[0],pair?distances[1]:0,mask,pair});
                if(pair)++count.pairs;else if(distances[0])++count.rotates;else ++count.copies;
            }
            break;
        default:break;
        }
        at+=length;
    }
    if(rewrites.empty() || first_function==module.size() || !uint_type)return {module.begin(),module.end()};
    // 新增的常數與布林型別放在第一個函式之前（既有型別都已宣告）。
    std::vector<std::uint32_t> declarations,body;
    std::unordered_map<std::uint32_t,std::uint32_t> constants;
    const auto constant=[&](std::uint32_t value){
        if(const auto found=constants.find(value);found!=constants.end())return found->second;
        const auto id=fresh();declarations.insert(declarations.end(),{(4U<<16)|spv::OpConstant,uint_type,id,value});return constants[value]=id;
    };
    const auto boolean=[&]{if(!bool_type){bool_type=fresh();declarations.insert(declarations.end(),{(2U<<16)|spv::OpTypeBool,bool_type});}return bool_type;};
    const auto lane_variable=*lane_variables.begin();
    std::size_t copied=first_function;
    for(const auto& rewrite:rewrites){
        const auto* w=module.data()+rewrite.at;
        body.insert(body.end(),module.begin()+static_cast<std::ptrdiff_t>(copied),module.begin()+static_cast<std::ptrdiff_t>(rewrite.at));copied=rewrite.at+6;
        const auto emit=[&](std::initializer_list<std::uint32_t> words){body.insert(body.end(),words);};
        const auto rotate=[&](std::uint32_t result,std::uint32_t distance){
            if(distance)emit({(6U<<16)|spv::OpGroupNonUniformRotateKHR,w[1],result,w[3],w[4],constant(distance)});
            else emit({(4U<<16)|spv::OpCopyObject,w[1],result,w[4]});
        };
        if(!rewrite.pair){rotate(w[2],rewrite.first);continue;}
        const auto first=fresh(),second=fresh(),lane=fresh(),shifted=fresh(),bit=fresh(),chosen=fresh();
        rotate(first,rewrite.first);rotate(second,rewrite.second);
        emit({(4U<<16)|spv::OpLoad,uint_type,lane,lane_variable});
        emit({(5U<<16)|spv::OpShiftRightLogical,uint_type,shifted,constant(rewrite.mask),lane});
        emit({(5U<<16)|spv::OpBitwiseAnd,uint_type,bit,shifted,constant(1)});
        emit({(5U<<16)|spv::OpINotEqual,boolean(),chosen,bit,constant(0)});
        emit({(6U<<16)|spv::OpSelect,w[1],w[2],chosen,second,first});
    }
    body.insert(body.end(),module.begin()+static_cast<std::ptrdiff_t>(copied),module.end());
    std::vector<std::uint32_t> output(module.begin(),module.begin()+static_cast<std::ptrdiff_t>(first_function));
    output[3]=bound;
    output.insert(output.end(),declarations.begin(),declarations.end());
    output.insert(output.end(),body.begin(),body.end());
    return output;
}
}
