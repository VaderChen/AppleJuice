// mshtml.dll：ShowHTMLDialog、ShowModelessHTMLDialog、RunHTMLApplication（HTA）與 CreateHTMLPropertyPage。
// - 頁面以宿主原生網頁檢視（macOS WKWebView）顯示在引擎的對話框視窗內；沒有原生網頁檢視（無畫面模式）時傳回 E_FAIL。
// - 視窗以客體 DialogBoxIndirectParamW／CreateDialogIndirectParamW 建立（宿主 DialogProc），模態迴圈、擁有者停用與
//   視窗訊息沿用 user32；網頁檢視的識別碼是對話框模板的客體位址。非模態對話框關閉時（window.close、關閉按鈕、Esc、
//   IHTMLWindow2::close）先呼叫 onbeforeunload／onunload 處理常式再 DestroyWindow，WM_DESTROY 回收檢視、模板與 res: 模組。
// - ShowModelessHTMLDialog 傳回的 IHTMLWindow2（mshtml_window.inc，宿主 COM 物件）：name／status／defaultStatus／opener／
//   offscreenBuffering 與 9 個事件處理常式屬性、closed、close／focus／blur、navigate、open（另開非模態網頁對話框）、
//   showModalDialog、showHelp、alert／confirm／prompt、setTimeout／setInterval／clear*、execScript（只限 JavaScript）、
//   scroll*／move*／resize*、toString，以及 IDispatch（GetIDsOfNames／Invoke 依 mshtmdid.h 的 DISPID）。
//   頁面的 focus／blur／load／help（F1）／error／resize／scroll 事件經 0x10043 通知後呼叫對應處理常式。
// - 頁面端（文件開始時注入）：window.dialogArguments（引數的 JavaScript 等價值；IDispatch／陣列引數為 null）、
//   window.returnValue（分段傳送）、window.close()、dialogWidth／dialogHeight／dialogLeft／dialogTop、resizeTo／resizeBy／moveTo／moveBy，
//   HTA:APPLICATION 元素的 commandLine 與屬性（文件開始即可讀取）；頁面以 WKScriptMessageHandler（0x10043 事件，只接受主框架）通知宿主。
//   宿主把頁面訊息合併成最終狀態（returnValue、標題、幾何、關閉要求），不會因訊息量而遺失。
// - 頁面的 alert／confirm／prompt（0x10046 事件）以客體 MessageBoxW 與宿主建立的輸入對話框顯示，擁有者為網頁對話框。
// - res:// 網址由宿主讀取模組資源（預設類型 RT_HTML；RT_BITMAP 補上 BITMAPFILEHEADER）；file: 網址與磁碟路徑改為 x64arm-file:，
//   由宿主自 sandbox Windows 磁碟讀取（檢查讀取權限）。兩者只服務本服務建立的網頁檢視（0x10045 事件）。
// - 限制：returnValue 為物件／陣列或超過 4M 個 UTF-16 單位時傳回 VT_EMPTY；HTA 的 singleInstance、icon、applicationName、
//   contextMenu、selection、innerBorder、scrollFlat、navigable、borderStyle 不生效；對話框選項 help／status／edge／unadorned
//   不影響外觀；模態對話框的關閉按鈕直接結束對話框（不執行 onbeforeunload）；頁面內引用尚未載入模組的 res: 子資源回 404；
//   IHTMLWindow2 的 document／location／history／navigator／screen／Image／Option／clientInformation／external／_newEnum
//   無法取得（E_NOTIMPL，頁面內的 JavaScript 不受影響），event 固定為 NULL，frames 集合為空（length 0），
//   name／status 由宿主保存並寫入頁面（頁面自行修改不回傳），execScript 不傳回結果、VBScript 傳回 E_INVALIDARG。
#include "x64arm/windows_services.hpp"
#include "x64arm/readonly_files.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_geometry.hpp"
#include "x64arm/windows_runtime.hpp"
#include "ansi_codepage.hpp"
#include "dialog_template.hpp"
#include "resource_directory.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace x64arm {
namespace {
using Bytes=std::vector<std::uint8_t>;
constexpr std::uint32_t e_fail=0x80004005U,e_invalidarg=0x80070057U,e_pointer=0x80004003U,e_outofmemory=0x8007000EU,
    e_nointerface=0x80004002U,e_notimpl=0x80004001U,e_unexpected=0x8000FFFFU,file_not_found=0x80070002U,s_false=1U;
// 私用訊息：網頁檢視有待處理的頁面訊息（宿主 DialogProc 處理）。
constexpr std::uint32_t wm_web=0xCD48U;
constexpr std::size_t return_limit=1U<<22,dialog_limit=16,dialog_text_limit=16384,resource_limit=64U<<20,script_count_limit=1024,script_char_limit=1U<<23;
constexpr std::array<std::uint8_t,16> iid_unknown{0,0,0,0,0,0,0,0,0xC0,0,0,0,0,0,0,0x46};
constexpr std::array<std::uint8_t,16> iid_property_page{0x8D,0xB2,0x96,0xB1,0xB4,0xBA,0x1A,0x10,0xB6,0x9C,0x00,0xAA,0x00,0x34,0x1D,0x07};
constexpr std::array<std::uint8_t,16> iid_dispatch{0x00,0x04,0x02,0,0,0,0,0,0xC0,0,0,0,0,0,0,0x46};
constexpr std::array<std::uint8_t,16> iid_frames2{0x26,0x44,0x2C,0x33,0xCB,0x26,0xD0,0x11,0xB4,0x83,0x00,0xC0,0x4F,0xD9,0x01,0x19};
constexpr std::array<std::uint8_t,16> iid_window2{0x27,0x44,0x2C,0x33,0xCB,0x26,0xD0,0x11,0xB4,0x83,0x00,0xC0,0x4F,0xD9,0x01,0x19};
constexpr std::uint32_t disp_unknown_interface=0x80020001U,disp_member_not_found=0x80020003U,disp_param_not_found=0x80020004U,
    disp_type_mismatch=0x80020005U,disp_unknown_name=0x80020006U,disp_no_named_args=0x80020007U,disp_bad_index=0x8002000BU,
    disp_bad_param_count=0x8002000EU,disp_param_not_optional=0x8002000FU,e_accessdenied=0x80070005U;
// IHTMLWindow2 的值槽（客體 VARIANT 陣列）：0 opener、1 offscreenBuffering、2～10 事件處理常式
// （onfocus、onblur、onload、onbeforeunload、onunload、onhelp、onerror、onresize、onscroll；頁面事件位元 i 對應值槽 2+i）。
constexpr unsigned window_slots=11;

char16_t lower(char16_t c){return c>=u'A' && c<=u'Z'?static_cast<char16_t>(c+32):c;}
char16_t upper(char16_t c){return c>=u'a' && c<=u'z'?static_cast<char16_t>(c-32):c;}
std::u16string lowered(std::u16string_view text){std::u16string out(text);for(auto& c:out)c=lower(c);return out;}
std::u16string ascii(std::string_view text){std::u16string out;for(const char c:text)out.push_back(static_cast<char16_t>(static_cast<unsigned char>(c)));return out;}
std::u16string_view trimmed(std::u16string_view text){
    while(!text.empty() && (text.front()==u' ' || text.front()==u'\t' || text.front()==u'\r' || text.front()==u'\n'))text.remove_prefix(1);
    while(!text.empty() && (text.back()==u' ' || text.back()==u'\t' || text.back()==u'\r' || text.back()==u'\n'))text.remove_suffix(1);
    return text;
}
bool alpha(char16_t c){return (c>=u'a' && c<=u'z') || (c>=u'A' && c<=u'Z');}

// ==== JavaScript／JSON ====
std::u16string js_string(std::u16string_view text){
    std::u16string out=u"\"";
    for(const char16_t c:text){
        if(c==u'"' || c==u'\\'){out+=u'\\';out+=c;}
        else if(c<0x20 || c==0x2028 || c==0x2029 || c==u'<'){char buffer[8];std::snprintf(buffer,sizeof buffer,"\\u%04x",static_cast<unsigned>(c));out+=ascii(buffer);}
        else out+=c;
    }
    out+=u'"';return out;
}
std::u16string js_number(double value){
    if(std::isnan(value))return u"NaN";
    if(std::isinf(value))return value<0?u"-Infinity":u"Infinity";
    char buffer[40];std::snprintf(buffer,sizeof buffer,"%.17g",value);return ascii(buffer);
}
struct JsonValue {enum class Kind {Empty,Null,Bool,Number,String} kind{Kind::Empty};bool flag{};double number{};std::u16string text;};
std::optional<std::u16string> json_string(std::u16string_view t){
    if(t.size()<2 || t.front()!=u'"' || t.back()!=u'"')return std::nullopt;
    std::u16string out;const std::size_t end=t.size()-1;
    for(std::size_t i=1;i<end;++i){
        char16_t c=t[i];
        if(c!=u'\\'){out+=c;continue;}
        if(i+1>=end)return std::nullopt;
        switch(t[++i]){
        case u'"':c=u'"';break;case u'\\':c=u'\\';break;case u'/':c=u'/';break;
        case u'b':c=8;break;case u'f':c=12;break;case u'n':c=10;break;case u'r':c=13;break;case u't':c=9;break;
        case u'u':{
            if(i+4>=end)return std::nullopt;
            unsigned value=0;
            for(std::size_t k=1;k<=4;++k){
                const char16_t h=t[i+k];const int digit=h>=u'0' && h<=u'9'?h-u'0':h>=u'a' && h<=u'f'?h-u'a'+10:h>=u'A' && h<=u'F'?h-u'A'+10:-1;
                if(digit<0)return std::nullopt;value=value*16+static_cast<unsigned>(digit);
            }
            i+=4;c=static_cast<char16_t>(value);break;
        }
        default:return std::nullopt;
        }
        out+=c;
    }
    return out;
}
// 頁面傳回值（JSON.stringify 的結果或 undefined）：只取純量；物件與陣列視為 VT_EMPTY。
JsonValue parse_json(std::u16string_view json){
    JsonValue v;const auto t=trimmed(json);
    if(t==u"null"){v.kind=JsonValue::Kind::Null;return v;}
    if(t==u"true" || t==u"false"){v.kind=JsonValue::Kind::Bool;v.flag=t==u"true";return v;}
    if(!t.empty() && t.front()==u'"'){if(auto text=json_string(t)){v.kind=JsonValue::Kind::String;v.text=std::move(*text);}return v;}
    if(!t.empty() && (t.front()==u'-' || (t.front()>=u'0' && t.front()<=u'9'))){
        std::string a;for(const char16_t c:t){if(c>0x7F)return v;a.push_back(static_cast<char>(c));}
        char* stop=nullptr;const double d=std::strtod(a.c_str(),&stop);
        if(stop==a.c_str()+a.size() && std::isfinite(d)){v.kind=JsonValue::Kind::Number;v.number=d;}
    }
    return v;
}

// ==== 長度與選項 ====
// CSS 長度轉像素：沒有單位視為 px；em／pc＝16px、ex＝8px、pt＝4/3px、in＝96px、cm、mm。
std::optional<double> length_px(std::u16string_view text){
    text=trimmed(text);std::string number;std::size_t i=0;
    for(;i<text.size();++i){
        const char16_t c=text[i];
        if((c>=u'0' && c<=u'9') || c==u'.' || (i==0 && (c==u'-' || c==u'+')))number.push_back(static_cast<char>(c));else break;
    }
    if(number.empty() || number=="-" || number=="+" || number==".")return std::nullopt;
    char* stop=nullptr;const double value=std::strtod(number.c_str(),&stop);if(stop!=number.c_str()+number.size())return std::nullopt;
    const auto unit=lowered(trimmed(text.substr(i)));double scale=0;
    if(unit.empty() || unit==u"px")scale=1;else if(unit==u"em" || unit==u"pc")scale=16;else if(unit==u"ex")scale=8;
    else if(unit==u"pt")scale=96.0/72.0;else if(unit==u"in")scale=96;else if(unit==u"cm")scale=96/2.54;else if(unit==u"mm")scale=96/25.4;
    else return std::nullopt;
    const double px=value*scale;if(!std::isfinite(px))return std::nullopt;return px;
}
bool truthy(std::u16string_view value){const auto v=lowered(trimmed(value));return v==u"yes" || v==u"1" || v==u"on" || v==u"true";}
struct Options {std::optional<double> width,height,left,top;bool center{true},resizable{},scroll{true};};
Options parse_options(std::u16string_view text,bool features=false){
    Options o;if(features){o.resizable=true;o.center=true;}
    while(!text.empty()){
        auto end=text.find_first_of(u";,");const auto item=text.substr(0,end);text=end==std::u16string_view::npos?std::u16string_view{}:text.substr(end+1);
        const auto split=item.find_first_of(u":=");if(split==std::u16string_view::npos)continue;
        const auto key=lowered(trimmed(item.substr(0,split)));const auto value=trimmed(item.substr(split+1));
        if(key==u"dialogwidth")o.width=length_px(value);else if(key==u"dialogheight")o.height=length_px(value);
        else if(key==u"dialogleft")o.left=length_px(value);else if(key==u"dialogtop")o.top=length_px(value);
        else if(key==u"center")o.center=truthy(value);else if(key==u"resizable")o.resizable=truthy(value);else if(key==u"scroll")o.scroll=truthy(value);
        else if(features){   // window.open：width=、height=、left=、top=、scrollbars=
            if(key==u"width")o.width=length_px(value);else if(key==u"height")o.height=length_px(value);
            else if(key==u"left")o.left=length_px(value);else if(key==u"top")o.top=length_px(value);else if(key==u"scrollbars")o.scroll=truthy(value);
        }
    }
    return o;
}
std::int32_t pixels(double value,std::int32_t low,std::int32_t high){if(!std::isfinite(value))value=value>0?high:low;return static_cast<std::int32_t>(std::clamp(std::lround(value),static_cast<long>(low),static_cast<long>(high)));}

// ==== 網址 ====
std::u16string scheme_of(std::u16string_view url){
    const auto colon=url.find(u':');if(colon==std::u16string_view::npos || colon<2 || !alpha(url[0]))return {};
    for(std::size_t i=1;i<colon;++i){const char16_t c=url[i];if(!alpha(c) && !(c>=u'0' && c<=u'9') && c!=u'+' && c!=u'-' && c!=u'.')return {};}
    return lowered(url.substr(0,colon));
}
std::u16string percent(std::u16string_view text,bool keep_slash){
    std::u16string out;
    for(const char raw:utf16_to_utf8_lossy(text)){
        const auto c=static_cast<unsigned char>(raw);
        if((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='.' || c=='_' || c=='~' || (keep_slash && c=='/'))out.push_back(c);
        else{char buffer[4];std::snprintf(buffer,sizeof buffer,"%%%02X",static_cast<unsigned>(c));out+=ascii(buffer);}
    }
    return out;
}
// %XX 解碼（UTF-8）；格式錯誤時傳回 nullopt。
std::optional<std::u16string> unpercent(std::u16string_view text){
    std::string bytes;
    for(std::size_t i=0;i<text.size();++i){
        const char16_t c=text[i];
        if(c!=u'%'){
            const auto end=text.find(u'%',i);const auto run=text.substr(i,end==std::u16string_view::npos?std::u16string_view::npos:end-i);
            bytes+=utf16_to_utf8_lossy(run);i+=run.size()-1;continue;
        }
        if(i+2>=text.size())return std::nullopt;
        unsigned value=0;
        for(std::size_t k=1;k<=2;++k){
            const char16_t h=text[i+k];const int digit=h>=u'0' && h<=u'9'?h-u'0':h>=u'a' && h<=u'f'?h-u'a'+10:h>=u'A' && h<=u'F'?h-u'A'+10:-1;
            if(digit<0)return std::nullopt;value=value*16+static_cast<unsigned>(digit);
        }
        bytes.push_back(static_cast<char>(value));i+=2;
    }
    try{return utf8_to_utf16(bytes);}catch(const std::invalid_argument&){return std::nullopt;}
}
// 寬鬆的百分比解碼（URL 規範）：只解碼合法的 %XX，其他 '%' 保留；無效的 UTF-8 以 U+FFFD 取代。
std::u16string unpercent_lenient(std::u16string_view text){
    std::string bytes;
    const auto digit=[](char16_t h){return h>=u'0' && h<=u'9'?h-u'0':h>=u'a' && h<=u'f'?h-u'a'+10:h>=u'A' && h<=u'F'?h-u'A'+10:-1;};
    for(std::size_t i=0;i<text.size();){
        if(text[i]==u'%' && i+2<text.size() && digit(text[i+1])>=0 && digit(text[i+2])>=0){
            bytes.push_back(static_cast<char>(digit(text[i+1])*16+digit(text[i+2])));i+=3;continue;
        }
        // 到下一個 '%'（含本身不合法的 '%'）為止整段轉換，代理字元對不會被拆開。
        auto end=text.find(u'%',i+1);if(end==std::u16string_view::npos)end=text.size();
        bytes+=utf16_to_utf8_lossy(text.substr(i,end-i));i=end;
    }
    return utf8_to_utf16_lossy(bytes);
}
bool drive_path(std::u16string_view p){return p.size()>=3 && alpha(p[0]) && p[1]==u':' && (p[2]==u'\\' || p[2]==u'/');}
bool unc_path(std::u16string_view p){return p.size()>=3 && (p[0]==u'\\' || p[0]==u'/') && (p[1]==u'\\' || p[1]==u'/');}
// 磁碟或 UNC 路徑 → x64arm-file: 網址（宿主自 sandbox 磁碟讀取）。
std::u16string file_url(std::u16string_view path){
    std::u16string p(path);std::replace(p.begin(),p.end(),u'\\',u'/');
    if(unc_path(p))return u"x64arm-file://"+percent(std::u16string_view(p).substr(2),true);
    return u"x64arm-file:///"+percent(p,true);
}
// 查詢字串／片段：保留 URL 保留字元與既有的 %XX，其他（空白、非 ASCII 等）以 UTF-8 百分比編碼。
std::u16string escape_tail(std::u16string_view tail){
    std::u16string out;
    for(const char raw:utf16_to_utf8_lossy(tail)){
        const auto c=static_cast<unsigned char>(raw);
        if(c>0x20 && c<0x7F && c!='"' && c!='<' && c!='>' && c!='\\' && c!='^' && c!='`' && c!='{' && c!='}' && c!='|')out.push_back(c);
        else{char buffer[4];std::snprintf(buffer,sizeof buffer,"%%%02X",static_cast<unsigned>(c));out+=ascii(buffer);}
    }
    return out;
}
// 名稱（moniker 顯示名稱或 HTA 命令列）→ 網頁檢視可載入的網址。
std::optional<std::u16string> navigable(std::u16string_view raw,const std::u16string& directory){
    const auto name=trimmed(raw);if(name.empty())return std::nullopt;
    const auto scheme=scheme_of(name);
    if(scheme==u"file"){
        auto rest=name.substr(5);
        const auto cut=rest.find_first_of(u"?#");const auto tail=escape_tail(cut==std::u16string_view::npos?std::u16string_view{}:rest.substr(cut));
        rest=rest.substr(0,cut);
        std::size_t slashes=0;while(slashes<rest.size() && (rest[slashes]==u'/' || rest[slashes]==u'\\'))++slashes;
        rest.remove_prefix(slashes);
        bool local=false;
        if(slashes==2){   // file://localhost/C:/x.htm
            const auto host=rest.find_first_of(u"/\\");
            if(host!=std::u16string_view::npos && lowered(rest.substr(0,host))==u"localhost"){rest.remove_prefix(host+1);local=true;}
        }
        auto decoded=unpercent(rest);if(!decoded || decoded->empty())return std::nullopt;
        if(decoded->size()>=3 && alpha((*decoded)[0]) && (*decoded)[1]==u'|')(*decoded)[1]=u':';   // file:///C|/x.htm
        if(drive_path(*decoded))return file_url(*decoded)+tail;
        if(slashes>=2 && !local)return file_url(u"\\\\"+*decoded)+tail;
        return std::nullopt;
    }
    if(scheme==u"res"){
        auto rest=name.substr(4);while(!rest.empty() && rest.front()==u'/')rest.remove_prefix(1);
        const auto slash=rest.find(u'/');if(slash==std::u16string_view::npos || slash==0)return std::nullopt;
        // 段首的 '#' 是資源 ID 標記（/#2/#101）；其他位置的 '#' 與 '?' 開始片段／查詢。
        auto path=rest.substr(slash+1);std::size_t cut=std::u16string_view::npos;
        for(std::size_t i=0;i<path.size();++i)if(path[i]==u'?' || (path[i]==u'#' && i>0 && path[i-1]!=u'/')){cut=i;break;}
        const auto tail=escape_tail(cut==std::u16string_view::npos?std::u16string_view{}:path.substr(cut));path=path.substr(0,cut);
        const auto module=unpercent(rest.substr(0,slash)).value_or(std::u16string(rest.substr(0,slash)));
        const auto decoded=unpercent(path).value_or(std::u16string(path));
        return u"res://"+percent(module,false)+u"/"+percent(decoded,true)+tail;
    }
    if(scheme==u"javascript" || scheme==u"vbscript")return std::nullopt;
    if(!scheme.empty())return std::u16string(name);
    if(drive_path(name) || unc_path(name))return file_url(name);
    if(directory.empty())return std::nullopt;
    auto base=directory;if(base.back()!=u'\\' && base.back()!=u'/')base+=u'\\';
    return file_url(base+std::u16string(name));
}
// 相對網址依網頁檢視的網址解析（navigate、open、showModalDialog、showHelp）；絕對網址與磁碟路徑沿用 navigable。
std::optional<std::u16string> resolve_url(const std::u16string& base,std::u16string_view raw,const std::u16string& directory){
    const auto name=trimmed(raw);if(name.empty())return std::nullopt;
    constexpr auto npos=std::u16string_view::npos;
    const std::u16string_view whole(base);
    // 協定相對網址（//host/path）：基底有 authority 且不是 x64arm-file 時沿用基底的協定；否則 // 與 \\ 視為 UNC 路徑。
    if(name.starts_with(u"//")){
        const auto authority=whole.find(u"://");
        if(authority!=npos && whole.substr(0,authority)!=u"x64arm-file" && !scheme_of(whole).empty())
            return std::u16string(whole.substr(0,authority+1))+escape_tail(name);
    }
    if(!scheme_of(name).empty() || drive_path(name) || unc_path(name))return navigable(name,directory);
    std::u16string relative(name);std::replace(relative.begin(),relative.end(),u'\\',u'/');
    // 片段參照保留基底的查詢字串；查詢參照取代基底的查詢與片段。
    if(relative.front()==u'#')return std::u16string(whole.substr(0,whole.find(u'#')))+escape_tail(relative);
    const auto stem=whole.substr(0,whole.find_first_of(u"?#"));
    if(relative.front()==u'?')return std::u16string(stem)+escape_tail(relative);
    const auto authority=stem.find(u"://");if(authority==npos)return std::nullopt;
    // 路徑起點：authority 之後第一個 '/'（沒有路徑時為結尾）。根：一般為路徑起點；x64arm-file 的磁碟代號段（/C%3A）與 UNC 的共用名稱段屬於根。
    auto path_start=stem.find(u'/',authority+3);if(path_start==npos)path_start=stem.size();
    auto root=path_start;
    if(stem.substr(0,authority)==u"x64arm-file" && path_start<stem.size()){
        const auto segment_end=[&](std::size_t from){const auto e=stem.find(u'/',from);return e==npos?stem.size():e;};
        if(path_start==authority+3){
            const auto rest=stem.substr(path_start+1,segment_end(path_start+1)-path_start-1);
            if((rest.size()==2 && alpha(rest[0]) && rest[1]==u':') || (rest.size()==4 && alpha(rest[0]) && lowered(rest.substr(1))==u"%3a"))root=path_start+1+rest.size();
        }else root=segment_end(path_start+1);
    }
    if(relative.front()==u'/')return std::u16string(stem.substr(0,root))+escape_tail(relative);
    const auto slash=stem.rfind(u'/');
    if(slash==npos || slash<path_start)return std::u16string(stem.substr(0,path_start))+u"/"+escape_tail(relative);
    return std::u16string(stem.substr(0,slash+1))+escape_tail(relative);
}
// GetIDsOfNames：IHTMLWindow2 成員名稱（小寫）→ DISPID（mshtmdid.h）。
constexpr std::pair<std::u16string_view,std::uint32_t> window_members[]{
    {u"item",0},{u"length",1001},{u"frames",1100},{u"defaultstatus",1101},{u"status",1102},{u"settimeout",1172},{u"cleartimeout",1104},
    {u"alert",1105},{u"confirm",1110},{u"prompt",1111},{u"image",1125},{u"location",14},{u"history",2},{u"close",3},{u"opener",4},
    {u"navigator",5},{u"name",11},{u"parent",12},{u"open",13},{u"self",20},{u"top",21},{u"window",22},{u"navigate",25},
    {u"onfocus",0x8001177EU},{u"onblur",0x8001177FU},{u"onload",0x80011790U},{u"onbeforeunload",0x80011797U},{u"onunload",0x80011791U},
    {u"onhelp",0x8001177DU},{u"onerror",0x8001178DU},{u"onresize",0x80011794U},{u"onscroll",0x8001178FU},
    {u"document",1151},{u"event",1152},{u"_newenum",1153},{u"showmodaldialog",1154},{u"showhelp",1155},{u"screen",1156},{u"option",1157},
    {u"focus",1158},{u"closed",23},{u"blur",1159},{u"scroll",1160},{u"clientinformation",1161},{u"setinterval",1173},{u"clearinterval",1163},
    {u"offscreenbuffering",1164},{u"execscript",1165},{u"tostring",1166},{u"scrollby",1167},{u"scrollto",1168},{u"moveto",6},{u"moveby",7},
    {u"resizeto",9},{u"resizeby",8},{u"external",1169},
};
// Invoke：DISPID → vtable 索引（-1＝無）與型別。取值：1 BSTR、2 VARIANT、3 LONG、4 VARIANT_BOOL、5 IDispatch、6 IUnknown；
// 設定：1 BSTR、2 VARIANT（傳值）；方法：見 mshtml_window.inc 的 Invoke。
struct WindowMember {std::uint32_t dispid;std::int16_t get,put,call;std::uint8_t get_kind,put_kind,call_kind;};
constexpr WindowMember window_invoke[]{
    {0,-1,-1,7,0,0,10},{1001,8,-1,-1,3,0,0},{1100,9,-1,-1,5,0,0},{1101,11,10,-1,1,1,0},{1102,13,12,-1,1,1,0},{1172,-1,-1,14,0,0,6},
    {1104,-1,-1,15,0,0,2},{1105,-1,-1,16,0,0,1},{1110,-1,-1,17,0,0,4},{1111,-1,-1,18,0,0,5},{1125,19,-1,-1,5,0,0},{14,20,-1,-1,5,0,0},
    {2,21,-1,-1,5,0,0},{3,-1,-1,22,0,0,0},{4,24,23,-1,2,2,0},{5,25,-1,-1,5,0,0},{11,27,26,-1,1,1,0},{12,28,-1,-1,5,0,0},{13,-1,-1,29,0,0,11},
    {20,30,-1,-1,5,0,0},{21,31,-1,-1,5,0,0},{22,32,-1,-1,5,0,0},{25,-1,-1,33,0,0,1},
    {0x8001177EU,35,34,-1,2,2,0},{0x8001177FU,37,36,-1,2,2,0},{0x80011790U,39,38,-1,2,2,0},{0x80011797U,41,40,-1,2,2,0},{0x80011791U,43,42,-1,2,2,0},
    {0x8001177DU,45,44,-1,2,2,0},{0x8001178DU,47,46,-1,2,2,0},{0x80011794U,49,48,-1,2,2,0},{0x8001178FU,51,50,-1,2,2,0},
    {1151,52,-1,-1,5,0,0},{1152,53,-1,-1,5,0,0},{1153,54,-1,-1,6,0,0},{1154,-1,-1,55,0,0,9},{1155,-1,-1,56,0,0,12},{1156,57,-1,-1,5,0,0},
    {1157,58,-1,-1,5,0,0},{1158,-1,-1,59,0,0,0},{23,60,-1,-1,4,0,0},{1159,-1,-1,61,0,0,0},{1160,-1,-1,62,0,0,3},{1161,63,-1,-1,5,0,0},
    {1173,-1,-1,64,0,0,6},{1163,-1,-1,65,0,0,2},{1164,67,66,-1,2,2,0},{1165,-1,-1,68,0,0,7},{1166,-1,-1,69,0,0,8},
    {1167,-1,-1,70,0,0,3},{1168,-1,-1,71,0,0,3},{6,-1,-1,72,0,0,3},{7,-1,-1,73,0,0,3},{9,-1,-1,74,0,0,3},{8,-1,-1,75,0,0,3},{1169,76,-1,-1,5,0,0},
};
std::u16string mime_for(std::u16string_view name,std::optional<std::uint16_t> type){
    const auto dot=name.rfind(u'.');const auto ext=dot==std::u16string_view::npos?std::u16string{}:lowered(name.substr(dot+1));
    if(ext==u"htm" || ext==u"html" || ext==u"hta")return u"text/html";
    if(ext==u"css")return u"text/css";
    if(ext==u"js")return u"text/javascript";
    if(ext==u"json")return u"application/json";
    if(ext==u"xml")return u"text/xml";
    if(ext==u"txt")return u"text/plain";
    if(ext==u"gif")return u"image/gif";
    if(ext==u"png")return u"image/png";
    if(ext==u"jpg" || ext==u"jpeg")return u"image/jpeg";
    if(ext==u"bmp" || ext==u"dib")return u"image/bmp";
    if(ext==u"ico")return u"image/x-icon";
    if(ext==u"svg")return u"image/svg+xml";
    if(type==23)return u"text/html";
    if(type==2)return u"image/bmp";
    return u"application/octet-stream";
}
// RT_BITMAP 資源（BITMAPINFOHEADER 起始）補上 BITMAPFILEHEADER。
Bytes bitmap_file(const Bytes& dib){
    if(dib.size()<12)return dib;
    const auto u16at=[&](std::size_t at){return static_cast<std::uint32_t>(dib[at]|(dib[at+1]<<8));};
    const auto u32at=[&](std::size_t at){return static_cast<std::uint32_t>(dib[at]|(dib[at+1]<<8)|(dib[at+2]<<16))|(static_cast<std::uint32_t>(dib[at+3])<<24);};
    const auto header=u32at(0);std::uint64_t colors=0,masks=0,entry=4;
    if(header==12){const auto bits=u16at(10);colors=bits<=8?1ULL<<bits:0;entry=3;}
    else if(header>=40 && dib.size()>=40){
        const auto bits=u16at(14),compression=u32at(16),used=u32at(32);
        colors=used?used:(bits<=8?1ULL<<bits:0);if(header==40 && (compression==3 || compression==6))masks=compression==6?16:12;
    }else return dib;
    const std::uint64_t offset=14+header+masks+colors*entry,size=14+dib.size();
    if(offset>size || size>0xFFFFFFFFULL)return dib;
    Bytes out{'B','M'};
    for(unsigned i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(size>>(8*i)));
    for(unsigned i=0;i<4;++i)out.push_back(0);
    for(unsigned i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(offset>>(8*i)));
    out.insert(out.end(),dib.begin(),dib.end());return out;
}

// ==== HTA ====
std::map<std::u16string,std::u16string> hta_attributes(const Bytes& file){
    std::u16string text;
    if(file.size()>=2 && file[0]==0xFF && file[1]==0xFE){for(std::size_t i=2;i+1<file.size();i+=2)text.push_back(static_cast<char16_t>(file[i]|(file[i+1]<<8)));}
    else{const std::size_t skip=file.size()>=3 && file[0]==0xEF && file[1]==0xBB && file[2]==0xBF?3:0;text=utf8_to_utf16_lossy(std::string_view(reinterpret_cast<const char*>(file.data())+skip,file.size()-skip));}
    std::map<std::u16string,std::u16string> out;
    const auto lower_text=lowered(text);const auto at=lower_text.find(u"<hta:application");if(at==std::u16string::npos)return out;
    std::size_t i=at+16;
    const auto space=[&](char16_t c){return c==u' ' || c==u'\t' || c==u'\r' || c==u'\n';};
    while(i<text.size() && out.size()<64){
        while(i<text.size() && space(text[i]))++i;
        if(i>=text.size() || text[i]==u'>' || text[i]==u'/')break;
        const auto start=i;while(i<text.size() && !space(text[i]) && text[i]!=u'=' && text[i]!=u'>' && text[i]!=u'/')++i;
        auto key=lowered(std::u16string_view(text).substr(start,i-start));
        while(i<text.size() && space(text[i]))++i;
        std::u16string value;
        if(i<text.size() && text[i]==u'='){
            ++i;while(i<text.size() && space(text[i]))++i;
            if(i<text.size() && (text[i]==u'"' || text[i]==u'\'')){const auto quote=text[i++];const auto end=text.find(quote,i);if(end==std::u16string::npos)break;value=text.substr(i,end-i);i=end+1;}
            else{const auto begin=i;while(i<text.size() && !space(text[i]) && text[i]!=u'>')++i;value=text.substr(begin,i-begin);}
        }
        if(key.empty()){++i;continue;}
        out[std::move(key)]=std::move(value);
    }
    return out;
}

// OLE 日期（1899-12-30 起的日數，小數為當日時間）→ JavaScript 本地時間 Date 常值。
std::u16string js_date(double value){
    if(!std::isfinite(value) || value<=-657435.0 || value>=2958466.0)return u"null";
    const double day=std::trunc(value);const auto ms=std::llround(std::abs(value-day)*86400000.0);
    const long long z=static_cast<long long>(day)-25569+719468;   // 0000-03-01 起的日數
    const long long era=(z>=0?z:z-146096)/146097,doe=z-era*146097,yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
    const long long doy=doe-(365*yoe+yoe/4-yoe/100),mp=(5*doy+2)/153,d=doy-(153*mp+2)/5+1,m=mp<10?mp+3:mp-9,y=yoe+era*400+(m<=2?1:0);
    return u"new Date("+ascii(std::to_string(y))+u","+ascii(std::to_string(m-1))+u","+ascii(std::to_string(d))+u",0,0,0,"+ascii(std::to_string(ms))+u")";
}
// 輸入對話框（window.prompt）：說明文字、編輯框（ID 1001）、確定、取消。
Bytes prompt_template(const std::u16string& message,const std::u16string& text){
    DialogTemplate t;
    t.dword(0x80000000U|0x00C00000U|0x00080000U|0x80U|0x40U|0x800U);t.dword(0);   // WS_POPUP｜WS_CAPTION｜WS_SYSMENU｜DS_MODALFRAME｜DS_SETFONT｜DS_CENTER
    t.word(0);t.word(0);t.word(0);t.word(260);t.word(88);t.word(0);t.word(0);t.text(u"Explorer User Prompt");t.word(9);t.text(u"Segoe UI");
    t.item(0x80U,7,7,246,32,-1,0x82,u"",message);                 // STATIC｜SS_NOPREFIX
    t.item(0x00810080U,7,44,246,14,1001,0x81,u"",text);          // EDIT｜WS_BORDER｜WS_TABSTOP｜ES_AUTOHSCROLL
    t.item(0x00010001U,140,66,54,14,1,0x80,u"",u"OK");            // BS_DEFPUSHBUTTON
    t.item(0x00010000U,199,66,54,14,2,0x80,u"",u"Cancel");
    t.bytes[8]=static_cast<std::uint8_t>(t.count);t.bytes[9]=0;
    return t.bytes;
}

// 頁面端腳本：文件開始時注入主框架。
std::u16string bootstrap(const std::u16string& arguments,bool scroll,const std::optional<std::u16string>& command_line,bool events=false){
    std::u16string s=u"(function(){if(window.__x64armHtml)return;window.__x64armHtml=1;"
        u"var h=window.webkit&&window.webkit.messageHandlers&&window.webkit.messageHandlers.x64arm;"
        u"var post=function(k,v){try{if(h)h.postMessage(k+'\\n'+v);}catch(e){}};"
        // 宿主待執行腳本的協定：'ready'（文件開始、hash 變更、自往返快取還原）回報網址；leave＝宿主開始導覽，舊文件不再執行；done／ack＝已執行序號。
        u"var b={leaving:false,done:0,t:0,ack:function(n){post('ack',String(n));},"
        u"leave:function(){b.leaving=true;clearTimeout(b.t);b.t=setTimeout(function(){b.leaving=false;post('ready',location.href);},10000);}};"
        u"try{Object.defineProperty(window,'__x64armBoot',{value:b,configurable:false,enumerable:false,writable:false});}catch(e){}"
        u"window.addEventListener('hashchange',function(){b.leaving=false;clearTimeout(b.t);post('ready',location.href);},false);"
        u"window.addEventListener('pageshow',function(e){if(e.persisted){b.leaving=false;clearTimeout(b.t);post('ready',location.href);}},false);"
        // 同一文件的網址變更（history.pushState／replaceState、popstate）：只回報網址（相對網址的基準）。
        u"var url=function(){post('url',location.href);};window.addEventListener('popstate',url,false);"
        u"try{['pushState','replaceState'].forEach(function(n){var f=history[n];if(typeof f==='function')history[n]=function(){var r=f.apply(this,arguments);url();return r;};});}catch(e){}"
        u"var enc=function(v){if(v===undefined)return 'undefined';try{var s=JSON.stringify(v);return s===undefined?'undefined':s;}catch(e){return 'undefined';}};"
        u"var args=";
    s+=arguments;
    s+=u",ret;var def=function(n,g,t){try{Object.defineProperty(window,n,{get:g,set:t,configurable:true});}catch(e){}};"
        u"def('dialogArguments',function(){return args;},function(){});"
        u"var send=function(v){var e=enc(v),n=262144,i=0;while(e.length-i>n){var k=n,c=e.charCodeAt(i+k-1);if(c>=0xD800&&c<=0xDBFF)--k;"
        u"post('retpart',e.substr(i,k));i+=k;}post('return',e.substr(i));};"
        u"def('returnValue',function(){return ret;},function(v){ret=v;send(v);});"
        u"window.close=function(){post('close','');};"
        u"def('dialogWidth',function(){return window.innerWidth+'px';},function(v){post('width',String(v));});"
        u"def('dialogHeight',function(){return window.innerHeight+'px';},function(v){post('height',String(v));});"
        u"def('dialogLeft',function(){return window.screenX+'px';},function(v){post('left',String(v));});"
        u"def('dialogTop',function(){return window.screenY+'px';},function(v){post('top',String(v));});"
        u"window.resizeTo=function(w,y){post('outer',Number(w)+'\\n'+Number(y));};window.resizeBy=function(w,y){post('outerby',Number(w)+'\\n'+Number(y));};"
        u"window.moveTo=function(x,y){post('move',Number(x)+'\\n'+Number(y));};window.moveBy=function(x,y){post('moveby',Number(x)+'\\n'+Number(y));};"
        u"var title=function(){post('title',document.title||'');};";
    if(command_line){
        // <hta:application> 是 HTMLUnknownElement：在原型上定義，剖析期間執行的行內腳本即可讀取。
        s+=u"var cl=";s+=js_string(*command_line);
        s+=u";try{var P=window.HTMLUnknownElement&&HTMLUnknownElement.prototype;var app=function(e){return /(^|:)application$/i.test(e.tagName||'');};"
            u"var own=function(e,n,v){Object.defineProperty(e,n,{value:v,writable:true,configurable:true,enumerable:true});};"
            u"if(P){Object.defineProperty(P,'commandLine',{get:function(){return app(this)?cl:undefined;},set:function(v){own(this,'commandLine',v);},configurable:true});"
            u"['applicationName','border','borderStyle','caption','contextMenu','icon','innerBorder','maximizeButton','minimizeButton','navigable',"
            u"'scroll','scrollFlat','selection','showInTaskbar','singleInstance','sysMenu','version','windowState'].forEach(function(n){"
            u"Object.defineProperty(P,n,{get:function(){return app(this)?(this.getAttribute(n)||''):undefined;},set:function(v){own(this,n,v);},configurable:true});});}}catch(e){}";
    }
    if(events){
        // 頁面事件（IHTMLWindow2 處理常式）：同類事件 100 ms 內合併一次。
        s+=u"var pend={};var fire=function(n){if(pend[n])return;pend[n]=1;setTimeout(function(){pend[n]=0;post('event',n);},n=='scroll'||n=='resize'?100:0);};"
            u"['focus','blur','load','error','resize','scroll'].forEach(function(n){window.addEventListener(n,function(){fire(n);},false);});"
            u"window.addEventListener('keydown',function(e){if(e.key==='F1'){e.preventDefault();fire('help');}},false);";
    }
    s+=u"document.addEventListener('DOMContentLoaded',function(){title();"
        u"try{new MutationObserver(title).observe(document.head||document.documentElement,{subtree:true,childList:true,characterData:true});}catch(e){}";
    if(!scroll)s+=u"try{document.documentElement.style.overflow='hidden';if(document.body)document.body.style.overflow='hidden';}catch(e){}";
    s+=u"});post('ready',location.href);})();";
    return s;
}
}

// 頁面要求的幾何（合併後的最終值）：absolute＝設定值（outer＝外框尺寸），delta＝之後的累加。
struct MshtmlAxis {
    std::optional<double> absolute;bool outer{},set{};double delta{};
    void assign(double value,bool frame){absolute=value;outer=frame;delta=0;set=true;}
    void add(double value){delta=std::clamp(delta+value,-1e9,1e9);set=true;}
    double apply(double current,double frame) const {return (absolute?(outer?*absolute-frame:*absolute):current)+delta;}
};
struct MshtmlWebDialog {std::uint64_t token{};std::uint32_t kind{};std::u16string message,text;};   // kind：0 alert、1 confirm、2 prompt
struct MshtmlView {
    std::uint64_t window{};
    std::u16string url,script;
    bool signaled{},failed{},ended{},native{},page{},initialized{},close_requested{},result_overflow{},modeless{};
    std::uint64_t serial{};                 // 檢視序號（IHTMLWindow2 以序號辨識，模板位址可能重複使用）
    std::deque<std::uint8_t> events;        // 待呼叫的頁面事件（依到達順序；i 對應值槽 2+i）
    std::uint64_t object{};                 // 非模態：對話框持有內部參考的 IHTMLWindow2（WM_DESTROY 釋放）
    bool ready{};                           // 目前文件已回報 'ready'（宿主導覽時清除）
    std::deque<std::pair<std::uint64_t,std::u16string>> scripts;   // 待目前文件執行的腳本（序號、程式碼），文件 ack 後移除
    std::size_t script_chars{};std::uint64_t next_script{},sent{};   // sent＝已送出到目前文件的最大序號
    std::u16string module;                  // 非模態：持有的 res: 模組計數鍵（WM_DESTROY 釋放）
    std::optional<std::u16string> result;   // returnValue 的 JSON
    std::u16string partial;                 // 分段傳送中的 returnValue
    std::optional<std::u16string> title;    // 待套用的標題
    MshtmlAxis client_w,client_h,x,y;       // 待套用的幾何
    std::deque<MshtmlWebDialog> dialogs;    // 待顯示的 alert／confirm／prompt
    double width{},height{};std::optional<double> left,top;
    std::uint32_t show{};                   // HTA：初始化後的 ShowWindow 命令（0＝不變）
};
struct MshtmlPage {
    std::uint32_t refs{1};std::u16string url,title,module;
    std::uint64_t site{},window{},key{};std::vector<std::uint64_t> objects;
};
struct MshtmlPrompt {std::uint64_t window{};bool ok{};std::u16string text;};
struct MshtmlWindow {
    std::uint32_t refs{1},next_timer{};
    std::uint64_t view{},serial{},hwnd{},slots{};   // view＝檢視鍵；slots＝客體 VARIANT 值槽
    std::u16string name,status,default_status;
    std::uint8_t pushed{};   // 位元 0 name、1 status、2 defaultStatus：客體設定過，每次文件 ready 時重新套用
};
struct MshtmlState {
    std::map<std::uint64_t,MshtmlView> views;     // 鍵＝網頁檢視識別碼（對話框模板位址）
    std::map<std::uint64_t,MshtmlPage> pages;     // 鍵＝IPropertyPage 物件位址
    std::map<std::u16string,std::pair<std::uint64_t,std::uint32_t>> modules;  // res: 模組（小寫名稱）→ 以資料檔載入的控制代碼與參考數
    std::map<std::uint64_t,MshtmlPrompt> prompts; // 鍵＝輸入對話框序號（lParam）
    std::map<std::uint64_t,MshtmlWindow> windows; // 鍵＝IHTMLWindow2 物件位址
    std::uint64_t page_vtable{},window_vtable{},next_prompt{},next_serial{};
};

// 待執行腳本送到目前文件：文件以 __x64armBoot.done 略過已執行者並 ack；導覽離開中（leaving）或尚無 bootstrap（初始空白文件）時
// 不執行，待新文件的 'ready' 再送。names 時一併套用客體設定的 name／status／defaultStatus。
// after：只送出序號大於此值的腳本（文件 ready 時為 0，全部重送）。
static void flush_scripts(NativeGui& gui,std::uint64_t key,const MshtmlView& view,const MshtmlState& s,bool names,std::uint64_t after){
    std::u16string code=u"(function(b){if(!b||b.leaving)return;";
    if(names)for(const auto& [object,w]:s.windows){
        (void)object;if(w.serial!=view.serial)continue;
        if(w.pushed&1U)code+=u"try{window.name="+js_string(w.name)+u";}catch(e){}";
        if(w.pushed&2U)code+=u"try{window.status="+js_string(w.status)+u";}catch(e){}";
        if(w.pushed&4U)code+=u"try{window.defaultStatus="+js_string(w.default_status)+u";}catch(e){}";
        break;
    }
    bool any=false;
    for(const auto& [id,text]:view.scripts){
        if(id<=after)continue;any=true;
        const auto n=ascii(std::to_string(id));
        code+=u"if(b.done<"+n+u"){b.done="+n+u";try{(0,eval)("+js_string(text)+u");}catch(e){}}";
    }
    if(any)code+=u"b.ack(b.done);";
    else if(!names)return;
    code+=u"})(window.__x64armBoot);";
    gui.webview_script(key,code);
}

std::span<const WindowsServiceDescriptor> mshtml_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"mshtml.dll","ShowHTMLDialog",5},{"mshtml.dll","ShowModelessHTMLDialog",5},{"mshtml.dll","RunHTMLApplication",4,0,0,0x8},
        {"mshtml.dll","CreateHTMLPropertyPage",2},
        {"internal-mshtml","DialogProc",4,0,0,0x2},{"internal-mshtml","PromptProc",4,0,0,0x2},
        // IPropertyPage（依 vtable 順序）
        {"internal-mshtml-page","QueryInterface",3},{"internal-mshtml-page","AddRef",1},{"internal-mshtml-page","Release",1},
        {"internal-mshtml-page","SetPageSite",2},{"internal-mshtml-page","Activate",4,0,0,0x8},{"internal-mshtml-page","Deactivate",1},
        {"internal-mshtml-page","GetPageInfo",2},{"internal-mshtml-page","SetObjects",3,0,0,0x2},{"internal-mshtml-page","Show",2,0,0,0x2},
        {"internal-mshtml-page","Move",2},{"internal-mshtml-page","IsPageDirty",1},{"internal-mshtml-page","Apply",1},
        {"internal-mshtml-page","Help",2},{"internal-mshtml-page","TranslateAccelerator",2},
        // IHTMLWindow2（IDispatch→IHTMLFramesCollection2→IHTMLWindow2，依 vtable 順序；VARIANT 傳值參數以 aggregate 標記）
        {"internal-mshtml-window","QueryInterface",3},{"internal-mshtml-window","AddRef",1},{"internal-mshtml-window","Release",1},
        {"internal-mshtml-window","GetTypeInfoCount",2},{"internal-mshtml-window","GetTypeInfo",4,0,0,0x6},
        {"internal-mshtml-window","GetIDsOfNames",6,0,0,0x18},{"internal-mshtml-window","Invoke",9,0,0,0x1A},
        {"internal-mshtml-window","item",3},{"internal-mshtml-window","get_length",2},
        {"internal-mshtml-window","get_frames",2},{"internal-mshtml-window","put_defaultStatus",2},{"internal-mshtml-window","get_defaultStatus",2},
        {"internal-mshtml-window","put_status",2},{"internal-mshtml-window","get_status",2},
        {"internal-mshtml-window","setTimeout",5,0,0,0x4},{"internal-mshtml-window","clearTimeout",2,0,0,0x2},
        {"internal-mshtml-window","alert",2},{"internal-mshtml-window","confirm",3},{"internal-mshtml-window","prompt",4},
        {"internal-mshtml-window","get_Image",2},{"internal-mshtml-window","get_location",2},{"internal-mshtml-window","get_history",2},
        {"internal-mshtml-window","close",1},{"internal-mshtml-window","put_opener",2,0,0x2},{"internal-mshtml-window","get_opener",2},
        {"internal-mshtml-window","get_navigator",2},{"internal-mshtml-window","put_name",2},{"internal-mshtml-window","get_name",2},
        {"internal-mshtml-window","get_parent",2},{"internal-mshtml-window","open",6,0,0,0x10},{"internal-mshtml-window","get_self",2},
        {"internal-mshtml-window","get_top",2},{"internal-mshtml-window","get_window",2},{"internal-mshtml-window","navigate",2},
        {"internal-mshtml-window","put_onfocus",2,0,0x2},{"internal-mshtml-window","get_onfocus",2},
        {"internal-mshtml-window","put_onblur",2,0,0x2},{"internal-mshtml-window","get_onblur",2},
        {"internal-mshtml-window","put_onload",2,0,0x2},{"internal-mshtml-window","get_onload",2},
        {"internal-mshtml-window","put_onbeforeunload",2,0,0x2},{"internal-mshtml-window","get_onbeforeunload",2},
        {"internal-mshtml-window","put_onunload",2,0,0x2},{"internal-mshtml-window","get_onunload",2},
        {"internal-mshtml-window","put_onhelp",2,0,0x2},{"internal-mshtml-window","get_onhelp",2},
        {"internal-mshtml-window","put_onerror",2,0,0x2},{"internal-mshtml-window","get_onerror",2},
        {"internal-mshtml-window","put_onresize",2,0,0x2},{"internal-mshtml-window","get_onresize",2},
        {"internal-mshtml-window","put_onscroll",2,0,0x2},{"internal-mshtml-window","get_onscroll",2},
        {"internal-mshtml-window","get_document",2},{"internal-mshtml-window","get_event",2},{"internal-mshtml-window","get__newEnum",2},
        {"internal-mshtml-window","showModalDialog",5},{"internal-mshtml-window","showHelp",4,0,0x4},{"internal-mshtml-window","get_screen",2},
        {"internal-mshtml-window","get_Option",2},{"internal-mshtml-window","focus",1},{"internal-mshtml-window","get_closed",2},
        {"internal-mshtml-window","blur",1},{"internal-mshtml-window","scroll",3,0,0,0x6},{"internal-mshtml-window","get_clientInformation",2},
        {"internal-mshtml-window","setInterval",5,0,0,0x4},{"internal-mshtml-window","clearInterval",2,0,0,0x2},
        {"internal-mshtml-window","put_offscreenBuffering",2,0,0x2},{"internal-mshtml-window","get_offscreenBuffering",2},
        {"internal-mshtml-window","execScript",4},{"internal-mshtml-window","toString",2},
        {"internal-mshtml-window","scrollBy",3,0,0,0x6},{"internal-mshtml-window","scrollTo",3,0,0,0x6},
        {"internal-mshtml-window","moveTo",3,0,0,0x6},{"internal-mshtml-window","moveBy",3,0,0,0x6},
        {"internal-mshtml-window","resizeTo",3,0,0,0x6},{"internal-mshtml-window","resizeBy",3,0,0,0x6},
        {"internal-mshtml-window","get_external",2},
    };
    return rows;
}

