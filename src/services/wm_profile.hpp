#pragma once
#include "wm_asf_header.hpp"
#include "x64arm/unicode.hpp"
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <charconv>
#include <climits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace x64arm::wm {
// Windows Media Format SDK 設定檔（IWMProfile／2／3）的宿主表示，以及 IWMProfileManager::SaveProfile／LoadProfileByData 的
// 設定檔 XML（.prx）。只描述資料，不含客體 ABI。
// - XML 依 .prx 的元素與屬性：<profile version storageformat name description>、<streamconfig majortype streamnumber
//   streamname inputname bitrate bufferwindow reliabletransport decodercomplexity rfc1766langid>、<videomediaprops
//   maxkeyframespacing quality>、<wmmediatype subtype bfixedsizesamples btemporalcompression lsamplesize>，格式資料為
//   <waveformatex>（WAVEFORMATEX 各欄位，延伸位元組為 codecdata 十六進位）或 <videoinfoheader>（含 <rcsource>、<rctarget>、
//   <bitmapinfoheader>，BITMAPINFOHEADER 之後的位元組為 codecdata）。元素與屬性名稱不分大小寫。
// - 官方文件沒有公開 .prx 的完整綱要：腳本格式（<wmscriptformat scripttype>）、其他格式（<formatdata formattype data>）、
//   資料單元延伸（<dataunitextension>）、互斥群組（<mutualexclusion type name>，含 <stream number> 與 <record name>）、頻寬共享
//   （<bandwidthsharing type bitrate bufferwindow>）與串流優先順序（<streamprioritization>，<stream number mandatory>）採本引擎
//   的寫法；SaveProfile 產生的字串都能由 LoadProfileByData 讀回（官方文件要求應用程式不得自行修改內容）。
// WM_MEDIA_TYPE（format 為 pbFormat 指向的格式資料）。
struct MediaType {Id major{},subtype{};bool fixed{},temporal{};std::uint32_t sample_size{};Id format_type{};std::vector<std::uint8_t> format;};
// IWMStreamConfig／2／3 與 IWMVideoMediaProps 的內容；串流設定物件與可編輯設定檔共用。
struct StreamSettings {
    Id major{};std::uint16_t number{};std::u16string name,connection;std::uint32_t bitrate{},buffer_window{};MediaType type;
    std::u16string language,complexity;        // RFC 1766 語言字串；decodercomplexity（設定檔 XML 保留原值）
    std::uint32_t transport{};                  // WMT_TRANSPORT_TYPE：0 不可靠、1 可靠
    std::vector<DataUnitExtension> extensions;
    std::int64_t max_key_spacing{};std::uint32_t quality{}; // IWMVideoMediaProps：100 奈秒、0～100
};
// IWMMutualExclusion／2：records 為（名稱, 串流編號）。
struct ExclusionSettings {Id type{};std::vector<std::uint16_t> streams;std::u16string name;std::vector<std::pair<std::u16string,std::vector<std::uint16_t>>> records;};
struct SharingSettings {Id type{};std::vector<std::uint16_t> streams;std::uint32_t bitrate{},buffer_window{};}; // IWMBandwidthSharing
struct PriorityRecord {std::uint16_t stream{};bool mandatory{};};                                          // WM_STREAM_PRIORITY_RECORD
struct ProfileSettings {
    std::uint32_t version{0x00090000};std::u16string name,description;std::vector<StreamSettings> streams;
    std::vector<ExclusionSettings> exclusions;std::vector<SharingSettings> sharings;std::optional<std::vector<PriorityRecord>> priorities;
};
namespace profile_detail {
using mf::asf_detail::id;
constexpr Id video_major=id(0x73646976,0x0000,0x0010,{0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71});
constexpr Id wave_format=id(0x05589f81,0xc356,0x11ce,{0xbf,0x01,0x00,0xaa,0x00,0x55,0x59,0x5a});
constexpr Id video_info_format=id(0x05589f80,0xc356,0x11ce,{0xbf,0x01,0x00,0xaa,0x00,0x55,0x59,0x5a});
constexpr Id script_format=id(0x5c8510f2,0xdebe,0x4ca7,{0xbb,0xa5,0xf0,0x7a,0x10,0x4f,0x8d,0xff});
constexpr Id bitrate_mutex=id(0xd6e22a01,0x35da,0x11d1,{0x90,0x34,0x00,0xa0,0xc9,0x03,0x49,0xbe}); // CLSID_WMMUTEX_Bitrate
constexpr std::size_t binary_limit=1U<<20; // 單一十六進位欄位的上限
[[noreturn]] inline void invalid(){throw std::invalid_argument("設定檔 XML 無效");}
inline std::u16string ascii(std::string_view text){return std::u16string(text.begin(),text.end());}
inline std::u16string number(std::uint64_t value){return ascii(std::to_string(value));}
inline std::u16string signed_number(std::int64_t value){return ascii(std::to_string(value));}
inline std::string guid_text(const Id& g){
    static constexpr char digits[]="0123456789ABCDEF";std::string out="{";
    const auto put=[&](std::size_t at){out.push_back(digits[g[at]>>4]);out.push_back(digits[g[at]&15]);};
    put(3);put(2);put(1);put(0);out.push_back('-');put(5);put(4);out.push_back('-');put(7);put(6);out.push_back('-');
    put(8);put(9);out.push_back('-');for(std::size_t at=10;at<16;++at)put(at);
    out.push_back('}');return out;
}
inline int nibble(char c){if(c>='0' && c<='9')return c-'0';if(c>='a' && c<='f')return c-'a'+10;if(c>='A' && c<='F')return c-'A'+10;return -1;}
inline Id parse_guid(std::string_view text){
    if(text.size()==38 && text.front()=='{' && text.back()=='}')text=text.substr(1,36);
    if(text.size()!=36 || text[8]!='-' || text[13]!='-' || text[18]!='-' || text[23]!='-')invalid();
    std::array<std::uint8_t,16> raw{};std::size_t count=0;
    for(std::size_t at=0;at<36;){
        if(at==8 || at==13 || at==18 || at==23){++at;continue;}
        const auto high=nibble(text[at]),low=nibble(text[at+1]);if(high<0 || low<0)invalid();
        raw[count++]=static_cast<std::uint8_t>((high<<4)|low);at+=2;
    }
    Id out{};out[0]=raw[3];out[1]=raw[2];out[2]=raw[1];out[3]=raw[0];out[4]=raw[5];out[5]=raw[4];out[6]=raw[7];out[7]=raw[6];
    std::copy(raw.begin()+8,raw.end(),out.begin()+8);return out;
}
inline std::string hex(std::span<const std::uint8_t> bytes){
    static constexpr char digits[]="0123456789ABCDEF";std::string out;out.reserve(bytes.size()*2);
    for(const auto byte:bytes){out.push_back(digits[byte>>4]);out.push_back(digits[byte&15]);}
    return out;
}
inline std::vector<std::uint8_t> unhex(std::string_view text){
    if(text.size()%2 || text.size()/2>binary_limit)invalid();std::vector<std::uint8_t> out;out.reserve(text.size()/2);
    for(std::size_t at=0;at<text.size();at+=2){const auto high=nibble(text[at]),low=nibble(text[at+1]);if(high<0 || low<0)invalid();out.push_back(static_cast<std::uint8_t>((high<<4)|low));}
    return out;
}
// 屬性值跳脫：XML 1.0 不能表示的控制字元略過，孤立代理字元換成 U+FFFD（讀回時以嚴格 UTF-16 轉換）。
inline std::u16string escape(std::u16string_view text){
    std::u16string out;out.reserve(text.size());
    for(std::size_t at=0;at<text.size();++at){
        const auto c=text[at];
        if(c>=0xd800 && c<=0xdbff && at+1<text.size() && text[at+1]>=0xdc00 && text[at+1]<=0xdfff){out.push_back(c);out.push_back(text[++at]);continue;}
        if(c>=0xd800 && c<=0xdfff){out.push_back(u'\xfffd');continue;}
        switch(c){
        case u'&':out+=u"&amp;";break;case u'<':out+=u"&lt;";break;case u'>':out+=u"&gt;";break;case u'"':out+=u"&quot;";break;
        case u'\t':out+=u"&#9;";break;case u'\n':out+=u"&#10;";break;case u'\r':out+=u"&#13;";break;
        default:if(c>=0x20 && c!=0xfffe && c!=0xffff)out.push_back(c);break;
        }
    }
    return out;
}
using Attributes=std::vector<std::pair<std::string_view,std::u16string>>;
struct XmlOut {
    std::u16string text;std::size_t depth{};
    void open(std::string_view tag,const Attributes& attributes,bool empty){
        text.append(depth*2,u' ');text.push_back(u'<');text+=ascii(tag);
        for(const auto& [key,value]:attributes){text.push_back(u' ');text+=ascii(key);text+=u"=\"";text+=escape(value);text.push_back(u'"');}
        text+=empty?u"/>\r\n":u">\r\n";if(!empty)++depth;
    }
    void close(std::string_view tag){--depth;text.append(depth*2,u' ');text+=u"</";text+=ascii(tag);text+=u">\r\n";}
};
// BITMAPINFOHEADER.biCompression：可列印的 FOURCC 寫成四個字元，其他（BI_RGB、BI_BITFIELDS…）寫成十進位。讀回時會與數值混淆
// 或被修剪的形式（前後有空白、全為數字、以 0x 開頭）一律寫成十進位。
inline std::u16string compression_text(std::uint32_t value){
    std::array<std::uint8_t,4> c{};for(unsigned n=0;n<4;++n)c[n]=static_cast<std::uint8_t>(value>>(n*8));
    bool printable=value>0xffU && c[0]!=' ' && c[3]!=' ' && c[0]!='\t' && c[3]!='\t';
    for(const auto byte:c)printable=printable && byte>=0x20 && byte<0x7f;
    if(printable && std::all_of(c.begin(),c.end(),[](std::uint8_t b){return b>='0' && b<='9';}))printable=false;
    if(printable && c[0]=='0' && (c[1]=='x' || c[1]=='X'))printable=false;
    if(!printable)return number(value);
    std::u16string out;for(unsigned n=0;n<4;++n)out.push_back(static_cast<char16_t>((value>>(n*8))&0xffU));return out;
}
inline void write_media_type(XmlOut& x,const MediaType& type){
    using mf::asf_detail::le16;using mf::asf_detail::le32;using mf::asf_detail::le;
    x.open("wmmediatype",{{"subtype",ascii(guid_text(type.subtype))},{"bfixedsizesamples",number(type.fixed)},{"btemporalcompression",number(type.temporal)},{"lsamplesize",number(type.sample_size)}},false);
    const std::span<const std::uint8_t> f(type.format);
    // 結構化形式只在長度欄位與實際尾端位元組一致時使用（cbSize＝其後位元組數、biSize＝VIDEOINFOHEADER 之後的全部位元組），
    // 讀回時才能重建出相同的格式；其他（調色盤、BI_BITFIELDS 遮罩、緩衝區有餘量）以 formatdata 逐位元組保存。
    if(type.format_type==wave_format && f.size()>=18 && le16(f,16)==f.size()-18){
        const auto extra=f.size()>18?f.subspan(18):std::span<const std::uint8_t>{};
        x.open("waveformatex",{{"wFormatTag",number(le16(f,0))},{"nChannels",number(le16(f,2))},{"nSamplesPerSec",number(le32(f,4))},{"nAvgBytesPerSec",number(le32(f,8))},
                               {"nBlockAlign",number(le16(f,12))},{"wBitsPerSample",number(le16(f,14))},{"codecdata",ascii(hex(extra))}},true);
    }else if(type.format_type==video_info_format && f.size()>=88 && le32(f,48)==f.size()-48){
        const auto s32=[&](std::size_t at){return signed_number(static_cast<std::int32_t>(le32(f,at)));};
        x.open("videoinfoheader",{{"dwbitrate",number(le32(f,32))},{"dwbiterrorrate",number(le32(f,36))},{"avgtimeperframe",signed_number(static_cast<std::int64_t>(le(f,40,8)))},{"codecdata",ascii(hex(f.subspan(88)))}},false);
        x.open("rcsource",{{"left",s32(0)},{"top",s32(4)},{"right",s32(8)},{"bottom",s32(12)}},true);
        x.open("rctarget",{{"left",s32(16)},{"top",s32(20)},{"right",s32(24)},{"bottom",s32(28)}},true);
        x.open("bitmapinfoheader",{{"biwidth",s32(52)},{"biheight",s32(56)},{"biplanes",number(le16(f,60))},{"bibitcount",number(le16(f,62))},{"bicompression",compression_text(le32(f,64))},
                                   {"bisizeimage",number(le32(f,68))},{"bixpelspermeter",s32(72)},{"biypelspermeter",s32(76)},{"biclrused",number(le32(f,80))},{"biclrimportant",number(le32(f,84))}},true);
        x.close("videoinfoheader");
    }else if(type.format_type==script_format && f.size()>=16){
        Id script{};std::copy_n(f.begin(),16,script.begin());x.open("wmscriptformat",{{"scripttype",ascii(guid_text(script))}},true);
    }else if(type.format_type!=Id{} || !f.empty())x.open("formatdata",{{"formattype",ascii(guid_text(type.format_type))},{"data",ascii(hex(f))}},true);
    x.close("wmmediatype");
}
inline void write_streams(XmlOut& x,const std::vector<std::uint16_t>& streams){for(const auto stream:streams)x.open("stream",{{"number",number(stream)}},true);}
// --- 讀取 ---
struct XmlText {void operator()(xmlChar* text)const{xmlFree(text);}};
inline bool same(const xmlChar* name,std::string_view key){
    if(!name)return false;const auto* text=reinterpret_cast<const char*>(name);std::size_t at=0;
    for(;text[at] && at<key.size();++at){auto c=text[at];if(c>='A' && c<='Z')c=static_cast<char>(c-'A'+'a');if(c!=key[at])return false;}
    return !text[at] && at==key.size();
}
inline bool element(const xmlNode* node,std::string_view key){return node->type==XML_ELEMENT_NODE && same(node->name,key);}
// 屬性值只由文字節點組成（預先定義的實體與字元參照在解析時已換成文字）；實體參照節點一律視為格式錯誤，不自行展開。
inline std::optional<std::string> attribute(const xmlNode* node,std::string_view key){
    for(const auto* a=node->properties;a;a=a->next){
        if(!same(a->name,key))continue;
        std::string out;
        for(const auto* child=a->children;child;child=child->next){
            if(child->type!=XML_TEXT_NODE)invalid();
            if(child->content)out+=reinterpret_cast<const char*>(child->content);
            if(out.size()>(1U<<20))invalid();
        }
        return out;
    }
    return std::nullopt;
}
inline std::string_view trimmed(std::string_view text){
    while(!text.empty() && (text.front()==' ' || text.front()=='\t'))text.remove_prefix(1);
    while(!text.empty() && (text.back()==' ' || text.back()=='\t'))text.remove_suffix(1);
    return text;
}
inline std::uint64_t unsigned_value(std::string_view text,std::uint64_t maximum){
    text=trimmed(text);int base=10;if(text.size()>2 && text[0]=='0' && (text[1]=='x' || text[1]=='X')){text.remove_prefix(2);base=16;}
    std::uint64_t value=0;const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value,base);
    if(text.empty() || error!=std::errc{} || end!=text.data()+text.size() || value>maximum)invalid();
    return value;
}
inline std::int64_t signed_value(std::string_view text,std::int64_t minimum,std::int64_t maximum){
    text=trimmed(text);std::int64_t value=0;const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
    if(text.empty() || error!=std::errc{} || end!=text.data()+text.size() || value<minimum || value>maximum)invalid();
    return value;
}
inline std::uint64_t unsigned_attribute(const xmlNode* node,std::string_view key,std::uint64_t maximum,std::uint64_t fallback){
    const auto text=attribute(node,key);return text?unsigned_value(*text,maximum):fallback;
}
inline std::int64_t signed_attribute(const xmlNode* node,std::string_view key,std::int64_t minimum,std::int64_t maximum){
    const auto text=attribute(node,key);return text?signed_value(*text,minimum,maximum):0;
}
// DWORD 欄位：十進位、0x 十六進位，或 -1 這類以有號值寫出的 DWORD。
inline std::uint32_t dword_attribute(const xmlNode* node,std::string_view key){
    const auto text=attribute(node,key);if(!text)return 0;
    const auto value=trimmed(*text);
    if(!value.empty() && value.front()=='-')return static_cast<std::uint32_t>(static_cast<std::int32_t>(signed_value(value,INT32_MIN,-1)));
    return static_cast<std::uint32_t>(unsigned_value(value,UINT32_MAX));
}
inline std::u16string text_attribute(const xmlNode* node,std::string_view key,std::size_t limit){
    const auto text=attribute(node,key);if(!text)return {};auto out=utf8_to_utf16_lossy(*text);if(out.size()>limit)invalid();return out;
}
inline void put(std::vector<std::uint8_t>& out,std::uint64_t value,unsigned width){for(unsigned n=0;n<width;++n)out.push_back(static_cast<std::uint8_t>(value>>(n*8)));}
inline std::vector<std::uint16_t> read_streams(const xmlNode* node){
    std::vector<std::uint16_t> out;
    for(const auto* child=node->children;child;child=child->next)if(element(child,"stream")){
        const auto stream=static_cast<std::uint16_t>(unsigned_attribute(child,"number",63,0));if(!stream || std::find(out.begin(),out.end(),stream)!=out.end())invalid();
        out.push_back(stream);
    }
    return out;
}
inline std::uint32_t compression_value(std::string_view text){
    // 四個字元且不是純數字、不以 0x 開頭：FOURCC（含空白，不修剪）。
    if(text.size()==4 && !std::all_of(text.begin(),text.end(),[](char c){return c>='0' && c<='9';}) && !(text[0]=='0' && (text[1]=='x' || text[1]=='X'))){
        std::uint32_t value=0;for(unsigned n=0;n<4;++n)value|=static_cast<std::uint32_t>(static_cast<std::uint8_t>(text[n]))<<(n*8);return value;
    }
    text=trimmed(text);if(text.empty())return 0;
    if(std::all_of(text.begin(),text.end(),[](char c){return c>='0' && c<='9';}) || (text.size()>2 && text[0]=='0' && (text[1]=='x' || text[1]=='X')))return static_cast<std::uint32_t>(unsigned_value(text,UINT32_MAX));
    if(text.size()!=4)invalid();
    std::uint32_t value=0;for(unsigned n=0;n<4;++n)value|=static_cast<std::uint32_t>(static_cast<std::uint8_t>(text[n]))<<(n*8);return value;
}
inline MediaType read_media_type(const xmlNode* node,const Id& major){
    MediaType out;out.major=major;
    if(const auto subtype=attribute(node,"subtype"))out.subtype=parse_guid(trimmed(*subtype));
    out.fixed=unsigned_attribute(node,"bfixedsizesamples",UINT32_MAX,0)!=0;out.temporal=unsigned_attribute(node,"btemporalcompression",UINT32_MAX,0)!=0;
    out.sample_size=static_cast<std::uint32_t>(unsigned_attribute(node,"lsamplesize",UINT32_MAX,0));
    for(const auto* child=node->children;child;child=child->next){
        if(element(child,"waveformatex")){
            const auto extra=unhex(attribute(child,"codecdata").value_or(""));if(extra.size()>0xffffU)invalid();
            out.format_type=wave_format;out.format.clear();
            put(out.format,unsigned_attribute(child,"wformattag",0xffff,0),2);put(out.format,unsigned_attribute(child,"nchannels",0xffff,0),2);
            put(out.format,unsigned_attribute(child,"nsamplespersec",UINT32_MAX,0),4);put(out.format,unsigned_attribute(child,"navgbytespersec",UINT32_MAX,0),4);
            put(out.format,unsigned_attribute(child,"nblockalign",0xffff,0),2);put(out.format,unsigned_attribute(child,"wbitspersample",0xffff,0),2);
            put(out.format,extra.size(),2);out.format.insert(out.format.end(),extra.begin(),extra.end());
        }else if(element(child,"videoinfoheader")){
            std::array<std::int64_t,8> rects{};const xmlNode* bitmap=nullptr;std::vector<std::uint8_t> extra;
            if(const auto data=attribute(child,"codecdata"))extra=unhex(*data);
            for(const auto* inner=child->children;inner;inner=inner->next){
                const bool source=element(inner,"rcsource"),target=element(inner,"rctarget");
                if(source || target){const std::size_t base=source?0:4;const std::array<std::string_view,4> sides{"left","top","right","bottom"};for(std::size_t n=0;n<4;++n)rects[base+n]=signed_attribute(inner,sides[n],INT32_MIN,INT32_MAX);}
                else if(element(inner,"bitmapinfoheader")){bitmap=inner;if(const auto data=attribute(inner,"codecdata"))extra=unhex(*data);}
            }
            if(!bitmap || extra.size()>UINT32_MAX-40U)invalid();
            out.format_type=video_info_format;out.format.clear();
            for(const auto value:rects)put(out.format,static_cast<std::uint32_t>(static_cast<std::int32_t>(value)),4);
            put(out.format,unsigned_attribute(child,"dwbitrate",UINT32_MAX,0),4);put(out.format,unsigned_attribute(child,"dwbiterrorrate",UINT32_MAX,0),4);
            put(out.format,static_cast<std::uint64_t>(signed_attribute(child,"avgtimeperframe",INT64_MIN,INT64_MAX)),8);
            const auto s32=[&](std::string_view key){return static_cast<std::uint32_t>(static_cast<std::int32_t>(signed_attribute(bitmap,key,INT32_MIN,INT32_MAX)));};
            put(out.format,40U+extra.size(),4);put(out.format,s32("biwidth"),4);put(out.format,s32("biheight"),4);
            put(out.format,unsigned_attribute(bitmap,"biplanes",0xffff,1),2);put(out.format,unsigned_attribute(bitmap,"bibitcount",0xffff,0),2);
            put(out.format,compression_value(attribute(bitmap,"bicompression").value_or("")),4);put(out.format,unsigned_attribute(bitmap,"bisizeimage",UINT32_MAX,0),4);
            put(out.format,s32("bixpelspermeter"),4);put(out.format,s32("biypelspermeter"),4);
            put(out.format,unsigned_attribute(bitmap,"biclrused",UINT32_MAX,0),4);put(out.format,unsigned_attribute(bitmap,"biclrimportant",UINT32_MAX,0),4);
            out.format.insert(out.format.end(),extra.begin(),extra.end());
        }else if(element(child,"wmscriptformat")){
            const auto script=parse_guid(trimmed(attribute(child,"scripttype").value_or("")));
            out.format_type=script_format;out.format.assign(script.begin(),script.end());
        }else if(element(child,"formatdata")){
            out.format_type=parse_guid(trimmed(attribute(child,"formattype").value_or("")));out.format=unhex(attribute(child,"data").value_or(""));
        }
    }
    return out;
}
inline StreamSettings read_stream(const xmlNode* node){
    StreamSettings out;
    const auto major=attribute(node,"majortype");if(!major)invalid();out.major=parse_guid(trimmed(*major));
    out.number=static_cast<std::uint16_t>(unsigned_attribute(node,"streamnumber",63,0));if(!out.number)invalid();
    out.name=text_attribute(node,"streamname",32767);out.connection=text_attribute(node,"inputname",32767);
    out.bitrate=dword_attribute(node,"bitrate");out.buffer_window=dword_attribute(node,"bufferwindow");out.transport=dword_attribute(node,"reliabletransport");
    out.complexity=text_attribute(node,"decodercomplexity",32767);out.language=text_attribute(node,"rfc1766langid",32767);
    out.type.major=out.major;
    for(const auto* child=node->children;child;child=child->next){
        if(element(child,"videomediaprops")){
            out.max_key_spacing=signed_attribute(child,"maxkeyframespacing",INT64_MIN,INT64_MAX);out.quality=static_cast<std::uint32_t>(unsigned_attribute(child,"quality",100,0));
        }else if(element(child,"dataunitextension")){
            DataUnitExtension extension;extension.system=parse_guid(trimmed(attribute(child,"extensionsystemid").value_or("")));
            extension.size=static_cast<std::uint16_t>(unsigned_attribute(child,"extensiondatasize",0xffff,0));extension.info=unhex(attribute(child,"extensionsysteminfo").value_or(""));
            if(out.extensions.size()>=0xffff)invalid();out.extensions.push_back(std::move(extension));
        }else if(element(child,"wmmediatype"))out.type=read_media_type(child,out.major);
    }
    return out;
}
}
// 設定檔 → .prx 字串（SaveProfile）。
inline std::u16string save_profile_xml(const ProfileSettings& profile){
    using namespace profile_detail;XmlOut x;
    x.open("profile",{{"version",number(profile.version)},{"storageformat",u"1"},{"name",profile.name},{"description",profile.description}},false);
    for(const auto& s:profile.streams){
        x.open("streamconfig",{{"majortype",ascii(guid_text(s.major))},{"streamnumber",number(s.number)},{"streamname",s.name},{"inputname",s.connection},{"bitrate",number(s.bitrate)},
                               {"bufferwindow",signed_number(static_cast<std::int32_t>(s.buffer_window))},{"reliabletransport",number(s.transport)},{"decodercomplexity",s.complexity},{"rfc1766langid",s.language}},false);
        if(s.major==video_major)x.open("videomediaprops",{{"maxkeyframespacing",signed_number(s.max_key_spacing)},{"quality",number(s.quality)}},true);
        for(const auto& e:s.extensions)x.open("dataunitextension",{{"extensionsystemid",ascii(guid_text(e.system))},{"extensiondatasize",number(e.size)},{"extensionsysteminfo",ascii(hex(e.info))}},true);
        write_media_type(x,s.type);
        x.close("streamconfig");
    }
    for(const auto& e:profile.exclusions){
        const bool empty=e.streams.empty() && e.records.empty();
        x.open("mutualexclusion",{{"type",ascii(guid_text(e.type))},{"name",e.name}},empty);if(empty)continue;
        write_streams(x,e.streams);
        for(const auto& [name,streams]:e.records){x.open("record",{{"name",name}},streams.empty());if(!streams.empty()){write_streams(x,streams);x.close("record");}}
        x.close("mutualexclusion");
    }
    for(const auto& b:profile.sharings){
        x.open("bandwidthsharing",{{"type",ascii(guid_text(b.type))},{"bitrate",number(b.bitrate)},{"bufferwindow",signed_number(static_cast<std::int32_t>(b.buffer_window))}},b.streams.empty());
        if(!b.streams.empty()){write_streams(x,b.streams);x.close("bandwidthsharing");}
    }
    if(profile.priorities){
        x.open("streamprioritization",{},profile.priorities->empty());
        if(!profile.priorities->empty()){for(const auto& r:*profile.priorities)x.open("stream",{{"number",number(r.stream)},{"mandatory",number(r.mandatory?1:0)}},true);x.close("streamprioritization");}
    }
    x.close("profile");return x.text;
}
// .prx 字串 → 設定檔（LoadProfileByData）；格式錯誤、數值超出範圍或串流編號重複時回空值。
inline std::optional<ProfileSettings> load_profile_xml(std::u16string_view text){
    using namespace profile_detail;
    std::string utf8;try{utf8=utf16_to_utf8(text);}catch(const std::invalid_argument&){return std::nullopt;}
    if(utf8.size()>static_cast<std::size_t>(INT_MAX))return std::nullopt;
    // 以 UTF-8 強制解析（字串已轉碼，XML_PARSE_IGNORE_ENC 忽略宣告中的 encoding）；不連網、不輸出錯誤訊息。.prx 沒有 DTD：
    // 含內部或外部 DTD（可宣告實體）的文件直接拒絕。
    const std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)> document(xmlReadMemory(utf8.data(),static_cast<int>(utf8.size()),nullptr,"UTF-8",
        XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING|XML_PARSE_IGNORE_ENC),&xmlFreeDoc);
    if(!document || document->intSubset || document->extSubset)return std::nullopt;
    const auto* root=xmlDocGetRootElement(document.get());if(!root || !element(root,"profile"))return std::nullopt;
    try{
        ProfileSettings out;
        out.version=static_cast<std::uint32_t>(unsigned_attribute(root,"version",UINT32_MAX,0x00090000));
        if(out.version!=0x00040000 && out.version!=0x00070000 && out.version!=0x00080000 && out.version!=0x00090000)invalid();
        out.name=text_attribute(root,"name",256);out.description=text_attribute(root,"description",1024);
        for(const auto* child=root->children;child;child=child->next){
            if(element(child,"streamconfig")){
                auto stream=read_stream(child);
                if(out.streams.size()>=63 || std::any_of(out.streams.begin(),out.streams.end(),[&](const StreamSettings& s){return s.number==stream.number;}))invalid();
                out.streams.push_back(std::move(stream));
            }else if(element(child,"mutualexclusion")){
                ExclusionSettings e;if(const auto type=attribute(child,"type"))e.type=parse_guid(trimmed(*type));
                e.name=text_attribute(child,"name",32767);e.streams=read_streams(child);
                for(const auto* record=child->children;record;record=record->next)if(element(record,"record")){
                    if(e.records.size()>=0xffff)invalid();e.records.emplace_back(text_attribute(record,"name",256),read_streams(record));
                }
                out.exclusions.push_back(std::move(e));
            }else if(element(child,"bandwidthsharing")){
                SharingSettings b;if(const auto type=attribute(child,"type"))b.type=parse_guid(trimmed(*type));
                b.bitrate=dword_attribute(child,"bitrate");b.buffer_window=dword_attribute(child,"bufferwindow");b.streams=read_streams(child);
                out.sharings.push_back(std::move(b));
            }else if(element(child,"streamprioritization")){
                std::vector<PriorityRecord> records;
                for(const auto* item=child->children;item;item=item->next)if(element(item,"stream")){
                    PriorityRecord r{static_cast<std::uint16_t>(unsigned_attribute(item,"number",0xffff,0)),unsigned_attribute(item,"mandatory",UINT32_MAX,0)!=0};
                    if(records.size()>=0xffff || std::any_of(records.begin(),records.end(),[&](const PriorityRecord& p){return p.stream==r.stream;}))invalid();
                    records.push_back(r);
                }
                out.priorities=std::move(records);
            }
        }
        return out;
    }catch(const std::invalid_argument&){return std::nullopt;}
    catch(const std::length_error&){return std::nullopt;} // std::bad_alloc 交給呼叫端（E_OUTOFMEMORY）
}
// IWMProfile3::GetExpectedPacketCount 的估計：位元率互斥群組只計最高位元率的串流，其餘串流相加；每個封包以
// asf_packet_size 計，扣除封包與 payload 標頭後的可用空間為 asf_packet_payload（與本引擎的 ASF 封包配置一致的估計值）。
constexpr std::uint32_t asf_packet_size=3200,asf_packet_payload=asf_packet_size-32;
inline std::uint64_t total_bitrate(const ProfileSettings& profile){
    std::array<bool,64> grouped{};std::uint64_t total=0;
    for(const auto& e:profile.exclusions){
        if(e.type!=profile_detail::bitrate_mutex)continue;std::uint32_t best=0;
        for(const auto number:e.streams){
            if(number>=grouped.size() || grouped[number])continue;
            const auto found=std::find_if(profile.streams.begin(),profile.streams.end(),[&](const StreamSettings& s){return s.number==number;});
            if(found==profile.streams.end())continue;grouped[number]=true;best=std::max(best,found->bitrate);
        }
        total+=best;
    }
    for(const auto& s:profile.streams)if(s.number>=grouped.size() || !grouped[s.number])total+=s.bitrate;
    return total;
}
inline std::uint64_t expected_packets(const ProfileSettings& profile,std::uint64_t milliseconds){
    const auto bytes=static_cast<unsigned __int128>(total_bitrate(profile))*milliseconds/8000U;
    const auto packets=(bytes+asf_packet_payload-1)/asf_packet_payload;
    return packets>UINT64_MAX?UINT64_MAX:static_cast<std::uint64_t>(packets);
}
}
