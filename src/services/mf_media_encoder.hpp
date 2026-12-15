#pragma once
// Media Foundation 編碼器 MFT 的宿主編碼後端：AAC（AudioToolbox）、WMA v2 與 WMV7／WMV8（內建 FFmpeg 原生編碼器），
// 以及 H.264（VideoToolbox 硬體編碼器）。客體 applejuice-mf-audio-sink.dll 的編碼器 MFT 以宿主服務送入樣本、取回封包；
// MFTEnumEx、MFCreateWMAEncoderActivate／MFCreateWMVEncoderActivate 與轉碼拓撲都共用同一組實作。
#include "mf_audio_transcoder.hpp"
#include "mf_h264.hpp"
#include "x64arm/media_decode.hpp"
#include "x64arm/video_codec.hpp"

#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace x64arm::mf {
enum class EncoderCodec { Aac, Wma, Wmv1, Wmv2, H264 };
inline bool encoder_is_video(EncoderCodec codec) { return codec == EncoderCodec::Wmv1 || codec == EncoderCodec::Wmv2 || codec == EncoderCodec::H264; }

struct EncoderSettings {
    EncoderCodec codec{};
    // 音訊：取樣率、聲道、位元率（每秒位元數）與輸入 PCM（16 位元整數或 32 位元浮點）。
    unsigned rate{}, channels{}, bitrate{}, bits{16};
    bool floating{};
    // AAC：MF_MT_AAC_PAYLOAD_TYPE 為 1 時每個封包前加 ADTS 標頭；profile level 照呼叫端設定回報。
    bool adts{};
    unsigned aac_level{0x29};
    // 視訊：畫面大小、幀率、關鍵畫格間距、H.264 profile 與輸入格式（NV12 或 I420）。
    unsigned width{}, height{}, numerator{30}, denominator{1}, key_interval{60}, profile{66};
    bool nv12{true};
};

struct EncodedSample {
    std::vector<std::uint8_t> bytes;
    std::int64_t time{}, duration{};
    bool key{};
};

