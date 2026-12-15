// HLSL 著色器函式庫與 D3D11 著色器連結的原始碼層級實作（見 hlsl_library.hpp）。
// - 函式庫（lib_5_0、lib_4_1、lib_4_0、lib_4_0_level_9_x[_vs_only|_ps_only]）：前處理後解析頂層宣告（struct、typedef、
//   cbuffer／tbuffer、全域變數、函式），依宣告順序配置來源槽（明確 register 優先，未指定者取最低可用槽；非 static 的
//   一般全域變數組成 $Globals 並先配置），再以像素／頂點／計算階段各試一次編譯驗證原始碼。不支援 class／interface。
// - 連結：每個模組實例的函式與全域名稱加上實例前綴（型別加上模組前綴），函式本體依區塊範圍追蹤區域宣告，被遮蔽的名稱不改名。
//   只輸出從進入點可到達的函式與全域；只有原型的函式在其他函式庫實例中尋找同名的匯出定義。重新繫結以 register 指定目的槽；
//   常數緩衝區有位移或多個緩衝區對到同一槽時，改成 struct 成員並以 packoffset 合併。
// - 函式連結圖產生 main：輸入簽章是 in 參數、輸出簽章是 out 參數，呼叫依建立順序執行，PassValue 以暫存變數傳值。
// - AddClipPlaneFromCBuffer：包裝進入點，以 SV_Position 與常數緩衝區中的 float4 計算 SV_ClipDistance。
#include "hlsl_library.hpp"
#include "hlsl_classes.hpp"
#include <vkd3d_shader.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

namespace x64arm::hlsl_library {
using hlsl_linkage::Tokens;
namespace {
constexpr std::uint32_t e_fail=0x80004005U,s_false=1;
constexpr std::size_t npos=static_cast<std::size_t>(-1);
constexpr std::array<std::uint32_t,4> slot_limit{14,128,16,64};
constexpr std::array<char,4> slot_letter{'b','t','s','u'};
unsigned space_index(Space s){return static_cast<unsigned>(s);}

[[noreturn]] void fail(const std::string& message){throw std::invalid_argument(message);}
void need(bool ok,const char* message){if(!ok)fail(message);}
bool identifier(std::string_view s){return !s.empty() && (std::isalpha(static_cast<unsigned char>(s[0])) || s[0]=='_');}
std::string lower(std::string s){for(auto& c:s)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));return s;}
bool same_text(std::string_view a,std::string_view b){
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](char x,char y){return std::tolower(static_cast<unsigned char>(x))==std::tolower(static_cast<unsigned char>(y));});
}
Tokens slice(const Tokens& t,std::size_t b,std::size_t e){return Tokens(t.begin()+static_cast<std::ptrdiff_t>(b),t.begin()+static_cast<std::ptrdiff_t>(e));}
std::string concat(const Tokens& t,std::size_t b,std::size_t e){std::string s;for(auto i=b;i<e;++i)s+=t[i];return s;}
std::string spaced(const Tokens& t){std::string s;for(const auto& x:t){if(!s.empty())s+=' ';s+=x;}return s;}
bool contains(const Tokens& t,std::string_view word){return std::find(t.begin(),t.end(),word)!=t.end();}
std::optional<std::uint32_t> literal(std::string_view text){
    if(text.ends_with('u') || text.ends_with('U'))text.remove_suffix(1);
    if(text.empty() || text.size()>9 || !std::all_of(text.begin(),text.end(),[](char c){return c>='0' && c<='9';}))return std::nullopt;
    std::uint32_t v=0;for(const auto c:text)v=v*10+static_cast<std::uint32_t>(c-'0');return v;
}

const std::set<std::string,std::less<>>& modifier_words(){
    static const std::set<std::string,std::less<>> words{"static","const","uniform","extern","shared","groupshared","volatile","precise",
        "row_major","column_major","nointerpolation","linear","centroid","noperspective","sample","snorm","unorm","globallycoherent",
        "in","out","inout","point","line","triangle","lineadj","triangleadj","export","inline","noinline"};
    return words;
}
const std::set<std::string,std::less<>>& keywords(){
    static const std::set<std::string,std::less<>> words{"if","else","for","while","do","return","break","continue","switch","case","default",
        "discard","true","false","struct","cbuffer","tbuffer","typedef","sizeof","register","packoffset"};
    return words;
}

struct Builtin {std::string base;unsigned rows{1},cols{1};bool vector{},matrix{};};
std::optional<Builtin> builtin_name(std::string_view name){
    static constexpr std::array<std::string_view,12> bases{"min16float","min10float","min16uint","min16int","min12int","double","float","dword","uint","bool","half","int"};
    if(name=="vector")return Builtin{"float",1,4,true,false};
    if(name=="matrix")return Builtin{"float",4,4,false,true};
    for(const auto base:bases){
        if(!name.starts_with(base))continue;
        const auto rest=name.substr(base.size());
        Builtin b;b.base=base=="half"?"float":base=="dword"?"uint":std::string(base);
        const auto digit=[](char c){return c>='1' && c<='4';};
        if(rest.empty())return b;
        if(rest.size()==1 && digit(rest[0])){b.vector=true;b.cols=static_cast<unsigned>(rest[0]-'0');return b;}
        if(rest.size()==3 && digit(rest[0]) && rest[1]=='x' && digit(rest[2])){b.matrix=true;b.rows=static_cast<unsigned>(rest[0]-'0');b.cols=static_cast<unsigned>(rest[2]-'0');return b;}
        return std::nullopt;
    }
    return std::nullopt;
}
std::optional<Builtin> builtin_type(const Tokens& type){
    if(type.size()==1)return builtin_name(type[0]);
    const auto count=[](const std::string& s)->unsigned{const auto v=literal(s);return v && *v>=1 && *v<=4?*v:0U;};
    if(type.size()==6 && type[0]=="vector" && type[1]=="<" && type[3]=="," && type[5]==">"){
        auto b=builtin_name(type[2]);if(!b || b->vector || b->matrix || !count(type[4]))return std::nullopt;
        b->vector=true;b->cols=count(type[4]);return b;
    }
    if(type.size()==8 && type[0]=="matrix" && type[1]=="<" && type[3]=="," && type[5]=="," && type[7]==">"){
        auto b=builtin_name(type[2]);if(!b || b->vector || b->matrix || !count(type[4]) || !count(type[6]))return std::nullopt;
        b->matrix=true;b->rows=count(type[4]);b->cols=count(type[6]);return b;
    }
    return std::nullopt;
}
std::string builtin_text(const Builtin& b){
    if(b.matrix)return b.base+std::to_string(b.rows)+"x"+std::to_string(b.cols);
    if(b.vector)return b.base+std::to_string(b.cols);
    return b.base;
}
std::optional<Space> space_of(std::string_view type){
    const auto t=lower(std::string(type));
    if(t.starts_with("sampler"))return Space::Sampler;
    if(t.starts_with("rw") || t.starts_with("rasterizerordered") || t=="appendstructuredbuffer" || t=="consumestructuredbuffer")return Space::Uav;
    if(t.starts_with("texture") || t=="buffer" || t=="structuredbuffer" || t=="byteaddressbuffer")return Space::Resource;
    return std::nullopt;
}

struct Declarator {std::string name;std::vector<std::string> dims;std::string reg,packoffset,semantic;Tokens init,state;};
struct Decl {Tokens modifiers,type;std::vector<Declarator> names;bool row_major{};}; // row_major：宣告處的預設封裝（pack_matrix 或 flags）
struct Param {Tokens modifiers,type;std::string name,semantic;std::vector<std::string> dims;Tokens init;bool in{true},out{};};
struct Item {
    enum class Kind {Struct,Typedef,CBuffer,Variable,Function} kind{};
    std::string name;bool tbuffer{},exported{},defined{};
    std::string reg;
    std::vector<Decl> members;
    Decl decl;
    Tokens attributes,modifiers,type;std::string semantic;std::vector<Param> params;std::size_t body{},body_end{};
};
struct Binding {Space space{};std::string name;std::uint32_t slot{},count{1};std::size_t item{},declarator{};bool fixed{},globals{};};
struct Symbol {unsigned kind{};std::size_t index{};}; // 0＝函式項目、1＝static／groupshared 變數項目、2＝繫結
}

struct Library {
    std::string target,source;std::uint32_t flags{},serial{};
    Tokens tokens;std::vector<Item> items;std::vector<Binding> bindings;
    std::map<std::string,std::size_t,std::less<>> structs,typedefs;
    std::vector<std::pair<std::size_t,std::size_t>> globals; // $Globals 成員（項目、宣告子）
    std::map<std::string,std::vector<Symbol>,std::less<>> symbols;
    std::map<std::string,std::int64_t,std::less<>> constants; // static const 整數純量的已知值
};

