#pragma once
// webservices.dll（WWSAPI）的宿主端 XML 模型：名稱、型別化文字、節點、命名空間範圍、XML 緩衝區（節點串列與位置）與值的文字格式。
// 只處理宿主資料；客體結構的轉換在 windows_webservices.cpp，文字／二進位編碼的解析與寫出在 webservices_codec.hpp。
// 設計決策（官方文件沒有規定的部分）：
// - 文字值的格式依 XML Schema：bool 為 true／false；浮點數取可往返的最短表示（%G 形式，如 1.5、1E+20），特殊值為 INF、-INF、NaN；
//   decimal 保留小數位數（scale）；GUID 為小寫 8-4-4-4-12，UNIQUE_ID 前加 urn:uuid:；datetime 為 yyyy-MM-ddTHH:mm:ss[.fffffff]，
//   小數去掉結尾的 0，UTC 加 Z，LOCAL 換成本地時間加 ±hh:mm（ticks 一律視為 UTC，與 WsDateTimeToFileTime 相同），NONE 不加時區；
//   timespan 為 [-][d.]hh:mm:ss[.fffffff]；duration 為 xsd:duration（全為 0 時 PT0S）；list 以一個空白分隔各項。
// - 解析依 WsReadValue 的文法，前後空白忽略；整數超出型別範圍為 WS_E_NUMERIC_OVERFLOW，其餘不符為 WS_E_INVALID_FORMAT。
#include "x64arm/unicode.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <limits>
#include <list>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace x64arm::wsxml {

constexpr std::uint32_t e_invalid_format=0x803d0000U,e_numeric_overflow=0x803d0002U,e_invalid_operation=0x803d0003U,e_quota_exceeded=0x803d0008U,
    e_not_supported=0x803d0017U,e_invalid_argument=0x80070057U,e_out_of_memory=0x8007000eU;
struct Failure {std::uint32_t code;};
[[noreturn]] inline void fail(std::uint32_t code){throw Failure{code};}

inline constexpr std::string_view xml_namespace="http://www.w3.org/XML/1998/namespace";
inline constexpr std::string_view xmlns_namespace="http://www.w3.org/2000/xmlns/";

// WS_XML_STRING：位元組為 UTF-8；dictionary／id 記錄字串在客體字典中的位置（0 表示不在字典中），二進位編碼用來寫成字典記錄。
struct Name {
    std::string bytes;
    std::uint64_t dictionary{};
    std::uint32_t id{};
    Name()=default;
    Name(std::string text,std::uint64_t dict=0,std::uint32_t index=0):bytes(std::move(text)),dictionary(dict),id(index){}
    bool operator==(const Name& other) const{return bytes==other.bytes;}
    bool empty() const{return bytes.empty();}
};

enum class TextType : std::uint32_t {utf8=1,utf16,base64,boolean,int32,int64,uint64,float32,float64,decimal,guid,unique_id,datetime,timespan,qname,list};
using Raw16=std::array<std::uint8_t,16>;
struct Text {
    TextType type{TextType::utf8};
    Name utf8;                  // utf8：值（可帶字典位置）
    std::string bytes;          // utf16：UTF-16LE 位元組；base64：原始位元組
    std::uint64_t value{};      // boolean／int32／int64／uint64 的位元、datetime／timespan 的 ticks
    double real{};              // float32／float64
    Raw16 raw{};                // decimal（DECIMAL 的記憶體配置）、guid／unique_id（GUID 的記憶體配置）
    std::uint32_t format{};     // datetime 的 WS_DATETIME_FORMAT
    Name prefix,local,ns;       // qname
    std::vector<Text> items;    // list
    static Text from_utf8(std::string text){Text t;t.utf8.bytes=std::move(text);return t;}
    static Text from_bytes(std::string data){Text t;t.type=TextType::base64;t.bytes=std::move(data);return t;}
};

enum NodeType : std::uint32_t {node_element=1,node_text=2,node_end_element=3,node_comment=4,node_cdata=6,node_end_cdata=7,node_eof=8,node_bof=9};
struct Attribute {
    bool single_quote{},xmlns{};
    Name prefix,local,ns;       // xmlns：prefix 為宣告的前置字元（預設命名空間為空字串），ns 為繫結的命名空間
    Text value;
};
struct Node {
    std::uint32_t type{node_bof};
    Name prefix,local,ns;       // 元素
    std::vector<Attribute> attributes;
    bool empty{};
    Text text;                  // 文字節點的值；註解的內容在 text.utf8
    std::uint64_t row{},column{}; // 文字編碼解析時節點開頭的位置（從 0 起算）
    static Node of(std::uint32_t kind){Node n;n.type=kind;return n;}
};

