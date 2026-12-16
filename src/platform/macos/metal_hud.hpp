#pragma once
#import <QuartzCore/CAMetalLayer.h>

namespace x64arm {
// 登記會送上螢幕的 Metal 圖層：Launcher 切換「效能統計」時，執行中的程式立即開關 Metal 效能 HUD。
// 啟動時的初始狀態仍由 X64ARM_METAL_HUD 決定（main 在建立任何 Metal 物件前設定），這裡只處理之後的變更。
void metal_hud_register(CAMetalLayer* layer);
}
