#pragma once
// FILETIME（1601-01-01 UTC 起的 100 ns 計數）與 SYSTEMTIME 八欄（年、月、星期、日、時、分、秒、毫秒）的純換算。
// 協調者的 kernel32 服務（windows_time.cpp）與 worker 本地路徑（windows_parallel_services.cpp）共用，確保兩邊的
// 結果與無效參數判斷一致。日期到秒數以外推公曆的整數算式換算（macOS 的 timegm 對 1900 年以前回 -1，1601～1899 年會算成
// 1969-12-31 23:59:59），分解用可重入的 gmtime_r；不讀時區或程序狀態，可在任何執行緒呼叫。
#include <array>
#include <cstdint>
#include <ctime>
#include <optional>

namespace x64arm::filetime_calendar {
using SystemTimeFields=std::array<unsigned,8>;
inline constexpr std::int64_t epoch_seconds=INT64_C(11644473600); // 1601-01-01 到 1970-01-01 的秒數
inline constexpr std::uint64_t ticks_per_second=10000000;

// SYSTEMTIME 可表示的範圍：1601～30827 年，星期欄不參與。
inline bool valid_date(unsigned year,unsigned month,unsigned day,unsigned hour,unsigned minute,unsigned second,unsigned millisecond=0){
    if(year<1601 || year>30827 || !month || month>12 || !day || hour>23 || minute>59 || second>59 || millisecond>999)return false;
    constexpr std::array<unsigned,12> days{31,28,31,30,31,30,31,31,30,31,30,31};
    return day<=days[month-1]+(month==2 && year%4==0 && (year%100!=0 || year%400==0)?1U:0U);
}
// 外推公曆的年月日到 1970-01-01 的天數（月份 1～12）。
inline constexpr std::int64_t days_from_civil(std::int64_t year,unsigned month,unsigned day){
    year-=month<=2?1:0;
    const std::int64_t era=(year>=0?year:year-399)/400;
    const auto year_of_era=static_cast<std::int64_t>(year-era*400);
    const std::int64_t day_of_year=(153*(static_cast<std::int64_t>(month)+(month>2?-3:9))+2)/5+static_cast<std::int64_t>(day)-1;
    const std::int64_t day_of_era=year_of_era*365+year_of_era/4-year_of_era/100+day_of_year;
    return era*146097+day_of_era-719468;
}
// 有效的 SYSTEMTIME 欄位到 Unix 秒（不含毫秒）；無效日期回 nullopt。
inline std::optional<std::int64_t> unix_seconds(const SystemTimeFields& f){
    if(!valid_date(f[0],f[1],f[3],f[4],f[5],f[6],f[7]))return std::nullopt;
    return days_from_civil(f[0],f[1],f[3])*86400+static_cast<std::int64_t>(f[4])*3600+static_cast<std::int64_t>(f[5])*60+static_cast<std::int64_t>(f[6]);
}
// SystemTimeToFileTime（以及由 DOS 日期時間組成的欄位）：日期無效或結果超出 63 位元時回 nullopt（ERROR_INVALID_PARAMETER）。
inline std::optional<std::uint64_t> to_filetime(const SystemTimeFields& f){
    const auto unix_time=unix_seconds(f);if(!unix_time)return std::nullopt;
    const auto seconds=*unix_time+epoch_seconds;
    const auto ticks=static_cast<std::uint64_t>(seconds)*ticks_per_second+f[7]*UINT64_C(10000);
    if(seconds<0 || ticks>>63)return std::nullopt;
    return ticks;
}
// FileTimeToSystemTime／FileTimeToDosDateTime 的日曆分解：最高位元設定或換算失敗回 nullopt。
inline std::optional<std::tm> to_calendar(std::uint64_t ticks){
    if(ticks>>63)return std::nullopt;
    const auto seconds=static_cast<std::time_t>(static_cast<std::int64_t>(ticks/ticks_per_second)-epoch_seconds);std::tm value{};
    if(!::gmtime_r(&seconds,&value))return std::nullopt;
    return value;
}
inline SystemTimeFields system_time_fields(const std::tm& value,unsigned milliseconds){
    return {static_cast<unsigned>(value.tm_year+1900),static_cast<unsigned>(value.tm_mon+1),static_cast<unsigned>(value.tm_wday),static_cast<unsigned>(value.tm_mday),
        static_cast<unsigned>(value.tm_hour),static_cast<unsigned>(value.tm_min),static_cast<unsigned>(value.tm_sec),milliseconds};
}
inline unsigned filetime_milliseconds(std::uint64_t ticks){return static_cast<unsigned>((ticks/10000)%1000);}
}
