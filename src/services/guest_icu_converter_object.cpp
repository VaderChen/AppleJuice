#include "icu_converter_object_layout.hpp"

namespace {
using x64arm::icu_converter_object::View;
const View* view(const UConverter* converter) { return reinterpret_cast<const View*>(converter); }
bool ready(const UConverter* converter,UErrorCode* error) {
    if (!error || U_FAILURE(*error)) return false;
    if (converter) return true;
    *error=U_ILLEGAL_ARGUMENT_ERROR;
    return false;
}
}
U_CAPI const char* U_EXPORT2 ucnv_getName(const UConverter* c,UErrorCode* e) {
    return ready(c,e)?reinterpret_cast<const char*>(view(c)+1):nullptr;
}
U_CAPI int32_t U_EXPORT2 ucnv_getCCSID(const UConverter* c,UErrorCode* e) {
    if (!ready(c,e)) return -1;
    if (view(c)->ccsid_status!=U_ZERO_ERROR) *e=view(c)->ccsid_status;
    return view(c)->ccsid;
}
U_CAPI UConverterPlatform U_EXPORT2 ucnv_getPlatform(const UConverter* c,UErrorCode* e) {
    return ready(c,e)?static_cast<UConverterPlatform>(view(c)->platform):UCNV_UNKNOWN;
}
U_CAPI UConverterType U_EXPORT2 ucnv_getType(const UConverter* c) {
    return c?static_cast<UConverterType>(view(c)->type):UCNV_UNSUPPORTED_CONVERTER;
}
U_CAPI int8_t U_EXPORT2 ucnv_getMaxCharSize(const UConverter* c) { return c?view(c)->maximum:0; }
U_CAPI int8_t U_EXPORT2 ucnv_getMinCharSize(const UConverter* c) { return c?view(c)->minimum:0; }
U_CAPI UBool U_EXPORT2 ucnv_isAmbiguous(const UConverter* c) { return c && view(c)->ambiguous; }
U_CAPI UBool U_EXPORT2 ucnv_usesFallback(const UConverter* c) { return c?view(c)->fallback:0; }
U_CAPI UBool U_EXPORT2 ucnv_isFixedWidth(UConverter* c,UErrorCode* e) {
    if (!ready(c,e)) return false;
    if (view(c)->width_status!=U_ZERO_ERROR) *e=view(c)->width_status;
    return view(c)->fixed;
}
