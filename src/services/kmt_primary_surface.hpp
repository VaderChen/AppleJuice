#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace x64arm {
class RasterSurface;
struct ProcessState;
struct RetainedFileMapping;

struct KmtPrimaryMode {
    std::uint32_t width{},height{},bits_per_pixel{},refresh{};
    bool operator==(const KmtPrimaryMode&) const = default;
};

// BGRA 掃描列依宿主 GPU 對齊。每次模式切換發布獨立檔案，既有 view 繼續持有舊檔。
struct KmtPrimarySurface {
    KmtPrimaryMode mode{};
    bool explicit_mode{};
    std::uint32_t share{},stride{};
    std::size_t length{};
    void* pixels{};
    int descriptor{-1};
    static constexpr std::size_t pixel_offset=65536;
    KmtPrimarySurface()=default;
    ~KmtPrimarySurface();
    KmtPrimarySurface(const KmtPrimarySurface&)=delete;
    KmtPrimarySurface& operator=(const KmtPrimarySurface&)=delete;
};

// ensure 僅在尚未發布模式時採用預設值。set_mode 會讓舊 token 失效。
enum class KmtPrimaryAction { inspect, ensure, set_mode, open_share, follow_host };
#if defined(__APPLE__)
inline constexpr bool has_kmt_primary_raster=true;
#else
inline constexpr bool has_kmt_primary_raster=false;
#endif
std::shared_ptr<KmtPrimarySurface> open_kmt_primary_surface(const std::string& session,
    KmtPrimaryAction action,const KmtPrimaryMode& mode,std::uint32_t share=0,
    const std::shared_ptr<KmtPrimarySurface>& cached={});
std::shared_ptr<RasterSurface> make_kmt_primary_raster(std::shared_ptr<KmtPrimarySurface>);
std::shared_ptr<const RetainedFileMapping> retain_kmt_primary_mapping(const std::shared_ptr<KmtPrimarySurface>&);
std::shared_ptr<KmtPrimarySurface> kmt_primary_from_mapping(const std::shared_ptr<const RetainedFileMapping>&);
bool is_kmt_primary_mapping(const std::shared_ptr<const RetainedFileMapping>&);
struct KmtPrimaryBinding {
    std::shared_ptr<KmtPrimarySurface> current;
    std::weak_ptr<RasterSurface> raster;
    std::uint32_t raster_share{};
};
KmtPrimaryBinding& kmt_primary_binding(std::shared_ptr<ProcessState>&);
}
