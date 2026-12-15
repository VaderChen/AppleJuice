// riched20.dll／msftedit.dll CreateTextServices：無視窗 RichEdit 的文字服務物件（ITextServices）。
// 文件、RTF 與版面配置共用 rich_text_document；量測用宿主原生字型（與 GDI 文字量測同一來源），
// 繪製經引擎 gdi32 的巢狀服務（GdiFlush 先送出客體批次，再以 ExtTextOutW 依量測寬度逐段輸出）。
// 主機端 ITextHost 的方法（IUnknown 除外）在 x86 為 thiscall（this 由 ECX 傳遞），本物件的 ITextServices 方法同樣以 thiscall 匯出。
// 設計決策與限制：
// - 不 AddRef ITextHost（與 Windows 相同：主機擁有文字服務，反向持有會形成循環參考）。支援彙總（punkOuter）。
// - 不提供 ITextServices2、ITextDocument（TOM）與 IRichEditOle：QueryInterface 回 E_NOINTERFACE，EM_GETOLEINTERFACE 回 0；
//   TxGetDropTarget 回 E_NOTIMPL（不支援 OLE 拖放），EM_SETOLECALLBACK 只保存指標，不插入物件。
// - 不送 EN_MSGFILTER（ENM_KEYEVENTS／ENM_MOUSEEVENTS）；EN_PROTECTED 在主機回非 0 時拒絕修改受保護文字。
// - 自訂斷字程序（EM_SETWORDBREAKPROC[EX]）只保存，字詞移動與選取使用內建規則；不使用 TxSetTimer（拖曳選取不自動捲動）。
// - 表格、圖片、物件與編號清單不支援；RTF 的表格降級為定位字元與段落。TxGetExtent 的縮放不套用（EM_SETZOOM 可用）。
#include "x64arm/windows_services.hpp"
#include "x64arm/rich_text_document.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_runtime.hpp"
#include "ansi_codepage.hpp"
#include "service_callback_task.hpp"
#include "windows_locale_data.hpp"
#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace x64arm {
namespace {
namespace rt=richtext;
using GuidBytes=std::array<std::uint8_t,16>;
constexpr std::uint32_t s_ok=0,s_false=1,s_msg_key_ignored=0x00040201U,e_notimpl=0x80004001U,e_nointerface=0x80004002U,e_pointer=0x80004003U,
    e_fail=0x80004005U,e_invalidarg=0x80070057U,e_outofmemory=0x8007000eU;
constexpr GuidBytes iid_unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr GuidBytes iid_text_services{0x40,0xf7,0x33,0x8d,0x58,0xcf,0xce,0x11,0xa8,0x9d,0x00,0xaa,0x00,0x6c,0xad,0xc5};
// TXTBIT_*：前 13 個與 USECURRENTBKG 是狀態，其餘是 OnTxPropertyBitsChange 的變更通知
constexpr std::uint32_t txt_richtext=1,txt_multiline=2,txt_readonly=4,txt_usepassword=0x10,txt_hideselection=0x20,
    txt_selbarchange=0x200,txt_wordwrap=0x400,txt_viewinsetchange=0x2000,txt_backstylechange=0x4000,txt_maxlengthchange=0x8000,
    txt_scrollbarchange=0x10000,txt_charformatchange=0x20000,txt_paraformatchange=0x40000,txt_clientrectchange=0x100000,
    property_bits=0x00201fffU;
// ENM_*／EN_*
constexpr std::uint32_t enm_change=1,enm_update=2,enm_requestresize=0x40000,enm_selchange=0x80000,enm_protected=0x200000,enm_link=0x04000000;
constexpr std::uint32_t en_setfocus=0x100,en_killfocus=0x200,en_change=0x300,en_update=0x400,en_maxtext=0x501,en_requestresize=0x701,
    en_selchange=0x702,en_protected=0x704,en_link=0x70b;
// ECO_*
constexpr std::uint32_t eco_nohidesel=0x100,eco_readonly=0x800;
// 文字模式（TM_*）
constexpr std::uint32_t tm_plaintext=1,tm_richtext=2,tm_singlelevelundo=4,tm_multilevelundo=8,tm_singlecodepage=16,tm_multicodepage=32;
// 捲軸樣式
constexpr std::uint32_t ws_vscroll=0x00200000,ws_hscroll=0x00100000,es_disablenoscroll=0x2000;
// 復原名稱（UNDONAMEID）
constexpr std::uint32_t uid_unknown=0,uid_typing=1,uid_delete=2,uid_cut=4,uid_paste=5;
constexpr char16_t cr=u'\r';
constexpr std::size_t text_limit=std::size_t{1}<<24; // 單次讀寫文字的上限（UTF-16 單位）

using FontKey=std::tuple<std::u16string,std::int32_t,std::uint16_t,std::uint32_t,std::uint8_t,std::uint8_t>;
struct Snapshot {rt::Document doc;std::size_t anchor{},active{};std::uint32_t action{};};
struct TextObject {
    std::uint64_t block{},host{},outer{};std::uint32_t refs{1};
    rt::Document doc;std::size_t anchor{},active{};
    std::uint32_t props{txt_richtext|txt_multiline|txt_wordwrap},event_mask{},options{},max_length{UINT32_MAX},scrollbars{},back_style{1};
    std::uint32_t text_mode{tm_richtext|tm_multilevelundo|tm_multicodepage};
    char16_t password{u'*'};
    bool modified{},focused{},in_place{},ui_active{},capturing{},hide_selection{},overtype{},client_known{},caret_shown{};
    std::uint32_t auto_url{};std::optional<std::uint32_t> background;
    std::int32_t zoom_num{},zoom_den{},dpi{96},selbar{},scroll_x{},scroll_y{},caret_height{};
    std::array<std::int32_t,4> client{},inset{},format_rect{};bool has_format_rect{};
    std::array<std::int32_t,4> inset_himetric{};std::int32_t selbar_himetric{}; // 主機給的原值，DPI 改變時重新換算
    std::int32_t margin_left{},margin_right{};
    rt::Layout layout;bool dirty{true};std::int32_t layout_width{-1},layout_dpi{};
    std::vector<Snapshot> undo,redo;std::uint32_t undo_limit{100};bool typing{};
    std::optional<rt::CharFormat> typing_format;
    std::uint64_t word_break{},word_break_ex{},ole_callback{};
    std::int32_t target_x{-1},target_width{};
    std::uint32_t lang_options{},edit_style{},ime_options{},typography{},bidi_options{},wrap_mode{},ime_bias{},ctf_bias{},view_kind{},page_rotate{};
    std::array<std::uint8_t,48> ime_colors{};std::map<std::uint32_t,std::string> punctuation;
    std::vector<std::pair<std::size_t,std::size_t>> urls;
    std::map<FontKey,std::uint64_t> fonts;
    std::array<std::int32_t,6> bars{-1,-1,-1,-1,-1,-1};
    std::pair<std::size_t,std::size_t> notified{};std::int32_t requested_height{-1};
    // EM_FORMATRANGE 最後一次的範圍（EM_DISPLAYBAND 使用）
    rt::Layout band;std::size_t band_first{},band_last{},band_from{},band_to{};std::int32_t band_dpi{},band_top{};std::uint64_t band_hdc{};bool band_valid{};
};
// 一次訊息處理後要通知主機的事項
struct Effects {
    bool text{},selection{},redraw{},scroll{},caret{},bars{},resize{},force_resize{},maxtext{},focus_in{},focus_out{},capture_on{},capture_off{},
        request_focus{};
};
std::size_t smin(const TextObject& o){return std::min(o.anchor,o.active);}
std::size_t smax(const TextObject& o){return std::max(o.anchor,o.active);}
bool rich(const TextObject& o){return (o.text_mode&tm_richtext) && (o.props&txt_richtext);}
bool multiline(const TextObject& o){return (o.props&txt_multiline)!=0;}
bool read_only(const TextObject& o){return (o.props&txt_readonly) || (o.options&eco_readonly);}
bool failed(std::uint64_t hr){return (hr&0x80000000U)!=0;}
std::int32_t s32(std::uint64_t v){return static_cast<std::int32_t>(static_cast<std::uint32_t>(v));}
std::uint64_t sx(std::int64_t v){return static_cast<std::uint64_t>(v);}
std::int32_t himetric_to_pixels(std::int32_t v,std::int32_t dpi){
    const auto t=static_cast<std::int64_t>(v)*dpi;
    return static_cast<std::int32_t>(t>=0?(t+1270)/2540:-((-t+1270)/2540));
}
// 縮放後、上下標縮小前的像素字高
std::int32_t full_pixels(const rt::CharFormat& f,const TextObject& o,std::int32_t dpi){
    std::int64_t twips=f.height;
    if(o.zoom_num>0 && o.zoom_den>0)twips=twips*o.zoom_num/o.zoom_den;
    return std::max(rt::twips_to_pixels(static_cast<std::int32_t>(std::clamp<std::int64_t>(twips,1,INT32_MAX/96)),dpi),1);
}
std::int32_t font_pixels(const rt::CharFormat& f,const TextObject& o,std::int32_t dpi){
    auto px=full_pixels(f,o,dpi);
    if(f.effects&(rt::cfe_superscript|rt::cfe_subscript))px=std::max(px*2/3,1);
    return px;
}
// 上下標的基線位移（像素，正值上移；yOffset 由版面配置另計）
std::int32_t script_shift(const rt::CharFormat& f,const TextObject& o,std::int32_t dpi){
    if(f.effects&rt::cfe_superscript)return full_pixels(f,o,dpi)/3;
    if(f.effects&rt::cfe_subscript)return -full_pixels(f,o,dpi)/6;
    return 0;
}
GuiFont gui_font_of(const rt::CharFormat& f,const TextObject& o,std::int32_t dpi,bool link){
    GuiFont g;g.face=f.face;g.height=-font_pixels(f,o,dpi);g.weight=f.weight?f.weight:400;
    if((f.effects&rt::cfe_bold) && g.weight<700)g.weight=700;
    g.italic=(f.effects&rt::cfe_italic)!=0;g.underline=(f.effects&rt::cfe_underline) || link;g.strikeout=(f.effects&rt::cfe_strikeout)!=0;
    g.charset=f.charset;g.pitch_family=f.pitch_family;return g;
}
rt::Measure make_measure(NativeGui* gui,const TextObject& o,std::int32_t dpi){
    rt::Measure m;m.dpi=dpi;
    m.metrics=[gui,&o,dpi](const rt::CharFormat& f){
        const auto font=gui_font_of(f,o,dpi,false);
        const auto metrics=gui?gui->font_metrics(font).value_or(fallback_font_metrics(font)):fallback_font_metrics(font);
        rt::FontMetrics out{metrics.ascent,metrics.descent};
        const auto shift=script_shift(f,o,dpi);
        if(shift>0)out.ascent+=shift;else out.descent-=shift;
        return out;
    };
    m.advances=[gui,&o,dpi](const rt::CharFormat& f,std::u16string_view text){
        const auto font=gui_font_of(f,o,dpi,false);const std::u16string value(text);
        std::vector<std::int32_t> out;
        if(gui)if(const auto widths=gui->text_advances(font,value))out=*widths;
        if(out.size()!=value.size()){
            const auto metrics=gui?gui->font_metrics(font).value_or(fallback_font_metrics(font)):fallback_font_metrics(font);
            out.assign(value.size(),metrics.average_width);
        }
        if(f.spacing)for(auto& w:out)w=std::max(0,w+rt::twips_to_pixels(f.spacing,dpi));
        return out;
    };
    return m;
}
std::u16string utf16le(std::string_view bytes){
    std::u16string out;out.reserve(bytes.size()/2);
    for(std::size_t i=0;i+1<bytes.size();i+=2)
        out.push_back(static_cast<char16_t>(static_cast<unsigned char>(bytes[i])|static_cast<unsigned char>(bytes[i+1])<<8));
    return out;
}
std::u16string decode_page(std::string_view bytes,std::uint32_t page){
    if(page==1200)return utf16le(bytes);
    if(const auto r=windows_nls_decode(bytes,resolve_ansi_alias(page),false))return *r;
    return ansi_to_utf16_lossy(bytes);
}
std::string encode_page(std::u16string_view text,std::uint32_t page,bool* used_default=nullptr,std::string_view replacement="?"){
    if(const auto r=windows_nls_encode(text,resolve_ansi_alias(page),false,replacement)){
        if(used_default)*used_default=r->used_default;
        return std::string(r->bytes.begin(),r->bytes.end());
    }
    if(used_default)*used_default=true;
    return utf16_to_ansi(text);
}
rt::Codec make_codec(){
    rt::Codec c;c.ansi_page=process_ansi_codepage();
    c.decode=[](std::string_view bytes,std::uint32_t page){return decode_page(bytes,page);};
    c.encode=[](std::u16string_view text,std::uint32_t page){return encode_page(text,page);};
    return c;
}
// 版面區域：用戶端矩形扣掉內距、選取列與邊界（EM_SETRECT 指定時以它為準）
std::array<std::int32_t,4> view_rect(const TextObject& o){
    if(o.has_format_rect)return o.format_rect;
    const auto& c=o.client;
    const auto left=c[0]+o.inset[0]+o.selbar+o.margin_left,top=c[1]+o.inset[1];
    const auto right=c[2]-o.inset[2]-o.margin_right,bottom=c[3]-o.inset[3];
    return {left,top,std::max(left,right),std::max(top,bottom)};
}
bool wraps(const TextObject& o){return multiline(o) && (o.props&txt_wordwrap) && o.target_width!=1;}
std::int32_t wrap_width(const TextObject& o,const std::array<std::int32_t,4>& view,std::int32_t dpi){
    if(o.target_width>1)return rt::twips_to_pixels(o.target_width,dpi);
    return view[2]-view[0];
}
rt::Layout make_layout(const TextObject& o,NativeGui* gui,std::int32_t width,std::int32_t dpi){
    return rt::layout(o.doc,make_measure(gui,o,dpi),width,wraps(o),(o.props&txt_usepassword)?o.password:char16_t{});
}
void ensure_layout(TextObject& o,NativeGui* gui){
    const auto width=wrap_width(o,view_rect(o),o.dpi);
    if(!o.dirty && o.layout_width==width && o.layout_dpi==o.dpi)return;
    o.layout=make_layout(o,gui,width,o.dpi);o.layout_width=width;o.layout_dpi=o.dpi;o.dirty=false;
    o.urls=(o.auto_url && !(o.props&txt_usepassword))?rt::detect_urls(o.doc.text()):std::vector<std::pair<std::size_t,std::size_t>>{};
}
std::int32_t view_height(const TextObject& o){const auto v=view_rect(o);return v[3]-v[1];}
std::int32_t view_width(const TextObject& o){const auto v=view_rect(o);return v[2]-v[0];}
std::int32_t content_width(const TextObject& o){return o.layout.width+1;} // 行尾插入點寬度
void clamp_scroll(TextObject& o){
    o.scroll_y=std::clamp(o.scroll_y,0,std::max(0,o.layout.height-view_height(o)));
    o.scroll_x=std::clamp(o.scroll_x,0,std::max(0,content_width(o)-view_width(o)));
}
void scroll_to_caret(TextObject& o){
    const auto c=rt::caret_at(o.layout,o.active);const auto h=view_height(o),w=view_width(o);
    if(c.y<o.scroll_y)o.scroll_y=c.y;else if(c.y+c.height>o.scroll_y+h)o.scroll_y=c.y+c.height-h;
    if(c.x<o.scroll_x)o.scroll_x=std::max(0,c.x-w/3);else if(c.x>=o.scroll_x+w)o.scroll_x=c.x-w*2/3;
    clamp_scroll(o);
}
std::size_t first_visible_line(const TextObject& o){
    std::size_t i=0;while(i+1<o.layout.lines.size() && o.layout.lines[i].top+o.layout.lines[i].height<=o.scroll_y)++i;
    return i;
}
// 以行為單位捲動；回傳實際捲動的行數
std::int32_t scroll_lines(TextObject& o,std::int32_t delta){
    if(o.layout.lines.empty())return 0;
    const auto from=static_cast<std::int64_t>(first_visible_line(o));
    const auto to=std::clamp<std::int64_t>(from+delta,0,static_cast<std::int64_t>(o.layout.lines.size())-1);
    const auto before=o.scroll_y;o.scroll_y=o.layout.lines[static_cast<std::size_t>(to)].top;clamp_scroll(o);
    if(o.scroll_y==before)return 0;
    return static_cast<std::int32_t>(static_cast<std::int64_t>(first_visible_line(o))-from);
}
std::size_t previous_position(const rt::Document& d,std::size_t p){
    if(!p)return 0;const auto& t=d.text();
    if(p>=2 && t[p-1]>=0xdc00 && t[p-1]<=0xdfff && t[p-2]>=0xd800 && t[p-2]<=0xdbff)return p-2;
    return p-1;
}
std::size_t next_position(const rt::Document& d,std::size_t p){
    const auto& t=d.text();if(p>=t.size())return t.size();
    if(p+1<t.size() && t[p]>=0xd800 && t[p]<=0xdbff && t[p+1]>=0xdc00 && t[p+1]<=0xdfff)return p+2;
    return p+1;
}
// 位置所在的字詞範圍（雙擊與 SCF_WORD）：字詞字元連續段加上其後的空白；不在字詞上時取單一字元
std::pair<std::size_t,std::size_t> word_at(const rt::Document& d,std::size_t p){
    const auto& t=d.text();if(t.empty())return {0,0};
    p=std::min(p,t.size());
    if(p==t.size() || !rt::word_character(t[p])){
        if(p && rt::word_character(t[p-1]))--p;
        else return {p,p<t.size() && t[p]!=cr?next_position(d,p):p};
    }
    auto first=p,last=p;
    while(first && rt::word_character(t[first-1]))--first;
    while(last<t.size() && rt::word_character(t[last]))++last;
    while(last<t.size() && t[last]==u' ')++last;
    return {first,last};
}
// 自動網址與 CFE_LINK 的範圍
std::optional<std::pair<std::size_t,std::size_t>> link_range(const TextObject& o,std::size_t p){
    if(p>=o.doc.size())return std::nullopt;
    for(const auto& [first,last]:o.urls)if(p>=first && p<last)return std::pair{first,last};
    if(!(o.doc.format_at(p).effects&rt::cfe_link))return std::nullopt;
    auto first=p,last=p+1;
    while(first && (o.doc.format_at(first-1).effects&rt::cfe_link))--first;
    while(last<o.doc.size() && (o.doc.format_at(last).effects&rt::cfe_link))++last;
    return std::pair{first,last};
}
bool is_link(const TextObject& o,std::size_t p){
    for(const auto& [first,last]:o.urls)if(p>=first && p<last)return true;
    return p<o.doc.size() && (o.doc.format_at(p).effects&rt::cfe_link);
}
// 用戶端座標下的字元（不是插入點）；不在文字上時為空
std::optional<std::size_t> char_at(const TextObject& o,std::int32_t x,std::int32_t y){
    const auto v=view_rect(o);if(x<v[0] || x>=v[2] || y<v[1] || y>=v[3])return std::nullopt;
    const auto lx=x-v[0]+o.scroll_x,ly=y-v[1]+o.scroll_y;
    for(const auto& line:o.layout.lines){
        if(ly<line.top || ly>=line.top+line.height)continue;
        for(auto i=line.first;i<line.last;++i){
            const auto start=line.left+o.layout.x[i];
            if(lx>=start && lx<start+o.layout.advance[i] && o.doc.text()[i]!=cr)return i;
        }
        return std::nullopt;
    }
    return std::nullopt;
}
std::size_t position_at(const TextObject& o,std::int32_t x,std::int32_t y){
    const auto v=view_rect(o);
    return rt::hit_test(o.doc,o.layout,x-v[0]+o.scroll_x,y-v[1]+o.scroll_y);
}
std::array<std::int32_t,2> point_of(const TextObject& o,std::size_t p){
    const auto v=view_rect(o);const auto c=rt::caret_at(o.layout,std::min(p,o.doc.size()));
    return {v[0]+c.x-o.scroll_x,v[1]+c.y-o.scroll_y};
}
// ── 編輯核心（不呼叫客體） ──
void remember(TextObject& o,std::uint32_t action){
    if(!o.undo_limit){o.undo.clear();o.redo.clear();return;}
    if(action==uid_typing && o.typing && !o.undo.empty() && o.undo.back().action==uid_typing)return; // 連續輸入併為一筆
    o.undo.push_back({o.doc,o.anchor,o.active,action});
    if(o.undo.size()>o.undo_limit)o.undo.erase(o.undo.begin(),o.undo.begin()+static_cast<std::ptrdiff_t>(o.undo.size()-o.undo_limit));
    o.redo.clear();o.typing=action==uid_typing;
}
void changed(TextObject& o,Effects& fx){
    o.modified=true;o.dirty=true;o.typing_format.reset();
    o.band_valid=false; // EM_FORMATRANGE 留下的版面對應舊文件，不可再給 EM_DISPLAYBAND 使用
    fx.text=fx.selection=fx.redraw=fx.caret=fx.scroll=fx.bars=fx.resize=true;
}
void select(TextObject& o,std::size_t anchor,std::size_t active,Effects& fx,bool keep_target=false){
    const auto size=o.doc.size();anchor=std::min(anchor,size);active=std::min(active,size);
    // 不落在代理字組中間
    const auto& t=o.doc.text();
    const auto fix=[&](std::size_t p){return p && p<size && t[p]>=0xdc00 && t[p]<=0xdfff && t[p-1]>=0xd800 && t[p-1]<=0xdbff?p-1:p;};
    anchor=fix(anchor);active=fix(active);
    if(!keep_target)o.target_x=-1;
    fx.caret=true;
    if(anchor==o.anchor && active==o.active)return;
    o.anchor=anchor;o.active=active;o.typing_format.reset();o.typing=false;
    fx.selection=fx.redraw=fx.scroll=true;
}
rt::CharFormat insertion(const TextObject& o){
    const auto first=smin(o),last=smax(o);
    if(first<last)return o.doc.format_at(first);
    if(o.typing_format)return *o.typing_format;
    if(!rich(o))return o.doc.size()?o.doc.format_at(0):o.doc.default_format();
    return o.doc.insertion_format(first);
}
void truncate_fragment(rt::Fragment& f,std::size_t n){
    if(n>=f.text.size())return;
    if(n && f.text[n-1]>=0xd800 && f.text[n-1]<=0xdbff)--n;
    f.text.resize(n);f.formats.resize(n);
    const auto paragraphs=static_cast<std::size_t>(std::count(f.text.begin(),f.text.end(),cr))+1;
    if(f.paragraphs.size()>paragraphs)f.paragraphs.resize(paragraphs);
    f.last_paragraph_formatted=false;
}
std::size_t room(const TextObject& o,std::size_t first,std::size_t last){
    const auto remaining=o.doc.size()-(last-first);
    return o.max_length>remaining?o.max_length-remaining:0;
}
// 以文字取代 [first,last)；回傳插入長度。limited 為 false（WM_SETTEXT、TxSetText、EM_STREAMIN 等程式設定）時
// 不受長度上限截斷、不送 EN_MAXTEXT，上限改提高到新文件長度（與 RichEdit 相同，上限只限制鍵入與貼上）。
void raise_limit(TextObject& o){if(o.doc.size()>o.max_length)o.max_length=static_cast<std::uint32_t>(std::min<std::size_t>(o.doc.size(),UINT32_MAX));}
std::size_t put_text(TextObject& o,std::size_t first,std::size_t last,std::u16string_view raw,std::uint32_t action,Effects& fx,bool record=true,bool limited=true){
    auto text=rt::normalize_input(raw,multiline(o));
    if(const auto r=room(o,first,last);limited && text.size()>r){
        auto n=r;if(n && text[n-1]>=0xd800 && text[n-1]<=0xdbff)--n;
        text.resize(n);fx.maxtext=true;
    }
    if(text.empty() && first==last)return 0;
    const auto format=first<last?o.doc.format_at(first):(first==smin(o) && first==smax(o)?insertion(o):o.doc.insertion_format(first));
    if(record)remember(o,action);
    o.doc.replace(first,last,text,format);
    if(!limited)raise_limit(o);
    o.anchor=o.active=first+text.size();changed(o,fx);o.typing=action==uid_typing && o.undo_limit;
    return text.size();
}
std::size_t put_fragment(TextObject& o,std::size_t first,std::size_t last,rt::Fragment f,bool whole,std::uint32_t action,Effects& fx,bool record=true,bool limited=true){
    if(!multiline(o))if(const auto p=f.text.find(cr);p!=std::u16string::npos)truncate_fragment(f,p);
    if(const auto r=room(o,first,last);limited && f.text.size()>r){truncate_fragment(f,r);fx.maxtext=true;}
    if(!rich(o))return put_text(o,first,last,f.text,action,fx,record,limited);
    if(f.text.empty() && first==last && !whole)return 0;
    if(record)remember(o,action);
    o.doc.replace(first,last,f,whole);
    if(!limited)raise_limit(o);
    o.anchor=o.active=first+f.text.size();changed(o,fx);
    return f.text.size();
}
bool erase(TextObject& o,std::size_t first,std::size_t last,std::uint32_t action,Effects& fx){
    first=std::min(first,o.doc.size());last=std::min(last,o.doc.size()); // 呼叫端的範圍可能早於重入修改
    if(first>=last)return false;
    remember(o,action);
    o.doc.replace(first,last,std::u16string_view{},o.doc.format_at(first));
    o.anchor=o.active=first;changed(o,fx);return true;
}
bool restore(TextObject& o,std::vector<Snapshot>& from,std::vector<Snapshot>& to,Effects& fx){
    if(from.empty())return false;
    auto snap=std::move(from.back());from.pop_back();
    to.push_back({o.doc,o.anchor,o.active,snap.action});
    o.doc=std::move(snap.doc);o.anchor=std::min(snap.anchor,o.doc.size());o.active=std::min(snap.active,o.doc.size());
    o.typing=false;changed(o,fx);return true;
}
// SCF_*：DEFAULT 0、SELECTION 1、WORD 2、ALL 4
void apply_char(TextObject& o,std::uint32_t scope,const rt::CharFormat& f,std::uint32_t mask,Effects& fx){
    if((scope&4) || (!rich(o) && (scope&1))){
        remember(o,uid_unknown);
        o.doc.set_default_format(f,mask);o.doc.set_char_format(0,o.doc.size(),f,mask);
        if(o.typing_format)rt::apply(*o.typing_format,f,mask);
        o.modified=true;
    }else if(scope&1){
        auto first=smin(o),last=smax(o);
        if(first==last && (scope&2))std::tie(first,last)=word_at(o.doc,first);
        if(first==last){
            auto t=insertion(o);rt::apply(t,f,mask);o.typing_format=t;fx.caret=true;return;
        }
        remember(o,uid_unknown);o.doc.set_char_format(first,last,f,mask);o.modified=true;
    }else{
        const auto keep=o.typing_format;
        o.doc.set_default_format(f,mask);
        if(keep)o.typing_format=keep;
    }
    o.dirty=true;fx.redraw=fx.caret=fx.bars=fx.resize=true;
}
void apply_para(TextObject& o,const rt::ParaFormat& f,std::uint32_t mask,Effects& fx){
    remember(o,uid_unknown);
    if(!rich(o)){o.doc.set_default_paragraph(f,mask);o.doc.set_para_format(0,o.doc.size(),f,mask);}
    else o.doc.set_para_format(smin(o),smax(o),f,mask);
    o.modified=true;o.dirty=true;fx.redraw=fx.caret=fx.bars=fx.resize=true;
}
// CHARFORMAT[2]（A 60／84、W 92／116 位元組）
struct CfLayout {bool valid{},wide{},extended{};std::uint32_t face{26},weight{},back{};};
CfLayout cf_layout(std::uint32_t size){
    CfLayout l;
    // CHARFORMAT2 依 riched20 實際使用的 C++ 版本（繼承 pack4 補齊後的 CHARFORMAT）：wWeight 在基底之後（W 92／A 60），
    // sSpacing 再後 2 位元組；C 平面版本位移 90／58 的 2 位元組視為保留。
    if(size==92 || size==116){l.valid=true;l.wide=true;l.extended=size==116;l.weight=92;l.back=96;}
    else if(size==60 || size==84){l.valid=true;l.extended=size==84;l.weight=60;l.back=64;}
    return l;
}
std::optional<std::pair<rt::CharFormat,std::uint32_t>> read_char_format(const GuestMemory& m,std::uint64_t p,std::uint32_t ansi_page){
    if(!p)return std::nullopt;
    const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{p},32));const auto l=cf_layout(size);if(!l.valid)return std::nullopt;
    rt::CharFormat f;auto mask=static_cast<std::uint32_t>(m.load(GuestAddress{p+4},32));
    f.effects=static_cast<std::uint32_t>(m.load(GuestAddress{p+8},32));
    f.height=s32(m.load(GuestAddress{p+12},32));f.offset=s32(m.load(GuestAddress{p+16},32));
    f.color=static_cast<std::uint32_t>(m.load(GuestAddress{p+20},32));
    f.charset=static_cast<std::uint8_t>(m.load(GuestAddress{p+24},8));f.pitch_family=static_cast<std::uint8_t>(m.load(GuestAddress{p+25},8));
    if(l.wide)f.face=read_utf16_truncated(m,GuestAddress{p+l.face},31);
    else{
        std::string raw;
        for(std::uint32_t i=0;i<31;++i){const auto c=static_cast<char>(m.load(GuestAddress{p+l.face+i},8));if(!c)break;raw.push_back(c);}
        f.face=decode_page(raw,ansi_page);
    }
    if(l.extended){
        f.weight=static_cast<std::uint16_t>(m.load(GuestAddress{p+l.weight},16));f.spacing=static_cast<std::int16_t>(m.load(GuestAddress{p+l.weight+2},16));
        f.back=static_cast<std::uint32_t>(m.load(GuestAddress{p+l.back},32));f.lcid=static_cast<std::uint32_t>(m.load(GuestAddress{p+l.back+4},32));
        f.style=static_cast<std::int16_t>(m.load(GuestAddress{p+l.back+12},16));f.kerning=static_cast<std::uint16_t>(m.load(GuestAddress{p+l.back+14},16));
        f.underline_type=static_cast<std::uint8_t>(m.load(GuestAddress{p+l.back+16},8));f.animation=static_cast<std::uint8_t>(m.load(GuestAddress{p+l.back+17},8));
        f.rev_author=static_cast<std::uint8_t>(m.load(GuestAddress{p+l.back+18},8));
    }else mask&=rt::cfm_all;
    if(mask&rt::cfm_size)f.height=std::clamp(f.height,1,1638*20);
    return std::pair{f,mask};
}
bool write_char_format(GuestMemory& m,std::uint64_t p,const rt::CharFormat& f,std::uint32_t mask,std::uint32_t ansi_page){
    if(!p)return false;
    const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{p},32));const auto l=cf_layout(size);if(!l.valid)return false;
    m.fill(GuestAddress{p+4},0,size-4);
    auto effects=f.effects;if(f.weight>=700)effects|=rt::cfe_bold;
    m.store(GuestAddress{p+4},32,l.extended?mask:(mask&rt::cfm_all));m.store(GuestAddress{p+8},32,effects);
    m.store(GuestAddress{p+12},32,static_cast<std::uint32_t>(f.height));m.store(GuestAddress{p+16},32,static_cast<std::uint32_t>(f.offset));
    m.store(GuestAddress{p+20},32,f.color);m.store(GuestAddress{p+24},8,f.charset);m.store(GuestAddress{p+25},8,f.pitch_family);
    if(l.wide){for(std::size_t i=0;i<f.face.size() && i<31;++i)m.store(GuestAddress{p+l.face+2*i},16,f.face[i]);}
    else{const auto raw=encode_page(f.face,ansi_page);for(std::size_t i=0;i<raw.size() && i<31;++i)m.store(GuestAddress{p+l.face+i},8,static_cast<unsigned char>(raw[i]));}
    if(l.extended){
        m.store(GuestAddress{p+l.weight},16,f.weight?f.weight:400);m.store(GuestAddress{p+l.weight+2},16,static_cast<std::uint16_t>(f.spacing));
        m.store(GuestAddress{p+l.back},32,f.back);m.store(GuestAddress{p+l.back+4},32,f.lcid);
        m.store(GuestAddress{p+l.back+12},16,static_cast<std::uint16_t>(f.style));m.store(GuestAddress{p+l.back+14},16,f.kerning);
        m.store(GuestAddress{p+l.back+16},8,f.underline_type);m.store(GuestAddress{p+l.back+17},8,f.animation);m.store(GuestAddress{p+l.back+18},8,f.rev_author);
    }
    return true;
}
// PARAFORMAT（156）／PARAFORMAT2（188）
std::optional<std::pair<rt::ParaFormat,std::uint32_t>> read_para_format(const GuestMemory& m,std::uint64_t p){
    if(!p)return std::nullopt;
    const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{p},32));if(size!=156 && size!=188)return std::nullopt;
    rt::ParaFormat f;auto mask=static_cast<std::uint32_t>(m.load(GuestAddress{p+4},32));
    f.numbering=static_cast<std::uint16_t>(m.load(GuestAddress{p+8},16));f.effects=static_cast<std::uint16_t>(m.load(GuestAddress{p+10},16));
    f.start_indent=s32(m.load(GuestAddress{p+12},32));f.right_indent=s32(m.load(GuestAddress{p+16},32));f.offset=s32(m.load(GuestAddress{p+20},32));
    f.alignment=static_cast<std::uint16_t>(m.load(GuestAddress{p+24},16));
    const auto tabs=std::clamp<std::int32_t>(static_cast<std::int16_t>(m.load(GuestAddress{p+26},16)),0,32);
    for(std::int32_t i=0;i<tabs;++i)f.tabs.push_back(s32(m.load(GuestAddress{p+28+4U*static_cast<std::uint32_t>(i)},32)));
    if(size==188){
        f.space_before=s32(m.load(GuestAddress{p+156},32));f.space_after=s32(m.load(GuestAddress{p+160},32));f.line_spacing=s32(m.load(GuestAddress{p+164},32));
        f.style=static_cast<std::int16_t>(m.load(GuestAddress{p+168},16));f.line_rule=static_cast<std::uint8_t>(m.load(GuestAddress{p+170},8));
        f.outline_level=static_cast<std::uint8_t>(m.load(GuestAddress{p+171},8));
        f.shading_weight=static_cast<std::uint16_t>(m.load(GuestAddress{p+172},16));f.shading_style=static_cast<std::uint16_t>(m.load(GuestAddress{p+174},16));
        f.numbering_start=static_cast<std::uint16_t>(m.load(GuestAddress{p+176},16));f.numbering_style=static_cast<std::uint16_t>(m.load(GuestAddress{p+178},16));
        f.numbering_tab=static_cast<std::uint16_t>(m.load(GuestAddress{p+180},16));f.border_space=static_cast<std::uint16_t>(m.load(GuestAddress{p+182},16));
        f.border_width=static_cast<std::uint16_t>(m.load(GuestAddress{p+184},16));f.borders=static_cast<std::uint16_t>(m.load(GuestAddress{p+186},16));
    }else mask&=rt::pfm_all;
    if((mask&rt::pfm_alignment) && (f.alignment<rt::pfa_left || f.alignment>rt::pfa_justify))mask&=~rt::pfm_alignment;
    if((mask&rt::pfm_linespacing) && f.line_rule>5)mask&=~rt::pfm_linespacing;
    return std::pair{f,mask};
}
bool write_para_format(GuestMemory& m,std::uint64_t p,const rt::ParaFormat& f,std::uint32_t mask){
    if(!p)return false;
    const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{p},32));if(size!=156 && size!=188)return false;
    m.fill(GuestAddress{p+4},0,size-4);
    m.store(GuestAddress{p+4},32,size==188?mask:(mask&rt::pfm_all));
    m.store(GuestAddress{p+8},16,f.numbering);m.store(GuestAddress{p+10},16,f.effects);
    m.store(GuestAddress{p+12},32,static_cast<std::uint32_t>(f.start_indent));m.store(GuestAddress{p+16},32,static_cast<std::uint32_t>(f.right_indent));
    m.store(GuestAddress{p+20},32,static_cast<std::uint32_t>(f.offset));m.store(GuestAddress{p+24},16,f.alignment);
    const auto tabs=std::min<std::size_t>(f.tabs.size(),32);m.store(GuestAddress{p+26},16,tabs);
    for(std::size_t i=0;i<tabs;++i)m.store(GuestAddress{p+28+4*i},32,static_cast<std::uint32_t>(f.tabs[i]));
    if(size==188){
        m.store(GuestAddress{p+156},32,static_cast<std::uint32_t>(f.space_before));m.store(GuestAddress{p+160},32,static_cast<std::uint32_t>(f.space_after));
        m.store(GuestAddress{p+164},32,static_cast<std::uint32_t>(f.line_spacing));m.store(GuestAddress{p+168},16,static_cast<std::uint16_t>(f.style));
        m.store(GuestAddress{p+170},8,f.line_rule);m.store(GuestAddress{p+171},8,f.outline_level);
        m.store(GuestAddress{p+172},16,f.shading_weight);m.store(GuestAddress{p+174},16,f.shading_style);
        m.store(GuestAddress{p+176},16,f.numbering_start);m.store(GuestAddress{p+178},16,f.numbering_style);
        m.store(GuestAddress{p+180},16,f.numbering_tab);m.store(GuestAddress{p+182},16,f.border_space);
        m.store(GuestAddress{p+184},16,f.border_width);m.store(GuestAddress{p+186},16,f.borders);
    }
    return true;
}
// FR_DOWN 1、FR_WHOLEWORD 2、FR_MATCHCASE 4；在 [first,last) 內搜尋（向上時取最後一個）
std::optional<std::size_t> find_text(const rt::Document& d,std::size_t first,std::size_t last,std::u16string_view what,std::uint32_t flags){
    const auto& t=d.text();last=std::min(last,t.size());
    if(what.empty() || first>last || what.size()>last-first)return std::nullopt;
    const auto fold=[&](char16_t c){return (flags&4)?c:unicode_case_unit(c,false);};
    const auto match=[&](std::size_t at){
        for(std::size_t i=0;i<what.size();++i)if(fold(t[at+i])!=fold(what[i]))return false;
        if(flags&2){
            if(at && rt::word_character(t[at-1]))return false;
            if(at+what.size()<t.size() && rt::word_character(t[at+what.size()]))return false;
        }
        return true;
    };
    if(flags&1){for(auto at=first;at+what.size()<=last;++at)if(match(at))return at;}
    else{for(auto at=last-what.size()+1;at-->first;)if(match(at))return at;}
    return std::nullopt;
}
// EM_FINDWORDBREAK：WB_LEFT 0、RIGHT 1、ISDELIMITER 2、CLASSIFY 3、MOVEWORDLEFT 4、MOVEWORDRIGHT 5、LEFTBREAK 6、RIGHTBREAK 7
std::uint64_t word_break(const rt::Document& d,std::uint32_t code,std::size_t p){
    const auto& t=d.text();p=std::min(p,t.size());
    switch(code){
    case 2:return p<t.size() && !rt::word_character(t[p]);
    case 3:{
        if(p>=t.size())return 0;const auto c=t[p];
        if(c==cr)return 0x20U|0x10U;                  // WBF_BREAKLINE|WBF_ISWHITE
        if(c==u' ' || c==u'\t')return 0x10U;           // WBF_ISWHITE
        return rt::word_character(c)?0U:1U;            // 標點為第 1 類
    }
    case 0:case 4:case 6:return rt::word_start(d,p);
    case 1:case 5:case 7:return rt::word_end(d,p);
    default:return 0;
    }
}
}