namespace {
std::size_t skip_template(const Tokens& t,std::size_t at){
    int depth=0;
    for(auto i=at;i<t.size();++i){
        if(t[i]=="<")++depth;else if(t[i]==">")--depth;else if(t[i]==">>")depth-=2;
        else if(t[i]==";" || t[i]=="{" || t[i]=="}")break;
        if(depth<=0){need(depth==0,"HLSL 樣板角括號不合法");return i+1;}
    }
    fail("HLSL 樣板角括號未結束");
}
std::size_t expression_end(const Tokens& t,std::size_t i,std::size_t end){
    while(i<end){
        const auto& x=t[i];
        if(x=="(" || x=="[" || x=="{"){i=hlsl_linkage::matching(t,i)+1;continue;}
        if(x==";" || x=="," || x==")" || x=="]" || x=="}")return i;
        ++i;
    }
    return i;
}
std::size_t parse_modifiers(const Tokens& t,std::size_t i,std::size_t end,Tokens& out){
    while(i+1<end && modifier_words().contains(t[i]) && identifier(t[i+1]))out.push_back(t[i++]);
    return i;
}
std::size_t parse_type(const Tokens& t,std::size_t i,std::size_t end,Tokens& type){
    need(i<end && identifier(t[i]) && !keywords().contains(t[i]),"HLSL 宣告缺少型別");
    if(t[i]=="unsigned" && i+1<end && t[i+1].starts_with("int")){type.push_back("u"+t[i+1]);return i+2;}
    type.push_back(t[i++]);
    if(i<end && t[i]=="<"){const auto close=skip_template(t,i);need(close<=end,"HLSL 樣板超出宣告");type.insert(type.end(),t.begin()+static_cast<std::ptrdiff_t>(i),t.begin()+static_cast<std::ptrdiff_t>(close));i=close;}
    return i;
}
bool register_token(std::string_view s){
    return s.size()>=2 && std::string_view("bcstuBCSTU").find(s[0])!=std::string_view::npos && std::all_of(s.begin()+1,s.end(),[](char c){return c>='0' && c<='9';});
}
std::size_t parse_register(const Tokens& t,std::size_t at,std::string& reg){ // t[at]=="register"
    need(at+1<t.size() && t[at+1]=="(","HLSL register 語法不合法");
    const auto close=hlsl_linkage::matching(t,at+1);
    for(auto j=at+2;j<close;++j)if(register_token(t[j])){need(reg.empty(),"HLSL register 重複指定");reg=lower(t[j]);}
    need(!reg.empty() && reg.size()<=8,"HLSL register 缺少暫存器");
    return close+1;
}
std::size_t parse_declarator(const Tokens& t,std::size_t i,std::size_t end,Declarator& d){
    need(i<end && identifier(t[i]) && !keywords().contains(t[i]),"HLSL 宣告缺少名稱");
    d.name=t[i++];
    while(i<end && t[i]=="["){const auto c=hlsl_linkage::matching(t,i);need(c<end,"HLSL 陣列括號超出宣告");d.dims.push_back(concat(t,i+1,c));i=c+1;}
    while(i<end && t[i]==":"){
        ++i;need(i<end,"HLSL 宣告不完整");
        if(t[i]=="register")i=parse_register(t,i,d.reg);
        else if(t[i]=="packoffset"){need(i+1<end && t[i+1]=="(","HLSL packoffset 語法不合法");const auto c=hlsl_linkage::matching(t,i+1);d.packoffset=concat(t,i+2,c);i=c+1;}
        else{need(identifier(t[i]),"HLSL 語意不合法");d.semantic=t[i++];}
    }
    if(i<end && t[i]=="="){const auto e=expression_end(t,i+1,end);d.init=slice(t,i+1,e);i=e;}
    if(i<end && t[i]=="{"){const auto c=hlsl_linkage::matching(t,i);d.state=slice(t,i,c+1);i=c+1;}
    return i;
}
std::size_t parse_decl(const Tokens& t,std::size_t i,std::size_t end,Decl& d){
    i=parse_modifiers(t,i,end,d.modifiers);
    need(i>=end || t[i]!="struct","不支援就地宣告的 struct");
    i=parse_type(t,i,end,d.type);
    for(;;){
        Declarator x;i=parse_declarator(t,i,end,x);d.names.push_back(std::move(x));
        if(i<end && t[i]==","){++i;continue;}
        need(i<end && t[i]==";","HLSL 宣告缺少分號");
        return i;
    }
}
std::vector<Param> parse_params(const Tokens& t,std::size_t open,std::size_t close){
    std::vector<Param> list;
    if(close==open+1 || (close==open+2 && t[open+1]=="void"))return list;
    for(auto i=open+1;i<close;){
        Param p;i=parse_modifiers(t,i,close,p.modifiers);
        // in、out 可同時出現（等同 inout）；兩者皆無時為 in。
        bool saw_in=false,saw_out=false;
        for(const auto& m:p.modifiers){if(m=="in")saw_in=true;else if(m=="out")saw_out=true;else if(m=="inout")saw_in=saw_out=true;}
        p.in=saw_in || !saw_out;p.out=saw_out;
        i=parse_type(t,i,close,p.type);
        Declarator d;i=parse_declarator(t,i,close,d);
        need(d.reg.empty() && d.packoffset.empty() && d.state.empty(),"HLSL 參數宣告不合法");
        p.name=d.name;p.dims=d.dims;p.semantic=d.semantic;p.init=d.init;list.push_back(std::move(p));
        if(i<close){need(t[i]==",","HLSL 參數清單不合法");++i;need(i<close,"HLSL 參數清單不合法");}
    }
    return list;
}

// #pragma pack_matrix 在 tokenize 前換成標記 token（tokenizer 會丟掉 # 行）；parse 依標記更新封裝狀態。
constexpr std::string_view pack_row_marker="__xpragma_row_major",pack_column_marker="__xpragma_column_major";
std::string pragma_markers(const std::string& text){
    std::string out;out.reserve(text.size());
    std::size_t at=0;
    while(at<text.size()){
        auto end=text.find('\n',at);if(end==std::string::npos)end=text.size();
        const std::string_view line(text.data()+at,end-at);
        const auto first=line.find_first_not_of(" \t");
        bool replaced=false;
        if(first!=std::string_view::npos && line.substr(first).starts_with("#")){
            auto rest=line.substr(first+1);
            const auto word=rest.find_first_not_of(" \t");
            if(word!=std::string_view::npos && rest.substr(word).starts_with("pragma") && rest.find("pack_matrix")!=std::string_view::npos){
                const auto args=rest.substr(rest.find("pack_matrix"));
                if(args.find("row_major")!=std::string_view::npos){out+=pack_row_marker;out+=" ;";replaced=true;}
                else if(args.find("column_major")!=std::string_view::npos){out+=pack_column_marker;out+=" ;";replaced=true;}
            }
        }
        if(!replaced)out.append(line);
        if(end<text.size())out+='\n';
        at=end+1;
    }
    return out;
}
bool pack_marker(std::string_view w){return w==pack_row_marker || w==pack_column_marker;}
void parse(Library& l){
    const auto& t=l.tokens;
    bool pack=(l.flags&8U)!=0;
    const auto marker=[&](std::size_t& i){
        if(i>=t.size() || !pack_marker(t[i]))return false;
        pack=t[i]==pack_row_marker;++i;if(i<t.size() && t[i]==";")++i;return true;
    };
    for(std::size_t i=0;i<t.size();){
        if(t[i]==";"){++i;continue;}
        if(marker(i))continue;
        Item item;
        while(i<t.size() && t[i]=="["){const auto c=hlsl_linkage::matching(t,i);item.attributes.insert(item.attributes.end(),t.begin()+static_cast<std::ptrdiff_t>(i),t.begin()+static_cast<std::ptrdiff_t>(c+1));i=c+1;}
        need(i<t.size(),"HLSL 屬性後缺少宣告");
        const auto& word=t[i];
        if(word=="class" || word=="interface" || word=="namespace")fail("著色器函式庫不支援 class、interface 或 namespace");
        if(word=="struct"){
            need(i+2<t.size() && identifier(t[i+1]) && t[i+2]=="{","HLSL struct 宣告不合法");
            item.kind=Item::Kind::Struct;item.name=t[i+1];const auto c=hlsl_linkage::matching(t,i+2);
            for(auto j=i+3;j<c;){if(marker(j))continue;Decl d;j=parse_decl(t,j,c,d)+1;d.row_major=pack;item.members.push_back(std::move(d));}
            i=c+1;need(i<t.size() && t[i]==";","HLSL struct 缺少分號");++i;
            need(!l.structs.contains(item.name) && !l.typedefs.contains(item.name),"HLSL 型別名稱重複");
            l.structs.emplace(item.name,l.items.size());
        }else if(word=="typedef"){
            item.kind=Item::Kind::Typedef;const auto semi=parse_decl(t,i+1,t.size(),item.decl);item.decl.row_major=pack;
            need(item.decl.names.size()==1 && item.decl.names[0].init.empty() && item.decl.names[0].semantic.empty() && item.decl.names[0].reg.empty(),"HLSL typedef 不合法");
            item.name=item.decl.names[0].name;
            need(!l.structs.contains(item.name) && !l.typedefs.contains(item.name),"HLSL 型別名稱重複");
            l.typedefs.emplace(item.name,l.items.size());i=semi+1;
        }else if(word=="cbuffer" || word=="tbuffer"){
            item.kind=Item::Kind::CBuffer;item.tbuffer=word=="tbuffer";
            need(i+1<t.size() && identifier(t[i+1]),"HLSL cbuffer 缺少名稱");item.name=t[i+1];i+=2;
            if(i+1<t.size() && t[i]==":" && t[i+1]=="register")i=parse_register(t,i+1,item.reg);
            need(i<t.size() && t[i]=="{","HLSL cbuffer 缺少內容");
            const auto c=hlsl_linkage::matching(t,i);
            for(auto j=i+1;j<c;){if(marker(j))continue;Decl d;j=parse_decl(t,j,c,d)+1;d.row_major=pack;item.members.push_back(std::move(d));}
            i=c+1;if(i<t.size() && t[i]==";")++i;
        }else{
            std::size_t j=i;std::string_view stop;
            while(j<t.size()){
                const auto& x=t[j];
                if(x=="<"){j=skip_template(t,j);continue;}
                if(x=="["){j=hlsl_linkage::matching(t,j)+1;continue;}
                if(x=="(" || x=="=" || x==";" || x=="{" || x==":"){stop=x;break;}
                ++j;
            }
            if(stop=="(" && j>i+1 && identifier(t[j-1])){
                item.kind=Item::Kind::Function;item.name=t[j-1];
                need(!keywords().contains(item.name),"HLSL 函式名稱不合法");
                auto k=i;
                while(k<j-1 && modifier_words().contains(t[k])){if(t[k]=="export")item.exported=true;else item.modifiers.push_back(t[k]);++k;}
                need(k<j-1,"HLSL 函式缺少回傳型別");
                item.type=slice(t,k,j-1);
                const auto close=hlsl_linkage::matching(t,j);item.params=parse_params(t,j,close);
                i=close+1;
                if(i<t.size() && t[i]==":"){need(i+1<t.size() && identifier(t[i+1]),"HLSL 函式語意不合法");item.semantic=t[i+1];i+=2;}
                need(i<t.size(),"HLSL 函式宣告不完整");
                if(t[i]=="{"){item.body=i;item.body_end=hlsl_linkage::matching(t,i);item.defined=true;i=item.body_end+1;}
                else{need(t[i]==";","HLSL 函式宣告缺少本體或分號");++i;}
            }else{
                item.kind=Item::Kind::Variable;
                const auto semi=parse_decl(t,i,t.size(),item.decl);item.decl.row_major=pack;i=semi+1;
            }
        }
        l.items.push_back(std::move(item));
    }
}
// typedef 鏈展開到底層型別；dims 依 C 語法順序追加 typedef 帶的陣列維度（外層 typedef 在前、內層在後），
// 呼叫端再把宣告子自己的維度放在最前面。
Tokens resolve_type(const Library& l,const Tokens& type,std::vector<std::string>* dims=nullptr,const Decl** last=nullptr){
    Tokens current=type;
    for(unsigned depth=0;current.size()==1 && l.typedefs.contains(current[0]);++depth){
        need(depth<16,"HLSL typedef 巢狀過深");
        const auto& d=l.items[l.typedefs.find(current[0])->second].decl;
        if(dims)dims->insert(dims->end(),d.names[0].dims.begin(),d.names[0].dims.end());
        if(last)*last=&d;
        current=d.type;
    }
    return current;
}
// 整數常數運算式：字面值（十進位、0x）、已知的 static const 整數、括號與 + - * / % << >>。
struct ConstEval {
    const Tokens& t;std::size_t i{};const std::map<std::string,std::int64_t,std::less<>>& known;
    std::optional<std::int64_t> number(std::string_view x){
        if(x.ends_with('u') || x.ends_with('U') || x.ends_with('l') || x.ends_with('L'))x.remove_suffix(1);
        if(x.empty())return std::nullopt;
        int base=10;if(x.size()>2 && x[0]=='0' && (x[1]=='x' || x[1]=='X')){base=16;x.remove_prefix(2);}
        std::int64_t v=0;
        for(const auto c:x){
            int d=c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:99;
            if(d>=base)return std::nullopt;
            v=v*base+d;if(v>0xffffffffLL)return std::nullopt;
        }
        return v;
    }
    std::optional<std::int64_t> primary(){
        if(i>=t.size())return std::nullopt;
        if(t[i]=="("){++i;auto v=expr();if(!v || i>=t.size() || t[i]!=")")return std::nullopt;++i;return v;}
        if(t[i]=="-" || t[i]=="+"){const bool neg=t[i]=="-";++i;auto v=primary();if(!v)return std::nullopt;return neg?-*v:*v;}
        if(const auto found=known.find(t[i]);found!=known.end()){++i;return found->second;}
        auto v=number(t[i]);if(v)++i;return v;
    }
    std::optional<std::int64_t> mul(){
        auto v=primary();
        while(v && i<t.size() && (t[i]=="*" || t[i]=="/" || t[i]=="%")){
            const auto op=t[i++];auto r=primary();if(!r)return std::nullopt;
            if(op=="*"){std::int64_t product=0;if(__builtin_mul_overflow(*v,*r,&product))return std::nullopt;*v=product;}
            else{if(!*r)return std::nullopt;*v=op=="/"?*v / *r:*v % *r;}
            if(*v>0xffffffffLL || *v<-0xffffffffLL)return std::nullopt;
        }
        return v;
    }
    std::optional<std::int64_t> add(){
        auto v=mul();
        while(v && i<t.size() && (t[i]=="+" || t[i]=="-")){
            const auto op=t[i++];auto r=mul();if(!r)return std::nullopt;*v=op=="+"?*v+*r:*v-*r;
            if(*v>0xffffffffLL || *v<-0xffffffffLL)return std::nullopt;
        }
        return v;
    }
    std::optional<std::int64_t> expr(){
        auto v=add();
        while(v && i<t.size() && (t[i]=="<<" || t[i]==">>")){
            const auto op=t[i++];auto r=add();if(!r || *r<0 || *r>31 || *v<0)return std::nullopt;
            *v=op=="<<"?*v<<*r:*v>>*r;if(*v>0xffffffffLL)return std::nullopt;
        }
        return v;
    }
};
std::optional<std::int64_t> const_value(const Tokens& t,const std::map<std::string,std::int64_t,std::less<>>& known){
    ConstEval e{t,0,known};auto v=e.expr();
    if(!v || e.i!=t.size())return std::nullopt;
    return v;
}
// 陣列維度中的 static const 整數常數折算成字面值，讓配置計算、改名後的輸出與函式連結圖都不再引用該名稱。
void fold_dimensions(Library& l){
    auto& known=l.constants;known.clear();
    const auto fold=[&](std::vector<std::string>& dims){
        for(auto& d:dims)if(const auto v=const_value(hlsl_linkage::tokenize(d),known);v && *v>=0)d=std::to_string(*v);
    };
    for(auto& item:l.items){
        if(item.kind==Item::Kind::Variable){
            auto& d=item.decl;
            for(auto& x:d.names)fold(x.dims);
            if(contains(d.modifiers,"static") && contains(d.modifiers,"const")){
                const auto base=resolve_type(l,d.type);
                const auto b=builtin_type(base);
                if(b && !b->vector && !b->matrix && (b->base=="int" || b->base=="uint" || b->base=="bool" || b->base=="min16int" || b->base=="min16uint" || b->base=="min12int"))
                    for(const auto& x:d.names)if(x.dims.empty() && !x.init.empty())if(const auto v=const_value(x.init,known))known[x.name]=*v;
            }
        }else if(item.kind==Item::Kind::Struct || item.kind==Item::Kind::CBuffer){for(auto& d:item.members)for(auto& x:d.names)fold(x.dims);}
        else if(item.kind==Item::Kind::Typedef)fold(item.decl.names[0].dims);
        else if(item.kind==Item::Kind::Function)for(auto& p:item.params)fold(p.dims);
    }
}
std::uint32_t array_count(const std::vector<std::string>& dims){
    std::uint64_t count=1;
    for(const auto& d:dims){const auto v=literal(d);need(v && *v>0,"資源陣列大小必須是正的整數常數");count*=*v;need(count<=4096,"資源陣列過大");}
    return static_cast<std::uint32_t>(count);
}
std::uint32_t fixed_slot(const std::string& reg,Space space){
    need(reg[0]==slot_letter[space_index(space)],"HLSL register 種類與宣告不符");
    const auto v=literal(std::string_view(reg).substr(1));need(v.has_value(),"HLSL register 不合法");
    return *v;
}
void collect(Library& l){
    std::vector<std::string> uniform_names;
    for(std::size_t n=0;n<l.items.size();++n){
        const auto& item=l.items[n];
        if(item.kind==Item::Kind::Function){l.symbols[item.name].push_back({0,n});continue;}
        if(item.kind==Item::Kind::CBuffer){
            Binding b;b.space=item.tbuffer?Space::Resource:Space::CBuffer;b.name=item.name;b.item=n;
            if(!item.reg.empty()){b.slot=fixed_slot(item.reg,b.space);b.fixed=true;}
            const auto index=l.bindings.size();l.bindings.push_back(b);
            for(const auto& d:item.members)for(const auto& x:d.names)l.symbols[x.name].push_back({2,index});
            continue;
        }
        if(item.kind!=Item::Kind::Variable)continue;
        const auto& d=item.decl;
        if(contains(d.modifiers,"static") || contains(d.modifiers,"groupshared")){
            for(const auto& x:d.names)l.symbols[x.name].push_back({1,n});
            continue;
        }
        std::vector<std::string> typedef_dims;
        const auto base=resolve_type(l,d.type,&typedef_dims);
        const bool user_type=base.size()==1 && l.structs.contains(base[0]);
        const auto space=user_type?std::nullopt:space_of(base[0]);
        for(std::size_t k=0;k<d.names.size();++k){
            const auto& x=d.names[k];
            if(space){
                auto dims=x.dims;dims.insert(dims.end(),typedef_dims.begin(),typedef_dims.end());
                Binding b;b.space=*space;b.name=x.name;b.item=n;b.declarator=k;b.count=array_count(dims);
                if(!x.reg.empty()){b.slot=fixed_slot(x.reg,b.space);b.fixed=true;}
                l.symbols[x.name].push_back({2,l.bindings.size()});l.bindings.push_back(b);
            }else{
                need(x.reg.empty() || x.reg[0]=='c',"全域變數的 register 必須是 c 暫存器");
                need(x.packoffset.empty(),"全域變數不能使用 packoffset");
                l.globals.emplace_back(n,k);uniform_names.push_back(x.name);
            }
        }
    }
    if(!l.globals.empty()){
        Binding b;b.space=Space::CBuffer;b.name="$Globals";b.globals=true;
        for(const auto& name:uniform_names)l.symbols[name].push_back({2,l.bindings.size()});
        l.bindings.push_back(b);
    }
    std::array<std::vector<bool>,4> used;
    for(unsigned s=0;s<4;++s)used[s].assign(slot_limit[s],false);
    const auto mark=[&](Binding& b,std::uint32_t slot){
        auto& u=used[space_index(b.space)];
        need(b.count<=u.size() && slot<=u.size()-b.count,"著色器資源槽超出範圍");
        for(std::uint32_t s=0;s<b.count;++s){need(!u[slot+s],"著色器資源的 register 重疊");u[slot+s]=true;}
        b.slot=slot;
    };
    for(auto& b:l.bindings)if(b.fixed)mark(b,b.slot);
    const auto place=[&](Binding& b){
        const auto& u=used[space_index(b.space)];
        for(std::uint32_t start=0;b.count<=u.size() && start<=u.size()-b.count;++start){
            bool free=true;for(std::uint32_t s=0;s<b.count && free;++s)free=!u[start+s];
            if(free){mark(b,start);return;}
        }
        fail("著色器資源槽不足："+b.name);
    };
    for(auto& b:l.bindings)if(!b.fixed && b.globals)place(b);
    for(auto& b:l.bindings)if(!b.fixed && !b.globals)place(b);
}
std::shared_ptr<Library> make_library(std::string target,std::string source,std::uint32_t flags){
    static std::atomic<std::uint32_t> next{1};
    auto l=std::make_shared<Library>();
    l->target=std::move(target);l->source=std::move(source);l->flags=flags;l->serial=next++;
    l->tokens=hlsl_linkage::tokenize(pragma_markers(l->source));
    parse(*l);fold_dimensions(*l);collect(*l);
    return l;
}

// ---- 型別與常數緩衝區配置 ----
struct Shape {Builtin scalar;std::size_t structure{npos};std::uint32_t elements{1};bool array{};std::size_t dimensions{};};
Shape shape_of(const Library& l,const Tokens& type,const std::vector<std::string>& dims,unsigned depth=0){
    need(depth<16,"HLSL typedef 巢狀過深");
    Shape s;
    if(type.size()==1 && l.structs.contains(type[0]))s.structure=l.structs.find(type[0])->second;
    else if(type.size()==1 && l.typedefs.contains(type[0])){
        const auto& d=l.items[l.typedefs.find(type[0])->second].decl;
        s=shape_of(l,d.type,d.names[0].dims,depth+1);
    }else if(const auto b=builtin_type(type))s.scalar=*b;
    else fail("無法計算型別的常數緩衝區配置："+spaced(type));
    for(const auto& d:dims){
        const auto v=literal(d);need(v && *v>0,"常數緩衝區陣列大小必須是正的整數常數");
        need(static_cast<std::uint64_t>(s.elements)**v<=65536,"常數緩衝區陣列過大");
        s.elements*=*v;s.array=true;++s.dimensions;
    }
    return s;
}
bool row_major_of(const Library& l,const Decl& d){
    if(contains(d.modifiers,"row_major"))return true;
    if(contains(d.modifiers,"column_major"))return false;
    if(d.type.size()==1 && l.typedefs.contains(d.type[0])){
        // 方向由最外層 typedef 決定：明確修飾優先，否則是它宣告當下的封裝（與 packing_text 輸出一致）。
        const auto& t=l.items[l.typedefs.find(d.type[0])->second].decl;
        if(contains(t.modifiers,"row_major"))return true;
        if(contains(t.modifiers,"column_major"))return false;
        return t.row_major;
    }
    return d.row_major;
}
// 型別樣板引數中的內建矩陣（StructuredBuffer<float4x4> 等）加上宣告處的封裝方向。
Tokens template_packing(const Tokens& type,bool row_major){
    Tokens out;
    for(std::size_t i=0;i<type.size();++i){
        const bool in_template=i>0 && (type[i-1]=="<" || type[i-1]==",");
        if(in_template && type[i]!="row_major" && type[i]!="column_major"){
            const auto b=builtin_type(Tokens{type[i]});
            if(b && b->matrix)out.push_back(row_major?"row_major":"column_major");
        }
        out.push_back(type[i]);
    }
    return out;
}
// 直接以矩陣型別宣告且沒有明確封裝修飾時，輸出明確的 row_major／column_major，連結後不受編譯旗標與 pragma 影響。
// 經 typedef 的宣告由 typedef 本身帶封裝（編譯器不接受對已帶封裝的 typedef 再加修飾）。
std::string packing_text(const Library& l,const Decl& d){
    if(contains(d.modifiers,"row_major") || contains(d.modifiers,"column_major"))return {};
    if(d.type.size()==1 && l.typedefs.contains(d.type[0]))return {};
    const auto b=builtin_type(d.type);
    if(!b || !b->matrix)return {};
    return d.row_major?"row_major ":"column_major ";
}
std::uint32_t align16(std::uint32_t v){return (v+15U)&~15U;}
std::uint32_t struct_size(const Library& l,std::size_t index,unsigned depth);
std::uint32_t element_size(const Library& l,const Shape& s,bool row_major,unsigned depth){
    if(s.structure!=npos)return struct_size(l,s.structure,depth+1);
    const auto cs=s.scalar.base=="double"?8U:4U;
    if(s.scalar.matrix)return row_major?(s.scalar.rows-1)*16+s.scalar.cols*cs:(s.scalar.cols-1)*16+s.scalar.rows*cs;
    return s.scalar.cols*cs;
}
std::uint32_t place(const Library& l,const Shape& s,bool row_major,std::uint32_t& cursor,std::uint32_t& size,unsigned depth){
    const auto elem=element_size(l,s,row_major,depth);
    const bool aligned=s.array || s.structure!=npos || s.scalar.matrix;
    if(aligned || (cursor%16)+elem>16)cursor=align16(cursor);
    const auto offset=cursor;
    const std::uint64_t total=s.array?static_cast<std::uint64_t>(s.elements-1)*align16(elem)+elem:elem;
    need(total<=65536 && cursor+total<=65536,"常數緩衝區超過 64 KiB");
    size=static_cast<std::uint32_t>(total);cursor+=size;
    if(s.structure!=npos)cursor=align16(cursor);
    return offset;
}
std::uint32_t struct_size(const Library& l,std::size_t index,unsigned depth){
    need(depth<16,"HLSL struct 巢狀過深");
    std::uint32_t cursor=0;
    for(const auto& d:l.items[index].members)for(const auto& x:d.names){
        std::uint32_t size=0;(void)place(l,shape_of(l,d.type,x.dims),row_major_of(l,d),cursor,size,depth);
    }
    return cursor;
}
struct Placed {std::string name;std::uint32_t offset{},size{};Shape shape;bool row_major{};};
std::uint32_t packoffset_bytes(const std::string& text){
    need(text.size()>=2 && (text[0]=='c' || text[0]=='C'),"packoffset 不合法");
    const auto dot=text.find('.');
    const auto reg=literal(std::string_view(text).substr(1,dot==std::string::npos?std::string::npos:dot-1));need(reg && *reg<4096,"packoffset 不合法");
    std::uint32_t component=0;
    if(dot!=std::string::npos){
        need(text.size()==dot+2,"packoffset 不合法");
        const auto at=std::string_view("xyzw").find(static_cast<char>(std::tolower(static_cast<unsigned char>(text[dot+1]))));
        need(at!=std::string_view::npos,"packoffset 分量不合法");component=static_cast<std::uint32_t>(at);
    }
    return *reg*16+component*4;
}
std::vector<std::pair<const Decl*,const Declarator*>> members_of(const Library& l,const Binding& b){
    std::vector<std::pair<const Decl*,const Declarator*>> list;
    if(b.globals){for(const auto& [n,k]:l.globals)list.emplace_back(&l.items[n].decl,&l.items[n].decl.names[k]);}
    else for(const auto& d:l.items[b.item].members)for(const auto& x:d.names)list.emplace_back(&d,&x);
    return list;
}
bool explicit_member(const Declarator& x){return !x.packoffset.empty() || !x.reg.empty();}
std::vector<Placed> layout(const Library& l,const Binding& b){
    const auto members=members_of(l,b);
    const auto fixed=static_cast<std::size_t>(std::count_if(members.begin(),members.end(),[](const auto& m){return explicit_member(*m.second);}));
    need(!fixed || fixed==members.size(),"常數緩衝區只有部分成員指定 packoffset，無法計算配置");
    std::vector<Placed> out;std::uint32_t cursor=0;
    for(const auto& [d,x]:members){
        Placed p;p.name=x->name;p.shape=shape_of(l,d->type,x->dims);p.row_major=row_major_of(l,*d);
        const auto wanted=fixed?packoffset_bytes(!x->packoffset.empty()?x->packoffset:x->reg):0U;
        if(fixed)cursor=wanted;
        p.offset=place(l,p.shape,p.row_major,cursor,p.size,0);
        need(!fixed || p.offset==wanted,"packoffset 位置不符合型別對齊");
        out.push_back(std::move(p));
    }
    return out;
}
std::uint32_t buffer_size(const std::vector<Placed>& list){std::uint32_t end=0;for(const auto& p:list)end=std::max(end,p.offset+p.size);return end;}

// ---- 名稱改寫 ----
enum class Use {Token,Member,Local,Free};
bool type_like(const Library& l,std::string_view w){
    return builtin_name(w) || l.structs.contains(w) || l.typedefs.contains(w) || space_of(w);
}
// 可接樣板引數的型別名稱（精確比對，不分大小寫）；變數名稱如 textureIndex 不算。
bool template_type(std::string_view w){
    static const std::set<std::string,std::less<>> names{"vector","matrix","buffer","structuredbuffer","appendstructuredbuffer","consumestructuredbuffer",
        "texture1d","texture1darray","texture2d","texture2darray","texture2dms","texture2dmsarray","texture3d","texturecube","texturecubearray",
        "rwbuffer","rwstructuredbuffer","rwtexture1d","rwtexture1darray","rwtexture2d","rwtexture2darray","rwtexture3d",
        "rasterizerorderedbuffer","rasterizerorderedstructuredbuffer","rasterizerorderedtexture1d","rasterizerorderedtexture1darray",
        "rasterizerorderedtexture2d","rasterizerorderedtexture2darray","rasterizerorderedtexture3d",
        "inputpatch","outputpatch","pointstream","linestream","trianglestream","constantbuffer"};
    return names.contains(lower(std::string(w)));
}
// 一個敘述的最後一個 token（W1）：區塊、for／while／switch／if（含 else）／do、其餘到深度 0 的分號。標記與屬性先略過。
std::size_t statement_end(const Tokens& t,std::size_t k,std::size_t e,unsigned depth=0){
    if(depth>256)return e;
    while(k<e){
        if(pack_marker(t[k])){++k;if(k<e && t[k]==";")++k;continue;}
        if(t[k]=="["){const auto c=hlsl_linkage::matching(t,k);if(c>=e)return e;k=c+1;continue;}
        break;
    }
    if(k>=e)return e;
    const auto paren_end=[&](std::size_t at)->std::size_t{return at<e && t[at]=="("?hlsl_linkage::matching(t,at):e;};
    if(t[k]=="{"){const auto c=hlsl_linkage::matching(t,k);return c<e?c:e;}
    if(t[k]=="for" || t[k]=="while" || t[k]=="switch"){const auto c=paren_end(k+1);return c>=e?e:statement_end(t,c+1,e,depth+1);}
    if(t[k]=="if"){
        const auto c=paren_end(k+1);if(c>=e)return e;
        const auto body=statement_end(t,c+1,e,depth+1);
        if(body+1<e && t[body+1]=="else")return statement_end(t,body+2,e,depth+1);
        return body;
    }
    if(t[k]=="do"){
        const auto body=statement_end(t,k+1,e,depth+1);
        if(body+1<e && t[body+1]=="while"){const auto c=paren_end(body+2);if(c<e && c+1<e && t[c+1]==";")return c+1;}
        return e;
    }
    int d=0;
    for(auto i=k;i<e;++i){
        if(t[i]=="(" || t[i]=="{" || t[i]=="[")++d;
        else if(t[i]==")" || t[i]=="}" || t[i]=="]")--d;
        else if(t[i]==";" && d<=0)return i;
    }
    return e;
}
// 區域宣告辨識：型別字之後的識別字（`>`／`>>` 只有在關閉型別樣板時才算型別字）、同一宣告中逗號之後的識別字
// （須在宣告當時的括號與區塊深度，初始化清單 `{ ... }` 內不算）。for 標頭的宣告屬於迴圈自己的範圍。
template<class F> void walk(const Library& l,const Tokens& t,std::size_t b,std::size_t e,const std::set<std::string,std::less<>>& params,F&& f){
    std::set<std::size_t> closers;
    for(auto i=b;i+1<e;++i){
        if(t[i+1]!="<" || !template_type(t[i]) || (i>b && t[i-1]=="."))continue;
        int depth=0;
        for(auto j=i+1;j<e;++j){
            if(t[j]=="<")++depth;else if(t[j]==">")--depth;else if(t[j]==">>")depth-=2;
            else if(t[j]==";" || t[j]=="{" || t[j]=="}" || t[j]==")" || t[j]=="&&" || t[j]=="||" || t[j]=="?" || t[j]==":")break;
            if(depth<=0){closers.insert(j);break;}
        }
    }
    const auto type_word=[&](std::size_t i){return closers.contains(i) || (identifier(t[i]) && type_like(l,t[i]));};
    // for 迴圈：標頭的「(」開一個範圍，迴圈主體結束時關閉。
    std::map<std::size_t,unsigned> loop_ends;
    for(auto i=b;i+1<e;++i){
        if(t[i]!="for" || t[i+1]!="(")continue;
        std::size_t close=i+1;int depth=0;
        for(;close<e;++close){if(t[close]=="(")++depth;else if(t[close]==")" && !--depth)break;}
        if(close>=e)continue;
        const auto end=statement_end(t,close+1,e);
        if(end<e)++loop_ends[end];
    }
    std::set<std::size_t> loop_opens;
    for(auto i=b;i+1<e;++i)if(t[i]=="for" && t[i+1]=="(")loop_opens.insert(i+1);
    std::vector<std::set<std::string,std::less<>>> scopes{params};
    int paren=0;std::optional<int> declaring;std::size_t declaring_scope=0;
    for(auto i=b;i<e;++i){
        const auto& x=t[i];
        const auto close_loops=[&]{
            if(const auto found=loop_ends.find(i);found!=loop_ends.end())for(unsigned k=0;k<found->second && scopes.size()>1;++k)scopes.pop_back();
        };
        if(pack_marker(x)){f(i,Use::Token);close_loops();if(i+1<e && t[i+1]==";"){++i;f(i,Use::Token);close_loops();}continue;}
        if(x=="{"){scopes.emplace_back();f(i,Use::Token);close_loops();continue;}
        if(x=="}"){if(scopes.size()>1)scopes.pop_back();if(declaring && scopes.size()<declaring_scope)declaring.reset();f(i,Use::Token);close_loops();continue;}
        if(x=="("){++paren;if(loop_opens.contains(i))scopes.emplace_back();f(i,Use::Token);close_loops();continue;}
        if(x==")"){--paren;if(declaring && paren<*declaring)declaring.reset();f(i,Use::Token);close_loops();continue;}
        if(x==";"){if(declaring && paren<=*declaring && scopes.size()<=declaring_scope)declaring.reset();f(i,Use::Token);close_loops();continue;}
        if(!identifier(x) || keywords().contains(x)){f(i,Use::Token);close_loops();continue;}
        if(i>b && t[i-1]=="."){f(i,Use::Member);close_loops();continue;}
        const std::string_view next=i+1<e?std::string_view(t[i+1]):std::string_view{};
        const bool declaration_next=next=="=" || next==";" || next=="," || next=="[" || next==":" || next==")";
        const bool after_type=i>b && type_word(i-1) && !(i>b+1 && t[i-2]==".");
        const bool after_comma=declaring && i>b && t[i-1]=="," && paren==*declaring && scopes.size()==declaring_scope;
        if(declaration_next && (after_type || after_comma)){
            scopes.back().insert(x);if(!declaring){declaring=paren;declaring_scope=scopes.size();}
            f(i,Use::Local);close_loops();continue;
        }
        bool shadowed=false;for(const auto& sc:scopes)if(sc.contains(x)){shadowed=true;break;}
        f(i,shadowed?Use::Local:Use::Free);close_loops();
    }
}
using NameMap=std::map<std::string,std::string,std::less<>>;
struct Names {const NameMap* types{};const NameMap* values{};};
void append(std::string& out,const std::string& text){
    out+=text;out+=(text==";" || text=="{" || text=="}")?'\n':' ';
}
void emit(std::string& out,const Library& l,const Tokens& t,std::size_t b,std::size_t e,const Names& names,const std::set<std::string,std::less<>>& params={}){
    bool skip_semicolon=false;
    walk(l,t,b,e,params,[&](std::size_t i,Use use){
        const auto& x=t[i];
        if(pack_marker(x)){skip_semicolon=true;return;}
        if(skip_semicolon){skip_semicolon=false;if(x==";")return;}
        if(use==Use::Free && names.values)if(const auto found=names.values->find(x);found!=names.values->end()){append(out,found->second);return;}
        if((use==Use::Free || use==Use::Token) && names.types)if(const auto found=names.types->find(x);found!=names.types->end()){append(out,found->second);return;}
        append(out,x);
    });
}
void emit(std::string& out,const Library& l,const Tokens& t,const Names& names){emit(out,l,t,0,t.size(),names);}
std::string mapped(const Library& l,const Tokens& t,const Names& names){std::string s;emit(s,l,t,names);return s;}

std::string dims_text(const Library& l,const std::vector<std::string>& dims,const Names& names){
    std::string s;
    for(const auto& d:dims){s+="[ ";s+=mapped(l,hlsl_linkage::tokenize(d),names);s+="] ";}
    return s;
}
std::string params_text(const Library& l,const std::vector<Param>& params,const Names& types,bool defaults){
    std::string s;
    for(std::size_t i=0;i<params.size();++i){
        const auto& p=params[i];if(i)s+=", ";
        for(const auto& m:p.modifiers)s+=m+" ";
        s+=mapped(l,p.type,types)+p.name+" "+dims_text(l,p.dims,types);
        if(!p.semantic.empty())s+=": "+p.semantic+" ";
        if(defaults && !p.init.empty())s+="= "+mapped(l,p.init,types);
    }
    return s;
}

// ---- 函式連結圖 ----
std::string canonical(const Library& l,const Tokens& type,const std::vector<std::string>& dims,unsigned depth=0){
    need(depth<16,"HLSL typedef 巢狀過深");
    std::string base;
    if(type.size()==1 && l.typedefs.contains(type[0])){
        const auto& d=l.items[l.typedefs.find(type[0])->second].decl;
        auto inner=dims;inner.insert(inner.end(),d.names[0].dims.begin(),d.names[0].dims.end());
        return canonical(l,d.type,inner,depth+1);
    }
    if(const auto b=builtin_type(type))base=builtin_text(*b);
    else if(type.size()==1 && l.structs.contains(type[0]))base="struct#"+std::to_string(l.serial)+"#"+type[0];
    else base="type#"+std::to_string(l.serial)+"#"+spaced(type);
    for(const auto& d:dims)base+="["+d+"]";
    return base;
}
// 與函式庫無關的型別鍵：typedef 展開、struct 展開成員，用於跨模組核對函式簽章。
std::string type_key(const Library& l,const Tokens& type,const std::vector<std::string>& dims,unsigned depth=0){
    need(depth<16,"HLSL 型別巢狀過深");
    std::vector<std::string> all;const auto base=resolve_type(l,type,&all);all.insert(all.begin(),dims.begin(),dims.end());
    std::string key;
    if(const auto b=builtin_type(base))key=builtin_text(*b);
    else if(base.size()==1 && l.structs.contains(base[0])){
        key="struct "+base[0]+"{";
        for(const auto& d:l.items[l.structs.find(base[0])->second].members)for(const auto& x:d.names)
            key+=type_key(l,d.type,x.dims,depth+1)+" "+x.name+(x.semantic.empty()?"":":"+x.semantic)+";";
        key+="}";
    }else key=spaced(base);
    for(const auto& d:all)key+="["+d+"]";
    return key;
}
std::string function_key(const Library& l,const Item& item){
    std::string k=type_key(l,item.type,{});
    for(const auto& p:item.params)k+="|"+type_key(l,p.type,p.dims)+(p.out?(p.in?"&":">"):"");
    return k;
}
unsigned components_of(const Library* l,const Tokens& type,const std::vector<std::string>& dims){
    if(!dims.empty())return 0;
    if(l && type.size()==1 && l->typedefs.contains(type[0])){
        const auto& d=l->items[l->typedefs.find(type[0])->second].decl;
        return components_of(l,d.type,d.names[0].dims);
    }
    const auto b=builtin_type(type);
    if(!b || b->matrix)return 0;
    return b->cols;
}
std::string scalar_base(const std::string& canon){
    auto s=canon;while(!s.empty() && ((s.back()>='0' && s.back()<='9') || s.back()=='x'))s.pop_back();
    return s;
}
std::optional<std::string> signature_type(const SignatureEntry& e,GraphParameter& p){
    std::string base;
    switch(e.type){
    case 1:base="bool";break;case 2:base="int";break;case 3:base="float";break;case 19:base="uint";break;case 39:base="double";break;
    case 53:base="min10float";break;case 54:base="min16float";break;case 55:base="min12int";break;case 56:base="min16int";break;case 57:base="min16uint";break;
    default:return "簽章型別不支援："+std::to_string(e.type);
    }
    const auto valid=[](std::uint32_t v){return v>=1 && v<=4;};
    switch(e.type_class){
    case 0:if(e.rows!=1 || e.columns!=1)return "純量簽章的列數與行數必須是 1";p.type=base;p.components=1;break;
    case 1:if(e.rows!=1 || !valid(e.columns))return "向量簽章的大小不合法";p.type=base+std::to_string(e.columns);p.components=e.columns;break;
    case 2:case 3:
        if(!valid(e.rows) || !valid(e.columns))return "矩陣簽章的大小不合法";
        p.type=base+std::to_string(e.rows)+"x"+std::to_string(e.columns);p.modifiers.push_back(e.type_class==2?"row_major":"column_major");break;
    default:return "簽章類別不支援："+std::to_string(e.type_class);
    }
    p.canonical=p.type;
    return std::nullopt;
}
bool semantic_name(std::string_view s){
    return identifier(s) && std::all_of(s.begin(),s.end(),[](char c){return std::isalnum(static_cast<unsigned char>(c)) || c=='_';});
}
std::string interpolation_text(std::uint32_t mode){
    switch(mode){
    case 1:return "nointerpolation ";case 2:return "linear ";case 3:return "linear centroid ";case 4:return "noperspective ";
    case 5:return "noperspective centroid ";case 6:return "sample ";case 7:return "noperspective sample ";default:return "";
    }
}
bool valid_swizzle(const std::string& s,unsigned components,bool unique){
    if(s.empty() || s.size()>4)return false;
    const auto set=s.find_first_of("xyzw")!=std::string::npos?std::string_view("xyzw"):std::string_view("rgba");
    unsigned seen=0;
    for(const auto c:s){
        const auto at=set.find(c);if(at==std::string_view::npos || at>=components)return false;
        if(unique && (seen&(1U<<at)))return false;seen|=1U<<at;
    }
    return true;
}
std::string strip_dot(std::string s){if(!s.empty() && s[0]=='.')s.erase(0,1);return s;}
const GraphParameter* source_parameter(const GraphNode& n,int index){
    if(n.kind==GraphNode::Kind::Input)return index>=0 && static_cast<std::size_t>(index)<n.parameters.size()?&n.parameters[static_cast<std::size_t>(index)]:nullptr;
    if(n.kind!=GraphNode::Kind::Call)return nullptr;
    if(index==-1)return n.has_result?&n.result:nullptr;
    if(index<0 || static_cast<std::size_t>(index)>=n.parameters.size())return nullptr;
    const auto& p=n.parameters[static_cast<std::size_t>(index)];return p.out?&p:nullptr;
}
const GraphParameter* destination_parameter(const GraphNode& n,int index){
    if(n.kind==GraphNode::Kind::Input || index<0 || static_cast<std::size_t>(index)>=n.parameters.size())return nullptr;
    const auto& p=n.parameters[static_cast<std::size_t>(index)];
    return n.kind==GraphNode::Kind::Output || p.in?&p:nullptr;
}
std::string source_expression(const Graph& g,const GraphPass& pass){
    const auto& n=g.nodes[pass.src];
    std::string e=n.kind==GraphNode::Kind::Input?"__xin"+std::to_string(pass.src_index):
        pass.src_index==-1?"__xr"+std::to_string(pass.src):"__xa"+std::to_string(pass.src)+"_"+std::to_string(pass.src_index);
    if(!pass.src_swizzle.empty())e+="."+pass.src_swizzle;
    return e;
}
using TypeText=std::function<std::string(std::size_t node,const std::string& type)>;
std::string graph_body(const Graph& g,const std::function<std::string(std::size_t)>& callee,const TypeText& type_text,bool pixel,bool interpolation){
    std::string s="void main(";bool first=true;
    for(std::size_t n=0;n<g.nodes.size();++n){
        const auto& node=g.nodes[n];
        if(node.kind==GraphNode::Kind::Call)continue;
        const bool output=node.kind==GraphNode::Kind::Output;
        for(std::size_t i=0;i<node.parameters.size();++i){
            const auto& p=node.parameters[i];
            if(!first)s+=", ";first=false;
            s+=output?"out ":"in ";
            if(!output && (pixel || interpolation) && i<node.interpolation.size())s+=interpolation_text(node.interpolation[i]);
            for(const auto& m:p.modifiers)s+=m+" ";
            s+=p.type+" "+(output?"__xout":"__xin")+std::to_string(i)+" : "+node.semantics[i];
        }
    }
    s+=")\n{\n";
    const auto assign=[&](std::size_t dst,int index,const std::string& target){
        for(const auto& pass:g.passes){
            if(pass.dst!=dst || pass.dst_index!=index)continue;
            s+=target+(pass.dst_swizzle.empty()?"":"."+pass.dst_swizzle)+" = "+source_expression(g,pass)+";\n";
        }
    };
    for(std::size_t n=0;n<g.nodes.size();++n){
        const auto& node=g.nodes[n];
        if(node.kind!=GraphNode::Kind::Call)continue;
        std::string args;
        for(std::size_t i=0;i<node.parameters.size();++i){
            const auto& p=node.parameters[i];const auto name="__xa"+std::to_string(n)+"_"+std::to_string(i);
            for(const auto& m:p.modifiers)if(m=="row_major" || m=="column_major")s+=m+" ";
            s+=type_text(n,p.type)+" "+name+p.array+";\n";
            if(p.in)assign(n,static_cast<int>(i),name);
            if(i)args+=", ";args+=name;
        }
        if(node.has_result)s+=type_text(n,node.result.type)+" __xr"+std::to_string(n)+" = ";
        s+=callee(n)+"("+args+");\n";
    }
    for(std::size_t n=0;n<g.nodes.size();++n)if(g.nodes[n].kind==GraphNode::Kind::Output)
        for(std::size_t i=0;i<g.nodes[n].parameters.size();++i)assign(n,static_cast<int>(i),"__xout"+std::to_string(i));
    s+="}\n";
    return s;
}

// ---- 連結 ----
struct Unit {
    std::shared_ptr<const Instance> instance;const Library* library{};std::size_t module{};std::string prefix;
    NameMap values;
    std::set<std::size_t> functions,statics,bindings;
    std::map<std::string,std::size_t,std::less<>> externs; // 只有原型的函式 → 定義所在的實例
};
struct Target {std::uint32_t slot{},offset{};Space space{};};
Target resolve(const Instance& n,const Binding& b){
    Target r{b.slot,0,b.space};
    for(const auto& x:n.rebinds){
        if(x.from!=b.space)continue;
        if(b.slot+b.count<=x.src || x.src+x.count<=b.slot)continue;
        if(b.slot<x.src || b.slot+b.count>x.src+x.count)fail("重新繫結只涵蓋 "+b.name+" 的部分槽位");
        r={x.dst+(b.slot-x.src),x.offset,x.to};
    }
    return r;
}
std::string uav_type(const std::string& type){
    static const std::array<std::pair<std::string_view,std::string_view>,8> table{{
        {"texture1d","RWTexture1D"},{"texture1darray","RWTexture1DArray"},{"texture2d","RWTexture2D"},{"texture2darray","RWTexture2DArray"},
        {"texture3d","RWTexture3D"},{"buffer","RWBuffer"},{"structuredbuffer","RWStructuredBuffer"},{"byteaddressbuffer","RWByteAddressBuffer"}}};
    const auto key=lower(type);
    for(const auto& [from,to]:table)if(key==from)return std::string(to);
    fail("此資源型別不能改以 UAV 繫結："+type);
}
Tokens strip_modifiers(const Tokens& modifiers,std::initializer_list<std::string_view> drop){
    Tokens out;for(const auto& m:modifiers)if(std::find(drop.begin(),drop.end(),m)==drop.end())out.push_back(m);return out;
}
struct Placement {std::size_t unit{},binding{};std::uint32_t offset{},size{};std::vector<Placed> members;};

GraphicsCompilation link_impl(const LinkRequest& r){
    need(r.entry && (r.entry->library || r.entry->graph),"缺少進入點模組實例");
    std::vector<Unit> units;
    const auto add=[&](const std::shared_ptr<const Instance>& n)->std::size_t{
        for(std::size_t i=0;i<units.size();++i)if(units[i].instance==n)return i;
        Unit u;u.instance=n;u.library=n->library.get();u.prefix="__xi"+std::to_string(units.size())+"_";units.push_back(std::move(u));return units.size()-1;
    };
    for(const auto& lib:r.libraries){need(lib && lib->library,"UseLibrary 只接受由函式庫模組建立的實例");(void)add(lib);}
    const auto entry=add(r.entry);
    std::vector<const Library*> modules;
    for(auto& u:units)if(u.library){
        auto at=std::find(modules.begin(),modules.end(),u.library);
        if(at==modules.end()){modules.push_back(u.library);at=modules.end()-1;}
        u.module=static_cast<std::size_t>(at-modules.begin());
    }
    std::vector<NameMap> types(modules.size());
    for(std::size_t m=0;m<modules.size();++m){
        for(const auto& [name,index]:modules[m]->structs){(void)index;types[m][name]="__xm"+std::to_string(m)+"_"+name;}
        for(const auto& [name,index]:modules[m]->typedefs){(void)index;types[m][name]="__xm"+std::to_string(m)+"_"+name;}
    }

    // 可到達性
    std::deque<std::pair<std::size_t,std::string>> work;
    std::map<std::size_t,std::size_t> call_targets; // 圖節點 → 實例
    const Graph* graph=r.entry->library?nullptr:r.entry->graph.get();
    const auto exported_definition=[](const Library& l,std::string_view name){
        const auto found=l.symbols.find(name);if(found==l.symbols.end())return false;
        for(const auto& s:found->second)if(s.kind==0 && l.items[s.index].exported && l.items[s.index].defined)return true;
        return false;
    };
    if(graph){
        need(r.entry_name=="main","函式連結圖的進入點名稱必須是 main");
        for(std::size_t n=0;n<graph->nodes.size();++n){
            const auto& node=graph->nodes[n];if(node.kind!=GraphNode::Kind::Call)continue;
            std::optional<std::size_t> found;
            for(std::size_t u=0;u<units.size() && !found;++u)
                if(units[u].library && units[u].instance->name_space==node.name_space && exported_definition(*units[u].library,node.function))found=u;
            if(!found)fail("找不到命名空間「"+node.name_space+"」中的函式 "+node.function+"（需以 UseLibrary 加入定義它的函式庫實例）");
            {
                const auto& l=*units[*found].library;bool match=false;
                for(const auto& s:l.symbols.at(node.function))
                    if(s.kind==0 && l.items[s.index].exported && l.items[s.index].defined && function_key(l,l.items[s.index])==node.signature)match=true;
                if(!match)fail("函式 "+node.function+" 的原型與函式庫中的定義不符");
            }
            call_targets[n]=*found;work.emplace_back(*found,node.function);
        }
    }else{
        const auto& l=*units[entry].library;const auto found=l.symbols.find(r.entry_name);
        bool defined=false;if(found!=l.symbols.end())for(const auto& s:found->second)defined|=s.kind==0 && l.items[s.index].defined;
        if(!defined)fail("進入點模組實例沒有函式 "+r.entry_name);
        work.emplace_back(entry,r.entry_name);
    }
    std::set<std::pair<std::size_t,std::string>> visited;
    while(!work.empty()){
        auto [u,name]=work.front();work.pop_front();
        if(!visited.emplace(u,name).second)continue;
        auto& unit=units[u];const auto& l=*unit.library;
        const auto found=l.symbols.find(name);if(found==l.symbols.end())continue;
        const auto scan=[&](const Tokens& t,std::size_t b,std::size_t e,const std::set<std::string,std::less<>>& params){
            walk(l,t,b,e,params,[&](std::size_t i,Use use){if(use==Use::Free)work.emplace_back(u,t[i]);});
        };
        bool function=false,defined=false;
        for(const auto& s:found->second){
            if(s.kind==0){
                function=true;const auto& item=l.items[s.index];defined|=item.defined;
                if(!unit.functions.insert(s.index).second)continue;
                scan(item.attributes,0,item.attributes.size(),{});
                for(const auto& p:item.params){scan(p.init,0,p.init.size(),{});for(const auto& d:p.dims){const auto t=hlsl_linkage::tokenize(d);scan(t,0,t.size(),{});}}
                if(item.defined){
                    std::set<std::string,std::less<>> params;for(const auto& p:item.params)params.insert(p.name);
                    scan(l.tokens,item.body,item.body_end+1,params);
                }
            }else if(s.kind==1){
                if(!unit.statics.insert(s.index).second)continue;
                for(const auto& x:l.items[s.index].decl.names){
                    scan(x.init,0,x.init.size(),{});scan(x.state,0,x.state.size(),{});
                    for(const auto& d:x.dims){const auto t=hlsl_linkage::tokenize(d);scan(t,0,t.size(),{});}
                }
            }else unit.bindings.insert(s.index);
        }
        if(function && !defined && !unit.externs.contains(name)){
            // 呼叫端各原型的簽章都要在同一個實例找到匯出且有定義、簽章相同的多載。
            std::vector<std::string> wanted;
            for(const auto& sym:found->second)if(sym.kind==0)wanted.push_back(function_key(l,l.items[sym.index]));
            std::optional<std::size_t> target;
            for(std::size_t j=0;j<units.size() && !target;++j){
                if(j==u || !units[j].library)continue;
                const auto& other=*units[j].library;const auto defs=other.symbols.find(name);
                if(defs==other.symbols.end())continue;
                bool all=!wanted.empty();
                for(const auto& key:wanted){
                    bool match=false;
                    for(const auto& sym:defs->second)
                        if(sym.kind==0 && other.items[sym.index].exported && other.items[sym.index].defined && function_key(other,other.items[sym.index])==key)match=true;
                    all=all && match;
                }
                if(all)target=j;
            }
            if(!target)fail("函式 "+name+" 只有原型，沒有任何函式庫實例提供簽章相同的匯出定義");
            unit.externs.emplace(name,*target);work.emplace_back(*target,name);
        }
    }

    // 常數緩衝區規劃
    std::map<std::uint32_t,std::vector<Placement>> slots;
    std::vector<std::pair<std::size_t,std::size_t>> direct_tbuffers;
    for(std::size_t u=0;u<units.size();++u){
        if(!units[u].library)continue;
        for(const auto k:units[u].bindings){
            const auto& b=units[u].library->bindings[k];
            if(b.space!=Space::CBuffer)continue;
            const auto target=resolve(*units[u].instance,b);
            slots[target.slot].push_back({u,k,target.offset,0,{}});
        }
    }
    const bool vertex=r.target.starts_with("vs_");
    if(!r.clip_planes.empty())need(vertex,"AddClipPlaneFromCBuffer 只適用於頂點著色器目標");
    std::set<std::uint32_t> merged;
    for(auto& [slot,list]:slots){
        if(list.size()>1 || list[0].offset)merged.insert(slot);
        if(merged.contains(slot) || std::any_of(r.clip_planes.begin(),r.clip_planes.end(),[&](const auto& p){return p.first==slot;}))
            for(auto& p:list){p.members=layout(*units[p.unit].library,units[p.unit].library->bindings[p.binding]);p.size=buffer_size(p.members);}
    }
    // 裁切平面：先找出涵蓋位置的成員；沒有成員時在該槽加入 float4（槽位因此改為合併）。
    struct PlaneSource {std::size_t unit{};std::string member,index;bool transpose{};};
    std::vector<std::optional<PlaneSource>> plane_sources;std::vector<std::string> planes;
    std::map<std::uint32_t,std::uint32_t> standalone;std::map<std::uint32_t,std::set<std::uint32_t>> extra;
    for(const auto& [slot,entry_index]:r.clip_planes){
        const auto at=entry_index*16;std::optional<PlaneSource> source;
        const auto found=slots.find(slot);
        if(found==slots.end()){standalone[slot]=std::max(standalone[slot],entry_index+1);plane_sources.push_back(source);continue;}
        for(const auto& p:found->second)for(const auto& m:p.members){
            const auto begin=p.offset+m.offset;if(at<begin || at>=begin+m.size)continue;
            const auto rel=at-begin;const auto& shape=m.shape;
            const bool float_base=shape.structure==npos && shape.scalar.base=="float";
            const bool float4=float_base && !shape.scalar.matrix && shape.scalar.vector && shape.scalar.cols==4;
            if(float4 && !shape.array && rel==0)source=PlaneSource{p.unit,m.name,{},false};
            else if(float4 && shape.array && shape.dimensions==1 && rel%16==0)source=PlaneSource{p.unit,m.name,std::to_string(rel/16),false};
            else if(float_base && shape.scalar.matrix && !shape.array && rel%16==0 && m.row_major && shape.scalar.cols==4)source=PlaneSource{p.unit,m.name,std::to_string(rel/16),false};
            else if(float_base && shape.scalar.matrix && !shape.array && rel%16==0 && !m.row_major && shape.scalar.rows==4)source=PlaneSource{p.unit,m.name,std::to_string(rel/16),true};
            else fail("常數緩衝區 b"+std::to_string(slot)+" 第 "+std::to_string(entry_index)+" 項不是 float4，無法當作裁切平面");
        }
        if(!source){merged.insert(slot);extra[slot].insert(entry_index);}
        plane_sources.push_back(source);
    }
    // 成員名稱（合併槽位的成員經由 struct 變數存取）
    for(std::size_t u=0;u<units.size();++u){
        auto& unit=units[u];if(!unit.library)continue;const auto& l=*unit.library;
        for(const auto& item:l.items){
            if(item.kind==Item::Kind::Function)unit.values[item.name]=unit.prefix+item.name;
            else if(item.kind==Item::Kind::Variable && (contains(item.decl.modifiers,"static") || contains(item.decl.modifiers,"groupshared")))
                for(const auto& x:item.decl.names)unit.values[x.name]=unit.prefix+x.name;
        }
        for(std::size_t k=0;k<l.bindings.size();++k){
            const auto& b=l.bindings[k];
            if(b.space!=Space::CBuffer && !b.globals && l.items[b.item].kind==Item::Kind::Variable){unit.values[b.name]=unit.prefix+b.name;continue;}
            bool in_merged=false;
            if(b.space==Space::CBuffer)for(const auto& [slot,list]:slots)for(const auto& p:list)if(p.unit==u && p.binding==k && merged.contains(slot))in_merged=true;
            for(const auto& [d,x]:members_of(l,b)){
                (void)d;
                if(in_merged)need(!explicit_member(*x),"合併常數緩衝區時不支援 packoffset 或 register(c#)");
                unit.values[x->name]=in_merged?unit.prefix+"cbv"+std::to_string(k)+"."+x->name:unit.prefix+x->name;
            }
        }
    }
    for(auto& unit:units)for(const auto& [name,target]:unit.externs)unit.values[name]=units[target].values.at(name);
    for(std::size_t i=0;i<r.clip_planes.size();++i){
        const auto [slot,entry_index]=r.clip_planes[i];
        const auto& source=plane_sources[i];
        if(!source){
            planes.push_back(standalone.contains(slot)?"__xclip_b"+std::to_string(slot)+"_c["+std::to_string(entry_index)+"]":"__xclip_b"+std::to_string(slot)+"_"+std::to_string(entry_index));
            continue;
        }
        const auto name=units[source->unit].values.at(source->member);
        planes.push_back(source->index.empty()?name:source->transpose?"transpose("+name+")["+source->index+"]":name+"["+source->index+"]");
    }
    for(const auto slot:merged){
        const auto& list=slots[slot];
        std::vector<std::pair<std::uint32_t,std::uint32_t>> ranges;
        for(const auto& p:list)ranges.emplace_back(p.offset,p.offset+std::max(p.size,1U));
        if(const auto found=extra.find(slot);found!=extra.end())for(const auto e:found->second)ranges.emplace_back(e*16,e*16+16);
        std::sort(ranges.begin(),ranges.end());
        for(std::size_t i=1;i<ranges.size();++i)need(ranges[i].first>=ranges[i-1].second,"重新繫結到同一常數緩衝區槽的資料互相重疊");
        need(ranges.empty() || ranges.back().second<=65536,"常數緩衝區超過 64 KiB");
    }

    // 產生原始碼
    std::string s;
    for(std::size_t m=0;m<modules.size();++m){
        const auto& l=*modules[m];const Names names{&types[m],nullptr};
        for(const auto& item:l.items){
            if(item.kind==Item::Kind::Struct){
                s+="struct "+types[m].at(item.name)+"\n{\n";
                for(const auto& d:item.members)for(const auto& x:d.names){
                    s+=spaced(d.modifiers)+" "+packing_text(l,d)+mapped(l,d.type,names)+x.name+" "+dims_text(l,x.dims,names);
                    if(!x.semantic.empty())s+=": "+x.semantic;
                    s+=";\n";
                }
                s+="};\n";
            }else if(item.kind==Item::Kind::Typedef){
                const auto& x=item.decl.names[0];
                s+="typedef "+spaced(item.decl.modifiers)+" "+packing_text(l,item.decl)+mapped(l,template_packing(item.decl.type,item.decl.row_major),names)+types[m].at(item.name)+" "+dims_text(l,x.dims,names)+";\n";
            }
        }
    }
    const auto member_lines=[&](const Unit& unit,const Binding& b,bool renamed,bool keep_offsets){
        std::string text;const auto& l=*unit.library;const Names names{&types[unit.module],nullptr};
        for(const auto& [d,x]:members_of(l,b)){
            const auto mods=b.globals?strip_modifiers(d->modifiers,{"uniform","const","extern","static","shared","volatile"}):d->modifiers;
            text+=spaced(mods)+" "+packing_text(l,*d)+mapped(l,d->type,names)+(renamed?unit.prefix+x->name:x->name)+" "+dims_text(l,x->dims,names);
            if(keep_offsets){
                if(!x->packoffset.empty())text+=": packoffset("+x->packoffset+")";
                else if(!x->reg.empty())text+=": packoffset("+x->reg+")";
            }
            text+=";\n";
        }
        return text;
    };
    for(const auto& [slot,list]:slots){
        if(!merged.contains(slot)){
            const auto& p=list[0];const auto& unit=units[p.unit];const auto& b=unit.library->bindings[p.binding];
            s+="cbuffer "+unit.prefix+"cb"+std::to_string(p.binding)+" : register(b"+std::to_string(slot)+")\n{\n"+member_lines(unit,b,true,true)+"};\n";
            continue;
        }
        for(const auto& p:list){
            const auto& unit=units[p.unit];const auto& b=unit.library->bindings[p.binding];
            s+="struct "+unit.prefix+"cbs"+std::to_string(p.binding)+"\n{\n"+member_lines(unit,b,false,false)+"};\n";
        }
        s+="cbuffer __xlink_b"+std::to_string(slot)+" : register(b"+std::to_string(slot)+")\n{\n";
        for(const auto& p:list){
            const auto& unit=units[p.unit];
            s+=unit.prefix+"cbs"+std::to_string(p.binding)+" "+unit.prefix+"cbv"+std::to_string(p.binding)+" : packoffset(c"+std::to_string(p.offset/16)+");\n";
        }
        if(const auto found=extra.find(slot);found!=extra.end())
            for(const auto e:found->second)s+="float4 __xclip_b"+std::to_string(slot)+"_"+std::to_string(e)+" : packoffset(c"+std::to_string(e)+");\n";
        s+="};\n";
    }
    for(const auto& [slot,count]:standalone)
        s+="cbuffer __xclip_cb"+std::to_string(slot)+" : register(b"+std::to_string(slot)+")\n{\nfloat4 __xclip_b"+std::to_string(slot)+"_c["+std::to_string(count)+"];\n};\n";
    for(std::size_t u=0;u<units.size();++u){
        const auto& unit=units[u];if(!unit.library)continue;
        const auto& l=*unit.library;const Names names{&types[unit.module],&unit.values};
        for(const auto k:unit.bindings){
            const auto& b=l.bindings[k];if(b.space==Space::CBuffer)continue;
            const auto target=resolve(*unit.instance,b);
            const auto reg=std::string(1,slot_letter[space_index(target.space)])+std::to_string(target.slot);
            const auto& item=l.items[b.item];
            if(item.kind==Item::Kind::CBuffer){
                need(target.space==Space::Resource,"tbuffer 不能改以 UAV 繫結");
                s+="tbuffer "+unit.prefix+"tb"+std::to_string(k)+" : register("+reg+")\n{\n"+member_lines(unit,b,true,true)+"};\n";
                continue;
            }
            const auto& x=item.decl.names[b.declarator];
            auto type=item.decl.type;auto dims=x.dims;
            if(target.space!=b.space){
                need(b.space==Space::Resource && target.space==Space::Uav,"重新繫結的資源種類不合法");
                std::vector<std::string> typedef_dims;type=resolve_type(l,type,&typedef_dims);
                dims.insert(dims.end(),typedef_dims.begin(),typedef_dims.end());
                type[0]=uav_type(type[0]);
            }
            const bool direct_template=!(type.size()==1 && l.typedefs.contains(type[0]));
            const auto shown=direct_template?template_packing(type,item.decl.row_major):type;
            s+=spaced(strip_modifiers(item.decl.modifiers,{"uniform","extern","const"}))+" "+mapped(l,shown,names)+unit.prefix+x.name+" "+dims_text(l,dims,names)+": register("+reg+");\n";
        }
        for(const auto n:unit.statics){
            const auto& item=l.items[n];
            for(const auto& x:item.decl.names){
                s+=spaced(item.decl.modifiers)+" "+mapped(l,item.decl.type,names)+unit.prefix+x.name+" "+dims_text(l,x.dims,names);
                if(!x.semantic.empty())s+=": "+x.semantic+" ";
                if(!x.init.empty())s+="= "+mapped(l,x.init,names);
                if(!x.state.empty())s+=mapped(l,x.state,names);
                s+=";\n";
            }
        }
    }
    // 外部函式原型（定義可能在後面的實例）。這個原型是 vkd3d 看到的第一個宣告，預設引數以它為準，
    // 所以每個參數的預設值須同時滿足：定義所在函式庫第一個同簽章宣告的預設值（實例內部的呼叫依賴它），
    // 以及各呼叫端原型的預設值。來源相同（同一模組、同一段 token）或可折算成相同整數者視為相同；不一致即無法連結。
    struct DefaultValue {std::size_t module{};std::string raw,text;std::optional<std::int64_t> value;};
    const auto same_default=[](const DefaultValue& x,const DefaultValue& y){
        if(x.module==y.module && x.raw==y.raw)return true;
        if(x.value && y.value)return *x.value==*y.value;
        return x.text==y.text;
    };
    struct Prototype {std::size_t target{},index{};std::vector<std::optional<DefaultValue>> defaults;};
    std::map<std::pair<std::size_t,std::size_t>,Prototype> prototypes;
    std::vector<std::pair<std::size_t,std::size_t>> prototype_order;
    const auto merge_default=[&](std::optional<DefaultValue>& slot,DefaultValue value,const std::string& name){
        if(!slot){slot=std::move(value);return;}
        if(!same_default(*slot,value))fail("函式 "+name+" 在不同函式庫實例的原型有不同的預設引數，無法連結");
    };
    const auto default_of=[&](const Library& l,std::size_t module,const Names& n,const Tokens& init)->DefaultValue{
        return {module,concat(init,0,init.size()),mapped(l,init,n),const_value(init,l.constants)};
    };
    for(const auto& unit:units)for(const auto& [name,target]:unit.externs){
        const auto& t=units[target];const auto& l=*t.library;const Names target_names{&types[t.module],&t.values};
        const auto& cl=*unit.library;const Names caller_names{&types[unit.module],&unit.values};
        for(const auto& s2:l.symbols.at(name))if(s2.kind==0 && l.items[s2.index].defined){
            const auto& item=l.items[s2.index];
            const auto key=function_key(l,item);
            const std::pair<std::size_t,std::size_t> id{target,s2.index};
            auto [slot,inserted]=prototypes.try_emplace(id);
            if(inserted){
                slot->second.target=target;slot->second.index=s2.index;slot->second.defaults.resize(item.params.size());
                prototype_order.push_back(id);
                // 定義所在函式庫的第一個同簽章宣告（可能是前置原型或定義本身）。
                const Item* first=nullptr;
                for(const auto& d:l.symbols.at(name))if(d.kind==0 && function_key(l,l.items[d.index])==key){first=&l.items[d.index];break;}
                if(first)for(std::size_t i=0;i<first->params.size() && i<item.params.size();++i)
                    if(!first->params[i].init.empty())merge_default(slot->second.defaults[i],default_of(l,t.module,target_names,first->params[i].init),name);
            }
            if(const auto found=cl.symbols.find(name);found!=cl.symbols.end())
                for(const auto& c:found->second){
                    if(c.kind!=0 || cl.items[c.index].defined || function_key(cl,cl.items[c.index])!=key)continue;
                    const auto& caller=cl.items[c.index];
                    for(std::size_t i=0;i<caller.params.size() && i<item.params.size();++i)
                        if(!caller.params[i].init.empty())merge_default(slot->second.defaults[i],default_of(cl,unit.module,caller_names,caller.params[i].init),name);
                }
        }
    }
    for(const auto& id:prototype_order){
        const auto& proto=prototypes.at(id);const auto& t=units[proto.target];const auto& l=*t.library;const Names names{&types[t.module],nullptr};
        const auto& item=l.items[proto.index];
        // 預設引數只能出現在參數列尾端：有預設值的參數之後若有參數沒有預設值，vkd3d 會拒絕。
        bool seen=false;
        for(std::size_t i=0;i<proto.defaults.size();++i){
            if(proto.defaults[i])seen=true;
            else if(seen)fail("函式 "+item.name+" 的預設引數不在參數列尾端，無法連結");
        }
        std::string params;
        for(std::size_t i=0;i<item.params.size();++i){
            const auto& p=item.params[i];if(i)params+=", ";
            for(const auto& m:p.modifiers)params+=m+" ";
            params+=mapped(l,p.type,names)+p.name+" "+dims_text(l,p.dims,names);
            if(!p.semantic.empty())params+=": "+p.semantic+" ";
            if(proto.defaults[i])params+="= "+(proto.defaults[i]->value?std::to_string(*proto.defaults[i]->value):proto.defaults[i]->text);
        }
        s+=spaced(item.modifiers)+" "+mapped(l,item.type,names)+t.values.at(item.name)+"("+params+")";
        if(!item.semantic.empty())s+=" : "+item.semantic;
        s+=";\n";
    }
    for(const auto& unit:units){
        if(!unit.library)continue;
        const auto& l=*unit.library;const Names names{&types[unit.module],&unit.values};
        for(const auto n:unit.functions){
            const auto& item=l.items[n];
            if(!item.defined && unit.externs.contains(item.name))continue;
            emit(s,l,item.attributes,names);
            s+=spaced(item.modifiers)+" "+mapped(l,item.type,names)+unit.values.at(item.name)+"("+params_text(l,item.params,names,true)+")";
            if(!item.semantic.empty())s+=" : "+item.semantic;
            if(!item.defined){s+=";\n";continue;}
            s+="\n";
            std::set<std::string,std::less<>> params;for(const auto& p:item.params)params.insert(p.name);
            emit(s,l,l.tokens,item.body,item.body_end+1,names,params);
        }
    }
    std::string entry_symbol;
    struct WrapperParam {std::string text;std::string semantic;bool out{};Tokens type;const Library* library{};};
    std::vector<WrapperParam> wparams;std::string wret="void",wret_semantic;Tokens wret_type;const Library* wlib=nullptr;
    if(graph){
        const auto callee=[&](std::size_t n){return units[call_targets.at(n)].values.at(graph->nodes[n].function);};
        const TypeText type_text=[&](std::size_t n,const std::string& type){
            const auto& unit=units[call_targets.at(n)];const auto tokens=hlsl_linkage::tokenize(type);
            return mapped(*unit.library,tokens,Names{&types[unit.module],nullptr});
        };
        s+=graph_body(*graph,callee,type_text,r.target.starts_with("ps_"),false);
        entry_symbol="main";
        for(const auto& node:graph->nodes){
            if(node.kind==GraphNode::Kind::Call)continue;
            for(std::size_t i=0;i<node.parameters.size();++i){
                const auto& p=node.parameters[i];const bool out=node.kind==GraphNode::Kind::Output;
                std::string mods;for(const auto& m:p.modifiers)mods+=m+" ";
                wparams.push_back({(out?"out ":"in ")+mods+p.type,node.semantics[i],out,{},nullptr});
            }
        }
    }else{
        const auto& unit=units[entry];const auto& l=*unit.library;
        entry_symbol=unit.values.at(r.entry_name);
        if(!planes.empty()){
            const Item* item=nullptr;
            for(const auto& sym:l.symbols.at(r.entry_name))if(sym.kind==0 && l.items[sym.index].defined){need(!item,"進入點函式有多個多載，無法加入裁切平面");item=&l.items[sym.index];}
            const Names names{&types[unit.module],nullptr};
            for(const auto& p:item->params)wparams.push_back({spaced(p.modifiers)+" "+mapped(l,p.type,names)+" @"+dims_text(l,p.dims,names),p.semantic,p.out,p.type,&l});
            wret=mapped(l,item->type,names);while(!wret.empty() && wret.back()==' ')wret.pop_back();wret_semantic=item->semantic;wret_type=item->type;wlib=&l;
        }
    }
    if(!planes.empty()){
        need(planes.size()<=8,"裁切平面最多 8 個");
        std::string position;
        const auto struct_member=[](const Library* l,const Tokens& type)->std::string{
            if(!l || type.size()!=1 || !l->structs.contains(type[0]))return {};
            for(const auto& d:l->items[l->structs.find(type[0])->second].members)
                for(const auto& x:d.names)if(same_text(x.semantic,"SV_Position"))return x.name;
            return {};
        };
        if(same_text(wret_semantic,"SV_Position"))position="__xret";
        else if(const auto m=struct_member(wlib,wret_type);!m.empty())position="__xret."+m;
        for(std::size_t i=0;i<wparams.size() && position.empty();++i){
            if(!wparams[i].out)continue;
            if(same_text(wparams[i].semantic,"SV_Position"))position="__xw"+std::to_string(i);
            else if(const auto m=struct_member(wparams[i].library,wparams[i].type);!m.empty())position="__xw"+std::to_string(i)+"."+m;
        }
        need(!position.empty(),"進入點沒有 SV_Position 輸出，無法加入裁切平面");
        std::string params,args;
        for(std::size_t i=0;i<wparams.size();++i){
            auto text=wparams[i].text;const auto name="__xw"+std::to_string(i);
            if(const auto at=text.find(" @");at!=std::string::npos)text.replace(at,2," "+name);else text+=" "+name;
            if(i){params+=", ";args+=", ";}
            params+=text+(wparams[i].semantic.empty()?"":" : "+wparams[i].semantic);args+=name;
        }
        const auto first=std::min<std::size_t>(planes.size(),4),second=planes.size()-first;
        if(!params.empty())params+=", ";
        params+="out float"+std::to_string(first)+" __xclip0 : SV_ClipDistance0";
        if(second)params+=", out float"+std::to_string(second)+" __xclip1 : SV_ClipDistance1";
        s+=wret+" __xlink_clip("+params+")"+(wret_semantic.empty()?"":" : "+wret_semantic)+"\n{\n";
        s+=(wret=="void"?std::string():wret+" __xret = ")+entry_symbol+"("+args+");\n";
        for(std::size_t i=0;i<planes.size();++i)
            s+=std::string(i<4?"__xclip0.":"__xclip1.")+"xyzw"[i%4]+" = dot("+position+", "+planes[i]+");\n";
        if(wret!="void")s+="return __xret;\n";
        s+="}\n";
        entry_symbol="__xlink_clip";
    }
    std::uint32_t flags=0;
    if(units[entry].library)flags=units[entry].library->flags;else for(const auto& u:units)if(u.library){flags=u.library->flags;break;}
    // 診斷：X64ARM_DUMP_DXBC=<目錄> 保存連結產生的 HLSL。
    if(const char* folder=std::getenv("X64ARM_DUMP_DXBC");folder && *folder){
        std::error_code ignored;std::filesystem::create_directories(folder,ignored);
        std::ofstream(std::filesystem::path(folder)/("linked-"+std::to_string(std::hash<std::string>{}(s))+"-"+r.target+".hlsl"))<<s;
    }
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(s.data()),s.size());
    return graphics_compile_hlsl_includes(bytes,"linked shader",entry_symbol,r.target,{},flags,{});
}
}

