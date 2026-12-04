#pragma once
#include "mf_asf_demux.hpp"
#include "mf_mp4_demux.hpp"
#include "mf_mp3_demux.hpp"
#include "mf_source_plugin_abi.h"
#include <array>
#include <string_view>

namespace x64arm::mf {
inline constexpr std::u16string_view file_url_prefix = u"file://";
inline constexpr std::u16string_view file_scheme = file_url_prefix.substr(0, file_url_prefix.find(u':') + 1);

enum class SourceContainer {
    Any = MF_PLUGIN_CONTAINER_ANY, Wave = MF_PLUGIN_CONTAINER_WAVE, Mp4 = MF_PLUGIN_CONTAINER_MP4,
    Asf = MF_PLUGIN_CONTAINER_ASF, Mp3 = MF_PLUGIN_CONTAINER_MP3
};

enum class Transport { File, Http, Https, Other };

inline Transport source_transport(std::u16string_view url) {
    const auto prefix = [&](std::u16string_view scheme) {
        if (url.size() < scheme.size()) return false;
        return std::equal(scheme.begin(), scheme.end(), url.begin(), [](char16_t expected, char16_t actual) {
            if (actual >= u'A' && actual <= u'Z') actual = static_cast<char16_t>(actual + 32);
            return expected == actual;
        });
    };
    if (prefix(u"http://")) return Transport::Http;
    if (prefix(u"https://")) return Transport::Https;
    if (prefix(u"file:") || url.find(u"://") == url.npos) return Transport::File;
    return Transport::Other;
}

inline bool network_transport(Transport kind) {
    return kind == Transport::Http || kind == Transport::Https;
}

inline bool plugin_transport(std::uint32_t mode, Transport kind) {
    switch (mode) {
    case MF_PLUGIN_SCHEME_FILE: return kind == Transport::File;
    case MF_PLUGIN_SCHEME_HTTP: return kind == Transport::Http;
    case MF_PLUGIN_SCHEME_HTTPS: return kind == Transport::Https;
    case MF_PLUGIN_SCHEME_NETWORK: return kind == Transport::Http || kind == Transport::Https;
    case MF_PLUGIN_SCHEME_URLMON: return kind == Transport::File || network_transport(kind);
    default: return false;
    }
}
struct SourceFormat {
    SourceContainer container;
    std::array<std::u16string_view, 4> mime_types;
};

// 這些名稱屬於引擎內建的來源解析器。容器內的個別編碼仍由實際解碼器決定。
inline constexpr SourceFormat wave_source_format{SourceContainer::Wave, {u"audio/wav", u"audio/wave", u"audio/x-wav"}};
inline constexpr SourceFormat mp4_source_format{SourceContainer::Mp4, {u"audio/mp4", u"video/mp4"}};
inline constexpr SourceFormat asf_source_format{SourceContainer::Asf, {u"video/x-ms-asf", u"audio/x-ms-wma", u"video/x-ms-wmv"}};
inline constexpr SourceFormat mp3_source_format{SourceContainer::Mp3, {u"audio/mpeg", u"audio/mp3"}};
inline constexpr std::array source_formats{wave_source_format, mp4_source_format, asf_source_format, mp3_source_format};

inline SourceContainer source_container(std::span<const std::uint8_t, 16> header) {
    if (asf_signature(header)) return asf_source_format.container;
    if (mp4_signature(header.first<8>())) return mp4_source_format.container;
    if (mp3_signature(header)) return mp3_source_format.container;
    return wave_source_format.container; // 由 RIFF 剖析器確認是否為受支援的 WAVE。
}
}
