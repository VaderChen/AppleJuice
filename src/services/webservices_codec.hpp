#pragma once
// webservices.dll 的編碼層：文字 XML（UTF-8／UTF-16LE／UTF-16BE）與 .NET Binary XML（MC-NBFX，字典為 MC-NBFS）的解析器、
// 對應的編碼器、RAW 編碼，以及寫出到 XML 緩衝區的目標；Writer 是 WsWrite* 共用的狀態機（命名空間、開始元素、屬性、CDATA）。
// 設計決策（官方文件沒有規定的部分）：
// - 文字解析：換行先依 XML 1.0 正規化成 LF；不支援 DTD 與一般處理指令（INVALID_FORMAT），XML 宣告只能在文件開頭且不回報成節點，
//   宣告的 encoding 必須與實際字元集相符。根層級的空白在 ALLOW_FRAGMENT 為 FALSE 時略過；空元素 <a/> 回報為 isEmpty 的元素加結束元素。
//   串流輸入中節點不完整時回 WS_E_QUOTA_EXCEEDED（需要更多 WsFillReader 資料），文字節點也要讀到下一個「<」或輸入結束才完整。
// - 二進位解析：Array 記錄展開成重複的「元素、文字、結束元素」；文字記錄的 WithEndElement 形式回報成文字加結束元素；
//   字典鍵為偶數時查靜態字典（索引＝鍵/2），奇數時查動態字典（索引＝(鍵-1)/2）；DateTime 的 kind 位元 1＝UTC、2＝LOCAL、0＝NONE。
//   二進位沒有空元素形式，isEmpty 一律為 FALSE。
// - 文字編碼：<a/> 形式；文字中的 & < > 與 CR 跳脫，屬性值另跳脫引號、TAB、LF；INDENT 以 CRLF 加「層數×INDENT」個空白縮排，
//   元素含文字時內部不縮排。屬性依加入順序寫出（開始元素自動加上的命名空間宣告在前）。
// - 二進位編碼：名稱的 WS_XML_STRING 指向寫入器的靜態字典時寫成字典記錄，已由動態字串回呼取得 ID 的寫成工作階段字典記錄（奇數鍵），
//   其他寫成內嵌字串；整數取能表示的最小記錄；文字後緊接結束元素時合併成 WithEndElement 形式（已送出的資料不再修改）。
//   CDATA 在二進位中寫成一般文字。
// - 寫入器自動產生的前置字元依序為 a～z、a1～z1、a2…，略過範圍內已使用的名稱。
#include "webservices_xml.hpp"
#include <deque>
#include <functional>
#include <map>
#include <memory>

