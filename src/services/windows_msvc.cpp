#include "msvcp_numeric_lifetime.hpp"
#include "msvcp_mp_integer.hpp"
#include "msvcp_future_exports.hpp"
#include "msvcp_position_cells.hpp"
#include "msvcp_fiopen.hpp"
#include "concrt_identity.hpp"
#include "guest_concrt_queue.hpp"
#include "msvcp_empty_base_assignment.hpp"
#include "msvcp_money_string_methods.hpp"
#include "msvcp_iostream_construction.hpp"
#include "msvcp_fstream_lifetime.hpp"
#include "msvcp_numpunct_lifetime.hpp"
#include "msvcp_locale_id_lock.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_services.hpp"
#include "crt_search_guest.hpp"
#include "crt_legacy_type_info.hpp"
#include "crt_output_format_guest.hpp"
#include "crt_std_new_handler.hpp"
#include "crt_ieee_context.hpp"
#include "crt_frame_layout.h"
#include "crt_catch_flags.h"
#include "msvc_exception_exports.hpp"
#include <algorithm>
#include <bit>
#include <map>
#include <set>
#include "msvcp_stream_abi.hpp"
#include "crt_time_storage.hpp"
#include "msvc_exception_abi.hpp"
#include "msvc_eh_metadata.hpp"
#include "msvcp90_string_exports.hpp"
#include "msvcp90_stream_exports.hpp"
#include "msvcp_string_stream_io.hpp"
#include "msvcp_stringbuf_exports.hpp"
#include "msvcp_standard_init.hpp"
#include "msvcp_ios_base_exports.hpp"
#include "msvcp_ios_locale_exports.hpp"
#include "msvcp_istream_manip.hpp"
#include "msvcp_stream_number.hpp"
#include "msvcp_stream_insert.hpp"
#include "msvcp_fstream_access.hpp"
#include "msvcp_istream_get.hpp"
#include "msvcp_stream_position_exports.hpp"
#include "msvcp_streambuf_cursor_exports.hpp"
#include "msvcp_streambuf_io_exports.hpp"
#include "msvcp_tr2_files.hpp"
#include "ansi_codepage.hpp"
#include "msvcp_numeric_limits.hpp"
#include "msvcp_yarn.hpp"
#include "msvcp_timevec.hpp"
#include "msvcp_container.hpp"
#include "msvcp_streamsize_manip.hpp"
#include "msvcp10_codecvt.hpp"
#include "msvcp_legacy_codecvt_wide.hpp"
#include "msvcp_legacy_codecvt_links.hpp"
#include "msvcp_legacy_codecvt.hpp"
#include "msvcp_legacy_locale_values.hpp"
#include "msvcp_locimp_facet.hpp"
#include "msvcp_classic_locale.hpp"
#include "msvcp_mutex.hpp"
#include "msvcp_ostream_manip.hpp"
#include "msvcp_streambuf_host.hpp"
#include "msvcp_filebuf_codecvt.hpp"
#include "msvcp_locinfo_calendar.hpp"
#include "msvcp_locinfo_lifetime.hpp"
#include "msvcp_string_capacity.hpp"
#include "msvcp_string_host.hpp"
#include "msvcp_legacy_locale_compare.hpp"
#include "msvcp_string_mutation.hpp"
#include "service_callback_task.hpp"
#include "msvcp_locinfo_words.h"
#include "msvcp_time_get_order.hpp"
#include "builtin_export_forwarders.hpp"
#include "windows_math_environment.hpp"
#include "x64arm/x87_fp.hpp"
#include "guest_msvcp90_string_code.hpp"
#include "msvcp_string_compare.hpp"
#include "guest_tls_layout.h"
#include "x64arm/pe_loader.hpp"
#include "x64arm/windows_address_layout.hpp"
#include "x64arm/startup_profile.hpp"

namespace x64arm {
void WindowsServices::initialize_guest_msvcp90(GuestMemory& memory){
    const bool lowering=msvcp90_string::lowering_enabled() && trace_services_.empty() && !startup_profile::enabled();
    const auto bytes=x86_?std::span<const std::uint8_t>{msvcp90_string::image_x86}:std::span<const std::uint8_t>{msvcp90_string::image_x64};
    const auto base=msvcp90_string::image_address(x86_);
    auto parsed=parse_pe_image(bytes,GuestAddress{base},true,memory.limit());
    std::set<std::pair<std::string_view,std::string_view>> imports{
        {"x64arm.msvc","RaiseIosFailure"},{"x64arm.msvc","GrowStringBuffer"},{"x64arm.msvc","CopyIosFormat"},{"x64arm.msvc","AllocateIosNode"},{"x64arm.msvc","RegisterStandardStream"},
        {"msvcp60.dll","?_Xran@std@@YAXXZ"},{"msvcp60.dll",msvcp_string_abi::empty_storage(1,x86_)},
        {"msvcp60.dll",msvcp_string_abi::empty_storage(2,x86_)},{"msvcr90.dll","_invalid_parameter"},{"msvcr90.dll","free"},{"msvcp60.dll","?_Xlen@std@@YAXXZ"}};
    for(const auto& entry:msvcp90_string::bindings()){
        if(entry.x86!=x86_ || entry.name.find("?$basic_string@_W")!=entry.name.npos)continue;
        using Op=msvcp90_string::Op;
        if(entry.op==Op::Freeze || entry.op==Op::Split || (entry.op==Op::CopyCapacity && entry.versions==msvcp90_string::vc6))
            imports.emplace("msvcp60.dll",entry.name);
        else if(entry.op==Op::Grow && (entry.versions&msvcp90_string::vc8_9))imports.emplace("msvcp90.dll",entry.name);
    }
    const auto imported=[&](const auto& expected){
        return std::ranges::any_of(parsed.imports,[&](const auto& item){
            return !item.by_ordinal && item.dll==expected.first && item.symbol==expected.second;
        });
    };
    if(parsed.imports.size()!=imports.size() || !std::ranges::all_of(imports,imported) || !parsed.delay_imports.empty() ||
       parsed.metadata.image_size>msvcp90_string::image_slots*windows_address_layout::module_stride)
        throw std::logic_error("常駐字串映像的匯入或大小不符");
    auto image=parsed.runtime;image.private_code=true;image.path=u"[guest-msvcp90]";image.export_names.clear();image.export_ordinals.clear();
    const std::span<const char* const> string_groups[]{msvcp_money::field_methods,msvcp_money::message_methods,msvcp_money::collate_methods};
    for(bool cow:{false,true})for(bool wide:{false,true})for(const auto group:string_groups)for(const auto method:group){
        const auto operation=msvcp_money::string_method(cow,wide,method);
        image.export_names.emplace(operation,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(operation)));
    }
    for(const auto& entry:msvcp90_string::bindings())if(lowering && entry.x86==x86_){
        const bool query=msvcp90_string::query_operation(entry.op);
        for(std::string_view dll:{"msvcp90.dll","msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll"}){
            if(dll=="msvcp80.dll" && entry.versions!=msvcp90_string::vc8)continue;
            if(query?!msvcp90_string::exports_query(dll,entry):dll!="msvcp90.dll")continue;
            const auto name=msvcp90_string::native_name(entry,dll);
            if(name.empty())continue;
            const auto found=parsed.runtime.export_names.find(name);
            if(found==parsed.runtime.export_names.end())throw std::logic_error("常駐字串缺少產碼入口："+name);
            image.export_names.emplace(dll=="msvcp90.dll"?entry.name:name,parsed.runtime.export_ordinals.at(found->second));
        }
    }
    if(lowering)for(const auto& [symbol,native]:msvcp_traits::resident_traits_routines(x86_))
        image.export_names.emplace(symbol,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(native)));
    static const bool stream_lowering=[] {const auto* v=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !v || std::string_view(v)!="0";}();
    image.export_names.emplace("fb_states",parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at("fb_states")));
    if(lowering && stream_lowering)for(const auto& e:msvcp_filebuf::initializers())if(e.win32==x86_)
        image.export_names.emplace(e.routine,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(e.routine)));
    if(lowering && stream_lowering)for(const auto& e:msvcp_filebuf::accessors())if(e.win32==x86_)
        image.export_names.emplace(e.routine,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(e.routine)));
    if(lowering && stream_lowering)for(const auto& e:msvcp_stringbuf::entries()){
        if(e.win32==x86_ && !e.native.empty())image.export_names.emplace(e.native,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(e.native)));
    }
    if(lowering && stream_lowering)for(const auto& entry:msvcp_streambuf::bindings()){
        // 同一物件版面的版本和兩種 16-bit 特化共用客體常式。
        for(const auto ver:{60U,90U,100U,110U})if(msvcp_streambuf::supports(entry,ver,x86_)){
            const auto name=msvcp_streambuf::native_name(entry,ver);
            image.export_names.emplace(name,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(name)));
        }
    }
    if(lowering && stream_lowering)for(const auto& e:msvcp_ios_locale::entries())if(e.win32==x86_ && !e.routine.empty())
        image.export_names.emplace(e.routine,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(e.routine)));
    if(lowering && stream_lowering)for(const auto& e:msvcp_basic_ios::entries())if(e.win32==x86_ && !e.routine.empty())
        image.export_names.emplace(e.routine,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(e.routine)));
    if(lowering && stream_lowering)for(const auto& e:msvcp_ios_base::entries())if(e.win32==x86_ && !e.routine.empty())
        image.export_names.emplace(e.routine,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(e.routine)));
    if(lowering && stream_lowering)for(const auto& e:msvcp_ios_words::entries())if(e.win32==x86_)
        image.export_names.emplace(e.routine,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(e.routine)));
    if(lowering && stream_lowering)for(const auto* group:msvcp_streambuf::member_groups())
        for(const auto& [key,entry]:*group)if(entry.x86==x86_ && !entry.routine.empty())
            image.export_names.emplace(entry.routine,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(entry.routine)));
    if(lowering && stream_lowering)for(const auto& entry:msvcp90_stream::bindings())if(entry.x86==x86_){
        const auto name=msvcp90_stream::native_name(entry.name);if(name.empty())continue;
        const auto exported=parsed.runtime.export_names.find(std::string(name));if(exported==parsed.runtime.export_names.end())throw std::logic_error("VC9 常駐串流缺少產碼入口");
        image.export_names.emplace(entry.name,parsed.runtime.export_ordinals.at(exported->second));
    }
    if(lowering)for(const auto name:{"guest_yarn_data","guest_yarn_empty","guest_time_order_dispatch1","guest_time_order_dispatch3",
                                     "guest_time_order_read4","guest_time_order_read5","guest_time_order_vc6","guest_locinfo_name4","guest_locinfo_name6",
                                     "guest_coll_lcid","guest_cvt_lcid","guest_locinfo_coll_lcid","guest_locinfo_cvt_lcid",
                                     "guest_cvt_vector","guest_locinfo_cvt_vector"})
        image.export_names.emplace(name,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(name)));
    if(lowering){
        const auto address=parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at("guest_date_order"));
        image.export_names.emplace("_Getdateorder",address);
        image.export_names.emplace(msvcp_locinfo_calendar::date_order_free,address);
        image.export_names.emplace(msvcp_locinfo_calendar::date_order_member(x86_),address);
    }
    if(lowering && stream_lowering)for(const auto name:{"input_span_ignore_d","input_span_ignore_w"})
        image.export_names.emplace(name,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(name)));
    // 串流的共用服務在完成 sentry 後也會呼叫這些私有常式。
    for(const auto& [name,ordinal]:parsed.runtime.export_names)
        if(name=="input_span_d" || name=="input_span_w" || name=="ostream_members" || name.starts_with("prefix_") || name.starts_with("insert") || name.starts_with("stream_life") || name.starts_with("output_endl") || name.starts_with("output_ends") || name.starts_with("output_flush") || name.starts_with("ws_consume") || name.starts_with("str_put") || name.starts_with("str_get"))
            image.export_names.emplace(name,parsed.runtime.export_ordinals.at(ordinal));
    for(const auto& word:msvcp_locinfo_words::words){
        const auto data=parsed.runtime.export_names.at(std::string(word.data));
        image.export_names.emplace(word.data,parsed.runtime.export_ordinals.at(data));
        if(lowering){
            const auto code=parsed.runtime.export_names.at(std::string(word.reader));
            image.export_names.emplace(x86_?word.x86:word.x64,parsed.runtime.export_ordinals.at(code));
        }
    }
    if(lowering)for(const auto& entry:msvcp_container::members){
        if(!entry.routine.empty())image.export_names.emplace(x86_?entry.x86:entry.x64,
            parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(std::string(entry.routine))));
    }
    if(lowering)for(const auto& entry:msvcp_timevec::entries){
        if(entry.resident.empty())continue;
        const auto ordinal=parsed.runtime.export_names.at(std::string(entry.resident));
        image.export_names.emplace(x86_?entry.x86:entry.x64,parsed.runtime.export_ordinals.at(ordinal));
    }
    if(lowering)for(const auto& entry:msvcp_locale_ids::methods){
        if(entry.resident.empty())continue;
        const auto ordinal=parsed.runtime.export_names.at(std::string(entry.resident));
        image.export_names.emplace(x86_?entry.win32:entry.win64,parsed.runtime.export_ordinals.at(ordinal));
    }
    static const bool numeric_lowering=[] {const auto* v=std::getenv("X64ARM_GUEST_CPP_NUMERIC");return !v || std::string_view(v)!="0";}();
    if(lowering && numeric_lowering)for(const auto& entry:msvcp_numeric::functions())if(!entry.assignment || entry.x86==x86_)
        image.export_names.emplace(entry.name,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(entry.native)));
    if(lowering && numeric_lowering)for(const auto& entry:msvcp_numeric::modern_functions()){
        if(!entry.lowest && entry.x86!=x86_)continue;
        const auto native=entry.lowest?
            "guest_numeric_"+std::string(msvcp_numeric::types[entry.type].code)+"_lowest":"guest_numeric_assign";
        image.export_names.emplace(entry.name,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(native)));
    }
    image.export_names.emplace("__numeric_values",parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at("guest_numeric_values")));
    // VC6～VC10 回傳 int 的比較（QBEH／QEBAH）也導到客體常式：原本只有 bool 版，int 版每次經協調者（Tales of Zestiria 野外
    // type_info::before 每秒約 450 次，每次讓協調者兼跑的 slot 0 客體停下）。
    if(lowering)for(const auto& pair:std::array<std::pair<std::string_view,std::string_view>,7>{{
        {x86_?"??8type_info@@QBE_NABV0@@Z":"??8type_info@@QEBA_NAEBV0@@Z","guest_type_equal"},
        {x86_?"??9type_info@@QBE_NABV0@@Z":"??9type_info@@QEBA_NAEBV0@@Z","guest_type_not_equal"},
        {x86_?"?before@type_info@@QBE_NABV1@@Z":"?before@type_info@@QEBA_NAEBV1@@Z","guest_type_before"},
        {x86_?"??8type_info@@QBEHABV0@@Z":"??8type_info@@QEBAHAEBV0@@Z","guest_type_equal_int"},
        {x86_?"??9type_info@@QBEHABV0@@Z":"??9type_info@@QEBAHAEBV0@@Z","guest_type_not_equal_int"},
        {x86_?"?before@type_info@@QBEHABV1@@Z":"?before@type_info@@QEBAHAEBV1@@Z","guest_type_before_int"},
        {x86_?"?raw_name@type_info@@QBEPBDXZ":"?raw_name@type_info@@QEBAPEBDXZ","guest_type_raw_name"}}})
        image.export_names.emplace(pair.first,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(std::string(pair.second))));
    // 程式與 unwind／匯出資料建立後唯讀，不會保存宿主指標或執行期可變狀態。
    for(auto& mapping:parsed.mappings)mapping.permissions=(mapping.permissions&permission(Access::Execute))?read_execute:permission(Access::Read);
    for(auto name:{"guest_string_position_message","guest_string_length_message","guest_ctype_range_message",
                   "locale_name_shared","locale_name_small"})
        image.export_names.emplace(name,parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at(name)));
    map_pe_image(memory,parsed);
    bind_pe_imports(memory,parsed,[&](const PeImport& item){return resolve_service(item.dll,item.symbol,true,false);});
    const auto index_table=base+parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at("ios_word_cells"));
    image.export_names.emplace("ios_buffer_imbue",parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at("ios_buffer_imbue")));
    image.export_names.emplace("ios_base_register_locked",parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at("ios_base_register_locked")));
    const auto typed_dispatch=base+parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at("typed_ios_dispatch"));
    const auto base_tables=base+parsed.runtime.export_ordinals.at(parsed.runtime.export_names.at("ios_base_tables"));
    for(const auto& dll:msvcp_lockit::modules){
        if(dll.managed || (!x86_ && (dll.version==70 || dll.version==71)) || dll.name=="msvcp120_app.dll" || dll.name=="msvcp_win.dll")continue;
        const auto slot=std::ranges::find(msvcp_ios_words::versions,dll.version)-msvcp_ios_words::versions.begin();
        const auto address=builtin_constant_address(dll.name,msvcp_ios_words::index).value;
        const auto encoded_address=std::bit_cast<std::array<std::uint8_t,8>>(address);
        const unsigned p=x86_?4U:8U;
        const auto table=builtin_constant_address(dll.name,msvcp_legacy_ios::table).value;
        for(unsigned k=0;k<4;++k){
            if(k<3 && k>=msvcp_basic_ios::count(dll.version))continue;
            const auto routine=k==3?image.export_names.find(msvcp_stream_insert::lookup_routine(dll.version)):image.export_names.end();
            const auto target=k!=3?builtin_constant_address(dll.name,msvcp_basic_ios::tables[k]):
                lowering && stream_lowering && routine!=image.export_names.end()?GuestAddress{base+routine->second}:host_service_stub(msvcp_string_stream::lookup,dll.name);
            const auto encoded=std::bit_cast<std::array<std::uint8_t,8>>(target.value);
            memory.initialize_readonly(GuestAddress{typed_dispatch+(static_cast<unsigned>(slot)*4+k)*p},std::span(encoded).first(p));
        }
        const auto encoded_table=std::bit_cast<std::array<std::uint8_t,8>>(table);
        memory.initialize_readonly(GuestAddress{base_tables+static_cast<unsigned>(slot)*p},std::span(encoded_table).first(p));
        memory.initialize_readonly(GuestAddress{index_table+static_cast<unsigned>(slot)*p},std::span(encoded_address).first(p));
    }
    runtime_.builtin_images.emplace(base,std::move(image));
}
namespace {
// msvcp120 的 iostream／locale 匯出與對應的 VC14 實作名稱（VC12 的 mbstate_t 為 int，修飾名以 H 取代 _Mbstatet）。
struct Msvcp120Stream {std::string_view vc12,vc14;WindowsServiceDescriptor descriptor;};
#define X64ARM_MSVCP120_STREAM(vc12,vc14,...) Msvcp120Stream{vc12,vc14,{"msvcp120.dll",vc12,__VA_ARGS__}},
constexpr Msvcp120Stream msvcp120_streams[]{
#include "msvcp120_stream_descriptors.inc"
};
#undef X64ARM_MSVCP120_STREAM
std::string_view msvcp120_stream_implementation(std::string_view symbol){
    static const auto index=[] {std::map<std::string_view,std::string_view> out;for(const auto& item:msvcp120_streams)out.emplace(item.vc12,item.vc14);return out;}();
    const auto found=index.find(symbol);return found==index.end()?std::string_view{}:found->second;
}
}
// 約 3.5 萬筆，合併進服務目錄後就不再使用；呼叫端用完即釋放，不留常駐副本。
std::vector<WindowsServiceDescriptor> build_msvc_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"internal-msvcp-filebuf","DecodedPosition",5,0,0,0,true},
        {"internal-msvcp-filebuf","Destroy",4,0,0,0,true},
        {"internal-msvcp-filebuf","FinishBeforeClose",4,0,0,0,true},
        {"internal-msvcp-filebuf","WithOutputBuffer",2,0,0,0,true},
        {"internal-msvcp-filebuf","ConvertInput",3,0,0,0,true},
        {"internal-msvcp-locale","AssignId",2,0,0,0,true},
