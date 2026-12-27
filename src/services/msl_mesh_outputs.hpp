#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm {
// SPIRV-Cross 的 mesh 著色器先把頂點與圖元輸出寫進 threadgroup 陣列，過屏障後每條執行緒再讀回自己那一格交給 GPU。
// 常見的 meshlet 著色器以 SV_GroupThreadID.x 寫自己那一格，別的執行緒不會碰到，這段往返（每群組數 KB）沒有作用。
// 整個著色器對某個輸出陣列的使用都符合下列形式時，把它換成執行緒私有的單一元素；數量仍由屏障前後的 spvMeshSizes 決定：
//   宣告       threadgroup spvUnsafeArray<T, N> 名稱;
//   函式參數   threadgroup spvUnsafeArray<T, N>& 名稱
//   呼叫引數   (…, 名稱, …)，且被呼叫的函式以上述參數形式接收
//   寫入       名稱[自己][…] = …;、名稱[自己].x = …; 或 ((threadgroup T*)&名稱[自己])[k] = …;
//   結尾讀回   名稱[spvVI] 或 名稱[spvPI]，且該編號就是 gl_LocalInvocationIndex（輸出數不超過執行緒數）
// 「自己」是 gl_LocalInvocationIndex；群組為 N×1×1 時另含 gl_LocalInvocationID.x。任何一處不符就保留該陣列原樣。
// 傳回換掉的陣列數。
inline unsigned msl_mesh_private_outputs(std::string& source){
    constexpr std::string_view type_mark="using spvMesh_t = mesh<",entry_mark="[[mesh]] void ",array_mark="threadgroup spvUnsafeArray<",
        size_mark="constant uint3 gl_WorkGroupSize [[maybe_unused]] = uint3(";
    const auto begin=source.find(type_mark),entry=source.find(entry_mark);
    if(begin==std::string::npos || entry==std::string::npos || entry<begin)return 0;
    const auto word=[](char c){return (c>='0' && c<='9') || (c>='a' && c<='z') || (c>='A' && c<='Z') || c=='_';};
    // 群組大小只有字面值時才認得 gl_LocalInvocationID.x。
    bool linear=false;
    if(const auto at=source.find(size_mark);at!=std::string::npos){
        const auto end=source.find(");",at);const auto comma=source.find(',',at+size_mark.size());
        if(end!=std::string::npos && comma<end){const auto rest=std::string_view(source).substr(comma,end-comma);linear=rest==", 1, 1" || rest==", 1u, 1u";}
    }
    const bool own_vertex=source.find("const uint spvVI = gl_LocalInvocationIndex;",entry)!=std::string::npos;
    const bool own_primitive=source.find("const uint spvPI = gl_LocalInvocationIndex;",entry)!=std::string::npos;
    const auto barrier=source.rfind("threadgroup_barrier(mem_flags::mem_threadgroup);");
    if(barrier==std::string::npos || barrier<entry)return 0;
    // 所在括號之前的函式名稱（參數列與呼叫引數共用）。
    const auto callee=[&](std::size_t at)->std::string{
        unsigned depth=0;
        for(auto i=at;i-->begin && source[i]!='\n';){
            if(source[i]==')')++depth;
            else if(source[i]=='(' && depth--==0){auto k=i;while(k>begin && word(source[k-1]))--k;return source.substr(k,i-k);}
        }
        return {};
    };
    struct Edit {std::size_t at,length;std::string text;};
    std::vector<Edit> edits;unsigned count=0;
    // 從 '<' 之後取出 "T, N"（T 可以是巢狀陣列），傳回 '>' 的位置。
    const auto element=[&](std::size_t open,std::string& type)->std::size_t{
        unsigned depth=1;std::size_t comma=std::string::npos;
        for(auto i=open;i<source.size() && source[i]!='\n';++i){
            if(source[i]=='<')++depth;
            else if(source[i]=='>' && --depth==0){if(comma==std::string::npos)return std::string::npos;type=source.substr(open,comma-open);return i;}
            else if(source[i]==',' && depth==1)comma=i;
        }
        return std::string::npos;
    };
    for(auto line=source.find(array_mark,entry);line!=std::string::npos && line<barrier;line=source.find(array_mark,line+1)){
        std::string type;const auto close=element(line+array_mark.size(),type);
        if(close==std::string::npos || source.compare(close,2,"> ")!=0)continue;
        const auto first=close+2;auto last=first;while(last<source.size() && word(source[last]))++last;
        if(last==first || source.compare(last,2,";\n")!=0)continue; // 宣告；其餘（函式參數）不在入口函式內
        const std::string name=source.substr(first,last-first);
        std::vector<Edit> local{{line,first-line,"x64arm_own_output<"+type+"> "}};local.push_back({last,1," = {};"});
        bool valid=true,read=false;std::vector<std::string> accepts,calls;
        for(auto at=source.find(name,begin);valid && at!=std::string::npos;at=source.find(name,at+name.size())){
            const auto end=at+name.size();
            if(at==first || word(source[at-1]) || source[at-1]=='.' || (end<source.size() && word(source[end])))continue;
            valid=false;
            if(source[end]!='['){
                const bool listed=(source[end]==',' || source[end]==')') && at>=2;
                if(listed && source.compare(at-2,2,"& ")==0){ // 函式參數
                    const auto start=source.rfind(array_mark,at);std::string other;
                    if(start==std::string::npos || element(start+array_mark.size(),other)+3!=at || other!=type)break;
                    local.push_back({start,at-start,"thread x64arm_own_output<"+type+">& "});accepts.push_back(callee(start));valid=true;
                }else if(listed && (source.compare(at-2,2,", ")==0 || source[at-1]=='(')){calls.push_back(callee(at));valid=true;} // 呼叫引數
                continue;
            }
            const auto finish=source.find(']',end);if(finish==std::string::npos)break;
            const auto index=std::string_view(source).substr(end+1,finish-end-1);
            if(at>barrier){valid=(index=="spvVI" && own_vertex) || (index=="spvPI" && own_primitive);read=read || valid;continue;}
            if(index!="gl_LocalInvocationIndex" && !(linear && index=="gl_LocalInvocationID.x"))break;
            // 寫入：敘述開頭直接指定，或經分量指標指定。
            const auto start=source.rfind('\n',at)+1;const auto lead=source.find_first_not_of(' ',start);
            auto tail=finish+1;const std::string_view head=std::string_view(source).substr(lead,at-lead);
            if(!head.empty()){
                constexpr std::string_view cast="((threadgroup ";
                if(head.size()<cast.size()+3 || head.substr(0,cast.size())!=cast || head.substr(head.size()-3)!="*)&" || head.find('(',2)!=std::string_view::npos || source[tail]!=')')break;
                local.push_back({lead+2,11,"thread"});++tail;
            }
            while(tail<source.size() && source[tail]!='\n' && source[tail]!='=' && source[tail]!=';' && source[tail]!='(')++tail;
            valid=source.compare(tail,2,"= ")==0;
        }
        for(const auto& called:calls)valid=valid && !called.empty() && std::find(accepts.begin(),accepts.end(),called)!=accepts.end();
        if(!valid || !read)continue;
        edits.insert(edits.end(),local.begin(),local.end());++count;
    }
    if(!count)return 0;
    std::string output;output.reserve(source.size()+256);
    std::sort(edits.begin(),edits.end(),[](const Edit& a,const Edit& b){return a.at<b.at;});
    output.append(source,0,begin);
    output+="template<typename T>\nstruct x64arm_own_output\n{\n    T value;\n    thread T& operator [] (uint) thread\n    {\n        return value;\n    }\n};\n\n";
    auto from=begin;
    for(const auto& e:edits){output.append(source,from,e.at-from);output+=e.text;from=e.at+e.length;}
    output.append(source,from,std::string::npos);source=std::move(output);
    return count;
}
}
