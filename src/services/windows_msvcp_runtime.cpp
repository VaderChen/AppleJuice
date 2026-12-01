#include "msvcp_launch.hpp"
#include "msvcp_collate.hpp"
#include "msvcp_legacy_multibyte.hpp"
// STL 的 C 層輔助匯出（xmath／xlocinfo／xstod 系列），msvcp80～msvcp140 共用：
// <complex> 的 _Cosh／_Sinh／_Exp／_Dtest／_Dscale、locale 向量 _Getctype／_Getcvt／_Getcoll、_Getdateorder、
// 寬字元分類 _Getwctype(s)、大小寫 _Tolower／_Toupper／_Towlower／_Towupper、_Wcrtomb、數值轉換 _Sto*，以及 msvcp140 的 __crt* 包裝與 _To_wide／_To_byte。
// VC8～VC10 的 _Ctypevec／_Cvtvec／_Collvec 以 LCID 識別 locale，VC11 起改以 locale 名稱；兩者共用同一套語義。
#include "msvcp_locale_vectors.hpp"
#include "crt_locale_pointers.hpp"
#include "crt_legacy_decimal.hpp"
#include "crt_nls_exports.hpp"
#include "crt_output_format_guest.hpp"
#include "msvcp_lockit_exports.hpp"
#include "msvcp_tss.hpp"
#include "msvcp_atexit.hpp"
#include "msvcp_xprec.hpp"
#include "msvcp_xprec_exact.hpp"
#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "windows_locale_data.hpp"
#include "windows_math_environment.hpp"
#include "msvcp_math.hpp"
#include "msvcp_float_exports.hpp"
#include "msvcp_sto_fields.hpp"
#include "windows_crt_character.hpp"
#include "msvcp_mp_integer.hpp"
#include "msvcp_numeric_lifetime.hpp"
#include "service_callback_task.hpp"
#include "msvcp_locinfo_calendar.hpp"
#include <algorithm>
#include <bit>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <string>