#include "msvcp_yarn_descriptors.inc"
#include "msvcp100_streambuf_descriptors.inc"
#include "msvcp100_descriptors.inc"
#include "msvcp140_descriptors.inc"
#include "msvcp_streambuf_descriptors.inc"
#include "msvcp_iostream_member_descriptors.inc"
#include "msvcp_num_facet_descriptors.inc"
#include "msvcp140_misc_descriptors.inc"
        {"crt","??0exception@std@@QEAA@AEBV01@@Z",2},
        {"crt","??0exception@std@@QEAA@XZ",1},{"crt","??0exception@std@@QAE@XZ",0},
        {"crt","??4exception@std@@QEAAAEAV01@AEBV01@@Z",2},{"crt","??4exception@std@@QAEAAV01@ABV01@@Z",1},
        {"crt","??0exception@std@@QAE@ABV01@@Z",2},
        {"crt","??0exception@std@@QEAA@PEBD@Z",2},
        {"crt","??0exception@std@@QAE@PBD@Z",2},
        {"crt","??1exception@std@@UEAA@XZ",1},
        {"crt","??1exception@std@@UAE@XZ",1},
        {"crt","??0bad_cast@std@@QEAA@AEBV01@@Z",2},
        {"crt","??0bad_cast@std@@QAE@ABV01@@Z",2},
        {"crt","??0bad_cast@std@@QEAA@PEBD@Z",2},
        {"crt","??0bad_cast@std@@QAE@PBD@Z",2},
        {"crt","??1bad_cast@std@@UEAA@XZ",1},
        {"crt","??1bad_cast@std@@UAE@XZ",1},
        {"crt","??0bad_typeid@std@@QEAA@AEBV01@@Z",2},
        {"crt","??0bad_typeid@std@@QAE@ABV01@@Z",2},
        {"crt","??0bad_typeid@std@@QEAA@PEBD@Z",2},
        {"crt","??0bad_typeid@std@@QAE@PBD@Z",2},
        {"crt","??1bad_typeid@std@@UEAA@XZ",1},
        {"crt","??1bad_typeid@std@@UAE@XZ",1},
        {"crt","??0exception@std@@QEAA@AEBQEBD@Z",2},
        {"crt","??0exception@std@@QAE@ABQBD@Z",2},
        {"crt","??0exception@std@@QEAA@AEBQEBDH@Z",3},
        {"crt","??0exception@std@@QAE@ABQBDH@Z",3},
        {"crt","?what@exception@std@@UEBAPEBDXZ",1},
        {"crt","?what@exception@std@@UBEPBDXZ",1},
        {"crt","?_type_info_dtor_internal_method@type_info@@QEAAXXZ",1},
        {"crt","?_type_info_dtor_internal_method@type_info@@QAEXXZ",0},
        {"msvcp140.dll","?_Xbad_alloc@std@@YAXXZ",0,0,0,0,true},
        {"msvcp140.dll","?_Xbad_function_call@std@@YAXXZ",0,0,0,0,true},
        {"msvcp140.dll","?_Xlength_error@std@@YAXPEBD@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Xlength_error@std@@YAXPBD@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Xout_of_range@std@@YAXPEBD@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Xout_of_range@std@@YAXPBD@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Xinvalid_argument@std@@YAXPEBD@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Xinvalid_argument@std@@YAXPBD@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Xruntime_error@std@@YAXPEBD@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Xruntime_error@std@@YAXPBD@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Xoverflow_error@std@@YAXPEBD@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Xoverflow_error@std@@YAXPBD@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Xregex_error@std@@YAXW4error_type@regex_constants@1@@Z",1,0,0,0,true},
        {"msvcp140.dll","?_Random_device@std@@YAIXZ",0,0,0,0,true},
        {"msvcp140.dll","?generic_category@std@@YAAEBVerror_category@1@XZ",0,0,0,0,true},{"msvcp140.dll","?generic_category@std@@YAABVerror_category@1@XZ",0,0,0,0,true},
        {"msvcp140.dll","?system_category@std@@YAAEBVerror_category@1@XZ",0,0,0,0,true},{"msvcp140.dll","?system_category@std@@YAABVerror_category@1@XZ",0,0,0,0,true},
        {"msvcp140.dll","?iostream_category@std@@YAAEBVerror_category@1@XZ",0,0,0,0,true},{"msvcp140.dll","?iostream_category@std@@YAABVerror_category@1@XZ",0,0,0,0,true},
        {"msvcp140.dll","?_Winerror_map@std@@YAHH@Z",1,0,0,0,true},

        {"msvcp140.dll","?_Winerror_message@std@@YAKKPEADK@Z",3,0,0,0,true},{"msvcp140.dll","?_Winerror_message@std@@YAKKPADK@Z",3,0,0,0,true},
        {"msvcp140.dll","?_Syserror_map@std@@YAPEBDH@Z",1,0,0,0,true},{"msvcp140.dll","?_Syserror_map@std@@YAPBDH@Z",1,0,0,0,true},
        {"vcruntime140.dll","__C_specific_handler_noexcept",4},
        {"crt","_CxxThrowException",2},{"crt","__uncaught_exception",0},{"msvcp140.dll","?uncaught_exception@std@@YA_NXZ",0},{"crt","__uncaught_exceptions",0},{"crt","__current_exception",0},{"crt","__current_exception_context",0},{"crt","__processing_throw",0},{"crt","__AdjustPointer",2},{"crt","__GetPlatformExceptionInfo",1},{"crt","_SetWinRTOutOfMemoryExceptionCallback",1},{"crt","__CxxFrameHandler",4},{"crt","__CxxFrameHandler3",4},{"vcruntime140_1.dll","__CxxFrameHandler4",4},
        {"crt","?terminate@@YAXXZ",0},{"crt","terminate",0},{"crt","__std_terminate",0},{"crt","_purecall",0},
        {"crt","??1type_info@@UEAA@XZ",1},{"crt","??1type_info@@UAE@XZ",0},{"crt","_XcptFilter",2},
        {"crt","??8type_info@@QEBA_NAEBV0@@Z",2},{"crt","??8type_info@@QBE_NABV0@@Z",1},
        {"crt","??9type_info@@QEBA_NAEBV0@@Z",2},{"crt","??9type_info@@QBE_NABV0@@Z",1},
        {"crt","?before@type_info@@QEBA_NAEBV1@@Z",2},{"crt","?before@type_info@@QBE_NABV1@@Z",1},
        {"crt","?raw_name@type_info@@QEBAPEBDXZ",1},{"crt","?raw_name@type_info@@QBEPBDXZ",0},
        // VC6～VC7 的 type_info 比較回傳 int（完整 EAX），與 bool 版本共用宿主比較；name()／name(__type_info_node*) 快取反修飾名稱。
        {"crt","??8type_info@@QEBAHAEBV0@@Z",2},{"crt","??8type_info@@QBEHABV0@@Z",1},
        {"crt","??9type_info@@QEBAHAEBV0@@Z",2},{"crt","??9type_info@@QBEHABV0@@Z",1},
        {"crt","?before@type_info@@QEBAHAEBV1@@Z",2},{"crt","?before@type_info@@QBEHABV1@@Z",1},
        {"crt","?name@type_info@@QEBAPEBDXZ",1},{"crt","?name@type_info@@QBEPBDXZ",0},
        {"crt","?name@type_info@@QEBAPEBDPEAU__type_info_node@@@Z",2},{"crt","?name@type_info@@QBEPBDPAU__type_info_node@@@Z",1},
        {"crt","?_name_internal_method@type_info@@QEBAPEBDPEAU__type_info_node@@@Z",2},{"crt","?_name_internal_method@type_info@@QBEPBDPAU__type_info_node@@@Z",1},
        // bad_cast／bad_typeid 的指派、預設建構閉包、__RTDynamicCast 用的私有建構子，以及 __non_rtti_object。
        {"crt","??4bad_cast@std@@QEAAAEAV01@AEBV01@@Z",2},{"crt","??4bad_cast@std@@QAEAAV01@ABV01@@Z",1},
        {"crt","??4bad_typeid@std@@QEAAAEAV01@AEBV01@@Z",2},{"crt","??4bad_typeid@std@@QAEAAV01@ABV01@@Z",1},
        {"crt","??_Fbad_cast@std@@QEAAXXZ",1},{"crt","??_Fbad_cast@std@@QAEXXZ",0},{"crt","??_Fbad_typeid@std@@QEAAXXZ",1},{"crt","??_Fbad_typeid@std@@QAEXXZ",0},
        {"crt","??0bad_cast@std@@AEAA@PEBQEBD@Z",2},{"crt","??0bad_cast@std@@AAE@PBQBD@Z",1},
        {"crt","??0__non_rtti_object@std@@QEAA@PEBD@Z",2},{"crt","??0__non_rtti_object@std@@QAE@PBD@Z",1},
        {"crt","??0__non_rtti_object@std@@QEAA@AEBV01@@Z",2},{"crt","??0__non_rtti_object@std@@QAE@ABV01@@Z",1},
        {"crt","??1__non_rtti_object@std@@UEAA@XZ",1},{"crt","??1__non_rtti_object@std@@UAE@XZ",0},
        {"crt","??4__non_rtti_object@std@@QEAAAEAV01@AEBV01@@Z",2},{"crt","??4__non_rtti_object@std@@QAEAAV01@ABV01@@Z",1},
        {"crt","?unexpected@@YAXXZ",0},{"crt","?set_new_handler@@YAP6AXXZP6AXXZ@Z",1},
        {"crtdll.dll","_amsg_exit",1,0,0,0,true},
        {"crt","_seh_filter_dll",2},{"crt","_seh_filter_exe",2},{"crt","_amsg_exit",1},{"crt","_assert",3},{"crt","_wassert",3},{"crt","_except_handler3",4},{"crt","_except_handler4_common",6},
        {"crt","_set_error_mode",1},{"crt","_set_purecall_handler",1},{"crt","_get_purecall_handler",0},{"crt","set_terminate",1},{"crt","_get_terminate",0},{"crt","set_unexpected",1},{"crt","_get_unexpected",0},{"crt","_set_se_translator",1},
        {"crt","_local_unwind2",2},{"crt","_seh_longjmp_unwind",1},{"crt","__CxxLongjmpUnwind",1},{"crt","_abnormal_termination",0},
        {"crt","__unDName",6},{"crt","__unDNameEx",7},{"crt","__std_type_info_destroy_list",1},{"crt","__clean_type_info_names_internal",1},
        {"crt","__std_type_info_name",2},{"crt","__std_type_info_compare",2},{"crt","__std_type_info_hash",1}
        ,{"crt","__telemetry_main_invoke_trigger",1},{"crt","__telemetry_main_return_trigger",1}
        ,{"crt","__RTtypeid",1},{"crt","__RTCastToVoid",1},{"crt","__RTDynamicCast",5}
        ,{"x64arm.msvc","ExceptionCopy",2},{"x64arm.msvc","ExceptionWhat",1},{"x64arm.msvc","ExceptionDestroy",1},{"x64arm.msvc","ExceptionDelete",2}
        ,{"x64arm.msvc","WithMoneyInput",6,0,0,0,true},{"x64arm.msvc","WithMoneyOutput",6,0,0,0,true},{"x64arm.msvc","LookupMoneyCtype",3,0,0,0,true},{"x64arm.msvc","PrepareMessageLabels",2,0,0,0,true},{"x64arm.msvc","PrepareMoneyPunctuation",8,0,0,0,true},{"x64arm.msvc","CreateNumericFacet",4,0,0,0,true},{"x64arm.msvc","ReadNumericField",8,0,0,0,true},{"x64arm.msvc","LookupFieldPunct",4,0,0,0,true},{"x64arm.msvc","WithFieldGrouping",4,0,0,0,true},{"x64arm.msvc","WithOutputGrouping",5,0,0,0,true},{"x64arm.msvc","WithOutputName",5,0,0,0,true},{"x64arm.msvc","WithOutputStorage",3,0,0,0,true},{"x64arm.msvc","InsertStreamText",4,0,0,0,true},{"x64arm.msvc","ThrowFieldBadCast",0,0,0,0,true},{"x64arm.msvc","LookupCtype",3,0,0,0,true},{"x64arm.msvc","ThrowCtypeError",1,0,0,0,true}
        ,{"x64arm.msvc","InitializeStream",4,0,0,0,true},{"x64arm.msvc","CopyStreamIos",3,0,0,0,true},{"x64arm.msvc","RegisterStandardStream",2,0,0,0,true},{"x64arm.msvc","AllocateIosNode",1,0,0,0,true},{"x64arm.msvc","CopyIosFormat",3,0,0,0,true},{"x64arm.msvc","GrowStringBuffer",4,0,0,0,true},{"x64arm.msvc","RaiseIosFailure",3,0,0,0,true},{"x64arm.msvc","ExceptionRaiseCopy",1}
    };
    // VC10～VC12 的標準例外拋出入口共用既有 EH／RTTI 實作；
    // 不把不同版本 STL 物件版面或其餘匯出一概別名至 VC14。
    {
        std::vector<WindowsServiceDescriptor> all(std::begin(table),std::end(table));
        all.push_back({"x64arm.msvc","CallExceptionDestructor",4,0,0,0,true});
        all.push_back({"x64arm.msvc","GuardCatchConstruction",6,0,0,0,true});
        all.push_back({"x64arm.msvc","DecodeIeeeSimd",3,0,0,0,true});
        all.push_back({"x64arm.msvc","GuardTerminationHandler",1,0,0,0,true});
        all.push_back({"x64arm.msvc","ThrowCppAllocationFailure",1,0,0,0,true});
        for(const auto& owner:crt_std_new::providers){
            all.push_back({owner.library,crt_std_new::set_handler,1,0,0,0,true});
            if(owner.version>=110)all.push_back({owner.library,crt_std_new::get_handler,0,0,0,0,true});
            if(owner.has_reset)all.push_back({owner.library,crt_std_new::reset_handler,1,0,0,0,true});
            for(const auto& name:crt_std_new::allocation_overloads){
                if(!owner.supports(name))continue;
                all.push_back({owner.crt,name.x86,name.arguments,0,0,0,true});
                if(owner.version>=80)all.push_back({owner.crt,name.x64,name.arguments,0,0,0,true});
            }
        }
        for(const auto dll:{std::string_view{"msvcp120_app.dll"},crt_std_new::system_stl.library})
            all.push_back({dll,crt_std_new::get_handler,0,0,0,0,true});
        for (const auto& owner : crt_search::frame_owners) {
            if (owner.bank >= 5) continue;
            for (const auto& entry : crt_legacy_type_info::entries) {
                if (!entry.is_static) continue;
                const unsigned arguments = entry.method == crt_legacy_type_info::Method::Name ? 2U : 1U;
                for (bool win32 : {true, false})
                    all.push_back({owner.dll,entry.symbol(win32),arguments,0,0,0,true});
            }
        }
        for(auto owner:crt_search::legacy_init_owners)for(auto entry:crt_search::legacy_init_deletes)
            all.push_back({owner,entry.name,1});
        const auto add_termination=[&](const crt_search::FrameOwner& owner){
            for(const auto& op:crt_search::termination_operations)
                if(crt_search::exports_termination(owner,op))all.push_back({owner.dll,op.name,op.arguments,0,0,0,true});
        };
        const auto add_nlg=[&](std::string_view dll){
            for(const auto name:crt_search::nlg_names)
                if(!crt_search::nlg_target(dll,name,true).empty() || !crt_search::nlg_target(dll,name,false).empty())
                    all.push_back({dll,name,0,0,0,0,true});
        };
        add_nlg("vcruntime140_1.dll");
        add_termination(*crt_search::termination_owner("msvcrtd.dll"));
        const auto add_unwind=[&](std::string_view dll){
            for(const auto& op:crt_search::seh_unwind_operations)
                if(!crt_search::seh_unwind_target(dll,op.name).empty())
                    all.push_back({dll,op.name,op.arguments,0,0,0,op.name!="_seh_longjmp_unwind4"});
        };
        for(const auto dll:{"msvcrt20.dll","msvcrt40.dll","msvcrtd.dll","crtdll.dll","ntoskrnl.exe"})add_unwind(dll);
        all.push_back({"msvcrtd.dll","_chkesp",0,0,0,0,true});
        for(const auto dll:{"msvcrtd.dll","msvcrt40.dll"})
            all.push_back({dll,"_EH_prolog",0,0,0,0,true});
        for(const auto dll:crt_search::classic_ieee_owners)all.push_back({dll,"_fpieee_flt",3,0,0,0,true});
        for(const auto& owner:crt_search::frame_owners){
            if(owner.bank<5)for(const auto name:{"_freea","_freea_s"})
                all.push_back({owner.dll,name,1,0,0,0,true});
            if(!crt_search::ieee_filter_target(owner.dll).empty())all.push_back({owner.dll,"_fpieee_flt",3,0,0,0,true});
            all.push_back({owner.dll,"_EH_prolog",0,0,0,0,true});
            all.push_back({owner.dll,"_chkesp",0,0,0,0,true});
            if(owner.exports_frames)all.push_back({owner.dll,"__report_gsfailure",0,0,0,0,true});
            if(owner.bank<5){
                all.push_back({owner.dll,"_set_se_translator",1,0,0,0,true});
                for(bool win32:{true,false})all.push_back({owner.dll,crt_search::se_translator_integer(win32),1,0,0,0,true});
            }
            add_termination(owner);
            add_unwind(owner.dll);
            if(owner.exports_frames){
                add_nlg(owner.dll);
                for(const auto& op:crt_search::x86_local_unwind_operations){
                    const bool cdecl=op.name!="_seh_longjmp_unwind" && op.name!="__CxxLongjmpUnwind";
                    all.push_back({owner.dll,op.name,op.arguments,0,0,0,cdecl});
                }
            }
            all.push_back({owner.dll,"__CxxExceptionFilter",4,0,0,0,true});
            if(owner.exports_frames)all.push_back({owner.dll,"__FrameUnwindFilter",1,0,0,0,true});
            if(owner.bank==CRT_FRAME_UCRT_BANK)all.push_back({owner.dll,"_is_exception_typeof",2,0,0,0,true});
            if(owner.bank==4 || owner.bank==CRT_FRAME_UCRT_BANK)
                all.push_back({owner.dll,"_SetWinRTOutOfMemoryExceptionCallback",1,0,0,0,true});
            if(owner.exports_frames)for(const auto& op:crt_search::catch_operations)
                all.push_back({owner.dll,op.name,op.arguments,0,0,0,true});
            if(crt_search::exports_image_base(owner,false))for(const auto& op:crt_search::image_base_operations)
                all.push_back({owner.dll,op.name,op.arguments,0,0,0,true});
            if(owner.exports_frames)for(const auto& op:crt_search::frame_operations)
                all.push_back({owner.dll,op.name,op.arguments,0,0,0,true});
            for(const auto& op:crt_search::object_operations)
                all.push_back({owner.dll,op.name,op.arguments,0,0,0,true});
            // 各版 personality 共用派送程式，保留來源 CRT 供 catch 期間查詢。
            all.push_back({owner.dll,"__CxxFrameHandler",4,0,0,0,true});
            if(owner.bank<7)all.push_back({owner.dll,"__CxxFrameHandler3",4,0,0,0,true});
        }
        for(const auto module:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll","msvcp100.dll"})
            all.push_back({module,"?_Nomemory@std@@YAXXZ",0,0,0,0,true});
        for(const auto& entry:detail::msvc_exception_exports){
            if(entry.operation==detail::MsvcExceptionOperation::Vtable)continue;
            const auto count=entry.parameters-(entry.architectures==1 && entry.thiscall?1U:0U);
            all.push_back({entry.library,entry.name,count,0,0,0,!entry.thiscall});
        }
        for(auto family:msvcp_locale_ids::legacy_modules){
            for(const auto& entry:msvcp_locale_ids::methods){
                if(!msvcp_locale_ids::exported(family,entry.method))continue;
                if(family=="msvcp100.dll" && entry.method==msvcp_locale_ids::Method::convert)continue;
                const bool is_static=entry.method==msvcp_locale_ids::Method::counter_address;
                all.push_back({family,entry.win32,entry.arguments,0,0,0,is_static});
                if(family!="msvcp70.dll" && family!="msvcp71.dll")
                    all.push_back({family,entry.win64,entry.arguments+(is_static?0U:1U),0,0,0,is_static});
            }
        }
        const auto strings=msvcp90_string::descriptors();all.insert(all.end(),strings.begin(),strings.end());
        for(const auto module:msvcp_tr2_files::modules)for(const auto& entry:msvcp_tr2_files::entries){
            if(entry.version && entry.version!=msvcp_tr2_files::version(module))continue;
            const bool set_time=entry.operation==msvcp_tr2_files::Operation::SetTime;
            for(const auto name:{entry.win32,entry.win64})
                all.push_back({module,name,entry.arguments(),set_time?2U:0U,0,0,true});
        }
        for(const auto module:{"msvcp140.dll","msvcp_win.dll"})for(const auto& entry:msvcp_tr2_files::vc14_entries){
            using msvcp_tr2_files::Operation;
            const bool wide_second=entry.operation==Operation::SetTime || entry.operation==Operation::Resize;
            all.push_back({module,entry.win32,entry.arguments(),wide_second?2U:0U,0,0,true});
        }
        msvcp_streambuf::add_descriptors(all);
        // 串流與 locale 的共用成員可能已由版本專屬表提供。沿用同一份名稱集合，
        // 只補登上一批之後直接加入的描述項，保留原本的順序與第一筆 ABI。
        auto words_seen=msvcp_streambuf::add_member_descriptors(all);
        auto indexed=all.size();
        const auto index_appended=[&]{
            for(;indexed<all.size();++indexed)words_seen.emplace(all[indexed].family,all[indexed].symbol);
        };
        for(const auto& e:msvcp_filebuf::initializers()){
            all.push_back({e.dll,e.symbol,2U+unsigned(!e.win32)});
            all.push_back({e.dll,e.setbuf,2U+unsigned(!e.win32)});
            for(const std::string_view name:std::initializer_list<std::string_view>{e.sync,e.underflow,e.uflow})all.push_back({e.dll,name,unsigned(!e.win32)});
            all.push_back({e.dll,e.pbackfail,1U+unsigned(!e.win32)});
            all.push_back({e.dll,e.overflow,1U+unsigned(!e.win32)});
            all.push_back({e.dll,e.seekoff,4U+unsigned(!e.win32)});
            all.push_back({e.dll,e.seekpos,e.win32?8U:4U});
            if(!e.endwrite.empty())all.push_back({e.dll,e.endwrite,unsigned(!e.win32)});
        }
        for(const auto& e:msvcp_fstream::entries())all.push_back({e.profile->dll,e.name,e.args});
        for(const auto& e:msvcp_filebuf::lifetimes())all.push_back({e.dll,e.symbol,e.arguments});
        for(const auto& e:msvcp_filebuf::attachments())all.push_back({e.dll,e.symbol,e.arguments});
        for(const auto& e:msvcp_filebuf::accessors())all.push_back({e.dll,e.symbol,unsigned(!e.win32)});
        for(const auto& e:msvcp_stringbuf::entries())all.push_back({e.dll,e.name,e.arguments});
        for(const auto& e:msvcp_string_stream::entries())
            all.push_back({e.module,e.name,e.method==msvcp_string_stream::Method::Delimited?3U:2U,0,0,0,true});
        for(const auto dll:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll"}){
            for(unsigned i=0;i<(std::string_view(dll)=="msvcp60.dll"?2U:3U);++i){
                all.push_back({msvcp_stringbuf::deleters[i][0],dll,1});
                if(std::string_view(dll)!="msvcp70.dll" && std::string_view(dll)!="msvcp71.dll")
                    all.push_back({msvcp_stringbuf::deleters[i][1],dll,2});
            }
            all.push_back({msvcp_fstream::deleters[0],dll,1});
            if(std::string_view(dll)!="msvcp70.dll" && std::string_view(dll)!="msvcp71.dll")all.push_back({msvcp_fstream::deleters[1],dll,2});
            all.push_back({msvcp_stringbuf::stream_delete[0],dll,1});
            if(std::string_view(dll)!="msvcp70.dll" && std::string_view(dll)!="msvcp71.dll")
                all.push_back({msvcp_stringbuf::stream_delete[1],dll,2});
            all.push_back({msvcp_legacy_ios::deleters[0],dll,1});
            if(std::string_view(dll)!="msvcp70.dll" && std::string_view(dll)!="msvcp71.dll")
                all.push_back({msvcp_legacy_ios::deleters[1],dll,2});
            all.push_back({msvcp_string_stream::lookup,dll,2,0,0,0,true});
            all.push_back({msvcp_string_stream::release,dll,0,0,0,0,true});
        }
        index_appended();
        for(const auto& stream:msvcp90_stream::descriptors())
            if(words_seen.emplace(stream.family,stream.symbol).second)all.push_back(stream);
        indexed=all.size();
        const auto numeric=msvcp_numeric::descriptors();all.insert(all.end(),numeric.begin(),numeric.end());
        for(auto dll:msvcp_fiopen::owners)for(bool x86:{true,false})
            for(const auto& entry:msvcp_fiopen::overloads(dll,x86))
                all.push_back({dll,entry.name(x86),entry.arguments,0,0,0,true});
        // VC7 起的查詢共用目前執行緒／fiber 的 EH 狀態；VC6 保留獨立的 bool 回傳契約。
        for(const auto family:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp90.dll","msvcp100.dll","msvcp110.dll","msvcp120.dll"}) // msvcp80 經家族對應共用 msvcp90
            all.push_back({family,"?uncaught_exception@std@@YA_NXZ",0});
        for(const auto family:{"msvcp100.dll","msvcp110.dll","msvcp120.dll"})
            for(const auto& item:table)if(item.family=="msvcp140.dll" &&
                item.symbol.starts_with("?_X") && !item.symbol.starts_with("?_Xregex")){
                auto entry=item;entry.family=family;all.push_back(entry);
            }
        // shared_ptr 原子操作的全域自旋鎖：VC11／VC12 與 msvcp140 同為無引數 C 匯出，共用同一個鎖旗標。
        for(const auto family:{"msvcp110.dll","msvcp120.dll"})
            for(const auto name:{"_Lock_shared_ptr_spin_lock","_Unlock_shared_ptr_spin_lock"})all.push_back({family,name,0,0,0,0,true});
        for(const auto family:{"msvcp110.dll","msvcp120.dll"})
            all.push_back({family,"?_Throw_C_error@std@@YAXH@Z",1,0,0,0,true});
        // VC11／VC12 的字串版映射保留指標回傳 ABI；未知 errno 回傳 NULL。
        for(const auto family:{"msvcp110.dll","msvcp120.dll"})
            for(const auto name:{"?_Winerror_map@std@@YAPEBDH@Z","?_Winerror_map@std@@YAPBDH@Z",
                                  "?_Winerror_map@std@@YAHH@Z","?_Syserror_map@std@@YAPEBDH@Z","?_Syserror_map@std@@YAPBDH@Z"})
                all.push_back({family,name,1,0,0,0,true});
        for(std::string_view dll:{"msvcp110.dll","msvcp120.dll","msvcp140.dll"}){
            const auto ver=msvcp_detail::stream_version(dll);
            for(const auto& e:msvcp_ctype_lifetime::entries)for(bool win32:{true,false}){
                const auto n=win32?e.win32:e.win64;
                if(msvcp_ctype_lifetime::modern_member(ver,n,win32)!=&e)continue;
                if(std::ranges::none_of(all,[&](const auto& item){return item.family==dll && item.symbol==n;}))
                    all.push_back({dll,n,e.args+unsigned(!win32 && e.member),0,0,0,!e.member});
            }
            for(unsigned k=0;k<4;++k)for(bool win32:{true,false})
                all.push_back({msvcp_ctype_lifetime::deleters[k][!win32],dll,win32?1U:2U});
        }
        index_appended();
        for(std::string_view dll:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll","msvcp100.dll","msvcp110.dll","msvcp120.dll","msvcp140.dll"}){
            const auto ver=msvcp_detail::stream_version(dll);
            for(const auto group:{std::span<const msvcp_classic::Entry>{msvcp_classic::entries},
                                  std::span<const msvcp_classic::Entry>{msvcp_classic::modern_lifetime},
                                  std::span<const msvcp_classic::Entry>{msvcp_classic::facet_builders}})for(const auto& entry:group){
                if(ver<entry.first || ver>entry.last)continue;
                if(words_seen.emplace(dll,entry.win32).second)
                    all.push_back({dll,entry.win32,entry.arguments,0,0,0,!entry.member});
                if(ver!=70 && ver!=71 && entry.win64!=entry.win32 && words_seen.emplace(dll,entry.win64).second)
                    all.push_back({dll,entry.win64,entry.arguments+entry.member,0,0,0,!entry.member});
            }
        }
        indexed=all.size();
        for(const auto dll:{"msvcp110.dll","msvcp120.dll"}){
            all.push_back({dll,"?_Throw_Cpp_error@std@@YAXH@Z",1,0,0,0,true});
            all.push_back({dll,"?_Xregex_error@std@@YAXW4error_type@regex_constants@1@@Z",1,0,0,0,true});
            all.push_back({dll,detail::thread_lock_throw,0,0,0,0,true});
            all.push_back({dll,detail::thread_resource_throw,0,0,0,0,true});
        }
        for(std::string_view dll:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll","msvcp100.dll","msvcp110.dll"}){
            const auto ver=msvcp_detail::stream_version(dll);
            if(ver<=100){
                for(const auto& e:msvcp_ctype_lifetime::entries){
                    if(ver<e.first || ver>e.last || (ver==100 && e.op==msvcp_ctype_lifetime::Op::Category))continue;
                    all.push_back({dll,e.win32,e.args,0,0,0,!e.member});
                    if(ver!=70 && ver!=71 && e.win64!=e.win32)all.push_back({dll,e.win64,e.args+e.member,0,0,0,!e.member});
                }
                for(unsigned k=0;k<msvcp_ctype_lifetime::kinds(ver);++k){
                    all.push_back({msvcp_ctype_lifetime::deleters[k][0],dll,1});
                    if(ver!=70 && ver!=71)all.push_back({msvcp_ctype_lifetime::deleters[k][1],dll,2});
                }
            }
            if(ver>=100)all.push_back({msvcp_classic::compact_default,dll,1,0,0,0,true});
            all.push_back({msvcp_classic::cleanup,dll,0,0,0,0,true});
            all.push_back({msvcp_classic::deletion[0],dll,1});
            if(ver!=70 && ver!=71)all.push_back({msvcp_classic::deletion[1],dll,2});
            for(const auto& entry:msvcp_locimp::attachments){
                if(!msvcp_locimp::attachment(ver,entry.win32))continue;
                all.push_back({dll,entry.win32,entry.member?2U:3U,0,0,0,!entry.member});
                if(ver>=80)all.push_back({dll,entry.win64,3,0,0,0,!entry.member});
            }
            for(auto name:msvcp_streamsize_manip::flag_names)all.push_back({dll,name,2,0,0,0,true});
            if(ver<100)for(auto name:msvcp_streamsize_manip::int_names)all.push_back({dll,name,2,0,0,0,true});
            if(ver!=70 && ver!=71)for(auto name:msvcp_streamsize_manip::long_names)all.push_back({dll,name,2,2,0,0,true});
        }
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_mutex::entries){
            const unsigned extra=entry.action==msvcp_mutex::Action::Uninitialized;
            if(msvcp_mutex::supports(module,entry,true))
                all.push_back({module.name,entry.x86,unsigned(!entry.member)+extra,0,0,0,!entry.member});
            if(entry.x64!=entry.x86 && msvcp_mutex::supports(module,entry,false))
                all.push_back({module.name,entry.x64,1U+extra,0,0,0,!entry.member});
        }
        for(std::string_view dll:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll"}){
            const auto ver=msvcp_detail::stream_version(dll);
            all.push_back({msvcp_cvt_links::lookup,dll,2,0,0,0,true});
            for(unsigned k=0;k<(ver==60?2U:3U);++k){
                const auto& file=ver==60?msvcp_cvt_links::embedded[k]:msvcp_cvt_links::imbue[k];
                all.push_back({dll,file.x86,unsigned(ver!=60)});
                if(ver!=70 && ver!=71)all.push_back({dll,file.x64,1U+unsigned(ver!=60)});
            }
            if(ver>=70)for(const auto& file:msvcp_cvt_links::files){
                all.push_back({dll,file.x86,1});
                if(ver>=80)all.push_back({dll,file.x64,2});
            }
            if(ver>=80)for(const auto& getter:msvcp_cvt_links::ids){
                all.push_back({dll,getter.x86,0,0,0,0,true});all.push_back({dll,getter.x64,0,0,0,0,true});
            }
            for(const auto& e:msvcp_legacy_cvt::entries)if(msvcp_legacy_cvt::supports(e,ver)){
                const bool stat=e.op==msvcp_legacy_cvt::Op::Category;
                all.push_back({dll,e.win32,e.arguments,0,0,0,stat});
                if(ver!=70 && ver!=71)all.push_back({dll,e.win64,e.arguments+!stat,0,0,0,stat});
            }
            for(unsigned i=0;i<msvcp_legacy_cvt::kind_count(ver);++i){
                all.push_back({msvcp_legacy_cvt::deleters[i][0],dll,1});
                if(ver!=70 && ver!=71)all.push_back({msvcp_legacy_cvt::deleters[i][1],dll,2});
            }
            msvcp_legacy_codecvt::each(msvcp_detail::stream_version(dll),[&](const auto& entry){
                all.push_back({dll,entry.x86,entry.args32});
                if(dll!="msvcp70.dll" && dll!="msvcp71.dll")all.push_back({dll,entry.x64,entry.args64});
            });
            for(const auto& item:msvcp_legacy_locale::members){
                all.push_back({dll,item.win32,item.arguments});
                if(dll!="msvcp70.dll" && dll!="msvcp71.dll")all.push_back({dll,item.win64,item.arguments+1});
            }
        }
        for(const auto& entry:msvcp10_codecvt::entries){
            if(msvcp10_codecvt::facet_reference(entry.x86)){
                for(std::string_view dll:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll"}){
                    all.push_back({dll,entry.x86,entry.args32});
                    if(dll!="msvcp70.dll" && dll!="msvcp71.dll")all.push_back({dll,entry.x64,entry.args64});
                }
            }
            all.push_back({"msvcp100.dll",entry.x86,entry.args32,0,0,0,entry.cdecl});
            all.push_back({"msvcp100.dll",entry.x64,entry.args64,0,0,0,entry.cdecl});
        }
        for(const auto& profile:msvcp_streamsize_manip::formats)for(auto name:profile.flag_make)
            all.push_back({"internal-msvcp-manip",name,2,0,0,0,true});
        for(const auto& f:msvcp_streamsize_manip::formats)for(unsigned i=0;i<2;++i){
            all.push_back({"internal-msvcp-manip",f.apply32[i],2,f.version>=100?2U:0U,0,0,true});
            all.push_back({"internal-msvcp-manip",f.apply64[i],2,0,0,0,true});
        }
        for(const auto family:{"msvcp100.dll","msvcp110.dll","msvcp120.dll"})
            for(const auto& entry:msvcp_container::members){
                all.push_back({family,entry.x86,entry.parameters});
                all.push_back({family,entry.x64,entry.parameters+1});
            }
        // VC10 _Lockit 保留 int locktype；只共用此經核對的鎖契約，不轉送 STL 物件。
        for(const auto& item:std::array<WindowsServiceDescriptor,6>{{
            {"msvcp100.dll","??0_Lockit@std@@QEAA@H@Z",2},
            {"msvcp100.dll","??0_Lockit@std@@QEAA@XZ",1},
            {"msvcp100.dll","??1_Lockit@std@@QEAA@XZ",1},
            {"msvcp100.dll","??0_Lockit@std@@QAE@H@Z",1},
            {"msvcp100.dll","??0_Lockit@std@@QAE@XZ",0},
            {"msvcp100.dll","??1_Lockit@std@@QAE@XZ",0}}})all.push_back(item);
        // VC12 _Lockit 與 VC14 相同只保存 int locktype，共用同一組全域鎖。
        for(const auto& item:std::array<std::pair<std::string_view,unsigned>,6>{{
            {"??0_Lockit@std@@QEAA@H@Z",2},{"??0_Lockit@std@@QEAA@XZ",1},{"??1_Lockit@std@@QEAA@XZ",1},
            {"??0_Lockit@std@@QAE@H@Z",1},{"??0_Lockit@std@@QAE@XZ",0},{"??1_Lockit@std@@QAE@XZ",0}}})all.push_back({"msvcp120.dll",item.first,item.second});
        // VC12 iostream／locale：串流、facet 與 ios_base 版面同 VC14，只有 locale 物件是單一 _Locimp 指標；
        // 共用 VC14 實作，派送時依 msvcp120 家族取得 VC12 版面，虛擬表指向另立的 internal-msvcp120 家族。
        for(std::string_view module:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp90.dll","msvcm80.dll","msvcm90.dll"}){
            using namespace msvcp_locinfo_lifetime;
            const auto add=[&](const Entry& entry){
                for(const bool x86:{true,false}){
                    const auto name=x86?entry.x86:entry.x64;
                    if(legacy_binding(module,name,x86))all.push_back({module,name,entry.parameters+(!x86 && !entry.is_static?1U:0U),0,0,0,entry.is_static});
                }
            };
            for(const auto& entry:entries)add(entry);
            for(const Entry* entry:{&legacy_name,&legacy_copy,&legacy_assign,&legacy_string,&legacy_static_string})add(*entry);
        }
        for(std::string_view module:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp90.dll","msvcp100.dll",
                                     "msvcp110.dll","msvcp120.dll","msvcp120_app.dll","msvcp140.dll","msvcp_win.dll"}){
            const auto forwarders=detail::builtin_forwarders(module);
            if(msvcp_locinfo_lifetime::provider(module))for(const auto& entry:msvcp_locinfo_lifetime::entries){
                for(bool x86:{true,false}){
                    const auto symbol=x86?entry.x86:entry.x64;
                    if(std::ranges::any_of(forwarders,[&](const auto& f){return !f.destination(symbol,x86).empty();}))continue;
                    if(std::ranges::any_of(table,[&](const auto& d){return d.family==module && d.symbol==symbol;}))continue;
                    all.push_back({module,symbol,entry.parameters+(!x86 && !entry.is_static?1U:0U),0,0,0,entry.is_static});
                }
            }
            for(const auto& word:msvcp_locinfo_words::words){
                if(word.vc6_only && module!="msvcp60.dll")continue;
                for(const bool x86:{true,false}){
                    if(!x86 && (module=="msvcp70.dll" || module=="msvcp71.dll"))continue;
                    const auto symbol=x86?word.x86:word.x64;
                    if(std::ranges::any_of(forwarders,[&](const auto& f){return !f.destination(symbol,x86).empty();}))continue;
                    if(std::ranges::any_of(table,[&](const auto& item){return item.family==module && item.symbol==symbol;}))continue;
                    all.push_back({module,symbol,x86?0U:1U});
                }
            }
            for(const auto& entry:msvcp_time_get_order::entries){
                if(entry.vc6!=(module=="msvcp60.dll"))continue;
                for(const bool x86:{true,false}){
                    if(!x86 && (module=="msvcp70.dll" || module=="msvcp71.dll"))continue;
                    const auto symbol=x86?entry.x86:entry.x64;
                    if(std::ranges::any_of(forwarders,[&](const auto& f){return !f.destination(symbol,x86).empty();}))continue;
                    if(std::ranges::any_of(table,[&](const auto& item){return item.family==module && item.symbol==symbol;}))continue;
                    all.push_back({module,symbol,x86?0U:1U});
                }
            }
        }
        // _Timevec 的快照來自相同版本的 CRT，寬版入口自 VC11 起匯出。
        for(std::string_view module:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp80.dll","msvcp90.dll","msvcp100.dll",
                                     "msvcp110.dll","msvcp120.dll","msvcp120_app.dll","msvcp140.dll","msvcp_win.dll"}){
            const auto version=msvcp_detail::stream_version(module);
            const auto forwarders=detail::builtin_forwarders(module);
            for(const auto& entry:msvcp_timevec::entries){
                if(version<110 && entry.method==msvcp_timevec::Method::WideNames)continue;
                for(const bool x86:{true,false}){
                    if(!x86 && (module=="msvcp70.dll" || module=="msvcp71.dll"))continue;
                    const auto symbol=x86?entry.x86:entry.x64;
                    if(std::ranges::any_of(forwarders,[&](const auto& f){return !f.destination(symbol,x86).empty();}))continue;
                    all.push_back({module,symbol,entry.parameters+(x86?0U:1U)});
                }
            }
        }
        // VC11／12 的 ctype 與 ios_base::getloc 版面共用，locale 的 id 與 global 仍各自保存。
        for(const auto& entry:table){
            if(entry.family!="msvcp140.dll")continue;
            if(!msvcp_locale_ids::locale_query(entry.symbol))continue;
            auto copy=entry;copy.family="msvcp110.dll";all.push_back(copy);
            if(entry.symbol.starts_with("?_Getcat@?$ctype@") && !entry.symbol.starts_with("?_Getcat@?$ctype@G@")){
                copy.family="msvcp100.dll";all.push_back(copy);
            }
            if(entry.symbol.starts_with("?_Getcat@?$ctype@G@")){copy.family="msvcp120.dll";all.push_back(copy);}
        }
        std::set<std::string_view> existing;
        for(const auto& item:all)if(item.family=="msvcp120.dll")existing.insert(item.symbol);
        for(const auto& item:msvcp_runtime_service_descriptors())if(item.family=="msvcp120.dll")existing.insert(item.symbol);
        for(const auto& item:msvcp120_streams){
            if(!existing.contains(item.vc12))all.push_back(item.descriptor);
            const bool win32=item.vc12.find("@@QBE")!=item.vc12.npos;
            if(const auto* calendar=msvcp_locinfo_calendar::binding(item.vc12,win32)){
                auto descriptor=item.descriptor;
                for(std::string_view module:{"msvcp60.dll","msvcp70.dll","msvcp71.dll","msvcp90.dll","msvcp100.dll","msvcp110.dll"}){
                    if(calendar->slot>=2 && module!="msvcp110.dll")continue;
                    if(!win32 && (module=="msvcp70.dll" || module=="msvcp71.dll"))continue;
                    descriptor.family=module;all.push_back(descriptor);
                }
            }
            // VC11 與 VC12 的 _Yarn 方法完全相同；VC10 只匯出 char 特化。
            if(msvcp_yarn::member(item.vc12)){
                auto entry=item.descriptor;
                entry.family="msvcp110.dll";
                all.push_back(entry);
                if(item.vc12.find("?$_Yarn@D@")!=item.vc12.npos){
                    entry.family="msvcp100.dll";
                    all.push_back(entry);
                }
            }
        }
        // 系統 STL 也提供 VC14 的三個 _Yarn 特化。保留既有 PE 轉送，只補其餘成員。
        const auto system_forwarders=detail::builtin_forwarders("msvcp_win.dll");
        for(auto entry:table){
            if(entry.family!="msvcp140.dll" || !msvcp_yarn::member(entry.symbol))continue;
            const bool x86=msvcp_yarn::win32_member(entry.symbol);
            if(std::ranges::any_of(system_forwarders,[&](const auto& forward){
                return !forward.destination(entry.symbol,x86).empty();
            }))continue;
            entry.family="msvcp_win.dll";
            all.push_back(entry);
        }
        for(std::size_t i=0,count=all.size();i<count;++i)if(all[i].family=="internal-msvcp140"){auto entry=all[i];entry.family="internal-msvcp120";all.push_back(entry);}
        std::set<std::pair<std::string_view,std::string_view>> time_existing;
        for(const auto& d:all)if(d.symbol.find("?$time_get@")!=d.symbol.npos || msvcp_time_lifetime::output(d.symbol))time_existing.emplace(d.family,d.symbol);
        for(auto dll:msvcp_time_lifetime::families){
            const unsigned ver=msvcp_detail::stream_version(dll);
            const auto forwarders=detail::builtin_forwarders(dll);
            for(const bool win32:{true,false}){
                if(!win32 && (ver==70 || ver==71))continue;
                if(ver<=90){
                    all.push_back({win32?msvcp_numpunct::delete32:msvcp_numpunct::delete64,dll,win32?1U:2U});
                    for(const auto& e:msvcp_numpunct::lifetime){
                        if(!msvcp_numpunct::supports(e,ver,win32))continue;
                        const bool stat=e.op==msvcp_numpunct::Op::Category;
                        all.push_back({dll,win32?e.x86:e.x64,e.params+unsigned(!win32 && !stat),0,0,0,stat});
                    }
                }
                for(const auto& e:msvcp_time_lifetime::base_members)
                    all.push_back({dll,e.name(win32),e.arguments+unsigned(!win32)});
                all.push_back({win32?msvcp_time_lifetime::delete32:msvcp_time_lifetime::delete64,dll,win32?1U:2U});
                for(unsigned kind=0;kind<(ver==60?2U:3U);++kind)
                    all.push_back({(win32?msvcp_time_lifetime::put_delete32:msvcp_time_lifetime::put_delete64)[kind],dll,win32?1U:2U});
                for(const auto& e:msvcp_time_lifetime::entries){
                    const auto sym=e.symbol(win32);
                    if(!msvcp_time_lifetime::supports(e,ver,win32))continue;
                    if(std::ranges::any_of(forwarders,[&](const auto& f){return !f.destination(sym,win32).empty();}))continue;
                    if(time_existing.contains({dll,sym}))continue;
                    const bool stat=e.op==msvcp_time_lifetime::Op::Category;
                    // Win32 的迭代器按值佔 2 或 3 格，VC6 不含 fill；Win64 的迭代器由指標傳遞。
                    const unsigned params=e.op!=msvcp_time_lifetime::Op::Format?e.params:
                        5+unsigned(ver!=60)+(win32?(ver==80?3U:2U):1U);
                    all.push_back({dll,sym,params+unsigned(!win32 && !stat),0,0,0,stat});
                }
            }
        }
        for(auto dll:concrt_queue::capture_providers){
            all.push_back({dll,concrt_queue::capture_name(dll,true),3,0,0,0,true});
            if(concrt_queue::capture_name(dll,false)!=concrt_queue::capture_name(dll,true))
                all.push_back({dll,concrt_queue::capture_name(dll,false),3,0,0,0,true});
        }
        for(const auto dll:{"msvcp110.dll","msvcp120.dll","msvcp140.dll"}){
            all.push_back({dll,msvcp_future::throw32,1,0,0,0,true});
            all.push_back({dll,msvcp_future::throw64,1,0,0,0,true});
            all.push_back({dll,msvcp_future::rethrow,1,1,0,0,true});
        }
        for(const auto& entry:msvcp_future::message_exports)
            for(bool x86:{true,false})all.push_back({entry.module,entry.name(x86),1,0,0,0,true});
        for(const auto& p:msvcp_mp_integer::providers)
            for(const auto& e:msvcp_mp_integer::entries)for(bool win32:{true,false})
                all.push_back({p.dll,e.name(p.tr1,win32),e.arguments,e.wide,0,0,true});
        for(const auto dll:{"msvcp100.dll","msvcp110.dll"})
            all.push_back({dll,concrt_queue::legacy_thread_id,0,0,0,0,true});
        for(const auto dll:concrt_queue::container_providers)for(const auto& e:concrt_queue::container_exports){
            all.push_back({dll,e.binding.x86,e.arguments,0,0,0,true});
            all.push_back({dll,e.binding.x64,e.arguments,0,0,0,true});
        }
        for(const auto& p:concrt_identity::providers){
            if(!p.async.empty())all.push_back({p.dll,p.async,0,0,0,0,true});
            if(p.objects)for(const auto& e:concrt_identity::constructors)for(bool win32:{true,false})
                all.push_back({p.dll,e.name(win32),unsigned(!win32)+unsigned(e.operation==concrt_identity::Operation::construct_id)});
        }
        index_appended();
        for(const auto dll:msvcp_time_lifetime::families){
            const auto ver=msvcp_detail::stream_version(dll);
            for(const auto& entry:msvcp_empty_base_assignment::entries)for(bool win32:{true,false}){
                const auto name=entry.name(dll,win32);
                if(entry.available(ver,win32) && words_seen.emplace(dll,name).second)
                    all.push_back({dll,name,win32?1U:2U});
            }
            if(ver>=70 && ver<=80)all.push_back({msvcp_facet_base::cleanup,dll,0,0,0,0,true});
            for(const auto& e:msvcp_facet_base::entries)for(bool win32:{true,false}){
                if(ver<e.first || ver>e.last || (!win32 && (ver==70 || ver==71)))continue;
                if(words_seen.emplace(dll,e.name(win32)).second)
                    all.push_back({dll,e.name(win32),e.args+unsigned(!win32 && !e.stat),0,0,0,e.stat});
            }
        }
        for(const auto dll:{"msvcp100.dll","msvcp110.dll"}){
            const auto ver=msvcp_detail::stream_version(dll);
            for(const auto& e:msvcp_conversion_facets::entries())if(msvcp_conversion_facets::supports(ver,e)){
                const bool stat=e.op==msvcp_conversion_facets::Op::Category;
                for(bool win32:{true,false})if(words_seen.emplace(dll,e.name(win32)).second)
                    all.push_back({dll,e.name(win32),e.arguments+unsigned(!win32 && !stat),0,0,0,stat});
            }
        }
        for(const auto& e:msvcp_stream_position::entries())if(words_seen.emplace(e.dll,e.name).second)
            all.push_back({e.dll,e.name,e.args,e.wide});
        for(const auto& e:msvcp_istream_get::entries())if(words_seen.emplace(e.dll,e.name).second)
            all.push_back({e.dll,e.name,e.args,e.wide});
        for(const auto& e:msvcp_stream_number::entries())if(words_seen.emplace(e.type->dll,e.name).second)
            all.push_back({e.type->dll,e.name,1U+unsigned(!e.win32),unsigned(e.win32 && !e.input() && e.overload->wide_stack())});
        for(const auto& e:msvcp_istream_manip::entries())if(words_seen.emplace(e.dll,e.name).second){
            const bool member=e.member();
            const bool write=e.method==msvcp_istream_manip::Method::MemberWrite;
            const auto args=write?2U:unsigned(e.transfer() || e.method==msvcp_istream_manip::Method::MemberPut || e.method==msvcp_istream_manip::Method::InputPrefix);
            const auto wide=write && e.win32 && msvcp_detail::stream_version(e.dll)>=100?2U:0U;
            all.push_back({e.dll,e.name,unsigned(!member || !e.win32)+args,wide,0,0,!member});
        }
        for(const auto& e:msvcp_ios_locale::entries())if(words_seen.emplace(e.dll,e.name).second)
            all.push_back({e.dll,e.name,e.arguments});
        for(const auto& e:msvcp_basic_ios::entries())if(words_seen.emplace(e.dll,e.name).second)
            all.push_back({e.dll,e.name,e.args});
        for(const auto& e:msvcp_iostream::bound_members())if(words_seen.emplace(e.type->dll,e.name).second)
            all.push_back({e.type->dll,e.name,e.args});
        for(const auto& e:msvcp_iostream::entries()){
            const auto add=[&](const std::string& name,unsigned args){
                if(words_seen.emplace(e.dll,name).second)all.push_back({e.dll,name,args});
            };
            add(e.base32,0);add(e.complete32,0);
            if(e.version!=70 && e.version!=71){add(e.base64,1);add(e.complete64,1);}
        }
        for(const auto& e:msvcp_ios_base::entries())if(words_seen.emplace(e.dll,e.symbol).second)
            all.push_back({e.dll,e.symbol,e.arguments,0,0,0,e.stat});
        for(const auto dll:{"msvcp100.dll","msvcp110.dll","msvcp120.dll","msvcp140.dll"}){
            all.push_back({msvcp_legacy_ios::deleters[0],dll,1});
            all.push_back({msvcp_legacy_ios::deleters[1],dll,2});
            all.push_back({msvcp_string_stream::lookup,dll,2,0,0,0,true});
        }
        for(const auto& dll:msvcp_lockit::modules)if(!dll.managed && dll.name!="msvcp120_app.dll" && dll.name!="msvcp_win.dll"){
            if(msvcp_position_cells::has_accessors(dll.name))
                for(const auto& entry:msvcp_position_cells::accessors)for(bool x86:{true,false})
                    all.push_back({dll.name,entry.getter(x86),0,0,0,0,true});
            all.push_back({msvcp_basic_ios::deleters[0],dll.name,1});
            if(dll.version!=70 && dll.version!=71)all.push_back({msvcp_basic_ios::deleters[1],dll.name,2});
            if(words_seen.emplace(dll.name,msvcp_standard_outputs::sync_exchange).second)
                all.push_back({dll.name,msvcp_standard_outputs::sync_exchange,1,0,0,0,true});
            if(msvcp_standard_outputs::has_getters(dll.name)){
                for(bool win32:{true,false}){
                    all.push_back({dll.name,msvcp_standard_outputs::sync_getter(win32),0,0,0,0,true});
                    for(const auto& stream:msvcp_standard_outputs::outputs)
                        all.push_back({dll.name,stream.getter(win32),0,0,0,0,true});
                }
            }
            for(const auto& e:msvcp_standard_init::entries())if(e.version==dll.version && words_seen.emplace(dll.name,e.name).second)
                all.push_back({dll.name,e.name,e.stack_args(),0,0,0,e.is_static()});
            for(const auto& e:msvcp_ios_words::entries())if(e.version==dll.version && words_seen.emplace(dll.name,e.name).second)
                all.push_back({dll.name,e.name,e.args,0,0,0,e.cdecl});
        }
        return all;
    }
}
std::span<const WindowsServiceDescriptor> msvc_service_descriptors(){
    static const auto table=build_msvc_service_descriptors();return table;
}
namespace {
constexpr std::uint32_t cpp_code=0xe06d7363U;
std::int32_t signed32(std::uint64_t value){return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value));}
std::uint64_t add_offset(std::uint64_t base,std::int64_t offset){
    if((offset>=0 && static_cast<std::uint64_t>(offset)>UINT64_MAX-base) || (offset<0 && static_cast<std::uint64_t>(-offset)>base))throw HostCallFault("MSVC EH 位址溢位");
    return offset<0?base-static_cast<std::uint64_t>(-offset):base+static_cast<std::uint64_t>(offset);
}
std::uint64_t rva(const GuestMemory& memory,const RuntimeImage& image,std::uint64_t offset,std::size_t size){
    if(offset>image.size || size>image.size-offset)throw HostCallFault("MSVC EH RVA 超出所屬映像");
    const auto address=add_offset(image.base,static_cast<std::int64_t>(offset));memory.check(GuestAddress{address},size,Access::Read);return address;
}
std::uint32_t dword(const GuestMemory& memory,std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},32));}
constexpr unsigned winrt_throw_flag=0x10;
// 記錄中的 exception object 是 handle 的位址；實例前一格才是 WINRTEXCEPTIONINFO*。
std::uint64_t winrt_info_slot(const GuestMemory& memory,std::uint64_t object,bool x86){
    const auto instance=memory.load(GuestAddress{object},x86?32:64);
    return add_offset(instance,x86?-4:-8);
}
std::optional<GuestCallback> msvc_catch_cleanup(const GuestMemory& memory,bool x86,std::uint64_t record,
                                                std::uint64_t object,std::uint64_t destructor){
    if(destructor){
        GuestCallback call{destructor,{object}};
        if(x86){call.x86_register_arguments=1;call.exception_policy=GuestExceptionPolicy::NoexceptCpp;}
        return call;
    }
    if(dword(memory,record)!=cpp_code || dword(memory,record+(x86?16:24))<3)return {};
    const auto bits=static_cast<std::uint8_t>(x86?32:64);
    const auto info=memory.load(GuestAddress{record+(x86?28:48)},bits);
    if(!info || !(dword(memory,info)&winrt_throw_flag))return {};
    const auto instance=memory.load(GuestAddress{object},bits);
    if(!instance)return {};
    const auto table=memory.load(GuestAddress{instance},bits);
    GuestCallback release{memory.load(GuestAddress{table+(x86?8:16)},bits),{instance}};
    release.exception_policy=GuestExceptionPolicy::NoexceptCpp;
    return release;
}
using msvc_eh::CatchEntry;using msvc_eh::TryEntry;using msvc_eh::FunctionInfo;using msvc_eh::UnwindEntry;
std::uint64_t eh_reference(const GuestMemory& memory,const RuntimeImage& image,std::uint32_t value,std::size_t size,bool x86){
    if(!size && !value)return 0;
    if(x86 && value<image.base)throw HostCallFault("Win32 MSVC EH 絕對位址不在映像內");
    return rva(memory,image,x86?value-image.base:value,size);
}
FunctionInfo function_info(const GuestMemory& memory,const RuntimeImage& image,std::uint64_t address,bool x86=false){
    if(address<image.base)throw HostCallFault("MSVC FuncInfo 位址不在映像內");
    const auto at=rva(memory,image,address-image.base,x86?28:32);const auto magic=dword(memory,at)&0x1fffffffU;
    if(magic<0x19930520U || magic>0x19930522U)throw HostCallFault("尚未支援此 MSVC FuncInfo 版本");
    const auto states=dword(memory,at+4),tries=dword(memory,at+12),ips=dword(memory,at+20);
    if(states>65536 || tries>4096 || ips>65536)throw HostCallFault("MSVC EH metadata 數量過大");
    FunctionInfo result;result.address=address;if(!x86)result.help=signed32(dword(memory,at+28));
    if(magic>=0x19930521U){(void)rva(memory,image,address-image.base,x86?32:36);if(dword(memory,at+(x86?28:32)))throw HostCallFault("尚未提供 MSVC dynamic exception specification");}
    if(magic>=0x19930522U){(void)rva(memory,image,address-image.base,x86?36:40);result.flags=dword(memory,at+(x86?32:36));}
    const auto reference=[&](std::uint32_t value,std::size_t size){return eh_reference(memory,image,value,size,x86);};
    const auto unwind=reference(dword(memory,at+8),static_cast<std::size_t>(states)*8);
    for(std::uint32_t i=0;i<states;++i){const auto entry=unwind+i*8;const auto next=signed32(dword(memory,entry));const auto action=dword(memory,entry+4);
        if(next<-1 || next>=static_cast<std::int32_t>(i))throw HostCallFault("MSVC unwind state 不向外層推進");
        result.unwind.push_back({next,action?reference(action,1):0,action?UnwindEntry::Kind::Funclet:UnwindEntry::Kind::None,0});
    }
    const auto table=reference(dword(memory,at+16),static_cast<std::size_t>(tries)*20);
    for(std::uint32_t i=0;i<tries;++i){const auto entry=table+i*20;TryEntry block;block.low=signed32(dword(memory,entry));block.high=signed32(dword(memory,entry+4));block.catch_high=signed32(dword(memory,entry+8));
        const auto count=dword(memory,entry+12);if(count>4096 || block.low<0 || block.high<block.low || block.catch_high<block.high || block.catch_high>=static_cast<std::int32_t>(states))throw HostCallFault("MSVC try state 範圍不合法");
        const unsigned stride=x86?16:20;const auto catches=reference(dword(memory,entry+16),static_cast<std::size_t>(count)*stride);
        for(std::uint32_t j=0;j<count;++j){const auto item=catches+j*stride;const auto type=dword(memory,item+4);block.handlers.push_back({dword(memory,item),type?reference(type,x86?9:17):0,reference(dword(memory,item+12),1),signed32(dword(memory,item+8)),x86?0:signed32(dword(memory,item+16))});}
        result.tries.push_back(std::move(block));
    }
    const auto ip_table=reference(dword(memory,at+24),static_cast<std::size_t>(ips)*8);
    for(std::uint32_t i=0;i<ips;++i){const auto entry=ip_table+i*8;const auto ip=dword(memory,entry);const auto level=signed32(dword(memory,entry+4));
        if(ip>=image.size || (!result.ips.empty() && ip<result.ips.back().first) || level<-1 || level>=static_cast<std::int32_t>(states))throw HostCallFault("MSVC IP-state table 不合法");
        result.ips.emplace_back(ip,level);
    }
    return result;
}
std::int32_t ip_state(const FunctionInfo& info,const RuntimeImage& image,std::uint64_t pc){
    std::int32_t level=-1;for(const auto& [ip,state]:info.ips){if(pc<image.base+ip)break;level=state;}return level;
}
std::string type_name(const GuestMemory& memory,std::uint64_t type,bool x86=false){
    std::string name;for(std::uint64_t i=0;i<4096;++i){const auto ch=memory.load(GuestAddress{add_offset(type,static_cast<std::int64_t>((x86?8U:16U)+i))},8);if(!ch)return name;name.push_back(static_cast<char>(ch));}throw HostCallFault("MSVC TypeDescriptor 名稱沒有終止字元");
}
}
namespace {
// Win64 的相對 EH 位移使用目前 personality 與拋出端各自的映像基底。
std::uint64_t publish_image_bases(GuestMemory& memory,std::uint64_t cells,unsigned bank,
                         std::uint64_t image,std::uint64_t throw_image){
    const auto slot=cells+(CRT_FRAME_EXCEPTION_SLOTS+bank*CRT_FRAME_BANK_SLOTS)*8;
    memory.store(GuestAddress{slot+CRT_FRAME_IMAGE_BASE*8},64,image);
    memory.store(GuestAddress{slot+CRT_FRAME_THROW_IMAGE_BASE*8},64,throw_image);
    return slot+CRT_FRAME_IMAGE_BASE*8;
}
// 派送記錄自帶的暫存區位於 EXCEPTION_POINTERS 與 DispatcherContext 之間。
// 每一條作用中的 catch 鏈另存進入時的 record/context，保留外層的顯式登記。
void sync_catch_frames(GuestMemory& memory,const std::vector<ExceptionDispatch>& stack,
                       std::uint64_t heads,std::uint64_t cells,unsigned unit){
    const auto bits=static_cast<std::uint8_t>(8*unit);
    const auto load=[&](std::uint64_t p){return memory.load(GuestAddress{p},bits);};
    const auto store=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v);};
    // 最後一條維持既有 __current_exception 對所有 personality 的可見性。
    for(unsigned bank=0;bank<=CRT_FRAME_BANK_COUNT;++bank){
        const bool common=bank==CRT_FRAME_BANK_COUNT;
        const auto slot=heads+bank*CRT_FRAME_BANK_SLOTS*unit;
        const auto tip=common?slot:slot+CRT_FRAME_ACTIVE*unit;
        const auto state=common?cells:slot+CRT_FRAME_RECORD*unit;
        const auto offset=common?0x60U:0x20U;
        std::array<const ExceptionDispatch*,16> desired{};
        std::size_t count=0;
        for(const auto& item:stack)if(item.msvc.catching){
            const auto tag=memory.load(GuestAddress{item.pointers+0x18},32);
            if(common || bank==(tag?tag-1:CRT_FRAME_UCRT_BANK)){
                if(count==desired.size())throw HostCallFault("CRT catch 鏈深度超過派送區");
                desired[count++]=&item;
            }
        }
        auto top=load(tip);
        std::size_t matched=0;
        for(std::size_t popped=0;top;++popped){
            while(matched<count && desired[matched]->pointers+offset!=top)++matched;
            if(matched<count){++matched;break;}
            if(popped>=desired.size())throw HostCallFault("CRT catch 鏈損毀");
            store(state,load(top+2*unit));store(state+unit,load(top+3*unit));
            top=load(top+unit);matched=0;
        }
        for(;matched<count;++matched){
            const auto& item=*desired[matched];const auto node=item.pointers+offset;
            store(node,load(item.record+(unit==4?24:40)));store(node+unit,top);
            store(node+2*unit,load(state));store(node+3*unit,load(state+unit));
            store(state,item.record);store(state+unit,item.context);
            top=node;
        }
        if(load(tip)!=top)store(tip,top);
    }
}
}
std::uint32_t WindowsServices::msvc_uncaught_count() const noexcept {
    return static_cast<std::uint32_t>(std::count_if(exceptions_.stack.begin(),exceptions_.stack.end(),
        [](const ExceptionDispatch& item){return item.code==cpp_code && !item.msvc.entered_catch;}));
}
void WindowsServices::sync_msvc_uncaught(GuestMemory& memory) const {
    if(!runtime_.image.base)return;
    const auto teb=threads_.items.empty()?teb_base_.value:threads_.items.at(threads_.current).teb;
    const auto cell=GuestAddress{teb+(x86_?X64ARM_CXX_X86_UNCAUGHT_OFFSET:X64ARM_CXX_X64_UNCAUGHT_OFFSET)};
    const auto count=msvc_uncaught_count();
    if(memory.load(cell,32)!=count)memory.store(cell,32,count);
}
std::uint64_t WindowsServices::msvc_exception_cells(GuestState&,GuestMemory& memory,bool create,bool refresh){
    sync_msvc_uncaught(memory);
    const unsigned unit=x86_?4:8;
    const std::uint8_t pointer_bits=x86_?32:64;
    const auto teb=threads_.items.empty()?teb_base_.value:threads_.items.at(threads_.current).teb;
    const auto view=teb+(x86_?CRT_FRAME_VIEW32:CRT_FRAME_VIEW64);
    std::uint64_t cells=view+unit,heads=cells+CRT_FRAME_EXCEPTION_SLOTS*unit;
    bool created=false;
    if(!threads_.items.empty()){
        auto& thread=threads_.items.at(threads_.current);
        auto& storage=thread.fiber?threads_.fibers.at(thread.fiber).msvc_exception_cells:thread.msvc_exception_cells;
        // 第三格為 __processing_throw 回傳的 int 計數；前兩格為 __current_exception／context。
        if(!storage && create){
            const auto bytes=unit*CRT_FRAME_TOTAL_SLOTS;
            storage=allocate_heap(memory,bytes);
            if(!storage)throw std::bad_alloc{};
            for(unsigned i=2;i<CRT_FRAME_TOTAL_SLOTS;++i)
                memory.store(GuestAddress{storage+i*unit},pointer_bits,0);
            created=true;
        }
        cells=storage;
        heads=cells?cells+CRT_FRAME_EXCEPTION_SLOTS*unit:0;
    }
    if(memory.load(GuestAddress{view},pointer_bits)!=heads)memory.store(GuestAddress{view},pointer_bits,heads);
    if(cells && (created || refresh)){
        sync_catch_frames(memory,exceptions_.stack,heads,cells,unit);
    }
    return cells;
}
std::optional<std::uint32_t> WindowsServices::rethrow_msvc_exception(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto active=std::find_if(exceptions_.stack.rbegin(),exceptions_.stack.rend(),[](const ExceptionDispatch& item){return item.msvc.catching;});
    if(active==exceptions_.stack.rend()){
        const auto* owner=crt_search::termination_owner(service.family);
        state.rip=resolve(owner && owner->bank!=CRT_FRAME_UCRT_BANK?owner->dll:"ucrtbase.dll",
                          owner && owner->bank!=CRT_FRAME_UCRT_BANK?"?terminate@@YAXXZ":"terminate");
        return {};
    }
    const auto record=msvc_detail::exception_record(memory,active->record,x86_);
    WindowsCall(state,memory,service).return_to(state,0);
    begin_exception(state,memory,record.code,record.flags,record.parameters);
    return {};
}
std::optional<std::uint32_t> WindowsServices::invoke_msvc(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.family=="x64arm.msvc" && service.symbol=="ThrowCppAllocationFailure"){
        const auto slot=WindowsCall(state,memory,service)(0);
        for(const auto& owner:crt_std_new::providers)if(owner.slot==slot && owner.version>=80){
            auto caller=service;
            caller.family=owner.library;
            throw_msvc_exception(state,memory,caller,MsvcExceptionKind::BadAlloc);
            return {};
        }
        throw HostCallFault("C++ 配置失敗的 CRT 欄位無效");
    }
    if(const auto binding=crt_std_new::bind(service.family,service.symbol,x86_);!binding.routine.empty()){
        const auto base=crt_output_format::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(binding.guest_name())};
        return {};
    }
    if(crt_legacy_type_info::find(service.symbol))return invoke_demangle(state,memory,service);
    if(service.family=="x64arm.msvc" && service.symbol=="DecodeIeeeSimd"){
        const WindowsCall arg(state,memory,service);
        const auto plan=crt_ieee::read_simd_context(memory,state,arg(0),arg(2)!=0);
        if(plan)memory.write(GuestAddress{arg(1)},std::span{reinterpret_cast<const std::uint8_t*>(&*plan),sizeof(*plan)});
        arg.return_to(state,plan.has_value());
        return {};
    }
    if(service.family=="x64arm.msvc" && service.symbol=="GuardTerminationHandler"){
        const WindowsCall arg(state,memory,service);
        GuestCallback callback{arg(0),{}};
        callback.exception_policy=GuestExceptionPolicy::CaptureAll;
        start_callbacks(state,memory,{std::move(callback)},Continuation::Return);
        return {};
    }
    if(service.family=="x64arm.msvc" && service.symbol=="GuardCatchConstruction"){
        const WindowsCall arg(state,memory,service);
        GuestCallback body{arg(0),{arg(1),arg(2),arg(3),arg(4),arg(5),runtime_.winrt_oom_callbacks[(arg(1)&0xff)!=4]}};
        body.exception_policy=GuestExceptionPolicy::CaptureAll;
        start_callbacks(state,memory,{std::move(body)},Continuation::ReturnCallback,arg(1)&0xff);
        return {};
    }
    if(service.family=="x64arm.msvc" && service.symbol=="CallExceptionDestructor"){
        const WindowsCall arg(state,memory,service);
        GuestCallback callback{arg(0),{arg(1)}};
        callback.x86_register_arguments=x86_ && !arg(3)?1:0;
        callback.exception_policy=GuestExceptionPolicy::CaptureAll;
        start_callbacks(state,memory,{std::move(callback)},Continuation::Return,arg(2));
        return {};
    }
    if(crt_search::nlg_symbol(service.symbol)){
        const auto base=crt_search::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(
            crt_search::nlg_target(service.family,service.symbol,x86_))};
        return {};
    }
    if(const auto target=crt_search::frame_target(service.family,service.symbol);!target.empty()){
        const auto base=crt_search::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(target)};
        return {};
    }
    if(msvcp_fiopen::family(service.symbol))return invoke_crt_io(state,memory,service);
    if(service.symbol=="__report_gsfailure"){
        // 舊 CRT 直接將例外紀錄交給系統並終止。Win64 的 RCX 是失敗的 cookie；
        // Win32 無堆疊參數。兩者都回報呼叫點並跳過客體安裝的例外篩選器。
        constexpr std::uint32_t status=0xc0000409U;
        const auto* owner=crt_search::frame_owner(service.family);
        const auto base=crt_search::image_address(x86_);
        const auto report=base+runtime_.builtin_images.at(base).export_names.at("frameGsReports")+1536*owner->bank;
        const auto record=report,context=report+160,pointers=report+1408;
        const unsigned unit=x86_?4:8;
        const std::uint8_t bits=x86_?32:64;
        auto caller=state;
        WindowsCall(state,memory,0,false).return_to(caller,state.reg(Gpr::Rax));
        if(!x86_)memory.store(GuestAddress{caller.reg(Gpr::Rsp)},64,state.reg(Gpr::Rcx));
        memory.write(GuestAddress{record},std::array<std::uint8_t,152>{});
        memory.store(GuestAddress{record},32,status);
        memory.store(GuestAddress{record+4},32,1);
        memory.store(GuestAddress{record+(x86_?12:16)},bits,caller.rip.value);
        if(owner->bank>=3){
            memory.store(GuestAddress{record+(x86_?16:24)},32,1);
            memory.store(GuestAddress{record+(x86_?20:32)},bits,2);
        }
        write_context(memory,context,caller);
        if(x86_)memory.store(GuestAddress{context},32,0x10001);
        memory.store(GuestAddress{pointers},bits,record);
        memory.store(GuestAddress{pointers+unit},bits,context);
        runtime_.unhandled_filter=0;
        start_callbacks(state,memory,{{resolve("kernel32.dll","UnhandledExceptionFilter").value,{pointers}}},
                        Continuation::Exit,status);
        return {};
    }
    if(msvcp_position_cells::has_accessors(service.family))
        for(const auto& entry:msvcp_position_cells::accessors)if(service.symbol==entry.getter(x86_)){
            WindowsCall(state,memory,service).return_to(state,builtin_constant_address(service.family,entry.cell(x86_)).value);
            return {};
        }
    if(service.symbol==concrt_queue::capture_name(service.family,x86_)){
        const auto base=callback_return_.value+concrt_queue::image_offset;
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(concrt_queue::capture_stack.native))};
        return {};
    }
    if(msvcp_future::message_family(service.symbol) || service.symbol.starts_with("?_MP_")){
        const auto routine=msvcp_future::message_family(service.symbol) ? msvcp_future::message_routine(service.family,service.symbol,x86_) : msvcp_mp_integer::routine(service.family,service.symbol,x86_);
        if(!routine.empty()){
            const auto base=msvcp_numeric_lifetime::money_image_address(x86_);
            state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(routine))};
            return {};
        }
    }
    if(service.symbol==concrt_queue::legacy_thread_id){
        state.rip=resolve("kernel32.dll","GetCurrentThreadId");
        return {};
    }
    if(concrt_queue::container_symbol(service.symbol)){
        if(const auto* e=concrt_queue::container_binding(service.family,service.symbol,x86_)){
            const auto base=callback_return_.value+concrt_queue::image_offset;
            state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(e->native))};
            return {};
        }
    }
    if(concrt_identity::family(service.symbol)){
        const auto routine=concrt_identity::routine(service.family,service.symbol,x86_);
        if(!routine.empty()){
            const auto base=callback_return_.value+concrt_queue::image_offset;
            state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(routine))};
            return {};
        }
    }
    if(msvcp_empty_base_assignment::family(service.symbol) &&
       msvcp_empty_base_assignment::supports(service.family,msvcp_detail::stream_version(service.family),service.symbol,x86_)){
        const WindowsCall call(state,memory,service);
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        call.return_to(state,self);
        return {};
    }
    if(service.family==msvcp_facet_base::cleanup || msvcp_facet_base::find(msvcp_detail::stream_version(service.family),service.symbol,x86_))return invoke_msvcp100(state,memory,service);
    if(msvcp_conversion_facets::find(msvcp_detail::stream_version(service.family),service.symbol,x86_))
        return invoke_msvcp100(state,memory,service);
    if(service.family==msvcp_fstream::deleters[!x86_])return invoke_msvcp100(state,memory,service);
    #include "msvcp_filebuf_input_host.inc"
    if(const auto* e=msvcp_filebuf::buffering(service.family,service.symbol,x86_)){
        const WindowsCall call(state,memory,service);
        const unsigned p=x86_?4:8,first=unsigned(!x86_);
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const auto field=self+msvcp_filebuf::file_offset(e->version,p);
        const auto bits=static_cast<std::uint8_t>(8*p);
        const auto file=memory.load(GuestAddress{field},bits);
        if(!file){call.return_to(state,0);return {};}
        const bool setbuf=service.symbol==e->setbuf;
        const auto data=setbuf?call(first):0,count=setbuf?call(first+1):0;
        const auto size=(count*(e->kind?2U:1U))&(x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX);
        return nested_continuation(state,memory,"filebuf buffering",
            [=,this](GuestState& cpu,GuestMemory& guest)->service_callback::Task<std::optional<std::uint32_t>>{
                std::uint64_t result=0;
                if(setbuf){
                    const auto status=co_await service_callback::call_value(resolve("crt","setvbuf").value,{file,data,!data && !count?4U:0U,size});
                    if(!static_cast<std::uint32_t>(status)){
                        GuestCallback init{resolve(e->dll,e->symbol).value,{self,guest.load(GuestAddress{field},bits),1}};
                        init.x86_register_arguments=x86_?1:0;
                        (void)co_await service_callback::call_native(std::move(init));result=self;
                    }
                }else{
                    const auto table=guest.load(GuestAddress{self},bits);
                    const unsigned eof=e->kind?0xffffU:UINT32_MAX;
                    GuestCallback overflow{guest.load(GuestAddress{table+msvcp_streambuf::virtual_slot(e->version,3)*p},bits),{self,eof}};
                    overflow.x86_register_arguments=x86_?1:0;
                    const auto flushed=co_await service_callback::call_native(std::move(overflow));
                    if((flushed&eof)!=eof){
                        const auto status=co_await service_callback::call_value(resolve("crt","fflush").value,{guest.load(GuestAddress{field},bits)});
                        if(static_cast<std::int32_t>(status)<0)result=UINT32_MAX;
                    }
                }
                WindowsCall(cpu,guest,service).return_to(cpu,result);co_return std::nullopt;
            });
    }
    if(const auto* e=msvcp_filebuf::initializer(service.family,service.symbol,x86_)){
        const WindowsCall call(state,memory,service);
        const unsigned p=x86_?4:8,first=unsigned(!x86_);
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
        const auto initial=mem.count(builtin_constant_address(e->dll,e->cell).value);
        msvcp_filebuf::initialize(mem,x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0),call(first),
            static_cast<unsigned>(call(first+1)),static_cast<unsigned>(initial),{e->version,p,e->kind?2U:1U});
        call.return_to(state,0);return {};
    }
    if(const auto* e=msvcp_filebuf::access(service.family,service.symbol,x86_)){
        const WindowsCall call(state,memory,service);
        const auto slot=(state.reg(Gpr::Rcx)+e->displacement)&(x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX);
        call.return_to(state,e->is_open?memory.load(GuestAddress{slot},x86_?32:64)!=0:slot);
        return {};
    }
    if(msvcp_stream_position::find(service.family,service.symbol,x86_) || msvcp_istream_get::find(service.family,service.symbol,x86_))return invoke_msvcp100(state,memory,service);
    if(msvcp_stream_number::find(service.family,service.symbol,x86_))return invoke_msvcp100(state,memory,service);
    if(msvcp_istream_manip::find(service.family,service.symbol,x86_))return invoke_msvcp100(state,memory,service);
    if(service.symbol==msvcp_standard_outputs::sync_getter(x86_) && msvcp_standard_outputs::has_getters(service.family)){
        WindowsCall(state,memory,service).return_to(state,builtin_constant_address(service.family,msvcp_standard_outputs::sync_flag).value);
        return {};
    }
    if(service.symbol==msvcp_standard_outputs::sync_exchange && !msvcp_standard_outputs::streams(service.family,x86_).empty()){
        const auto base=msvcp_lockit::image_address(x86_);
        // 診斷入口沿用相同客體常式與呼叫框架，遇到鎖競爭時由客體排程器恢復。
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(service.family))};
        return {};
    }
    if(const auto* stream=msvcp_standard_outputs::getter(service.family,service.symbol,x86_)){
        WindowsCall(state,memory,service).return_to(state,builtin_constant_address(service.family,stream->object).value);
        return {};
    }
    if(msvcp_standard_init::find(msvcp_detail::stream_version(service.family),service.symbol,x86_))
        return invoke_msvcp100(state,memory,service);
    if(msvcp_ios_locale::find(service.family,service.symbol,x86_) || msvcp_basic_ios::find(service.family,service.symbol,x86_) || msvcp_ios_base::find(service.family,service.symbol,x86_) || (service.family=="x64arm.msvc" && (service.symbol=="InitializeStream" || service.symbol=="CopyStreamIos" || service.symbol=="AllocateIosNode" || service.symbol=="RegisterStandardStream")) ||
       msvcp_ios_words::find(msvcp_detail::stream_version(service.family),service.symbol,x86_))return invoke_msvcp100(state,memory,service);
    if(service.family==msvcp_basic_ios::deleters[!x86_] || service.family==msvcp_stringbuf::stream_delete[!x86_] || service.family==msvcp_legacy_ios::deleters[!x86_] || msvcp_stringbuf::deleting_unit(service.family,x86_)>=0)return invoke_msvcp100(state,memory,service);
    if(service.family=="x64arm.msvc" && (service.symbol=="CopyIosFormat" || service.symbol=="RaiseIosFailure" || service.symbol=="LookupCtype" || service.symbol=="ReadNumericField" || service.symbol=="WithMoneyInput" || service.symbol=="WithMoneyOutput" || service.symbol=="LookupMoneyCtype" || service.symbol=="PrepareMoneyPunctuation" || service.symbol=="PrepareMessageLabels" || service.symbol=="CreateNumericFacet" || service.symbol=="LookupFieldPunct" || service.symbol=="WithFieldGrouping" || service.symbol=="WithOutputGrouping" || service.symbol=="WithOutputName" || service.symbol=="WithOutputStorage" || service.symbol=="InsertStreamText" || service.symbol=="ThrowFieldBadCast" || service.symbol=="ThrowCtypeError"))return invoke_msvcp100(state,memory,service);
    const auto throw_string_error=[&](MsvcExceptionKind kind,bool ctype=false){
        const auto base=msvcp90_string::image_address(x86_);
        const auto literal=ctype?"guest_ctype_range_message":kind==MsvcExceptionKind::LengthError?"guest_string_length_message":"guest_string_position_message";
        const auto address=base+runtime_.builtin_images.at(base).export_names.at(literal);
        throw_msvc_exception(state,memory,service,kind,address);
    };
    if(service.symbol.starts_with("?_Xran@") || service.symbol.starts_with("?_Xlen@")){
        throw_string_error(service.symbol.starts_with("?_Xlen@")?MsvcExceptionKind::LengthError:MsvcExceptionKind::OutOfRange,
                           service.symbol.starts_with("?_Xran@ctype_base@"));
        return {};
    }
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;
#include "msvcp_stringbuf_host.inc"
    if(symbol=="?_Nomemory@std@@YAXXZ"){
        throw_msvc_exception(state,memory,service,service.family=="msvcp60.dll"?MsvcExceptionKind::BadAlloc60:MsvcExceptionKind::BadAlloc);
        return {};
    }
    if(service.symbol==msvcp_string_abi::invalid_argument || detail::thread_exception_throw(service.symbol) ||
       detail::find_msvc_exception_export(service.family,service.symbol,x86_))
        return invoke_rtti(state,memory,service);
    if((service.family=="msvcp100.dll" || service.family=="msvcp120.dll") && service.symbol.find("_Lockit@std@@")!=service.symbol.npos)return invoke_nt_native(state,memory,service);
    if(service.symbol.starts_with("?_Throw_C_error@") || service.symbol.starts_with("?_Throw_Cpp_error@") || service.symbol.starts_with("?_XGetLastError@") || service.symbol.starts_with("?generic_category@") || service.symbol.starts_with("?system_category@") || service.symbol.starts_with("?iostream_category@") || service.symbol.starts_with("?_Winerror_map@") || service.symbol.starts_with("?_Winerror_message@") || service.symbol.starts_with("?_Syserror_map@") || service.symbol.starts_with("?_Throw_future_error@") || service.symbol.starts_with("?_Rethrow_future_exception@"))return invoke_msvcp100(state,memory,service);
    // 只有 std 命名空間的自由函式使用這組拋出服務。類別的 _Xsgetn_s 等成員沿其 thiscall 版面派送。
    const auto owner=service.symbol.find('@');
    const bool std_throw=service.symbol.starts_with("?_X") && owner!=service.symbol.npos && service.symbol.substr(owner).starts_with("@std@@YA");
    if(service.symbol.starts_with("??0exception@") || service.symbol.starts_with("??1exception@") || service.symbol.starts_with("??4exception@") || service.symbol.starts_with("??0bad_") || service.symbol.starts_with("??1bad_") ||
       service.symbol.starts_with("??4bad_") || service.symbol.starts_with("??_Fbad_") || service.symbol.find("__non_rtti_object@")!=std::string_view::npos || service.symbol.starts_with("?what@exception@") || service.family=="x64arm.msvc" || service.symbol.starts_with("__RT") || std_throw || service.symbol=="?_Random_device@std@@YAIXZ")return invoke_rtti(state,memory,service);