inline bool is_space(char c){return c==' ' || c=='\t' || c=='\n' || c=='\r';}
inline std::string_view trim(std::string_view s){
    while(!s.empty() && is_space(s.front()))s.remove_prefix(1);
    while(!s.empty() && is_space(s.back()))s.remove_suffix(1);
    return s;
}
inline bool all_space(std::string_view s){return std::all_of(s.begin(),s.end(),is_space);}
inline std::uint32_t load32(const std::uint8_t* p){return std::uint32_t{p[0]}|std::uint32_t{p[1]}<<8|std::uint32_t{p[2]}<<16|std::uint32_t{p[3]}<<24;}
inline std::uint64_t load64(const std::uint8_t* p){return std::uint64_t{load32(p)}|std::uint64_t{load32(p+4)}<<32;}
inline void put32(std::uint8_t* p,std::uint32_t v){for(int i=0;i<4;++i)p[i]=static_cast<std::uint8_t>(v>>(8*i));}
inline void put64(std::uint8_t* p,std::uint64_t v){for(int i=0;i<8;++i)p[i]=static_cast<std::uint8_t>(v>>(8*i));}

// ---- base64 ----
inline std::string base64_encode(std::string_view bytes){
    static constexpr char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;out.reserve((bytes.size()+2)/3*4);
    for(std::size_t i=0;i<bytes.size();i+=3){
        const auto left=bytes.size()-i;
        const std::uint32_t group=std::uint32_t{static_cast<std::uint8_t>(bytes[i])}<<16|(left>1?std::uint32_t{static_cast<std::uint8_t>(bytes[i+1])}<<8:0U)|
                                  (left>2?std::uint32_t{static_cast<std::uint8_t>(bytes[i+2])}:0U);
        out.push_back(digits[group>>18&63]);out.push_back(digits[group>>12&63]);
        out.push_back(left>1?digits[group>>6&63]:'=');out.push_back(left>2?digits[group&63]:'=');
    }
    return out;
}
// XML 空白略過；長度（不含空白）必須是 4 的倍數，'=' 只能在結尾。
inline std::optional<std::string> base64_decode(std::string_view text){
    std::string out;std::uint32_t group=0;int count=0,padding=0;
    for(const char c:text){
        if(is_space(c))continue;
        int v;
        if(c>='A' && c<='Z')v=c-'A';else if(c>='a' && c<='z')v=c-'a'+26;else if(c>='0' && c<='9')v=c-'0'+52;
        else if(c=='+')v=62;else if(c=='/')v=63;else if(c=='=' && count>=2){v=0;++padding;}else return std::nullopt;
        if(padding && c!='=')return std::nullopt;
        group=group<<6|static_cast<std::uint32_t>(v);
        if(++count==4){
            out.push_back(static_cast<char>(group>>16));if(padding<2)out.push_back(static_cast<char>(group>>8));if(padding<1)out.push_back(static_cast<char>(group));
            if(padding)padding=3; // 之後不能再有資料
            group=0;count=0;
        }
    }
    if(count)return std::nullopt;
    return out;
}

// ---- UTF-16 ----
inline std::string utf16le_to_utf8(std::string_view bytes){
    std::u16string units(bytes.size()/2,u'\0');
    for(std::size_t i=0;i<units.size();++i)units[i]=static_cast<char16_t>(static_cast<std::uint8_t>(bytes[2*i])|static_cast<std::uint8_t>(bytes[2*i+1])<<8);
    try{return utf16_to_utf8(units);}catch(const std::exception&){fail(e_invalid_format);}
}
inline std::string utf8_to_utf16le(std::string_view text){
    std::u16string units;
    try{units=utf8_to_utf16(text);}catch(const std::exception&){fail(e_invalid_format);}
    std::string out(units.size()*2,'\0');
    for(std::size_t i=0;i<units.size();++i){out[2*i]=static_cast<char>(units[i]&0xff);out[2*i+1]=static_cast<char>(units[i]>>8);}
    return out;
}
inline bool valid_utf8(std::string_view text){try{(void)utf8_to_utf16(text);return true;}catch(const std::exception&){return false;}}

