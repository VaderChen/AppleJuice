#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace x64arm::mp4 {
// 容器只處理 ISO BMFF 結構。編碼、I/O 和客體 ABI 使用各自的共用流程。
constexpr std::uint32_t timescale = 10000000;

struct Sample {
    std::uint64_t offset{};
    std::uint32_t size{}, duration{};
    std::int64_t pts{}, dts{};
    bool key{};
};

struct Boxes {
    std::vector<std::uint8_t> bytes;
    void number(std::uint64_t value, unsigned width = 4) {
        for (unsigned i = width; i; --i) bytes.push_back(static_cast<std::uint8_t>(value >> (8 * (i - 1))));
    }
    void zeros(std::size_t count) { bytes.insert(bytes.end(), count, 0); }
    void text(std::string_view value) { bytes.insert(bytes.end(), value.begin(), value.end()); }
    void append(std::span<const std::uint8_t> value) { bytes.insert(bytes.end(), value.begin(), value.end()); }
    void patch(std::size_t at, std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) bytes[at + i] = static_cast<std::uint8_t>(value >> (24 - 8 * i));
    }
    std::size_t begin(std::string_view type) {
        const auto at = bytes.size();
        number(0);
        text(type);
        return at;
    }
    void end(std::size_t at) {
        const auto size = bytes.size() - at;
        if (size > UINT32_MAX) throw std::invalid_argument("MP4 metadata 過大");
        patch(at, static_cast<std::uint32_t>(size));
    }
    void matrix() {
        for (const auto value : std::array<std::uint32_t, 9>{0x10000,0,0,0,0x10000,0,0,0,0x40000000}) number(value);
    }
};

enum class Format { Mp4, Fragmented, ThreeGp };

inline Boxes file_type(Format format) {
    Boxes b;
    const auto box = b.begin("ftyp");
    if (format == Format::ThreeGp) {
        b.text("3gp6");
        b.number(0);
        b.text("3gp6isom");
    } else if (format == Format::Fragmented) {
        b.text("iso6");
        b.number(1);
        b.text("iso6isommp41");
    } else {
        b.text("isom");
        b.number(512);
        b.text("isomiso2avc1mp41");
    }
    b.end(box);
    return b;
}

inline std::vector<std::uint8_t> header(Format format = Format::Mp4) {
    auto b = file_type(format);
    if (format != Format::Fragmented) {
        b.number(1);
        b.text("mdat");
        b.number(16, 8);
    }
    return b.bytes;
}

struct SampleDescription {
    // stsd 包含完整 box 標頭與一個取樣項。
    std::vector<std::uint8_t> stsd;
    std::uint32_t width{}, height{};
    bool video{};
    friend bool operator==(const SampleDescription&, const SampleDescription&) = default;
};

inline void start_entry(Boxes& b) {
    b.zeros(6);
    b.number(1, 2);
}

inline void video_entry(Boxes& b, unsigned width, unsigned height) {
    if (!width || !height || width > 65535 || height > 65535)
        throw std::invalid_argument("MP4 畫面尺寸無效");
    start_entry(b);
    b.zeros(16);
    b.number(width, 2);
    b.number(height, 2);
    b.number(0x480000);
    b.number(0x480000);
    b.number(0);
    b.number(1, 2);
    b.zeros(32);
    b.number(24, 2);
    b.number(0xffff, 2);
}

inline void audio_entry(Boxes& b, unsigned rate, unsigned channels) {
    if (!rate || !channels || channels > UINT16_MAX) throw std::invalid_argument("MP4 音訊取樣格式無效");
    start_entry(b);
    b.zeros(8);
    b.number(channels, 2);
    b.number(16, 2);
    b.zeros(4);
    b.number(rate <= UINT16_MAX ? rate << 16 : 0);
}

inline Boxes description_box() {
    Boxes b;
    b.begin("stsd");
    b.number(0);
    b.number(1);
    return b;
}

inline bool valid_avc_parameters(const std::vector<std::vector<std::uint8_t>>& parameters) {
    const auto sps = std::count_if(parameters.begin(), parameters.end(), [](const auto& nal) {
        return nal.size() >= 4 && (nal[0] & 31) == 7;
    });
    const auto pps = std::count_if(parameters.begin(), parameters.end(), [](const auto& nal) {
        return !nal.empty() && (nal[0] & 31) == 8;
    });
    return sps > 0 && sps <= 31 && pps > 0 && pps <= 255;
}

