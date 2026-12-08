// applejuice-speech-host.dll：Windows.Media.SpeechSynthesis 客體常式使用的宿主語音服務。
// 語音清單與合成交給平台後端（macOS 為 AVSpeechSynthesizer）；合成在宿主執行緒進行，
// 客體以作業識別碼查詢狀態並取回 audio/wav 位元組，不阻塞客體排程。
//
// 匯出（cdecl）：
//   UINT32  SpeechVoiceList(WCHAR* buffer, UINT32 capacity)  — 回傳所需字元數；每筆為
//           id\0name\0language\0description\0旗標\0，旗標第 0 位元為女聲、第 1 位元為該語言的宿主預設；整串以額外 \0 結尾。
//   UINT32  SpeechBegin(const WCHAR* text, UINT32 length, const WCHAR* voice, UINT32 flags,
//                       UINT32 volume, UINT32 rate, UINT32 pitch) — 千分比數值；flags 第 0 位元為 SSML。0 表示失敗。
//   HRESULT SpeechStatus(UINT32 job, UINT32* bytes) — S_FALSE 進行中、S_OK 完成（bytes 為 WAVE 大小）、其他為失敗。
//   UINT32  SpeechRead(UINT32 job, UINT32 offset, BYTE* buffer, UINT32 capacity) — 回傳複製的位元組數。
//   UINT32  SpeechEnd(UINT32 job) — 釋放作業；進行中的合成在完成後自行回收。
#include "speech_host.hpp"
#include "x64arm/speech_synthesis.hpp"
#include "x64arm/unicode.hpp"
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace x64arm {
namespace speech {
std::vector<std::uint8_t> wave_file(const Audio& audio) {
    const auto channels = std::max(audio.channels, 1U);
    const auto data_bytes = static_cast<std::uint32_t>(audio.samples.size() * 2);
    std::vector<std::uint8_t> bytes;
    bytes.reserve(44 + data_bytes);
    const auto put = [&](std::uint32_t value, unsigned size) {
        for (unsigned i = 0; i < size; ++i) bytes.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    };
    const auto tag = [&](const char* text) { bytes.insert(bytes.end(), text, text + 4); };
    tag("RIFF");
    put(36 + data_bytes, 4);
    tag("WAVE");
    tag("fmt ");
    put(16, 4);
    put(1, 2);  // WAVE_FORMAT_PCM
    put(channels, 2);
    put(audio.sample_rate, 4);
    put(audio.sample_rate * channels * 2, 4);
    put(channels * 2, 2);
    put(16, 2);
    tag("data");
    put(data_bytes, 4);
    for (const auto sample : audio.samples) put(static_cast<std::uint16_t>(sample), 2);
    return bytes;
}
}  // namespace speech

namespace {
struct Job {
    std::atomic<bool> done{};
    std::uint32_t result{};
    std::vector<std::uint8_t> wave;
};
struct Jobs {
    std::mutex mutex;
    std::unordered_map<std::uint32_t, std::shared_ptr<Job>> items;
    std::uint32_t next{1};
};
// 合成執行緒可能晚於程序結束時的靜態解構；保留到程序結束。
Jobs& jobs() {
    static auto* value = new Jobs;
    return *value;
}
std::shared_ptr<Job> find(std::uint32_t id) {
    auto& table = jobs();
    std::lock_guard lock(table.mutex);
    const auto found = table.items.find(id);
    return found == table.items.end() ? nullptr : found->second;
}
constexpr std::uint32_t e_handle = 0x80070006U, e_outofmemory = 0x8007000EU, e_invalidarg = 0x80070057U;
constexpr std::size_t max_jobs = 64, max_text = 1U << 20;
}  // namespace

std::optional<std::uint32_t> invoke_speech_host(GuestState& state, GuestMemory& memory, const WindowsServiceDescriptor& service,
                                                std::uint32_t& error) {
    const WindowsCall call(state, memory, service);
    const auto symbol = service.symbol;
    const auto finish = [&](std::uint64_t value) {
        call.return_to(state, value);
        return std::optional<std::uint32_t>{};
    };
    if (symbol == "SpeechVoiceList") {
        std::u16string text;
        for (const auto& voice : speech::voices()) {
            for (const auto* field : {&voice.id, &voice.name, &voice.language, &voice.description}) {
                text += *field;
                text.push_back(0);
            }
            text.push_back(static_cast<char16_t>(u'0' + (voice.gender ? 1 : 0) + (voice.preferred ? 2 : 0)));
            text.push_back(0);
        }
        text.push_back(0);
        const auto needed = static_cast<std::uint32_t>(text.size());
        const auto buffer = call(0), capacity = call(1);
        if (buffer && capacity >= needed) {
            std::vector<std::uint8_t> bytes(text.size() * 2);
            for (std::size_t i = 0; i < text.size(); ++i) {
                bytes[i * 2] = static_cast<std::uint8_t>(text[i]);
                bytes[i * 2 + 1] = static_cast<std::uint8_t>(text[i] >> 8);
            }
            memory.write(GuestAddress{buffer}, bytes);
        }
        return finish(needed);
    }
    if (symbol == "SpeechBegin") {
        const auto text_address = call(0), length = call(1), voice_address = call(2), flags = call(3);
        if ((!text_address && length) || length > max_text || (flags & ~1U)) {
            error = e_invalidarg;
            return finish(0);
        }
        speech::Request request;
        if (length) {
            std::vector<std::uint8_t> bytes(length * 2);
            memory.read(GuestAddress{text_address}, bytes);
            request.text.resize(length);
            for (std::size_t i = 0; i < length; ++i)
                request.text[i] = static_cast<char16_t>(bytes[i * 2] | (bytes[i * 2 + 1] << 8));
        }
        if (voice_address) request.voice = read_utf16(memory, GuestAddress{voice_address}, 512);
        request.ssml = flags & 1U;
        request.volume = static_cast<double>(call(4)) / 1000.0;
        request.rate = static_cast<double>(call(5)) / 1000.0;
        request.pitch = static_cast<double>(call(6)) / 1000.0;
        auto job = std::make_shared<Job>();
        std::uint32_t id{};
        {
            auto& table = jobs();
            std::lock_guard lock(table.mutex);
            if (table.items.size() >= max_jobs) {
                error = e_outofmemory;
                return finish(0);
            }
            id = table.next++;
            if (!table.next) table.next = 1;
            table.items.emplace(id, job);
        }
        try {
            std::thread([job, request = std::move(request)] {
                speech::Audio audio;
                job->result = speech::synthesize(request, audio);
                if (!job->result) {
                    try {
                        job->wave = speech::wave_file(audio);
                    } catch (const std::bad_alloc&) {
                        job->result = e_outofmemory;
                    }
                }
                job->done.store(true, std::memory_order_release);
            }).detach();
        } catch (const std::system_error&) {
            std::lock_guard lock(jobs().mutex);
            jobs().items.erase(id);
            error = e_outofmemory;
            return finish(0);
        }
        return finish(id);
    }
    const auto id = static_cast<std::uint32_t>(call(0));
    if (symbol == "SpeechEnd") {
        auto& table = jobs();
        std::lock_guard lock(table.mutex);
        return finish(table.items.erase(id) ? 1 : 0);
    }
    const auto job = find(id);
    if (symbol == "SpeechStatus") {
        if (!job) return finish(e_handle);
        if (!job->done.load(std::memory_order_acquire)) return finish(1);  // S_FALSE
        if (job->result) return finish(job->result);
        if (const auto bytes = call(1)) memory.store(GuestAddress{bytes}, 32, job->wave.size());
        return finish(0);
    }
    if (symbol == "SpeechRead") {
        if (!job || !job->done.load(std::memory_order_acquire) || job->result) {
            error = e_handle;
            return finish(0);
        }
        const auto offset = call(1), buffer = call(2), capacity = call(3);
        if (offset >= job->wave.size() || !capacity) return finish(0);
        const auto count = std::min<std::uint64_t>(capacity, job->wave.size() - offset);
        if (!buffer) {
            error = e_invalidarg;
            return finish(0);
        }
        memory.write(GuestAddress{buffer}, std::span<const std::uint8_t>(job->wave.data() + offset, static_cast<std::size_t>(count)));
        return finish(count);
    }
    throw HostCallFault("未知的語音服務入口");
}
}  // namespace x64arm
