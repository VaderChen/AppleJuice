#include "kernel_clock_layout.h"
#include "visible_processors.hpp"
#include "nt_time_bias.h"
#include "host_time_zone.hpp"
#include "registry_direct_write.hpp"
#include "registry_native_status.hpp"
#include "x64arm/registry_store.hpp"
#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/security_descriptor.hpp"
#include "x64arm/system_performance.hpp"
#include "x64arm/unicode.hpp"
#include "crt_os_error.hpp"
#include "windows_locale_data.hpp"
#include "crt_time_format.hpp"
#include "crt_time_storage.hpp"
#include "crt_locale_contexts.hpp"
#include "crt_timezone.hpp"
#include "crt_time_limits.h"
#include "monotonic_clock.hpp"
#include "filetime_calendar.hpp"
#include "windows_math_environment.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <bit>
#include "x64arm/x87_fp.hpp"
extern "C" {
#include "softfloat.h"
}
#include <ctime>
#include <cstdio>
#include <chrono>
#include <charconv>
#include <locale.h>
#include <memory>

namespace x64arm {
std::span<const WindowsServiceDescriptor> time_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        // 自其他群組遷入：處理函式在本檔。
        {"kernel32.dll", "QueryPerformanceCounter", 1},{"kernel32.dll", "QueryPerformanceFrequency", 1},{"kernel32.dll", "GetSystemTimeAsFileTime", 1},{"kernel32.dll", "GetTickCount", 0},
        {"ntdll.dll","RtlCutoverTimeToSystemTime",4},
        {"kernel32.dll","SetTimeZoneInformation",1},{"ntdll.dll","RtlSetTimeZoneInformation",1},{"ntoskrnl.exe","RtlSetTimeZoneInformation",1},
        {"ntoskrnl.exe","ExGetCurrentProcessorCounts",3},{"ntoskrnl.exe","ExGetCurrentProcessorCpuUsage",1},
        {"ndis.sys","NdisGetSystemUpTime",1},{"ndis.sys","NdisGetSystemUpTimeEx",1},
        {"ntoskrnl.exe","KeQueryTickCount",1},{"ntoskrnl.exe","KeQueryTimeIncrement",0},
        {"ntoskrnl.exe","KeQuerySystemTime",1},{"ntoskrnl.exe","KeQuerySystemTimePrecise",1},
        {"ntoskrnl.exe","KeQueryInterruptTime",0},{"ntoskrnl.exe","KeQueryInterruptTimePrecise",1},
        {"ntoskrnl.exe","KeQueryUnbiasedInterruptTime",0},
        {"ntoskrnl.exe","KeQueryPerformanceCounter",1},{"hal.dll","KeQueryPerformanceCounter",1},
        {"vcomp140.dll","omp_get_wtime",0},{"vcomp140.dll","omp_get_wtick",0},
        {"crt","clock",0},
        {"crt","_ftime",1},{"crt","_ftime32",1},{"crt","_ftime64",1},
        {"crt","_ftime_s",1},{"crt","_ftime32_s",1},{"crt","_ftime64_s",1},
        {"crt","_utime",2},{"crt","_utime32",2},{"crt","_utime64",2},
        {"crt","_wutime",2},{"crt","_wutime32",2},{"crt","_wutime64",2},
        {"crt","_futime",2},{"crt","_futime32",2},{"crt","_futime64",2},
        {"crt","_strdate",1},{"crt","_strdate_s",2},{"crt","_wstrdate",1},{"crt","_wstrdate_s",2},
        {"crt","_strtime",1},{"crt","_strtime_s",2},{"crt","_wstrtime",1},{"crt","_wstrtime_s",2},
        {"crt","asctime",1},{"crt","_wasctime",1},{"crt","asctime_s",3},{"crt","_wasctime_s",3},
        {"crt","ctime",1},{"crt","_ctime32",1},{"crt","_ctime64",1},{"crt","ctime_s",3},{"crt","_ctime32_s",3},{"crt","_ctime64_s",3},
        {"crt","_wctime",1},{"crt","_wctime32",1},{"crt","_wctime64",1},{"crt","_wctime_s",3},{"crt","_wctime32_s",3},{"crt","_wctime64_s",3},
        {"msacm32.dll","acmStreamOpen",8},{"msacm32.dll","acmStreamClose",2},{"msacm32.dll","acmStreamSize",4},
        {"msacm32.dll","acmStreamPrepareHeader",3},{"msacm32.dll","acmStreamUnprepareHeader",3},{"msacm32.dll","acmStreamConvert",3},
        {"msacm32.dll","acmStreamReset",2},{"msacm32.dll","acmStreamMessage",4},{"msacm32.dll","acmFormatSuggest",5},
        {"msacm32.dll","acmGetVersion",0},{"msacm32.dll","acmMetrics",3},
        {"msacm32.dll","acmDriverEnum",3},{"msacm32.dll","acmDriverDetailsA",3},{"msacm32.dll","acmDriverDetailsW",3},{"msacm32.dll","acmDriverOpen",3},
        {"msacm32.dll","acmDriverClose",2},{"msacm32.dll","acmDriverID",3},{"msacm32.dll","acmDriverMessage",4},{"msacm32.dll","acmDriverPriority",3},
        {"msacm32.dll","acmDriverAddA",5,0,0,0x18},{"msacm32.dll","acmDriverAddW",5,0,0,0x18},
        {"msacm32.dll","acmDriverRemove",2,0,0,2},
        {"msacm32.dll","acmFormatTagDetailsA",3},{"msacm32.dll","acmFormatTagDetailsW",3},{"msacm32.dll","acmFormatDetailsA",3},{"msacm32.dll","acmFormatDetailsW",3},
        {"msacm32.dll","acmFormatTagEnumA",5},{"msacm32.dll","acmFormatTagEnumW",5},{"msacm32.dll","acmFormatEnumA",5},{"msacm32.dll","acmFormatEnumW",5},
        {"msacm32.dll","acmFilterTagDetailsA",3},{"msacm32.dll","acmFilterTagDetailsW",3},{"msacm32.dll","acmFilterDetailsA",3},{"msacm32.dll","acmFilterDetailsW",3},
        {"msacm32.dll","acmFilterTagEnumA",5},{"msacm32.dll","acmFilterTagEnumW",5},{"msacm32.dll","acmFilterEnumA",5},{"msacm32.dll","acmFilterEnumW",5},
        {"msacm32.dll","acmFormatChooseA",1},{"msacm32.dll","acmFormatChooseW",1},
        {"msacm32.dll","acmFilterChooseA",1},{"msacm32.dll","acmFilterChooseW",1},
        {"msacm32.dll","DriverProc",5,0,0,4},{"msadp32.acm","DriverProc",5,0,0,4},
        {"l3codeca.acm","DriverProc",5,0,0,4},{"msg711.acm","DriverProc",5,0,0,4},
        {"imaadp32.acm","DriverProc",5,0,0,4},{"msgsm32.acm","DriverProc",5,0,0,4},
        {"msacm32.drv","DriverProc",5,0,0,4},{"msacm32.drv","widMessage",5,0,0,3},{"msacm32.drv","wodMessage",5,0,0,3},
        {"midimap.dll","DriverProc",5,0,0,4},{"midimap.dll","modMessage",5,0,0,3},
        {"internal-acm-choice","DialogProc",4,0,0,2},
        {"internal-acm-builtin","acmStreamOpen",8},{"internal-acm-builtin","acmFormatSuggest",5},
        {"crt","_gmtime64",1},{"crt","_localtime64",1},{"crt","_gmtime64_s",2},{"crt","_localtime64_s",2},
        {"crt","_mkgmtime64",1},{"crt","_mktime64",1},{"crt","_time64",1},{"crt","_difftime64",2,3},
        {"crt","time",1},{"crt","_time32",1},{"crt","gmtime",1},{"crt","localtime",1},
        {"crt","gmtime_s",2},{"crt","localtime_s",2},{"crt","_gmtime32",1},{"crt","_localtime32",1},
        {"crt","_gmtime32_s",2},{"crt","_localtime32_s",2},{"crt","mktime",1},{"crt","_mkgmtime",1},
        {"crt","_mktime32",1},{"crt","_mkgmtime32",1},{"crt","_getsystime",1},{"crt","_setsystime",2},{"crt","difftime",2,3},{"crt","_difftime32",2},
        {"crt","strftime",4},{"crt","_tzset",0},{"crt","__timezone",0},{"crt","__daylight",0},{"crt","__tzname",0},{"crt","_get_tzname",4},{"crt","_get_timezone",1},{"crt","_get_daylight",1},{"crt","_get_dstbias",1},
        {"crt","wcsftime",4},{"crt","_Strftime",5},{"crt","_Wcsftime",5},
        {"crt","_strftime_l",5},{"crt","_wcsftime_l",5},{"crt","_Strftime_l",6},{"crt","_Wcsftime_l",6},
        {"crt","_Getdays",0},{"crt","_Getmonths",0},{"crt","_W_Getdays",0},{"crt","_W_Getmonths",0},
        {"crt","_Gettnames",0},{"crt","_W_Gettnames",0},
        {"kernel32.dll","SystemTimeToTzSpecificLocalTime",3},{"kernel32.dll","TzSpecificLocalTimeToSystemTime",3},{"kernel32.dll","SystemTimeToTzSpecificLocalTimeEx",3},{"kernel32.dll","TzSpecificLocalTimeToSystemTimeEx",3},
        {"kernel32.dll","GetSystemTimes",3},{"kernel32.dll","QueryIdleProcessorCycleTime",2},{"kernel32.dll","QueryIdleProcessorCycleTimeEx",3,0,0,0x1},{"kernel32.dll","GetDynamicTimeZoneInformation",1},{"kernel32.dll","GetTimeZoneInformation",1},{"kernel32.dll","GetDaylightFlag",0},{"kernel32.dll","GetTimeZoneInformationForYear",3},
        {"advapi32.dll","EnumDynamicTimeZoneInformation",2},{"advapi32.dll","GetDynamicTimeZoneInformationEffectiveYears",3},{"kernel32.dll","GetSystemTime",1},{"kernel32.dll","GetLocalTime",1}
        ,{"kernel32.dll","SetSystemTime",1},{"kernel32.dll","SetLocalTime",1},{"kernel32.dll","GetSystemTimeAdjustment",3},{"kernel32.dll","SetSystemTimeAdjustment",2}
        ,{"kernel32.dll","FileTimeToLocalFileTime",2},{"kernel32.dll","LocalFileTimeToFileTime",2}
        ,{"kernel32.dll","FileTimeToSystemTime",2},{"kernel32.dll","SystemTimeToFileTime",2},{"kernel32.dll","CompareFileTime",2}
        ,{"kernel32.dll","FileTimeToDosDateTime",3},{"kernel32.dll","DosDateTimeToFileTime",3}
        ,{"kernel32.dll","QueryUnbiasedInterruptTime",1},{"kernel32.dll","QueryUnbiasedInterruptTimePrecise",1},{"kernel32.dll","QueryInterruptTime",1},{"kernel32.dll","QueryInterruptTimePrecise",1},{"kernel32.dll","GetTickCount64",0},{"kernel32.dll","GetSystemTimePreciseAsFileTime",1}
        ,{"winmm.dll","waveOutGetErrorTextA",3},{"winmm.dll","waveOutGetErrorTextW",3},{"winmm.dll","waveInGetErrorTextA",3},{"winmm.dll","waveInGetErrorTextW",3}
        ,{"winmm.dll","midiOutGetErrorTextA",3},{"winmm.dll","midiOutGetErrorTextW",3},{"winmm.dll","midiInGetErrorTextA",3},{"winmm.dll","midiInGetErrorTextW",3}
        ,{"winmm.dll","waveOutGetNumDevs",0},{"winmm.dll","waveOutGetDevCapsA",3},{"winmm.dll","waveOutGetDevCapsW",3}
        ,{"winmm.dll","waveOutOpen",6},{"winmm.dll","waveOutClose",1},{"winmm.dll","waveOutGetID",2}
        ,{"winmm.dll","waveOutPrepareHeader",3},{"winmm.dll","waveOutUnprepareHeader",3},{"winmm.dll","waveOutWrite",3}
        ,{"winmm.dll","waveOutPause",1},{"winmm.dll","waveOutRestart",1},{"winmm.dll","waveOutReset",1}
        ,{"winmm.dll","waveOutGetPosition",3},{"winmm.dll","waveOutGetVolume",2},{"winmm.dll","waveOutSetVolume",2}
        ,{"winmm.dll","waveOutMessage",4,0,0,2}
        ,{"winmm.dll","waveOutGetPitch",2},{"winmm.dll","waveOutSetPitch",2,0,0,2},{"winmm.dll","waveOutGetPlaybackRate",2},{"winmm.dll","waveOutSetPlaybackRate",2,0,0,2},{"winmm.dll","waveOutBreakLoop",1}
        ,{"winmm.dll","PlaySoundA",3,0,0,4},{"winmm.dll","PlaySoundW",3,0,0,4}
        ,{"winmm.dll","sndPlaySoundA",2,0,0,2},{"winmm.dll","sndPlaySoundW",2,0,0,2}
        ,{"winmm.dll","waveInGetNumDevs",0},{"winmm.dll","waveInGetDevCapsA",3},{"winmm.dll","waveInGetDevCapsW",3}
        ,{"winmm.dll","waveInOpen",6},{"winmm.dll","waveInClose",1},{"winmm.dll","waveInGetID",2}
        ,{"winmm.dll","waveInPrepareHeader",3},{"winmm.dll","waveInUnprepareHeader",3},{"winmm.dll","waveInAddBuffer",3}
        ,{"winmm.dll","waveInStart",1},{"winmm.dll","waveInStop",1},{"winmm.dll","waveInReset",1},{"winmm.dll","waveInGetPosition",3}
        ,{"winmm.dll","waveInMessage",4,0,0,2}
        ,{"winmm.dll","auxGetNumDevs",0},{"winmm.dll","auxGetDevCapsA",3,0,0,4},{"winmm.dll","auxGetDevCapsW",3,0,0,4}
        ,{"winmm.dll","auxGetVolume",2,0,0,1},{"winmm.dll","auxSetVolume",2,0,0,3},{"winmm.dll","auxOutMessage",4,0,0,3}
        ,{"winmm.dll","mixerGetNumDevs",0},{"winmm.dll","mixerGetDevCapsA",3,0,0,4},{"winmm.dll","mixerGetDevCapsW",3,0,0,4}
        ,{"winmm.dll","mixerOpen",5,0,0,18},{"winmm.dll","mixerClose",1},{"winmm.dll","mixerGetID",3,0,0,4},{"winmm.dll","mixerMessage",4,0,0,2}
        ,{"winmm.dll","mixerGetLineInfoA",3,0,0,4},{"winmm.dll","mixerGetLineInfoW",3,0,0,4}
        ,{"winmm.dll","mixerGetLineControlsA",3,0,0,4},{"winmm.dll","mixerGetLineControlsW",3,0,0,4}
        ,{"winmm.dll","mixerGetControlDetailsA",3,0,0,4},{"winmm.dll","mixerGetControlDetailsW",3,0,0,4},{"winmm.dll","mixerSetControlDetails",3,0,0,4}
        ,{"winmm.dll","midiOutGetNumDevs",0},{"winmm.dll","midiOutGetDevCapsA",3},{"winmm.dll","midiOutGetDevCapsW",3}
        ,{"winmm.dll","midiOutOpen",5},{"winmm.dll","midiOutClose",1},{"winmm.dll","midiOutGetID",2}
        ,{"winmm.dll","midiOutShortMsg",2},{"winmm.dll","midiOutLongMsg",3},{"winmm.dll","midiOutReset",1}
        ,{"winmm.dll","midiOutPrepareHeader",3},{"winmm.dll","midiOutUnprepareHeader",3}
        ,{"winmm.dll","midiOutGetVolume",2},{"winmm.dll","midiOutSetVolume",2}
        ,{"winmm.dll","midiStreamOpen",6},{"winmm.dll","midiStreamClose",1},{"winmm.dll","midiStreamOut",3}
        ,{"winmm.dll","midiStreamPause",1},{"winmm.dll","midiStreamRestart",1},{"winmm.dll","midiStreamStop",1}
        ,{"winmm.dll","midiStreamPosition",3},{"winmm.dll","midiStreamProperty",3}
        ,{"winmm.dll","midiInGetNumDevs",0},{"winmm.dll","midiInGetDevCapsA",3},{"winmm.dll","midiInGetDevCapsW",3}
        ,{"winmm.dll","midiInOpen",5},{"winmm.dll","midiInClose",1},{"winmm.dll","midiInGetID",2}
        ,{"winmm.dll","midiInPrepareHeader",3},{"winmm.dll","midiInUnprepareHeader",3},{"winmm.dll","midiInAddBuffer",3}
        ,{"winmm.dll","midiInStart",1},{"winmm.dll","midiInStop",1},{"winmm.dll","midiInReset",1}
        ,{"winmm.dll","midiInMessage",4,0,0,0x2},{"winmm.dll","midiOutMessage",4,0,0,0x2},{"winmm.dll","midiConnect",3},{"winmm.dll","midiDisconnect",3}
        ,{"winmm.dll","midiOutCachePatches",4,0,0,0xa},{"winmm.dll","midiOutCacheDrumPatches",4,0,0,0xa}
        ,{"winmm.dll","timeGetTime",0},{"winmm.dll","timeGetDevCaps",2},{"winmm.dll","timeGetSystemTime",2,0,0,2},{"winmm.dll","mmsystemGetVersion",0}
        ,{"winmm.dll","timeSetEvent",5},{"winmm.dll","timeKillEvent",1}
        ,{"winmm.dll","timeBeginPeriod",1},{"winmm.dll","timeEndPeriod",1}
        ,{"winmm.dll","mmioOpenA",3},{"winmm.dll","mmioOpenW",3},{"winmm.dll","mmioClose",2}
        ,{"winmm.dll","mmioGetInfo",3},{"winmm.dll","mmioSetInfo",3},{"winmm.dll","mmioAdvance",3}
        ,{"winmm.dll","mmioRead",3},{"winmm.dll","mmioWrite",3},{"winmm.dll","mmioSeek",3}
        ,{"winmm.dll","mmioDescend",4},{"winmm.dll","mmioAscend",3},{"winmm.dll","mmioCreateChunk",3}
        ,{"winmm.dll","mmioInstallIOProcA",3},{"winmm.dll","mmioInstallIOProcW",3},{"winmm.dll","mmioSendMessage",4,0,0,2}
        ,{"winmm.dll","mmioRenameA",4},{"winmm.dll","mmioRenameW",4},{"winmm.dll","mmioSetBuffer",4,0,0,0xc},{"winmm.dll","mmioFlush",2,0,0,2}
        ,{"winmm.dll","mmioStringToFOURCCA",2,0,0,2},{"winmm.dll","mmioStringToFOURCCW",2,0,0,2}
    };
    static const auto versions=[]{
        std::vector<WindowsServiceDescriptor> rows(std::begin(table),std::end(table));
        const auto add=[&](std::string_view dll,unsigned version){
            for(const auto name:{"_Getdays","_Getmonths","_Gettnames"})rows.push_back({dll,name,0,0,0,0,true});
            rows.push_back({dll,"_Strftime",5,0,0,0,true});
            for(const auto name:{"strftime","wcsftime"})rows.push_back({dll,name,4,0,0,0,true});
            if(version>=80 || dll=="msvcrt.dll")
                for(const auto name:{"_strftime_l","_wcsftime_l"})rows.push_back({dll,name,5,0,0,0,true});
            if(version>=110){
                for(const auto name:{"_W_Getdays","_W_Getmonths","_W_Gettnames"})rows.push_back({dll,name,0,0,0,0,true});
                rows.push_back({dll,"_Wcsftime",5,0,0,0,true});
            }
        };
        for(const auto& owner:crt_locale_exports::providers)add(owner.module,owner.version);
        add("ucrtbase.dll",140);
        return rows;
    }();
    return versions;
}
namespace {
constexpr std::array<int std::tm::*,9> fields{&std::tm::tm_sec,&std::tm::tm_min,&std::tm::tm_hour,&std::tm::tm_mday,
    &std::tm::tm_mon,&std::tm::tm_year,&std::tm::tm_wday,&std::tm::tm_yday,&std::tm::tm_isdst};
std::tm read_tm(const GuestMemory& memory,std::uint64_t address) {
    memory.check(GuestAddress{address},36,Access::Read); std::tm result{};
    for (std::size_t i=0;i<fields.size();++i) result.*fields[i]=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{address+i*4},32)));
    return result;
}
void write_tm(GuestMemory& memory,std::uint64_t address,const std::tm& value) {
    memory.check(GuestAddress{address},36,Access::Write);
    for (std::size_t i=0;i<fields.size();++i) memory.store(GuestAddress{address+i*4},32,static_cast<std::uint32_t>(value.*fields[i]));
}
std::optional<std::int64_t> normalize_crt_tm(std::tm& value,std::int64_t maximum){
    const auto seconds=::timegm(&value);
    if(seconds<0 || seconds>maximum)return {};
    return static_cast<std::int64_t>(seconds);
}
std::int64_t read_time_value(const GuestMemory& memory,std::uint64_t address,bool narrow){
    if(!address)return -1;
    return narrow?static_cast<std::int64_t>(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{address},32)))):std::bit_cast<std::int64_t>(memory.load(GuestAddress{address},64));
}
bool crt_calendar(std::int64_t seconds,std::int64_t maximum,std::tm& value){
    const auto stamp=static_cast<std::time_t>(seconds);return seconds>=0 && seconds<=maximum && ::gmtime_r(&stamp,&value);
}
using filetime_calendar::valid_date; // 與 worker 本地路徑共用（filetime_calendar.hpp）
using SystemTime=std::array<unsigned,8>;
SystemTime system_time(const GuestMemory& memory,std::uint64_t address){SystemTime result{};for(unsigned i=0;i<8;++i)result[i]=static_cast<unsigned>(memory.load(GuestAddress{address+i*2},16));return result;}
std::optional<std::int64_t> system_seconds(const SystemTime& f){
    // 與檔案時間換算共用整數算式（filetime_calendar.hpp）：宿主 timegm 對 1900 年以前回 -1。
    return filetime_calendar::unix_seconds(f);
}
struct Zone {std::int64_t bias{},standard_bias{},daylight_bias{};SystemTime standard{},daylight{};};
std::optional<std::int64_t> transition(SystemTime date,unsigned year){
    if(!date[0]){
        if(date[1]<1 || date[1]>12 || date[2]>6 || date[3]<1 || date[3]>5)return {};
        const auto ordinal=date[3];date[0]=year;date[3]=1;const auto first=system_seconds(date);if(!first)return {};
        const auto stamp=static_cast<std::time_t>(*first);std::tm value{};if(!::gmtime_r(&stamp,&value))return {};
        date[3]=1+(date[2]+7-static_cast<unsigned>(value.tm_wday))%7+7*(ordinal-1);
        while(!valid_date(year,date[1],date[3],0,0,0) && date[3]>7)date[3]-=7;
    }
    return system_seconds(date);
}
// 固定日期直接換算；循環規則沿用時區轉換的「月份中第幾個星期幾」算法。
std::optional<std::int64_t> cutover_time(const SystemTime& rule,std::int64_t current,bool this_year){
    constexpr std::int64_t epoch=11644473600, ticks_per_second=10000000;
    unsigned year=rule[0];
    if(!year){
        if(current<0)return {};
        const auto stamp=static_cast<std::time_t>(current/ticks_per_second-epoch);
        std::tm date{};
        if(!::gmtime_r(&stamp,&date))return {};
        year=static_cast<unsigned>(date.tm_year+1900);
    }
    const auto ticks=[&](unsigned candidate)->std::optional<std::int64_t>{
        const auto seconds=transition(rule,candidate);
        if(!seconds)return {};
        return (*seconds+epoch)*ticks_per_second+rule[7]*INT64_C(10000);
    };
    const auto candidate=ticks(year);
    if(!candidate || rule[0] || this_year || *candidate>=current)return candidate;
    return ticks(year+1);
}
#include "windows_time_zone.inc"
void write_system_time(GuestMemory& memory,std::uint64_t address,const std::tm& value,unsigned milliseconds){
    const auto out=filetime_calendar::system_time_fields(value,milliseconds);
    memory.check(GuestAddress{address},16,Access::Write);for(unsigned i=0;i<8;++i)memory.store(GuestAddress{address+i*2},16,out[i]);
}