namespace x64arm::wsxml {

inline void encode_utf8(std::string& out,std::uint32_t c){
    if(c<0x80)out.push_back(static_cast<char>(c));
    else if(c<0x800){out.push_back(static_cast<char>(0xC0|c>>6));out.push_back(static_cast<char>(0x80|(c&63)));}
    else if(c<0x10000){out.push_back(static_cast<char>(0xE0|c>>12));out.push_back(static_cast<char>(0x80|(c>>6&63)));out.push_back(static_cast<char>(0x80|(c&63)));}
    else{out.push_back(static_cast<char>(0xF0|c>>18));out.push_back(static_cast<char>(0x80|(c>>12&63)));out.push_back(static_cast<char>(0x80|(c>>6&63)));out.push_back(static_cast<char>(0x80|(c&63)));}
}
inline bool xml_char(std::uint32_t c){return c==9 || c==10 || c==13 || (c>=0x20 && c<=0xD7FF) || (c>=0xE000 && c<=0xFFFD) || (c>=0x10000 && c<=0x10FFFF);}
// NCName 的近似檢查：ASCII 部分依 XML 規則，非 ASCII 位元組一律接受。
inline bool ncname(std::string_view s){
    if(s.empty())return false;
    for(std::size_t i=0;i<s.size();++i){
        const auto c=static_cast<unsigned char>(s[i]);
        if(c>=0x80 || (c>='A' && c<='Z') || (c>='a' && c<='z') || c=='_')continue;
        if(i && ((c>='0' && c<='9') || c=='-' || c=='.'))continue;
        return false;
    }
    return true;
}
inline std::string qualified(const Name& prefix,const Name& local){return prefix.empty()?local.bytes:prefix.bytes+":"+local.bytes;}

// ---- 解析器 ----
using DictionaryLookup=std::function<std::optional<Name>(bool dynamic,std::uint32_t id)>;
class Source {
public:
    virtual ~Source()=default;
    virtual void feed(std::string_view raw)=0;  // 加入編碼後的位元組
    virtual void finish()=0;                    // 輸入結束
    virtual bool complete() const=0;
    virtual std::size_t unread() const=0;       // 尚未解析的位元組數
    virtual Node next()=0;                      // 下一個節點；資料不足且輸入未結束時為 WS_E_QUOTA_EXCEEDED
    virtual std::uint32_t charset() const{return 0;}
    virtual bool text_encoding() const{return false;}
};

class TextParser final:public Source {
public:
    TextParser(Limits limits,std::uint32_t charset,bool read_declaration,bool allow_invalid_references)
        :limits_(limits),charset_(charset),declaration_(read_declaration),invalid_references_(allow_invalid_references){}
    void feed(std::string_view raw) override{raw_.append(raw);decode();}
    void finish() override{complete_=true;decode();}
    bool complete() const override{return complete_;}
    std::size_t unread() const override{return raw_.size()+(text_.size()-pos_);}
    std::uint32_t charset() const override{return charset_?charset_:1;}
    bool text_encoding() const override{return true;}
    Node next() override{
        if(bad_)fail(e_invalid_format);
        if(!queue_.empty()){auto n=std::move(queue_.front());queue_.pop_front();return n;}
        if(!detected_)more();
        compact();
        for(;;){
            if(pos_>=text_.size()){
                if(!complete_)fail(e_quota_exceeded);
                if(!open_.empty())fail(e_invalid_format);
                return mark(Node::of(node_eof),pos_);
            }
            const auto start=pos_;
            if(text_[pos_]!='<'){
                const auto end=text_.find('<',pos_);
                const auto stop=end==std::string::npos?text_.size():end;
                const auto raw=std::string_view(text_).substr(pos_,stop-pos_);
                if(open_.empty() && !limits_.allow_fragment){
                    if(!all_space(raw))fail(e_invalid_format);
                    pos_=stop;started_=true;continue; // 根層級的空白不回報
                }
                if(end==std::string::npos && !complete_)fail(e_quota_exceeded);
                if(raw.find("]]>")!=std::string_view::npos)fail(e_invalid_format);
                Node n=Node::of(node_text);n.text=Text::from_utf8(unescape(raw,false));
                pos_=stop;started_=true;return mark(std::move(n),start);
            }
            if(starts(pos_,"<?")){
                const auto close=find(pos_+2,"?>");
                const auto body=std::string_view(text_).substr(pos_+2,close-pos_-2);
                if(started_ || body.size()<4 || body.substr(0,3)!="xml" || !is_space(body[3]))fail(e_invalid_format);
                if(!declaration_)fail(e_invalid_format);
                check_declaration(body.substr(3));
                pos_=close+2;started_=true;continue;
            }
            if(starts(pos_,"<!--")){
                const auto close=find(pos_+4,"-->");
                const auto body=std::string_view(text_).substr(pos_+4,close-pos_-4);
                if(body.find("--")!=std::string_view::npos || (!body.empty() && body.back()=='-'))fail(e_invalid_format);
                Node n=Node::of(node_comment);n.text=Text::from_utf8(checked(body));
                pos_=close+3;started_=true;return mark(std::move(n),start);
            }
            if(starts(pos_,"<![CDATA[")){
                if(open_.empty())fail(e_invalid_format);
                const auto close=find(pos_+9,"]]>");
                const auto body=std::string_view(text_).substr(pos_+9,close-pos_-9);
                if(!body.empty()){Node t=Node::of(node_text);t.text=Text::from_utf8(checked(body));queue_.push_back(std::move(t));}
                queue_.push_back(Node::of(node_end_cdata));
                pos_=close+3;started_=true;return mark(Node::of(node_cdata),start);
            }
            if(starts(pos_,"<!"))fail(e_invalid_format); // DTD 與其他宣告
            if(starts(pos_,"</")){
                const auto close=find(pos_+2,">");
                if(close==pos_+2 || is_space(text_[pos_+2]))fail(e_invalid_format);
                const auto name=trim(std::string_view(text_).substr(pos_+2,close-pos_-2));
                if(open_.empty() || name!=open_.back())fail(e_invalid_format);
                open_.pop_back();scope_.close();
                pos_=close+1;started_=true;return mark(Node::of(node_end_element),start);
            }
            return mark(start_tag(),start);
        }
    }
private:
    [[noreturn]] void more() const{fail(complete_?e_invalid_format:e_quota_exceeded);}
    bool starts(std::size_t at,std::string_view what) const{
        const auto have=std::string_view(text_).substr(at);
        if(have.size()<what.size()){if(!complete_ && have==what.substr(0,have.size()))fail(e_quota_exceeded);return false;}
        return have.substr(0,what.size())==what;
    }
    std::size_t find(std::size_t from,std::string_view what) const{
        const auto at=text_.find(what,from);
        if(at==std::string::npos)more();
        return at;
    }
    char at(std::size_t i) const{if(i>=text_.size())more();return text_[i];}
    std::string checked(std::string_view raw) const{
        for(const char c:raw){const auto u=static_cast<unsigned char>(u_char(c));if(u<0x20 && c!='\t' && c!='\n')fail(e_invalid_format);}
        if(!valid_utf8(raw))fail(e_invalid_format);
        return std::string(raw);
    }
    static unsigned char u_char(char c){return static_cast<unsigned char>(c);}
    std::string unescape(std::string_view raw,bool attribute) const{
        std::string out;out.reserve(raw.size());
        for(std::size_t i=0;i<raw.size();){
            const char c=raw[i];
            if(c=='&'){
                const auto semi=raw.find(';',i);
                if(semi==std::string_view::npos || semi==i+1)fail(e_invalid_format);
                const auto ref=raw.substr(i+1,semi-i-1);i=semi+1;
                if(ref=="lt")out.push_back('<');else if(ref=="gt")out.push_back('>');else if(ref=="amp")out.push_back('&');
                else if(ref=="quot")out.push_back('"');else if(ref=="apos")out.push_back('\'');
                else if(ref[0]=='#'){
                    const bool hex=ref.size()>1 && ref[1]=='x';std::size_t k=hex?2:1;
                    if(k>=ref.size())fail(e_invalid_format);
                    std::uint32_t v=0;
                    for(;k<ref.size();++k){
                        const char d=ref[k];int digit;
                        if(d>='0' && d<='9')digit=d-'0';
                        else if(hex && d>='a' && d<='f')digit=d-'a'+10;else if(hex && d>='A' && d<='F')digit=d-'A'+10;else fail(e_invalid_format);
                        v=v*(hex?16U:10U)+static_cast<std::uint32_t>(digit);if(v>0x10FFFF)fail(e_invalid_format);
                    }
                    const bool allowed=xml_char(v) || (invalid_references_ && v && !(v>=0xD800 && v<=0xDFFF));
                    if(!allowed)fail(e_invalid_format);
                    encode_utf8(out,v);
                }else fail(e_invalid_format);
                continue;
            }
            if(u_char(c)<0x20 && c!='\t' && c!='\n')fail(e_invalid_format);
            out.push_back(attribute && (c=='\t' || c=='\n')?' ':c);++i;
        }
        if(!valid_utf8(out))fail(e_invalid_format);
        return out;
    }
    void split(std::string_view qname,Name& prefix,Name& local) const{
        const auto colon=qname.find(':');
        if(colon==std::string_view::npos){if(!ncname(qname))fail(e_invalid_format);prefix=Name{};local=Name(std::string(qname));return;}
        const auto p=qname.substr(0,colon),l=qname.substr(colon+1);
        if(!ncname(p) || !ncname(l))fail(e_invalid_format);
        prefix=Name(std::string(p));local=Name(std::string(l));
    }
    std::size_t name_end(std::size_t i) const{
        for(;;++i){const char c=at(i);if(is_space(c) || c=='=' || c=='>' || c=='/' || c=='<' || c=='"' || c=='\'')return i;}
    }
    Node start_tag(){
        std::size_t p=pos_+1;
        const auto end_of_name=name_end(p);
        const std::string qname=text_.substr(p,end_of_name-p);p=end_of_name;
        Node element=Node::of(node_element);split(qname,element.prefix,element.local);
        for(;;){
            const bool spaced=is_space(at(p));
            while(is_space(at(p)))++p;
            const char c=at(p);
            if(c=='>'){++p;break;}
            if(c=='/'){if(at(p+1)!='>')fail(e_invalid_format);p+=2;element.empty=true;break;}
            if(!spaced)fail(e_invalid_format);
            const auto attribute_end=name_end(p);
            const auto name=std::string_view(text_).substr(p,attribute_end-p);p=attribute_end;
            while(is_space(at(p)))++p;
            if(at(p)!='=')fail(e_invalid_format);
            ++p;while(is_space(at(p)))++p;
            const char quote=at(p);if(quote!='"' && quote!='\'')fail(e_invalid_format);
            const auto close=text_.find(quote,p+1);if(close==std::string::npos)more();
            const auto raw=std::string_view(text_).substr(p+1,close-p-1);
            if(raw.find('<')!=std::string_view::npos)fail(e_invalid_format);
            p=close+1;
            Attribute a;a.single_quote=quote=='\'';
            if(name=="xmlns"){a.xmlns=true;a.ns=Name(unescape(raw,true));}
            else{
                Name prefix,local;split(name,prefix,local);
                if(prefix.bytes=="xmlns"){a.xmlns=true;a.prefix=std::move(local);a.ns=Name(unescape(raw,true));}
                else{a.prefix=std::move(prefix);a.local=std::move(local);a.value=Text::from_utf8(unescape(raw,true));}
            }
            element.attributes.push_back(std::move(a));
        }
        if(open_.empty() && root_seen_ && !limits_.allow_fragment)fail(e_invalid_format);
        scope_.enter(element,limits_);
        if(element.empty){scope_.close();queue_.push_back(Node::of(node_end_element));}
        else open_.push_back(qname);
        root_seen_=true;started_=true;pos_=p;
        return element;
    }
    void check_declaration(std::string_view body) const{
        // version="1.0" [encoding="…"] [standalone="yes|no"]，順序固定
        std::vector<std::pair<std::string,std::string>> items;
        std::size_t i=0;
        for(;;){
            while(i<body.size() && is_space(body[i]))++i;
            if(i>=body.size())break;
            const auto eq=body.find('=',i);if(eq==std::string_view::npos)fail(e_invalid_format);
            const auto name=trim(body.substr(i,eq-i));
            std::size_t q=eq+1;while(q<body.size() && is_space(body[q]))++q;
            if(q>=body.size() || (body[q]!='"' && body[q]!='\''))fail(e_invalid_format);
            const auto close=body.find(body[q],q+1);if(close==std::string_view::npos)fail(e_invalid_format);
            items.emplace_back(std::string(name),std::string(body.substr(q+1,close-q-1)));i=close+1;
        }
        static constexpr std::string_view order[]{"version","encoding","standalone"};
        std::size_t slot=0;
        for(const auto& [name,value]:items){
            while(slot<3 && order[slot]!=name)++slot;
            if(slot==3)fail(e_invalid_format);
            if(name=="version" && value!="1.0")fail(e_invalid_format);
            if(name=="standalone" && value!="yes" && value!="no")fail(e_invalid_format);
            if(name=="encoding"){
                std::string lower=value;for(auto& c:lower)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
                const bool ok=charset()==1?lower=="utf-8":(lower=="utf-16" || lower==(charset()==2?"utf-16le":"utf-16be"));
                if(!ok)fail(e_invalid_format);
            }
            ++slot;
        }
        if(items.empty() || items.front().first!="version")fail(e_invalid_format);
    }
    void decode(){
        if(!detected_){
            const auto b=[&](std::size_t i)->int{return i<raw_.size()?static_cast<std::uint8_t>(raw_[i]):-1;};
            if(raw_.size()<3 && !complete_)return;
            if(!charset_){
                if(b(0)==0xEF && b(1)==0xBB && b(2)==0xBF){charset_=1;raw_.erase(0,3);}
                else if(b(0)==0xFF && b(1)==0xFE){charset_=2;raw_.erase(0,2);}
                else if(b(0)==0xFE && b(1)==0xFF){charset_=3;raw_.erase(0,2);}
                else if(b(0)==0x3C && b(1)==0x00)charset_=2;
                else if(b(0)==0x00 && b(1)==0x3C)charset_=3;
                else charset_=1;
            }else if(charset_==1 && b(0)==0xEF && b(1)==0xBB && b(2)==0xBF)raw_.erase(0,3);
            else if(charset_==2 && b(0)==0xFF && b(1)==0xFE)raw_.erase(0,2);
            else if(charset_==3 && b(0)==0xFE && b(1)==0xFF)raw_.erase(0,2);
            detected_=true;
        }
        if(charset_==1){append(raw_);raw_.clear();return;}
        std::string utf8;std::size_t i=0;
        const auto unit=[&](std::size_t k){
            const auto lo=static_cast<std::uint8_t>(raw_[k]),hi=static_cast<std::uint8_t>(raw_[k+1]);
            return charset_==2?static_cast<std::uint32_t>(lo|hi<<8):static_cast<std::uint32_t>(lo<<8|hi);};
        while(i+2<=raw_.size()){
            std::uint32_t c=unit(i);
            if(c>=0xD800 && c<=0xDBFF){
                if(i+4>raw_.size())break;
                const auto low=unit(i+2);if(low<0xDC00 || low>0xDFFF){bad_=true;break;}
                c=0x10000+((c-0xD800)<<10)+(low-0xDC00);i+=4;
            }else if(c>=0xDC00 && c<=0xDFFF){bad_=true;break;}
            else i+=2;
            encode_utf8(utf8,c);
        }
        raw_.erase(0,i);
        if(complete_ && !raw_.empty())bad_=true; // 奇數位元組或不成對的 surrogate
        append(utf8);
    }
    void append(std::string_view bytes){
        for(const char c:bytes){
            if(cr_){cr_=false;if(c=='\n')continue;}
            if(c=='\r'){text_.push_back('\n');cr_=true;}else text_.push_back(c);
        }
    }
    Node mark(Node n,std::size_t start){
        for(;tracked_<start;++tracked_){
            const auto c=static_cast<unsigned char>(text_[tracked_]);
            if(c=='\n'){++row_;column_=0;}else if((c&0xC0)!=0x80)++column_;
        }
        n.row=row_;n.column=column_;return n;
    }
    void compact(){
        if(pos_<65536 || !queue_.empty())return;
        (void)mark(Node{},pos_);
        text_.erase(0,pos_);tracked_-=pos_;pos_=0;
    }
    Limits limits_;std::uint32_t charset_;bool declaration_,invalid_references_;
    bool complete_{},detected_{},bad_{},cr_{},started_{},root_seen_{};
    std::string raw_,text_;std::size_t pos_{},tracked_{};std::uint64_t row_{},column_{};
    std::deque<Node> queue_;std::vector<std::string> open_;Scope scope_;
};

class BinaryParser final:public Source {
public:
    BinaryParser(Limits limits,DictionaryLookup lookup):limits_(limits),lookup_(std::move(lookup)){}
    void feed(std::string_view raw) override{data_.append(raw);}
    void finish() override{complete_=true;}
    bool complete() const override{return complete_;}
    std::size_t unread() const override{return data_.size()-pos_;}
    Node next() override{
        if(!queue_.empty()){auto n=std::move(queue_.front());queue_.pop_front();return n;}
        if(pos_>=65536){data_.erase(0,pos_);pos_=0;}
        for(;;){
            std::size_t p=pos_;
            if(p>=data_.size()){
                if(!complete_)fail(e_quota_exceeded);
                if(depth_)fail(e_invalid_format);
                return Node::of(node_eof);
            }
            const auto b=byte(p);
            if(b==0x01){
                if(!depth_)fail(e_invalid_format);
                --depth_;scope_.close();pos_=p;return Node::of(node_end_element);
            }
            if(b==0x02){
                auto value=bytes(p,mb32(p));if(!valid_utf8(value))fail(e_invalid_format);
                Node n=Node::of(node_comment);n.text=Text::from_utf8(std::move(value));pos_=p;return n;
            }
            if(b==0x03){
                array(p);pos_=p;
                if(queue_.empty())continue;
                auto n=std::move(queue_.front());queue_.pop_front();return n;
            }
            if(b>=0x40 && b<=0x77){
                auto e=element_record(p,b);
                if(!depth_ && root_seen_ && !limits_.allow_fragment)fail(e_invalid_format);
                enter(e);++depth_;root_seen_=true;pos_=p;return e;
            }
            if(b>=0x80 && b<=0xBD){
                bool end=(b&1)!=0;
                auto t=text_record(p,static_cast<std::uint8_t>(b&0xFE),end);
                if(t.type==TextType::qname)resolve(t);
                if(!depth_){
                    if(end)fail(e_invalid_format);
                    if(!limits_.allow_fragment){if(!text_is_space(t))fail(e_invalid_format);pos_=p;continue;}
                }
                Node n=Node::of(node_text);n.text=std::move(t);
                if(end){--depth_;scope_.close();queue_.push_back(Node::of(node_end_element));}
                pos_=p;return n;
            }
            fail(e_invalid_format);
        }
    }
private:
    [[noreturn]] void more() const{fail(complete_?e_invalid_format:e_quota_exceeded);}
    void need(std::size_t p,std::uint64_t n) const{if(p>data_.size() || data_.size()-p<n)more();}
    std::uint8_t byte(std::size_t& p) const{need(p,1);return static_cast<std::uint8_t>(data_[p++]);}
    std::uint32_t mb32(std::size_t& p) const{
        std::uint32_t v=0;
        for(int i=0;i<5;++i){
            const auto b=byte(p);
            if(i==4 && (b&0xF8))fail(e_invalid_format);
            v|=static_cast<std::uint32_t>(b&0x7F)<<(7*i);
            if(!(b&0x80))return v;
        }
        fail(e_invalid_format);
    }
    std::uint64_t le(std::size_t& p,unsigned n) const{
        need(p,n);std::uint64_t v=0;
        for(unsigned i=0;i<n;++i)v|=std::uint64_t{static_cast<std::uint8_t>(data_[p+i])}<<(8*i);
        p+=n;return v;
    }
    std::string bytes(std::size_t& p,std::uint64_t n) const{
        if(n>(1ULL<<30))fail(e_invalid_format);
        need(p,n);std::string s=data_.substr(p,static_cast<std::size_t>(n));p+=static_cast<std::size_t>(n);return s;
    }
    Name inline_name(std::size_t& p) const{auto s=bytes(p,mb32(p));if(!valid_utf8(s))fail(e_invalid_format);return Name(std::move(s));}
    Name dictionary_name(std::size_t& p) const{
        const auto key=mb32(p);
        auto found=lookup_?lookup_((key&1U)!=0,key>>1):std::nullopt;
        if(!found)fail(e_invalid_format);
        return *found;
    }
    static Name letter(unsigned index){return Name(std::string(1,static_cast<char>('a'+index)));}
    void resolve(Text& t) const{
        const auto* ns=scope_.lookup(t.prefix.bytes);if(!ns)fail(e_invalid_format);
        t.ns=*ns;
    }
    void enter(Node& e){
        scope_.enter(e,limits_);
        for(auto& a:e.attributes){
            if(a.xmlns)continue;
            if(a.value.type==TextType::qname)resolve(a.value);
            else if(a.value.type==TextType::list)for(auto& item:a.value.items)if(item.type==TextType::qname)resolve(item);
        }
    }
    // defer：屬性值，QName（含清單內的）等元素的 xmlns 登錄後由 enter 解析。
    Text text_record(std::size_t& p,std::uint8_t type,bool& end,bool defer=false) const{
        Text t;
        const auto chars=[&](std::uint64_t n){t=Text::from_utf8(bytes(p,n));if(!valid_utf8(t.utf8.bytes))fail(e_invalid_format);};
        const auto unicode=[&](std::uint64_t n){if(n&1)fail(e_invalid_format);t.type=TextType::utf16;t.bytes=bytes(p,n);};
        const auto raw16=[&](TextType kind){t.type=kind;need(p,16);std::memcpy(t.raw.data(),data_.data()+p,16);p+=16;};
        switch(type){
        case 0x80:t.type=TextType::int32;t.value=0;break;
        case 0x82:t.type=TextType::int32;t.value=1;break;
        case 0x84:t.type=TextType::boolean;t.value=0;break;
        case 0x86:t.type=TextType::boolean;t.value=1;break;
        case 0x88:t.type=TextType::int32;t.value=static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(le(p,1))));break;
        case 0x8A:t.type=TextType::int32;t.value=static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(le(p,2))));break;
        case 0x8C:t.type=TextType::int32;t.value=static_cast<std::uint32_t>(le(p,4));break;
        case 0x8E:t.type=TextType::int64;t.value=le(p,8);break;
        case 0x90:{t.type=TextType::float32;const auto v=static_cast<std::uint32_t>(le(p,4));float f;std::memcpy(&f,&v,4);t.real=f;break;}
        case 0x92:{t.type=TextType::float64;const auto v=le(p,8);std::memcpy(&t.real,&v,8);break;}
        case 0x94:raw16(TextType::decimal);break;
        case 0x96:{
            const auto v=le(p,8);t.type=TextType::datetime;t.value=v&0x3FFFFFFFFFFFFFFFULL;
            const auto kind=v>>62;t.format=kind==1?0U:kind==2?1U:2U;
            if(kind==3 || t.value>max_datetime_ticks)fail(e_invalid_format);
            break;
        }
        case 0x98:chars(le(p,1));break;
        case 0x9A:chars(le(p,2));break;
        case 0x9C:{const auto n=static_cast<std::int32_t>(le(p,4));if(n<0)fail(e_invalid_format);chars(static_cast<std::uint64_t>(n));break;}
        case 0x9E:t=Text::from_bytes(bytes(p,le(p,1)));break;
        case 0xA0:t=Text::from_bytes(bytes(p,le(p,2)));break;
        case 0xA2:{const auto n=static_cast<std::int32_t>(le(p,4));if(n<0)fail(e_invalid_format);t=Text::from_bytes(bytes(p,static_cast<std::uint64_t>(n)));break;}
        case 0xA4:{
            if(end)fail(e_invalid_format);
            t.type=TextType::list;
            for(;;){
                const auto item=byte(p);
                if((item&0xFE)==0xA6){end=(item&1)!=0;break;}
                if(item<0x80 || item>0xBD || (item&1) || item==0xA4)fail(e_invalid_format);
                bool inner=false;t.items.push_back(text_record(p,item,inner,defer));
                if(!defer && t.items.back().type==TextType::qname)resolve(t.items.back());
                if(t.items.size()>65536)fail(e_quota_exceeded);
            }
            break;
        }
        case 0xA8:t=Text::from_utf8({});break;
        case 0xAA:t.type=TextType::utf8;t.utf8=dictionary_name(p);break;
        case 0xAC:raw16(TextType::unique_id);break;
        case 0xAE:t.type=TextType::timespan;t.value=le(p,8);break;
        case 0xB0:raw16(TextType::guid);break;
        case 0xB2:t.type=TextType::uint64;t.value=le(p,8);break;
        case 0xB4:{const auto v=le(p,1);if(v>1)fail(e_invalid_format);t.type=TextType::boolean;t.value=v;break;}
        case 0xB6:unicode(le(p,1));break;
        case 0xB8:unicode(le(p,2));break;
        case 0xBA:{const auto n=static_cast<std::int32_t>(le(p,4));if(n<0)fail(e_invalid_format);unicode(static_cast<std::uint64_t>(n));break;}
        case 0xBC:{
            const auto index=le(p,1);if(index>25)fail(e_invalid_format);
            t.type=TextType::qname;t.prefix=letter(static_cast<unsigned>(index));t.local=dictionary_name(p);break; // 命名空間由呼叫端解析
        }
        default:fail(e_invalid_format);
        }
        return t;
    }
    Attribute attribute_record(std::size_t& p,std::uint8_t b) const{
        Attribute a;
        const auto value=[&]{
            const auto type=byte(p);
            if(type<0x80 || type>0xBD || (type&1))fail(e_invalid_format);
            bool end=false;auto v=text_record(p,type,end,true);if(end)fail(e_invalid_format);
            return v;};
        switch(b){
        case 0x04:a.local=inline_name(p);a.value=value();break;
        case 0x05:a.prefix=inline_name(p);a.local=inline_name(p);a.value=value();break;
        case 0x06:a.local=dictionary_name(p);a.value=value();break;
        case 0x07:a.prefix=inline_name(p);a.local=dictionary_name(p);a.value=value();break;
        case 0x08:a.xmlns=true;a.ns=inline_name(p);break;
        case 0x09:a.xmlns=true;a.prefix=inline_name(p);a.ns=inline_name(p);break;
        case 0x0A:a.xmlns=true;a.ns=dictionary_name(p);break;
        case 0x0B:a.xmlns=true;a.prefix=inline_name(p);a.ns=dictionary_name(p);break;
        default:
            if(b>=0x0C && b<=0x25){a.prefix=letter(b-0x0CU);a.local=dictionary_name(p);a.value=value();}
            else if(b>=0x26 && b<=0x3F){a.prefix=letter(b-0x26U);a.local=inline_name(p);a.value=value();}
            else fail(e_invalid_format);
        }
        return a;
    }
    Node element_record(std::size_t& p,std::uint8_t b) const{
        Node e=Node::of(node_element);
        if(b==0x40)e.local=inline_name(p);
        else if(b==0x41){e.prefix=inline_name(p);e.local=inline_name(p);}
        else if(b==0x42)e.local=dictionary_name(p);
        else if(b==0x43){e.prefix=inline_name(p);e.local=dictionary_name(p);}
        else if(b>=0x44 && b<=0x5D){e.prefix=letter(b-0x44U);e.local=dictionary_name(p);}
        else{e.prefix=letter(b-0x5EU);e.local=inline_name(p);}
        if(!ncname(e.local.bytes) || (!e.prefix.empty() && !ncname(e.prefix.bytes)))fail(e_invalid_format);
        for(;;){
            need(p,1); // 看到下一筆記錄才知道屬性是否結束
            const auto next=static_cast<std::uint8_t>(data_[p]);
            if(next<0x04 || next>0x3F)break;
            ++p;e.attributes.push_back(attribute_record(p,next));
            if(e.attributes.size()>limits_.max_attributes)fail(e_quota_exceeded);
        }
        return e;
    }
    void array(std::size_t& p){
        const auto b=byte(p);if(b<0x40 || b>0x77)fail(e_invalid_format);
        const auto element=element_record(p,b);
        if(byte(p)!=0x01)fail(e_invalid_format);
        const auto type=byte(p);unsigned size;
        switch(type){
        case 0xB5:size=1;break;case 0x8B:size=2;break;case 0x8D:case 0x91:size=4;break;
        case 0x8F:case 0x93:case 0x97:case 0xAF:size=8;break;case 0x95:case 0xB1:size=16;break;
        default:fail(e_invalid_format);
        }
        const auto count=mb32(p);need(p,std::uint64_t{count}*size);
        if(!depth_ && count && (root_seen_ || count>1) && !limits_.allow_fragment)fail(e_invalid_format);
        if(depth_>=limits_.max_depth && count)fail(e_quota_exceeded);
        for(std::uint32_t i=0;i<count;++i){
            Node copy=element;enter(copy);queue_.push_back(std::move(copy));
            bool end=false;Node t=Node::of(node_text);t.text=text_record(p,static_cast<std::uint8_t>(type&0xFE),end);
            queue_.push_back(std::move(t));queue_.push_back(Node::of(node_end_element));scope_.close();
        }
        if(count)root_seen_=true;
    }
    Limits limits_;DictionaryLookup lookup_;
    std::string data_;std::size_t pos_{};bool complete_{},root_seen_{};std::size_t depth_{};
    std::deque<Node> queue_;Scope scope_;
};

