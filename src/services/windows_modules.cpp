#include "callback_return_sites.hpp"
#include "visible_processors.hpp"
#include "crt_file_modes.hpp"
#include "crt_lowio_exports.hpp"
#include "crt_ctype_tables.hpp"
#include "msvcp_numeric_lifetime.hpp"
#include "msvcp_launch.hpp"
#include "msvcp_money_ids.hpp"
#include "msvcp_messages.hpp"
#include "msvcp_iostream_construction.hpp"
#include "msvcp_fstream_lifetime.hpp"
#include "msvcp_numpunct_lifetime.hpp"
#include "msvcp_locale_ids.hpp"
#include "msvcp_fstream_access.hpp"
#include "msvcp_classic_locale.hpp"
#include "msvcp_streambuf_vtables.hpp"
#include "msvcp_standard_outputs.hpp"
#include "ansi_codepage.hpp"
#include "x64arm/resource_cache.hpp"
#include "x64arm/startup_profile.hpp"
#include "x64arm/pe_loader.hpp"
#include "../loader/pe_mapping.hpp"
#include "windows_loader_lock.hpp"
#include "procedure_address_cache.hpp"
#include "guest_counted_string.hpp"
#ifdef X64ARM_HOST_SERVICES_TRANSLATION_IMAGE
#include "x64arm/smap.hpp"
#include "msvcp_atexit.hpp"
#endif
#include "crt_library.hpp"
#include "crt_search_guest.hpp"
#include "crt_locale_exports.hpp"
#include "crt_version_exports.hpp"
#include "crt_exit_exports.hpp"
#include "pe_signature.hpp"
#include "builtin_module_resources.hpp"
#include "builtin_provider_families.hpp"
#include "fidelityfx_state.hpp"
#include "xess_state.hpp"
#include "builtin_export_aliases.hpp"
#include "builtin_export_forwarders.hpp"
#include "builtin_numbered_exports.hpp"
#include "msvcp_lockit_exports.hpp"
#include "builtin_export_catalog.hpp"
#include "builtin_constant_exports.hpp"
#include "windows_locale_data.hpp"
#include "msvcp_stringbuf_tables.hpp"
#include "msvcp_standard_init.hpp"
#include "msvcp_num_get_tables.hpp"
#include "builtin_module_data.hpp"
#include "immersive_theme_data.hpp"
#include "atl_runtime_settings.hpp"
#include "builtin_pe_images.hpp"
#include "windows_nt_entry.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/windows_unwind.hpp"
#include "x64arm/windows_api_sets.hpp"
#include "x64arm/windows_sdk_modules.hpp"
#include "x64arm/retained_capacity.hpp"
#include <algorithm>
#include <iterator>
#include <span>
#include <bit>
#include <charconv>
#include <sstream>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace x64arm {
namespace {
// 載入器會逐筆建立 PE 匯出，未載入模組的查詢則使用二分搜尋。兩條路徑應看到相同的入口。
static_assert([] {
    for (const auto table : detail::builtin_forwarder_tables) {
        if (!std::ranges::is_sorted(table, {}, &detail::ForwardedExports::source)) return false;
        for (const auto& forwarder : table)
            if (!std::ranges::is_sorted(forwarder.symbols, {}, &detail::ForwardedExportName::name)) return false;
    }
    return true;
}(), "內建轉送表必須依模組及匯出名稱排序");

struct ModuleError : std::runtime_error {
    std::uint32_t code;
    ModuleError(std::uint32_t value,std::string message):std::runtime_error(std::move(message)),code(value){}
};
void module_event(DiagnosticEvents& events,std::string event){
    static const bool trace=[] {const auto* value=std::getenv("X64ARM_TRACE_MODULES");return value && std::string_view(value)=="1";}();
    // 致命錯誤視窗可能讓客體無法正常退出；診斷模式即時保留失敗原因。
    if(trace)std::fprintf(stderr,"module_event pid=%u %s\n",static_cast<unsigned>(getpid()),event.c_str());
    events.push_back(std::move(event));
}
std::string module_key(std::u16string_view path) {
    auto value=utf16_to_utf8(path);std::replace(value.begin(),value.end(),'/','\\');
    for(auto& c:value)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
    return value;
}
std::string basename(std::string_view path) {return std::string(path.substr(path.find_last_of("\\/")+1));}
// 32 位元程序看到的 C:\Windows\System32 就是 C:\Windows\SysWOW64（WOW64 檔案系統重新導向），兩種完整路徑是同一個系統模組。
// 回傳 System32 寫法的模組鍵；不是 SysWOW64 直屬檔案時為空。
std::string wow64_system_key(std::string_view key) {
    constexpr std::string_view native="c:\\windows\\syswow64\\";
    if(!key.starts_with(native) || key.size()==native.size() || key.find('\\',native.size())!=key.npos)return {};
    return "c:\\windows\\system32\\"+std::string(key.substr(native.size()));
}
bool prefer_application_module(std::string_view name) {
    // 診斷用 provider 選擇：只偏好應用程式隨附的完整 DLL，不混用個別匯出。
    // 後續仍共用搜尋旗標、ACL、架構與簽章政策；未設定時保留既有預設。
    static const auto names=[] {
        std::set<std::string> result;
        const auto* value=std::getenv("X64ARM_APP_LOCAL_DLLS");
        if(!value || !*value)return result;
        std::string_view remaining(value);
        if(remaining.size()>4096)throw ModuleError(87,"X64ARM_APP_LOCAL_DLLS 超過 4096 bytes");
        while(!remaining.empty()) {
            const auto separator=remaining.find_first_of(",;");auto item=remaining.substr(0,separator);
            while(!item.empty() && (item.front()==' ' || item.front()=='\t'))item.remove_prefix(1);
            while(!item.empty() && (item.back()==' ' || item.back()=='\t'))item.remove_suffix(1);
            std::string key(item);for(auto& c:key)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
            if(key.size()>128 || !key.ends_with(".dll") || key.size()==4 ||
               !std::all_of(key.begin(),key.end(),[](char c){return (c>='a' && c<='z') || (c>='0' && c<='9') || c=='_' || c=='-' || c=='.';}))
                throw ModuleError(87,"X64ARM_APP_LOCAL_DLLS 只接受以逗號分隔的 DLL 檔名");
            result.insert(std::move(key));if(result.size()>32)throw ModuleError(87,"X64ARM_APP_LOCAL_DLLS 超過 32 個模組");
            if(separator==remaining.npos)break;remaining.remove_prefix(separator+1);
        }
        return result;
    }();
    return names.contains(std::string(name));
}
bool diagnostic_system_import(std::string_view dll) {
    const auto key=module_key(utf8_to_utf16(dll));
    // 限裸 provider 名稱；路徑相依、應用程式 DLL 與 LoadLibrary 仍依實際檔案載入。
    return windows_sdk_import_module(key);
}
std::u16string directory(std::u16string_view path) {
    const auto at=path.find_last_of(u"\\/");return at==path.npos?std::u16string{}:std::u16string(path.substr(0,at+1));
}
std::string read_string(const GuestMemory& memory,std::uint64_t at) {
    std::string value;for(unsigned n=0;n<32768;++n){const auto c=memory.load(GuestAddress{at+n},8);if(!c)return value;value+=static_cast<char>(c);}
    throw HostCallFault("模組名稱缺少終止字元");
}
std::u16string read_name(const GuestMemory& memory,std::uint64_t at,bool wide) {return wide?read_utf16(memory,GuestAddress{at}):utf8_to_utf16(read_string(memory,at));}
struct BuiltinImage {
    std::vector<std::uint8_t> bytes;
    std::size_t code{}, code_end{}, entry{}, writable{}, resource{}, provider_data{},provider_data_size{},method_code{},method_cells{};
    std::map<std::string,std::uint32_t> names;
    std::map<std::uint32_t,std::uint32_t> ordinals;
    std::map<std::uint32_t,std::string> forwarders;
    struct ReturnSite {callback_return_sites::Kind kind;std::uint64_t site,target;};
    std::vector<ReturnSite> return_sites;
};
struct BuiltinSystemCall {
    std::uint32_t id{};
    std::uint16_t stack_bytes{};
};
struct WritableExport {
    std::string_view x86_name,x64_name;
    std::uint64_t value{};
    std::string_view initializer_module{},initializer_symbol{};
    bool copy_pointer_value{};
};
std::span<const WritableExport> builtin_writable_exports(std::string_view module,bool x86){
    static constexpr WritableExport legacy_crt[]{
        {"_aexit_rtn_dll","",0,"msvcrt.dll","_exit"},
        {"_basemajor_dll","",0},
        {"_baseminor_dll","",0},
        {"_cpumode_dll","",1},
        {"_osmode_dll","",1},
    };
    if(module=="crtdll.dll")return legacy_crt;
    const auto make_tables=[](bool win32) {
        using namespace msvcp_locale_ids;
        std::map<std::string_view,std::vector<WritableExport>> result;
        for(const auto dll:{"msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll"}){
            if(win32 || msvcp_position_cells::has_accessors(dll))
                result[dll].push_back({msvcp_position_cells::position_zero.cell32,msvcp_position_cells::position_zero.cell64});
        }
        for(const auto& owner:crt_exit_exports::providers){
            const auto name=crt_exit_exports::hook(owner.module,win32);
            if(!name.empty())result[owner.module].push_back({name,name,0,owner.module,"_exit"});
        }
        // 初始環境的指標值放在 DLL 的可寫區段，具名 IAT、EAT 與 GetProcAddress 共用位址。
        result["ucrtbase.dll"].push_back({"__dcrt_initial_narrow_environment","__dcrt_initial_narrow_environment",
                                          0,"msvcrt.dll","__initenv",true});
        for(const auto& owner:crt_token::providers){
            if(!crt_ctype_tables::owns(owner) || (!win32 && owner.module=="msvcrtd.dll"))continue;
            for(const auto name:{"_pctype","_pwctype"})result[owner.module].push_back({name,name});
        }
        if(win32){
            for(const auto module:crt_file_modes::legacy)result[module].push_back({"_fileinfo",""});
            result[crt_file_modes::debug].push_back({"_fmode","",0x4000});
            result[crt_file_modes::debug].push_back({"_commode",""});
            result["msvcrtd.dll"].push_back({"_crtBreakAlloc","",UINT32_MAX});
            result["msvcrtd.dll"].push_back({"_crtDbgFlag","",1});
            result["msvcrtd.dll"].push_back({"_crtAssertBusy","",UINT32_MAX});
        }
        for(auto family:{"msvcp90.dll","msvcp100.dll","msvcp110.dll","msvcp120.dll","msvcp140.dll"})
            result[family].push_back({"?_Raise_handler@std@@3P6AXABVexception@stdext@@@ZA",
                                      "?_Raise_handler@std@@3P6AXAEBVexception@stdext@@@ZEA"});
        const auto append=[&](std::string_view family,const auto& names){
            for(auto name:names){
                unsigned initial=family=="msvcp110.dll"?compact_classic_id(name):0;
                if(family=="msvcp100.dll"){
                    if(name=="?id@?$ctype@G@std@@2V0locale@2@A")initial=1;
                    if(name=="?id@?$codecvt@GDH@std@@2V0locale@2@A")initial=2;
                }
                result[family].push_back({name,name,initial});
            }
        };
        for(auto family:legacy_modules){
            if(win32 || (family!="msvcp70.dll" && family!="msvcp71.dll"))
                for(auto count:{msvcp_standard_init::narrow_count,msvcp_standard_outputs::wide_count})
                    result[family].push_back({count,count,UINT32_MAX});
            result[family].push_back({msvcp_classic::classic_cell[0],msvcp_classic::classic_cell[1]});
            if(family=="msvcp60.dll"){
                result[family].push_back({msvcp_classic::current_cell[0],msvcp_classic::current_cell[1]});
                if(!win32)result[family].push_back({msvcp_ctype_lifetime::cltab[0],msvcp_ctype_lifetime::cltab[1]});
            }
            result[family].push_back({counter,counter,family=="msvcp110.dll"?8U:family=="msvcp100.dll"?2U:0U});
            append(family,vc6_facets);
            if(family!="msvcp60.dll")append(family,wide_facets);
        }
        for(auto family:{"msvcp120.dll","msvcp140.dll"}){
            auto& data=result[family];
            const bool vc12=std::string_view(family)=="msvcp120.dll";
            data.push_back({msvcp_classic::classic_cell[0],msvcp_classic::classic_cell[1]});
            constexpr unsigned money_start=classic_cell_count+msvcp_messages::ids.size();
            data.push_back({counter,counter,money_start+msvcp_money::facet_count-1});
            for(const auto& entries:{std::span<const std::string_view>(classic_symbols),std::span<const std::string_view>(deferred_symbols)}){
                for(const auto symbol:entries){
                    const auto name=modern_symbol(symbol,vc12);
                    data.push_back({name,name,compact_classic_id(symbol)});
                }
            }
            for(unsigned kind=0;kind<msvcp_messages::ids.size();++kind){
                const auto id=msvcp_messages::ids[kind];
                data.push_back({id,id,classic_cell_count+kind});
            }
            for(unsigned kind=0;kind<msvcp_money::punct_ids.size();++kind)for(unsigned international=0;international<2;++international){
                const auto id=msvcp_money::punct_ids[kind][international];
                data.push_back({id,id,money_start+msvcp_money::punct_index(kind,international)});
            }
            for(unsigned output=0;output<msvcp_money::io_ids.size();++output)
                for(unsigned kind=0;kind<msvcp_money::io_ids[output].size();++kind){
                    const auto id=msvcp_money::io_ids[output][kind];
                    data.push_back({id,id,money_start+msvcp_money::io_index(output,kind)});
                }
            append(family,modern_ushort);
        }
        for(auto dll:{"msvcp120.dll","msvcp140.dll"}){
            for(auto counter:{msvcp_standard_init::narrow_count,msvcp_standard_outputs::wide_count,msvcp_standard_outputs::ushort_count})
                result[dll].push_back({counter,counter,UINT32_MAX});
        }
        for(auto dll:msvcp_standard_outputs::modules){
            if(dll=="msvcp60.dll")continue;
            for(const auto& stream:msvcp_standard_outputs::streams(dll,win32))
                result[dll].push_back({stream.pointer32,stream.pointer64,0,dll,stream.object});
        }
        for(const auto& module:msvcp_lockit::modules)if(!module.managed && module.name!="msvcp_win.dll" && module.name!="msvcp120_app.dll")
            result[module.name].push_back({msvcp_ios_words::index,msvcp_ios_words::index});
        for(const auto& e:msvcp_filebuf::initializers())if(e.win32==win32)
            result[e.dll].push_back({e.cell,e.cell});
        result["msvcp_win.dll"].push_back({time_get_ushort,time_get_ushort});
        append(satellite,unicode_facets);
        for(auto family:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll"}){
            if(!win32 && (std::string_view(family)=="msvcp70.dll" || std::string_view(family)=="msvcp71.dll"))continue;
            const unsigned kinds=std::string_view(family)=="msvcp60.dll"?2U:3U;
            append(family,std::span(msvcp_messages::ids).first(kinds));
            for(unsigned kind=0;kind<kinds;++kind)append(family,msvcp_money::punct_ids[kind]);
        }
        for(auto dll:msvcp_standard_outputs::modules)
            if(!msvcp_standard_outputs::streams(dll,win32).empty())
                result[dll].push_back({msvcp_standard_outputs::sync_flag,msvcp_standard_outputs::sync_flag,1});
        // VC11、VC12 匯出可寫的空類別物件，每個實例各有身分；App 版沿用 PE 轉送。
        // MSVC 用 0～9 編碼樣板整數 1～10，其餘為 A～P 表示的十六進位數字加結尾 @。
        static const auto placeholders=[] {
            std::array<std::string,20> names;
            constexpr std::string_view encodings[]{"0","1","2","3","4","5","6","7","8","9",
                "L@","M@","N@","O@","P@","BA@","BB@","BC@","BD@","BE@"};
            for(unsigned i=0;i<names.size();++i)
                names[i]="?_"+std::to_string(i+1)+"@placeholders@std@@3V?$_Ph@$0"+std::string(encodings[i])+"@2@A";
            return names;
        }();
        for(auto dll:{"msvcp110.dll","msvcp120.dll"})
            for(const auto& name:placeholders)result[dll].push_back({name,name});
        return result;
    };
    static const auto pe32=make_tables(true),pe64=make_tables(false);
    const auto& tables=x86?pe32:pe64;
    const auto found=tables.find(detail::builtin_provider_family(module));
    if(found!=tables.end())return found->second;
    return {};
}
std::uint32_t builtin_ordinal(std::string_view symbol){
    if(!symbol.starts_with('#'))return 0;
    std::uint32_t ordinal=0;
    const auto end=symbol.data()+symbol.size();
    const auto parsed=std::from_chars(symbol.data()+1,end,ordinal);
    if(parsed.ec!=std::errc{} || parsed.ptr!=end || !ordinal || ordinal>65535)
        throw ModuleError(87,"內建 DLL 匯出序號不合法");
    return ordinal;
}
struct BuiltinLayout {std::size_t first_slot,slots,pointer_rva;bool distinct_exports;};
const auto& builtin_layouts(){
    static const auto bases=[] {
        const auto& catalog=detail::builtin_export_catalog();
        std::set<std::string> names{"kernel32.dll","wsock32.dll","riched20.dll","riched32.dll"};
        // 保留原有位址槽，轉向開關不應改變後續 DLL 的映像基址。
        names.emplace(detail::xaudio_redist);
        names.emplace(msvcp_locale_ids::satellite);
        for(const auto name:modern_crt_libraries)names.emplace(name);
        for(const auto name:legacy_crt_libraries)names.emplace(name);
        for(const auto table:detail::builtin_forwarder_tables)
            for(const auto& forwarder:table)names.emplace(forwarder.source);
        for(const auto& [family,exports]:catalog){(void)exports;
            if(family.ends_with(".dll") || family.ends_with(".drv") || family.ends_with(".ocx") ||
               family.ends_with(".cpl") || family.ends_with(".acm") || family.ends_with(".exe") ||
               family.ends_with(".exe16") || family.ends_with(".sys"))names.emplace(family);
        }
        std::map<std::string,BuiltinLayout> result;std::size_t next=0;
        const auto align=[](std::size_t value){return (value+4095)&~std::size_t{4095};};
        for(const auto& name:names){
            // 一般 DLL 直接借用已排序的目錄。只有真正跨家族時才需要合併名稱。
            std::span<const std::string_view> symbols;
            std::vector<std::string_view> merged;
            const auto add=[&](std::string_view family){
                const auto found=catalog.find(family);
                if(found==catalog.end() || found->second.empty())return;
                const auto& extra=found->second;
                if(symbols.empty()){symbols=extra;return;}
                std::vector<std::string_view> next_symbols;
                next_symbols.reserve(symbols.size()+extra.size());
                std::ranges::set_union(symbols,extra,std::back_inserter(next_symbols));
                merged=std::move(next_symbols);
                symbols=merged;
            };
            const auto provider=detail::builtin_provider_family(windows_module_host(name));
            add(provider);
            if(provider=="kernelbase.dll")add("kernel32.dll");
            const auto common=symbols.size();
            if(provider!=name)add(name);
            const bool distinct_exports=symbols.size()!=common;
            if(crt_library(name))add("crt");
            std::size_t named=0,strings=0,ordinal_max=0;
            for(const auto& symbol:symbols){
                if(const auto ordinal=builtin_ordinal(symbol))ordinal_max=std::max<std::size_t>(ordinal_max,ordinal);
                else {++named;strings+=symbol.size()+1;}
            }
            if(const auto shared=catalog.find(provider);distinct_exports && shared!=catalog.end()){
                // 共用函式用標準 PE 轉送保持 GetProcAddress 位址相同。預留 DLL.名稱的字串空間。
                for(const auto& symbol:shared->second)if(!symbol.starts_with('#'))strings+=provider.size()+symbol.size()+2;
            }
            const auto constants=detail::builtin_constant_exports(name);
            for(const auto& value:constants){++named;strings+=value.name.size()+1;}
            const auto blocks=detail::builtin_readonly_blocks(name);
            for(const auto& value:blocks){++named;strings+=value.name.size()+1;}
            // 未解析項目與共用入口可能縮小映像；使用完整名稱集合的上限，涵蓋稀疏序號留下的 EAT 空位。
            const auto texts=msvcp_num_get::tables(name);
            for(const auto& entry:texts){++named;strings+=1+std::max(entry.name.x86.size(),entry.name.x64.size());}
            for(const auto& stream:msvcp_standard_outputs::streams(name,true)){++named;strings+=stream.object.size()+1;}
            const auto pointers=builtin_writable_exports(name,true);
            for(const auto& pointer:pointers){++named;strings+=1+std::max(pointer.x86_name.size(),pointer.x64_name.size());}
            const auto locale_fields=crt_locale_exports::exports(name,true);
            for(const auto& field:locale_fields){++named;strings+=field.name.size()+1;}
            for(const auto& field:crt_lowio_exports::exports(name,true)){++named;strings+=field.name.size()+1;}
            const auto version_fields=crt_version_exports::exports(name,true);
            for(const auto& field:version_fields){++named;strings+=field.name.size()+1;}
            for(const auto& forwarder:detail::builtin_forwarders(name)){
                // 純序號轉送只占 EAT 槽與目標字串，兩種 ABI 使用同一組容量上限。
                for(const auto& symbol:forwarder.symbols){
                    if(const auto ordinal=builtin_ordinal(symbol.name))ordinal_max=std::max<std::size_t>(ordinal_max,ordinal);
                    else {++named;strings+=symbol.name.size()+1;}
                    strings+=symbol.destination().size()+forwarder.target.size()+2;
                }
            }
            if(msvcp_launch::owner(name)){++named;strings+=msvcp_launch::table.size()+1;}
            const auto facet_tables=msvcp_facet_tables::own_tables(name);
            for(auto symbol:facet_tables){++named;strings+=symbol.size()+1;}
            const auto stream_tables=msvcp_streambuf::own_table_symbols(name);
            for(const auto symbol:stream_tables){++named;strings+=symbol.size()+1;}
            if(name=="msvcp80.dll")for(const auto symbol:msvcp_streambuf::table_symbols){
                ++named;strings+=2*symbol.size()+sizeof("msvcp90.dll.");
            }
            if(const auto target=msvcp_iostream::forwarded_provider(name);!target.empty())
                for(const auto& member:msvcp_iostream::bound_members())if(member.type->dll==target){++named;strings+=member.name.size()*2+target.size()+3;}
            for(const auto& symbol:msvcp_iostream::tables(name)){++named;strings+=symbol.size()+1;}
            for(const auto& symbol:msvcp_fstream::tables(name)){++named;strings+=symbol.size()+1;}
            for(const auto symbol:msvcp_filebuf::tables(name)){++named;strings+=symbol.size()+1;}
            for(const auto& symbol:msvcp_stringbuf::own_tables(name)){++named;strings+=symbol.size()+1;}
            const auto functions=std::max(ordinal_max,detail::builtin_data_or_forwarder_ordinals(name).size())+named;
            const auto code=align((constants.empty() && blocks.empty() && texts.empty() && stream_tables.empty() && facet_tables.empty()?4096:4096+msvcp_iostream::readonly_size(name))+40+functions*4+named*6+name.size()+1+strings);
            const auto code_end=align(code+symbols.size()*32U+(msvcp_atexit::module(name,true)?5U:0U))+detail::builtin_method_code_size(name);
            const bool writable=!pointers.empty() || !locale_fields.empty() || !version_fields.empty() ||
                crt_exit_exports::provider(name) || atl::has_registration_state(name);
            const auto resource=code_end+(name=="ntdll.dll" || writable?4096:0)+detail::builtin_module_data_capacity(name)+detail::builtin_method_cells_size(name);
            const auto bytes=align(resource+builtin_module_resources(name,static_cast<std::uint32_t>(resource)).size());
            const auto span=std::max<std::size_t>(1,(bytes+windows_address_layout::module_stride-1)/windows_address_layout::module_stride);
            // 每個 PE 映像必須完整落在同一個連續配置區。
            if(next<windows_address_layout::primary_module_slots && span>windows_address_layout::primary_module_slots-next)
                next=windows_address_layout::primary_module_slots;
            result.emplace(name,BuiltinLayout{next,span,writable?code_end:0,distinct_exports});next+=span;
        }
        return result;
    }();
    return bases;
}
BuiltinImage builtin_headers(std::uint64_t base,std::string_view name,bool x86,std::size_t pointer_rva,const std::map<std::string,std::uint64_t>& targets,const std::map<std::uint64_t,BuiltinSystemCall>& system_calls,std::uint64_t x86_transition,
                             const std::map<std::string,std::string>& forwarded_exports,bool direct_crt_queries,
                             const std::array<std::uint32_t,5>& version_values,unsigned processor_count,std::uint64_t module_entry) {
    // PE 的 RVA 僅 32 位元；模組內的實際唯讀跳躍入口轉接至既有 API gateway，
    // 保留所有參數／暫存器與回傳框架；資料匯出另置於唯讀區段。
    std::map<std::uint32_t,std::uint64_t> ordinals;
    std::map<std::uint64_t,std::uint32_t> assigned;
    for(const auto& [symbol,target]:targets)if(const auto ordinal=builtin_ordinal(symbol)){
        ordinals.emplace(ordinal,target);assigned.try_emplace(target,ordinal);
    }
    std::map<std::uint32_t,std::string> forwarders;
    for(const auto& [symbol,destination]:forwarded_exports)if(const auto ordinal=builtin_ordinal(symbol)){
        if(ordinals.contains(ordinal) || !forwarders.emplace(ordinal,destination).second)
            throw ModuleError(193,"內建 DLL 轉送序號重複");
    }
    std::map<std::string,std::uint32_t> names;
    const auto numbered=detail::builtin_numbered_exports(name);
    const auto fixed_rvas=detail::builtin_data_or_forwarder_ordinals(name);
    unsigned next=static_cast<unsigned>(std::max({std::size_t{1},numbered.size(),fixed_rvas.size()}));
    const auto next_ordinal=[&]{
        while(ordinals.contains(next) || forwarders.contains(next))++next;
        if(next>65535)throw ModuleError(8,"內建 DLL 匯出過多");
        return next++;
    };
    const auto fixed_or_next_ordinal=[&](std::string_view symbol){
        const auto found=std::ranges::find(fixed_rvas,symbol);
        if(found==fixed_rvas.end())return next_ordinal();
        const auto ordinal=static_cast<unsigned>(found-fixed_rvas.begin());
        if(ordinals.contains(ordinal) || forwarders.contains(ordinal))throw ModuleError(193,"內建 DLL 固定序號與其他匯出重複");
        return ordinal;
    };
    for(unsigned ordinal=1;ordinal<numbered.size();++ordinal)
        if(ordinals.contains(ordinal) || forwarders.contains(ordinal))names.emplace(std::string(numbered[ordinal]),ordinal);
    for(const auto& [symbol,target]:targets)if(!symbol.starts_with('#')){
        auto found=assigned.find(target);
        if(found==assigned.end()){
            const auto ordinal=next_ordinal();
            ordinals.emplace(ordinal,target);found=assigned.emplace(target,ordinal).first;
        }
        names.emplace(symbol,found->second);
    }
    const auto constants=detail::builtin_constant_exports(name);std::map<std::uint32_t,std::uint32_t> data_ordinals;
    for(std::size_t i=0;i<constants.size();++i){
        if(!(constants[i].architectures&(x86?1U:2U)))continue;
        const auto ordinal=next_ordinal();
        if((i+1)*8>4096 || !names.emplace(constants[i].name,ordinal).second)throw ModuleError(8,"內建 DLL 常數匯出超過容量或重複");
        data_ordinals.emplace(ordinal,detail::builtin_constant_rva+static_cast<std::uint32_t>(i*8));
    }
    // 結構與查找表接在純量常數之後，後面的文字表沿用相同的大小計算。
    const auto blocks=detail::builtin_readonly_blocks(name);const auto block_base=constants.size()*8;
    auto block_end=block_base;
    for(const auto& block:blocks){
        const auto ordinal=fixed_or_next_ordinal(block.name);
        if(!names.emplace(block.name,ordinal).second)throw ModuleError(8,"內建 DLL 結構資料匯出重複");
        data_ordinals.emplace(ordinal,detail::builtin_constant_rva+static_cast<std::uint32_t>(block_end));
        block_end+=block.storage_size();
    }
    const auto stream_tables=msvcp_streambuf::own_table_symbols(name);
    const auto texts=msvcp_num_get::tables(name);
    const auto text_base=block_end;
    const auto text_size=texts.empty()?0:texts.back().offset+texts.back().bytes.size()+1;
    if(text_base+text_size>4096)throw ModuleError(8,"內建 DLL 唯讀資料匯出超過容量");
    for(const auto& entry:texts){
        const auto symbol=entry.name.symbol(x86);
        const auto ordinal=fixed_or_next_ordinal(symbol);
        if(!names.emplace(symbol,ordinal).second)throw ModuleError(8,"內建 DLL 唯讀資料匯出重複");
        data_ordinals.emplace(ordinal,detail::builtin_constant_rva+static_cast<std::uint32_t>(text_base+entry.offset));
    }
    const auto facet_tables=msvcp_facet_tables::own_tables(name);
    if(msvcp_launch::owner(name)){
        const unsigned start=msvcp_facet_tables::basic_ios_area-16;
        if(text_base+text_size>start)throw ModuleError(8,"_Pad 虛擬表與唯讀資料重疊");
        const std::string symbol(msvcp_launch::table);
        const auto ordinal=fixed_or_next_ordinal(symbol);
        if(!names.emplace(symbol,ordinal).second)throw ModuleError(8,"_Pad 虛擬表重複匯出");
        data_ordinals.emplace(ordinal,detail::builtin_constant_rva+start+(x86?4U:8U));
    }
    const auto first_facet=(name=="msvcp_win.dll" || name=="msvcp120_app.dll")?msvcp_time_lifetime::table_area:
        msvcp_detail::stream_version(name)<=90?msvcp_facet_tables::collate_area:msvcp_facet_tables::basic_ios_area;
    if(!facet_tables.empty() && text_base+text_size>first_facet)
        throw ModuleError(8,"facet 虛擬表與其他唯讀資料重疊");
    for(auto symbol:facet_tables){
        const auto ordinal=fixed_or_next_ordinal(symbol);
        if(!names.emplace(symbol,ordinal).second)throw ModuleError(8,"facet 虛擬表匯出重複："+std::string(name)+"!"+std::string(symbol));
        data_ordinals.emplace(ordinal,detail::builtin_constant_rva+msvcp_facet_tables::table_offset(symbol,x86?4:8,name));
    }
    if(!stream_tables.empty() && text_base+text_size>msvcp_streambuf::table_area)
        throw ModuleError(8,"內建串流虛擬表與其他資料重疊");
    for(unsigned i=0;i<stream_tables.size();++i){
        const auto ordinal=next_ordinal();
        if(!names.emplace(stream_tables[i],ordinal).second)throw ModuleError(8,"串流虛擬表匯出重複或超過容量");
        data_ordinals.emplace(ordinal,detail::builtin_constant_rva+msvcp_streambuf::table_offset(i,x86?4U:8U));
    }
    const auto ios_streams=msvcp_iostream::tables(name);
    for(unsigned i=0;i<ios_streams.size();++i){
        const auto ordinal=fixed_or_next_ordinal(ios_streams[i]);
        if(!names.emplace(ios_streams[i],ordinal).second)throw ModuleError(8,"基本串流虛擬表匯出重複");
        data_ordinals.emplace(ordinal,detail::builtin_constant_rva+msvcp_iostream::table_offset(i,x86?4U:8U));
    }
    const auto file_streams=msvcp_fstream::tables(name);
    for(unsigned i=0;i<file_streams.size();++i){
        const auto ordinal=fixed_or_next_ordinal(file_streams[i]);
        if(!names.emplace(file_streams[i],ordinal).second)throw ModuleError(8,"檔案串流虛擬表匯出重複");
        data_ordinals.emplace(ordinal,detail::builtin_constant_rva+msvcp_fstream::table_offset(i,x86?4U:8U));
    }
    const auto file_tables=msvcp_filebuf::tables(name);
    for(unsigned i=0;i<file_tables.size();++i){
        const std::string symbol(file_tables[i]);
        const auto ordinal=fixed_or_next_ordinal(symbol);
        if(!names.emplace(symbol,ordinal).second)throw ModuleError(8,"filebuf 虛擬表匯出重複");
        data_ordinals.emplace(ordinal,detail::builtin_constant_rva+msvcp_filebuf::table_offset(i,x86?4U:8U));
    }
    const auto derived_tables=msvcp_stringbuf::own_tables(name);
    for(unsigned i=0;i<derived_tables.size();++i){
        const auto ordinal=fixed_or_next_ordinal(derived_tables[i]);
        if(!names.emplace(derived_tables[i],ordinal).second)throw ModuleError(8,"stringbuf 虛擬表匯出重複");
        data_ordinals.emplace(ordinal,detail::builtin_constant_rva+msvcp_stringbuf::table_offset(i,x86?4U:8U));
    }
    const auto pointers=builtin_writable_exports(name,x86);
    for(std::size_t i=0;i<pointers.size();++i){
        const auto ordinal=next_ordinal();
        const std::string symbol(x86?pointers[i].x86_name:pointers[i].x64_name);
        if((i+1)*8>4096 || !names.emplace(symbol,ordinal).second)
            throw ModuleError(8,"內建 DLL 可寫指標匯出超過容量或重複");
        data_ordinals.emplace(ordinal,static_cast<std::uint32_t>(pointer_rva+i*8));
    }
    const auto outputs=msvcp_standard_outputs::streams(name,x86);
    if(!outputs.empty() && pointers.size()*8>msvcp_standard_outputs::objects_offset)
        throw ModuleError(8,"標準串流物件與可寫指標區重疊");
    for(unsigned i=0;i<outputs.size();++i){
        const auto ordinal=next_ordinal();
        if(!names.emplace(outputs[i].object,ordinal).second)throw ModuleError(8,"標準串流物件匯出重複");
        data_ordinals.emplace(ordinal,static_cast<std::uint32_t>(pointer_rva+msvcp_standard_outputs::object_offset(i)));
    }
    const auto locale_fields=crt_locale_exports::exports(name,x86);
    const auto locale_rva=pointer_rva+pointers.size()*8;
    if(!locale_fields.empty() && pointers.size()*8+sizeof(crt_locale_exports::Data)>4096)
        throw ModuleError(8,"CRT 地區資料超過內建 DLL 可寫區段");
    for(const auto& field:locale_fields){
        const auto ordinal=fixed_or_next_ordinal(field.name);
        if(!names.emplace(field.name,ordinal).second)throw ModuleError(8,"CRT 地區資料匯出重複");
        data_ordinals.emplace(ordinal,static_cast<std::uint32_t>(locale_rva+field.offset));
    }
    const auto version_fields=crt_version_exports::exports(name,x86);
    const auto version_rva=locale_rva+(locale_fields.empty()?0:sizeof(crt_locale_exports::Data));
    const auto lowio_fields=crt_lowio_exports::exports(name,x86);
    if(!lowio_fields.empty() && version_rva+version_fields.size()*4>pointer_rva+crt_lowio_exports::invalid.offset)
        throw ModuleError(8,"CRT 檔案描述元資料與版本欄位重疊");
    for(const auto& field:lowio_fields){
        const auto ordinal=fixed_or_next_ordinal(field.name);
        if(!names.emplace(field.name,ordinal).second)throw ModuleError(8,"CRT 檔案描述元資料匯出重複");
        data_ordinals.emplace(ordinal,static_cast<std::uint32_t>(pointer_rva+field.offset));
    }
    if(crt_exit_exports::provider(name) && version_rva+version_fields.size()*4>pointer_rva+crt_exit_exports::state_offset)
        throw ModuleError(8,"CRT 版本資料與退出表重疊");
    if(!version_fields.empty() && version_rva+version_fields.size()*4>pointer_rva+4096)
        throw ModuleError(8,"CRT 版本資料超過可寫區段");
    for(const auto& field:version_fields){
        const auto ordinal=fixed_or_next_ordinal(field.name);
        if(!names.emplace(field.name,ordinal).second)throw ModuleError(8,"CRT 版本資料匯出重複");
        data_ordinals.emplace(ordinal,static_cast<std::uint32_t>(version_rva+field.offset()));
    }
    for(const auto& [symbol,destination]:forwarded_exports)if(!symbol.starts_with('#')){
        if(const auto named=names.find(symbol);named!=names.end()){
            const auto bound=forwarders.find(named->second);
            if(bound!=forwarders.end() && bound->second==destination)continue;
            throw ModuleError(193,"內建 DLL 的具名轉送與既有序號衝突");
        }
        const auto ordinal=fixed_or_next_ordinal(symbol);
        if(!names.emplace(symbol,ordinal).second)throw ModuleError(8,"內建 DLL 轉送匯出超過容量或重複");
        forwarders.emplace(ordinal,destination);
    }
    const bool constant_data=!constants.empty() || !blocks.empty() || !texts.empty() || !stream_tables.empty() || !facet_tables.empty();
    const std::size_t count=std::max({ordinals.empty()?0:ordinals.rbegin()->first,data_ordinals.empty()?0:data_ordinals.rbegin()->first,
                                      forwarders.empty()?0:forwarders.rbegin()->first});
    constexpr std::size_t nt=0x80,optional=nt+24;
    const bool user_dispatch=name=="ntdll.dll" && !x86 && targets.contains("KiUserExceptionDispatcher");
    const std::size_t edata=constant_data?4096+msvcp_iostream::readonly_size(name):4096;
    const auto functions=edata+40,names_at=functions+count*4,indices=names_at+names.size()*4,dll_name=indices+names.size()*2;
    auto strings_end=dll_name+name.size()+1;for(const auto& [symbol,ordinal]:names){(void)ordinal;strings_end+=symbol.size()+1;}
    for(const auto& [ordinal,destination]:forwarders){(void)ordinal;strings_end+=destination.size()+1;}
    const auto code=(strings_end+4095)&~std::size_t{4095};
    // x64 每槽 32 bytes：NT 系統呼叫含 int 2e 備援，普通函式容納 8-byte
    // 無副作用入口與間接尾跳躍；x86 仍使用 16-byte 槽。
    const std::size_t stride=x86 && version_fields.empty()?16:32;
    const auto after_exports=code+assigned.size()*stride;
    // 回呼與執行緒常式的返回跳板（callback_return_sites.hpp）：放在匯出槽與模組進入點之後，
    // 間接跳到引擎回呼頁的同一入口；x86_transition 是回呼頁 +0xf8。
    const auto callback_page=x86_transition-0xf8;
    std::vector<std::pair<callback_return_sites::Kind,std::uint64_t>> return_targets;
    if(!assigned.empty() && name=="ntdll.dll"){
        // 回呼返回、執行緒初始 RIP（RtlUserThreadStart 的角色）與內部工作執行緒的起始位址（執行緒池工作者常式的角色）。
        return_targets.emplace_back(callback_return_sites::Kind::Callback,callback_page);
        return_targets.emplace_back(callback_return_sites::Kind::ThreadStart,callback_page+0x40);
        return_targets.emplace_back(callback_return_sites::Kind::WorkerStart,callback_page+0x40);
    }
    if(!assigned.empty() && name=="kernel32.dll")return_targets.emplace_back(callback_return_sites::Kind::Thread,callback_page+0x30);
    const auto return_sites_at=(after_exports+(module_entry?5U:0U)+15)&~std::size_t{15};
    // COM 方法的公開入口自成整頁，放在程式區段最後。
    const auto methods_at=((return_targets.empty()?after_exports+(module_entry?5U:0U):return_sites_at+return_targets.size()*16)+4095)&~std::size_t{4095};
    const auto code_end=methods_at+detail::builtin_method_code_size(name);
    // 採 PE 的程式碼、可寫資料、資源順序，資料位於程式碼之後，資源保留獨立唯讀頁。
    const auto writable=pointer_rva?pointer_rva:code_end;
    if(writable<code_end)throw ModuleError(8,"內建 DLL 程式區段超過可寫資料配置");
    const bool writable_data=pointer_rva || user_dispatch;
    const auto provider_at=writable+(writable_data?4096:0);
    const auto dbcs=name=="ntoskrnl.exe"?windows_nls_dbcs_offsets(process_ansi_codepage()):std::span<const std::uint16_t>{};
    const auto method_cells=detail::builtin_method_cells_size(name);
    const auto provider_size=method_cells+(name=="ntoskrnl.exe"?(dbcs.size_bytes()+4095)&~std::size_t{4095}:detail::builtin_module_data_capacity(name));
    const auto resource_at=provider_at+provider_size;
    const auto resource=builtin_module_resources(name,static_cast<std::uint32_t>(resource_at));
    const auto size=(resource_at+resource.size()+4095)&~std::size_t{4095};
    BuiltinImage result;result.code=code;result.code_end=code_end;result.resource=resource_at;result.writable=writable_data?writable:0;
    result.provider_data=provider_size?provider_at:0;result.provider_data_size=provider_size;result.bytes.resize(size);auto& bytes=result.bytes;
    if(method_cells){result.method_code=methods_at;result.method_cells=provider_at+provider_size-method_cells;}
    const auto put=[&](std::size_t offset,unsigned width,std::uint64_t value){for(unsigned i=0;i<width;++i)bytes.at(offset+i)=static_cast<std::uint8_t>(value>>(i*8));};
    put(0,2,0x5a4d);put(0x3c,4,nt);put(nt,4,0x4550);put(nt+4,2,x86?0x14c:0x8664);put(nt+6,2,(assigned.empty()?2:3)+(constant_data?1:0)+(writable_data?1:0)+(provider_size?1:0));
    put(nt+20,2,x86?224:240);put(nt+22,2,x86?0x2102:0x2022);
    put(optional,2,x86?0x10b:0x20b);put(optional+4,4,code_end-code);put(optional+8,4,size-4096-(code_end-code));put(optional+20,4,code);
    if(module_entry){
        result.entry=after_exports;
        // 內建映像和服務入口均在同一固定配置區，保留呼叫者完整的 DllMain 框架。
        const auto delta=static_cast<std::int64_t>(module_entry)-static_cast<std::int64_t>(base+after_exports+5);
        if(delta<INT32_MIN || delta>INT32_MAX)throw ModuleError(8,"內建 DLL 進入點超出相對跳躍範圍");
        put(optional+16,4,after_exports);bytes[after_exports]=0xe9;put(after_exports+1,4,static_cast<std::uint32_t>(delta));
    }
    for(std::size_t i=0;i<return_targets.size();++i){
        // jmp [rip+0]／jmp [abs32]，目標存在指令之後；與一般匯出槽相同的唯讀間接尾跳躍。
        const auto at=return_sites_at+i*16;
        bytes[at]=0xff;bytes[at+1]=0x25;
        if(x86){put(at+2,4,base+at+6);put(at+6,4,return_targets[i].second);}
        else {put(at+2,4,0);put(at+6,8,return_targets[i].second);}
        result.return_sites.push_back({return_targets[i].first,base+at,return_targets[i].second});
    }
    for(std::size_t i=0;i<detail::builtin_method_slots(name);++i){
        // 與匯出函式相同的開頭：x86 MOV EDI,EDI、x64 LEA RSP,[RSP+0]，再經資料槽尾跳躍；剩餘位元組填 INT3。
        const auto at=methods_at+i*detail::builtin_method_slot_bytes,cell=result.method_cells+i*detail::builtin_method_cell_bytes;
        std::fill_n(bytes.begin()+static_cast<std::ptrdiff_t>(at),detail::builtin_method_slot_bytes,std::uint8_t{0xcc});
        const auto jump=at+(x86?2U:8U);
        if(x86){bytes[at]=0x8b;bytes[at+1]=0xff;}
        else {constexpr std::array<std::uint8_t,8> prefix{0x48,0x8d,0xa4,0x24,0,0,0,0};std::copy(prefix.begin(),prefix.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at));}
        bytes[jump]=0xff;bytes[jump+1]=0x25;put(jump+2,4,x86?base+cell:cell-(jump+6));
    }
    put(optional+(x86?28:24),x86?4:8,base);put(optional+32,4,4096);put(optional+36,4,512);
    put(optional+40,2,6);put(optional+42,2,1);put(optional+48,2,6);put(optional+50,2,1);
    put(optional+56,4,size);put(optional+60,4,4096);put(optional+68,2,3);put(optional+70,2,0x100);
    put(optional+(x86?92:108),4,16);
    if(count){put(optional+(x86?96:112),4,edata);put(optional+(x86?100:116),4,strings_end-edata);}
    put(optional+(x86?112:128),4,resource_at);put(optional+(x86?116:132),4,resource.size());
    const auto section=optional+(x86?224U:240U);
    const auto section_header=[&](std::size_t at,std::string_view label,std::size_t rva,std::size_t length,std::uint32_t flags){
        std::copy(label.begin(),label.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at));put(at+8,4,length);put(at+12,4,rva);put(at+16,4,length);put(at+20,4,rva);put(at+36,4,flags);
    };
    const auto exports_section=section+(constant_data?40U:0U);
    const auto data_section=exports_section+40+(assigned.empty()?0U:40U);
    if(constant_data)section_header(section,".rdata",detail::builtin_constant_rva,msvcp_iostream::readonly_size(name),0x40000040);
    if(writable_data)section_header(data_section,".data",writable,4096,0xc0000040);
    section_header(exports_section,".edata",edata,code-edata,0x40000040);
    if(!assigned.empty())section_header(exports_section+40,".text",code,code_end-code,0x60000020);
    if(provider_size)section_header(data_section+(writable_data?40U:0U),".mdata",provider_at,provider_size,0x40000040);
    section_header(data_section+(writable_data?40U:0U)+(provider_size?40U:0U),".rsrc",resource_at,size-resource_at,0x40000040);
    for(std::size_t i=0;i<pointers.size();++i)put(writable+i*8,x86?4:8,pointers[i].value);
    if(!lowio_fields.empty()){
        const auto at=writable+crt_lowio_exports::invalid.offset;
        put(at,x86?4:8,UINT64_MAX);
        put(at+crt_lowio::layout(x86).flags,1,crt_lowio::text);
    }
    for(const auto& field:version_fields)put(version_rva+field.offset(),4,version_values[field.index]);
    for(std::size_t i=0;i<constants.size();++i){
        const auto& item=constants[i];
        if(name=="ntoskrnl.exe" && (item.name=="NlsLeadByteInfo" || item.name=="NlsOemLeadByteInfo"))
            put(detail::builtin_constant_rva+i*8,x86?4:8,dbcs.empty()?0:base+provider_at);
        else if(item.name=="KeNumberProcessors")put(detail::builtin_constant_rva+i*8,1,processor_count);
        else put(detail::builtin_constant_rva+i*8,item.bytes,x86?item.value:item.win64_value.value_or(item.value));
    }
    for(std::size_t i=0;i<dbcs.size();++i)put(provider_at+i*2,2,dbcs[i]);
    if(name=="uxtheme.dll"){
        static_assert(detail::immersive_theme::data_capacity<=detail::builtin_module_data_capacity("uxtheme.dll"));
        // #100 傳回內建映像中 const WCHAR * 的位址，指標與文字都隨映像生命週期維持唯讀。
        const auto unit=x86?4U:8U;
        auto text_at=provider_at+std::size(detail::immersive_theme::colors)*unit;
        for(const auto& entry:detail::immersive_theme::colors){
            const auto index=static_cast<std::size_t>(&entry-detail::immersive_theme::colors);
            put(provider_at+index*unit,unit,base+text_at);
            for(const auto ch:entry.suffix){put(text_at,2,ch);text_at+=2;}
            text_at+=2; // 含 NUL 的 UTF-16 名稱。
        }
    }
    auto block_at=detail::builtin_constant_rva+block_base;
    for(const auto& block:blocks){
        std::ranges::copy(block.contents(),bytes.begin()+static_cast<std::ptrdiff_t>(block_at));
        block_at+=block.storage_size();
    }
    for(const auto& entry:texts){
        auto dest=bytes.begin()+static_cast<std::ptrdiff_t>(detail::builtin_constant_rva+text_base+entry.offset);
        *std::copy(entry.bytes.begin(),entry.bytes.end(),dest)=0;
    }
    std::copy(resource.begin(),resource.end(),bytes.begin()+static_cast<std::ptrdiff_t>(resource_at));
    std::copy(name.begin(),name.end(),bytes.begin()+static_cast<std::ptrdiff_t>(dll_name));
    put(edata+12,4,dll_name);put(edata+16,4,1);put(edata+20,4,count);put(edata+24,4,names.size());
    put(edata+28,4,functions);put(edata+32,4,names_at);put(edata+36,4,indices);
    std::map<std::uint64_t,std::uint32_t> entries;auto at=code;
    enum class Accessor {Address,Read,Copy};
    struct CellQuery {std::size_t rva;Accessor kind;};
    std::map<std::uint64_t,CellQuery> queries;
    const auto add_query=[&](std::string_view symbol,std::size_t rva,Accessor kind){
        const auto found=targets.find(std::string(symbol));
        if(found!=targets.end())queries.emplace(found->second,CellQuery{rva,kind});
    };
    if(direct_crt_queries){
        if(x86)for(const auto query:{"__p__fileinfo","__p__fmode","__p__commode"}){
            const auto cell=crt_file_modes::query_cell(query);
            const auto found=names.find(std::string(cell));
            if(found!=names.end() && data_ordinals.contains(found->second))
                add_query(query,data_ordinals.at(found->second),Accessor::Address);
        }
        if(msvcp_position_cells::has_accessors(name))
            for(const auto& entry:msvcp_position_cells::accessors)
                add_query(entry.getter(x86),data_ordinals.at(names.at(entry.cell(x86))),Accessor::Address);
        if(msvcp_standard_outputs::has_getters(name)){
            for(unsigned i=0;i<outputs.size();++i)
                add_query(outputs[i].getter(x86),writable+msvcp_standard_outputs::object_offset(i),Accessor::Address);
            const auto cell=std::ranges::find(pointers,msvcp_standard_outputs::sync_flag,&WritableExport::x86_name);
            if(cell!=pointers.end())add_query(msvcp_standard_outputs::sync_getter(x86),
                writable+8*static_cast<std::size_t>(cell-pointers.begin()),Accessor::Address);
        }
        if(!locale_fields.empty()){
            add_query(crt_locale_exports::writers_query,locale_rva+offsetof(crt_locale_exports::Data,writers),Accessor::Read);
            add_query(crt_locale_exports::readers_query,locale_rva+offsetof(crt_locale_exports::Data,readers),Accessor::Address);
        }
        for(const auto& field:version_fields){
            add_query(field.address,version_rva+field.offset(),Accessor::Address);
            add_query(field.getter,version_rva+field.offset(),Accessor::Copy);
        }
    }
    // ntdll 的系統呼叫入口依編號連續排列在最前面（與 Windows 相同）：把 Zw／Nt 匯出依位址排序取名次的程式得到的就是編號
    // （ZwGetTickCount 等非系統呼叫入口排在後面，不影響名次），相鄰入口相差一號（依鄰近入口推算被攔截入口編號的做法也成立）；
    // 其他入口維持依目標位址排序。
    std::vector<std::pair<std::uint64_t,std::uint32_t>> placement(assigned.begin(),assigned.end());
    if(name=="ntdll.dll" && !system_calls.empty())
        std::ranges::stable_sort(placement,{},[&](const auto& entry){
            const auto call=system_calls.find(entry.first);
            return call==system_calls.end()?std::uint64_t{1}<<32:std::uint64_t{call->second.id};
        });
    for(const auto& [target,ordinal]:placement){
        (void)ordinal;entries.emplace(target,static_cast<std::uint32_t>(at));
        if(const auto query=queries.find(target);query!=queries.end()){
            const auto [rva,kind]=query->second;
            const bool address=kind==Accessor::Address;
            auto ip=at;
            std::size_t null_jump=0;
            if(kind==Accessor::Copy){
                // cdecl 從堆疊取目的指標，Win64 由 RCX 傳入。空指標交給同一個 errno／無效參數回呼。
                if(x86){put(ip,4,0x04244c8b);ip+=4;} // mov ecx,[esp+4]
                else bytes[ip++]=0x48;
                bytes[ip++]=0x85;bytes[ip++]=0xc9; // test (r)cx,(r)cx
                bytes[ip++]=0x74;null_jump=ip++;
            }
            if(x86){
                bytes[ip++]=address?0xb8:0xa1;
                put(ip,4,base+rva);
            }else{
                if(address)bytes[ip++]=0x48;
                bytes[ip++]=address?0x8d:0x8b;bytes[ip++]=0x05;
                put(ip,4,rva-(ip+4));
            }
            ip+=4;
            if(kind==Accessor::Copy){put(ip,4,0xc0310189);ip+=4;} // mov [ecx/rcx],eax / xor eax,eax
            bytes[ip++]=0xc3;
            if(null_jump){
                bytes[null_jump]=static_cast<std::uint8_t>(ip-(null_jump+1));
                bytes[ip++]=0xff;bytes[ip++]=0x25;
                put(ip,4,x86?base+ip+4:0);put(ip+4,x86?4:8,target);
            }
        }else if(name=="ntdll.dll" && system_calls.contains(target)){
            const auto& call=system_calls.at(target);
            // 獨立的系統呼叫入口不依賴會被攔截改寫的原位置。
            const auto stub=detail::nt_service_entry(x86,call.id,call.stack_bytes,x86_transition);
            std::copy(stub.begin(),stub.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at));
        }else if(user_dispatch && target==targets.at("KiUserExceptionDispatcher")){
            // x64 核心例外 ABI：RSP 指向 CONTEXT；可寫的準備回呼接收 record/context。
            // 回呼以正常 guest call 執行，包含 shadow space；尾端接回共用例外搜尋與續行。
            constexpr std::array<std::uint8_t,32> entry{0xfc,0x48,0x8b,0x05,0,0,0,0,
                0x48,0x85,0xc0,0x74,0x0d,0x48,0x8d,0x8c,0x24,0xd0,0x04,0,0,
                0x48,0x89,0xe2,0xff,0xd0,0xff,0x25,0,0,0,0};
            std::copy(entry.begin(),entry.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at));
            put(at+4,4,writable-(at+8));put(at+28,4,writable+8-(at+32));put(writable+8,8,target);
        }else{
            // 公開入口可供指令讀取與一般函式攔截；不改動參數、旗標或 caller stack。
            // x86 MOV EDI,EDI；x64 LEA RSP,[RSP+0]，與通用 Windows 函式前綴一致。
            const auto jump=at+(x86?2U:8U);
            if(x86){bytes[at]=0x8b;bytes[at+1]=0xff;}
            else {constexpr std::array<std::uint8_t,8> prefix{0x48,0x8d,0xa4,0x24,0,0,0,0};std::copy(prefix.begin(),prefix.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at));}
            bytes[jump]=0xff;bytes[jump+1]=0x25;
            if(x86){put(jump+2,4,base+jump+6);put(jump+6,4,target);}
            else {put(jump+2,4,0);put(jump+6,8,target);}
        }
        at+=stride;
    }
    for(const auto& [ordinal,target]:ordinals){const auto rva=entries.at(target);put(functions+(ordinal-1)*4,4,rva);result.ordinals.emplace(ordinal,rva);}
    for(const auto& [ordinal,rva]:data_ordinals){put(functions+(ordinal-1)*4,4,rva);result.ordinals.emplace(ordinal,rva);}
    at=dll_name+name.size()+1;std::size_t index=0;
    for(const auto& [symbol,ordinal]:names){
        put(names_at+index*4,4,at);put(indices+index*2,2,ordinal-1);std::copy(symbol.begin(),symbol.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at));at+=symbol.size()+1;++index;
        result.names.emplace(symbol,ordinal);
    }
    for(const auto& [ordinal,destination]:forwarders){
        put(functions+(ordinal-1)*4,4,at);
        std::copy(destination.begin(),destination.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at));
        at+=destination.size()+1;
    }
    result.forwarders=std::move(forwarders);
    return result;
}
}
void WindowsServices::publish_method_entries(GuestState& state,GuestMemory& memory,std::string_view module,std::span<std::uint64_t> targets){
    // X64ARM_COM_METHOD_ENTRIES=0 讓虛擬表直接指向服務閘道（對照用；這時函式攔截無法辨識模組與指令）。
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_COM_METHOD_ENTRIES");return !value || std::string_view(value)!="0";}();
    if(!enabled || targets.empty())return;
    std::vector<std::uint64_t> created;
    // 方法屬於這個 DLL：物件存在期間模組必須保持載入（與 Windows 中實作這些物件的模組相同），保留一個參考。
    const auto base=load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(module),0,created,{},&state);
    const auto image=runtime_.builtin_images.find(base);if(image==runtime_.builtin_images.end())return;
    const auto first=detail::initialize_builtin_method_entries(memory,image->second,targets);if(!first)return;
    for(std::size_t i=0;i<targets.size();++i)targets[i]=first+i*detail::builtin_method_slot_bytes;
}
GuestAddress WindowsServices::atl_registration_address(std::string_view dll)const{
    // 設定是此版本 DLL 的私有資料，跟隨各客體程序的模組映射，初始值為零。
    const auto& layout=builtin_layouts().at(std::string(dll));
    const auto offset=builtin_writable_exports(dll,x86_).size()*8;
    if(!layout.pointer_rva || offset>=4096)throw std::logic_error("ATL 模組缺少註冊設定空間");
    return GuestAddress{windows_address_layout::module_address(x86_?ExecutionMode::X86:ExecutionMode::X64,layout.first_slot)+layout.pointer_rva+offset};
}
GuestAddress WindowsServices::legacy_crt_exit_state(GuestState& state,GuestMemory& memory,std::string_view module){
    const auto& slot=builtin_layouts().at(std::string(module));
    const auto base=windows_address_layout::module_address(memory.execution_mode(),slot.first_slot);
    if(!runtime_.builtin_images.contains(base)){
        std::vector<std::uint64_t> created;
        const auto loaded=load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(module),0,created,{},&state);
        if(loaded!=base || !runtime_.builtin_images.contains(base))throw HostCallFault("無法取得內建 CRT 的退出狀態");
    }
    return GuestAddress{base+slot.pointer_rva+crt_exit_exports::state_offset};
}
GuestAddress WindowsServices::builtin_constant_address(std::string_view family,std::string_view symbol)const{
    if(symbol==crt_lowio_exports::table.name || symbol==crt_lowio_exports::invalid.name){
        for(const auto& field:crt_lowio_exports::exports(family,x86_))if(field.name==symbol){
            const auto& slot=builtin_layouts().at(std::string(family));
            const auto base=windows_address_layout::module_address(x86_?ExecutionMode::X86:ExecutionMode::X64,slot.first_slot);
            return GuestAddress{base+slot.pointer_rva+field.offset};
        }
    }
    const auto constants=detail::builtin_constant_exports(family);
    const auto value=std::find_if(constants.begin(),constants.end(),[&](const auto& item){return item.name==symbol && (item.architectures&(x86_?1U:2U));});
    const auto blocks=detail::builtin_readonly_blocks(family);const auto block=std::find_if(blocks.begin(),blocks.end(),[&](const auto& item){return item.name==symbol;});
    const auto pointers=builtin_writable_exports(family,x86_);
    const auto pointer=std::find_if(pointers.begin(),pointers.end(),[&](const auto& p){return symbol==(x86_?p.x86_name:p.x64_name);});
    const auto locale_fields=crt_locale_exports::exports(family,x86_);
    const auto field=std::ranges::find(locale_fields,symbol,&crt_locale_exports::Field::name);
    const auto version_fields=crt_version_exports::exports(family,x86_);
    const auto version=std::ranges::find(version_fields,symbol,&crt_version_exports::Field::name);
    const auto facet_tables=msvcp_facet_tables::own_tables(family);
    const bool facet_table=std::find(facet_tables.begin(),facet_tables.end(),symbol)!=facet_tables.end();
    const auto ios_tables=msvcp_iostream::tables(family);
    const auto ios=std::ranges::find(ios_tables,symbol);
    const auto streams=msvcp_fstream::tables(family);
    const auto stream=std::ranges::find(streams,symbol);
    const auto files=msvcp_filebuf::tables(family);
    const auto file=std::ranges::find(files,symbol);
    const auto buffers=msvcp_stringbuf::own_tables(family);
    const auto buffer=std::ranges::find(buffers,symbol);
    const auto tables=msvcp_streambuf::own_table_symbols(family);
    const auto table=std::find(tables.begin(),tables.end(),symbol);
    const auto texts=msvcp_num_get::tables(family);
    const auto text=std::find_if(texts.begin(),texts.end(),[&](const auto& entry){return entry.name.symbol(x86_)==symbol;});
    const auto outputs=msvcp_standard_outputs::streams(family,x86_);
    const auto output=std::ranges::find(outputs,symbol,&msvcp_standard_outputs::Stream::object);
    const bool pad=msvcp_launch::owner(family) && symbol==msvcp_launch::table;
    if(!pad && output==outputs.end() && value==constants.end() && block==blocks.end() && pointer==pointers.end() && field==locale_fields.end() && version==version_fields.end() && table==tables.end() && !facet_table && buffer==buffers.end() && file==files.end() && stream==streams.end() && ios==ios_tables.end() && text==texts.end())return GuestAddress{};
    const auto& layouts=builtin_layouts();const auto slot=layouts.find(std::string(family));
    if(slot==layouts.end() || slot->second.first_slot+slot->second.slots>windows_address_layout::builtin_module_slots)return GuestAddress{};
    const auto base=windows_address_layout::module_address(x86_?ExecutionMode::X86:ExecutionMode::X64,slot->second.first_slot);
    if(pad)return GuestAddress{base+detail::builtin_constant_rva+msvcp_facet_tables::basic_ios_area-16+(x86_?4U:8U)};
    if(output!=outputs.end())return GuestAddress{base+slot->second.pointer_rva+
        msvcp_standard_outputs::object_offset(static_cast<unsigned>(output-outputs.begin()))};
    if(field!=locale_fields.end())return GuestAddress{base+slot->second.pointer_rva+pointers.size()*8+field->offset};
    if(version!=version_fields.end())return GuestAddress{base+slot->second.pointer_rva+pointers.size()*8+
        (locale_fields.empty()?0:sizeof(crt_locale_exports::Data))+version->offset()};
    if(ios!=ios_tables.end())return GuestAddress{base+detail::builtin_constant_rva+msvcp_iostream::table_offset(static_cast<unsigned>(ios-ios_tables.begin()),x86_?4U:8U)};
    if(stream!=streams.end())return GuestAddress{base+detail::builtin_constant_rva+msvcp_fstream::table_offset(static_cast<unsigned>(stream-streams.begin()),x86_?4U:8U)};
    if(file!=files.end())return GuestAddress{base+detail::builtin_constant_rva+msvcp_filebuf::table_offset(static_cast<unsigned>(file-files.begin()),x86_?4U:8U)};
    if(buffer!=buffers.end())return GuestAddress{base+detail::builtin_constant_rva+
        msvcp_stringbuf::table_offset(static_cast<unsigned>(buffer-buffers.begin()),x86_?4U:8U)};
    if(facet_table)return GuestAddress{base+detail::builtin_constant_rva+msvcp_facet_tables::table_offset(symbol,x86_?4:8,family)};
    if(text!=texts.end())return GuestAddress{base+detail::builtin_constant_rva+constants.size()*8+detail::readonly_block_size(blocks)+text->offset};
    if(table!=tables.end())return GuestAddress{base+detail::builtin_constant_rva+msvcp_streambuf::table_offset(static_cast<unsigned>(table-tables.begin()),x86_?4U:8U)};
    if(pointer!=pointers.end())return GuestAddress{base+slot->second.pointer_rva+static_cast<std::size_t>(pointer-pointers.begin())*8};
    const auto offset=value!=constants.end()?static_cast<std::uint64_t>(value-constants.begin())*8:
        constants.size()*8+detail::readonly_block_size(blocks.first(static_cast<std::size_t>(block-blocks.begin())));
    return GuestAddress{base+detail::builtin_constant_rva+offset};
}
bool WindowsServices::builtin_pe_export(std::string_view module, std::string_view symbol) const {
    // 不必映射客體程式，也能沿內建 PE 轉送鏈核對終點的真實 EAT。
    for(unsigned depth=0;depth<32;++depth){
        if(!detail::builtin_arch_supported(module,x86_))return false;
        if(!detail::builtin_pe_bytes(module,x86_).empty())
            return detail::builtin_pe_has_export(module,symbol,x86_);
        if(const auto host=windows_api_set_host(module);host!=module){module=host;continue;}
        if(symbol.starts_with('#')){
            const auto named=detail::numbered_export(detail::builtin_data_or_forwarder_ordinals(module),symbol);
            if(!named.empty())symbol=named;
        }
        const auto chain=detail::builtin_forwarders(module);
        const auto next=std::find_if(chain.begin(),chain.end(),[&](const auto& f){
            return !f.destination(symbol,x86_).empty();
        });
        if(next==chain.end())return false;
        symbol=next->destination(symbol,x86_);
        module=next->target;
    }
    return false;
}
bool WindowsServices::builtin_module(std::string_view name) const {
    name=detail::builtin_module_redirect(name);
    if(!detail::builtin_arch_supported(name,x86_))return false;
    if(!detail::builtin_pe_bytes(name,x86_).empty())return true;
    if(name=="riched20.dll" || name=="riched32.dll" || name==msvcp_locale_ids::satellite)return true;
    if(angle_module(name))return native_angle_!=nullptr;
    if(native_library_module(name))return native_libraries_.enabled(name);
    if(windows_api_set_name(name)){
        const auto host=windows_api_set_host(name);
        return host!=name && builtin_module(host);
    }
    if(const auto host=windows_api_set_host(name);host!=name)return builtin_module(host);
    if(const auto family=detail::builtin_provider_family(name);family!=name)return builtin_module(family);
    if(crt_library(name) || !detail::builtin_forwarders(name).empty())return true;
    if(name=="kernel32.dll" || name=="wsock32.dll")return true;
    static const auto families=[] {
        std::set<std::string_view> result;
        for(const auto& service:runtime_service_descriptors())result.emplace(service.family);
        // 只有轉發匯出的 DLL 也是真正的內建模組；與匯出解析共用同一張表。
        for(const auto& alias:detail::service_export_aliases)result.emplace(alias.family);
        for(const auto& module:msvcp_lockit::modules)result.emplace(module.name);
        return result;
    }();
    return families.contains(name);
}
bool WindowsServices::synthetic_module(std::uint64_t base)const{
    if(runtime_.builtin_images.contains(base))return true;
    const auto it=runtime_.loaded_modules.find(base);
    return it!=runtime_.loaded_modules.end() && it->second.synthetic;
}
const RuntimeImage* WindowsServices::module_image(std::uint64_t address,bool containing) const {
    const auto matches=[&](const RuntimeImage& image){return image.base && (containing?address>=image.base && address-image.base<image.size:address==image.base);};
    if(matches(runtime_.image))return &runtime_.image;
    if(matches(runtime_.cxx_exceptions.image))return &runtime_.cxx_exceptions.image;
    if(matches(guest_crt_algorithms_))return &guest_crt_algorithms_;
    for(const auto& [base,image]:runtime_.builtin_images){(void)base;if(matches(image))return &image;}
    for(const auto& [base,module]:runtime_.loaded_modules){(void)base;if(matches(module.image))return &module.image;}
    return nullptr;
}
const RuntimeImage* WindowsServices::resource_image(std::uint64_t handle,bool containing) const {
    if(const auto* image=module_image(handle,containing);image && !image->private_code)return image;
    if(!containing){const auto found=runtime_.resource_modules.find(handle);return found==runtime_.resource_modules.end()?nullptr:&found->second.image;}
    for(const auto& [token,module]:runtime_.resource_modules){(void)token;if(handle>=module.image.base && handle-module.image.base<module.image.size)return &module.image;}
    return nullptr;
}
#ifdef X64ARM_HOST_SERVICES_TRANSLATION_REGION
std::optional<TranslationRegion> WindowsServices::translation_region(GuestAddress address) const {
    // 使用載入器已驗證的靜態函式表；不在編譯查詢中執行動態 unwind callback。
    const auto* image=module_image(address.value,true);if(!image)return {};
    const auto* function=lookup_function(*image,address.value);
    if(!function || function->begin>=function->end || function->end>image->size ||
       image->base>UINT64_MAX-function->end)return {};
    return TranslationRegion{GuestAddress{image->base+function->begin},GuestAddress{image->base+function->end}};
}
#endif
#ifdef X64ARM_HOST_SERVICES_TRANSLATION_IMAGE
std::optional<TranslationImage> WindowsServices::translation_image(GuestAddress address) const {
    // 主程式不在 loaded_modules；以其載入範圍比對。
    if(const auto& main=runtime_.main_translation;main && address.value>=main->begin.value && address.value-main->begin.value<main->size)
        return main;
    auto next=runtime_.loaded_modules.upper_bound(address.value);
    if(next==runtime_.loaded_modules.begin())return {};
    const auto& module=std::prev(next)->second;
    if(address.value-module.image.base>=module.image.size)return {};
    return module.translation;
}
#endif
void WindowsServices::configure_loader(const std::filesystem::path& source,bool trap,const std::filesystem::path& source_directory) {
    runtime_.trap_unresolved_imports=trap;
    if(!source.empty())runtime_.application_source=std::filesystem::canonical(source).parent_path();
    else if(!source_directory.empty())runtime_.application_source=std::filesystem::canonical(source_directory);
    runtime_.application_directory=directory(runtime_.image.path);
    if(runtime_.application_directory.empty())runtime_.application_directory=u"C:\\";
}
std::uint64_t WindowsServices::find_module(std::u16string_view name) const {
    auto key=module_key(name);
    if(key.empty())return runtime_.image.base;
    const auto main=module_key(runtime_.image.path);
    if(key==main || (key.find('\\')==key.npos && key==basename(main)))return runtime_.image.base;
    if(basename(key).find('.')==std::string::npos)key+=".dll";
    if(const auto found=runtime_.modules.find(key);found!=runtime_.modules.end())return found->second;
    const auto leaf=basename(key);
    if(key==leaf || key=="c:\\windows\\system32\\"+leaf){
        const auto provider=windows_module_host(leaf);
        if(provider!=leaf){
            const auto found=runtime_.modules.find(std::string(provider));
            if(found!=runtime_.modules.end())return found->second;
        }
    }
    // 內建 DLL 以 provider 名稱登錄；完整 System32 路徑仍是同一映像。
    // 不把任意外部目錄的同名 DLL 視為系統模組。
    for(const auto& [base,image]:runtime_.builtin_images)if(!image.private_code && key==module_key(image.path))return base;
    if(x86_)if(const auto alias=wow64_system_key(key);!alias.empty())return find_module(utf8_to_utf16(alias));
    return 0;
}
void WindowsServices::initialize_module_tls(GuestMemory& memory,RuntimeModule& module) {
    if(!module.image.tls_index)return;
    auto slot=std::find(runtime_.static_tls_slots.begin()+1,runtime_.static_tls_slots.end(),false);
    if(slot==runtime_.static_tls_slots.end())throw ModuleError(8,"static TLS 模組超過 64 個");
    module.tls_slot=static_cast<std::uint32_t>(slot-runtime_.static_tls_slots.begin());*slot=true;
    memory.store(GuestAddress{module.image.tls_index},32,module.tls_slot);
    for(const auto& [id,thread]:threads_.items) {
        (void)id;if(thread.status==ThreadStatus::Exited)continue;
        const auto vector=memory.load(GuestAddress{thread.teb+(x86_?0x2c:0x58)},x86_?32:64);
        const auto tls=runtime_allocate(memory,module.image.tls_data,std::max<std::size_t>(1,module.image.tls_data.size()+module.image.tls_zero),module.image.tls_alignment);
        memory.store(GuestAddress{vector+module.tls_slot*(x86_?4U:8U)},x86_?32:64,tls);
    }
}
void WindowsServices::initialize_thread_module_tls(GuestMemory& memory,std::uint64_t vector) {
    for(const auto& [base,module]:runtime_.loaded_modules) {
        (void)base;if(module.tls_slot==UINT32_MAX)continue;
        const auto tls=runtime_allocate(memory,module.image.tls_data,std::max<std::size_t>(1,module.image.tls_data.size()+module.image.tls_zero),module.image.tls_alignment);
        memory.store(GuestAddress{vector+module.tls_slot*(x86_?4U:8U)},x86_?32:64,tls);
    }
}
#include "windows_module_file.inc"
std::uint64_t WindowsServices::socket_extension_entry(GuestState& state,GuestMemory& memory,std::string_view symbol){
    std::vector<std::uint64_t> created;
    try{
        const auto provider=load_module(memory,u"C:\\Windows\\System32\\mswsock.dll",0,created,{},&state);
        const auto entry=module_export(memory,provider,symbol,std::nullopt,created,0,&state);
        runtime_.main_dependencies.insert(provider);
        return entry;
    }catch(const ModuleError&){
        for(auto it=created.rbegin();it!=created.rend();++it)unmap_module(memory,*it,&state);
        return 0;
    }
}
AppProviderModules* WindowsServices::intercepted_upscaler(std::string_view provider,std::string_view symbol){
    const bool xess=provider=="libxess.dll";
    // 自帶的 XeSS 支援輸出解析度的動態向量，且要到初始化時才知道是否使用；系統不支援時整個沿用自帶版本。
    if(xess?!graphics_temporal_upscale_motion_options() || symbol=="xessGetVersion":!graphics_temporal_upscale_available())return nullptr;
    const auto table=xess?xess_service_descriptors():fidelityfx_service_descriptors();
    if(std::none_of(table.begin(),table.end(),[&](const WindowsServiceDescriptor& item){return item.symbol==symbol;}))return nullptr;
    if(xess){if(!xess_)xess_=std::make_shared<XessState>();return &xess_->own;}
    if(!fidelityfx_)fidelityfx_=std::make_shared<FidelityFxState>();
    return &fidelityfx_->own;
}
std::uint64_t WindowsServices::module_export(GuestMemory& memory,std::uint64_t handle,std::string_view symbol,std::optional<std::uint16_t> ordinal,std::vector<std::uint64_t>& created,unsigned depth,GuestState* state) {
    if(depth>=32)throw ModuleError(127,"DLL export forwarder 循環或超過深度");
    const auto* image=module_image(handle);
    const bool resident_builtin=runtime_.builtin_images.contains(handle);
    const bool builtin=synthetic_module(handle);
    if(builtin && !ordinal && !symbol.starts_with("Dll")){
        // ole32 的既有整組轉送與 PE 內明列的轉送共用目標匯出解析。
        const auto module=module_key(image->path.substr(image->path.find_last_of(u'\\')+1));
        if(const auto target_name=detail::builtin_module_forwarder(module);!target_name.empty()){
            const auto target=load_module(memory,utf8_to_utf16(target_name),0,created,{},state);
            if(const auto* forwarded=module_image(target);target!=handle && forwarded && forwarded->export_names.contains(std::string(symbol)))
                return module_export(memory,target,symbol,std::nullopt,created,depth+1,state);
        }
    }
    std::optional<std::uint32_t> number=ordinal;
    if(image && !ordinal){
        const auto found=image->export_names.find(std::string(symbol));
        if(found!=image->export_names.end())number=found->second;
    }
    if(image && number){
        if(const auto forward=image->export_forwarders.find(*number);forward!=image->export_forwarders.end()) {
            const auto value=forward->second;const auto dot=value.find_last_of('.');
            if(dot==value.npos)throw ModuleError(193,"DLL forwarder 格式不合法");
            auto name=value.substr(0,dot);
            if(basename(name).find('.')==std::string::npos)name+=".dll";
            const auto target=load_module(memory,utf8_to_utf16(name),0,created,{},state,image);
            auto exported=value.substr(dot+1);std::optional<std::uint16_t> index;
            if(exported.starts_with('#')) {
                unsigned parsed=0;const auto first=exported.data()+1,last=exported.data()+exported.size();const auto conversion=std::from_chars(first,last,parsed);
                if(conversion.ec!=std::errc{} || conversion.ptr!=last || parsed>65535)throw ModuleError(193,"forwarder ordinal 不合法");index=static_cast<std::uint16_t>(parsed);
            }
            const auto address=module_export(memory,target,exported,index,created,depth+1,state);
            // 內建模組常駐，其匯入的 app-local 目標也必須與程序同壽，避免失效位址。
            if(handle==runtime_.image.base || resident_builtin)runtime_.main_dependencies.insert(target);
            else if(const auto owner=runtime_.loaded_modules.find(handle);owner!=runtime_.loaded_modules.end())owner->second.dependencies.insert(target);
            return address;
        }
        if(const auto found=image->export_ordinals.find(*number);found!=image->export_ordinals.end()){
            const auto address=image->base+found->second;
            // 應用程式自帶的升頻元件照常載入；升頻入口改由內建實作接手，其餘工作再轉回這裡的原函式。
            if(!builtin && !ordinal && !x86_)if(const auto provider=detail::builtin_upscaler_override(basename(module_key(image->path)));!provider.empty())
                if(auto* own=intercepted_upscaler(provider,symbol)){
                    own->remember(image->base,image->size,symbol,address);
                    // 1.3 起各品質的預設倍率不同；以該版新增的匯出分辨自帶元件的世代。
                    if(xess_ && own==&xess_->own)xess_->version=image->export_names.contains("xessForceLegacyScaleFactors")?std::array<std::uint16_t,4>{1,3,0,0}:std::array<std::uint16_t,4>{1,1,0,0};
                    return resolve(provider,symbol).value;
                }
            return address;
        }
    }
    if(!image || builtin){
        const auto found=std::find_if(runtime_.modules.begin(),runtime_.modules.end(),[&](const auto& item){return item.second==handle;});
        if(found==runtime_.modules.end())throw ModuleError(127,"沒有此模組的匯出");
        // 尚未放入 PE EAT 的 CRT 資料仍解析至共享資料格；一般函式採公開入口。
        const auto name=ordinal?"#"+std::to_string(*ordinal):std::string(symbol);
        try{return resolve(found->first,name).value;}catch(const std::invalid_argument&){
            throw ModuleError(127,"未支援的 PE import："+found->first+"!"+name);
        }
    }
    if(!number)throw ModuleError(127,"找不到名稱匯出："+std::string(symbol));
    throw ModuleError(127,"找不到序號匯出");
}
void WindowsServices::notify_dll(GuestState& state,GuestMemory& memory,const RuntimeImage& image,std::uint32_t reason) {
    if(runtime_.dll_notifications.empty())return;
    // 資料僅在回呼期間借用。載入時尚未綁定 IAT；卸載時 DllMain 已完成，但映像仍可讀。
    const auto full=image.path;
    const auto name=full.substr(full.find_last_of(u"\\/")+1);
    if(full.size()>(UINT16_MAX-2U)/2U || name.size()>(UINT16_MAX-2U)/2U)
        throw ModuleError(206,"DLL 通知路徑超過 UNICODE_STRING 長度");
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto header=unit*5U,strings=header+unit*4U;
    std::vector<std::uint8_t> bytes(strings+(full.size()+name.size()+2)*2);
    const auto at=allocate_heap(memory,bytes.size());if(!at)throw std::bad_alloc{};
    const auto saved_error=last_error_;
    struct Cleanup {WindowsServices& self;GuestMemory& memory;const GuestState& state;std::uint64_t at;std::uint32_t error;
        ~Cleanup(){(void)self.free_heap(memory,at,state);self.last_error_=error;}} cleanup{*this,memory,state,at,saved_error};
    memory.write(GuestAddress{at},bytes);
    const auto store=[&](std::uint64_t offset,std::uint8_t width,std::uint64_t value){memory.store(GuestAddress{at+offset},width,value);};
    const auto unicode=[&](std::uint64_t descriptor,std::uint64_t buffer,std::u16string_view text){
        store(descriptor,16,text.size()*2);store(descriptor+2,16,(text.size()+1)*2);store(descriptor+unit,bits,at+buffer);
        for(std::size_t n=0;n<text.size();++n)store(buffer+n*2,16,text[n]);
    };
    store(unit,bits,at+header);store(unit*2,bits,at+header+unit*2);
    store(unit*3,bits,image.base);store(unit*4,32,image.size);
    unicode(header,strings,full);unicode(header+unit*2,strings+(full.size()+1)*2,name);
    // 回呼內取消註冊可立即生效；新註冊從下一次事件開始，不擴張本次派送。
    const auto last=runtime_.dll_notifications.rbegin()->first;
    std::uint64_t previous=0;
    for(;;){
        const auto found=runtime_.dll_notifications.upper_bound(previous);
        if(found==runtime_.dll_notifications.end() || found->first>last)break;
        previous=found->first;const auto registration=found->second;
        (void)call_guest_nested(state,memory,registration.function,{reason,at,registration.context});
    }
}
std::vector<std::u16string> WindowsServices::dll_search_directories(std::uint32_t flags,std::u16string_view search_directory) const {
    std::vector<std::u16string> directories;
    const bool standard=(flags&0xf00)==0;
    if(!search_directory.empty() && (standard || (flags&0x100)))directories.emplace_back(search_directory);
    if(standard || (flags&0x200))directories.push_back(runtime_.application_directory);
    if((standard || (flags&0x400)) && !runtime_.dll_directory.empty())directories.push_back(runtime_.dll_directory);
    if(standard && !runtime_.native_dll_path.empty()){
        std::u16string_view paths=runtime_.native_dll_path;
        while(!paths.empty()){
            const auto end=paths.find(u';');auto directory=paths.substr(0,end);
            if(!directory.empty()){std::u16string entry(directory);if(entry.back()!=u'\\' && entry.back()!=u'/')entry.push_back(u'\\');directories.push_back(std::move(entry));}
            if(end==paths.npos)break;paths.remove_prefix(end+1);
        }
    }
    if(flags&0x400)for(const auto& [cookie,path]:runtime_.added_dll_directories){(void)cookie;directories.push_back(path);}
    if(standard || (flags&0x800))directories.emplace_back(u"C:\\Windows\\System32\\");
    // LOAD_LIBRARY_SAFE_CURRENT_DIRS：目前目錄只有在安全清單內才可載入；本環境沒有安全清單，因此不搜尋目前目錄。
    if(standard && !runtime_.exclude_current_dll_directory && !(flags&0x2000))directories.emplace_back();
    return directories;
}

