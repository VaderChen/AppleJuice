#pragma once
// 豐富文字文件模型：無視窗 RichEdit（riched20／msftedit CreateTextServices）與其他需要 RTF 的服務共用。
// 不依賴客體記憶體與宿主 GUI：碼頁轉換與文字量測由呼叫端注入，可單獨做單元測試。
// 段落以 CR（U+000D）分隔；文件最後一段沒有結尾字元（RichEdit 的最終段落標記不計入文字長度）。
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::richtext {

// CHARFORMAT2W 的 dwEffects／dwMask 位元
inline constexpr std::uint32_t cfe_bold=0x1,cfe_italic=0x2,cfe_underline=0x4,cfe_strikeout=0x8,cfe_protected=0x10,cfe_link=0x20,
    cfe_smallcaps=0x40,cfe_allcaps=0x80,cfe_hidden=0x100,cfe_outline=0x200,cfe_shadow=0x400,cfe_emboss=0x800,cfe_imprint=0x1000,
    cfe_disabled=0x2000,cfe_revised=0x4000,cfe_subscript=0x10000,cfe_superscript=0x20000,cfe_autobackcolor=0x04000000,cfe_autocolor=0x40000000;
inline constexpr std::uint32_t cfm_size=0x80000000,cfm_color=0x40000000,cfm_face=0x20000000,cfm_offset=0x10000000,cfm_charset=0x08000000,
    cfm_backcolor=0x04000000,cfm_lcid=0x02000000,cfm_underlinetype=0x00800000,cfm_weight=0x00400000,cfm_spacing=0x00200000,
    cfm_kerning=0x00100000,cfm_style=0x00080000,cfm_animation=0x00040000,cfm_revauthor=0x00008000,cfm_subscript=0x00030000;
// 效果位元中由遮罩直接對應的部分（CFM_BOLD…CFM_REVISED 與 CFE 同值）
inline constexpr std::uint32_t cfm_effects=0x7fff;
inline constexpr std::uint32_t cfm_all=0xf800003f,cfm_all2=0xfeffffff;
// PARAFORMAT2 的 dwMask 位元
inline constexpr std::uint32_t pfm_startindent=0x1,pfm_rightindent=0x2,pfm_offset=0x4,pfm_alignment=0x8,pfm_tabstops=0x10,pfm_numbering=0x20,
    pfm_offsetindent=0x80000000,pfm_spacebefore=0x40,pfm_spaceafter=0x80,pfm_linespacing=0x100,pfm_style=0x400,pfm_border=0x800,
    pfm_shading=0x1000,pfm_numberingstyle=0x2000,pfm_numberingtab=0x4000,pfm_numberingstart=0x8000,
    pfm_effects=0x00ff0000,      // PFM_RTLPARA…PFM_SIDEBYSIDE；PFE_*＝遮罩右移 16 位元（表格位元不支援）
    pfm_outlinelevel=0x02000000,pfm_all=0x8001003f,pfm_all2=0xd0fffdff;
inline constexpr std::uint16_t pfa_left=1,pfa_right=2,pfa_center=3,pfa_justify=4;

// 字元格式；高度、位移與字距以 twips 計。
struct CharFormat {
    std::uint32_t effects{cfe_autocolor|cfe_autobackcolor};
    std::int32_t height{200},offset{};
    std::uint32_t color{},back{};
    std::uint8_t charset{1},pitch_family{};
    std::u16string face{u"Arial"};
    std::uint16_t weight{400};
    std::int16_t spacing{},style{};
    std::uint16_t kerning{};
    std::uint32_t lcid{};
    std::uint8_t underline_type{},animation{},rev_author{},underline_color{};
    bool operator==(const CharFormat&) const=default;
};
// 段落格式；縮排與間距以 twips 計。tabs 的低 24 位元是位置，高位元是對齊與前導字元。
struct ParaFormat {
    std::uint16_t numbering{},effects{},alignment{pfa_left};
    std::int32_t start_indent{},right_indent{},offset{};
    std::vector<std::int32_t> tabs;
    std::int32_t space_before{},space_after{},line_spacing{};
    std::int16_t style{};
    std::uint8_t line_rule{},outline_level{};
    std::uint16_t shading_weight{},shading_style{},numbering_start{},numbering_style{},numbering_tab{},border_space{},border_width{},borders{};
    bool operator==(const ParaFormat&) const=default;
};
// 依遮罩把 source 的屬性套到 target（CHARFORMAT2W／PARAFORMAT2 語義；CFM_BOLD 與 CFM_WEIGHT 互相同步）。
void apply(CharFormat& target,const CharFormat& source,std::uint32_t mask);
void apply(ParaFormat& target,const ParaFormat& source,std::uint32_t mask);

// 一段可插入的內容：文字、每個字元的格式，以及其中每個段落的格式（段落數＝CR 數＋1，最後一段是未結束的段落）。
struct Fragment {
    std::u16string text;
    std::vector<CharFormat> formats; // 與 text 等長
    std::vector<ParaFormat> paragraphs;
    bool last_paragraph_formatted{}; // RTF 最後一段有明確的段落屬性
};

class Document {
public:
    Document();
    std::size_t size() const noexcept {return text_.size();}
    const std::u16string& text() const noexcept {return text_;}
    std::size_t paragraph_count() const noexcept {return paragraphs_.size();}
    std::size_t paragraph_of(std::size_t position) const;            // 位置所在的段落索引
    std::size_t paragraph_start(std::size_t index) const;
    std::size_t paragraph_end(std::size_t index) const;              // 不含 CR
    const ParaFormat& paragraph(std::size_t index) const {return paragraphs_.at(index);}
    const CharFormat& format_at(std::size_t position) const;        // 字元的格式；超出範圍時為最後一個字元或預設格式
    std::uint32_t format_id(std::size_t position) const noexcept {return position<runs_.size()?runs_[position]:0;} // 相同 id＝相同格式
    const CharFormat& default_format() const noexcept {return formats_.front();}
    const ParaFormat& default_paragraph() const noexcept {return default_paragraph_;}
    // 插入點格式：前一個字元的格式（段落開頭取後一個字元）。
    CharFormat insertion_format(std::size_t position) const;

    // 以 [first,last) 取代為 inserted；新段落沿用插入點所在段落的格式。被刪除的段落標記之後的段落保留其格式。
    void replace(std::size_t first,std::size_t last,std::u16string_view inserted,const CharFormat& format);
    // 以片段取代 [first,last)；whole 表示取代整份文件（最後一段套用片段的段落格式）。
    void replace(std::size_t first,std::size_t last,const Fragment& fragment,bool whole);
    Fragment extract(std::size_t first,std::size_t last) const;

    void set_default_format(const CharFormat& format,std::uint32_t mask);  // 同時套用到使用預設格式的字元
    void set_char_format(std::size_t first,std::size_t last,const CharFormat& format,std::uint32_t mask);
    // 範圍內一致的屬性；回傳一致屬性的遮罩（不一致者清除）。空範圍取 at 位置的插入點格式。
    std::uint32_t char_format(std::size_t first,std::size_t last,CharFormat& out) const;
    void set_default_paragraph(const ParaFormat& format,std::uint32_t mask);
    void set_para_format(std::size_t first,std::size_t last,const ParaFormat& format,std::uint32_t mask);
    std::uint32_t para_format(std::size_t first,std::size_t last,ParaFormat& out) const;
    void clear();
    bool range_has(std::size_t first,std::size_t last,std::uint32_t effects) const;
private:
    std::uint32_t intern(const CharFormat& format);
    void compact();
    std::u16string text_;
    std::vector<std::uint32_t> runs_;      // 每個字元的格式索引
    std::vector<CharFormat> formats_;     // 0 為預設格式
    std::vector<ParaFormat> paragraphs_;
    ParaFormat default_paragraph_;
};

// 文字轉換：CRLF、LF、CR CR LF 都轉成 CR；單行時截在第一個段落分隔之前。
std::u16string normalize_input(std::u16string_view text,bool multiline);
// 取出 [first,last) 的文字；crlf 時 CR 展開成 CRLF。
std::u16string text_range(const Document&,std::size_t first,std::size_t last,bool crlf);

// 碼頁轉換由呼叫端提供（Windows NLS 表）；回傳空值表示無法轉換時以替代字元處理。
struct Codec {
    std::function<std::u16string(std::string_view bytes,std::uint32_t page)> decode;
    std::function<std::string(std::u16string_view text,std::uint32_t page)> encode;
    std::uint32_t ansi_page{1252};
};
bool looks_like_rtf(std::string_view bytes) noexcept;
// RTF 轉成片段；無法辨識的控制字略過，未知的 \* 目的地整組略過。
Fragment read_rtf(std::string_view rtf,const Codec&,const CharFormat& base,const ParaFormat& base_paragraph);
// 輸出 [first,last) 為 RTF；whole 為整份文件（最後一段不輸出 \par）。
std::string write_rtf(const Document&,std::size_t first,std::size_t last,bool whole,const Codec&);

// 版面配置（像素）。
struct FontMetrics {std::int32_t ascent{13},descent{3};};
struct Measure {
    std::function<FontMetrics(const CharFormat&)> metrics;
    std::function<std::vector<std::int32_t>(const CharFormat&,std::u16string_view)> advances; // 每個 UTF-16 單位的前進寬度
    std::int32_t dpi{96};
};
struct Line {
    std::size_t first{},last{};       // [first,last)：本行的字元（含行尾的空白；段落結尾的 CR 不含）
    std::size_t paragraph{};
    bool paragraph_end{};             // 本行以段落標記結束
    std::int32_t top{},height{},ascent{},left{},width{};
};
struct Layout {
    std::vector<Line> lines;
    std::vector<std::int32_t> x;      // 每個字元相對於行左緣的起點；x.size()==文件長度＋1（段落結尾位置為該行的行尾）
    std::vector<std::int32_t> advance;// 每個字元的寬度（定位字元依定位點展開；CR 與隱藏文字為 0）
    std::int32_t width{},height{};   // 內容的自然寬高
    std::int32_t view{};              // 排版寬度（置中、靠右與換行的基準；0＝沒有寬度）
    bool wrap{};
};
std::int32_t twips_to_pixels(std::int32_t twips,std::int32_t dpi) noexcept;
// view：排版寬度（像素）；wrap：超過 view 時自動換行。password 不為 0 時以該字元量測。
Layout layout(const Document&,const Measure&,std::int32_t view,bool wrap,char16_t password=0);
std::size_t line_of(const Layout&,std::size_t position) noexcept;
std::size_t hit_test(const Document&,const Layout&,std::int32_t x,std::int32_t y) noexcept;
// 第 index 行在本行內的最後插入位置：自動換行的行停在行尾字元（通常是空白）之前，不落到下一行開頭。
std::size_t line_end(const Document&,const Layout&,std::size_t index) noexcept;
struct Caret {std::int32_t x{},y{},height{};};
Caret caret_at(const Layout&,std::size_t position) noexcept;

// 文字邊界
bool word_character(char16_t c) noexcept;
std::size_t word_start(const Document&,std::size_t position) noexcept;
std::size_t word_end(const Document&,std::size_t position) noexcept;
// 自動網址偵測：回傳 [first,last) 範圍。
std::vector<std::pair<std::size_t,std::size_t>> detect_urls(std::u16string_view text);
}