// 網頁檢視事件：0x10043 頁面訊息合併到對應檢視的待處理狀態並通知其對話框；0x10046 alert／confirm／prompt 排入檢視
// （無法處理時立即以取消回覆）；0x10045 資源請求（res:／x64arm-file:）由宿主直接回覆。
void WindowsServices::queue_web_page_event(GuestMemory& memory,const GuiMessage& event){
    const auto signal=[&](MshtmlView& view){
        if(view.signaled)return;view.signaled=true;GuiMessage notice;notice.window=view.window;notice.message=wm_web;enqueue_gui_message(notice);
    };
    if(event.message==0x10046){
        const auto cancel=[&]{if(native_gui_)native_gui_->webview_dialog_reply(event.window,event.wparam,false,u"");};
        if(!mshtml_){cancel();return;}
        const auto found=mshtml_->views.find(event.window);
        if(found==mshtml_->views.end() || !found->second.window || found->second.ended || found->second.dialogs.size()>=dialog_limit || event.lparam>2){cancel();return;}
        const std::u16string_view all=event.text;const auto nul=all.find(u'\0');
        MshtmlWebDialog dialog;dialog.token=event.wparam;dialog.kind=static_cast<std::uint32_t>(event.lparam);
        dialog.message=std::u16string(all.substr(0,std::min(nul,dialog_text_limit)));
        if(nul!=std::u16string_view::npos)dialog.text=std::u16string(all.substr(nul+1,dialog_text_limit));
        found->second.dialogs.push_back(std::move(dialog));signal(found->second);return;
    }
    if(event.message==0x10043){
        if(!mshtml_)return;const auto found=mshtml_->views.find(event.window);if(found==mshtml_->views.end())return;
        auto& view=found->second;
        const std::u16string_view all=event.text;const auto newline=all.find(u'\n');
        const auto kind=all.substr(0,newline);const auto body=newline==std::u16string_view::npos?std::u16string_view{}:all.substr(newline+1);
        // returnValue：'retpart' 為前段，'return' 為最後一段（超過上限時結果為 VT_EMPTY）。
        if(kind==u"retpart"){
            if(view.result_overflow)return;
            if(view.partial.size()+body.size()>return_limit){view.result_overflow=true;std::u16string{}.swap(view.partial);}else view.partial.append(body);
            return;
        }
        if(kind==u"return"){
            if(view.result_overflow || view.partial.size()+body.size()>return_limit)view.result.reset();else view.result=view.partial+std::u16string(body);
            std::u16string{}.swap(view.partial);view.result_overflow=false;return;
        }
        // 文件就緒：網址作為相對網址的基準，並送出待執行腳本；ack：移除已執行的腳本。
        if(kind==u"url"){if(!body.empty() && body.size()<=32767)view.url=std::u16string(body);return;}
        if(kind==u"ready"){
            if(!body.empty() && body.size()<=32767)view.url=std::u16string(body);
            view.ready=true;
            if(view.native && native_gui_ && view.modeless && !view.ended){
                flush_scripts(*native_gui_,found->first,view,*mshtml_,true,0);
                if(!view.scripts.empty())view.sent=view.scripts.back().first;
            }
            return;
        }
        if(kind==u"ack"){
            std::uint64_t done=0;for(const char16_t c:body.substr(0,19)){if(c<u'0' || c>u'9')break;done=done*10+static_cast<std::uint64_t>(c-u'0');}
            while(!view.scripts.empty() && view.scripts.front().first<=done){view.script_chars-=view.scripts.front().second.size();view.scripts.pop_front();}
            return;
        }
        if(!view.window || view.page || view.ended)return;
        const auto pair=[&]()->std::optional<std::array<double,2>>{
            const auto split=body.find(u'\n');if(split==std::u16string_view::npos)return std::nullopt;
            const auto a=length_px(body.substr(0,split)),b=length_px(body.substr(split+1));if(!a || !b)return std::nullopt;return std::array<double,2>{*a,*b};
        };
        if(kind==u"close")view.close_requested=true;
        else if(kind==u"title")view.title=std::u16string(body.substr(0,1024));
        else if(kind==u"width" || kind==u"height" || kind==u"left" || kind==u"top"){
            const auto v=length_px(body);if(!v)return;
            if(kind==u"width")view.client_w.assign(*v,false);else if(kind==u"height")view.client_h.assign(*v,false);
            else if(kind==u"left")view.x.assign(*v,false);else view.y.assign(*v,false);
        }else if(kind==u"outer" || kind==u"outerby" || kind==u"move" || kind==u"moveby"){
            const auto v=pair();if(!v)return;
            if(kind==u"outer"){view.client_w.assign((*v)[0],true);view.client_h.assign((*v)[1],true);}
            else if(kind==u"outerby"){view.client_w.add((*v)[0]);view.client_h.add((*v)[1]);}
            else if(kind==u"move"){view.x.assign((*v)[0],false);view.y.assign((*v)[1],false);}
            else{view.x.add((*v)[0]);view.y.add((*v)[1]);}
        }else if(kind==u"event"){
            if(!view.modeless)return;
            static constexpr std::array<std::u16string_view,9> names{u"focus",u"blur",u"load",u"beforeunload",u"unload",u"help",u"error",u"resize",u"scroll"};
            const auto at=std::find(names.begin(),names.end(),body);if(at==names.end())return;
            // 依到達順序：focus／blur 只保留最後一個，其他同類事件已在佇列中時合併。
            const auto index=static_cast<std::uint8_t>(at-names.begin());
            if(index<2)std::erase_if(view.events,[](std::uint8_t e){return e<2;});
            else if(std::find(view.events.begin(),view.events.end(),index)!=view.events.end())return;
            if(view.events.size()>=32)return;
            view.events.push_back(index);
        }else return;
        signal(view);return;
    }
    if(event.message!=0x10045 || !native_gui_)return;
    const auto reply=[&](std::uint32_t status,const std::u16string& mime,const Bytes& bytes){native_gui_->webview_resource_reply(event.window,event.wparam,status,mime,bytes);};
    if(!mshtml_ || !mshtml_->views.contains(event.window)){reply(404,u"text/plain",{});return;}
    try{
        const std::u16string_view url=event.text;const auto clean=url.substr(0,url.find_first_of(u"?#"));const auto scheme=scheme_of(clean);
        if(scheme==u"x64arm-file"){
            auto rest=clean.substr(12);std::u16string path;
            if(rest.starts_with(u"///")){const auto d=unpercent(rest.substr(3));if(!d){reply(400,u"text/plain",{});return;}path=*d;}
            else if(rest.starts_with(u"//")){const auto d=unpercent(rest.substr(2));if(!d){reply(400,u"text/plain",{});return;}path=u"//"+*d;}
            else{reply(400,u"text/plain",{});return;}
            std::replace(path.begin(),path.end(),u'/',u'\\');
            const auto utf8=utf16_to_utf8(path);
            if(const auto denied=filesystem_.security_access(utf8,0x80000000U)){reply(denied==2 || denied==3?404U:403U,u"text/plain",{});return;}
            const auto file=filesystem_.open(utf8);
            if(file.error || !file.bytes){reply(file.error==5?403U:404U,u"text/plain",{});return;}
            if(file.bytes->size()>resource_limit){reply(500,u"text/plain",{});return;}
            reply(200,mime_for(path,std::nullopt),*file.bytes);return;
        }
        if(scheme!=u"res"){reply(404,u"text/plain",{});return;}
        auto rest=clean.substr(4);if(!rest.starts_with(u"//")){reply(400,u"text/plain",{});return;}
        rest.remove_prefix(2);const auto slash=rest.find(u'/');if(slash==std::u16string_view::npos){reply(404,u"text/plain",{});return;}
        const auto module=unpercent(rest.substr(0,slash));if(!module || module->empty()){reply(400,u"text/plain",{});return;}
        std::vector<std::u16string> segments;
        for(auto path=rest.substr(slash+1);!path.empty();){
            const auto end=path.find(u'/');const auto piece=unpercent(path.substr(0,end));if(!piece){reply(400,u"text/plain",{});return;}
            if(!piece->empty())segments.push_back(*piece);
            path=end==std::u16string_view::npos?std::u16string_view{}:path.substr(end+1);
        }
        if(segments.empty() || segments.size()>2){reply(404,u"text/plain",{});return;}
        // 鍵：「#數字」為 ID；類型另接受純數字。其他為名稱（不分大小寫）。
        struct Key {bool id{};std::uint16_t number{};std::u16string text;};
        const auto key_of=[](const std::u16string& s,bool type){
            Key k;std::u16string_view digits=s;if(!digits.empty() && digits.front()==u'#')digits.remove_prefix(1);else if(!type){k.text=s;return k;}
            bool numeric=!digits.empty() && digits.size()<=5;unsigned value=0;
            for(const char16_t c:digits){if(c<u'0' || c>u'9'){numeric=false;break;}value=value*10+static_cast<unsigned>(c-u'0');}
            if(numeric && value<=0xFFFF){k.id=true;k.number=static_cast<std::uint16_t>(value);}else k.text=s;
            return k;
        };
        const Key type=segments.size()==2?key_of(segments[0],true):Key{true,23,{}};const Key name=key_of(segments.back(),false);
        std::uint64_t handle=0;
        if(const auto loaded=mshtml_->modules.find(lowered(*module));loaded!=mshtml_->modules.end())handle=loaded->second.first;
        else handle=find_module(*module);
        const auto* image=handle?resource_image(handle):nullptr;if(!image){reply(404,u"text/plain",{});return;}
        const auto lookup=find_resource_entry(memory,image->base,image->size,std::span<const std::uint64_t>{},true);
        if(!lookup.present){reply(404,u"text/plain",{});return;}
        const auto limit=image->base+image->size;const auto root=lookup.root;
        const auto load16=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},16));};
        const auto load32=[&](std::uint64_t p){return static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));};
        const auto child=[&](std::uint64_t directory,const Key* key)->std::optional<std::pair<std::uint64_t,bool>>{
            const auto count=load16(directory+12)+load16(directory+14);
            for(std::uint32_t i=0;i<count && i<4096;++i){
                const auto entry=directory+16+8ULL*i;const auto id=load32(entry),target=load32(entry+4);bool match=key==nullptr;
                if(key && (id&0x80000000U)){
                    if(!key->id){
                        const auto at=root+(id&0x7FFFFFFFU);const auto n=load16(at);
                        if(n==key->text.size()){match=true;for(std::uint32_t k=0;k<n && match;++k)match=upper(static_cast<char16_t>(load16(at+2+2ULL*k)))==upper(key->text[k]);}
                    }
                }else if(key)match=key->id && (id&0xFFFFU)==key->number;
                if(match){const auto at=root+(target&0x7FFFFFFFU);if(at+16>limit)return std::nullopt;return std::pair{at,(target&0x80000000U)!=0};}
            }
            return std::nullopt;
        };
        const auto types=child(root,&type);if(!types || !types->second){reply(404,u"text/plain",{});return;}
        const auto names=child(types->first,&name);if(!names || !names->second){reply(404,u"text/plain",{});return;}
        const auto language=child(names->first,nullptr);if(!language || language->second){reply(404,u"text/plain",{});return;}
        const auto rva=load32(language->first),size=load32(language->first+4);
        if(size>resource_limit || rva>image->size || size>image->size-rva){reply(500,u"text/plain",{});return;}
        Bytes data(size);if(size)memory.read(GuestAddress{image->base+rva},data);
        const std::optional<std::uint16_t> type_id=type.id?std::optional<std::uint16_t>{type.number}:std::nullopt;
        reply(200,mime_for(name.text,type_id),type_id==2?bitmap_file(data):data);
    }
    catch(const MemoryFault&){reply(500,u"text/plain",{});}
    catch(const std::invalid_argument&){reply(400,u"text/plain",{});}
    catch(const std::exception&){reply(500,u"text/plain",{});}
}

