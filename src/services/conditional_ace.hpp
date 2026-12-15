#pragma once
// 條件式 ACE（MS-DTYP 2.4.4.17）與資源屬性（2.4.4.15、2.4.10.1）的編譯、反編譯與評估。
// 只能經由 windows_sddl.hpp 引入：SDDL 的 SID 字串（sddl_sid）、數字與錯誤型別（SddlError）沿用它的定義。
// - 編譯：SDDL 條件運算式（MS-DTYP 2.5.1.1）→「artx」簽章＋後序（RPN）語彙單元，補零到 4 位元組邊界；語法錯誤丟 SddlError{1338}。
//   優先序：「!」＞關係與成員運算子＞「&&」＞「||」，同級由左至右；關鍵字與屬性前綴不分大小寫。整數常值一律以 INT64 語彙單元保存，
//   記錄正負號與進位（八、十、十六進位）以便原樣輸出；字串以 UTF-16 保存；複合值不可巢狀；屬性名稱可用 %XXXX 跳脫（前綴屬性）。
// - 反編譯：語彙單元 → SDDL 文字（每個運算以括號包住）；格式錯誤丟 SddlError{1336}。
// - 評估：三值邏輯（TRUE／FALSE／UNKNOWN，Kleene 規則）。@User.／@Device.／本機屬性取自權杖宣告，@Resource. 取自 SACL 的資源屬性 ACE；
//   查無屬性為 NULL，比較遇 NULL 或型別不相容時為 UNKNOWN。Member_of 系列由呼叫端判定 SID 是否在權杖（允許 ACE 只算已啟用群組、
//   拒絕 ACE 另含僅限拒絕群組）。無法解析的運算式評估為 UNKNOWN（允許 ACE 不套用、拒絕 ACE 套用，偏向安全）。
#include "x64arm/unicode.hpp"
#include <functional>
#include <optional>
namespace x64arm::security::conditional {
enum class Truth : std::uint8_t {False,True,Unknown};
inline constexpr std::array<std::uint8_t,4> signature{'a','r','t','x'};
inline bool is_conditional(std::span<const std::uint8_t> data){return data.size()>=4 && std::equal(signature.begin(),signature.end(),data.begin());}
// 語彙單元（MS-DTYP 2.4.4.17.4～2.4.4.17.8）。
enum Token : std::uint8_t {
    TokenInt8=0x01,TokenInt16=0x02,TokenInt32=0x03,TokenInt64=0x04,TokenString=0x10,TokenOctet=0x18,TokenComposite=0x50,TokenSid=0x51,
    TokenEqual=0x80,TokenNotEqual=0x81,TokenLess=0x82,TokenLessEqual=0x83,TokenGreater=0x84,TokenGreaterEqual=0x85,TokenContains=0x86,
    TokenExists=0x87,TokenAnyOf=0x88,TokenMemberOf=0x89,TokenDeviceMemberOf=0x8a,TokenMemberOfAny=0x8b,TokenDeviceMemberOfAny=0x8c,
    TokenNotExists=0x8d,TokenNotContains=0x8e,TokenNotAnyOf=0x8f,TokenNotMemberOf=0x90,TokenNotDeviceMemberOf=0x91,TokenNotMemberOfAny=0x92,
    TokenNotDeviceMemberOfAny=0x93,TokenAnd=0xa0,TokenOr=0xa1,TokenNot=0xa2,
    TokenLocal=0xf8,TokenUser=0xf9,TokenResource=0xfa,TokenDevice=0xfb};
inline constexpr std::pair<std::string_view,std::uint8_t> prefix_operators[]{
    {"Member_of",TokenMemberOf},{"Not_Member_of",TokenNotMemberOf},{"Member_of_Any",TokenMemberOfAny},{"Not_Member_of_Any",TokenNotMemberOfAny},
    {"Device_Member_of",TokenDeviceMemberOf},{"Not_Device_Member_of",TokenNotDeviceMemberOf},{"Device_Member_of_Any",TokenDeviceMemberOfAny},
    {"Not_Device_Member_of_Any",TokenNotDeviceMemberOfAny},{"Exists",TokenExists},{"Not_Exists",TokenNotExists}};
inline constexpr std::pair<std::string_view,std::uint8_t> infix_words[]{
    {"Contains",TokenContains},{"Not_Contains",TokenNotContains},{"Any_of",TokenAnyOf},{"Not_Any_of",TokenNotAnyOf}};
inline constexpr std::pair<std::string_view,std::uint8_t> infix_symbols[]{
    {"==",TokenEqual},{"!=",TokenNotEqual},{"<=",TokenLessEqual},{">=",TokenGreaterEqual},{"<",TokenLess},{">",TokenGreater}};
inline constexpr std::pair<std::string_view,std::uint8_t> attribute_prefixes[]{{"@User.",TokenUser},{"@Device.",TokenDevice},{"@Resource.",TokenResource}};
namespace detail {
inline void put32(Bytes& bytes,std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.push_back(static_cast<std::uint8_t>(value>>(8*i)));}
inline void patch32(Bytes& bytes,std::size_t at,std::uint32_t value){for(unsigned i=0;i<4;++i)bytes.at(at+i)=static_cast<std::uint8_t>(value>>(8*i));}
inline std::uint32_t get32(std::span<const std::uint8_t> bytes,std::size_t at){
    if(at>bytes.size() || bytes.size()-at<4)throw SddlError{1336};
    std::uint32_t value=0;for(unsigned i=0;i<4;++i)value|=std::uint32_t{bytes[at+i]}<<(8*i);return value;
}
inline std::uint64_t get64(std::span<const std::uint8_t> bytes,std::size_t at){return std::uint64_t{get32(bytes,at)}|(std::uint64_t{get32(bytes,at+4)}<<32);}
inline void put_units(Bytes& bytes,std::u16string_view text){for(const auto c:text){bytes.push_back(static_cast<std::uint8_t>(c));bytes.push_back(static_cast<std::uint8_t>(c>>8));}}
inline std::u16string get_units(std::span<const std::uint8_t> bytes,std::size_t at,std::size_t length){
    if((length&1U) || at>bytes.size() || bytes.size()-at<length)throw SddlError{1336};
    std::u16string text;text.reserve(length/2);
    for(std::size_t i=0;i<length;i+=2)text.push_back(static_cast<char16_t>(bytes[at+i]|(bytes[at+i+1]<<8)));
    return text;
}
inline bool attribute_char(char c){return (c>='A' && c<='Z') || (c>='a' && c<='z') || (c>='0' && c<='9') || c==':' || c=='.' || c=='/' || c=='_';}
// MS-DTYP 2.5.1.1 lit-char 的 ASCII 部分：前綴屬性名稱（attr-name2）可直接使用；%x0080-FFFF 另行處理。
inline bool literal_attribute_char(char c){return attribute_char(c) || std::string_view("#$'*+-;?@[\\]^`{}~").find(c)!=std::string_view::npos;}
inline int hex_digit(char c){return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:-1;}
inline char16_t fold(char16_t c){return unicode_case_unit(c,true);}
}
// SDDL 條件運算式 → 應用資料（含簽章與補齊）。domain 為網域相對 SID 別名所需的電腦帳號網域 SID。
class Compiler {
public:
    Compiler(std::string_view text,std::span<const std::uint8_t> domain):text_(text),domain_(domain){}
    Bytes run(){
        out_.assign(signature.begin(),signature.end());
        expression();space();if(at_!=text_.size())fail();
        while(out_.size()%4)out_.push_back(0);
        return std::move(out_);
    }
private:
    std::string_view text_;std::span<const std::uint8_t> domain_;std::size_t at_{};Bytes out_;unsigned depth_{};
    [[noreturn]] static void fail(){throw SddlError{1338};}
    void space(){while(at_<text_.size() && (text_[at_]==' ' || text_[at_]=='\t' || text_[at_]=='\r' || text_[at_]=='\n'))++at_;}
    bool starts(std::string_view word) const {
        if(text_.size()-at_<word.size())return false;
        for(std::size_t i=0;i<word.size();++i){
            auto a=text_[at_+i],b=word[i];if(a>='A' && a<='Z')a=static_cast<char>(a+32);if(b>='A' && b<='Z')b=static_cast<char>(b+32);
            if(a!=b)return false;
        }
        return true;
    }
    bool keyword(std::string_view word){
        if(!starts(word))return false;
        const auto end=at_+word.size();if(end<text_.size() && detail::attribute_char(text_[end]))return false;
        at_=end;return true;
    }
    bool symbol(std::string_view text){if(!text_.substr(at_).starts_with(text))return false;at_+=text.size();return true;}
    void emit(std::uint8_t token){out_.push_back(token);}
    void expression(){
        if(++depth_>128)fail();
        conjunction();
        for(;;){space();if(!symbol("||"))break;conjunction();emit(TokenOr);}
        --depth_;
    }
    void conjunction(){
        term();
        for(;;){space();if(!symbol("&&"))break;term();emit(TokenAnd);}
    }
    void term(){
        space();
        if(symbol("!")){
            // 「!」之後是括號內的運算式（MS-DTYP）；也接受連續的「!」。
            space();if(at_>=text_.size() || (text_[at_]!='(' && text_[at_]!='!'))fail();
            if(++depth_>128)fail();term();--depth_;emit(TokenNot);return;
        }
        if(symbol("(")){expression();space();if(!symbol(")"))fail();return;}
        for(const auto& [name,token]:prefix_operators)if(keyword(name)){
            space();
            if(token==TokenExists || token==TokenNotExists){if(!attribute(false))fail();}else sid_array();
            emit(token);return;
        }
        if(!attribute(false))fail();
        space();
        for(const auto& [name,token]:infix_symbols)if(symbol(name)){
            space();const bool ordered=token>=TokenLess && token<=TokenGreaterEqual;
            if(!attribute(true))value(!ordered);
            emit(token);return;
        }
        for(const auto& [name,token]:infix_words)if(keyword(name)){
            space();if(!attribute(true))value(true);
            emit(token);return;
        }
        // 單獨的屬性作為布林值。
    }
    // 屬性：@User.／@Device.／@Resource. 前綴（右運算元只能是前綴屬性），或本機屬性（第一個字元之後可含「@」）。
    bool attribute(bool right){
        std::uint8_t token=TokenLocal;bool prefixed=false;
        for(const auto& [prefix,value]:attribute_prefixes)if(starts(prefix)){at_+=prefix.size();token=value;prefixed=true;break;}
        if(!prefixed && (right || at_>=text_.size() || !detail::attribute_char(text_[at_])))return false;
        std::u16string name;
        while(at_<text_.size()){
            const char c=text_[at_];
            if(c=='%' && prefixed){
                if(text_.size()-at_<5)fail();
                unsigned value=0;for(unsigned i=1;i<=4;++i){const auto digit=detail::hex_digit(text_[at_+i]);if(digit<0)fail();value=value*16+static_cast<unsigned>(digit);}
                name.push_back(static_cast<char16_t>(value));at_+=5;continue;
            }
            if(prefixed && static_cast<unsigned char>(c)>=0x80){
                // lit-char 的 %x0080-FFFF：一個 UTF-8 序列轉成 UTF-16 碼元（補充平面字元成為代理對）。
                std::size_t end=at_+1;while(end<text_.size() && (static_cast<unsigned char>(text_[end])&0xc0U)==0x80U)++end;
                std::u16string units;try{units=utf8_to_utf16(text_.substr(at_,end-at_));}catch(const std::invalid_argument&){fail();}
                name+=units;at_=end;continue;
            }
            if(detail::attribute_char(c) || (prefixed && detail::literal_attribute_char(c)) || (!prefixed && c=='@' && !name.empty())){name.push_back(static_cast<char16_t>(c));++at_;continue;}
            break;
        }
        if(name.empty() || name.size()>32767)fail();
        emit(token);detail::put32(out_,static_cast<std::uint32_t>(name.size()*2));detail::put_units(out_,name);
        return true;
    }
    void value(bool allow_set){
        if(at_<text_.size() && text_[at_]=='{'){
            if(!allow_set)fail();
            ++at_;composite([&]{scalar();});return;
        }
        scalar();
    }
    template<class Element> void composite(Element element){
        emit(TokenComposite);const auto length_at=out_.size();detail::put32(out_,0);
        space();
        if(!symbol("}"))for(;;){space();element();space();if(symbol("}"))break;if(!symbol(","))fail();}
        detail::patch32(out_,length_at,static_cast<std::uint32_t>(out_.size()-length_at-4));
    }
    void sid_array(){
        if(at_<text_.size() && text_[at_]=='{'){++at_;composite([&]{if(!starts("SID("))fail();scalar();});return;}
        if(!starts("SID("))fail();
        scalar();
    }
    void scalar(){
        if(at_>=text_.size())fail();
        const char c=text_[at_];
        if(c=='"'){
            const auto end=text_.find('"',at_+1);if(end==text_.npos)fail();
            const auto units=utf8_to_utf16(text_.substr(at_+1,end-at_-1));at_=end+1;
            emit(TokenString);detail::put32(out_,static_cast<std::uint32_t>(units.size()*2));detail::put_units(out_,units);return;
        }
        if(c=='#'){
            ++at_;Bytes octets;
            while(at_<text_.size() && detail::hex_digit(text_[at_])>=0){
                if(at_+1>=text_.size() || detail::hex_digit(text_[at_+1])<0)fail();
                octets.push_back(static_cast<std::uint8_t>(detail::hex_digit(text_[at_])*16+detail::hex_digit(text_[at_+1])));at_+=2;
            }
            emit(TokenOctet);detail::put32(out_,static_cast<std::uint32_t>(octets.size()));out_.insert(out_.end(),octets.begin(),octets.end());return;
        }
        if(starts("SID(")){
            at_+=4;const auto end=text_.find(')',at_);if(end==text_.npos)fail();
            auto inner=text_.substr(at_,end-at_);while(!inner.empty() && inner.front()==' ')inner.remove_prefix(1);while(!inner.empty() && inner.back()==' ')inner.remove_suffix(1);
            const auto sid=sddl_sid(inner,domain_);at_=end+1;
            emit(TokenSid);detail::put32(out_,static_cast<std::uint32_t>(sid.size()));out_.insert(out_.end(),sid.begin(),sid.end());return;
        }
        integer();
    }
    void integer(){
        std::uint8_t sign=3;if(symbol("+"))sign=1;else if(symbol("-"))sign=2;
        std::uint8_t base=2;int radix=10;
        if(starts("0x")){at_+=2;base=3;radix=16;}
        else if(text_.size()-at_>1 && text_[at_]=='0' && text_[at_+1]>='0' && text_[at_+1]<='9'){++at_;base=1;radix=8;}
        std::uint64_t magnitude=0;
        const auto parsed=std::from_chars(text_.data()+at_,text_.data()+text_.size(),magnitude,radix);
        if(parsed.ec!=std::errc{} || parsed.ptr==text_.data()+at_)fail();
        at_=static_cast<std::size_t>(parsed.ptr-text_.data());
        if(at_<text_.size() && detail::attribute_char(text_[at_]))fail();
        if(sign==2?magnitude>(std::uint64_t{1}<<63):magnitude>static_cast<std::uint64_t>(INT64_MAX))fail();
        const std::uint64_t value=sign==2?~magnitude+1:magnitude;
        emit(TokenInt64);for(unsigned i=0;i<8;++i)out_.push_back(static_cast<std::uint8_t>(value>>(8*i)));
        emit(sign);emit(base);
    }
};
inline Bytes compile(std::string_view text,std::span<const std::uint8_t> domain={}){return Compiler(text,domain).run();}
namespace detail {
// 常值語彙單元的位元組長度（含語彙單元本身）；不是常值時回 0。
inline std::size_t literal_size(std::span<const std::uint8_t> data,std::size_t at){
    const auto token=data[at];
    if(token>=TokenInt8 && token<=TokenInt64){if(data.size()-at<11)throw SddlError{1336};return 11;}
    if(token==TokenString || token==TokenOctet || token==TokenComposite || token==TokenSid){
        const auto length=get32(data,at+1);if(data.size()-at-5<length)throw SddlError{1336};return 5+std::size_t{length};
    }
    return 0;
}
inline bool attribute_token(std::uint8_t token){return token>=TokenLocal && token<=TokenDevice;}
inline bool binary_operator(std::uint8_t token){return (token>=TokenEqual && token<=TokenContains) || token==TokenAnyOf || token==TokenNotContains || token==TokenNotAnyOf;}
inline bool unary_operator(std::uint8_t token){return token==TokenExists || token==TokenNotExists || (token>=TokenMemberOf && token<=TokenDeviceMemberOfAny) || (token>=TokenNotMemberOf && token<=TokenNotDeviceMemberOfAny);}
inline std::string operator_text(std::uint8_t token){
    for(const auto& [name,value]:infix_symbols)if(value==token)return std::string(name);
    for(const auto& [name,value]:infix_words)if(value==token)return std::string(name);
    for(const auto& [name,value]:prefix_operators)if(value==token)return std::string(name);
    throw SddlError{1336};
}
}
// 應用資料 → SDDL 條件運算式（外層一定有括號）。sid_text 把 SID 位元組轉成 SDDL 字串（別名或 S-1-…）。
inline std::string decompile(std::span<const std::uint8_t> data,const std::function<std::string(std::span<const std::uint8_t>)>& sid_text){
    if(!is_conditional(data))throw SddlError{1336};
    const std::function<std::string(std::size_t,bool)> literal=[&](std::size_t at,bool allow_set)->std::string{
        const auto token=data[at];
        if(token>=TokenInt8 && token<=TokenInt64){
            const auto raw=detail::get64(data,at+1);const auto sign=data[at+9],base=data[at+10];
            const bool negative=sign==2 || (sign!=1 && static_cast<std::int64_t>(raw)<0);
            const auto magnitude=negative?~raw+1:raw;
            char buffer[32];
            if(base==1)std::snprintf(buffer,sizeof(buffer),"0%llo",static_cast<unsigned long long>(magnitude));
            else if(base==3)std::snprintf(buffer,sizeof(buffer),"0x%llx",static_cast<unsigned long long>(magnitude));
            else std::snprintf(buffer,sizeof(buffer),"%llu",static_cast<unsigned long long>(magnitude));
            if(base==1 && !magnitude)std::snprintf(buffer,sizeof(buffer),"0");
            return std::string(negative?"-":sign==1?"+":"")+buffer;
        }
        const auto length=detail::get32(data,at+1);
        // 客體提供的 UTF-16 可能含孤立代理字元：以 U+FFFD 取代，不讓轉換例外逸出服務。
        if(token==TokenString)return "\""+utf16_to_utf8_lossy(detail::get_units(data,at+5,length))+"\"";
        if(token==TokenOctet){
            std::string text="#";constexpr char digits[]="0123456789abcdef";
            for(std::size_t i=0;i<length;++i){text+=digits[data[at+5+i]>>4];text+=digits[data[at+5+i]&15U];}
            return text;
        }
        if(token==TokenSid){
            const auto sid=data.subspan(at+5,length);
            if(sid.size()<8 || sid[0]!=1 || sid.size()!=8+4U*sid[1])throw SddlError{1336};
            return "SID("+sid_text(sid)+")";
        }
        if(token==TokenComposite && allow_set){
            std::string text="{";std::size_t cursor=at+5;const auto end=cursor+length;bool first=true;
            while(cursor<end){
                const auto size=detail::literal_size(data,cursor);if(!size || cursor+size>end || data[cursor]==TokenComposite)throw SddlError{1336};
                if(!first)text+=", ";first=false;text+=literal(cursor,false);cursor+=size;
            }
            return text+"}";
        }
        throw SddlError{1336};
    };
    std::vector<std::string> stack;
    for(std::size_t at=4;at<data.size();){
        const auto token=data[at];
        if(!token){
            // 結尾的補齊位元組必須全為零。
            if(std::any_of(data.begin()+static_cast<std::ptrdiff_t>(at),data.end(),[](auto byte){return byte!=0;}))throw SddlError{1336};
            break;
        }
        if(const auto size=detail::literal_size(data,at)){stack.push_back(literal(at,true));at+=size;continue;}
        if(detail::attribute_token(token)){
            const auto length=detail::get32(data,at+1);const auto name=detail::get_units(data,at+5,length);
            std::string text;
            if(token==TokenLocal)text=utf16_to_utf8_lossy(name);
            else {
                for(const auto& [prefix,value]:attribute_prefixes)if(value==token)text=std::string(prefix);
                for(const auto c:name){
                    if(c<128 && detail::attribute_char(static_cast<char>(c)))text.push_back(static_cast<char>(c));
                    else {char buffer[8];std::snprintf(buffer,sizeof(buffer),"%%%04X",static_cast<unsigned>(c));text+=buffer;}
                }
            }
            stack.push_back(std::move(text));at+=5+std::size_t{length};continue;
        }
        if(detail::binary_operator(token) || token==TokenAnd || token==TokenOr){
            if(stack.size()<2)throw SddlError{1336};
            auto right=std::move(stack.back());stack.pop_back();auto left=std::move(stack.back());stack.pop_back();
            const auto op=token==TokenAnd?std::string("&&"):token==TokenOr?std::string("||"):detail::operator_text(token);
            stack.push_back("("+left+" "+op+" "+right+")");++at;continue;
        }
        if(detail::unary_operator(token)){
            if(stack.empty())throw SddlError{1336};
            stack.back()="("+detail::operator_text(token)+" "+stack.back()+")";++at;continue;
        }
        if(token==TokenNot){
            if(stack.empty())throw SddlError{1336};
            // 文法要求「!」之後是「(」cond-expr「)」：單一屬性、常值或另一個「!」以外的運算結果已經整段帶括號。
            auto& operand=stack.back();operand=operand.starts_with("(")?"(!"+operand+")":"(!("+operand+"))";++at;continue;
        }
        throw SddlError{1336};
    }
    if(stack.size()!=1)throw SddlError{1336};
    return stack.front().starts_with("(")?stack.front():"("+stack.front()+")";
}
// ---- 評估 ----
struct Value {
    enum class Kind : std::uint8_t {Null,Integer,Unsigned,Boolean,String,Sid,Octet,Set,Result};
    Kind kind{Kind::Null};
    std::int64_t integer{};std::uint64_t unsigned_value{};
    std::u16string text;Bytes bytes;std::vector<Value> items;
    Truth truth{Truth::Unknown};
    bool case_sensitive{},attribute{};
};
// 宣告與資源屬性（CLAIM_SECURITY_ATTRIBUTE_*）：多值以 values 保存。
struct Claim {std::u16string name;std::vector<Value> values;bool case_sensitive{};};
struct Context {
    std::function<bool(std::span<const std::uint8_t>)> member;        // 權杖的使用者或群組含此 SID
    std::function<bool(std::span<const std::uint8_t>)> device_member; // 裝置群組含此 SID（沒有裝置權杖時為空）
    std::span<const Claim> user,device,local,resource;
};
namespace detail {
inline Truth negate(Truth value){return value==Truth::True?Truth::False:value==Truth::False?Truth::True:Truth::Unknown;}
inline Truth both(Truth a,Truth b){if(a==Truth::False || b==Truth::False)return Truth::False;if(a==Truth::True && b==Truth::True)return Truth::True;return Truth::Unknown;}
inline Truth either(Truth a,Truth b){if(a==Truth::True || b==Truth::True)return Truth::True;if(a==Truth::False && b==Truth::False)return Truth::False;return Truth::Unknown;}
inline Truth from(bool value){return value?Truth::True:Truth::False;}
inline bool numeric(const Value& v){return v.kind==Value::Kind::Integer || v.kind==Value::Kind::Unsigned || v.kind==Value::Kind::Boolean;}
// 數值比較：-1／0／1。有號負值小於任何無號值。
inline int numeric_order(const Value& a,const Value& b){
    const auto sign=[](const Value& v){return v.kind==Value::Kind::Integer && v.integer<0;};
    if(sign(a) || sign(b)){
        if(sign(a) && sign(b))return a.integer<b.integer?-1:a.integer>b.integer?1:0;
        return sign(a)?-1:1;
    }
    const auto magnitude=[](const Value& v){return v.kind==Value::Kind::Integer?static_cast<std::uint64_t>(v.integer):v.unsigned_value;};
    const auto x=magnitude(a),y=magnitude(b);return x<y?-1:x>y?1:0;
}
inline int text_order(const Value& a,const Value& b){
    const bool sensitive=a.case_sensitive || b.case_sensitive;
    const auto n=std::min(a.text.size(),b.text.size());
    for(std::size_t i=0;i<n;++i){
        const auto x=sensitive?a.text[i]:fold(a.text[i]),y=sensitive?b.text[i]:fold(b.text[i]);
        if(x!=y)return x<y?-1:1;
    }
    return a.text.size()<b.text.size()?-1:a.text.size()>b.text.size()?1:0;
}
// 兩個純量的順序；型別不相容（或 SID 這類只能比較相等的型別要求順序）時回 nullopt。
inline std::optional<int> order(const Value& a,const Value& b,bool equality){
    if(numeric(a) && numeric(b))return numeric_order(a,b);
    if(a.kind==Value::Kind::String && b.kind==Value::Kind::String)return text_order(a,b);
    if(a.kind==Value::Kind::Octet && b.kind==Value::Kind::Octet){
        if(std::lexicographical_compare(a.bytes.begin(),a.bytes.end(),b.bytes.begin(),b.bytes.end()))return -1;
        return a.bytes==b.bytes?0:1;
    }
    if(equality && a.kind==Value::Kind::Sid && b.kind==Value::Kind::Sid)return a.bytes==b.bytes?0:1;
    return std::nullopt;
}
inline std::vector<const Value*> elements(const Value& v){
    std::vector<const Value*> result;
    if(v.kind==Value::Kind::Set)for(const auto& item:v.items)result.push_back(&item);else result.push_back(&v);
    return result;
}
// needles 的每個元素都在 haystack 中。
inline Truth contains_all(const std::vector<const Value*>& haystack,const std::vector<const Value*>& needles){
    bool unknown=false;
    for(const auto* needle:needles){
        bool found=false,undecided=false;
        for(const auto* item:haystack){const auto o=order(*item,*needle,true);if(!o)undecided=true;else if(!*o){found=true;break;}}
        if(found)continue;
        if(undecided)unknown=true;else return Truth::False;
    }
    return unknown?Truth::Unknown:Truth::True;
}
inline Truth intersects(const std::vector<const Value*>& a,const std::vector<const Value*>& b){
    bool unknown=false;
    for(const auto* x:a)for(const auto* y:b){const auto o=order(*x,*y,true);if(!o)unknown=true;else if(!*o)return Truth::True;}
    return unknown?Truth::Unknown:Truth::False;
}
inline Truth truth_of(const Value& v){
    switch(v.kind){
    case Value::Kind::Result:return v.truth;
    case Value::Kind::Integer:return from(v.integer!=0);
    case Value::Kind::Unsigned:case Value::Kind::Boolean:return from(v.unsigned_value!=0);
    case Value::Kind::String:return from(!v.text.empty());
    // MS-DTYP 2.4.4.17.7：Null、SID、八位元字串與多值／複合值沒有邏輯值，得到 UNKNOWN。
    default:return Truth::Unknown;
    }
    return Truth::Unknown;
}
inline Value result(Truth truth){Value v;v.kind=Value::Kind::Result;v.truth=truth;return v;}
}
inline Truth evaluate(std::span<const std::uint8_t> data,const Context& context) noexcept {
    try{
        if(!is_conditional(data))return Truth::Unknown;
        const std::function<Value(std::size_t)> literal=[&](std::size_t at)->Value{
            Value v;const auto token=data[at];
            if(token>=TokenInt8 && token<=TokenInt64){v.kind=Value::Kind::Integer;v.integer=static_cast<std::int64_t>(detail::get64(data,at+1));return v;}
            const auto length=detail::get32(data,at+1);
            if(token==TokenString){v.kind=Value::Kind::String;v.text=detail::get_units(data,at+5,length);return v;}
            if(token==TokenOctet || token==TokenSid){v.kind=token==TokenSid?Value::Kind::Sid:Value::Kind::Octet;v.bytes.assign(data.begin()+static_cast<std::ptrdiff_t>(at+5),data.begin()+static_cast<std::ptrdiff_t>(at+5+length));return v;}
            v.kind=Value::Kind::Set;
            for(std::size_t cursor=at+5,end=at+5+length;cursor<end;){
                const auto size=detail::literal_size(data,cursor);if(!size || cursor+size>end || data[cursor]==TokenComposite)throw SddlError{1336};
                v.items.push_back(literal(cursor));cursor+=size;
            }
            return v;
        };
        const auto lookup=[&](std::uint8_t token,const std::u16string& name){
            const auto claims=token==TokenUser?context.user:token==TokenDevice?context.device:token==TokenResource?context.resource:context.local;
            Value v;v.attribute=true;
            for(const auto& claim:claims){
                if(claim.name.size()!=name.size() || !std::equal(claim.name.begin(),claim.name.end(),name.begin(),[](char16_t a,char16_t b){return detail::fold(a)==detail::fold(b);}))continue;
                if(claim.values.size()==1){v=claim.values.front();}
                else {v.kind=Value::Kind::Set;v.items=claim.values;}
                v.attribute=true;
                if(claim.case_sensitive){v.case_sensitive=true;for(auto& item:v.items)item.case_sensitive=true;}
                break;
            }
            return v;
        };
        std::vector<Value> stack;
        for(std::size_t at=4;at<data.size();){
            const auto token=data[at];
            if(!token){
                if(std::any_of(data.begin()+static_cast<std::ptrdiff_t>(at),data.end(),[](auto byte){return byte!=0;}))return Truth::Unknown;
                break;
            }
            if(const auto size=detail::literal_size(data,at)){stack.push_back(literal(at));at+=size;continue;}
            if(detail::attribute_token(token)){
                const auto length=detail::get32(data,at+1);
                stack.push_back(lookup(token,detail::get_units(data,at+5,length)));at+=5+std::size_t{length};continue;
            }
            if(detail::binary_operator(token) || token==TokenAnd || token==TokenOr){
                if(stack.size()<2)return Truth::Unknown;
                auto right=std::move(stack.back());stack.pop_back();auto left=std::move(stack.back());stack.pop_back();
                Truth outcome=Truth::Unknown;
                if(token==TokenAnd)outcome=detail::both(detail::truth_of(left),detail::truth_of(right));
                else if(token==TokenOr)outcome=detail::either(detail::truth_of(left),detail::truth_of(right));
                else if(left.kind==Value::Kind::Null || right.kind==Value::Kind::Null)outcome=Truth::Unknown;
                else {
                    const auto a=detail::elements(left),b=detail::elements(right);
                    switch(token){
                    case TokenEqual:case TokenNotEqual:{
                        Truth equal;
                        if(a.size()==1 && b.size()==1){const auto o=detail::order(*a[0],*b[0],true);equal=o?detail::from(!*o):Truth::Unknown;}
                        else equal=a.size()!=b.size()?Truth::False:detail::both(detail::contains_all(a,b),detail::contains_all(b,a));
                        outcome=token==TokenEqual?equal:detail::negate(equal);break;
                    }
                    case TokenLess:case TokenLessEqual:case TokenGreater:case TokenGreaterEqual:{
                        if(a.size()!=1 || b.size()!=1)break;
                        const auto o=detail::order(*a[0],*b[0],false);if(!o)break;
                        outcome=detail::from(token==TokenLess?*o<0:token==TokenLessEqual?*o<=0:token==TokenGreater?*o>0:*o>=0);break;
                    }
                    case TokenContains:outcome=detail::contains_all(a,b);break;
                    case TokenNotContains:outcome=detail::negate(detail::contains_all(a,b));break;
                    case TokenAnyOf:outcome=detail::intersects(a,b);break;
                    case TokenNotAnyOf:outcome=detail::negate(detail::intersects(a,b));break;
                    default:break;
                    }
                }
                stack.push_back(detail::result(outcome));++at;continue;
            }
            if(detail::unary_operator(token)){
                if(stack.empty())return Truth::Unknown;
                auto operand=std::move(stack.back());stack.pop_back();Truth outcome=Truth::Unknown;
                if(token==TokenExists || token==TokenNotExists){
                    const auto present=operand.kind!=Value::Kind::Null;
                    outcome=detail::from(token==TokenExists?present:!present);
                }else{
                    const bool device=token==TokenDeviceMemberOf || token==TokenDeviceMemberOfAny || token==TokenNotDeviceMemberOf || token==TokenNotDeviceMemberOfAny;
                    const bool any=token==TokenMemberOfAny || token==TokenDeviceMemberOfAny || token==TokenNotMemberOfAny || token==TokenNotDeviceMemberOfAny;
                    const bool negated=token>=TokenNotMemberOf;
                    const auto& test=device?context.device_member:context.member;
                    const auto sids=detail::elements(operand);
                    if(std::all_of(sids.begin(),sids.end(),[](const Value* v){return v->kind==Value::Kind::Sid;})){
                        bool all=true,some=false;
                        for(const auto* sid:sids){const bool has=test && test(sid->bytes);all=all && has;some=some || has;}
                        const bool matched=any?some:all;
                        outcome=detail::from(negated?!matched:matched);
                    }
                }
                stack.push_back(detail::result(outcome));++at;continue;
            }
            if(token==TokenNot){
                if(stack.empty())return Truth::Unknown;
                stack.back()=detail::result(detail::negate(detail::truth_of(stack.back())));++at;continue;
            }
            return Truth::Unknown;
        }
        return stack.size()==1?detail::truth_of(stack.front()):Truth::Unknown;
    }catch(...){return Truth::Unknown;}
}
// ---- 資源屬性（CLAIM_SECURITY_ATTRIBUTE_RELATIVE_V1，SYSTEM_RESOURCE_ATTRIBUTE_ACE 的應用資料）----
// {DWORD Name; WORD ValueType; WORD Reserved; DWORD Flags; DWORD ValueCount; DWORD Offsets[ValueCount]}，位移皆相對於結構開頭；
// INT64／UINT64／BOOLEAN 為 8 位元組，STRING 為 NUL 結尾 UTF-16，SID／OCTET_STRING 為 {DWORD Length; BYTE Data[]}，FQBN 為 {DWORD64 Version; DWORD Name}。
enum : std::uint16_t {ClaimInt64=1,ClaimUint64=2,ClaimString=3,ClaimFqbn=4,ClaimSid=5,ClaimBoolean=6,ClaimOctet=0x10};
struct ResourceAttribute {std::u16string name;std::uint16_t type{};std::uint32_t flags{};std::vector<Value> values;};
inline ResourceAttribute read_resource_attribute(std::span<const std::uint8_t> data){
    const auto string_at=[&](std::size_t at){
        std::u16string text;
        for(;;){if(at+2>data.size())throw SddlError{1336};const auto c=static_cast<char16_t>(data[at]|(data[at+1]<<8));if(!c)break;text.push_back(c);at+=2;if(text.size()>32767)throw SddlError{1336};}
        return text;
    };
    ResourceAttribute attribute;
    attribute.name=string_at(detail::get32(data,0));
    if(data.size()<16)throw SddlError{1336};
    attribute.type=static_cast<std::uint16_t>(data[4]|(data[5]<<8));attribute.flags=detail::get32(data,8);
    const auto count=detail::get32(data,12);if(count>(data.size()-16)/4)throw SddlError{1336};
    for(std::uint32_t i=0;i<count;++i){
        const auto at=detail::get32(data,16+i*4);Value v;
        switch(attribute.type){
        case ClaimInt64:v.kind=Value::Kind::Integer;v.integer=static_cast<std::int64_t>(detail::get64(data,at));break;
        case ClaimUint64:v.kind=Value::Kind::Unsigned;v.unsigned_value=detail::get64(data,at);break;
        case ClaimBoolean:v.kind=Value::Kind::Boolean;v.unsigned_value=detail::get64(data,at)?1U:0U;break;
        case ClaimString:v.kind=Value::Kind::String;v.text=string_at(at);break;
        case ClaimFqbn:v.kind=Value::Kind::String;detail::get64(data,at);v.text=string_at(detail::get32(data,at+8));break;
        case ClaimSid:case ClaimOctet:{
            const auto length=detail::get32(data,at);if(data.size()-at-4<length)throw SddlError{1336};
            v.kind=attribute.type==ClaimSid?Value::Kind::Sid:Value::Kind::Octet;
            v.bytes.assign(data.begin()+static_cast<std::ptrdiff_t>(at+4),data.begin()+static_cast<std::ptrdiff_t>(at+4+length));break;
        }
        default:throw SddlError{1336};
        }
        attribute.values.push_back(std::move(v));
    }
    return attribute;
}
// 資源屬性 → 評估用的宣告；停用（CLAIM_SECURITY_ATTRIBUTE_DISABLED 0x10）時回 nullopt。
inline std::optional<Claim> resource_claim(std::span<const std::uint8_t> data){
    try{
        auto attribute=read_resource_attribute(data);
        if(attribute.flags&0x10U)return std::nullopt;
        return Claim{std::move(attribute.name),std::move(attribute.values),(attribute.flags&0x2U)!=0};
    }catch(const SddlError&){return std::nullopt;}
}
// SDDL 資源屬性（MS-DTYP 2.5.1.1）："(" "\"名稱\"" "," 型別 "," 旗標 *("," 值) ")"；型別 TI／TU／TS／TD／TX／TB。
// TD 的值為 SID 字串（也接受 SID(...)），TX 為十六進位（可帶「#」），TB 為 0／1。
inline Bytes compile_resource_attribute(std::string_view text,std::span<const std::uint8_t> domain={}){
    const auto fail=[]{throw SddlError{1338};};
    std::size_t at=0;
    const auto space=[&]{while(at<text.size() && (text[at]==' ' || text[at]=='\t' || text[at]=='\r' || text[at]=='\n'))++at;};
    const auto expect=[&](char c){space();if(at>=text.size() || text[at]!=c)fail();++at;};
    expect('(');expect('"');
    const auto name_end=text.find('"',at);if(name_end==text.npos)fail();
    const auto name=utf8_to_utf16(text.substr(at,name_end-at));at=name_end+1;if(name.empty())fail();
    expect(',');space();if(text.size()-at<2)fail();
    const auto type_text=text.substr(at,2);at+=2;
    const std::uint16_t type=type_text=="TI"?ClaimInt64:type_text=="TU"?ClaimUint64:type_text=="TS"?ClaimString:type_text=="TD"?ClaimSid:type_text=="TX"?ClaimOctet:type_text=="TB"?ClaimBoolean:0;
    if(!type)fail();
    expect(',');space();
    auto token=[&]{space();const auto begin=at;bool quoted=false;while(at<text.size() && (quoted || (text[at]!=',' && text[at]!=')'))){if(text[at]=='"')quoted=!quoted;++at;}
        auto value=text.substr(begin,at-begin);while(!value.empty() && (value.back()==' ' || value.back()=='\t'))value.remove_suffix(1);return value;};
    const auto flags=static_cast<std::uint32_t>(sddl_number(token(),UINT32_MAX));
    std::vector<Bytes> values;
    for(;;){
        space();if(at<text.size() && text[at]==')'){++at;break;}
        expect(',');auto value=token();if(value.empty())fail();
        Bytes encoded;
        const auto put64=[&](std::uint64_t v){for(unsigned i=0;i<8;++i)encoded.push_back(static_cast<std::uint8_t>(v>>(8*i)));};
        switch(type){
        case ClaimInt64:{
            const bool negative=value.starts_with('-');if(negative || value.starts_with('+'))value.remove_prefix(1);
            const auto magnitude=sddl_number(value,negative?std::uint64_t{1}<<63:static_cast<std::uint64_t>(INT64_MAX));
            put64(negative?~magnitude+1:magnitude);break;
        }
        case ClaimUint64:put64(sddl_number(value,UINT64_MAX));break;
        case ClaimBoolean:{const auto v=sddl_number(value,1);put64(v);break;}
        case ClaimString:{
            if(value.size()<2 || value.front()!='"' || value.back()!='"')fail();
            detail::put_units(encoded,utf8_to_utf16(value.substr(1,value.size()-2)));encoded.push_back(0);encoded.push_back(0);break;
        }
        case ClaimSid:{
            if(value.size()>5 && (value.starts_with("SID(") || value.starts_with("sid(")) && value.back()==')'){value.remove_prefix(4);value.remove_suffix(1);}
            const auto sid=sddl_sid(value,domain);detail::put32(encoded,static_cast<std::uint32_t>(sid.size()));encoded.insert(encoded.end(),sid.begin(),sid.end());break;
        }
        default:{
            if(value.starts_with('#'))value.remove_prefix(1);
            if(value.size()%2)fail();Bytes octets;
            for(std::size_t i=0;i<value.size();i+=2){const auto hi=detail::hex_digit(value[i]),lo=detail::hex_digit(value[i+1]);if(hi<0 || lo<0)fail();octets.push_back(static_cast<std::uint8_t>(hi*16+lo));}
            detail::put32(encoded,static_cast<std::uint32_t>(octets.size()));encoded.insert(encoded.end(),octets.begin(),octets.end());break;
        }
        }
        values.push_back(std::move(encoded));
        if(values.size()>65535)fail();
    }
    space();if(at!=text.size())fail();
    // 版面：表頭與位移表、名稱、各值（8 位元組對齊）。
    Bytes out(16+4*values.size());
    const auto name_at=out.size();detail::put_units(out,name);out.push_back(0);out.push_back(0);
    detail::patch32(out,0,static_cast<std::uint32_t>(name_at));out[4]=static_cast<std::uint8_t>(type);out[5]=static_cast<std::uint8_t>(type>>8);
    detail::patch32(out,8,flags);detail::patch32(out,12,static_cast<std::uint32_t>(values.size()));
    for(std::size_t i=0;i<values.size();++i){
        while(out.size()%8)out.push_back(0);
        detail::patch32(out,16+i*4,static_cast<std::uint32_t>(out.size()));out.insert(out.end(),values[i].begin(),values[i].end());
    }
    return out;
}
inline std::string format_resource_attribute(std::span<const std::uint8_t> data,const std::function<std::string(std::span<const std::uint8_t>)>& sid_text){
    const auto attribute=read_resource_attribute(data);
    static constexpr std::pair<std::uint16_t,std::string_view> types[]{{ClaimInt64,"TI"},{ClaimUint64,"TU"},{ClaimString,"TS"},{ClaimSid,"TD"},{ClaimOctet,"TX"},{ClaimBoolean,"TB"}};
    std::string_view type;for(const auto& [value,name]:types)if(value==attribute.type)type=name;
    if(type.empty())throw SddlError{1336}; // FQBN 沒有 SDDL 表示法
    char buffer[24];std::snprintf(buffer,sizeof(buffer),"0x%x",attribute.flags);
    std::string text="(\""+utf16_to_utf8_lossy(attribute.name)+"\","+std::string(type)+","+buffer;
    constexpr char digits[]="0123456789abcdef";
    for(const auto& v:attribute.values){
        text+=',';
        switch(v.kind){
        case Value::Kind::Integer:text+=std::to_string(v.integer);break;
        case Value::Kind::Unsigned:case Value::Kind::Boolean:text+=std::to_string(v.unsigned_value);break;
        case Value::Kind::String:text+="\""+utf16_to_utf8_lossy(v.text)+"\"";break;
        case Value::Kind::Sid:
            if(v.bytes.size()<8 || v.bytes[0]!=1 || v.bytes.size()!=8+4U*v.bytes[1])throw SddlError{1336};
            text+=sid_text(v.bytes);break;
        default:for(const auto byte:v.bytes){text+=digits[byte>>4];text+=digits[byte&15U];}break;
        }
    }
    return text+")";
}
}
