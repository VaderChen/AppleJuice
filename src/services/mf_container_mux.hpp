#pragma once

#include "mf_h264.hpp"
#include "mp4_video.hpp"
#include "x64arm/windows_guid.hpp"
#include <array>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace x64arm::mf {

enum class MuxCodec { Opaque, Avc, Aac, Mp3, H263, Amr, AmrWide };

struct MuxTrackFormat {
    WindowsGuid subtype{};
    MuxCodec codec{MuxCodec::Opaque};
    mp4::SampleDescription description;
    std::vector<std::vector<std::uint8_t>> parameters;
    std::uint32_t default_duration{}, nal_length{4};
};

struct MuxTime {
    std::int64_t pts{}, dts{};
    std::uint64_t duration{};
    bool clean_point{}, has_clean_point{};
};

class ContainerMux {
    struct TrackState {
        std::uint32_t id{};
        bool active{};
        MuxTrackFormat format;
        std::vector<mp4::Sample> samples;
        std::optional<std::int64_t> first_dts, last_dts;
    };
    struct Packet {
        unsigned track{};
        mp4::Sample sample;
        std::vector<std::uint8_t> bytes;
    };

    static constexpr std::size_t max_pending_bytes = 32 * 1024 * 1024;
    static constexpr std::size_t max_pending_samples = 4096;

    mp4::Format mode_;
    std::uint64_t base_;
    std::array<TrackState, 2> tracks_{};
    std::vector<Packet> pending_;
    std::size_t pending_size_{};
    std::uint64_t position_{}, media_size_offset_{}, media_begin_{};
    std::int64_t origin_{};
    std::uint32_t sequence_{1};
    bool header_written_{}, finalized_{};

    bool fragmented() const { return mode_ == mp4::Format::Fragmented; }

    TrackState& checked_track(unsigned index) {
        if (index >= tracks_.size() || !tracks_[index].active) throw std::invalid_argument("媒體軌不存在");
        return tracks_[index];
    }

    std::array<mp4::Track, 2> track_list(std::size_t& count, bool empty) const {
        count = 0;
        std::array<mp4::Track, 2> tracks{};
        for (const auto& track : tracks_) {
            if (!track.active) continue;
            const auto samples = empty ? std::span<const mp4::Sample>{} : std::span{track.samples};
            tracks[count++] = {track.id, &track.format.description, samples};
        }
        return tracks;
    }

    bool tracks_ready(bool require_sample) const {
        return std::ranges::all_of(tracks_, [&](const auto& track) {
            return !track.active || (!track.format.description.stsd.empty() && (!require_sample || track.first_dts));
        });
    }

    void begin_fragmented(mp4::Boxes& out) {
        std::size_t count = 0;
        const auto tracks = track_list(count, true);
        out.bytes = mp4::header(mode_);
        out.append(mp4::movie(std::span{tracks.data(), count}, true));
        origin_ = INT64_MAX;
        for (const auto& track : tracks_) {
            if (track.first_dts) origin_ = std::min(origin_, *track.first_dts);
        }
        header_written_ = true;
    }

    void append_fragment(mp4::Boxes& out, const Packet& packet) {
        const auto relative = static_cast<__int128>(packet.sample.dts) - origin_;
        if (relative < 0 || relative > UINT64_MAX || !sequence_)
            throw std::invalid_argument("MP4 片段的解碼時間或序號溢位");
        out.append(mp4::fragment_header(sequence_, tracks_[packet.track].id,
                                       static_cast<std::uint64_t>(relative), packet.sample).bytes);
        out.append(packet.bytes);
        ++sequence_;
    }

    void flush_pending(mp4::Boxes& out) {
        begin_fragmented(out);
        for (const auto& packet : pending_) append_fragment(out, packet);
        pending_.clear();
        pending_size_ = 0;
    }

