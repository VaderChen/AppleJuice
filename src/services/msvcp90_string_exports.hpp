#pragma once
#include "x64arm/windows_abi.hpp"
#include "x64arm/windows_address_layout.hpp"
#include "msvcp_string_abi.hpp"
#include "msvcp_string_operations.hpp"
#include "msvcp_string_search.hpp"
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace x64arm::msvcp_traits {
std::vector<std::pair<std::string_view,std::string>> resident_traits_routines(bool x86);
bool wrong_traits_abi(std::string_view symbol,bool x86);
}

namespace x64arm::msvcp90_string {
inline bool lowering_enabled(){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_CPP_STRINGS");return !value || std::string_view(value)!="0";}();
    return enabled;
}
inline constexpr std::size_t image_slot=51,image_slots=5;
static_assert(image_slot<windows_address_layout::private_code_slots);
inline constexpr std::uint64_t image_address(bool x86){
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,image_slot);
}
// 擴充區的編號往低位址增加。整個 PE 必須位於槽位 47～51，不碰到槽位 46 的浮點常式。
static_assert(image_address(true)+image_slots*windows_address_layout::module_stride==
              windows_address_layout::private_code_address(ExecutionMode::X86,46));
static_assert(image_address(false)+image_slots*windows_address_layout::module_stride==
              windows_address_layout::private_code_address(ExecutionMode::X64,46));
