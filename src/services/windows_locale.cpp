#include "crt_ctype_tables.hpp"
#include "msvcp_locale_vectors.hpp"
#include "crt_locale_pointers.hpp"
#include "crt_locale_contexts.hpp"
#include "crt_locale_exports.hpp"
#include "ansi_codepage.hpp"
#include <set>
#include "x64arm/windows_services.hpp"
#include "x64arm/pe_loader.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/windows_system_paths.hpp"
#include "builtin_pe_images.hpp"
#include "file_mui_info.hpp"
#include "mui_language_packages.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_security_attributes.hpp"
#include "automation_value.hpp"
#include "windows_locale_data.hpp"
#include "locale_code_pages.hpp"
#include "crt_uchar_service.hpp"
#include "crt_multibyte_state.hpp"
#include "crt_string_conversion.hpp"
#include "crt_time_storage.hpp"
#include "guest_crt_state.h"
#include "windows_crt_character.hpp"
#include "guest_heap_cache_layout.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <span>
#include <bit>
#include <chrono>
#include <tuple>
#include <unicode/udat.h>
#include <unicode/ucnv.h>
#include <unicode/ucnv_err.h>
#include "nls_converter_callback.hpp"
#include <unicode/unum.h>
#include <unicode/udatpg.h>
#include <unicode/uchar.h>
#include <unicode/ucol.h>
#include <unicode/usearch.h>
#include <unicode/uregex.h>
#include <unicode/unorm2.h>
#include <unicode/uscript.h>
#include <unicode/ustring.h>
#include <unicode/utrans.h>
#include <unicode/ulocdata.h>
#include <unicode/ucurr.h>
#include <unicode/uloc.h>
#include <unicode/uldnames.h>
#include <unicode/uenum.h>
#include "idn_conversion.hpp"
#include "mlang_rfc1766.hpp"
#include "mlang_conversion.hpp"
#include "crt_c_locale.hpp"
#include "text_unicode.h"
#include <mutex>
#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace x64arm {
struct WindowsLocaleState {
    mlang::ConversionState converters;
    std::optional<unsigned> automation_mode;
    std::map<std::uint32_t,std::pair<std::u16string,automation::LocaleProfile>> cached_profiles;
    std::map<std::uint32_t,std::uint64_t> nls_locale_blocks; // NlsValidateLocale：每個已解析 LCID 一份常駐區塊
    std::uint64_t kernelbase_global_data{};                  // KernelBaseGetGlobalData：程序內單一常駐區塊
};
namespace {
struct Locale {std::u16string name;std::uint32_t id{};bool neutral{};};
std::u16string key(std::u16string value){for(auto& c:value){if(c==u'_')c=u'-';if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);}return value;}
#if defined(__APPLE__)
struct Release {void operator()(const void* value)const{if(value)CFRelease(value);}};
template<class T>using Owned=std::unique_ptr<std::remove_pointer_t<T>,Release>;
std::u16string string(CFStringRef value){if(!value)return {};std::u16string out(static_cast<std::size_t>(CFStringGetLength(value)),0);CFStringGetCharacters(value,CFRangeMake(0,static_cast<CFIndex>(out.size())),reinterpret_cast<UniChar*>(out.data()));std::replace(out.begin(),out.end(),u'_',u'-');return out;}
std::uint32_t locale_code(std::u16string_view name){
    auto identifier=std::u16string(name);std::replace(identifier.begin(),identifier.end(),u'-',u'_');
    Owned<CFStringRef> value(CFStringCreateWithCharacters(nullptr,reinterpret_cast<const UniChar*>(identifier.data()),static_cast<CFIndex>(identifier.size())));
    return CFLocaleGetWindowsLocaleCodeFromLocaleIdentifier(value.get());
}
// Windows 的既有中文地區 LCID 使用 zh-地區；CoreFoundation 帶有額外的 script subtag。
std::u16string windows_name(std::u16string name){
    if(name==u"zh-Hans-CN" || name==u"zh-Hans-SG" || name==u"zh-Hant-TW" || name==u"zh-Hant-HK" || name==u"zh-Hant-MO")name.erase(3,5);
    return name;
}
std::u16string locale_name(std::uint32_t id){Owned<CFStringRef> value(CFLocaleCreateLocaleIdentifierFromWindowsLocaleCode(nullptr,id));return windows_name(string(value.get()));}
const std::map<std::u16string,Locale>& locales(){
    static const auto catalog=[] {
        std::map<std::u16string,Locale> values;
        Owned<CFArrayRef> names(CFLocaleCopyAvailableLocaleIdentifiers());if(!names)throw std::bad_alloc();
        for(CFIndex i=0;i<CFArrayGetCount(names.get());++i){const auto name=static_cast<CFStringRef>(CFArrayGetValueAtIndex(names.get(),i));
            auto text=windows_name(string(name));if(text.empty() || text.size()>=85 || text.find(u'@')!=text.npos)continue;
            Owned<CFDictionaryRef> parts(CFLocaleCreateComponentsFromLocaleIdentifier(nullptr,name));
            const bool neutral=!parts || !CFDictionaryContainsKey(parts.get(),kCFLocaleCountryCode);
            auto id=CFLocaleGetWindowsLocaleCodeFromLocaleIdentifier(name);
            // ICU 有時將未知地區回退到語言 ID；這些 CLDR locale 不能冒用其他地區的 LCID。
            if(!neutral && key(locale_name(id))!=key(text))id=0x1000;
            values.emplace(key(text),Locale{text,id?id:0x1000,neutral});
        }
        values.emplace(u"",Locale{u"",0x7f,false});return values;
    }();return catalog;
}
#else
const std::map<std::u16string,Locale>& locales(){static const std::map<std::u16string,Locale> empty;return empty;}
std::u16string locale_name(std::uint32_t){return {};}
std::uint32_t locale_code(std::u16string_view){return 0;}
#endif
std::optional<Locale> named(std::u16string_view value){const auto found=locales().find(key(std::u16string(value)));if(found==locales().end())return {};return found->second;}
std::u16string requested_locale_name(const GuestMemory& memory,std::uint64_t pointer){
    auto value=pointer?read_utf16(memory,GuestAddress{pointer},85):std::u16string(u"en-US");
    if(value==u"!x-sys-default-locale")value=u"en-US";return value;
}
std::string codepage_encoding(std::uint32_t page){
    return page==65000?std::string{"UTF-7"}:page==65001?std::string{"UTF-8"}:page==20127?std::string{"US-ASCII"}:"windows-"+std::to_string(page);
}
std::optional<Locale> numbered(std::uint32_t id){
    if(id==0x400 || id==0x800)id=0x409;
    if(id==0x7f)return named(u"");
    if(!id || id==0x1000 || id==0xc00 || id==0x1400 || id>0xffff)return {};
    const auto name=locale_name(id);if(name.empty() || locale_code(name)!=id)return {};
    auto value=named(name);if(!value)return {};value->id=id;return value;
}
// STL C 匯出所在的 DLL：msvcp140 的 _Collvec／_Cvtvec 帶 locale 名稱，VC8～VC10 以 LCID 識別 locale。
bool msvcp_legacy_vectors(std::string_view family){return family=="msvcp90.dll" || family=="msvcp100.dll";}
bool msvcp_c_family(std::string_view family){return family=="msvcp140.dll" || family=="msvcp110.dll" || family=="msvcp120.dll" || msvcp_legacy_vectors(family);}
// _Collvec：msvcp140 為｛碼頁, locale 名稱｝（名稱 NULL 即 C locale），VC8～VC10 為｛LCID, 碼頁｝（LCID 0 即 C locale）；未提供時取目前 LC_COLLATE。
struct MsvcpCollation {bool classic{true};std::uint32_t page{};std::optional<Locale> locale;};
MsvcpCollation msvcp_collation(const GuestMemory& memory,std::uint64_t vector,std::string_view family,bool x86,const CrtLocaleCategory* current){
    MsvcpCollation result;
    if(current){
        result.page=current->codepage;
        if(current->lcid){result.classic=false;result.locale=numbered(current->lcid);}
        return result;
    }
    if(msvcp_legacy_vectors(family)){
        const auto lcid=static_cast<std::uint32_t>(memory.load(GuestAddress{vector},32));result.page=static_cast<std::uint32_t>(memory.load(GuestAddress{vector+4},32));
        if(lcid){result.classic=false;result.locale=numbered(lcid);}
        return result;
    }
    result.page=static_cast<std::uint32_t>(memory.load(GuestAddress{vector},32));
    const auto name=memory.load(GuestAddress{vector+(x86?4U:8U)},x86?32:64);
    if(name){result.classic=false;result.locale=named(read_utf16(memory,GuestAddress{name},255));}
    return result;
}
// 舊式 LGRPID 分類與 LCID 共用宿主 NLS 目錄；不另安裝或載入 Windows 語言包。
// 自訂／中性 locale 仍由 EnumSystemLocalesEx 提供，不冒用具體地區的 LCID。
constexpr std::u16string_view language_group_names[]{
    u"Western Europe and United States",u"Central Europe",u"Baltic",u"Greek",u"Cyrillic",
    u"Turkic",u"Japanese",u"Korean",u"Traditional Chinese",u"Simplified Chinese",u"Thai",
    u"Hebrew",u"Arabic",u"Vietnamese",u"Indic",u"Georgian",u"Armenian"};
unsigned language_group(const Locale& locale){
    const auto language=locale.id&0x3ffU;
    switch(language){
    case 4:return locale.id==0x404 || locale.id==0xc04 || locale.id==0x1404?9:10;
    case 0x11:return 7;case 0x12:return 8;case 0x1e:return 11;case 0xd:return 12;
    case 0x2a:return 14;case 0x37:return 16;case 0x2b:return 17;
    case 5:case 0xe:case 0x15:case 0x18:case 0x1b:case 0x1c:case 0x24:case 0x2e:return 2;
    case 0x25:case 0x26:case 0x27:return 3;
    default:break;
    }
    auto name=utf16_to_utf8(locale.name);std::replace(name.begin(),name.end(),'-','_');
    UScriptCode scripts[8]{};UErrorCode error=U_ZERO_ERROR;
    const auto count=uscript_getCode(name.c_str(),scripts,8,&error);
    if(U_FAILURE(error) || count!=1)return 0;
    switch(scripts[0]){
    case USCRIPT_LATIN:
        if(language==0x1f || language==0x2c || language==0x43 || language==0x42)return 6;
        return language==0x1a?2:1;
    case USCRIPT_GREEK:return 4;
    case USCRIPT_CYRILLIC:return 5;
    case USCRIPT_ARABIC:case USCRIPT_SYRIAC:case USCRIPT_THAANA:return 13;
    case USCRIPT_DEVANAGARI:case USCRIPT_BENGALI:case USCRIPT_GURMUKHI:case USCRIPT_GUJARATI:
    case USCRIPT_ORIYA:case USCRIPT_TAMIL:case USCRIPT_TELUGU:case USCRIPT_KANNADA:
    case USCRIPT_MALAYALAM:case USCRIPT_SINHALA:return 15;
    default:return 0; // 新字體不捏造成舊式 Windows 語言群組。
    }
}
const std::array<std::vector<std::uint32_t>,std::size(language_group_names)>& language_group_locales(){
    static const auto groups=[] {
        std::array<std::vector<std::uint32_t>,std::size(language_group_names)> result;
        for(const auto& [name,locale]:locales()){
            (void)name;
            if(locale.neutral || locale.name.empty() || locale.id==0x1000 || !numbered(locale.id))continue;
            if(const auto group=language_group(locale))result[group-1].push_back(locale.id);
        }
        for(auto& ids:result){std::sort(ids.begin(),ids.end());ids.erase(std::unique(ids.begin(),ids.end()),ids.end());}
        return result;
    }();return groups;
}
// 地區的 ANSI 碼頁與程序 ACP 獨立；Unicode 專用地區在 ANSI 路徑使用程序碼頁。
std::uint32_t locale_ansi_page(const Locale& locale){
    const auto page=locale_pages::lookup(key(locale.name)).ansi;
    return page ? page : process_ansi_codepage();
}
std::string ansi_encoding(const Locale& locale,bool acp=false){
    return codepage_encoding(acp ? process_ansi_codepage() : locale_ansi_page(locale));
}
std::u16string ansi_input(const GuestMemory& memory,std::uint64_t address,std::int32_t count,bool terminator,const std::string& encoding,bool strict=false,bool stop_at_null=false,std::int32_t max_count=1048576){
    std::string bytes;
    if(count<0){bytes=read_ansi(memory,address,1048576);if(terminator)bytes.push_back(0);}
    else{
        if(count>max_count)throw HostCallFault("ANSI NLS string exceeds limit");
        const auto length=static_cast<std::size_t>(count);
        if(length)memory.check(GuestAddress{address},length,Access::Read);
        bytes.resize(length);
        memory.read(GuestAddress{address},{reinterpret_cast<std::uint8_t*>(bytes.data()),length});
    }
    if(stop_at_null)if(const auto end=bytes.find('\0');end!=bytes.npos)bytes.resize(end);
    UErrorCode error=U_ZERO_ERROR;std::unique_ptr<UConverter,decltype(&ucnv_close)> converter(ucnv_open(encoding.c_str(),&error),ucnv_close);
    if(U_FAILURE(error))throw HostCallFault("ANSI NLS converter unavailable");
    if(strict){ucnv_setToUCallBack(converter.get(),UCNV_TO_U_CALLBACK_STOP,nullptr,nullptr,nullptr,&error);if(U_FAILURE(error))throw HostCallFault("ANSI NLS strict converter unavailable");}
    error=U_ZERO_ERROR;const auto size=ucnv_toUChars(converter.get(),nullptr,0,bytes.data(),static_cast<std::int32_t>(bytes.size()),&error);
    if(U_FAILURE(error) && error!=U_BUFFER_OVERFLOW_ERROR)throw HostCallFault("ANSI NLS decoding failed");error=U_ZERO_ERROR;
    std::u16string text(static_cast<std::size_t>(size),0);ucnv_toUChars(converter.get(),text.data(),size,bytes.data(),static_cast<std::int32_t>(bytes.size()),&error);
    if(U_FAILURE(error))throw HostCallFault("ANSI NLS decoding failed");return text;
}
std::vector<std::uint8_t> ansi_output(std::u16string_view text,const std::string& encoding){
    UErrorCode error=U_ZERO_ERROR;std::unique_ptr<UConverter,decltype(&ucnv_close)> converter(ucnv_open(encoding.c_str(),&error),ucnv_close);
    if(U_FAILURE(error))throw HostCallFault("ANSI NLS converter unavailable");
    const auto size=ucnv_fromUChars(converter.get(),nullptr,0,text.data(),static_cast<std::int32_t>(text.size()),&error);error=U_ZERO_ERROR;
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));ucnv_fromUChars(converter.get(),reinterpret_cast<char*>(bytes.data()),size,text.data(),static_cast<std::int32_t>(text.size()),&error);
    if(U_FAILURE(error))throw HostCallFault("ANSI NLS encoding failed");return bytes;
}
std::optional<Locale> specific(Locale value){
    if(!value.neutral)return value;
    // Windows 預設 sublanguage；中文的簡體預設為中國，繁體使用臺灣。
    const auto normalized=key(value.name);
    const auto id=normalized==u"zh" || normalized==u"zh-hans"?0x804U:normalized==u"zh-hant"?0x404U:(value.id&0x3ffU)|0x400U;
    const auto candidate=numbered(id);const auto language=normalized.substr(0,normalized.find(u'-'));
    if(candidate && key(candidate->name).starts_with(language+u"-"))return candidate;
    return {};
}
using NumberFormat=std::unique_ptr<UNumberFormat,decltype(&unum_close)>;
std::u16string number_symbol(UNumberFormat* format,UNumberFormatSymbol symbol){
    UErrorCode error=U_ZERO_ERROR;const auto size=unum_getSymbol(format,symbol,nullptr,0,&error);error=U_ZERO_ERROR;
    std::u16string result(static_cast<std::size_t>(size),0);unum_getSymbol(format,symbol,result.data(),size,&error);if(U_FAILURE(error))throw std::runtime_error("數值格式符號查詢失敗");return result;
}
std::u16string number_text(UNumberFormat* format,std::string_view source){
    UErrorCode error=U_ZERO_ERROR;const auto size=unum_formatDecimal(format,source.data(),static_cast<std::int32_t>(source.size()),nullptr,0,nullptr,&error);error=U_ZERO_ERROR;
    std::u16string result(static_cast<std::size_t>(size),0);unum_formatDecimal(format,source.data(),static_cast<std::int32_t>(source.size()),result.data(),size,nullptr,&error);if(U_FAILURE(error))throw std::runtime_error("數值格式化失敗");return result;
}
std::u16string group_number(std::u16string_view source,unsigned grouping,std::u16string_view separator){
    if(!grouping || separator.empty())return std::u16string(source);const auto sizes=std::to_string(grouping);std::size_t at=source.size(),index=0;std::u16string result;
    while(at){const auto width=static_cast<std::size_t>(sizes[index]-'0'),take=width?std::min(at,width):at;
        if(!result.empty())result=std::u16string(separator)+result;result=std::u16string(source.substr(at-take,take))+result;at-=take;if(index+1<sizes.size())++index;
    }return result;
}
std::u16string decorate_number(std::u16string_view pattern,std::u16string_view number,std::u16string_view symbol,std::u16string_view sign){
    std::u16string out;for(auto c:pattern){if(c==u'n')out+=number;else if(c==u'$')out+=symbol;else if(c==u'-')out+=sign;else out+=c;}return out;
}

using DateFormat=std::unique_ptr<UDateFormat,decltype(&udat_close)>;
std::u16string date_pattern(UDateFormat* format){
    UErrorCode error=U_ZERO_ERROR;const auto size=udat_toPattern(format,false,nullptr,0,&error);error=U_ZERO_ERROR;
    std::u16string out(static_cast<std::size_t>(size),0);udat_toPattern(format,false,out.data(),size,&error);if(U_FAILURE(error))throw std::runtime_error("日期格式查詢失敗");
    // CLDR 42 起時間樣式在 AM／PM 前使用窄不換行空白（U+202F）；Windows 的地區格式一律是一般空白（en-US 為 h:mm:ss tt），
    // 不換成一般空白時 GetLocaleInfo／GetTimeFormat 的結果與 Windows 不同，缺字型的介面也會顯示成方框。
    std::replace(out.begin(),out.end(),u'\u202f',u' ');return out;
}
std::u16string date_text(UDateFormat* format,UDate stamp){
    UErrorCode error=U_ZERO_ERROR;const auto size=udat_format(format,stamp,nullptr,0,nullptr,&error);error=U_ZERO_ERROR;
    std::u16string out(static_cast<std::size_t>(size),0);udat_format(format,stamp,out.data(),size,nullptr,&error);if(U_FAILURE(error))throw std::runtime_error("日期格式化失敗");return out;
}
std::u16string quote_pattern(std::u16string_view text){std::u16string result=u"'";for(auto c:text){result+=c;if(c==u'\'')result+=c;}result+=u'\'';return result;}
struct DateToken {char16_t field{};std::u16string text;};
std::vector<DateToken> date_tokens(std::u16string_view pattern){
    std::vector<DateToken> result;bool quoted=false;std::u16string literal;
    const auto flush=[&](){if(!literal.empty()){result.push_back({0,std::move(literal)});literal.clear();}};
    for(std::size_t i=0;i<pattern.size();){const auto c=pattern[i++];if(c==u'\''){
        if(i<pattern.size() && pattern[i]==u'\''){literal+=u'\'';++i;}else quoted=!quoted;continue;}
        if(!quoted && ((c>=u'A' && c<=u'Z') || (c>=u'a' && c<=u'z'))){flush();std::u16string run(1,c);while(i<pattern.size() && pattern[i]==c){run+=c;++i;}result.push_back({c,std::move(run)});}
        else literal+=c;
    }flush();return result;
}
// 與 Windows NLS 樣式相同，只有含字母（含 CJK 等文字）或引號的字面文字才加引號；標點與空白直接保留，ICU 亦同樣視為字面。
std::u16string literal_pattern(std::u16string_view text){
    return std::any_of(text.begin(),text.end(),[](char16_t c){return c==u'\'' || u_isalpha(c);})?quote_pattern(text):std::u16string(text);
}
std::u16string render_pattern(const std::vector<DateToken>& tokens){
    std::u16string result,literal;for(const auto& token:tokens){if(!token.field)literal+=token.text;else{if(!literal.empty()){result+=literal_pattern(literal);literal.clear();}result+=token.text;}}
    if(!literal.empty())result+=literal_pattern(literal);return result;
}
void month_pattern_context(std::vector<DateToken>& tokens){
    // 星期 ddd/dddd 已轉成 ICU E；引號內的 d 是 literal，不構成日期數字。
    const bool genitive=std::any_of(tokens.begin(),tokens.end(),[](const DateToken& token){return token.field==u'd' && token.text.size()<=2;});
    for(auto& token:tokens)if((token.field==u'M' || token.field==u'L') && token.text.size()>=3)token.text.assign(token.text.size(),genitive?u'M':u'L');
}
std::u16string time_pattern(std::u16string_view source,unsigned flags,bool windows,std::u16string_view marker){
    auto tokens=date_tokens(source);std::vector<DateToken> out;
    for(std::size_t i=0;i<tokens.size();++i){auto token=tokens[i];const auto c=token.field;
        const bool remove=((flags&1U) && (c==u'm' || c==u's')) || ((flags&2U) && c==u's') || ((flags&4U) && (c==u'a' || c==u't'));
        if(remove){if(!out.empty() && !out.back().field)out.pop_back();else if(i+1<tokens.size() && !tokens[i+1].field)++i;continue;}
        if(c==u'h' || c==u'H'){token.field=(flags&8U)?u'H':c;token.text.assign(std::min<std::size_t>(2,token.text.size()),token.field);}
        else if(windows && c==u't'){token.field=0;token.text=std::u16string(token.text.size()==1?marker.substr(0,1):marker);}
        else if(windows && c && c!=u'm' && c!=u's')token.field=0;
        out.push_back(std::move(token));
    }
    return render_pattern(out);
}
std::u16string windows_date_pattern(std::u16string_view source){
    auto tokens=date_tokens(source);
    for(auto& token:tokens){
        const auto c=token.field;const auto size=token.text.size();
        if(c==u'd')token.text.assign(std::min<std::size_t>(size,4),size>=3?u'E':u'd');
        else if(c==u'M')token.text.assign(std::min<std::size_t>(size,4),u'M');
        else if(c==u'y')token.text.assign(size<=2?2:4,u'y');else if(c==u'g')token.text=u"G";
        else token.field=0;
    }month_pattern_context(tokens);return render_pattern(tokens);
}