bool is_library_profile(std::string_view p){
    static constexpr std::array<std::string_view,9> profiles{"lib_5_0","lib_4_1","lib_4_0","lib_4_0_level_9_1","lib_4_0_level_9_3",
        "lib_4_0_level_9_1_vs_only","lib_4_0_level_9_1_ps_only","lib_4_0_level_9_3_vs_only","lib_4_0_level_9_3_ps_only"};
    return std::find(profiles.begin(),profiles.end(),p)!=profiles.end();
}

GraphicsCompilation compile_library(std::span<const std::uint8_t> source,const std::string& name,const std::string& profile,
    const std::vector<std::pair<std::string,std::string>>& macros,std::uint32_t flags,const HlslIncludeLoader& loader){
    auto pre=graphics_preprocess_shader(source,name,macros,loader);
    if(pre.bytecode.empty())return pre;
    std::string text(pre.bytecode.begin(),pre.bytecode.end());
    while(!text.empty() && text.back()=='\0')text.pop_back();
    GraphicsCompilation result;result.messages=pre.messages;
    std::shared_ptr<Library> library;
    try{library=make_library(profile,text,flags);}
    catch(const std::invalid_argument& error){result.messages+=name+": "+error.what()+"\n";return result;}
    // 移除 export 關鍵字（保留位置與行號），再以各階段驗證。
    std::string check=text;
    for(std::size_t i=0;i<check.size();){
        const auto c=static_cast<unsigned char>(check[i]);
        if(check[i]=='"'){++i;while(i<check.size() && check[i]!='"'){if(check[i]=='\\')++i;++i;}++i;continue;}
        if(std::isalpha(c) || c=='_'){
            auto j=i;while(j<check.size() && (std::isalnum(static_cast<unsigned char>(check[j])) || check[j]=='_'))++j;
            if(std::string_view(check).substr(i,j-i)=="export")check.replace(i,6,6,' ');
            i=j;continue;
        }
        ++i;
    }
    auto rest=profile.substr(4);
    const bool vs_only=rest.ends_with("_vs_only"),ps_only=rest.ends_with("_ps_only");
    if(vs_only || ps_only)rest.resize(rest.size()-8);
    std::vector<std::pair<std::string,std::string>> stages;
    if(!vs_only)stages.emplace_back("ps_"+rest,"\nfloat4 __xlib_validate() : SV_Target { return 0; }\n");
    if(!ps_only)stages.emplace_back("vs_"+rest,"\nfloat4 __xlib_validate() : SV_Position { return 0; }\n");
    if(!vs_only && !ps_only && rest.find("level")==std::string::npos)stages.emplace_back("cs_"+rest,"\n[numthreads(1,1,1)] void __xlib_validate() {}\n");
    std::string first_messages;bool valid=false;
    for(const auto& [stage,entry]:stages){
        const auto candidate=check+entry;
        const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(candidate.data()),candidate.size());
        const auto compiled=graphics_compile_hlsl_includes(bytes,name,"__xlib_validate",stage,{},flags,{});
        if(!compiled.bytecode.empty()){result.messages+=compiled.messages;valid=true;break;}
        if(first_messages.empty())first_messages=compiled.messages.empty()?name+": 函式庫驗證失敗\n":compiled.messages;
    }
    if(!valid){result.messages+=first_messages;return result;}
    std::vector<std::uint8_t> data;
    const auto word=[&](std::uint32_t v){for(unsigned i=0;i<4;++i)data.push_back(static_cast<std::uint8_t>(v>>(8*i)));};
    const auto string=[&](const std::string& v){word(static_cast<std::uint32_t>(v.size()));data.insert(data.end(),v.begin(),v.end());};
    if(text.size()>64U*1024U*1024U){result.messages+=name+": 函式庫原始碼過大\n";return result;}
    word(1);word(flags);string(profile);string(text);
    vkd3d_shader_dxbc_section_desc section{tag,{data.data(),data.size()}};vkd3d_shader_code output{};
    if(vkd3d_shader_serialize_dxbc(1,&section,&output,nullptr)<0){result.messages+=name+": 無法產生函式庫容器\n";return result;}
    const auto* bytes=static_cast<const std::uint8_t*>(output.code);result.bytecode.assign(bytes,bytes+output.size);
    vkd3d_shader_free_shader_code(&output);
    return result;
}