    static void advance_config(MuxTrackFormat& type, std::span<const std::uint8_t> nal) {
        if (mp4::valid_avc_parameters(type.parameters)) return;
        if (nal.empty() || nal.size() > UINT16_MAX) throw std::invalid_argument("H.264 參數集大小無效");
        auto& parameters = type.parameters;
        const auto identical = std::ranges::any_of(parameters, [&](const auto& item) {
            return item.size() == nal.size() && std::ranges::equal(item, nal);
        });
        if (!identical) parameters.emplace_back(nal.begin(), nal.end());
        if (parameters.size() > 286) throw std::invalid_argument("H.264 參數集過多");
        if (mp4::valid_avc_parameters(parameters) && type.description.stsd.empty())
            type.description = mp4::avc_description(type.description.width, type.description.height, parameters);
    }

    static std::vector<std::uint8_t> avc_sample(MuxTrackFormat& type, std::span<const std::uint8_t> input,
                                                bool& key) {
        const auto packet = h264_packet(input, type.nal_length);
        mp4::Boxes data;
        data.bytes.reserve(packet.size());
        bool has_picture = false;
        for (std::size_t offset = 0; offset < packet.size();) {
            std::size_t length = 0;
            for (unsigned byte = 0; byte < 4; ++byte) length = (length << 8) | packet[offset++];
            const auto nal = std::span{packet}.subspan(offset, length);
            offset += length;
            const auto nal_type = nal.front() & 31U;
            if (nal_type == 7 || nal_type == 8) {
                advance_config(type, nal);
            } else {
                has_picture |= (nal_type >= 1 && nal_type <= 5);
                key |= nal_type == 5;
                data.number(length);
                data.append(nal);
            }
        }
        // 等待位元流提供 SPS／PPS，或讓上游先更新媒體型別。
        if (type.description.stsd.empty() || !has_picture) return {};
        return std::move(data.bytes);
    }

    static void verify_amr(std::span<const std::uint8_t> bytes, bool wide) {
        constexpr std::array<unsigned, 16> nb{13,14,16,18,20,21,27,32,6,0,0,0,0,0,0,1};
        constexpr std::array<unsigned, 16> wb{18,24,33,37,41,47,51,59,61,6,0,0,0,0,1,1};
        const auto expected = (wide ? wb : nb)[(bytes.front() >> 3) & 15];
        if ((bytes.front() & 0x83) || bytes.size() != expected)
            throw std::invalid_argument("AMR 樣本須是一個完整的儲存格式音訊框");
    }

public:
    struct Final {
        std::uint64_t patch_offset{}, patch_size{};
        std::vector<std::uint8_t> bytes;
    };

    ContainerMux(mp4::Format mode, std::uint64_t base, bool video, bool audio) : mode_(mode), base_(base) {
        if ((!video && !audio) || base > INT64_MAX) throw std::invalid_argument("MP4 串流初始化參數無效");
        tracks_[0].id = 1;
        tracks_[0].active = video;
        tracks_[1].id = video ? 2 : 1;
        tracks_[1].active = audio;
    }

    void configure(unsigned index, MuxTrackFormat candidate, bool validate_only) {
        const auto configuration_changed = [](const mp4::SampleDescription& a, const mp4::SampleDescription& b) {
            return !a.stsd.empty() && !b.stsd.empty() && a != b;
        };
        auto& track = checked_track(index);
        if (finalized_ || (track.first_dts &&
            (track.format.subtype != candidate.subtype || track.format.description.width != candidate.description.width ||
             track.format.description.height != candidate.description.height ||
             (header_written_ && fragmented() && configuration_changed(track.format.description, candidate.description)))))
            throw std::invalid_argument("MP4 媒體軌設定與已寫入資料不符");
        if (validate_only) return;
        if (track.first_dts && candidate.description.stsd.empty()) {
            candidate.description = track.format.description;
            candidate.parameters = track.format.parameters;
        }
        track.format = std::move(candidate);
    }