std::span<const WindowsServiceDescriptor> textserv_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"riched20.dll","CreateTextServices",3},{"msftedit.dll","CreateTextServices",3},
        // ITextServices 的 IUnknown（stdcall；彙總時轉給外部物件）
        {"internal-textserv","QueryInterface",3},{"internal-textserv","AddRef",1},{"internal-textserv","Release",1},
        // ITextServices 方法：x86 為 thiscall（this 在 ECX，不計入堆疊參數），x64 的參數含 this
        {"internal-textserv","TxSendMessage32",4},{"internal-textserv","TxSendMessage64",5},
        {"internal-textserv","TxDraw32",12},{"internal-textserv","TxDraw64",13},
        {"internal-textserv","TxGetHScroll32",5},{"internal-textserv","TxGetHScroll64",6},
        {"internal-textserv","TxGetVScroll32",5},{"internal-textserv","TxGetVScroll64",6},
        {"internal-textserv","OnTxSetCursor32",9},{"internal-textserv","OnTxSetCursor64",10},
        {"internal-textserv","TxQueryHitPoint32",10},{"internal-textserv","TxQueryHitPoint64",11},
        {"internal-textserv","OnTxInPlaceActivate32",1},{"internal-textserv","OnTxInPlaceActivate64",2},
        {"internal-textserv","OnTxInPlaceDeactivate32",0},{"internal-textserv","OnTxInPlaceDeactivate64",1},
        {"internal-textserv","OnTxUIActivate32",0},{"internal-textserv","OnTxUIActivate64",1},
        {"internal-textserv","OnTxUIDeactivate32",0},{"internal-textserv","OnTxUIDeactivate64",1},
        {"internal-textserv","TxGetText32",1},{"internal-textserv","TxGetText64",2},
        {"internal-textserv","TxSetText32",1},{"internal-textserv","TxSetText64",2},
        {"internal-textserv","TxGetCurTargetX32",1},{"internal-textserv","TxGetCurTargetX64",2},
        {"internal-textserv","TxGetBaseLinePos32",1},{"internal-textserv","TxGetBaseLinePos64",2},
        {"internal-textserv","TxGetNaturalSize32",8},{"internal-textserv","TxGetNaturalSize64",9},
        {"internal-textserv","TxGetDropTarget32",1},{"internal-textserv","TxGetDropTarget64",2},
        {"internal-textserv","OnTxPropertyBitsChange32",2},{"internal-textserv","OnTxPropertyBitsChange64",3},
        {"internal-textserv","TxGetCachedSize32",2},{"internal-textserv","TxGetCachedSize64",3},
        // 物件的私有 IUnknown（非委派）
        {"internal-textserv-inner","QueryInterface",3},{"internal-textserv-inner","AddRef",1},{"internal-textserv-inner","Release",1}};
    return table;
}

struct TextServicesState {std::map<std::uint64_t,std::shared_ptr<TextObject>> objects;std::uint64_t vtable{},inner_vtable{};};

#include "textserv_methods.inc"
}
