#pragma once
#include "x64arm/shared_window.hpp"
#include "x64arm/windows_gui.hpp"
#include <chrono>

namespace x64arm {
struct ProcessState;
struct DwmThumbnail {
    std::uint64_t destination{}, source{};
    std::optional<GuiRect> destination_rect, source_rect;
    unsigned char opacity{255};
    bool visible{}, client_only{};
};
struct DwmIconicThumbnail {
    bool forced{}, supplied{}, frame{}, dock_visible{}, disallow_peek{};
    std::uint32_t requested_width{}, requested_height{};
    std::optional<GuiBitmap> image;

    void invalidate() {
        image.reset();
        frame=false;
        requested_width=requested_height=0;
    }
    bool use_for_window(bool minimized,bool visible) const {
        return supplied && (forced || minimized || !visible);
    }
    std::uint32_t request(std::uint32_t width,std::uint32_t height) {
        if(!supplied || image || requested_width || !width || !height)return 0;
        requested_width=std::min(width,65535U);
        requested_height=std::min(height,65535U);
        return (requested_width<<16)|requested_height;
    }
    bool set_bitmap(const GuiBitmap& source,std::uint32_t flags) {
        if(!supplied || flags>1 || source.bits_per_pixel!=32 || !source.width || !source.height ||
           (requested_width && (source.width>requested_width || source.height>requested_height)) ||
           source.pixels.size()!=std::uint64_t{source.width}*source.height)return false;
        image=GuiBitmap{source.width,source.height,source.pixels};
        frame=flags==1;
        return true;
    }
};
struct DwmThumbnails {
    std::map<std::uint64_t, DwmThumbnail> entries;
    std::map<std::uint64_t,DwmIconicThumbnail> iconic;
    std::chrono::steady_clock::time_point last_refresh{};
    std::uint64_t preview_thumbnail{};
    bool preview_requested{};
};

inline bool dwm_valid_preview_bitmap(const GuiBitmap& bitmap, std::uint32_t width, std::uint32_t height) {
    return bitmap.bits_per_pixel==32 && bitmap.width && bitmap.height &&
        bitmap.width<=width && bitmap.height<=height &&
        bitmap.pixels.size()==std::uint64_t{bitmap.width}*bitmap.height;
}
// 程序結束時一併釋放註冊；客體控制代碼不跨程序共用。
DwmThumbnails* dwm_thumbnails(std::shared_ptr<ProcessState>&, bool create = false);

enum class DwmThumbnailSource { Local, RemoteWindow, RemoteClient, Desktop, Iconic, IconicFramed };
using DwmPixelRequest = std::function<std::uint32_t(std::uint64_t, std::array<std::uint64_t, 5>&, int)>;
std::optional<GuiBitmap> read_dwm_window_image(const SharedWindowInfo&, std::uint64_t, const DwmPixelRequest&,
                                              std::uint32_t, std::uint32_t, DwmThumbnailSource&);

class DwmThumbnailPresenter {
public:
    virtual ~DwmThumbnailPresenter() = default;
    virtual std::optional<GuiBitmap> capture_thumbnail_window(std::uint64_t) = 0;
    virtual void set_dock_thumbnail(std::uint64_t,const GuiBitmap*,bool frame) = 0;
    virtual void hide_thumbnail(std::uint64_t id) = 0;
    virtual void present_thumbnail(std::uint64_t id, const DwmThumbnail&, const SharedWindowInfo&,
                                   DwmThumbnailSource, bool desktop_destination, const GuiBitmap* pixels) = 0;
    virtual std::uint64_t hovered_thumbnail() const = 0;
    virtual void hide_live_preview() = 0;
    virtual void present_live_preview(std::uint64_t id, std::uint64_t source, const GuiBitmap&,
                                      std::optional<std::array<std::int32_t,2>> client_offset, bool frame) = 0;
};
}