std::optional<std::string_view> WindowsServices::api_set_target(std::string_view key,const GuestMemory& memory,const GuestState* state,const RuntimeImage* importer) const {
    const auto split=key.find_last_of('\\');
    if(split!=key.npos && key.substr(0,split)!="c:\\windows\\system32")return std::nullopt;
    const auto* contract=windows_api_set_contract(key.substr(split+1));
    if(!contract)return std::nullopt;
    if(contract->importer.empty())return windows_api_set_provider(*contract);
    if(!importer && state)importer=module_image(memory.load(GuestAddress{state->reg(Gpr::Rsp)},x86_?32:64),true);
    return windows_api_set_provider(*contract,importer?basename(module_key(importer->path)):std::string{});
}
std::uint64_t WindowsServices::load_module(GuestMemory& memory,std::u16string requested,std::uint32_t flags,std::vector<std::uint64_t>& created,std::u16string_view search_directory,GuestState* state){
    return load_module(memory,std::move(requested),flags,created,search_directory,state,nullptr);
}
std::uint64_t WindowsServices::load_module(GuestMemory& memory,std::u16string requested,std::uint32_t flags,std::vector<std::uint64_t>& created,std::u16string_view search_directory,GuestState* state,const RuntimeImage* importer) {
    if(requested.empty())throw ModuleError(87,"DLL 名稱為空");
    // 明確的 LOAD_LIBRARY_SEARCH 旗標覆蓋程序預設值，相依 DLL 沿用同一搜尋政策。
    if(!(flags&0x1f08))flags|=runtime_.default_dll_directories;
    if(flags&0x1000)flags=(flags&~0x1000U)|0xe00;
    std::replace(requested.begin(),requested.end(),u'/',u'\\');
    auto key=module_key(requested);
    // LoadLibrary 對無副檔名補 .dll；SCM 的驅動 ImagePath 是確切檔名，不補副檔名。
    if(basename(key).find('.')==std::string::npos && !kernel_image_load_){requested+=u".dll";key+=".dll";}
    const auto name=basename(key);const bool bare=key.find('\\')==key.npos;
    if(const auto host=api_set_target(key,memory,state,importer)){
        if(host->empty())throw ModuleError(126,"此 API Set 在客體沒有宿主："+name);
        // 合約共用實體宿主的 HMODULE。匯入者專用對應不可登錄為程序的預設別名。
        return load_module(memory,utf8_to_utf16(*host),flags,created,search_directory,state);
    }
    if(bare)
        if(auto redirected=activation_module_path(memory,utf8_to_utf16(name)))
            return load_module(memory,std::move(*redirected),flags,created,search_directory,state,importer);
    if(auto handle=find_module(requested))return handle;
    // 只有內建模組改用 System32 寫法；安裝程式寫進 SysWOW64 的實體 DLL 仍依要求的路徑讀取。
    if(x86_)if(const auto alias=wow64_system_key(key);!alias.empty() && (builtin_module(name) || !detail::builtin_pe_bytes(name,true).empty()))
        return load_module(memory,utf8_to_utf16(alias),flags,created,search_directory,state,importer);
    startup_profile::Scope measurement("module",key,true);
    // VC 的可再散發 DLL 支援 app-local 部署；以整個客體模組維持 C++ ABI，
    // 不將同一個 DLL 的物件、資料匯出與函式拆給兩個不同 provider。
    // 遊戲目錄自帶的 HLSL 編譯器（d3dcompiler_43／46／47）也優先載入：內建編譯器（vkd3d）不支援部分 FXC 寫法
    //（例如展開後才成為常數的取樣偏移），遊戲隨附的編譯器才保證得到它預期的位元組碼。目錄沒有時沿用內建實作。
    const bool legacy_vcomp=std::ranges::binary_search(detail::vcomp_legacy_forwarders,name,{},&detail::ForwardedExports::source);
    const bool redistributable=legacy_vcomp || name=="winsqlite3.dll" || name=="msvcirt.dll" || name==msvcp_locale_ids::satellite || name=="msvcp140.dll" || name=="msvcp140_1.dll" || name=="msvcp140_2.dll" || name=="vcruntime140.dll" || name=="vcruntime140_1.dll" ||
        name=="d3dcompiler_43.dll" || name=="d3dcompiler_46.dll" || name=="d3dcompiler_47.dll" ||
        // 應用程式隨附的 ICU（icuuc／icuin／icuio／icudt，匯出名稱帶版本後綴如 u_init_65）不是 KnownDLL，依 Windows 搜尋順序
        // 應用程式目錄優先於系統的 icu.dll 家族；內建 ICU 只有無後綴的系統匯出（電馭叛客呼叫 u_setMemoryFunctions_65 即中止）。
        name=="icuuc.dll" || name=="icuin.dll" || name=="icuio.dll" || name=="icudt.dll";
    if(bare && (redistributable || prefer_application_module(name)) && (!(flags&0xf00) || (flags&0x200))) {
        const auto local=runtime_.application_directory+requested;
        auto source=read_module_file(state,memory,local);
        if(!source.error){source.bytes.reset();return load_module(memory,local,flags,created,search_directory,state);}
        // 未提供客體搜尋根時仍可使用內建 CRT；真正的 ACL／traversal 拒絕不可降級。
        const bool unavailable=source.error==5 && !source.access_denied;
        if(source.error!=2 && source.error!=3 && !unavailable)throw ModuleError(source.error,"無法讀取 app-local 模組："+name);
    }
    if(const auto host=detail::builtin_module_redirect(name);host!=name){
        const auto base=load_module(memory,utf8_to_utf16(host),flags,created,{},state);
        runtime_.modules.emplace(name,base);
        return base;
    }
    const bool system_driver=name.ends_with(".sys");
    const bool system_request=bare || key=="c:\\windows\\system32\\"+name ||
        (system_driver && key=="c:\\windows\\system32\\drivers\\"+name) ||
        (angle_module(name) && native_angle_);
    const auto embedded=system_request?detail::builtin_pe_bytes(name,x86_):std::span<const std::uint8_t>{};
    if(system_request && embedded.empty() && builtin_module(name)) {
        if(runtime_.signature_policy && native_library_module(name))throw ModuleError(577,"原生第三方模組不符合程序簽章政策");
        if(const auto host=windows_module_host(name);host!=name){const auto base=load_module(memory,utf8_to_utf16(host),flags,created,{},state);runtime_.modules.emplace(name,base);return base;}
        const auto& bases=builtin_layouts();
        const auto slot=bases.find(name);
        // 共用服務的版本若有獨有匯出，必須以自己的 HMODULE 發布 EAT 及模組資料。
        if(const auto host=detail::builtin_provider_family(name);host!=name && (slot==bases.end() || !slot->second.distinct_exports)){
            const auto base=load_module(memory,utf8_to_utf16(host),flags,created,{},state);
            runtime_.modules.emplace(name,base);return base;
        }
        if(runtime_.builtin_images.size()>=windows_address_layout::module_slots)throw ModuleError(8,"內建模組數量超過固定容量");
        // 每個引擎版本共用固定模組配置，與各程序載入順序無關。匯出表放不進一格的模組占用連續多格：
        // 以匯出解析共用目錄計算 builtin_headers 上限，包含別名、稀疏序號、資料與資源。
        if(slot==bases.end() || slot->second.first_slot+slot->second.slots>windows_address_layout::builtin_module_slots)throw ModuleError(8,"內建模組沒有固定配置："+name);
        const auto base=windows_address_layout::module_address(memory.execution_mode(),slot->second.first_slot);
        const auto capacity=slot->second.slots*windows_address_layout::module_stride;
        auto targets=builtin_export_targets(name);
        std::map<std::string,std::string> forwarded_exports;
        const auto mask=x86_?1U:2U;
        for(const auto& forwarder:detail::builtin_forwarders(name)){
            for(const auto& symbol:forwarder.symbols){
                if(!(symbol.architectures&mask))continue;
                const auto destination=symbol.destination();
                if(!resolve_service(forwarder.target,destination,false).value && !builtin_pe_export(forwarder.target,destination))continue;
                const auto [entry,inserted]=forwarded_exports.emplace(symbol.name,std::string(forwarder.target)+"."+std::string(destination));
                if(!inserted)throw ModuleError(193,"同一內建匯出有多個轉送目標");
                // 匯出表的明列轉送優先於舊有共用函式入口。
                targets.erase(entry->first);
            }
        }
        // 轉送 personality 的 CRT 也轉送其偵錯標記，讓斷點對準同一個公開 PE 位址。
        if(name=="msvcr120_app.dll" || name=="vcruntime140.dll"){
            const std::string provider=name=="msvcr120_app.dll"?"msvcr120.":"ucrtbase.";
            for(const auto label:crt_search::nlg_names)if(targets.erase(std::string(label)))
                forwarded_exports.emplace(label,provider+std::string(label));
        }
        if(const auto provider=msvcp_iostream::forwarded_provider(name);!provider.empty()){
            for(const auto& member:msvcp_iostream::bound_members())if(member.type->dll==provider && member.win32==x86_){
                forwarded_exports.try_emplace(member.name,std::string(provider)+"."+member.name);
                targets.erase(member.name);
            }
        }
        // 有固定序號的具名轉送共用同一個 EAT 槽。匯入端可用名稱或序號取得目的 DLL 的入口。
        const auto numbered=detail::builtin_numbered_exports(name);
        for(unsigned ordinal=1;ordinal<numbered.size();++ordinal){
            if(numbered[ordinal].empty())continue;
            if(const auto entry=forwarded_exports.find(std::string(numbered[ordinal]));entry!=forwarded_exports.end()){
                const auto ordinal_key="#"+std::to_string(ordinal);
                const auto [bound,inserted]=forwarded_exports.emplace(ordinal_key,entry->second);
                if(!inserted && bound->second!=entry->second)throw ModuleError(193,"具名轉送與序號轉送的目標不同");
                targets.erase(ordinal_key);
            }
        }
        for(const auto& symbol:msvcp_iostream::tables(name))targets.erase(symbol);
        for(const auto symbol:msvcp_facet_tables::own_tables(name))targets.erase(std::string(symbol));
        for(const auto symbol:msvcp_streambuf::own_table_symbols(name))targets.erase(std::string(symbol));
        if(name=="msvcp80.dll")for(const auto symbol:msvcp_streambuf::table_symbols)
            forwarded_exports.emplace(symbol,"msvcp90.dll."+std::string(symbol));
        const auto provider=detail::builtin_provider_family(name);
        const auto& catalog=detail::builtin_export_catalog();
        if(const auto common=catalog.find(provider);slot->second.distinct_exports && common!=catalog.end()){
            for(auto it=targets.begin();it!=targets.end();){
                const auto& symbol=it->first;
                if(!symbol.starts_with('#') && std::ranges::binary_search(common->second,std::string_view{symbol}) && resolve_service(provider,symbol,false).value==it->second){
                    forwarded_exports.emplace(symbol,std::string(provider)+"."+symbol);
                    it=targets.erase(it);
                }else ++it;
            }
        }
        std::map<std::uint64_t,BuiltinSystemCall> system_calls;
        if(name=="ntdll.dll"){
            for(const auto& [target,id]:builtin_system_calls())system_calls.emplace(target,BuiltinSystemCall{id,0});
            if(x86_)for(const auto& service:runtime_service_descriptors()){
                if(service.family!="ntdll.dll" || !detail::nt_system_service(service.symbol))continue;
                const auto target=resolve(service.family,service.symbol).value;
                system_calls.at(target).stack_bytes=detail::nt_entry_stack_bytes(service);
            }
        }
        const auto* lifetime=msvcp_atexit::module(name,x86_);
        const auto module_entry=lifetime?host_service_stub("internal-msvcp-lifetime",lifetime->module_entry).value:0;
        auto headers=builtin_headers(base,name,x86_,slot->second.pointer_rva,targets,system_calls,callback_return_.value+0xf8,forwarded_exports,
                                     trace_services_.empty() && !startup_profile::enabled(),
                                     crt_version_exports::initial_values(compat_version_.major,compat_version_.minor,compat_version_.build),visible_processors(runtime_.processor_count,x86_).count(),module_entry);
        if(name=="ntoskrnl.exe" && memory.mapped(GuestAddress{0x7ffe0000})){
            const auto offset=builtin_constant_address(name,"KeTickCount").value-base;
            memory.read(GuestAddress{0x7ffe0320},std::span(headers.bytes).subspan(offset,12));
        }
        if(msvcp_launch::owner(name)){
            const unsigned width=x86_?4U:8U;
            const auto private_base=msvcp_numeric_lifetime::money_image_address(x86_);
            const auto locators=private_base+runtime_.builtin_images.at(private_base).export_names.at("pad_locators");
            const auto locator=memory.load(GuestAddress{locators+(name=="msvcp120.dll"?width:0)},static_cast<std::uint8_t>(8*width));
            const auto pure=resolve("crt","_purecall").value;
            const auto at=detail::builtin_constant_rva+msvcp_facet_tables::basic_ios_area-16;
            for(unsigned i=0;i<width;++i){
                headers.bytes.at(at+i)=static_cast<std::uint8_t>(locator>>(i*8));
                headers.bytes.at(at+width+i)=static_cast<std::uint8_t>(pure>>(i*8));
            }
        }
        if(!msvcp_facet_tables::own_tables(name).empty())
            write_msvcp_facet_tables(memory,name,std::span(headers.bytes).subspan(detail::builtin_constant_rva,msvcp_iostream::readonly_size(name)));
        if(!msvcp_streambuf::own_table_symbols(name).empty())
            write_msvcp_streambuf_tables(name,std::span(headers.bytes).subspan(detail::builtin_constant_rva,4096));
        // 可寫資料的初值隨映像一起發布，IAT 與 GetProcAddress 之後可使用同一份資料。
        if(!msvcp_standard_outputs::streams(name,x86_).empty())
            msvcp_standard_outputs::copy_initial(*msvcp100_,memory,msvcp_detail::stream_version(name),
                std::span(headers.bytes).subspan(headers.writable,4096));
        const auto writable=builtin_writable_exports(name,x86_);
        for(std::size_t i=0;i<writable.size();++i){
            const auto& entry=writable[i];
            std::uint64_t value;
            if(entry.x86_name==msvcp_classic::classic_cell[0] || entry.x86_name==msvcp_classic::current_cell[0]){
                value=initial_msvcp_classic(memory,name);
            }else if(entry.x86_name=="_pctype" || entry.x86_name=="_pwctype"){
                const auto* owner=crt_token::provider(name);
                value=memory.load(GuestAddress{runtime_base_.value+crt_ctype_boot_cell(owner->slot,entry.x86_name=="_pwctype")},x86_?32:64);
            }else if(entry.initializer_symbol.empty())continue;
            else if(entry.copy_pointer_value){
                value=memory.load(resolve_service(entry.initializer_module,entry.initializer_symbol,true),x86_?32:64);
            }else if(entry.initializer_module==name || (entry.initializer_module==detail::builtin_provider_family(name) &&
                    entry.x86_name.starts_with("?_Ptr_"))){
                // 自身尚未發布，從本次生成的 EAT 取得真正公開的函式位址。
                value=base+headers.ordinals.at(headers.names.at(std::string(entry.initializer_symbol)));
            }else{
                const auto dependency=load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(entry.initializer_module),0,created,{},state);
                value=module_export(memory,dependency,entry.initializer_symbol,std::nullopt,created,0,state);
            }
            for(unsigned byte=0;byte<(x86_?4U:8U);++byte)
                headers.bytes[headers.writable+i*8+byte]=static_cast<std::uint8_t>(value>>(byte*8));
        }
        // 共用另一模組虛擬表與資料的 C++ 執行階段，物件會直接指向提供者的頁面；提供者必須一併映射。
        if(const auto owner=msvcp_streambuf::table_provider(name);owner!=name)
            load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(owner),0,created,{},state);
        if(headers.bytes.size()>capacity)throw ModuleError(8,"內建模組超過配置容量："+name+" size="+std::to_string(headers.bytes.size())+" capacity="+std::to_string(capacity));
        if(!memory.range_available(GuestAddress{base},headers.bytes.size()))throw ModuleError(8,"內建模組固定範圍已占用："+name);
        RuntimeImage image;image.base=base;image.size=headers.bytes.size();
        image.path=(system_driver?u"C:\\Windows\\System32\\drivers\\":u"C:\\Windows\\System32\\")+utf8_to_utf16(name);
        // 方法入口的目標資料槽接在提供者資料之後，不列入可配置的容量。
        image.provider_data_rva=static_cast<std::uint32_t>(headers.provider_data);
        image.provider_data_size=static_cast<std::uint32_t>(headers.provider_data_size-detail::builtin_method_cells_size(name));
        if(headers.method_code){
            image.method_code_rva=static_cast<std::uint32_t>(headers.method_code);image.method_cells_rva=static_cast<std::uint32_t>(headers.method_cells);
            image.method_slots=static_cast<std::uint32_t>(detail::builtin_method_slots(name));
        }
        if(name=="ntoskrnl.exe")image.provider_data_used=image.provider_data_size;
        // 檔案開啟與載入共用同一份引擎 PE；不取用微軟二進位，也不複製已被客體改寫的頁面。
        if(const auto error=publish_module_file(image.path,headers.bytes))throw ModuleError(error,"無法建立內建模組的唯讀檔案來源");
        image.export_names=std::move(headers.names);image.export_ordinals=std::move(headers.ordinals);
        image.export_forwarders=std::move(headers.forwarders);
        for(const auto& site:headers.return_sites)callback_return_sites::publish(x86_,site.kind,site.site,site.target);
        const auto prefix_size=headers.code;
        memory.map(GuestAddress{base},prefix_size,permission(Access::Read),std::span(headers.bytes).first(prefix_size));
        bool code_mapped=false,data_mapped=false,provider_mapped=false,readonly_mapped=false;
        try {
            const auto code_end=headers.code_end;
            if(code_end>headers.code){memory.map(GuestAddress{base+headers.code},code_end-headers.code,read_execute,std::span(headers.bytes).subspan(headers.code,code_end-headers.code));code_mapped=true;}
            if(headers.writable){
                memory.map(GuestAddress{base+headers.writable},4096,read_write,std::span(headers.bytes).subspan(headers.writable,4096));data_mapped=true;
            }
            if(headers.provider_data_size){memory.map(GuestAddress{base+headers.provider_data},headers.provider_data_size,permission(Access::Read),std::span(headers.bytes).subspan(headers.provider_data,headers.provider_data_size));provider_mapped=true;}
            memory.map(GuestAddress{base+headers.resource},headers.bytes.size()-headers.resource,permission(Access::Read),std::span(headers.bytes).subspan(headers.resource));readonly_mapped=true;
            runtime_.builtin_images.emplace(base,std::move(image));runtime_.modules.emplace(name,base);
            if(!crt_lowio_exports::exports(name,x86_).empty()){
                const auto& blocks=crt_locale_exports::provider(name)->version>=80?runtime_.versioned_lowio_blocks:runtime_.lowio_blocks;
                const auto table=base+headers.writable+crt_lowio_exports::table.offset;
                const unsigned width=x86_?4U:8U;
                for(unsigned i=0;i<blocks.size();++i)if(blocks[i])
                    memory.store(GuestAddress{table+i*width},static_cast<std::uint8_t>(width*8),blocks[i]);
            }
            if(const auto* owner=crt_token::provider(name);owner && crt_ctype_tables::owns(*owner))
                for(const auto& [id,thread]:threads_.items){(void)thread;sync_crt_thread_state(memory,id);}
            const auto stream_version=msvcp_detail::stream_version(name);
            if(stream_version && stream_version<100 && !msvcp_standard_outputs::streams(name,x86_).empty()){
                GuestState bootstrap{};
                register_msvcp_classic_cleanup(state?*state:bootstrap,memory,name,stream_version);
            }
            // 模組的 EAT 入口可被偵錯器下斷點。常駐程式經同一入口傳遞通知；
            // 模組尚未具現化時，各格預設指向私有實作。
            if(const auto* owner=crt_search::nlg_owner(name);owner && name!="msvcr120_app.dll" &&
               name!="vcruntime140.dll" && (!x86_ || name!="vcruntime140_1.dll")){
                const auto private_base=crt_search::image_address(x86_);
                const std::string prefix=name=="vcruntime140_1.dll"?"frameFh4":std::string(owner->prefix);
                const auto sites=private_base+runtime_.builtin_images.at(private_base).export_names.at(prefix+"NlgSites");
                const auto& published=runtime_.builtin_images.at(base);
                const auto width=x86_?4U:8U;
                const std::array labels{x86_?"_NLG_Dispatch2":"__NLG_Dispatch2",
                                        x86_?"_NLG_Return":"__NLG_Return2","_NLG_Return2"};
                for(unsigned i=0;i<(x86_?3U:2U);++i){
                    const auto rva=published.export_ordinals.at(published.export_names.at(labels[i]));
                    memory.store(GuestAddress{sites+i*width},static_cast<std::uint8_t>(width*8),base+rva);
                }
            }
            if(headers.entry){
                // 有 DllMain 的內建 PE 與一般 DLL 使用同一套引用計數、相依圖與卸載順序。
                auto& module=runtime_.loaded_modules.try_emplace(base).first->second;
                module.image=std::move(runtime_.builtin_images.at(base));runtime_.builtin_images.erase(base);
                module.image.entry=base+headers.entry;module.name=name;module.synthetic=true;
                module.no_thread_calls=true;module.notification_ready=true;
                module.mappings.emplace_back(base,prefix_size);
                if(code_mapped)module.mappings.emplace_back(base+headers.code,headers.code_end-headers.code);
                if(data_mapped)module.mappings.emplace_back(base+headers.writable,4096);
                if(provider_mapped)module.mappings.emplace_back(base+headers.provider_data,headers.provider_data_size);
                module.mappings.emplace_back(base+headers.resource,headers.bytes.size()-headers.resource);
                runtime_.modules.emplace(module_key(module.image.path),base);
                created.push_back(base);runtime_.module_order.push_back(base);
            }
        }catch(...){
            if(readonly_mapped)memory.unmap(GuestAddress{base+headers.resource});
            if(provider_mapped)memory.unmap(GuestAddress{base+headers.provider_data});
            if(data_mapped)memory.unmap(GuestAddress{base+headers.writable});
            if(code_mapped)memory.unmap(GuestAddress{base+headers.code});
            memory.unmap(GuestAddress{base});runtime_.builtin_images.erase(base);runtime_.loaded_modules.erase(base);
            std::erase_if(runtime_.modules,[&](const auto& item){return item.second==base;});
            std::erase(created,base);std::erase(runtime_.module_order,base);throw;
        }
        if(state)notify_dll(*state,memory,*module_image(base),1);
        return base;
    }
    // AS_IMAGE_RESOURCE（0x20）與 AS_DATAFILE（0x2）／DATAFILE_EXCLUSIVE（0x40）都只映射資源、不執行程式碼；
    // handle 低位元依 Windows 的 LDR_IS_IMAGEMAPPING（|2）與 LDR_IS_DATAFILE（|1）區分。資源 API 都以 RVA 存取，
    // 兩者共用映像版面；資料檔內容在載入時讀入，之後宿主檔案的變更不影響映射（與獨占開啟的效果相同）。
    const bool resource_only=(flags&0x62)!=0;
    // DONT_RESOLVE_DLL_REFERENCES：只映射映像，不載入相依 DLL、不初始化 TLS、不呼叫 DllMain（含執行緒通知）。
    const bool unresolved=!resource_only && (flags&1)!=0;
    if(runtime_.loaded_modules.size()+runtime_.resource_modules.size()>=256 || created.size()>=256)throw ModuleError(8,"DLL 數量超過 256");
    FileSnapshot source;
    std::u16string guest;
    if(!embedded.empty()) {
        guest=u"C:\\Windows\\System32\\"+utf8_to_utf16(name);
        if(const auto error=publish_module_file(guest,embedded,&source.source))
            throw ModuleError(error,"無法建立內建 PE 的唯讀檔案來源");
    }else {
        std::vector<std::u16string> candidates;
        if(!bare)candidates.push_back(requested);
        else for(const auto& directory:dll_search_directories(flags,search_directory))candidates.push_back(directory+requested);
        source.error=126;
        bool access_denied=false;
        for(const auto& candidate:candidates) {
            source=read_module_file(state,memory,candidate);
            if(!source.error)break;
            access_denied|=source.access_denied;
            if(source.error!=2 && source.error!=3 && source.error!=5)throw ModuleError(source.error,"無法讀取 DLL");
        }
        // 資源／資料檔映射走一般檔案開啟，找不到時回報 ERROR_FILE_NOT_FOUND，而不是 ERROR_MOD_NOT_FOUND。
        if(source.error)throw ModuleError(access_denied?5U:resource_only?2U:126U,(access_denied?"DLL 存取遭拒：":"找不到 DLL：")+key);
        guest=utf8_to_utf16(source.key);
        std::replace(guest.begin(),guest.end(),u'/',u'\\');
    }
    if(auto handle=find_module(guest))return handle;
    const auto bytes=embedded.empty()?std::span<const std::uint8_t>(*source.bytes):embedded;
    // LOAD_LIBRARY_REQUIRE_SIGNED_TARGET（0x80）：本次載入要求 Microsoft 簽章層級，與程序簽章政策並列檢查。
    if(embedded.empty() && !resource_only && (runtime_.signature_policy || (flags&0x80))){
        const auto signature=authenticate_microsoft_pe(bytes);const auto publisher=signature.publisher;const auto policy=runtime_.signature_policy|((flags&0x80)?1U:0U);
        const bool allowed=publisher!=PePublisher::Untrusted && (!(policy&1U) || publisher==PePublisher::Microsoft) && (!(policy&2U) || publisher==PePublisher::Store);
        if(!allowed)throw ModuleError(577,"DLL 不符合程序簽章政策："+signature.reason);
    }
    ParsedPeImage parsed;
    detail::PeLoadLayout layout;
    try {
        const auto select_base=[&](GuestAddress preferred,std::uint32_t size,PeArchitecture architecture){
            if(!resource_only && (architecture==PeArchitecture::X86)!=x86_)throw ModuleError(193,"DLL 與程序架構不一致");
            const auto limit=kernel_image_load_?UINT64_MAX:user_address_limit();
            // DLL 與 VirtualAlloc 共用空洞搜尋，同時尊重未 commit 的保留區。
            // preferred 不可覆蓋未載入 provider 的槽位；cursor 到頂時仍會回收低位址空洞。
            if(preferred.value>=65536 && preferred.value<limit && size<=limit-preferred.value &&
               find_free_virtual_range(memory,size,65536,preferred.value,preferred.value+size,preferred.value)==preferred.value)return preferred;
            const auto selected=find_free_virtual_range(memory,size,65536,65536,
                std::min<std::uint64_t>(UINT64_C(0x600000000000),user_address_limit()),runtime_.next_module_base);
            if(!selected)throw ModuleError(8,"沒有 DLL 映射位址");
            return GuestAddress{selected};
        };
        parsed=detail::prepare_pe_load(layout,bytes,{},true,memory.limit(),resource_only,select_base,kernel_image_load_);
    }catch(const std::invalid_argument& error){throw ModuleError(193,error.what());}
    const auto base=parsed.metadata.loaded_base.value;
    RuntimeModule module;module.image=std::move(parsed.runtime);module.image.path=guest;module.name=name;module.loading=true;
