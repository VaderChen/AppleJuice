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
struct DwmThumbnails {
    std::map<std::uint64_t, DwmThumbnail> entries;
    std::chrono::steady_clock::time_point last_refresh{};
};
// 程序結束時一併釋放註冊；客體控制代碼不跨程序共用。
DwmThumbnails* dwm_thumbnails(std::shared_ptr<ProcessState>&, bool create = false);

enum class DwmThumbnailSource { Local, RemoteWindow, RemoteClient, Desktop };
using DwmPixelRequest = std::function<std::uint32_t(std::uint64_t, std::array<std::uint64_t, 5>&, int)>;
std::optional<GuiBitmap> read_dwm_window_image(const SharedWindowInfo&, std::uint64_t, const DwmPixelRequest&);

class DwmThumbnailPresenter {
public:
    virtual ~DwmThumbnailPresenter() = default;
    virtual std::optional<GuiBitmap> capture_thumbnail_window(std::uint64_t) = 0;
    virtual void hide_thumbnail(std::uint64_t id) = 0;
    virtual void present_thumbnail(std::uint64_t id, const DwmThumbnail&, const SharedWindowInfo&,
                                   DwmThumbnailSource, bool desktop_destination, const GuiBitmap* pixels) = 0;
};
}
