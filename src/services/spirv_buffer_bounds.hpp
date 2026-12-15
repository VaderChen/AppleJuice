#pragma once

// 需要 spv::HasResultAndType：引入端必須在第一次引入 spirv.hpp 之前定義 SPV_ENABLE_UTILITY_CODE。
#include <spirv.hpp>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace x64arm {
// D3D12 以描述元綁定的 raw／structured 緩衝 view 有範圍保證：讀取超出 view 回傳 0，寫入與原子運算不生效。
// Metal 的 device 緩衝沒有這項檢查；遊戲常以固定執行緒數讀寫、靠 view 範圍截斷
// （例如每組固定複製 2048 位元組的核心只給 12 位元組的 view），越界寫入會蓋掉相鄰資料，讀到的資料再讓迴圈跑上十億次。
// 這裡對 vkd3d 輸出中「結構成員為執行期陣列」的 storage buffer 元素存取（[成員, 索引] 兩層存取鏈）加上 OpArrayLength 檢查：
// - 讀取：以夾住的索引讀取，再依是否在範圍內選取讀值或 0（不改控制流程）。
// - 寫入與原子運算：拆成條件區塊；原子運算的結果在範圍外為 0。
// 長度由 SPIRV-Cross 的緩衝大小表或描述元表的長度欄提供，即 view 的位元組長度。
// 只處理 descriptor set 0（D3D 描述元）；引擎內部的暫存緩衝（例如幾何串流的 set 1）不在大小表內，不加檢查。
// UAV 計數器是固定長度陣列、常數緩衝不是 storage buffer，都不受影響。含 OpLoopMerge 的區塊不拆（迴圈標頭必須保留），只計入 skipped。
struct SpirvBufferBoundsStats {unsigned loads{},stores{},atomics{},skipped{};};

