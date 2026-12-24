#pragma once
#include "x64arm/shared_window.hpp"
#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <tuple>

namespace x64arm {

// 每次輪詢都重新計算實際狀態（包括祖先可見度、位置、作用中視窗和工作物件）。
// 只在狀態改變時產生跨程序槽位，不把固定長度字串的保留空間放進本機快取。
struct WindowPublicationFields {
    std::uint64_t handle{}, thread{}, parent{}, owner{}, instance{}, id{}, desktop{}, job{};
    std::uint32_t process{}, width{}, height{}, outer_width{}, outer_height{}, style{}, ex_style{},
        visible{}, enabled{}, show{};
    std::int32_t x{}, y{}, client_x{}, client_y{};
    std::uint32_t class_atom{}, active{}, shell_desktop{}, display_affinity{};
    bool operator==(const WindowPublicationFields&) const = default;
};

// 只存來源字串的檢視，生命週期限於這次查詢或發布。
struct WindowPublicationView : WindowPublicationFields {
    std::u16string_view class_name, title;

    void names(std::u16string_view name, std::u16string_view caption) {
        class_name = name.substr(0, std::tuple_size_v<decltype(SharedWindowInfo::class_name)> - 1);
        title = caption.substr(0, std::tuple_size_v<decltype(SharedWindowInfo::title)> - 1);
    }

    SharedWindowInfo snapshot() const {
        SharedWindowInfo info{
            .handle=handle, .thread=thread, .parent=parent, .owner=owner, .instance=instance,
            .id=id, .desktop=desktop, .job=job, .process=process, .width=width, .height=height,
            .outer_width=outer_width, .outer_height=outer_height, .style=style, .ex_style=ex_style,
            .visible=visible, .enabled=enabled, .show=show, .x=x, .y=y, .client_x=client_x,
            .client_y=client_y, .class_atom=class_atom, .active=active, .shell_desktop=shell_desktop,
            .display_affinity=display_affinity
        };
        std::copy(class_name.begin(), class_name.end(), info.class_name.begin());
        std::copy(title.begin(), title.end(), info.title.begin());
        return info;
    }
};

// 記住已送出的 UTF-16 內容。超出共用槽位的完整標題、基底類別仍依原規則獨立發布。
struct WindowPublicationCache {
    WindowPublicationFields fields;
    std::u16string class_name, title;

    explicit WindowPublicationCache(const WindowPublicationView& view)
        : fields(view), class_name(view.class_name), title(view.title) {}

    bool matches(const WindowPublicationView& view) const {
        return fields==view && class_name==view.class_name && title==view.title;
    }
    void update(const WindowPublicationView& view) {
        // 視窗移動或重設尺寸不需要反覆配置字串。先取得空間才更新舊值。
        class_name.reserve(view.class_name.size());
        title.reserve(view.title.size());
        if (class_name!=view.class_name) class_name.assign(view.class_name);
        if (title!=view.title) title.assign(view.title);
        fields=view;
    }
};

} // namespace x64arm
