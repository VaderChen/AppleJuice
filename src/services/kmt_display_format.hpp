#pragma once

#include "x64arm/windows_gui.hpp"

namespace x64arm {
// 保留建立時的 VidPn 私有格式標記。同一配置的所有 handle 會共用 backing 與標記。
struct KmtDisplayBacking {
    std::uint32_t private_format{};
    void operator()(GuiState::KmtBacking*)const;
};
}
