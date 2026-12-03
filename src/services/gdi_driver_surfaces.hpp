#pragma once

#include "x64arm/windows_region.hpp"
#include <cstdint>
#include <map>
#include <memory>
#include <optional>

namespace x64arm {
struct ProcessState;
enum class GdiDriverPaletteMode : std::uint32_t { indexed=1,bitfields=2,rgb=4,bgr=8,cmyk=16 };

struct GdiDriverSurfaces {
    struct Bitmap {
        std::uint32_t format{}, flags{}, locks{};
        std::uint64_t user_object{}, generation{};
    };
    struct Clip {
        std::uint64_t generation{};
        std::optional<GuiRect> pending;
        bool started{};
    };
    struct Path {
        struct ClipLine {
            GuiRect endpoints{};
            std::uint32_t style{};
            std::uint32_t count{};
            std::array<std::int32_t,2> run{};
        };
        std::uint64_t generation{};
        GuiRect fixed_bounds{};
        bool pending{true};
        std::vector<ClipLine> clip_lines;
        std::size_t next_clip_line{};
    };
    struct Palette {
        GdiDriverPaletteMode mode{};
        std::array<std::uint32_t,4> masks{};
    };
    std::map<std::uint64_t, Bitmap> bitmaps;
    std::map<std::uint64_t, std::uint64_t> locked;
    std::map<std::uint64_t, Clip> clips;
    std::map<std::uint64_t, Path> paths;
    std::map<std::uint64_t, Palette> palettes;
};

GdiDriverSurfaces* gdi_driver_surfaces(std::shared_ptr<ProcessState>&, bool create = false);
}