    std::vector<std::uint8_t> push(unsigned index, MuxTime time, std::span<const std::uint8_t> input) {
        auto& track = checked_track(index);
        if (finalized_ || input.empty() || input.size() > UINT32_MAX || track.format.subtype == WindowsGuid{})
            throw std::invalid_argument("MP4 樣本參數無效");
        if (!time.duration) time.duration = track.format.default_duration;
        if (!time.duration || time.duration > UINT32_MAX)
            throw std::invalid_argument("MP4 樣本時長無效");
        if (track.last_dts && (time.dts <= *track.last_dts ||
            static_cast<__int128>(time.dts) - *track.last_dts > UINT32_MAX))
            throw std::invalid_argument("MP4 解碼時間序列無效");

        Packet packet;
        packet.track = index;
        auto& sample = packet.sample;
        sample.duration = static_cast<std::uint32_t>(time.duration);
        sample.pts = time.pts;
        sample.dts = time.dts;
        sample.key = !track.format.description.video;
        (void)mp4::composition_offset(sample);

        if (track.format.codec == MuxCodec::Avc) {
            packet.bytes = avc_sample(track.format, input, sample.key);
            if (packet.bytes.empty()) return {};
        } else {
            if (track.format.codec == MuxCodec::Amr || track.format.codec == MuxCodec::AmrWide)
                verify_amr(input, track.format.codec == MuxCodec::AmrWide);
            packet.bytes.assign(input.begin(), input.end());
        }
        if (time.has_clean_point && track.format.description.video) sample.key = time.clean_point;
        if (packet.bytes.size() > UINT32_MAX - 8) throw std::invalid_argument("MP4 樣本過大");
        sample.size = static_cast<std::uint32_t>(packet.bytes.size());

        mp4::Boxes out;
        if (fragmented()) {
            if (header_written_) {
                append_fragment(out, packet);
            } else {
                if (pending_.size() >= max_pending_samples || packet.bytes.size() > max_pending_bytes - pending_size_)
                    throw std::length_error("MP4 等候初始格式與時間戳的資料過多");
                const auto size = sample.size;
                pending_.push_back(std::move(packet));
                pending_size_ += size;
                if (!track.first_dts) track.first_dts = time.dts;
                if (tracks_ready(true)) flush_pending(out);
            }
        } else {
            if (!header_written_) {
                out.bytes = mp4::header(mode_);
                media_size_offset_ = out.bytes.size() - 8;
                media_begin_ = out.bytes.size();
            }
            if (base_ + position_ > INT64_MAX - out.bytes.size() ||
                base_ + position_ + out.bytes.size() > INT64_MAX - packet.bytes.size())
                throw std::length_error("MP4 樣本偏移超出位元組串流範圍");
            sample.offset = base_ + position_ + out.bytes.size();
            if (track.samples.size() >= 10000000) throw std::length_error("MP4 樣本數過多");
            if (out.bytes.empty()) out.bytes = std::move(packet.bytes);
            else out.append(packet.bytes);
            track.samples.push_back(sample);
            header_written_ = true;
        }
        if (!track.first_dts) track.first_dts = time.dts;
        track.last_dts = time.dts;
        position_ += out.bytes.size();
        return std::move(out.bytes);
    }

    void discard_pending(unsigned index) {
        auto& track = checked_track(index);
        if (header_written_ || !fragmented()) return;
        std::erase_if(pending_, [&](const auto& packet) {
            if (packet.track != index) return false;
            pending_size_ -= packet.bytes.size();
            return true;
        });
        track.first_dts.reset();
        track.last_dts.reset();
    }

    Final finalize() {
        if (finalized_ || !tracks_ready(false)) throw std::invalid_argument("MP4 媒體軌缺少取樣描述");
        Final result;
        if (fragmented()) {
            if (!header_written_) {
                mp4::Boxes segments;
                flush_pending(segments);
                result.bytes = std::move(segments.bytes);
            }
        } else {
            if (!header_written_) {
                result.bytes = mp4::header(mode_);
                media_size_offset_ = result.bytes.size() - 8;
                media_begin_ = result.bytes.size();
                position_ = media_begin_;
            }
            std::size_t count = 0;
            const auto tracks = track_list(count, false);
            auto moov = mp4::movie(std::span{tracks.data(), count});
            if (result.bytes.empty()) result.bytes = std::move(moov);
            else result.bytes.insert(result.bytes.end(), moov.begin(), moov.end());
            result.patch_offset = base_ + media_size_offset_;
            result.patch_size = 16 + position_ - media_begin_;
        }
        finalized_ = true;
        return result;
    }
};
}