#ifdef X64ARM_HOST_SERVICES_TRANSLATION_IMAGE
    if(!resource_only && !source.source.empty())module.translation=TranslationImage{
        source.source,image_identity(source.source,bytes),parsed.metadata.loaded_base,
        parsed.metadata.preferred_base,parsed.metadata.image_size};
#endif
    // 映射未改寫的區段時仍須讀取原始快照。若全部區段都已獨立，先歸還讀取額度。
    if(layout.size()==parsed.mappings.size())source.bytes.reset();
    if(resource_only) {
        detail::map_pe_module(memory,parsed.metadata,layout,nullptr);
        for(const auto& region:layout)module.mappings.emplace_back(base+region.rva,region.size);
        const auto handle=base|((flags&0x20)?UINT64_C(2):UINT64_C(1));module.loading=false;
        try {runtime_.resource_modules.emplace(handle,std::move(module));created.push_back(handle);}
        catch(...) {for(const auto& region:layout)memory.unmap(GuestAddress{base+region.rva});runtime_.resource_modules.erase(handle);throw;}
        runtime_.next_module_base=std::max(runtime_.next_module_base,(base+parsed.metadata.image_size+65535)&~UINT64_C(65535));
        module_event(runtime_.module_events,"resource_load="+utf16_to_utf8(guest));return handle;
    }
    try {
        detail::map_pe_module(memory,parsed.metadata,layout,mappings_.get(),&module.image);
        install_guard(memory,module.image);
        for(const auto& region:layout)module.mappings.emplace_back(base+region.rva,region.size);
        runtime_.loaded_modules.emplace(base,std::move(module));created.push_back(base);
        // 失敗回收已由 loaded_modules 持有範圍；綁定只需匯入表。遞迴載入前釋放解析副本。
        layout.clear();
        source.bytes.reset();
        parsed.mappings.clear();
        runtime_.modules.emplace(name,base);runtime_.modules.emplace(module_key(guest),base);
        // 診斷：X64ARM_TRACE_MODULES=1 時印出載入模組的名稱、基址與映像大小，供剖析把客體 RIP 歸到模組。
        static const bool trace_modules=[] {const auto* value=std::getenv("X64ARM_TRACE_MODULES");return value && std::string_view(value)=="1";}();
        if(trace_modules)std::fprintf(stderr,"module_loaded pid=%d name=%s base=0x%llx size=0x%llx\n",static_cast<int>(process_id()),name.c_str(),
            static_cast<unsigned long long>(base),static_cast<unsigned long long>(parsed.metadata.image_size));
        auto& loaded=runtime_.loaded_modules.at(base);
        if(unresolved){
            // notification_ready 保持 false：附加步驟、執行緒通知與 FreeLibrary 的卸離都不會呼叫此模組。
            loaded.loading=false;runtime_.module_order.push_back(base);
            runtime_.next_module_base=std::max(runtime_.next_module_base,(base+parsed.metadata.image_size+65535)&~UINT64_C(65535));
            module_event(runtime_.module_events,"module_map_unresolved="+utf16_to_utf8(guest));
            return base;
        }
        initialize_module_tls(memory,loaded);
        loaded.notification_ready=true;
        if(state)notify_dll(*state,memory,loaded.image,1);
        const auto altered=(flags&0x108)?directory(guest):std::u16string(search_directory);
        bind_pe_imports(memory,parsed,[&](const PeImport& imported) {
            const auto count=created.size();std::uint64_t dependency=0;
            try{dependency=load_module(memory,utf8_to_utf16(imported.dll),flags,created,altered,state,&loaded.image);}
            catch(const ModuleError& error){
                // 明確選用 trap 時，只將未提供的 SDK 系統 API 綁到會停止的入口。
                // 真實 DLL 的遞迴依賴失敗不得被轉成 trap，也不建立虛構 provider。
                if(error.code==126 && created.size()==count && runtime_.trap_unresolved_imports && diagnostic_system_import(imported.dll))
                    return bind_import(imported.dll,imported.by_ordinal?"#"+std::to_string(imported.ordinal):imported.symbol,true);
                throw;
            }
            loaded.dependencies.insert(dependency);
            try{return GuestAddress{module_export(memory,dependency,imported.symbol,imported.by_ordinal?std::optional{imported.ordinal}:std::nullopt,created,0,state)};}
            catch(const ModuleError&) {
                if((!module_image(dependency) || synthetic_module(dependency)) && runtime_.trap_unresolved_imports)return bind_import(imported.dll,imported.by_ordinal?"#"+std::to_string(imported.ordinal):imported.symbol,true);
                throw;
            }
        });
        loaded.loading=false;runtime_.module_order.push_back(base);
        runtime_.next_module_base=std::max(runtime_.next_module_base,(base+parsed.metadata.image_size+65535)&~UINT64_C(65535));
        std::ostringstream event;event<<"module_load="<<utf16_to_utf8(guest)<<" base=0x"<<std::hex<<base<<" size="<<std::dec<<parsed.metadata.image_size;module_event(runtime_.module_events,event.str());
    }catch(...) {
        if(!runtime_.loaded_modules.contains(base))for(const auto& region:layout)if(memory.mapped(GuestAddress{base+region.rva}))memory.unmap(GuestAddress{base+region.rva});
        throw;
    }
    return base;
}
GuestAddress WindowsServices::bind_image_import(GuestMemory& memory,const PeImport& imported,std::uint64_t owner) {
    std::vector<std::uint64_t> created;
    try {
        const auto handle=load_module(memory,utf8_to_utf16(imported.dll),0,created,{},nullptr,module_image(owner));
        if(owner==runtime_.image.base)runtime_.main_dependencies.insert(handle);else runtime_.loaded_modules.at(owner).dependencies.insert(handle);
        try{return GuestAddress{module_export(memory,handle,imported.symbol,imported.by_ordinal?std::optional{imported.ordinal}:std::nullopt,created)};}
        catch(const ModuleError&) {
            if((!module_image(handle) || synthetic_module(handle)) && runtime_.trap_unresolved_imports)return bind_import(imported.dll,imported.by_ordinal?"#"+std::to_string(imported.ordinal):imported.symbol,true);
            throw;
        }
    }catch(const ModuleError& error) {
        if(error.code==126 && created.empty() && runtime_.trap_unresolved_imports && diagnostic_system_import(imported.dll))
            return bind_import(imported.dll,imported.by_ordinal?"#"+std::to_string(imported.ordinal):imported.symbol,true);
        // 應用程式 DLL 缺少或真實 DLL 的相依失敗仍回報 Windows loader error。
        for(auto it=created.rbegin();it!=created.rend();++it)unmap_module(memory,*it);
        throw PeDependencyError(error.code,"PE 相依模組載入失敗："+std::string(error.what())+"，Windows error="+std::to_string(error.code));
    }
}
void WindowsServices::prepare_suspended_start(GuestState& state) {
    suspended_start_=true;
    state.rip=GuestAddress{callback_return_sites::site(x86_,callback_return_sites::Kind::ThreadStart,thread_start_.value)};
    state.reg(x86_?Gpr::Rax:Gpr::Rcx)=runtime_.image.entry;state.reg(x86_?Gpr::Rbx:Gpr::Rdx)=peb_base_.value;
}
void WindowsServices::prepare_image_startup(GuestState& state) {
    // 暫停期間其他程序可能改寫了執行內容：先完成匯入與 DLL 初始化，再從恢復時的位置執行。
    if(suspended_start_)initial_thread_entry_=state.rip.value;
    if(initial_thread_entry_ || !runtime_.module_order.empty() || !runtime_.image.tls_callbacks.empty())state.rip=startup_entry_;
}
void WindowsServices::unmap_module(GuestMemory& memory,std::uint64_t base,GuestState* state) {
    if(const auto resource=runtime_.resource_modules.find(base);resource!=runtime_.resource_modules.end()) {
        for(const auto& [address,size]:resource->second.mappings)memory.unmap(GuestAddress{address},size);
        module_event(runtime_.module_events,"resource_unload="+utf16_to_utf8(resource->second.image.path));runtime_.resource_modules.erase(resource);return;
    }
    const auto found=runtime_.loaded_modules.find(base);if(found==runtime_.loaded_modules.end())return;
    detail::ProcedureAddressCache::instance().clear();
    const auto& module=found->second;
    if(state && module.notification_ready)notify_dll(*state,memory,module.image,2);
    if(module.tls_slot!=UINT32_MAX) {
        for(const auto& [id,thread]:threads_.items){
            (void)id;if(thread.status==ThreadStatus::Exited)continue;
            const auto vector=memory.load(GuestAddress{thread.teb+(x86_?0x2c:0x58)},x86_?32:64);
            memory.store(GuestAddress{vector+module.tls_slot*(x86_?4U:8U)},x86_?32:64,0);
        }
        runtime_.static_tls_slots[module.tls_slot]=false;
    }
    {
        // 卸載事件紀錄：映像丟棄前讀出 PE 標頭的 TimeDateStamp 與 CheckSum；檔名取路徑最後一段（最多 31 個字元）。
        RuntimeState::UnloadEvent event;event.base=module.image.base;event.size=module.image.size;event.sequence=runtime_.unload_sequence++;
        try{
            const auto header=module.image.base+memory.load(GuestAddress{module.image.base+0x3c},32);
            event.timestamp=static_cast<std::uint32_t>(memory.load(GuestAddress{header+8},32));event.checksum=static_cast<std::uint32_t>(memory.load(GuestAddress{header+24+64},32));
        }catch(const MemoryFault&){}
        const auto& path=module.image.path;const auto slash=path.find_last_of(u"\\/");event.name=slash==path.npos?path:path.substr(slash+1);
        if(runtime_.unload_events.size()<RuntimeState::unload_event_capacity)runtime_.unload_events.push_back(event);
        else runtime_.unload_events[event.sequence%RuntimeState::unload_event_capacity]=event;
        try{runtime_.write_unload_event(memory,x86_,event);}catch(const MemoryFault&){}
    }
    for(const auto& [address,size]:module.mappings){memory.discard(GuestAddress{address},size);runtime_.virtual_page_protections.erase(runtime_.virtual_page_protections.lower_bound(address),runtime_.virtual_page_protections.lower_bound(address+size));}
    module_event(runtime_.module_events,"module_unload="+utf16_to_utf8(module.image.path));
    detail::ProcedureAddressCache::instance().clear(); // 上面的卸載通知可能又查過這個模組。
    if(fidelityfx_)fidelityfx_->own.forget(base);
    if(xess_)xess_->own.forget(base);
    runtime_.loaded_modules.erase(found);
    std::erase_if(runtime_.modules,[&](const auto& item){return item.second==base;});
    std::erase(runtime_.module_order,base);runtime_.main_dependencies.erase(base);
    for(auto& [handle,other]:runtime_.loaded_modules){(void)handle;other.dependencies.erase(base);}
}
void WindowsServices::append_module_detach(ModuleOperation& operation,std::uint64_t base,bool unmap,std::uint64_t reserved) {
    const auto found=runtime_.loaded_modules.find(base);if(found==runtime_.loaded_modules.end())return;
    const auto& module=found->second;
    if(module.attached) {
        for(const auto target:module.image.tls_callbacks)operation.steps.push_back({{target,{base,0,0},true},base});
        if(module.image.entry)operation.steps.push_back({{module.image.entry,{base,0,reserved},false,true},base});
    }
    operation.steps.push_back({{},base,false,false,unmap});
}
std::optional<std::uint32_t> WindowsServices::start_module_operation(GuestState& state,GuestMemory& memory,ModuleOperation operation) {
    // 映像已完成映射／匯入繫結，但 TLS 與 DllMain 尚未執行。
    // 重複 LoadLibrary 沒有 created 項目；資源映射不屬於可執行 DLL。
    if(!operation.unloading)for(const auto base:operation.created)
        if(runtime_.loaded_modules.contains(base))emit_debug_module(state,memory,base,true);
    if(!operation.unloading && operation.steps.empty()) {
        for(const auto handle:runtime_.module_order) {
            const auto& module=runtime_.loaded_modules.at(handle);
            if(module.attached || !module.notification_ready || (!operation.startup && std::find(operation.created.begin(),operation.created.end(),handle)==operation.created.end()))continue;
            // PE 的 TLS 回呼保留參數為零，只有 DllMain 依啟動來源區分。
            for(const auto target:module.image.tls_callbacks)operation.steps.push_back({{target,{handle,1,0},true},handle});
            if(module.image.entry)operation.steps.push_back({{module.image.entry,{handle,1,operation.startup?1U:0U},false,true},handle,true});
            operation.steps.push_back({{},handle,false,true});
        }
        if(operation.startup)for(const auto target:runtime_.image.tls_callbacks)operation.steps.push_back({{target,{runtime_.image.base,1,0},true}});
    }
    if(operation.steps.empty()) {
        if(operation.exit_thread)return exit_thread(state,memory,operation.thread_exit_code);
        if(!operation.startup)complete_call(state,memory,operation.result);
        return std::nullopt;
    }
    runtime_.loader_owner=threads_.current;++runtime_.loader_depth;
    publish_loader_lock(memory,peb_base_.value,x86_,thread_identifier(runtime_.loader_owner),runtime_.loader_depth);
    const auto id=runtime_.next_module_operation++;
    runtime_.module_operations.emplace(id,std::move(operation));
    return advance_module_operation(state,memory,id);
}
std::optional<std::uint32_t> WindowsServices::advance_module_operation(GuestState& state,GuestMemory& memory,std::uint64_t id) {
    auto& operation=runtime_.module_operations.at(id);
    while(operation.index<operation.steps.size()) {
        const auto step=operation.steps[operation.index];
        if(step.callback.target) {
            start_callbacks(state,memory,{step.callback},Continuation::ModuleOperation,id);return std::nullopt;
        }
        if(step.complete)runtime_.loaded_modules.at(step.module).attached=true;
        if(step.unmap){unmap_module(memory,step.module,&state);emit_debug_module(state,memory,step.module,false);}
        ++operation.index;
    }
    const auto result=operation.result;const auto error=operation.error;const bool startup=operation.startup;
    const auto end_thread=operation.exit_thread;const auto thread_exit_code=operation.thread_exit_code;
    runtime_.module_operations.erase(id);
    if(!--runtime_.loader_depth)runtime_.loader_owner=0;
    publish_loader_lock(memory,peb_base_.value,x86_,thread_identifier(runtime_.loader_owner),runtime_.loader_depth);
    publish_loader_data(memory);
    if(error)last_error_=error;
    if(end_thread)return exit_thread(state,memory,thread_exit_code);
    if(startup){if(error)return 0xc0000142U;return std::nullopt;}
    complete_call(state,memory,error?0:result);return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::resume_module_operation(GuestState& state,GuestMemory& memory,const CallbackFrame& frame,std::uint64_t result) {
    auto& operation=runtime_.module_operations.at(frame.value);
    const auto step=operation.steps.at(operation.index);
    if(step.check_result && !static_cast<std::uint32_t>(result)) {
        module_event(runtime_.module_events,"module_error=1114 DllMain 回傳 FALSE："+utf16_to_utf8(runtime_.loaded_modules.at(step.module).image.path));
        runtime_.loaded_modules.at(step.module).attached=true;
        operation.error=1114;operation.result=0;operation.rollback=true;operation.unloading=true;
        operation.steps.clear();operation.index=0;
        std::set<std::uint64_t> cleanup(operation.created.begin(),operation.created.end());
        for(auto it=runtime_.module_order.rbegin();it!=runtime_.module_order.rend();++it)if(cleanup.erase(*it))append_module_detach(operation,*it,true);
        for(auto it=cleanup.rbegin();it!=cleanup.rend();++it)append_module_detach(operation,*it,true);
    }else ++operation.index;
    return advance_module_operation(state,memory,frame.value);
}
std::optional<std::uint32_t> WindowsServices::fail_module_initialization(GuestState& state,GuestMemory& memory,std::uint64_t id){
    auto& operation=runtime_.module_operations.at(id);const auto step=operation.steps.at(operation.index);
    // DllMain 逸出的例外由載入器攔下。與回 FALSE 不同，失敗 DLL 不接收 PROCESS_DETACH。
    if(auto module=runtime_.loaded_modules.find(step.module);module!=runtime_.loaded_modules.end())module->second.attached=false;
    module_event(runtime_.module_events,"module_error=1114 DllMain 初始化例外");
    operation.error=1114;operation.result=0;operation.rollback=true;operation.unloading=true;operation.steps.clear();operation.index=0;
    std::set<std::uint64_t> cleanup(operation.created.begin(),operation.created.end());
    for(auto it=runtime_.module_order.rbegin();it!=runtime_.module_order.rend();++it)if(cleanup.erase(*it))append_module_detach(operation,*it,true);
    for(auto it=cleanup.rbegin();it!=cleanup.rend();++it)append_module_detach(operation,*it,true);
    return advance_module_operation(state,memory,id);
}
std::optional<std::uint32_t> WindowsServices::resume_loader_notification_exception(GuestState& state,GuestMemory& memory,std::size_t depth) {
    auto& frame=runtime_.callbacks.at(depth);
    const auto failed=frame.callbacks.at(frame.index);
    if((!failed.tls_initializer && !failed.dll_initializer) || failed.arguments.size()<2)throw HostCallFault("載入器例外邊界缺少初始化 callback");
    const auto same_group=[&](const GuestCallback& callback) {
        return callback.tls_initializer && callback.arguments.size()>=2 &&
            callback.arguments[0]==failed.arguments[0] && callback.arguments[1]==failed.arguments[1];
    };
    // TLS 略過同一 array 的剩餘項目；非 attach 的 DllMain 只略過目前通知。
    if(frame.continuation==Continuation::ModuleOperation) {
        const auto id=frame.value;auto& operation=runtime_.module_operations.at(id);
        ++operation.index;
        if(failed.tls_initializer)while(operation.index<operation.steps.size() && same_group(operation.steps[operation.index].callback))++operation.index;
        discard_callbacks(depth,state,memory);
        return advance_module_operation(state,memory,id);
    }
    if(failed.tls_initializer)while(frame.index+1<frame.callbacks.size() && same_group(frame.callbacks[frame.index+1]))++frame.index;
    state.reg(Gpr::Rax)=0;
    return resume_callback(state,memory);
}
std::vector<GuestCallback> WindowsServices::module_thread_callbacks(std::uint32_t reason) const {
    std::vector<GuestCallback> callbacks;
    auto append=[&](std::uint64_t base){const auto& module=runtime_.loaded_modules.at(base);if(!module.attached || module.no_thread_calls)return;
        for(const auto target:module.image.tls_callbacks)callbacks.push_back({target,{base,reason,0},true});
        if(module.image.entry)callbacks.push_back({module.image.entry,{base,reason,0},false,true});
    };
    if(reason==2)for(const auto handle:runtime_.module_order)append(handle);
    else for(auto it=runtime_.module_order.rbegin();it!=runtime_.module_order.rend();++it)append(*it);
    return callbacks;
}
bool WindowsServices::await_loader(GuestState& state,GuestMemory& memory) {
    if(!runtime_.loader_owner || runtime_.loader_owner==threads_.current)return false;
    auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::LoaderRetry;
    schedule(state,memory);return true;
}
// 依 load_module 的命名規則（補副檔名、API Set 宿主、啟用內容重新導向）只查已在表中的模組，不讀檔、不建立任何模組。
std::uint64_t WindowsServices::loaded_module_named(const GuestMemory& memory,std::u16string requested,const GuestState& state) const {
    std::replace(requested.begin(),requested.end(),u'/',u'\\');
    auto key=module_key(requested);
    if(basename(key).find('.')==std::string::npos){requested+=u".dll";key+=".dll";}
    if(const auto host=api_set_target(key,memory,&state))return host->empty()?0:find_module(utf8_to_utf16(*host));
    if(key.find('\\')==key.npos)
        if(const auto redirected=activation_module_path(memory,utf8_to_utf16(key)))return find_module(*redirected);
    return find_module(requested);
}
// 不改模組集合的模組服務：LoadLibrary 命中已完成初始化的模組時只增加參照，GetModuleHandle 只查表，FreeLibrary 在仍有其他參照、
// 已釘選或屬於主映像相依時只減少參照。任何其他情形在改動前回 false。
bool WindowsServices::reference_loaded_module(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    if(runtime_.loader_owner || !runtime_.module_operations.empty() || kernel_image_load_)return false;
    const WindowsCall call(state,memory,service);const auto symbol=service.symbol;
    const auto builtin=[&](std::uint64_t base){
        return base==runtime_.image.base || std::any_of(runtime_.modules.begin(),runtime_.modules.end(),[&](const auto& item){return item.second==base;});
    };
    if(symbol=="FreeLibrary"){
        const auto base=call(0);
        if(runtime_.resource_modules.contains(base))return false;
        if(const auto found=runtime_.loaded_modules.find(base);found!=runtime_.loaded_modules.end()){
            auto& module=found->second;
            if(!module.attached || !module.references || (module.references<2 && !module.pinned && !runtime_.main_dependencies.contains(base)))return false;
            --module.references;
        }else if(!builtin(base))return false;
        call.return_to(state,1);return true;
    }
    const bool loading=symbol.starts_with("LoadLibrary");
    if(!call(0) || (loading && symbol.starts_with("LoadLibraryEx") && (call(1) || (static_cast<std::uint32_t>(call(2))&~0x1f08U) || (static_cast<std::uint32_t>(call(2))&0x100U))))return false;
    // 診斷用的拒載名單由完整路徑判斷。
    static const bool diagnosing=std::getenv("X64ARM_DIAG_REFUSE_DLL")!=nullptr;
    if(diagnosing)return false;
    const auto base=loaded_module_named(memory,read_name(memory,call(0),symbol.ends_with('W')),state);
    if(!base)return false;
    if(const auto found=runtime_.loaded_modules.find(base);found!=runtime_.loaded_modules.end()){
        if(!found->second.attached || !found->second.notification_ready)return false;
        if(loading)++found->second.references;
    }else if(!builtin(base))return false;
    call.return_to(state,base);return true;
}
std::optional<std::uint32_t> WindowsServices::invoke_module(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    if(await_loader(state,memory))return std::nullopt;
    // 檔案回呼可等待／重入；載入鎖涵蓋來源讀取、映射、匯入與操作交接。
    // DllMain／TLS 的非同步部分由既有 ModuleOperation 接續持有自己的深度。
    if(runtime_.loader_depth==UINT32_MAX)throw HostCallFault("loader lock 遞迴深度溢位");
    runtime_.loader_owner=threads_.current;++runtime_.loader_depth;
    publish_loader_lock(memory,peb_base_.value,x86_,thread_identifier(runtime_.loader_owner),runtime_.loader_depth);
    struct LoaderScope {WindowsServices& self;GuestMemory& memory;
        ~LoaderScope(){if(self.runtime_.loader_depth && !--self.runtime_.loader_depth)self.runtime_.loader_owner=0;
            publish_loader_lock(memory,self.peb_base_.value,self.x86_,self.thread_identifier(self.runtime_.loader_owner),self.runtime_.loader_depth);
            try{self.publish_loader_data(memory);}catch(...){}}} scope{*this,memory};
    const WindowsCall call(state,memory,service);const auto arg=[&](unsigned i){return call(i);};
    const auto symbol=service.symbol.starts_with("K32")?service.symbol.substr(3):service.symbol;const bool wide=symbol.ends_with('W');std::uint64_t result=0;
    const auto previous_error=last_error_;
    std::vector<std::uint64_t> created;
    try {
        if(symbol=="MmGetSystemRoutineAddress"){
            const auto descriptor=arg(0)?read_counted_header(memory,arg(0),x86_):GuestCountedString{};
            if(descriptor.buffer && descriptor.length && !(descriptor.length&1) && descriptor.length<=descriptor.capacity){
                const auto routine=utf16_to_utf8(read_counted_wide(memory,descriptor));
                // 兩個系統映像共用載入鎖與具名 PE 匯出解析。保留名稱大小寫及實際轉送目的位址。
                for(const auto path:{u"C:\\Windows\\System32\\ntoskrnl.exe",u"C:\\Windows\\System32\\hal.dll"}){
                    const auto handle=load_module(memory,path,0x800,created,{},&state);
                    const auto image=runtime_.builtin_images.find(handle);
                    if(image==runtime_.builtin_images.end() || !image->second.export_names.contains(routine))continue;
                    result=module_export(memory,handle,routine,std::nullopt,created,0,&state);
                    break;
                }
            }
            if(!created.empty()){
                ModuleOperation operation;operation.created=std::move(created);operation.result=result;
                last_error_=previous_error;
                return start_module_operation(state,memory,std::move(operation));
            }
        }else if(symbol.starts_with("EnumProcessModules") || symbol=="GetModuleInformation") {
            if(!current_process_handle(arg(0),0x410))throw ModuleError(current_process_handle(arg(0))?5:process_object_type(arg(0))==u"Process"?50:6,"程序模組查詢權限不足或不支援遠端程序");
            const unsigned width=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(width*8);
            if(symbol=="GetModuleInformation") {
                const auto* image=module_image(arg(1));if(!image || image->private_code)throw ModuleError(6,"無效模組 handle");
                const unsigned size=x86_?12U:24U;if(arg(3)<size)throw ModuleError(122,"MODULEINFO 緩衝區過小");
                memory.write(GuestAddress{arg(2)},std::vector<std::uint8_t>(size));
                memory.store(GuestAddress{arg(2)},bits,image->base);memory.store(GuestAddress{arg(2)+width},32,image->size);
                memory.store(GuestAddress{arg(2)+(x86_?8U:16U)},bits,image->entry);
            } else {
                const auto filter=symbol.ends_with("Ex")?static_cast<std::uint32_t>(arg(4)):0U;
                if(filter>3)throw ModuleError(87,"無效模組篩選旗標");
                std::vector<std::uint64_t> modules;
                // Win32 呼叫忽略 WOW64 篩選；64 位元客體只存在本架構模組。
                if(x86_ || filter!=1){
                    if(runtime_.image.base)modules.push_back(runtime_.image.base);
                    for(auto base:runtime_.module_order)if(runtime_.loaded_modules.contains(base))modules.push_back(base);
                    for(const auto& [base,image]:runtime_.builtin_images)if(!image.private_code)modules.push_back(base);
                }
                const auto count=std::min<std::size_t>(modules.size(),static_cast<std::uint32_t>(arg(2))/width);
                if(count)memory.check(GuestAddress{arg(1)},count*width,Access::Write);
                memory.store(GuestAddress{arg(3)},32,modules.size()*width);
                for(std::size_t i=0;i<count;++i)memory.store(GuestAddress{arg(1)+i*width},bits,modules[i]);
            }
            result=1;
        }else if(symbol.starts_with("GetModuleFileName") || symbol.starts_with("GetModuleBaseName") || symbol.starts_with("GetProcessImageFileName") || symbol.starts_with("QueryFullProcessImageName")) {
            const bool full=symbol.starts_with("QueryFullProcessImageName"),process_path=full || symbol.starts_with("GetProcessImageFileName"),basename=symbol.starts_with("GetModuleBaseName");
            const bool extended=symbol.starts_with("GetModuleFileNameEx") || basename;
            if(extended && !current_process_handle(arg(0),!arg(1)?0x1000U:0x410U) && !(!arg(1) && current_process_handle(arg(0),0x400U)))throw ModuleError(current_process_handle(arg(0))?5:process_object_type(arg(0))==u"Process"?50:6,"模組路徑查詢權限不足或不支援遠端程序");
            if(full && (arg(1)>1 || !arg(3)))throw ModuleError(87,"程序路徑格式或長度指標無效");
            const auto value=[&](unsigned i){return arg(i+(extended?1U:0U));};
            const auto handle=process_path || !value(0)?runtime_.image.base:value(0);const auto* image=module_image(handle);
            std::u16string path;
            if(process_path){
                std::uint32_t pid{};
                std::uint64_t birth{};
                auto error=process_memory_target(memory,arg(0),0x1000U,pid,birth);
                if(error==5)error=process_memory_target(memory,arg(0),0x400U,pid,birth);
                if(error)throw ModuleError(error,"無法取得程序映像查詢權限");
                if(const auto path_error=process_image_path(memory,pid,path,birth))
                    throw ModuleError(path_error,"無法取得程序映像路徑");
            }else if(image && !image->private_code)path=image->path;
            else {
                const auto found=std::find_if(runtime_.modules.begin(),runtime_.modules.end(),[&](const auto& item){return item.second==handle;});
                if(found==runtime_.modules.end())throw ModuleError(126,"無效模組 handle");path=u"C:\\Windows\\System32\\"+utf8_to_utf16(found->first);
            }
            if(path.empty()) {const auto argv=memory.load(GuestAddress{runtime_.wargv_cell},x86_?32:64);path=read_utf16(memory,GuestAddress{memory.load(GuestAddress{argv},x86_?32:64)});if(path.find(u':')==path.npos)path=u"C:\\"+path;}
            if(basename){const auto at=path.find_last_of(u"\\/");if(at!=path.npos)path.erase(0,at+1);}
            if(process_path && (!full || arg(1))){if(path.size()<3 || path[1]!=u':')throw ModuleError(50,"無法對應此路徑的 NT 裝置名稱");path=windows_device_name(path[0])+path.substr(2);}
            const auto output=full?arg(2):process_path?arg(1):value(1);
            const auto capacity=full?static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)},32)):static_cast<std::uint32_t>(process_path?arg(2):value(2));
            if(!capacity)throw ModuleError(122,"模組路徑 buffer 為空");if(!output)throw ModuleError(87,"模組路徑指標為空");
            const auto ansi=utf16_to_ansi(path);const auto size=wide?path.size():ansi.size();result=std::min<std::uint64_t>(size,capacity);
            if(process_path && size>=capacity)throw ModuleError(122,"程序路徑 buffer 過小");
            const auto count=std::min<std::size_t>(size,capacity-1);if(extended || process_path)result=count;
            if(wide)memory.write(GuestAddress{output},utf16_bytes(path.substr(0,count)));
            else {std::vector<std::uint8_t> bytes(ansi.begin(),ansi.begin()+static_cast<std::ptrdiff_t>(count));bytes.push_back(0);memory.write(GuestAddress{output},bytes);}
            if(size>=capacity)last_error_=122;
            if(full){memory.store(GuestAddress{arg(3)},32,count);result=1;}
        }else if(symbol=="SetDefaultDllDirectories") {
            const auto flags=static_cast<std::uint32_t>(arg(0));
            if(!flags || (flags&~0x1e00U))throw ModuleError(87,"預設 DLL 搜尋旗標不合法");
            runtime_.default_dll_directories=(flags&0x1000)?((flags&~0x1000U)|0xe00U):flags;result=1;
        }else if(symbol=="AddDllDirectory") {
            if(!arg(0))throw ModuleError(87,"DLL 目錄指標為空");
            auto path=read_name(memory,arg(0),true);std::replace(path.begin(),path.end(),u'/',u'\\');
            const bool drive=path.size()>=3 && ((path[0]>=u'A' && path[0]<=u'Z') || (path[0]>=u'a' && path[0]<=u'z')) && path[1]==u':' && path[2]==u'\\';
            if(path.empty() || (!drive && path.front()!=u'\\'))throw ModuleError(87,"DLL 目錄必須是絕對路徑");
            if(path.front()==u'\\' && !path.starts_with(u"\\\\"))path=runtime_.current_directory.substr(0,2)+path;
            if(runtime_.added_dll_directories.size()>=1024)throw ModuleError(8,"DLL 搜尋目錄超過 1024");
            if(!path.ends_with(u'\\'))path+=u'\\';
            result=runtime_.allocate_wait_handle();runtime_.added_dll_directories.emplace(result,std::move(path));
        }else if(symbol=="RemoveDllDirectory") {
            if(!runtime_.added_dll_directories.erase(arg(0)))throw ModuleError(87,"DLL 目錄 cookie 無效");
            result=1;
        }else if(symbol.starts_with("SetDllDirectory")) {
            auto path=arg(0)?read_name(memory,arg(0),wide):std::u16string{};
            if(!path.empty()) {
                std::replace(path.begin(),path.end(),u'/',u'\\');if(!path.ends_with(u'\\'))path+=u'\\';
            }
            runtime_.dll_directory=std::move(path);runtime_.exclude_current_dll_directory=arg(0)!=0;result=1;
        }else if(symbol.starts_with("GetDllDirectory")) {
            auto path=runtime_.dll_directory;if(!path.empty() && path.back()==u'\\')path.pop_back();
            const auto ansi=utf16_to_ansi(path);const auto length=wide?path.size():ansi.size();const auto capacity=static_cast<std::uint32_t>(arg(0));
            result=length>=capacity?length+1:length;
            if(capacity>length){if(wide)memory.write(GuestAddress{arg(1)},utf16_bytes(path));else{std::vector<std::uint8_t> bytes(ansi.begin(),ansi.end());bytes.push_back(0);memory.write(GuestAddress{arg(1)},bytes);}}
            if(path.empty())result=0;
        }else if(symbol.starts_with("LoadLibrary")) {
            auto flags=symbol.starts_with("LoadLibraryEx")?static_cast<std::uint32_t>(arg(2)):0U;
            if(!arg(0) || (symbol.starts_with("LoadLibraryEx") && arg(1)) || (flags&~0x3ffbU) || ((flags&8) && (flags&0x1f00)) || (flags&0x42)==0x42)throw ModuleError(87,"LoadLibraryEx 參數或旗標不合法");
            // LOAD_IGNORE_CODE_AUTHZ_LEVEL（0x10）：本環境沒有 AppLocker／軟體限制原則可略過，照一般載入。
            // AS_DATAFILE（0x2）／DATAFILE_EXCLUSIVE（0x40）、DONT_RESOLVE_DLL_REFERENCES（0x1）、
            // REQUIRE_SIGNED_TARGET（0x80）與 SAFE_CURRENT_DIRS（0x2000）由 load_module 依旗標處理。
            auto name=read_name(memory,arg(0),wide);
            // 診斷（預設關閉）：X64ARM_DIAG_REFUSE_DLL=<檔名> 讓同名 DLL 的 LoadLibrary 回 ERROR_MOD_NOT_FOUND，
            // 用來確認注入模組（例如 Steam 覆蓋層）是否影響程式行為；不是相容性設定。
            static const std::string refused_dll=[] {const auto* value=std::getenv("X64ARM_DIAG_REFUSE_DLL");return value?module_key(utf8_to_utf16(value)):std::string{};}();
            if(!refused_dll.empty() && basename(module_key(name))==refused_dll)throw ModuleError(126,"診斷：X64ARM_DIAG_REFUSE_DLL 拒絕載入");
            if((flags&0x100) && !(name.size()>=3 && name[1]==u':' && (name[2]==u'\\' || name[2]==u'/')))throw ModuleError(87,"DLL_LOAD_DIR 必須指定完整路徑");
            if(flags&0x1000)flags=(flags&~0x1000U)|0xe00;
            const auto handle=load_module(memory,std::move(name),flags,created,{},&state);
            if(auto found=runtime_.loaded_modules.find(handle);found!=runtime_.loaded_modules.end())++found->second.references;
            ModuleOperation operation;operation.created=std::move(created);operation.result=handle;
            return start_module_operation(state,memory,std::move(operation));
        }else if(symbol=="GetModuleHandleA" || symbol=="GetModuleHandleW" || symbol.starts_with("GetModuleHandleEx")) {
            const bool extended=symbol.starts_with("GetModuleHandleEx");const auto flags=extended?static_cast<std::uint32_t>(arg(0)):0U;
            const auto pointer=arg(extended?1:0);
            if(extended && ((flags&~7U) || (flags&3U)==3U || !arg(2)))throw ModuleError(87,"GetModuleHandleEx 參數不合法");
            if(extended)memory.check(GuestAddress{arg(2)},x86_?4:8,Access::Write);
            if(flags&4U){const auto* image=module_image(pointer,true);result=image && !image->private_code?image->base:0;}
            else if(!pointer)result=runtime_.image.base;
            else {
                auto name=read_name(memory,pointer,wide);
                auto key=module_key(name);
                if(basename(key).find('.')==std::string::npos)key+=".dll";
                const auto target=api_set_target(key,memory,&state);
                if(target && !target->empty())name=utf8_to_utf16(*target);
                const auto redirected=target?std::nullopt:activation_module_path(memory,utf8_to_utf16(key));
                if(!target || !target->empty())result=find_module(redirected?*redirected:name);
                // GetModuleHandle 只查詢已載入的完整 PE；合成系統模組沿用延後具現化。
                if(!result && !redirected && key.find('\\')==key.npos){
                    const auto provider=target.value_or(windows_api_set_host(key));
                    if(!provider.empty() && detail::builtin_pe_bytes(provider,x86_).empty() && !msvcp_atexit::module(provider,x86_) && builtin_module(provider))
                        result=load_module(memory,name,0,created,{},&state);
                }
            }
            if(extended) {
                memory.store(GuestAddress{arg(2)},x86_?32:64,result);
                if(auto found=runtime_.loaded_modules.find(result);found!=runtime_.loaded_modules.end()) {if(flags&1U)found->second.pinned=true;else if(!(flags&2U))++found->second.references;}
                result=result?1:0;
            }
            if(!result)last_error_=126;
        }else if(symbol=="GetProcAddress") {
            const auto ordinal=arg(1)<=65535?std::optional{static_cast<std::uint16_t>(arg(1))}:std::nullopt;
            const auto name=ordinal?std::string{}:read_string(memory,arg(1));
            const auto module=arg(0);
            const auto address=module_export(memory,module?module:runtime_.image.base,name,ordinal,created,0,&state);
            if(created.empty() && (ordinal || !name.empty()))detail::ProcedureAddressCache::instance().insert(this,module,name,ordinal.value_or(0),address);
            ModuleOperation operation;operation.created=std::move(created);operation.result=address;
            return start_module_operation(state,memory,std::move(operation));
        }else if(symbol=="DisableThreadLibraryCalls") {
            auto found=runtime_.loaded_modules.find(arg(0));
            if(found==runtime_.loaded_modules.end())throw ModuleError(126,"無效 DLL");
            if(found->second.image.tls_index || !found->second.image.tls_callbacks.empty())throw ModuleError(87,"DLL 使用 static TLS");
            found->second.no_thread_calls=true;result=1;
        }else if(symbol=="FreeLibrary" || symbol=="FreeLibraryAndExitThread") {
            if(runtime_.resource_modules.contains(arg(0))) {
                unmap_module(memory,arg(0),&state);
                if(symbol=="FreeLibraryAndExitThread")return exit_thread(state,memory,static_cast<std::uint32_t>(arg(1)));
                call.return_to(state,1);return std::nullopt;
            }
            auto found=runtime_.loaded_modules.find(arg(0));
            if(found==runtime_.loaded_modules.end()) {
                if(arg(0)!=runtime_.image.base && std::none_of(runtime_.modules.begin(),runtime_.modules.end(),[&](const auto& item){return item.second==arg(0);}))throw ModuleError(6,"無效 DLL handle");result=1;
            }else {
                if(found->second.references)--found->second.references;
                std::set<std::uint64_t> live=runtime_.main_dependencies;
                // 尚未附加但即將附加的模組保留；只映射（DONT_RESOLVE_DLL_REFERENCES）的模組永遠不附加，引用歸零即可卸載。
                for(const auto& [base,module]:runtime_.loaded_modules)if(module.references || module.pinned || (!module.attached && module.notification_ready))live.insert(base);
                // 外層卸載已取得這批 DLL 的 detach／unmap 責任。通知中的巢狀 FreeLibrary
                // 可以釋放其他 DLL，但不得重入同一批通知或提前移除其執行中的映像。
                for(const auto& [id,active]:runtime_.module_operations){
                    (void)id;if(!active.unloading)continue;
                    for(std::size_t i=active.index;i<active.steps.size();++i)if(active.steps[i].module)live.insert(active.steps[i].module);
                }
                bool changed=true;while(changed){changed=false;for(const auto& [base,module]:runtime_.loaded_modules)if(live.contains(base))for(const auto dependency:module.dependencies)changed=live.insert(dependency).second || changed;}
                ModuleOperation operation;operation.unloading=true;operation.result=1;
                operation.exit_thread=symbol=="FreeLibraryAndExitThread";
                operation.thread_exit_code=operation.exit_thread?static_cast<std::uint32_t>(arg(1)):0;
                for(auto it=runtime_.module_order.rbegin();it!=runtime_.module_order.rend();++it)if(!live.contains(*it))append_module_detach(operation,*it,true);
                return start_module_operation(state,memory,std::move(operation));
            }
        }else throw HostCallFault("未實作此模組 API");
    }catch(const ModuleError& error) {
        for(auto it=created.rbegin();it!=created.rend();++it)unmap_module(memory,*it,&state);
        last_error_=error.code;result=0;
        module_event(runtime_.module_events,"module_error="+std::to_string(error.code)+" "+error.what());
    }catch(const std::invalid_argument& error) {
        for(auto it=created.rbegin();it!=created.rend();++it)unmap_module(memory,*it,&state);
        last_error_=193;result=0;module_event(runtime_.module_events,"module_error=193 "+std::string(error.what()));
    }catch(const std::bad_alloc&) {
        for(auto it=created.rbegin();it!=created.rend();++it)unmap_module(memory,*it,&state);
        last_error_=8;result=0;module_event(runtime_.module_events,"module_error=8 模組／TLS 配置超過客體記憶體預算");
    }
    if(symbol=="MmGetSystemRoutineAddress")last_error_=previous_error;
    if(symbol=="FreeLibraryAndExitThread")return exit_thread(state,memory,static_cast<std::uint32_t>(arg(1)));
    call.return_to(state,result);return std::nullopt;
}
std::pair<std::uint64_t,std::uint32_t> WindowsServices::load_kernel_image(GuestMemory& memory,const std::u16string& path){
    // 核心驅動映像經同一模組管理員映射、重定位與綁定匯入；不呼叫 DllMain，由驅動宿主執行 DriverEntry。
    std::vector<std::uint64_t> created;kernel_image_load_=true;
    struct Reset {bool& flag;~Reset(){flag=false;}} reset{kernel_image_load_};
    try{return {load_module(memory,path,8,created),0};}
    catch(const ModuleError& error){for(auto it=created.rbegin();it!=created.rend();++it)unmap_module(memory,*it);module_event(runtime_.module_events,"module_error="+std::to_string(error.code)+" "+error.what());return {0,error.code};}
    catch(const std::invalid_argument& error){for(auto it=created.rbegin();it!=created.rend();++it)unmap_module(memory,*it);module_event(runtime_.module_events,"module_error=193 "+std::string(error.what()));return {0,193};}
    catch(const std::bad_alloc&){for(auto it=created.rbegin();it!=created.rend();++it)unmap_module(memory,*it);return {0,8};}
}
std::string WindowsServices::module_diagnostics() const {
    return runtime_.module_events.render();
}

