#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::detail {
// 跨程序共享的轉譯結果以階段、程式及選用的變體資料為鍵。每個客體程式
//（X64ARM_APPLICATION_CACHE_KEY）兩個槽，以建置時的轉譯來源、格式與相依版本辨識。
// 獨立建置未指定轉譯版本時退回 LC_UUID。記錄只追加，發布後不可變，讀取核對完整鍵與校驗和。
// 預設開啟，X64ARM_SHADER_MEMORY_CACHE=0 關閉（同成品對照）。2026-10-30 電馭判客 720p 同成品交錯各 3 輪：
// 1% low 16.9／15.7／16.9 對關閉 11.4／15.1／11.7，平均 44.94 對 44.29，Benchmark 提早約 8 秒開始；
// 2,160 個實際 DXIL 著色器的 MSL 與未快取逐檔相同。
// X64ARM_SHADER_MEMORY_CACHE_MB 設定區段容量（16～2048，預設 256），只有實際寫入的頁面占用記憶體。
using ShaderCacheKey=std::array<std::uint8_t,32>;
bool shader_memory_cache_enabled() noexcept;
ShaderCacheKey shader_cache_key(std::uint32_t stage,std::span<const std::uint8_t> bytecode,
                                std::span<const std::byte> variant={}) noexcept;
std::optional<std::vector<std::uint8_t>> shader_memory_cache_find(const ShaderCacheKey& key);
// 只查索引，不解壓；記錄只追加，回傳真之後不會消失。
bool shader_memory_cache_contains(const ShaderCacheKey& key) noexcept;
void shader_memory_cache_store(const ShaderCacheKey& key,std::span<const std::uint8_t> payload) noexcept;
// 共享記錄內的一段文字。記錄發布後不可變、映射保留到程序結束，持有位置就能重讀，程序內不必再留一份副本。
struct SharedShaderText {
    std::uint64_t record{};std::uint32_t offset{},size{};
    explicit operator bool() const noexcept {return size!=0;}
};
// 鍵的記錄含有完全相同的文字時回傳位置，否則回傳空值（呼叫端自行保存）。
SharedShaderText shader_memory_cache_share(const ShaderCacheKey& key,std::string_view text) noexcept;
// 讀回時重新核對校驗和；內容損毀時拋出 std::runtime_error。
std::string shader_memory_cache_text(const SharedShaderText& text);
// 只記錄已發布的轉譯結果。跨程序提示為一次性，完全不影響一般快取命中與否。
using ShaderWarmHints=std::array<std::optional<ShaderCacheKey>,8>;
void shader_memory_cache_hint(const ShaderCacheKey& key) noexcept;
ShaderWarmHints shader_memory_cache_take_hints() noexcept;
}
