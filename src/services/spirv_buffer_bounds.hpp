#pragma once

// 需要 spv::HasResultAndType：引入端必須在第一次引入 spirv.hpp 之前定義 SPV_ENABLE_UTILITY_CODE。
#include <spirv.hpp>
#include <algorithm>
#include <cstdint>
#include <span>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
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
// 同一筆資料的多次讀取（Load2～Load4、structured 緩衝的各欄位）：vkd3d 拆成 32 位元純量讀取，逐一檢查時 Metal 無法合併成向量讀取，
// 每筆又各帶判斷與選取。同一區塊內、索引只差常數、中間沒有寫入或同步的讀取改為呼叫一個輔助函式 x64arm_load_<k>：函式內仍逐分量檢查
// （語義與原本相同），轉成 MSL 後由 msl_buffer_loads 在函式開頭加上「整群都在範圍內就直接以向量讀取」的快速路徑。
// 索引先正規化：常數折疊、乘常數與左移的分配（模 2^32 恆等），以及位元組位址右移 2 位（模 2^30）；所以位址繞回的結果也與逐分量相同。
struct SpirvBufferLoadGroup {
    // 相對於參數索引的字組位移，依位移排序並切成最多 4 個連續字組的段；每段是傳回值的一個成員（只有一段時直接傳回向量）。
    struct Run {std::int32_t offset;std::uint32_t count;};
    std::vector<Run> runs;
    // 快速路徑要求參數索引加上 low～high 都在範圍內（右移的索引連同右移後的位移一併列入，排除模 2^30 繞回）。
    std::int32_t low{},high{};
};
struct SpirvBufferBoundsStats {unsigned loads{},stores{},atomics{},skipped{};std::vector<SpirvBufferLoadGroup> groups;unsigned calls{};};