constexpr std::uint32_t compare_flags=0x0803103fU;
std::u16string counted_string(const GuestMemory& memory,std::uint64_t pointer,std::int32_t count,bool terminate){
    if(count<0){auto value=read_utf16(memory,GuestAddress{pointer});if(terminate)value.push_back(0);return value;}
    memory.check(GuestAddress{pointer},static_cast<std::uint64_t>(count)*2,Access::Read);
    std::u16string value(static_cast<std::size_t>(count),0);
    for(std::size_t i=0;i<value.size();++i)value[i]=static_cast<char16_t>(memory.load(GuestAddress{pointer+i*2},16));
    return value;
}
std::string icu_locale(const Locale& locale){auto result=utf16_to_utf8(locale.name);std::replace(result.begin(),result.end(),'-','_');return result;}
#include "windows_locale_info.inc"
#include "windows_calendar_info.inc"
std::u16string transform(std::u16string value,std::u16string_view rule){
    UErrorCode error=U_ZERO_ERROR;
    std::unique_ptr<UTransliterator,decltype(&utrans_close)> trans(utrans_openU(rule.data(),static_cast<std::int32_t>(rule.size()),UTRANS_FORWARD,nullptr,0,nullptr,&error),utrans_close);
    if(U_FAILURE(error) || !trans)throw std::runtime_error("無法建立 ICU 字串轉換");
    std::int32_t capacity=static_cast<std::int32_t>(value.size()*2+32);
    for(;;){auto output=value;output.resize(static_cast<std::size_t>(capacity));auto length=static_cast<std::int32_t>(value.size()),limit=length;error=U_ZERO_ERROR;
        utrans_transUChars(trans.get(),output.data(),&length,capacity,0,&limit,&error);
        if(error==U_BUFFER_OVERFLOW_ERROR){capacity=std::max(capacity*2,length+1);continue;}
        if(U_FAILURE(error))throw std::runtime_error("ICU 字串轉換失敗");output.resize(static_cast<std::size_t>(length));return output;
    }
}
std::u16string expand_ligatures(std::u16string_view input){
    // Windows NLS 的連字也包含 thorn、sharp s 與帶重音的 AE；單獨 NFKC 不會展開這些字元。
    static constexpr std::pair<char16_t,std::u16string_view> expansions[]{
        {u'\u00c6',u"AE"},{u'\u00de',u"TH"},{u'\u00df',u"ss"},{u'\u00e6',u"ae"},{u'\u00fe',u"th"},
        {u'\u0132',u"IJ"},{u'\u0133',u"ij"},{u'\u0152',u"OE"},{u'\u0153',u"oe"},
        {u'\u01c4',u"D\u017d"},{u'\u01c5',u"D\u017e"},{u'\u01c6',u"d\u017e"},
        {u'\u01c7',u"LJ"},{u'\u01c8',u"Lj"},{u'\u01c9',u"lj"},{u'\u01ca',u"NJ"},{u'\u01cb',u"Nj"},{u'\u01cc',u"nj"},
        {u'\u01e2',u"\u0100\u0112"},{u'\u01e3',u"\u0101\u0113"},{u'\u01f1',u"DZ"},{u'\u01f2',u"Dz"},{u'\u01f3',u"dz"},
        {u'\u01fc',u"\u00c1\u00c9"},{u'\u01fd',u"\u00e1\u00e9"},
        {u'\u05f0',u"\u05d5\u05d5"},{u'\u05f1',u"\u05d5\u05d9"},{u'\u05f2',u"\u05d9\u05d9"},
        {u'\ufb00',u"ff"},{u'\ufb01',u"fi"},{u'\ufb02',u"fl"},{u'\ufb03',u"ffi"},{u'\ufb04',u"ffl"},{u'\ufb05',u"\u017ft"},{u'\ufb06',u"st"}
    };
    std::u16string output;
    for(std::size_t at=0;at<input.size();){
        const auto start=at;UChar32 code=input[at++];
        if(code>=0xd800 && code<=0xdbff && at<input.size() && input[at]>=0xdc00 && input[at]<=0xdfff)code=0x10000+((code-0xd800)<<10)+(input[at++]-0xdc00);
        const auto known=std::find_if(std::begin(expansions),std::end(expansions),[&](const auto& item){return item.first==code;});
        if(known!=std::end(expansions)){output+=known->second;continue;}
        char name[192]{};UErrorCode error=U_ZERO_ERROR;u_charName(code,U_UNICODE_CHAR_NAME,name,sizeof name,&error);
        const auto part=std::u16string(input.substr(start,at-start));
        output+=U_SUCCESS(error) && std::string_view(name).find("LIGATURE")!=std::string_view::npos?transform(part,u"NFKC"):part;
    }
    return output;
}
std::u16string fold_digits(std::u16string_view input){
    std::u16string output;
    for(std::size_t at=0;at<input.size();){
        const auto start=at;UChar32 code=input[at++];
        if(code>=0xd800 && code<=0xdbff && at<input.size() && input[at]>=0xdc00 && input[at]<=0xdfff)code=0x10000+((code-0xd800)<<10)+(input[at++]-0xdc00);
        const auto category=u_charType(code);const auto number=u_getNumericValue(code);
        const bool digit=category==U_DECIMAL_DIGIT_NUMBER || category==U_OTHER_NUMBER || category==U_NON_SPACING_MARK || code==0x3007 || (code>=0x3021 && code<=0x3029);
        if(digit && number>=0 && number<=9 && number==static_cast<int>(number))output.push_back(static_cast<char16_t>(u'0'+static_cast<int>(number)));
        else output+=input.substr(start,at-start);
    }
    return output;
}
std::u16string sort_input(std::u16string text,std::uint32_t flags){
    if(flags&0x20000U)text=transform(std::move(text),u"Fullwidth-Halfwidth");
    if(flags&0x10000U)text=transform(std::move(text),u"Katakana-Hiragana");
    // Windows 比較忽略 Arabic tatweel；不移除其他有語義的字元。
    std::erase(text,u'\u0640');return text;
}
using Collator=std::unique_ptr<UCollator,decltype(&ucol_close)>;
Collator collator(const Locale& locale,std::uint32_t flags){
    UErrorCode error=U_ZERO_ERROR;Collator value(ucol_open(icu_locale(locale).c_str(),&error),ucol_close);
    if(U_FAILURE(error) || !value)return {nullptr,ucol_close};
    const bool ignore_case=flags&0x11U,ignore_accent=flags&0x22U;
    ucol_setStrength(value.get(),ignore_accent?UCOL_PRIMARY:ignore_case?UCOL_SECONDARY:UCOL_TERTIARY);
    ucol_setAttribute(value.get(),UCOL_CASE_LEVEL,ignore_accent&&!ignore_case?UCOL_ON:UCOL_OFF,&error);
    ucol_setAttribute(value.get(),UCOL_NORMALIZATION_MODE,UCOL_ON,&error);
    ucol_setAttribute(value.get(),UCOL_NUMERIC_COLLATION,flags&8U?UCOL_ON:UCOL_OFF,&error);
    ucol_setAttribute(value.get(),UCOL_ALTERNATE_HANDLING,flags&4U?UCOL_SHIFTED:UCOL_NON_IGNORABLE,&error);
    if(flags&4U)ucol_setMaxVariable(value.get(),UCOL_REORDER_CODE_SYMBOL,&error);
    if(U_FAILURE(error))value.reset();return value;
}
std::optional<int> collate_strings(std::u16string left,std::u16string right,const Locale& locale,std::uint32_t flags){
    left=sort_input(std::move(left),flags);right=sort_input(std::move(right),flags);
    const auto order=collator(locale,flags);if(!order)return {};
    const auto result=ucol_strcoll(order.get(),left.data(),static_cast<std::int32_t>(left.size()),right.data(),static_cast<std::int32_t>(right.size()));
    return result==UCOL_LESS?-1:result==UCOL_GREATER?1:0;
}
// FindNLSString：以同一個 collator 比對來源子字串，回傳（位置, 長度）；每個起點最多試到值長度的四倍加八，避免平方成本。
std::optional<std::pair<std::size_t,std::size_t>> find_collated(std::u16string_view source,std::u16string value,const Locale& locale,std::uint32_t flags,std::uint32_t direction){
    const auto order=collator(locale,flags);if(!order)return {};value=sort_input(std::move(value),flags);
    const auto reach=value.size()*4+8;
    const auto equal=[&](std::size_t at,std::size_t length){const auto text=sort_input(std::u16string(source.substr(at,length)),flags);
        return ucol_strcoll(order.get(),text.data(),static_cast<std::int32_t>(text.size()),value.data(),static_cast<std::int32_t>(value.size()))==UCOL_EQUAL;};
    const auto from=[&](std::size_t at)->std::optional<std::size_t>{for(std::size_t length=0;length<=std::min(source.size()-at,reach);++length)if(equal(at,length))return length;return {};};
    if(direction==0x00100000U){if(const auto length=from(0))return std::pair{std::size_t{0},*length};return {};}
    if(direction==0x00200000U){for(std::size_t length=0;length<=std::min(source.size(),reach);++length)if(equal(source.size()-length,length))return std::pair{source.size()-length,length};return {};}
    if(direction==0x00800000U){for(std::size_t at=source.size()+1;at-->0;)if(const auto length=from(at))return std::pair{at,*length};return {};}
    for(std::size_t at=0;at<=source.size();++at)if(const auto length=from(at))return std::pair{at,*length};
    return {};
}
std::optional<std::vector<std::uint8_t>> collation_key(std::u16string text,const Locale& locale,std::uint32_t flags){
    text=sort_input(std::move(text),flags);const auto order=collator(locale,flags);if(!order)return {};
    const auto size=ucol_getSortKey(order.get(),text.data(),static_cast<std::int32_t>(text.size()),nullptr,0);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    ucol_getSortKey(order.get(),text.data(),static_cast<std::int32_t>(text.size()),bytes.data(),size);return bytes;
}
std::u16string map_case(const std::u16string& text,const Locale& locale,std::uint32_t mode){
    const auto name=icu_locale(locale);UErrorCode error=U_ZERO_ERROR;
    if(mode==0x100 || mode==0x200){
        // Windows 的 LCMAP_LOWERCASE／LCMAP_UPPERCASE 逐一對應、長度不變（ß 不展開成 SS、ŉ 不展開）。完整對應會讓結果變長，
        // CRT 以 255 字元的表建立 tolower／toupper 對照時 WideCharToMultiByte 就緩衝不足（setlocale 的字元類別初始化失敗）。
        // 逐字元套用地區規則（土耳其語 i／İ 等一對一規則仍有效）；結果不是單一字元時改用簡單對應。
        std::u16string out=text;
        for(std::size_t i=0;i<out.size();++i){
            const auto unit=out[i];
            if(U16_IS_LEAD(unit) && i+1<out.size() && U16_IS_TRAIL(out[i+1])){
                const auto point=U16_GET_SUPPLEMENTARY(unit,out[i+1]);const auto mapped=mode==0x100?u_tolower(point):u_toupper(point);
                if(mapped>0xffff){out[i]=U16_LEAD(mapped);out[i+1]=U16_TRAIL(mapped);}
                ++i;continue;
            }
            if(U16_IS_SURROGATE(unit))continue;
            char16_t single[4]{};UErrorCode status=U_ZERO_ERROR;
            const auto count=mode==0x100?u_strToLower(single,4,&unit,1,name.c_str(),&status):u_strToUpper(single,4,&unit,1,name.c_str(),&status);
            if(U_SUCCESS(status) && count==1)out[i]=single[0];
            else{const auto mapped=mode==0x100?u_tolower(static_cast<UChar32>(unit)):u_toupper(static_cast<UChar32>(unit));if(mapped<=0xffff)out[i]=static_cast<char16_t>(mapped);}
        }
        return out;
    }
    const auto apply=[&](char16_t* output,std::int32_t capacity){const auto length=static_cast<std::int32_t>(text.size());
        if(mode==0x100)return u_strToLower(output,capacity,text.data(),length,name.c_str(),&error);
        if(mode==0x200)return u_strToUpper(output,capacity,text.data(),length,name.c_str(),&error);
        return u_strToTitle(output,capacity,text.data(),length,nullptr,name.c_str(),&error);
    };
    const auto required=apply(nullptr,0);if(error!=U_BUFFER_OVERFLOW_ERROR && U_FAILURE(error))throw std::runtime_error("ICU 大小寫長度查詢失敗");
    std::u16string out(static_cast<std::size_t>(required),0);error=U_ZERO_ERROR;apply(out.data(),required);
    if(U_FAILURE(error))throw std::runtime_error("ICU 大小寫轉換失敗");return out;
}
std::uint16_t character_type(char16_t code,unsigned type){
    const UChar32 c=code;unsigned result=0;const auto category=u_charType(c);
    if(type==1){
        if(u_isupper(c))result|=1;if(u_islower(c))result|=2;if(u_isdigit(c))result|=4;
        if(u_isUWhiteSpace(c))result|=8;if(u_ispunct(c))result|=0x10;if(u_iscntrl(c))result|=0x20;
        if(u_isblank(c))result|=0x40;if(u_isxdigit(c))result|=0x80;if(u_isalpha(c))result|=0x100;if(u_isdefined(c))result|=0x200;
    }else if(type==2){
        switch(u_charDirection(c)){
        case U_LEFT_TO_RIGHT:return 1;case U_RIGHT_TO_LEFT:case U_RIGHT_TO_LEFT_ARABIC:return 2;
        case U_EUROPEAN_NUMBER:return 3;case U_EUROPEAN_NUMBER_SEPARATOR:return 4;case U_EUROPEAN_NUMBER_TERMINATOR:return 5;
        case U_ARABIC_NUMBER:return 6;case U_COMMON_NUMBER_SEPARATOR:return 7;case U_BLOCK_SEPARATOR:return 8;
        case U_SEGMENT_SEPARATOR:return 9;case U_WHITE_SPACE_NEUTRAL:return 10;case U_OTHER_NEUTRAL:return 11;default:return 0;
        }
    }else{
        if(category==U_NON_SPACING_MARK || category==U_ENCLOSING_MARK)result|=1;
        if(u_hasBinaryProperty(c,UCHAR_DIACRITIC))result|=2;
        if(u_getIntPropertyValue(c,UCHAR_INDIC_SYLLABIC_CATEGORY)==U_INSC_VOWEL_DEPENDENT)result|=4;
        if(category>=U_MATH_SYMBOL && category<=U_OTHER_SYMBOL)result|=8;
        UErrorCode error=U_ZERO_ERROR;const auto script=uscript_getScript(c,&error);
        if(script==USCRIPT_KATAKANA)result|=0x10;if(script==USCRIPT_HIRAGANA)result|=0x20;
        const auto width=u_getIntPropertyValue(c,UCHAR_EAST_ASIAN_WIDTH);if(width==U_EA_HALFWIDTH)result|=0x40;if(width==U_EA_FULLWIDTH)result|=0x80;
        if(u_hasBinaryProperty(c,UCHAR_IDEOGRAPHIC))result|=0x100;if(c==0x640)result|=0x200;
        if(c==0x640 || c==0x2d || c==0xaa || c==0xba || c==0x3d)result|=0x400;
        if(c>=0xd800 && c<=0xdbff)result|=0x800;if(c>=0xdc00 && c<=0xdfff)result|=0x1000;
        if(u_isalpha(c))result|=0x8000;
    }return static_cast<std::uint16_t>(result);
}

}
std::uint32_t windows_nls_language_group_mask(){
    static const auto mask=[] {std::uint32_t result=0;const auto& groups=language_group_locales();
        for(unsigned i=0;i<groups.size();++i)if(!groups[i].empty())result|=1U<<i;
        return result;
    }();return mask;
}
// UTF-7 是 Windows NLS 字碼頁，最長五個位元組，沒有 DBCS 前導位元組。
std::optional<CrtLocaleCategory> windows_nls_codepage(std::uint32_t page){
    if(page!=65000)return windows_crt_codepage(page);
    CrtLocaleCategory value;value.codepage=page;value.maximum_character_bytes=5;return value;
}
namespace {
struct CodePageTables {
    CrtLocaleCategory category;
    std::vector<std::uint16_t> offsets;
};
const CodePageTables* codepage_tables(std::uint32_t page){
    static std::mutex lock;
    static std::map<std::uint32_t,CodePageTables> cache;
    std::lock_guard guard(lock);
    if(const auto prior=cache.find(page);prior!=cache.end())return &prior->second;
    CodePageTables tables;
    auto& value=tables.category;
    value.codepage=page;
    if(!page)return &cache.emplace(page,std::move(tables)).first->second;
    if(page==65000 || page==1200 || page==1201 || page==12000 || page==12001)return {};
    UErrorCode status=U_ZERO_ERROR;
    const auto encoding=codepage_encoding(page);
    std::unique_ptr<UConverter,decltype(&ucnv_close)> converter(ucnv_open(encoding.c_str(),&status),ucnv_close);
    if(U_FAILURE(status) || !converter)return {};
    // ICU 的最大值以 UTF-16 code unit 計算；Windows CRT 的 UTF-8 字元可佔四個 bytes。
    value.maximum_character_bytes=page==65001?4U:static_cast<unsigned>(ucnv_getMaxCharSize(converter.get()));
    // CRT UTF-8 的 _ismbblead 不把 UTF-8 起始 byte 當成 DBCS lead。
    if(page!=65001 && value.maximum_character_bytes>1){
        std::array<UBool,256> starters{};ucnv_getStarters(converter.get(),starters.data(),&status);
        if(U_FAILURE(status))return {};
        ucnv_setToUCallBack(converter.get(),UCNV_TO_U_CALLBACK_STOP,nullptr,nullptr,nullptr,&status);
        if(U_FAILURE(status))return {};
        for(unsigned first=0;first<256;++first){
            value.lead[first]=starters[first]!=0;if(!value.lead[first])continue;
            // DBCSOffsets 的前 256 個 WORD 索引各前導位元組，後接每列 256 個 UTF-16 碼元。
            // CRT 仍以相同的 ICU 解碼結果判斷尾隨位元組；只有雙位元組碼頁需要產生客體查表。
            const bool dbcs=value.maximum_character_bytes==2;
            if(dbcs && tables.offsets.empty())tables.offsets.resize(256);
            const auto row=tables.offsets.size();
            if(dbcs){
                if(row>UINT16_MAX)return nullptr;
                tables.offsets[first]=static_cast<std::uint16_t>(row);
                // Windows 日文碼頁的 UniDefaultChar 是中點，其他已支援的 DBCS 系統碼頁使用問號。
                tables.offsets.resize(row+256,page==932?0x30fb:u'?');
            }
            for(unsigned second=0;second<256;++second){
                char input[]{static_cast<char>(first),static_cast<char>(second)};const char* next=input;
                status=U_ZERO_ERROR;ucnv_resetToUnicode(converter.get());
                const auto decoded=ucnv_getNextUChar(converter.get(),&next,input+2,&status);
                if(U_SUCCESS(status) && next==input+2){
                    if(second)value.trail[second]=true;
                    if(dbcs && decoded>=0 && decoded<=UINT16_MAX)
                        tables.offsets[row+second]=static_cast<std::uint16_t>(decoded);
                }
            }
        }
    }
    return &cache.emplace(page,std::move(tables)).first->second;
}
}
std::optional<CrtLocaleCategory> windows_crt_codepage(std::uint32_t page){
    if(const auto* tables=codepage_tables(page))return tables->category;
    return {};
}
std::span<const std::uint16_t> windows_nls_dbcs_offsets(std::uint32_t page){
    if(const auto* tables=codepage_tables(page))return tables->offsets;
    return {};
}
namespace {
std::vector<std::uint8_t> nls_words_to_bytes(const std::vector<std::uint16_t>& words){
    std::vector<std::uint8_t> bytes;bytes.reserve(words.size()*2);
    for(const auto value:words){bytes.push_back(static_cast<std::uint8_t>(value));bytes.push_back(static_cast<std::uint8_t>(value>>8));}
    return bytes;
}
}
std::shared_ptr<const std::vector<std::uint8_t>> windows_nls_codepage_file(std::uint32_t page){
    static std::mutex lock;static std::map<std::uint32_t,std::shared_ptr<const std::vector<std::uint8_t>>> cache;
    const std::lock_guard guard(lock);
    if(!page || page==65001 || page>UINT16_MAX)return {};
    if(const auto found=cache.find(page);found!=cache.end())return found->second;
    auto& slot=cache[page];
    const auto* tables=codepage_tables(page);
    if(!tables || tables->category.maximum_character_bytes>2)return slot;
    UErrorCode error=U_ZERO_ERROR;
    std::unique_ptr<UConverter,decltype(&ucnv_close)> converter(ucnv_open(codepage_encoding(page).c_str(),&error),ucnv_close);
    if(U_FAILURE(error) || !converter)return slot;
    // 只有無狀態的單／雙位元組碼頁有 NLS 碼頁檔（ISO-2022、EBCDIC 移位等狀態式碼頁由轉換函式特別處理）。
    const auto type=ucnv_getType(converter.get());
    if(type!=UCNV_SBCS && type!=UCNV_DBCS && type!=UCNV_MBCS && type!=UCNV_LATIN_1 && type!=UCNV_US_ASCII)return slot;
    const auto& info=tables->category;const bool dbcs=info.maximum_character_bytes==2;
    // 預設字元與 GetCPInfoEx 相同：DefaultChar 為 '?'；UniDefaultChar 在日文碼頁是中點，其他為 '?'（與 DBCS 位移表的無效尾隨位元組一致）。
    // TransDefaultChar＝MultiByteTable[DefaultChar]、TransUniDefaultChar＝WideCharTable[UniDefaultChar]（932：U+30FB→0x8145），兩表產生後回填。
    const std::uint16_t default_char='?',uni_default=page==932?0x30fb:u'?';
    std::vector<std::uint16_t> words{13,static_cast<std::uint16_t>(page),static_cast<std::uint16_t>(dbcs?2:1),default_char,uni_default,default_char,uni_default};
    // LeadByte：最多五組 [起, 迄] 範圍，以 0,0 結尾；DBCS 範圍數記全部範圍。
    std::array<std::uint8_t,12> lead{};unsigned lead_at=0;std::uint16_t ranges=0;
    for(unsigned i=0;i<256;++i)if(info.lead[i]){
        const auto first=i;while(i+1<256 && info.lead[i+1])++i;++ranges;
        if(lead_at+2<=10){lead[lead_at++]=static_cast<std::uint8_t>(first);lead[lead_at++]=static_cast<std::uint8_t>(i);}
    }
    for(unsigned i=0;i<12;i+=2)words.push_back(static_cast<std::uint16_t>(lead[i]|(lead[i+1]<<8)));
    const auto wide_offset=words.size();words.push_back(0);
    // MultiByteTable：單位元組的 Unicode 值；前導位元組（後面沒有尾隨位元組時）對應 UniDefaultChar。
    ucnv_setToUCallBack(converter.get(),UCNV_TO_U_CALLBACK_STOP,nullptr,nullptr,nullptr,&error);
    for(unsigned byte=0;byte<256;++byte){
        std::uint16_t value=uni_default;
        if(!info.lead[byte]){
            const char input=static_cast<char>(byte);const char* next=&input;error=U_ZERO_ERROR;ucnv_resetToUnicode(converter.get());
            const auto decoded=ucnv_getNextUChar(converter.get(),&next,&input+1,&error);
            if(U_SUCCESS(error) && decoded>=0 && decoded<=UINT16_MAX)value=static_cast<std::uint16_t>(decoded);
        }
        words.push_back(value);
    }
    words[5]=words[wide_offset+1+default_char];
    words.push_back(0); // 沒有 OEM 字形表
    if(dbcs && !tables->offsets.empty() && ranges){words.push_back(ranges);words.insert(words.end(),tables->offsets.begin(),tables->offsets.end());}
    else words.push_back(0);
    if(words.size()-wide_offset-1>UINT16_MAX)return slot;
    words[wide_offset]=static_cast<std::uint16_t>(words.size()-wide_offset-1);
    // WideCharTable：每個 BMP 碼元的編碼（含最佳對應，與 Windows 碼頁檔相同）；無法對應或代理碼元為 DefaultChar。
    error=U_ZERO_ERROR;ucnv_setFallback(converter.get(),true);
    ucnv_setFromUCallBack(converter.get(),UCNV_FROM_U_CALLBACK_STOP,nullptr,nullptr,nullptr,&error);
    if(U_FAILURE(error))return slot;
    auto bytes=nls_words_to_bytes(words);bytes.reserve(bytes.size()+(dbcs?131072:65536));
    for(unsigned c=0;c<0x10000;++c){
        std::uint16_t value=default_char;
        if(c<0xd800 || c>0xdfff){
            const UChar input=static_cast<UChar>(c);char output[8];error=U_ZERO_ERROR;ucnv_resetFromUnicode(converter.get());
            const auto count=ucnv_fromUChars(converter.get(),output,sizeof(output),&input,1,&error);
            if(U_SUCCESS(error) || error==U_STRING_NOT_TERMINATED_WARNING){
                if(count==1)value=static_cast<std::uint8_t>(output[0]);
                else if(count==2 && dbcs)value=static_cast<std::uint16_t>((static_cast<std::uint8_t>(output[0])<<8)|static_cast<std::uint8_t>(output[1]));
            }
        }
        bytes.push_back(static_cast<std::uint8_t>(value));if(dbcs)bytes.push_back(static_cast<std::uint8_t>(value>>8));
    }
    {
        const auto at=words.size()*2+std::size_t{uni_default}*(dbcs?2U:1U);
        const std::uint16_t trans=dbcs?static_cast<std::uint16_t>(bytes[at]|(bytes[at+1]<<8)):bytes[at];
        bytes[12]=static_cast<std::uint8_t>(trans);bytes[13]=static_cast<std::uint8_t>(trans>>8);
    }
    slot=std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
    return slot;
}
std::shared_ptr<const std::vector<std::uint8_t>> windows_nls_casemap_file(){
    // l_intl.nls：[版本 1][大寫表 WORD 數+1][大寫表][小寫表 WORD 數+1][小寫表]。每個表是三層查表：
    // table[table[table[c>>8]+((c>>4)&15)]+(c&15)] 為 c 的位移量（模 65536），第一層 256 項，第二、三層每塊 16 項並共用相同內容的塊。
    static const auto file=[]{
        const auto compress=[](bool upper){
            std::vector<std::array<std::uint16_t,16>> leaves,middles;std::map<std::array<std::uint16_t,16>,std::uint16_t> leaf_index,middle_index;
            std::array<std::uint16_t,256> first{};
            for(unsigned high=0;high<256;++high){
                std::array<std::uint16_t,16> middle{};
                for(unsigned mid=0;mid<16;++mid){
                    std::array<std::uint16_t,16> leaf{};
                    for(unsigned low=0;low<16;++low){
                        const auto c=static_cast<char16_t>((high<<8)|(mid<<4)|low);
                        leaf[low]=static_cast<std::uint16_t>(unicode_case_unit(c,upper)-c);
                    }
                    const auto [at,added]=leaf_index.emplace(leaf,static_cast<std::uint16_t>(leaves.size()));if(added)leaves.push_back(leaf);
                    middle[mid]=at->second;
                }
                const auto [at,added]=middle_index.emplace(middle,static_cast<std::uint16_t>(middles.size()));if(added)middles.push_back(middle);
                first[high]=at->second;
            }
            // 位移以 WORD 計、相對表格起點：第一層之後依序放第二層與第三層的塊。
            std::vector<std::uint16_t> table;const auto middle_base=256U,leaf_base=256U+16U*static_cast<unsigned>(middles.size());
            for(const auto index:first)table.push_back(static_cast<std::uint16_t>(middle_base+16U*index));
            for(const auto& middle:middles)for(const auto index:middle)table.push_back(static_cast<std::uint16_t>(leaf_base+16U*index));
            for(const auto& leaf:leaves)table.insert(table.end(),leaf.begin(),leaf.end());
            return table;
        };
        const auto upper=compress(true),lower=compress(false);
        // 位移是 16 位元：表格超過 65535 個 WORD 時無法表示（實際只有數千個 WORD）。
        if(upper.size()>=UINT16_MAX || lower.size()>=UINT16_MAX)return std::shared_ptr<const std::vector<std::uint8_t>>{};
        std::vector<std::uint16_t> words{1,static_cast<std::uint16_t>(upper.size()+1)};words.insert(words.end(),upper.begin(),upper.end());
        words.push_back(static_cast<std::uint16_t>(lower.size()+1));words.insert(words.end(),lower.begin(),lower.end());
        return std::make_shared<const std::vector<std::uint8_t>>(nls_words_to_bytes(words));
    }();
    return file;
}
// 呼叫端以暫存副本解析混合語系；全部分類有效後才發布。
bool windows_crt_select_categories(CrtLocaleObject& replacement,unsigned category,std::u16string_view text){
    if(category>=replacement.categories.size())return false;
    if(category || !text.starts_with(u"LC_")){
        const auto selected=windows_crt_locale(text);
        if(!selected)return false;
        for(unsigned i=1;i<replacement.categories.size();++i)
            if(!category || category==i)replacement.categories[i]=*selected;
        return true;
    }
    static constexpr std::array<std::u16string_view,6> names{u"",u"LC_COLLATE",u"LC_CTYPE",u"LC_MONETARY",u"LC_NUMERIC",u"LC_TIME"};
    while(!text.empty()){
        const auto end=text.find(u';');
        const auto part=text.substr(0,end);
        const auto equals=part.find(u'=');
        if(equals==part.npos)return false;
        const auto pos=std::find(names.begin()+1,names.end(),part.substr(0,equals));
        if(pos==names.end())return false;
        const auto selected=windows_crt_locale(part.substr(equals+1));
        if(!selected)return false;
        replacement.categories[static_cast<std::size_t>(pos-names.begin())]=*selected;
        if(end==text.npos)return true;
        text.remove_prefix(end+1);
    }
    return false;
}
std::optional<CrtLocaleCategory> windows_crt_locale(std::u16string_view input){
    if(input==u"C" || input==u"POSIX")return CrtLocaleCategory{};
    std::u16string language(input);std::optional<std::uint32_t> page;
    if(const auto dot=language.rfind(u'.');dot!=language.npos){
        const auto suffix=key(language.substr(dot+1));language.resize(dot);
        if(suffix==u"utf-8" || suffix==u"utf8")page=65001;
        else if(suffix==u"acp" || suffix==u"ocp")page=process_ansi_codepage();
        else {
            if(suffix.empty())return {};std::uint32_t number=0;
            for(const auto c:suffix){if(c<u'0' || c>u'9' || number>UINT32_MAX/10U || number*10U>UINT32_MAX-(c-u'0'))return {};number=number*10U+c-u'0';}
            if(!number)return {};page=number;
        }
    }
    auto locale=language.empty()?numbered(0x400):named(language);
    if(!locale){
        // 舊 CRT 的 Language_Country 語法，仍由既有 NLS catalog 解析。
        const auto split=language.find(u'_');const auto lang=key(language.substr(0,split));
        const auto country=split==language.npos?std::u16string{}:key(language.substr(split+1));
        for(const auto& [unused,candidate]:locales()){
            (void)unused;if(candidate.name.empty())continue;
            const auto id=icu_locale(candidate);UErrorCode error=U_ZERO_ERROR;
            std::array<char16_t,128> display_language{},display_country{};
            const auto nl=uloc_getDisplayLanguage(id.c_str(),"en",display_language.data(),static_cast<std::int32_t>(display_language.size()),&error);
            const auto nc=uloc_getDisplayCountry(id.c_str(),"en",display_country.data(),static_cast<std::int32_t>(display_country.size()),&error);
            const auto dash=key(candidate.name).find(u'-');const auto tag=key(candidate.name).substr(0,dash);
            if(U_FAILURE(error) || (lang!=tag && lang!=key(std::u16string(display_language.data(),static_cast<std::size_t>(nl)))))continue;
            const auto region=dash==candidate.name.npos?std::u16string{}:key(candidate.name.substr(dash+1));
            if(!country.empty() && country!=region && country!=key(std::u16string(display_country.data(),static_cast<std::size_t>(nc))))continue;
            const auto resolved=specific(candidate);if(resolved){locale=resolved;break;}
        }
    }
    if(!locale)return {};if(locale->neutral){locale=specific(*locale);if(!locale)return {};}
    if(!page)page=locale_ansi_page(*locale);
    auto result=windows_crt_codepage(*page);if(!result)return {};
    result->name=locale->name;result->lcid=locale->id;return result;
}
CrtNumericData windows_crt_numeric(const CrtLocaleCategory& category){
    CrtNumericData result;if(!category.codepage)return result;
    const auto locale=named(category.name);if(!locale)throw std::invalid_argument("CRT 數值 locale 名稱無效");
    const auto decimal=locale_information(*locale,0xe,false),thousands=locale_information(*locale,0xf,false),groups=locale_information(*locale,0x10,false);
    if(!decimal || !thousands || !groups)throw std::runtime_error("CRT 數值 locale 欄位不存在");
    result.decimal=decimal->text;result.thousands=thousands->text;
    // Windows 的「3;2;0」轉為 lconv 的 byte 群組。最後的 0 由字串終止符表示重複。
    std::size_t at=0;while(at<groups->text.size()){
        const auto next=groups->text.find(u';',at);const auto part=std::u16string_view(groups->text).substr(at,next==groups->text.npos?groups->text.size()-at:next-at);
        unsigned value=0;if(part.empty())throw std::runtime_error("CRT 數值分組欄位為空");
        for(const auto digit:part){if(digit<u'0' || digit>u'9' || value>127)throw std::runtime_error("CRT 數值分組欄位無效");value=value*10+digit-u'0';}
        if(value>127)throw std::runtime_error("CRT 數值分組超過 byte 範圍");
        if(!value)break;result.grouping.push_back(static_cast<char>(value));
        if(next==groups->text.npos){result.grouping.push_back(127);break;}at=next+1;
    }return result;
}
unsigned windows_crt_date_order(const CrtLocaleCategory& category){
    if(!category.codepage)return 2; // C 語系為月、日、年。
    const auto locale=named(category.name);
    if(!locale)return 0;
    const auto info=locale_information(*locale,0x22,false); // LOCALE_ILDATE
    constexpr unsigned order[]{2,1,3}; // NLS 0、1、2 對應 time_base 的 mdy、dmy、ymd。
    if(!info || !info->number || *info->number>=std::size(order))return 0;
    return order[*info->number];
}
CrtTimeData windows_crt_time_data(const CrtLocaleCategory& category){
    CrtTimeData result;
    if(!category.codepage){
        static constexpr std::u16string_view values[]{
            u"Sun",u"Mon",u"Tue",u"Wed",u"Thu",u"Fri",u"Sat",
            u"Sunday",u"Monday",u"Tuesday",u"Wednesday",u"Thursday",u"Friday",u"Saturday",
            u"Jan",u"Feb",u"Mar",u"Apr",u"May",u"Jun",u"Jul",u"Aug",u"Sep",u"Oct",u"Nov",u"Dec",
            u"January",u"February",u"March",u"April",u"May",u"June",u"July",u"August",u"September",u"October",u"November",u"December",
            u"AM",u"PM",u"MM/dd/yy",u"dddd, MMMM dd, yyyy",u"HH:mm:ss",u"en-US"};
        for(unsigned i=0;i<result.fields.size();++i)result.fields[i]=values[i];result.classic=true;return result;
    }
    const auto locale=named(category.name);if(!locale)throw std::invalid_argument("CRT 時間 locale 名稱無效");
    const auto field=[&](unsigned type){const auto value=locale_information(*locale,type,false);if(!value)throw std::invalid_argument("CRT 時間 locale 欄位不存在");return value->text;};
    for(unsigned day=0;day<7;++day){const auto weekday=(day+6)%7;result.fields[day]=field(0x31+weekday);result.fields[7+day]=field(0x2a+weekday);}
    for(unsigned month=0;month<12;++month){result.fields[14+month]=field(0x44+month);result.fields[26+month]=field(0x38+month);}
    result.fields[38]=field(0x28);result.fields[39]=field(0x29);result.fields[40]=field(0x1f);result.fields[41]=field(0x20);result.fields[42]=field(0x1003);result.fields[43]=category.name;
    const auto calendar=locale_information(*locale,0x1009,false);if(!calendar || !calendar->number)throw std::invalid_argument("CRT 時間 calendar 欄位不存在");result.calendar=*calendar->number;return result;
}
std::optional<std::u16string> windows_crt_time_calendar(const CrtTimeData& data,const std::tm& value,unsigned field){
    if(field<40 || field>42)return {};const bool date=field!=42;const auto locale=named(data.fields[43]);if(!locale)return {};
    if(!date && (value.tm_hour<0 || value.tm_hour>23 || value.tm_min<0 || value.tm_min>59 || value.tm_sec<0 || value.tm_sec>60))return {};
    if(date && (value.tm_year< -299 || value.tm_year>8099 || value.tm_mon<0 || value.tm_mon>11 || value.tm_mday<1 || value.tm_mday>31))return {};
    UErrorCode status=U_ZERO_ERROR;
    std::unique_ptr<UCalendar,decltype(&ucal_close)> calendar(ucal_open(u"UTC",3,"en_US@calendar=gregorian",UCAL_GREGORIAN,&status),ucal_close);
    if(U_FAILURE(status) || !calendar)return {};ucal_setAttribute(calendar.get(),UCAL_LENIENT,0);ucal_clear(calendar.get());
    ucal_setDateTime(calendar.get(),date?value.tm_year+1900:2000,date?value.tm_mon:0,date?value.tm_mday:1,date?0:value.tm_hour,date?0:value.tm_min,date?0:value.tm_sec,&status);
    const auto stamp=ucal_getMillis(calendar.get(),&status);if(U_FAILURE(status))return {};
    const auto id=icu_locale(*locale);std::unique_ptr<UDateFormat,decltype(&udat_close)> format(udat_open(UDAT_PATTERN,UDAT_PATTERN,id.c_str(),u"UTC",3,nullptr,0,&status),udat_close);
    if(U_FAILURE(status) || !format)return {};const auto pattern=date?windows_date_pattern(data.fields[field]):time_pattern(data.fields[field],0,true,value.tm_hour<12?data.fields[38]:data.fields[39]);
    udat_applyPattern(format.get(),false,pattern.data(),static_cast<std::int32_t>(pattern.size()));return date_text(format.get(),stamp);
}
CrtDecodedCharacter windows_crt_decode(std::span<const std::uint8_t> bytes,std::uint32_t page){
    if(bytes.empty())return {0,0,CrtDecodedCharacter::Status::Partial};
    if(!page)return {bytes.front(),1,CrtDecodedCharacter::Status::Complete};
    UErrorCode status=U_ZERO_ERROR;const auto encoding=codepage_encoding(page);
    std::unique_ptr<UConverter,decltype(&ucnv_close)> converter(ucnv_open(encoding.c_str(),&status),ucnv_close);if(U_FAILURE(status) || !converter)return {};
    ucnv_setToUCallBack(converter.get(),UCNV_TO_U_CALLBACK_STOP,nullptr,nullptr,nullptr,&status);if(U_FAILURE(status))return {};
    const auto first=reinterpret_cast<const char*>(bytes.data());auto next=first;const auto value=ucnv_getNextUChar(converter.get(),&next,first+bytes.size(),&status);
    if(status==U_TRUNCATED_CHAR_FOUND)return {0,bytes.size(),CrtDecodedCharacter::Status::Partial};if(U_FAILURE(status))return {};
    return {static_cast<std::uint32_t>(value),static_cast<std::size_t>(next-first),CrtDecodedCharacter::Status::Complete};
}
std::optional<std::vector<std::uint8_t>> windows_crt_encode(std::u16string_view text,std::uint32_t page){
    if(!page){std::vector<std::uint8_t> bytes;for(const auto c:text){const auto value=crt_c_locale::encode(c);if(!value)return {};bytes.push_back(*value);}return bytes;}
    UErrorCode status=U_ZERO_ERROR;const auto encoding=codepage_encoding(page);
    std::unique_ptr<UConverter,decltype(&ucnv_close)> converter(ucnv_open(encoding.c_str(),&status),ucnv_close);if(U_FAILURE(status) || !converter)return {};
    ucnv_setFromUCallBack(converter.get(),UCNV_FROM_U_CALLBACK_STOP,nullptr,nullptr,nullptr,&status);if(U_FAILURE(status))return {};
    const auto size=ucnv_fromUChars(converter.get(),nullptr,0,text.data(),static_cast<std::int32_t>(text.size()),&status);if(U_FAILURE(status) && status!=U_BUFFER_OVERFLOW_ERROR)return {};
    status=U_ZERO_ERROR;std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));ucnv_fromUChars(converter.get(),reinterpret_cast<char*>(bytes.data()),size,text.data(),static_cast<std::int32_t>(text.size()),&status);if(U_FAILURE(status))return {};return bytes;
}
namespace {
// Windows UTF-7 直接輸出 NUL，選用字元則一律以 UTF-16 碼元組成移位序列。
constexpr std::string_view utf7_alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
bool utf7_direct(char16_t ch){
    return (ch>=u'A' && ch<=u'Z') || (ch>=u'a' && ch<=u'z') || (ch>=u'0' && ch<=u'9') ||
           ch==0 || std::u16string_view(u" \t\r\n'()+,-./:?").find(ch)!=std::u16string_view::npos;
}
NlsEncodedString encode_utf7(std::u16string_view text){
    NlsEncodedString result;
    auto& bytes=result.bytes;
    for(std::size_t i=0;i<text.size();){
        if(utf7_direct(text[i])){
            const auto ch=text[i++];bytes.push_back(static_cast<std::uint8_t>(ch));
            if(ch==u'+')bytes.push_back('-');
            continue;
        }
        bytes.push_back('+');
        unsigned bits=0;std::uint32_t buffer=0;
        do{
            buffer=(buffer<<16)|text[i++];bits+=16;
            while(bits>=6){bits-=6;bytes.push_back(static_cast<std::uint8_t>(utf7_alphabet[(buffer>>bits)&63]));}
        }while(i<text.size() && !utf7_direct(text[i]));
        if(bits)bytes.push_back(static_cast<std::uint8_t>(utf7_alphabet[(buffer<<(6-bits))&63]));
        bytes.push_back('-');
    }
    return result;
}
std::u16string decode_utf7(std::string_view bytes){
    std::u16string text;
    unsigned bits=0;std::uint32_t buffer=0;
    for(std::size_t i=0;i<bytes.size();){
        const auto ch=static_cast<unsigned char>(bytes[i++]);
        if(ch!='+'){text.push_back(ch);continue;}
        if(i<bytes.size() && bytes[i]=='-'){text.push_back(u'+');++i;continue;}
        while(i<bytes.size()){
            const auto digit=utf7_alphabet.find(bytes[i]);
            if(digit==utf7_alphabet.npos){
                // Windows 只在 ASCII 結束符清掉殘留位元；未移位的高位元 byte 仍逐一輸出。
                if(static_cast<unsigned char>(bytes[i])<128)bits=0;
                if(bytes[i]=='-')++i;
                break;
            }
            ++i;buffer=(buffer<<6)|static_cast<unsigned>(digit);bits+=6;
            if(bits>=16){bits-=16;text.push_back(static_cast<char16_t>(buffer>>bits));}
        }
    }
    return text;
}

}
std::optional<std::u16string> windows_nls_decode(std::string_view bytes,std::uint32_t page,bool strict){
    if(page==65000)return decode_utf7(bytes);
    UErrorCode error=U_ZERO_ERROR;
    std::unique_ptr<UConverter,decltype(&ucnv_close)> converter(ucnv_open(codepage_encoding(page).c_str(),&error),ucnv_close);
    if(U_FAILURE(error) || !converter)return {};
    ucnv_setToUCallBack(converter.get(),strict?UCNV_TO_U_CALLBACK_STOP:nls_replacement_callback,nullptr,nullptr,nullptr,&error);
    if(U_FAILURE(error))return {};
    const auto size=ucnv_toUChars(converter.get(),nullptr,0,bytes.data(),static_cast<std::int32_t>(bytes.size()),&error);
    if(U_FAILURE(error) && error!=U_BUFFER_OVERFLOW_ERROR)return {};
    error=U_ZERO_ERROR;std::u16string result(static_cast<std::size_t>(size),0);
    ucnv_toUChars(converter.get(),result.data(),size,bytes.data(),static_cast<std::int32_t>(bytes.size()),&error);
    if(U_FAILURE(error))return {};return result;
}
namespace {
void U_CALLCONV nls_default_callback(const void* context,UConverterFromUnicodeArgs* args,
    const UChar* text,std::int32_t length,UChar32 codepoint,UConverterCallbackReason reason,UErrorCode* status){
    if(reason<=UCNV_IRREGULAR)*static_cast<bool*>(const_cast<void*>(context))=true;
    UCNV_FROM_U_CALLBACK_SUBSTITUTE(nullptr,args,text,length,codepoint,reason,status);
}
}
std::optional<NlsEncodedString> windows_nls_encode(std::u16string_view text,std::uint32_t page,
                                                 bool no_best_fit,std::string_view replacement,bool strict){
    if(page==65000)return encode_utf7(text);
    bool used=false;UErrorCode error=U_ZERO_ERROR;
    std::unique_ptr<UConverter,decltype(&ucnv_close)> converter(ucnv_open(codepage_encoding(page).c_str(),&error),ucnv_close);
    if(U_FAILURE(error) || !converter || replacement.empty() || replacement.size()>2)return {};
    ucnv_setFallback(converter.get(),!no_best_fit);
    ucnv_setSubstChars(converter.get(),replacement.data(),static_cast<std::int8_t>(replacement.size()),&error);
    ucnv_setFromUCallBack(converter.get(),strict?UCNV_FROM_U_CALLBACK_STOP:nls_default_callback,&used,nullptr,nullptr,&error);
    if(U_FAILURE(error))return {};
    const auto size=ucnv_fromUChars(converter.get(),nullptr,0,text.data(),static_cast<std::int32_t>(text.size()),&error);
    if(U_FAILURE(error) && error!=U_BUFFER_OVERFLOW_ERROR)return {};
    error=U_ZERO_ERROR;NlsEncodedString result;result.bytes.resize(static_cast<std::size_t>(size));
    ucnv_fromUChars(converter.get(),reinterpret_cast<char*>(result.bytes.data()),size,text.data(),static_cast<std::int32_t>(text.size()),&error);
    if(U_FAILURE(error))return {};result.used_default=used;return result;
}
std::u16string windows_crt_map_string(std::u16string text,const CrtLocaleCategory& locale,bool upper){
    if(locale.codepage)return map_case(text,Locale{locale.name,locale.lcid,false},upper?0x200:0x100);
    for(auto& c:text)c=windows_crt_map_character(c,locale,upper);
    return text;
}
char16_t windows_crt_map_character(char16_t input,const CrtLocaleCategory& locale,bool upper){
    if(!locale.codepage){
        if(upper && input>=u'a' && input<=u'z')return static_cast<char16_t>(input-32);
        if(!upper && input>=u'A' && input<=u'Z')return static_cast<char16_t>(input+32);
        return input;
    }
    auto language=utf16_to_utf8(locale.name);std::replace(language.begin(),language.end(),'-','_');
    UErrorCode status=U_ZERO_ERROR;std::array<char16_t,4> output{};
    const auto count=upper?u_strToUpper(output.data(),4,&input,1,language.c_str(),&status):u_strToLower(output.data(),4,&input,1,language.c_str(),&status);
    return U_SUCCESS(status) && count==1?output[0]:input;
}
const CrtCharacterTable& windows_crt_character_table(const CrtLocaleCategory& locale){
    static std::mutex mutex;static std::map<std::pair<std::u16string,std::uint32_t>,CrtCharacterTable> cache;std::lock_guard lock(mutex);
    const auto key=std::pair{locale.name,locale.codepage};if(const auto found=cache.find(key);found!=cache.end())return found->second;CrtCharacterTable table;
    for(unsigned c=0;c<256;++c){table.lower[c]=table.upper[c]=static_cast<std::uint8_t>(c);
        if(!locale.codepage){table.masks[c+1]=crt_c_locale::character_mask(c);if(c>='A' && c<='Z')table.lower[c]=static_cast<std::uint8_t>(c+32);if(c>='a' && c<='z')table.upper[c]=static_cast<std::uint8_t>(c-32);continue;}
        if(locale.lead[c]){table.masks[c+1]=0x8000;continue;}const std::array<std::uint8_t,1> byte{static_cast<std::uint8_t>(c)};const auto decoded=windows_crt_decode(byte,locale.codepage);if(decoded.status!=CrtDecodedCharacter::Status::Complete)continue;
        const auto value=static_cast<UChar32>(decoded.character);unsigned mask=0;
        if(u_isupper(value))mask|=1;if(u_islower(value))mask|=2;if(u_isdigit(value))mask|=4;if(u_isUWhiteSpace(value))mask|=8;if(u_isgraph(value) && !u_isalnum(value))mask|=16;if(u_iscntrl(value))mask|=32;if(value==' ')mask|=64;if(u_isxdigit(value))mask|=128;if(u_isalpha(value))mask|=0x100;table.masks[c+1]=static_cast<std::uint16_t>(mask);
        if(value>0xffff)continue;for(const bool upper:{false,true}){const auto mapped=windows_crt_map_character(static_cast<char16_t>(value),locale,upper);
            const auto encoded=windows_crt_encode(std::u16string_view(&mapped,1),locale.codepage);if(encoded && encoded->size()==1)(upper?table.upper:table.lower)[c]=encoded->front();}
    }return cache.emplace(key,std::move(table)).first->second;
}
bool windows_locale_name_valid(std::u16string_view name){return named(name).has_value();}
std::optional<std::uint32_t> windows_resolved_locale_id(std::uint32_t id){
    if(const auto locale=numbered(id))return locale->id;
    return {};
}
std::optional<std::vector<std::uint8_t>> windows_nls_sort_key(std::u16string text,std::uint32_t id,std::uint32_t flags){
    const auto locale=numbered(id);if(!locale)return {};
    return collation_key(std::move(text),*locale,flags);
}
std::uint16_t windows_nls_character_type(char16_t value,unsigned type){return static_cast<std::uint16_t>(character_type(value,type));}
std::optional<std::u16string> windows_locale_name_of(std::uint32_t id){
    const auto locale=numbered(id);if(!locale)return {};return std::u16string(locale->name);
}
std::optional<CrtLocaleCategory> windows_crt_locale_id(std::uint32_t id){
    if(!id)return CrtLocaleCategory{};
    const auto locale=numbered(id);if(!locale)return {};
    auto category=windows_crt_locale(locale->name);if(category)category->lcid=id;return category;
}
bool windows_nls_contains(std::u16string text,std::u16string pattern,std::uint32_t id,std::uint32_t flags,bool prefix){
    if(text.size()>INT32_MAX || pattern.size()>INT32_MAX)return false;
    const auto locale=numbered(id);if(!locale)return false;
    const auto order=collator(*locale,flags);if(!order)return false;
    text=sort_input(std::move(text),flags);pattern=sort_input(std::move(pattern),flags);
    if(ucol_strcoll(order.get(),pattern.data(),static_cast<int32_t>(pattern.size()),u"",0)==UCOL_EQUAL)return true;
    if(text.empty())return false;
    UErrorCode error=U_ZERO_ERROR;
    std::unique_ptr<UStringSearch,decltype(&usearch_close)> search(
        usearch_openFromCollator(pattern.data(),static_cast<int32_t>(pattern.size()),text.data(),static_cast<int32_t>(text.size()),order.get(),nullptr,&error),usearch_close);
    if(U_FAILURE(error))return false;
    const auto at=usearch_first(search.get(),&error);
    return U_SUCCESS(error) && at>=0 && (!prefix || ucol_strcoll(order.get(),text.data(),at,u"",0)==UCOL_EQUAL);
}
bool windows_regex_search(std::u16string_view text,std::u16string_view pattern){
    if(text.size()>INT32_MAX || pattern.size()>INT32_MAX)return false;
    if(pattern.empty())return true;
    UErrorCode error=U_ZERO_ERROR;
    std::unique_ptr<URegularExpression,decltype(&uregex_close)> regex(
        uregex_open(pattern.data(),static_cast<int32_t>(pattern.size()),0,nullptr,&error),uregex_close);
    if(U_FAILURE(error))return false;
    uregex_setText(regex.get(),text.data(),static_cast<int32_t>(text.size()),&error);
    return uregex_find(regex.get(),0,&error) && U_SUCCESS(error);
}
std::optional<int> windows_nls_compare(std::u16string_view left,std::u16string_view right,std::uint32_t id,std::uint32_t flags){
    const auto locale=numbered(id);if(!locale || flags&~compare_flags)return {};
    return collate_strings(std::u16string(left),std::u16string(right),*locale,flags);
}
std::optional<std::array<std::uint32_t,3>> windows_locale_digit_substitution(std::uint32_t id){
    const auto locale=numbered(id&~0x80000000U);if(!locale)return {};
    const auto primary=locale->id&0x3ffU;const auto native=locale_information(*locale,0x13,false);
    if(!native || native->text.empty())return {};
    const auto national=native->text.front()==u'0'?9U:native->text.front()==0x660?1U:native->text.front()==0x6f0?0x29U:primary;
    return std::array<std::uint32_t,3>{national,primary,primary==1 || primary==0x29?0U:1U};
}
namespace automation {
namespace {
void apply_number_symbols(UNumberFormat* format,const LocaleProfile& profile,UErrorCode& error){
    static constexpr std::pair<unsigned,UNumberFormatSymbol> symbols[]{
        {0x0e,UNUM_DECIMAL_SEPARATOR_SYMBOL},{0x0f,UNUM_GROUPING_SEPARATOR_SYMBOL},
        {0x16,UNUM_MONETARY_SEPARATOR_SYMBOL},{0x17,UNUM_MONETARY_GROUPING_SEPARATOR_SYMBOL},
        {0x14,UNUM_CURRENCY_SYMBOL},{0x51,UNUM_MINUS_SIGN_SYMBOL},{0x50,UNUM_PLUS_SIGN_SYMBOL}
    };
    for(const auto& [type,symbol]:symbols)if(const auto* text=profile.find(type))
        unum_setSymbol(format,symbol,text->data(),static_cast<std::int32_t>(text->size()),&error);
}
}
std::optional<std::string> parse_number(std::u16string input,std::uint32_t lcid,std::uint32_t& status){
    return parse_number(std::move(input),LocaleProfile{lcid,{}},status);
}
std::optional<std::string> parse_number(std::u16string input,const LocaleProfile& profile,std::uint32_t& status){
    status=0;const auto locale=numbered(profile.lcid);if(!locale){status=invalid;return {};}
    while(!input.empty() && u_isUWhiteSpace(input.back()))input.pop_back();std::size_t first=0;while(first<input.size() && u_isUWhiteSpace(input[first]))++first;input.erase(0,first);
    const bool parentheses=!input.empty() && input.front()==u'(' && input.back()==u')';
    if(parentheses){input=input.substr(1,input.size()-2);if(input.find_first_of(u"+-()")!=input.npos){status=mismatch;return {};}}
    if(!input.empty() && input.front()==u'+'){input.erase(0,1);if(!input.empty() && (input.front()==u'+' || input.front()==u'-')){status=mismatch;return {};}}
    if(input.empty() || input.size()>32767){status=mismatch;return {};}
    const auto id=icu_locale(*locale);
    for(const auto style:{UNUM_DECIMAL,UNUM_CURRENCY,UNUM_CURRENCY_ACCOUNTING}){
        UErrorCode error=U_ZERO_ERROR;NumberFormat format(unum_open(style,nullptr,0,id.c_str(),nullptr,&error),unum_close);if(U_FAILURE(error) || !format){status=nomemory;return {};}
        apply_number_symbols(format.get(),profile,error);
        std::int32_t position=0;std::vector<char> buffer(input.size()+64);auto length=unum_parseDecimal(format.get(),input.data(),static_cast<std::int32_t>(input.size()),&position,buffer.data(),static_cast<std::int32_t>(buffer.size()),&error);
        if(U_SUCCESS(error) && position==static_cast<std::int32_t>(input.size()) && length>0){std::string decimal(buffer.data(),static_cast<std::size_t>(length));if(decimal.find_first_not_of("0123456789eE.+-")!=decimal.npos){status=mismatch;return {};}if(parentheses)decimal.insert(decimal.begin(),'-');return decimal;}
    }status=mismatch;return {};
}
std::optional<std::u16string> format_number(std::string_view decimal,std::uint32_t lcid){
    return format_number(decimal,LocaleProfile{lcid,{}});
}
std::optional<std::u16string> format_number(std::string_view decimal,const LocaleProfile& profile){
    const auto locale=numbered(profile.lcid);if(!locale)return {};UErrorCode error=U_ZERO_ERROR;NumberFormat format(unum_open(UNUM_DECIMAL,nullptr,0,icu_locale(*locale).c_str(),nullptr,&error),unum_close);if(U_FAILURE(error) || !format)return {};
    apply_number_symbols(format.get(),profile,error);
    unum_setAttribute(format.get(),UNUM_GROUPING_USED,0);unum_setAttribute(format.get(),UNUM_MAX_FRACTION_DIGITS,340);unum_setAttribute(format.get(),UNUM_MIN_FRACTION_DIGITS,0);
    std::u16string result(512,0);const auto length=unum_formatDecimal(format.get(),decimal.data(),static_cast<std::int32_t>(decimal.size()),result.data(),static_cast<std::int32_t>(result.size()),nullptr,&error);if(U_FAILURE(error) || length<0)return {};result.resize(static_cast<std::size_t>(length));return result;
}
std::uint32_t compare_strings(std::u16string left,std::u16string right,std::uint32_t lcid,std::uint32_t flags){
    if(flags&~0x4004fU)return invalid;const auto locale=numbered(lcid);if(!locale)return invalid;
    const auto mapped=(flags&7U)|((flags&8U)?0x20000U:0)|((flags&0x40U)?0x10000U:0);
    const auto order=collate_strings(std::move(left),std::move(right),*locale,mapped);return order?static_cast<std::uint32_t>(*order+1):nomemory;
}
namespace {
using Date=std::unique_ptr<UDateFormat,decltype(&udat_close)>;
Date date_format(std::uint32_t lcid,std::uint16_t flags,UDateFormatStyle time,UDateFormatStyle date){
    const auto locale=numbered(lcid);if(!locale)return {nullptr,udat_close};auto id=icu_locale(*locale);
    const auto calendars=flags&0x68U;if(calendars && (calendars&(calendars-1)))return {nullptr,udat_close};
    id+=(flags&8U)?"@calendar=islamic":(flags&0x20U)?"@calendar=buddhist":"@calendar=gregorian";
    UErrorCode error=U_ZERO_ERROR;Date result(udat_open(time,date,id.c_str(),u"GMT",3,nullptr,0,&error),udat_close);if(U_FAILURE(error))result.reset();if(result){udat_setLenient(result.get(),false);udat_set2DigitYearStart(result.get(),-1262304000000.0,&error);
        if(!(flags&0x28U)){std::unique_ptr<UCalendar,decltype(&ucal_close)> calendar(ucal_clone(udat_getCalendar(result.get()),&error),ucal_close);if(calendar){ucal_setGregorianChange(calendar.get(),-8640000000000000.0,&error);if(U_SUCCESS(error))udat_setCalendar(result.get(),calendar.get());}}
    }return result;
}
void full_year(UDateFormat* format){
    UErrorCode error=U_ZERO_ERROR;std::u16string pattern(256,0);const auto length=udat_toPattern(format,false,pattern.data(),static_cast<std::int32_t>(pattern.size()),&error);if(U_FAILURE(error) || length<0)return;pattern.resize(static_cast<std::size_t>(length));
    bool quote=false;for(std::size_t i=0;i<pattern.size();++i){if(pattern[i]==u'\'')quote=!quote;else if(!quote && pattern[i]==u'y'){std::size_t end=i+1;while(end<pattern.size() && pattern[end]==u'y')++end;if(end-i<4){pattern.replace(i,end-i,u"yyyy");end=i+4;}i=end-1;}}udat_applyPattern(format,false,pattern.data(),static_cast<std::int32_t>(pattern.size()));
}
Date profile_date_format(const LocaleProfile& profile,std::uint16_t flags,UDateFormatStyle time,UDateFormatStyle date){
    auto format=date_format(profile.lcid,flags,time,date);
    if(!format || profile.overrides.empty())return format;
    const auto* day=date==UDAT_NONE?nullptr:profile.find(0x1f);
    const auto* clock=time==UDAT_NONE?nullptr:profile.find(time==UDAT_SHORT?0x79U:0x1003U);
    if(day || clock){
        std::u16string pattern;
        if(date!=UDAT_NONE){
            if(day)pattern=windows_date_pattern(*day);
            else if(auto only_date=date_format(profile.lcid,flags,UDAT_NONE,date))pattern=date_pattern(only_date.get());
        }
        if(time!=UDAT_NONE){
            if(!pattern.empty())pattern+=u' ';
            if(clock){
                auto tokens=date_tokens(*clock);
                for(auto& token:tokens)if(token.field==u't'){token.field=u'a';token.text=u"a";}
                pattern+=render_pattern(tokens);
            }else if(auto only_time=date_format(profile.lcid,flags,time,UDAT_NONE))pattern+=date_pattern(only_time.get());
        }
        udat_applyPattern(format.get(),false,pattern.data(),static_cast<std::int32_t>(pattern.size()));
    }
    UErrorCode error=U_ZERO_ERROR;
    for(unsigned i=0;i<2;++i)if(const auto* marker=profile.find(0x28+i)){
        auto text=*marker;
        udat_setSymbols(format.get(),UDAT_AM_PMS,static_cast<std::int32_t>(i),text.data(),static_cast<std::int32_t>(text.size()),&error);
    }
    if(U_FAILURE(error))format.reset();
    return format;
}
}
std::optional<double> parse_date(std::u16string_view input,std::uint32_t lcid,std::uint16_t flags,unsigned parts){
    return parse_date(input,LocaleProfile{lcid,{}},flags,parts);
}
std::optional<double> parse_date(std::u16string_view input,const LocaleProfile& profile,std::uint16_t flags,unsigned parts){
    using namespace std::chrono;
    std::u16string text(input);while(!text.empty() && u_isUWhiteSpace(text.back()))text.pop_back();std::size_t first=0;while(first<text.size() && u_isUWhiteSpace(text[first]))++first;text.erase(0,first);if(text.empty() || text.size()>32767)return {};
    for(const auto styles:{std::pair{UDAT_MEDIUM,UDAT_SHORT},std::pair{UDAT_SHORT,UDAT_SHORT},std::pair{UDAT_NONE,UDAT_SHORT},std::pair{UDAT_NONE,UDAT_MEDIUM},std::pair{UDAT_MEDIUM,UDAT_NONE},std::pair{UDAT_SHORT,UDAT_NONE}}){
        const auto format=profile_date_format(profile,flags,styles.first,styles.second);if(!format)continue;UErrorCode error=U_ZERO_ERROR;std::int32_t position=0;auto milliseconds=udat_parse(format.get(),text.data(),static_cast<std::int32_t>(text.size()),&position,&error);
        if(U_FAILURE(error) || position!=static_cast<std::int32_t>(text.size()))continue;
        const double days=milliseconds/86400000.0+25569.0;const auto whole=std::floor(days);const auto fraction=days-whole;
        const double value=styles.second==UDAT_NONE?fraction:whole+(whole<0?-fraction:fraction);if(time_fields(value))return parts==1?std::abs(value-std::trunc(value)):parts==2?std::trunc(value):value;
    }return {};
}
std::optional<std::u16string> format_date(double value,std::uint32_t lcid,std::uint16_t flags,unsigned parts,bool four_digits){
    return format_date(value,LocaleProfile{lcid,{}},flags,parts,four_digits);
}
std::optional<std::u16string> format_date(double value,const LocaleProfile& profile,std::uint16_t flags,unsigned parts,bool four_digits){
    using namespace std::chrono;const auto fields=time_fields(value);if(!fields)return {};const auto date=sys_days{year{static_cast<int>((*fields)[0])}/month{(*fields)[1]}/day{(*fields)[3]}};
    const double milliseconds=static_cast<double>(date.time_since_epoch().count())*86400000.0+((*fields)[4]*3600+(*fields)[5]*60+(*fields)[6])*1000.0;
    const auto time_style=parts==2?UDAT_NONE:parts==1?UDAT_MEDIUM:value==std::trunc(value)?UDAT_NONE:UDAT_MEDIUM;
    const auto date_style=parts==1?UDAT_NONE:parts==2?UDAT_SHORT:std::trunc(value)==0 && value!=0?UDAT_NONE:UDAT_SHORT;
    const auto format=profile_date_format(profile,flags,time_style,date_style);if(!format)return {};
    if(four_digits)full_year(format.get());
    UErrorCode error=U_ZERO_ERROR;std::u16string text(256,0);const auto length=udat_format(format.get(),milliseconds,text.data(),static_cast<std::int32_t>(text.size()),nullptr,&error);if(U_FAILURE(error) || length<0)return {};text.resize(static_cast<std::size_t>(length));return text;
}
std::optional<bool> parse_bool(std::u16string_view input,std::uint32_t lcid,bool local){
    if(!numbered(lcid))return {};
    while(!input.empty() && u_isUWhiteSpace(input.front()))input.remove_prefix(1);
    while(!input.empty() && u_isUWhiteSpace(input.back()))input.remove_suffix(1);
    for(const bool value:{false,true}){
        for(const bool localized:{false,true}){
            if(localized && !local)continue;const auto word=bool_string(value,lcid,localized);UErrorCode status=U_ZERO_ERROR;
            const auto result=u_strCaseCompare(input.data(),static_cast<std::int32_t>(input.size()),word.data(),static_cast<std::int32_t>(word.size()),U_FOLD_CASE_DEFAULT,&status);
            if(U_SUCCESS(status) && !result)return value;
        }
    }
    return {};
}
}
std::span<const WindowsServiceDescriptor> locale_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"mlang.dll","IsConvertINetStringAvailable",2,0,0,3},
        {"oleaut32.dll","SetVarConversionLocaleSetting",1,0,0,1},{"oleaut32.dll","GetVarConversionLocaleSetting",1},
        {"internal-automation-nls","GetLocaleInfoW",4},{"internal-automation-nls","GetNumberFormatW",6},
        {"internal-automation-nls","GetCurrencyFormatW",6},{"internal-automation-nls","GetDateFormatW",6},
        {"internal-automation-nls","GetTimeFormatW",6},
        {"mlang.dll","ConvertINetString",7,0,0,6},
        {"mlang.dll","ConvertINetUnicodeToMultiByte",6,0,0,2},
        {"mlang.dll","ConvertINetMultiByteToUnicode",6,0,0,2},
        {"mlang.dll","LcidToRfc1766A",3,0,0,5},{"mlang.dll","LcidToRfc1766W",3,0,0,5},
        {"mlang.dll","Rfc1766ToLcidA",2},{"mlang.dll","Rfc1766ToLcidW",2},
        {"ucrtbase.dll","mbrtoc16",4,0,0,0,true},{"ucrtbase.dll","mbrtoc32",4,0,0,0,true},
        {"ucrtbase.dll","c16rtomb",3,0,0,0,true},{"ucrtbase.dll","c32rtomb",3,0,0,0,true},
        {"advapi32.dll","IsTextUnicode",3},{"ntdll.dll","RtlIsTextUnicode",3},
        {"crt","_create_locale",2},{"crt","_wcreate_locale",2},{"crt","_free_locale",1},{"crt","__free_locale",1},{"crt","_get_current_locale",0},{"crt","_configthreadlocale",1},
        {"crt","__x64arm_create_locale_legacy",2},{"crt","__x64arm_wcreate_locale_legacy",2},{"crt","__x64arm_current_locale_legacy",0},
        {"crt","_mbsrchr",2},{"crt","_mbsrchr_l",3},{"crt","_mbschr",2},{"crt","_mbschr_l",3},
        {"crt","_mbscpy",2},{"crt","_mbscat",2},{"crt","_mbsnbcpy",3},{"crt","_mbsnbcpy_l",4},{"crt","_mbsnbcat",3},{"crt","_mbsnbcat_l",4},
        {"crt","_mbslen",1},{"crt","_mbslen_l",2},{"crt","_mbsinc",1},{"crt","_mbsinc_l",2},{"crt","_mbsnextc",1},{"crt","_mbsnextc_l",2},
        {"crt","_mbsnbcnt",2},{"crt","_mbsnbcnt_l",3},{"crt","_mbsnccnt",2},{"crt","_mbsnccnt_l",3},
        {"crt","_mbspbrk",2},{"crt","_mbspbrk_l",3},{"crt","_mbscspn",2},{"crt","_mbscspn_l",3},{"crt","_mbsspn",2},{"crt","_mbsspn_l",3},{"crt","_mbsspnp",2},{"crt","_mbsspnp_l",3},
        {"crt","_stricmp",2},{"crt","_strcmpi",2},{"crt","_stricmp_l",3},
        {"crt","_strnicmp",3},{"crt","_strnicmp_l",4},{"crt","_wcsicmp",2},{"crt","_wcsicmp_l",3},
        {"crt","_wcsnicmp",3},{"crt","_wcsnicmp_l",4},{"crt","_memicmp",3},{"crt","_memicmp_l",4},
        {"crt","strcoll",2},{"crt","_strcoll_l",3},{"crt","wcscoll",2},{"crt","_wcscoll_l",3},
        {"crt","_stricoll",2},{"crt","_stricoll_l",3},{"crt","_wcsicoll",2},{"crt","_wcsicoll_l",3},
        {"crt","_strncoll",3},{"crt","_strncoll_l",4},{"crt","_wcsncoll",3},{"crt","_wcsncoll_l",4},
        {"crt","_strnicoll",3},{"crt","_strnicoll_l",4},{"crt","_wcsnicoll",3},{"crt","_wcsnicoll_l",4},
        {"crt","strxfrm",3},{"crt","_strxfrm_l",4},{"crt","wcsxfrm",3},{"crt","_wcsxfrm_l",4},
        {"crt","isleadbyte",1},{"crt","_isleadbyte_l",2},
        {"crt","_setmbcp",1},{"crt","_getmbcp",0},
        {"crt","__p___mb_cur_max",0},{"crt","___mb_cur_max_l_func",1},
        {"normaliz.dll","IdnToAscii",5},{"normaliz.dll","IdnToUnicode",5},
        {"kernel32.dll","NormalizeString",5,0,0,0x15},{"kernel32.dll","IsNormalizedString",3,0,0,0x5},
        {"ntdll.dll","RtlUTF8ToUnicodeN",5},{"ntdll.dll","RtlUnicodeToUTF8N",5},
        {"msvcp140.dll","_Strcoll",5,0,0,0,true},{"msvcp140.dll","_Strxfrm",5,0,0,0,true},{"msvcp140.dll","_Mbrtowc",5,0,0,0,true},
        {"msvcp140.dll","_Wcscoll",5,0,0,0,true},{"msvcp140.dll","_Wcsxfrm",5,0,0,0,true},
        // VC11／VC12 的 _Cvtvec／_Collvec 與 msvcp140 相同（碼頁＋locale 名稱）。
        {"msvcp110.dll","_Strcoll",5,0,0,0,true},{"msvcp110.dll","_Strxfrm",5,0,0,0,true},{"msvcp110.dll","_Mbrtowc",5,0,0,0,true},{"msvcp110.dll","_Wcscoll",5,0,0,0,true},{"msvcp110.dll","_Wcsxfrm",5,0,0,0,true},
        {"msvcp120.dll","_Strcoll",5,0,0,0,true},{"msvcp120.dll","_Strxfrm",5,0,0,0,true},{"msvcp120.dll","_Mbrtowc",5,0,0,0,true},{"msvcp120.dll","_Wcscoll",5,0,0,0,true},{"msvcp120.dll","_Wcsxfrm",5,0,0,0,true},
        // VC9～VC10 的 STL C 匯出（msvcp80 由 msvcp90 家族提供）：_Cvtvec／_Collvec 為｛LCID, 碼頁｝，與 msvcp140 共用轉換與排序流程。
        {"msvcp90.dll","_Strcoll",5,0,0,0,true},{"msvcp90.dll","_Strxfrm",5,0,0,0,true},{"msvcp90.dll","_Mbrtowc",5,0,0,0,true},{"msvcp90.dll","_Wcscoll",5,0,0,0,true},{"msvcp90.dll","_Wcsxfrm",5,0,0,0,true},
        {"msvcp100.dll","_Strcoll",5,0,0,0,true},{"msvcp100.dll","_Strxfrm",5,0,0,0,true},{"msvcp100.dll","_Mbrtowc",5,0,0,0,true},{"msvcp100.dll","_Wcscoll",5,0,0,0,true},{"msvcp100.dll","_Wcsxfrm",5,0,0,0,true},
        {"oleaut32.dll","VarI1FromStr",4},{"oleaut32.dll","VarI2FromStr",4},{"oleaut32.dll","VarI4FromStr",4},{"oleaut32.dll","VarI8FromStr",4},
        {"oleaut32.dll","VarUI1FromStr",4},{"oleaut32.dll","VarUI2FromStr",4},{"oleaut32.dll","VarUI4FromStr",4},{"oleaut32.dll","VarUI8FromStr",4},
        {"oleaut32.dll","VarR4FromStr",4},{"oleaut32.dll","VarR8FromStr",4},{"oleaut32.dll","VarCyFromStr",4},
        {"oleaut32.dll","VarDateFromStr",4},{"oleaut32.dll","VarBoolFromStr",4},{"oleaut32.dll","VarDecFromStr",4},
        {"oleaut32.dll","VarBstrFromI1",4},{"oleaut32.dll","VarBstrFromI2",4},{"oleaut32.dll","VarBstrFromI4",4},{"oleaut32.dll","VarBstrFromI8",4,1},
        {"oleaut32.dll","VarBstrFromUI1",4},{"oleaut32.dll","VarBstrFromUI2",4},{"oleaut32.dll","VarBstrFromUI4",4},{"oleaut32.dll","VarBstrFromUI8",4,1},
        {"oleaut32.dll","VarBstrFromR4",4},{"oleaut32.dll","VarBstrFromR8",4,1},{"oleaut32.dll","VarBstrFromCy",4,1},
        {"oleaut32.dll","VarBstrFromDate",4,1},{"oleaut32.dll","VarBstrFromBool",4},{"oleaut32.dll","VarBstrFromDec",4},
        {"kernel32.dll","GetNumberFormatA",6},{"kernel32.dll","GetNumberFormatW",6},{"kernel32.dll","GetNumberFormatEx",6},
        {"kernel32.dll","GetCurrencyFormatA",6},{"kernel32.dll","GetCurrencyFormatW",6},{"kernel32.dll","GetCurrencyFormatEx",6},
        {"kernel32.dll","GetDateFormatA",6},{"kernel32.dll","GetDateFormatW",6},{"kernel32.dll","GetDateFormatEx",7},
        {"kernel32.dll","GetTimeFormatA",6},{"kernel32.dll","GetTimeFormatW",6},{"kernel32.dll","GetTimeFormatEx",6},
        {"kernel32.dll","ConvertDefaultLocale",1},{"kernel32.dll","CompareStringA",6},{"kernel32.dll","LCMapStringA",6},{"kernel32.dll","GetStringTypeA",5},{"kernel32.dll","GetStringTypeExA",5},{"kernel32.dll","CompareStringW",6},{"kernel32.dll","CompareStringEx",9},{"kernel32.dll","CompareStringOrdinal",5,0,0,0x1a},
        {"kernel32.dll","LCMapStringW",6},{"kernel32.dll","LCMapStringEx",9},
        {"kernel32.dll","FoldStringA",5},{"kernel32.dll","FoldStringW",5},
        {"kernel32.dll","VerLanguageNameA",3},{"kernel32.dll","VerLanguageNameW",3},
        {"version.dll","VerLanguageNameA",3},{"version.dll","VerLanguageNameW",3},
        {"kernel32.dll","GetStringTypeW",4},{"kernel32.dll","GetStringTypeExW",5},
        {"kernel32.dll","LocaleNameToLCID",2},{"kernel32.dll","LCIDToLocaleName",4},{"kernel32.dll","ResolveLocaleName",3},
        {"kernel32.dll","IsValidLocaleName",1},{"kernel32.dll","IsValidLocale",2},
        {"kernel32.dll","IsValidLanguageGroup",2},
        {"kernel32.dll","EnumSystemLanguageGroupsA",3},{"kernel32.dll","EnumSystemLanguageGroupsW",3},
        {"kernel32.dll","EnumLanguageGroupLocalesA",4},{"kernel32.dll","EnumLanguageGroupLocalesW",4},
        {"kernel32.dll","EnumSystemLocalesA",2},{"kernel32.dll","EnumSystemLocalesW",2},{"kernel32.dll","EnumSystemLocalesEx",4},
        {"kernel32.dll","GetCalendarInfoA",6},{"kernel32.dll","GetCalendarInfoW",6},{"kernel32.dll","GetCalendarInfoEx",7},
        {"kernel32.dll","EnumCalendarInfoA",4},{"kernel32.dll","EnumCalendarInfoW",4},
        {"kernel32.dll","EnumCalendarInfoExA",4},{"kernel32.dll","EnumCalendarInfoExW",4},{"kernel32.dll","EnumCalendarInfoExEx",6},
        {"kernel32.dll","SetCalendarInfoA",4},{"kernel32.dll","SetCalendarInfoW",4},{"kernel32.dll","SetLocaleInfoA",3},{"kernel32.dll","SetLocaleInfoW",3},
        {"kernel32.dll","EnumDateFormatsA",3},{"kernel32.dll","EnumDateFormatsW",3},{"kernel32.dll","EnumDateFormatsExA",3},{"kernel32.dll","EnumDateFormatsExW",3},
        {"kernel32.dll","EnumDateFormatsExEx",4},{"kernel32.dll","EnumTimeFormatsA",3},{"kernel32.dll","EnumTimeFormatsW",3},{"kernel32.dll","EnumTimeFormatsEx",4},
        {"kernel32.dll","EnumSystemCodePagesA",2},{"kernel32.dll","EnumSystemCodePagesW",2},{"kernel32.dll","EnumUILanguagesA",3},{"kernel32.dll","EnumUILanguagesW",3},
        // kernelbase 的內部列舉（kernelbase 由 kernel32 承接，同一入口兩邊都匯出）：引數位置與 W 版相同，最後附 unicode／Ex／ExEx 旗標（及 ExEx 的 lParam）。
        // narrow 遮罩涵蓋 LCID／CALID／旗標與 BOOL（x64 的 32 位元引數高位元未定義），回呼指標與 LPARAM 不截斷。
        {"kernel32.dll","Internal_EnumCalendarInfo",8,0,0,0x7e},{"kernel32.dll","Internal_EnumDateFormats",7,0,0,0x3e},{"kernel32.dll","Internal_EnumTimeFormats",6,0,0,0x1e},
        {"kernel32.dll","Internal_EnumSystemCodePages",3,0,0,0x6},{"kernel32.dll","Internal_EnumUILanguages",4,0,0,0xa},
        {"kernel32.dll","Internal_EnumSystemLanguageGroups",4,0,0,0xa},{"kernel32.dll","Internal_EnumLanguageGroupLocales",5,0,0,0x16},
        {"kernel32.dll","NlsValidateLocale",2,0,0,0x2},{"kernel32.dll","KernelBaseGetGlobalData",0},
        {"kernel32.dll","FindNLSString",7},{"kernel32.dll","FindNLSStringEx",10},{"kernel32.dll","FindStringOrdinal",6},
        {"kernel32.dll","GetNLSVersion",3},{"kernel32.dll","GetNLSVersionEx",3},{"kernel32.dll","IsValidNLSVersion",3},{"kernel32.dll","IsNLSDefinedString",5},
        {"kernel32.dll","InvalidateNLSCache",0},{"kernel32.dll","IdnToNameprepUnicode",5},{"normaliz.dll","IdnToNameprepUnicode",5},
        {"kernel32.dll","GetThreadLocale",0},{"kernel32.dll","SetThreadLocale",1},{"kernel32.dll","GetThreadUILanguage",0},{"kernel32.dll","SetThreadUILanguage",1},
        {"kernel32.dll","GetThreadPreferredUILanguages",4},{"kernel32.dll","SetThreadPreferredUILanguages",3},{"kernel32.dll","GetUserPreferredUILanguages",4},
        {"kernel32.dll","GetSystemPreferredUILanguages",4},{"kernel32.dll","GetProcessPreferredUILanguages",4},{"kernel32.dll","SetProcessPreferredUILanguages",3},
        {"kernel32.dll","GetFileMUIPath",7},{"kernel32.dll","GetFileMUIInfo",4},{"kernel32.dll","GetUILanguageInfo",5}
    };
    static const auto versioned=[] {
        std::vector<WindowsServiceDescriptor> result(std::begin(table),std::end(table));
        const auto add=[&](std::string_view module,std::string_view name,unsigned args){
            result.push_back({module,name,args,0,0,0,true});
        };
        for(const auto& owner:crt_locale_exports::providers){
            const auto module=owner.module;
            add(module,"setlocale",2);add(module,"_wsetlocale",2);add(module,"localeconv",0);
            for(const auto& q:crt_ctype_tables::queries)add(module,q.name,0);
            if(module=="msvcrtd.dll")continue;
            add(module,crt_locale_exports::writers_query,0);add(module,crt_locale_exports::readers_query,0);
            add(module,"___lc_codepage_func",0);add(module,"___lc_collate_cp_func",0);
            if(owner.version<=100)add(module,"___lc_handle_func",0);
            else add(module,"___lc_locale_name_func",0);
            if(owner.version>=80)add(module,"_configthreadlocale",1);
            if(owner.version>=80 || module=="msvcrt.dll"){
                add(module,"__x64arm_current_locale_legacy",0);
                add(module,"__x64arm_create_locale_legacy",2);
            }
            if(owner.version>=110)add(module,"__x64arm_wcreate_locale_legacy",2);
        }
        add("ucrtbase.dll","setlocale",2);add("ucrtbase.dll","_wsetlocale",2);
        add("ucrtbase.dll","_configthreadlocale",1);
        for(auto name:{"localeconv","___lc_codepage_func","___lc_collate_cp_func","___lc_locale_name_func",
                       "__pctype_func","_get_current_locale"})add("ucrtbase.dll",name,0);
        return result;
    }();
    return versioned;
}
namespace {
class CrtLocaleWrite {
public:
    CrtLocaleWrite(GuestMemory& memory,GuestAddress cell):memory_(memory),cell_(cell){
        if(cell_.value)memory_.atomic_rmw(cell_,32,GuestMemory::AtomicRmw::Add,1);
    }
    ~CrtLocaleWrite(){
        if(cell_.value)memory_.atomic_rmw(cell_,32,GuestMemory::AtomicRmw::Add,UINT32_MAX);
    }
    CrtLocaleWrite(const CrtLocaleWrite&)=delete;
    CrtLocaleWrite& operator=(const CrtLocaleWrite&)=delete;
private:
    GuestMemory& memory_;
    GuestAddress cell_;
};
// _locale_t 的 locinfo 與 mbcinfo 各自保存碼頁。直接使用既有客體 mbcinfo，
// 讓 explicit locale、目前 locale 快照及執行緒 clone 共用同一份 ABI 狀態。
void crt_mbc_assign(GuestMemory& memory,std::uint64_t address,const CrtLocaleCategory& category){
    const auto& characters=windows_crt_character_table(category);
    memory.fill(GuestAddress{address},0,CRT_MBC_INFO_SIZE);
    memory.store(GuestAddress{address},32,1);
    memory.store(GuestAddress{address+4},32,category.codepage);
    memory.store(GuestAddress{address+8},32,category.maximum_character_bytes>1 && category.codepage!=65001);
    memory.store(GuestAddress{address+12},32,category.lcid);
    std::array<std::uint8_t,CRT_MBC_TYPES_SIZE+CRT_MBC_CASE_SIZE> tables{};
    for(unsigned c=0;c<256;++c){
        auto& type=tables[c+1];
        if(category.lead[c])type|=CRT_MBC_LEAD;
        if(category.trail[c])type|=CRT_MBC_TRAIL;
        if(category.codepage==932 && c>=0xa1 && c<=0xdf)
            type|=c<0xa6?CRT_MBC_KANA_PUNCT:CRT_MBC_KANA_TEXT;
        if(category.lead[c])continue;
        const auto mask=characters.masks[c+1];
        auto& other=tables[CRT_MBC_TYPES_SIZE+c];
        if(mask&1U){type|=CRT_MBC_SINGLE_UPPER;other=characters.lower[c];}
        else if(mask&2U){type|=CRT_MBC_SINGLE_LOWER;other=characters.upper[c];}
    }
    memory.write(GuestAddress{address+CRT_MBC_TYPES_OFFSET},tables);
}
void crt_mbc_copy(GuestMemory& memory,const CrtLocaleObject& source,const CrtLocaleObject& destination,bool x86){
    memory.move(GuestAddress{crt_mbc_address(memory,destination,x86)},GuestAddress{crt_mbc_address(memory,source,x86)},CRT_MBC_INFO_SIZE);
}
std::uint64_t crt_max_address(const GuestMemory& memory,const CrtLocaleObject& locale,bool x86){
    const unsigned p=x86?4U:8U;const auto info=memory.load(GuestAddress{locale.storage},static_cast<std::uint8_t>(p*8));
    return info+(locale.legacy?76U+24U*p:p);
}
}
void initialize_crt_multibyte(GuestMemory& memory,std::uint64_t process_base,std::uint32_t codepage){
    const auto category=windows_crt_codepage(codepage);
    if(!category)throw std::logic_error("程序初始 CRT 多位元組碼頁無效");
    static_assert(sizeof(CrtUcharState)==8 && CRT_UCHAR_PROCESS_STATES+(CrtC32rtomb+1)*sizeof(CrtUcharState)<=0x1000);
    const auto address=process_base+CRT_MBC_PROCESS_INFO;
    crt_mbc_assign(memory,address,*category);
    memory.move(GuestAddress{process_base+CRT_MBC_PROCESS_TYPES},GuestAddress{address+CRT_MBC_TYPES_OFFSET},
                CRT_MBC_TYPES_SIZE+CRT_MBC_CASE_SIZE);
}