// RAW：整個輸入是根層級的 base64 文字（以位元組保存）。
class RawParser final:public Source {
public:
    void feed(std::string_view raw) override{data_.append(raw);}
    void finish() override{complete_=true;}
    bool complete() const override{return complete_;}
    std::size_t unread() const override{return data_.size();}
    Node next() override{
        if(!data_.empty()){Node n=Node::of(node_text);n.text=Text::from_bytes(std::move(data_));data_.clear();return n;}
        if(!complete_)fail(e_quota_exceeded);
        return Node::of(node_eof);
    }
private:
    std::string data_;bool complete_{};
};

// ---- 編碼器與寫出目標 ----
class Encoder {
public:
    virtual ~Encoder()=default;
    virtual void start(const Node& element,bool empty,std::size_t depth)=0; // depth：祖先元素數
    virtual void end(const Node& element,std::size_t depth)=0;
    virtual void text(const Text& value,std::size_t depth)=0;
    virtual void comment(std::string_view value,std::size_t depth)=0;
    virtual void cdata(bool start)=0;
    virtual void settle(){}                                    // 結束進行中的 base64 段落
    virtual std::size_t flushable() const{return out.size();}  // 可以送出的位元組
    virtual void consume(std::size_t n){out.erase(0,n);}
    virtual std::size_t close_cost(const Node&) const{return 0;}
    virtual std::string snapshot() const{return out;}            // 目前輸出（含尚未結束的 base64 段落），不改變狀態
    std::string out;
};