namespace x64arm {
namespace {
// 名稱、引數槽數、Win32 堆疊上 64 位元引數遮罩、提供的版本（bit 0：VC9／VC10，bit 1：VC11／VC12，bit 2：msvcp140）。
// msvcp140 的 _Getctype／_Getcvt 與 shared_ptr 自旋鎖仍在 msvcp100 流程，這裡只登錄其他版本。
struct RuntimeEntry {std::string_view name;std::uint8_t arguments,wide,versions;};
constexpr RuntimeEntry runtime_entries[]{
    {"_Cosh",2,3,7},{"_LCosh",2,3,7},{"_FCosh",2,0,7},
    {"_Sinh",2,3,7},{"_LSinh",2,3,7},{"_FSinh",2,0,7},
    {"_Exp",3,2,7},{"_LExp",3,2,7},{"_FExp",3,0,7},
    {"_Getdateorder",0,0,7},
    {"_Getwctype",2,0,7},{"_Getwctypes",4,0,7},
    {"_Tolower",2,0,7},{"_Toupper",2,0,7},{"_Towlower",2,0,7},{"_Towupper",2,0,7},
    {"_Wcrtomb",4,0,7},{"__Wcrtomb_lk",4,0,7},

};
// msvcp80 由 msvcp90 家族提供（builtin_provider_family），不另行登錄。
constexpr std::string_view runtime_families[]{"msvcp90.dll","msvcp100.dll","msvcp110.dll","msvcp120.dll","msvcp140.dll"};
unsigned runtime_version(std::string_view family){return family=="msvcp140.dll"?4U:family=="msvcp110.dll" || family=="msvcp120.dll"?2U:1U;}
// msvcp140 的 __crt* 是 cdecl 包裝，Vista 起直接呼叫同名 Win32 API（kernel32 為 stdcall，x86 不能直接設為別名）；
// 名稱、引數數與目標 API。NLS 包裝另補上 CompareStringEx／LCMapStringEx 的保留引數。
enum WrapperLibrary : unsigned { Vc11 = 1, Vc12 = 2, Stl14 = 4, VcRuntime14 = 8, LegacyCrt = Vc11 | Vc12 };
struct CrtWrapper {
    std::string_view name;
    std::uint8_t arguments;
    std::string_view target;
    unsigned reserved = 0, libraries = Stl14;
};
constexpr CrtWrapper crt_wrappers[]{
    {"__vcrt_GetModuleFileNameW",3,"GetModuleFileNameW",0,VcRuntime14},
    {"__vcrt_GetModuleHandleW",1,"GetModuleHandleW",0,VcRuntime14},
    {"__vcrt_LoadLibraryExW",3,"LoadLibraryExW",0,VcRuntime14},
    {"__crtCloseThreadpoolTimer",1,"CloseThreadpoolTimer"},{"__crtCloseThreadpoolWait",1,"CloseThreadpoolWait"},
    {"__crtCreateEventExW",4,"CreateEventExW",0,Vc12 | Stl14},{"__crtCreateSemaphoreExW",6,"CreateSemaphoreExW",0,Vc12 | Stl14},
    {"__crtCreateThreadpoolTimer",3,"CreateThreadpoolTimer"},{"__crtCreateThreadpoolWait",3,"CreateThreadpoolWait"},
    {"__crtFlushProcessWriteBuffers",0,"FlushProcessWriteBuffers"},{"__crtFreeLibraryWhenCallbackReturns",2,"FreeLibraryWhenCallbackReturns"},
    {"__crtGetCurrentProcessorNumber",0,"GetCurrentProcessorNumber"},{"__crtGetTickCount64",0,"GetTickCount64",0,Vc12 | Stl14},
    {"__crtInitializeCriticalSectionEx",3,"InitializeCriticalSectionEx"},{"__crtSetThreadpoolTimer",4,"SetThreadpoolTimer"},
    {"__crtSetThreadpoolWait",3,"SetThreadpoolWait"},{"__crtWaitForThreadpoolTimerCallbacks",2,"WaitForThreadpoolTimerCallbacks"},
    {"__crtCreateSymbolicLinkW",3,"CreateSymbolicLinkW",0,LegacyCrt | Stl14},
    {"__crtGetFileInformationByHandleEx",4,"GetFileInformationByHandleEx",0,Vc12 | Stl14},
    {"__crtSetFileInformationByHandle",4,"SetFileInformationByHandle",0,Vc12 | Stl14},
    {"__crtSetThreadStackGuarantee",1,"SetThreadStackGuarantee",0,LegacyCrt},
    {"__crtGetSystemTimePreciseAsFileTime",1,"GetSystemTimePreciseAsFileTime"},
    {"__crtInitOnceExecuteOnce",4,"InitOnceExecuteOnce"},
    {"__crtCompareStringEx",6,"CompareStringEx",3,LegacyCrt | Stl14},
    {"__crtLCMapStringEx",6,"LCMapStringEx",3,LegacyCrt | Stl14},
    {"__crtEnumSystemLocalesEx",3,"EnumSystemLocalesEx",1,LegacyCrt},
    {"__crtGetDateFormatEx",6,"GetDateFormatEx",1,LegacyCrt},
    {"__crtGetTimeFormatEx",6,"GetTimeFormatEx",0,LegacyCrt},
    {"__crtGetUserDefaultLocaleName",2,"GetUserDefaultLocaleName",0,LegacyCrt},
    {"__crtIsValidLocaleName",1,"IsValidLocaleName",0,LegacyCrt},
    {"__crtGetLocaleInfoEx",4,"GetLocaleInfoEx"},
    {"__crtFlsAlloc",1,"FlsAlloc",0,LegacyCrt},{"__crtFlsFree",1,"FlsFree",0,LegacyCrt},
    {"__crtFlsGetValue",1,"FlsGetValue",0,LegacyCrt},{"__crtFlsSetValue",2,"FlsSetValue",0,LegacyCrt},
    // <filesystem> 的路徑轉換：與 _MAX_FILESYS_NAME（260）同上限，以系統碼頁轉換。
    {"_To_wide",2,""},{"_To_byte",2,""},
};

}
std::span<const WindowsServiceDescriptor> msvcp_runtime_service_descriptors(){
    static const auto table=[] {
        std::vector<WindowsServiceDescriptor> rows;
        for(const auto dll:crt_output_format::package_owners)
            rows.push_back({dll,crt_output_format::package_query,0,0,0,0,true});
        for(const auto dll:crt_output_format::pointer_check_owners)
            for(const auto& check:crt_output_format::pointer_checks)
                for(const auto name:{check.win32,check.win64})
                    rows.push_back({dll,name,check.arguments,0,0,0,true});
        for(const auto& p:msvcp_atexit::providers){
            rows.push_back({p.dll,p.symbol(),1,0,0,0,true});
            rows.push_back({"internal-msvcp-lifetime",p.module_entry,3});
        }
        for(const auto& provider:msvcp_mp_integer::providers)
            for(bool x86:{true,false})rows.push_back({provider.dll,provider.rng_abort(x86),1,0,0,0,true});
        for(const auto& provider:legacy_decimal::providers)
            for(auto symbol:legacy_decimal::members)rows.push_back({provider.facet,symbol,3,0,0,0,true});
        for(const auto dll:{"msvcrt.dll","msvcr70.dll","msvcr71.dll","msvcrtd.dll"}){
            for(const auto& entry:legacy_decimal::crt_entries){
                if(legacy_decimal::exports(dll,entry))
                    rows.push_back({dll,entry.name,1U+entry.with_end+entry.localized,0,0,0,true});
            }
        }
        for(const auto dll:msvcp_legacy_mb::owners)for(const auto& entry:msvcp_legacy_mb::conversions)
            rows.push_back({dll,entry.name,entry.arguments,0,0,0,true});
        for(auto dll:msvcp_tss::providers)for(const auto& entry:msvcp_tss::entries)
            rows.push_back({dll,entry.name,entry.arguments,0,0,0,true});
        for(auto dll:msvcp_xprec::providers)for(const auto& entry:msvcp_xprec::entries)
            rows.push_back({dll,entry.name,entry.arguments,entry.wide,0,0,true});
        for(const auto& power:msvcp_xprec::powers){
            for(auto dll:msvcp_xprec::providers)rows.push_back({dll,power.words,3,0,0,0,true});
            rows.push_back({"msvcp80.dll",power.scalar,3,power.single?0U:1U,0,0,true});
            rows.push_back({"msvcm80.dll",power.managed32,3,power.single?0U:1U,0,0,true});
            rows.push_back({"msvcm80.dll",power.managed64,3,power.single?0U:1U,0,0,true});
        }
        rows.push_back({"internal-msvcp-expansion","Compute",8,0,0,0,true});
        for(const auto family:runtime_families)for(const auto& entry:runtime_entries){
            if(!(entry.versions&runtime_version(family)))continue;
            rows.push_back({family,entry.name,entry.arguments,entry.wide,0,0,true});
        }
        for(std::string_view dll:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp90.dll","msvcp100.dll","msvcp110.dll","msvcp120.dll","msvcp140.dll"}){
            const bool legacy=msvcp_locale_vectors::legacy(dll);
            // C 的 8-byte POD 以暫存器回傳；_Locinfo 成員的結構回傳一律經呼叫端緩衝區。
            if(dll!="msvcp140.dll"){
                rows.push_back({dll,"_Getctype",1,0,0,0,true});
                rows.push_back({dll,"_Getcvt",legacy?0U:1U,0,0,0,true});
            }
            rows.push_back({dll,"_Getcoll",legacy?0U:1U,0,0,0,true});
            if(dll=="msvcp120.dll" || dll=="msvcp140.dll")continue; // 既有成員描述表已涵蓋這兩版。
            for(const auto& entry:msvcp_locale_vectors::entries){
                const unsigned n=entry.helper=="localeconv"?0:1;
                rows.push_back({dll,entry.x86,n});
                if(dll!="msvcp70.dll" && dll!="msvcp71.dll")rows.push_back({dll,entry.x64,n+1});
            }
        }
        rows.push_back({"msvcm80.dll",msvcp_locinfo_calendar::date_order_free,0,0,0,0,true});
        // VC7、7.1 只提供 x86 成員。VC8 與 VC9 共用 provider；App 與系統 DLL 經 PE 轉送。
        for(const auto family:runtime_families){
            rows.push_back({family,msvcp_locinfo_calendar::date_order_member(true),0});
            rows.push_back({family,msvcp_locinfo_calendar::date_order_member(false),1});
        }
        for(const auto family:{"msvcp70.dll","msvcp71.dll"})
            rows.push_back({family,msvcp_locinfo_calendar::date_order_member(true),0});
        constexpr std::pair<std::string_view,unsigned> providers[]{
            {"msvcr110.dll",Vc11},{"msvcr120.dll",Vc12},{"msvcp140.dll",Stl14},{"vcruntime140.dll",VcRuntime14}
        };
        for (const auto& [family,mask] : providers)
            for (const auto& wrapper : crt_wrappers)
                if (wrapper.libraries & mask)
                    rows.push_back({family,wrapper.name,wrapper.arguments,0,0,0,true});
        for (const auto& provider : crt_nls::providers)
            for (unsigned i=0; i<crt_nls::names.size(); ++i)
                if (const auto entry=provider.entries[i]; entry.routine)
                    rows.push_back({provider.module,crt_nls::names[i],entry.arguments,0,0,0,true});
        for(const char* dll:{"msvcp110.dll","msvcp120.dll"})for(const auto& e:msvcp_launch::entries){
            rows.push_back({dll,e.x86,e.arguments,0,0,0,!e.member});
            if(e.x64!=e.x86)rows.push_back({dll,e.x64,e.arguments+1});
        }
        rows.push_back({"internal-msvcp-sto","FieldCharacter",4,0,0,0,true});
        rows.push_back({"internal-msvcp-sto","ConvertSingle",5,0,0,0,true});
        rows.push_back({"internal-msvcp-sto","ConvertDouble",5,0,0,0,true});
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_sto::entries){
            const auto first=msvcp_sto::spelling(module,entry,true);
            const auto second=msvcp_sto::spelling(module,entry,false);
            if(!first.empty())rows.push_back({module.name,first,entry.arguments,0,0,0,true});
            if(!second.empty() && second!=first)rows.push_back({module.name,second,entry.arguments,0,0,0,true});
        }
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_float::entries){
            if(!msvcp_float::provides(module,entry.op))continue;
            const unsigned wide=entry.op==msvcp_float::Operation::Polynomial?1U:0U;
            rows.push_back({module.name,entry.name(module.managed,true),entry.arguments,wide,0,0,true});
            if(module.managed)rows.push_back({module.name,entry.win64,entry.arguments,wide,0,0,true});
        }
        for(const auto& p:msvcp_mp_integer::providers){
            if(p.dll!="msvcp140.dll")rows.push_back({p.dll,p.random_device(),0,0,0,0,true});
            for(unsigned i=0;i<3;++i)rows.push_back({p.dll,p.gamma(i),1,unsigned(i!=0),0,0,true});
        }
        return rows;
    }();
    return table;
}

