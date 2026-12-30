#include "host_time_zone.hpp"
#include <unicode/ucal.h>
#include <unicode/uenum.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace x64arm::host_time_zone {
namespace {
constexpr double minute_ms=60000.0,day_ms=86400000.0;
struct CalendarClose {void operator()(void** value) const noexcept {ucal_close(value);}};
using Calendar=std::unique_ptr<void*,CalendarClose>;
struct EnumerationClose {void operator()(UEnumeration* value) const noexcept {uenum_close(value);}};

Calendar open_calendar(std::u16string_view zone){
    UErrorCode status=U_ZERO_ERROR;
    Calendar calendar(ucal_open(zone.data(),static_cast<std::int32_t>(zone.size()),"en_US",UCAL_GREGORIAN,&status));
    return U_SUCCESS(status)?std::move(calendar):Calendar{};
}
std::u16string windows_name(std::u16string_view zone){
    UErrorCode status=U_ZERO_ERROR;char16_t text[128];
    const auto size=ucal_getWindowsTimeZoneID(zone.data(),static_cast<std::int32_t>(zone.size()),text,static_cast<std::int32_t>(std::size(text)),&status);
    return U_SUCCESS(status) && size>0 && size<static_cast<std::int32_t>(std::size(text))?std::u16string(text,static_cast<std::size_t>(size)):std::u16string{};
}
void put16(MachineTimeZone& data,std::size_t at,std::uint32_t value){
    data[at]=static_cast<std::uint8_t>(value);data[at+1]=static_cast<std::uint8_t>(value>>8);
}
void put32(MachineTimeZone& data,std::size_t at,std::int32_t value){
    put16(data,at,static_cast<std::uint32_t>(value)&0xffffU);put16(data,at+2,static_cast<std::uint32_t>(value)>>16);
}
void put_text(MachineTimeZone& data,std::size_t at,std::u16string_view text,std::size_t capacity){
    for(std::size_t i=0;i<std::min(text.size(),capacity-1);++i)put16(data,at+2*i,text[i]);
}
struct Offsets {std::int32_t standard{},summer{};}; // 分鐘，東經為正。
std::optional<Offsets> offsets_at(void** calendar,double when){
    UErrorCode status=U_ZERO_ERROR;ucal_setMillis(calendar,when,&status);
    const auto standard=ucal_get(calendar,UCAL_ZONE_OFFSET,&status),summer=ucal_get(calendar,UCAL_DST_OFFSET,&status);
    if(U_FAILURE(status))return {};
    return Offsets{standard/60000,summer/60000};
}
// 換季時刻以轉換前的當地時間記成「幾月第幾個星期幾」；該月最後一次以 5 表示。
void put_rule(MachineTimeZone& data,std::size_t at,void** utc,double local){
    UErrorCode status=U_ZERO_ERROR;ucal_setMillis(utc,local,&status);
    const auto day=ucal_get(utc,UCAL_DAY_OF_MONTH,&status),last=ucal_getLimit(utc,UCAL_DAY_OF_MONTH,UCAL_ACTUAL_MAXIMUM,&status);
    put16(data,at+2,static_cast<std::uint32_t>(ucal_get(utc,UCAL_MONTH,&status))+1U);
    put16(data,at+4,static_cast<std::uint32_t>(ucal_get(utc,UCAL_DAY_OF_WEEK,&status)-UCAL_SUNDAY));
    put16(data,at+6,day+7>last?5U:static_cast<std::uint32_t>((day-1)/7)+1U);
    put16(data,at+8,static_cast<std::uint32_t>(ucal_get(utc,UCAL_HOUR_OF_DAY,&status)));
    put16(data,at+10,static_cast<std::uint32_t>(ucal_get(utc,UCAL_MINUTE,&status)));
}
std::optional<MachineTimeZone> describe(const std::u16string& zone,const std::u16string& name){
    const auto calendar=open_calendar(zone),utc=open_calendar(u"UTC");
    if(!calendar || !utc)return {};
    const auto now=static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    const auto present=offsets_at(calendar.get(),now);if(!present)return {};
    MachineTimeZone data{};
    put32(data,0,-present->standard);
    auto summer_name=name;
    if(const auto at=summer_name.find(u"Standard Time");at!=summer_name.npos)summer_name.replace(at,8,u"Daylight");
    put_text(data,4,name,32);put_text(data,88,summer_name,32);put_text(data,172,name,128);
    // 往後一年內恰有一次進入與一次離開夏令時間才是循環規則；其餘時區沒有換季日期，夏令偏移沿用 Windows 目錄的慣例值。
    std::optional<double> begin,end;std::int32_t summer=0;bool regular=true;double cursor=now;
    for(unsigned count=0;count<8;++count){
        UErrorCode status=U_ZERO_ERROR;UDate change=0;ucal_setMillis(calendar.get(),cursor,&status);
        if(!ucal_getTimeZoneTransitionDate(calendar.get(),UCAL_TZ_TRANSITION_NEXT,&change,&status) || U_FAILURE(status) || change>=now+365.0*day_ms)break;
        const auto before=offsets_at(calendar.get(),change-1.0),after=offsets_at(calendar.get(),change);
        if(!before || !after)return {};
        cursor=change;
        if(before->standard==after->standard && before->summer==after->summer)continue;
        auto& target=after->summer?begin:end;
        if(before->standard!=after->standard || static_cast<bool>(before->summer)==static_cast<bool>(after->summer) || target){regular=false;break;}
        target=change+(before->standard+before->summer)*minute_ms;
        if(after->summer)summer=after->summer;
    }
    if(regular && begin && end){put_rule(data,68,utc.get(),*end);put_rule(data,152,utc.get(),*begin);put32(data,168,-summer);}
    else if(name!=u"UTC")put32(data,168,-60);
    return data;
}
}
std::optional<MachineTimeZone> current(){
    std::u16string zone;
    if(const auto* setting=std::getenv("X64ARM_HOST_TIME_ZONE");setting && *setting){
        const std::string_view text(setting);if(text=="0")return {};
        zone.assign(text.begin(),text.end());
        UErrorCode status=U_ZERO_ERROR;char16_t canonical[128];UBool system=false;
        (void)ucal_getCanonicalTimeZoneID(zone.data(),static_cast<std::int32_t>(zone.size()),canonical,static_cast<std::int32_t>(std::size(canonical)),&system,&status);
        if(U_FAILURE(status) || !system)return {};
    }else{
        UErrorCode status=U_ZERO_ERROR;char16_t text[128];
        const auto size=ucal_getHostTimeZone(text,static_cast<std::int32_t>(std::size(text)),&status);
        if(U_FAILURE(status) || size<=0 || size>=static_cast<std::int32_t>(std::size(text)))return {};
        zone.assign(text,static_cast<std::size_t>(size));
    }
    auto name=windows_name(zone);if(name.empty())name=zone;
    return describe(zone,name);
}
const std::vector<MachineTimeZone>& catalog(){
    static const auto value=[]{
        std::map<std::u16string,std::u16string> zones;
        UErrorCode status=U_ZERO_ERROR;
        const std::unique_ptr<UEnumeration,EnumerationClose> ids(ucal_openTimeZoneIDEnumeration(UCAL_ZONE_TYPE_CANONICAL,nullptr,nullptr,&status));
        if(U_SUCCESS(status))for(;;){
            std::int32_t size=0;const auto* text=uenum_unext(ids.get(),&size,&status);if(!text || U_FAILURE(status))break;
            auto name=windows_name({text,static_cast<std::size_t>(size)});if(name.empty() || zones.contains(name))continue;
            // 一個 Windows 名稱對應多個地區時，以「全球」代表地區的規則為準。
            char16_t representative[128];UErrorCode mapping=U_ZERO_ERROR;
            const auto length=ucal_getTimeZoneIDForWindowsID(name.data(),static_cast<std::int32_t>(name.size()),"001",representative,static_cast<std::int32_t>(std::size(representative)),&mapping);
            std::u16string zone=U_SUCCESS(mapping) && length>0 && length<static_cast<std::int32_t>(std::size(representative))?
                std::u16string(representative,static_cast<std::size_t>(length)):std::u16string(text,static_cast<std::size_t>(size));
            zones.emplace(std::move(name),std::move(zone));
        }
        std::vector<MachineTimeZone> result;result.reserve(zones.size()+1);
        for(const auto& [name,zone]:zones)if(const auto data=describe(zone,name))result.push_back(*data);
        return result;
    }();
    return value;
}
}