// ---- 數字 ----
inline std::string format_real(double value,bool single){
    if(std::isnan(value))return "NaN";
    if(std::isinf(value))return value<0?"-INF":"INF";
    // 最短可往返：依序增加有效位數，直到以相同精度解析回來相等。
    for(int precision=1;precision<=17;++precision){
        std::ostringstream os;os.imbue(std::locale::classic());os<<std::uppercase<<std::setprecision(precision)<<value;
        std::istringstream is(os.str());is.imbue(std::locale::classic());double back=0;is>>back;
        if(single?static_cast<float>(back)==static_cast<float>(value):back==value)return os.str();
    }
    std::ostringstream os;os.imbue(std::locale::classic());os<<std::uppercase<<std::setprecision(17)<<value;return os.str();
}
// 文法：sign? digits ("." digits)? (E|e sign? digits)? | NaN | INF | -INF
inline double parse_real(std::string_view text,bool single){
    text=trim(text);
    if(text=="NaN")return std::numeric_limits<double>::quiet_NaN();
    if(text=="INF")return std::numeric_limits<double>::infinity();
    if(text=="-INF")return -std::numeric_limits<double>::infinity();
    std::size_t i=0;const auto digits=[&]{const auto start=i;while(i<text.size() && text[i]>='0' && text[i]<='9')++i;return i>start;};
    if(i<text.size() && (text[i]=='+' || text[i]=='-'))++i;
    if(!digits())fail(e_invalid_format);
    if(i<text.size() && text[i]=='.'){++i;if(!digits())fail(e_invalid_format);}
    if(i<text.size() && (text[i]=='E' || text[i]=='e')){++i;if(i<text.size() && (text[i]=='+' || text[i]=='-'))++i;if(!digits())fail(e_invalid_format);}
    if(i!=text.size())fail(e_invalid_format);
    std::istringstream is{std::string(text)};is.imbue(std::locale::classic());double value=0;is>>value;
    if(std::isinf(value) || (single && std::isinf(static_cast<float>(value))))fail(e_numeric_overflow);
    return single?static_cast<double>(static_cast<float>(value)):value;
}
// 文法：sign? digits；超出 [minimum, maximum] 為 WS_E_NUMERIC_OVERFLOW。
inline std::int64_t parse_signed(std::string_view text,std::int64_t minimum,std::int64_t maximum){
    text=trim(text);bool negative=false;std::size_t i=0;
    if(i<text.size() && (text[i]=='+' || text[i]=='-')){negative=text[i]=='-';++i;}
    if(i==text.size())fail(e_invalid_format);
    unsigned __int128 value=0;
    for(;i<text.size();++i){
        if(text[i]<'0' || text[i]>'9')fail(e_invalid_format);
        value=value*10+static_cast<unsigned>(text[i]-'0');if(value>(static_cast<unsigned __int128>(1)<<64))value=static_cast<unsigned __int128>(1)<<64;
    }
    const __int128 signed_value=negative?-static_cast<__int128>(value):static_cast<__int128>(value);
    if(signed_value<minimum || signed_value>maximum)fail(e_numeric_overflow);
    return static_cast<std::int64_t>(signed_value);
}
inline std::uint64_t parse_unsigned(std::string_view text,std::uint64_t maximum){
    text=trim(text);std::size_t i=0;
    if(i<text.size() && text[i]=='+')++i; // WsReadValue 的 UINT 文法只有數字；允許「+」與 XML Schema 一致
    if(i==text.size())fail(e_invalid_format);
    unsigned __int128 value=0;
    for(;i<text.size();++i){
        if(text[i]<'0' || text[i]>'9')fail(e_invalid_format);
        value=value*10+static_cast<unsigned>(text[i]-'0');if(value>(static_cast<unsigned __int128>(1)<<64))value=static_cast<unsigned __int128>(1)<<64;
    }
    if(value>maximum)fail(e_numeric_overflow);
    return static_cast<std::uint64_t>(value);
}
inline bool parse_bool(std::string_view text){
    text=trim(text);
    if(text=="true" || text=="1")return true;
    if(text=="false" || text=="0")return false;
    fail(e_invalid_format);
}

// ---- decimal：DECIMAL｛wReserved, scale, sign, Hi32, Lo64｝----
inline std::string format_decimal(const Raw16& d){
    const unsigned scale=d[2];const bool negative=d[3]&0x80;
    unsigned __int128 mantissa=static_cast<unsigned __int128>(load32(d.data()+4))<<64|load64(d.data()+8);
    std::string digits;
    do{digits.push_back(static_cast<char>('0'+static_cast<unsigned>(mantissa%10)));mantissa/=10;}while(mantissa);
    while(digits.size()<=scale)digits.push_back('0');
    std::reverse(digits.begin(),digits.end());
    if(scale)digits.insert(digits.size()-scale,1,'.');
    if(negative && digits.find_first_not_of("0.")!=std::string::npos)digits.insert(0,1,'-');
    return digits;
}
inline Raw16 parse_decimal(std::string_view text){
    text=trim(text);bool negative=false;std::size_t i=0;
    if(i<text.size() && (text[i]=='+' || text[i]=='-')){negative=text[i]=='-';++i;}
    unsigned __int128 mantissa=0;unsigned scale=0;bool any=false,point=false;
    constexpr unsigned __int128 limit=(static_cast<unsigned __int128>(1)<<96)-1;
    for(;i<text.size();++i){
        const char c=text[i];
        if(c=='.'){if(point || !any)fail(e_invalid_format);point=true;continue;}
        if(c<'0' || c>'9')fail(e_invalid_format);
        any=true;
        const auto next=mantissa*10+static_cast<unsigned>(c-'0');
        if(next>limit){
            if(!point)fail(e_numeric_overflow);
            continue; // 小數位超出 96 位元精度：捨去之後的位數
        }
        if(point){if(scale==28)continue;++scale;}
        mantissa=next;
    }
    if(!any || (point && text.back()=='.'))fail(e_invalid_format);
    Raw16 d{};d[2]=static_cast<std::uint8_t>(scale);d[3]=negative && mantissa?0x80:0;
    put32(d.data()+4,static_cast<std::uint32_t>(mantissa>>64));put64(d.data()+8,static_cast<std::uint64_t>(mantissa));
    return d;
}