std::uint32_t windows_crt_collation_lcid(std::uint32_t codepage){
    const auto encoding=codepage_encoding(codepage);
    for(const auto& [name,locale]:locales())
        if(!locale.neutral && !name.empty() && encoding==ansi_encoding(locale))return locale.id;
    return 0x007f;
}

static_assert(CRT_MBC_TEB64_VIEW>=GUEST_CRT_TABLE_OFFSET+1024 &&
              CRT_MBC_TEB64_VIEW+24==GUEST_CRT_X64_DATE_ORDER_OFFSET &&
              GUEST_CRT_X64_DATE_ORDER_OFFSET+4<=GUEST_CRT_X64_COLLVEC_OFFSET &&
              GUEST_CRT_X64_COLLVEC_OFFSET+8==GUEST_CRT_X64_CVTVEC_OFFSET &&
              GUEST_CRT_X64_CVTVEC_OFFSET+8==GUEST_CRT_X64_CVTVEC_PTR &&
              GUEST_CRT_X64_CVTVEC_PTR+8<=X64ARM_GUEST_HEAP_CACHE_HEAD_OFFSET);
static_assert(CRT_MBC_TEB32_VIEW>=0x3000 && CRT_MBC_TEB32_VIEW+12==GUEST_CRT_X86_DATE_ORDER_OFFSET &&
              GUEST_CRT_X86_DATE_ORDER_OFFSET+4==GUEST_CRT_X86_COLLVEC_OFFSET &&
              GUEST_CRT_X86_COLLVEC_OFFSET+8==GUEST_CRT_X86_CVTVEC_OFFSET &&
              GUEST_CRT_X86_CVTVEC_OFFSET+8<=CRT_MBC_TEB32_CTYPE &&
              CRT_MBC_TEB32_CTYPE+512==GUEST_CRT_X86_CVTVEC_PTR && GUEST_CRT_X86_CVTVEC_PTR+4==GUEST_CRT_X86_ERRNO_PTR && GUEST_CRT_X86_ERRNO_PTR+4<=0x3ff0);