inline std::vector<std::uint32_t> spirv_buffer_bounds(std::span<const std::uint32_t> module,SpirvBufferBoundsStats* stats=nullptr){
    if(module.size()<5 || module[0]!=spv::MagicNumber)throw std::invalid_argument("緩衝範圍檢查：SPIR-V 標頭不合法");
    struct Instruction {std::size_t at;std::uint32_t length;spv::Op op;};
    std::vector<Instruction> list;
    for(std::size_t at=5;at<module.size();){
        const auto length=module[at]>>16;
        if(!length || length>module.size()-at)throw std::invalid_argument("緩衝範圍檢查：SPIR-V 指令越界");
        list.push_back({at,length,static_cast<spv::Op>(module[at]&0xffffU)});at+=length;
    }
    std::uint32_t bound=module[3];
    const auto fresh=[&]{return bound++;};
    std::unordered_set<std::uint32_t> buffer_blocks,blocks,runtime_arrays,floats;
    std::unordered_map<std::uint32_t,std::uint32_t> int_widths,constants,result_types,descriptor_sets,chain_bases;
    std::unordered_map<std::uint32_t,std::vector<std::uint32_t>> structs;
    std::unordered_map<std::uint32_t,std::pair<std::uint32_t,std::uint32_t>> pointers,vectors;
    std::uint32_t uint_type=0,bool_type=0;std::size_t first_function=module.size();
    for(const auto& i:list){
        const auto* w=module.data()+i.at;
        switch(i.op){
        case spv::OpDecorate:
            if(i.length>=3 && w[2]==spv::DecorationBufferBlock)buffer_blocks.insert(w[1]);
            if(i.length>=3 && w[2]==spv::DecorationBlock)blocks.insert(w[1]);
            if(i.length>=4 && w[2]==spv::DecorationDescriptorSet)descriptor_sets[w[1]]=w[3];
            break;
        case spv::OpTypeInt:if(i.length==4){int_widths[w[1]]=w[2];if(w[2]==32 && !w[3] && !uint_type)uint_type=w[1];}break;
        case spv::OpTypeBool:if(!bool_type)bool_type=w[1];break;
        case spv::OpTypeFloat:floats.insert(w[1]);break;
        case spv::OpTypeVector:if(i.length==4)vectors[w[1]]={w[2],w[3]};break;
        case spv::OpTypeRuntimeArray:runtime_arrays.insert(w[1]);break;
        case spv::OpTypeStruct:structs[w[1]].assign(w+2,w+i.length);break;
        case spv::OpTypePointer:if(i.length==4)pointers[w[1]]={w[2],w[3]};break;
        case spv::OpConstant:if(i.length==4 && int_widths.count(w[1]) && int_widths[w[1]]==32)constants[w[2]]=w[3];break;
        case spv::OpFunction:if(first_function==module.size())first_function=i.at;break;
        case spv::OpAccessChain:case spv::OpInBoundsAccessChain:if(i.length>=4)chain_bases[w[2]]=w[3];break;
        default:break;
        }
        bool has_result=false,has_type=false;spv::HasResultAndType(i.op,&has_result,&has_type);
        if(has_result && has_type && i.length>=3)result_types[w[2]]=w[1];
    }
    if(first_function==module.size())return {module.begin(),module.end()};
    // 元素存取鏈：結果 → {基底, 成員常數, 成員索引, 元素索引, 指標型別}。
    struct Chain {std::uint32_t base,member_id,member,index,pointer_type;};
    std::unordered_map<std::uint32_t,Chain> chains;
    const auto storage_struct=[&](std::uint32_t base,std::uint32_t member)->bool{
        auto root=base;for(unsigned depth=0;depth<8;++depth){const auto up=chain_bases.find(root);if(up==chain_bases.end())break;root=up->second;}
        if(const auto set=descriptor_sets.find(root);set==descriptor_sets.end() || set->second!=0)return false;
        const auto type=result_types.find(base);if(type==result_types.end())return false;
        const auto pointer=pointers.find(type->second);if(pointer==pointers.end())return false;
        const auto [storage,pointee]=pointer->second;
        const bool ssbo=(storage==spv::StorageClassUniform && buffer_blocks.count(pointee)) ||
                        (storage==spv::StorageClassStorageBuffer && blocks.count(pointee));
        if(!ssbo)return false;
        const auto found=structs.find(pointee);
        return found!=structs.end() && member<found->second.size() && runtime_arrays.count(found->second[member]);
    };
    const auto is_int32=[&](std::uint32_t value){
        const auto type=result_types.find(value);if(type==result_types.end())return false;
        const auto width=int_widths.find(type->second);return width!=int_widths.end() && width->second==32;
    };
    // 新增的型別與常數放在第一個函式之前（既有型別都已宣告）。
    std::vector<std::uint32_t> declarations;
    const auto need_uint=[&]{if(!uint_type){uint_type=fresh();declarations.insert(declarations.end(),{(4U<<16)|spv::OpTypeInt,uint_type,32,0});int_widths[uint_type]=32;}return uint_type;};
    const auto need_bool=[&]{if(!bool_type){bool_type=fresh();declarations.insert(declarations.end(),{(2U<<16)|spv::OpTypeBool,bool_type});}return bool_type;};
    std::unordered_map<std::uint32_t,std::uint32_t> nulls,bool_vectors;
    const auto null_of=[&](std::uint32_t type){
        if(const auto found=nulls.find(type);found!=nulls.end())return found->second;
        const auto id=fresh();declarations.insert(declarations.end(),{(3U<<16)|spv::OpConstantNull,type,id});return nulls[type]=id;
    };
    const auto bool_vector=[&](std::uint32_t count){
        if(const auto found=bool_vectors.find(count);found!=bool_vectors.end())return found->second;
        const auto boolean=need_bool();
        for(const auto& [id,vector]:vectors)if(vector.first==boolean && vector.second==count)return bool_vectors[count]=id;
        const auto id=fresh();declarations.insert(declarations.end(),{(4U<<16)|spv::OpTypeVector,id,boolean,count});return bool_vectors[count]=id;
    };
    // 結果型別是否可用 OpSelect 選 0：純量數值或數值向量。
    const auto selectable=[&](std::uint32_t type){
        if(int_widths.count(type) || floats.count(type))return true;
        const auto vector=vectors.find(type);
        return vector!=vectors.end() && (int_widths.count(vector->second.first) || floats.count(vector->second.first));
    };
    const auto is_atomic=[](spv::Op op){
        return (op>=spv::OpAtomicLoad && op<=spv::OpAtomicXor) || op==spv::OpAtomicFAddEXT || op==spv::OpAtomicFMinEXT || op==spv::OpAtomicFMaxEXT;
    };
    SpirvBufferBoundsStats local{};auto& count=stats?*stats:local;
    std::vector<std::uint32_t> body;
    // 函式逐一處理：拆區塊後，原區塊的出口改成最後一個合流區塊，既有 OpPhi 的來源區塊要一併改寫。
    std::vector<std::uint32_t> function;std::unordered_map<std::uint32_t,std::uint32_t> exits;std::vector<std::size_t> original_phis;
    std::uint32_t current=0,origin=0;bool loop_header=false;
    const auto emit=[&](std::initializer_list<std::uint32_t> words){function.insert(function.end(),words);};
    // 範圍判斷：OpArrayLength 與 OpULessThan，回傳布林 id。
    const auto in_range=[&](const Chain& chain){
        const auto length=fresh(),inside=fresh();
        emit({(5U<<16)|spv::OpArrayLength,need_uint(),length,chain.base,chain.member});
        emit({(5U<<16)|spv::OpULessThan,need_bool(),inside,chain.index,length});
        return inside;
    };
    // 拆區塊：目前區塊以條件分支結束，回傳 {then, merge}。
    const auto split=[&](std::uint32_t inside){
        const auto then=fresh(),merge=fresh();
        emit({(3U<<16)|spv::OpSelectionMerge,merge,spv::SelectionControlMaskNone});
        emit({(4U<<16)|spv::OpBranchConditional,inside,then,merge});
        emit({(2U<<16)|spv::OpLabel,then});
        return std::pair{then,merge};
    };
    const auto flush_function=[&]{
        for(const auto at:original_phis){
            const auto length=function[at]>>16;
            for(std::uint32_t k=4;k+1<length;k+=2)if(const auto exit=exits.find(function[at+k]);exit!=exits.end())function[at+k]=exit->second;
        }
        body.insert(body.end(),function.begin(),function.end());function.clear();exits.clear();original_phis.clear();
    };
    bool in_function=false;
    for(std::size_t n=0;n<list.size();++n){
        const auto& i=list[n];const auto* w=module.data()+i.at;
        if(i.at<first_function){continue;}
        if(i.op==spv::OpFunction)in_function=true;
        if(!in_function){body.insert(body.end(),w,w+i.length);continue;}
        if(i.op==spv::OpLabel){
            current=origin=w[1];
            // 區塊內有 OpLoopMerge（迴圈標頭）時不拆。
            loop_header=false;
            for(std::size_t k=n+1;k<list.size() && list[k].op!=spv::OpLabel && list[k].op!=spv::OpFunctionEnd;++k)if(list[k].op==spv::OpLoopMerge){loop_header=true;break;}
        }
        if(i.op==spv::OpPhi)original_phis.push_back(function.size());
        if((i.op==spv::OpAccessChain || i.op==spv::OpInBoundsAccessChain) && i.length==6){
            const auto member=constants.find(w[4]);
            if(member!=constants.end() && storage_struct(w[3],member->second) && is_int32(w[5]))
                chains[w[2]]={w[3],w[4],member->second,w[5],w[1]};
        }
        if(i.op==spv::OpLoad && i.length>=4){
            if(const auto chain=chains.find(w[3]);chain!=chains.end()){
                const auto& c=chain->second;const auto type=w[1];
                const auto inside=in_range(c);
                const auto clamped=fresh(),pointer=fresh(),value=fresh();
                emit({(6U<<16)|spv::OpSelect,result_types[c.index],clamped,inside,c.index,null_of(result_types[c.index])});
                emit({(6U<<16)|spv::OpAccessChain,c.pointer_type,pointer,c.base,c.member_id,clamped});
                function.push_back((i.length<<16)|spv::OpLoad);function.insert(function.end(),{type,value,pointer});function.insert(function.end(),w+4,w+i.length);
                if(selectable(type)){
                    auto condition=inside;
                    if(const auto vector=vectors.find(type);vector!=vectors.end()){
                        condition=fresh();const auto components=vector->second.second;
                        function.push_back(((3U+components)<<16)|spv::OpCompositeConstruct);function.insert(function.end(),{bool_vector(components),condition});
                        for(std::uint32_t k=0;k<components;++k)function.push_back(inside);
                    }
                    emit({(6U<<16)|spv::OpSelect,type,w[2],condition,value,null_of(type)});
                }else{
                    // 無法選 0 的複合型別：保留夾住索引的讀值。
                    emit({(4U<<16)|spv::OpCopyObject,type,w[2],value});++count.skipped;
                }
                ++count.loads;continue;
            }
        }
        const bool store=i.op==spv::OpStore && i.length>=3;
        const bool atomic=is_atomic(i.op);
        if(store || atomic){
            const auto pointer_word=store || i.op==spv::OpAtomicStore?1U:3U;
            if(pointer_word<i.length)if(const auto chain=chains.find(w[pointer_word]);chain!=chains.end()){
                if(loop_header){++count.skipped;function.insert(function.end(),w,w+i.length);continue;}
                const auto inside=in_range(chain->second);
                const auto head=current;const auto [then,merge]=split(inside);
                const bool has_result=atomic && i.op!=spv::OpAtomicStore;
                std::uint32_t result=0;
                if(has_result){
                    result=fresh();function.insert(function.end(),{w[0],w[1],result});function.insert(function.end(),w+3,w+i.length);
                }else function.insert(function.end(),w,w+i.length);
                emit({(2U<<16)|spv::OpBranch,merge});
                emit({(2U<<16)|spv::OpLabel,merge});
                if(has_result)emit({(7U<<16)|spv::OpPhi,w[1],w[2],result,then,null_of(w[1]),head});
                current=merge;exits[origin]=merge;
                if(store)++count.stores;else ++count.atomics;
                continue;
            }
        }
        function.insert(function.end(),w,w+i.length);
        if(i.op==spv::OpFunctionEnd){in_function=false;flush_function();}
    }
    if(!count.loads && !count.stores && !count.atomics)return {module.begin(),module.end()};
    std::vector<std::uint32_t> output(module.begin(),module.begin()+static_cast<std::ptrdiff_t>(first_function));
    output[3]=bound;
    output.insert(output.end(),declarations.begin(),declarations.end());
    output.insert(output.end(),body.begin(),body.end());
    return output;
}
}