#include "msvcp_tr2_file_handlers.inc"
#include "msvcp_legacy_locale_value_handlers.inc"
    const auto abi_version=msvcp_detail::stream_version(service.family);
    if(msvcp_ctype_lifetime::modern_member(abi_version,symbol,x86_) || msvcp_ctype_lifetime::find(abi_version,symbol,x86_) || msvcp_ctype_lifetime::deletion(service.family,x86_)>=0)
        return invoke_msvcp100(state,memory,service);
    if(msvcp_classic::exported(abi_version,symbol,x86_) || service.family==msvcp_classic::cleanup ||
       service.family==msvcp_classic::compact_default || service.family==msvcp_classic::deletion[!x86_])return invoke_msvcp100(state,memory,service);
#include "msvcp_locimp_add_facet.inc"
    if(const auto id=msvcp_cvt_links::id(abi_version,symbol);id>=0){
        const auto address=builtin_constant_address(service.family,msvcp_cvt_links::ids[id].cell);
        arg.return_to(state,address.value);return {};
    }
    const auto locale_kind=msvcp_cvt_links::locale_kind(abi_version,symbol);
    if(locale_kind>=0 || msvcp_cvt_links::file(abi_version,symbol)){
        const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        const auto buffer=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0);
        const msvcp_streambuf::Layout layout{bits/8U,msvcp_streambuf::has_lock(abi_version)};
        const auto source=abi_version==60?buffer+layout.locale():arg(unsigned(!x86_));
        const auto lookup=locale_kind>=0?resolve(msvcp_cvt_links::lookup,service.family).value:0;
        return nested_continuation(state,memory,"filebuf::_Initcvt",
            [=](GuestState& cpu,GuestMemory& guest)->service_callback::Task<std::optional<std::uint32_t>>{
                const msvcp_streambuf::HostMemory mem{guest,bits};
                auto facet=source;
                if(lookup)facet=co_await service_callback::call_value(lookup,{source,static_cast<unsigned>(locale_kind)});
                GuestCallback query{mem.pointer(mem.pointer(facet)+layout.p),{facet}};
                query.x86_register_arguments=bits==32?1:0;
                const bool trivial=static_cast<std::uint8_t>(co_await service_callback::call_native(std::move(query)))!=0;
                msvcp_filebuf::set_codecvt(mem,buffer,facet,trivial,layout);
                WindowsCall(cpu,guest,service).return_to(cpu,0);co_return std::nullopt;
            });
    }
    if(msvcp_legacy_cvt::find(abi_version,symbol) || msvcp_legacy_cvt::deleting(service.family,x86_)>=0)
        return invoke_msvcp100(state,memory,service);
    if(const auto* entry=msvcp_legacy_codecvt::find(abi_version,symbol)){
        const auto routine=msvcp_legacy_codecvt::routine(abi_version,*entry);
        if(routine=="identity_unshift_vc7"){arg.return_to(state,3);return {};}
        if(routine=="dispatch_length_vc6"){
            const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0);
            const unsigned offset=x86_?0:1;
            const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(x86_?32:64)};
            GuestCallback callback{mem.pointer(mem.pointer(self)+6*(mem.bits/8U)),{self,arg(offset),arg(offset+1),arg(offset+2),arg(offset+3)}};
            callback.x86_register_arguments=x86_?1:0;
            start_callbacks(state,memory,{std::move(callback)},Continuation::ReturnCallback);
            return {};
        }
        const auto& common=msvcp_legacy_codecvt::canonical(*entry);
        auto mapped=service;mapped.family="msvcp100.dll";mapped.symbol=x86_?common.x86:common.x64;
        return invoke_msvcp100(state,memory,mapped);
    }
    if(msvcp10_codecvt::facet_reference(symbol) && msvcp_detail::stream_version(service.family)<100)return invoke_msvcp100(state,memory,service);
    if(msvcp_numpunct::deleting(service.family) || (msvcp_detail::stream_version(service.family)<=90 && msvcp_numpunct::binding(symbol,x86_)))
        return invoke_msvcp100(state,memory,service);
    if(const auto* e=msvcp_time_lifetime::base_member(symbol,x86_)){
        const auto base=msvcp_collate::image_address(x86_);
        const auto routine=msvcp_time_lifetime::base_routine(*e,service.family);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(routine)};
        return {};
    }
    if(msvcp_time_lifetime::deleting(service.family) || msvcp_time_lifetime::binding(symbol,x86_))
        return invoke_msvcp100(state,memory,service);
    if(msvcp_locinfo_lifetime::legacy_binding(service.family,symbol,x86_) ||
       (msvcp_locinfo_lifetime::provider(service.family) && msvcp_locinfo_lifetime::binding(symbol,x86_)))return invoke_msvcp100(state,memory,service);
    if(const auto* word=msvcp_locinfo_words::binding(symbol,x86_)){
        const auto base=msvcp90_string::image_address(x86_);
        const auto& image=runtime_.builtin_images.at(base);
        arg.return_to(state,base+image.export_names.at(std::string(word->data)));return {};
    }
    if(const auto* order=msvcp_time_get_order::binding(symbol,x86_)){
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0);
        const auto p=x86_?4U:8U;
        if(order->dispatch){
            const auto bits=static_cast<std::uint8_t>(p*8);
            const auto table=memory.load(GuestAddress{self},bits);
            const auto slot=msvcp_time_get_order::virtual_slot(service.family);
            GuestCallback callback{memory.load(GuestAddress{table+slot*p},bits),{self}};
            callback.x86_register_arguments=x86_?1:0;
            start_callbacks(state,memory,{std::move(callback)},Continuation::ReturnCallback);return {};
        }
        arg.return_to(state,order->vc6?2:memory.load(GuestAddress{self+p*msvcp_time_get_order::field(service.family)},32));return {};
    }
    if(msvcp_locinfo_calendar::binding(symbol,x86_))return invoke_msvcp100(state,memory,service);
    if(const auto* entry=msvcp_timevec::binding(symbol,x86_)){
        using msvcp_timevec::Method;
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0);
        const auto pointer_bits=static_cast<std::uint8_t>(x86_?32:64);
        const auto width=sizeof(std::uint32_t)*(x86_?1U:2U);
        const auto input=entry->parameters?arg(x86_?0:1):0;
        const auto get=[&](std::uint64_t at){return memory.load(GuestAddress{at},pointer_bits);};
        const auto put=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},pointer_bits,value);};
        auto result=self;
        switch(entry->method){
        case Method::Get:result=get(self);break;
        case Method::Default:put(self,0);result=0;break;
        case Method::Adopt:put(self,input);break;
        case Method::Transfer:
        case Method::Assign:
            if(self!=input){
                // 先確認兩個所有權欄位可寫，再釋放舊配置或清空來源。
                memory.check(GuestAddress{self},width,Access::Write);
                memory.check(GuestAddress{input},width,Access::Write);
                const auto incoming=get(input);
                if(entry->method==Method::Assign)if(const auto old=get(self))(void)free_heap(memory,old,state);
                put(input,0);put(self,incoming);
            }
            break;
        case Method::Destroy:
            memory.check(GuestAddress{self},width,Access::Write);
            if(const auto old=get(self))(void)free_heap(memory,old,state);
            put(self,0);result=0;break;
        case Method::Names:
        case Method::WideNames:
            memory.check(GuestAddress{input},width,Access::Write);
            put(input,nested_service(state,memory,crt_time::runtime(msvcp_detail::stream_version(service.family)),entry->method==Method::Names?"_Gettnames":"_W_Gettnames",{}));
            result=input;break;
        }
        arg.return_to(state,result);return std::nullopt;
    }
    if(service.family=="internal-msvcp-locale" && symbol=="AssignId"){
        const GuestAddress object{arg(0)},count{arg(1)};
        const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        const auto lock=resolve("crt","_lock_locales").value,unlock=resolve("crt","_unlock_locales").value;
        return nested_continuation(state,memory,"locale::id",[=](GuestState& saved,GuestMemory& mem)->service_callback::Task<std::optional<std::uint32_t>>{
            const auto id=co_await msvcp_locale_ids::locked_facet_id(mem,object,count,bits,lock,unlock);
            WindowsCall(saved,mem,service).return_to(saved,id);
            co_return std::nullopt;
        });
    }
    const bool modern_ids=service.family=="msvcp120.dll" || service.family=="msvcp140.dll";
    if(modern_ids || msvcp_locale_ids::legacy(service.family)){
        if(const auto* entry=msvcp_locale_ids::binding(symbol,x86_)){
            using msvcp_locale_ids::Method;
            const auto bits=static_cast<std::uint8_t>(x86_?32:64);
            const GuestAddress object{entry->method==Method::counter_address?0:x86_?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0)};
            GuestAddress count{};
            if(entry->method==Method::convert){
                if(const auto id=memory.load(object,bits)){arg.return_to(state,id);return {};}
                memory.check(object,bits/8,Access::Write);
            }
            if(entry->method==Method::convert || entry->method==Method::counter_address){
                count=builtin_constant_address(service.family,msvcp_locale_ids::counter);
                if(!memory.mapped(count)){
                    std::vector<std::uint64_t> created;
                    load_module(memory,utf8_to_utf16(service.family),0,created);
                }
            }
            if(entry->method==Method::convert){
                // 已有 id 的 worker 快路徑不會攔截內部入口，鎖續行可由協調者完整收尾。
                start_callbacks(state,memory,{{resolve("internal-msvcp-locale","AssignId").value,{object.value,count.value}}},
                                Continuation::ReturnCallback);
                return {};
            }
            const auto argument=entry->arguments?arg(x86_?0:1):0;
            arg.return_to(state,msvcp_locale_ids::invoke(memory,entry->method,object,argument,count,bits));
            return {};
        }
    }
    if(msvcp_numeric::provider(service.family)){
        const auto* numeric=msvcp_numeric::function(symbol);
        const auto* modern=msvcp_numeric::modern_function(symbol);
        if(numeric || modern){
            const bool assign=numeric?numeric->assignment:!modern->lowest;
            if(assign){
                arg.return_to(state,x86_?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0));
                return std::nullopt;
            }
            const auto index=numeric?numeric->type:modern->type;
            const auto operation=numeric?numeric->operation:std::size(msvcp_numeric::operations);
            const auto& type=msvcp_numeric::types[index];
            const auto value=numeric?type.values[operation]:msvcp_numeric::lowest_value(type);
            if(type.floating){
                if(x86_){
                    // x87 使用與常駐程式相同的位元資料，保留 sNaN、非正規數與待處理例外。
                    const auto& image=runtime_.builtin_images.at(msvcp90_string::image_address(x86_));
                    const auto bits=static_cast<std::uint8_t>(type.bits);
                    Instruction load{};
                    load.opcode=Opcode::X87;
                    load.x87_operation=X87Op::Load;
                    load.operand_count=1;
                    load.width=bits;
                    load.operands[0].kind=OperandKind::Memory;
                    load.operands[0].width=bits;
                    load.operands[0].memory.displacement=image.base+image.export_names.at("__numeric_values")+
                        (index*msvcp_numeric::value_stride+operation)*sizeof(std::uint64_t);
                    auto next=state;
                    execute_x87(load,state,next,memory);
                    state=next;
                }else for(unsigned i=0;i<type.bits/8;++i)state.xmm[0][i]=static_cast<std::uint8_t>(value>>(8*i));
            }
            arg.return_to(state,value,!type.floating && type.bits==64);
            return std::nullopt;
        }
    }
    if(msvcp_string_stream::family(symbol) || service.family==msvcp_cvt_links::lookup || service.family==msvcp_string_stream::lookup || service.family==msvcp_string_stream::release)return invoke_msvcp100(state,memory,service);
    if(msvcp90_stream::complex_stream(symbol))return invoke_msvcp100(state,memory,service);