// ---- GUID：Data1（LE）、Data2、Data3（LE）、Data4 ----
inline std::string format_guid(const Raw16& g){
    static constexpr char hex[]="0123456789abcdef";std::string out;
    const auto byte=[&](std::uint8_t b){out.push_back(hex[b>>4]);out.push_back(hex[b&15]);};
    for(std::size_t i=4;i-->0;)byte(g[i]);out.push_back('-');byte(g[5]);byte(g[4]);out.push_back('-');byte(g[7]);byte(g[6]);out.push_back('-');
    byte(g[8]);byte(g[9]);out.push_back('-');for(std::size_t i=10;i<16;++i)byte(g[i]);
    return out;
}
inline std::optional<Raw16> parse_guid(std::string_view text){
    text=trim(text);
    if(text.size()!=36 || text[8]!='-' || text[13]!='-' || text[18]!='-' || text[23]!='-')return std::nullopt;
    std::array<std::uint8_t,16> seq{};std::size_t n=0;
    const auto v=[](char c)->int{return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:c>='A' && c<='F'?c-'A'+10:-1;};
    for(std::size_t i=0;i<36;){
        if(i==8 || i==13 || i==18 || i==23){++i;continue;}
        const int hi=v(text[i]),lo=v(text[i+1]);if(hi<0 || lo<0)return std::nullopt;
        seq[n++]=static_cast<std::uint8_t>(hi<<4|lo);i+=2;
    }
    Raw16 g{};g[0]=seq[3];g[1]=seq[2];g[2]=seq[1];g[3]=seq[0];g[4]=seq[5];g[5]=seq[4];g[6]=seq[7];g[7]=seq[6];
    for(std::size_t i=8;i<16;++i)g[i]=seq[i];
    return g;
}

