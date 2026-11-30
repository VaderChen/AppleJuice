#pragma once
#include <stdint.h>

namespace x64arm::icu_transliteration {
// 設定物件建立時配置；後方緊接已結尾的 UTF-16 識別碼。
struct Identity {
    static constexpr uint32_t signature=0x31524e54;
    uint32_t magic{signature};
    int32_t length{};
};
static_assert(sizeof(Identity)==8);
}