inline SampleDescription avc_description(unsigned width, unsigned height,
                                         const std::vector<std::vector<std::uint8_t>>& parameters,
                                         bool in_band = false) {
    if (!valid_avc_parameters(parameters)) throw std::invalid_argument("MP4 缺少有效的 AVC 參數集");
    std::vector<std::span<const std::uint8_t>> sps, pps;
    for (const auto& nal : parameters) {
        if (nal.empty() || nal.size() > 65535) throw std::invalid_argument("MP4 AVC 參數集無效");
        if ((nal[0] & 31) == 7) {
            if (nal.size() < 4) throw std::invalid_argument("MP4 SPS 截斷");
            sps.push_back(nal);
        } else if ((nal[0] & 31) == 8) {
            pps.push_back(nal);
        }
    }
    auto b = description_box();
    const auto avc = b.begin(in_band ? "avc3" : "avc1");
    video_entry(b, width, height);
    const auto config = b.begin("avcC");
    b.number(1, 1);
    b.number(sps.front()[1], 1);
    b.number(sps.front()[2], 1);
    b.number(sps.front()[3], 1);
    b.number(0xff, 1);
    b.number(0xe0 | sps.size(), 1);
    for (const auto nal : sps) {
        b.number(nal.size(), 2);
        b.append(nal);
    }
    b.number(pps.size(), 1);
    for (const auto nal : pps) {
        b.number(nal.size(), 2);
        b.append(nal);
    }
    b.end(config);
    b.end(avc);
    b.end(0);
    return {std::move(b.bytes), width, height, true};
}

inline void descriptor(Boxes& dest, std::uint8_t tag, const Boxes& body) {
    if (body.bytes.size() > 0x0fffffff) throw std::invalid_argument("MP4 ES descriptor 過大");
    dest.number(tag, 1);
    const auto size = static_cast<std::uint32_t>(body.bytes.size());
    for (int shift : {21, 14, 7}) {
        if (size >> shift) dest.number(0x80 | ((size >> shift) & 0x7f), 1);
    }
    dest.number(size & 0x7f, 1);
    dest.append(body.bytes);
}

inline SampleDescription mpeg_audio_description(unsigned rate, unsigned channels, std::uint8_t object_type,
                                                 std::span<const std::uint8_t> audio_config,
                                                 std::uint32_t bitrate) {
    auto b = description_box();
    const auto audio = b.begin("mp4a");
    audio_entry(b, rate, channels);
    const auto esds = b.begin("esds");
    b.number(0);
    Boxes decoder;
    decoder.number(object_type, 1);
    decoder.number(0x15, 1);
    decoder.number(0, 3);
    decoder.number(bitrate);
    decoder.number(bitrate);
    if (!audio_config.empty()) {
        Boxes config;
        config.append(audio_config);
        descriptor(decoder, 5, config);
    }
    Boxes entry;
    entry.number(1, 2);
    entry.number(0, 1);
    descriptor(entry, 4, decoder);
    Boxes clock;
    clock.number(2, 1);
    descriptor(entry, 6, clock);
    descriptor(b, 3, entry);
    b.end(esds);
    b.end(audio);
    b.end(0);
    return {std::move(b.bytes), 0, 0, false};
}

inline SampleDescription amr_description(bool wide) {
    auto b = description_box();
    const auto audio = b.begin(wide ? "sawb" : "samr");
    audio_entry(b, wide ? 16000 : 8000, 1);
    const auto damr = b.begin("damr");
    b.text("    ");
    b.number(0, 1);
    b.number(wide ? 0x1ff : 0xff, 2);
    b.number(0, 1);
    b.number(1, 1);
    b.end(damr);
    b.end(audio);
    b.end(0);
    return {std::move(b.bytes), 0, 0, false};
}

inline SampleDescription h263_description(unsigned width, unsigned height, unsigned profile, unsigned level) {
    if (profile > UINT8_MAX || level > UINT8_MAX) throw std::invalid_argument("3GP H.263 profile 或 level 無效");
    auto b = description_box();
    const auto video = b.begin("s263");
    video_entry(b, width, height);
    const auto d263 = b.begin("d263");
    b.text("    ");
    b.number(0, 1);
    b.number(level, 1);
    b.number(profile, 1);
    b.end(d263);
    b.end(video);
    b.end(0);
    return {std::move(b.bytes), width, height, true};
}