#include "msvcp90_string_handlers.inc"
    if(symbol.starts_with("??8type_info@@") || symbol.starts_with("??9type_info@@") || symbol.starts_with("?before@type_info@@") || symbol.starts_with("?raw_name@type_info@@")){
        const unsigned p=x86_?4U:8U;const bool raw=symbol.starts_with("?raw_name@");
        const WindowsCall method(state,memory,(raw?0U:1U)+(x86_?0U:1U));const auto object=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:method(0);
        std::uint64_t result=object+2*p;
        if(!raw){const auto other=method(x86_?0U:1U);const auto lhs=object==other?std::string{}:read_ansi(memory,object+2*p+1),rhs=object==other?std::string{}:read_ansi(memory,other+2*p+1);result=symbol.starts_with("??8")?lhs==rhs:symbol.starts_with("??9")?lhs!=rhs:lhs<rhs;}
        method.return_to(state,result);return std::nullopt;
    }
#include "msvcp_yarn_handlers.inc"
    if(const auto* mutex=msvcp_mutex::find(symbol)){
        using Action=msvcp_mutex::Action;
        const auto self=x86_ && mutex->member?state.reg(Gpr::Rcx)&UINT32_MAX:arg(0);
        const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        if(mutex->action==Action::Uninitialized){arg.return_to(state,self);return {};}
        const bool in_place=mutex->storage==msvcp_mutex::Storage::InPlace;
        if(mutex->action==Action::Construct){
            if(in_place){
                start_callbacks(state,memory,{{resolve("kernel32.dll","InitializeCriticalSectionEx").value,{self,4000,0}}},Continuation::Return,0);
                return {};
            }
            memory.check(GuestAddress{self},bits/8,Access::Write);
            const auto section=allocate_heap(memory,x86_?24:40);
            if(!section){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
            memory.store(GuestAddress{self},bits,section);
            start_callbacks(state,memory,{{resolve("kernel32.dll","InitializeCriticalSection").value,{section}}},Continuation::Return,mutex->member?self:0);
            return {};
        }
        const auto section=mutex->storage==msvcp_mutex::Storage::Object?memory.load(GuestAddress{self},bits):self;
        if(mutex->action==Action::Destroy){
            const auto after=in_place?Continuation::Return:Continuation::ReturnZeroFreeHeap;
            start_callbacks(state,memory,{{resolve("kernel32.dll","DeleteCriticalSection").value,{section}}},after,in_place?0:section);
        }else{
            const auto api=mutex->action==Action::Lock?"EnterCriticalSection":"LeaveCriticalSection";
            start_callbacks(state,memory,{{resolve("kernel32.dll",api).value,{section}}},Continuation::Return,0);
        }
        return {};
    }
    if(service.family=="internal-msvcp-manip"){
        const WindowsCall call(state,memory,service);
        for(const auto& profile:msvcp_streamsize_manip::formats){
            for(unsigned i=0;i<profile.flag_make.size();++i)if(symbol==profile.flag_make[i]){
                const msvcp_ios::Layout layout{x86_?4U:8U,profile.version};
                const GuestAddress at{call(0)+layout.flags()};
                const auto flags=msvcp_ios::apply_flags(layout,static_cast<msvcp_ios::FlagManip>(i),
                    static_cast<unsigned>(memory.load(at,32)),static_cast<unsigned>(call(1)));
                memory.store(at,32,flags);call.return_to(state,0);return std::nullopt;
            }
        }
        for(const auto& f:msvcp_streamsize_manip::formats)for(unsigned i=0;i<2;++i){
            if(symbol!=(x86_?f.apply32:f.apply64)[i])continue;
            const msvcp_ios::Layout layout{x86_?4U:8U,f.version};
            const msvcp_streambuf::HostMemory host{memory,static_cast<std::uint8_t>(x86_?32:64)};
            (void)msvcp_ios::format(host,call(0),layout,i?msvcp_ios::Accessor::ExchangePrecision:msvcp_ios::Accessor::ExchangeWidth,call(1));
            call.return_to(state,0);return std::nullopt;
        }
    }
    if(const auto version=msvcp_detail::stream_version(service.family);version && msvcp_streamsize_manip::matches(symbol)){
        const WindowsCall call(state,memory,service);const auto& f=msvcp_streamsize_manip::format(version);
        const auto flag=msvcp_streamsize_manip::flag_index(symbol);
        const bool flags=flag<msvcp_streamsize_manip::flag_names.size();
        const unsigned pointer_bytes=x86_?4U:8U;
        const unsigned width=flags?4U:msvcp_ios::Layout{pointer_bytes,version}.count_bytes();
        const unsigned value_offset=std::max(pointer_bytes,width);
        const auto output=call(0);memory.check(GuestAddress{output},value_offset+width,Access::Write);
        const auto callback=flags?f.flag_make[flag]:(x86_?f.apply32:f.apply64)[msvcp_streamsize_manip::operation(symbol)];
        memory.store(GuestAddress{output},x86_?32:64,host_service_stub("internal-msvcp-manip",callback).value);
        memory.store(GuestAddress{output+value_offset},static_cast<std::uint8_t>(8*width),call(1));
        call.return_to(state,output);return std::nullopt;
    }
    if(msvcp_container::provider(service.family))if(const auto* entry=msvcp_container::member(symbol,x86_)){
        using msvcp_container::Op;
        const WindowsCall method(state,memory,service);
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:method(0);
        const unsigned p=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(8*p);
        const auto load=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
        const auto store=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},bits,value);};
        std::uint64_t result=0;
        switch(entry->op){
        case Op::Init:case Op::Copy:store(self,0);result=self;break;
        case Op::Assign:case Op::EmptyAssign:result=self;break;
        case Op::EmptyOrphan:case Op::EmptySwap:break;
        case Op::First:if(const auto proxy=load(self))result=proxy+p;break;
        case Op::Destroy:case Op::Orphan:
            if(const auto proxy=load(self)){
                for(auto iterator=load(proxy+p),remaining=std::uint64_t{GuestMemory::maximum_capacity}/(2*p);iterator;){
                    if(!remaining--)throw HostCallFault("迭代器鏈結含有循環");
                    const auto next=load(iterator+p);
                    store(iterator,0);iterator=next;
                }
                store(proxy+p,0);
            }
            break;
        case Op::Swap:{
            const auto other=method(x86_?0U:1U),left=load(self),right=load(other);
            store(self,right);store(other,left);
            if(left)store(left,other);
            if(right)store(right,self);
            break;
        }}
        method.return_to(state,result);return std::nullopt;
    }
