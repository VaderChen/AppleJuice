// RTF 讀寫：豐富文字文件模型的串流格式（EM_STREAMIN／EM_STREAMOUT、WM_SETTEXT 的 RTF 字串、剪貼簿的 Rich Text Format）。
// 讀取支援字型表（\fcharset、\cpg）、色彩表、字元與段落屬性、\u 與 \' 字元、HYPERLINK 欄位、表格降級為定位字元與段落；
// 圖片、物件、樣式表、文件資訊、頁首頁尾、清單文字與未知的 \* 目的地整組略過。輸出只用 \u 表示非 ASCII 字元。
#include "x64arm/rich_text_document.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <map>
#include <optional>
#include <tuple>

namespace x64arm::richtext {
namespace {
constexpr char16_t cr=u'\r';
std::uint32_t charset_codepage(std::uint32_t charset,std::uint32_t document){
    switch(charset){
    case 0:return 1252;case 2:return 42;case 77:return 10000;case 78:return 10001;case 79:return 10003;case 80:return 10008;case 81:return 10002;
    case 83:return 10005;case 84:return 10004;case 85:return 10006;case 86:return 10081;case 87:return 10021;case 88:return 10029;case 89:return 10007;
    case 128:return 932;case 129:return 949;case 130:return 1361;case 134:return 936;case 136:return 950;case 161:return 1253;case 162:return 1254;
    case 163:return 1258;case 177:return 1255;case 178:case 179:case 180:return 1256;case 181:return 1255;case 186:return 1257;case 204:return 1251;
    case 222:return 874;case 238:return 1250;case 254:return 437;case 255:return 850;
    default:return document; // DEFAULT_CHARSET 等沿用文件字碼頁
    }
}
struct FontEntry {std::u16string name,decoded;std::string raw;std::uint8_t charset{1},family{};std::uint32_t codepage{};}; // decoded：\u 之前已解碼的部分
enum class Destination {Text,Skip,FontTable,ColorTable,FieldInstruction};
struct GroupState {
    CharFormat cf;ParaFormat pf;std::int32_t left{},first{};int font{-1};int uc{1};
    Destination dest{Destination::Text};bool link{};std::uint32_t tab_type{};
};
// 目的地：不輸出文字的群組
constexpr std::array<std::string_view,52> skipped{
    "stylesheet","info","pict","header","headerl","headerr","headerf","footer","footerl","footerr","footerf","xe","tc","bkmkstart","bkmkend",
    "themedata","colorschememapping","latentstyles","datastore","listtable","listoverridetable","rsidtbl","generator","filetbl","revtbl",
    "pgdsctbl","xmlnstbl","objdata","objclass","nonshppict","pntxta","pntxtb","author","operator","title","subject","keywords","comment",
    "doccomm","template","object","pntext","pn","listtext","footnote","annotation","atnid","atnauthor","shp","shpinst","mmathPr","userprops"};

class Reader {
public:
    Reader(std::string_view input,const Codec& codec,const CharFormat& base,const ParaFormat& paragraph):in_(input),codec_(codec),base_(base),base_paragraph_(paragraph){
        GroupState s;s.cf=base;s.pf=paragraph;stack_.push_back(s);
        document_page_=codec.ansi_page?codec.ansi_page:1252;
    }
    Fragment run(){
        if(in_.size()>=6 && in_.substr(0,6)=="{\\urtf")utf8_=true;
        while(pos_<in_.size()){
            const auto c=static_cast<unsigned char>(in_[pos_++]);
            if(c=='{'){flush();skip_=0;if(stack_.size()>=1024)break;auto next=stack_.back();stack_.push_back(next);star_=false;continue;}
            if(c=='}'){
                flush();skip_=0;
                // 文件群組結束：最後一段使用結束當下的段落屬性；之後的內容不屬於文件
                if(stack_.size()==2){document_end_=top().pf;close();break;}
                if(stack_.size()>2)close(); // 多出的右大括號不彈出基準狀態
                continue;
            }
            if(c=='\\'){control();continue;}
            if(c=='\r' || c=='\n')continue;
            if(skip_){--skip_;continue;}
            byte(static_cast<char>(c));
        }
        flush();
        out_.paragraphs.push_back(document_end_?*document_end_:top().pf);out_.last_paragraph_formatted=paragraph_touched_;
        return std::move(out_);
    }
private:
    GroupState& top(){return stack_.back();}
    void close(){
        const auto finished=stack_.back();stack_.pop_back();
        if(finished.dest==Destination::FontTable && !stack_.empty() && (stack_.back().dest!=Destination::FontTable)){
            // 字型表結束：尚未指定字型的群組改用 \deff 字型
            if(const auto f=fonts_.find(default_font_);f!=fonts_.end())
                for(auto& s:stack_)if(s.font<0){s.font=default_font_;s.cf.face=f->second.name;s.cf.charset=f->second.charset;s.cf.pitch_family=f->second.family;}
        }
        if(finished.dest==Destination::FieldInstruction && !stack_.empty() && stack_.back().dest!=Destination::FieldInstruction){
            auto i=instruction_.find_first_not_of(' ');
            if(i!=std::string::npos && instruction_.compare(i,9,"HYPERLINK")==0)stack_.back().link=true;
            instruction_.clear();
        }
        if(finished.dest==Destination::FontTable && font_open_)finish_font();
    }
    std::uint32_t text_page(){
        if(utf8_)return 65001;
        const auto& s=top();
        if(s.font>=0)if(const auto f=fonts_.find(s.font);f!=fonts_.end())return f->second.codepage?f->second.codepage:charset_codepage(f->second.charset,document_page_);
        return document_page_;
    }
    void byte(char c){
        auto& s=top();
        switch(s.dest){
        case Destination::Text:pending_.push_back(c);break;
        case Destination::FontTable:
            if(c==';'){finish_font();}
            else{font_open_=true;fonts_[font_number_].raw.push_back(c);}
            break;
        case Destination::ColorTable:
            if(c==';'){colors_.push_back(color_defined_?std::optional<std::uint32_t>(color_):std::nullopt);color_=0;color_defined_=false;}
            break;
        case Destination::FieldInstruction:if(instruction_.size()<4096)instruction_.push_back(c);break;
        case Destination::Skip:break;
        }
    }
    std::uint32_t font_page(const FontEntry& f) const {
        // 與內文 text_page() 相同：{\urtf 一律 UTF-8，否則依 \cpg、\fcharset、文件碼頁
        return utf8_?65001U:(f.codepage?f.codepage:charset_codepage(f.charset,document_page_));
    }
    void finish_font(){
        auto& f=fonts_[font_number_];
        f.name=f.decoded+decode(f.raw,font_page(f));while(!f.name.empty() && f.name.back()==u' ')f.name.pop_back();
        if(f.name.size()>31)f.name.resize(31);
        f.raw.clear();f.decoded.clear();font_open_=false;
    }
    std::u16string decode(std::string_view bytes,std::uint32_t page){
        if(bytes.empty())return {};
        if(page==42){std::u16string out;for(const auto b:bytes)out.push_back(static_cast<char16_t>(0xf000+static_cast<unsigned char>(b)));return out;}
        try{if(codec_.decode)return codec_.decode(bytes,page);}catch(...){}
        std::u16string out;for(const auto b:bytes)out.push_back(static_cast<unsigned char>(b)<0x80?static_cast<char16_t>(b):u'?');return out;
    }
    void flush(){
        if(pending_.empty())return;
        const auto text=decode(pending_,text_page());pending_.clear();
        for(const auto c:text)emit(c);
    }
    void emit(char16_t c){
        auto& s=top();if(s.dest!=Destination::Text)return;
        if(out_.text.size()>=(1U<<26))return;
        auto f=s.cf;if(s.link)f.effects|=cfe_link;
        out_.text.push_back(c);out_.formats.push_back(std::move(f));
        if(c==cr){out_.paragraphs.push_back(s.pf);paragraph_touched_=false;}
    }
    void paragraph_indents(GroupState& s){s.pf.start_indent=s.left+s.first;s.pf.offset=-s.first;}
    void control(){
        if(pos_>=in_.size())return;
        const auto c=in_[pos_];
        if(!std::isalpha(static_cast<unsigned char>(c))){
            ++pos_;
            if(c=='\''){
                unsigned value=0;int digits=0;
                while(digits<2 && pos_<in_.size() && std::isxdigit(static_cast<unsigned char>(in_[pos_]))){
                    const auto h=in_[pos_++];value=value*16+static_cast<unsigned>(h<='9'?h-'0':(h|0x20)-'a'+10);++digits;}
                if(skip_){--skip_;return;}
                byte(static_cast<char>(value));return;
            }
            if(skip_){--skip_;return;}
            if(c=='*'){star_=true;return;}
            flush();
            switch(c){
            case '\\':case '{':case '}':byte(c);break;
            case '~':emit(0x00a0);break;
            case '-':emit(0x00ad);break;
            case '_':emit(0x2011);break;
            case '\r':case '\n':emit(cr);break;
            default:break;
            }
            return;
        }
        const auto start=pos_;while(pos_<in_.size() && std::isalpha(static_cast<unsigned char>(in_[pos_])) && pos_-start<32)++pos_;
        const std::string word(in_.substr(start,pos_-start));
        bool has_number=false;std::int64_t number=0;bool negative=false;
        if(pos_<in_.size() && in_[pos_]=='-' && pos_+1<in_.size() && std::isdigit(static_cast<unsigned char>(in_[pos_+1]))){negative=true;++pos_;}
        while(pos_<in_.size() && std::isdigit(static_cast<unsigned char>(in_[pos_]))){has_number=true;if(number<100000000)number=number*10+(in_[pos_]-'0');++pos_;}
        if(negative)number=-number;
        if(pos_<in_.size() && in_[pos_]==' ')++pos_;
        const auto n=static_cast<std::int32_t>(number);
        if(word=="bin"){const auto count=static_cast<std::size_t>(std::max<std::int64_t>(number,0));pos_=std::min(in_.size(),pos_+count);return;}
        if(skip_){--skip_;return;}
        word_(word,has_number,n);
    }
    void word_(const std::string& w,bool has,std::int32_t n){
        auto& s=top();const bool star=star_;star_=false;
        const auto on=!has || n!=0;
        // 目的地
        if(w=="fonttbl"){flush();s.dest=Destination::FontTable;return;}
        if(w=="colortbl"){flush();s.dest=Destination::ColorTable;color_=0;color_defined_=false;return;}
        if(w=="fldinst"){flush();s.dest=Destination::FieldInstruction;instruction_.clear();return;}
        if(w=="fldrslt" || w=="field" || w=="rtf" || w=="urtf"){return;}
        if(std::find(skipped.begin(),skipped.end(),w)!=skipped.end()){flush();s.dest=Destination::Skip;return;}
        if(star){flush();s.dest=Destination::Skip;return;} // 未知的 \* 目的地整組略過（字型表內的 \*\panose、\*\falt 等亦同）
        if(s.dest==Destination::Skip)return;
        if(s.dest==Destination::FontTable){
            if(w=="f"){if(font_open_)finish_font();font_number_=n;fonts_[n];}
            else if(w=="fcharset")fonts_[font_number_].charset=static_cast<std::uint8_t>(n);
            else if(w=="cpg")fonts_[font_number_].codepage=static_cast<std::uint32_t>(std::max(n,0));
            else if(w=="fnil")fonts_[font_number_].family=static_cast<std::uint8_t>((fonts_[font_number_].family&3)|0x00);
            else if(w=="froman")fonts_[font_number_].family=static_cast<std::uint8_t>((fonts_[font_number_].family&3)|0x10);
            else if(w=="fswiss")fonts_[font_number_].family=static_cast<std::uint8_t>((fonts_[font_number_].family&3)|0x20);
            else if(w=="fmodern")fonts_[font_number_].family=static_cast<std::uint8_t>((fonts_[font_number_].family&3)|0x30);
            else if(w=="fscript")fonts_[font_number_].family=static_cast<std::uint8_t>((fonts_[font_number_].family&3)|0x40);
            else if(w=="fdecor")fonts_[font_number_].family=static_cast<std::uint8_t>((fonts_[font_number_].family&3)|0x50);
            else if(w=="fprq")fonts_[font_number_].family=static_cast<std::uint8_t>((fonts_[font_number_].family&0xf0)|(n&3));
            else if(w=="uc")s.uc=std::clamp(n,0,8);
            else if(w=="u"){ // 非 ASCII 字型名稱：先解碼已收的位元組，再接上這個 UTF-16 單位，略過替代字元
                auto& f=fonts_[font_number_];font_open_=true;
                f.decoded+=decode(f.raw,font_page(f));f.raw.clear();
                f.decoded.push_back(static_cast<char16_t>(static_cast<std::uint16_t>(n)));
                skip_=static_cast<unsigned>(s.uc);
            }
            return;
        }
        if(s.dest==Destination::ColorTable){
            if(w=="red"){color_=(color_&0xffff00U)|static_cast<std::uint32_t>(n&255);color_defined_=true;}
            else if(w=="green"){color_=(color_&0xff00ffU)|static_cast<std::uint32_t>(n&255)<<8;color_defined_=true;}
            else if(w=="blue"){color_=(color_&0x00ffffU)|static_cast<std::uint32_t>(n&255)<<16;color_defined_=true;}
            return;
        }
        if(s.dest==Destination::FieldInstruction)return;
        // 文件
        if(w=="ansi"){document_page_=1252;return;}
        if(w=="mac"){document_page_=10000;return;}
        if(w=="pc"){document_page_=437;return;}
        if(w=="pca"){document_page_=850;return;}
        if(w=="ansicpg"){if(n>0)document_page_=static_cast<std::uint32_t>(n);return;}
        if(w=="deff"){default_font_=n;return;}
        if(w=="uc"){s.uc=std::clamp(n,0,8);return;}
        if(w=="u"){flush();emit(static_cast<char16_t>(static_cast<std::uint16_t>(n)));skip_=static_cast<unsigned>(s.uc);return;}
        // 特殊字元
        static const std::map<std::string,char16_t,std::less<>> symbols{
            {"tab",u'\t'},{"line",u'\v'},{"emdash",0x2014},{"endash",0x2013},{"bullet",0x2022},{"lquote",0x2018},{"rquote",0x2019},
            {"ldblquote",0x201c},{"rdblquote",0x201d},{"emspace",0x2003},{"enspace",0x2002},{"qmspace",0x2005},{"zwj",0x200d},{"zwnj",0x200c},
            {"ltrmark",0x200e},{"rtlmark",0x200f},{"cell",u'\t'}};
        if(const auto sym=symbols.find(w);sym!=symbols.end()){flush();emit(sym->second);return;}
        if(w=="par" || w=="page" || w=="sect" || w=="row"){flush();emit(cr);return;}
        flush();
        auto& cf=s.cf;auto& pf=s.pf;
        const auto effect=[&](std::uint32_t bit){cf.effects=on?(cf.effects|bit):(cf.effects&~bit);};
        const auto underline=[&](std::uint8_t type){cf.underline_type=on?type:0;effect(cfe_underline);};
        if(w=="plain"){
            cf=base_;cf.effects=cfe_autocolor|cfe_autobackcolor;cf.weight=400;cf.height=240;cf.offset=0;cf.underline_type=0;cf.spacing=0;
            if(const auto f=fonts_.find(default_font_);f!=fonts_.end()){cf.face=f->second.name;cf.charset=f->second.charset;cf.pitch_family=f->second.family;s.font=default_font_;}
        }
        else if(w=="b"){effect(cfe_bold);cf.weight=on?700:400;}
        else if(w=="i")effect(cfe_italic);
        else if(w=="strike" || w=="striked")effect(cfe_strikeout);
        else if(w=="ul")underline(1);
        else if(w=="ulw")underline(2);
        else if(w=="uldb")underline(3);
        else if(w=="uld")underline(4);
        else if(w=="uldash")underline(5);
        else if(w=="uldashd")underline(6);
        else if(w=="uldashdd")underline(7);
        else if(w=="ulwave")underline(8);
        else if(w=="ulth")underline(9);
        else if(w=="ulnone"){cf.underline_type=0;cf.effects&=~cfe_underline;}
        else if(w=="v")effect(cfe_hidden);
        else if(w=="caps")effect(cfe_allcaps);
        else if(w=="scaps")effect(cfe_smallcaps);
        else if(w=="outl")effect(cfe_outline);
        else if(w=="shad")effect(cfe_shadow);
        else if(w=="embo")effect(cfe_emboss);
        else if(w=="impr")effect(cfe_imprint);
        else if(w=="protect")effect(cfe_protected);
        else if(w=="revised")effect(cfe_revised);
        else if(w=="disabled")effect(cfe_disabled);
        else if(w=="super"){cf.effects=(cf.effects&~cfe_subscript)|cfe_superscript;}
        else if(w=="sub"){cf.effects=(cf.effects&~cfe_superscript)|cfe_subscript;}
        else if(w=="nosupersub"){cf.effects&=~(cfe_subscript|cfe_superscript);}
        else if(w=="fs"){if(n>0)cf.height=std::min(n*10,32767*20);}
        else if(w=="up")cf.offset=(has?n:6)*10;
        else if(w=="dn")cf.offset=-(has?n:6)*10;
        else if(w=="f"){
            s.font=n;
            if(const auto f=fonts_.find(n);f!=fonts_.end()){cf.face=f->second.name;cf.charset=f->second.charset;cf.pitch_family=f->second.family;}
        }
        else if(w=="cf"){
            if(n>0 && static_cast<std::size_t>(n)<colors_.size() && colors_[static_cast<std::size_t>(n)]){cf.color=*colors_[static_cast<std::size_t>(n)];cf.effects&=~cfe_autocolor;}
            else cf.effects|=cfe_autocolor;
        }
        else if(w=="cb" || w=="highlight" || w=="chcbpat"){
            if(n>0 && static_cast<std::size_t>(n)<colors_.size() && colors_[static_cast<std::size_t>(n)]){cf.back=*colors_[static_cast<std::size_t>(n)];cf.effects&=~cfe_autobackcolor;}
            else cf.effects|=cfe_autobackcolor;
        }
        else if(w=="lang"){if(n>0)cf.lcid=static_cast<std::uint32_t>(n);}
        else if(w=="expndtw")cf.spacing=static_cast<std::int16_t>(std::clamp(n,-32768,32767));
        else if(w=="expnd")cf.spacing=static_cast<std::int16_t>(std::clamp(n*5,-32768,32767));
        else if(w=="kerning")cf.kerning=static_cast<std::uint16_t>(std::clamp(n*10,0,65535));
        else if(w=="animtext")cf.animation=static_cast<std::uint8_t>(n&255);
        // 段落
        else if(w=="pard"){pf=ParaFormat{};s.left=0;s.first=0;s.tab_type=0;paragraph_touched_=true;} // RTF 預設段落（與寫出端省略預設值的基準一致）；base_paragraph_ 只作第一個 \pard 之前的初始狀態
        else if(w=="ql"){pf.alignment=pfa_left;paragraph_touched_=true;}
        else if(w=="qr"){pf.alignment=pfa_right;paragraph_touched_=true;}
        else if(w=="qc"){pf.alignment=pfa_center;paragraph_touched_=true;}
        else if(w=="qj" || w=="qd"){pf.alignment=pfa_justify;paragraph_touched_=true;}
        else if(w=="li"){s.left=n;paragraph_indents(s);paragraph_touched_=true;}
        else if(w=="fi"){s.first=n;paragraph_indents(s);paragraph_touched_=true;}
        else if(w=="ri"){pf.right_indent=n;paragraph_touched_=true;}
        else if(w=="sb"){pf.space_before=n;paragraph_touched_=true;}
        else if(w=="sa"){pf.space_after=n;paragraph_touched_=true;}
        else if(w=="sl"){
            if(!n){pf.line_rule=0;pf.line_spacing=0;}else if(n<0){pf.line_rule=4;pf.line_spacing=-n;}else{pf.line_rule=3;pf.line_spacing=n;}
            paragraph_touched_=true;
        }
        else if(w=="slmult"){if(n==1 && pf.line_rule==3){pf.line_rule=5;pf.line_spacing=pf.line_spacing/12;}paragraph_touched_=true;}
        else if(w=="tqc")s.tab_type=1;
        else if(w=="tqr")s.tab_type=2;
        else if(w=="tqdec")s.tab_type=3;
        else if(w=="tx" || w=="tb"){
            if(pf.tabs.size()<32 && n>0){pf.tabs.push_back((n&0xffffff)|static_cast<std::int32_t>((w=="tb"?4U:s.tab_type)<<24));std::sort(pf.tabs.begin(),pf.tabs.end(),[](std::int32_t a,std::int32_t b){return (a&0xffffff)<(b&0xffffff);});}
            s.tab_type=0;paragraph_touched_=true;
        }
        else if(w=="rtlpar"){pf.effects|=1;paragraph_touched_=true;}
        else if(w=="ltrpar"){pf.effects&=static_cast<std::uint16_t>(~1U);paragraph_touched_=true;}
    }
    std::string_view in_;const Codec& codec_;CharFormat base_;ParaFormat base_paragraph_;
    std::vector<GroupState> stack_;std::size_t pos_{};unsigned skip_{};bool star_{},utf8_{};
    std::string pending_;Fragment out_;
    std::map<int,FontEntry> fonts_;int font_number_{},default_font_{};bool font_open_{};
    std::vector<std::optional<std::uint32_t>> colors_;std::uint32_t color_{};bool color_defined_{};
    std::string instruction_;std::uint32_t document_page_{1252};bool paragraph_touched_{};
    std::optional<ParaFormat> document_end_;
};
}

bool looks_like_rtf(std::string_view bytes) noexcept{return bytes.starts_with("{\\rtf") || bytes.starts_with("{\\urtf");}
Fragment read_rtf(std::string_view rtf,const Codec& codec,const CharFormat& base,const ParaFormat& base_paragraph){
    return Reader(rtf,codec,base,base_paragraph).run();
}

namespace {
void put_number(std::string& out,std::string_view word,std::int64_t value){out+='\\';out+=word;out+=std::to_string(value);}
std::string encode_name(std::u16string_view name){
    std::string out;
    for(const auto c:name){
        if(c==u';' || c==u'{' || c==u'}' || c==u'\\'){out+="\\'";constexpr char hex[]="0123456789abcdef";out+=hex[(c>>4)&15];out+=hex[c&15];}
        else if(c>=0x20 && c<0x80)out+=static_cast<char>(c);
        else{out+="\\u";out+=std::to_string(static_cast<std::int16_t>(c));out+='?';}
    }
    return out;
}
}
std::string write_rtf(const Document& d,std::size_t first,std::size_t last,bool whole,const Codec& codec){
    first=std::min(first,d.size());last=std::clamp(last,first,d.size());
    if(whole){first=0;last=d.size();}
    // 字型與色彩表
    struct FontKey {std::u16string face;std::uint8_t charset,family;bool operator<(const FontKey& o) const{return std::tie(face,charset,family)<std::tie(o.face,o.charset,o.family);}};
    std::vector<FontKey> fonts;std::vector<std::uint32_t> colors;
    const auto font_index=[&](const CharFormat& f){
        const FontKey key{f.face,f.charset,f.pitch_family};
        for(std::size_t i=0;i<fonts.size();++i)if(!(fonts[i]<key) && !(key<fonts[i]))return i;
        fonts.push_back(key);return fonts.size()-1;
    };
    const auto color_index=[&](std::uint32_t color){
        const auto rgb=color&0xffffffU; // COLORREF 高位元組（PALETTERGB 等）不屬於色彩表
        for(std::size_t i=0;i<colors.size();++i)if(colors[i]==rgb)return i+1;
        colors.push_back(rgb);return colors.size();
    };
    const auto end_format=d.insertion_format(last);
    (void)font_index(first<last?d.format_at(first):end_format);
    for(auto i=first;i<last;++i){const auto& f=d.format_at(i);(void)font_index(f);
        if(!(f.effects&cfe_autocolor))(void)color_index(f.color);if(!(f.effects&cfe_autobackcolor))(void)color_index(f.back);}
    std::string out="{\\rtf1\\ansi";put_number(out,"ansicpg",codec.ansi_page?codec.ansi_page:1252);out+="\\deff0{\\fonttbl";
    for(std::size_t i=0;i<fonts.size();++i){
        out+="{";put_number(out,"f",static_cast<std::int64_t>(i));
        static constexpr std::array<std::string_view,6> family{"fnil","froman","fswiss","fmodern","fscript","fdecor"};
        out+='\\';out+=family[std::min<std::size_t>(fonts[i].family>>4,5)];
        put_number(out,"fcharset",fonts[i].charset);out+=' ';out+=encode_name(fonts[i].face);out+=";}";
    }
    out+="}";
    if(!colors.empty()){
        out+="\r\n{\\colortbl ;";
        for(const auto c:colors){put_number(out,"red",c&255);put_number(out,"green",(c>>8)&255);put_number(out,"blue",(c>>16)&255);out+=';';}
        out+="}";
    }
    out+="\r\n\\viewkind4\\uc1";
    const auto paragraph_props=[&](const ParaFormat& p){
        out+="\\pard";
        switch(p.alignment){case pfa_right:out+="\\qr";break;case pfa_center:out+="\\qc";break;case pfa_justify:out+="\\qj";break;default:break;}
        const auto first_indent=-p.offset,left=p.start_indent+p.offset;
        if(left)put_number(out,"li",left);
        if(first_indent)put_number(out,"fi",first_indent);
        if(p.right_indent)put_number(out,"ri",p.right_indent);
        if(p.space_before)put_number(out,"sb",p.space_before);
        if(p.space_after)put_number(out,"sa",p.space_after);
        switch(p.line_rule){
        case 1:out+="\\sl360\\slmult1";break;
        case 2:out+="\\sl480\\slmult1";break;
        case 3:put_number(out,"sl",p.line_spacing);out+="\\slmult0";break;
        case 4:put_number(out,"sl",-p.line_spacing);out+="\\slmult0";break;
        case 5:put_number(out,"sl",static_cast<std::int64_t>(p.line_spacing)*12);out+="\\slmult1";break;
        default:break;
        }
        for(const auto t:p.tabs){
            const auto type=static_cast<std::uint32_t>(t)>>24&15;
            if(type==1)out+="\\tqc";else if(type==2)out+="\\tqr";else if(type==3)out+="\\tqdec";
            put_number(out,type==4?"tb":"tx",t&0xffffff);
        }
        if(p.effects&1)out+="\\rtlpar";
    };
    const auto char_props=[&](const CharFormat& f){
        out+="\\plain";put_number(out,"f",static_cast<std::int64_t>(font_index(f)));put_number(out,"fs",(f.height+5)/10);
        if(f.effects&cfe_bold || f.weight>=700)out+="\\b";
        if(f.effects&cfe_italic)out+="\\i";
        if(f.effects&cfe_underline){
            static constexpr std::array<std::string_view,10> kinds{"ul","ul","ulw","uldb","uld","uldash","uldashd","uldashdd","ulwave","ulth"};
            out+='\\';out+=kinds[f.underline_type<kinds.size()?f.underline_type:1];
        }
        if(f.effects&cfe_strikeout)out+="\\strike";
        if(f.effects&cfe_hidden)out+="\\v";
        if(f.effects&cfe_allcaps)out+="\\caps";
        if(f.effects&cfe_smallcaps)out+="\\scaps";
        if(f.effects&cfe_outline)out+="\\outl";
        if(f.effects&cfe_shadow)out+="\\shad";
        if(f.effects&cfe_emboss)out+="\\embo";
        if(f.effects&cfe_imprint)out+="\\impr";
        if(f.effects&cfe_protected)out+="\\protect";
        if(f.effects&cfe_superscript)out+="\\super";else if(f.effects&cfe_subscript)out+="\\sub";
        if(f.offset>0)put_number(out,"up",f.offset/10);else if(f.offset<0)put_number(out,"dn",-f.offset/10);
        if(!(f.effects&cfe_autocolor))put_number(out,"cf",static_cast<std::int64_t>(color_index(f.color)));
        if(!(f.effects&cfe_autobackcolor))put_number(out,"highlight",static_cast<std::int64_t>(color_index(f.back)));
        if(f.lcid)put_number(out,"lang",f.lcid&0xffff);
        if(f.spacing)put_number(out,"expndtw",f.spacing);
        out+=' ';
    };
    std::size_t paragraph=d.paragraph_of(first);
    paragraph_props(d.paragraph(paragraph));
    std::optional<std::uint32_t> current;
    if(first==last)char_props(end_format);
    for(auto i=first;i<last;++i){
        const auto c=d.text()[i];
        if(!current || *current!=d.format_id(i)){current=d.format_id(i);char_props(d.format_at(i));}
        if(c==cr){
            out+="\\par\r\n";++paragraph;
            if(i+1<last || whole)paragraph_props(d.paragraph(paragraph));
            current.reset();continue;
        }
        if(c==u'\\' || c==u'{' || c==u'}'){out+='\\';out+=static_cast<char>(c);}
        else if(c==u'\t')out+="\\tab ";
        else if(c==u'\v')out+="\\line ";
        else if(c==0x00a0)out+="\\~";
        else if(c>=0x20 && c<0x80)out+=static_cast<char>(c);
        else if(c>=0x80){out+="\\u";out+=std::to_string(static_cast<std::int16_t>(c));out+='?';}
        else{constexpr char hex[]="0123456789abcdef";out+="\\'";out+=hex[(c>>4)&15];out+=hex[c&15];} // 其他控制字元
    }
    out+="}\r\n";
    (void)codec;
    return out;
}
}