// ---- 日期時間：ticks 為自西元 1 年 1 月 1 日起的 100 奈秒 ----
constexpr std::uint64_t ticks_per_second=10000000ULL,ticks_per_day=864000000000ULL,max_datetime_ticks=3155378975999999999ULL;
inline std::int64_t days_from_civil(std::int64_t y,unsigned m,unsigned d){
    y-=m<=2;const std::int64_t era=(y>=0?y:y-399)/400;const auto yoe=static_cast<unsigned>(y-era*400);
    const unsigned doy=(153*(m>2?m-3:m+9)+2)/5+d-1;const unsigned doe=yoe*365+yoe/4-yoe/100+doy;
    return era*146097+static_cast<std::int64_t>(doe)-719468; // 相對 1970-01-01
}
inline void civil_from_days(std::int64_t z,std::int64_t& y,unsigned& m,unsigned& d){
    z+=719468;const std::int64_t era=(z>=0?z:z-146096)/146097;const auto doe=static_cast<unsigned>(z-era*146097);
    const unsigned yoe=(doe-doe/1460+doe/36524-doe/146096)/365;y=static_cast<std::int64_t>(yoe)+era*400;
    const unsigned doy=doe-(365*yoe+yoe/4-yoe/100);const unsigned mp=(5*doy+2)/153;
    d=doy-(153*mp+2)/5+1;m=mp<10?mp+3:mp-9;y+=m<=2;
}
constexpr std::int64_t epoch_days=719162; // 0001-01-01 到 1970-01-01 的天數
inline std::string two(unsigned v){return {static_cast<char>('0'+v/10%10),static_cast<char>('0'+v%10)};}
inline std::string fraction(std::uint64_t ticks){
    if(!ticks)return {};
    std::string f(7,'0');for(int i=6;i>=0;--i){f[static_cast<std::size_t>(i)]=static_cast<char>('0'+ticks%10);ticks/=10;}
    while(f.back()=='0')f.pop_back();
    return "."+f;
}
// bias：UTC−本地（100 奈秒），只用於 LOCAL。
inline std::string format_datetime(std::uint64_t ticks,std::uint32_t format,std::int64_t bias){
    std::int64_t local=static_cast<std::int64_t>(ticks);
    if(format==1){local-=bias;if(local<0 || static_cast<std::uint64_t>(local)>max_datetime_ticks){local=static_cast<std::int64_t>(ticks);format=0;}}
    const auto t=static_cast<std::uint64_t>(local);
    std::int64_t y;unsigned m,d;civil_from_days(static_cast<std::int64_t>(t/ticks_per_day)-epoch_days,y,m,d);
    const auto rest=t%ticks_per_day;const auto seconds=rest/ticks_per_second;
    std::string out=std::to_string(y);while(out.size()<4)out.insert(0,1,'0');
    out+="-"+two(m)+"-"+two(d)+"T"+two(static_cast<unsigned>(seconds/3600))+":"+two(static_cast<unsigned>(seconds/60%60))+":"+two(static_cast<unsigned>(seconds%60));
    out+=fraction(rest%ticks_per_second);
    if(format==0)out.push_back('Z');
    else if(format==1){
        const std::int64_t offset=-bias/600000000; // 分鐘
        out.push_back(offset<0?'-':'+');const auto a=static_cast<unsigned>(offset<0?-offset:offset);out+=two(a/60)+":"+two(a%60);
    }
    return out;
}
struct DateTime {std::uint64_t ticks{};std::uint32_t format{};};
inline unsigned digits_of(std::string_view s,std::size_t& i,std::size_t count){
    unsigned v=0;
    for(std::size_t k=0;k<count;++k,++i){if(i>=s.size() || s[i]<'0' || s[i]>'9')fail(e_invalid_format);v=v*10+static_cast<unsigned>(s[i]-'0');}
    return v;
}
inline std::uint64_t fraction_ticks(std::string_view s,std::size_t& i){
    if(i>=s.size() || s[i]!='.')return 0;
    ++i;std::uint64_t v=0;std::size_t n=0;
    while(i<s.size() && s[i]>='0' && s[i]<='9'){if(n<7){v=v*10+static_cast<unsigned>(s[i]-'0');++n;}else fail(e_invalid_format);++i;}
    if(!n)fail(e_invalid_format);
    while(n++<7)v*=10;
    return v;
}
inline bool leap(std::int64_t y){return (y%4==0 && y%100!=0) || y%400==0;}
// 文法：yyyy-MM-ddThh:mm:ss("." d1-7)? (Z | ±hh:mm)?
inline DateTime parse_datetime(std::string_view text){
    text=trim(text);std::size_t i=0;
    const unsigned y=digits_of(text,i,4);if(i>=text.size() || text[i++]!='-')fail(e_invalid_format);
    const unsigned m=digits_of(text,i,2);if(i>=text.size() || text[i++]!='-')fail(e_invalid_format);
    const unsigned d=digits_of(text,i,2);if(i>=text.size() || text[i++]!='T')fail(e_invalid_format);
    const unsigned hh=digits_of(text,i,2);if(i>=text.size() || text[i++]!=':')fail(e_invalid_format);
    const unsigned mm=digits_of(text,i,2);if(i>=text.size() || text[i++]!=':')fail(e_invalid_format);
    const unsigned ss=digits_of(text,i,2);const auto f=fraction_ticks(text,i);
    static constexpr unsigned month_days[]{31,28,31,30,31,30,31,31,30,31,30,31};
    if(!y || !m || m>12 || !d || d>month_days[m-1]+(m==2 && leap(y)) || hh>23 || mm>59 || ss>59)fail(e_invalid_format);
    std::int64_t ticks=(days_from_civil(y,m,d)+epoch_days)*static_cast<std::int64_t>(ticks_per_day)+
                       static_cast<std::int64_t>((hh*3600ULL+mm*60ULL+ss)*ticks_per_second+f);
    DateTime result;result.format=2;
    if(i<text.size()){
        if(text[i]=='Z'){++i;result.format=0;}
        else if(text[i]=='+' || text[i]=='-'){
            const bool minus=text[i++]=='-';const unsigned oh=digits_of(text,i,2);
            if(i>=text.size() || text[i++]!=':')fail(e_invalid_format);
            const unsigned om=digits_of(text,i,2);if(oh>14 || om>59)fail(e_invalid_format);
            const std::int64_t offset=(oh*60LL+om)*600000000LL;ticks+=minus?offset:-offset;result.format=1;
        }
    }
    if(i!=text.size())fail(e_invalid_format);
    if(ticks<0 || static_cast<std::uint64_t>(ticks)>max_datetime_ticks)fail(e_invalid_format);
    result.ticks=static_cast<std::uint64_t>(ticks);
    return result;
}
// timespan：[-][d.]hh:mm:ss[.fffffff]
inline std::string format_timespan(std::int64_t ticks){
    const bool negative=ticks<0;
    const auto a=negative?static_cast<std::uint64_t>(0)-static_cast<std::uint64_t>(ticks):static_cast<std::uint64_t>(ticks);
    std::string out=negative?"-":"";
    if(a>=ticks_per_day)out+=std::to_string(a/ticks_per_day)+".";
    const auto seconds=a%ticks_per_day/ticks_per_second;
    out+=two(static_cast<unsigned>(seconds/3600))+":"+two(static_cast<unsigned>(seconds/60%60))+":"+two(static_cast<unsigned>(seconds%60));
    return out+fraction(a%ticks_per_second);
}
inline std::int64_t parse_timespan(std::string_view text){
    text=trim(text);std::size_t i=0;bool negative=false;
    if(i<text.size() && (text[i]=='+' || text[i]=='-')){negative=text[i]=='-';++i;}
    unsigned __int128 days=0;
    const auto colon=text.find(':',i),dot=text.find('.',i);
    if(dot!=std::string_view::npos && colon!=std::string_view::npos && dot<colon){
        if(dot==i)fail(e_invalid_format);
        for(;i<dot;++i){if(text[i]<'0' || text[i]>'9')fail(e_invalid_format);days=days*10+static_cast<unsigned>(text[i]-'0');if(days>10675199)fail(e_numeric_overflow);}
        ++i;
    }
    const unsigned hh=digits_of(text,i,2);if(i>=text.size() || text[i++]!=':')fail(e_invalid_format);
    const unsigned mm=digits_of(text,i,2);if(i>=text.size() || text[i++]!=':')fail(e_invalid_format);
    const unsigned ss=digits_of(text,i,2);const auto f=fraction_ticks(text,i);
    if(i!=text.size() || hh>23 || mm>59 || ss>59)fail(e_invalid_format);
    const unsigned __int128 total=days*ticks_per_day+(hh*3600ULL+mm*60ULL+ss)*ticks_per_second+f;
    if(total>static_cast<unsigned __int128>(INT64_MAX)+(negative?1U:0U))fail(e_numeric_overflow);
    return negative?static_cast<std::int64_t>(-static_cast<__int128>(total)):static_cast<std::int64_t>(total);
}
// WS_DURATION｛negative, years, months, days, hours, minutes, seconds, milliseconds, ticks｝
struct Duration {bool negative{};std::uint32_t years{},months{},days{},hours{},minutes{},seconds{},milliseconds{},ticks{};};
inline std::string format_duration(const Duration& v){
    std::string out=v.negative?"-P":"P";
    if(v.years)out+=std::to_string(v.years)+"Y";
    if(v.months)out+=std::to_string(v.months)+"M";
    if(v.days)out+=std::to_string(v.days)+"D";
    const std::uint64_t sub=std::uint64_t{v.milliseconds}*10000+v.ticks;
    if(v.hours || v.minutes || v.seconds || sub){
        out+="T";
        if(v.hours)out+=std::to_string(v.hours)+"H";
        if(v.minutes)out+=std::to_string(v.minutes)+"M";
        if(v.seconds || sub)out+=std::to_string(v.seconds)+fraction(sub)+"S";
    }
    if(out.size()==(v.negative?2U:1U))out+="T0S";
    return out;
}
inline Duration parse_duration(std::string_view text){
    text=trim(text);std::size_t i=0;Duration v;
    if(i<text.size() && (text[i]=='-' || text[i]=='+')){v.negative=text[i]=='-';++i;}
    if(i>=text.size() || text[i++]!='P')fail(e_invalid_format);
    bool time=false,any=false;int last=-1; // 欄位順序：Y M D | H M S
    while(i<text.size()){
        if(text[i]=='T'){if(time)fail(e_invalid_format);time=true;++i;if(i==text.size())fail(e_invalid_format);continue;}
        std::uint64_t n=0;std::size_t start=i;
        while(i<text.size() && text[i]>='0' && text[i]<='9'){n=n*10+static_cast<unsigned>(text[i]-'0');if(n>UINT32_MAX)fail(e_numeric_overflow);++i;}
        if(i==start || i>=text.size())fail(e_invalid_format);
        std::uint64_t sub=0;
        if(text[i]=='.'){if(!time)fail(e_invalid_format);sub=fraction_ticks(text,i);if(i>=text.size() || text[i]!='S')fail(e_invalid_format);}
        const char unit=text[i++];int slot;
        if(!time)slot=unit=='Y'?0:unit=='M'?1:unit=='D'?2:-1;else slot=unit=='H'?3:unit=='M'?4:unit=='S'?5:-1;
        if(slot<0 || slot<=last)fail(e_invalid_format);
        last=slot;any=true;const auto value=static_cast<std::uint32_t>(n);
        switch(slot){case 0:v.years=value;break;case 1:v.months=value;break;case 2:v.days=value;break;case 3:v.hours=value;break;case 4:v.minutes=value;break;
            default:v.seconds=value;v.milliseconds=static_cast<std::uint32_t>(sub/10000);v.ticks=static_cast<std::uint32_t>(sub%10000);break;}
    }
    if(!any)fail(e_invalid_format);
    return v;
}