class TextEncoder final:public Encoder {
public:
    TextEncoder(std::uint32_t charset,std::uint32_t indent,std::int64_t bias,bool invalid_references)
        :charset_(charset==2 || charset==3?charset:1),indent_(indent),bias_(bias),invalid_references_(invalid_references){}
    void declaration(){put(charset_==1?"<?xml version=\"1.0\" encoding=\"utf-8\"?>":"<?xml version=\"1.0\" encoding=\"utf-16\"?>");any_=true;}
    void start(const Node& e,bool empty,std::size_t depth) override{
        settle();
        if(!stack_.empty())stack_.back().child=true;
        newline(depth);
        std::string s="<"+qualified(e.prefix,e.local);
        for(const auto& a:e.attributes){
            const char quote=a.single_quote?'\'':'"';
            if(a.xmlns){s+=a.prefix.empty()?" xmlns=":" xmlns:"+a.prefix.bytes+"=";s.push_back(quote);s+=escape(a.ns.bytes,quote);}
            else{s.push_back(' ');s+=qualified(a.prefix,a.local);s.push_back('=');s.push_back(quote);s+=escape(text_string(a.value,bias_),quote);}
            s.push_back(quote);
        }
        s+=empty?"/>":">";put(s);any_=true;
        if(!empty)stack_.push_back({});
    }
    void end(const Node& e,std::size_t depth) override{
        settle();
        if(!stack_.empty()){const auto frame=stack_.back();stack_.pop_back();if(frame.child && !frame.text)newline(depth);}
        put("</"+qualified(e.prefix,e.local)+">");
    }
    void text(const Text& t,std::size_t) override{
        if(!stack_.empty())stack_.back().text=true;
        any_=true;
        if(cdata_){
            settle();const auto s=text_string(t,bias_);
            for(const char c:s)if(static_cast<unsigned char>(c)<0x20 && c!='\t' && c!='\n' && c!='\r')fail(e_invalid_format);
            put(s);return;
        }
        if(t.type==TextType::base64){
            carry_+=t.bytes;const auto whole=carry_.size()/3*3;
            put(base64_encode(std::string_view(carry_).substr(0,whole)));carry_.erase(0,whole);return;
        }
        settle();put(escape(text_string(t,bias_),0));
    }
    void comment(std::string_view value,std::size_t depth) override{
        settle();if(!stack_.empty())stack_.back().child=true;
        newline(depth);put("<!--");put(value);put("-->");any_=true;
    }
    void cdata(bool start) override{settle();if(!stack_.empty())stack_.back().text=true;put(start?"<![CDATA[":"]]>");cdata_=start;any_=true;}
    void settle() override{if(!carry_.empty()){put(base64_encode(carry_));carry_.clear();}}
    std::string snapshot() const override{
        if(carry_.empty())return out;
        const auto tail=base64_encode(carry_);
        if(charset_==1)return out+tail;
        auto units=utf8_to_utf16le(tail);
        if(charset_==3)for(std::size_t i=0;i+1<units.size();i+=2)std::swap(units[i],units[i+1]);
        return out+units;
    }
    std::size_t close_cost(const Node& e) const override{return (qualified(e.prefix,e.local).size()+3)*(charset_==1?1U:2U);}
    std::uint32_t charset() const{return charset_;}
    // quote 為 0 時是元素內容。XML 不允許的控制字元在 ALLOW_INVALID_CHARACTER_REFERENCES 時寫成字元參照，否則為 WS_E_INVALID_FORMAT。
    std::string escape(std::string_view s,char quote) const{
        std::string out;out.reserve(s.size());
        for(const char c:s){
            const auto u=static_cast<unsigned char>(c);
            if(u<0x20 && c!='\t' && c!='\n' && c!='\r'){
                if(!invalid_references_ || !u)fail(e_invalid_format);
                static constexpr char hex[]="0123456789ABCDEF";
                out+="&#x";if(u>=16)out.push_back(hex[u>>4]);out.push_back(hex[u&15]);out.push_back(';');continue;
            }
            switch(c){
            case '&':out+="&amp;";break;
            case '<':out+="&lt;";break;
            case '>':out+="&gt;";break;
            case '\r':out+="&#xD;";break;
            case '"':out+=quote=='"'?"&quot;":"\"";break;
            case '\'':out+=quote=='\''?"&apos;":"'";break;
            case '\t':out+=quote?"&#x9;":"\t";break;
            case '\n':out+=quote?"&#xA;":"\n";break;
            default:out.push_back(c);
            }
        }
        return out;
    }
private:
    struct Frame {bool child{},text{};};
    void newline(std::size_t depth){
        if(!indent_ || !any_ || (!stack_.empty() && stack_.back().text))return;
        std::string s="\r\n";s.append(depth*indent_,' ');put(s);
    }
    void put(std::string_view utf8){
        if(charset_==1){out.append(utf8);return;}
        auto units=utf8_to_utf16le(utf8);
        if(charset_==3)for(std::size_t i=0;i+1<units.size();i+=2)std::swap(units[i],units[i+1]);
        out+=units;
    }
    std::uint32_t charset_,indent_;std::int64_t bias_;bool invalid_references_;
    std::vector<Frame> stack_;std::string carry_;bool cdata_{},any_{};
};

