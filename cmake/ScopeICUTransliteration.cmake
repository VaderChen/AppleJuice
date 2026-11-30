# 每個客體的 ICU 轉寫登錄表獨立。一般宿主呼叫仍使用 ICU 預設表與原有互斥鎖。
file(READ "${ICU_SOURCE}" source)
set(declaration "static icu::TransliteratorRegistry* registry = nullptr;")
set(replacement [=[
using X64armTransRegistry = icu::TransliteratorRegistry*;
static X64armTransRegistry hostRegistry = nullptr;
static thread_local X64armTransRegistry* selectedRegistry = &hostRegistry;
#define registry (*selectedRegistry)

extern "C" void* x64arm_icu_registry_create() {
    return new(std::nothrow) X64armTransRegistry(nullptr);
}
extern "C" void* x64arm_icu_registry_enter(void* slot) {
    auto* previous = selectedRegistry;
    selectedRegistry = static_cast<X64armTransRegistry*>(slot);
    return previous;
}
extern "C" void x64arm_icu_registry_destroy(void* slot) {
    auto* local = static_cast<X64armTransRegistry*>(slot);
    delete *local;
    delete local;
}
]=])
string(FIND "${source}" "${declaration}" position)
if(position EQUAL -1)
  string(FIND "${source}" "${replacement}" applied)
  if(applied EQUAL -1)
    message(FATAL_ERROR "無法辨識固定版 ICU 轉寫登錄表")
  endif()
  if(NOT DEFINED ICU_OUTPUT)
    return()
  endif()
else()
  string(REPLACE "${declaration}" "${replacement}" source "${source}")
endif()
if(NOT DEFINED ICU_OUTPUT)
  set(ICU_OUTPUT "${ICU_SOURCE}")
endif()
string(RANDOM LENGTH 16 ALPHABET "0123456789abcdef" suffix)
file(WRITE "${ICU_OUTPUT}.${suffix}.tmp" "${source}")
file(RENAME "${ICU_OUTPUT}.${suffix}.tmp" "${ICU_OUTPUT}")
