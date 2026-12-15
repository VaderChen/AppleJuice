#pragma once
#include <cstdint>
#include <string>

namespace x64arm {
// 位元組大小文字（shlwapi StrFormatByteSize* 與屬性系統 numberFormat="ByteSize" 共用）：
// 小於 1024 為「N bytes」，其餘取三位有效數字並加 KB／MB／GB…；truncate 為截斷，否則四捨五入到顯示位數。
std::u16string byte_size_text(std::uint64_t size,bool truncate);
// 以 KB 表示（StrFormatKBSize*、numberFormat="KBSize" 與 PDFF_ALWAYSKB 共用）：向上取整、千分位逗號、加「 KB」。
std::u16string kilobyte_size_text(std::uint64_t size);
}