class BinaryEncoder final:public Encoder {
public:
    explicit BinaryEncoder(std::uint64_t static_dictionary):static_(static_dictionary){}
    std::map<std::string,std::uint32_t,std::less<>> session; // 動態字串回呼取得的工作階段 ID
    std::uint64_t static_dictionary() const{return static_;}
    void start(const Node& e,bool empty,std::size_t) override{
        last_text_=npos;
        const auto key=dictionary_key(e.local);const auto letter=single_letter(e.prefix);
        if(e.prefix.empty()){if(key){put(0x42);mb32(*key);}else{put(0x40);name(e.local);}}
        else if(letter){if(key){put(0x44 + *letter);mb32(*key);}else{put(0x5E + *letter);name(e.local);}}
        else if(key){put(0x43);name(e.prefix);mb32(*key);}
        else{put(0x41);name(e.prefix);name(e.local);}
        for(const auto& a:e.attributes)attribute(a);
        if(empty)put(0x01);
    }
    void end(const Node&,std::size_t) override{
        if(last_text_!=npos)out[last_text_]=static_cast<char>(out[last_text_]+1);else put(0x01);
        last_text_=npos;
    }
    void text(const Text& t,std::size_t) override{last_text_=record(t);}
    void comment(std::string_view value,std::size_t) override{last_text_=npos;put(0x02);mb32(static_cast<std::uint32_t>(value.size()));out.append(value);}
    void cdata(bool) override{}
    std::size_t flushable() const override{return last_text_==npos?out.size():last_text_;}
    void consume(std::size_t n) override{out.erase(0,n);if(last_text_!=npos)last_text_-=n;}
    std::size_t close_cost(const Node&) const override{return 1;}
private:
    static constexpr std::size_t npos=std::string::npos;
    void put(unsigned b){out.push_back(static_cast<char>(b));}
    void le(std::uint64_t v,unsigned n){for(unsigned i=0;i<n;++i)put(static_cast<unsigned>(v>>(8*i))&0xFF);}
    void mb32(std::uint32_t v){do{const unsigned b=v&0x7F;v>>=7;put(v?b|0x80:b);}while(v);}
    void name(const Name& n){mb32(static_cast<std::uint32_t>(n.bytes.size()));out+=n.bytes;}
    std::optional<std::uint32_t> dictionary_key(const Name& n) const{
        if(static_ && n.dictionary==static_)return n.id*2;
        if(n.dictionary)if(const auto found=session.find(n.bytes);found!=session.end())return found->second*2+1;
        return std::nullopt;
    }
    static std::optional<unsigned> single_letter(const Name& prefix){
        if(prefix.bytes.size()==1 && prefix.bytes[0]>='a' && prefix.bytes[0]<='z')return static_cast<unsigned>(prefix.bytes[0]-'a');
        return std::nullopt;
    }
    void attribute(const Attribute& a){
        if(a.xmlns){
            const auto key=dictionary_key(a.ns);
            if(a.prefix.empty()){if(key){put(0x0A);mb32(*key);}else{put(0x08);name(a.ns);}}
            else if(key){put(0x0B);name(a.prefix);mb32(*key);}
            else{put(0x09);name(a.prefix);name(a.ns);}
            return;
        }
        const auto key=dictionary_key(a.local);const auto letter=single_letter(a.prefix);
        if(a.prefix.empty()){if(key){put(0x06);mb32(*key);}else{put(0x04);name(a.local);}}
        else if(letter){if(key){put(0x0C+*letter);mb32(*key);}else{put(0x26+*letter);name(a.local);}}
        else if(key){put(0x07);name(a.prefix);mb32(*key);}
        else{put(0x05);name(a.prefix);name(a.local);}
        (void)record(a.value);
    }
    void integer(std::int64_t v){
        if(v==0)put(0x80);else if(v==1)put(0x82);
        else if(v>=-128 && v<=127){put(0x88);le(static_cast<std::uint64_t>(v),1);}
        else if(v>=-32768 && v<=32767){put(0x8A);le(static_cast<std::uint64_t>(v),2);}
        else if(v>=INT32_MIN && v<=INT32_MAX){put(0x8C);le(static_cast<std::uint64_t>(v),4);}
        else{put(0x8E);le(static_cast<std::uint64_t>(v),8);}
    }
    void chars(std::string_view s,unsigned base){ // base：0x98（UTF-8）、0xB6（UTF-16 位元組數）、0x9E（位元組）
        if(s.size()<=0xFF){put(base);le(s.size(),1);}
        else if(s.size()<=0xFFFF){put(base+2);le(s.size(),2);}
        else{put(base+4);le(s.size(),4);}
        out.append(s);
    }
    // 傳回最後一筆記錄的型別位元組位置（之後的結束元素可以合併到它）。
    std::size_t record(const Text& t){
        auto at=out.size();
        switch(t.type){
        case TextType::utf8:
            if(const auto key=dictionary_key(t.utf8)){put(0xAA);mb32(*key);}
            else if(t.utf8.bytes.empty())put(0xA8);
            else chars(t.utf8.bytes,0x98);
            break;
        case TextType::utf16:chars(t.bytes,0xB6);break;
        case TextType::base64:chars(t.bytes,0x9E);break;
        case TextType::boolean:put(t.value?0x86:0x84);break;
        case TextType::int32:integer(static_cast<std::int32_t>(t.value));break;
        case TextType::int64:integer(static_cast<std::int64_t>(t.value));break;
        case TextType::uint64:if(t.value<=static_cast<std::uint64_t>(INT64_MAX))integer(static_cast<std::int64_t>(t.value));else{put(0xB2);le(t.value,8);}break;
        case TextType::float32:{const float f=static_cast<float>(t.real);std::uint32_t v;std::memcpy(&v,&f,4);put(0x90);le(v,4);break;}
        case TextType::float64:{std::uint64_t v;std::memcpy(&v,&t.real,8);put(0x92);le(v,8);break;}
        case TextType::decimal:put(0x94);out.append(reinterpret_cast<const char*>(t.raw.data()),16);break;
        case TextType::datetime:{const std::uint64_t kind=t.format==0?1:t.format==1?2:0;put(0x96);le((t.value&0x3FFFFFFFFFFFFFFFULL)|kind<<62,8);break;}
        case TextType::timespan:put(0xAE);le(t.value,8);break;
        case TextType::guid:put(0xB0);out.append(reinterpret_cast<const char*>(t.raw.data()),16);break;
        case TextType::unique_id:put(0xAC);out.append(reinterpret_cast<const char*>(t.raw.data()),16);break;
        case TextType::qname:{
            const auto letter=single_letter(t.prefix);const auto key=dictionary_key(t.local);
            if(letter && key){put(0xBC);put(*letter);mb32(*key);}
            else chars(qualified(t.prefix,t.local),0x98);
            break;
        }
        case TextType::list:
            put(0xA4);for(const auto& item:t.items)(void)record(item);
            at=out.size();put(0xA6);break;
        }
        return at;
    }
    std::uint64_t static_;std::size_t last_text_{npos};
};