void WindowsServices::sync_crt_thread_state(GuestMemory& memory,std::uint64_t id){
    const auto& thread=threads_.items.at(id);
    if(!thread.teb)return;
    const unsigned unit=x86_?4:8;
    const auto bits=static_cast<std::uint8_t>(8*unit);
    for(const auto& owner:crt_token::providers){
        if(!crt_ctype_tables::owns(owner))continue;
        const auto view=thread.teb+crt_ctype_view_offset(unit,owner.slot);
        const auto loaded=runtime_.modules.find(std::string(owner.module));
        const bool builtin=loaded!=runtime_.modules.end() && runtime_.builtin_images.contains(loaded->second);
        const auto cell=[&](bool wide){
            if(builtin){
                const auto address=builtin_constant_address(owner.module,wide?"_pwctype":"_pctype");
                if(address.value)return address.value;
            }
            return runtime_base_.value+crt_ctype_boot_cell(owner.slot,wide);
        };
        auto narrow=cell(false);
        const auto [object_address,private_locale]=selected_crt_locale(id,owner.module);
        if(private_locale){
            if(object_address){
                const auto& object=runtime_.crt_locales.at(object_address);
                const auto info=memory.load(GuestAddress{object.storage},bits);
                narrow=crt_locale_pctype_cell(info,object.legacy,unit);
            }else{
                narrow=view+2*unit;
                memory.store(GuestAddress{narrow},bits,runtime_.ctype_table+2);
            }
        }
        memory.store(GuestAddress{view},bits,narrow);
        memory.store(GuestAddress{view+unit},bits,cell(true));
    }
    const auto [locale,per_thread]=selected_crt_locale(id);
    const auto mbc=per_thread?crt_mbc_address(memory,runtime_.crt_locales.at(locale),x86_):
        runtime_base_.value+CRT_MBC_PROCESS_INFO;
    const auto view=thread.teb+(x86_?CRT_MBC_TEB32_VIEW:CRT_MBC_TEB64_VIEW);
    auto ctype_view=runtime_.ctype_table+2;
    if(x86_ && locale){
        ctype_view=thread.teb+CRT_MBC_TEB32_CTYPE;
        const auto source=runtime_.crt_locales.at(locale).storage+8+352+CRT_MBC_INFO_SIZE+2;
        memory.move(GuestAddress{ctype_view},GuestAddress{source},512);
    }else if(!x86_ && locale)ctype_view=thread.teb+GUEST_CRT_TABLE_OFFSET;
    memory.store(GuestAddress{view},x86_?32:64,mbc);
    memory.store(GuestAddress{view+(x86_?4U:8U)},x86_?32:64,ctype_view);
    memory.store(GuestAddress{view+(x86_?8U:16U)},x86_?32:64,runtime_base_.value+CRT_UCHAR_PROCESS_STATES);
    const auto order=locale?windows_crt_date_order(runtime_.crt_locales.at(locale).categories[5]):2U;
    memory.store(GuestAddress{thread.teb+(x86_?GUEST_CRT_X86_DATE_ORDER_OFFSET:GUEST_CRT_X64_DATE_ORDER_OFFSET)},32,order);
    const auto* categories=locale?&runtime_.crt_locales.at(locale).categories:nullptr;
    memory.store(GuestAddress{thread.teb+(x86_?GUEST_CRT_X86_COLLVEC_OFFSET:GUEST_CRT_X64_COLLVEC_OFFSET)},64,
                 categories?msvcp_locale_vectors::packed((*categories)[1]):0);
    memory.store(GuestAddress{thread.teb+(x86_?GUEST_CRT_X86_CVTVEC_OFFSET:GUEST_CRT_X64_CVTVEC_OFFSET)},64,
                 categories?msvcp_locale_vectors::packed((*categories)[2]):0);
    const auto snapshot=categories?msvcp_cvt_snapshot(memory,(*categories)[2]):0;
    memory.store(GuestAddress{thread.teb+(x86_?GUEST_CRT_X86_CVTVEC_PTR:GUEST_CRT_X64_CVTVEC_PTR)},x86_?32:64,snapshot);
    if(x86_){
        memory.store(GuestAddress{thread.teb+GUEST_CRT_X86_ERRNO_PTR},32,thread.errno_cell);
        return;
    }
    const auto tables=thread.teb+GUEST_CRT_TABLE_OFFSET;
    std::array<std::uint64_t,7> cells{thread.errno_cell,locale,tables,tables+512,tables+768,0,runtime_base_.value+128};
    if(locale){
        const auto& object=runtime_.crt_locales.at(locale);
        // create_crt_locale 的內部表格配置；不依 UCRT／舊 MSVCRT 的公開 locinfo 版型。
        const auto ctype=object.storage+16+352+544;
        std::array<std::uint8_t,1024> bytes{};
        memory.read(GuestAddress{ctype+2},bytes);
        memory.write(GuestAddress{tables},bytes);
        cells[5]=object.categories[2].codepage|(std::uint64_t{object.categories[4].codepage}<<32);
        cells[6]=crt_max_address(memory,object,false);
    }
    static_assert(sizeof(GuestCrtThreadState)==56 && offsetof(GuestCrtThreadState,ctype_codepage)==GUEST_CRT_CTYPE_CP_OFFSET && offsetof(GuestCrtThreadState,mb_cur_max_address)==48);
    for(std::size_t n=0;n<cells.size();++n)
        memory.store(GuestAddress{thread.teb+GUEST_CRT_STATE_OFFSET+n*8},64,cells[n]);
}
void WindowsServices::sync_crt_thread_states(GuestMemory& memory){
    // 資料匯出表示程序 locale；啟用個別執行緒 locale 時，不可覆寫程序值。
    const auto global=runtime_.crt_current_locale;
    memory.store(GuestAddress{runtime_base_.value+128},32,global?memory.load(GuestAddress{crt_max_address(memory,runtime_.crt_locales.at(global),x86_)},32):1);
    const auto ctype=global?runtime_.crt_locales.at(global).storage+2*(x86_?4U:8U)+352+544+2:runtime_.ctype_table+2;
    const auto name=crt_locale_contexts_?crt_locale_contexts_->active:std::string_view{"ucrtbase.dll"};
    if(const auto* owner=crt_token::provider(name)){
        memory.store(GuestAddress{runtime_base_.value+crt_ctype_boot_cell(owner->slot,0)},x86_?32:64,ctype);
        const auto loaded=runtime_.modules.find(std::string(name));
        if(loaded!=runtime_.modules.end() && runtime_.builtin_images.contains(loaded->second))
            memory.store(builtin_constant_address(name,"_pctype"),x86_?32:64,ctype);
    }
    // 客體執行與服務由同一排程器串行；發布新表後才釋放舊 locale。
    for(const auto& [id,thread]:threads_.items){(void)thread;sync_crt_thread_state(memory,id);}
}
std::uint64_t WindowsServices::create_crt_locale(GuestState& state,GuestMemory& memory,CrtLocaleObject object){
                const unsigned p=x86_?4:8;const auto bits=static_cast<std::uint8_t>(p*8);
                const auto storage=allocate_heap(memory,8192);if(!storage)throw std::bad_alloc{};
                object.storage=storage;
                try{
                    memory.fill(GuestAddress{storage},0,8192);
                    const auto put=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},bits,value);};
                    const auto info=storage+2*p,mbc=info+352,ctype=mbc+544,lower=ctype+514,upper=lower+256,conv=(upper+256+p-1)&~std::uint64_t(p-1);
                    auto cursor=conv+18*p+8;
                    const auto save=[&](std::span<const std::uint8_t> bytes){
                        if(bytes.size()>storage+8192-cursor)throw std::bad_alloc();
                        const auto address=cursor;memory.write(GuestAddress{address},bytes);cursor+=bytes.size();return address;
                    };
                    const auto wide_string=[&](std::u16string_view text){return save(utf16_bytes(text));};
                    const auto narrow_string=[&](std::u16string_view text,unsigned page){
                        auto bytes=page?ansi_output(text,page==65001?"UTF-8":("windows-"+std::to_string(page)).c_str()):std::vector<std::uint8_t>{};
                        if(!page){for(const auto c:text)bytes.push_back(static_cast<std::uint8_t>(c));}
                        bytes.push_back(0);return save(bytes);
                    };
                    const auto& ctype_category=object.categories[2];
                    const auto& character_table=windows_crt_character_table(ctype_category);
                    for(unsigned c=0;c<256;++c){
                        memory.store(GuestAddress{ctype+(c+1)*2},16,character_table.masks[c+1]);
                        memory.store(GuestAddress{lower+c},8,character_table.lower[c]);memory.store(GuestAddress{upper+c},8,character_table.upper[c]);
                    }
                    crt_mbc_assign(memory,mbc,ctype_category);
                    const auto field=[&](unsigned category,unsigned type,std::u16string_view fallback){
                        const auto& item=object.categories[category];if(!item.codepage)return std::u16string(fallback);
                        const auto locale=named(item.name);if(!locale)throw std::runtime_error("CRT locale 名稱失效");
                        const auto value=locale_information(*locale,type,false);if(!value)throw std::runtime_error("CRT locale 欄位不存在");return value->text;
                    };
                    std::array<std::u16string,10> fields{
                        field(4,0xe,u"."),field(4,0xf,u""),field(4,0x10,u""),field(3,0x15,u""),field(3,0x14,u""),
                        field(3,0x16,u""),field(3,0x17,u""),field(3,0x18,u""),field(3,0x50,u""),field(3,0x51,u"")};
                    const auto numeric=windows_crt_numeric(object.categories[4]);fields[0]=numeric.decimal;fields[1]=numeric.thousands;
                    fields[2].clear();for(const auto byte:numeric.grouping)fields[2].push_back(static_cast<unsigned char>(byte));
                    for(const auto i:{7U}){
                        std::u16string groups;for(const auto c:fields[i])if(c>=u'1' && c<=u'9')groups.push_back(static_cast<char16_t>(c-u'0'));fields[i]=std::move(groups);
                    }
                    for(unsigned i=0;i<10;++i)put(conv+i*p,narrow_string(fields[i],object.categories[i<3?4:3].codepage));
                    static constexpr unsigned monetary_types[]{0x1a,0x19,0x54,0x55,0x56,0x57,0x52,0x53};
                    for(unsigned i=0;i<8;++i){
                        unsigned value=127;
                        if(object.categories[3].codepage){const auto locale=named(object.categories[3].name);const auto data=locale_information(*locale,monetary_types[i],false);value=data->number.value_or(127);}
                        memory.store(GuestAddress{conv+10*p+i},8,value);
                    }
                    static constexpr unsigned wide_fields[]{0,1,3,4,5,6,8,9};
                    for(unsigned i=0;i<8;++i)put(conv+10*p+8+i*p,wide_string(fields[wide_fields[i]]));
                    const auto time_abi=crt_locale_contexts_?crt_time::layout(crt_locale_contexts_->active):crt_time::Layout{};
                    auto time=crt_time::encode(windows_crt_time_data(object.categories[5]),object.categories[5],p,time_abi);
                    cursor=(cursor+p-1)&~std::uint64_t(p-1);if(cursor>storage+8192 || time.bytes.size()>storage+8192-cursor)throw std::bad_alloc{};
                    const auto time_data=cursor;time.relocate(time_data);(void)save(time.bytes);
                    if(object.legacy){
                        memory.store(GuestAddress{info},32,1);memory.store(GuestAddress{info+4},32,ctype_category.codepage);
                        memory.store(GuestAddress{info+8},32,object.categories[1].codepage);
                        for(unsigned i=0;i<6;++i){
                            const auto& item=object.categories[i];memory.store(GuestAddress{info+12+i*4},32,item.lcid);
                            for(unsigned j=0;j<3;++j)memory.store(GuestAddress{info+36+i*6+j*2},16,j==2?item.codepage:item.lcid);
                            const auto at=info+72+i*4*p;put(at,narrow_string(item.name,item.codepage));put(at+p,wide_string(item.name));
                        }
                        const auto clike=info+72+24*p;memory.store(GuestAddress{clike},32,ctype_category.codepage==0);
                        memory.store(GuestAddress{clike+4},32,ctype_category.maximum_character_bytes);
                        const auto references=clike+8;put(references+3*p,conv);put(references+5*p,ctype);put(references+6*p,ctype+2);put(references+7*p,lower);put(references+8*p,upper);put(references+9*p,time_data);
                    }else{
                        put(info,ctype+2);memory.store(GuestAddress{info+p},32,ctype_category.maximum_character_bytes);memory.store(GuestAddress{info+p+4},32,ctype_category.codepage);
                        const auto public_size=p+8;memory.store(GuestAddress{info+public_size},32,1);
                        memory.store(GuestAddress{info+public_size+4},32,object.categories[1].codepage);memory.store(GuestAddress{info+public_size+8},32,object.categories[5].codepage);
                        const auto categories=(info+public_size+12+p-1)&~std::uint64_t(p-1);
                        for(unsigned i=0;i<6;++i){const auto at=categories+i*4*p;const auto& item=object.categories[i];put(at,narrow_string(item.name,item.codepage));put(at+p,wide_string(item.name));}
                        const auto references=categories+24*p;put(references+3*p,conv);put(references+5*p,ctype);put(references+6*p,lower);put(references+7*p,upper);put(references+8*p,time_data);
                        for(unsigned i=0;i<6;++i){const auto text=memory.load(GuestAddress{categories+i*4*p+p},bits);put(references+(9+i)*p,object.categories[i].codepage?text:0);}
                    }
                    put(storage,info);put(storage+p,mbc);runtime_.crt_locales.emplace(storage,std::move(object));return storage;
                }catch(...){(void)free_heap(memory,storage,state);throw;}
}
CrtLocaleObject& WindowsServices::current_crt_locale(GuestState& state,GuestMemory& memory){
    select_crt_locale_context(memory,{});
    const auto found=runtime_.crt_thread_locales.find(threads_.current);auto& address=found==runtime_.crt_thread_locales.end()?runtime_.crt_current_locale:found->second;
    if(!address){
        CrtLocaleObject object;object.legacy=true;address=create_crt_locale(state,memory,std::move(object));
        memory.store(GuestAddress{address+(x86_?4U:8U)},x86_?32:64,runtime_base_.value+CRT_MBC_PROCESS_INFO);
        sync_crt_thread_states(memory);
    }return runtime_.crt_locales.at(address);
}

WindowsServices::CrtThreadLocale WindowsServices::selected_crt_locale(std::uint64_t id,std::string_view owner) const {
    const auto select=[id](std::uint64_t process,const auto& threads)->CrtThreadLocale{
        const auto local=threads.find(id);
        return local==threads.end()?CrtThreadLocale{process,false}:CrtThreadLocale{local->second,true};
    };
    if(crt_locale_contexts_){
        const auto& contexts=*crt_locale_contexts_;
        if(owner.empty()){
            const auto where=contexts.thread_owners.find(id);
            if(where!=contexts.thread_owners.end())owner=where->second;
        }
        if(!owner.empty() && owner!=contexts.active){
            const auto it=contexts.saved.find(owner);
            if(it==contexts.saved.end())return {0,false};
            return select(it->second.process,it->second.threads);
        }
    }
    return select(runtime_.crt_current_locale,runtime_.crt_thread_locales);
}
void WindowsServices::select_crt_locale_context(GuestMemory& memory,std::string_view owner){
    if(!crt_locale_contexts_){
        if(owner.empty())return;
        crt_locale_contexts_=std::make_unique<CrtLocaleContexts>();
    }
    auto& contexts=*crt_locale_contexts_;
    if(owner.empty()){
        const auto previous=contexts.thread_owners.find(threads_.current);
        if(previous==contexts.thread_owners.end())return;
        owner=previous->second;
    }else{
        auto [it,added]=contexts.thread_owners.try_emplace(threads_.current,owner);
        const bool changed=!added && it->second!=owner;
        it->second=owner;
        if(changed && contexts.active==owner && threads_.items.contains(threads_.current))
            sync_crt_thread_state(memory,threads_.current);
    }
    if(contexts.active==owner)return;
    auto& old=contexts.saved[contexts.active];
    auto& next=contexts.saved[owner];
    const auto exchange=[&](CrtLocaleContexts::State& slot){
        std::swap(runtime_.crt_current_locale,slot.process);
        runtime_.crt_thread_locales.swap(slot.threads);
        runtime_.crt_locale_query_buffers.swap(slot.queries);
    };
    exchange(old);exchange(next);contexts.active=owner;
    sync_crt_thread_states(memory);
}
void WindowsServices::discard_crt_locale_thread(GuestState& state,GuestMemory& memory){
    const auto discard=[&](auto& locales,auto& queries){
        if(auto entry=locales.extract(threads_.current)){
            runtime_.crt_locales.erase(entry.mapped());
            (void)free_heap(memory,entry.mapped(),state);
        }
        if(auto entry=queries.extract(threads_.current))(void)free_heap(memory,entry.mapped(),state);
    };
    discard(runtime_.crt_thread_locales,runtime_.crt_locale_query_buffers);
    if(crt_locale_contexts_){
        for(auto& [owner,slot]:crt_locale_contexts_->saved)discard(slot.threads,slot.queries);
        crt_locale_contexts_->thread_owners.erase(threads_.current);
    }
}