#include "msvcp100_streambuf_handlers.inc"
    if((service.family=="msvcp110.dll" || service.family=="msvcp120.dll") &&
       msvcp_locale_ids::locale_query(symbol))return invoke_msvcp100(state,memory,service);
    if(service.family=="msvcp120.dll")if(const auto implementation=msvcp120_stream_implementation(symbol);!implementation.empty()){
        auto mapped=service;mapped.symbol=implementation;return invoke_msvcp100(state,memory,mapped);
    }
    if(service.family=="internal-msvcp100" || service.family=="internal-msvcp140" || service.family=="internal-msvcp120" || service.family=="internal-msvcp90" ||
       (service.family=="msvcp90.dll" && msvcp90_stream::family(symbol)) ||
       (service.family=="msvcp100.dll" && symbol!="?uncaught_exception@std@@YA_NXZ") ||
       (service.family=="msvcp140.dll" && (symbol.find("basic_streambuf@")!=symbol.npos || symbol.find("basic_ios@")!=symbol.npos ||
        symbol.find("basic_istream@")!=symbol.npos || symbol.find("basic_ostream@")!=symbol.npos || symbol.find("basic_iostream@")!=symbol.npos ||
        symbol.find("codecvt")!=symbol.npos || symbol.find("ctype@")!=symbol.npos || symbol.find("_Locinfo@")!=symbol.npos ||
        symbol.find("num_put@")!=symbol.npos || symbol.find("num_get@")!=symbol.npos || symbol.find("numpunct@")!=symbol.npos ||
        symbol.find("@threads@stdext@@")!=symbol.npos || symbol.find("ctype_base@")!=symbol.npos || symbol.find("_Timevec@")!=symbol.npos || symbol.find("_Winit@")!=symbol.npos || symbol.find("_UShinit@")!=symbol.npos ||
        symbol.starts_with("?setbase@") || symbol.starts_with("?setiosflags@") || symbol.starts_with("?resetiosflags@") || symbol=="?set_new_handler@std@@YAP6AXXZP6AXXZ@Z" || symbol.find("numpunct_byname@")!=symbol.npos ||
        symbol.find("@locale@std@@")!=symbol.npos || symbol.starts_with("?__ExceptionPtr") || symbol.starts_with("?setw@") || symbol.starts_with("?setprecision@") || symbol.starts_with("?_Throw_C_error@") ||
        symbol.find("ios_base@std@@")!=symbol.npos || symbol.find("time_put@")!=symbol.npos || symbol.find("time_get@")!=symbol.npos ||
        symbol.find("_Init_locks@std@@")!=symbol.npos)))return invoke_msvcp100(state,memory,service);
    if(symbol=="__processing_throw"){
        // vcruntime 每執行緒的 _ProcessingThrow；FH4 在派送 catch 期間增減。
        const auto cells=msvc_exception_cells(state,memory,true);arg.return_to(state,cells+(x86_?8:16));return std::nullopt;
    }
    if(symbol=="__AdjustPointer"){
        // PMD {mdisp,pdisp,vdisp}：先依 vbtable 調整虛擬基底，再加上成員位移。
        const auto object=arg(0),pmd=arg(1);const auto value=[&](unsigned i){return static_cast<std::int64_t>(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{pmd+i*4},32))));};
        auto result=object+static_cast<std::uint64_t>(value(0));
        if(value(1)>=0){const auto table=memory.load(GuestAddress{object+static_cast<std::uint64_t>(value(1))},x86_?32:64);
            result+=static_cast<std::uint64_t>(static_cast<std::int64_t>(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{table+static_cast<std::uint64_t>(value(2))},32))))+value(1));}
        if(x86_)result&=0xffffffffU;arg.return_to(state,result);return std::nullopt;
    }
    if(symbol=="_SetWinRTOutOfMemoryExceptionCallback"){
        const auto* provider=crt_search::frame_owner(service.family);
        runtime_.winrt_oom_callbacks[!provider || provider->bank!=4]=arg(0);
        arg.return_to(state,0);return {};
    }
    if(symbol=="__GetPlatformExceptionInfo"){
        // 目前處理中的 C++ 例外若為 WinRT 例外，回傳 WINRTEXCEPTIONINFO；std::bad_alloc 另以輸出旗標標示。
        const unsigned unit=x86_?4:8;const auto bits=static_cast<std::uint8_t>(unit*8);
        if(arg(0))memory.store(GuestAddress{arg(0)},32,0);
        const auto active=std::find_if(exceptions_.stack.rbegin(),exceptions_.stack.rend(),[](const ExceptionDispatch& item){return item.msvc.catching;});
        std::uint64_t result=0;
        if(active!=exceptions_.stack.rend() && active->code==cpp_code && active->record){
            const auto record=active->record;const auto info=record+(x86_?20U:32U);const auto count=memory.load(GuestAddress{record+(x86_?16U:24U)},32);
            const auto magic=memory.load(GuestAddress{info},bits)&0xffffffffU;
            if(count>=3 && (magic==0x19930520U || magic==0x19930521U || magic==0x19930522U || magic==0x01994000U)){
                const auto object=memory.load(GuestAddress{info+unit},bits),throw_info=memory.load(GuestAddress{info+2*unit},bits);
                const auto image=!x86_ && count>=4?memory.load(GuestAddress{info+3*unit},bits):0;
                const auto address=[&](std::uint64_t at){const auto raw=memory.load(GuestAddress{at},32);return x86_?raw:(raw?image+raw:0);};
                if(throw_info){
                    const auto attributes=memory.load(GuestAddress{throw_info},32);
                    if(attributes&winrt_throw_flag)result=memory.load(GuestAddress{winrt_info_slot(memory,object,x86_)},bits);
                    else if(const auto types=address(throw_info+12)){
                        const auto entries=memory.load(GuestAddress{types},32);constexpr std::string_view bad_alloc=".?AVbad_alloc@std@@";
                        for(std::uint64_t i=0;i<std::min<std::uint64_t>(entries,64);++i){
                            const auto catchable=address(types+4+i*4);if(!catchable)continue;const auto descriptor=address(catchable+4);if(!descriptor)continue;
                            if(read_ansi(memory,descriptor+2*unit,256)==bad_alloc){if(arg(0))memory.store(GuestAddress{arg(0)},32,1);break;}
                        }
                    }
                }
            }
        }
        arg.return_to(state,result);return std::nullopt;
    }
    if(symbol=="__current_exception" || symbol=="__current_exception_context"){
        const auto cells=msvc_exception_cells(state,memory,true);
        arg.return_to(state,cells+(symbol=="__current_exception_context"?(x86_?4:8):0));return std::nullopt;
    }
    if(symbol=="__telemetry_main_invoke_trigger" || symbol=="__telemetry_main_return_trigger"){
        // VS2015 Update 3 已移除 CRT 啟動／DllMain 的 ETW eventing。
        // 現行 Microsoft DLL 保留的 void cdecl 入口只有 RET 0；保留暫存器、LastError 與客體資料。
        arg.return_to(state,state.reg(Gpr::Rax));return std::nullopt;
    }
    if(symbol=="__uncaught_exception" || symbol=="?uncaught_exception@std@@YA_NXZ" || symbol=="__uncaught_exceptions" || symbol=="?uncaught_exceptions@std@@YAHXZ"){
        // 使用既有執行緒／fiber 例外堆疊；catch 離開後的物件解構不再算未捕捉。
        if(service.family=="msvcp60.dll"){
            arg.return_to(state,state.reg(Gpr::Rax)&~std::uint64_t{0xff});return std::nullopt;
        }
        const auto count=msvc_uncaught_count();
        arg.return_to(state,symbol=="__uncaught_exceptions" || symbol=="?uncaught_exceptions@std@@YAHXZ"?static_cast<std::uint64_t>(count):static_cast<std::uint64_t>(count!=0));return std::nullopt;
    }
    if(crt_search::local_unwind_symbol(symbol))return invoke_eh4(state,memory,service);
    if(symbol=="_abnormal_termination"){
        bool abnormal=!exceptions_.stack.empty() && exceptions_.stack.back().stage==ExceptionStage::Unwind;
        for(auto i=runtime_.callbacks.size();i-->0;)if(runtime_.callbacks[i].continuation==Continuation::Eh4Operation){
            const auto op=runtime_.eh4_operations.find(runtime_.callbacks[i].value);
            if(op!=runtime_.eh4_operations.end() && op->second.phase==Eh4Operation::Phase::Finally){abnormal=true;break;}
        }
        if(!abnormal && x86_){
            const auto head=dword(memory,state.fs_base);
            const auto base=crt_search::image_address(true);
            if(head!=UINT32_MAX && dword(memory,head+4)==base+runtime_.builtin_images.at(base).export_names.at("frameSehCollision")){
                // 客體 SehWalk 的第三格是 registration，最後一格是該次 finally 已發布的父層。
                const auto registration=dword(memory,head+8);
                abnormal=dword(memory,head+32)==dword(memory,registration+12);
            }
        }
        arg.return_to(state,abnormal);return std::nullopt;
    }
    if(symbol=="_amsg_exit" || symbol=="_set_error_mode" || symbol=="_assert" || symbol=="_wassert")return invoke_crt_error(state,memory,service);
    if(symbol=="_seh_filter_dll") {
        // DLL 啟動 filter 只委派 Microsoft C++ 例外；不將 access violation 等轉成 CRT signal。
        if(static_cast<std::uint32_t>(arg(0))!=cpp_code){arg.return_to(state,0);return std::nullopt;}
        return invoke_msvc(state,memory,WindowsServiceDescriptor{"crt","_XcptFilter",2});
    }
    if(symbol=="__unDName" || symbol=="__unDNameEx" || symbol=="__clean_type_info_names_internal" || symbol.starts_with("__std_type_info_"))return invoke_demangle(state,memory,service);
    if(symbol=="_set_se_translator" || symbol==crt_search::se_translator_integer(x86_)){
        const bool integer=symbol!="_set_se_translator";
        if(integer && static_cast<std::uint32_t>(arg(0))!=0){arg.return_to(state,0);return std::nullopt;}
        const auto teb=threads_.items.at(threads_.current).teb;
        const auto* provider=crt_search::frame_owner(service.family);
        const unsigned bank=provider && provider->bank<5?provider->bank:CRT_FRAME_UCRT_BANK;
        const GuestAddress slot{teb+(x86_?CRT_SE_TRANSLATOR32:CRT_SE_TRANSLATOR64)+bank*(x86_?4U:8U)};
        const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        const auto previous=memory.load(slot,bits);
        memory.store(slot,bits,integer?0:arg(0));
        arg.return_to(state,previous);return std::nullopt;
    }
    if(symbol=="?set_new_handler@@YAP6AXXZP6AXXZ@Z"){
        // 舊版 set_new_handler(void(*)())：不能經此登錄處理常式，只移除目前的 _set_new_handler 處理常式並回傳 NULL。
        runtime_.new_handler=0;arg.return_to(state,0);return std::nullopt;
    }
    if(symbol=="_set_purecall_handler" || symbol=="_get_purecall_handler"){
        const auto previous=runtime_.purecall_handler;
        if(symbol=="_set_purecall_handler")runtime_.purecall_handler=arg(0);
        arg.return_to(state,previous);return std::nullopt;
    }
    if(symbol=="_purecall" && runtime_.purecall_handler){
        start_callbacks(state,memory,{{runtime_.purecall_handler,{}}},Continuation::Exit,3);return std::nullopt;
    }
    if(symbol=="_purecall")return 3;
    if(symbol=="_XcptFilter" || symbol=="_seh_filter_exe"){
        // 未安裝對應 CRT signal handler 時，保留 Windows SEH 的繼續搜尋契約。
        const auto code=static_cast<std::uint32_t>(arg(0));const auto signal=code==0xc0000005U?11U:(code==0xc000001dU || code==0xc0000096U)?4U:(code>=0xc000008dU && code<=0xc0000095U)?8U:0U;
        const auto found=runtime_.signals.find(signal);const auto handler=found==runtime_.signals.end()?0:found->second;
        if(!signal || !handler){arg.return_to(state,0);return std::nullopt;}
        if(handler==1){arg.return_to(state,UINT32_MAX);return std::nullopt;}
        runtime_.signals[signal]=0;start_callbacks(state,memory,{{handler,{signal,0}}},Continuation::Return,UINT32_MAX);return std::nullopt;
    }
    if(symbol=="_CxxThrowException"){
        if(!arg(0) && !arg(1))return rethrow_msvc_exception(state,memory,service);
        const auto object=arg(0),declared=arg(1);
        const auto raise=[this,object,service](GuestState& cpu,GuestMemory& guest,std::uint64_t info){
            const auto* image=module_image(info,true);
            if(!image || !object)throw HostCallFault("MSVC ThrowInfo 沒有所屬客體映像");
            (void)rva(guest,*image,info-image->base,16);
            const std::array<std::uint64_t,4> parameters{0x19930520U,object,info,image->base};
            WindowsCall(cpu,guest,service).return_to(cpu,0);
            begin_exception(cpu,guest,cpp_code,1,std::span(parameters).first(x86_?3U:4U));
        };
        if(declared && (dword(memory,declared)&winrt_throw_flag)){
            return nested_continuation(state,memory,"WinRT C++ throw",
                [this,object,raise](GuestState& cpu,GuestMemory& guest)->service_callback::Task<std::optional<std::uint32_t>>{
                    const unsigned unit=x86_?4:8;
                    const auto bits=static_cast<std::uint8_t>(8*unit);
                    const auto slot=winrt_info_slot(guest,object,x86_);
                    const auto info=guest.load(GuestAddress{slot},bits);
                    const auto dynamic_type=guest.load(GuestAddress{info+6*unit},bits);
                    const auto prepare=guest.load(GuestAddress{info+8*unit},bits);
                    (void)co_await service_callback::call(prepare,{slot});
                    raise(cpu,guest,dynamic_type);
                    co_return std::nullopt;
                });
        }
        raise(state,memory,declared);return std::nullopt;
    }
    if(symbol!="__CxxFrameHandler" && symbol!="__CxxFrameHandler3" && symbol!="__CxxFrameHandler4")throw HostCallFault("未實作的 MSVC 執行階段服務");
    if(exceptions_.stack.empty())throw HostCallFault("MSVC personality 缺少例外派送狀態");
    auto& dispatch=exceptions_.stack.back();if(arg(0)!=dispatch.record || arg(3)!=dispatch.dispatcher)throw HostCallFault("MSVC personality DispatcherContext 不符");
    const auto* personality=crt_search::frame_owner(service.family);
    const unsigned bank=personality?personality->bank:CRT_FRAME_UCRT_BANK;
    std::uint64_t image_cell{};
    const RuntimeImage* image{};FunctionInfo info;std::uint64_t frame{},parent{},help{};
    std::int32_t level=-1,cleanup_limit=-1;const TryEntry* in_catch=nullptr;
    if(x86_){
        if(symbol=="__CxxFrameHandler4")throw HostCallFault("FH4 不使用 Win32 registration ABI");
        frame=arg(1);const auto address=state.reg(Gpr::Rax)&UINT32_MAX;image=module_image(address,true);
        if(!image || frame!=dispatch.x86_frame)throw HostCallFault("Win32 MSVC personality 映像或 registration 不符");
        const auto low=dword(memory,state.fs_base+8),high=dword(memory,state.fs_base+4);
        if(frame<low+4ULL || frame>high || high-frame<16)throw HostCallFault("Win32 MSVC registration 超出堆疊");
        memory.check(GuestAddress{frame-4},20,Access::Read);memory.check(GuestAddress{frame+8},4,Access::Write);
        info=function_info(memory,*image,address,true);parent=frame+12;level=signed32(dword(memory,frame+8));
    }else{
        image=unwind_image(memory,memory.load(GuestAddress{dispatch.dispatcher},64),memory.load(GuestAddress{dispatch.dispatcher+16},64));if(!image)throw HostCallFault("MSVC personality 映像已不存在");
        image_cell=publish_image_bases(memory,msvc_exception_cells(state,memory,true),bank,
            memory.load(GuestAddress{dispatch.dispatcher+8},64),memory.load(GuestAddress{dispatch.record+0x38},64));
        const auto pc=memory.load(GuestAddress{dispatch.dispatcher},64);frame=memory.load(GuestAddress{dispatch.dispatcher+24},64);
        const auto data=memory.load(GuestAddress{dispatch.dispatcher+56},64);const auto* function=lookup_function(*image,pc);
        if(!function)throw HostCallFault("MSVC personality 缺少函式 unwind entry");
        info=symbol=="__CxxFrameHandler4"?msvc_eh::function_info4(memory,*image,rva(memory,*image,dword(memory,data),1),function->begin):function_info(memory,*image,rva(memory,*image,dword(memory,data),32));
        level=ip_state(info,*image,pc);parent=frame;
        if(info.catch_funclet)parent=memory.load(GuestAddress{add_offset(frame,info.parent_offset)},64);
        if(!info.compressed)for(const auto& block:info.tries)if(level>block.high && level<=block.catch_high){
            for(const auto& caught:block.handlers)if(caught.handler==image->base+function->begin){parent=memory.load(GuestAddress{add_offset(frame,caught.parent_offset)},64);cleanup_limit=block.high;in_catch=&block;}
        }
        help=info.compressed?0:add_offset(parent,info.help);if(help)memory.check(GuestAddress{help},8,Access::Write);
    }
    if(dispatch.msvc.rethrow_state!=-2 && dispatch.msvc.parent==parent && dispatch.msvc.function_info==info.address){level=dispatch.msvc.rethrow_state;dispatch.msvc.rethrow_state=-2;}
    const auto record=msvc_detail::exception_record(memory,dispatch.record,x86_);
    const bool cpp=record.cpp() && record.parameters.size()==(x86_?3U:4U);
    if((info.flags&1U) && !cpp && dispatch.code!=0x80000026U){arg.return_to(state,1);return std::nullopt;}
    if(x86_ && dispatch.stage==ExceptionStage::Unwind){
        const bool target=dispatch.msvc.active && frame==dispatch.x86_target;
        const auto limit=target?dispatch.msvc.target_state:-1;
        auto current=level;std::vector<GuestCallback> callbacks;
        while(current>limit){
            if(current<0 || static_cast<std::size_t>(current)>=info.unwind.size())throw HostCallFault("Win32 MSVC unwind state 不合法");
            const auto& item=info.unwind[static_cast<std::size_t>(current)];
            if(item.action){GuestCallback action{item.action,{}};
                if(bank<=CRT_FRAME_UCRT_BANK){
                    const auto base=crt_search::image_address(true);
                    action.target=base+runtime_.builtin_images.at(base).export_names.at("frame"+std::to_string(bank)+"NlgCall");
                    action.arguments={item.action,parent,0x103};
                }
                action.exception_policy=GuestExceptionPolicy::NoexceptCpp;
                action.writebacks.push_back({frame+8,UINT32_MAX,static_cast<std::uint32_t>(item.next)});callbacks.push_back(std::move(action));}
            for(auto outer=exceptions_.stack.rbegin()+1;outer!=exceptions_.stack.rend();++outer){
                auto& old=outer->msvc;
                if(!old.catching || old.registration!=frame || current<old.catch_state || item.next>=old.catch_state)continue;
                // 離開 catch 先清理其區域物件，再釋放被捕捉的例外；重拋沿用同一物件。
                old.catching=false;memory.store(GuestAddress{frame-4},32,old.saved_stack);
                if(target)dispatch.msvc.saved_stack=old.saved_stack;
                const auto object=dword(memory,outer->record+24);
                if(!cpp || object!=record.parameters[1]){
                    if(auto destroy=msvc_catch_cleanup(memory,true,outer->record,object,old.destructor)){
                        destroy->writebacks.push_back({frame+8,UINT32_MAX,static_cast<std::uint32_t>(item.next)});callbacks.push_back(std::move(*destroy));
                    }
                }
            }
            current=item.next;
        }
        if(current!=limit)throw HostCallFault("Win32 MSVC unwind 找不到目標 state");
        if(target)dispatch.msvc.local_unwound=true;
        if(callbacks.empty()){memory.store(GuestAddress{frame+8},32,static_cast<std::uint32_t>(current));arg.return_to(state,1);return std::nullopt;}
        const auto saved_ebp=state.reg(Gpr::Rbp)&UINT32_MAX;state.reg(Gpr::Rbp)=parent;
        start_callbacks(state,memory,std::move(callbacks),Continuation::MsvcUnwind,
                        (std::uint64_t{static_cast<std::uint32_t>(current)}<<32)|saved_ebp);return std::nullopt;
    }
    if(dispatch.stage==ExceptionStage::Unwind){
        auto current=level;
        const auto target=(dispatch.index-1==dispatch.target_frame)?(dispatch.msvc.active?dispatch.msvc.target_state:level):cleanup_limit;
        std::vector<GuestCallback> callbacks;
        for(auto outer=exceptions_.stack.rbegin()+1;outer!=exceptions_.stack.rend();++outer){
            auto& abandoned=outer->msvc;if(!abandoned.catching || abandoned.parent!=parent || abandoned.function_info!=info.address)continue;
            const auto& catch_parent=outer->frames.at(outer->target_frame);
            if(catch_parent.unwind.establisher!=frame || catch_parent.unwind.function_entry!=memory.load(GuestAddress{dispatch.dispatcher+16},64))continue;
            // FH4 沒有 frame 上的 UnwindHelp；進 catch 前已展開至 tryLow。
            current=abandoned.compressed?abandoned.target_state:abandoned.catch_state;abandoned.catching=false;
            const auto old_object=memory.load(GuestAddress{outer->record+40},64),new_object=cpp?memory.load(GuestAddress{dispatch.record+40},64):0;
            if(old_object!=new_object){
                if(auto destroy=msvc_catch_cleanup(memory,false,outer->record,old_object,abandoned.destructor))callbacks.push_back(std::move(*destroy));
            }
        }
        while(current>target){if(current<0 || static_cast<std::size_t>(current)>=info.unwind.size())throw HostCallFault("MSVC unwind current state 不合法");const auto& item=info.unwind[static_cast<std::size_t>(current)];
            if(item.action){
                auto first=item.action;
                if(item.kind==UnwindEntry::Kind::Object || item.kind==UnwindEntry::Kind::ObjectPointer){
                    first=add_offset(parent,item.object);
                    if(item.kind==UnwindEntry::Kind::ObjectPointer)first=memory.load(GuestAddress{first},64);
                }
                if(bank<=CRT_FRAME_UCRT_BANK){
                    const auto base=crt_search::image_address(false);
                    const auto prefix=info.compressed?"frameFh4":"frame"+std::to_string(bank);
                    const auto wrapper=runtime_.builtin_images.at(base).export_names.at(prefix+"NlgCall");
                    callbacks.push_back({base+wrapper,{item.action,parent,0x103,first}});
                }else callbacks.push_back({item.action,{first,parent,0x103}});
            }current=item.next;}
        if(help)memory.store(GuestAddress{help},32,static_cast<std::uint32_t>(current));
        if(!callbacks.empty()){
            // 區域解構可派送巢狀例外或改寫基底。每次返回後恢復這個框架的映像。
            const auto base=memory.load(GuestAddress{image_cell},64);
            for(auto& call:callbacks){
                call.writebacks.push_back({image_cell,UINT32_MAX,static_cast<std::uint32_t>(base)});
                call.writebacks.push_back({image_cell+4,UINT32_MAX,static_cast<std::uint32_t>(base>>32)});
            }
            start_callbacks(state,memory,std::move(callbacks),Continuation::MsvcUnwind,image_cell);
            return std::nullopt;
        }
        arg.return_to(state,1);return std::nullopt;
    }
    if(level<-1 || level>=static_cast<std::int32_t>(info.unwind.size()))throw HostCallFault("MSVC search state 不合法");
    // _set_se_translator：/EHa 函式（FI_EHS 已在上方略過）有 try 區塊時，先以 (例外碼, EXCEPTION_POINTERS*) 呼叫本執行緒的轉譯器。
    // 轉譯器擲出的 C++ 例外是巢狀例外，經處理常式回呼邊界從本框架繼續搜尋（與原 SEH 同一路徑展開）；正常返回時重新進入本處理常式，
    // 改由 catch(...) 處理原例外。longjmp 與 CLR 例外不轉譯；同一框架（含轉譯器內再次發生的 SEH）只轉譯一次。
    if(!cpp && !info.tries.empty() && dispatch.code!=0x80000026U && dispatch.code!=0xe0434f4dU && dispatch.code!=0xe0434352U){
        const auto teb=threads_.items.at(threads_.current).teb;
        const unsigned translator_bank=bank<5?bank:CRT_FRAME_UCRT_BANK;
        const GuestAddress slot{teb+(x86_?CRT_SE_TRANSLATOR32:CRT_SE_TRANSLATOR64)+translator_bank*(x86_?4U:8U)};
        const auto translator=memory.load(slot,x86_?32:64);
        const bool translated=std::any_of(exceptions_.stack.begin(),exceptions_.stack.end(),[&](const ExceptionDispatch& item){return item.se_translated_frame==frame;});
        if(translator && !translated){
            dispatch.se_translated_frame=frame;GuestCallback translate{translator,{dispatch.code,dispatch.pointers}};
            start_callbacks(state,memory,{std::move(translate)},Continuation::MsvcTranslate);return std::nullopt;
        }
    }
    if(help){memory.store(GuestAddress{help},32,static_cast<std::uint32_t>(level));memory.store(GuestAddress{help+4},32,static_cast<std::uint32_t>(level));}
    const auto throw_info=cpp?record.parameters[2]:0;
    const auto* thrown=cpp?module_image(x86_?throw_info:record.parameters[3],true):nullptr;
    if(cpp && (!thrown || throw_info<thrown->base))throw HostCallFault("MSVC 例外物件 metadata 沒有所屬映像");
    std::uint32_t throw_flags=0;std::uint64_t destructor=0,types=0;std::uint32_t type_count=0;
    if(cpp){(void)rva(memory,*thrown,throw_info-thrown->base,16);throw_flags=dword(memory,throw_info);const auto destroy=dword(memory,throw_info+4);destructor=destroy?eh_reference(memory,*thrown,destroy,1,x86_):0;
        if(dword(memory,throw_info+8) || (throw_flags&~(7U|winrt_throw_flag)))throw HostCallFault("尚未提供此 MSVC 延伸 ThrowInfo 格式");
        types=eh_reference(memory,*thrown,dword(memory,throw_info+12),4,x86_);type_count=dword(memory,types);if(!type_count || type_count>4096)throw HostCallFault("MSVC catchable type table 數量不合法");
        (void)rva(memory,*thrown,types-thrown->base+4,static_cast<std::size_t>(type_count)*4);
    }
    for(const auto& block:info.tries){
        if(level<block.low || level>block.high || (in_catch && (block.low<=in_catch->high || block.high>in_catch->catch_high)))continue;
        for(const auto& caught:block.handlers){
            std::uint64_t compatible=0;
            if(caught.type && !type_name(memory,caught.type,x86_).empty()){
                if(!cpp)continue;
                for(std::uint32_t i=0;i<type_count;++i){const auto type=eh_reference(memory,*thrown,dword(memory,types+4+i*4),28,x86_);const auto flags=dword(memory,type);
                    if(crt_catch_oom(bank,caught.flags,flags)){compatible=type;break;}
                    if(!crt_catch_qualifiers(caught.flags,flags,throw_flags,!x86_))continue;
                    if(type_name(memory,eh_reference(memory,*thrown,dword(memory,type+4),x86_?9:17,x86_),x86_)==type_name(memory,caught.type,x86_)){compatible=type;break;}
                }
                if(!compatible)continue;
            }
            MsvcCatch plan;plan.active=true;plan.handler=caught.handler;plan.parent=parent;plan.unwind_help=help;plan.function_info=info.address;
            plan.compressed=info.compressed;plan.continuations=caught.continuations;plan.continuation_count=caught.continuation_count;
            plan.destructor=destructor;plan.target_state=block.low;plan.catch_state=block.high+1;
            if(x86_){
                plan.registration=static_cast<std::uint32_t>(frame);plan.saved_stack=dword(memory,frame-4);plan.catch_high=block.catch_high;
                plan.resume_state=info.unwind.at(static_cast<std::size_t>(block.low)).next;
                plan.callback_depth=dispatch.callback_depth;plan.exception_depth=exceptions_.stack.size()-1;
                for(std::size_t i=0;i<dispatch.callback_depth;++i){const auto& callback=runtime_.callbacks.at(i);
                    bool crossed=frame>=callback.saved.reg(Gpr::Rsp);
                    if(callback.continuation==Continuation::MsvcCatch && callback.exception_depth){
                        const auto& old=exceptions_.stack.at(callback.exception_depth-1).msvc;
                        crossed=frame>old.registration || (frame==old.registration && (block.low<old.catch_state || block.high>old.catch_high));
                    }
                    if(crossed){plan.callback_depth=i;plan.exception_depth=callback.exception_depth-(callback.continuation==Continuation::MsvcCatch?1U:0U);break;}
                }
            }
            if(!x86_)memory.store(GuestAddress{dispatch.pointers+0x10},64,memory.load(GuestAddress{dispatch.dispatcher+8},64));
            memory.store(GuestAddress{dispatch.pointers+0x18},32,1+bank);
            dispatch.msvc=plan;
            if(compatible && caught.object_offset){
                const auto base=crt_search::image_address(x86_);
                const auto entry=runtime_.builtin_images.at(base).export_names.at("frameConstructCatch");
                GuestCallback copy{base+entry,{bank|0x100U,dispatch.record,add_offset(parent,caught.object_offset),
                                               caught.flags,compatible,runtime_.winrt_oom_callbacks[bank!=4]}};
                copy.exception_policy=GuestExceptionPolicy::CaptureAll;
                start_callbacks(state,memory,{std::move(copy)},Continuation::MsvcCopy,bank);
                return {};
            }
            begin_msvc_unwind(state,memory);return std::nullopt;
        }
    }
    if(cpp && (info.flags&4U) && !in_catch)return 3;
    arg.return_to(state,1);return std::nullopt;
}
void WindowsServices::begin_msvc_unwind(GuestState& state,GuestMemory& memory){
    auto& dispatch=exceptions_.stack.back();
    if(!x86_){begin_unwind(state,memory,dispatch.frames.size()-1,dispatch.msvc.handler,0);return;}
    leave_x86_exception_handler(memory,dispatch);
    dispatch.x86_target=dispatch.msvc.registration;dispatch.x86_next=dword(memory,dispatch.original.fs_base);dispatch.x86_steps=0;
    // Win32 walker 預先記錄搜尋邊界；已在邊界內找到 catch 就不執行邊界的逸出處理。
    dispatch.protected_callback_depth=SIZE_MAX;dispatch.user_callback_depth=SIZE_MAX;dispatch.etw_thread=0;
    dispatch.target_context=dispatch.original;dispatch.stage=ExceptionStage::Unwind;dispatch.flags|=2U;
    memory.store(GuestAddress{dispatch.record+4},32,dispatch.flags);
    discard_callbacks(dispatch.callback_depth,state,memory);state=dispatch.original;state.rip=exception_entry_;
}
std::optional<std::uint32_t> WindowsServices::start_msvc_catch(GuestState& state,GuestMemory& memory){
    auto& dispatch=exceptions_.stack.back();auto& plan=dispatch.msvc;
    if(plan.unwind_help){memory.store(GuestAddress{plan.unwind_help},32,static_cast<std::uint32_t>(plan.catch_state));memory.store(GuestAddress{plan.unwind_help+4},32,static_cast<std::uint32_t>(plan.catch_state));}
    plan.catching=true;plan.entered_catch=true;state=dispatch.original;
    const auto cells=msvc_exception_cells(state,memory,!x86_,true);
    const auto bank=dword(memory,dispatch.pointers+0x18)-1;
    GuestCallback catch_call{plan.handler,{}};
    if(x86_){
        memory.store(GuestAddress{plan.registration+8},32,static_cast<std::uint32_t>(plan.catch_state));
        dispatch.flags&=~0x66U;memory.store(GuestAddress{dispatch.record+4},32,dispatch.flags);
        state.reg(Gpr::Rbp)=plan.parent;
    } else {
        publish_image_bases(memory,cells,bank,memory.load(GuestAddress{dispatch.pointers+0x10},64),
                            memory.load(GuestAddress{dispatch.record+0x38},64));
        catch_call.arguments={plan.handler,plan.parent,0x100};
    }
    if(bank<=CRT_FRAME_UCRT_BANK){
        const auto base=crt_search::image_address(x86_);
        const auto prefix=plan.compressed?"frameFh4":"frame"+std::to_string(bank);
        catch_call.target=base+runtime_.builtin_images.at(base).export_names.at(prefix+"NlgCall");
        catch_call.arguments={plan.handler,plan.parent,0x100};
        if(!x86_)catch_call.arguments.push_back(plan.handler);
        if(plan.compressed)catch_call.arguments.insert(catch_call.arguments.end(),plan.continuations.begin(),plan.continuations.end());
    }
    start_callbacks(state,memory,{std::move(catch_call)},Continuation::MsvcCatch);return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::resume_msvc(GuestState& state,GuestMemory& memory,const CallbackFrame& frame,std::uint64_t value){
    if(frame.continuation==Continuation::MsvcUnwind){
        if(x86_){memory.store(GuestAddress{frame.saved.reg(Gpr::Rbp)-4},32,frame.value>>32);state.reg(Gpr::Rbp)=frame.value&UINT32_MAX;}
        else memory.store(GuestAddress{frame.value},64,memory.load(GuestAddress{frame.saved.reg(Gpr::R9)+8},64));
        complete_call(state,memory,1);return std::nullopt;
    }
    if(exceptions_.stack.empty())throw HostCallFault("MSVC callback 缺少例外狀態");
    auto& dispatch=exceptions_.stack.back();auto& plan=dispatch.msvc;
    if(frame.continuation==Continuation::MsvcCopy){begin_msvc_unwind(state,memory);return std::nullopt;}
    // 轉譯器正常返回：state 已回到處理常式入口，重新執行同一個框架處理常式（se_translated_frame 讓它改找 catch(...)）。
    if(frame.continuation==Continuation::MsvcTranslate)return std::nullopt;
    if(frame.continuation==Continuation::MsvcCatch){
        if(plan.compressed && value<=2){if(value>=plan.continuation_count)throw HostCallFault("FH4 catch continuation index 無效");value=plan.continuations[static_cast<std::size_t>(value)];}
        memory.check(GuestAddress{value},1,Access::Execute);plan.continuation=value;plan.catching=false;
        (void)msvc_exception_cells(state,memory,false,true);
        const auto object=memory.load(GuestAddress{dispatch.record+(x86_?24:40)},x86_?32:64);
        const auto retained=std::find_if(exceptions_.stack.begin(),exceptions_.stack.end()-1,[&](const ExceptionDispatch& outer){return outer.msvc.catching && memory.load(GuestAddress{outer.record+(x86_?24:40)},x86_?32:64)==object;});
        if(retained!=exceptions_.stack.end()-1){if(dispatch.msvc_owned_object){retained->msvc_owned_object=dispatch.msvc_owned_object;dispatch.msvc_owned_object=0;}}
        else if(auto destroy=msvc_catch_cleanup(memory,x86_,dispatch.record,object,plan.destructor)){
            start_callbacks(state,memory,{std::move(*destroy)},Continuation::MsvcDestroy);return std::nullopt;}
    }
    if(plan.unwind_help){memory.store(GuestAddress{plan.unwind_help},32,0xfffffffeU);memory.store(GuestAddress{plan.unwind_help+4},32,UINT32_MAX);}
    if(dispatch.msvc_owned_object){(void)free_heap(memory,dispatch.msvc_owned_object,state);dispatch.msvc_owned_object=0;}
    if(x86_){
        const auto low=dword(memory,state.fs_base+8),high=dword(memory,state.fs_base+4);
        if(plan.saved_stack<low || plan.saved_stack>=high)throw HostCallFault("Win32 MSVC SavedESP 超出堆疊");
        memory.store(GuestAddress{plan.registration-4},32,plan.saved_stack);
        memory.store(GuestAddress{plan.registration+8},32,static_cast<std::uint32_t>(plan.resume_state));
        state=dispatch.target_context;state.reg(Gpr::Rsp)=plan.saved_stack;state.reg(Gpr::Rbp)=plan.parent;state.rip=GuestAddress{plan.continuation};
        const auto callbacks=plan.callback_depth,depth=plan.exception_depth;
        for(std::size_t i=depth;i+1<exceptions_.stack.size();++i)if(exceptions_.stack[i].msvc_owned_object)
            (void)free_heap(memory,exceptions_.stack[i].msvc_owned_object,state);
        discard_callbacks(callbacks,state,memory);exceptions_.stack.resize(depth);(void)msvc_exception_cells(state,memory,false,true);return std::nullopt;
    }
    state=dispatch.target_context;state.reg(Gpr::Rsp)=dispatch.frames.at(dispatch.target_frame).unwind.establisher;state.rip=GuestAddress{plan.continuation};
    const auto target=dispatch.frames.at(dispatch.target_frame);discard_callbacks(target.callback_depth,state,memory);exceptions_.stack.resize(target.exception_depth);
    (void)msvc_exception_cells(state,memory,false,true);return std::nullopt;
}
}