// 型別化文字轉成 XML 文字（UTF-8）。
inline std::string text_string(const Text& t,std::int64_t bias=0){
    switch(t.type){
    case TextType::utf8:return t.utf8.bytes;
    case TextType::utf16:return utf16le_to_utf8(t.bytes);
    case TextType::base64:return base64_encode(t.bytes);
    case TextType::boolean:return t.value?"true":"false";
    case TextType::int32:return std::to_string(static_cast<std::int32_t>(t.value));
    case TextType::int64:return std::to_string(static_cast<std::int64_t>(t.value));
    case TextType::uint64:return std::to_string(t.value);
    case TextType::float32:return format_real(t.real,true);
    case TextType::float64:return format_real(t.real,false);
    case TextType::decimal:return format_decimal(t.raw);
    case TextType::guid:return format_guid(t.raw);
    case TextType::unique_id:return "urn:uuid:"+format_guid(t.raw);
    case TextType::datetime:return format_datetime(t.value,t.format,bias);
    case TextType::timespan:return format_timespan(static_cast<std::int64_t>(t.value));
    case TextType::qname:return t.prefix.empty()?t.local.bytes:t.prefix.bytes+":"+t.local.bytes;
    case TextType::list:{
        std::string out;
        for(std::size_t i=0;i<t.items.size();++i){if(i)out.push_back(' ');out+=text_string(t.items[i],bias);}
        return out;
    }
    }
    fail(e_invalid_format);
}
// 文字值不是空字串（WsWriteText 等在根層級的檢查用）。
inline bool text_is_space(const Text& t){
    if(t.type==TextType::utf8)return all_space(t.utf8.bytes);
    if(t.type==TextType::utf16)return all_space(utf16le_to_utf8(t.bytes));
    if(t.type==TextType::base64)return t.bytes.empty();
    if(t.type==TextType::list)return std::all_of(t.items.begin(),t.items.end(),[](const Text& item){return text_is_space(item);});
    return false;
}