// 目前客體執行緒的偏好 UI 語言；尚未建立客體執行緒（例如直接呼叫服務的宿主測試）時為空，查詢沿用程序與使用者設定。
std::vector<std::u16string>* WindowsServices::current_thread_ui_languages(){
    const auto found=threads_.items.find(threads_.current);
    return found==threads_.items.end()?nullptr:&found->second.preferred_ui_languages;
}
#include "windows_locale_override.inc"
std::optional<std::uint32_t> WindowsServices::invoke_locale(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;
    if(const auto* q=crt_ctype_tables::query(name)){
        const auto* owner=crt_token::provider(service.family=="crt"?"ucrtbase.dll":service.family);
        const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(8*unit);
        const auto view=threads_.items.at(threads_.current).teb+crt_ctype_view_offset(unit,owner?owner->slot:0);
        const auto cell=memory.load(GuestAddress{view+(q->wide?unit:0)},bits);
        arg.return_to(state,q->indirect?memory.load(GuestAddress{cell},bits):cell);
        return std::nullopt;
    }
    const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto fail=[&](std::uint32_t error){last_error_=error;return finish(0);};
    if(name=="SetVarConversionLocaleSetting"){
        const auto mode=static_cast<unsigned>(arg(0));
        if(mode>2)return finish(automation::invalid);
        if(!windows_locale_)windows_locale_=std::make_shared<WindowsLocaleState>();
        windows_locale_->automation_mode=mode;
        windows_locale_->cached_profiles.clear();
        return finish(0);
    }
    if(name=="GetVarConversionLocaleSetting"){
        if(!arg(0))return finish(automation::invalid);
        memory.store(GuestAddress{arg(0)},32,automation_locale_mode());
        return finish(0);
    }
    std::optional<automation::LocaleProfile> automation_nls;
    if(service.family=="internal-automation-nls")
        automation_nls=automation_locale_profile(static_cast<unsigned>(arg(0)),(arg(1)&0x80000000U)!=0);
    const auto nls_id=[&]{return automation_nls?automation_nls->lcid:static_cast<unsigned>(arg(0));};
    const auto nls_override=[&](std::uint32_t type)->std::optional<std::u16string>{
        if(!automation_nls)return user_locale_override(type);
        if(const auto* value=automation_nls->find(type))return *value;
        return {};
    };

    if (service.family == "ucrtbase.dll") {
        if (const auto function = crt_uchar_function(name)) {
            invoke_crt_uchar(arg, state, memory, *function, runtime_base_.value + CRT_UCHAR_PROCESS_STATES, runtime_.errno_cell);
            return std::nullopt;
        }
    }
    // 列舉回呼共用：字串集中寫入一塊客體 heap，依序以「字串位址＋附加引數」呼叫；回呼結束或回 FALSE 後由 LocaleEnumeration 釋放。
    const auto enumerate=[&](std::uint64_t procedure,std::vector<std::pair<std::vector<std::uint8_t>,std::vector<std::uint64_t>>> items,std::uint32_t nomemory)->std::optional<std::uint32_t>{
        std::size_t size=0;for(const auto& item:items)size+=item.first.size();if(!size)return finish(1);
        const auto buffer=allocate_heap(memory,size);if(!buffer)return fail(nomemory);std::vector<GuestCallback> callbacks;auto at=buffer;
        try{for(auto& [bytes,extra]:items){memory.write(GuestAddress{at},bytes);std::vector<std::uint64_t> args{at};args.insert(args.end(),extra.begin(),extra.end());callbacks.push_back({procedure,std::move(args)});at+=bytes.size();}
            start_callbacks(state,memory,std::move(callbacks),Continuation::LocaleEnumeration,buffer);}catch(...){(void)free_heap(memory,buffer,state);throw;}
        return std::nullopt;
    };
    // 排序版本：NLSVERSIONINFO(EX) 以 ICU collator 版本為 dwNLSVersion、Unicode 版本為 dwDefinedVersion，
    // 自訂版本 GUID 由 LCID 與兩個版本決定；CompareStringEx／LCMapStringEx／FindNLSStringEx 只接受目前版本。
    const auto nls_version=[&](const Locale& locale)->std::optional<std::array<std::uint8_t,32>>{
        const auto order=collator(locale,0);if(!order)return {};UVersionInfo sort{},unicode{};ucol_getVersion(order.get(),sort);u_getUnicodeVersion(unicode);
        const std::uint32_t sorting=(std::uint32_t{sort[0]}<<16)|(std::uint32_t{sort[1]}<<8)|sort[2],defined=(std::uint32_t{unicode[0]}<<16)|(std::uint32_t{unicode[1]}<<8)|unicode[2];
        std::array<std::uint8_t,32> info{};const auto put=[&](std::size_t at,std::uint32_t value){for(unsigned i=0;i<4;++i)info[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
        put(0,32);put(4,sorting);put(8,defined);put(12,locale.id);put(16,locale.id);put(20,sorting);put(24,defined);put(28,0x34366178U);return info;};
    const auto version_matches=[&](const Locale& locale,std::uint64_t address){
        const auto current=nls_version(locale);if(!current)return false;const auto size=memory.load(GuestAddress{address},32);if(size!=12 && size!=32)return false;
        std::array<std::uint8_t,32> given{};memory.read(GuestAddress{address},std::span(given).first(size));
        if(!std::equal(given.begin()+4,given.begin()+8,current->begin()+4))return false;
        return size==12 || std::all_of(given.begin()+16,given.end(),[](std::uint8_t b){return b==0;}) || std::equal(given.begin()+16,given.end(),current->begin()+16);};
    if(name=="IsTextUnicode" || name=="RtlIsTextUnicode"){
        unsigned flags=arg(2)?static_cast<unsigned>(memory.load(GuestAddress{arg(2)},32)):0xffffU;
        const auto length=static_cast<std::int32_t>(arg(1));
        std::array<unsigned char,512> bytes{};
        if(length>=2)memory.read(GuestAddress{arg(0)},std::span(bytes).first(std::min<unsigned>(static_cast<unsigned>(length)&~1U,512)));
        const auto result=x64arm_text_unicode(bytes.data(),length,&flags);
        if(arg(2))memory.store(GuestAddress{arg(2)},32,flags);
        return finish(static_cast<std::uint32_t>(result));
    }
    const auto* owner=crt_locale_exports::provider(service.family);
    if(service.family=="crt" || owner || service.family=="ucrtbase.dll"){
        const auto returned=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
        const bool public_data=owner && (x86_ || !owner->win32_only);
        const auto data_cell=[&](std::string_view symbol){
            if(!runtime_.modules.contains(std::string(service.family))){
                std::vector<std::uint64_t> created;
                load_module(memory,utf8_to_utf16(service.family),0,created,{},&state);
            }
            return builtin_constant_address(service.family,symbol);
        };
        if(name==crt_locale_exports::writers_query || name==crt_locale_exports::readers_query){
            if(public_data){
                if(name==crt_locale_exports::readers_query)return returned(data_cell("__unguarded_readlc_active").value);
                return returned(memory.load(data_cell("__setlc_active"),32));
            }
            if(name==crt_locale_exports::writers_query)return returned(0);
            if(!crt_locale_contexts_)crt_locale_contexts_=std::make_unique<CrtLocaleContexts>();
            auto& reader=crt_locale_contexts_->compatibility_reader;
            if(!reader){reader=runtime_allocate(memory,{},4,4);memory.store(GuestAddress{reader},32,0);}
            return returned(reader);
        }
        // 建立語系物件只需要該 DLL 的版面，不改變任何 CRT 的目前語系：完成後還原執行緒原本使用的 CRT，
        // 否則 msvcrt 的 _create_locale 會讓 ucrtbase 接著讀到 msvcrt 的語系。
        struct OwnerRestore {
            WindowsServices& services;GuestMemory& memory;std::string_view active;std::optional<std::string_view> owner;bool enabled{};
            ~OwnerRestore(){
                if(!enabled)return;
                services.select_crt_locale_context(memory,owner.value_or(active));
                if(!owner)services.crt_locale_contexts_->thread_owners.erase(services.threads_.current);
            }
        } owner_restore{*this,memory,"ucrtbase.dll",{}};
        if(service.family!="crt" && (name=="__x64arm_create_locale_legacy" || name=="__x64arm_wcreate_locale_legacy")){
            owner_restore.enabled=true;
            if(crt_locale_contexts_){
                owner_restore.active=crt_locale_contexts_->active;
                const auto owned=crt_locale_contexts_->thread_owners.find(threads_.current);
                if(owned!=crt_locale_contexts_->thread_owners.end())owner_restore.owner=owned->second;
            }
        }
        select_crt_locale_context(memory,service.family=="crt"?std::string_view{}:service.family);
        const auto error=[&](unsigned code,std::uint64_t value=0){memory.store(GuestAddress{runtime_.errno_cell},32,code);return returned(value);};
        const auto invalid=[&](unsigned code,std::uint64_t value=0)->std::optional<std::uint32_t>{
            memory.store(GuestAddress{runtime_.errno_cell},32,code);
            if(current_invalid_parameter_handler()){
                start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,value);
                return std::nullopt;
            }
            return 0xc0000417U;
        };
        if(name.starts_with("_stricmp") || name.starts_with("_strnicmp") || name=="_strcmpi" ||
           name.starts_with("_wcsicmp") || name.starts_with("_wcsnicmp") || name.starts_with("_memicmp")){
            const bool block=name.starts_with("_mem"),wide=name.starts_with("_wcs");
            const bool bounded=block || name.find("nicmp")!=name.npos;
            const auto count=bounded?arg(2):UINT64_MAX;
            if(block && !count)return returned(0);
            if(!arg(0) || !arg(1) || (bounded && !wide && !block && count>INT_MAX))
                return invalid(22,INT_MAX);
            if(!count)return returned(0);
            const auto locale=name.ends_with("_l")?arg(bounded?3:2):0;
            const auto selected=runtime_.crt_locales.find(locale);
            if(locale && selected==runtime_.crt_locales.end())return invalid(22,INT_MAX);
            const auto& ctype=(locale?selected->second:current_crt_locale(state,memory)).categories[2];
            return returned(static_cast<std::uint32_t>(crt_compare_folded(memory,arg(0),arg(1),count,wide,!block,&ctype)));
        }
        auto operation=name;
        if(operation.starts_with('_'))operation.remove_prefix(1);
        const bool wide_collation=operation.starts_with("wcs");
        if((wide_collation || operation.starts_with("str")) &&
           (operation.find("coll")!=operation.npos || operation.find("xfrm")!=operation.npos)){
            operation.remove_prefix(3);
            const bool mapping=operation.starts_with("xfrm"),bounded=operation.starts_with('n');
            const bool insensitive=operation.find("icoll")!=operation.npos;
            const auto count=mapping || bounded?arg(2):std::uint64_t{INT_MAX};
            if(bounded && !count)return returned(0);
            if(!arg(1) || (!arg(0) && (!mapping || count)) || count>INT_MAX)return invalid(22,INT_MAX);
            const auto locale=operation.ends_with("_l")?arg(mapping || bounded?3:2):0;
            const auto selected=runtime_.crt_locales.find(locale);
            if(locale && selected==runtime_.crt_locales.end())return invalid(22,INT_MAX);
            const auto& categories=(locale?selected->second:current_crt_locale(state,memory)).categories;
            const auto& category=categories[1]; // LC_COLLATE 決定排序資料及窄字串碼頁。
            const unsigned unit=wide_collation?2:1;
            const std::uint8_t width=wide_collation?16:8;
            const auto read_unit=[&](std::uint64_t address,std::size_t index){
                return static_cast<char16_t>(memory.load(GuestAddress{address+unit*index},width));
            };
            if(!category.codepage){
                if(mapping){
                    std::size_t length=0;
                    if(wide_collation){while(read_unit(arg(1),length))++length;}
                    else length=ansi_length(memory,arg(1),INT_MAX);
                    const auto copy=std::min<std::size_t>(length+1,count);
                    if(copy)memory.move(GuestAddress{arg(0)},GuestAddress{arg(1)},copy*unit);
                    return returned(length);
                }
                if(!wide_collation && !insensitive)
                    return returned(static_cast<std::uint32_t>(compare_ansi(memory,arg(0),arg(1),count)));
                const auto fold=[&](char16_t c){
                    if(!insensitive)return c;
                    const auto& ctype=categories[2];
                    if(!wide_collation && ctype.codepage)
                        return static_cast<char16_t>(windows_crt_character_table(ctype).lower[c]);
                    return windows_crt_map_character(c,ctype,false);
                };
                for(std::size_t i=0;i<count;++i){
                    const auto a=fold(read_unit(arg(0),i)),b=fold(read_unit(arg(1),i));
                    if(a!=b)return returned(a<b?UINT32_MAX:1);
                    if(!a)break;
                }
                return returned(0);
            }
            const auto load=[&](std::uint64_t address)->std::optional<std::u16string>{
                const auto limit=bounded?count:std::uint64_t{INT_MAX};
                std::u16string units;
                std::string bytes;
                for(std::size_t i=0;i<limit;++i){
                    const auto c=read_unit(address,i);
                    if(!c)break;
                    if(wide_collation)units.push_back(c);
                    else bytes.push_back(static_cast<char>(c));
                }
                if(wide_collation)return units;
                return windows_nls_decode(bytes,category.codepage,true);
            };
            const Locale order{category.name,category.lcid,false};
            auto right=load(arg(1));
            if(!right)return error(mapping?42:22,INT_MAX);
            if(mapping){
                const auto key=collation_key(std::move(*right),order,0x1000U);
                if(!key || key->empty())return error(42,INT_MAX);
                const auto length=key->size()-1;
                if(count && count<key->size()){
                    memory.store(GuestAddress{arg(0)},width,0);
                    return error(34,length);
                }
                if(count){
                    if(wide_collation){
                        const std::u16string widened(key->begin(),key->end()-1);
                        memory.write(GuestAddress{arg(0)},utf16_bytes(widened));
                    }else memory.write(GuestAddress{arg(0)},*key);
                }
                return returned(length);
            }
            auto left=load(arg(0));
            if(!left)return error(22,INT_MAX);
            const auto result=collate_strings(std::move(*left),std::move(*right),order,0x1000U|(insensitive?1U:0U));
            return result?returned(static_cast<std::uint32_t>(*result)):error(22,INT_MAX);
        }
        if(name=="mbstowcs" || name=="wcstombs" || name=="mbsrtowcs" || name=="wcsrtombs"
           || name=="mbstowcs_s" || name=="wcstombs_s" || name=="mbsrtowcs_s" || name=="wcsrtombs_s"
           || name=="_mbstowcs_l" || name=="_wcstombs_l" || name=="_mbstowcs_s_l" || name=="_wcstombs_s_l"){
            const bool secure=name.find("_s")!=name.npos,restart=name.find("rtow")!=name.npos || name.find("rtomb")!=name.npos;
            const bool narrow=name.find("wcstomb")!=name.npos || name.find("wcsrtomb")!=name.npos;
            const unsigned p=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(p*8);
            const auto size_max=x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX;
            constexpr std::size_t maximum=1048576;
            const auto destination=arg(secure?1:0),capacity=arg(2);
            const auto source_argument=arg(secure?3:1),count=arg(secure?4:2),return_pointer=secure?arg(0):0;
            const auto state_pointer=restart?arg(secure?5:3):0;
            const auto destination_width=static_cast<std::uint8_t>(narrow?8:16);
            if(return_pointer)memory.store(GuestAddress{return_pointer},bits,0);
            if(secure && destination && capacity)memory.store(GuestAddress{destination},destination_width,0);
            const auto bad_parameter=[&](unsigned code){return invalid(code,secure?code:size_max);};
            if(secure && (destination?!capacity:capacity!=0))return bad_parameter(22);
            // 非安全版本的零長度呼叫不讀取來源，也不變更可續行狀態。
            if(!secure && destination && !count)return returned(0);
            if(!source_argument)return bad_parameter(22);
            const auto source=restart?memory.load(GuestAddress{source_argument},bits):source_argument;
            if(!source)return bad_parameter(22);
            const auto& current=current_crt_locale(state,memory).categories[2];auto category=current;
            if(name.ends_with("_l") && arg(secure?5:3)){
                const auto locale=runtime_.crt_locales.find(arg(secure?5:3));
                if(locale==runtime_.crt_locales.end())return bad_parameter(22);category=locale->second.categories[2];
            }
            crt_multibyte::State conversion{};
            if(restart){
                conversion=narrow?runtime_.crt_implicit_mb_encode:runtime_.crt_implicit_mb_decode;
                if(state_pointer)memory.read(GuestAddress{state_pointer},conversion);
                if(destination){memory.check(GuestAddress{source_argument},p,Access::Write);if(state_pointer)memory.check(GuestAddress{state_pointer},8,Access::Write);}
            }
            const bool truncate=secure && count==size_max;
            const auto requested=!destination?static_cast<std::uint64_t>(maximum):secure?(truncate?capacity-1:std::min(count,capacity)):count;
            const auto limit=static_cast<std::size_t>(std::min<std::uint64_t>(requested,maximum));
            const unsigned source_unit=narrow?2U:1U,destination_unit=narrow?1U:2U;
            const auto source_address=[&](std::size_t index){
                if(index>=maximum || index>(UINT64_MAX-source)/source_unit)throw HostCallFault("CRT 字串轉碼來源超過範圍");
                return GuestAddress{source+index*source_unit};
            };
            const auto output_address=[&](std::size_t index){
                if(index>maximum || index>(UINT64_MAX-destination)/destination_unit)throw HostCallFault("CRT 字串轉碼目的超過範圍");
                return GuestAddress{destination+index*destination_unit};
            };
            crt_multibyte::StringResult converted;
            if(narrow)converted=crt_multibyte::encode_string(conversion,category.codepage,limit,
                [&](std::size_t i){return static_cast<char16_t>(memory.load(source_address(i),16));},
                [&](std::size_t i,std::uint8_t c){if(destination)memory.store(output_address(i),8,c);});
            else converted=crt_multibyte::decode_string(conversion,category.codepage,category.maximum_character_bytes,limit,
                [&](std::size_t i){return static_cast<std::uint8_t>(memory.load(source_address(i),8));},
                [&](std::size_t i,char16_t c){if(destination)memory.store(output_address(i),16,c);});
            if(converted.status==crt_multibyte::StringStatus::Limit && (!destination || requested>maximum))throw HostCallFault("CRT 字串轉碼找不到範圍內的終止字元");
            // _TRUNCATE 預留 NUL；剛好填滿內容但來源已結束仍屬成功。
            if(truncate && converted.status==crt_multibyte::StringStatus::Limit
               && crt_multibyte::initial(converted.state) && !memory.load(source_address(converted.source_units),static_cast<std::uint8_t>(source_unit*8)))
                converted.status=crt_multibyte::StringStatus::Terminated;
            if(restart && destination){
                memory.store(GuestAddress{source_argument},bits,converted.status==crt_multibyte::StringStatus::Terminated?0:source+converted.source_units*source_unit);
                if(state_pointer)memory.write(GuestAddress{state_pointer},converted.state);
                else (narrow?runtime_.crt_implicit_mb_encode:runtime_.crt_implicit_mb_decode)=converted.state;
            }
            if(converted.status==crt_multibyte::StringStatus::Invalid){
                if(destination && secure)memory.store(GuestAddress{destination},destination_width,0);
                if(return_pointer && restart)memory.store(GuestAddress{return_pointer},bits,size_max);
                return error(42,secure?42:size_max);
            }
            if(!secure)return returned(converted.output_units);
            if(destination && converted.output_units>=capacity){memory.store(GuestAddress{destination},destination_width,0);return bad_parameter(34);}
            if(destination)memory.store(output_address(converted.output_units),destination_width,0);
            if(return_pointer)memory.store(GuestAddress{return_pointer},bits,converted.output_units+1);
            return returned(truncate && converted.status==crt_multibyte::StringStatus::Limit?80:0);
        }
        if(name=="btowc" || name=="wctob"){
            const auto& category=current_crt_locale(state,memory).categories[2];const auto value=static_cast<std::uint32_t>(arg(0));
            if(name=="btowc"){if(value>255)return returned(65535);const std::array<std::uint8_t,1> byte{static_cast<std::uint8_t>(value)};
                const auto decoded=windows_crt_decode(byte,category.codepage);return returned(decoded.status==CrtDecodedCharacter::Status::Complete && decoded.character<=65535?decoded.character:65535U);}
            if(value>65535 || value==65535)return returned(UINT32_MAX);const char16_t character=static_cast<char16_t>(value);
            const auto bytes=windows_crt_encode(std::u16string_view(&character,1),category.codepage);return returned(bytes && bytes->size()==1?bytes->front():UINT32_MAX);
        }
        if(name=="mbsinit"){
            if(!arg(0))return returned(1);crt_multibyte::State bytes{};memory.read(GuestAddress{arg(0)},bytes);return returned(crt_multibyte::initial(bytes));
        }
        if(name=="mbrtowc" || name=="mbrlen" || name=="mbtowc" || name=="mblen"){
            const bool restart=name=="mbrtowc" || name=="mbrlen",length=name=="mbrlen" || name=="mblen";
            const auto source=arg(length?0:1),capacity=arg(length?1:2),state_pointer=restart?arg(length?2:3):0;
            const auto size_max=x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX;crt_multibyte::State conversion=restart?runtime_.crt_implicit_mb_decode:crt_multibyte::State{};
            if(state_pointer){memory.read(GuestAddress{state_pointer},conversion);memory.check(GuestAddress{state_pointer},8,Access::Write);}
            const auto save=[&]{if(restart){if(state_pointer)memory.write(GuestAddress{state_pointer},conversion);else runtime_.crt_implicit_mb_decode=conversion;}};
            if(!source && !restart)return returned(0);
            if(source && !capacity)return returned(restart?size_max-1:UINT32_MAX);
            const auto& category=current_crt_locale(state,memory).categories[2];const auto count=source?std::min<std::uint64_t>(capacity,category.maximum_character_bytes):1;
            std::array<std::uint8_t,8> input{};if(count>input.size())return error(42,restart?size_max:UINT32_MAX);
            crt_multibyte::Result result;auto trial=conversion;
            for(std::uint64_t i=0;i<count;++i){if(source)input[static_cast<std::size_t>(i)]=static_cast<std::uint8_t>(memory.load(GuestAddress{source+i},8));
                trial=conversion;result=crt_multibyte::decode(trial,std::span(input).first(static_cast<std::size_t>(i+1)),category.codepage);
                if(result.status!=CrtDecodedCharacter::Status::Partial)break;
            }conversion=trial;
            if(result.status==CrtDecodedCharacter::Status::Partial){save();if(restart)return returned(size_max-1);return error(42,UINT32_MAX);}
            if(result.status!=CrtDecodedCharacter::Status::Complete || result.character>65535){conversion={};save();return error(42,restart?size_max:UINT32_MAX);}
            if(source && !length && arg(0))memory.store(GuestAddress{arg(0)},16,result.character);save();return returned(result.character?result.consumed:0);
        }
        if(name=="wcrtomb" || name=="wctomb"){
            const bool restart=name=="wcrtomb";const auto size_max=x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX;
            if(!restart && !arg(0))return returned(0);const auto state_pointer=restart?arg(2):0;
            if(state_pointer)memory.check(GuestAddress{state_pointer},8,Access::Write);
            const char16_t character=arg(0)?static_cast<char16_t>(arg(1)):0;const auto& category=current_crt_locale(state,memory).categories[2];
            const auto bytes=windows_crt_encode(std::u16string_view(&character,1),category.codepage);
            if(!bytes)return error(42,restart?size_max:UINT32_MAX);
            if(arg(0))memory.write(GuestAddress{arg(0)},*bytes);
            if(restart){if(state_pointer)memory.fill(GuestAddress{state_pointer},0,8);else runtime_.crt_implicit_mb_encode={};}return returned(bytes->size());
        }
        if(name=="_configthreadlocale"){
            const auto setting=static_cast<std::uint32_t>(arg(0));const auto found=runtime_.crt_thread_locales.find(threads_.current);const auto previous=found==runtime_.crt_thread_locales.end()?2U:1U;
            if(!setting)return returned(previous);if(setting!=1 && setting!=2)return invalid(22,UINT32_MAX);
            if(setting==1 && found==runtime_.crt_thread_locales.end()){
                const auto original=current_crt_locale(state,memory);auto object=original;object.storage=0;const auto copy=create_crt_locale(state,memory,std::move(object));
                crt_mbc_copy(memory,original,runtime_.crt_locales.at(copy),x86_);
                try{runtime_.crt_thread_locales.emplace(threads_.current,copy);}catch(...){runtime_.crt_locales.erase(copy);(void)free_heap(memory,copy,state);throw;}
                sync_crt_thread_state(memory,threads_.current);
            }else if(setting==2 && found!=runtime_.crt_thread_locales.end()){
                const auto address=found->second;runtime_.crt_thread_locales.erase(found);
                sync_crt_thread_state(memory,threads_.current);
                runtime_.crt_locales.erase(address);(void)free_heap(memory,address,state);
            }return returned(previous);
        }
        if(name=="__p___mb_cur_max" || name=="___mb_cur_max_l_func"){
            const CrtLocaleObject* selected=nullptr;
            if(name=="___mb_cur_max_l_func" && arg(0)){
                const auto found=runtime_.crt_locales.find(arg(0));if(found==runtime_.crt_locales.end())return invalid(22);
                selected=&found->second;
            }else selected=&current_crt_locale(state,memory);
            const auto address=crt_max_address(memory,*selected,x86_);
            return returned(name=="__p___mb_cur_max"?address:memory.load(GuestAddress{address},32));
        }
        if(name=="setlocale" || name=="_wsetlocale" || name=="localeconv" || name=="__lconv_init" || name=="___lc_codepage_func" || name=="___lc_collate_cp_func" || name=="___mb_cur_max_func" || name=="__mb_cur_max_func" || name=="___lc_locale_name_func" || name=="___lc_handle_func"){
            auto& current=current_crt_locale(state,memory);const unsigned p=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(p*8);
            const auto pointer=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
            if(name=="___lc_codepage_func" || name=="___lc_collate_cp_func")return returned(current.categories[name=="___lc_codepage_func"?2:1].codepage);
            if(name=="___mb_cur_max_func" || name=="__mb_cur_max_func")return returned(memory.load(GuestAddress{crt_max_address(memory,current,x86_)},32));
            const auto info=pointer(current.storage);
            if(name=="localeconv" || name=="__lconv_init")return returned(name=="__lconv_init"?0:crt_locale_pointers(memory,current,p).lconv);
            const auto key=runtime_.crt_thread_locales.contains(threads_.current)?threads_.current:0;auto& query=runtime_.crt_locale_query_buffers[key];
            if(!query){query=allocate_heap(memory,8192);if(!query)return error(12);}
            if(name=="___lc_handle_func"){
                // 六個分類的 LCID 陣列（LC_ALL..LC_TIME）：舊版 threadlocinfo 的 lc_handle 欄位；其他版面另寫入查詢緩衝區。
                if(current.legacy)return returned(info+12);
                const auto handles=query+8192-512;for(unsigned i=0;i<6;++i)memory.store(GuestAddress{handles+4*i},32,current.categories[i].lcid);return returned(handles);
            }
            if(name=="___lc_locale_name_func"){
                const auto names=query+8192-256;for(unsigned i=0;i<6;++i)memory.store(GuestAddress{names+i*p},bits,i && current.categories[i].codepage?pointer(info+72+4*i*p+p):0);return returned(names);
            }
            CrtLocaleWrite writing(memory,public_data?data_cell("__setlc_active"):GuestAddress{});
            const auto category=static_cast<unsigned>(arg(0));if(category>5)return invalid(22);
            const bool wide=name=="_wsetlocale";
            if(arg(1)){
                std::u16string text;
                try{text=wide?read_utf16(memory,GuestAddress{arg(1)},4095):ansi_to_utf16(read_ansi(memory,arg(1),4095));}
                catch(const std::invalid_argument&){return returned(0);}
                auto replacement=current;replacement.storage=0;
                // 無效 locale 字串只回傳 NULL；只有 category 的參數錯誤改 errno。
                if(!windows_crt_select_categories(replacement,category,text))return returned(0);
                const auto saved=create_crt_locale(state,memory,std::move(replacement));auto& active=runtime_.crt_thread_locales.contains(threads_.current)?runtime_.crt_thread_locales.at(threads_.current):runtime_.crt_current_locale;
                // setlocale 只改 locinfo；_setmbcp 才改獨立的 multibyte codepage。
                if(runtime_.crt_thread_locales.contains(threads_.current))
                    crt_mbc_copy(memory,current,runtime_.crt_locales.at(saved),x86_);
                else
                    memory.store(GuestAddress{saved+p},bits,runtime_base_.value+CRT_MBC_PROCESS_INFO);
                const auto old=active;active=saved;
                sync_crt_thread_states(memory);
                if(public_data && owner->version<100 && !runtime_.crt_thread_locales.contains(threads_.current)){
                    const auto& categories=runtime_.crt_locales.at(saved).categories;
                    const auto base=builtin_constant_address(owner->module,"__setlc_active").value;
                    using Data=crt_locale_exports::Data;
                    memory.store(GuestAddress{base+offsetof(Data,ctype)},32,categories[2].codepage);
                    memory.store(GuestAddress{base+offsetof(Data,collate)},32,categories[1].codepage);
                    for(unsigned i=0;i<categories.size();++i)
                        memory.store(GuestAddress{base+offsetof(Data,handles)+i*4},32,categories[i].lcid);
                }
                runtime_.crt_locales.erase(old);(void)free_heap(memory,old,state);
            }
            const auto& categories=current_crt_locale(state,memory).categories;
            const auto label=[](const CrtLocaleCategory& category){if(!category.codepage)return std::u16string{u"C"};return category.name+u"."+utf8_to_utf16(std::to_string(category.codepage));};
            std::u16string result;bool equal=true;for(unsigned i=2;i<6;++i)equal&=categories[i]==categories[1];
            if(category || equal)result=label(categories[category?category:1]);
            else {static constexpr std::u16string_view names[]{u"",u"LC_COLLATE",u"LC_CTYPE",u"LC_MONETARY",u"LC_NUMERIC",u"LC_TIME"};for(unsigned i=1;i<6;++i){if(i>1)result+=u';';result+=names[i];result+=u'=';result+=label(categories[i]);}}
            const auto narrow=utf16_to_ansi(result);const auto bytes=utf16_bytes(result);if(narrow.size()+1>4096 || bytes.size()>4096-256)return error(22);
            memory.write(GuestAddress{query},{reinterpret_cast<const std::uint8_t*>(narrow.data()),narrow.size()});memory.store(GuestAddress{query+narrow.size()},8,0);memory.write(GuestAddress{query+4096},bytes);return returned(query+(wide?4096:0));
        }
        if(name=="_free_locale" || name=="__free_locale"){
            if(!arg(0))return returned(0);
            const auto found=runtime_.crt_locales.find(arg(0));
            if(found==runtime_.crt_locales.end())throw HostCallFault("CRT locale 物件不存在或已釋放");
            const auto storage=found->second.storage;
            if(!free_heap(memory,storage,state))throw HostCallFault("CRT locale 儲存配置無效");
            runtime_.crt_locales.erase(found);return returned(0);
        }
        const bool current=name=="_get_current_locale" || name=="__x64arm_current_locale_legacy";
        const bool creating=current || name=="_create_locale" || name=="_wcreate_locale" || name=="__x64arm_create_locale_legacy" || name=="__x64arm_wcreate_locale_legacy";
        if(creating){
            const auto category=current?0U:static_cast<unsigned>(arg(0));
            if(category>5 || (!current && !arg(1)))return invalid(22);
            try{
                CrtLocaleObject object;std::optional<CrtLocaleObject> original;
                if(current){original=current_crt_locale(state,memory);object.categories=original->categories;}object.legacy=name.starts_with("__x64arm_");
                if(!current){
                    const bool wide=name.find("wcreate")!=name.npos;
                    const auto text=wide?read_utf16(memory,GuestAddress{arg(1)},255):ansi_to_utf16(read_ansi(memory,arg(1),255));
                    const auto locale=windows_crt_locale(text);if(!locale)return error(22);
                    for(unsigned i=1;i<6;++i)if(!category || category==i)object.categories[i]=*locale;
                }
                const auto created=create_crt_locale(state,memory,std::move(object));
                if(original)crt_mbc_copy(memory,*original,runtime_.crt_locales.at(created),x86_);
                return returned(created);
            }catch(const std::bad_alloc&){return error(12);}catch(const std::invalid_argument&){return error(22);}catch(const std::runtime_error&){return error(22);}
        }
        if(name=="_setmbcp"){
            const auto requested=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(0)));
            const auto page=requested==-4?current_crt_locale(state,memory).categories[2].codepage:requested==-3 || requested==-2?process_ansi_codepage():static_cast<std::uint32_t>(requested);
            const auto settings=windows_crt_codepage(page);if(!settings)return error(22,UINT32_MAX);
            const auto address=crt_mbc_address(memory,current_crt_locale(state,memory),x86_);
            crt_mbc_assign(memory,address,*settings);
            if(!runtime_.crt_thread_locales.contains(threads_.current))
                memory.move(GuestAddress{runtime_base_.value+CRT_MBC_PROCESS_TYPES},GuestAddress{address+CRT_MBC_TYPES_OFFSET},
                            CRT_MBC_TYPES_SIZE+CRT_MBC_CASE_SIZE);
            return returned(0);
        }
        if(name=="_getmbcp"){
            const auto mbc=crt_mbc_address(memory,current_crt_locale(state,memory),x86_);
            return returned(memory.load(GuestAddress{mbc+8},32)?memory.load(GuestAddress{mbc+4},32):0);
        }
        // 多位元組字串操作：SBCS 碼頁時前導位元組表為空，流程退化成單位元組。截斷在雙位元組字元中間時不留下孤立的前導位元組。
        if(name=="_mbscpy" || name=="_mbscat" || name.starts_with("_mbsnbcpy") || name.starts_with("_mbsnbcat") || name.starts_with("_mbslen") || name.starts_with("_mbsinc") ||
           name.starts_with("_mbsnextc") || name.starts_with("_mbsnbcnt") || name.starts_with("_mbsnccnt")){
            const auto* chosen=&current_crt_locale(state,memory);
            if(name.ends_with("_l") && arg(service.arguments-1)){
                const auto object=runtime_.crt_locales.find(arg(service.arguments-1));
                if(object==runtime_.crt_locales.end())return invalid(22);chosen=&object->second;
            }
            const auto mbc=crt_mbc_address(memory,*chosen,x86_);
            const auto codepage=windows_crt_codepage(static_cast<std::uint32_t>(memory.load(GuestAddress{mbc+4},32)));
            if(!codepage)return error(22);
            const bool multibyte=memory.load(GuestAddress{mbc+8},32)!=0;
            const auto byte=[&](std::uint64_t at){return static_cast<unsigned>(memory.load(GuestAddress{at},8));};
            const auto lead=[&](unsigned value){return multibyte && codepage->lead[value];};
            if((name.starts_with("_mbsnbcnt") || name.starts_with("_mbsnccnt")) && !arg(1))return returned(0);
            if(!arg(0))return invalid(22);
            if(name=="_mbscpy" || name=="_mbscat"){
                if(!arg(1))return invalid(22);
                auto to=arg(0);if(name=="_mbscat")while(byte(to))++to;
                for(auto from=arg(1);;++from,++to){const auto value=byte(from);memory.store(GuestAddress{to},8,value);if(!value)break;}
                return returned(arg(0));
            }
            if(name.starts_with("_mbsnbcpy") || name.starts_with("_mbsnbcat")){
                auto left=arg(2);auto from=arg(1),to=arg(0);
                if(left && !from)return invalid(22);
                const bool append=name.starts_with("_mbsnbcat");
                if(append){
                    while(byte(to))++to;
                    // 目的字串若以孤立前導位元組結尾（DBCS 截斷），從該位元組開始覆寫。
                    if(multibyte && to>arg(0)){auto at=arg(0);std::uint64_t last=at;while(at<to){last=at;at+=lead(byte(at)) && at+1<to?2:1;}if(lead(byte(last)) && last+1==to)to=last;}
                }
                bool terminated=false;
                while(left){
                    const auto first=byte(from);
                    if(lead(first)){
                        // 放不下第二個位元組，或前導位元組後面就是字串結尾：以 NUL 取代，不留下孤立的前導位元組。
                        if(left==1 || !byte(from+1)){memory.store(GuestAddress{to},8,0);++to;--left;terminated=true;break;}
                        memory.store(GuestAddress{to},8,first);memory.store(GuestAddress{to+1},8,byte(from+1));to+=2;from+=2;left-=2;
                    }else{
                        memory.store(GuestAddress{to},8,first);++to;++from;--left;
                        if(!first){terminated=true;break;}
                    }
                }
                if(append){if(!terminated)memory.store(GuestAddress{to},8,0);}
                else if(terminated)for(;left;--left,++to)memory.store(GuestAddress{to},8,0);
                return returned(arg(0));
            }
            if(name.starts_with("_mbslen")){
                std::uint64_t count=0;auto at=arg(0);
                while(const auto value=byte(at)){if(lead(value)){if(!byte(at+1))break;at+=2;}else ++at;++count;}
                return returned(count);
            }
            if(name.starts_with("_mbsinc"))return returned(arg(0)+(lead(byte(arg(0))) && byte(arg(0)+1)?2U:1U));
            if(name.starts_with("_mbsnextc")){
                const auto value=byte(arg(0));
                const auto second=lead(value)?byte(arg(0)+1):0;
                return returned(second?(value<<8)+second:value);
            }
            if(name.starts_with("_mbsnbcnt")){// 前 n 個字元占幾個位元組
                std::array<std::uint8_t,256> types{};
                if(multibyte)memory.read(GuestAddress{mbc+CRT_MBC_TYPES_OFFSET+1},types);
                return returned(crt_mbc_character_bytes(&memory,crt_mbc_guest_byte,multibyte?types.data():nullptr,arg(0),arg(1)));
            }
            if(name.starts_with("_mbsnccnt")){// 前 n 個位元組有幾個字元
                auto left=arg(1);auto at=arg(0);std::uint64_t count=0;
                while(left && byte(at)){if(lead(byte(at))){if(left==1 || !byte(at+1))break;at+=2;left-=2;}else{++at;--left;}++count;}
                return returned(count);
            }

        }
        const bool set_scan=name.starts_with("_mbspbrk") || name.starts_with("_mbscspn") || name.starts_with("_mbsspn");
        const bool search=set_scan || name.starts_with("_mbsrchr") || name.starts_with("_mbschr");
        if(search || name=="isleadbyte" || name=="_isleadbyte_l"){
            const auto* selected=&current_crt_locale(state,memory);
            if(name.ends_with("_l") && arg(search?2:1)){
                const auto object=runtime_.crt_locales.find(arg(search?2:1));
                if(object==runtime_.crt_locales.end())return invalid(22);selected=&object->second;
            }
            if(!search){
                const auto value=static_cast<std::uint32_t>(arg(0));
                return returned(value<256 && selected->categories[2].lead[value]);
            }
            if(!arg(0))return invalid(22);
            const auto mbc=crt_mbc_address(memory,*selected,x86_);
            const bool multibyte=memory.load(GuestAddress{mbc+8},32)!=0;
            std::array<std::uint8_t,256> types{};
            if(multibyte)memory.read(GuestAddress{mbc+CRT_MBC_TYPES_OFFSET+1},types);
            const auto lead=[&](unsigned value){return (types[value]&CRT_MBC_LEAD)!=0;};
            const auto byte=[&](std::uint64_t at){return crt_mbc_guest_byte(&memory,at);};
            if(set_scan){
                const auto text=arg(0),charset=arg(1);
                if(!charset)return invalid(22);
                const bool stop_on_member=name.starts_with("_mbspbrk") || name.starts_with("_mbscspn");
                const bool pointer=name.starts_with("_mbspbrk") || name.starts_with("_mbsspnp");
                std::set<unsigned> members;
                bool match_any=false;
                for(auto at=charset;const auto first=byte(at++);){
                    if(!lead(first)){members.insert(first);continue;}
                    const auto second=byte(at++);
                    if(!second){match_any=true;break;}
                    members.insert((first<<8)|second);
                }
                auto at=text;
                while(const auto first=byte(at)){
                    const auto width=lead(first)?2U:1U;
                    const auto value=width==1?first:(first<<8)|byte(at+1);
                    if((match_any || members.contains(value))==stop_on_member)
                        return returned(pointer?at:at-text);
                    if(width==2 && !(value&255U)){++at;break;}
                    at+=width;
                }
                return returned(pointer?0:at-text);
            }
            const bool reverse=name.starts_with("_mbsrchr");
            const auto target=static_cast<std::uint32_t>(arg(1));std::uint64_t match=0;
            const auto sought=multibyte?target:target&255U;
            for(auto at=arg(0);;){
                auto character=byte(at);unsigned count=1;
                if(character && lead(character)){
                    const auto next=byte(at+1);
                    if(!next)return returned(reverse?(match?match:at+1):0);
                    character=(character<<8)|next;count=2;
                }
                if(character==sought){match=at;if(!reverse)return returned(match);}
                if(!character)return returned(match);
                at+=count;
            }
        }
        throw HostCallFault("未知 CRT locale 作業");
    }
    if(msvcp_c_family(service.family) && name=="_Mbrtowc"){
        // STL 的 _Mbrtowc(pwc, s, n, mbstate_t*, const _Cvtvec*)：依 _Cvtvec 的 code page 轉一個字元，回傳位元組數，
        // 空字元回 0、不完整回 -2（前綴存入 mbstate_t）、無效回 -1 並設 EILSEQ；C locale 直接把位元組零延伸。
        const auto returned=[&](std::int32_t value){arg.return_to(state,static_cast<std::uint32_t>(value));return std::optional<std::uint32_t>{};};
        const auto output=arg(0),state_pointer=arg(3),vector=arg(4);auto source=arg(1);auto capacity=arg(2);
        if(!capacity)return returned(0);
        const bool compact=service.family!="msvcp140.dll";
        const unsigned state_size=compact?4U:8U;
        const auto reset=[&]{if(state_pointer)memory.fill(GuestAddress{state_pointer},0,state_size);};
        if(!source){reset();return returned(0);}
        std::uint32_t page=0;bool classic=true;
        if(vector){
            // msvcp140：｛碼頁, 最大位元組數, 是否 C locale, …｝；VC8～VC10：｛LCID, 碼頁｝，LCID 0 即 C locale。
            if(msvcp_legacy_vectors(service.family)){page=static_cast<std::uint32_t>(memory.load(GuestAddress{vector+4},32));classic=!page;}
            else {page=static_cast<std::uint32_t>(memory.load(GuestAddress{vector},32));classic=memory.load(GuestAddress{vector+8},32)!=0;}
        }
        else {const auto& category=current_crt_locale(state,memory).categories[2];page=category.codepage;classic=!page;}
        if(classic){
            const auto byte=static_cast<std::uint8_t>(memory.load(GuestAddress{source},8));
            if(output)memory.store(GuestAddress{output},16,byte);
            if(compact)reset();
            return returned(byte?1:0);
        }
        crt_multibyte::State conversion{};
        unsigned prefix=0;
        if(state_pointer){
            memory.read(GuestAddress{state_pointer},std::span(conversion).first(state_size));
            if(compact){
                for(unsigned i=0;i<state_size;++i)if(conversion[i])prefix=i+1;
                if(prefix){conversion[6]=static_cast<std::uint8_t>(prefix);conversion[7]=0x6d;}
            }
        }
        std::array<std::uint8_t,8> input{};crt_multibyte::Result result;auto trial=conversion;
        const auto count=std::min<std::uint64_t>(capacity,6);
        for(std::uint64_t i=0;i<count;++i){input[static_cast<std::size_t>(i)]=static_cast<std::uint8_t>(memory.load(GuestAddress{source+i},8));
            trial=conversion;result=crt_multibyte::decode(trial,std::span(input).first(static_cast<std::size_t>(i+1)),page);
            if(result.status!=CrtDecodedCharacter::Status::Partial)break;}
        if(result.status==CrtDecodedCharacter::Status::Partial && (!compact || trial[6]<=state_size)){
            if(state_pointer)memory.write(GuestAddress{state_pointer},std::span(trial).first(state_size));
            return returned(-2);
        }
        reset();
        if(result.status!=CrtDecodedCharacter::Status::Complete || result.character>65535){memory.store(GuestAddress{runtime_.errno_cell},32,42);return returned(-1);}
        if(output)memory.store(GuestAddress{output},16,result.character);return returned(result.character?static_cast<std::int32_t>(prefix+result.consumed):0);
    }
    if(msvcp_c_family(service.family) && (name=="_Wcscoll" || name=="_Wcsxfrm")){
        // collate<wchar_t> 的 do_compare／do_transform：_Wcscoll(s1,e1,s2,e2,const _Collvec*)、_Wcsxfrm(d,de,s,se,const _Collvec*)，
        // 長度以 wchar_t 計。_LocaleName 為空（C locale）時逐碼元比較、短者為小，轉換即原樣複製；否則與 CompareStringEx
        // （SORT_STRINGSORT）／LCMapStringEx（LCMAP_SORTKEY）共用排序規則，排序鍵每個 byte 放大為一個 wchar_t。
        // 失敗時 _Wcscoll 設 errno EINVAL 並回 _NLSCMPERROR；_Wcsxfrm 回 INT_MAX，與 MSVC 相同。
        const bool mapping=name=="_Wcsxfrm";
        const auto returned=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
        const auto invalid=[&](unsigned error){if(!mapping)memory.store(GuestAddress{runtime_.errno_cell},32,error);return returned(INT32_MAX);};
        try{
            if(arg(1)<arg(0) || arg(3)<arg(2) || ((arg(1)-arg(0))&1U) || ((arg(3)-arg(2))&1U))return invalid(22);
            const auto first_size=(arg(1)-arg(0))/2,second_size=(arg(3)-arg(2))/2;
            if(first_size>INT32_MAX || second_size>INT32_MAX)return invalid(22);
            const auto collation=msvcp_collation(memory,arg(4),service.family,x86_,arg(4)?nullptr:&current_crt_locale(state,memory).categories[1]);
            const auto right=counted_string(memory,arg(2),static_cast<std::int32_t>(second_size),false);
            if(collation.classic){
                if(mapping){
                    if(second_size<=first_size)for(std::size_t i=0;i<right.size();++i)memory.store(GuestAddress{arg(0)+i*2},16,right[i]);
                    return returned(second_size);
                }
                const auto left=counted_string(memory,arg(0),static_cast<std::int32_t>(first_size),false);
                const auto shared=std::min(left.size(),right.size());
                for(std::size_t i=0;i<shared;++i)if(left[i]!=right[i])return returned(left[i]<right[i]?UINT32_MAX:1);
                return returned(left.size()==right.size()?0:left.size()<right.size()?UINT32_MAX:1);
            }
            const auto& locale=collation.locale;
            if(!locale)return invalid(22);
            // UCRT 的 NLS 包裝先截到第一個 NUL（CompareString／LCMapString 會比到 NUL 之後）；任一側為空時只比長度。
            const auto until_null=[](std::u16string text){if(const auto end=text.find(u'\0');end!=text.npos)text.resize(end);return text;};
            const auto source=until_null(right);
            if(!mapping){
                const auto left=until_null(counted_string(memory,arg(0),static_cast<std::int32_t>(first_size),false));
                if(left.empty() || source.empty())return returned(left.size()==source.size()?0:left.size()<source.size()?UINT32_MAX:1);
                const auto order=collate_strings(left,source,*locale,0x1000U);if(!order)return invalid(22);
                return returned(static_cast<std::uint32_t>(*order));
            }
            const auto bytes=collation_key(source,*locale,0);if(!bytes)return returned(INT32_MAX);
            if(bytes->size()<=first_size)for(std::size_t i=0;i<bytes->size();++i)memory.store(GuestAddress{arg(0)+i*2},16,(*bytes)[i]);
            return returned(bytes->size());
        }catch(const MemoryFault&){return invalid(22);}catch(const std::bad_alloc&){return invalid(12);}
        catch(const std::runtime_error&){return invalid(22);}
    }
    if(msvcp_c_family(service.family) && (name=="_Strcoll" || name=="_Strxfrm")){
        const bool mapping=name=="_Strxfrm";
        const auto returned=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
        const auto invalid=[&](unsigned error){if(!mapping)memory.store(GuestAddress{runtime_.errno_cell},32,error);return returned(mapping?(x86_?UINT32_MAX:UINT64_MAX):INT32_MAX);};
        try{
            if(arg(1)<arg(0) || arg(3)<arg(2))return invalid(22);
            const auto first_size=arg(1)-arg(0),second_size=arg(3)-arg(2);
            if(first_size>INT32_MAX || second_size>INT32_MAX)return invalid(22);
            const auto collation=msvcp_collation(memory,arg(4),service.family,x86_,arg(4)?nullptr:&current_crt_locale(state,memory).categories[1]);const auto page=collation.page;
            if(collation.classic && (!mapping || !page)){
                if(second_size)memory.check(GuestAddress{arg(2)},second_size,Access::Read);
                std::vector<std::uint8_t> right(static_cast<std::size_t>(second_size));
                if(second_size)memory.read(GuestAddress{arg(2)},right);
                if(mapping){if(second_size<=first_size && second_size)memory.write(GuestAddress{arg(0)},right);return returned(second_size);}
                if(first_size)memory.check(GuestAddress{arg(0)},first_size,Access::Read);
                std::vector<std::uint8_t> left(static_cast<std::size_t>(first_size));
                if(first_size)memory.read(GuestAddress{arg(0)},left);
                const auto cmp=std::lexicographical_compare_three_way(left.begin(),left.end(),right.begin(),right.end());
                return returned(cmp<0?UINT32_MAX:cmp>0?1:0);
            }
            const auto locale=collation.classic?numbered(0x400):collation.locale;
            if(!locale)return invalid(22);
            if(mapping && !second_size)return invalid(22);
            const auto encoding=page==0 || page==65001?std::string{"UTF-8"}:page==20127?std::string{"US-ASCII"}:"windows-"+std::to_string(page);
            const auto right=ansi_input(memory,arg(2),static_cast<std::int32_t>(second_size),false,encoding.c_str(),true,true,INT32_MAX);
            if(!mapping){
                const auto left=ansi_input(memory,arg(0),static_cast<std::int32_t>(first_size),false,encoding.c_str(),true,true,INT32_MAX);
                const auto order=collate_strings(left,right,*locale,0x1000U);if(!order)return invalid(22);
                return returned(static_cast<std::uint32_t>(*order));
            }
            const auto bytes=collation_key(right,*locale,0);if(!bytes)return invalid(22);
            // MSVC _Strxfrm 的區間 ABI 回報排序鍵大小（含排序鍵終止 byte）。
            if(bytes->size()<=first_size && !bytes->empty())memory.write(GuestAddress{arg(0)},*bytes);
            return returned(bytes->size());
        }catch(const MemoryFault&){return invalid(22);}catch(const std::bad_alloc&){return invalid(12);}
        catch(const std::runtime_error&){return invalid(22);}
    }
    if(name=="RtlUTF8ToUnicodeN" || name=="RtlUnicodeToUTF8N"){
        const bool wide=name=="RtlUTF8ToUnicodeN";
        const auto capacity=static_cast<std::uint32_t>(arg(1)),count=static_cast<std::uint32_t>(arg(4));
        if(!arg(0) && !arg(2))return finish(0xc000000dU);
        if(!arg(3))return finish(0xc00000f2U);
        if(!wide && count%2)return finish(0xc00000f3U);
        if(count>INT32_MAX)return finish(0xc000000dU);
        try{
            if(arg(2))memory.check(GuestAddress{arg(2)},4,Access::Write);
            memory.check(GuestAddress{arg(3)},count,Access::Read);
            std::string bytes;std::u16string units;
            if(wide){bytes.resize(count);memory.read(GuestAddress{arg(3)},std::span(reinterpret_cast<std::uint8_t*>(bytes.data()),bytes.size()));}
            else units=read_utf16_counted(memory,GuestAddress{arg(3)},count/2);
            int32_t required=0,replaced=0;UErrorCode error=U_ZERO_ERROR;
            if(wide)u_strFromUTF8WithSub(nullptr,0,&required,bytes.data(),static_cast<int32_t>(bytes.size()),0xfffd,&replaced,&error);
            else u_strToUTF8WithSub(nullptr,0,&required,units.data(),static_cast<int32_t>(units.size()),0xfffd,&replaced,&error);
            if(U_FAILURE(error) && error!=U_BUFFER_OVERFLOW_ERROR)return finish(0xc000000dU);
            error=U_ZERO_ERROR;
            if(wide){units.resize(static_cast<std::size_t>(required));u_strFromUTF8WithSub(units.data(),required,nullptr,bytes.data(),static_cast<int32_t>(bytes.size()),0xfffd,&replaced,&error);}
            else {bytes.resize(static_cast<std::size_t>(required));u_strToUTF8WithSub(bytes.data(),required,nullptr,units.data(),static_cast<int32_t>(units.size()),0xfffd,&replaced,&error);}
            if(U_FAILURE(error))return finish(0xc000000dU);
            const auto total=wide?units.size()*2:bytes.size();auto written=total;
            if(arg(0)){
                written=std::min<std::size_t>(capacity,total);
                // 截斷僅保留完整 code point，不留下半個 surrogate 或 UTF-8 序列。
                if(wide){written&=~std::size_t{1};if(written && written<total && units[written/2-1]>=0xd800 && units[written/2-1]<=0xdbff)written-=2;}
                else while(written && written<total && (static_cast<unsigned char>(bytes[written])&0xc0U)==0x80U)--written;
                memory.check(GuestAddress{arg(0)},written,Access::Write);
                if(wide)for(std::size_t i=0;i<written/2;++i)memory.store(GuestAddress{arg(0)+i*2},16,units[i]);
                else memory.write(GuestAddress{arg(0)},std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()),written));
            }
            if(arg(2))memory.store(GuestAddress{arg(2)},32,written);
            return finish(written<total?0xc0000023U:replaced?0x107U:0);
        }catch(const MemoryFault&){return finish(0xc0000005U);}catch(const std::bad_alloc&){return finish(0xc0000017U);}
    }
    if(name=="NormalizeString" || name=="IsNormalizedString"){
        // NORM_FORM：NormalizationC＝1、D＝2、KC＝5、KD＝6，以 ICU 的 Unicode 正規化實作。長度 -1 表示 NUL 結尾（輸出一併計入 NUL）。
        // 緩衝區不足回負的估計長度並設 ERROR_INSUFFICIENT_BUFFER；無效的 UTF-16（孤立代理字元）為 ERROR_NO_UNICODE_TRANSLATION。
        const auto form=static_cast<std::uint32_t>(arg(0));const auto count=static_cast<std::int32_t>(arg(2));
        UErrorCode status=U_ZERO_ERROR;const UNormalizer2* normalizer=nullptr;
        switch(form){case 1:normalizer=unorm2_getNFCInstance(&status);break;case 2:normalizer=unorm2_getNFDInstance(&status);break;
            case 5:normalizer=unorm2_getNFKCInstance(&status);break;case 6:normalizer=unorm2_getNFKDInstance(&status);break;default:break;}
        if(!normalizer || U_FAILURE(status))return fail(87);
        if(!arg(1) || count<-1 || (name=="NormalizeString" && static_cast<std::int32_t>(arg(4))<0))return fail(87);
        try{
            auto source=counted_string(memory,arg(1),count,true);
            const bool terminal=!source.empty() && source.back()==0 && count==-1;if(terminal)source.pop_back();
            for(std::size_t i=0;i<source.size();++i){const auto c=source[i];
                if(c>=0xd800 && c<=0xdbff){if(i+1<source.size() && source[i+1]>=0xdc00 && source[i+1]<=0xdfff){++i;continue;}}
                else if(c<0xdc00 || c>0xdfff)continue;
                last_error_=1113;return finish(name=="NormalizeString"?static_cast<std::uint32_t>(-static_cast<std::int32_t>(i)-1):0U);
            }
            const auto* text=reinterpret_cast<const UChar*>(source.data());
            if(name=="IsNormalizedString"){
                const auto normalized=unorm2_isNormalized(normalizer,text,static_cast<std::int32_t>(source.size()),&status);
                if(U_FAILURE(status))return fail(1113);last_error_=0;return finish(normalized?1U:0U);
            }
            std::u16string result(source.size()*4+16,u'\0');
            auto length=unorm2_normalize(normalizer,text,static_cast<std::int32_t>(source.size()),reinterpret_cast<UChar*>(result.data()),static_cast<std::int32_t>(result.size()),&status);
            if(status==U_BUFFER_OVERFLOW_ERROR){status=U_ZERO_ERROR;result.resize(static_cast<std::size_t>(length));
                length=unorm2_normalize(normalizer,text,static_cast<std::int32_t>(source.size()),reinterpret_cast<UChar*>(result.data()),length,&status);}
            if(U_FAILURE(status))return fail(1113);
            result.resize(static_cast<std::size_t>(length));if(terminal)result.push_back(0);
            const auto capacity=static_cast<std::int32_t>(arg(4));const auto needed=static_cast<std::int32_t>(result.size());
            if(!capacity){last_error_=0;return finish(static_cast<std::uint32_t>(needed));}
            if(capacity<needed){last_error_=122;return finish(static_cast<std::uint32_t>(-needed));}
            memory.check(GuestAddress{arg(3)},result.size()*2,Access::Write);
            for(std::size_t i=0;i<result.size();++i)memory.store(GuestAddress{arg(3)+i*2},16,result[i]);
            last_error_=0;return finish(static_cast<std::uint32_t>(needed));
        }catch(const MemoryFault&){return fail(998);}catch(const std::bad_alloc&){return fail(14);}
    }
    if(name=="IdnToAscii" || name=="IdnToUnicode"){
        const auto flags=static_cast<std::uint32_t>(arg(0));
        const auto count=static_cast<std::int32_t>(arg(2)),capacity=static_cast<std::int32_t>(arg(4));
        if(flags&~3U)return fail(1004);
        if(!arg(1) || !count || count < -1 || capacity<0 || (capacity && !arg(3)) || arg(1)==arg(3))return fail(87);
        try{
            auto source=counted_string(memory,arg(1),count,true);
            const bool terminal=!source.empty() && source.back()==0;
            if(terminal)source.pop_back();
            if(source.empty() || source.find(char16_t{})!=source.npos)return fail(123);
            auto converted=idn_detail::convert(source,name=="IdnToAscii",flags,idn_detail::Profile::windows_idna2003);
            if(!converted)return fail(123);
            auto result=std::move(*converted);
            if(terminal)result.push_back(0);
            if(!capacity)return finish(static_cast<std::uint32_t>(result.size()));
            if(static_cast<std::size_t>(capacity)<result.size())return fail(122);
            memory.check(GuestAddress{arg(3)},result.size()*2,Access::Write);
            for(std::size_t i=0;i<result.size();++i)memory.store(GuestAddress{arg(3)+i*2},16,result[i]);
            return finish(static_cast<std::uint32_t>(result.size()));
        }catch(const MemoryFault&){return fail(998);}catch(const std::bad_alloc&){return fail(14);}
    }
    if(name=="VerLanguageNameA" || name=="VerLanguageNameW"){
        const bool wide=name.ends_with('W');const auto capacity=static_cast<std::uint32_t>(arg(2));
        if(!capacity)return finish(0);if(!arg(1))return fail(87);
        try{
            std::u16string value=u"Language Neutral";
            // 這個 API 接受 LANGID，不把 0 或未知識別碼替換為使用者預設 locale。
            const auto id=static_cast<std::uint32_t>(arg(0));
            if(id && id<=0xffffU)if(const auto locale=numbered(id))if(const auto info=locale_information(*locale,0x72,false))value=info->text;
            if(wide){value.resize(std::min<std::size_t>(value.size(),capacity-1));memory.write(GuestAddress{arg(1)},utf16_bytes(value));return finish(static_cast<std::uint32_t>(value.size()));}
            auto bytes=ansi_output(value,"UTF-8");bytes.resize(std::min<std::size_t>(bytes.size(),capacity-1));const auto count=bytes.size();bytes.push_back(0);memory.write(GuestAddress{arg(1)},bytes);return finish(static_cast<std::uint32_t>(count));
        }catch(const MemoryFault&){return fail(998);}catch(const std::bad_alloc&){return fail(14);}
    }
    if(name=="SetLocaleInfoA" || name=="SetLocaleInfoW"){
        // (Locale, LCType, lpLCData)：只寫入目前使用者的覆寫值，不改系統預設；A 版本可帶 LOCALE_USE_CP_ACP。
        const bool wide=name=="SetLocaleInfoW";const auto flags=static_cast<std::uint32_t>(arg(1)),type=flags&0xffffU;
        if(flags&~0x4000ffffU)return fail(1004);const auto* entry=locale_override(type);if(!entry)return fail(1004);
        if(!arg(2))return fail(87);const auto locale=numbered(static_cast<std::uint32_t>(arg(0)));const auto user=numbered(0x400);if(!locale || !user)return fail(87);
        try{
            const auto value=wide?read_utf16(memory,GuestAddress{arg(2)},256):ansi_input(memory,arg(2),-1,false,ansi_encoding(*locale,(flags&0x40000000U)!=0));
            if(value.size()>entry->limit)return fail(87);
            const auto digits=[](std::u16string_view text){return !text.empty() && std::all_of(text.begin(),text.end(),[](char16_t c){return c>=u'0' && c<=u'9';});};
            if(entry->number){
                if(!digits(value))return fail(87);unsigned number=0;for(const auto c:value)number=number*10+static_cast<unsigned>(c-u'0');
                if(number<entry->minimum || number>entry->maximum || (type==0x100a && number!=1 && number!=5 && number!=8 && number!=9))return fail(87);
            }else{
                if(value.empty() && type!=0x28 && type!=0x29)return fail(87);
                if(type==0x13 && value.size()!=10)return fail(87);
                // 數字分組：以分號分隔的一位數，例如 3;0 或 3;2;0。
                if(type==0x10 || type==0x18){for(std::size_t i=0;i<value.size();++i)if(i%2?value[i]!=u';':!(value[i]>=u'0' && value[i]<=u'9'))return fail(87);if(value.size()%2==0)return fail(87);}
            }
            std::vector<std::pair<std::u16string,std::u16string>> values{{entry->name,value}};
            const auto current=[&](std::uint32_t kind){if(auto text=user_locale_override(kind))return *text;const auto info=locale_information(*user,kind,false);return info?info->text:std::u16string{};};
            // 分隔符號與格式連動：sDate／sTime 改寫短日期與時間格式中的分隔符號；sShortDate／sTimeFormat 更新對應的分隔符號；iTime 切換 12／24 小時制。
            if(type==0x1d)values.emplace_back(u"sShortDate",replace_separator(current(0x1f),current(0x1d),value));
            else if(type==0x1e)values.emplace_back(u"sTimeFormat",replace_separator(current(0x1003),current(0x1e),value));
            else if(type==0x1f){if(const auto separator=format_separator(value,u"dMyg");!separator.empty() && separator.size()<=3)values.emplace_back(u"sDate",separator);}
            else if(type==0x1003){if(const auto separator=format_separator(value,u"hHmst");!separator.empty() && separator.size()<=3)values.emplace_back(u"sTime",separator);
                bool quoted=false,hours24=false;for(const auto c:value){if(c==u'\'')quoted=!quoted;else if(!quoted && c==u'H')hours24=true;}values.emplace_back(u"iTime",hours24?u"1":u"0");}
            else if(type==0x23){auto format=current(0x1003);bool quoted=false;for(auto& c:format){if(c==u'\'')quoted=!quoted;else if(!quoted && (c==u'h' || c==u'H'))c=value==u"1"?u'H':u'h';}values.emplace_back(u"sTimeFormat",format);}
            if(const auto error=set_user_locale_overrides(values,memory))return fail(error);
            return finish(1);
        }catch(const MemoryFault&){return fail(998);}
    }
    if(name=="GetLocaleInfoA" || name=="GetLocaleInfoW" || name=="GetLocaleInfoEx"){
        const bool wide=name!="GetLocaleInfoA",extended=name=="GetLocaleInfoEx";
        const auto flags=static_cast<std::uint32_t>(arg(1)),type=flags&0xffffU;const auto capacity=static_cast<std::int32_t>(arg(3));
        if(capacity<0)return fail(87);if(capacity && !arg(2))return fail(122);
        if(flags&~0xf000ffffU)return fail(1004);
        const bool genitive=flags&0x10000000U;
        if(genitive && !((type>=0x38 && type<=0x4f) || type==0x100e || type==0x100f))return fail(1004);
        try{
            std::optional<Locale> locale;
            if(extended)locale=named(requested_locale_name(memory,arg(0)));
            else locale=numbered(nls_id());
            // 診斷（X64ARM_TRACE_LOCALE_INFO=1）：每種 LCTYPE 第一次查詢、找不到地區或不支援的查詢，以及 en-US／ja-JP 的結果。
            static const bool trace_info=std::getenv("X64ARM_TRACE_LOCALE_INFO")!=nullptr;
            const auto trace_name=[&]{return extended?utf16_to_utf8(requested_locale_name(memory,arg(0))):"lcid:"+std::to_string(static_cast<std::uint32_t>(arg(0)));};
            if(trace_info && !locale){static std::atomic<unsigned> n{0};if(n.fetch_add(1)<20)std::fprintf(stderr,"[locale_info] 找不到地區 %s type=%#x\n",trace_name().c_str(),type);}
            if(!locale)return fail(87);auto info=locale_information(*locale,type,genitive);
            if(trace_info){
                static std::mutex seen_lock;static std::set<std::string> seen;const auto who=trace_name();const bool watched=who=="en-US" || who=="en" || who=="ja-JP" || who=="ja" || who=="lcid:1033" || who=="lcid:1041";
                const std::lock_guard guard(seen_lock);
                if(seen.size()<300 && seen.insert((watched?who:std::string("*"))+":"+std::to_string(type)+(info?"":"!")).second)
                    std::fprintf(stderr,"[locale_info] %s type=%#x flags=%#x → %s\n",who.c_str(),type,flags,info?utf16_to_utf8(info->text).c_str():"（不支援）");
            }
            if(!info)return fail(1004);
            // 使用者預設地區（LOCALE_USER_DEFAULT、其 LCID、NULL 或其名稱）未指定 LOCALE_NOUSEROVERRIDE 時套用 SetLocaleInfo 的覆寫。
            const bool user_locale=!(flags&0x80000000U) && !genitive && (automation_nls || locale_user_request(extended,extended && arg(0)?requested_locale_name(memory,arg(0)):std::u16string{},static_cast<std::uint32_t>(arg(0))));
            if(user_locale)if(const auto text=nls_override(type)){
                info->text=*text;
                if(info->number){std::uint32_t number=0;bool valid=!text->empty();for(const auto c:*text){if(c<u'0' || c>u'9'){valid=false;break;}number=number*10+static_cast<std::uint32_t>(c-u'0');}if(valid)info->number=number;}
            }
            if(flags&0x20000000U){if(!info->number)return fail(1004);const unsigned required=wide?2:4;
                if(!capacity)return finish(required);if(static_cast<unsigned>(capacity)<required)return fail(122);
                memory.store(GuestAddress{arg(2)},32,*info->number);return finish(required);}
            const auto bytes=wide?utf16_bytes(info->text):ansi_output(info->text+u'\0',ansi_encoding(*locale,(flags&0x40000000U)!=0));
            const auto required=static_cast<std::uint32_t>(wide?bytes.size()/2:bytes.size());
            if(!capacity)return finish(required);if(static_cast<std::uint32_t>(capacity)<required)return fail(122);
            memory.write(GuestAddress{arg(2)},bytes);return finish(required);
        }catch(const MemoryFault&){return fail(998);}catch(const std::bad_alloc&){return fail(14);}catch(const std::runtime_error&){return fail(13);}
    }
    if(name=="FoldStringA" || name=="FoldStringW"){
        const auto flags=static_cast<std::uint32_t>(arg(0));const auto count=static_cast<std::int32_t>(arg(2)),capacity=static_cast<std::int32_t>(arg(4));const bool wide=name.ends_with('W');
        if(!arg(1) || !count || capacity<0 || (capacity && !arg(3)) || arg(1)==arg(3))return fail(87);
        if(!flags || flags&~0x20f0U || (flags&0x60U)==0x60U || ((flags&0x2000U) && (flags&0x60U)))return fail(1004);
        try{
            auto text=wide?counted_string(memory,arg(1),count,true):ansi_input(memory,arg(1),count,true,"UTF-8");
            if(flags&0x2000U)text=expand_ligatures(text);
            if(flags&0x10U)text=transform(std::move(text),flags&0x40U?u"NFKD":u"NFKC");
            else if(flags&0x20U)text=transform(std::move(text),u"NFC");
            else if(flags&0x40U)text=transform(std::move(text),u"NFD");
            // 數字摺疊可能把補充平面的一對 UTF-16 縮成一字元；容量仍須符合摺疊前的上限。
            const auto maximum=wide?text.size():ansi_output(text,"UTF-8").size();
            if(flags&0x80U)text=fold_digits(text);
            auto bytes=wide?std::vector<std::uint8_t>{}:ansi_output(text,"UTF-8");const auto actual=wide?text.size():bytes.size();const auto required=flags&0x80U?std::max(maximum,actual):actual;
            if(required>INT32_MAX)return fail(14);if(!capacity)return finish(static_cast<std::uint32_t>(required));
            if(static_cast<std::size_t>(capacity)<required)return fail(122);
            if(wide){bytes.resize(text.size()*2);for(std::size_t i=0;i<text.size();++i){bytes[i*2]=static_cast<std::uint8_t>(text[i]);bytes[i*2+1]=static_cast<std::uint8_t>(text[i]>>8);}}
            memory.write(GuestAddress{arg(3)},bytes);return finish(static_cast<std::uint32_t>(actual));
        }catch(const MemoryFault&){return fail(998);}catch(const std::bad_alloc&){return fail(14);}catch(const std::runtime_error&){return fail(13);}
    }
    if(name.starts_with("Var") && (name.ends_with("FromStr") || name.starts_with("VarBstrFrom"))){
        using namespace automation;const bool to_string=name.starts_with("VarBstrFrom");
        const auto [type,bytes]=scalar_type(to_string?name.substr(11):name.substr(3,name.size()-10));
        const auto flags=static_cast<std::uint32_t>(arg(2)),lcid=static_cast<std::uint32_t>(arg(1));
        const auto allowed=0x80000000U|(type==7?0x1cfU:type==11?0x10U:to_string?0U:3U);
        const auto calendars=flags&0x188U;
        const bool conflicting_date_flags=type==7 && ((flags&3U)==3U || (calendars && (calendars&(calendars-1))));
        if(!type || !arg(3) || (flags&~allowed) || conflicting_date_flags)return finish(invalid);
        const auto profile=automation_locale_profile(lcid,(flags&0x80000000U)!=0);
        if(!numbered(profile.lcid))return finish(invalid);
        const auto calendar_flags=static_cast<std::uint16_t>((flags&8U)|((flags&0x80U)?0x20U:0)|((flags&0x100U)?0x40U:0));
        try{
            Value value{};put(value,0,2,type);
            if(!to_string){
                if(!arg(0))return finish(mismatch);const auto text=read_utf16(memory,GuestAddress{arg(0)},32767);
                std::uint32_t status=0;
                if(type==7){const auto date=parse_date(text,profile,calendar_flags,flags&3U);if(!date)return finish(mismatch);put(value,8,8,std::bit_cast<std::uint64_t>(*date));}
                else if(const auto boolean=type==11?parse_bool(text,profile.lcid,flags&0x10U):std::optional<bool>{};boolean)put(value,8,2,*boolean?0xffff:0);
                else {const auto decimal=parse_number(text,profile,status);if(!decimal)return finish(status);Value source{};put(source,0,2,8);status=number_convert(source,*decimal,type,value);if(status)return finish(status);}
                // DECIMAL 的 wReserved 不帶 VARIANT 的 vt；其他型別只寫自身大小。
                if(type==14){put(value,0,2,0);memory.write(GuestAddress{arg(3)},std::span{value}.first(16));}
                else memory.write(GuestAddress{arg(3)},std::span{value}.subspan(8,bytes));
            }else{
                memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);
                if(type==14){if(!arg(0))return finish(invalid);memory.read(GuestAddress{arg(0)},std::span{value}.first(16));put(value,0,2,14);}
                else {auto raw=arg(0);if(!x86_ && (type==4 || type==5 || type==7)){raw=0;for(unsigned i=0;i<bytes;++i)raw|=std::uint64_t(state.xmm[0][i])<<(i*8);}put(value,8,bytes,raw);}
                std::optional<std::u16string> text;
                if(type==11)text=bool_string(get(value,8,2)!=0,profile.lcid,flags&0x10U);
                else if(type==7){const auto date=std::bit_cast<double>(get(value,8,8));if(!time_fields(date))return finish(overflow);text=format_date(date,profile,calendar_flags,flags&3U,flags&0x40U);}
                else text=format_number(number_string(value),profile);
                if(!text)return finish(invalid);auto data=utf16_bytes(*text);data.resize(data.size()-2);
                const auto output=allocate_bstr(memory,data.size(),data);if(!output)return finish(nomemory);memory.store(GuestAddress{arg(3)},x86_?32:64,output);
            }return finish(0);
        }catch(const std::invalid_argument&){return finish(mismatch);}catch(const std::range_error&){return finish(overflow);}catch(const std::bad_alloc&){return finish(nomemory);}
    }
    if(name=="KernelBaseGetGlobalData"){
        // kernelbase 內部全域資料的位址；本實作不在其中保存狀態，提供程序內固定、清零的區塊供 kernel32 內部呼叫端取用。
        if(!windows_locale_)windows_locale_=std::make_shared<WindowsLocaleState>();
        auto& block=windows_locale_->kernelbase_global_data;
        if(!block){const auto size=x86_?0x200U:0x400U;block=allocate_heap(memory,size);if(!block)return finish(0);memory.fill(GuestAddress{block},0,size);}
        arg.return_to(state,block);return std::nullopt;
    }
    if(locales().empty())return fail(50);
    if(name=="NlsValidateLocale"){
        // (LCID* lcid, ULONG flags)：解析 LOCALE_USER_DEFAULT／SYSTEM_DEFAULT 等預設值並寫回 *lcid，回傳該地區設定的常駐資料區塊；
        // 無效時回傳 NULL。LOCALE_NEUTRAL 與 LOCALE_CUSTOM_* 視為使用者預設；中性語言除非帶 LOCALE_ALLOW_NEUTRAL_NAMES（0x08000000）
        // 否則換成該語言的預設特定地區。區塊內容：DWORD LCID、DWORD 保留、以 NUL 結尾的 UTF-16 地區名稱（只供 kernel32 內部呼叫端使用）。
        if(!arg(0)){arg.return_to(state,0);return std::nullopt;}
        auto requested_id=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32));
        if(!requested_id || requested_id==0xc00 || requested_id==0x1000 || requested_id==0x1400)requested_id=0x400;
        auto locale=numbered(requested_id);
        if(locale && locale->neutral && !(static_cast<std::uint32_t>(arg(1))&0x08000000U))locale=specific(*locale);
        if(!locale){arg.return_to(state,0);return std::nullopt;}
        if(!windows_locale_)windows_locale_=std::make_shared<WindowsLocaleState>();
        auto& block=windows_locale_->nls_locale_blocks[locale->id];
        if(!block){
            auto text=utf16_bytes(locale->name);std::vector<std::uint8_t> data(8);
            for(unsigned i=0;i<4;++i)data[i]=static_cast<std::uint8_t>(locale->id>>(8*i));data.insert(data.end(),text.begin(),text.end());
            block=allocate_heap(memory,data.size());if(!block){windows_locale_->nls_locale_blocks.erase(locale->id);last_error_=8;arg.return_to(state,0);return std::nullopt;}
            memory.write(GuestAddress{block},data);
        }
        memory.store(GuestAddress{arg(0)},32,locale->id);arg.return_to(state,block);return std::nullopt;
    }
    const auto requested=[&](){return requested_locale_name(memory,arg(0)==(x86_?UINT32_MAX:UINT64_MAX)?0:arg(0));};
    if(name.starts_with("GetCalendarInfo") || name.starts_with("EnumCalendarInfo") || name.starts_with("SetCalendarInfo") || name=="Internal_EnumCalendarInfo"){
        try{
            // Internal_EnumCalendarInfo(proc, lcid, calid, caltype, unicode, ex, exex, lParam)：前四個引數與 EnumCalendarInfoW 相同。
            const bool internal=name=="Internal_EnumCalendarInfo";
            const bool enumeration=internal || name.starts_with("Enum"),setting=name.starts_with("Set"),wide=internal?arg(4)!=0:!name.ends_with('A');
            const bool named_locale=name=="GetCalendarInfoEx" || name=="EnumCalendarInfoExEx";
            const unsigned locale_arg=enumeration?1:0,calendar_arg=enumeration?2:1;
            const unsigned type_arg=enumeration?(named_locale?4:3):(named_locale?3:2);
            const auto locale_name=[&](){return requested_locale_name(memory,arg(locale_arg));};
            const auto locale=named_locale?named(locale_name()):calendar_numbered(static_cast<std::uint32_t>(arg(locale_arg)));
            if(!locale || (named_locale && arg(enumeration?3:2)))return fail(87);
            const auto calendar=static_cast<std::uint32_t>(arg(calendar_arg)),flags=static_cast<std::uint32_t>(arg(type_arg)),type=flags&0xffffU;
            if((flags&~0xf000ffffU) || !type || type>0x3d || ((flags&0x10000000U) && (type<0x15 || type>0x2e)))return fail(1004);
            const auto* kind=calendar_kind(calendar);
            if(setting){
                if((flags&~0x40000000U)!=0x30U)return fail(1004);
                if(!kind || !arg(3))return fail(87);
                const auto value=wide?read_utf16(memory,GuestAddress{arg(3)}):ansi_input(memory,arg(3),-1,false,ansi_encoding(*locale,(flags&0x40000000U)!=0));
                const auto parsed=calendar_decimal(value);if(!parsed)return fail(87);
                // 透過既有登錄 API 保留交易、ACL、通知及非同步 I/O 契約。
                const auto path=utf16_bytes(u"Control Panel\\International\\Calendars\\TwoDigitYearMax");
                const auto field=utf16_bytes(utf8_to_utf16(std::to_string(calendar))),data=utf16_bytes(utf8_to_utf16(std::to_string(*parsed)));
                const auto storage=allocate_heap(memory,path.size()+field.size()+data.size());if(!storage)return fail(14);
                try{
                    const auto field_at=storage+path.size(),value_at=field_at+field.size();
                    memory.write(GuestAddress{storage},path);memory.write(GuestAddress{field_at},field);memory.write(GuestAddress{value_at},data);
                    start_callbacks(state,memory,{{resolve("advapi32.dll","RegSetKeyValueW").value,
                        {0x80000001U,storage,field_at,1,value_at,data.size()}}},Continuation::RegistryBooleanResult,storage);
                }catch(...){(void)free_heap(memory,storage,state);throw;}
                return std::nullopt;
            }
            const auto available=locale_calendars(*locale);
            if(calendar!=UINT32_MAX || !enumeration){
                if(!kind || (type!=0x30 && std::find(available.begin(),available.end(),calendar)==available.end()))return fail(87);
            }
            // 覆寫與 Reg* 共用客體使用者和 store；無效或無讀取權限的覆寫採系統預設值。
            const auto information=[&](const CalendarKind& selected)->std::optional<LocaleInfo>{
                auto result=calendar_information(*locale,selected,type,(flags&0x10000000U)!=0);
                if(!result || type!=0x30 || (flags&0x80000000U))return result;
                if(!registry_file_.empty() && !runtime_.network.external_io)throw HostCallFault("比較模式不允許持久登錄檔 I/O");
                RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
                if(transaction.error)return result;
                const auto path=registry_current_user_path(true)+u"\\control panel\\international\\calendars\\twodigityearmax";
                const auto found=runtime_.registry.keys.find(path);if(found==runtime_.registry.keys.end())return result;
                try{(void)registry_security_access(path,1);}catch(const SecurityDescriptorError&){return result;}
                const auto entry=found->second.find(utf8_to_utf16(std::to_string(selected.id)));if(entry==found->second.end())return result;
                const auto& data=entry->second.bytes;
                if(entry->second.type!=1 || data.size()<4 || data.size()>12 || data.size()%2 || data[data.size()-1] || data[data.size()-2])return result;
                std::u16string value;for(std::size_t i=0;i+2<data.size();i+=2)value.push_back(static_cast<char16_t>(data[i]|(unsigned(data[i+1])<<8)));
                if(const auto number=calendar_decimal(value))return locale_info_number(*number);
                return result;
            };
            const auto encoding=ansi_encoding(*locale,(flags&0x40000000U)!=0);
            if(enumeration){
                if(!arg(0))return fail(87);memory.check(GuestAddress{arg(0)},1,Access::Execute);
                std::vector<std::pair<std::vector<std::uint8_t>,std::vector<std::uint64_t>>> items;
                for(const auto id:calendar==UINT32_MAX?available:std::vector<std::uint32_t>{calendar}){
                    const auto info=information(*calendar_kind(id));if(!info)return fail(1004);
                    std::vector<std::uint64_t> extra;if(internal?(arg(5) || arg(6)):(name!="EnumCalendarInfoA" && name!="EnumCalendarInfoW"))extra.push_back(id);
                    if(named_locale){extra.push_back(0);extra.push_back(arg(5));}
                    else if(internal && arg(6)){extra.push_back(0);extra.push_back(arg(7));} // ExEx 回呼：(資訊, CALID, 保留 NULL, lParam)
                    items.emplace_back(wide?utf16_bytes(info->text):ansi_output(info->text+u'\0',encoding),std::move(extra));
                }
                return enumerate(arg(0),std::move(items),14);
            }
            const auto output=arg(type_arg+1),number=arg(type_arg+3);const auto capacity=static_cast<std::int32_t>(arg(type_arg+2));
            if(capacity<0)return fail(87);
            const bool numeric=flags&0x20000000U;
            if(numeric?(!number || output || capacity):number!=0)return fail(87);
            if(capacity && !output)return fail(122);
            const auto info=information(*kind);if(!info || (numeric && !info->number))return fail(1004);
            if(numeric){memory.store(GuestAddress{number},32,*info->number);return finish(wide?2:4);}
            const auto text=wide?utf16_bytes(info->text):ansi_output(info->text+u'\0',encoding);
            const auto required=static_cast<std::uint32_t>(wide?info->text.size()+1:text.size());
            if(!capacity)return finish(required);if(static_cast<std::uint32_t>(capacity)<required)return fail(122);
            memory.write(GuestAddress{output},text);return finish(required);
        }catch(const MemoryFault&){return fail(998);}catch(const std::bad_alloc&){return fail(14);}
        catch(const std::runtime_error&){return fail(13);}
    }
    if(name.starts_with("GetNumberFormat") || name.starts_with("GetCurrencyFormat")){
        const bool currency=name.starts_with("GetCurrency"),extended=name.ends_with("Ex"),wide=!name.ends_with('A');
        const auto locale=extended?named(requested()):numbered(nls_id());if(!locale)return fail(87);
        const auto capacity=static_cast<std::int32_t>(arg(5));const auto flags=static_cast<std::uint32_t>(arg(1));
        if(!arg(2) || capacity<0 || (capacity && (!arg(4) || arg(4)==arg(2))))return fail(87);
        if(flags&~0xc0000000U || (arg(3) && flags))return fail(1004);
        const auto encoding=ansi_encoding(*locale,(flags&0x40000000U)!=0);
        const auto read=[&](std::uint64_t address){return wide?read_utf16(memory,GuestAddress{address}):ansi_input(memory,address,-1,false,encoding);};
        const auto input=read(arg(2));std::string decimal;bool point=false,digit=false;
        for(std::size_t i=0;i<input.size();++i){const auto c=input[i];if(c>=u'0' && c<=u'9')digit=true;else if(c==u'.' && !point)point=true;else if(c!=u'-' || i)return fail(87);decimal+=static_cast<char>(c);}
        if(!digit)return fail(87);
        UErrorCode error=U_ZERO_ERROR;const auto id=icu_locale(*locale);NumberFormat format(unum_open(currency?UNUM_CURRENCY_ACCOUNTING:UNUM_DECIMAL,nullptr,0,id.c_str(),nullptr,&error),unum_close);if(U_FAILURE(error) || !format)return fail(87);
        unum_setAttribute(format.get(),UNUM_ROUNDING_MODE,UNUM_ROUND_HALFUP);
        std::u16string result;
        // 使用者預設地區有 SetLocaleInfo 覆寫（且未指定 LOCALE_NOUSEROVERRIDE）時，以地區值加覆寫組成 NUMBERFMT／CURRENCYFMT，走明確格式流程。
        struct NumberParameters {unsigned digits{},zero{},grouping{},negative{},positive{};std::u16string separator,thousands,symbol,sign;};std::optional<NumberParameters> overridden;
        if(!arg(3) && !(flags&0x80000000U) && (automation_nls || locale_user_request(extended,extended?requested():std::u16string{},static_cast<std::uint32_t>(arg(0))))){
            const std::array<std::uint32_t,9> types=currency?std::array<std::uint32_t,9>{0x19,0x12,0x18,0x16,0x17,0x1c,0x1b,0x14,0x51}:std::array<std::uint32_t,9>{0x11,0x12,0x10,0x0e,0x0f,0x1010,0x51,0x51,0x51};
            if(std::any_of(types.begin(),types.end(),[&](std::uint32_t type){return nls_override(type).has_value();})){
                const auto text=[&](std::uint32_t type){if(auto value=nls_override(type))return *value;const auto info=locale_information(*locale,type,false);return info?info->text:std::u16string{};};
                const auto number=[&](std::uint32_t type){unsigned value=0;for(const auto c:text(type)){if(c<u'0' || c>u'9')break;value=value*10+static_cast<unsigned>(c-u'0');}return value;};
                // LOCALE_SGROUPING「3;2;0」→ 32、「3;0」→ 3、「3」→ 30（最後不是 0 時不再重複）。
                const auto grouping=[&](std::uint32_t type){std::string digits;const auto value=text(type);for(const auto c:value)if(c>=u'0' && c<=u'9')digits.push_back(static_cast<char>(c));
                    if(digits.empty())return 0U;if(value.size()>=2 && value.ends_with(u";0"))digits.pop_back();else digits.push_back('0');if(digits.empty())return 0U;return static_cast<unsigned>(std::stoul(digits));};
                NumberParameters value;
                if(currency){value.digits=number(0x19);value.zero=number(0x12);value.grouping=grouping(0x18);value.separator=text(0x16);value.thousands=text(0x17);value.negative=number(0x1c);value.positive=number(0x1b);value.symbol=text(0x14);}
                else{value.digits=number(0x11);value.zero=number(0x12);value.grouping=grouping(0x10);value.separator=text(0x0e);value.thousands=text(0x0f);value.negative=number(0x1010);}
                value.sign=text(0x51);if(value.digits>9 || value.zero>1 || value.negative>(currency?15U:4U) || value.positive>3)return fail(87);
                overridden=std::move(value);
            }
        }
        if(!arg(3) && !overridden){
            if(!currency){unum_setAttribute(format.get(),UNUM_MIN_FRACTION_DIGITS,2);unum_setAttribute(format.get(),UNUM_MAX_FRACTION_DIGITS,2);}
            result=number_text(format.get(),decimal);
        }else if(overridden){
            const auto& value=*overridden;auto sign=value.sign.empty()?number_symbol(format.get(),UNUM_MINUS_SIGN_SYMBOL):value.sign;const bool minus=decimal.front()=='-';if(minus)decimal.erase(0,1);
            error=U_ZERO_ERROR;NumberFormat magnitude(unum_open(UNUM_DECIMAL,nullptr,0,"en_US_POSIX",nullptr,&error),unum_close);if(U_FAILURE(error) || !magnitude)return fail(87);
            unum_setAttribute(magnitude.get(),UNUM_GROUPING_USED,0);unum_setAttribute(magnitude.get(),UNUM_MIN_FRACTION_DIGITS,static_cast<std::int32_t>(value.digits));unum_setAttribute(magnitude.get(),UNUM_MAX_FRACTION_DIGITS,static_cast<std::int32_t>(value.digits));
            unum_setAttribute(magnitude.get(),UNUM_ROUNDING_MODE,UNUM_ROUND_HALFUP);
            const auto formatted=number_text(magnitude.get(),decimal);const auto dot=formatted.find(u'.');auto integral=formatted.substr(0,dot);
            if(!value.zero && integral==u"0" && value.digits)integral.clear();result=group_number(integral,value.grouping,value.thousands);if(dot!=formatted.npos)result+=value.separator+formatted.substr(dot+1);
            static constexpr std::array<std::u16string_view,5> numbers{u"(n)",u"-n",u"- n",u"n-",u"n -"};
            static constexpr std::array<std::u16string_view,4> positives{u"$n",u"n$",u"$ n",u"n $"};
            static constexpr std::array<std::u16string_view,16> negatives{u"($n)",u"-$n",u"$-n",u"$n-",u"(n$)",u"-n$",u"n-$",u"n$-",u"-n $",u"-$ n",u"n $-",u"$ n-",u"$ -n",u"n- $",u"($ n)",u"(n $)"};
            result=decorate_number(currency?(minus?negatives[value.negative]:positives[value.positive]):minus?numbers[value.negative]:u"n",result,value.symbol,sign);
        }else{
            const unsigned pointer=x86_?12U:16U,unit=x86_?4U:8U,order=pointer+unit*2;const auto base=arg(3);
            memory.check(GuestAddress{base},currency?(x86_?32U:48U):(x86_?24U:40U),Access::Read);
            const auto load=[&](unsigned at){return static_cast<unsigned>(memory.load(GuestAddress{base+at},32));};
            const auto digits=load(0),zero=load(4),grouping=load(8),negative=load(order),positive=currency?load(order+4):0;
            if(digits>9 || zero>1 || negative>(currency?15U:4U) || positive>3)return fail(87);
            const auto groups=std::to_string(grouping);if(grouping && groups.find('0')!=std::string::npos && groups.find('0')!=groups.size()-1)return fail(87);
            const auto decimal_ptr=memory.load(GuestAddress{base+pointer},static_cast<std::uint8_t>(unit*8)),thousands_ptr=memory.load(GuestAddress{base+pointer+unit},static_cast<std::uint8_t>(unit*8));
            if(!decimal_ptr || !thousands_ptr)return fail(87);const auto separator=read(decimal_ptr),thousands=read(thousands_ptr);
            std::u16string symbol;if(currency){const auto address=memory.load(GuestAddress{base+order+8},static_cast<std::uint8_t>(unit*8));if(!address)return fail(87);symbol=read(address);}
            if(separator.size()>4 || thousands.size()>4 || symbol.size()>13 || (digits && separator.empty()))return fail(87);
            const auto invalid_separator=[](std::u16string_view value){return std::any_of(value.begin(),value.end(),[](char16_t c){return c>=u'0' && c<=u'9';});};
            if(invalid_separator(separator) || invalid_separator(thousands))return fail(87);
            const auto sign=number_symbol(format.get(),UNUM_MINUS_SIGN_SYMBOL);const bool minus=decimal.front()=='-';if(minus)decimal.erase(0,1);
            error=U_ZERO_ERROR;NumberFormat magnitude(unum_open(UNUM_DECIMAL,nullptr,0,"en_US_POSIX",nullptr,&error),unum_close);if(U_FAILURE(error) || !magnitude)return fail(87);
            unum_setAttribute(magnitude.get(),UNUM_GROUPING_USED,0);unum_setAttribute(magnitude.get(),UNUM_MIN_FRACTION_DIGITS,static_cast<std::int32_t>(digits));unum_setAttribute(magnitude.get(),UNUM_MAX_FRACTION_DIGITS,static_cast<std::int32_t>(digits));unum_setAttribute(magnitude.get(),UNUM_ROUNDING_MODE,UNUM_ROUND_HALFUP);
            const auto formatted=number_text(magnitude.get(),decimal);const auto dot=formatted.find(u'.');auto integral=formatted.substr(0,dot);
            if(!zero && integral==u"0" && digits)integral.clear();result=group_number(integral,grouping,thousands);if(dot!=formatted.npos)result+=separator+formatted.substr(dot+1);
            static constexpr std::array<std::u16string_view,5> numbers{u"(n)",u"-n",u"- n",u"n-",u"n -"};
            static constexpr std::array<std::u16string_view,4> positives{u"$n",u"n$",u"$ n",u"n $"};
            static constexpr std::array<std::u16string_view,16> negatives{u"($n)",u"-$n",u"$-n",u"$n-",u"(n$)",u"-n$",u"n-$",u"n$-",u"-n $",u"-$ n",u"n $-",u"$ n-",u"$ -n",u"n- $",u"($ n)",u"(n $)"};
            result=decorate_number(currency?(minus?negatives[negative]:positives[positive]):minus?numbers[negative]:u"n",result,symbol,sign);
        }
        const auto bytes=wide?utf16_bytes(result):ansi_output(result+u'\0',encoding);
        const auto required=static_cast<std::uint32_t>(wide?result.size()+1:bytes.size());
        if(!capacity)return finish(required);
        if(static_cast<std::uint32_t>(capacity)<required)return fail(122);
        memory.write(GuestAddress{arg(4)},bytes);return finish(required);
    }
    if(name=="GetDateFormatA" || name=="GetDateFormatW" || name=="GetDateFormatEx" || name=="GetTimeFormatA" || name=="GetTimeFormatW" || name=="GetTimeFormatEx"){
        const bool date=name.starts_with("GetDate"),extended=name.ends_with("Ex"),wide=!name.ends_with('A');
        auto locale=extended?named(requested()):numbered(nls_id());if(!locale)return fail(87);
        if(date && extended && arg(6))return fail(87);
        const auto flags=static_cast<std::uint32_t>(arg(1)),options=flags&0xffU;const auto capacity=static_cast<std::int32_t>(arg(5));
        const auto encoding=ansi_encoding(*locale,(flags&0x40000000U)!=0);
        const auto input_pattern=[&]{return wide?read_utf16(memory,GuestAddress{arg(3)}):ansi_input(memory,arg(3),-1,false,encoding);};
        if(capacity<0 || (capacity && !arg(4)))return fail(87);
        if(flags&~(date?0xc00000ffU:0xc000000fU))return fail(1004);
        if(date){const auto style=options&0x8bU;if(std::popcount(style)>1 || std::popcount(options&0x70U)>1 || (arg(3) && options))return fail(1004);
            if(options&~0x8bU)return fail(50); // alternate calendar／layout markers 留待同家族擴充。
        }
        UDate stamp=static_cast<double>(runtime_.system_filetime()/10000)-11644473600000.0;
        UErrorCode error=U_ZERO_ERROR;
        if(arg(2)){
            memory.check(GuestAddress{arg(2)},16,Access::Read);std::array<int,8> fields{};for(unsigned i=0;i<8;++i)fields[i]=static_cast<int>(memory.load(GuestAddress{arg(2)+i*2},16));
            if(date){if(fields[0]<1601)return fail(87);fields[4]=fields[5]=fields[6]=fields[7]=0;}
            else{fields[0]=2000;fields[1]=1;fields[3]=1;fields[7]=0;}
            std::unique_ptr<UCalendar,decltype(&ucal_close)> calendar(ucal_open(u"UTC",3,"en_US@calendar=gregorian",UCAL_GREGORIAN,&error),ucal_close);
            if(U_FAILURE(error) || !calendar)return fail(8);ucal_setAttribute(calendar.get(),UCAL_LENIENT,0);ucal_clear(calendar.get());
            ucal_setDateTime(calendar.get(),fields[0],fields[1]-1,fields[3],fields[4],fields[5],fields[6],&error);stamp=ucal_getMillis(calendar.get(),&error);if(U_FAILURE(error))return fail(87);
        }
        const auto id=icu_locale(*locale);DateFormat format(udat_open(date?UDAT_NONE:UDAT_MEDIUM,date?(options&2U?UDAT_FULL:UDAT_SHORT):UDAT_NONE,id.c_str(),u"UTC",3,nullptr,0,&error),udat_close);
        if(U_FAILURE(error) || !format)return fail(87);
        std::u16string pattern;
        if(date){
            if(arg(3))pattern=windows_date_pattern(input_pattern());
            else if(options&(8U|0x80U)){
                std::unique_ptr<UDateTimePatternGenerator,decltype(&udatpg_close)> generator(udatpg_open(id.c_str(),&error),udatpg_close);if(U_FAILURE(error) || !generator)return fail(87);
                const auto skeleton=options&8U?u"yMMMM":u"MMMMd";const auto size=udatpg_getBestPattern(generator.get(),skeleton,5,nullptr,0,&error);error=U_ZERO_ERROR;
                pattern.resize(static_cast<std::size_t>(size));udatpg_getBestPattern(generator.get(),skeleton,5,pattern.data(),size,&error);if(U_FAILURE(error))return fail(87);
            }
        }else{
            std::u16string marker;DateFormat ampm(udat_open(UDAT_PATTERN,UDAT_PATTERN,id.c_str(),u"UTC",3,u"a",1,&error),udat_close);if(U_FAILURE(error) || !ampm)return fail(87);marker=date_text(ampm.get(),stamp);
            pattern=time_pattern(arg(3)?input_pattern():date_pattern(format.get()),options,arg(3)!=0,marker);
        }
        // 使用者預設地區的格式覆寫（sShortDate／sLongDate／sYearMonth／sTimeFormat），未指定 LOCALE_NOUSEROVERRIDE 時視同呼叫端提供的格式。
        bool user_pattern=false;
        if(!arg(3) && !(flags&0x80000000U) && (automation_nls || locale_user_request(extended,extended?requested():std::u16string{},static_cast<std::uint32_t>(arg(0))))){
            const std::uint32_t type=date?(options&2U?0x20U:options&8U?0x1006U:options&0x80U?0U:0x1fU):0x1003U;
            if(type)if(const auto text=nls_override(type)){
                if(date)pattern=windows_date_pattern(*text);
                else{UErrorCode marker_error=U_ZERO_ERROR;DateFormat ampm(udat_open(UDAT_PATTERN,UDAT_PATTERN,id.c_str(),u"UTC",3,u"a",1,&marker_error),udat_close);if(U_FAILURE(marker_error) || !ampm)return fail(87);
                    pattern=time_pattern(*text,options,true,date_text(ampm.get(),stamp));}
                user_pattern=true;
            }
        }
        if(date && !arg(3) && !user_pattern){
            if(pattern.empty())pattern=date_pattern(format.get());
            auto tokens=date_tokens(pattern);month_pattern_context(tokens);pattern=render_pattern(tokens);
        }
        if(arg(3) || user_pattern || !pattern.empty())udat_applyPattern(format.get(),false,pattern.data(),static_cast<std::int32_t>(pattern.size()));
        const auto value=date_text(format.get(),stamp);
        // A／W 共用日期與旗標語義，只在邊界依語系字碼頁轉換並計算實際緩衝區長度。
        const auto bytes=wide?utf16_bytes(value):ansi_output(value+u'\0',encoding);
        const auto required=static_cast<std::uint32_t>(wide?value.size()+1:bytes.size());
        if(!capacity)return finish(required);if(static_cast<std::uint32_t>(capacity)<required)return fail(122);memory.write(GuestAddress{arg(4)},bytes);return finish(required);
    }
    if(name=="GetStringTypeW" || name=="GetStringTypeExW" || name=="GetStringTypeA" || name=="GetStringTypeExA"){
        const unsigned offset=name=="GetStringTypeW"?0U:1U,type=static_cast<unsigned>(arg(offset));
        const auto source=arg(offset+1),output=arg(offset+3);const auto length=static_cast<std::int32_t>(arg(offset+2));
        if((type!=1 && type!=2 && type!=4) || !source || !output || source==output || length< -1)return fail(87);
        std::u16string text;
        if(name.ends_with('A')){
            const auto locale=numbered(static_cast<std::uint32_t>(arg(0)));
            if(!locale)return fail(87);
            if(length)text=ansi_input(memory,source,length,true,ansi_encoding(*locale));
        }else if(length)text=counted_string(memory,source,length,true);
        if(text.empty())return finish(1);
        memory.check(GuestAddress{output},text.size()*2,Access::Write);
        for(std::size_t i=0;i<text.size();++i)memory.store(GuestAddress{output+i*2},16,character_type(text[i],type));return finish(1);
    }
    if(name=="ConvertDefaultLocale"){
        const auto id=static_cast<std::uint32_t>(arg(0));
        if(id==0x400 || id==0x800 || id==0)return finish(0x409);
        const auto locale=numbered(id);if(!locale || !locale->neutral)return finish(id);
        const auto converted=specific(*locale);return finish(converted?converted->id:id);
    }
    if(name=="CompareStringOrdinal"){
        if(!arg(0) || !arg(2) || arg(4)>1)return fail(87);
        auto left=counted_string(memory,arg(0),static_cast<std::int32_t>(arg(1)),false),right=counted_string(memory,arg(2),static_cast<std::int32_t>(arg(3)),false);
        if(arg(4)){for(auto& c:left)c=static_cast<char16_t>(u_toupper(c));for(auto& c:right)c=static_cast<char16_t>(u_toupper(c));}
        const auto result=left.compare(right);return finish(result<0?1:result>0?3:2);
    }
    if(name=="CompareStringW" || name=="CompareStringA" || name=="CompareStringEx" || name=="LCMapStringA" || name=="LCMapStringW" || name=="LCMapStringEx"){
        const bool extended=name.ends_with("Ex"),mapping=name.starts_with("LCMap");
        const auto locale=extended?named(requested()):numbered(static_cast<std::uint32_t>(arg(0)));
        if(!locale)return fail(87);if(extended && (arg(7) || arg(8)))return fail(87);if(extended && arg(6) && !version_matches(*locale,arg(6)))return fail(87);
        const bool ansi=name.ends_with('A');const auto raw_flags=static_cast<std::uint32_t>(arg(1));const auto flags=ansi?raw_flags&~0x40000000U:raw_flags;
        const auto input=[&](std::uint64_t address,std::int32_t length,bool terminal){return ansi?ansi_input(memory,address,length,terminal,ansi_encoding(*locale,(raw_flags&0x40000000U)!=0)):counted_string(memory,address,length,terminal);};
        if(!arg(2))return fail(87);
        if(!mapping){
            if(flags&~compare_flags)return fail(1004);if(!arg(4))return fail(87);
            const auto order=collate_strings(input(arg(2),static_cast<std::int32_t>(arg(3)),false),input(arg(4),static_cast<std::int32_t>(arg(5)),false),*locale,flags);
            if(!order)return fail(87);return finish(static_cast<std::uint32_t>(*order+2));
        }
        const auto capacity=static_cast<std::int32_t>(arg(5)),length=static_cast<std::int32_t>(arg(3));const bool sortkey=flags&0x400U;
        if(capacity<0 || !length || (capacity && !arg(4)))return fail(87);
        if(flags&(0x20000000U|0x40000U))return fail(50); // Windows 的 sort handle／hash 尚無共同後端契約。
        if(sortkey){if(flags&~(compare_flags|0xc00U))return fail(1004);}
        else{
            constexpr unsigned allowed=0x07f00b06U;
            if(!flags || (flags&~allowed) || ((flags&0x300000U)==0x300000U) || ((flags&0xc00000U)==0xc00000U) || ((flags&0x6000000U)==0x6000000U)
                || ((flags&0x1000000U) && !(flags&0x300U)) || ((flags&6U) && (flags&~0x806U)))return fail(1004);
        }
        if(capacity && arg(2)==arg(4) && (sortkey || !(flags&0x300U) || (flags&~0x1000300U)))return fail(87);
        auto text=input(arg(2),length,!sortkey);std::vector<std::uint8_t> bytes;std::uint32_t required=0;
        if(sortkey){
            auto sorted=collation_key(std::move(text),*locale,flags);if(!sorted)return fail(87);
            bytes=std::move(*sorted);required=static_cast<std::uint32_t>(bytes.size());
        }else{
            if(flags&0x800000U)text=transform(std::move(text),u"Halfwidth-Fullwidth; NFC");
            if(flags&0x400000U)text=transform(std::move(text),u"Fullwidth-Halfwidth");
            if(flags&0x100000U)text=transform(std::move(text),u"Katakana-Hiragana");
            if(flags&0x200000U)text=transform(std::move(text),u"Hiragana-Katakana");
            if(flags&0x2000000U)text=transform(std::move(text),u"Traditional-Simplified");
            if(flags&0x4000000U)text=transform(std::move(text),u"Simplified-Traditional");
            if(flags&0x300U)text=map_case(text,flags&0x1000000U?*locale:Locale{u"",0x7f,false},flags&0x300U);
            if(flags&2U)text=transform(std::move(text),u"NFD; [:Nonspacing Mark:] Remove; NFC");
            if(flags&4U)text=transform(std::move(text),u"[[:Punctuation:][:Symbol:]] Remove");
            if(ansi){bytes=ansi_output(text,ansi_encoding(*locale,(raw_flags&0x40000000U)!=0));required=static_cast<std::uint32_t>(bytes.size());}
            else {required=static_cast<std::uint32_t>(text.size());bytes=utf16_bytes(text);bytes.resize(text.size()*2);}
        }
        if(flags&0x800U)for(std::size_t i=0;i+1<bytes.size();i+=2)std::swap(bytes[i],bytes[i+1]);
        if(!capacity)return finish(required);if(static_cast<std::uint32_t>(capacity)<required)return fail(122);
        memory.write(GuestAddress{arg(4)},bytes);return finish(required);
    }
    if(name=="IsValidLanguageGroup"){
        const auto group=static_cast<std::uint32_t>(arg(0)),flags=static_cast<std::uint32_t>(arg(1));
        return finish((flags==1 || flags==2) && group && group<=std::size(language_group_names) &&
                      (windows_nls_language_group_mask()&(1U<<(group-1))));
    }
    if(name.starts_with("EnumSystemLanguageGroups") || name.starts_with("EnumLanguageGroupLocales") ||
       name=="Internal_EnumSystemLanguageGroups" || name=="Internal_EnumLanguageGroupLocales"){
        // Internal_*：引數位置與 W 版相同，最後一個引數為 unicode 旗標。
        const bool internal=name.starts_with("Internal_");
        const bool groups=internal?name=="Internal_EnumSystemLanguageGroups":name.starts_with("EnumSystem");
        const bool wide=internal?arg(groups?3:4)!=0:name.ends_with('W');
        const auto group=groups?0U:static_cast<std::uint32_t>(arg(1));
        auto flags=static_cast<std::uint32_t>(arg(groups?1:2));
        if(!arg(0) || (!groups && (!group || group>std::size(language_group_names))))return fail(87);
        if(groups && !flags)flags=1;
        if(groups?(flags!=1 && flags!=2):flags!=0)return fail(1004);
        memory.check(GuestAddress{arg(0)},1,Access::Execute);
        const auto encode=[&](std::u16string_view text){if(wide)return utf16_bytes(text);
            auto bytes=utf16_to_utf8(text);std::vector<std::uint8_t> result(bytes.begin(),bytes.end());result.push_back(0);return result;};
        struct Item{std::uint32_t id;std::vector<std::uint8_t> number,name;};std::vector<Item> items;
        const auto& catalog=language_group_locales();
        if(groups){
            for(unsigned i=0;i<catalog.size();++i)if(!catalog[i].empty()){
                char hex[9]{};std::snprintf(hex,sizeof hex,"%x",i+1);
                items.push_back({i+1,encode(utf8_to_utf16(hex)),encode(language_group_names[i])});
            }
        }else for(const auto id:catalog[group-1]){
            char hex[9]{};std::snprintf(hex,sizeof hex,"%08x",id);items.push_back({id,encode(utf8_to_utf16(hex)),{}});
        }
        std::size_t size=0;for(const auto& item:items)size+=item.number.size()+item.name.size();
        if(!size)return finish(1);
        const auto buffer=allocate_heap(memory,size);if(!buffer)return fail(8);
        auto at=buffer;std::vector<GuestCallback> callbacks;
        try{
            for(const auto& item:items){
                const auto number=at;memory.write(GuestAddress{at},item.number);at+=item.number.size();
                if(groups){const auto label=at;memory.write(GuestAddress{at},item.name);at+=item.name.size();
                    callbacks.push_back({arg(0),{item.id,number,label,flags,arg(2)}});
                }else callbacks.push_back({arg(0),{group,item.id,number,arg(3)}});
            }
            start_callbacks(state,memory,std::move(callbacks),Continuation::LocaleEnumeration,buffer);
        }catch(...){(void)free_heap(memory,buffer,state);throw;}
        return std::nullopt;
    }
    if(name=="IsValidLocaleName")return finish(named(requested()).has_value());
    if(name=="IsValidLocale"){
        if(arg(1)!=1 && arg(1)!=2)return fail(1004);return finish(numbered(static_cast<std::uint32_t>(arg(0))).has_value());
    }
    if(name=="IsConvertINetStringAvailable")
        return finish(mlang::is_convertible(static_cast<unsigned>(arg(0)),static_cast<unsigned>(arg(1)))?0U:1U);
    if(name=="ConvertINetString" || name=="ConvertINetUnicodeToMultiByte" || name=="ConvertINetMultiByteToUnicode"){
        try{
            if(!windows_locale_)windows_locale_=std::make_shared<WindowsLocaleState>();
            return finish(mlang::convert(windows_locale_->converters,memory,arg,name));
        }catch(const std::bad_alloc&){return finish(0x8007000eU);}
    }
    if(name.starts_with("LcidToRfc1766") || name.starts_with("Rfc1766ToLcid")){
        const bool wide=name.ends_with('W');
        if(name.starts_with("LcidTo")){
            auto lcid=static_cast<std::uint32_t>(arg(0));
            const auto out=arg(1);
            const auto capacity=static_cast<std::int32_t>(arg(2));
            if(!out || capacity<=0)return finish(0x80070057U);
            if(lcid==0x400 || lcid==0x800){
                const auto current=numbered(lcid);
                if(!current)return finish(0x80004005U);
                lcid=current->id;
            }
            const auto tag=mlang::rfc1766_tag(lcid);
            if(tag.empty())return finish(0x80004005U);
            if(tag.size()>=static_cast<std::size_t>(capacity))return finish(0x80070057U);
            if(wide)memory.write(GuestAddress{out},utf16_bytes(std::u16string(tag.begin(),tag.end())));
            else{
                const auto* data=reinterpret_cast<const std::uint8_t*>(tag.c_str());
                memory.write(GuestAddress{out},std::span(data,tag.size()+1));
            }
            return finish(0);
        }
        if(!arg(0) || !arg(1))return finish(0x80070057U);
        auto tag=wide?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(1)})):read_ansi(memory,arg(1));
        const auto match=mlang::rfc1766_lcid(std::move(tag));
        if(!match)return finish(0x80004005U);
        memory.store(GuestAddress{arg(0)},32,match->lcid);
        return finish(match->exact?0:1);
    }
    if(name=="LocaleNameToLCID"){
        if(arg(1)&~UINT64_C(0x08000000))return fail(1004);
        auto locale=named(requested());if(!locale)return fail(87);
        if(!(arg(1)&0x08000000))locale=specific(*locale);
        return locale?finish(locale->id):fail(87);
    }
    if(name=="LCIDToLocaleName" || name=="ResolveLocaleName"){
        std::optional<Locale> locale;std::uint64_t output=0;std::int32_t capacity=0;
        if(name=="LCIDToLocaleName"){
            if(arg(3)&~UINT64_C(0x08000000))return fail(1004);
            locale=numbered(static_cast<std::uint32_t>(arg(0)));if(locale && !(arg(3)&0x08000000))locale=specific(*locale);output=arg(1);capacity=static_cast<std::int32_t>(arg(2));
        }else{
            auto value=requested();locale=named(value);
            while(!locale){const auto pos=value.find_last_of(u'-');if(pos==value.npos)break;value.resize(pos);locale=named(value);}
            if(locale && locale->neutral)locale=specific(*locale);output=arg(1);capacity=static_cast<std::int32_t>(arg(2));
        }
        if(!locale || capacity<0 || (!output && capacity))return fail(87);const auto required=static_cast<std::uint32_t>(locale->name.size()+1);
        if(!capacity)return finish(required);if(static_cast<std::uint32_t>(capacity)<required)return fail(122);
        memory.write(GuestAddress{output},utf16_bytes(locale->name));return finish(required);
    }
    if(name=="GetNLSVersion" || name=="GetNLSVersionEx" || name=="IsValidNLSVersion"){
        const bool extended=name!="GetNLSVersion";if(arg(0)!=1)return fail(1004);
        const auto locale=extended?named(requested_locale_name(memory,arg(1))):numbered(static_cast<std::uint32_t>(arg(1)));if(!locale || !arg(2))return fail(87);
        if(name=="IsValidNLSVersion"){last_error_=0;return finish(version_matches(*locale,arg(2))?1U:0U);}
        const auto size=memory.load(GuestAddress{arg(2)},32);if(size!=32 && (extended || size!=12))return fail(122);
        const auto info=nls_version(*locale);if(!info)return fail(14);memory.write(GuestAddress{arg(2)+4},std::span(*info).subspan(4,size-4));return finish(1);
    }
    if(name=="IsNLSDefinedString"){
        // 每個碼位都必須是已指派的 Unicode 字元；孤立代理字元與未指派碼位都不算已定義。
        if(arg(0)!=1 || arg(1))return fail(1004);const auto count=static_cast<std::int32_t>(arg(4));if(!arg(3) || !count || count<-1)return fail(87);
        const auto text=counted_string(memory,arg(3),count,false);
        for(std::size_t at=0;at<text.size();){UChar32 code=text[at++];
            if(code>=0xd800 && code<=0xdbff){if(at>=text.size() || text[at]<0xdc00 || text[at]>0xdfff)return finish(0);code=0x10000+((code-0xd800)<<10)+(text[at++]-0xdc00);}
            else if(code>=0xdc00 && code<=0xdfff)return finish(0);
            if(!u_isdefined(code))return finish(0);}
        return finish(1);
    }
    if(name=="InvalidateNLSCache")return finish(1); // 地區資料每次查詢都直接取自 ICU／宿主，沒有需要失效的快取。
    if(name=="FindNLSString" || name=="FindNLSStringEx" || name=="FindStringOrdinal"){
        // 回傳來源中的位置；找不到回 -1 並設 ERROR_SUCCESS。
        const auto missing=[&](std::uint32_t error){last_error_=error;return finish(UINT32_MAX);};
        const bool ordinal=name=="FindStringOrdinal";const unsigned base=ordinal?1U:2U;
        const auto raw=static_cast<std::uint32_t>(arg(ordinal?0:1));const auto direction=raw&0x00f00000U,options=raw&~0x00f00000U;
        if((direction&(direction-1)) || (ordinal?(raw!=direction || !direction):(options&~compare_flags)!=0))return missing(1004);
        const auto source_count=static_cast<std::int32_t>(arg(base+1)),value_count=static_cast<std::int32_t>(arg(base+3));
        if(!arg(base) || !arg(base+2) || source_count<-1 || value_count<-1 || (!ordinal && (!source_count || !value_count)) || (ordinal && arg(5)>1))return missing(87);
        auto source=counted_string(memory,arg(base),source_count,false),value=counted_string(memory,arg(base+2),value_count,false);
        if(ordinal){
            if(arg(5)){for(auto& c:source)c=static_cast<char16_t>(u_toupper(c));for(auto& c:value)c=static_cast<char16_t>(u_toupper(c));}
            std::size_t at=std::u16string::npos;
            if(direction==0x00100000U){if(source.starts_with(value))at=0;}else if(direction==0x00200000U){if(source.ends_with(value))at=source.size()-value.size();}
            else at=direction==0x00800000U?source.rfind(value):source.find(value);
            last_error_=0;return finish(at==std::u16string::npos?UINT32_MAX:static_cast<std::uint32_t>(at));
        }
        const bool extended=name=="FindNLSStringEx";const auto locale=extended?named(requested()):numbered(static_cast<std::uint32_t>(arg(0)));
        if(!locale || (extended && (arg(8) || arg(9) || (arg(7) && !version_matches(*locale,arg(7))))))return missing(87);
        const auto found=find_collated(source,std::move(value),*locale,options,direction);if(!found)return missing(0);
        if(arg(6))memory.store(GuestAddress{arg(6)},32,static_cast<std::uint32_t>(found->second));
        last_error_=0;return finish(static_cast<std::uint32_t>(found->first));
    }
    if(name.starts_with("EnumDateFormats") || name.starts_with("EnumTimeFormats") || name=="Internal_EnumDateFormats" || name=="Internal_EnumTimeFormats"){
        // 回呼引數：A／W 只有格式字串；DateFormatsEx 另帶曆法識別碼；DateFormatsExEx／TimeFormatsEx 另帶 lParam。
        // Internal_EnumDateFormats(proc, lcid, flags, unicode, ex, exex, lParam)、Internal_EnumTimeFormats(proc, lcid, flags, unicode, ex, lParam)：
        // 前三個引數與 W 版相同，以 LCID 指定地區設定。
        const bool internal=name.starts_with("Internal_");
        const bool date=internal?name=="Internal_EnumDateFormats":name.starts_with("EnumDate"),named_locale=name=="EnumDateFormatsExEx" || name=="EnumTimeFormatsEx";
        const bool ansi=internal?arg(3)==0:name.ends_with('A');
        if(!arg(0))return fail(87);
        const auto locale=named_locale?named(requested_locale_name(memory,arg(1))):numbered(static_cast<std::uint32_t>(arg(1)));if(!locale)return fail(87);
        const auto raw=static_cast<std::uint32_t>(arg(2));const auto flags=ansi?raw&~0x40000000U:raw;
        std::uint32_t type=0;const bool alternate=date && (flags&4U);
        if(date){const auto kind=flags&~4U;type=kind==1?0x1fU:kind==2?0x20U:kind==8?0x1006U:kind==0x80?0x78U:0U;}
        else type=flags==0?0x1003U:flags==2?0x79U:0U;
        if(!type)return fail(1004);
        memory.check(GuestAddress{arg(0)},1,Access::Execute);
        // 預設曆法沿用 GetLocaleInfo 的格式；DATE_USE_ALT_CALENDAR 改用地區設定的第一個選用曆法。
        std::uint32_t calendar=1;if(const auto info=locale_information(*locale,0x1009,false);info && info->number)calendar=*info->number;
        std::optional<LocaleInfo> format;
        if(alternate)for(const auto id:locale_calendars(*locale)){
            const auto* kind=calendar_kind(id);if(id==calendar || !kind)continue;
            format=calendar_information(*locale,*kind,type==0x1f?5U:type==0x20?6U:type==0x1006?0x2fU:0x38U,false);if(format){calendar=id;break;}
        }
        if(!format)format=locale_information(*locale,type,false);if(!format)return fail(1004);
        std::vector<std::uint64_t> extra;
        if(internal){if(date){if(arg(4) || arg(5))extra.push_back(calendar);if(arg(5))extra.push_back(arg(6));}else if(arg(4))extra.push_back(arg(5));}
        else {if(name.starts_with("EnumDateFormatsEx"))extra.push_back(calendar);if(named_locale)extra.push_back(arg(3));}
        std::vector<std::pair<std::vector<std::uint8_t>,std::vector<std::uint64_t>>> items;
        items.emplace_back(ansi?ansi_output(format->text+u'\0',ansi_encoding(*locale,(raw&0x40000000U)!=0)):utf16_bytes(format->text),std::move(extra));
        return enumerate(arg(0),std::move(items),8);
    }
    if(name=="EnumSystemCodePagesA" || name=="EnumSystemCodePagesW" || name=="Internal_EnumSystemCodePages"){
        const bool wide=name=="Internal_EnumSystemCodePages"?arg(2)!=0:name.ends_with('W'); // Internal_*(proc, flags, unicode)
        // 與 IsValidCodePage 使用同一份碼頁支援判斷；CP_INSTALLED 與 CP_SUPPORTED 的集合相同。
        const auto flags=static_cast<std::uint32_t>(arg(1));if(flags!=1 && flags!=2)return fail(1004);if(!arg(0))return fail(87);
        memory.check(GuestAddress{arg(0)},1,Access::Execute);
        constexpr std::uint16_t candidates[]{37,437,500,708,720,737,775,850,852,855,857,858,860,861,862,863,864,865,866,869,870,874,875,932,936,949,950,1026,1047,
            1140,1141,1142,1143,1144,1145,1146,1147,1148,1149,1250,1251,1252,1253,1254,1255,1256,1257,1258,1361,10000,10001,10002,10003,10004,10005,10006,10007,
            10008,10010,10017,10021,10029,10079,10081,10082,20000,20001,20002,20003,20004,20005,20105,20106,20107,20108,20127,20261,20269,20273,20277,20278,20280,
            20284,20285,20290,20297,20420,20423,20424,20833,20838,20866,20871,20880,20905,20924,20932,20936,20949,21025,21866,28591,28592,28593,28594,28595,28596,
            28597,28598,28599,28603,28605,38598,50220,50221,50222,50225,50227,51932,51936,51949,52936,54936,57002,57003,57004,57005,57006,57007,57008,57009,57010,
            57011,65000,65001};
        std::vector<std::pair<std::vector<std::uint8_t>,std::vector<std::uint64_t>>> items;
        for(const auto page:candidates)if(windows_nls_codepage(page)){const auto text=std::to_string(page);
            items.emplace_back(wide?utf16_bytes(utf8_to_utf16(text)):std::vector<std::uint8_t>(text.c_str(),text.c_str()+text.size()+1),std::vector<std::uint64_t>{});}
        return enumerate(arg(0),std::move(items),8);
    }
    // MUI 偏好 UI 語言：以 locale 名稱保存；MUI_LANGUAGE_ID（4）輸出四位十六進位 LANGID，否則輸出名稱。
    const auto mui_text=[&](const std::u16string& language,bool id)->std::u16string{
        if(!id)return language;const auto locale=named(language);char hex[5]{};std::snprintf(hex,sizeof hex,"%04X",locale?locale->id&0xffffU:0U);return utf8_to_utf16(hex);};
    const auto mui_parse=[&](std::u16string_view text,bool id)->std::optional<std::u16string>{
        std::optional<Locale> locale;
        if(id){if(text.size()!=4)return {};std::uint32_t value=0;for(const auto c:text){const int digit=c>=u'0'&&c<=u'9'?c-u'0':c>=u'a'&&c<=u'f'?c-u'a'+10:c>=u'A'&&c<=u'F'?c-u'A'+10:-1;if(digit<0)return {};value=value*16+static_cast<std::uint32_t>(digit);}locale=numbered(value);}
        else locale=named(text);
        if(!locale || locale->name.empty())return {};return locale->name;};
    const auto mui_write=[&](const std::vector<std::u16string>& languages,bool id,std::uint64_t count,std::uint64_t buffer,std::uint64_t size)->std::optional<std::uint32_t>{
        const auto capacity=memory.load(GuestAddress{size},32);memory.check(GuestAddress{count},4,Access::Write);memory.check(GuestAddress{size},4,Access::Write);
        std::u16string list;for(const auto& language:languages){list+=mui_text(language,id);list.push_back(0);}if(list.empty())list.push_back(0);
        const auto bytes=utf16_bytes(list);const auto required=static_cast<std::uint32_t>(bytes.size()/2);
        memory.store(GuestAddress{count},32,languages.size());memory.store(GuestAddress{size},32,required);
        if(!buffer && !capacity)return finish(1);if(!buffer || capacity<required)return fail(122);
        memory.write(GuestAddress{buffer},bytes);return finish(1);};
    // 目前使用者與系統的預設偏好是客體基礎語言套件。
    const std::array user_languages{std::u16string(mui_packages::packages.front().name)};
    if(name=="GetUILanguageInfo"){
        const auto flags=static_cast<std::uint32_t>(arg(0));
        const bool by_id=flags==4;
        if((flags!=0 && !by_id && flags!=8) || !arg(1) || !arg(4) || (arg(2) && !arg(3)))return fail(87);
        try {
            const auto capacity=arg(3)?memory.load(GuestAddress{arg(3)},32):0;
            if(!arg(2) && capacity)return fail(87);
            std::span<const mui_packages::Language> candidates=mui_packages::packages;
            const mui_packages::Language* language=nullptr;
            auto cursor=arg(1);
            for(;;){
                const auto token=read_utf16(memory,GuestAddress{cursor},84);
                if(token.empty()){
                    if(cursor==arg(1))return fail(87);
                    break;
                }
                if(by_id){
                    if(token.size()!=4 || !std::ranges::all_of(token,[](char16_t c){
                        const auto lower=mui_packages::lowercase(c);
                        return (c>=u'0' && c<=u'9') || (lower>=u'a' && lower<=u'f');
                    }) || token==u"1000")return fail(87);
                }else{
                    const auto tag=utf16_to_utf8(token);
                    char locale[ULOC_FULLNAME_CAPACITY]{};
                    std::int32_t parsed=0;
                    UErrorCode error=U_ZERO_ERROR;
                    uloc_forLanguageTag(tag.c_str(),locale,sizeof locale,&parsed,&error);
                    if(U_FAILURE(error) || static_cast<std::size_t>(parsed)!=tag.size())return fail(87);
                }
                language=mui_packages::find(candidates,token,by_id);
                if(cursor==arg(1) && language && !(language->attributes&mui_packages::installed))language=nullptr;
                if(language && (language->attributes&mui_packages::full) && !language->fallbacks.empty())language=nullptr;
                candidates=language?language->fallbacks:std::span<const mui_packages::Language>{};
                const auto bytes=(token.size()+1)*2;
                if(cursor>UINT64_MAX-bytes)return fail(87);
                cursor+=bytes;
            }
            // STATUS_OBJECT_NAME_NOT_FOUND 經共用 NT 到 Win32 對照為 ERROR_FILE_NOT_FOUND。
            if(!language)return fail(2);
            std::u16string list;
            for(const auto& fallback:language->fallbacks){
                list+=by_id?fallback.id:fallback.name;
                list.push_back(0);
            }
            if(list.empty())list.push_back(0);
            const auto required=static_cast<std::uint32_t>(list.size()+1);
            memory.check(GuestAddress{arg(4)},4,Access::Write);
            if(arg(3))memory.check(GuestAddress{arg(3)},4,Access::Write);
            if(arg(2) && capacity>=required)memory.check(GuestAddress{arg(2)},required*2,Access::Write);
            if(arg(3))memory.store(GuestAddress{arg(3)},32,required);
            memory.store(GuestAddress{arg(4)},32,language->attributes);
            if(arg(2) && capacity<required)return fail(122);
            if(arg(2))memory.write(GuestAddress{arg(2)},utf16_bytes(list));
            return finish(1);
        }catch(const std::invalid_argument&){return fail(87);}
         catch(const MemoryFault&){return fail(998);}
    }
    if(name=="GetThreadPreferredUILanguages" || name=="GetUserPreferredUILanguages" || name=="GetSystemPreferredUILanguages" || name=="GetProcessPreferredUILanguages"){
        const bool thread=name=="GetThreadPreferredUILanguages",system=name=="GetSystemPreferredUILanguages",process=name=="GetProcessPreferredUILanguages";
        const auto flags=static_cast<std::uint32_t>(arg(0)),allowed=thread?0x7cU:system?0x40cU:0xcU;
        if(!arg(1) || !arg(3) || (flags&~allowed) || (flags&0xc)==0xc ||
           (thread && (((flags&0x10) && !(flags&0x20)) || ((flags&0x40) && (flags&0x30)))))return fail(87);
        std::vector<std::u16string> languages;const auto add=[&](const std::u16string& language){if(std::find(languages.begin(),languages.end(),language)==languages.end())languages.push_back(language);};
        if(process)for(const auto& language:runtime_.preferred_ui_languages)add(language);
        else if(thread){
            // 執行緒清單在前，其次程序與使用者清單；MUI_THREAD_LANGUAGES 只取執行緒清單。
            if(const auto* current=current_thread_ui_languages())for(const auto& language:*current)add(language);
            if(!(flags&0x40)){for(const auto& language:runtime_.preferred_ui_languages)add(language);for(const auto& language:user_languages)add(language);}
            if(flags&0x10){const auto copy=languages;for(const auto& language:copy){const auto dash=language.find(u'-');if(dash!=language.npos)if(const auto parent=named(language.substr(0,dash));parent && !parent->name.empty())add(parent->name);}}
        }
        else for(const auto& language:user_languages)add(language);
        return mui_write(languages,(flags&4)!=0,arg(1),arg(2),arg(3));
    }
    if(name=="SetThreadPreferredUILanguages" || name=="SetProcessPreferredUILanguages"){
        // 緩衝區為 NULL 或空多字串時清除；最多保存五個語言，任一無效即失敗且不變更。
        const bool thread=name=="SetThreadPreferredUILanguages";const auto flags=static_cast<std::uint32_t>(arg(0));
        if((flags&~(thread?0x30dU:0xcU)) || (flags&0xc)==0xc || (arg(1) && !(flags&0xc)))return fail(87);
        std::vector<std::u16string> languages;
        if(arg(1))for(std::uint64_t at=arg(1);;){const auto text=read_utf16(memory,GuestAddress{at},85);if(text.empty())break;
            const auto language=mui_parse(text,(flags&4)!=0);if(!language)return fail(87);
            if(languages.size()<5 && std::find(languages.begin(),languages.end(),*language)==languages.end())languages.push_back(*language);at+=(text.size()+1)*2;}
        if(arg(2))memory.store(GuestAddress{arg(2)},32,languages.size());
        auto* target=thread?current_thread_ui_languages():&runtime_.preferred_ui_languages;if(!target)return fail(87);
        *target=std::move(languages);return finish(1);
    }
