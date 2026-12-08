#pragma once
// applejuice-speech-host.dll：Windows.Media.SpeechSynthesis 客體常式呼叫的宿主語音服務。
#include "x64arm/windows_abi.hpp"
#include <optional>

namespace x64arm {
// 回傳值寫入客體；error 不為 0 時由呼叫端設定 last error。
std::optional<std::uint32_t> invoke_speech_host(GuestState&, GuestMemory&, const WindowsServiceDescriptor&, std::uint32_t& error);
}  // namespace x64arm
