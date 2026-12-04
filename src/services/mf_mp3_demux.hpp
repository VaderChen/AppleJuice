#pragma once

#include "mf_mp4_demux.hpp"
#include <array>
#include <optional>

namespace x64arm::mf {

struct Mp3Frame {
    std::uint32_t size{}, rate{}, samples{}, channels{}, side_information{};
    bool mpeg1{};
};

inline std::optional<Mp3Frame> mp3_frame(std::span<const std::uint8_t, 4> bytes) {
    const auto header = (std::uint32_t{bytes[0]} << 24) | (std::uint32_t{bytes[1]} << 16) |
                        (std::uint32_t{bytes[2]} << 8) | bytes[3];
    const auto version = (header >> 19) & 3U;
    const auto rate_index = (header >> 10) & 3U;
    const auto bitrate_index = (header >> 12) & 15U;
    if ((header & 0xffe00000U) != 0xffe00000U || version == 1 || (header >> 17 & 3U) != 1 ||
        rate_index == 3 || bitrate_index == 0 || bitrate_index == 15)
        return {};
    constexpr std::array rates{44100U, 48000U, 32000U};
    constexpr std::array mpeg1{0U,32U,40U,48U,56U,64U,80U,96U,112U,128U,160U,192U,224U,256U,320U};
    constexpr std::array mpeg2{0U,8U,16U,24U,32U,40U,48U,56U,64U,80U,96U,112U,128U,144U,160U};
    const bool large = version == 3;
    const auto rate = rates[rate_index] / (large ? 1U : version == 2 ? 2U : 4U);
    const auto samples = large ? 1152U : 576U;
    const auto bitrate = (large ? mpeg1 : mpeg2)[bitrate_index] * 1000U;
    const auto channels = (header >> 6 & 3U) == 3 ? 1U : 2U;
    const auto bytes_before_side_information = (header & 0x10000U) ? 4U : 6U;
    const auto size = ((samples / 8) * bitrate) / rate + (header >> 9 & 1U);
    const auto side_information_size = large ? (channels == 1 ? 17U : 32U) : (channels == 1 ? 9U : 17U);
    if (size < bytes_before_side_information + side_information_size) return {};
    return Mp3Frame{size, rate, samples, channels, bytes_before_side_information, large};
}

inline bool id3_signature(std::span<const std::uint8_t> bytes) {
    return bytes.size() >= 3 && bytes[0] == 'I' && bytes[1] == 'D' && bytes[2] == '3';
}

inline bool mp3_signature(std::span<const std::uint8_t, 16> bytes) {
    return id3_signature(bytes) || mp3_frame(bytes.first<4>()).has_value();
}

// 依實際 frame header 建立取樣索引。時間由累計樣本數換算，避免長檔因每幀取整誤差逐漸偏移。
template<class Read>
service_callback::Task<std::shared_ptr<const Mp4Movie>> read_mp3_movie_async(std::uint64_t size, Read read) {
    using mp4_detail::bad;
    if (size < 4) bad("MP3 沒有完整的標頭");
    std::array<std::uint8_t, 10> head{};
    co_await read(0, std::span(head).first(static_cast<std::size_t>(std::min<std::uint64_t>(size, head.size()))));
    std::uint64_t first = 0, end = size;
    if (id3_signature(head)) {
        if (size < head.size() || head[3] < 2 || head[3] > 4) bad("MP3 ID3v2 版本無效");
        std::uint32_t tag_size = 0;
        for (std::size_t i = 6; i < head.size(); ++i) {
            if (head[i] & 0x80) bad("MP3 ID3v2 長度無效");
            tag_size = (tag_size << 7) | head[i];
        }
        first = 10ULL + tag_size + ((head[3] == 4 && (head[5] & 0x10U)) ? 10U : 0U);
        if (first > end) bad("MP3 ID3v2 超出串流");
    }
    if (end - first >= 128) {
        std::array<std::uint8_t, 3> tag{};
        co_await read(end - 128, std::span(tag));
        if (tag == std::array<std::uint8_t, 3>{'T', 'A', 'G'}) end -= 128;
    }
    if (end - first >= 32) {
        std::array<std::uint8_t, 32> tag{};
        co_await read(end - tag.size(), std::span(tag));
        constexpr std::array<std::uint8_t, 8> ape{'A','P','E','T','A','G','E','X'};
        if (std::equal(ape.begin(), ape.end(), tag.begin())) {
            const auto version = mp4_detail::be(std::array{tag[11],tag[10],tag[9],tag[8]}, 0, 4);
            const auto length = mp4_detail::be(std::array{tag[15],tag[14],tag[13],tag[12]}, 0, 4);
            const auto flags = mp4_detail::be(std::array{tag[23],tag[22],tag[21],tag[20]}, 0, 4);
            const std::uint64_t total = std::uint64_t{length} + ((flags & 0x80000000U) ? 32U : 0U);
            if ((version != 1000 && version != 2000) || length < 32 || total > end - first)
                bad("MP3 APE 標籤大小無效");
            end -= total;
        }
    }

    auto movie = std::make_shared<Mp4Movie>();
    movie->file_size = size;
    Mp4Track track;
    track.id = 1;
    track.codec = fourcc('m','p','4','a');
    track.object_type = 0x6b;
    track.audio = true;
    track.bits = 16;
    std::vector<std::uint8_t> window(65536);
    std::uint64_t window_base = first;
    std::size_t available = 0;
    std::uint64_t accumulated = 0;
    for (auto offset = first; offset < end;) {
        if (end - offset < 4) bad("MP3 尾端標頭截斷");
        if (offset - window_base + 8 > available) {
            window_base = offset;
            available = static_cast<std::size_t>(std::min<std::uint64_t>(end - offset, window.size()));
            co_await read(offset, std::span(window).first(available));
        }
        const auto start = static_cast<std::size_t>(offset - window_base);
        const auto bytes = std::span<const std::uint8_t>(window).subspan(start, available - start);
        const auto frame = mp3_frame(bytes.first<4>());
        if (!frame || frame->size > end - offset) bad("MP3 音訊框截斷或無效");
        if (!track.sample_rate) {
            track.sample_rate = frame->rate;
            track.timescale = frame->rate;
            track.channels = frame->channels;
        } else if (track.sample_rate != frame->rate || track.channels != frame->channels) {
            bad("MP3 串流中途改變取樣率或聲道");
        }
        if (track.samples.size() >= 20000000) bad("MP3 音訊框過多");
        const auto time = static_cast<std::int64_t>(accumulated * 10000000ULL / track.sample_rate);
        accumulated += frame->samples;
        const auto next = static_cast<std::int64_t>(accumulated * 10000000ULL / track.sample_rate);
        const auto side = frame->side_information;
        const bool independent = !bytes[side] && (!frame->mpeg1 || !(bytes[side + 1] & 0x80U));
        track.samples.push_back({offset, frame->size, static_cast<std::uint32_t>(next - time), time, independent});
        track.presentation.push_back(time);
        track.total_bytes += frame->size;
        track.duration = next;
        offset += frame->size;
    }
    if (track.samples.empty()) bad("MP3 沒有音訊框");
    movie->duration = track.duration;
    movie->tracks.push_back(std::move(track));
    co_return movie;
}

template<class Read>
std::shared_ptr<const Mp4Movie> read_mp3_movie(std::uint64_t size, Read read) {
    auto task = read_mp3_movie_async(size, [&](std::uint64_t offset, std::span<std::uint8_t> bytes) {
        read(offset, bytes);
        return Mp4ReadReady{};
    });
    task.address().resume();
    return task.take();
}
}
