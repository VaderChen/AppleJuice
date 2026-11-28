#pragma once
#include <cstdint>
#include <unicode/ucnv_cb.h>

namespace x64arm {
inline void U_CALLCONV nls_replacement_callback(const void*,UConverterToUnicodeArgs* args,const char*,
                                        std::int32_t,UConverterCallbackReason reason,UErrorCode* status){
    if(reason<=UCNV_IRREGULAR){
        // ICU 部分 DBCS 的單 byte 替代字是 U+001A；Win32 Vista 起固定使用 U+FFFD。
        const UChar replacement=0xfffd;*status=U_ZERO_ERROR;ucnv_cbToUWriteUChars(args,&replacement,1,0,status);
    }
}
}