#include "windows_file_mui_path.inc"
    const auto current_ui_language=[&]()->std::uint16_t{
        const auto* languages=current_thread_ui_languages();
        if(languages && !languages->empty()){
            if(const auto locale=named(languages->front()))return static_cast<std::uint16_t>(locale->id);
        }
        return 0x409;
    };
    if(name=="GetFileMUIInfo"){
        try{
            if(!arg(3))return fail(87);
            const GuestAddress size_pointer{arg(3)}, destination{arg(2)};
            const auto capacity=memory.load(size_pointer,32);
            if(!arg(1) || (!arg(2) && capacity) || (arg(2) &&
                (capacity<file_mui::minimum_size || memory.load(destination,32)!=capacity ||
                 memory.load(GuestAddress{arg(2)+4},32)!=1))){
                memory.store(size_pointer,32,0);
                return fail(87);
            }
            const auto input=read_utf16(memory,GuestAddress{arg(1)},32767);
            if(input.empty())return fail(2);
            refresh_file_security_context();
            const bool bare=input.find_first_of(u"\\/:")==input.npos;
            const auto search=bare?dll_search_directories(0,{}):std::vector<std::u16string>{u""};
            const auto language_id=current_ui_language();
            std::optional<PeResource> resource;
            std::uint32_t open_error=2;
            for(const auto& directory:search){
                const auto candidate=full_windows_environment_path(directory+input,runtime_.current_directory,runtime_.environment);
                const auto slash=candidate.find_last_of(u'\\');
                const auto parent=std::u16string_view(candidate).substr(0,slash);
                const auto matches_directory=[&](std::u16string_view system){
                    return std::ranges::equal(parent,system,{},windows_path_upper,windows_path_upper);
                };
                if(slash!=candidate.npos && (matches_directory(windows_system_directory) || (x86_ && matches_directory(windows_wow64_directory)))){
                    auto module=utf16_to_utf8(candidate.substr(slash+1));
                    for(auto& c:module)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
                    if(builtin_module(module)){
                        const auto embedded=detail::builtin_pe_bytes(module,x86_);
                        if(!embedded.empty())resource=read_pe_resource(embedded,u"MUI",1,language_id);
                        open_error=0;
                        break;
                    }
                }
                const auto file=read_module_file(&state,memory,candidate);
                open_error=file.error;
                if(!open_error){
                    resource=read_pe_resource(*file.bytes,u"MUI",1,language_id);
                    break;
                }
                if(open_error!=2 && open_error!=3)return fail(open_error);
            }
            if(open_error)return fail(bare?2:open_error);
            file_mui::Information info;
            if(resource){
                const auto error=file_mui::decode(resource->bytes,info);
                if(error)return fail(error);
            }
            const auto query_flags=static_cast<std::uint32_t>(arg(0));
            const auto flags=query_flags?query_flags:3U;
            const auto parts=file_mui::parts(info,flags);
            std::uint64_t used=file_mui::payload_offset;
            for(const auto& part:parts)used+=part.bytes.size();
            if(used>UINT32_MAX)return fail(8);
            const auto required=std::max<std::uint32_t>(file_mui::minimum_size,static_cast<std::uint32_t>(used));
            if(!arg(2) || capacity<required){
                memory.store(size_pointer,32,required);
                if(!arg(2) && info.type==1)return finish(1);
                return fail(122);
            }
            memory.check(destination,required,Access::Write);
            memory.write(destination,std::array<std::uint8_t,file_mui::minimum_size>{});
            const auto field=[&](unsigned offset,std::uint64_t value){memory.store(GuestAddress{arg(2)+offset},32,value);};
            field(0,capacity);
            field(4,1);
            if(flags&1)field(8,info.type);
            if((flags&2) && !info.checksum.empty()){
                memory.write(GuestAddress{arg(2)+12},info.checksum);
                memory.write(GuestAddress{arg(2)+28},info.service_checksum);
            }
            if(flags&8){
                field(48,info.main_ids.size()/4);
                field(60,info.mui_ids.size()/4);
            }
            std::size_t cursor=file_mui::payload_offset;
            for(const auto& part:parts){
                if(part.bytes.empty())continue;
                field(part.offset_field,cursor);
                memory.write(GuestAddress{arg(2)+cursor},part.bytes);
                cursor+=part.bytes.size();
            }
            return finish(1);
        }catch(const MemoryFault&){return fail(998);}
        catch(const std::invalid_argument&){return fail(193);}
        catch(const std::bad_alloc&){return fail(8);}
    }
    if(name=="GetThreadUILanguage" || name=="SetThreadUILanguage"){
        // SetThreadUILanguage 等同只設定一個執行緒偏好 UI 語言；0 表示沿用目前語言。
        auto* thread=current_thread_ui_languages();
        if(name=="GetThreadUILanguage" || !static_cast<std::uint16_t>(arg(0)))return finish(current_ui_language());
        const auto locale=numbered(static_cast<std::uint16_t>(arg(0)));if(!locale || locale->name.empty() || !thread)return fail(87);
        *thread={locale->name};return finish(locale->id&0xffffU);
    }
    if(name=="GetThreadLocale" || name=="SetThreadLocale"){
        // 尚未建立客體執行緒時沒有執行緒地區設定：查詢回預設 en-US，設定失敗。
        const auto thread=threads_.items.find(threads_.current);
        if(name=="GetThreadLocale")return finish(thread!=threads_.items.end() && thread->second.locale?thread->second.locale:0x409U);
        auto id=static_cast<std::uint32_t>(arg(0));if(id==0x400 || id==0x800)id=0x409;
        const auto locale=numbered(id);if(!locale || locale->name.empty() || locale->neutral || thread==threads_.items.end())return fail(87);thread->second.locale=id;return finish(1);
    }
    if(name=="EnumUILanguagesA" || name=="EnumUILanguagesW" || name=="Internal_EnumUILanguages"){
        const bool wide=name=="Internal_EnumUILanguages"?arg(3)!=0:name.ends_with('W'); // Internal_*(proc, flags, lParam, unicode)
        const auto flags=static_cast<std::uint32_t>(arg(1));if(!arg(0))return fail(87);if((flags&~0xacU) || (flags&0xc)==0xc)return fail(1004);
        memory.check(GuestAddress{arg(0)},1,Access::Execute);
        std::vector<std::pair<std::vector<std::uint8_t>,std::vector<std::uint64_t>>> items;
        for(const auto& language:mui_packages::packages){if(!(language.attributes&mui_packages::installed))continue;
            const std::u16string text((flags&8)?language.name:language.id);
            items.emplace_back(wide?utf16_bytes(text):ansi_output(text+u'\0',"UTF-8"),std::vector<std::uint64_t>{arg(2)});}
        return enumerate(arg(0),std::move(items),8);
    }
    if(name=="IdnToNameprepUnicode"){
        const auto flags=static_cast<std::uint32_t>(arg(0));const auto count=static_cast<std::int32_t>(arg(2)),capacity=static_cast<std::int32_t>(arg(4));
        if(flags&~3U)return fail(1004);
        if(!arg(1) || !count || count<-1 || capacity<0 || (capacity && !arg(3)) || arg(1)==arg(3))return fail(87);
        try{
            auto source=counted_string(memory,arg(1),count,true);const bool terminal=!source.empty() && source.back()==0;if(terminal)source.pop_back();
            if(source.empty() || source.find(char16_t{})!=source.npos)return fail(123);
            auto result=idn_detail::nameprep(source,flags);if(!result)return fail(123);if(terminal)result->push_back(0);
            if(!capacity)return finish(static_cast<std::uint32_t>(result->size()));if(static_cast<std::size_t>(capacity)<result->size())return fail(122);
            memory.check(GuestAddress{arg(3)},result->size()*2,Access::Write);for(std::size_t i=0;i<result->size();++i)memory.store(GuestAddress{arg(3)+i*2},16,(*result)[i]);
            return finish(static_cast<std::uint32_t>(result->size()));
        }catch(const MemoryFault&){return fail(998);}catch(const std::bad_alloc&){return fail(14);}
    }
    if(name.starts_with("EnumSystemLocales")){
        const bool extended=name.ends_with("Ex"),wide=extended || name.ends_with('W');const auto flags=static_cast<std::uint32_t>(arg(1));
        if(!arg(0) || (extended && arg(3)))return fail(87);
        if((extended && (flags&~0x7fU)) || (!extended && flags!=1 && flags!=2))return fail(1004);
        memory.check(GuestAddress{arg(0)},1,Access::Execute);
        std::vector<std::pair<std::vector<std::uint8_t>,std::vector<std::uint64_t>>> items;std::set<std::uint32_t> ids;
        for(const auto& [key,locale]:locales()){
            (void)key;if(locale.name.empty())continue;const unsigned kind=(locale.id==0x1000?4U:1U)|(locale.neutral?0x10U:0x20U);
            if(extended){if(flags && !(flags&kind))continue;items.emplace_back(utf16_bytes(locale.name),std::vector<std::uint64_t>{kind,arg(2)});}
            else {if(locale.neutral || locale.id==0x1000 || !ids.insert(locale.id).second)continue;char hex[9]{};std::snprintf(hex,sizeof hex,"%08x",locale.id);items.emplace_back(wide?utf16_bytes(utf8_to_utf16(hex)):std::vector<std::uint8_t>(hex,hex+9),std::vector<std::uint64_t>{});}
        }
        return enumerate(arg(0),std::move(items),8);
    }
    return fail(50);
}
}
