#pragma once
#include "mf_asf_demux.hpp"
#include "mf_mp4_demux.hpp"
#include <array>
#include <string_view>

namespace x64arm::mf {
inline constexpr std::u16string_view file_url_prefix = u"file://";
inline constexpr std::u16string_view file_scheme = file_url_prefix.substr(0, file_url_prefix.find(u':') + 1);

enum class SourceContainer { Wave, Mp4, Asf };
struct SourceFormat {
    SourceContainer container;
    std::array<std::u16string_view, 4> mime_types;
};

// 這些名稱屬於引擎內建的來源解析器。容器內的個別編碼仍由實際解碼器決定。
inline constexpr SourceFormat wave_source_format{SourceContainer::Wave, {u"audio/wav", u"audio/wave", u"audio/x-wav"}};
inline constexpr SourceFormat mp4_source_format{SourceContainer::Mp4, {u"audio/mp4", u"video/mp4"}};
inline constexpr SourceFormat asf_source_format{SourceContainer::Asf, {u"video/x-ms-asf", u"audio/x-ms-wma", u"video/x-ms-wmv"}};
inline constexpr std::array source_formats{wave_source_format, mp4_source_format, asf_source_format};

inline SourceContainer source_container(std::span<const std::uint8_t, 16> header) {
    if (asf_signature(header)) return asf_source_format.container;
    if (mp4_signature(header.first<8>())) return mp4_source_format.container;
    return wave_source_format.container; // 由 RIFF 剖析器確認是否為受支援的 WAVE。
}
}