// RAW：只能在根層級寫 base64 內容，輸出解碼後的位元組。
class RawEncoder final:public Encoder {
public:
    void start(const Node&,bool,std::size_t) override{fail(e_invalid_operation);}
    void end(const Node&,std::size_t) override{fail(e_invalid_operation);}
    void comment(std::string_view,std::size_t) override{fail(e_invalid_operation);}
    void cdata(bool) override{fail(e_invalid_operation);}
    void text(const Text& t,std::size_t) override{
        if(t.type==TextType::base64){if(!chars_.empty())fail(e_invalid_format);out+=t.bytes;return;}
        for(const char c:text_string(t))if(!is_space(c))chars_.push_back(c);
        const auto whole=chars_.size()/4*4;
        if(whole){
            const auto bytes=base64_decode(std::string_view(chars_).substr(0,whole));if(!bytes)fail(e_invalid_format);
            out+=*bytes;chars_.erase(0,whole);
        }
    }
    void settle() override{if(!chars_.empty())fail(e_invalid_format);}
private:
    std::string chars_;
};

// 寫入 XML 緩衝區：在位置節點（before）之前插入節點；同一寫入器連續寫入的同型文字合併成一個節點。
class BufferTarget final:public Encoder {
public:
    Buffer* buffer{};std::uint64_t before{},last_text{};
    Buffer::iterator where() const{
        if(!buffer)fail(e_invalid_operation);
        const auto found=buffer->find(before);if(!found)fail(e_invalid_operation);
        return *found;
    }
    void start(const Node& e,bool empty,std::size_t) override{
        const auto at=where();last_text=0;
        Node copy=e;copy.empty=empty;buffer->add(at,std::move(copy));
        if(empty)buffer->add(at,Node::of(node_end_element));
    }
    void end(const Node&,std::size_t) override{const auto at=where();last_text=0;buffer->add(at,Node::of(node_end_element));}
    void text(const Text& t,std::size_t) override{
        const auto at=where();
        if(last_text && at!=buffer->bof()){
            auto& previous=std::prev(at)->node;
            if(std::prev(at)->id==last_text && previous.text.type==t.type){
                if(t.type==TextType::utf8){previous.text.utf8.bytes+=t.utf8.bytes;previous.text.utf8.dictionary=0;previous.text.utf8.id=0;return;}
                if(t.type==TextType::base64 || t.type==TextType::utf16){previous.text.bytes+=t.bytes;return;}
            }
        }
        Node n=Node::of(node_text);n.text=t;last_text=buffer->add(at,std::move(n))->id;
    }
    void comment(std::string_view value,std::size_t) override{
        const auto at=where();last_text=0;Node n=Node::of(node_comment);n.text=Text::from_utf8(std::string(value));buffer->add(at,std::move(n));
    }
    void cdata(bool start) override{const auto at=where();last_text=0;buffer->add(at,Node::of(start?node_cdata:node_end_cdata));}
};

