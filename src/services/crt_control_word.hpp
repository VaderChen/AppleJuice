#pragma once

// 實作在 crt_control_word.h，與客體 CRT 常式共用。
namespace x64arm::crt_control_word {
#define X64ARM_CRT_CONTROL_FN constexpr
#include "crt_control_word.h"
#undef X64ARM_CRT_CONTROL_FN
}