// VC9 的字串含一個 allocator 指標、16-byte SSO、size 與 capacity。
// 與 VC10／VC14 分開描述 ABI，操作語義共用；名稱只在初始化時展開。
inline constexpr unsigned vc6=1,vc7=2,vc71=4,vc8=8,vc9=16,vc8_9=vc8|vc9,all_versions=vc6|vc7|vc71|vc8_9;
struct Binding {
    std::string name;
    Op op{};
    Input input{};
    unsigned element{},arguments{},wide{};
    bool member{},x86{},iterator_range{},substring_lhs{},text_lhs{};
    unsigned versions=all_versions;
    bool read_only{};
    unsigned iterator_mask{};
};
inline const std::vector<Binding>& bindings(){
    static const auto value=[] {
        std::vector<Binding> out;
        for(const bool x86:{true,false})for(const auto& type:msvcp_string_abi::types){
            const unsigned element=type.width;
            const std::string c=type.code,stem=type.class_name;
            const std::string m=x86?"QAE":"QEAA",k=x86?"QBE":"QEBA",priv=x86?"IAE":"IEAA",n=x86?"I":"_K";
            const std::string text=(x86?"PB":"PEB")+c,ptr=(x86?"PA":"PEA")+c;
            const std::string ref=x86?"AAV12@":"AEAV12@",copy=x86?"ABV12@":"AEBV12@";
            const std::string iter="V?$_String_const_iterator@"+c+"U?$char_traits@"+c+"@std@@V?$allocator@"+c+"@2@@2@";
            const auto add=[&](std::string name,Op op,Input input,unsigned args,bool member=true,unsigned wide=0,bool ir=false,bool lhs=false,bool tl=false)->Binding&{
                out.push_back({std::move(name),op,input,element,args+(!x86 && member?1U:0U),x86?wide:0U,member,x86,ir,lhs,tl});
                out.back().iterator_mask=wide;
                return out.back();
            };
            const auto method=[&](std::string name,std::string abi,Op op,Input input,unsigned args,unsigned wide=0,bool ir=false,bool lhs=false)->Binding&{return add("?"+name+"@"+stem+abi,op,input,args,true,wide,ir,lhs);};
            for(const auto& shape:std::vector<std::pair<std::string,Input>>{{"X",Input::None},{text,Input::Text},{text+n,Input::Span},{x86?"ABV01@":"AEBV01@",Input::String},{n+c,Input::Fill}}){
                const unsigned count=shape.second==Input::None?0:shape.second==Input::Span || shape.second==Input::Fill?2:1;
                add("??0"+stem+m+"@"+shape.first+(shape.second==Input::None?"Z":"@Z"),Op::Construct,shape.second,count).versions=shape.second==Input::String?all_versions:vc7|vc71|vc8_9;
            }
            // VC6 的預設 allocator 由無參數 closure 建構，兩種字元都有自己的修飾名。
            if(c!="_W")add("??_F"+stem+m+"XXZ",Op::Construct,Input::None,0).versions=vc6;
            const std::string allocator=(x86?"ABV?$allocator@":"AEBV?$allocator@")+c+"@1@";
            const std::string ctor_copy=x86?"ABV01@II":"AEBV01@_K1";
            add("??0"+stem+m+"@"+ctor_copy+"@Z",Op::Construct,Input::Substring,3).versions=vc7|vc71|vc8_9;
            add("??0"+stem+m+"@"+ctor_copy+allocator+"@Z",Op::Construct,Input::Substring,4);
            add("??0"+stem+m+"@"+allocator+"@Z",Op::Construct,Input::None,1);
            add("??0"+stem+m+"@"+n+c+allocator+"@Z",Op::Construct,Input::Fill,3);
            add("??0"+stem+m+"@"+text+"0@Z",Op::Construct,Input::Range,2).versions=vc7|vc71|vc8_9;
            add("??0"+stem+m+"@"+text+"0"+allocator+"@Z",Op::Construct,Input::Range,3).versions=vc6;
            add("??0"+stem+m+"@"+text+allocator+"@Z",Op::Construct,Input::Text,2);
            add("??0"+stem+m+"@"+text+n+allocator+"@Z",Op::Construct,Input::Span,3);
            add("??0"+stem+m+"@"+iter.substr(0,iter.size()-2)+"1@0@Z",Op::Construct,Input::Iterators,2,true,3).versions=vc8_9;
            if(x86){
                const auto thin="V?$_Ptrit@"+c+"H"+text+"AB"+c+ptr+"AA"+c+"@1@0@Z";
                add("??0"+stem+m+"@"+thin,Op::Construct,Input::Range,2).versions=vc7;
                add("??0"+stem+m+"@Vconst_iterator@01@0@Z",Op::Construct,Input::Range,2).versions=vc71;
            }
            add("??1"+stem+m+"@XZ",Op::Destroy,Input::None,0);
            for(const auto& shape:std::vector<std::pair<std::string,Input>>{{text,Input::Text},{x86?"ABV01@":"AEBV01@",Input::String},{c,Input::Character}})
                add("??4"+stem+m+(x86?"AAV01@":"AEAV01@")+shape.first+"@Z",Op::Assign,shape.second,1);
            for(const auto& shape:std::vector<std::pair<std::string,Input>>{{text,Input::Text},{x86?"ABV01@":"AEBV01@",Input::String},{c,Input::Character}})
                add("??Y"+stem+m+(x86?"AAV01@":"AEAV01@")+shape.first+"@Z",Op::Append,shape.second,1);
            for(const auto& operation:std::vector<std::pair<std::string,Op>>{{"assign",Op::Assign},{"append",Op::Append},{"insert",Op::Insert},{"replace",Op::Replace}}){
                const unsigned prefix=operation.second==Op::Insert?1:operation.second==Op::Replace?2:0;
                std::string indices;for(unsigned i=0;i<prefix;++i)indices+=i && !x86?"0":n;
                for(const auto& shape:std::vector<std::pair<std::string,Input>>{{text,Input::Text},{text+(x86?n:prefix?"0":n),Input::Span},{copy,Input::String},{copy+(x86?"II":prefix?"00":"_K1"),Input::Substring},{(x86?n:prefix?"0":n)+c,Input::Fill}}){
                    const unsigned count=shape.second==Input::Substring?3:shape.second==Input::Span || shape.second==Input::Fill?2:1;
                    method(operation.first,m+ref+indices+shape.first+"@Z",operation.second,shape.second,prefix+count);
                }
                if(prefix==0){
                    method(operation.first,m+ref+text+"0@Z",operation.second,Input::Range,2);
                    method(operation.first,m+ref+iter+"0@Z",operation.second,Input::Iterators,2,3).versions=vc8_9;
                    if(x86){
                        const auto thin="V?$_Ptrit@"+c+"H"+text+"AB"+c+ptr+"AA"+c+"@2@";
                        method(operation.first,m+ref+thin+"0@Z",operation.second,Input::Range,2).versions=vc7;
                        method(operation.first,m+ref+"Vconst_iterator@12@0@Z",operation.second,Input::Range,2).versions=vc71;
                    }
                }
            }
            // VC6 傳裸指標，VC7／7.1 傳單欄迭代器，VC8／9 傳容器與位置。
            // VC8 的目的迭代器可寫，VC9 改成 const。原始碼範圍仍可用指標或 const 迭代器傳入。
            const auto edit_iterators=[&](unsigned version,const std::string& target,const std::string& source,
                                           const std::string& result,const std::string& result_arg){
                const bool raw=version==vc6,checked=version==vc8 || version==vc9;
                const unsigned dest_mask=checked?3:0,source_mask=checked?12:0;
                const auto source_args=source==target?"00":source+"1";
                for(const auto& [shape,input]:std::vector<std::pair<std::string,Input>>{
                        {copy,Input::String},{text,Input::Text},{text+n,Input::Span},{n+c,Input::Fill},{text+"1",Input::Range}}){
                    const unsigned count=input==Input::String || input==Input::Text?3:4;
                    method("replace",m+ref+target+"0"+shape+"@Z",Op::Replace,input,count,dest_mask,true).versions=version;
                }
                if(!raw)method("replace",m+ref+target+"0"+source_args+"@Z",Op::Replace,
                    checked?Input::Iterators:Input::Range,4,dest_mask|source_mask,true).versions=version;
                const unsigned base=raw?0:1,first=checked?1U<<base:0;
                method("erase",m+result+result_arg+"@Z",Op::EraseIterator,Input::None,base+1,first).versions=version;
                method("erase",m+result+result_arg+"0@Z",Op::EraseIterator,Input::Iterators,base+2,first|(first<<1)).versions=version;
                if(!raw)method("insert",m+result+result_arg+"@Z",Op::InsertIterator,Input::None,base+1,first).versions=version;
                method("insert",m+result+result_arg+c+"@Z",Op::InsertIterator,Input::Character,base+2,first).versions=version;
                method("insert",m+"X"+target+n+c+"@Z",Op::InsertRange,Input::Fill,3,checked?1:0).versions=version;
                method("insert",m+"X"+target+text+"1@Z",Op::InsertRange,Input::Range,3,checked?1:0).versions=version;
                if(!raw)method("insert",m+"X"+target+source_args+"@Z",Op::InsertRange,
                    checked?Input::Iterators:Input::Range,3,checked?7:0).versions=version;
            };
            if(c!="_W")edit_iterators(vc6,ptr,text,ptr,ptr);
            if(x86){
                const auto base="V?$_Ptrit@"+c+"H",suffix=ptr+"AA"+c+"@2@";
                const auto mut=base+ptr+"AA"+c+suffix,con=base+text+"AB"+c+suffix;
                edit_iterators(vc7,mut,con,"?A"+mut,"V32@");
                edit_iterators(vc71,"Viterator@12@","Vconst_iterator@12@","?AViterator@12@","V312@");
            }
            const auto mut="V?$_String_iterator@"+c+"U?$char_traits@"+c+"@std@@V?$allocator@"+c+"@2@@2@";
            edit_iterators(vc8,mut,iter,"?A"+mut,"V32@");
            edit_iterators(vc9,iter,iter,"?A"+mut,iter);
            method("erase",m+ref+n+(x86?"I":"0")+"@Z",Op::Erase,Input::None,2);
            for(const auto& p:std::vector<std::pair<std::string,Op>>{{"reserve",Op::Reserve},{"resize",Op::Resize}}){
                method(p.first,m+"X"+n+"@Z",p.second,Input::None,1);
                if(p.second==Op::Resize)method(p.first,m+"X"+n+c+"@Z",p.second,Input::Character,2);
            }
            method("clear",m+"XXZ",Op::Clear,Input::None,0).versions=vc7|vc71|vc8_9;
            method("push_back",m+"X"+c+"@Z",Op::PushBack,Input::Character,1).versions=vc7|vc71|vc8_9;
            method("swap",m+"X"+(x86?"AAV12@":"AEAV12@")+"@Z",Op::Swap,Input::None,1);
            for(const auto& p:std::vector<std::pair<std::string,Op>>{{"size",Op::Size},{"length",Op::Size},{"capacity",Op::Capacity},{"max_size",Op::Maximum}})
                method(p.first,k+n+"XZ",p.second,Input::None,0);
            method("empty",k+"_NXZ",Op::Empty,Input::None,0);
            for(const auto name:{"c_str","data"})method(name,k+text+"XZ",Op::Data,Input::None,0);
            const auto static_method=[&](std::string name,std::string abi,Op op,unsigned count,unsigned versions,unsigned wide=0){
                add("?"+name+"@"+stem+abi,op,Input::None,count,false,wide).versions=versions;
            };
            if(c!="_W"){
                static_method("_Nullstr","CA"+text+"XZ",Op::NullString,0,vc6);
                static_method("_Pdif","CA"+n+text+"0@Z",Op::Distance,2,vc6);
                for(const auto& pointer:{ptr,text})static_method("_Psum","CA"+pointer+pointer+n+"@Z",Op::PointerSum,2,vc6);
                method("_Refcnt",std::string(x86?"AAEAAE":"AEAAAEAE")+text+"@Z",Op::ReferenceCount,Input::None,1).versions=vc6;
            }
            if(x86){
                static_method("_Pdif","CAIV?$_Ptrit@"+c+"H"+text+"AB"+c+ptr+"AA"+c+"@2@0@Z",Op::Distance,2,vc7);
                static_method("_Pdif","KAIVconst_iterator@12@0@Z",Op::Distance,2,vc71);
                method("_Myptr","AAE"+ptr+"XZ",Op::InternalData,Input::None,0).versions=vc7;
                method("_Myptr","ABE"+text+"XZ",Op::InternalData,Input::None,0).versions=vc7;
                method("_Myptr",m+ptr+"XZ",Op::InternalData,Input::None,0).versions=vc71;
                method("_Myptr",k+text+"XZ",Op::InternalData,Input::None,0).versions=vc71;
                method("_Inside","AAE_N"+text+"@Z",Op::Inside,Input::None,1).versions=vc7;
            }
            static_method("_Pdif","KA"+n+iter+"0@Z",Op::CheckedDistance,2,vc8_9,3);
            if(c!="_W")for(const auto& [name,op]:{std::pair{"_Freeze",Op::Freeze},std::pair{"_Split",Op::Split}})
                method(name,x86?"AAEXXZ":"AEAAXXZ",op,Input::None,0).versions=vc6;
            for(const bool constant:{false,true}){
                const auto access=constant?k:m,reference=(x86?(constant?"AB":"AA"):(constant?"AEB":"AEA"))+c;
                const auto buffer=constant?text:ptr;
                method("at",access+reference+n+"@Z",Op::At,Input::None,1).read_only=constant;
                add("??A"+stem+access+reference+n+"@Z",Op::Index,Input::None,1).read_only=constant;
                add("??A"+stem+access+reference+"U_Size_type_nosscl@01@@Z",Op::UncheckedIndex,Input::None,1).versions=vc8_9;
                for(const auto& [name,op]:{std::pair{"begin",Op::Begin},std::pair{"end",Op::End},std::pair{"rbegin",Op::RBegin},std::pair{"rend",Op::REnd}}){
                    const bool reverse=op==Op::RBegin || op==Op::REnd;
                    const auto publish=[&](std::string result,unsigned versions,bool storage=true){
                        auto& entry=method(name,access+result+"XZ",op,Input::None,storage?1:0);
                        entry.versions=versions;entry.read_only=constant;
                    };
                    const std::string kind=constant?"const_iterator@":"iterator@";
                    if(c!="_W"){
                        const auto legacy=buffer+c+reference+buffer+(x86?"H":"_J");
                        publish(reverse?"?AV?$reverse_iterator@"+legacy+"@2@":buffer,vc6,reverse);
                    }
                    if(x86){
                        const auto ptrit="V?$_Ptrit@"+c+"H"+buffer+reference+ptr+"AA"+c;
                        publish(reverse?"?AV?$reverse_iterator@"+ptrit+"@std@@@2@":"?A"+ptrit+"@2@",vc7);
                        publish(reverse?"?AV?$reverse_iterator@V"+kind+stem+"@2@":"?AV"+kind+"12@",vc71);
                    }
                    const auto checked="V?$_String_"+kind+c+"U?$char_traits@"+c+"@std@@V?$allocator@"+c+"@2@@";
                    publish(reverse?"?AV?$reverse_iterator@"+checked+"std@@@2@":"?A"+checked+"2@",vc8_9);
                }
            }
            for(const auto& shape:std::vector<std::pair<std::string,Input>>{{text,Input::Text},{copy,Input::String}})
                method("compare",k+"H"+shape.first+"@Z",Op::Compare,shape.second,1);
            for(const auto& shape:std::vector<std::pair<std::string,Input>>{{text,Input::Text},{text+(x86?"I":"0"),Input::Span},{copy,Input::String},{copy+(x86?"II":"00"),Input::Substring}})
                method("compare",k+"H"+n+(x86?"I":"0")+shape.first+"@Z",Op::Compare,shape.second,shape.second==Input::Substring?5:shape.second==Input::Span?4:3,0,false,true);
            for(const auto& p:std::vector<std::pair<std::string,Op>>{{"find",Op::Find},{"rfind",Op::RFind},{"find_first_of",Op::FirstOf},{"find_last_of",Op::LastOf},{"find_first_not_of",Op::FirstNotOf},{"find_last_not_of",Op::LastNotOf}}){
                method(p.first,k+n+text+n+"@Z",p.second,Input::Text,2);
                method(p.first,k+n+text+n+(x86?"I":"1")+"@Z",p.second,Input::Span,3);
                method(p.first,k+n+copy+n+"@Z",p.second,Input::String,2);
                method(p.first,k+n+c+n+"@Z",p.second,Input::Character,2);
            }
            method("substr",k+"?AV12@"+n+(x86?"I":"0")+"@Z",Op::Substr,Input::None,3);
            method("copy",k+n+ptr+n+(x86?"I":"1")+"@Z",Op::Copy,Input::None,3);
            method("_Copy_s",k+n+ptr+n+(x86?"II":"11")+"@Z",Op::CopySafe,Input::None,4);
            method("get_allocator",k+"?AV?$allocator@"+c+"@2@XZ",Op::Allocator,Input::None,1);
            const std::string old_private=x86?"AAE":"AEAA";
            method("_Copy",old_private+"X"+n+"@Z",Op::CopyCapacity,Input::None,1).versions=vc6;
            if(x86)method("_Copy",old_private+"XII@Z",Op::CopyCapacity,Input::None,2).versions=vc7;
            method("_Copy",priv+"X"+n+(x86?"I":"0")+"@Z",Op::CopyCapacity,Input::None,2).versions=vc71|vc8_9;
            method("_Chassign",priv+"X"+n+(x86?"I":"0")+c+"@Z",Op::CharacterAssign,Input::None,3).versions=vc8_9;
            method("_Myptr",priv+ptr+"XZ",Op::InternalData,Input::None,0).versions=vc8_9;
            method("_Myptr",std::string(x86?"IBE":"IEBA")+text+"XZ",Op::InternalData,Input::None,0).versions=vc8_9;
            method("_Tidy",old_private+"X_N@Z",Op::Tidy,Input::None,1).versions=vc6|vc7;
            method("_Grow",old_private+"_N"+n+"_N@Z",Op::Grow,Input::None,2).versions=vc6|vc7;
            method("_Eos",old_private+"X"+n+"@Z",Op::Eos,Input::None,1).versions=vc6|vc7;
            method("_Tidy",priv+"X_N"+n+"@Z",Op::Tidy,Input::None,2).versions=vc71|vc8_9;
            method("_Grow",priv+"_N"+n+"_N@Z",Op::Grow,Input::None,2).versions=vc71|vc8_9;
            method("_Eos",priv+"X"+n+"@Z",Op::Eos,Input::None,1).versions=vc71|vc8_9;
            method("_Inside",priv+"_N"+text+"@Z",Op::Inside,Input::None,1).versions=vc71|vc8_9;
            const std::string global=c+"U?$char_traits@"+c+"@std@@V?$allocator@"+c+"@1@@std@@";
            const std::string object="V?$basic_string@"+c+"U?$char_traits@"+c+"@std@@V?$allocator@"+c+"@2@@0@";
            const std::string first=(x86?"AB":"AEB")+object;
            for(const auto& p:std::vector<std::pair<std::string,Op>>{{"8",Op::Equal},{"9",Op::NotEqual},{"M",Op::Less},{"O",Op::Greater},{"N",Op::LessEqual},{"P",Op::GreaterEqual}}){
                for(const auto& prefix:{"??$?"+p.first+global+"YA_N","??"+p.first+"std@@YA_N"}){
                    add(prefix+first+"0@Z",p.second,Input::String,2,false);
                    add(prefix+first+text+"@Z",p.second,Input::Text,2,false);
                    add(prefix+text+first+"@Z",p.second,Input::Text,2,false,0,false,false,true);
                }
            }
            for(const auto& prefix:{"??$?H"+global+"YA?A",std::string{"??Hstd@@YA?A"}}){
                for(const auto& p:std::vector<std::pair<std::string,Input>>{{x86?"ABV10@0":"AEBV10@0",Input::String},{(x86?"ABV10@":"AEBV10@")+text,Input::Text},{(x86?"ABV10@":"AEBV10@")+c,Input::Character}})
                    add(prefix+object+p.first+"@Z",Op::Concat,p.second,3,false);
                add(prefix+object+text+(x86?"ABV10@":"AEBV10@")+"@Z",Op::Concat,Input::Text,3,false,0,false,false,true);
                add(prefix+object+c+(x86?"ABV10@":"AEBV10@")+"@Z",Op::Concat,Input::Character,3,false,0,false,false,true);
            }
        }
        return out;
    }();return value;
}
inline const Binding* binding(std::string_view symbol){
    static const auto index=[] {std::unordered_map<std::string_view,const Binding*> m;for(const auto& e:bindings())m.emplace(e.name,&e);return m;}();
    const auto i=index.find(symbol);return i==index.end()?nullptr:i->second;
}
inline bool search_operation(Op op){return op>=Op::Find && op<=Op::LastNotOf;}
inline bool storage_operation(Op op){
    switch(op){
    case Op::Construct:case Op::Destroy:case Op::Reserve:case Op::Resize:case Op::Clear:case Op::PushBack:
    case Op::Swap:case Op::Eos:case Op::Grow:case Op::Tidy:case Op::CopyCapacity:case Op::CharacterAssign:return true;
    default:return false;
    }
}
inline bool query_operation(Op op){
    return mutation_operation(op) || storage_operation(op) || (op>=Op::Size && op<=Op::Split) || op==Op::Inside || op==Op::Allocator || search_operation(op) ||
           op==Op::Compare || (op>=Op::Equal && op<=Op::GreaterEqual);
}
inline bool query_provider(std::string_view module){
    return module=="msvcp60.dll" || module=="msvcp70.dll" || module=="msvcp71.dll" ||
           module=="msvcp80.dll" || module=="msvcp90.dll";
}
inline const Binding* query_binding(std::string_view symbol){
    if(symbol.find("?$basic_string@")==symbol.npos)return nullptr;
    const auto* entry=binding(symbol);
    return entry && query_operation(entry->op)?entry:nullptr;
}
inline bool exports_query(std::string_view module,const Binding& entry){
    const auto version=module=="msvcp60.dll"?vc6:module=="msvcp70.dll"?vc7:module=="msvcp71.dll"?vc71:module=="msvcp80.dll"?vc8:vc9;
    if(!(entry.versions&version))return false;
    if(module=="msvcp60.dll")return entry.name.find("?$basic_string@_W")==entry.name.npos;
    if(!entry.x86 && (module=="msvcp70.dll" || module=="msvcp71.dll"))return false;
    // VC7 的自由函式沒有範本前綴。VC6 同時提供兩種名稱。
    return (entry.op!=Op::Concat && (entry.op<Op::Equal || entry.op>Op::GreaterEqual)) || entry.name.starts_with("??$?")!=(module=="msvcp70.dll");
}
inline msvcp_string_search::Mode search_mode(Op op){
    using msvcp_string_search::Mode;
    switch(op){
    case Op::Find:return Mode::Find;
    case Op::RFind:return Mode::RFind;
    case Op::FirstOf:return Mode::FirstOf;
    case Op::LastOf:return Mode::LastOf;
    case Op::FirstNotOf:return Mode::FirstNotOf;
    case Op::LastNotOf:return Mode::LastNotOf;
    default:throw std::logic_error("不是 basic_string 搜尋操作");
    }
}
inline std::string native_name(const Binding& entry,std::string_view module="msvcp90.dll"){
    bool shared_string=module=="msvcp60.dll";
    const bool thin=module=="msvcp70.dll" || module=="msvcp71.dll";
    std::string name;
    const unsigned arguments=entry.arguments-(!entry.x86 && entry.member?1U:0U);
    if(mutation_operation(entry.op)){
        switch(entry.op){
        case Op::Assign:name="assign";break;
        case Op::Append:name="append";break;
        case Op::Insert:name="insert";break;
        case Op::Replace:name=entry.iterator_range?"replace_range":"replace";break;
        case Op::Erase:name="erase";break;
        case Op::EraseIterator:name="erase_iterator";break;
        case Op::InsertIterator:name="insert_iterator";break;
        case Op::InsertRange:name="insert_range";break;
        case Op::Substr:name="substr";break;
        case Op::Copy:name="copy";break;
        case Op::Concat:name=entry.text_lhs?"concat_lhs":"concat";break;
        default:throw std::logic_error("字串修改操作不符");
        }
        constexpr const char* kinds[]={"none","text","span","string","substring","fill","character","range","iterators"};
        name+="_"+std::string(kinds[static_cast<unsigned>(entry.input)]);
        if(thin && (entry.iterator_range || entry.op==Op::EraseIterator || entry.op==Op::InsertIterator || entry.op==Op::InsertRange))name+="_thin";
        return std::string(shared_string?"guest_cow_":"guest_")+(entry.element==1?"D_":"W_")+name;
    }
    if(storage_operation(entry.op)){
        switch(entry.op){
        case Op::Construct:{
            unsigned base{};
            switch(entry.input){
            case Input::None:name="empty";break;
            case Input::Text:name="text";base=1;break;
            case Input::Span:name="span";base=2;break;
            case Input::String:name="string";base=1;break;
            case Input::Substring:name="substring";base=3;break;
            case Input::Fill:name="fill";base=2;break;
            case Input::Range:name="range";base=2;break;
            case Input::Iterators:name="iterators";base=2;break;
            default:throw std::logic_error("字串建構參數不符");
            }
            name="construct_"+name;
            if(arguments>base)name+="_allocator";
            break;
        }
        case Op::Destroy:name="destroy";break;case Op::Reserve:name="reserve";break;
        case Op::Resize:name=arguments==2?"resize_char":"resize";break;case Op::Clear:name="clear";break;
        case Op::PushBack:name="push";break;case Op::Swap:name="swap";break;case Op::Eos:name="eos";break;
        case Op::Grow:name="grow";break;case Op::Tidy:name=arguments==1?"tidy_empty":"tidy";break;
        case Op::CopyCapacity:name="copy_capacity";break;case Op::CharacterAssign:name="fill_at";break;
        default:throw std::logic_error("字串儲存操作不符");
        }
        return std::string(shared_string?"guest_cow_":"guest_")+(entry.element==1?"D_":"W_")+name;
    }
    switch(entry.op){
    case Op::Size:name="size";break;case Op::Capacity:name="capacity";break;
    case Op::Empty:name="empty";break;case Op::Maximum:name="maximum";break;
    case Op::Data:case Op::InternalData:name="data";break;
    case Op::NullString:if(!shared_string)return {};name="nullstr";break;
    case Op::PointerSum:name="sum";shared_string=false;break;
    case Op::ReferenceCount:name="refcount";shared_string=false;break;
    case Op::Distance:name="distance";shared_string=false;break;
    case Op::CheckedDistance:name="checked_distance";break;
    case Op::Inside:name="inside";break;
    case Op::At:name="at";if(shared_string && entry.read_only)name+="_const";break;
    case Op::Index:name=thin?"index_unchecked":"index";if(shared_string && entry.read_only)name+="_const";break;
    case Op::UncheckedIndex:name="index_unchecked";break;
    case Op::Allocator:return "guest_string_allocator";
    case Op::Freeze:name="freeze";break;case Op::Split:name="split";break;
    case Op::Begin:case Op::End:case Op::RBegin:case Op::REnd:
        name=entry.op==Op::End || entry.op==Op::RBegin?"end":"begin";
        if(thin)name+="_thin";
        if(shared_string){
            name+=entry.op==Op::RBegin || entry.op==Op::REnd?"_iterator":"_pointer";
            if(entry.read_only)name+="_const";
        }
        break;
    case Op::Compare:name=entry.substring_lhs?"compare_part":"compare";break;
    case Op::Find:name="find";break;case Op::RFind:name="rfind";break;
    case Op::FirstOf:name="first_of";break;case Op::LastOf:name="last_of";break;
    case Op::FirstNotOf:name="first_not_of";break;case Op::LastNotOf:name="last_not_of";break;
    case Op::Equal:name="equal";break;case Op::NotEqual:name="not_equal";break;
    case Op::Less:name="less";break;case Op::Greater:name="greater";break;
    case Op::LessEqual:name="less_equal";break;case Op::GreaterEqual:name="greater_equal";break;
    default:return {};
    }
    if(entry.input!=Input::None){
        if(entry.input==Input::Text)name+="_text";else if(entry.input==Input::Span)name+="_span";
        else if(entry.input==Input::String)name+="_string";else if(entry.input==Input::Character)name+="_character";
        else if(entry.input==Input::Substring)name+="_substring";else return {};
    }
    if(entry.text_lhs)name+="_lhs";
    return std::string(shared_string?"guest_cow_":"guest_")+(entry.element==1?"D_":"W_")+name;
}
inline std::vector<WindowsServiceDescriptor> descriptors(){
    std::vector<WindowsServiceDescriptor> out;
    for(const auto& e:bindings()){
        if(!query_operation(e.op)){out.push_back({"msvcp90.dll",e.name,e.arguments,e.wide,0,0,!e.member});continue;}
        if(e.versions==vc8){out.push_back({"msvcp80.dll",e.name,e.arguments,e.wide,0,0,!e.member});continue;}
        for(std::string_view dll:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp90.dll"})
            if(exports_query(dll,e))out.push_back({dll,e.name,e.arguments,e.wide,0,0,!e.member});
    }
    for(auto name:{"?_Xlen@std@@YAXXZ","?_Xran@std@@YAXXZ"})out.push_back({"msvcp60.dll",name,0,0,0,0,true});
    for(auto dll:{"msvcp70.dll","msvcp71.dll"})for(auto name:{"?_Xlen@_String_base@std@@QBEXXZ","?_Xran@_String_base@std@@QBEXXZ"})
        out.push_back({dll,name,0});
    for(auto dll:{"msvcp90.dll","msvcm80.dll","msvcm90.dll"})for(auto name:{"?_Xlen@_String_base@std@@SAXXZ","?_Xran@_String_base@std@@SAXXZ",msvcp_string_abi::invalid_argument})
        out.push_back({dll,name,0,0,0,0,true});
    out.push_back({"msvcp90.dll","?_Xran@ctype_base@std@@KAXXZ",0,0,0,0,true});
    return out;
}
}