struct Track {
    std::uint32_t id{};
    const SampleDescription* description{};
    std::span<const Sample> samples;
};

inline std::uint64_t track_duration(std::span<const Sample> samples) {
    if (samples.empty()) return 0;
    const auto duration = static_cast<__int128>(samples.back().dts) - samples.front().dts + samples.back().duration;
    if (duration <= 0 || duration > UINT64_MAX) throw std::invalid_argument("MP4 時間長度溢位");
    return static_cast<std::uint64_t>(duration);
}

inline std::int32_t composition_offset(const Sample& sample, std::uint64_t delay = 0) {
    const auto offset = static_cast<__int128>(sample.pts) - sample.dts + delay;
    if (offset < INT32_MIN || offset > INT32_MAX) throw std::invalid_argument("MP4 顯示時間差溢位");
    return static_cast<std::int32_t>(offset);
}

inline void sample_tables(Boxes& b, const Track& track, std::uint64_t delay) {
    const auto samples = track.samples;
    if (samples.size() > 10000000) throw std::invalid_argument("MP4 樣本數過多");
    const auto count = static_cast<std::uint32_t>(samples.size());
    b.append(track.description->stsd);

    const auto stts = b.begin("stts");
    b.number(0);
    b.number(count);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto duration = i + 1 < samples.size() ? static_cast<__int128>(samples[i + 1].dts) - samples[i].dts :
            samples[i].duration;
        if (duration <= 0 || duration > UINT32_MAX) throw std::invalid_argument("MP4 解碼時間必須遞增");
        b.number(1);
        b.number(static_cast<std::uint32_t>(duration));
    }
    b.end(stts);

    if (!samples.empty() && (track.description->video || delay)) {
        const auto ctts = b.begin("ctts");
        b.number(0x01000000);
        b.number(count);
        for (const auto& sample : samples) {
            b.number(1);
            b.number(static_cast<std::uint32_t>(composition_offset(sample, delay)));
        }
        b.end(ctts);
    }

    const auto stsc = b.begin("stsc");
    b.number(0);
    b.number(count ? 1 : 0);
    if (count) {
        b.number(1);
        b.number(1);
        b.number(1);
    }
    b.end(stsc);
    const auto stsz = b.begin("stsz");
    b.number(0);
    b.number(0);
    b.number(count);
    for (const auto& sample : samples) b.number(sample.size);
    b.end(stsz);
    const auto co64 = b.begin("co64");
    b.number(0);
    b.number(count);
    for (const auto& sample : samples) b.number(sample.offset, 8);
    b.end(co64);

    if (track.description->video && count) {
        const auto stss = b.begin("stss");
        b.number(0);
        b.number(static_cast<std::uint32_t>(std::count_if(samples.begin(), samples.end(), [](const auto& s) { return s.key; })));
        for (std::size_t i = 0; i < samples.size(); ++i) {
            if (samples[i].key) b.number(i + 1);
        }
        b.end(stss);
    }
}

inline void track_box(Boxes& b, const Track& track, std::uint64_t delay) {
    const auto& description = *track.description;
    const auto duration = track_duration(track.samples);
    if (UINT64_MAX - duration < delay) throw std::invalid_argument("MP4 媒體軌延遲溢位");
    const auto trak = b.begin("trak");
    const auto tkhd = b.begin("tkhd");
    b.number(0x01000007);
    b.zeros(16);
    b.number(track.id);
    b.number(0);
    b.number(duration + delay, 8);
    b.zeros(12);
    b.number(description.video ? 0 : 0x100, 2);
    b.zeros(2);
    b.matrix();
    b.number(description.width << 16);
    b.number(description.height << 16);
    b.end(tkhd);

    const auto mdia = b.begin("mdia");
    const auto mdhd = b.begin("mdhd");
    b.number(0x01000000);
    b.zeros(16);
    b.number(timescale);
    b.number(duration, 8);
    b.number(0x55c4, 2);
    b.number(0, 2);
    b.end(mdhd);
    const auto hdlr = b.begin("hdlr");
    b.zeros(8);
    b.text(description.video ? "vide" : "soun");
    b.zeros(12);
    b.text(description.video ? "VideoHandler" : "SoundHandler");
    b.number(0, 1);
    b.end(hdlr);

    const auto minf = b.begin("minf");
    const auto media_header = b.begin(description.video ? "vmhd" : "smhd");
    b.number(description.video ? 1 : 0);
    b.zeros(description.video ? 8 : 4);
    b.end(media_header);
    const auto dinf = b.begin("dinf");
    const auto dref = b.begin("dref");
    b.number(0);
    b.number(1);
    const auto url = b.begin("url ");
    b.number(1);
    b.end(url);
    b.end(dref);
    b.end(dinf);
    const auto stbl = b.begin("stbl");
    sample_tables(b, track, delay);
    b.end(stbl);
    b.end(minf);
    b.end(mdia);
    b.end(trak);
}