// ---- 寫入器狀態機 ----
struct WriterSettings {Limits limits;bool compress_empty{},emit_full{};};
enum WriteKind : int {write_chars=1,write_utf8,write_bytes,write_text_utf8,write_text_utf16,write_text_base64,write_text_other,write_value,write_qname};
class Writer {
public:
    WriterSettings settings;
    Encoder* sink{};
    bool raw{};
    void reset(){open_.clear();scope_.clear();attribute_.reset();pending_=pending_full_=in_cdata_=root_seen_=inside_=false;attribute_kind_=0;generated_=0;}
    // 寫入 XML 緩衝區的某個位置：base 為該位置的命名空間範圍，inside 表示位置在元素內（不套用根層級規則），root_seen 表示根層級已有元素。
    void restart(Scope base,bool inside,bool root_seen){reset();scope_=std::move(base);inside_=inside;root_seen_=root_seen;}
    bool in_attribute() const{return attribute_.has_value();}
    bool pending() const{return pending_;}
    std::size_t depth() const{return open_.size();}
    // 待送出的開始元素上能否宣告 prefix→ns（不與已有宣告或元素、屬性的前置字元衝突）。
    bool can_declare(std::string_view prefix,const Name& ns) const{
        if(!pending_ || open_.empty())return false;
        if(const auto* a=declared(prefix);a && a->ns.bytes!=ns.bytes)return false;
        return !conflicts(prefix,ns);
    }
    const Scope& scope() const{return scope_;}
    std::size_t close_cost() const{
        std::size_t total=attribute_?1:0;
        for(const auto& o:open_)total+=sink?sink->close_cost(o.element):0;
        return total+(pending_?1:0);
    }
    void start_element(const Name* prefix,const Name& local,const Name& ns){
        usable();
        if(raw || attribute_ || in_cdata_)fail(e_invalid_operation);
        if(!ncname(local.bytes) || (prefix && !prefix->empty() && !ncname(prefix->bytes)))fail(e_invalid_format);
        commit();
        if(open_.empty() && !inside_ && root_seen_ && !settings.limits.allow_fragment)fail(e_invalid_operation);
        if(open_.size()>=settings.limits.max_depth)fail(e_quota_exceeded);
        Node e=Node::of(node_element);e.local=local;e.ns=ns;
        open_.push_back({std::move(e)});scope_.open();pending_=true;pending_full_=false;root_seen_=true;
        std::string p;
        if(prefix){
            p=prefix->bytes;
            if(p=="xmlns" || (p=="xml")!=(ns.bytes==xml_namespace) || ns.bytes==xmlns_namespace)fail(e_invalid_format);
            if(!p.empty() && ns.empty())fail(e_invalid_format);
            const auto* current=scope_.lookup(p);
            if(!current || current->bytes!=ns.bytes)declare(p,ns,false);
        }else if(ns.bytes==xmlns_namespace)fail(e_invalid_format);
        else if(const auto* found=scope_.prefix_of(ns.bytes,true))p=*found;
        else declare("",ns,false); // 範圍內沒有繫結：宣告成預設命名空間
        open_.back().element.prefix=prefix?*prefix:Name(p);
    }
    void xmlns_attribute(const Name* prefix,const Name& ns,bool single){
        usable();
        if(!pending_ || attribute_)fail(e_invalid_operation);
        const std::string p=prefix?prefix->bytes:std::string{};
        if(p=="xmlns" || (p=="xml")!=(ns.bytes==xml_namespace) || ns.bytes==xmlns_namespace)fail(e_invalid_format);
        if(!p.empty() && (ns.empty() || !ncname(p)))fail(e_invalid_format);
        if(const auto* a=declared(p)){if(a->ns.bytes!=ns.bytes)fail(e_invalid_format);return;}
        if(const auto* current=scope_.lookup(p);current && current->bytes==ns.bytes)return; // 範圍內已有相同繫結
        if(conflicts(p,ns))fail(e_invalid_format);
        declare(p,ns,single);
    }
    void start_attribute(const Name* prefix,const Name& local,const Name& ns,bool single){
        usable();
        if(!pending_ || attribute_)fail(e_invalid_operation);
        if(!ncname(local.bytes) || (prefix && !prefix->empty() && !ncname(prefix->bytes)))fail(e_invalid_format);
        auto& element=open_.back().element;
        std::size_t count=0;for(const auto& a:element.attributes)if(!a.xmlns)++count;
        if(count>=settings.limits.max_attributes)fail(e_quota_exceeded);
        if(ns.bytes==xmlns_namespace)fail(e_invalid_format);
        std::string p;
        if(prefix){
            p=prefix->bytes;
            if(p=="xmlns" || p.empty()!=ns.empty() || (p=="xml")!=(ns.bytes==xml_namespace))fail(e_invalid_format);
            if(!p.empty()){
                const auto* current=scope_.lookup(p);
                if(!current || current->bytes!=ns.bytes){
                    if(declared(p) || conflicts(p,ns))fail(e_invalid_format);
                    declare(p,ns,single);
                }
            }
        }else if(!ns.empty()){
            if(const auto* found=scope_.prefix_of(ns.bytes,false))p=*found;
            else{p=generate();declare(p,ns,single);}
        }
        for(const auto& a:element.attributes)if(!a.xmlns && a.local.bytes==local.bytes && a.ns.bytes==ns.bytes)fail(e_invalid_format);
        Attribute a;a.prefix=prefix?*prefix:Name(p);a.local=local;a.ns=ns;a.single_quote=single;
        attribute_=std::move(a);attribute_kind_=0;
    }
    void end_attribute(){
        usable();
        if(!attribute_)fail(e_invalid_operation);
        if(!attribute_kind_)attribute_->value=Text::from_utf8({});
        open_.back().element.attributes.push_back(std::move(*attribute_));attribute_.reset();attribute_kind_=0;
    }
    void text(Text t,int kind){
        usable();
        if(attribute_){
            auto& value=attribute_->value;
            if(!attribute_kind_){
                attribute_kind_=kind;value=std::move(t);
                if(value.type==TextType::utf16 && (kind==write_chars || kind==write_text_utf16))value=Text::from_utf8(utf16le_to_utf8(value.bytes));
                return;
            }
            if(attribute_kind_!=kind || kind>=write_text_other)fail(e_invalid_operation);
            if(kind==write_bytes || kind==write_text_base64)value.bytes+=t.bytes;
            else{value.utf8.bytes+=text_string(t);value.utf8.dictionary=0;value.utf8.id=0;}
            return;
        }
        if(in_cdata_){
            const auto joined=cdata_tail_+text_string(t);
            if(joined.find("]]>")!=std::string::npos)fail(e_invalid_format);
            sink->text(t,open_.size());
            cdata_tail_=joined.substr(joined.size()>2?joined.size()-2:0);return;
        }
        commit();
        if(open_.empty()){if(!inside_ && !raw && !settings.limits.allow_fragment && !text_is_space(t))fail(e_invalid_operation);}
        else open_.back().content=true;
        sink->text(t,open_.size());
    }
    void end_start_element(){usable();if(!pending_ || attribute_)fail(e_invalid_operation);commit();}
    void end_element(){
        usable();
        if(attribute_ || in_cdata_)fail(e_invalid_operation);
        if(open_.empty())fail(e_invalid_format);
        const auto& top=open_.back();const auto depth=open_.size()-1;
        if(pending_){
            pending_=false;
            if(pending_full_ || settings.emit_full){sink->start(top.element,false,depth);sink->end(top.element,depth);}
            else sink->start(top.element,true,depth);
        }else sink->end(top.element,depth);
        open_.pop_back();scope_.close();
    }
    void start_cdata(){
        usable();
        if(attribute_ || in_cdata_ || (open_.empty() && !inside_))fail(e_invalid_operation);
        commit();if(!open_.empty())open_.back().content=true;
        sink->cdata(true);in_cdata_=true;cdata_tail_.clear();
    }
    void end_cdata(){usable();if(!in_cdata_)fail(e_invalid_operation);sink->cdata(false);in_cdata_=false;}
    void comment(std::string_view value){
        usable();
        if(attribute_ || in_cdata_)fail(e_invalid_operation);
        if(value.find("--")!=std::string_view::npos || (!value.empty() && value.back()=='-'))fail(e_invalid_format);
        commit();if(!open_.empty())open_.back().content=true;
        sink->comment(value,open_.size());
    }
    // WsWriteQualifiedName：prefix 為 NULL 時依命名空間找（或在開始元素上產生）前置字元。
    void qualified_name(const Name* prefix,const Name& local,const Name* ns){
        usable();
        if(!ncname(local.bytes))fail(e_invalid_format);
        Text t;t.type=TextType::qname;t.local=local;
        if(prefix){
            t.prefix=*prefix;
            const auto* current=scope_.lookup(prefix->bytes);
            if(ns){if(!current || current->bytes!=ns->bytes)fail(e_invalid_format);t.ns=*ns;}
            else if(current)t.ns=*current;
        }else{
            if(!ns)fail(e_invalid_argument);
            t.ns=*ns;
            if(const auto* found=scope_.prefix_of(ns->bytes,true))t.prefix=Name(*found);
            else if(pending_ && !ns->empty()){t.prefix=Name(generate());declare(t.prefix.bytes,*ns,false);}
            else fail(e_invalid_format);
        }
        text(std::move(t),write_qname);
    }
    // 寫出既有節點（WsWriteNode、WsCopyNode、WsWriteXmlBuffer）；full 表示沒有內容的元素寫成開始與結束標記。
    void node(const Node& n,bool full=false){
        switch(n.type){
        case node_element:
            start_element(&n.prefix,n.local,n.ns);pending_full_=full;
            for(const auto& a:n.attributes){
                if(a.xmlns){xmlns_attribute(&a.prefix,a.ns,a.single_quote);continue;}
                start_attribute(&a.prefix,a.local,a.ns,a.single_quote);
                attribute_->value=a.value;attribute_kind_=write_text_other;end_attribute();
            }
            break;
        case node_end_element:end_element();break;
        case node_text:text(n.text,write_text_other);break;
        case node_comment:comment(n.text.utf8.bytes);break;
        case node_cdata:start_cdata();break;
        case node_end_cdata:end_cdata();break;
        default:break; // BOF、EOF
        }
    }
    // 已送出的開始元素範圍內，命名空間對應的前置字元（WsGetPrefixFromNamespace）。
    std::optional<std::string> committed_prefix(std::string_view ns) const{
        Scope visible=scope_;if(pending_)visible.close();
        const auto* found=visible.prefix_of(ns,true);
        if(!found)return std::nullopt;
        return *found;
    }
private:
    struct Open {Node element;bool content{};};
    void usable() const{if(!sink)fail(e_invalid_operation);}
    void commit(){if(pending_){pending_=false;sink->start(open_.back().element,false,open_.size()-1);}}
    const Attribute* declared(std::string_view prefix) const{
        for(const auto& a:open_.back().element.attributes)if(a.xmlns && a.prefix.bytes==prefix)return &a;
        return nullptr;
    }
    // 在開始元素上把 prefix 改繫結到 ns，會改變元素本身或已寫入屬性的命名空間。
    bool conflicts(std::string_view prefix,const Name& ns) const{
        const auto& e=open_.back().element;
        if(e.prefix.bytes==prefix && e.ns.bytes!=ns.bytes)return true;
        for(const auto& a:e.attributes)if(!a.xmlns && a.prefix.bytes==prefix && a.ns.bytes!=ns.bytes)return true;
        return false;
    }
    void declare(const std::string& prefix,const Name& ns,bool single){
        Attribute a;a.xmlns=true;a.prefix=Name(prefix);a.ns=ns;a.single_quote=single;
        open_.back().element.attributes.push_back(std::move(a));
        scope_.bindings.push_back({prefix,ns});
        if(scope_.bindings.size()>settings.limits.max_namespaces)fail(e_quota_exceeded);
    }
    std::string generate(){
        for(;;){
            const auto n=generated_++;
            std::string p(1,static_cast<char>('a'+n%26));
            if(n>=26)p+=std::to_string(n/26);
            if(!scope_.lookup(p))return p;
        }
    }
    std::vector<Open> open_;Scope scope_;
    std::optional<Attribute> attribute_;int attribute_kind_{};std::string cdata_tail_;
    bool pending_{},pending_full_{},in_cdata_{},root_seen_{},inside_{};std::uint32_t generated_{};
};

} // namespace x64arm::wsxml
