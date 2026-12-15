#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "x64arm/audio_effects.hpp"

namespace x64arm::audio {
// 宿主擁有的音訊圖與 PCM 共用同一輸出裝置；即時回呼不可存取客體記憶體。
class RenderSource {
public:
    virtual ~RenderSource() = default;
    virtual void render(std::span<float> stereo,unsigned output_rate) noexcept=0;
};
// Host callback only reads this owned PCM copy, never guest memory.
struct Buffer {
    // 在 open_output 前設定，輸出存活期間不變。非空時由來源產生立體聲。
    std::shared_ptr<RenderSource> source;
    std::mutex mutex;
    std::vector<std::uint8_t> pcm;
    unsigned channels{2}, bits{16}, rate{44100}, frequency{44100};
    unsigned channel_mask{};
    // 空間混音前保留每個輸入聲道的獨立音量；未指定者為 1。
    std::array<float,18> channel_gains=[] {std::array<float,18> result;result.fill(1);return result;}();
    double cursor{};
    float left{1}, right{1};
    bool playing{}, looping{}, streaming{}, floating{};
    // 迴圈區段（pcm 位元組偏移，frame 對齊）：游標到達 loop_end 且 loop_remaining 不為 0 時回到 loop_begin 並遞減（UINT32_MAX 為無限）；
    // loop_frames 累計因迴圈重播而倒回的 frame 數，播放位置以此保持遞增。
    std::uint64_t loop_begin{}, loop_end{}, loop_frames{};
    std::uint32_t loop_remaining{};
    struct Notification { std::uint32_t offset; std::uint64_t event; };
    std::vector<Notification> notifications;
    std::vector<std::uint64_t> pending_notifications;
    float spatial_left{1}, spatial_right{1}, doppler{1};
    float spatial_distance{};
    // DirectSound3D 的單聲道物件；座標已依遊戲聽者轉為右手相對方向。
    bool spatial_object{},spatial_active{},native_spatial{};
    std::array<float,3> spatial_position{0,0,-1};
    float spatial_attenuation{1};
    std::vector<std::shared_ptr<Effect>> effects;
    bool capture_failed{};
    std::uint64_t captured_frames{};
    std::uint64_t rendered_frames{};
    // 在開啟宿主輸出前設定，輸出存活期間不變。僅發布宿主通知，不拋例外或存取客體。
    // active streaming 的 frame 時鐘前進後，在 mutex 外呼叫；耗盡佇列也須通知補資料。
    std::function<void()> progress_notify;
    // 串流播放中、但客體尚未補入資料而輸出靜音的 frame 數與次數（音訊斷續診斷）。
    std::uint64_t starved_frames{},starved_runs{};bool starving{};
    float rendered_peak{};
    float rendered_left_peak{},rendered_right_peak{};
    double capture_fraction{};
    void stop(bool reset_effects=true); // 呼叫端持有 mutex；callback 只記錄事件。
    unsigned frame_bytes() const { return channels*(bits/8); }
    void render(std::span<float> stereo, unsigned output_rate);
    // 輸出聲道數等於輸入聲道數時，保留 PCM 的聲道順序；立體聲入口仍共用相同游標與通知。
    void render_channels(std::span<float>,unsigned output_rate,unsigned output_channels);
    void process_spatial_output(std::span<float> stereo);
    void capture(std::span<const float> stereo,unsigned input_rate);
};
class Output {
public:
    virtual ~Output() = default;
    // 交給 retire_output 前立即靜音：即時回呼此後只輸出 0，不再讀取 Buffer。
    virtual void silence() noexcept {}
};
// Throws on unavailable output; the API must not report silent success.
bool output_available();
// 釋放輸出：先 silence()，再由背景宿主執行緒停止並銷毀輸出單元。Core Audio 的 Stop／Uninitialize／Dispose 要等 IO 執行緒，
// 每次約 10～30 ms；客體 Release／DestroyVoice 多在協調者或全體靜止中呼叫，同步銷毀會讓全部 vCPU 一起等待。
// 即時回呼只讀宿主擁有的 Buffer（見上），延後銷毀不觸及客體記憶體。
void retire_output(std::unique_ptr<Output>) noexcept;
std::unique_ptr<Output> open_output(std::shared_ptr<Buffer>);
// 指定宿主裝置 UID；空字串為系統預設輸出（隨系統切換預設裝置）。
std::unique_ptr<Output> open_output(std::shared_ptr<Buffer>,std::string_view device);
// 宿主音訊裝置目錄：每個 Core Audio 裝置的穩定 UID、名稱、輸入／輸出聲道與傳輸類型。
struct DeviceInfo {
    std::string uid;
    std::u16string name,manufacturer;
    unsigned output_channels{},input_channels{};
    double sample_rate{};
    std::uint32_t transport{}; // kAudioDevicePropertyTransportType 四字元碼
    bool default_output{},default_input{};
};
std::vector<DeviceInfo> devices();
class Input {public:virtual ~Input()=default;};
// 可替換的輸入裝置來源；未指定時服務層沿用平台的預設 CoreAudio 輸入。
class InputBackend {
public:
    virtual ~InputBackend()=default;
    virtual bool available() const=0;
    virtual std::unique_ptr<Input> open(std::shared_ptr<Buffer>)=0;
};
bool input_available();
std::unique_ptr<Input> open_input(std::shared_ptr<Buffer>);
}