void msvcp_tss::append_destructors(bool x86,const RuntimeState& runtime,GuestMemory& memory,std::vector<GuestCallback>& callbacks){
    const auto base=msvcp_lockit::image_address(x86);
    const auto image=runtime.builtin_images.find(base);
    if(image==runtime.builtin_images.end())return;
    const auto& exports=image->second.export_names;
    if(memory.load(GuestAddress{base+exports.at("guest_stl_tss_limit")},32))
        callbacks.push_back({base+exports.at("guest_stl_tss_destroy"),{}});
}

std::optional<std::uint32_t> WindowsServices::invoke_msvcp_runtime(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.family=="internal-msvcp-lifetime" || msvcp_atexit::find(service.family,service.symbol,x86_)){
        const auto* p=msvcp_atexit::find(service.family,service.symbol,x86_);
        const auto routine=p?std::string(p->registration):std::string(service.symbol);
        const auto base=msvcp_lockit::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(routine)};
        return {};
    }
    const auto* check=crt_output_format::pointer_check(service.family,service.symbol,x86_);
    if(check || service.symbol==crt_output_format::package_query){
        const auto base=crt_output_format::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(check?check->routine:crt_output_format::package_routine)};
        return {};
    }
    if(service.family=="internal-msvcp-expansion"){
        const WindowsCall args(state,memory,service);
        const auto op=static_cast<StlExpansionOp>(args(0));
        const auto rc=x86_?(state.x87_control>>10)&3U:(state.mxcsr>>13)&3U;
        if((args(1)!=32 && args(1)!=64) || op>StlExpansionOp::DecimalScale)throw HostCallFault("多字浮點運算參數無效");
        const auto calculate=[&](auto width){
            return msvcp_xprec::Exact<decltype(width)::value>(memory,rc).calculate(op,args(2),static_cast<int>(args(3)),
                args(4),static_cast<int>(args(5)),args(6),static_cast<int>(args(7)));
        };
        args.return_to(state,args(1)==32?calculate(std::integral_constant<unsigned,32>{}):calculate(std::integral_constant<unsigned,64>{}));
        return {};
    }
    if(const auto* xp=msvcp_xprec::find(service.family,service.symbol)){
        const auto base=msvcp_float::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(xp->routine))};
        return {};
    }
    if(const auto* power=msvcp_xprec::decimal(service.symbol)){
        const auto base=msvcp_float::image_address(x86_);
        const auto target=service.symbol==power->words?power->word_routine:power->scalar_routine;
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(target))};
        return {};
    }
    if(msvcp_tss::provides(service.family,service.symbol)){
        const auto base=msvcp_lockit::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(service.symbol))};
        return {};
    }
    if(const auto routine=msvcp_legacy_mb::routine(service.family,service.symbol,x86_);!routine.empty()){
        const auto base=msvcp_collate::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(routine)};
        return {};
    }
    if(const auto* e=msvcp_launch::find(service.symbol)){
        const auto base=msvcp_numeric_lifetime::money_image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(msvcp_launch::target(service.family,*e))};
        return {};
    }
    if(const auto* entry=msvcp_sto::find(service.symbol);entry && !legacy_decimal::provider(service.family)){
        const auto base=msvcp_float::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(msvcp_sto::routine(service.family,*entry))};
        return {};
    }
    if(const auto* entry=msvcp_float::find(service.symbol)){
        if(entry->op==msvcp_float::Operation::Classify)state.rip=resolve("crt",std::string(entry->target));
        else{
            const auto base=entry->op==msvcp_float::Operation::Polynomial?msvcp_numeric_lifetime::money_image_address(x86_):msvcp_float::image_address(x86_);
            state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(entry->target))};
        }
        return {};
    }
    if(service.symbol.starts_with("?_Random_device@")){
        auto device=service;
        device.symbol="?_Random_device@std@@YAIXZ";
        return invoke_rtti(state,memory,device);
    }
    if(service.symbol.starts_with("?_XLgamma@")){
        const auto binding=msvcp_mp_integer::gamma_binding(service.family,service.symbol);
        if(binding.routine.empty())throw HostCallFault("未知的 STL Gamma 入口");
        if(binding.legacy){
            const auto base=msvcp_numeric_lifetime::money_image_address(x86_);
            state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(binding.routine))};
        }else state.rip=resolve("crt",std::string(binding.routine));
        return {};
    }
    if(service.symbol.starts_with("?_Rng_abort@")){
        const auto message=WindowsCall(state,memory,service)(0);
        return nested_continuation(state,memory,"_Rng_abort",
            [this,message](GuestState& cpu,GuestMemory& mem)->service_callback::Task<std::optional<std::uint32_t>>{
                // 使用客體的 stderr，保留 freopen、緩衝與管線語義。
                const auto stream=nested_service(cpu,mem,"crt","__acrt_iob_func",{2});
                (void)co_await service_callback::call(resolve("ucrtbase.dll","fputs").value,{message,stream});
                (void)co_await service_callback::call(resolve("ucrtbase.dll","fputc").value,{'\n',stream});
                co_return invoke_runtime(cpu,mem,{"crt","abort",0});
            });
    }
    if (const auto* entry=crt_nls::binding(service.family,service.symbol)) {
        // 追蹤經過宿主入口時仍使用同一份客體實作，原始 cdecl 呼叫框架完整保留。
        const auto base=msvcp_lockit::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(entry->routine)};
        return std::nullopt;
    }
    auto abi=service;
    if(x86_ && service.symbol=="_Getcoll")abi.arguments=0;
    const WindowsCall arg(state,memory,abi);
    const auto* member=msvcp_locale_vectors::member(service.symbol,x86_);
    const auto name=member?member->helper:service.symbol;
    if(member && name=="localeconv"){
        state.rip=resolve("crt","localeconv");return std::nullopt;
    }
    const bool legacy=runtime_version(service.family)==1;const unsigned p=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(p*8);
    const auto done=[&](std::uint64_t value,bool wide=false)->std::optional<std::uint32_t>{arg.return_to(state,value,wide);return std::nullopt;};
    const auto set_errno=[&](std::uint32_t value){memory.store(GuestAddress{runtime_.errno_cell},32,value);};
    if(service.family=="internal-msvcp-sto"){
        if(name=="FieldCharacter"){
            const auto version=arg(0),width=arg(1),op=arg(3);
            const auto unit=static_cast<unsigned>(arg(2));
            const auto owner=version==80?"msvcr80.dll":version==90?"msvcr90.dll":version==100?"msvcr100.dll":version==110?"msvcr110.dll":version==120?"msvcr120.dll":"ucrtbase.dll";
            const auto handle=selected_crt_locale(threads_.current,owner).address;
            static const CrtLocaleObject classic{};
            const auto& locale=handle?runtime_.crt_locales.at(handle):classic;
            if(op==2){
                const auto& numeric=locale.categories[4];
                if(!numeric.codepage)return done('.');
                const auto radix=windows_crt_numeric(numeric).decimal;
                if(width==2)return done(radix.empty()?'.':radix.front());
                const auto encoded=windows_crt_encode(radix,numeric.codepage);
                return done(encoded && !encoded->empty()?encoded->front():'.');
            }
            const unsigned mask=op==0?8U:0x107U;
            if(width==2)return done((windows_crt_unicode_mask(static_cast<char16_t>(unit))&mask)!=0);
            const auto& category=locale.categories[2];
            return done(category.codepage && unit<256 && (windows_crt_character_table(category).masks[unit+1]&mask));
        }
        // 尾數由最多三個十進位 9 位或十六進位 7 位的字組組成；先精確合併再捨入。
        const auto words=arg(0);
        const int count=static_cast<int>(arg(1));
        if(count<1 || count>3)throw HostCallFault("浮點轉換的尾數字組數超出範圍");
        const auto power=static_cast<std::int32_t>(arg(2));
        const bool hex=arg(3)!=0,single=name=="ConvertSingle";
        const auto exponent=static_cast<std::int32_t>(memory.load(GuestAddress{words},32));
        unsigned __int128 coefficient=0;
        for(int i=1;i<=count;++i)
            coefficient=coefficient*(hex?0x10000000U:1000000000U)+memory.load(GuestAddress{words+4U*static_cast<unsigned>(i)},32);
        char buffer[32];char* digit=buffer+sizeof(buffer);
        do{*--digit=static_cast<char>('0'+coefficient%10);coefficient/=10;}while(coefficient);
        std::string decimal(digit,static_cast<std::size_t>(buffer+sizeof(buffer)-digit));
        decimal+="e"+std::to_string(static_cast<std::int64_t>(power)+(hex?0:exponent));
        static const auto classic=newlocale(LC_NUMERIC_MASK,"C",nullptr);
        if(!classic)throw std::bad_alloc();
        WindowsMathEnvironment environment(x86_?((state.x87_control>>10)&3U)<<13:state.mxcsr);
        double value=single?static_cast<double>(strtof_l(decimal.c_str(),nullptr,classic)):strtod_l(decimal.c_str(),nullptr,classic);
        if(value==0 || std::isinf(value)){
            set_errno(34);
            if(const auto err=arg(4))memory.store(GuestAddress{err},32,1);
        }
        // 十六進位的二進位指數由客體共用 _Dscale 位元運算處理。
        windows_floating_return(state,x86_,value,single);
        windows_commit_math_environment(state,memory,0,x86_,environment);
        return done(0);
    }
    const auto* provider=legacy_decimal::provider(service.family);
    const bool scaled=provider && legacy_decimal::conversion(name);
    const auto* crt=std::ranges::find_if(legacy_decimal::crt_entries,[&](const auto& e){
        return e.name==name && legacy_decimal::exports(service.family,e);
    });
    if(scaled || crt!=std::end(legacy_decimal::crt_entries)){
        const bool wide=!scaled && crt->wide;
        const bool single=scaled && name=="_Stof";
        const auto end=(scaled || crt->with_end)?arg(1):0;
        const auto owner=scaled?provider->crt:service.family;
        const auto handle=(!scaled && crt->localized)?arg(1+crt->with_end):0;
        const auto address=handle?handle:selected_crt_locale(threads_.current,owner).address;
        static const CrtLocaleObject classic{};
        const auto& numeric=address?runtime_.crt_locales.at(address):classic;
        WindowsMathEnvironment environment(x86_?((state.x87_control>>10)&3U)<<13:state.mxcsr);
        const auto source=arg(0);
        const auto parsed=source?legacy_decimal::parse(memory,source,wide?2:1,numeric):legacy_decimal::Parsed{0,0,22};
        if(end)memory.store(GuestAddress{end},bits,parsed.end);
        if(parsed.error || (!wide && (owner=="msvcrt.dll" || owner=="msvcrtd.dll")))set_errno(parsed.error);
        const auto value=scaled?legacy_decimal_scale(parsed.value,static_cast<std::int32_t>(arg(2))):parsed.value;
        windows_floating_return(state,x86_,single?static_cast<double>(static_cast<float>(value)):value,single);
        windows_commit_math_environment(state,memory,0,x86_,environment);
        if(!source && current_invalid_parameter_handler()){
            start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,0);
            return std::nullopt;
        }
        return done(0);
    }
    const auto wrapper = name.starts_with("__crt") || name.starts_with("__vcrt_") || name.starts_with("_To_")
        ? std::find_if(std::begin(crt_wrappers),std::end(crt_wrappers),
                       [&](const CrtWrapper& item){return item.name==name;})
        : std::end(crt_wrappers);
    if (wrapper != std::end(crt_wrappers) && !wrapper->target.empty()) {
        const auto target = resolve("kernel32.dll",wrapper->target);
        // Win64 的同形呼叫與 Win32 的零參數呼叫均可沿用原框架。
        // GetTickCount64 由目標在 Win32 直接寫回 EDX:EAX，保留高 32 位。
        if (!wrapper->reserved && (!x86_ || !wrapper->arguments)) {
            state.rip = target;
            return std::nullopt;
        }
        std::vector<std::uint64_t> arguments(wrapper->arguments + wrapper->reserved,0);
        for (unsigned i=0; i<wrapper->arguments; ++i) arguments[i]=arg(i);
        start_callbacks(state,memory,{{target.value,std::move(arguments)}},Continuation::ReturnCallback);
        return std::nullopt;
    }
    auto& locale=current_crt_locale(state,memory);
    // 值參數：Win32 在堆疊（double 占兩槽），Win64 在與參數序相同的 XMM。
    const auto floating_argument=[&](unsigned index,unsigned width)->std::uint64_t{
        if(x86_)return arg(index);
        std::uint64_t raw=0;for(unsigned b=0;b<width;++b)raw|=std::uint64_t{state.xmm[index][b]}<<(b*8);return raw;
    };
    // locale 向量（_Ctypevec／_Cvtvec 共用開頭）：VC8～VC10 為｛LCID, 碼頁, …｝，msvcp140 為｛碼頁, …, locale 名稱｝；NULL 時取目前 LC_CTYPE。
    const auto vector_category=[&](std::uint64_t vector,unsigned name_offset)->CrtLocaleCategory{
        if(!vector)return locale.categories[2];
        std::optional<CrtLocaleCategory> category;std::uint32_t page=0;
        if(legacy){const auto lcid=static_cast<std::uint32_t>(memory.load(GuestAddress{vector},32));page=static_cast<std::uint32_t>(memory.load(GuestAddress{vector+4},32));category=windows_crt_locale_id(lcid);}
        else {page=static_cast<std::uint32_t>(memory.load(GuestAddress{vector},32));const auto text=name_offset?memory.load(GuestAddress{vector+name_offset},bits):0;
            category=text?windows_crt_locale(read_utf16(memory,GuestAddress{text},255)):CrtLocaleCategory{};}
        if(!category)category=CrtLocaleCategory{};
        // 向量記錄的碼頁優先（例如 ".932"）；C locale 沒有碼頁。
        if(category->codepage && page)if(const auto paged=windows_crt_codepage(page)){category->codepage=page;category->maximum_character_bytes=paged->maximum_character_bytes;category->lead=paged->lead;category->trail=paged->trail;}
        return *category;
    };
    const auto evaluate=[&](auto zero)->std::optional<std::uint32_t>{
        using Value=decltype(zero);using Raw=std::conditional_t<sizeof(Value)==4,std::uint32_t,std::uint64_t>;constexpr bool single=sizeof(Value)==4;
        const auto width=static_cast<std::uint8_t>(sizeof(Value)*8);const auto operation=name.substr(name.starts_with("_F") || name.starts_with("_L")?2:1);
        const auto decode=[](std::uint64_t raw){return std::bit_cast<Value>(static_cast<Raw>(raw));};
        const auto code_result=[&](std::int16_t code){return done(static_cast<std::uint64_t>(static_cast<std::int64_t>(code)));};
        if(operation=="Exp"){
            auto x=decode(memory.load(GuestAddress{arg(0)},width));
            const auto code=msvcp_detail::scaled_exp(x,decode(floating_argument(1,sizeof(Value))),static_cast<int>(static_cast<std::int16_t>(arg(2))));
            memory.store(GuestAddress{arg(0)},width,std::bit_cast<Raw>(x));return code_result(code);
        }
        const auto x=decode(floating_argument(0,sizeof(Value))),y=decode(floating_argument(1,sizeof(Value)));bool range_error=false;
        const auto result=operation=="Cosh"?msvcp_detail::scaled_cosh(x,y,range_error):msvcp_detail::scaled_sinh(x,y,range_error);
        if(range_error)set_errno(34);
        windows_floating_return(state,x86_,static_cast<double>(result),single);return done(0);
    };
    if(name.ends_with("Cosh") || name.ends_with("Sinh") || name.ends_with("Exp"))
        return name.starts_with("_F")?evaluate(float{}):evaluate(double{});
    if(name=="_Getctype" || name=="_Getcvt" || name=="_Getcoll"){
        const bool packed=legacy && name!="_Getctype";
        const bool indirect=member || name=="_Getctype" || (!legacy && (name=="_Getcvt" || !x86_));
        const auto output=indirect?arg(member && !x86_?1:0):0;
        if(packed){
            const auto value=msvcp_locale_vectors::packed(locale.categories[name=="_Getcoll"?1:2]);
            if(!indirect)return done(value,true);
            memory.store(GuestAddress{output},64,value);return done(output);
        }
        if(name=="_Getctype"){msvcp_ctype_vector(state,memory,output,legacy);return done(output);}
        if(name=="_Getcvt"){msvcp_cvt_vector(state,memory,output);return done(output);}
        if(indirect)memory.check(GuestAddress{output},2*p,Access::Write);
        const auto& category=locale.categories[1];
        std::uint64_t text=0;
        if(category.codepage){
            const auto bytes=utf16_bytes(category.name);text=allocate_heap(memory,bytes.size());
            if(text)memory.write(GuestAddress{text},bytes);
        }
        if(!indirect)return done(std::uint64_t{category.codepage}|(text<<32),true);
        memory.fill(GuestAddress{output},0,2*p);
        memory.store(GuestAddress{output},32,category.codepage);memory.store(GuestAddress{output+p},bits,text);
        return done(output);
    }
    if(msvcp_locinfo_calendar::date_order(name,x86_))return done(windows_crt_date_order(locale.categories[5]));
    if(name=="_Getwctype" || name=="_Getwctypes"){
        // GetStringTypeW(CT_CTYPE1) 的分類旗標；_Getwctypes 填滿 [first,last) 對應的陣列並回傳 last。
        if(name=="_Getwctype")return done(static_cast<std::uint16_t>(windows_nls_character_type(static_cast<char16_t>(arg(0)),1)));
        const auto first=arg(0),last=arg(1),output=arg(2);
        const auto distance=x86_?static_cast<std::int32_t>(last-first):static_cast<std::int64_t>(last-first);
        (void)nested_service(state,memory,"kernel32.dll","GetStringTypeW",{1,first,static_cast<std::uint32_t>(distance/2),output});
        return done(last);
    }
    if(name=="_Tolower" || name=="_Toupper"){
        // C locale 只轉換 ASCII；其他 locale 以向量的遮罩表判斷，單一位元組或前導位元組＋尾隨位元組依 locale 轉換大小寫。
        const bool upper=name=="_Toupper";const auto c=static_cast<std::int32_t>(static_cast<std::uint32_t>(arg(0)));const auto category=vector_category(arg(1),3*p);
        if(!category.codepage){if(upper?(c>='a' && c<='z'):(c>='A' && c<='Z'))return done(static_cast<std::uint32_t>(c+(upper?-32:32)));return done(static_cast<std::uint32_t>(c));}
        const auto table=arg(1)?memory.load(GuestAddress{arg(1)+(legacy?8U:p)},bits):0;
        if(c>=0 && c<256){
            const auto mask=table?static_cast<std::uint16_t>(memory.load(GuestAddress{table+static_cast<std::uint64_t>(c)*2},16)):windows_crt_character_table(category).masks[static_cast<std::size_t>(c)+1];
            if(!(mask&(upper?2U:1U)))return done(static_cast<std::uint32_t>(c));
        }
        const auto high=static_cast<std::uint8_t>(static_cast<unsigned>(c)>>8);
        const bool lead=table?(memory.load(GuestAddress{table+high*2U},16)&0x8000U)!=0:category.lead[high];
        std::vector<std::uint8_t> input;if(lead)input={static_cast<std::uint8_t>(c>>8),static_cast<std::uint8_t>(c)};else input={static_cast<std::uint8_t>(c)};
        const auto decoded=windows_crt_decode(input,category.codepage);
        if(decoded.status!=CrtDecodedCharacter::Status::Complete || decoded.character>0xffff)return done(static_cast<std::uint32_t>(c));
        const auto mapped=windows_crt_map_character(static_cast<char16_t>(decoded.character),category,upper);
        const auto encoded=windows_crt_encode(std::u16string_view(&mapped,1),category.codepage);
        if(!encoded || encoded->empty() || encoded->size()>2)return done(static_cast<std::uint32_t>(c));
        return done(encoded->size()==1?(*encoded)[0]:(std::uint32_t{(*encoded)[0]}<<8)|(*encoded)[1]);
    }
    if(name=="_Towlower" || name=="_Towupper"){
        // WEOF 不變；C locale 的 Latin-1 範圍只轉 ASCII，其餘依向量 locale（C locale 時用 Unicode 預設規則）轉換。
        const bool upper=name=="_Towupper";const auto c=static_cast<char16_t>(arg(0));if(c==0xffff)return done(c);
        auto category=vector_category(arg(1),3*p);
        if(!category.codepage){
            if(c<256){if(upper?(c>=u'a' && c<=u'z'):(c>=u'A' && c<=u'Z'))return done(static_cast<char16_t>(upper?c-32:c+32));return done(c);}
            category.name=u"";category.codepage=65001;
        }
        return done(windows_crt_map_character(c,category,upper));
    }
    if(name=="_Wcrtomb" || name=="__Wcrtomb_lk"){
        // C locale 只接受 0～255；其他碼頁與 WideCharToMultiByte(旗標 0) 相同允許 best-fit，用到預設字元時回 -1 並設 EILSEQ。
        const auto output=arg(0);const auto c=static_cast<char16_t>(arg(1));const auto vector=arg(3);
        std::uint32_t page=0;
        if(vector){if(legacy)page=static_cast<std::uint32_t>(memory.load(GuestAddress{vector+4},32));
            else page=memory.load(GuestAddress{vector+8},32)?0U:static_cast<std::uint32_t>(memory.load(GuestAddress{vector},32));}
        else page=locale.categories[2].codepage;
        std::vector<std::uint8_t> bytes;
        if(!page){if(c>255){set_errno(42);return done(UINT32_MAX);}bytes.push_back(static_cast<std::uint8_t>(c));}
        else {const auto encoded=windows_nls_encode(std::u16string_view(&c,1),page,false,"?");
            const auto capacity=vector && !legacy?static_cast<std::int32_t>(memory.load(GuestAddress{vector+4},32)):INT32_MAX;
            if(!encoded || encoded->used_default || encoded->bytes.empty() || capacity<0 ||
               encoded->bytes.size()>static_cast<std::size_t>(capacity)){set_errno(42);return done(UINT32_MAX);}
            bytes=encoded->bytes;}
        if(output)memory.write(GuestAddress{output},bytes);return done(bytes.size());
    }
    if(name=="_To_wide" || name=="_To_byte"){
        // 失敗或超過 260 個單位時與 MultiByteToWideChar／WideCharToMultiByte 相同不寫入完整結果；回傳目的指標。
        const auto output=arg(1);
        if(name=="_To_wide"){
            const auto text=windows_nls_decode(read_ansi(memory,arg(0),65536),process_ansi_codepage(),false);
            if(text && text->size()<260){memory.write(GuestAddress{output},utf16_bytes(*text));}
        }else {
            const auto text=read_utf16(memory,GuestAddress{arg(0)},65536);const auto encoded=windows_nls_encode(text,process_ansi_codepage(),false,"?");
            if(encoded && encoded->bytes.size()<260){auto bytes=encoded->bytes;bytes.push_back(0);memory.write(GuestAddress{output},bytes);}
        }
        return done(output);
    }
    throw HostCallFault("未知的 STL C 輔助匯出");
}
// _Table 複製 LC_CTYPE 的 256 個分類值；配置失敗時借用 CRT 表並清除釋放旗標。
void WindowsServices::msvcp_ctype_vector(GuestState& state,GuestMemory& memory,std::uint64_t output,bool legacy){
    const unsigned p=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(p*8);
    const auto size=legacy?8+2*p:4*p;memory.check(GuestAddress{output},size,Access::Write);
    const auto& locale=current_crt_locale(state,memory);
    const auto& category=locale.categories[2];
    const auto source=crt_locale_pointers(memory,locale,p).pctype;
    const auto table=allocate_heap(memory,512);
    if(table)memory.move(GuestAddress{table},GuestAddress{source},512);
    memory.fill(GuestAddress{output},0,size);
    if(legacy)memory.store(GuestAddress{output},32,category.lcid);
    memory.store(GuestAddress{output+(legacy?4:0)},32,category.codepage);
    const auto slot=output+(legacy?8:p);
    memory.store(GuestAddress{slot},bits,table?table:source);memory.store(GuestAddress{slot+p},32,table?1:0);
    if(!legacy && locale.categories[1].codepage){
        const auto bytes=utf16_bytes(locale.categories[1].name);const auto text=allocate_heap(memory,bytes.size());
        if(text)memory.write(GuestAddress{text},bytes);
        memory.store(GuestAddress{output+3*p},bits,text);
    }
}
// VC11 起的 _Cvtvec｛代碼頁, 最大位元組數, 是否 C locale, 前導位元組位圖 32 位元組｝，與 codecvt facet 保存的欄位相同。
void WindowsServices::msvcp_cvt_vector(GuestState& state,GuestMemory& memory,std::uint64_t output){
    memory.check(GuestAddress{output},44,Access::Write);const auto& category=current_crt_locale(state,memory).categories[2];
    memory.write(GuestAddress{output},msvcp_locale_vectors::conversion(category));
}
}