// ---- 命名空間範圍 ----
inline const Name& builtin_xml(){static const Name n{std::string(xml_namespace)};return n;}
inline const Name& builtin_xmlns(){static const Name n{std::string(xmlns_namespace)};return n;}
inline const Name& empty_name(){static const Name n;return n;}
struct Limits {std::uint32_t max_depth{32},max_attributes{128},max_namespaces{32};bool allow_fragment{};};
class Scope {
public:
    struct Binding {std::string prefix;Name ns;};
    std::vector<Binding> bindings;
    std::vector<std::size_t> marks;
    const Name* lookup(std::string_view prefix) const{
        for(auto it=bindings.rbegin();it!=bindings.rend();++it)if(it->prefix==prefix)return &it->ns;
        if(prefix=="xml")return &builtin_xml();
        if(prefix=="xmlns")return &builtin_xmlns();
        if(prefix.empty())return &empty_name();
        return nullptr;
    }
    // 目前繫結到 ns 的前置字元（不能被內層同名宣告遮蔽）；allow_default 為 FALSE 時略過預設命名空間。
    const std::string* prefix_of(std::string_view ns,bool allow_default) const{
        if(ns==xml_namespace){static const std::string x="xml";return &x;}
        if(ns==xmlns_namespace){static const std::string x="xmlns";return &x;}
        for(auto it=bindings.rbegin();it!=bindings.rend();++it){
            if(it->ns.bytes!=ns || (!allow_default && it->prefix.empty()))continue;
            const auto* current=lookup(it->prefix);
            if(current && current->bytes==ns)return &it->prefix;
        }
        if(allow_default && ns.empty()){
            const auto* current=lookup("");
            if(current && current->empty()){static const std::string none;return &none;}
        }
        return nullptr;
    }
    std::size_t depth() const{return marks.size();}
    void open(){marks.push_back(bindings.size());}
    void close(){if(!marks.empty()){bindings.resize(marks.back());marks.pop_back();}}
    void clear(){bindings.clear();marks.clear();}
    // 解析器讀到的元素：登錄 xmlns 宣告、解析元素與屬性的命名空間並檢查配額與重複。
    void enter(Node& element,const Limits& limits){
        if(depth()>=limits.max_depth)fail(e_quota_exceeded);
        if(element.attributes.size()>limits.max_attributes)fail(e_quota_exceeded);
        open();
        for(std::size_t i=0;i<element.attributes.size();++i){
            const auto& a=element.attributes[i];
            if(!a.xmlns)continue;
            if(a.prefix.bytes=="xmlns" || a.ns.bytes==xmlns_namespace)fail(e_invalid_format);
            if((a.prefix.bytes=="xml")!=(a.ns.bytes==xml_namespace))fail(e_invalid_format);
            if(!a.prefix.empty() && a.ns.empty())fail(e_invalid_format);
            for(std::size_t j=0;j<i;++j)if(element.attributes[j].xmlns && element.attributes[j].prefix==a.prefix)fail(e_invalid_format);
            bindings.push_back({a.prefix.bytes,a.ns});
        }
        if(bindings.size()>limits.max_namespaces)fail(e_quota_exceeded);
        const auto* ns=lookup(element.prefix.bytes);
        if(!ns || element.prefix.bytes=="xmlns")fail(e_invalid_format);
        element.ns=*ns;
        for(auto& a:element.attributes){
            if(a.xmlns)continue;
            if(a.prefix.empty())a.ns=Name{};
            else{const auto* bound=lookup(a.prefix.bytes);if(!bound || a.prefix.bytes=="xmlns")fail(e_invalid_format);a.ns=*bound;}
        }
        for(std::size_t i=0;i<element.attributes.size();++i)
            for(std::size_t j=0;j<i;++j){
                const auto& a=element.attributes[i];const auto& b=element.attributes[j];
                if(!a.xmlns && !b.xmlns && a.local==b.local && a.ns==b.ns)fail(e_invalid_format);
            }
    }
};