class MediaEncoder {
public:
    explicit MediaEncoder(const EncoderSettings& settings) : settings_(settings) {
        switch (settings.codec) {
        case EncoderCodec::Aac:
            aac_ = std::make_unique<AacEncoder>(settings.rate, settings.channels, settings.bitrate, settings.bits, settings.floating);
            private_ = AacEncoder::specific_config(settings.rate, settings.channels);
            break;
        case EncoderCodec::Wma:
            wma_ = std::make_unique<media::AudioEncoder>(0x0161, settings.rate, settings.channels, settings.bitrate);
            private_ = wma_->extra();
            break;
        case EncoderCodec::Wmv1:
        case EncoderCodec::Wmv2:
            wmv_ = std::make_unique<media::VideoEncoder>(settings.codec == EncoderCodec::Wmv1 ? 0x31564d57U : 0x32564d57U, settings.width,
                                                         settings.height, settings.bitrate, settings.numerator, settings.denominator,
                                                         settings.key_interval);
            private_ = wmv_->extra();
            break;
        case EncoderCodec::H264: {
            if (!video::hardware_encode_supported(video::Codec::H264)) throw std::invalid_argument("沒有 H.264 硬體編碼器");
            video::EncoderConfig config;
            config.width = settings.width;
            config.height = settings.height;
            config.bitrate = settings.bitrate;
            config.frame_rate_numerator = settings.numerator;
            config.frame_rate_denominator = settings.denominator;
            config.profile = settings.profile;
            config.keyframe_interval = settings.key_interval;
            h264_ = std::make_unique<video::HardwareEncoder>(config);
            break;
        }
        }
    }
    const EncoderSettings& settings() const { return settings_; }
    // AAC：AudioSpecificConfig；WMA／WMV：編碼器私有資料；H.264：第一個關鍵畫格之後的 SPS／PPS（Annex B）。
    const std::vector<std::uint8_t>& private_data() const { return private_; }
    unsigned block_align() const { return wma_ ? wma_->block_align() : settings_.codec == EncoderCodec::Aac ? 1U : 0U; }
    std::size_t input_size() const {
        return encoder_is_video(settings_.codec) ? std::size_t{settings_.width} * settings_.height * 3 / 2 : 0;
    }
    // 音訊輸入為完整樣本框的 PCM；視訊輸入為一個緊密 NV12 或 I420 畫面。
    void encode(std::span<const std::uint8_t> input, std::int64_t time, std::int64_t duration, bool key) {
        const auto frame = frame_duration();
        if (duration <= 0) duration = frame;
        switch (settings_.codec) {
        case EncoderCodec::Aac: take(aac_->encode(input, time)); break;
        case EncoderCodec::Wma: take(wma_->encode(to_float(input), time)); break;
        case EncoderCodec::Wmv1:
        case EncoderCodec::Wmv2: take(wmv_->encode(settings_.nv12 ? nv12_to_i420(input) : std::vector<std::uint8_t>(input.begin(), input.end()), time, duration, key)); break;
        case EncoderCodec::H264:
            // 輸入緩衝區可能比一幀長（對齊或串接），只取一幀；I420 轉換同樣只讀一幀。
            take(h264_->encode(settings_.nv12 ? std::vector<std::uint8_t>(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(input_size())) : i420_to_nv12(input),
                               {time, 10000000}, {duration, 10000000}, 0, key));
            break;
        }
    }
    void drain() {
        switch (settings_.codec) {
        case EncoderCodec::Aac: take(aac_->drain()); break;
        case EncoderCodec::Wma: take(wma_->drain()); break;
        case EncoderCodec::Wmv1:
        case EncoderCodec::Wmv2: take(wmv_->drain()); break;
        // 硬體編碼工作階段 drain 後不再接受輸入：重建以符合 MFT 在 drain 完成後可繼續編碼的契約。
        case EncoderCodec::H264: take(h264_->drain()); h264_->flush(); break;
        }
    }
    void flush() {
        output.clear();
        if (aac_) aac_->flush();
        if (wma_) wma_->flush();
        if (wmv_) wmv_->flush();
        if (h264_) h264_->flush();
    }
    bool hardware() const { return h264_ && h264_->hardware_accelerated(); }
    std::deque<EncodedSample> output;

private:
    std::int64_t frame_duration() const {
        if (encoder_is_video(settings_.codec))
            return settings_.numerator ? static_cast<std::int64_t>(10000000ULL * settings_.denominator / settings_.numerator) : 0;
        return 0;
    }
    std::vector<float> to_float(std::span<const std::uint8_t> input) const {
        std::vector<float> samples;
        if (settings_.floating) {
            if (input.size() % 4) throw std::invalid_argument("浮點 PCM 長度無效");
            samples.resize(input.size() / 4);
            std::memcpy(samples.data(), input.data(), samples.size() * 4);
        } else {
            if (input.size() % 2) throw std::invalid_argument("16 位元 PCM 長度無效");
            samples.resize(input.size() / 2);
            for (std::size_t n = 0; n < samples.size(); ++n) {
                const auto value = static_cast<std::int16_t>(static_cast<std::uint16_t>(input[n * 2] | (input[n * 2 + 1] << 8)));
                samples[n] = static_cast<float>(value) / 32768.0f;
            }
        }
        return samples;
    }
    std::vector<std::uint8_t> nv12_to_i420(std::span<const std::uint8_t> input) const {
        const std::size_t luma = std::size_t{settings_.width} * settings_.height, chroma = luma / 4;
        if (input.size() < luma + chroma * 2) throw std::invalid_argument("NV12 畫面資料不足");
        std::vector<std::uint8_t> out(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(luma));
        out.resize(luma + chroma * 2);
        for (std::size_t n = 0; n < chroma; ++n) {
            out[luma + n] = input[luma + n * 2];
            out[luma + chroma + n] = input[luma + n * 2 + 1];
        }
        return out;
    }
    std::vector<std::uint8_t> i420_to_nv12(std::span<const std::uint8_t> input) const {
        const std::size_t luma = std::size_t{settings_.width} * settings_.height, chroma = luma / 4;
        if (input.size() < luma + chroma * 2) throw std::invalid_argument("I420 畫面資料不足");
        std::vector<std::uint8_t> out(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(luma));
        out.resize(luma + chroma * 2);
        for (std::size_t n = 0; n < chroma; ++n) {
            out[luma + n * 2] = input[luma + n];
            out[luma + n * 2 + 1] = input[luma + chroma + n];
        }
        return out;
    }
    // ADTS 標頭（MPEG-4、無 CRC、AAC-LC）：13 位元框長含標頭 7 位元組，緩衝區充滿度 0x7ff 表示可變位元率。
    static std::vector<std::uint8_t> adts_frame(std::vector<std::uint8_t>&& payload, unsigned rate, unsigned channels) {
        static constexpr unsigned rates[]{96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
        unsigned index = 0;
        while (index < 12 && rates[index] != rate) ++index;
        const std::size_t length = payload.size() + 7;
        if (length > 0x1fff) throw std::invalid_argument("AAC 封包超過 ADTS 框長上限");
        std::vector<std::uint8_t> frame{0xff, 0xf1,
            static_cast<std::uint8_t>((1U << 6) | (index << 2) | ((channels >> 2) & 1U)),
            static_cast<std::uint8_t>(((channels & 3U) << 6) | ((length >> 11) & 3U)),
            static_cast<std::uint8_t>((length >> 3) & 0xffU),
            static_cast<std::uint8_t>(((length & 7U) << 5) | 0x1fU), 0xfc};
        frame.insert(frame.end(), payload.begin(), payload.end());
        return frame;
    }
    void take(std::vector<AacPacket>&& packets) {
        for (auto& packet : packets)
            output.push_back({settings_.adts ? adts_frame(std::move(packet.bytes), settings_.rate, settings_.channels) : std::move(packet.bytes),
                              packet.time, packet.duration, true});
    }
    void take(std::vector<media::EncodedPacket>&& packets) {
        for (auto& packet : packets) output.push_back({std::move(packet.bytes), packet.time, packet.duration, packet.key});
    }
    void take(std::vector<video::EncodedPacket>&& packets) {
        const auto scaled = [](video::Timestamp stamp) -> std::int64_t {
            return stamp.timescale ? static_cast<std::int64_t>(static_cast<__int128>(stamp.value) * 10000000 / stamp.timescale) : 0;
        };
        for (auto& packet : packets) {
            if (packet.keyframe && !packet.parameter_sets.empty()) private_ = h264_annex_header(packet.parameter_sets);
            output.push_back({h264_annex_packet(packet), scaled(packet.pts), scaled(packet.duration), packet.keyframe});
        }
    }

    EncoderSettings settings_;
    std::vector<std::uint8_t> private_;
    std::unique_ptr<AacEncoder> aac_;
    std::unique_ptr<media::AudioEncoder> wma_;
    std::unique_ptr<media::VideoEncoder> wmv_;
    std::unique_ptr<video::HardwareEncoder> h264_;
};
}  // namespace x64arm::mf
