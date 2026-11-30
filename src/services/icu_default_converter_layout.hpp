#pragma once
#include <cstdint>
#include <unicode/ucnv.h>

namespace x64arm::icu_default_converter {
enum class Function {
#define ICU_DEFAULT_FAST(name,count) name,
#define ICU_DEFAULT_API(name,count)
#include "icu_default_converter_services.inc"
#undef ICU_DEFAULT_API
#undef ICU_DEFAULT_FAST
    count
};

struct View {
    std::uint64_t fallback[static_cast<unsigned>(Function::count)];
    char name[UCNV_MAX_CONVERTER_NAME_LENGTH + 1];
    std::uint8_t ascii_utf8;
};
}
