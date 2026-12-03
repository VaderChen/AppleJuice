/* Cabinet 的兩個版本查詢與內建 DLL 的 RT_VERSION 共用版本元件。 */
#include <stdint.h>
#include "x64arm/windows_version.hpp"

#ifdef __i386__
#define CABINET_CALL __attribute__((stdcall))
#else
#define CABINET_CALL
#endif
#define STRINGIFY_NUMBER_(n) #n
#define STRINGIFY_NUMBER(n) STRINGIFY_NUMBER_(n)

typedef struct {
    uint32_t size, reserved[2], version_ms, version_ls;
} CabinetVersionInfo;

const char *CABINET_CALL GetDllVersion(void) {
    return STRINGIFY_NUMBER(X64ARM_NT_MAJOR_VERSION) "." STRINGIFY_NUMBER(X64ARM_NT_MINOR_VERSION)
           "." STRINGIFY_NUMBER(X64ARM_NT_BUILD_NUMBER) "." STRINGIFY_NUMBER(X64ARM_NT_REVISION);
}

void CABINET_CALL DllGetVersion(CabinetVersionInfo *info) {
    if (info && info->size >= sizeof(*info)) {
        info->version_ms = ((uint32_t)X64ARM_NT_MAJOR_VERSION << 16) | X64ARM_NT_MINOR_VERSION;
        info->version_ls = ((uint32_t)X64ARM_NT_BUILD_NUMBER << 16) | X64ARM_NT_REVISION;
    }
}
