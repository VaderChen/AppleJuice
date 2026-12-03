#pragma once
// 虛擬顯示器的 Windows 邏輯座標採原始比例。SHCore 與 USER32 的宿主、客體入口共用此值。
#define X64ARM_DESKTOP_SCALE_PERCENT 100
#define X64ARM_DESKTOP_DPI (96*X64ARM_DESKTOP_SCALE_PERCENT/100)
