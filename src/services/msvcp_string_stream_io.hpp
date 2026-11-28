#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <unordered_set>

namespace x64arm::msvcp_string_stream {
inline constexpr std::string_view lookup="internal-msvcp-ctype-string-lookup",release="internal-msvcp-ctype-string-release";
enum class Method { Insert, Extract, Line, Delimited, PutChar, PutText, GetChar, GetText };
struct Entry {
    std::string module,name;
    Method method;
    unsigned kind;
    bool win32;
    std::string prefix{};
    bool output()const{return method==Method::Insert || method==Method::PutChar || method==Method::PutText;}
    bool character_field()const{return !prefix.empty();}
};
inline const std::vector<Entry>& entries(){
    static const auto all=[] {
        std::vector<Entry> result;
        for(unsigned ver:{60U,70U,71U,80U,90U})for(bool win32:{true,false}){
            if(!win32 && (ver==70 || ver==71))continue;
            const auto dll="msvcp"+std::to_string(ver)+".dll";
            const std::string ref=win32?"AAV":"AEAV",cref=win32?"ABV":"AEBV";
            for(unsigned k=0;k<(ver==60?2U:3U);++k){
                const std::string c=k==0?"D":k==1?"G":"_W";
                const auto traits=c+"U?$char_traits@"+c+"@std@@";
                const auto str="?$basic_string@"+traits+"V?$allocator@"+c+"@2@@";
                for(bool output:{false,true}){
                    const std::string op=output?"6":"5";
                    const std::string owner=std::string(output?"?$basic_ostream@":"?$basic_istream@")+traits;
                    const auto prefix=(output?"?opfx@":"?ipfx@")+owner+"@std@@"+(win32?"QAE":"QEAA")+(output?"_NXZ":"_N_N@Z");
                    const auto signature="std@@YA"+ref+owner+"@0@"+ref+"10@";
                    const std::vector<std::string> operands=k==0?std::vector<std::string>{"C","D","E"}:
                        ver==60?std::vector<std::string>{"F","G"}:std::vector<std::string>{c};
                    for(const auto& operand:operands)for(bool array:{false,true}){
                        if(operand=="F" && !array)continue;
                        const auto method=output?(array?Method::PutText:Method::PutChar):(array?Method::GetText:Method::GetChar);
                        const std::string arg=array?(win32?"P":"PE")+std::string(output?"B":"A"):output?"":win32?"AA":"AEA";
                        const auto tail=signature+arg+operand+"@Z";
                        if(ver<=70)result.push_back({dll,"??"+op+tail,method,k,win32,prefix});
                        if(ver!=70){
                            const bool traits_only=k==0 && ((output && ver>=71) || (!output && ver>=80 && operand!=c));
                            result.push_back({dll,"??$?"+op+(traits_only?traits.substr(c.size()):traits)+"@"+tail,method,k,win32,prefix});
                        }
                    }
                }
                for(auto method:{Method::Insert,Method::Extract,Method::Line,Method::Delimited}){
                    const bool line=method==Method::Line || method==Method::Delimited;
                    const bool output=method==Method::Insert;
                    const auto operation=output?"6":"5";
                    const std::string templ=std::string(line?"??$getline@":"??$?")+(line?"":operation)+traits+"V?$allocator@"+c+(line?"@2@@":"@1@@");
                    const std::string plain=line?"?getline@":std::string("??")+operation;
                    const auto add=[&](const std::string& prefix,bool expanded){
                        const std::string scope=expanded?"1":"0",back=expanded?"21@":"10@";
                        const auto symbol=prefix+"std@@YA"+ref+"?$basic_"+(output?"ostream@":"istream@")+traits+"@"+scope+"@"+ref+back+(output?cref:ref)+str+scope+"@"+(method==Method::Delimited?c+"@":"@")+"Z";
                        result.push_back({dll,symbol,method,k,win32});
                    };
                    if(ver!=70)add(templ,false);
                    if(ver<=70)add(plain,line);
                    if(ver==60 && !win32 && line)add(templ,true);
                }
            }
        }
        return result;
    }();
    return all;
}
inline bool family(std::string_view symbol){
    if(!(symbol.starts_with("??$?5") || symbol.starts_with("??$?6") || symbol.starts_with("??$getline@") ||
         symbol.starts_with("??5std@@") || symbol.starts_with("??6std@@") || symbol.starts_with("?getline@std@@")))return false;
    if(symbol.find("?$basic_string@")!=symbol.npos)return true;
    static const auto characters=[]{
        std::unordered_set<std::string_view> names;
        for(const auto& e:entries())if(e.character_field())names.insert(e.name);
        return names;
    }();
    return characters.contains(symbol);
}
inline const Entry* find(std::string_view module,std::string_view symbol,bool win32){
    if(!family(symbol))return nullptr;
    for(const auto& e:entries())if(e.win32==win32 && e.module==module && e.name==symbol)return &e;
    return nullptr;
}
}
