#pragma once
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>

namespace x64arm::detail {
// 具名核心物件在 session 目錄中的檔名：前綴＋名稱的兩個 64 位元 FNV-1a 變體（各 16 位十六進位）。
// 這是跨程序的命名契約（不同版本的引擎在同一 session 互相開啟物件），演算法、常數與輸出格式不可更動。
// 事件、號誌、互斥鎖、Job 與 Section 共用 "section-" 前綴（Windows 的具名物件共用同一個命名空間）；物件命名空間項目用 "object-ns-"。
inline std::string named_object_file_name(std::string_view prefix,std::u16string_view name){
    std::uint64_t a=14695981039346656037ULL,b=0x84222325cbf29ce4ULL;
    for(auto c:name){a=(a^c)*1099511628211ULL;b=(b^(c+1U))*0x100000001b3ULL;}
    std::ostringstream out;out<<prefix<<std::hex<<std::setw(16)<<std::setfill('0')<<a<<std::setw(16)<<b;return out.str();
}
}
