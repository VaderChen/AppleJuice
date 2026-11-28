#pragma once
#include "crt_lowio_text.hpp"
#include "windows_locale_data.hpp"

namespace x64arm {
// ANSI 文字 FILE 依 locale 編碼，其餘 FILE 以 UTF-16LE 交給 lowio。
inline std::optional<std::vector<std::uint8_t>> crt_wide_stream_bytes(
        std::u16string_view text,std::optional<std::uint32_t> codepage){
    if(codepage)return windows_crt_encode(text,*codepage);
    std::vector<std::uint8_t> bytes;
    bytes.reserve(text.size()*2);
    for(const auto c:text)crt_lowio::append_unit(bytes,c);
    return bytes;
}
}