// CRT 的時區名稱與狀態共用一塊客體儲存：標準與夏令名稱各 64 位元組（與 UCRT 的預設緩衝區相同），最後一個位元組記錄
// 首次本地時間轉換時採用的來源。
constexpr unsigned crt_zone_name_bytes=64,crt_zone_state=2*crt_zone_name_bytes;
enum class CrtZoneSource : std::uint8_t {Unset,Environment,System};
// 夏令時間的起訖：TZ 環境變數採美國規則，未設定 TZ 時採系統時區的規則。
struct CrtZone {crt_time::Timezone base;std::optional<Zone> rules;};
struct CrtZoneSetting {
    std::string_view standard="UTC",summer="UTC";
    std::int32_t west{};
    bool daylight{};
};
CrtZoneSetting parse_crt_timezone(std::string_view text){
    // 標準名稱、相對 UTC 的時分秒，以及可省略的夏令名稱。未設定時使用客體系統的 UTC。
    if(text.size()<4)return {};
    const auto standard=text.substr(0,3);
    text.remove_prefix(3);
    const bool east=text.starts_with('-');
    if(east || text.starts_with('+'))text.remove_prefix(1);
    const auto component=[&](int& number,int maximum){
        if(text.empty() || text.front()<'0' || text.front()>'9')return false;
        const auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),number);
        if(ec!=std::errc{} || number>maximum)return false;
        text.remove_prefix(static_cast<std::size_t>(end-text.data()));
        return true;
    };
    int hours=0,minutes=0,seconds=0;
    if(!component(hours,24))return {};
    if(text.starts_with(':')){
        text.remove_prefix(1);if(!component(minutes,59))return {};
        if(text.starts_with(':')){text.remove_prefix(1);if(!component(seconds,59))return {};}
    }
    if(!text.empty() && text.size()!=3)return {};
    return {standard,text,(east?-1:1)*(hours*3600+minutes*60+seconds),!text.empty()};
}

