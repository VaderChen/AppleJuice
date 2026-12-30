#pragma once
#include "x64arm/windows_runtime.hpp"
#include <bit>
#include <span>
#include <string_view>

namespace x64arm::detail {
// 由提供者宣告模組內的唯讀資料容量；PE 檔案、映像大小與實際映射共用此配置。
// 介面表屬於提供者映像，不借用程序 heap 或以擴大模組查詢範圍涵蓋外部配置。
inline constexpr std::size_t builtin_module_data_capacity(std::string_view module) noexcept {
    // WORD 偏移最多可索引 65536 個 WORD；固定模組配置保留上限，PE 實際只映射使用的頁數。
    if(module=="ntoskrnl.exe")return 65536U*sizeof(std::uint16_t);
    if(module=="icu.dll")return 65536U; // ICU 的唯讀字元屬性及書寫系統名稱。
    if(module=="uxtheme.dll")return 92U*1024U;
    if(module=="dxva2.dll")return 4096U; // DXVA-HD 的客體 COM 介面表。
    return module=="d3d12.dll" || module=="dxgi.dll"?16384U:0U;
}
// COM 介面方法的公開入口：虛擬表指向所屬 DLL 程式區段內的一小段客體程式（可搬移的無作用指令＋經資料槽的尾跳躍），
// 與匯出函式的入口相同，一般的函式攔截（遊戲內覆蓋層、錄影與疊圖工具）可以辨識模組並改寫開頭；每個方法各有入口，
// 攔截其中一個不影響共用同一段客體常式的其他介面。程式內容固定，實際目標在建立虛擬表時才寫入對應的資料槽。
inline constexpr std::size_t builtin_method_slot_bytes=16,builtin_method_cell_bytes=8;
inline constexpr std::size_t builtin_method_slots(std::string_view module) noexcept {
    if(module=="dxgi.dll")return 512U;
    return module=="d3d11.dll" || module=="d3d12.dll" || module=="d3d9.dll" || module=="d3d8.dll"?256U:0U;
}
inline constexpr std::size_t builtin_method_code_size(std::string_view module) noexcept {
    return (builtin_method_slots(module)*builtin_method_slot_bytes+4095U)&~std::size_t{4095U};
}
inline constexpr std::size_t builtin_method_cells_size(std::string_view module) noexcept {
    return (builtin_method_slots(module)*builtin_method_cell_bytes+4095U)&~std::size_t{4095U};
}
// 只在協調者、客體 worker 已停止時初始化未發布的資料；發布後維持唯讀。
// 呼叫端共用自己的介面表快取，避免重複配置；此處不改寫已發布資料。
inline std::uint64_t initialize_builtin_module_data(GuestMemory& memory,RuntimeImage& image,
        std::span<const std::uint8_t> bytes,std::size_t alignment=8){
    if(!image.provider_data_size || !std::has_single_bit(alignment) || alignment>16)throw std::invalid_argument("內建模組唯讀資料配置無效");
    const auto begin=(std::size_t{image.provider_data_used}+alignment-1)&~(alignment-1);
    if(begin>image.provider_data_size || bytes.size()>image.provider_data_size-begin)throw std::bad_alloc();
    const auto address=image.base+image.provider_data_rva+begin;
    memory.initialize_readonly(GuestAddress{address},bytes);
    image.provider_data_used=static_cast<std::uint32_t>(begin+bytes.size());return address;
}
// 依序取用尚未發布的方法入口並寫入目標，回傳第一個入口的位址；剩餘數量不足時回傳 0，呼叫端維持原本的目標。
inline std::uint64_t initialize_builtin_method_entries(GuestMemory& memory,RuntimeImage& image,std::span<const std::uint64_t> targets){
    if(targets.empty() || targets.size()>image.method_slots-std::size_t{image.method_slots_used})return 0;
    std::vector<std::uint8_t> cells(targets.size()*builtin_method_cell_bytes);
    for(std::size_t i=0;i<targets.size();++i)for(unsigned byte=0;byte<8;++byte)
        cells[i*builtin_method_cell_bytes+byte]=static_cast<std::uint8_t>(targets[i]>>(byte*8));
    const auto first=std::uint64_t{image.method_slots_used};
    memory.initialize_readonly(GuestAddress{image.base+image.method_cells_rva+first*builtin_method_cell_bytes},cells);
    image.method_slots_used+=static_cast<std::uint32_t>(targets.size());
    return image.base+image.method_code_rva+first*builtin_method_slot_bytes;
}
}