std::array<std::uint8_t,32> WindowsServices::image_identity(const std::filesystem::path& source,std::span<const std::uint8_t> bytes){
#if defined(__APPLE__)
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_IDENTITY_CACHE");return !value || std::string_view(value)!="0";}();
    struct stat info{};
    if(!enabled || ::stat(source.c_str(),&info)<0 || !S_ISREG(info.st_mode) || static_cast<std::uint64_t>(info.st_size)!=bytes.size())
        return SmapCache::source_identity(bytes);
    static const std::filesystem::path directory=[] {
        const auto base=host_user_directory(false);if(base.empty())return std::filesystem::path{};
        std::error_code error;auto path=base/"x64arm-identity-cache";std::filesystem::create_directories(path,error);
        return error?std::filesystem::path{}:path;
    }();
    if(directory.empty())return SmapCache::source_identity(bytes);
    char name[160];
    std::snprintf(name,sizeof(name),"%llx-%llx-%llx-%lld.%ld-%lld.%ld",static_cast<unsigned long long>(info.st_dev),static_cast<unsigned long long>(info.st_ino),
        static_cast<unsigned long long>(info.st_size),static_cast<long long>(info.st_mtimespec.tv_sec),static_cast<long>(info.st_mtimespec.tv_nsec),
        static_cast<long long>(info.st_ctimespec.tv_sec),static_cast<long>(info.st_ctimespec.tv_nsec));
    const auto path=directory/name;
    std::array<std::uint8_t,32> identity{};
    if(const int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);fd>=0){
        const auto read=::read(fd,identity.data(),identity.size());::close(fd);
        if(read==static_cast<ssize_t>(identity.size()))return identity;
    }
    identity=SmapCache::source_identity(bytes);
    // 寫入暫存檔再改名；同時寫入的程序結果相同。
    const auto temporary=path.string()+".tmp-"+std::to_string(::getpid());
    if(const int fd=::open(temporary.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);fd>=0){
        const bool written=::write(fd,identity.data(),identity.size())==static_cast<ssize_t>(identity.size());::close(fd);
        if(!written || ::rename(temporary.c_str(),path.c_str())<0)(void)::unlink(temporary.c_str());
    }
    return identity;