// 在 x64arm_load_<k> 的 MSL 定義開頭插入向量讀取；傳回插入的函式數。找不到預期樣式時保留原本逐分量的內容。
inline unsigned msl_buffer_loads(std::string& source,std::span<const SpirvBufferLoadGroup> groups){
    unsigned changed=0;
    const auto word=[](char c){return (c>='0' && c<='9') || (c>='a' && c<='z') || (c>='A' && c<='Z') || c=='_';};
    for(std::size_t k=0;k<groups.size();++k){
        const auto name=" x64arm_load_"+std::to_string(k)+"(";const auto& runs=groups[k].runs;if(runs.empty())continue;
        // 定義行：「傳回型別 x64arm_load_k(uint 參數, …)」，之後是函式本體。呼叫端都在定義之後。
        const auto at=source.find(name);if(at==std::string::npos)continue;
        const auto line=source.rfind('\n',at)+1,open=at+name.size()-1;
        auto close=open;for(int depth=0;close<source.size();++close){if(source[close]=='(')++depth;else if(source[close]==')' && !--depth)break;}
        if(source.compare(close,4,")\n{\n")!=0)continue;
        const auto type=source.substr(line,at-line);const auto comma=std::min(source.find(',',open),close);
        auto first=comma;while(first>open && word(source[first-1]))--first;
        const auto index=source.substr(first,comma-first);
        const auto body=close+4,end=source.find("\n}\n",close);
        if(end==std::string::npos || type.empty() || index.empty() || !std::all_of(type.begin(),type.end(),word))continue;
        // 第一個範圍判斷「bool _a = … < 長度;」與它的元素「陣列[_a ? …」。
        const auto check=source.find("bool ",body);if(check>=end)continue;
        const auto assign=source.find(" = ",check),less=source.find(" < ",check),stop=source.find(";\n",check);
        if(assign>=less || less>=stop || stop>=end)continue;
        const auto flag=source.substr(check+5,assign-check-5),length=source.substr(less+3,stop-less-3);
        if(flag.empty() || !std::all_of(flag.begin(),flag.end(),word))continue;
        const auto element=source.find("["+flag+" ? ",stop);if(element>=end)continue;
        auto start=element;for(int depth=0;start>stop;--start){
            const char c=source[start-1];
            if(c==')' || c==']')++depth;else if(c=='(' || c=='['){if(!depth)break;--depth;}
            else if(!depth && (c==' ' || c=='\n' || c==','))break;
        }
        const auto array=source.substr(start,element-start);if(array.empty())continue;
        const auto low=groups[k].low;const auto span=static_cast<std::uint32_t>(groups[k].high-low);
        std::string fast="    const uint x64arm_count = uint("+length+");\n    const uint x64arm_first = "+index+(low?" + "+std::to_string(static_cast<std::uint32_t>(low))+"u":"")+
            ";\n    if (x64arm_first < x64arm_count && x64arm_count - x64arm_first > "+std::to_string(span)+"u)\n        return "+(runs.size()>1?type+"{":"");
        for(std::size_t n=0;n<runs.size();++n){
            const auto offset=static_cast<std::uint32_t>(runs[n].offset-low);const auto count=std::to_string(runs[n].count);
            const auto place=array+"[x64arm_first"+(offset?" + "+std::to_string(offset)+"u":"")+"]";
            if(n)fast+=", ";
            fast+=runs[n].count==1?place:"uint"+count+"(*reinterpret_cast<const device packed_uint"+count+"*>(&"+place+"))";
        }
        fast+=runs.size()>1?"};\n":";\n";
        source.insert(body,fast);++changed;
    }
    return changed;
}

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
    std::unordered_set<std::uint32_t> buffer_blocks,blocks,runtime_arrays,floats,ordered,unsigned_ints,variables;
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
            if(i.length>=3 && (w[2]==spv::DecorationCoherent || w[2]==spv::DecorationVolatile))ordered.insert(w[1]);
            break;
        case spv::OpMemberDecorate:if(i.length>=4 && (w[3]==spv::DecorationCoherent || w[3]==spv::DecorationVolatile))ordered.insert(w[1]);break;
        case spv::OpVariable:variables.insert(w[2]);break;
        case spv::OpTypeInt:if(i.length==4){int_widths[w[1]]=w[2];if(w[2]==32 && !w[3]){unsigned_ints.insert(w[1]);if(!uint_type)uint_type=w[1];}}break;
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
    // 索引正規化：值 = 根 + offset（模 2^32）；shifted 時為 ((根 + inner) 模 2^30) + offset，source 是右移 2 位那個指令的結果。
    struct Value {std::uint32_t key{},offset{};bool shifted{};std::uint32_t inner{},source{};};
    std::unordered_map<std::uint32_t,std::size_t> definitions;
    for(std::size_t k=0;k<list.size();++k){
        bool has_result=false,has_type=false;spv::HasResultAndType(list[k].op,&has_result,&has_type);
        if(has_result && has_type && list[k].length>=3)definitions[module[list[k].at+2]]=k;
    }
    std::map<std::vector<std::uint32_t>,std::uint32_t> interned;std::unordered_map<std::uint32_t,Value> canonical;
    const auto intern=[&](std::vector<std::uint32_t> parts){return interned.try_emplace(std::move(parts),static_cast<std::uint32_t>(interned.size()+1)).first->second;};
    const auto identity=[&](const Value& v){return intern({1U,v.key,v.offset,v.shifted,v.inner});};
    const auto normalize=[&](auto&& self,std::uint32_t id,unsigned depth)->Value{
        if(const auto found=canonical.find(id);found!=canonical.end())return found->second;
        if(const auto value=constants.find(id);value!=constants.end())return {0,value->second};
        const Value opaque{intern({0U,id}),0};
        const auto definition=definitions.find(id);if(definition==definitions.end() || depth>48)return opaque;
        const auto& i=list[definition->second];const auto* w=module.data()+i.at;
        const auto width=int_widths.find(w[1]);if(width==int_widths.end() || width->second!=32)return opaque;
        const auto literal=[](const Value& v){return !v.key && !v.shifted;};
        Value result=opaque;
        if((i.op==spv::OpIAdd || i.op==spv::OpISub) && i.length==5){
            const auto a=self(self,w[3],depth+1),b=self(self,w[4],depth+1);
            if(literal(b)){result=a;result.offset=i.op==spv::OpIAdd?a.offset+b.offset:a.offset-b.offset;}
            else if(i.op==spv::OpIAdd && literal(a)){result=b;result.offset+=a.offset;}
            else if(i.op==spv::OpIAdd && !a.shifted && !b.shifted)result={intern({2U,std::min(a.key,b.key),std::max(a.key,b.key)}),a.offset+b.offset};
            else result={intern({3U,static_cast<std::uint32_t>(i.op),identity(a),identity(b)}),0};
        }else if((i.op==spv::OpIMul || i.op==spv::OpShiftLeftLogical) && i.length==5){
            auto a=self(self,w[3],depth+1),b=self(self,w[4],depth+1);
            if(i.op==spv::OpIMul && literal(a))std::swap(a,b);
            if(literal(b) && !a.shifted && (i.op==spv::OpIMul || b.offset<32)){
                const auto scale=i.op==spv::OpIMul?b.offset:1U<<b.offset;
                result=literal(a)?Value{0,a.offset*scale}:Value{intern({4U,a.key,scale}),a.offset*scale};
            }else result={intern({3U,static_cast<std::uint32_t>(i.op),identity(a),identity(b)}),0};
        }else if(i.op==spv::OpShiftRightLogical && i.length==5){
            const auto a=self(self,w[3],depth+1),b=self(self,w[4],depth+1);
            if(literal(a) && literal(b) && b.offset<32)result={0,a.offset>>b.offset};
            else if(literal(b) && b.offset==2 && !a.shifted && !(a.offset&3U))result={intern({5U,a.key}),0,true,a.offset>>2U,id};
            else result={intern({3U,static_cast<std::uint32_t>(i.op),identity(a),identity(b)}),0};
        }else if((i.op==spv::OpBitwiseOr || i.op==spv::OpBitwiseAnd || i.op==spv::OpBitwiseXor) && i.length==5)
            result={intern({3U,static_cast<std::uint32_t>(i.op),identity(self(self,w[3],depth+1)),identity(self(self,w[4],depth+1))}),0};
        else if(i.op==spv::OpCompositeExtract && i.length==5)result={intern({6U,w[3],w[4]}),0};
        canonical[id]=result;return result;
    };
    // 輔助函式：元素為 (右移後的位移, 之後的位移)；每個元素的索引 = shifted ? ((參數 + 位移) 模 2^30) + 位移 : 參數 + 位移。
    using Element=std::pair<std::int32_t,std::int32_t>;
    struct Helper {std::uint32_t id,variable,member_id,member,pointer_type,element_type,table_type;bool shifted;std::vector<Element> elements;std::uint32_t result_type;SpirvBufferLoadGroup shape;};
    using Key=std::tuple<std::uint32_t,std::uint32_t,bool,bool,std::vector<Element>>;
    std::map<Key,Helper> helpers;std::vector<const Helper*> order;
    struct Part {std::uint32_t result,run,component;bool whole,scalar;};struct Leader {const Helper* helper;std::uint32_t index,descriptor,result;};
    std::unordered_map<std::uint32_t,Part> grouped;std::unordered_map<std::uint32_t,Leader> leaders;
    std::unordered_map<std::uint32_t,std::pair<std::uint32_t,std::uint32_t>> table_chains; // 描述元陣列元素：結果 → {變數, 描述元索引}
    std::map<std::vector<std::uint32_t>,std::uint32_t> result_structs;
    const auto vector_type=[&](std::uint32_t scalar,std::uint32_t width){
        if(width==1)return scalar;
        for(const auto& [id,vector]:vectors)if(vector.first==scalar && vector.second==width)return id;
        const auto id=fresh();declarations.insert(declarations.end(),{(4U<<16)|spv::OpTypeVector,id,scalar,width});vectors[id]={scalar,width};return id;
    };
    const auto group_loads=[&](std::size_t first){
        struct Load {std::uint32_t id;Element element;std::int32_t total;};
        struct Open {std::uint32_t base,variable,descriptor,descriptor_key,member_id,member,pointer_type,type;Value value;std::uint32_t index;std::int32_t low,high;std::vector<Load> loads;};
        std::vector<Open> open,done;std::unordered_map<std::uint32_t,Chain> local;
        const auto close=[&]{for(auto& g:open)if(g.low!=g.high)done.push_back(std::move(g));open.clear();};
        for(std::size_t k=first+1;k<list.size() && list[k].op!=spv::OpLabel && list[k].op!=spv::OpFunctionEnd;++k){
            const auto& i=list[k];const auto* w=module.data()+i.at;
            if((i.op==spv::OpAccessChain || i.op==spv::OpInBoundsAccessChain) && i.length==6){
                const auto member=constants.find(w[4]);
                if(member!=constants.end() && storage_struct(w[3],member->second))local[w[2]]={w[3],w[4],member->second,w[5],w[1]};
            }else if((i.op==spv::OpAccessChain || i.op==spv::OpInBoundsAccessChain) && i.length==5){
                if(variables.count(w[3]))table_chains[w[2]]={w[3],w[4]};
            }else if(i.op==spv::OpLoad && i.length==4){
                const auto chain=local.find(w[3]);if(chain==local.end() || !unsigned_ints.count(w[1]))continue;
                const auto& c=chain->second;if(!unsigned_ints.count(result_types[c.index]))continue;
                std::uint32_t variable=c.base,descriptor=0,descriptor_key=0;
                if(const auto table=table_chains.find(c.base);table!=table_chains.end()){
                    variable=table->second.first;descriptor=table->second.second;if(!unsigned_ints.count(result_types[descriptor]))continue;
                    descriptor_key=identity(normalize(normalize,descriptor,0));}
                if(!variables.count(variable) || ordered.count(variable) || ordered.count(pointers[result_types[c.base]].second))continue;
                const auto value=normalize(normalize,c.index,0);if(value.shifted && !unsigned_ints.count(result_types[value.source]))continue;
                bool placed=false;
                for(auto& g:open){
                    if(placed || g.variable!=variable || g.descriptor_key!=descriptor_key || g.member!=c.member || g.type!=w[1] || g.value.key!=value.key || g.value.shifted!=value.shifted)continue;
                    // 模 2^30 的差值以符號延伸還原；參數取領頭讀取的索引（右移時取右移的結果），其後的位移才加上。
                    const Element element=value.shifted?Element{static_cast<std::int32_t>((value.inner-g.value.inner)<<2U)>>2,static_cast<std::int32_t>(value.offset)}:
                        Element{0,static_cast<std::int32_t>(value.offset-g.value.offset)};
                    if(element.first<-256 || element.first>256 || element.second<-256 || element.second>256)continue;
                    const auto total=element.first+element.second,low=std::min(g.low,total),high=std::max(g.high,total);
                    if(high-low>255 || g.loads.size()>=64)continue;
                    g.loads.push_back({w[2],element,total});g.low=low;g.high=high;placed=true;
                }
                if(!placed){
                    const Element element{0,value.shifted?static_cast<std::int32_t>(value.offset):0};
                    if(element.second<-256 || element.second>256)continue;
                    open.push_back({c.base,variable,descriptor,descriptor_key,c.member_id,c.member,c.pointer_type,w[1],value,value.shifted?value.source:c.index,element.second,element.second,{{w[2],element,element.second}}});
                }
            }else if(i.op==spv::OpStore && i.length>=3){
                // 只寫函式內變數的不影響緩衝；其他寫入、原子運算、影像寫入、呼叫與同步都會結束目前的分組，讀取不跨越它們。
                const auto type=result_types.find(w[1]);const auto pointer=type==result_types.end()?pointers.end():pointers.find(type->second);
                if(pointer==pointers.end() || (pointer->second.first!=spv::StorageClassFunction && pointer->second.first!=spv::StorageClassPrivate && pointer->second.first!=spv::StorageClassOutput))close();
            }else if((i.op>=spv::OpAtomicLoad && i.op<=spv::OpAtomicXor) || is_atomic(i.op) || i.op==spv::OpCopyMemory || i.op==spv::OpCopyMemorySized || i.op==spv::OpImageWrite ||
                    i.op==spv::OpFunctionCall || i.op==spv::OpControlBarrier || i.op==spv::OpMemoryBarrier)close();
        }
        close();
        for(const auto& g:done){
            // 依位移排序並去除重複；位移相同但組成不同（右移前後）的保留各自一筆，不併入連續段。
            std::vector<Element> elements;for(const auto& load:g.loads)elements.push_back(load.element);
            std::sort(elements.begin(),elements.end(),[](const Element& a,const Element& b){return std::pair{a.first+a.second,a.first}<std::pair{b.first+b.second,b.first};});
            elements.erase(std::unique(elements.begin(),elements.end()),elements.end());
            const auto table_type=g.descriptor?result_types[g.base]:0U;
            auto& helper=helpers[{g.variable,g.member,table_type!=0,g.value.shifted,elements}];
            if(!helper.id){
                helper={fresh(),g.variable,g.member_id,g.member,g.pointer_type,g.type,table_type,g.value.shifted,elements,0,{}};
                auto& runs=helper.shape.runs;helper.shape.low=elements.front().first+elements.front().second;helper.shape.high=elements.back().first+elements.back().second;
                for(const auto& e:elements){
                    const auto total=e.first+e.second;
                    if(g.value.shifted){helper.shape.low=std::min(helper.shape.low,e.first);helper.shape.high=std::max(helper.shape.high,e.first);}
                    if(!runs.empty() && runs.back().count<4 && total==runs.back().offset+static_cast<std::int32_t>(runs.back().count))++runs.back().count;else runs.push_back({total,1});
                }
                std::vector<std::uint32_t> members;for(const auto& run:runs)members.push_back(vector_type(g.type,run.count));
                if(members.size()==1)helper.result_type=members[0];
                else{
                    auto& type=result_structs[members];
                    if(!type){type=fresh();declarations.push_back(static_cast<std::uint32_t>((2+members.size())<<16)|spv::OpTypeStruct);declarations.push_back(type);declarations.insert(declarations.end(),members.begin(),members.end());}
                    helper.result_type=type;
                }
                order.push_back(&helper);
            }
            const auto result=fresh();leaders[g.loads[0].id]={&helper,g.index,g.descriptor,result};
            for(const auto& load:g.loads){
                auto position=static_cast<std::uint32_t>(std::find(elements.begin(),elements.end(),load.element)-elements.begin());std::uint32_t run=0;
                while(position>=helper.shape.runs[run].count)position-=helper.shape.runs[run++].count;
                grouped[load.id]={result,run,position,helper.shape.runs.size()==1,helper.shape.runs[run].count==1};
            }
            ++count.calls;
        }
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
            group_loads(n);
        }
        if(i.op==spv::OpPhi)original_phis.push_back(function.size());
        if((i.op==spv::OpAccessChain || i.op==spv::OpInBoundsAccessChain) && i.length==6){
            const auto member=constants.find(w[4]);
            if(member!=constants.end() && storage_struct(w[3],member->second) && is_int32(w[5]))
                chains[w[2]]={w[3],w[4],member->second,w[5],w[1]};
        }
        if(i.op==spv::OpLoad && i.length==4)if(const auto part=grouped.find(w[2]);part!=grouped.end()){
            if(const auto leader=leaders.find(w[2]);leader!=leaders.end()){
                const auto& call=leader->second;
                function.push_back(((call.helper->table_type?6U:5U)<<16)|spv::OpFunctionCall);
                function.insert(function.end(),{call.helper->result_type,call.result,call.helper->id,call.index});if(call.helper->table_type)function.push_back(call.descriptor);
            }
            const auto& p=part->second;
            if(p.whole)emit({(5U<<16)|spv::OpCompositeExtract,w[1],w[2],p.result,p.component});
            else if(p.scalar)emit({(5U<<16)|spv::OpCompositeExtract,w[1],w[2],p.result,p.run});
            else emit({(6U<<16)|spv::OpCompositeExtract,w[1],w[2],p.result,p.run,p.component});
            ++count.loads;continue;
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
    // 輔助函式本體：逐分量檢查後組成傳回值，與內嵌的檢查相同。
    std::vector<std::uint32_t> names;std::map<std::pair<std::uint32_t,bool>,std::uint32_t> signatures;std::unordered_map<std::uint32_t,std::uint32_t> literals;
    const auto literal_of=[&](std::uint32_t value){
        auto& id=literals[value];if(!id){id=fresh();declarations.insert(declarations.end(),{(4U<<16)|spv::OpConstant,uint_type,id,value});}return id;
    };
    for(const auto* item:order){
        const auto& h=*item;const bool table=h.table_type!=0;need_uint();
        auto& signature=signatures[{h.result_type,table}];
        if(!signature){signature=fresh();declarations.push_back(((table?5U:4U)<<16)|spv::OpTypeFunction);declarations.insert(declarations.end(),{signature,h.result_type,uint_type});if(table)declarations.push_back(uint_type);}
        const auto index=fresh(),descriptor=table?fresh():0U;
        emit({(5U<<16)|spv::OpFunction,h.result_type,h.id,spv::FunctionControlMaskNone,signature});
        emit({(3U<<16)|spv::OpFunctionParameter,uint_type,index});if(table)emit({(3U<<16)|spv::OpFunctionParameter,uint_type,descriptor});
        emit({(2U<<16)|spv::OpLabel,fresh()});
        auto base=h.variable;if(table){base=fresh();emit({(5U<<16)|spv::OpAccessChain,h.table_type,base,h.variable,descriptor});}
        std::vector<std::uint32_t> parts;
        for(const auto& [inner,outer]:h.elements){
            auto at=index;
            const auto add=[&](std::int32_t value){if(!value)return;const auto next=fresh();const auto step=literal_of(static_cast<std::uint32_t>(value));emit({(5U<<16)|spv::OpIAdd,uint_type,next,at,step});at=next;};
            add(inner);
            if(h.shifted && inner){const auto next=fresh();const auto mask=literal_of(0x3fffffffU);emit({(5U<<16)|spv::OpBitwiseAnd,uint_type,next,at,mask});at=next;}
            add(outer);
            const auto inside=in_range({base,h.member_id,h.member,at,h.pointer_type});
            const auto clamped=fresh(),pointer=fresh(),value=fresh(),part=fresh();
            emit({(6U<<16)|spv::OpSelect,uint_type,clamped,inside,at,null_of(uint_type)});
            emit({(6U<<16)|spv::OpAccessChain,h.pointer_type,pointer,base,h.member_id,clamped});
            emit({(4U<<16)|spv::OpLoad,h.element_type,value,pointer});
            emit({(6U<<16)|spv::OpSelect,h.element_type,part,inside,value,null_of(h.element_type)});parts.push_back(part);
        }
        std::vector<std::uint32_t> members;std::size_t next=0;
        for(const auto& run:h.shape.runs){
            if(run.count==1){members.push_back(parts[next++]);continue;}
            const auto id=fresh();function.push_back(((3U+run.count)<<16)|spv::OpCompositeConstruct);function.insert(function.end(),{vector_type(h.element_type,run.count),id});
            for(std::uint32_t k=0;k<run.count;++k)function.push_back(parts[next++]);
            members.push_back(id);
        }
        auto whole=members[0];
        if(members.size()>1){whole=fresh();function.push_back(static_cast<std::uint32_t>((3+members.size())<<16)|spv::OpCompositeConstruct);function.insert(function.end(),{h.result_type,whole});function.insert(function.end(),members.begin(),members.end());}
        emit({(2U<<16)|spv::OpReturnValue,whole});emit({(1U<<16)|spv::OpFunctionEnd});flush_function();
        std::string text="x64arm_load_"+std::to_string(count.groups.size());text.resize((text.size()/4+1)*4,'\0');count.groups.push_back(h.shape);
        names.push_back(static_cast<std::uint32_t>((2+text.size()/4)<<16)|spv::OpName);names.push_back(h.id);
        for(std::size_t k=0;k<text.size();k+=4)names.push_back(static_cast<std::uint32_t>(static_cast<unsigned char>(text[k]))|static_cast<std::uint32_t>(static_cast<unsigned char>(text[k+1]))<<8|
            static_cast<std::uint32_t>(static_cast<unsigned char>(text[k+2]))<<16|static_cast<std::uint32_t>(static_cast<unsigned char>(text[k+3]))<<24);
    }
    // OpName 必須在註記與型別之前、來源資訊之後。
    std::size_t naming=first_function;
    for(const auto& i:list)if(i.op==spv::OpName || i.op==spv::OpMemberName || i.op==spv::OpModuleProcessed || (i.op>=spv::OpDecorate && i.op<=spv::OpGroupMemberDecorate) ||
            (i.op>=spv::OpTypeVoid && i.op<=spv::OpTypeForwardPointer)){naming=i.at;break;}
    std::vector<std::uint32_t> output(module.begin(),module.begin()+static_cast<std::ptrdiff_t>(naming));
    output.insert(output.end(),names.begin(),names.end());
    output.insert(output.end(),module.begin()+static_cast<std::ptrdiff_t>(naming),module.begin()+static_cast<std::ptrdiff_t>(first_function));
    output[3]=bound;
    output.insert(output.end(),declarations.begin(),declarations.end());
    output.insert(output.end(),body.begin(),body.end());
    return output;
}
}