bool crt_local_calendar(std::int64_t utc,const CrtZone& local,std::tm& value){
    const auto& zone=local.base;
    auto stamp=static_cast<std::time_t>(utc-zone.west);
    if(!::gmtime_r(&stamp,&value))return false;
    if(!zone.daylight)return true;
    const auto year=static_cast<unsigned>(value.tm_year+1900);
    // TZ 指定夏令名稱時 CRT 採美國規則。起點為標準時間 02:00，終點為夏令時間 02:00。
    const bool modern=year>=2007;
    const auto start=transition(local.rules?local.rules->daylight:SystemTime{0,modern?3U:4U,0,modern?2U:1U,2,0,0,0},year);
    const auto end=transition(local.rules?local.rules->standard:SystemTime{0,modern?11U:10U,0,modern?1U:5U,2,0,0,0},year);
    if(!start || !end)return false;
    // 南半球的夏令時間跨年，起點晚於終點。
    const auto finish=*end+zone.bias;
    if(*start<finish?stamp>=*start && stamp<finish:stamp>=*start || stamp<finish){
        stamp-=zone.bias;
        if(!::gmtime_r(&stamp,&value))return false;
        value.tm_isdst=1;
    }
    return true;
}
std::optional<std::int64_t> crt_local_epoch(std::tm& value,std::int64_t maximum,const CrtZone& local){
    const auto& zone=local.base;
    const int requested=value.tm_isdst;
    const auto civil=::timegm(&value);
    auto utc=static_cast<std::int64_t>(civil)+zone.west;
    if(zone.daylight){
        std::tm candidate{};
        if(!crt_local_calendar(utc,local,candidate))return {};
        if(requested>0 || (requested<0 && candidate.tm_isdst))utc+=zone.bias;
    }
    if(utc<0 || utc>maximum || !crt_local_calendar(utc,local,value))return {};
    return utc;
}
}

MachineTimeZone WindowsServices::current_time_zone() const {
    if(runtime_.machine_clock)return runtime_.machine_clock->time_zone().value_or(utc_time_zone());
    return registry_time_zone(runtime_.registry).value_or(utc_time_zone());
}
void WindowsServices::initialize_machine_time_zone() {
    if(runtime_.machine_clock && !runtime_.machine_clock->time_zone_revision())
    {
        // 登錄中已設定的時區優先；沒有設定時宿主時鐘沿用宿主的時區，虛擬時鐘維持 UTC。
        auto zone=registry_time_zone(runtime_.registry);
        if(!zone && runtime_.host_clock)zone=host_time_zone::current();
        if(zone && valid_zone(decode_time_zone(*zone)))runtime_.machine_clock->set_time_zone(*zone,true);
    }
}
void WindowsServices::update_time_zone_page(GuestMemory& memory,std::uint64_t filetime,bool force) {
    const auto revision=runtime_.machine_clock?runtime_.machine_clock->time_zone_revision():
        static_cast<std::uint64_t>(runtime_.registry.keys.contains(time_zone_key));
    if(!revision && !force)return;
    const auto base=windows_address_layout::shared_user_data;
    const auto stamp=static_cast<std::uint32_t>(revision);
    if(!force && memory.load(GuestAddress{base+0x25c},32)==stamp &&
       filetime>=memory.load(GuestAddress{base+0x3c8},64) && filetime<memory.load(GuestAddress{base+0x3d0},64))return;
    const auto utc=filetime_to_milliseconds(filetime);
    const auto phase=zone_period(utc,decode_time_zone(current_time_zone()));
    if(!phase)return;
    const auto bias=static_cast<std::uint64_t>(phase->bias*INT64_C(600000000));
    const std::array<std::uint32_t,3> count{static_cast<std::uint32_t>(bias),static_cast<std::uint32_t>(bias>>32),static_cast<std::uint32_t>(bias>>32)};
    const std::array<std::uint64_t,2> interval{milliseconds_to_filetime(phase->begin),milliseconds_to_filetime(phase->end)};
    memory.update_readonly(GuestAddress{base+0x20},std::bit_cast<std::array<std::uint8_t,12>>(count));
    memory.update_readonly(GuestAddress{base+0x240},std::bit_cast<std::array<std::uint8_t,4>>(phase->id));
    memory.update_readonly(GuestAddress{base+0x3c8},std::bit_cast<std::array<std::uint8_t,16>>(interval));
    memory.update_readonly(GuestAddress{base+0x25c},std::bit_cast<std::array<std::uint8_t,4>>(stamp));
}
void WindowsServices::initialize_crt_timezone_names(GuestMemory& memory){
    const unsigned width=x86_?4U:8U;
    std::array<std::uint8_t,crt_zone_state+1> bytes{};
    for(const auto at:{0U,crt_zone_name_bytes}){bytes[at]='U';bytes[at+1]='T';bytes[at+2]='C';}
    runtime_.timezone_name=runtime_allocate(memory,bytes);
    for(unsigned i=0;i<2;++i)
        memory.store(GuestAddress{runtime_base_.value+crt_time::names_offset+i*width},
                     static_cast<std::uint8_t>(width*8),runtime_.timezone_name+i*crt_zone_name_bytes);
}