#else
    (void)source;return SmapCache::source_identity(bytes);
#endif
}
}

namespace x64arm {
// PEB->Ldr（PEB_LDR_DATA）與 LDR_DATA_TABLE_ENTRY：自行走訪模組串列的程式（防護層、反作弊、以名稱雜湊找 kernel32 匯出的載入器）
// 由 InLoadOrder／InMemoryOrder／InInitializationOrder 串列取得 DllBase 後解析 PE 匯出表。內建系統模組有完整的 PE 標頭與匯出目錄，
// 可直接當 DllBase。順序依 Windows 慣例：主映像、ntdll、kernel32、kernelbase、其餘內建模組、依載入順序的 DLL；
// 初始化順序不含主映像，ntdll、kernelbase、kernel32 在前。模組集合未變時不改寫；卸載的模組自串列移除（項目記憶體不回收）。
// X64ARM_PEB_LOADER_DATA=0 關閉（PEB->Ldr 維持 0）。
void WindowsServices::publish_loader_data(GuestMemory& memory) {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_PEB_LOADER_DATA");return !value || std::string_view(value)!="0";}();
    if(!enabled || !runtime_.image.base || !memory.query(peb_base_))return;
    std::vector<std::pair<std::uint64_t,const RuntimeImage*>> order;
    const auto add=[&](std::uint64_t base,const RuntimeImage* image){
        if(image && !image->private_code && std::none_of(order.begin(),order.end(),[&](const auto& item){return item.first==base;}))order.emplace_back(base,image);
    };
    const auto builtin=[&](std::string_view name)->std::pair<std::uint64_t,const RuntimeImage*>{
        const auto found=runtime_.modules.find(std::string(name));if(found==runtime_.modules.end())return {0,nullptr};
        const auto image=runtime_.builtin_images.find(found->second);return image==runtime_.builtin_images.end()?std::pair<std::uint64_t,const RuntimeImage*>{0,nullptr}:std::pair{image->first,&image->second};
    };
    add(runtime_.image.base,&runtime_.image);
    for(const auto name:{"ntdll.dll","kernel32.dll","kernelbase.dll"}){const auto [base,image]=builtin(name);add(base,image);}
    for(const auto& [base,image]:runtime_.builtin_images)add(base,&image);
    for(const auto base:runtime_.module_order)if(const auto found=runtime_.loaded_modules.find(base);found!=runtime_.loaded_modules.end())add(base,&found->second.image);
    std::vector<std::uint64_t> bases;bases.reserve(order.size());for(const auto& item:order)bases.push_back(item.first);
    if(runtime_.loader_data && bases==runtime_.loader_published)return;
    const bool narrow=x86_;const unsigned unit=narrow?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const unsigned ldr_size=narrow?0x30U:0x58U,entry_size=narrow?0xa8U:0x120U;
    const std::array<unsigned,3> heads=narrow?std::array<unsigned,3>{0x0c,0x14,0x1c}:std::array<unsigned,3>{0x10,0x20,0x30};
    const std::array<unsigned,3> links{0,2*unit,4*unit};
    if(!runtime_.loader_data){
        runtime_.loader_data=runtime_allocate(memory,{},ldr_size);
        memory.store(GuestAddress{runtime_.loader_data},32,ldr_size);memory.store(GuestAddress{runtime_.loader_data+4},8,1);
        memory.store(GuestAddress{peb_base_.value+(narrow?0x0cU:0x18U)},bits,runtime_.loader_data);
    }
    const auto string_field=[&](std::uint64_t at,std::u16string_view text){
        const auto bytes=utf16_bytes(text);const auto buffer=runtime_allocate(memory,bytes);
        memory.store(GuestAddress{at},16,bytes.size()-2);memory.store(GuestAddress{at+2},16,bytes.size());memory.store(GuestAddress{at+unit},bits,buffer);
    };
    for(auto it=runtime_.loader_entries.begin();it!=runtime_.loader_entries.end();)
        it=std::find(bases.begin(),bases.end(),it->first)==bases.end()?runtime_.loader_entries.erase(it):std::next(it);
    for(const auto& [base,image]:order){
        if(runtime_.loader_entries.contains(base))continue;
        const auto entry=runtime_allocate(memory,{},entry_size);
        auto path=image->path;if(path.empty())path=utf8_to_utf16(base==runtime_.image.base?std::string("main.exe"):std::string("module.dll"));
        const auto slash=path.find_last_of(u"\\/");const auto name=slash==path.npos?path:path.substr(slash+1);
        std::uint32_t hash=0;for(const auto c:name)hash=hash*65599U+windows_path_upper(c);
        std::uint32_t stamp=0;
        try{const auto header=memory.load(GuestAddress{base+0x3c},32);if(header<image->size)stamp=static_cast<std::uint32_t>(memory.load(GuestAddress{base+header+8},32));}catch(const MemoryFault&){}
        const bool dll=base!=runtime_.image.base,dynamic=runtime_.loaded_modules.contains(base);
        memory.store(GuestAddress{entry+6*unit},bits,base);memory.store(GuestAddress{entry+7*unit},bits,image->entry);memory.store(GuestAddress{entry+8*unit},32,image->size);
        const auto full=narrow?0x24U:0x48U,short_name=narrow?0x2cU:0x58U,flags=narrow?0x34U:0x68U,count=narrow?0x38U:0x6cU,hash_links=narrow?0x3cU:0x70U,stamp_at=narrow?0x44U:0x80U;
        string_field(entry+full,path);string_field(entry+short_name,name);
        memory.store(GuestAddress{entry+flags},32,(dll?0x4U:0U)|0x4000U|(dll?0x80000U:0U));memory.store(GuestAddress{entry+count},16,0xffff);
        memory.store(GuestAddress{entry+hash_links},bits,entry+hash_links);memory.store(GuestAddress{entry+hash_links+unit},bits,entry+hash_links);
        memory.store(GuestAddress{entry+stamp_at},32,stamp);
        memory.store(GuestAddress{entry+(narrow?0x80U:0xf8U)},bits,base);                 // OriginalBase
        memory.store(GuestAddress{entry+(narrow?0x90U:0x108U)},32,hash);                // BaseNameHashValue
        memory.store(GuestAddress{entry+(narrow?0x94U:0x10cU)},32,dynamic?4U:0U);         // LoadReason：靜態相依／動態載入
        memory.store(GuestAddress{entry+(narrow?0x9cU:0x114U)},32,1);                   // ReferenceCount
        runtime_.loader_entries.emplace(base,entry);
    }
    std::vector<std::uint64_t> initialization;
    for(const auto name:{"ntdll.dll","kernelbase.dll","kernel32.dll"})if(const auto [base,image]=builtin(name);image)initialization.push_back(base);
    for(const auto base:bases)if(base!=runtime_.image.base && std::find(initialization.begin(),initialization.end(),base)==initialization.end())initialization.push_back(base);
    const auto link=[&](unsigned list,const std::vector<std::uint64_t>& sequence){
        const auto head=runtime_.loader_data+heads[list];
        std::vector<std::uint64_t> nodes;nodes.reserve(sequence.size()+1);nodes.push_back(head);
        for(const auto base:sequence)nodes.push_back(runtime_.loader_entries.at(base)+links[list]);
        for(std::size_t i=0;i<nodes.size();++i){
            memory.store(GuestAddress{nodes[i]},bits,nodes[(i+1)%nodes.size()]);
            memory.store(GuestAddress{nodes[i]+unit},bits,nodes[(i+nodes.size()-1)%nodes.size()]);
        }
    };
    link(0,bases);link(1,bases);link(2,initialization);
    runtime_.loader_published=std::move(bases);
}
}
