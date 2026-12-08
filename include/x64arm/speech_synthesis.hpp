#pragma once
// 宿主語音合成：Windows.Media.SpeechSynthesis 的語音清單與合成輸出。
// 輸出為 PCM16（WAVE），與 Windows SpeechSynthesisStream 的 audio/wav 內容相同。
#include <cstdint>
#include <string>
#include <vector>

namespace x64arm::speech {
struct Voice {
    std::u16string id, name, language, description;
    unsigned gender{};  // Windows VoiceGender：0 男聲、1 女聲。
    bool preferred{};   // 宿主為該語言選定的預設語音。
};
struct Request {
    std::u16string text, voice;  // voice 為宿主語音識別碼；空白時用宿主預設語音。
    bool ssml{};
    double volume{1.0}, rate{1.0}, pitch{1.0};  // Windows AudioVolume 0～1、SpeakingRate 0.5～6、AudioPitch 0～2。
};
struct Audio {
    unsigned sample_rate{22050}, channels{1};
    std::vector<std::int16_t> samples;  // 多聲道時交錯排列。
};
std::vector<Voice> voices();
// 阻塞到合成完成；成功回傳 0，失敗回傳 HRESULT。
std::uint32_t synthesize(const Request&, Audio&);
std::vector<std::uint8_t> wave_file(const Audio&);
}  // namespace x64arm::speech