inline std::vector<std::uint8_t> movie(std::span<const Track> tracks, bool fragmented = false) {
    if (tracks.empty() || tracks.size() > 2) throw std::invalid_argument("MP4 軌數無效");
    std::int64_t origin = INT64_MAX;
    std::uint32_t next_id = 1;
    for (const auto& track : tracks) {
        if (!track.description || track.description->stsd.empty() || !track.id || track.id == UINT32_MAX ||
            (fragmented && !track.samples.empty()))
            throw std::invalid_argument("MP4 媒體軌設定無效");
        if (!track.samples.empty()) origin = std::min(origin, track.samples.front().dts);
        next_id = std::max(next_id, track.id + 1);
    }
    const auto delay = [&](const Track& track) -> std::uint64_t {
        return track.samples.empty() ? 0 : static_cast<std::uint64_t>(static_cast<__int128>(track.samples.front().dts) - origin);
    };
    std::uint64_t duration = 0;
    for (const auto& track : tracks) {
        const auto span = track_duration(track.samples);
        if (UINT64_MAX - span < delay(track)) throw std::invalid_argument("MP4 時間跨度溢位");
        duration = std::max(duration, span + delay(track));
    }

    Boxes b;
    const auto moov = b.begin("moov");
    const auto mvhd = b.begin("mvhd");
    b.number(0x01000000);
    b.zeros(16);
    b.number(timescale);
    b.number(duration, 8);
    b.number(0x10000);
    b.number(0x100, 2);
    b.zeros(10);
    b.matrix();
    b.zeros(24);
    b.number(next_id);
    b.end(mvhd);
    for (const auto& track : tracks) track_box(b, track, delay(track));
    if (fragmented) {
        const auto mvex = b.begin("mvex");
        for (const auto& track : tracks) {
            const auto trex = b.begin("trex");
            b.number(0);
            b.number(track.id);
            b.number(1);
            b.zeros(12);
            b.end(trex);
        }
        b.end(mvex);
    }
    b.end(moov);
    return b.bytes;
}

inline std::vector<std::uint8_t> movie(unsigned width, unsigned height,
                                      const std::vector<std::vector<std::uint8_t>>& parameters,
                                      std::span<const Sample> samples) {
    if (samples.empty()) throw std::invalid_argument("MP4 缺少影片樣本");
    const auto description = avc_description(width, height, parameters);
    const Track track{1, &description, samples};
    return movie(std::span{&track, 1});
}

inline Boxes fragment_header(std::uint32_t sequence, std::uint32_t id, std::uint64_t dts, const Sample& sample) {
    if (!sequence || !id || !sample.size || sample.size > UINT32_MAX - 8 || !sample.duration)
        throw std::invalid_argument("MP4 片段樣本無效");
    Boxes b;
    const auto moof = b.begin("moof");
    const auto mfhd = b.begin("mfhd");
    b.number(0);
    b.number(sequence);
    b.end(mfhd);
    const auto traf = b.begin("traf");
    const auto tfhd = b.begin("tfhd");
    b.number(0x00020000);
    b.number(id);
    b.end(tfhd);
    const auto tfdt = b.begin("tfdt");
    b.number(0x01000000);
    b.number(dts, 8);
    b.end(tfdt);
    const auto trun = b.begin("trun");
    b.number(0x01000f01);
    b.number(1);
    const auto offset = b.bytes.size();
    b.number(0);
    b.number(sample.duration);
    b.number(sample.size);
    b.number(sample.key ? 0x02000000 : 0x01010000);
    b.number(static_cast<std::uint32_t>(composition_offset(sample)));
    b.end(trun);
    b.end(traf);
    b.end(moof);
    b.patch(offset, static_cast<std::uint32_t>(b.bytes.size() + 8));
    b.number(sample.size + 8);
    b.text("mdat");
    return b;
}
}
