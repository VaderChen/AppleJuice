// 非 macOS 宿主沒有語音合成後端：語音清單為空，合成回報 E_NOTIMPL。
#include "x64arm/speech_synthesis.hpp"

namespace x64arm::speech {
std::vector<Voice> voices() { return {}; }
std::uint32_t synthesize(const Request&, Audio& audio) {
    audio = {};
    return 0x80004001U;
}
}  // namespace x64arm::speech