// ---- XML 緩衝區：BOF、內容、EOF 的節點串列；元素之後到對應的結束元素為其子節點，CDATA 到 CDATA 結束 ----
class Buffer {
public:
    struct Item {std::uint64_t id;Node node;};
    using iterator=std::list<Item>::iterator;
    // counter：所有緩衝區共用的節點序號計數器，不同緩衝區的序號不重疊，舊位置不會誤指到新緩衝區的節點；
    // limit：序號上限（32 位元客體的 WS_XML_NODE_POSITION.node 只有 32 位元），用盡時為 E_OUTOFMEMORY。
    explicit Buffer(std::uint64_t* counter=nullptr,std::uint64_t limit=~0ULL):counter_(counter),limit_(limit){
        add(items_.end(),Node::of(node_bof));add(items_.end(),Node::of(node_eof));
    }
    Buffer(const Buffer&)=delete;
    Buffer& operator=(const Buffer&)=delete;
    iterator add(iterator before,Node node){
        auto& next=counter_?*counter_:next_;
        if(next>=limit_)fail(e_out_of_memory);
        const auto id=++next;
        const auto it=items_.insert(before,Item{id,std::move(node)});
        index_.emplace(id,it);return it;
    }
    iterator bof(){return items_.begin();}
    iterator eof(){return std::prev(items_.end());}
    iterator end(){return items_.end();}
    std::optional<iterator> find(std::uint64_t id){
        const auto found=index_.find(id);
        if(found==index_.end())return std::nullopt;
        return found->second;
    }
    // 元素→對應的結束元素；CDATA→CDATA 結束；BOF→EOF；其他節點為自己。元素或 CDATA 還沒有結束節點（寫到一半）時沒有配對。
    std::optional<iterator> match(iterator start){
        const auto type=start->node.type;
        if(type==node_bof)return eof();
        if(type!=node_element && type!=node_cdata)return start;
        int depth=0;
        for(auto it=start;it!=eof();++it){
            const auto t=it->node.type;
            if(t==node_element || t==node_cdata)++depth;
            else if(t==node_end_element || t==node_end_cdata){if(!--depth)return it;}
        }
        return std::nullopt;
    }
    // 同 match；沒有配對時為 EOF 前的最後一個節點，std::next 的結果最多到 EOF。
    iterator closing(iterator start){
        if(const auto found=match(start))return *found;
        return std::prev(eof());
    }
    // 包含 node 的元素或 CDATA；位於根層級時為 BOF。
    iterator parent(iterator node){
        int depth=0;
        for(auto it=node;it!=items_.begin();){
            --it;
            const auto t=it->node.type;
            if(t==node_end_element || t==node_end_cdata)++depth;
            else if(t==node_element || t==node_cdata){if(!depth)return it;--depth;}
        }
        return items_.begin();
    }
    // 移除 [first, last]（含兩端）；BOF 與 EOF 不能移除。
    void remove(iterator first,iterator last){
        for(auto it=first;;++it){
            if(it==items_.end() || it->node.type==node_bof || it->node.type==node_eof)fail(e_invalid_operation);
            if(it==last)break;
        }
        const auto stop=std::next(last);
        for(auto it=first;it!=stop;){index_.erase(it->id);it=items_.erase(it);}
    }
    // 移除序號大於 snapshot 的節點（失敗的寫入撤回；序號由共用計數器單調配發）。BOF 與 EOF 保留。
    void discard_newer(std::uint64_t snapshot){
        for(auto it=items_.begin();it!=items_.end();){
            if(it->id>snapshot && it->node.type!=node_bof && it->node.type!=node_eof){index_.erase(it->id);it=items_.erase(it);}
            else ++it;
        }
    }
    // node 之前（不含 node）的命名空間範圍：祖先元素的 xmlns 宣告。
    Scope scope_before(iterator node){
        std::vector<iterator> ancestors;
        for(auto p=parent(node);p!=items_.begin();p=parent(p))ancestors.push_back(p);
        Scope scope;
        for(auto it=ancestors.rbegin();it!=ancestors.rend();++it){
            scope.open();
            for(const auto& a:(*it)->node.attributes)if(a.xmlns)scope.bindings.push_back({a.prefix.bytes,a.ns});
        }
        return scope;
    }
    std::size_t size() const{return items_.size();}
private:
    std::list<Item> items_;
    std::unordered_map<std::uint64_t,iterator> index_;
    std::uint64_t* counter_{};std::uint64_t limit_{},next_{};
};

} // namespace x64arm::wsxml