std::optional<std::uint32_t> WindowsServices::invoke_mshtml(GuestState& entry,GuestMemory& mem,const WindowsServiceDescriptor& service){
    if(!mshtml_)mshtml_=std::make_shared<MshtmlState>();
    using DialogAnswer=std::pair<bool,std::u16string>;
    // 共用：alert（0）／confirm（1）／prompt（2）以客體 MessageBoxW 或輸入對話框顯示（擁有者 owner）；傳回（確定, 輸入文字）。
    const auto web_dialog=[this](GuestState& state,GuestMemory& memory,GuestScratch& scratch,std::uint64_t owner,std::uint32_t kind,
                                 std::u16string message,std::u16string text)->service_callback::Task<DialogAnswer>{
        const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;auto& s=*mshtml_;
        // C 字串語義：截到第一個 NUL；開頭的 U+FFFF 在對話框模板中表示序數，改為 U+FFFD。
        for(auto* t:{&message,&text}){
            if(const auto nul=t->find(u'\0');nul!=std::u16string::npos)t->resize(nul);
            if(t->size()>dialog_text_limit)t->resize(dialog_text_limit);
            if(!t->empty() && t->front()==u'\xFFFF')t->front()=u'\xFFFD';
        }
        if(kind<2){
            const auto caption=scratch.text(u"Message from webpage"),body=scratch.text(message);
            if(!caption || !body)co_return DialogAnswer{false,{}};
            const auto chosen=co_await service_callback::call(resolve("user32.dll","MessageBoxW").value,{owner,body,caption,kind==0?0x30U:0x21U});
            co_return DialogAnswer{kind==0 || chosen==1,{}};
        }
        const auto bytes=prompt_template(message,text);const auto tpl=allocate_heap(memory,bytes.size());
        if(!tpl)co_return DialogAnswer{false,{}};
        memory.write(GuestAddress{tpl},bytes);const auto id=++s.next_prompt;s.prompts[id]={};
        const auto chosen=co_await service_callback::call_value(resolve("user32.dll","DialogBoxIndirectParamW").value,
            {runtime_.image.base,tpl,owner,resolve("internal-mshtml","PromptProc").value,id});
        auto node=s.prompts.extract(id);(void)free_heap(memory,tpl,state);
        if(node.empty() || (chosen&mask)==mask || !node.mapped().ok)co_return DialogAnswer{false,{}};
        co_return DialogAnswer{true,std::move(node.mapped().text)};
    };
    // 共用：值槽內的事件處理常式（VT_DISPATCH）以 IDispatch::Invoke(DISPID_VALUE, DISPATCH_METHOD) 呼叫，無引數。
    const auto fire_handler=[this](GuestMemory& memory,GuestScratch& scratch,std::uint64_t slot)->service_callback::Task<bool>{
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;
        if(!slot || static_cast<std::uint16_t>(memory.load(GuestAddress{slot},16))!=9)co_return false;
        const auto target=memory.load(GuestAddress{slot+8},bits)&mask;if(!target)co_return false;
        const auto table=memory.load(GuestAddress{target},bits)&mask;
        const auto method=[&](unsigned index){return memory.load(GuestAddress{table+std::uint64_t{index}*unit},bits)&mask;};
        const std::size_t size=16+4U*unit+24;const auto block=scratch.allocate(size);if(!block)co_return false;   // IID_NULL、DISPPARAMS、結果
        memory.write(GuestAddress{block},Bytes(size,0));
        const auto params=block+16,result=block+16+4ULL*unit;
        (void)co_await service_callback::call(method(1),{target});
        (void)co_await service_callback::call(method(6),{target,0,block,0,1,params,result,0,0});
        (void)co_await service_callback::call(resolve("oleaut32.dll","VariantClear").value,{result});
        (void)co_await service_callback::call(method(2),{target});
        co_return true;
    };
    // ==== 宿主 DialogProc（不經協程；需要客體 user32 時以 start_callbacks 呼叫）====
    if(std::string_view(service.family)=="internal-mshtml"){
        auto& state=entry;auto& memory=mem;auto& s=*mshtml_;
        const WindowsCall arg(state,memory,service);
        const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
        const auto window=arg(0);const auto message=static_cast<std::uint32_t>(arg(1));const auto wparam=arg(2),lparam=arg(3);
        const auto end_dialog=[this](MshtmlView& view,bool failed){
            view.ended=true;view.failed=view.failed || failed;
            if(const auto w=gui_.windows.find(view.window);w!=gui_.windows.end() && w->second.modal){w->second.ended=true;w->second.dialog_result=failed?0:1;}
        };
        // ==== window.prompt 輸入對話框 ====
        if(std::string_view(service.symbol)=="PromptProc"){
            if(message==0x110){if(const auto p=s.prompts.find(lparam);p!=s.prompts.end())p->second.window=window;return finish(1);}
            const auto p=std::find_if(s.prompts.begin(),s.prompts.end(),[&](const auto& e){return e.second.window==window;});
            if(p==s.prompts.end())return finish(0);
            const auto close=[&](bool ok){
                if(ok)for(const auto& [handle,child]:gui_.windows){(void)handle;if(child.parent==window && child.id==1001){p->second.text=child.title;break;}}
                p->second.ok=ok;
                if(const auto w=gui_.windows.find(window);w!=gui_.windows.end() && w->second.modal){w->second.ended=true;w->second.dialog_result=ok?1:2;}
            };
            if(message==0x0111 && !((wparam>>16)&0xFFFFU) && ((wparam&0xFFFFU)==1 || (wparam&0xFFFFU)==2)){close((wparam&0xFFFFU)==1);return finish(1);}
            if(message==0x0010){close(false);return finish(1);}
            return finish(0);
        }
        // ==== 頁面訊息（協程：需要等待客體 SetWindowPos／MessageBoxW／輸入對話框）====
        if(message==wm_web){
            return service_callback::invoke<std::optional<std::uint32_t>>(this,threads_.current,entry,mem,"MshtmlWeb",
                [this](GuestState& st,GuestMemory& m,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){start_callbacks(st,m,{{target,std::move(args)}},Continuation::NestedResult,id);},
                [this,service,end_dialog,web_dialog,fire_handler](GuestState& state,GuestMemory& memory)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall arg(state,memory,service);
                const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
                const auto window=arg(0);auto& s=*mshtml_;
                const auto find_view=[&]()->std::pair<std::uint64_t,MshtmlView*>{
                    for(auto& [key,view]:s.views)if(view.window==window)return {key,&view};return {0,nullptr};
                };
                std::uint64_t key=0;MshtmlView* view=nullptr;std::tie(key,view)=find_view();if(!view)co_return finish(0);
                view->signaled=false;
                GuestScratch scratch(*this,memory,state);
                const auto serial=view->serial;const unsigned vsize=x86_?16U:24U;
                const auto handler_slot=[&](unsigned index)->std::uint64_t{
                    for(const auto& [object,w]:s.windows){(void)object;if(w.serial==serial && w.slots)return w.slots+std::uint64_t{index}*vsize;}return 0;
                };
                if(view->close_requested){
                    view->close_requested=false;
                    if(!view->page && !view->ended){
                        if(view->modeless){
                            // 非模態：onbeforeunload、onunload 後銷毀視窗（WM_DESTROY 回收）。
                            view->ended=true;view->events.clear();
                            for(const unsigned index:{5U,6U})(void)co_await fire_handler(memory,scratch,handler_slot(index));
                            (void)co_await service_callback::call(resolve("user32.dll","DestroyWindow").value,{window});
                            co_return finish(1);
                        }
                        end_dialog(*view,false);
                    }
                }
                if(!view->page && !view->ended){
                    if(view->title){
                        if(const auto w=gui_.windows.find(window);w!=gui_.windows.end()){w->second.title=*view->title;present_gui(window);}
                        view->title.reset();
                    }
                    const bool sized=view->client_w.set || view->client_h.set,moved=view->x.set || view->y.set;
                    if(const auto w=gui_.windows.find(window);(sized || moved) && w!=gui_.windows.end()){
                        const auto insets=gui_frame_insets(w->second);
                        const auto dx=static_cast<std::int32_t>(insets.left+insets.right),dy=static_cast<std::int32_t>(insets.top+insets.bottom);
                        const auto client_w=pixels(view->client_w.apply(w->second.width,dx),1,16384),client_h=pixels(view->client_h.apply(w->second.height,dy),1,16384);
                        const auto x=pixels(view->x.apply(w->second.x,0),-32768,32767),y=pixels(view->y.apply(w->second.y,0),-32768,32767);
                        view->client_w=view->client_h=view->x=view->y=MshtmlAxis{};
                        (void)co_await service_callback::call(resolve("user32.dll","SetWindowPos").value,{window,0,static_cast<std::uint32_t>(x),static_cast<std::uint32_t>(y),
                            static_cast<std::uint32_t>(client_w+dx),static_cast<std::uint32_t>(client_h+dy),0x14U|(sized?0U:1U)|(moved?0U:2U)});
                    }
                }
                // 非模態：頁面事件的處理常式。
                for(std::tie(key,view)=find_view();view && view->modeless && !view->ended && !view->events.empty();std::tie(key,view)=find_view()){
                    const auto index=view->events.front();view->events.pop_front();
                    (void)co_await fire_handler(memory,scratch,handler_slot(2U+index));
                }
                // alert／confirm／prompt：依序顯示，以網頁對話框為擁有者。
                for(;;){
                    std::tie(key,view)=find_view();if(!view || view->dialogs.empty())break;
                    auto request=std::move(view->dialogs.front());view->dialogs.pop_front();
                    DialogAnswer answer{false,{}};
                    if(!view->ended)answer=co_await web_dialog(state,memory,scratch,window,request.kind,std::move(request.message),std::move(request.text));
                    if(native_gui_)native_gui_->webview_dialog_reply(key,request.token,answer.first,answer.second);
                }
                co_return finish(1);
            });
        }
        const auto set_window_pos=[&](std::int32_t x,std::int32_t y,std::int32_t cx,std::int32_t cy,std::uint32_t flags){
            return GuestCallback{resolve("user32.dll","SetWindowPos").value,{window,0,static_cast<std::uint32_t>(x),static_cast<std::uint32_t>(y),
                static_cast<std::uint32_t>(cx),static_cast<std::uint32_t>(cy),flags}};
        };
        if(message==0x110){
            const auto found=s.views.find(lparam);if(found==s.views.end())return finish(0);
            auto& view=found->second;view.window=window;view.initialized=true;
            bool created=false;
            if(native_gui_ && gui_.windows.contains(window)){present_gui(window);created=native_gui_->webview_create(lparam,window);}
            const auto wit=gui_.windows.find(window);
            if(!created || wit==gui_.windows.end()){view.failed=true;if(!view.page)end_dialog(view,true);return finish(0);}
            view.native=true;
            const auto& w=wit->second;
            const auto client_w=view.page?static_cast<std::int32_t>(w.width):pixels(view.width,1,16384);
            const auto client_h=view.page?static_cast<std::int32_t>(w.height):pixels(view.height,1,16384);
            native_gui_->webview_user_script(lparam,view.script);
            native_gui_->webview_bounds(lparam,{0,0,client_w,client_h});native_gui_->webview_visible(lparam,true);
            native_gui_->webview_navigate(lparam,view.url);
            if(view.page)return finish(0);
            // 外框尺寸＝工作區＋邊框；未指定位置時置中於擁有者（沒有時為主螢幕工作區）。
            const auto insets=gui_frame_insets(w);
            const auto outer_w=client_w+static_cast<std::int32_t>(insets.left+insets.right),outer_h=client_h+static_cast<std::int32_t>(insets.top+insets.bottom);
            std::array<std::int32_t,4> area{0,0,1280,800};
            if(const auto& monitors=gui_monitors();!monitors.empty()){
                area=monitors.front().work;for(const auto& m:monitors)if(m.primary)area=m.work;
            }
            const auto owner_handle=w.owner?w.owner:w.parent;
            if(const auto o=gui_.windows.find(owner_handle);owner_handle && o!=gui_.windows.end()){
                const auto oi=gui_frame_insets(o->second);
                area={o->second.x,o->second.y,o->second.x+static_cast<std::int32_t>(o->second.width+oi.left+oi.right),o->second.y+static_cast<std::int32_t>(o->second.height+oi.top+oi.bottom)};
            }
            const auto x=view.left?pixels(*view.left,-32768,32767):area[0]+((area[2]-area[0])-outer_w)/2;
            const auto y=view.top?pixels(*view.top,-32768,32767):area[1]+((area[3]-area[1])-outer_h)/2;
            std::vector<GuestCallback> calls{set_window_pos(x,y,outer_w,outer_h,0x14)};
            if(view.show)calls.push_back({resolve("user32.dll","ShowWindow").value,{window,view.show}});
            start_callbacks(state,memory,std::move(calls),Continuation::Return,1);return std::nullopt;
        }
        if(message==0x0002){
            // WM_DESTROY（協程：非模態對話框釋放 IHTMLWindow2 的內部參考時可能需要客體 VariantClear，以及 FreeLibrary）。
            return service_callback::invoke<std::optional<std::uint32_t>>(this,threads_.current,entry,mem,"MshtmlDestroy",
                [this](GuestState& st,GuestMemory& m,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){start_callbacks(st,m,{{target,std::move(args)}},Continuation::NestedResult,id);},
                [this,service](GuestState& state,GuestMemory& memory)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall arg(state,memory,service);
                const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
                const auto window=arg(0);auto& s=*mshtml_;
                const auto found=std::find_if(s.views.begin(),s.views.end(),[&](const auto& e){return e.second.window==window;});
                if(found==s.views.end())co_return finish(0);
                const auto key=found->first;auto& view=found->second;
                // 銷毀網頁檢視（原生端以取消完成未回覆的 alert／confirm／prompt，並丟棄尚未取走的頁面事件）。
                if(view.native){native_gui_->webview_destroy(key);view.native=false;}
                if(!view.modeless){
                    view.window=0;view.dialogs.clear();view.title.reset();view.close_requested=false;
                    view.client_w=view.client_h=view.x=view.y=MshtmlAxis{};co_return finish(0);
                }
                // 非模態：回收檢視與模板；釋放 IHTMLWindow2 的內部參考（最後一個時清除值槽並釋放物件）與 res: 模組。
                const auto module=std::move(view.module);const auto object=view.object;
                s.views.erase(found);(void)free_heap(memory,key,state);
                if(const auto w=s.windows.find(object);object && w!=s.windows.end() && !--w->second.refs){
                    const auto slots=w->second.slots;s.windows.erase(w);const unsigned vsize=x86_?16U:24U;
                    for(unsigned i=0;i<window_slots;++i)(void)co_await service_callback::call(resolve("oleaut32.dll","VariantClear").value,{slots+std::uint64_t{i}*vsize});
                    (void)free_heap(memory,slots,state);(void)free_heap(memory,object,state);
                }
                if(const auto m=s.modules.find(module);!module.empty() && m!=s.modules.end() && !--m->second.second){
                    const auto handle=m->second.first;s.modules.erase(m);
                    (void)co_await service_callback::call(resolve("kernel32.dll","FreeLibrary").value,{handle});
                }
                co_return finish(0);
            });
        }
        const auto found=std::find_if(s.views.begin(),s.views.end(),[&](const auto& e){return e.second.window==window;});
        if(found==s.views.end())return finish(0);
        const auto key=found->first;auto& view=found->second;
        switch(message){
        case 0x0005:  // WM_SIZE
            if(view.native)native_gui_->webview_bounds(key,{0,0,static_cast<std::int32_t>(lparam&0xFFFFU),static_cast<std::int32_t>((lparam>>16)&0xFFFFU)});
            return finish(0);
        case 0x0007:  // WM_SETFOCUS
            if(view.native)native_gui_->webview_focus(key);return finish(0);
        case 0x0010:  // WM_CLOSE
        case 0x0111:  // WM_COMMAND：IDCANCEL（Esc）
            if(view.page || (message==0x0111 && ((wparam&0xFFFFU)!=2 || ((wparam>>16)&0xFFFFU))))return finish(0);
            if(view.modeless){
                if(!view.ended){
                    view.close_requested=true;
                    if(!view.signaled){view.signaled=true;GuiMessage notice;notice.window=view.window;notice.message=wm_web;enqueue_gui_message(notice);}
                }
                return finish(1);
            }
            end_dialog(view,false);return finish(1);
        default:break;
        }
        return finish(0);
    }
    // ==== 匯出與 IPropertyPage（協程：需要呼叫客體函式）====
    return service_callback::invoke<std::optional<std::uint32_t>>(this,threads_.current,entry,mem,"Mshtml",
        [this](GuestState& state,GuestMemory& memory,std::uint64_t target,std::vector<std::uint64_t> args,std::uint64_t id){start_callbacks(state,memory,{{target,std::move(args)}},Continuation::NestedResult,id);},
        [this,service,web_dialog](GuestState& state,GuestMemory& memory)->service_callback::Task<std::optional<std::uint32_t>>{
    const WindowsCall arg(state,memory,service);const std::string_view family=service.family,name=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    auto& s=*mshtml_;
    const unsigned unit=x86_?4U:8U,vsize=x86_?16U:24U;const auto bits=static_cast<std::uint8_t>(unit*8);const std::uint64_t mask=x86_?0xFFFFFFFFULL:~0ULL;
    const auto load_pointer=[&](std::uint64_t p){return memory.load(GuestAddress{p},bits);};
    const auto put_pointer=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v);};
    const auto method=[&](std::uint64_t object,unsigned index){return load_pointer(load_pointer(object)+std::uint64_t{index}*unit);};
    const auto user32=[&](std::string_view symbol){return resolve("user32.dll",symbol).value;};
    const auto valid=[&](std::uint64_t p,std::size_t n,Access access){
        if(!p)return false;try{memory.check(GuestAddress{p},n,access);return true;}catch(const MemoryFault&){return false;}
    };
    GuestScratch scratch(*this,memory,state);
    // 對話框模板：WS_POPUP/WS_CHILD 等樣式由呼叫端決定；沒有控制項，尺寸在 WM_INITDIALOG 以像素設定。
    const auto make_template=[&](std::uint32_t style,std::uint32_t ex_style)->std::uint64_t{
        DialogTemplate t;t.dword(style|0x40U);t.dword(ex_style);t.word(0);t.word(0);t.word(0);t.word(10);t.word(10);
        t.word(0);t.word(0);t.text(u"");t.word(9);t.text(u"Segoe UI");
        const auto address=allocate_heap(memory,t.bytes.size());if(address)memory.write(GuestAddress{address},t.bytes);return address;
    };
    // res: 網址的模組：尚未載入時以資料檔載入（LOAD_LIBRARY_AS_DATAFILE）並計數；傳回計數表的鍵（空字串＝不需釋放）。
    const auto acquire_module=[&](const std::u16string& url)->service_callback::Task<std::u16string>{
        if(scheme_of(url)!=u"res")co_return std::u16string{};
        const auto rest=std::u16string_view(url).substr(6);const auto module=unpercent(rest.substr(0,rest.find(u'/')));
        if(!module || module->empty())co_return std::u16string{};
        auto key=lowered(*module);
        if(const auto loaded=s.modules.find(key);loaded!=s.modules.end()){++loaded->second.second;co_return key;}
        if(find_module(*module))co_return std::u16string{};
        const auto path=scratch.text(*module);if(!path)co_return std::u16string{};
        const auto handle=(co_await service_callback::call_value(resolve("kernel32.dll","LoadLibraryExW").value,{path,0,2}))&mask;
        if(!handle)co_return std::u16string{};
        // 等候期間其他呼叫者可能已登錄同一模組：沿用其計數並釋放本次載入。
        if(const auto loaded=s.modules.find(key);loaded!=s.modules.end()){
            ++loaded->second.second;(void)co_await service_callback::call(resolve("kernel32.dll","FreeLibrary").value,{handle});co_return key;
        }
        s.modules[key]={handle,1};co_return key;
    };
    const auto release_module=[&](const std::u16string& key)->service_callback::Task<bool>{
        if(key.empty())co_return false;
        const auto found=s.modules.find(key);if(found==s.modules.end() || --found->second.second)co_return false;
        const auto handle=found->second.first;s.modules.erase(found);
        (void)co_await service_callback::call(resolve("kernel32.dll","FreeLibrary").value,{handle});co_return true;
    };
    // VARIANT → JavaScript 常值。
    const auto variant_js=[&](std::uint64_t at)->std::u16string{
        if(!at)return u"undefined";
        auto vt=static_cast<std::uint32_t>(memory.load(GuestAddress{at},16));std::uint64_t data=at+8;bool byref=false;
        if(vt&0x4000U){
            data=load_pointer(at+8);vt&=~0x4000U;byref=true;if(!data)return u"null";
            if(vt==12){at=data;vt=static_cast<std::uint32_t>(memory.load(GuestAddress{at},16));if(vt&0x4000U || vt==12)return u"null";data=at+8;byref=false;}
        }
        if(vt&0x2000U)return u"null";
        const auto load=[&](std::uint8_t width){return memory.load(GuestAddress{data},width);};
        switch(vt){
        case 0:case 10:return u"undefined";
        case 1:return u"null";
        case 2:return js_number(static_cast<std::int16_t>(load(16)));
        case 3:case 22:return js_number(static_cast<std::int32_t>(load(32)));
        case 4:{const auto raw=static_cast<std::uint32_t>(load(32));float f;std::memcpy(&f,&raw,4);return js_number(f);}
        case 5:{const auto raw=load(64);double d;std::memcpy(&d,&raw,8);return js_number(d);}
        case 7:{const auto raw=load(64);double d;std::memcpy(&d,&raw,8);return js_date(d);}
        case 14:{   // DECIMAL：傳值時佔用整個 VARIANT（scale +2、sign +3、Hi32 +4、Lo64 +8）
            const auto base=byref?data:at;const auto scale=static_cast<unsigned>(memory.load(GuestAddress{base+2},8));
            if(scale>28)return u"null";
            double value=static_cast<double>(memory.load(GuestAddress{base+4},32))*18446744073709551616.0+static_cast<double>(memory.load(GuestAddress{base+8},64));
            value/=std::pow(10.0,static_cast<double>(scale));if(memory.load(GuestAddress{base+3},8)&0x80U)value=-value;
            return js_number(value);
        }
        case 6:return js_number(static_cast<double>(static_cast<std::int64_t>(load(64)))/10000.0);
        case 8:{
            const auto text=load_pointer(data);if(!text)return u"\"\"";
            const auto bytes=std::min<std::uint32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{text-4},32)),1U<<21)&~1U;
            Bytes raw(bytes);if(bytes)memory.read(GuestAddress{text},raw);
            std::u16string value;for(std::size_t i=0;i+1<raw.size();i+=2)value.push_back(static_cast<char16_t>(raw[i]|(raw[i+1]<<8)));
            return js_string(value);
        }
        case 11:return load(16)?u"true":u"false";
        case 16:return js_number(static_cast<std::int8_t>(load(8)));
        case 17:return js_number(static_cast<std::uint8_t>(load(8)));
        case 18:return js_number(static_cast<std::uint16_t>(load(16)));
        case 19:case 23:return js_number(static_cast<std::uint32_t>(load(32)));
        case 20:return js_number(static_cast<double>(static_cast<std::int64_t>(load(64))));
        case 21:return js_number(static_cast<double>(load(64)));
        default:return u"null";
        }
    };
    // returnValue（JSON）→ VARIANT；字串以 BSTR 配置。
    const auto write_variant=[&](std::uint64_t at,const std::optional<std::u16string>& json)->std::uint32_t{
        memory.write(GuestAddress{at},Bytes(x86_?16U:24U,0));
        const auto v=json?parse_json(*json):JsonValue{};
        switch(v.kind){
        case JsonValue::Kind::Empty:return 0;
        case JsonValue::Kind::Null:memory.store(GuestAddress{at},16,1);return 0;
        case JsonValue::Kind::Bool:memory.store(GuestAddress{at},16,11);memory.store(GuestAddress{at+8},16,v.flag?0xFFFFU:0U);return 0;
        case JsonValue::Kind::Number:
            if(v.number==std::trunc(v.number) && v.number>=-2147483648.0 && v.number<=2147483647.0){
                memory.store(GuestAddress{at},16,3);memory.store(GuestAddress{at+8},32,static_cast<std::uint32_t>(static_cast<std::int32_t>(v.number)));
            }else{std::uint64_t raw;std::memcpy(&raw,&v.number,8);memory.store(GuestAddress{at},16,5);memory.store(GuestAddress{at+8},64,raw);}
            return 0;
        case JsonValue::Kind::String:{
            auto bytes=utf16_bytes(v.text);bytes.resize(bytes.size()-2);
            const auto bstr=allocate_bstr(memory,bytes.size(),bytes);if(!bstr)return e_outofmemory;
            memory.store(GuestAddress{at},16,8);put_pointer(at+8,bstr);return 0;
        }
        }
        return 0;
    };

    // BSTR → 字串（長度前綴，最多 limit 個字元）；配置 BSTR。
    const auto bstr_text=[&](std::uint64_t p,std::size_t limit)->std::u16string{
        if(!p)return {};
        const auto bytes=std::min<std::uint64_t>(memory.load(GuestAddress{p-4},32),std::uint64_t{limit}*2)&~1ULL;
        Bytes raw(static_cast<std::size_t>(bytes));if(!raw.empty())memory.read(GuestAddress{p},raw);
        std::u16string out;out.reserve(raw.size()/2);
        for(std::size_t i=0;i+1<raw.size();i+=2)out.push_back(static_cast<char16_t>(raw[i]|(raw[i+1]<<8)));
        return out;
    };
    const auto bstr_alloc=[&](std::u16string_view text)->std::uint64_t{
        auto bytes=utf16_bytes(std::u16string(text));bytes.resize(bytes.size()-2);return allocate_bstr(memory,bytes.size(),bytes);
    };
    // VARIANT*（VT_BSTR 或 VT_BYREF｜VT_BSTR）→ 字串；其他型別為空字串。
    const auto variant_text=[&](std::uint64_t at,std::size_t limit)->std::u16string{
        if(!at)return {};const auto vt=static_cast<std::uint16_t>(memory.load(GuestAddress{at},16));
        if(vt==8)return bstr_text(load_pointer(at+8)&mask,limit);
        if(vt==(0x4000|8)){const auto p=load_pointer(at+8)&mask;return p?bstr_text(load_pointer(p)&mask,limit):std::u16string{};}
        return {};
    };
    // 網頁對話框的檢視與樣式（WS_POPUP｜WS_CAPTION｜WS_SYSMENU｜DS_MODALFRAME，可調整大小時加 WS_THICKFRAME）。
    const auto dialog_view=[&](std::u16string url,const std::u16string& arguments,const Options& options,bool events){
        MshtmlView view;view.url=std::move(url);view.script=bootstrap(arguments,options.scroll,std::nullopt,events);
        view.width=options.width.value_or(400);view.height=options.height.value_or(300);view.left=options.left;view.top=options.top;
        if(!options.center){if(!view.left)view.left=0;if(!view.top)view.top=0;}
        return std::pair<MshtmlView,std::uint32_t>{std::move(view),0x80000000U|0x00C00000U|0x00080000U|0x80U|(options.resizable?0x00040000U:0U)};
    };
    using ModalResult=std::pair<std::uint32_t,std::optional<std::u16string>>;
    // 模態網頁對話框：res: 模組在對話框期間保持載入；傳回（HRESULT, returnValue 的 JSON）。
    const auto modal_dialog=[&](std::uint64_t owner,std::uint64_t instance,MshtmlView view,std::uint32_t style,std::uint32_t ex_style)
        ->service_callback::Task<ModalResult>{
        const auto module_key=co_await acquire_module(view.url);
        const auto key=make_template(style,ex_style);
        if(!key){(void)co_await release_module(module_key);co_return ModalResult{e_outofmemory,std::nullopt};}
        view.serial=++s.next_serial;s.views.emplace(key,std::move(view));
        const auto result=co_await service_callback::call_value(user32("DialogBoxIndirectParamW"),{instance,key,owner,resolve("internal-mshtml","DialogProc").value,key});
        auto node=s.views.extract(key);
        if(!node.empty() && node.mapped().native && native_gui_)native_gui_->webview_destroy(key);
        (void)free_heap(memory,key,state);
        (void)co_await release_module(module_key);
        // DialogBox 失敗（-1）或擁有者無效（傳回 0、未送 WM_INITDIALOG）時對話框從未顯示。
        if(node.empty() || !node.mapped().initialized || node.mapped().failed || (result&mask)==mask)co_return ModalResult{e_fail,std::nullopt};
        co_return ModalResult{0,std::move(node.mapped().result)};
    };
    using ModelessResult=std::pair<std::uint32_t,std::uint64_t>;
    // 非模態網頁對話框（WS_VISIBLE）：want_window 時建立 IHTMLWindow2；傳回（HRESULT, 物件或 0）。
    const auto modeless_dialog=[&](std::uint64_t owner,std::uint64_t instance,MshtmlView view,std::uint32_t style,bool want_window)
        ->service_callback::Task<ModelessResult>{
        std::uint64_t object=0,slots=0;
        if(want_window){
            if(!s.window_vtable){
                std::vector<std::string_view> methods;for(const auto& row:mshtml_service_descriptors())if(std::string_view(row.family)=="internal-mshtml-window")methods.push_back(row.symbol);
                const auto table=runtime_allocate(memory,Bytes(methods.size()*unit,0));if(!table)co_return ModelessResult{e_outofmemory,0};
                for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{table+i*unit},bits,resolve("internal-mshtml-window",methods[i]).value);
                s.window_vtable=table;
            }
            if(s.windows.size()>=4096)co_return ModelessResult{e_outofmemory,0};
            object=allocate_heap(memory,unit);slots=allocate_heap(memory,std::size_t{window_slots}*vsize);
            if(!object || !slots){
                if(object)(void)free_heap(memory,object,state);if(slots)(void)free_heap(memory,slots,state);co_return ModelessResult{e_outofmemory,0};
            }
            memory.write(GuestAddress{slots},Bytes(std::size_t{window_slots}*vsize,0));put_pointer(object,s.window_vtable);
        }
        const auto drop=[&]{if(object)(void)free_heap(memory,object,state);if(slots)(void)free_heap(memory,slots,state);};
        auto module_key=co_await acquire_module(view.url);
        const auto key=make_template(style|0x10000000U,0);
        if(!key){(void)co_await release_module(module_key);drop();co_return ModelessResult{e_outofmemory,0};}
        const auto serial=++s.next_serial;view.serial=serial;view.modeless=true;view.module=std::move(module_key);
        s.views.emplace(key,std::move(view));
        const auto window=co_await service_callback::call_value(user32("CreateDialogIndirectParamW"),{instance,key,owner,resolve("internal-mshtml","DialogProc").value,key})&mask;
        const auto found=s.views.find(key);
        const bool ok=window && found!=s.views.end() && found->second.serial==serial && found->second.initialized && !found->second.failed && found->second.window==window;
        if(!ok){
            if(window)(void)co_await service_callback::call(user32("DestroyWindow"),{window});   // WM_DESTROY 回收檢視、模板與模組
            else if(auto node=s.views.extract(key);!node.empty()){
                if(node.mapped().native && native_gui_)native_gui_->webview_destroy(key);
                (void)free_heap(memory,key,state);(void)co_await release_module(node.mapped().module);
            }
            drop();co_return ModelessResult{e_fail,0};
        }
        // 開啟中的對話框持有一個內部參考（WM_DESTROY 釋放）：最後一個外部 Release 之後，事件處理常式仍照常呼叫。
        if(object){
            MshtmlWindow w;w.refs=2;w.view=key;w.serial=serial;w.hwnd=window;w.slots=slots;s.windows.emplace(object,std::move(w));
            found->second.object=object;
        }
        co_return ModelessResult{0,object};
    };

    if(family=="mshtml.dll"){
        std::uint64_t moniker=0;
        if(name=="ShowHTMLDialog"){
            moniker=arg(1);if(!moniker)co_return finish(e_invalidarg);
            if(arg(4) && !valid(arg(4),vsize,Access::Write))co_return finish(e_pointer);
        }else if(name=="ShowModelessHTMLDialog"){
            if(arg(4)){if(!valid(arg(4),unit,Access::Write))co_return finish(e_pointer);put_pointer(arg(4),0);}
            moniker=arg(1);if(!moniker)co_return finish(e_invalidarg);
        }else if(name=="CreateHTMLPropertyPage"){
            if(!valid(arg(1),unit,Access::Write))co_return finish(e_pointer);
            put_pointer(arg(1),0);moniker=arg(0);if(!moniker)co_return finish(e_invalidarg);
        }
        // 顯示名稱：CreateBindCtx＋IMoniker::GetDisplayName（vtable 20）。
        std::u16string display;
        if(moniker){
            const auto slot=scratch.allocate(unit);if(!slot)co_return finish(e_outofmemory);
            auto hr=co_await service_callback::call(resolve("ole32.dll","CreateBindCtx").value,{0,slot});
            if(hr)co_return finish(hr);
            const auto bind=load_pointer(slot)&mask;put_pointer(slot,0);
            hr=co_await service_callback::call(method(moniker,20),{moniker,bind,0,slot});
            if(bind)(void)co_await service_callback::call(method(bind,2),{bind});
            if(hr)co_return finish(hr);
            const auto text=load_pointer(slot)&mask;if(!text)co_return finish(e_fail);
            std::optional<std::u16string> read;
            try{read=read_utf16(memory,GuestAddress{text},32767);}catch(const std::invalid_argument&){}catch(const MemoryFault&){}
            (void)nested_service(state,memory,"ole32.dll","CoTaskMemFree",{text});
            if(!read)co_return finish(e_invalidarg);
            display=std::move(*read);
        }
        if(name=="CreateHTMLPropertyPage"){
            const auto url=navigable(display,runtime_.current_directory);if(!url)co_return finish(e_invalidarg);
            if(!s.page_vtable){
                std::vector<std::string_view> methods;for(const auto& row:mshtml_service_descriptors())if(std::string_view(row.family)=="internal-mshtml-page")methods.push_back(row.symbol);
                const auto table=runtime_allocate(memory,Bytes(methods.size()*unit,0));if(!table)co_return finish(e_outofmemory);
                for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{table+i*unit},bits,resolve("internal-mshtml-page",methods[i]).value);
                s.page_vtable=table;
            }
            if(s.pages.size()>=4096)co_return finish(e_outofmemory);
            const auto block=allocate_heap(memory,unit);if(!block)co_return finish(e_outofmemory);
            put_pointer(block,s.page_vtable);
            MshtmlPage page;page.url=*url;
            auto leaf=std::u16string_view(display);if(const auto cut=leaf.find_last_of(u"/\\");cut!=std::u16string_view::npos)leaf=leaf.substr(cut+1);
            page.title=std::u16string(leaf.substr(0,256));
            s.pages.emplace(block,std::move(page));put_pointer(arg(1),block);co_return finish(0);
        }
        // ShowHTMLDialog（模態）與 ShowModelessHTMLDialog（非模態；選項為 VARIANT*）。
        if(name=="ShowHTMLDialog" || name=="ShowModelessHTMLDialog"){
            const bool modeless=name=="ShowModelessHTMLDialog";
            std::u16string arguments,options;bool readable=true;
            try{
                arguments=variant_js(arg(2));
                if(modeless)options=variant_text(arg(3),4096);else if(arg(3))options=read_utf16_truncated(memory,GuestAddress{arg(3)},4096);
            }catch(const MemoryFault&){readable=false;}
            if(!readable)co_return finish(e_invalidarg);
            auto url=navigable(display,runtime_.current_directory);if(!url)co_return finish(e_invalidarg);
            auto [view,style]=dialog_view(std::move(*url),arguments,parse_options(options),modeless);
            if(modeless){
                const auto [hr,object]=co_await modeless_dialog(arg(0),runtime_.image.base,std::move(view),style,arg(4)!=0);
                if(!hr && object)put_pointer(arg(4),object);
                co_return finish(hr);
            }
            const auto [hr,result]=co_await modal_dialog(arg(0),runtime_.image.base,std::move(view),style,0);
            if(hr || !arg(4))co_return finish(hr);
            std::uint32_t status=0;
            try{status=write_variant(arg(4),result);}catch(const MemoryFault&){status=e_pointer;}
            co_return finish(status);
        }
        {
            // RunHTMLApplication(hinst,hPrevInst,szCmdLine,nCmdShow)：命令列第一個項目為 HTA 路徑或網址。
            MshtmlView view;std::uint64_t instance=runtime_.image.base;std::uint32_t style=0,ex_style=0;
            if(arg(0))instance=arg(0);
            std::u16string line;bool readable=true;
            try{if(arg(2))line=ansi_to_utf16_lossy(read_ansi(memory,arg(2),32768));}catch(const MemoryFault&){readable=false;}
            if(!readable)co_return finish(e_invalidarg);
            auto rest=trimmed(line);std::u16string path;
            if(!rest.empty() && rest.front()==u'"'){const auto end=rest.find(u'"',1);path=std::u16string(rest.substr(1,end==std::u16string_view::npos?std::u16string_view::npos:end-1));}
            else path=std::u16string(rest.substr(0,rest.find_first_of(u" \t")));
            if(path.empty())co_return finish(e_invalidarg);
            const auto url=navigable(path,runtime_.current_directory);if(!url)co_return finish(e_invalidarg);
            std::map<std::u16string,std::u16string> attributes;
            if(scheme_of(*url)==u"x64arm-file"){
                auto local=std::u16string_view(*url).substr(12);const bool unc=!local.starts_with(u"///");local.remove_prefix(unc?2:3);
                auto decoded=unpercent(local).value_or(std::u16string{});if(unc)decoded=u"//"+decoded;std::replace(decoded.begin(),decoded.end(),u'/',u'\\');
                const auto file=filesystem_.open(utf16_to_utf8_lossy(decoded));
                if(file.error || !file.bytes)co_return finish(file.error==5?0x80070005U:file_not_found);
                attributes=hta_attributes(*file.bytes);
            }
            const auto attribute=[&](const char16_t* key,std::u16string_view fallback){const auto f=attributes.find(key);return f==attributes.end()?lowered(fallback):lowered(trimmed(f->second));};
            style=0x00C00000U|0x00080000U|0x00040000U|0x00020000U|0x00010000U;
            const auto border=attribute(u"border",u"thick");
            if(border==u"dialog"){style&=~0x00040000U;style|=0x80U;}
            else if(border==u"thin")style&=~0x00040000U;
            else if(border==u"none")style=0x80000000U;
            if(attribute(u"caption",u"yes")==u"no"){style&=~0x00C00000U;style|=0x80000000U|(border==u"none"?0U:0x00800000U);}
            if(attribute(u"sysmenu",u"yes")==u"no")style&=~(0x00080000U|0x00030000U);
            if(attribute(u"maximizebutton",u"yes")==u"no")style&=~0x00010000U;
            if(attribute(u"minimizebutton",u"yes")==u"no")style&=~0x00020000U;
            if(attribute(u"showintaskbar",u"yes")==u"no")ex_style|=0x80U;
            const auto state_name=attribute(u"windowstate",u"normal");const auto command=static_cast<std::uint32_t>(arg(3));
            view.show=state_name==u"maximize"?3U:state_name==u"minimize"?6U:(command==2 || command==3 || command==6 || command==7)?command:0U;
            view.url=*url;view.script=bootstrap(u"undefined",attribute(u"scroll",u"yes")!=u"no",line);view.width=800;view.height=600;
            const auto [hr,result]=co_await modal_dialog(0,instance,std::move(view),style,ex_style);(void)result;
            co_return finish(hr);
        }
    }

    // ==== IHTMLWindow2 ====
    if(family=="internal-mshtml-window"){
#include "mshtml_window.inc"
    }

    // ==== IPropertyPage ====
    const auto self=arg(0);
    if(name=="AddRef" || name=="Release"){
        const auto found=s.pages.find(self);if(found==s.pages.end())co_return finish(0);
        if(name=="AddRef")co_return finish(++found->second.refs);
        const auto left=--found->second.refs;if(left)co_return finish(left);
        auto page=std::move(found->second);s.pages.erase(found);
        if(page.window){
            (void)co_await service_callback::call(user32("DestroyWindow"),{page.window});
            if(auto view=s.views.extract(page.key);!view.empty() && view.mapped().native && native_gui_)native_gui_->webview_destroy(page.key);
            (void)free_heap(memory,page.key,state);
            (void)co_await release_module(page.module);
        }
        for(const auto object:page.objects)(void)co_await service_callback::call(method(object,2),{object});
        if(page.site)(void)co_await service_callback::call(method(page.site,2),{page.site});
        (void)free_heap(memory,self,state);co_return finish(0);
    }
    if(!s.pages.contains(self))co_return finish(e_invalidarg);
    const auto page=[&]()->MshtmlPage&{return s.pages.at(self);};
    if(name=="QueryInterface"){
        if(!valid(arg(2),unit,Access::Write))co_return finish(e_pointer);
        put_pointer(arg(2),0);if(!valid(arg(1),16,Access::Read))co_return finish(e_invalidarg);
        std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{arg(1)},iid);
        if(iid!=iid_unknown && iid!=iid_property_page)co_return finish(e_nointerface);
        ++page().refs;put_pointer(arg(2),self);co_return finish(0);
    }
    if(name=="SetPageSite"){
        const auto site=arg(1);if(site)(void)co_await service_callback::call(method(site,1),{site});
        if(!s.pages.contains(self)){if(site)(void)co_await service_callback::call(method(site,2),{site});co_return finish(e_unexpected);}
        const auto old=page().site;page().site=site;
        if(old)(void)co_await service_callback::call(method(old,2),{old});
        co_return finish(0);
    }
    if(name=="SetObjects"){
        const auto count=static_cast<std::uint32_t>(arg(1));
        if(count && !valid(arg(2),std::size_t{unit}*count,Access::Read))co_return finish(e_pointer);
        if(count>1024)co_return finish(e_invalidarg);
        std::vector<std::uint64_t> objects;for(std::uint32_t i=0;i<count;++i)if(const auto o=load_pointer(arg(2)+std::uint64_t{unit}*i)&mask)objects.push_back(o);
        for(const auto o:objects)(void)co_await service_callback::call(method(o,1),{o});
        if(!s.pages.contains(self)){for(const auto o:objects)(void)co_await service_callback::call(method(o,2),{o});co_return finish(e_unexpected);}
        auto old=std::move(page().objects);page().objects=std::move(objects);
        for(const auto o:old)(void)co_await service_callback::call(method(o,2),{o});
        co_return finish(0);
    }
    if(name=="GetPageInfo"){
        const std::size_t size=x86_?28U:48U;if(!valid(arg(1),size,Access::Write))co_return finish(e_pointer);
        const auto text=utf16_bytes(page().title);
        const auto title=nested_service(state,memory,"ole32.dll","CoTaskMemAlloc",{text.size()})&mask;if(!title)co_return finish(e_outofmemory);
        memory.write(GuestAddress{title},text);
        const auto at=arg(1);memory.write(GuestAddress{at},Bytes(size,0));
        memory.store(GuestAddress{at},32,static_cast<std::uint32_t>(size));put_pointer(at+unit,title);
        memory.store(GuestAddress{at+2ULL*unit},32,400);memory.store(GuestAddress{at+2ULL*unit+4},32,300);
        co_return finish(0);
    }
    const auto read_rect=[&](std::uint64_t p)->std::optional<std::array<std::int32_t,4>>{
        if(!valid(p,16,Access::Read))return std::nullopt;std::array<std::int32_t,4> r{};
        for(unsigned i=0;i<4;++i)r[i]=static_cast<std::int32_t>(memory.load(GuestAddress{p+4ULL*i},32));return r;
    };
    if(name=="Activate"){
        if(page().window)co_return finish(e_unexpected);
        const auto parent=arg(1);const auto rect=read_rect(arg(2));if(!rect)co_return finish(e_pointer);
        const auto url=page().url;
        const auto module_key=co_await acquire_module(url);
        if(!s.pages.contains(self) || page().window){(void)co_await release_module(module_key);co_return finish(e_unexpected);}
        // WS_CHILD｜DS_CONTROL；WS_EX_CONTROLPARENT。
        const auto key=make_template(0x40000000U|0x400U,0x10000U);if(!key){(void)co_await release_module(module_key);co_return finish(e_outofmemory);}
        MshtmlView view;view.page=true;view.url=url;view.script=bootstrap(u"undefined",true,std::nullopt);
        s.views.emplace(key,std::move(view));
        const auto window=co_await service_callback::call_value(user32("CreateDialogIndirectParamW"),{runtime_.image.base,key,parent,resolve("internal-mshtml","DialogProc").value,key})&mask;
        const auto failed=!window || !s.views.contains(key) || s.views.at(key).failed || !s.pages.contains(self);
        if(failed){
            if(window)(void)co_await service_callback::call(user32("DestroyWindow"),{window});
            if(auto v=s.views.extract(key);!v.empty() && v.mapped().native && native_gui_)native_gui_->webview_destroy(key);
            (void)free_heap(memory,key,state);(void)co_await release_module(module_key);co_return finish(e_fail);
        }
        page().window=window;page().key=key;page().module=module_key;
        (void)co_await service_callback::call(user32("SetWindowPos"),{window,0,static_cast<std::uint32_t>((*rect)[0]),static_cast<std::uint32_t>((*rect)[1]),
            static_cast<std::uint32_t>(std::max((*rect)[2]-(*rect)[0],0)),static_cast<std::uint32_t>(std::max((*rect)[3]-(*rect)[1],0)),0x14});
        co_return finish(0);
    }
    if(name=="Deactivate"){
        if(!page().window)co_return finish(e_unexpected);
        const auto window=page().window,key=page().key;const auto module_key=std::move(page().module);
        page().window=0;page().key=0;page().module.clear();
        (void)co_await service_callback::call(user32("DestroyWindow"),{window});
        if(auto v=s.views.extract(key);!v.empty() && v.mapped().native && native_gui_)native_gui_->webview_destroy(key);
        (void)free_heap(memory,key,state);(void)co_await release_module(module_key);co_return finish(0);
    }
    if(name=="Show"){
        if(!page().window)co_return finish(e_unexpected);
        (void)co_await service_callback::call(user32("ShowWindow"),{page().window,static_cast<std::uint32_t>(arg(1))});co_return finish(0);
    }
    if(name=="Move"){
        if(!page().window)co_return finish(e_unexpected);
        const auto rect=read_rect(arg(1));if(!rect)co_return finish(e_pointer);
        (void)co_await service_callback::call(user32("SetWindowPos"),{page().window,0,static_cast<std::uint32_t>((*rect)[0]),static_cast<std::uint32_t>((*rect)[1]),
            static_cast<std::uint32_t>(std::max((*rect)[2]-(*rect)[0],0)),static_cast<std::uint32_t>(std::max((*rect)[3]-(*rect)[1],0)),0x14});
        co_return finish(0);
    }
    if(name=="IsPageDirty")co_return finish(s_false);
    if(name=="Apply")co_return finish(0);
    if(name=="Help")co_return finish(e_notimpl);
    if(name=="TranslateAccelerator")co_return finish(arg(1)?s_false:e_pointer);
    co_return finish(e_notimpl);
        });
}

}
