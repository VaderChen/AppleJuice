#pragma once
#include <unicode/ucnv.h>
#include <cstdint>

namespace x64arm::icu_converter_object {
// 客體只持有可直接查詢的欄位；以 NUL 結尾的正式名稱緊接在結構之後。
struct View {
    std::int32_t ccsid, platform, type;
    UErrorCode ccsid_status, width_status;
    std::int8_t minimum, maximum;
    UBool fixed, ambiguous, fallback;
};
}
