#pragma once
#include <cstdint>
#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <vector>
#include <string>
namespace x64arm {
// 系統彩色／CJK 字型可超過 64 MiB；所有檔案、回呼與原生載入共用容量契約。
inline constexpr std::size_t native_font_file_limit=256U*1024U*1024U;
inline constexpr std::size_t native_font_collection_limit=512U*1024U*1024U;
struct NativeFontFace;
// 使用非零繞行規則將帶孔多邊形分割成三角形；每三個點代表一個三角形。
std::vector<std::array<double,2>> native_polygon_triangles(const std::vector<std::vector<std::array<double,2>>>&);
struct NativeOutlineSegment {unsigned kind{};std::array<std::array<double,2>,3> points{};};
struct NativeOutlineContour {std::array<double,2> start{};std::vector<NativeOutlineSegment> segments;};
struct NativeGdiGlyph {
    std::array<std::int32_t,4> bounds{}; // 左、下、右、上；Y 向上。
    std::array<double,2> advance{};
    std::vector<NativeOutlineContour> contours;
    std::vector<std::uint8_t> alpha; // top-down、單通道、沒有 stride padding。
};
NativeGdiGlyph native_gdi_glyph(const NativeFontFace&,std::uint16_t,const std::array<double,4>&,unsigned raster);

// 字型檔動輒數十 MiB；檔案快照、DirectWrite 物件、匯出快取與 CoreText 共用同一塊唯讀內容。
// 內容可由一般配置持有，或映射本工作階段已發布的不可變資源；後者是乾淨的檔案頁，各程序共用同一份實體記憶體。
class NativeFontData {
public:
    NativeFontData()=default;
    NativeFontData(std::shared_ptr<const void> owner,std::span<const std::uint8_t> view,bool shared):owner_(std::move(owner)),view_(view),shared_(shared){}
    const std::uint8_t* data() const noexcept {return view_.data();}
    std::size_t size() const noexcept {return view_.size();}
    bool empty() const noexcept {return view_.empty();}
    auto begin() const noexcept {return view_.data();}
    auto end() const noexcept {return view_.data()+view_.size();}
    const std::uint8_t& operator[](std::size_t at) const noexcept {return view_[at];}
    bool shared() const noexcept {return shared_;}
    friend bool operator==(const NativeFontData& a,const NativeFontData& b) noexcept {
        return a.size()==b.size() && (a.data()==b.data() || std::equal(a.begin(),a.end(),b.begin()));
    }
private:
    std::shared_ptr<const void> owner_;
    std::span<const std::uint8_t> view_;
    bool shared_{};
};
using NativeFontBytes=std::shared_ptr<const NativeFontData>;
inline NativeFontBytes native_font_bytes(std::shared_ptr<const std::vector<std::uint8_t>> bytes){
    if(!bytes)return {};
    const std::span<const std::uint8_t> view(*bytes);
    return std::make_shared<const NativeFontData>(std::move(bytes),view,false);
}
inline NativeFontBytes native_font_bytes(std::vector<std::uint8_t> bytes){
    return native_font_bytes(std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes)));
}
// 只收 span 的版本會複製一份交給 CoreText；內容已由 NativeFontBytes 持有時應傳入擁有者。
std::vector<NativeFontFace> native_load_font_faces(std::span<const std::uint8_t>);
std::vector<NativeFontFace> native_load_font_faces(const NativeFontBytes&);
// DWRITE_GLYPH_METRICS 欄位順序；全部以設計單位表示。
struct NativeGlyphRun {
    float em{},pixels_per_dip{1},baseline_x{},baseline_y{};
    std::array<float,6> transform{1,0,0,1,0,0};
    std::vector<std::uint16_t> indices;
    std::vector<float> advances;
    std::vector<std::array<float,2>> offsets;
    bool sideways{},rtl{},aliased{};
    unsigned measuring{};
};
struct NativeGlyphRaster {
    std::array<std::int32_t,4> bounds{};
    unsigned channels{1};
    std::vector<std::uint8_t> alpha;
};
NativeGlyphRaster native_font_glyph_raster(const NativeFontFace&,const NativeGlyphRun&);
using NativeGlyphMetrics=std::array<std::int32_t,7>;
std::vector<NativeGlyphMetrics> native_font_glyph_metrics(const NativeFontFace&,std::span<const std::uint16_t>);
// 將目前 face 的 CoreText tables 匯出為單一 OpenType sfnt，保留真實字型資料。
NativeFontBytes native_font_file(const NativeFontFace&);
// 內容相同的共用映射已建立；匯出快取改持有映射，釋放原本的配置。
void native_font_file_shared(const NativeFontBytes& exported,const NativeFontBytes& mapping);
// OpenType tag 採檔案中的 big-endian 四字元值。
std::vector<std::uint8_t> native_font_table(const NativeFontFace&,std::uint32_t tag);
struct NativeFontName {std::u16string locale,value;};
std::vector<NativeFontName> native_font_names(const NativeFontFace&,std::uint16_t name_id);
std::vector<std::uint16_t> native_font_glyph_indices(const NativeFontFace&,std::span<const std::uint32_t> codepoints);
}