std::shared_ptr<const Library> load(std::span<const std::uint8_t> container){
    const auto data=graphics_dxbc_section(container,tag);
    if(!data)fail("不是本引擎產生的 HLSL 函式庫（缺少 XLIB 區塊）");
    std::size_t cursor=0;
    const auto word=[&]{need(data->size()-cursor>=4 && cursor<=data->size(),"函式庫容器截斷");std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t{(*data)[cursor++]}<<(8*i);return v;};
    const auto string=[&]{const auto size=word();need(size<=data->size()-cursor,"函式庫容器截斷");std::string v(reinterpret_cast<const char*>(data->data()+cursor),size);cursor+=size;return v;};
    need(word()==1,"函式庫容器版本不符");
    const auto flags=word();auto target=string();auto source=string();
    need(cursor==data->size(),"函式庫容器含多餘資料");
    need(is_library_profile(target),"函式庫容器的目標不合法");
    return make_library(std::move(target),std::move(source),flags);
}

std::uint32_t bind(Instance& n,Space from,Space to,std::uint32_t src,std::uint32_t dst,std::uint32_t count,std::uint32_t offset){
    if(from==Space::CBuffer){count=1;if(offset%16 || offset>=65536)return e_fail;}
    else if(offset)return e_fail;
    const auto fl=slot_limit[space_index(from)],tl=slot_limit[space_index(to)];
    if(!count || src>=fl || count>fl-src || dst>=tl || count>tl-dst)return e_fail;
    if(!n.library)return s_false;
    bool found=false;
    for(const auto& b:n.library->bindings)if(b.space==from && b.slot<src+count && src<b.slot+b.count){
        if(b.slot<src || b.slot+b.count>src+count)return e_fail; // 只涵蓋資源陣列的一部分
        found=true;
    }
    if(!found)return s_false;
    if(n.rebinds.size()>=4096)return e_fail;
    n.rebinds.push_back({from,to,src,dst,count,offset});
    return 0;
}
std::uint32_t bind_name(Instance& n,Space from,Space to,std::string_view name,std::uint32_t dst,std::uint32_t count,std::uint32_t offset){
    if(!n.library)return s_false;
    for(const auto& b:n.library->bindings)if(b.space==from && b.name==name)return bind(n,from,to,b.slot,dst,from==Space::CBuffer?1:count,offset);
    return s_false;
}

