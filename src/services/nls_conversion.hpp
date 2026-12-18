#pragma once
// WideCharToMultiByte／MultiByteToWideChar 的檢查與換算：協調者（windows_compatibility.cpp）與 worker 本地路徑
//（windows_parallel_services.cpp）共用同一份語義，worker 只在沒有錯誤、緩衝足夠且輸出可直接寫入時採用結果。
#include <cstddef>
#include <cstdint>
#include <vector>
#include "x64arm/memory.hpp"

namespace x64arm::detail {
struct NlsConversion {
    // 非零時為要設的 LastError（87、1004、1113、50），沒有其他結果；ERROR_INSUFFICIENT_BUFFER（122）由呼叫端依 capacity 判斷。
    std::uint32_t error{};
    // 完整結果：WideCharToMultiByte 為位元組，MultiByteToWideChar 為 UTF-16LE（required 個字元×2 位元組）。
    std::vector<std::uint8_t> output;
    std::size_t required{};
    // WideCharToMultiByte 是否用到預設字元（lpUsedDefaultChar 的值）。
    bool used_default{};
};
// 只讀客體記憶體（來源字串與 lpDefaultChar），不寫輸出、不設 LastError。來源讀取故障照常丟出 MemoryFault，
// 長度超過上限丟出 HostCallFault（與原協調者流程相同）。default_char 與 used_default_pointer（lpDefaultChar／lpUsedDefaultChar）
// 只用於 WideCharToMultiByte；後者只核對是否提供，寫回由呼叫端負責。
NlsConversion convert_nls_string(GuestMemory& memory,bool wide,std::uint32_t codepage,std::uint32_t flags,std::uint64_t source,
                                 std::int32_t count,std::uint64_t destination,std::int32_t capacity,std::uint64_t default_char,
                                 std::uint64_t used_default_pointer);
}
