#pragma once
#include <cstdint>

namespace x64arm {
inline constexpr std::uint8_t gui_quit_priority=4; // 每條執行緒最多一筆由 PostQuitMessage 產生的 WM_QUIT。
inline unsigned gui_retrieval_priority(std::uint8_t priority){
    if(priority==gui_quit_priority)return 1;
    return priority?1U+priority:0U;
}
inline constexpr std::uint32_t gui_show_window_message=0x80000002U; // 內部顯示視窗訊息
inline constexpr std::uint32_t gui_destroy_child_message=0x81000003U;
// 僅引擎間傳送，讓目標程序核對私有的快顯視窗恢復狀態。
inline constexpr std::uint32_t gui_owned_popup_request=0x81000001U;
inline constexpr std::uint32_t gui_move_minimized_window=0x81000002U;
// 其他程序要求把本程序的視窗改掛到指定父視窗下（跨程序 SetParent）；wparam 為新的父視窗。
inline constexpr std::uint32_t gui_set_parent_message=0x81000004U;
inline bool gui_pointer_message(std::uint32_t message,std::uint64_t wparam) {
    // WM_USER 以下的系統訊息與標準控制項訊息由 Windows 定義指標生命週期。
    // 判斷訊息契約，不把碰巧落在客體位址範圍的整數當成指標。
    if(message==0x219)return (wparam&0x8000)!=0; // WM_DEVICECHANGE
    if(message==0x218)return wparam==0x8013; // PBT_POWERSETTINGCHANGE
    switch(message){
        case 1:case 12:case 13:case 0x1a:case 0x1b: // CREATE／文字／設定
        case 0x24:case 0x2b:case 0x2c:case 0x2d:case 0x39: // owner draw
        case 0x46:case 0x47:case 0x4a:case 0x4e:case 0x53:case 0x7c:case 0x7d:
        case 0x81:case 0x83:case 0x87: // nonclient／MSG
        case 0xb0:case 0xb2:case 0xb3:case 0xb4:case 0xc2:case 0xc4:case 0xcb: // Edit
        case 0xe3:case 0xe9:case 0xea:case 0xeb: // Scrollbar
        case 0x140:case 0x143:case 0x145:case 0x148:case 0x14a:case 0x14c:case 0x14d:case 0x152:case 0x158:case 0x164: // ComboBox
        case 0x180:case 0x181:case 0x189:case 0x18c:case 0x18d:case 0x18f:case 0x191:case 0x192:case 0x196:case 0x198:case 0x1a2: // ListBox
        case 0x213:case 0x214:case 0x216:case 0x220:case 0x229:
        case 0x22a:case 0x22b:case 0x22c:case 0x22d:case 0x22e:
        case 0x2e0:case 0x2e4:case 0x30c:case 0x33f:return true;
        default:return false;
    }
}
}