void WindowsServices::refresh_crt_timezone(GuestMemory& memory,bool force){
    const auto storage=runtime_.timezone_name;
    if(!force && memory.load(GuestAddress{storage+crt_zone_state},8))return;
    const auto env=crt_environment_value(memory,u"TZ",false);
    const auto text=env?read_ansi(memory,env):std::string{};
    std::array<std::uint8_t,crt_zone_state+1> bytes{};
    if(text.empty()){
        // 未設定 TZ：與 GetTimeZoneInformation 同一份系統時區。
        const auto data=current_time_zone();const auto zone=decode_time_zone(data);
        const auto name=[&](unsigned from,unsigned to){
            std::u16string value;for(unsigned i=0;i<32;++i){const auto c=static_cast<char16_t>(data[from+2*i]|(data[from+2*i+1]<<8));if(!c)break;value.push_back(c);}
            const auto narrow=utf16_to_ansi(value);std::copy_n(narrow.begin(),std::min<std::size_t>(narrow.size(),crt_zone_name_bytes-1),bytes.begin()+to);
        };
        name(4,0);name(88,crt_zone_name_bytes);bytes[crt_zone_state]=static_cast<std::uint8_t>(CrtZoneSource::System);
        const bool summer=zone.daylight[1] && zone.daylight_bias;
        memory.write(GuestAddress{storage},bytes);
        memory.store(GuestAddress{runtime_base_.value+crt_time::timezone_offset},32,static_cast<std::uint32_t>((zone.bias+(zone.standard[1]?zone.standard_bias:0))*60));
        memory.store(GuestAddress{runtime_base_.value+crt_time::daylight_offset},32,summer);
        memory.store(GuestAddress{runtime_base_.value+crt_time::dstbias_offset},32,summer?static_cast<std::uint32_t>((zone.daylight_bias-zone.standard_bias)*60):0U);
        return;
    }
    const auto setting=parse_crt_timezone(text);
    std::copy(setting.standard.begin(),setting.standard.end(),bytes.begin());
    std::copy(setting.summer.begin(),setting.summer.end(),bytes.begin()+crt_zone_name_bytes);
    bytes[crt_zone_state]=static_cast<std::uint8_t>(CrtZoneSource::Environment);
    memory.write(GuestAddress{storage},bytes);
    memory.store(GuestAddress{runtime_base_.value+crt_time::timezone_offset},32,static_cast<std::uint32_t>(setting.west));
    memory.store(GuestAddress{runtime_base_.value+crt_time::daylight_offset},32,setting.daylight);
    memory.store(GuestAddress{runtime_base_.value+crt_time::dstbias_offset},32,setting.daylight?static_cast<std::uint32_t>(-3600):0U);
}
std::optional<std::uint32_t> WindowsServices::invoke_time(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    if(service.symbol=="NdisGetSystemUpTime" || service.symbol=="NdisGetSystemUpTimeEx"){
        const WindowsCall call(state,memory,service);
        memory.store(GuestAddress{call(0)},service.symbol.ends_with("Ex")?64:32,runtime_.system_time_state().monotonic/10000);
        call.return_to(state,0);
        return std::nullopt;
    }
    if(service.family=="hal.dll" || (service.family=="ntoskrnl.exe" && service.symbol.starts_with("KeQuery"))){
        const WindowsCall call(state,memory,service);
        const auto name=service.symbol;
        if(name=="KeQueryTimeIncrement"){
            call.return_to(state,X64ARM_KERNEL_TICK_INCREMENT);
            return std::nullopt;
        }
        // 精確查詢與 QPC 使用同一份快照，虛擬時鐘沿用客體的指令時間。
        const auto time=runtime_.system_time_state();
        if(name=="KeQuerySystemTime" || name=="KeQuerySystemTimePrecise"){
            // 一般查詢取上次計時器中斷的時間，時間調整亦按同一個比率換算。
            const auto elapsed=time.monotonic%X64ARM_KERNEL_TICK_INCREMENT;
            const auto fraction=time.disabled?elapsed:elapsed*time.adjustment/time.increment;
            const auto wall=name=="KeQuerySystemTimePrecise"?time.filetime:time.filetime-std::min(fraction,time.filetime);
            memory.store(GuestAddress{call(0)},64,wall);
            call.return_to(state,0);
        }else if(name=="KeQueryTickCount"){
            memory.store(GuestAddress{call(0)},64,time.monotonic/X64ARM_KERNEL_TICK_INCREMENT);
            call.return_to(state,0);
        }else{
            auto ticks=time.monotonic;
            if(name=="KeQueryPerformanceCounter"){
                if(call(0))memory.store(GuestAddress{call(0)},64,memory.load(GuestAddress{0x7ffe0300},64));
            }else if(name=="KeQueryInterruptTimePrecise"){
                memory.store(GuestAddress{call(0)},64,ticks);
            }else{
                if(name=="KeQueryUnbiasedInterruptTime" && runtime_.host_clock)ticks=detail::unbiased_ticks();
                ticks-=ticks%X64ARM_KERNEL_TICK_INCREMENT;
            }
            call.return_to(state,ticks,true);
        }
        return std::nullopt;
    }
    if(service.symbol=="RtlCutoverTimeToSystemTime"){
        const WindowsCall call(state,memory,service);
        // TIME_FIELDS 的 Weekday 在最後一欄；SYSTEMTIME 的 Weekday 在 Day 前面。
        const auto f=system_time(memory,call(0));
        const SystemTime rule{f[0],f[1],f[7],f[2],f[3],f[4],f[5],f[6]};
        const auto current=std::bit_cast<std::int64_t>(memory.load(GuestAddress{call(2)},64));
        const auto candidate=cutover_time(rule,current,static_cast<std::uint8_t>(call(3))!=0);
        if(candidate)memory.store(GuestAddress{call(1)},64,static_cast<std::uint64_t>(*candidate));
        // 固定日期即使已經過去也寫入其絕對時間，並以 FALSE 回報。
        call.return_to(state,candidate && (!rule[0] || *candidate>=current));
        return std::nullopt;
    }
    if(service.family=="vcomp140.dll"){
        const WindowsCall call(state,memory,service);
        const auto frequency=memory.load(GuestAddress{0x7ffe0300},64);
        const auto count=service.symbol=="omp_get_wtime"?runtime_.clock_ticks:1;
        windows_floating_return(state,x86_,static_cast<double>(count)/static_cast<double>(frequency),false);
        call.return_to(state,0);
        return std::nullopt;
    }
    // 入口已同步共享時鐘。這組只做整數運算及客體讀寫，不依賴宿主浮點環境。
    // 原通用 provider 仍供關閉政策時對照；ABI、返回寬度及故障順序一致。
    if(service.symbol=="QueryPerformanceCounter" || service.symbol=="QueryPerformanceFrequency" ||
       service.symbol=="GetSystemTimeAsFileTime" || service.symbol=="GetTickCount"){
        const WindowsCall call(state,memory,service);std::uint64_t result=0;
        if(service.symbol=="QueryPerformanceCounter" || service.symbol=="QueryPerformanceFrequency"){
            memory.store(GuestAddress{call(0)},64,service.symbol=="QueryPerformanceFrequency"?10000000:runtime_.clock_ticks);
            result=1;
        }else if(service.symbol=="GetSystemTimeAsFileTime")memory.store(GuestAddress{call(0)},64,runtime_.system_filetime());
        else result=static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
        call.return_to(state,result);return std::nullopt;
    }
    if(service.symbol=="SetTimeZoneInformation" || service.symbol=="RtlSetTimeZoneInformation"){
        const WindowsCall call(state,memory,service);
        const bool native=service.symbol=="RtlSetTimeZoneInformation";
        const auto finish=[&](std::uint32_t code){
            if(!native && code)last_error_=code;
            call.return_to(state,native?registry_native_status(code):static_cast<std::uint32_t>(!code));
            return std::optional<std::uint32_t>{};
        };
        try{
            if(!call(0))return finish(native?998:87);
            MachineTimeZone data{};
            memory.read(GuestAddress{call(0)},std::span(data).first(172));
            if(native)reorder_zone_dates(data,false);
            data[428]=1; // 傳統設定提供固定換季規則，停用逐年資料。
            const auto zone=decode_time_zone(data);
            if(!valid_zone(zone))return finish(87);
            refresh_file_security_context();
            if(!runtime_.token_objects.at(effective_token_id()).has_privilege(34,true))return finish(1314);
            const auto now=runtime_.system_filetime();
            const auto phase=zone_period(filetime_to_milliseconds(now),zone);
            if(!phase)return finish(87);
            {
                RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_);
                if(transaction.error)return finish(transaction.error);
                auto previous=runtime_.registry;
                try{
                    save_time_zone(runtime_.registry,data,phase->bias,now);
                    const auto commit=[&](){return transaction.commit();};
                    const auto error=runtime_.machine_clock?runtime_.machine_clock->set_time_zone(data,false,commit):commit();
                    if(error){runtime_.registry=std::move(previous);return finish(error);}
                }catch(...){runtime_.registry=std::move(previous);throw;}
            }
            update_time_zone_page(memory,now,true);
            poll_registry_notifications(true,time_zone_key,5);
            return finish(0);
        }catch(const SecurityDescriptorError& error){return finish(error.code);}
         catch(const MemoryFault&){return finish(998);}
         catch(const std::bad_alloc&){return finish(8);}
    }
    const bool crt_system_time=service.symbol=="_setsystime";
    if(crt_system_time || service.symbol=="SetSystemTime" || service.symbol=="SetLocalTime" ||
       service.symbol=="GetSystemTimeAdjustment" || service.symbol=="SetSystemTimeAdjustment"){
        const WindowsCall call(state,memory,service);
        const auto finish=[&](unsigned value,unsigned error=0){
            if(error)last_error_=error;
            call.return_to(state,crt_system_time?error:value);
            return std::optional<std::uint32_t>{};
        };
        try{
        if(service.symbol=="GetSystemTimeAdjustment"){
            for(unsigned i=0;i<3;++i)if(!call(i))return finish(0,87);
            for(unsigned i=0;i<3;++i)memory.check(GuestAddress{call(i)},4,Access::Write);
            const auto time=runtime_.system_time_state();memory.store(GuestAddress{call(0)},32,time.adjustment);
            memory.store(GuestAddress{call(1)},32,time.increment);
            memory.store(GuestAddress{call(2)},32,time.disabled);return finish(1);
        }
        SystemTime legacy_fields{};
        if(crt_system_time){
            if(!call(0))return finish(0,87);
            const auto original=read_tm(memory,call(0));
            auto local=original;
            if(!normalize_crt_tm(local,INT32_MAX)){
                memory.store(GuestAddress{runtime_.errno_cell},32,22);
                local=original;
            }else write_tm(memory,call(0),local);
            const auto word=[](std::int64_t value){return static_cast<std::uint16_t>(value);};
            legacy_fields={word(static_cast<std::int64_t>(local.tm_year)+1900),
                           word(static_cast<std::int64_t>(local.tm_mon)+1),
                           word(local.tm_wday),word(local.tm_mday),word(local.tm_hour),
                           word(local.tm_min),word(local.tm_sec),static_cast<std::uint16_t>(call(1))};
        }
        refresh_file_security_context();
        const auto& token=runtime_.token_objects.at(effective_token_id());
        const bool setting=crt_system_time || service.symbol=="SetSystemTime" || service.symbol=="SetLocalTime";
        if(!token.has_privilege(12,!setting))return finish(0,1314);
        auto now=runtime_.system_filetime();
        if(setting){
            auto time_fields=legacy_fields;
            if(!crt_system_time){
                if(!call(0))return finish(0,87);
                memory.check(GuestAddress{call(0)},16,Access::Read);
                time_fields=system_time(memory,call(0));
            }
            auto seconds=system_seconds(time_fields);
            if(seconds && (crt_system_time || service.symbol=="SetLocalTime"))
                seconds=zone_utc(*seconds,decode_time_zone(current_time_zone()),time_fields[7]);
            if(!seconds || *seconds < -INT64_C(11644473600))return finish(0,87);
            const auto value=static_cast<std::uint64_t>(*seconds+INT64_C(11644473600));
            if(value>INT64_MAX/10000000U)return finish(0,87);
            now=value*10000000U+time_fields[7]*10000U;if(now>INT64_MAX)return finish(0,87);
            if(runtime_.machine_clock)runtime_.machine_clock->set_time(runtime_.clock_ticks,now);
        }else{
            const auto adjustment=static_cast<std::uint32_t>(call(0));const bool disabled=static_cast<std::uint32_t>(call(1))!=0;
            if(runtime_.machine_clock)runtime_.machine_clock->set_adjustment(runtime_.clock_ticks,adjustment,disabled);
            runtime_.system_time_adjustment_disabled=disabled;
            runtime_.system_time_adjustment=disabled?runtime_.system_time_increment:adjustment;
        }
        if(runtime_.machine_clock){const auto time=runtime_.system_time_state();now=time.filetime;runtime_.system_time_increment=time.increment;runtime_.system_time_adjustment=time.adjustment;runtime_.system_time_adjustment_disabled=time.disabled;}
        // 僅修改 Windows 虛擬 UTC，單調時計、QPC、CPU 計時及宿主時鐘均保留。
        runtime_.filetime_base=now-runtime_.clock_ticks;
        runtime_.system_time_anchor_ticks=runtime_.clock_ticks;
        runtime_.system_time_anchor_filetime=now;
        if(setting)update_time_zone_page(memory,now);
        return finish(1);
        }catch(const SecurityDescriptorError& error){return finish(0,error.code);}catch(const MemoryFault&){return finish(0,998);}catch(const std::bad_alloc&){return finish(0,1450);}
    }
    if(service.symbol=="clock"){
        const WindowsCall arg(state,memory,service);
        const auto origin=runtime_.process_creation_clock_ticks;
        const auto elapsed=runtime_.clock_ticks>=origin?(runtime_.clock_ticks-origin)/10000:0;
        arg.return_to(state,elapsed>INT32_MAX?UINT32_MAX:elapsed);return std::nullopt;
    }
    if(service.family=="msacm32.dll" || service.family=="msadp32.acm" ||
       service.family=="l3codeca.acm" || service.family=="msg711.acm" ||
       service.family=="imaadp32.acm" || service.family=="msgsm32.acm" ||
       service.family=="internal-acm-choice" || service.family=="internal-acm-builtin")
        return invoke_acm(state,memory,service);
    if(service.family=="msacm32.drv" || service.family=="midimap.dll"){
        if(service.symbol=="widMessage")return invoke_wave_input(state,memory,service);
        if(service.symbol=="wodMessage")return invoke_wave_output(state,memory,service);
        if(service.symbol=="modMessage")return invoke_winmm_midi(state,memory,service);
        const WindowsCall call(state,memory,service);
        const auto message=static_cast<unsigned>(call(2));
        if(message==7){
            return nested_continuation(state,memory,"多媒體對應器驅動程式說明",
                [this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall current(s,m,service);
                    GuestScratch scratch(*this,m,s);
                    const bool midi=service.family=="midimap.dll";
                    const auto title=scratch.text(midi?u"MIDI 對應器":u"音訊裝置對應器");
                    const auto text=scratch.text(midi?u"MIDI 播放使用目前的 DLS 合成器與音訊裝置。":u"播放與錄音使用目前的音訊裝置與相容格式。");
                    const auto shown=title && text?co_await service_callback::call_value(
                        resolve("user32.dll","MessageBoxW").value,{current(3),text,title,0x40}):0;
                    current.return_to(s,shown?1:0);
                    co_return std::optional<std::uint32_t>{};
                });
        }
        call.return_to(state,(message==9 || message==10)?2U:(message>=1 && message<=6) || message==8?1U:0U);
        return {};
    }
    if(service.symbol=="timeSetEvent" || service.symbol=="timeKillEvent")return invoke_timer_queue(state,memory,service);
    if(service.family=="winmm.dll" && service.symbol.find("GetErrorText")!=service.symbol.npos) {
        const WindowsCall arg(state,memory,service);const auto code=static_cast<std::uint32_t>(arg(0)),capacity=static_cast<std::uint32_t>(arg(2));
        static constexpr std::pair<unsigned,std::u16string_view> errors[]{
            {0,u"No error."},{1,u"Unspecified multimedia error."},{2,u"The device identifier is out of range."},
            {3,u"The driver failed to enable."},{4,u"The device is already in use."},{5,u"The device handle is invalid."},
            {6,u"No driver is installed."},{7,u"Not enough memory is available."},{8,u"The function is not supported."},
            {9,u"The error number is invalid."},{10,u"The specified flag is invalid."},{11,u"The specified parameter is invalid."},
            {12,u"The handle is busy."},{13,u"The specified alias was not found."},{14,u"The registry database is invalid."},
            {15,u"The registry key was not found."},{16,u"The registry key could not be opened."},
            {17,u"The registry key could not be read."},{18,u"The registry key could not be written."},
            {19,u"The registry key could not be deleted."},{20,u"The registry value was not found."},
            {21,u"The driver does not call DriverCallback."},{32,u"The waveform format is not supported."},
            {33,u"The audio device is still playing."},{34,u"The audio buffer has not been prepared."},
            {35,u"The audio device is synchronous."},{64,u"The MIDI buffer has not been prepared."},
            {65,u"The MIDI device is still playing."},{66,u"The MIDI map was not found."},
            {67,u"The MIDI device is not ready."},{68,u"No synthesizer is installed."},
            {69,u"The synthesizer cannot play the required note."},{70,u"The MIDI port is in use."},
            {71,u"The synthesizer may play only part of the required notes."}};
        const auto found=std::find_if(std::begin(errors),std::end(errors),[&](const auto& item){return item.first==code;});
        std::uint32_t result=0;
        if(found==std::end(errors))result=9;
        else if(!arg(1) || !capacity)result=11;
        else {
            const bool wide=service.symbol.ends_with('W');const auto count=std::min<std::size_t>(found->second.size(),capacity-1);
            const unsigned unit=wide?2U:1U;memory.check(GuestAddress{arg(1)},(count+1)*unit,Access::Write);
            for(std::size_t i=0;i<count;++i)memory.store(GuestAddress{arg(1)+i*unit},static_cast<std::uint8_t>(unit*8),found->second[i]);
            memory.store(GuestAddress{arg(1)+count*unit},static_cast<std::uint8_t>(unit*8),0);
        }
        arg.return_to(state,result);return std::nullopt;
    }
    if(service.symbol.starts_with("mixer") || service.symbol.starts_with("aux"))return invoke_winmm_mixer(state,memory,service);
    if(service.symbol.starts_with("mmio"))return invoke_mmio(state,memory,service);
    if(service.symbol.starts_with("waveOut"))return invoke_wave_output(state,memory,service);
    if(service.symbol.starts_with("PlaySound") || service.symbol.starts_with("sndPlaySound"))return invoke_play_sound(state,memory,service);
    if(service.symbol.starts_with("waveIn"))return invoke_wave_input(state,memory,service);
    if(service.symbol.starts_with("midiIn") || service.symbol=="midiConnect" || service.symbol=="midiDisconnect")return invoke_midi_input(state,memory,service);
    if(service.symbol.starts_with("midiOut") || service.symbol.starts_with("midiStream"))return invoke_winmm_midi(state,memory,service);
    const WindowsCall arg(state,memory,service); const auto symbol=service.symbol;
    if(symbol=="_Getdays" || symbol=="_W_Getdays" || symbol=="_Getmonths" || symbol=="_W_Getmonths" || symbol=="_Gettnames" || symbol=="_W_Gettnames"){
        select_crt_locale_context(memory,service.family=="crt"?std::string_view{}:service.family);
        const auto& category=current_crt_locale(state,memory).categories[5];
        const auto data=windows_crt_time_data(category);
        const auto abi=crt_time::layout(service.family);
        crt_time::Storage storage;
        if(symbol.ends_with("tnames")){
            std::array<std::uint64_t,43> wide{};
            const bool shared=abi.lcid() && abi.wide();
            if(shared){
                auto& time_strings=crt_locale_contexts_->shared_time_strings;
                for(std::size_t i=0;i<wide.size();++i){
                    auto& address=time_strings[data.fields[i]];
                    if(!address)address=runtime_allocate(memory,utf16_bytes(data.fields[i]),0,2);
                    wide[i]=address;
                }
            }
            storage=crt_time::encode(data,category,x86_?4U:8U,abi,shared?std::span(wide):std::span<const std::uint64_t>{});
        }else{
            const auto text=crt_time::name_list(data,symbol.ends_with("days"));
            if(symbol.starts_with("_W_"))storage.bytes=utf16_bytes(text);
            else {storage.bytes=crt_time::narrow_text(text,category.codepage);storage.bytes.push_back(0);}
        }
        const auto pointer=allocate_heap(memory,storage.bytes.size());
        if(pointer){
            try{storage.relocate(pointer);memory.write(GuestAddress{pointer},storage.bytes);}
            catch(...){(void)free_heap(memory,pointer,state);throw;}
        }else memory.store(GuestAddress{runtime_.errno_cell},32,12);
        arg.return_to(state,pointer);return std::nullopt;
    }
    // 虛擬時間以客體已執行的指令計時，沿用閒置週期查詢的每核心平均分攤。
    const auto virtual_cpu_times=[&](unsigned processors){
        std::uint64_t busy=0;
        for(const auto& [id,thread]:threads_.items){(void)id;busy+=thread.cycles;}
        const auto elapsed=static_cast<unsigned __int128>(runtime_.clock_ticks)*processors;
        const auto idle=static_cast<std::uint64_t>((elapsed-std::min<unsigned __int128>(busy,elapsed))/processors);
        return SystemCpuTime{idle,idle,runtime_.clock_ticks-idle,0};
    };
    if(symbol=="ExGetCurrentProcessorCounts" || symbol=="ExGetCurrentProcessorCpuUsage"){
        const auto host=runtime_.host_clock?native_processor_cpu_times():std::vector<SystemCpuTime>{};
        const auto sample=host.empty()?virtual_cpu_times(runtime_.processor_count):host[state.processor_id%host.size()];
        const auto total=sample.kernel+sample.user;
        if(symbol=="ExGetCurrentProcessorCounts"){
            memory.store(GuestAddress{arg(0)},32,sample.idle/X64ARM_KERNEL_TICK_INCREMENT);
            memory.store(GuestAddress{arg(1)},32,total/X64ARM_KERNEL_TICK_INCREMENT);
            memory.store(GuestAddress{arg(2)},32,visible_processors(runtime_.processor_count,x86_).number(state.processor_id));
        }else{
            const auto used=total?100-static_cast<unsigned __int128>(sample.idle)*100/total:0;
            memory.store(GuestAddress{arg(0)},32,static_cast<unsigned>(used));
        }
        arg.return_to(state,0);
        return std::nullopt;
    }
    if(symbol=="QueryIdleProcessorCycleTime" || symbol=="QueryIdleProcessorCycleTimeEx"){
        // 每個客體處理器一個 ULONG64：閒置時間（100 ns）依標稱時脈換算成週期。宿主時鐘取對應宿主邏輯處理器的閒置時間，
        // 虛擬時鐘以 GetSystemTimes 的同一規則平均分配。*BufferLength 為位元組；不足時回報需要的長度並失敗。
        const bool extended=symbol.ends_with("Ex");const auto length=arg(extended?1:0),buffer=arg(extended?2:1);
        const auto processors=std::max<unsigned>(1,memory.processor_count());const auto needed=processors*8U;
        if((extended && static_cast<std::uint16_t>(arg(0))!=0) || !length){last_error_=87;arg.return_to(state,0);return std::nullopt;}
        memory.check(GuestAddress{length},4,Access::Write);
        if(!buffer || memory.load(GuestAddress{length},32)<needed){memory.store(GuestAddress{length},32,needed);last_error_=122;arg.return_to(state,0);return std::nullopt;}
        std::vector<std::uint64_t> idle(processors,0);
        if(runtime_.host_clock){const auto host=native_processor_cpu_times();if(host.empty()){last_error_=50;arg.return_to(state,0);return std::nullopt;}
            for(unsigned i=0;i<processors;++i)idle[i]=host[i%host.size()].idle;}
        else std::ranges::fill(idle,virtual_cpu_times(processors).idle);
        memory.check(GuestAddress{buffer},needed,Access::Write);
        for(unsigned i=0;i<processors;++i)memory.store(GuestAddress{buffer+i*8U},64,idle[i]*windows_processor_mhz/10U);
        memory.store(GuestAddress{length},32,needed);arg.return_to(state,1);return std::nullopt;
    }
    if(symbol=="GetSystemTimes"){
        SystemCpuTime times;
        if(runtime_.host_clock)times=native_system_cpu_time();
        else {
            // 虛擬時鐘一個 retired instruction 為一個 tick；所有客體執行緒共用此計數。
            for(const auto& [id,thread]:threads_.items){(void)id;times.user+=thread.cycles;}
            times.user=std::min(times.user,runtime_.clock_ticks);
            times.idle=runtime_.clock_ticks-times.user;times.kernel=times.idle;
        }
        if(times.error){last_error_=times.error;arg.return_to(state,0);return std::nullopt;}
        const std::array values{times.idle,times.kernel,times.user};
        for(unsigned i=0;i<3;++i)if(arg(i))memory.check(GuestAddress{arg(i)},8,Access::Write);
        for(unsigned i=0;i<3;++i)if(arg(i))memory.store(GuestAddress{arg(i)},64,values[i]);
        arg.return_to(state,1);return std::nullopt;
    }
    if(symbol=="QueryInterruptTime" || symbol=="QueryInterruptTimePrecise") {
        // 含睡眠期間的插斷時間（100 ns）：宿主時鐘為 mach_continuous_time，與 QPC 同一條時間軸；兩者皆無回傳值。
        memory.store(GuestAddress{arg(0)},64,runtime_.host_clock?detail::monotonic_ticks():runtime_.clock_ticks);arg.return_to(state,0);return std::nullopt;
    }
    if(symbol=="QueryUnbiasedInterruptTime" || symbol=="QueryUnbiasedInterruptTimePrecise") {
        if(!arg(0)){last_error_=87;arg.return_to(state,0);return std::nullopt;}
        // 宿主時鐘直接讀不含睡眠期間的硬體時間；virtual 時鐘沿用指令推進的時間軸。
        const auto ticks=runtime_.host_clock?detail::unbiased_ticks():runtime_.clock_ticks;
        memory.store(GuestAddress{arg(0)},64,ticks);arg.return_to(state,symbol=="QueryUnbiasedInterruptTime"?1:0);return std::nullopt;
    }
    if (service.family=="winmm.dll" || symbol=="GetTickCount64" || symbol=="GetSystemTimePreciseAsFileTime") {
        std::uint64_t result=0;
        if (symbol=="timeGetTime") result=static_cast<std::uint32_t>(runtime_.clock_ticks/10000);
        // timeGetSystemTime：以 TIME_MS 填入與 timeGetTime 相同的毫秒值；結構太小時不寫入，仍回 TIMERR_NOERROR。
        else if (symbol=="timeGetSystemTime") {if(arg(0) && static_cast<std::uint32_t>(arg(1))>=8){memory.check(GuestAddress{arg(0)},8,Access::Write);memory.store(GuestAddress{arg(0)},32,1);memory.store(GuestAddress{arg(0)+4},32,static_cast<std::uint32_t>(runtime_.clock_ticks/10000));}}
        else if (symbol=="mmsystemGetVersion") result=0x030a;
        else if (symbol=="GetTickCount64") result=runtime_.clock_ticks/10000;
        else if (symbol=="GetSystemTimePreciseAsFileTime") memory.store(GuestAddress{arg(0)},64,runtime_.system_filetime());
        else if (symbol=="timeGetDevCaps") {
            if (!arg(0) || static_cast<std::uint32_t>(arg(1))<8) result=97;
            else { memory.check(GuestAddress{arg(0)},8,Access::Write);memory.store(GuestAddress{arg(0)},32,1);memory.store(GuestAddress{arg(0)+4},32,65535); }
        } else {
            const auto period=static_cast<std::uint32_t>(arg(0));
            if (!period || period>65535) result=97;
            else if (symbol=="timeBeginPeriod") {
                auto& count=runtime_.timer_periods[period];
                if(count==UINT32_MAX)result=97;else ++count;
            } else {
                const auto found=runtime_.timer_periods.find(period);
                if(found==runtime_.timer_periods.end())result=97;
                else if(!--found->second)runtime_.timer_periods.erase(found);
            }
        }
        arg.return_to(state,result,symbol=="GetTickCount64");return std::nullopt;
    }
    const auto timezone_cell=runtime_base_.value+crt_time::timezone_offset;
    const auto daylight_cell=runtime_base_.value+crt_time::daylight_offset;
    const auto names=runtime_base_.value+crt_time::names_offset;
    const auto local_zone=[&](){
        refresh_crt_timezone(memory);
        CrtZone zone{crt_time::timezone(memory,runtime_base_),{}};
        if(static_cast<CrtZoneSource>(memory.load(GuestAddress{runtime_.timezone_name+crt_zone_state},8))==CrtZoneSource::System)
            if(const auto system=decode_time_zone(current_time_zone());system.daylight[1])zone.rules=system;
        return zone;
    };
    const bool narrow_time=symbol.find("32")!=symbol.npos;
    const auto maximum=narrow_time?INT64_C(2147483647):static_cast<std::int64_t>(X64ARM_CRT_TIME64_MAX);
    bool invalid_parameter=false,wide_result=false;
    std::uint64_t result=0;
    const auto error=[&](std::uint64_t value) {memory.store(GuestAddress{runtime_.errno_cell},32,22);result=value;};
    // 同一執行緒的 tm、窄字串及寬字串共用配置與退出時釋放流程；各自保留結果。
    const auto time_buffer=[&](){auto& buffer=runtime_.tm_buffers[threads_.current];if(!buffer)buffer=allocate_heap(memory,36+26+52);return buffer;};
    if(symbol.starts_with("_ftime")){
        const bool secure=symbol.ends_with("_s");const auto width=narrow_time?4U:8U;
        const auto ticks=runtime_.system_filetime();constexpr auto epoch=UINT64_C(116444736000000000);
        if(!arg(0)){error(secure?22:0);invalid_parameter=true;}
        else if(ticks<epoch || (ticks-epoch)/10000000>static_cast<std::uint64_t>(maximum))error(secure?22:0);
        else {
            memory.check(GuestAddress{arg(0)},width+6U,Access::Write);
            memory.store(GuestAddress{arg(0)},static_cast<std::uint8_t>(width*8),(ticks-epoch)/10000000);
            memory.store(GuestAddress{arg(0)+width},16,((ticks-epoch)/10000)%1000);
            const auto zone=local_zone();
            std::tm local{};
            const bool valid=crt_local_calendar(static_cast<std::int64_t>((ticks-epoch)/10000000),zone,local);
            memory.store(GuestAddress{arg(0)+width+2},16,static_cast<std::uint16_t>(zone.base.west/60));
            memory.store(GuestAddress{arg(0)+width+4},16,valid && local.tm_isdst>0);
        }
    }else if(symbol.starts_with("_utime") || symbol.starts_with("_wutime") || symbol.starts_with("_futime")){
        const bool descriptor=symbol.starts_with("_f"),wide=symbol.starts_with("_w");
        std::int64_t accessed{},modified{};const auto ticks=runtime_.system_filetime();
        if(arg(1)){
            const auto width=narrow_time?4U:8U;memory.check(GuestAddress{arg(1)},width*2U,Access::Read);
            accessed=read_time_value(memory,arg(1),narrow_time);modified=read_time_value(memory,arg(1)+width,narrow_time);
        }else accessed=modified=ticks>=UINT64_C(116444736000000000)?static_cast<std::int64_t>((ticks-UINT64_C(116444736000000000))/10000000):-1;
        if(accessed<0 || modified<0 || accessed>maximum || modified>maximum){error(UINT32_MAX);invalid_parameter=true;}
        else {
            const auto filetime=[](std::int64_t seconds){return UINT64_C(116444736000000000)+static_cast<std::uint64_t>(seconds)*10000000;};
            std::shared_ptr<HostFile> native;std::uint32_t code=0;bool bad=false;
            if(descriptor){
                auto* file=crt_file(crt_descriptor_stream(static_cast<std::uint32_t>(arg(0))));
                if(!file || !file->native){code=6;bad=true;}else if(!file->writable)code=5;else native=file->native;
            }else if(!arg(0)){code=87;bad=true;}
            else if(runtime_.descriptors.size()+3U>=8192)code=4;
            else {
                const auto path=wide?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(0)})):ansi_to_utf8(read_ansi(memory,arg(0)));
                const auto info=filesystem_.information(path);
                if(info.error)code=info.error;
                else if((info.metadata.attributes&0x11U))code=5;
                else {const auto opened=filesystem_.open_host(path,0x40000000,3,0x80,7);native=opened.file;code=opened.error;}
            }
            if(!code)code=native->set_times(0,filetime(accessed),filetime(modified));
            if(code){crt_os_error::store(memory,runtime_.errno_cell,code);result=UINT32_MAX;invalid_parameter=bad;}
        }
    }else if(symbol.starts_with("_strdate") || symbol.starts_with("_wstrdate") || symbol.starts_with("_strtime") || symbol.starts_with("_wstrtime")){
        const bool secure=symbol.ends_with("_s"),wide=symbol.starts_with("_w"),date=symbol.find("date")!=symbol.npos;
        const auto capacity=secure?arg(1):UINT64_C(9);const auto unit=wide?2U:1U;
        if(secure && arg(0) && capacity)memory.store(GuestAddress{arg(0)},static_cast<std::uint8_t>(unit*8),0);
        if(!arg(0) || capacity<9){const auto code=!arg(0) || !capacity?22U:34U;memory.store(GuestAddress{runtime_.errno_cell},32,code);result=secure?code:0;invalid_parameter=true;}
        else {
            const auto ticks=runtime_.system_filetime();
            const auto stamp=static_cast<std::time_t>(static_cast<std::int64_t>(ticks/10000000)-INT64_C(11644473600));std::tm value{};
            if(!crt_local_calendar(stamp,local_zone(),value))error(secure?22:0);
            else {
                std::array<char,9> text{};const auto count=date?std::snprintf(text.data(),text.size(),"%02d/%02d/%02d",value.tm_mon+1,value.tm_mday,(value.tm_year+1900)%100):std::snprintf(text.data(),text.size(),"%02d:%02d:%02d",value.tm_hour,value.tm_min,value.tm_sec);
                if(count!=8)error(secure?22:0);
                else {memory.check(GuestAddress{arg(0)},unit*9U,Access::Write);for(unsigned i=0;i<9;++i)memory.store(GuestAddress{arg(0)+i*unit},static_cast<std::uint8_t>(unit*8),static_cast<unsigned char>(text[i]));result=secure?0:arg(0);}
            }
        }
    }else if(symbol=="asctime" || symbol=="asctime_s" || symbol.starts_with("_wasctime") || symbol=="ctime" || symbol=="ctime_s" || symbol.starts_with("_ctime") || symbol.starts_with("_wctime")){
        const bool secure=symbol.ends_with("_s"),wide=symbol.starts_with("_w"),ascii=symbol.find("asctime")!=symbol.npos;
        const auto source=arg(secure?2:0);std::tm value{};bool valid=source!=0,invoke_invalid=!source;
        auto destination=secure?arg(0):0;
        if(secure && destination && arg(1))memory.store(GuestAddress{destination},wide?16:8,0);
        if(secure && (!destination || arg(1)<26)){valid=false;invoke_invalid=true;}
        if(valid && ascii){
            value=read_tm(memory,source);
            valid=value.tm_year>=0 && value.tm_year<=8099 && value.tm_mon>=0 && value.tm_mon<12 && value.tm_mday>=1 && value.tm_mday<=31 && value.tm_wday>=0 && value.tm_wday<7 && value.tm_hour>=0 && value.tm_hour<24 && value.tm_min>=0 && value.tm_min<60 && value.tm_sec>=0 && value.tm_sec<60;
            invoke_invalid=!valid;
        }else if(valid){
            const auto seconds=read_time_value(memory,source,narrow_time);valid=seconds>=0 && seconds<=maximum && crt_local_calendar(seconds,local_zone(),value);invoke_invalid=seconds<0;
        }
        if(!valid){error(secure?22:0);invalid_parameter=invoke_invalid;}
        else {
            if(!secure){const auto buffer=time_buffer();if(buffer){destination=buffer+36+(wide?26:0);if(!ascii)write_tm(memory,buffer,value);}}
            if(!destination){memory.store(GuestAddress{runtime_.errno_cell},32,12);result=secure?12:0;}
            else {
                constexpr std::array days{"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
                constexpr std::array months{"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
                std::array<char,26> text{};
                std::snprintf(text.data(),text.size(),"%s %s %2d %02d:%02d:%02d %04d\n",days[static_cast<unsigned>(value.tm_wday)],months[static_cast<unsigned>(value.tm_mon)],value.tm_mday,value.tm_hour,value.tm_min,value.tm_sec,value.tm_year+1900);
                if(wide)memory.write(GuestAddress{destination},utf16_bytes(utf8_to_utf16(std::string_view(text.data(),25))));
                else memory.write(GuestAddress{destination},std::span(reinterpret_cast<const std::uint8_t*>(text.data()),text.size()));
                result=secure?0:destination;
            }
        }
    }else if(symbol.starts_with("SystemTimeToTzSpecificLocalTime") || symbol.starts_with("TzSpecificLocalTimeToSystemTime")){
        if(!arg(1) || !arg(2))last_error_=87;
        else {
            const auto input=system_time(memory,arg(1));
            const auto seconds=system_seconds(input);
            MachineTimeZone data{};
            if(arg(0))memory.read(GuestAddress{arg(0)},std::span(data).first(172));
            else data=current_time_zone();
            const auto zone=decode_time_zone(data);
            std::optional<std::int64_t> converted;
            if(seconds)converted=symbol.starts_with("SystemTimeToTzSpecificLocalTime")
                ?zone_local(*seconds,zone,input[7]):zone_utc(*seconds,zone,input[7]);
            const auto stamp=static_cast<std::time_t>(converted.value_or(0));std::tm value{};
            if(!converted || !::gmtime_r(&stamp,&value) || value.tm_year<1601-1900 || value.tm_year>30827-1900)last_error_=87;
            else {write_system_time(memory,arg(2),value,input[7]);result=1;}
        }
    }else if(symbol=="CompareFileTime"){
        const auto left=memory.load(GuestAddress{arg(0)},64),right=memory.load(GuestAddress{arg(1)},64);result=left==right?0:left<right?UINT32_MAX:1;
    }else if(symbol=="FileTimeToLocalFileTime" || symbol=="LocalFileTimeToFileTime"){
        const auto ticks=memory.load(GuestAddress{arg(0)},64);
        if(ticks>>63)last_error_=87;
        else{
            update_time_zone_page(memory,runtime_.system_filetime());
            memory.store(GuestAddress{arg(1)},64,nt_time::convert(memory,ticks,symbol=="LocalFileTimeToFileTime"));
            result=1;
        }
    }else if(symbol=="FileTimeToSystemTime" || symbol=="FileTimeToDosDateTime"){
        // 換算與 worker 本地路徑共用 filetime_calendar.hpp；worker 只處理成功的情況，錯誤交回這裡設 LastError。
        const auto ticks=memory.load(GuestAddress{arg(0)},64);const auto calendar=filetime_calendar::to_calendar(ticks);std::tm value=calendar.value_or(std::tm{});
        if(!calendar)last_error_=87;
        else if(symbol=="FileTimeToSystemTime"){write_system_time(memory,arg(1),value,filetime_calendar::filetime_milliseconds(ticks));result=1;}
        else if(value.tm_year<80 || value.tm_year>207)last_error_=87;
        else {memory.check(GuestAddress{arg(1)},2,Access::Write);memory.check(GuestAddress{arg(2)},2,Access::Write);
            const auto date=(static_cast<unsigned>(value.tm_year-80)<<9)|(static_cast<unsigned>(value.tm_mon+1)<<5)|static_cast<unsigned>(value.tm_mday);
            const auto time=(static_cast<unsigned>(value.tm_hour)<<11)|(static_cast<unsigned>(value.tm_min)<<5)|static_cast<unsigned>(value.tm_sec/2);
            memory.store(GuestAddress{arg(1)},16,date);memory.store(GuestAddress{arg(2)},16,time);result=1;}
    }else if(symbol=="SystemTimeToFileTime" || symbol=="DosDateTimeToFileTime"){
        std::array<unsigned,8> fields_in{};const bool system=symbol=="SystemTimeToFileTime";
        if(system)for(unsigned i=0;i<8;++i)fields_in[i]=static_cast<unsigned>(memory.load(GuestAddress{arg(0)+i*2},16));
        else {const auto date=static_cast<std::uint16_t>(arg(0)),time=static_cast<std::uint16_t>(arg(1));fields_in={1980U+(date>>9),static_cast<unsigned>((date>>5)&15),0,static_cast<unsigned>(date&31),static_cast<unsigned>(time>>11),static_cast<unsigned>((time>>5)&63),static_cast<unsigned>((time&31)*2),0};}
        if(const auto ticks=filetime_calendar::to_filetime(fields_in)){memory.store(GuestAddress{arg(system?1:2)},64,*ticks);result=1;}
        else last_error_=87;
    }else if (symbol=="__timezone") result=timezone_cell;
    else if (symbol=="__daylight") result=daylight_cell;
    else if (symbol=="__tzname") result=names;
    else if (symbol=="_get_timezone" || symbol=="_get_daylight" || symbol=="_get_dstbias") {
        // UCRT 查詢與可寫資料匯出共用同一份客體狀態。
        if(!arg(0)){error(22);invalid_parameter=true;}
        else {memory.store(GuestAddress{arg(0)},32,memory.load(GuestAddress{symbol=="_get_dstbias"?runtime_base_.value+crt_time::dstbias_offset:symbol=="_get_timezone"?timezone_cell:daylight_cell},32));result=0;}
    }
    else if (symbol=="_get_tzname") {
        // UCRT：先驗證緩衝區與大小一致才清空首字元；回傳含結尾 NUL 的長度，只查長度時緩衝區為空且大小為 0，
        // 空間不足直接回 ERANGE（不經無效參數處理）。
        const auto buffer=arg(1),size=arg(2);const auto index=static_cast<std::uint32_t>(arg(3));
        if((!buffer)!=(!size)){error(22);invalid_parameter=true;}
        else {
            if(buffer)memory.store(GuestAddress{buffer},8,0);
            if(!arg(0) || index>1){error(22);invalid_parameter=true;}
            else {
                std::vector<std::uint8_t> name;const auto pointer=memory.load(GuestAddress{names+index*(x86_?4U:8U)},x86_?32:64);
                for(auto at=pointer;at && name.size()<4096;++at){const auto c=static_cast<std::uint8_t>(memory.load(GuestAddress{at},8));if(!c)break;name.push_back(c);}
                name.push_back(0);memory.store(GuestAddress{arg(0)},x86_?32:64,name.size());
                if(buffer && name.size()>size)result=34;else {if(buffer)memory.write(GuestAddress{buffer},name);result=0;}
            }
        }
    }
    else if (symbol=="_tzset") refresh_crt_timezone(memory,true);
    else if (symbol=="GetTimeZoneInformation" || symbol=="GetDynamicTimeZoneInformation") {
        if(!arg(0)){last_error_=87;arg.return_to(state,UINT32_MAX);return std::nullopt;}
        const auto data=current_time_zone();
        const auto phase=zone_period(filetime_to_milliseconds(runtime_.system_filetime()),decode_time_zone(data));
        if(!phase){last_error_=87;arg.return_to(state,UINT32_MAX);return std::nullopt;}
        memory.write(GuestAddress{arg(0)},std::span(data).first(symbol=="GetDynamicTimeZoneInformation"?432U:172U));
        result=phase->id;
    } else if (symbol=="GetDaylightFlag") {
        const auto phase=zone_period(filetime_to_milliseconds(runtime_.system_filetime()),decode_time_zone(current_time_zone()));
        result=phase && phase->id==2;
    } else if (symbol=="EnumDynamicTimeZoneInformation") {
        // 目錄依名稱排序，每項為目前年度的規則。自訂目前時區不會新增目錄項目。
        const auto& zones=host_time_zone::catalog();const auto index=static_cast<std::uint32_t>(arg(0));
        if(!arg(1))result=87;
        else if(index>=zones.size())result=259;
        else memory.write(GuestAddress{arg(1)},zones[index]);
    } else if (symbol=="GetDynamicTimeZoneInformationEffectiveYears") {
        // 目錄只有目前年度的規則，沒有 Dynamic DST 年度資料；與 Windows 對無規則時區相同回 ERROR_FILE_NOT_FOUND，不寫輸出。
        if(!arg(0) || !arg(1) || !arg(2))result=87;
        else {memory.check(GuestAddress{arg(0)},432,Access::Read);result=2;}
    } else if (symbol=="GetTimeZoneInformationForYear") {
        // 傳統設定與內建 UTC 均使用固定規則。
        if(!arg(2)){last_error_=87;}
        else {
            MachineTimeZone data{};
            if(arg(1))memory.read(GuestAddress{arg(1)},std::span(data).first(172));
            else data=current_time_zone();
            memory.write(GuestAddress{arg(2)},std::span(data).first(172));result=1;
        }
    } else if(symbol=="GetSystemTime" || symbol=="GetLocalTime" || symbol=="_getsystime"){
        const bool legacy=symbol=="_getsystime";
        if(legacy && !arg(0)){error(0);invalid_parameter=true;}
        else {
            const auto ticks=runtime_.system_filetime();
            const auto milliseconds=static_cast<unsigned>((ticks/10000)%1000);
            const auto utc=static_cast<std::int64_t>(ticks/10000000)-INT64_C(11644473600);
            std::time_t stamp=utc;
            std::uint32_t zone_id=0;
            if(symbol!="GetSystemTime"){
                const auto phase=zone_period(filetime_to_milliseconds(ticks),decode_time_zone(current_time_zone()));
                if(!phase)throw HostCallFault("無法換算客體本地時間");
                stamp-=phase->bias*60;zone_id=phase->id;
            }
            std::tm value{};
            if(!::gmtime_r(&stamp,&value))throw HostCallFault("系統時間超出宿主可表示的日期");
            value.tm_isdst=zone_id==2;
            if(legacy){
                if(stamp<0 || stamp>INT32_MAX){
                    value.tm_yday=read_tm(memory,arg(0)).tm_yday;
                    value.tm_isdst=-1;
                    memory.store(GuestAddress{runtime_.errno_cell},32,22);
                }
                write_tm(memory,arg(0),value);
                result=milliseconds;
            }else{
                const SystemTime out{static_cast<unsigned>(value.tm_year+1900),static_cast<unsigned>(value.tm_mon+1),
                    static_cast<unsigned>(value.tm_wday),static_cast<unsigned>(value.tm_mday),static_cast<unsigned>(value.tm_hour),
                    static_cast<unsigned>(value.tm_min),static_cast<unsigned>(value.tm_sec),milliseconds};
                memory.check(GuestAddress{arg(0)},16,Access::Write);
                for(unsigned i=0;i<out.size();++i)memory.store(GuestAddress{arg(0)+i*2},16,out[i]);
            }
        }
    } else if (symbol=="_time64" || symbol=="_time32" || symbol=="time") {
        const auto ticks=runtime_.system_filetime();
        if(ticks<UINT64_C(116444736000000000))error(UINT64_MAX);
        else {result=(ticks-UINT64_C(116444736000000000))/10000000;if(result>static_cast<std::uint64_t>(maximum))error(UINT64_MAX);}
        if(arg(0))memory.store(GuestAddress{arg(0)},narrow_time?32:64,result);wide_result=!narrow_time;
    } else if (symbol=="_difftime64" || symbol=="_difftime32" || symbol=="difftime") {
        const auto seconds=[&](unsigned i){return narrow_time?static_cast<std::int64_t>(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(i)))):std::bit_cast<std::int64_t>(arg(i));};
        const auto end=seconds(0),start=seconds(1);double value=0;
        if(end<=0 || start<=0 || end>maximum || start>maximum){error(0);invalid_parameter=true;}
        else value=static_cast<double>(end-start);
        const auto raw=std::bit_cast<std::uint64_t>(value);
        if(x86_){const auto top=((state.x87_status>>11)+7U)&7U;const auto out=f64_to_extF80({raw});state.x87[top]={out.signif,out.signExp};state.x87_status=static_cast<std::uint16_t>((state.x87_status&~0x3800U)|(top<<11));state.x87_tag=static_cast<std::uint16_t>((state.x87_tag&~(3U<<(top*2)))|(x87_tag(state.x87[top])<<(top*2)));}
        else for(unsigned i=0;i<8;++i)state.xmm[0][i]=static_cast<std::uint8_t>(raw>>(i*8));
    } else if (symbol.starts_with("_mkgmtime") || symbol.starts_with("_mktime") || symbol=="mktime") {
        wide_result=!narrow_time;
        if(!arg(0)){error(UINT64_MAX);invalid_parameter=true;}
        else {
            auto value=read_tm(memory,arg(0));memory.check(GuestAddress{arg(0)},36,Access::Write);
            const auto seconds=symbol.starts_with("_mkgmtime")?normalize_crt_tm(value,maximum):crt_local_epoch(value,maximum,local_zone());
            if(!seconds)error(UINT64_MAX);
            else {write_tm(memory,arg(0),value);result=static_cast<std::uint64_t>(*seconds);}
        }
    } else if (symbol=="strftime" || symbol=="wcsftime" || symbol=="_Strftime" || symbol=="_Wcsftime" || symbol=="_strftime_l" || symbol=="_wcsftime_l" || symbol=="_Strftime_l" || symbol=="_Wcsftime_l") {
        const bool wide=symbol.find("wcsftime")!=symbol.npos || symbol.find("Wcsftime")!=symbol.npos;
        const bool private_snapshot=symbol=="_Strftime" || symbol=="_Wcsftime" || symbol=="_Strftime_l" || symbol=="_Wcsftime_l";
        if (arg(1)>output_limit/(wide?4U:1U)) throw HostCallFault("strftime buffer 超過上限");
        if(arg(0) && arg(1))memory.store(GuestAddress{arg(0)},wide?16:8,0);
        if (!arg(0) || !arg(1) || !arg(2) || !arg(3)){error(0);invalid_parameter=true;}
        else {
            select_crt_locale_context(memory,service.family=="crt"?std::string_view{}:service.family);
            const auto value=read_tm(memory,arg(3));auto category=current_crt_locale(state,memory).categories[5];
            if(symbol.ends_with("_l") && arg(private_snapshot?5:4)){
                const auto locale=runtime_.crt_locales.find(arg(private_snapshot?5:4));
                if(locale==runtime_.crt_locales.end()){error(0);invalid_parameter=true;}else category=locale->second.categories[5];
            }
            if(!invalid_parameter){
                const auto abi=crt_time::layout(service.family);
                // 早期窄版 _Strftime 原樣複製快照中的位元組，即使其後切換了 LC_TIME。
                const bool raw=private_snapshot && arg(4) && abi.narrow_formatter() && !wide;
                const auto page=raw?0U:category.codepage;
                const auto data=private_snapshot && arg(4)?crt_time::read(memory,arg(4),x86_?4:8,abi,raw):windows_crt_time_data(category);
                const auto format=wide?std::optional<std::u16string>{read_utf16(memory,GuestAddress{arg(2)})}:crt_time::decode(read_ansi(memory,arg(2)),page);
                if(!format)memory.store(GuestAddress{runtime_.errno_cell},32,42);
                else{
                    const auto crt_zone=local_zone();
                    const auto zone_pointer=memory.load(GuestAddress{names+(value.tm_isdst>0?(x86_?4:8):0)},x86_?32:64);
                    const auto zone=zone_pointer?crt_time::decode(read_ansi(memory,zone_pointer,256),category.codepage):std::optional<std::u16string>{std::u16string{}};
                    const auto offset=-crt_zone.base.west_of_utc(value.tm_isdst>0);
                    crt_time::Formatter formatter(data,value,zone.value_or(std::u16string{}),offset,static_cast<std::size_t>(arg(1)));auto converted=formatter.run(*format);
                    if(converted.error==crt_time::Error::Invalid){error(0);invalid_parameter=true;}
                    else if(converted.error==crt_time::Error::None){
                        if(wide){result=converted.text.size();memory.write(GuestAddress{arg(0)},utf16_bytes(converted.text));}
                        else{auto output=windows_crt_encode(converted.text,page);if(!output)memory.store(GuestAddress{runtime_.errno_cell},32,42);
                            else if(output->size()<arg(1)){result=output->size();output->push_back(0);memory.write(GuestAddress{arg(0)},*output);}}
                    }
                }
            }
        }
    } else {
        const bool secure=symbol.ends_with("_s");
        auto destination=secure?arg(0):time_buffer();
        if(!destination){error(secure?22:0);invalid_parameter=secure;}
        else {
            memory.check(GuestAddress{destination},36,Access::Write);
            const auto source=arg(secure ? 1 : 0);
            const auto seconds=read_time_value(memory,source,narrow_time);std::tm value{};
            const bool valid=symbol.find("localtime")!=symbol.npos
                ? seconds>=0 && seconds<=maximum && crt_local_calendar(seconds,local_zone(),value)
                : crt_calendar(seconds,maximum,value);
            if (!valid) {
                for (const auto member : fields) value.*member=-1;
                write_tm(memory,destination,value);error(secure?22:0);invalid_parameter=!source || (!secure && seconds<0);
            } else {write_tm(memory,destination,value);result=secure ? 0 : destination;}
        }
    }
    if(x86_ && wide_result)state.reg(Gpr::Rdx)=static_cast<std::uint32_t>(result>>32);
    if(invalid_parameter && current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,result);return std::nullopt;}
    arg.return_to(state,result,wide_result);return std::nullopt;
}
}