std::string graph_signature(Graph& g,bool output,const std::vector<SignatureEntry>& entries,std::size_t& node){
    if(output && g.has_output)return "輸出簽章已設定";
    if(!output && g.has_input)return "輸入簽章已設定";
    if(!output && !g.nodes.empty())return "輸入簽章必須在其他節點之前設定";
    if(entries.size()>64)return "簽章項目過多";
    GraphNode n;n.kind=output?GraphNode::Kind::Output:GraphNode::Kind::Input;
    for(const auto& e:entries){
        GraphParameter p;
        if(const auto error=signature_type(e,p))return *error;
        if(!semantic_name(e.semantic))return "簽章缺少合法的語意名稱";
        if(e.flags&~3U)return "簽章旗標不合法";
        if(e.interpolation>7)return "內插模式不合法";
        p.in=output;p.out=!output;
        n.parameters.push_back(std::move(p));n.semantics.push_back(e.semantic);n.interpolation.push_back(e.interpolation);
    }
    node=g.nodes.size();g.nodes.push_back(std::move(n));
    (output?g.has_output:g.has_input)=true;
    return {};
}
std::string graph_call(Graph& g,std::string name_space,const std::shared_ptr<const Library>& module,const std::string& function,std::size_t& node){
    if(g.has_output)return "輸出簽章設定後不能再加入呼叫";
    if(!module)return "缺少函式原型所在的模組";
    if(g.nodes.size()>=4096)return "函式連結圖節點過多";
    const auto& l=*module;const auto found=l.symbols.find(function);
    const Item* chosen=nullptr;std::string signature;
    if(found!=l.symbols.end())for(const auto& s:found->second){
        if(s.kind!=0)continue;
        const auto& item=l.items[s.index];
        if(!item.exported)continue;
        std::string text=canonical(l,item.type,{});for(const auto& p:item.params)text+="|"+canonical(l,p.type,p.dims)+(p.out?(p.in?"&":">"):"");
        if(!chosen){chosen=&item;signature=text;}
        else if(text!=signature)return "多載函式 "+function+" 不能用於函式連結圖";
    }
    if(!chosen)return "模組沒有匯出函式 "+function;
    GraphNode n;n.kind=GraphNode::Kind::Call;n.name_space=std::move(name_space);n.function=function;n.module=module;
    try{n.signature=function_key(l,*chosen);}catch(const std::invalid_argument& error){return error.what();}
    // 參數型別展開 typedef（typedef 的陣列維度併入），陣列大小須為整數常數，讓產生的 main 不依賴原型模組的名稱。
    const auto expand=[&](const Tokens& type,const std::vector<std::string>& dims,std::string& text,std::string& array)->bool{
        std::vector<std::string> all;Tokens base;
        try{base=resolve_type(l,type,&all);}catch(const std::invalid_argument&){return false;}
        all.insert(all.begin(),dims.begin(),dims.end());
        for(const auto& d:all){if(!literal(d))return false;array+="["+d+"]";}
        text=spaced(base);return true;
    };
    for(const auto& p:chosen->params){
        GraphParameter q;q.canonical=canonical(l,p.type,p.dims);q.in=p.in;q.out=p.out;
        if(!expand(p.type,p.dims,q.type,q.array))return "函式 "+function+" 的參數陣列大小必須是整數常數";
        for(const auto& m:p.modifiers)if(m=="row_major" || m=="column_major")q.modifiers.push_back(m);
        q.components=components_of(&l,p.type,p.dims);
        n.parameters.push_back(std::move(q));
    }
    if(!(chosen->type.size()==1 && chosen->type[0]=="void")){
        n.has_result=true;n.result.canonical=canonical(l,chosen->type,{});
        std::string array;if(!expand(chosen->type,{},n.result.type,array) || !array.empty())return "函式 "+function+" 的回傳型別不合法";
        n.result.components=components_of(&l,chosen->type,{});n.result.out=true;
    }
    node=g.nodes.size();g.nodes.push_back(std::move(n));
    return {};
}
std::string graph_pass(Graph& g,const GraphPass& given){
    GraphPass pass=given;pass.src_swizzle=strip_dot(pass.src_swizzle);pass.dst_swizzle=strip_dot(pass.dst_swizzle);
    if(pass.src>=g.nodes.size() || pass.dst>=g.nodes.size())return "節點不屬於此函式連結圖";
    if(pass.src>=pass.dst)return "值只能傳給之後建立的節點";
    const auto* src=source_parameter(g.nodes[pass.src],pass.src_index);
    const auto* dst=destination_parameter(g.nodes[pass.dst],pass.dst_index);
    if(!src)return "來源參數索引不合法";
    if(!dst)return "目的參數索引不合法";
    if(pass.src_swizzle.empty() && pass.dst_swizzle.empty()){
        if(src->canonical!=dst->canonical)return "傳遞的值型別不同（"+src->type+" → "+dst->type+"）";
    }else{
        if(!src->components || !dst->components)return "只有純量與向量可以使用分量選取";
        if(scalar_base(src->canonical)!=scalar_base(dst->canonical))return "傳遞的值純量型別不同";
        if(!pass.src_swizzle.empty() && !valid_swizzle(pass.src_swizzle,src->components,false))return "來源分量選取不合法";
        if(!pass.dst_swizzle.empty() && !valid_swizzle(pass.dst_swizzle,dst->components,true))return "目的分量選取不合法";
        const auto sc=pass.src_swizzle.empty()?src->components:static_cast<unsigned>(pass.src_swizzle.size());
        const auto dc=pass.dst_swizzle.empty()?dst->components:static_cast<unsigned>(pass.dst_swizzle.size());
        if(sc!=dc)return "分量數不同";
    }
    if(g.passes.size()>=65536)return "傳值過多";
    g.passes.push_back(std::move(pass));
    return {};
}
std::string graph_validate(const Graph& g){
    if(!g.has_output)return "函式連結圖缺少輸出簽章";
    for(std::size_t n=0;n<g.nodes.size();++n){
        const auto& node=g.nodes[n];if(node.kind==GraphNode::Kind::Input)continue;
        for(std::size_t i=0;i<node.parameters.size();++i){
            const auto& p=node.parameters[i];
            if(node.kind==GraphNode::Kind::Call && !p.in)continue;
            unsigned covered=0;const unsigned all=p.components?(1U<<p.components)-1:1U;
            for(const auto& pass:g.passes){
                if(pass.dst!=n || pass.dst_index!=static_cast<int>(i))continue;
                if(pass.dst_swizzle.empty() || !p.components)covered=all;
                else{const std::string_view set=pass.dst_swizzle.find_first_of("xyzw")!=std::string::npos?"xyzw":"rgba";for(const auto c:pass.dst_swizzle)covered|=1U<<set.find(c);}
            }
            if(covered!=all)return node.kind==GraphNode::Kind::Output?"輸出簽章第 "+std::to_string(i)+" 項沒有完整的值":
                "呼叫 "+node.function+" 的第 "+std::to_string(i)+" 個參數沒有完整的值";
        }
    }
    return {};
}
std::string generate_hlsl(const Graph& g){
    std::string s;std::set<std::pair<const Library*,std::string>> declared;
    for(const auto& node:g.nodes){
        if(node.kind!=GraphNode::Kind::Call || !declared.emplace(node.module.get(),node.function).second)continue;
        s+=(node.has_result?node.result.type:"void")+" "+node.function+"(";
        for(std::size_t i=0;i<node.parameters.size();++i){
            const auto& p=node.parameters[i];if(i)s+=", ";
            s+=std::string(p.in && p.out?"inout ":p.out?"out ":"in ");
            for(const auto& m:p.modifiers)s+=m+" ";
            s+=p.type+" p"+std::to_string(i)+p.array;
        }
        s+=");\n";
    }
    const auto callee=[&](std::size_t n){return g.nodes[n].function;};
    const TypeText type_text=[](std::size_t,const std::string& type){return type;};
    return s+graph_body(g,callee,type_text,false,true);
}

GraphicsCompilation link(const LinkRequest& r){
    try{return link_impl(r);}
    catch(const std::invalid_argument& error){return {{},std::string("linker: ")+error.what()+"\n"};}
    catch(const std::out_of_range&){return {{},"linker: 內部名稱查詢失敗\n"};}
}
}
