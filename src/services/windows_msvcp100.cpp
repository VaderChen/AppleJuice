#include "msvcp_sync_objects.hpp"
#include "msvcp_launch.hpp"
#include "msvcp_money_field.hpp"
#include "msvcp_money_ids.hpp"
#include "msvcp_messages.hpp"
#include "msvcp_iostream_construction.hpp"
#include "msvcp_fstream_lifetime.hpp"
#include "msvcp10_codecvt.hpp"
#include "msvcp_string_host.hpp"
#include "msvcp_classic_lookup.hpp"
#include "msvcp_classic_locale.hpp"
#include "msvcp_legacy_codecvt_wide.hpp"
#include "msvcp_legacy_codecvt_links.hpp"
#include "msvcp_legacy_codecvt.hpp"
#include "msvcp_legacy_codecvt_range.hpp"
#include "msvcp_legacy_codecvt_memory.hpp"
#include "msvcp_numpunct_lifetime.hpp"
#include "msvcp_numpunct.hpp"
#include "msvcp_locale_vectors.hpp"
#include "msvcp_locale_id_lock.hpp"
#include "msvcp_locinfo_calendar.hpp"
#include "msvcp_locinfo_lifetime.hpp"
#include "msvcp_string_capacity.hpp"
#include "msvcp_time_get_order.hpp"
#include "msvcp_time_get_fields.hpp"
#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "msvcp_lockit_exports.hpp"
#include "crt_float_chars.hpp"
#include "crt_guest_buffer.hpp"
#include "msvcp_stream_abi.hpp"
#include "msvcp_standard_outputs.hpp"
#include "crt_onexit_table.hpp"
#include "crt_output_format_guest.hpp"
#include "msvcp_streambuf_cursor_exports.hpp"
#include "msvcp_streambuf_host.hpp"
#include "msvcp_stringbuf_exports.hpp"
#include "msvcp_ios_words.hpp"
#include "msvcp_standard_init.hpp"
#include "msvcp_ios_base_exports.hpp"
#include "msvcp_ios_locale_exports.hpp"
#include "msvcp_istream_manip.hpp"
#include "msvcp_stream_number.hpp"
#include "msvcp_stream_insert.hpp"
#include "msvcp_stream_lifetime.hpp"
#include "msvcp_fstream_access.hpp"
#include "msvcp_istream_get.hpp"
#include "msvcp_stream_position_exports.hpp"
#include "msvcp_ios_base_layout.hpp"
#include "msvcp_stringstream_vbtables.hpp"
#include "msvcp_fstream_vbtables.hpp"
#include "msvcp_streambuf_io_exports.hpp"
#include "msvcp_numeric.hpp"
#include "msvcp_complex_stream.hpp"
#include "msvcp90_stream_exports.hpp"
#include "msvcp_string_stream_io.hpp"
#include "msvcp90_string_exports.hpp"
#include "x64arm/x87_fp.hpp"
#include "msvcp_rtti_shapes.hpp"
#include "msvcp_time_get.hpp"
#include "msvc_exception_abi.hpp"
#include "windows_locale_data.hpp"
#include "crt_locale_pointers.hpp"
#include "service_callback_task.hpp"
#include "crt_time_format.hpp"
#include "crt_time_storage.hpp"
#include "crt_timezone.hpp"
#include "x64arm/windows_error_support.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <locale.h>
#if defined(__APPLE__)
#include <xlocale.h>
#endif
#include <limits>
#include <set>
#include <unicode/uchar.h>

namespace x64arm {
namespace {
using Layout=msvcp_detail::StreamAbi;
// VC12 的 mbstate_t 是 int：修飾名與 RTTI 型別名稱以 H 取代 VC14 的 _Mbstatet（與 msvcp120 描述表的產生規則相同）。
std::string msvcp120_symbol(std::string symbol){
    for(const auto& [from,to]:std::array<std::pair<std::string_view,std::string_view>,5>{{{"U_Mbstatet@@@","H@"},{"AEAU_Mbstatet@@","AEAH"},{"AAU_Mbstatet@@","AAH"},{"AEBU_Mbstatet@@","AEBH"},{"ABU_Mbstatet@@","ABH"}}})
        for(auto at=symbol.find(from);at!=symbol.npos;at=symbol.find(from,at+to.size()))symbol.replace(at,from.size(),to);
    return symbol;
}
void write_invalid_position(GuestMemory& memory,std::uint64_t output){
    const auto& pos=msvcp_streambuf::invalid_position;
    memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(&pos),sizeof(pos)});
}
struct Operation {
    WindowsServiceDescriptor service;
    std::string kind;
    std::uint64_t object{},buffer{},ios{},output{},limit{},count{},scratch{},final_result{},tie_ios{};
    unsigned phase{},callback{};
    bool modern{};unsigned element{2};
    bool floating{},unsigned_integer{},started{},skip{},locked{},lock_started{},completed{},final_wide{},suffix_done{};
    unsigned failure_bits{},putback_state{};
    msvc_detail::ExceptionRecord exception_record;
    std::vector<std::uint64_t> objects;
    std::size_t caught_exception_base{SIZE_MAX};
    unsigned copy_failures{};
    bool rethrow_exception{};
    std::size_t retire_cursor{SIZE_MAX};
    bool retire_callback_pending{};
    std::set<std::uint64_t> retired_objects;
    std::uint64_t rethrow_owned_object{};
    bool decref_pending{};
    unsigned stream_version{};
    bool stream_assign{},stream_old_owned{},stream_source_owned{};
    bool money_input{};
    std::uint64_t money_temporary{};
    std::uint64_t stream_old{},stream_source{},stream_argument{},stream_table{},stream_swap_other{};
    std::uint64_t locked_buffer{},input_character{},read_capacity{};
    const msvcp_stream_number::Entry* number_member{};
    unsigned number_kind{};
    std::string_view number_dll;
    const msvcp_istream_get::Entry* input{};
    const msvcp_stream_position::Entry* position{};
    const msvcp_istream_manip::Entry* manipulator{};
    const msvcp_ios_locale::Entry* ios_locale{};
    const msvcp_basic_ios::Entry* typed_ios{};
    const msvcp_string_stream::Entry* string_field{};
    const msvcp_stringbuf::Entry* string_constructor{};
    const msvcp_iostream::Entry* constructing_stream{};
    const msvcp_fstream::Entry* file_stream{};
    bool file_buffer_alive{},file_ios_alive{};
    msvcp_ios::CopyFormat copy_format{};
    bool owns_virtual_ios{};
    bool field_lookup_done{},field_widened{};
    msvcp_detail::NumberInput numeric_value;
    msvcp_detail::NumberFormat numeric_format;
    msvcp_detail::NumericPunctuation numeric_punctuation;
    std::uint64_t numeric_punct{},field_cow_data{};
    unsigned field_cow_width=1;
    std::uint64_t numeric_ctype{},numeric_widened{};
    std::u16string numeric_text,numeric_raw;
    std::vector<std::uint64_t> numeric_facets,numeric_allocations;
    std::size_t numeric_held{},numeric_written{};
    bool numeric_failed{},numeric_hold_pending{};
    std::uint64_t locale_source{},locale_pending{},locale_lock_storage{},locale_capacity{};
    bool locale_source_owned{},locale_facet_owned{};
    bool locale_lock_owned{},allocation_failure{};
    std::uint64_t delimiter{'\n'},ios_node{},space_table{};
    bool ios_event_pending{};
    bool keep_delimiter{}; // get(char*／streambuf&, …)：遇到分隔字元即停止且不取出；緩衝區滿不算失敗。
    msvcp_detail::NumberField number_field;
    std::uint64_t time_state{},time_tm{},input_value{}; // time_get／num_get：ios_base::iostate 與 tm／數值輸出位址。
    std::u16string time_seen;int time_look{-2}; // 已取走的字元與前瞻（-2 未知、-1 輸入結束）。
    std::uint64_t time_cache{};bool time_last_ready{}; // 第二個 ABI 字組含 _Got 與 _Val。
    std::optional<msvcp_detail::ComplexField> complex_field;
    bool number_ready{};
};
msvcp_detail::NumberType msvcp_number_type(std::string_view name){
    using Type=msvcp_detail::NumberType;
    if(name.ends_with("_N@Z"))return Type::Boolean;if(name.ends_with("_J@Z"))return Type::Signed64;
    if(name.ends_with("_K@Z"))return Type::Unsigned64;if(name.ends_with("F@Z"))return Type::Signed16;
    if(name.ends_with("G@Z"))return Type::Unsigned16;if(name.ends_with("I@Z") || name.ends_with("K@Z"))return Type::Unsigned32;
    if(name.ends_with("M@Z"))return Type::Floating32;if(name.ends_with("N@Z") || name.ends_with("O@Z"))return Type::Floating64;
    if(name.ends_with("PEBX@Z") || name.ends_with("PBX@Z") || name.ends_with("PEAX@Z") || name.ends_with("PAX@Z"))return Type::Pointer;
    return Type::Signed32;
}
msvcp_detail::NumberFormat msvcp_number_format(const GuestMemory& memory,const Layout& l,std::uint64_t ios,char16_t fill){
    const auto streamsize=[&](unsigned offset)->std::int64_t{
        const auto value=memory.load(GuestAddress{ios+offset},l.stream_bits());
        return l.stream_bits()==32?std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value)):std::bit_cast<std::int64_t>(value);
    };
    return {static_cast<std::uint32_t>(memory.load(GuestAddress{ios+l.flags},32)),streamsize(l.precision),streamsize(l.width),fill};
}
// VC6 將 locale 直接放在 ios_base 中。VC7 至 VC9 透過指標取 locale，
// _Locimp 的名稱則是該版 basic_string<char>。內建 classic 直接沿用預設標點。
msvcp_detail::NumericPunctuation legacy_stream_punctuation(const GuestMemory& memory,const Layout& l,
                                                           std::uint64_t ios,std::uint64_t classic){
    msvcp_detail::NumericPunctuation result;
    const auto bits=static_cast<std::uint8_t>(l.p*8);
    const auto ptr=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto name=l.legacy_locale_name(ios,classic,ptr);
    if(!name)return result;
    const auto label=read_ansi(memory,name,4096);
    if(label.empty() || label=="C" || label=="*")return result;
    if(const auto category=windows_crt_locale(ansi_to_utf16(label))){
        const auto numeric=windows_crt_numeric(*category);
        const auto character=[&](const std::u16string& text)->char16_t{
            if(text.empty())return 0;
            if(l.element==2)return text.front();
            const auto bytes=windows_crt_encode(text,category->codepage);
            return bytes && !bytes->empty()?static_cast<char16_t>(bytes->front()):0;
        };
        result.decimal=character(numeric.decimal);
        result.thousands=character(numeric.thousands);
        result.grouping=numeric.grouping;
    }
    return result;
}
CrtLocaleCategory legacy_ctype_category(const GuestMemory& memory,std::uint64_t label,const CrtLocaleCategory& active){
    if(!label)return {};
    const auto text=ansi_to_utf16(read_ansi(memory,label,4095));
    auto selected=std::u16string_view(text);
    if(selected.starts_with(u"LC_")){
        const auto at=selected.find(u"LC_CTYPE=");
        selected=at==selected.npos?std::u16string_view(u"*"):selected.substr(at+9);
        selected=selected.substr(0,selected.find(u';'));
    }
    return windows_crt_locale(selected).value_or(active);
}
std::u16string format_msvcp_number(const Operation& op,GuestMemory& memory,const Layout& l){
    const auto fill=static_cast<char16_t>(memory.load(GuestAddress{op.ios+l.ios_size+2*l.p},l.character_bits()));
    const auto format=msvcp_number_format(memory,l,op.ios,fill);
    std::u16string result;
    if(op.kind=="ostream_complex"){
        const auto scalar=static_cast<std::uint8_t>(op.numeric_value.type==msvcp_detail::NumberType::Floating32?32:64);
        auto real=op.numeric_value,imag=real;
        real.value=memory.load(GuestAddress{op.output},scalar);
        imag.value=memory.load(GuestAddress{op.output+scalar/8},scalar);
        result=msvcp_detail::format_complex(real,imag,format,op.numeric_punctuation);
    }else result=msvcp_detail::format_number({msvcp_number_type(op.service.symbol),op.count,l.p},format);
    memory.store(GuestAddress{op.ios+l.width},l.stream_bits(),0);return result;
}
// ios_base::_Findarr：同索引沿用節點，否則回收全零節點，再不然配置新節點置於串列前端；配置失敗回傳 0。
template<class Allocate> std::uint64_t msvcp_ios_array(GuestMemory& memory,const Layout& l,std::uint64_t base,std::uint32_t index,Allocate&& allocate){
    const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*l.p)};
    return msvcp_ios::find_word(mem,base,{l.p,l.version},index,allocate);
}
unsigned character_mask(char16_t c){
    unsigned value=0;
    if(u_isupper(c))value|=1;if(u_islower(c))value|=2;if(u_isdigit(c))value|=4;
    if(u_isUWhiteSpace(c))value|=8;if(u_ispunct(c))value|=16;if(u_iscntrl(c))value|=32;
    if(u_isblank(c))value|=64;if(u_isxdigit(c))value|=128;if(u_isalpha(c))value|=0x100;
    return value;
}
}
struct Msvcp100State {
    msvcp_sync::LegacyObjects legacy_sync_objects;
    msvcp_sync::ModeSelection sync_modes;
    std::map<unsigned,std::array<std::uint64_t,12>> stringbuf_tables;
    std::map<unsigned,std::uint64_t> ios_base_tables;
    std::map<unsigned,std::array<std::uint64_t,3>> basic_ios_tables;
    struct StandardStream {unsigned references{};bool permanent{};};
    std::map<unsigned,std::array<std::uint64_t,9>> standard_slots;
    std::map<std::pair<unsigned,std::uint64_t>,StandardStream> standard_streams;
    unsigned add_standard(unsigned version,std::uint64_t object){
        auto& slots=standard_slots[version];
        unsigned i=1;
        while(i+1<slots.size() && slots[i] && slots[i]!=object)++i;
        slots[i]=object;++standard_streams[{version,object}].references;
        return i;
    }
    std::map<unsigned,std::array<std::uint64_t,9>> iostream_tables,fstream_tables;
    std::map<std::string,std::uint64_t,std::less<>> data;
    std::map<std::uint64_t,Operation> operations;
    std::map<std::uint64_t,std::pair<std::uint64_t,std::uint64_t>> ios_objects;
    std::uint64_t global{},codecvt_table{},buffer_table{},ios_table{},next{1};
    std::map<std::uint64_t,std::pair<unsigned,unsigned>> stream_sizes10;
    std::map<unsigned,std::array<std::uint64_t,4>> ctype_tables;
    std::uint64_t ctype60_cell{};

    struct Tables {std::uint64_t buffer{},ushort_buffer{},ios{},codecvt{},codecvt16{},codecvt32{},codecvt_ushort{},ctype{},ctype16{},num_put{},num_put16{},num_get{},num_get16{},numpunct{},numpunct16{},numpunct_byname{};};
    // VC14 與 VC12 各自的常駐物件：虛擬表指向各自的內部家族，locale 物件與標準串流依各自版面建立（索引見 StreamAbi::variant）。
    struct ModernRuntime {
        std::map<std::string,std::uint64_t,std::less<>> data14;
        std::uint64_t codecvt_base14{}; // codecvt_base 的虛擬表（do_always_noconv／do_max_length／do_encoding）。
        std::uint64_t ctype_base14{}; // ctype_base 虛擬表。
        std::array<Tables,2> tables14;
        std::array<std::uint64_t,3> collate_tables{},message_tables{};
        std::array<std::uint64_t,msvcp_money::facet_count> money_tables{};
        std::uint64_t global14{},classic14{},facet_table14{},locimp_table14{},ios_base_table14{},id_count14{},next_id14{8};
        std::uint64_t ctype_masks14{},classic_locale14{},init_count14{},empty_wide14{};
        std::int32_t init_locks14{-1}; // std::_Init_locks::_Init_cnt（初值 -1）
    };
    struct LegacyClassic {std::uint64_t current{},object{},cell{},table{};bool cleanup_registered{},stream_facet_cleanup{};std::vector<std::uint64_t> registered_facets;std::array<std::uint64_t,6> stream_facets{};};
    std::array<LegacyClassic,7> classic{};
    std::map<unsigned,std::array<std::uint64_t,4>> conversion_tables;
    std::map<unsigned,std::array<std::uint64_t,6>> numeric_tables;
    std::map<unsigned,std::array<std::uint64_t,3>> time_tables,put_time_tables,punct_tables;
    std::uint64_t old_facet_table{},codecvt_base10{},codecvt_char10{},classic_locale10{};
    std::array<ModernRuntime,2> runtimes;
    bool shared_ptr_locked{};
    struct InitialStream {GuestAddress address;unsigned bytes;};
    std::map<unsigned,std::array<InitialStream,msvcp_standard_outputs::outputs.size()>> standard_objects;
    std::map<std::uint64_t,unsigned> standard_buffers;
    std::set<std::uint64_t> owned_locale_imps;
    struct CapturedException {std::uint64_t record{},object{},destroy{};bool interface_handle{},constructed{},immortal{};};
    std::map<std::uint64_t,CapturedException> exception_pointers;
    std::uint64_t exception_control_table{},bad_alloc_pointer{},bad_exception_pointer{};
    std::map<unsigned,std::array<std::array<std::uint64_t,16>,3>> stream_tables,file_tables;
    std::uint64_t stream_global11{},classic_locale11{};
    // 客體建構串流時讀取的儲存格：全域語系仍是 classic 才有值。列順序同 msvcp_stream_insert::versions。
    std::array<std::uint64_t,3> stream_classic{},stream_global_cells{};
    void publish_stream_global(GuestMemory& memory,bool x86,unsigned row)const{
        if(!stream_global_cells[row])return;
        const auto current=row?runtimes[row==1].global14:stream_global11;
        memory.store(GuestAddress{stream_global_cells[row]},x86?32:64,current==stream_classic[row]?current:0);
    }
    void publish_stream_globals(GuestMemory& memory,bool x86)const{for(unsigned row=0;row<3;++row)publish_stream_global(memory,x86,row);}
    // use_facet 按 CRT 及字元特化保留第一次建立的標準 facet。
    std::array<std::array<std::uint64_t,6>,5> lazy_money_punct{};
    std::array<std::array<std::uint64_t,3>,4> lazy_ctype{};
    std::array<std::uint64_t,2> buffer_table9{};std::uint64_t buffer_table_narrow{}; // VC9 基底 streambuf（char／寬字元）與 VC10 char streambuf 的虛擬表
    struct FacetLocale {CrtLocaleCategory category;std::vector<std::uint64_t> resources;};
    std::map<std::uint64_t,FacetLocale> facet_locales;
    std::map<std::uint32_t,std::uint64_t> cvt_snapshots;
    std::array<std::uint64_t,3> error_categories{},error_category_names{};
    std::map<std::string,std::uint64_t,std::less<>> generic_error_messages;
};
msvcp_sync::LegacyObjects& msvcp_sync::legacy_objects(Msvcp100State& state){return state.legacy_sync_objects;}
msvcp_sync::ModeSelection& msvcp_sync::modes(Msvcp100State& state){return state.sync_modes;}
// 快照在程序內持續有效。其他執行緒更換全域語系時，先前讀到的指標仍可完成複製。
GuestAddress WindowsServices::msvcp_ctype_id(unsigned version,unsigned kind)const{
    static constexpr const char* names[]{"?id@?$ctype@D@std@@2V0locale@2@A","?id@?$ctype@G@std@@2V0locale@2@A","?id@?$ctype@_W@std@@2V0locale@2@A"};
    if(version<=100)return builtin_constant_address("msvcp"+std::to_string(version)+".dll",names[kind]);
    if(version==110)return builtin_constant_address("msvcp110.dll",names[kind]);
    return GuestAddress{msvcp100_->runtimes[version==120].data14.at(names[kind])};
}
std::array<std::uint64_t,9> WindowsServices::msvcp_insert_facets(unsigned version,unsigned kind)const{
    namespace insert=msvcp_stream_insert;
    static_assert(insert::facet_fields==9);
    const auto dll="msvcp"+std::to_string(version)+".dll";
    const auto& runtime=msvcp100_->runtimes[version!=140];
    const auto& tables=runtime.tables14[kind!=0];
    const auto exported=[&](const std::string& symbol){return builtin_constant_address(dll,symbol).value;};
    const auto id=[&](const std::string& symbol){
        if(const auto cell=exported(symbol))return cell;
        const auto found=version>=120?runtime.data14.find(symbol):runtime.data14.end();
        return found==runtime.data14.end()?std::uint64_t{}:found->second;
    };
    const bool ushort_unit=kind==1;
    return {msvcp_ctype_id(version,kind).value,
            id(insert::number_symbol("?id@",kind,"2V0locale@2@A")),
            id(insert::facet_symbol("?id@","?$numpunct@",kind,"2V0locale@2@A")),
            exported(std::string(msvcp_ctype_lifetime::tables[kind+1])),
            ushort_unit?tables.num_put16:tables.num_put,exported(insert::number_symbol("??_7",kind,"6B@")),
            ushort_unit?tables.numpunct16:tables.numpunct,exported(insert::facet_symbol("??_7","?$numpunct@",kind,"6B@")),
            ushort_unit?std::uint64_t{}:tables.numpunct_byname};
}
// 私有服務的家族名稱不帶版本，版面改由操作記錄的版本決定。
static Layout operation_layout(bool x86,const Operation& op){
    const auto version=op.stream_version;
    return op.kind=="ios_copyfmt" || op.kind=="number_field" || op.kind=="ostream_text"?
        Layout(x86,version>=110,op.element,version<100,version==110 || version==120,version):
        msvcp_detail::abi(x86,op.service,op.modern,op.element);
}
#include "msvcp_ctype_vector_legacy.inc"
// 由 _Getcat 與 use_facet 的首次查找共用。kind 依次代表 char、unsigned short、wchar_t。
std::uint64_t WindowsServices::create_msvcp_ctype(GuestState& state,GuestMemory& memory,unsigned ver,
        unsigned kind,const CrtLocaleCategory& category,unsigned references){
    auto& s=*msvcp100_;
    const Layout l(x86_,ver>=110,kind==0?1U:2U,false,ver==110 || ver==120);
    const auto bits=static_cast<std::uint8_t>(8*l.p);
    const auto put=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},bits,value);};
    const auto dll="msvcp"+std::to_string(ver)+".dll";
    const auto tab=builtin_constant_address(dll,msvcp_ctype_lifetime::tables[kind+1]);
    if(!memory.mapped(tab)){
        std::vector<std::uint64_t> loaded;
        load_module(memory,utf8_to_utf16(dll),0,loaded,{},&state);
    }
    if(ver<=100){
        const auto type=static_cast<msvcp_ctype_lifetime::Kind>(kind+1);
        const auto facet=allocate_heap(memory,msvcp_ctype_lifetime::size(type,l.p,ver));
        if(!facet)throw std::bad_alloc{};
        try{
            put(facet,tab.value);put(facet+l.p,references);
            init_legacy_ctype(state,memory,facet,ver,type,category,false,0,false);
        }catch(...){(void)free_heap(memory,facet,state);throw;}
        return facet;
    }
    const auto size=96U;
    Msvcp100State::FacetLocale metadata{category,{}};
    metadata.resources.reserve(2);
    const auto facet=allocate_heap(memory,size);
    if(!facet)throw std::bad_alloc{};
    try{
        memory.fill(GuestAddress{facet},0,size);
        put(facet,tab.value);
        memory.store(GuestAddress{facet+l.p},l.reference_bits(),references);
        const auto vector=facet+2*l.p;
        const auto table_at=vector+l.p;
        const auto table=allocate_heap(memory,512);
        if(!table)throw std::bad_alloc{};
        metadata.resources.push_back(table);
        const auto& chars=windows_crt_character_table(category);
        for(unsigned c=0;c<256;++c)memory.store(GuestAddress{table+c*2},16,chars.masks[c+1]);
        put(table_at,table);
        memory.store(GuestAddress{table_at+l.p},32,1);
        memory.store(GuestAddress{vector},32,category.codepage);
        memory.write(GuestAddress{facet+6*l.p},msvcp_locale_vectors::conversion(category));
        if(category.codepage){
            const auto bytes=utf16_bytes(category.name);
            const auto text=allocate_heap(memory,bytes.size());
            if(!text)throw std::bad_alloc{};
            metadata.resources.push_back(text);memory.write(GuestAddress{text},bytes);put(vector+3*l.p,text);
        }

        s.facet_locales.emplace(facet,metadata);
        return facet;
    }catch(...){
        for(auto resource:metadata.resources)(void)free_heap(memory,resource,state);
        (void)free_heap(memory,facet,state);throw;
    }
}

std::uint64_t WindowsServices::msvcp_cvt_snapshot(GuestMemory& memory,const CrtLocaleCategory& category){
    if(!category.codepage)return 0;
    auto& address=msvcp100_->cvt_snapshots[category.codepage];
    if(!address)address=runtime_allocate(memory,msvcp_locale_vectors::conversion(category));
    return address;
}
void WindowsServices::initialize_msvcp100(GuestMemory& memory){
    msvcp100_=std::make_shared<Msvcp100State>();auto& s=*msvcp100_;const Layout l(x86_);
    const auto bits=static_cast<std::uint8_t>(l.p*8);
    const auto put=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},bits,value);};
    const auto table=[&](std::initializer_list<const char*> names){
        const auto address=runtime_allocate(memory,{},names.size()*l.p);unsigned i=0;
        for(const auto name:names)put(address+i++*l.p,resolve("internal-msvcp100",std::string(name)+(x86_?"32":"64")).value);
        return address;
    };
    s.codecvt_table=table({"FacetDelete","CodecvtNoconv","CodecvtMaxLength","CodecvtEncoding","CodecvtIn","CodecvtOut","CodecvtUnshift","CodecvtLength"});
    const auto image_base=msvcp_lockit::image_address(x86_);
    const auto& ctype_exports=runtime_.builtin_images.at(image_base).export_names;
    const auto ctype_entry=[&](const std::string& name){return image_base+ctype_exports.at(name);};
    const auto sync_cells=ctype_entry("ios_sync_cells");
    for(std::size_t row=0;row<msvcp_standard_outputs::modules.size();++row){
        const auto dll=msvcp_standard_outputs::modules[row];
        if(msvcp_standard_outputs::streams(dll,x86_).empty())continue;
        const auto cell=builtin_constant_address(dll,msvcp_standard_outputs::sync_flag);
        const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(cell.value);
        memory.initialize_readonly(GuestAddress{sync_cells+row*l.p},std::span(bytes).first(l.p));
    }
    const auto set_classification=[&](std::uint64_t first,bool old){
        put(first,ctype_entry("guest_ctype_do_range"));
        put(first+l.p,ctype_entry("guest_ctype_do_is"));
        put(first+2*l.p,ctype_entry(old?"guest_ctype_do_scan_is_old":"guest_ctype_do_scan_is_modern"));
        put(first+3*l.p,ctype_entry(old?"guest_ctype_do_scan_not_old":"guest_ctype_do_scan_not_modern"));
    };
    const auto set_character_slots=[&](std::uint64_t first,bool wide,bool old){
        const std::string prefix=wide?"guest_ctype_wide_do_":"guest_ctype_byte_do_";
        const std::string suffix=old?"_old":"_modern";
        for(const std::string_view name:{"lower_range","lower","upper_range","upper","widen_range","widen","narrow_range","narrow"}){
            const bool byte_copy=!wide && (name.starts_with("widen") || name.starts_with("narrow"));
            put(first,ctype_entry(prefix+std::string(name)+(byte_copy?"_plain":suffix)));
            first+=l.p;
        }
    };
    // VC10 寬字元沿用原本的無前綴名稱；char 版以 D 前綴另建一份。
    s.buffer_table_narrow=table({"DStreamDelete","DStreamLock","DStreamUnlock","DStreamOverflow","DStreamPbackfail","DStreamShowmany","DStreamUnderflow","DStreamUflow","DStreamXsgetn","DStreamXsputn","DStreamSeekoff","DStreamSeekpos","DStreamSetbuf","DStreamSync","DStreamImbue"});
    s.buffer_table=table({"StreamDelete","StreamLock","StreamUnlock","StreamOverflow","StreamPbackfail","StreamShowmany","StreamUnderflow","StreamUflow","StreamXsgetn","StreamXsputn","StreamSeekoff","StreamSeekpos","StreamSetbuf","StreamSync","StreamImbue"});

    const auto table9=[&](std::initializer_list<std::string_view> names){
        const auto address=runtime_allocate(memory,{},(names.size()+1)*l.p)+l.p;unsigned i=0;
        for(const auto name:names){
            const auto target=name.starts_with('?')?resolve("msvcp90.dll",name):resolve("internal-msvcp90",std::string(name)+(x86_?"32":"64"));
            put(address+i++*l.p,target.value);
        }
        return address;
    };
    // VC9 基底 streambuf 的虛擬表：沒有 _Lock／_Unlock，xsgetn 之後多一格 _Xsgetn_s。
    // char 與寬字元各一份（eof 與字元寬度不同）。
    s.buffer_table9[0]=table9({"DStreamDelete","DStreamOverflow","DStreamPbackfail","DStreamShowmany","DStreamUnderflow","DStreamUflow","DStreamXsgetn","DStreamXsgetnSafe","DStreamXsputn","DStreamSeekoff","DStreamSeekpos","DStreamSetbuf","DStreamSync","DStreamImbue"});
    s.buffer_table9[1]=table9({"WStreamDelete","WStreamOverflow","WStreamPbackfail","WStreamShowmany","WStreamUnderflow","WStreamUflow","WStreamXsgetn","WStreamXsgetnSafe","WStreamXsputn","WStreamSeekoff","WStreamSeekpos","WStreamSetbuf","WStreamSync","WStreamImbue"});
    s.global=runtime_allocate(memory,{},96);put(s.global,table({"FacetDelete"}));put(s.global+l.p,2);
    s.classic_locale10=runtime_allocate(memory,{},l.p);put(s.classic_locale10,s.global);
    const auto facets=runtime_allocate(memory,{},3*l.p);put(s.global+2*l.p,facets);put(s.global+3*l.p,3);
    memory.store(GuestAddress{s.global+4*l.p},32,0x3f);
    // _Locimp 的 _Yarn 名稱位於兩個 DWORD（category／transparent）之後。
    const auto name=runtime_allocate(memory,std::array<std::uint8_t,2>{'C',0});put(s.global+4*l.p+8,name);
    msvc_rtti::Storage rtti(l.p);std::vector<std::pair<std::uint64_t,std::uint32_t>> rtti_tables,readonly_rtti_tables;
    {
        const auto base=msvcp_numeric_lifetime::money_image_address(x86_);
        const auto locators=base+runtime_.builtin_images.at(base).export_names.at("pad_locators");
        const auto locator=rtti.add({{{".?AV_Pad@std@@",0}}});
        for(unsigned i=0;i<2;++i)readonly_rtti_tables.emplace_back(locators+i*l.p,locator);
    }
    const auto modern_table=[&](unsigned variant,char element,std::initializer_list<const char*> names,msvc_rtti::Shape shape=msvc_rtti::Shape{}){
        const auto storage=runtime_allocate(memory,{},(names.size()+1)*l.p),address=storage+l.p;unsigned i=0;
        for(const auto name:names)put(address+i++*l.p,resolve(msvcp_detail::modern_internal(variant),std::string(1,element)+name+(x86_?"32":"64")).value);
        if(!shape.bases.empty()){
            if(variant)for(auto& base:shape.bases)base.name=msvcp120_symbol(base.name);
            const auto symbol="??_7"+shape.bases.front().name.substr(4)+"6B@";
            rtti_tables.emplace_back(storage,rtti.add(shape));
            s.runtimes[variant].data14.emplace(symbol,address);
            const auto version=variant?120U:140U;
            if(std::ranges::any_of(msvcp_facet_tables::modern_locale_tables,[&](const auto& entry){return entry.symbol(version)==symbol;}))
                return builtin_constant_address(msvcp_detail::modern_dll(variant),symbol).value;
        }
        return address;
    };
    const auto initialize_modern=[&](unsigned variant){auto& m=s.runtimes[variant];
    for(unsigned element=0;element<2;++element){auto& t=m.tables14[element];const auto prefix=element?'W':'D';
        const auto stream_shape=[&](std::string_view kind){return msvcp_detail::stream_shape(kind,element!=0,l.p);};const std::string character=element?"_W":"D";
        const std::initializer_list<const char*> buffer_methods={"StreamDelete","StreamLock","StreamUnlock","StreamOverflow","StreamPbackfail","StreamShowmany","StreamUnderflow","StreamUflow","StreamXsgetn","StreamXsputn","StreamSeekoff","StreamSeekpos","StreamSetbuf","StreamSync","StreamImbue"};
        t.buffer=modern_table(variant,prefix,buffer_methods,stream_shape("streambuf"));
        if(element)t.ushort_buffer=modern_table(variant,prefix,buffer_methods,
            msvcp_detail::typed_stream_shape("streambuf","G",l.p,variant?120:140));
        t.ios=modern_table(variant,prefix,{"IosDelete"},stream_shape("ios"));
        t.codecvt=modern_table(variant,prefix,{"FacetDelete","FacetIncref","FacetDecref","CodecvtNoconv","CodecvtMaxLength","CodecvtEncoding","CodecvtIn","CodecvtOut","CodecvtUnshift","CodecvtLength"},
            msvcp_detail::facet_shape(element?".?AV?$codecvt@_WDU_Mbstatet@@@std@@":".?AV?$codecvt@DDU_Mbstatet@@@std@@",l.p,".?AVcodecvt_base@std@@"));
        if(element){
            // unsigned short 版與 wchar_t 共用碼頁轉換（自己的 RTTI）；char16_t／char32_t 為 UTF-8 轉換。
            t.codecvt_ushort=modern_table(variant,prefix,{"FacetDelete","FacetIncref","FacetDecref","CodecvtNoconv","CodecvtMaxLength","CodecvtEncoding","CodecvtIn","CodecvtOut","CodecvtUnshift","CodecvtLength"},
                msvcp_detail::facet_shape(".?AV?$codecvt@GDU_Mbstatet@@@std@@",l.p,".?AVcodecvt_base@std@@"));
            t.codecvt16=modern_table(variant,prefix,{"FacetDelete","FacetIncref","FacetDecref","Codecvt16Noconv","Codecvt16MaxLength","Codecvt16Encoding","Codecvt16In","Codecvt16Out","Codecvt16Unshift","Codecvt16Length"},
                msvcp_detail::facet_shape(".?AV?$codecvt@_SDU_Mbstatet@@@std@@",l.p,".?AVcodecvt_base@std@@"));
            t.codecvt32=modern_table(variant,prefix,{"FacetDelete","FacetIncref","FacetDecref","Codecvt32Noconv","Codecvt32MaxLength","Codecvt32Encoding","Codecvt32In","Codecvt32Out","Codecvt32Unshift","Codecvt32Length"},
                msvcp_detail::facet_shape(".?AV?$codecvt@_UDU_Mbstatet@@@std@@",l.p,".?AVcodecvt_base@std@@"));
        }
        const auto ctype_shape=msvcp_detail::facet_shape(".?AV?$ctype@"+character+"@std@@",l.p,".?AUctype_base@std@@");
        if(element){
            const std::initializer_list<const char*> wide_ctype{"FacetDelete","FacetIncref","FacetDecref","CtypeIsRange","CtypeIs","CtypeScanIs","CtypeScanNot","CtypeLowerRange","CtypeLower","CtypeUpperRange","CtypeUpper","CtypeWidenRange","CtypeWiden","CtypeNarrowRange","CtypeNarrow"};
            t.ctype=modern_table(variant,prefix,wide_ctype,ctype_shape);
            // unsigned short 版與 wchar_t 共用分類實作，另有自己的 vtable 與 RTTI。
            t.ctype16=modern_table(variant,prefix,wide_ctype,msvcp_detail::facet_shape(".?AV?$ctype@G@std@@",l.p,".?AUctype_base@std@@"));
            set_classification(t.ctype+3*l.p,false);
            set_classification(t.ctype16+3*l.p,false);
            set_character_slots(t.ctype16+7*l.p,true,false);
        }
        else t.ctype=modern_table(variant,prefix,{"FacetDelete","FacetIncref","FacetDecref","CtypeLowerRange","CtypeLower","CtypeUpperRange","CtypeUpper","CtypeWidenRange","CtypeWiden","CtypeNarrowRange","CtypeNarrow"},ctype_shape);
        set_character_slots(t.ctype+(element?7U:3U)*l.p,element!=0,false);
        const auto num_put_table=[&](const std::string& c){return modern_table(variant,prefix,{"FacetDelete","FacetIncref","FacetDecref","NumPutPointer","NumPutLongDouble","NumPutDouble","NumPutUnsigned64","NumPutSigned64","NumPutUnsigned32","NumPutSigned32","NumPutBoolean"},
            msvcp_detail::facet_shape(".?AV?$num_put@"+c+"V?$ostreambuf_iterator@"+c+"U?$char_traits@"+c+"@std@@@std@@@std@@",l.p));};
        // unsigned short 字元版與 wchar_t 共用實作，另有自己的 vtable 與 RTTI。
        t.num_put=num_put_table(character);if(element)t.num_put16=num_put_table("G");
        // num_get 的 do_get 依 MSVC 多載反向宣告順序：3 void*&、4 long double、5 double、6 float、7 unsigned long long、8 long long、
        // 9 unsigned long、10 long、11 unsigned int、12 unsigned short、13 bool；unsigned short 字元版另有自己的 RTTI。
        const auto num_get_shape=[&](const std::string& c){return msvcp_detail::facet_shape(".?AV?$num_get@"+c+"V?$istreambuf_iterator@"+c+"U?$char_traits@"+c+"@std@@@std@@@std@@",l.p);};
        const auto num_get_table=[&](const std::string& c){return modern_table(variant,prefix,{"FacetDelete","FacetIncref","FacetDecref","NumGetPointer","NumGetLongDouble","NumGetDouble","NumGetFloat",
            "NumGetUnsigned64","NumGetSigned64","NumGetUnsignedLong","NumGetLong","NumGetUnsigned32","NumGetUnsigned16","NumGetBoolean"},num_get_shape(c));};
        t.num_get=num_get_table(character);if(element)t.num_get16=num_get_table("G");
        const auto punct_methods={"FacetDelete","FacetIncref","FacetDecref","NumPunctDecimal","NumPunctThousands","NumPunctGrouping","NumPunctFalseName","NumPunctTrueName"};
        t.numpunct=modern_table(variant,prefix,punct_methods,msvcp_detail::facet_shape(".?AV?$numpunct@"+character+"@std@@",l.p));
        if(element)t.numpunct16=modern_table(variant,prefix,punct_methods,msvcp_detail::facet_shape(".?AV?$numpunct@G@std@@",l.p));
        t.numpunct_byname=modern_table(variant,prefix,{"FacetDelete","FacetIncref","FacetDecref","NumPunctDecimal","NumPunctThousands","NumPunctGrouping","NumPunctFalseName","NumPunctTrueName"},msvcp_detail::facet_shape(".?AV?$numpunct_byname@"+character+"@std@@",l.p,".?AV?$numpunct@"+character+"@std@@"));
    }
    m.facet_table14=modern_table(variant,'W',{"FacetDelete","FacetIncref","FacetDecref"},msvcp_detail::facet_shape(".?AVfacet@locale@std@@",l.p));
    const auto collate_base=msvcp_collate::image_address(x86_);
    const auto& collate_exports=runtime_.builtin_images.at(collate_base).export_names;
    const auto locale_entry=[&](std::string_view method){return collate_base+collate_exports.at(std::string(method));};
    const auto guest_facet_table=[&](msvc_rtti::Shape shape,std::initializer_list<std::uint64_t> methods){
        const auto storage=runtime_allocate(memory,{},(4+methods.size())*l.p),table=storage+l.p;
        rtti_tables.emplace_back(storage,rtti.add(shape));
        memory.move(GuestAddress{table},GuestAddress{m.facet_table14},3*l.p);
        unsigned slot=3;
        for(const auto method:methods)put(table+slot++*l.p,method);
        return table;
    };
    static constexpr const char* collate_kinds[]{"narrow","ushort","wide"};
    for(unsigned kind=0;kind<std::size(collate_kinds);++kind){
        const auto unit=std::string(msvcp_streambuf::unit_codes[kind])+"@std@@";
        m.collate_tables[kind]=guest_facet_table(msvcp_detail::facet_shape(".?AV?$collate@"+unit,l.p),
            {locale_entry(std::string("modern_coll_order_")+collate_kinds[kind]),
             locale_entry(std::string("modern_coll_key_")+collate_kinds[kind]),locale_entry(kind?"coll_hash16":"coll_hash8")});
        m.message_tables[kind]=guest_facet_table(msvcp_detail::facet_shape(".?AV?$messages@"+unit,l.p,".?AUmessages_base@std@@"),
            {locale_entry("modern_msg_open"),locale_entry(kind?"modern_msg_get_wide":"modern_msg_get_narrow"),
             locale_entry("modern_msg_close")});
    }
    m.codecvt_base14=modern_table(variant,'D',{"FacetDelete","FacetIncref","FacetDecref","CodecvtBaseNoconv","CodecvtBaseMaxLength","CodecvtBaseEncoding"},msvcp_detail::facet_shape(".?AVcodecvt_base@std@@",l.p));
    m.ctype_base14=modern_table(variant,'W',{"FacetDelete","FacetIncref","FacetDecref"},msvcp_detail::facet_shape(".?AUctype_base@std@@",l.p));
    m.locimp_table14=modern_table(variant,'W',{"FacetDelete","FacetIncref","FacetDecref"},msvcp_detail::facet_shape(".?AV_Locimp@locale@std@@",l.p));
    // _Facet_base 內聯建構／解構會寫入此 vtable；_Incref／_Decref 在這一層是純虛擬。
    msvc_rtti::Shape facet_base_shape;facet_base_shape.bases.push_back({".?AV_Facet_base@std@@",0});
    const auto facet_base_table=modern_table(variant,'W',{"FacetDelete","FacetIncref","FacetDecref"},std::move(facet_base_shape));
    for(unsigned slot=1;slot<3;++slot)put(facet_base_table+slot*l.p,resolve("crt","_purecall").value);
    m.ios_base_table14=modern_table(variant,'D',{"IosDelete"},msvcp_detail::stream_shape("ios_base",false,l.p));
    m.ctype_masks14=ctype_entry("guest_ctype_classic_masks");
    const Layout modern(x86_,true,1,false,variant!=0);m.global14=runtime_allocate(memory,{},96);m.classic14=m.global14;put(m.global14,m.locimp_table14);memory.store(GuestAddress{m.global14+l.p},32,1);
    constexpr unsigned base_count=msvcp_locale_ids::classic_cell_count;
    constexpr unsigned money_start=base_count+msvcp_messages::ids.size();
    constexpr unsigned classic_count=money_start+msvcp_money::facet_count;
    const auto modern_facets=runtime_allocate(memory,{},classic_count*l.p);
    put(m.global14+2*l.p,modern_facets);put(m.global14+3*l.p,classic_count);
    memory.store(GuestAddress{m.global14+4*l.p},32,0x3f);put(m.global14+4*l.p+8,name);
    // locale::classic 的常駐物件與 MSVC 相同共用 classic _Locimp 的基礎參考，不另外累加。
    m.classic_locale14=runtime_allocate(memory,{},modern.locale_size());put(m.classic_locale14+modern.locale_pointer(),m.classic14);
    m.empty_wide14=runtime_allocate(memory,{},2);
    // 計數就是 DLL 匯出的可寫資料，客體直接讀取與 _Init_cnt_func 看到同一格；初值由模組映像提供。
    m.init_count14=builtin_constant_address(msvcp_detail::modern_dll(variant),msvcp_standard_init::narrow_count).value;
    m.data14.emplace(std::string(msvcp_standard_init::narrow_count),m.init_count14);
    const auto classic_group=runtime_allocate(memory,std::array<std::uint8_t,1>{0});
    const auto fill_classic_facets=[&](std::uint64_t cells,std::string_view dll){
        const auto collate=runtime_allocate(memory,{},4*l.p);
        put(collate,m.collate_tables[0]);memory.store(GuestAddress{collate+l.p},32,1);
        put(cells+3*l.p,collate);
        for(unsigned element=0;element<2;++element){const auto characters=element?2U:1U;const auto& tables=m.tables14[element];
            const auto type=runtime_allocate(memory,{},96);put(type,builtin_constant_address(dll,msvcp_ctype_lifetime::tables[element?3:1]).value);memory.store(GuestAddress{type+l.p},32,1);
            put(type+2*l.p+(x86_?4U:8U),m.ctype_masks14);
            if(element){memory.store(GuestAddress{type+6*l.p+4},32,1);memory.store(GuestAddress{type+6*l.p+8},32,1);}
            s.facet_locales.emplace(type,Msvcp100State::FacetLocale{});
            const auto num=runtime_allocate(memory,{},2*l.p);put(num,tables.num_put);memory.store(GuestAddress{num+l.p},32,1);
            const auto punct=runtime_allocate(memory,{},6*l.p);put(punct,tables.numpunct);memory.store(GuestAddress{punct+l.p},32,1);put(punct+2*l.p,classic_group);
            memory.store(GuestAddress{punct+3*l.p},static_cast<std::uint8_t>(characters*8),'.');memory.store(GuestAddress{punct+3*l.p+characters},static_cast<std::uint8_t>(characters*8),',');
            const auto boolean_name=[&](std::string_view text){std::vector<std::uint8_t> bytes((text.size()+1)*characters);for(std::size_t i=0;i<text.size();++i)bytes[i*characters]=static_cast<std::uint8_t>(text[i]);return runtime_allocate(memory,bytes);};
            put(punct+4*l.p,boolean_name("false"));put(punct+5*l.p,boolean_name("true"));
            put(cells+(element?6U:1U)*l.p,type);put(cells+(element?7U:4U)*l.p,num);put(cells+(element?8U:5U)*l.p,punct);
        }
    };
    fill_classic_facets(modern_facets,msvcp_detail::modern_dll(variant));
    for(unsigned kind=0;kind<m.message_tables.size();++kind){
        const auto facet=runtime_allocate(memory,{},2*l.p);
        put(facet,m.message_tables[kind]);memory.store(GuestAddress{facet+l.p},32,1);
        put(modern_facets+(base_count+kind)*l.p,facet);
    }
    const auto punct_base=msvcp_numeric_dispatch::image_address(x86_);
    const auto& punct_exports=runtime_.builtin_images.at(punct_base).export_names;
    const auto punct_entry=[&](const char* method){return punct_base+punct_exports.at(method);};
    const auto classic_minus8=runtime_allocate(memory,std::array<std::uint8_t,2>{'-',0});
    const auto classic_minus16=runtime_allocate(memory,std::array<std::uint8_t,4>{'-',0,0,0});
    constexpr std::array<std::uint8_t,4> classic_pattern{'$','+','x','v'};
    const auto classic_conversion=msvcp_locale_vectors::conversion(CrtLocaleCategory{});
    const auto money_dll=msvcp_detail::modern_dll(variant);
    for(unsigned kind=0;kind<msvcp_money::punct_ids.size();++kind)for(unsigned international=0;international<2;++international){
        const std::string unit(msvcp_streambuf::unit_codes[kind]);
        const auto flags=international?"$00":"$0A@";
        auto shape=msvcp_detail::facet_shape(".?AV?$moneypunct@"+unit+flags+"@std@@",l.p,".?AVmoney_base@std@@");
        ++shape.bases.front().children;
        shape.bases.insert(shape.bases.begin()+1,{".?AV?$_Mpunct@"+unit+"@std@@",4});
        const auto table=guest_facet_table(std::move(shape),
            {punct_entry(kind?"punct_decimal16":"punct_decimal8"),punct_entry(kind?"punct_thousands16":"punct_thousands8"),
             locale_entry("modern_mp_group"),locale_entry(kind?"modern_mp_symbol_wide":"modern_mp_symbol_narrow"),
             locale_entry(kind?"modern_mp_positive_wide":"modern_mp_positive_narrow"),
             locale_entry(kind?"modern_mp_negative_wide":"modern_mp_negative_narrow"),
             punct_entry("money_digits"),punct_entry("money_pos"),punct_entry("money_neg")});
        const auto index=msvcp_money::punct_index(kind,international);
        m.money_tables[index]=table;
        const auto facet=runtime_allocate(memory,{},msvcp_money::modern_punct_size(l.p));
        const auto blank=kind?m.empty_wide14:classic_group;
        put(facet,table);memory.store(GuestAddress{facet+l.p},32,1);
        put(facet+2*l.p,classic_group);
        put(facet+4*l.p,blank);put(facet+5*l.p,blank);put(facet+6*l.p,kind?classic_minus16:classic_minus8);
        memory.write(GuestAddress{facet+7*l.p+4},classic_pattern);
        memory.write(GuestAddress{facet+7*l.p+8},classic_pattern);
        memory.store(GuestAddress{facet+7*l.p+12},8,international);
        memory.write(GuestAddress{facet+7*l.p+16},classic_conversion);
        put(modern_facets+(money_start+index)*l.p,facet);
        const auto id=msvcp_money::punct_ids[kind][international];
        m.data14.emplace(id,builtin_constant_address(money_dll,id).value);
    }
    const auto money_image=msvcp_numeric_lifetime::money_image_address(x86_);
    const auto& money_exports=runtime_.builtin_images.at(money_image).export_names;
    for(unsigned output=0;output<msvcp_money::io_ids.size();++output)
        for(unsigned kind=0;kind<msvcp_money::io_ids[output].size();++kind){
            const std::string unit(msvcp_streambuf::unit_codes[kind]);
            const std::string initial=output?"m":"g";
            const auto suffix=std::to_string(variant?120U:140U)+"_"+std::to_string(kind);
            const auto type=std::string(output?"money_put@":"money_get@")+unit+"V?$"+
                (output?"ostream":"istream")+"buf_iterator@"+unit+"U?$char_traits@"+unit+"@std@@@std@@";
            const auto index=msvcp_money::io_index(output,kind);
            auto& table=m.money_tables[index];
            table=guest_facet_table(msvcp_detail::facet_shape(".?AV?$"+type+"@std@@",l.p),
                {money_image+money_exports.at(initial+"string"+suffix),money_image+money_exports.at(initial+"amount"+suffix)});
            const auto facet=runtime_allocate(memory,{},2*l.p);
            put(facet,table);memory.store(GuestAddress{facet+l.p},32,1);
            put(modern_facets+(money_start+index)*l.p,facet);
            const auto id=msvcp_money::io_ids[output][kind];
            m.data14.emplace(id,builtin_constant_address(money_dll,id).value);
        }
    if(variant==1){
        // VC11 與 VC12 的 facet ABI 相同，各版 classic 持有獨立的物件及參考計數。
        s.stream_global11=runtime_allocate(memory,{},96);
        memory.move(GuestAddress{s.stream_global11},GuestAddress{m.classic14},96);
        memory.store(GuestAddress{s.stream_global11+l.p},32,2);
        const auto cells=runtime_allocate(memory,{},base_count*l.p);
        put(s.stream_global11+2*l.p,cells);put(s.stream_global11+3*l.p,base_count);fill_classic_facets(cells,"msvcp110.dll");
        s.classic_locale11=runtime_allocate(memory,{},l.p);put(s.classic_locale11,s.stream_global11);
    }
    // 客體內聯程式與宿主 _Getcat 共用 DLL 的 id 儲存格；延後註冊的 facet 初值為零。
    const auto family=msvcp_detail::modern_dll(variant);
    using namespace msvcp_locale_ids;
    for(const auto& symbols:{std::span<const std::string_view>(classic_symbols),std::span<const std::string_view>(deferred_symbols),
                            std::span<const std::string_view>(modern_ushort)})
        for(const auto symbol:symbols){
            const auto import_name=modern_symbol(symbol,variant!=0);
            m.data14.emplace(import_name,builtin_constant_address(family,import_name).value);
        }
    m.data14.emplace(time_get_ushort,runtime_allocate(memory,{},l.p));
    for(const auto id:msvcp_messages::ids)m.data14.emplace(id,builtin_constant_address(family,id).value);
    if(variant)for(unsigned i:{0U,2U})m.data14.emplace(unicode_facets[i],runtime_allocate(memory,{},l.p));
    for(unsigned element=0;element<2;++element){const auto character=element?"_W":"D";const auto& tables=m.tables14[element];
        m.data14.emplace(std::string("??_7?$numpunct@")+character+"@std@@6B@",tables.numpunct);
        m.data14.emplace(std::string("??_7?$num_put@")+character+"V?$ostreambuf_iterator@"+character+"U?$char_traits@"+character+"@std@@@std@@@std@@6B@",tables.num_put);
    }
    // locale::id::_Id_cnt 是匯出的 static int；內聯轉換與 ??Bid 共用已預建的 classic facet 計數。
    m.id_count14=builtin_constant_address(family,counter).value;
    if(variant){std::map<std::string,std::uint64_t,std::less<>> renamed;for(auto& [symbol,address]:m.data14)renamed.emplace(msvcp120_symbol(symbol),address);m.data14=std::move(renamed);}
    };
    initialize_modern(0);initialize_modern(1);
    s.exception_control_table=modern_table(0,'D',{"ExceptionControlDestroy","ExceptionControlDelete","ExceptionControlDestructor","ExceptionControlDeleter"});
    for(unsigned i=0;i<3;++i){const std::array<std::string_view,3> names{"generic","system","iostream"};const std::array<std::string,3> types{".?AV_Generic_error_category@std@@",".?AV_System_error_category@std@@",".?AV_Iostream_error_category2@std@@"};
        msvc_rtti::Shape shape;shape.bases={{types[i],1},{".?AVerror_category@std@@",0}};
        const auto category_table=modern_table(0,'D',{"ErrorCategoryDelete","ErrorCategoryName","ErrorCategoryMessage","ErrorCategoryCondition","ErrorCategoryEquivalentB","ErrorCategoryEquivalentA"},std::move(shape));
        const auto category=runtime_allocate(memory,{},2*l.p);put(category,category_table);put(category+l.p,i==0?3:i==1?7:5);s.error_categories[i]=category;
        std::vector<std::uint8_t> text(names[i].begin(),names[i].end());text.push_back(0);s.error_category_names[i]=runtime_allocate(memory,text);}
    // noexcept current_exception 的配置失敗分支使用預先配置的實際型別／例外紀錄。
    initialize_msvc_exception_types(memory);
    for(const auto kind:{MsvcExceptionKind::BadAlloc,MsvcExceptionKind::BadException}){
        const auto control=runtime_allocate(memory,{},x86_?128:224),record=control+l.p+8,object=control+(x86_?96:176);const auto i=static_cast<unsigned>(kind);
        put(control,s.exception_control_table);memory.store(GuestAddress{control+l.p},32,1);memory.store(GuestAddress{control+l.p+4},32,1);
        put(object,runtime_.cxx_exceptions.vtable[i]);put(object+l.p,runtime_.cxx_exceptions.message[i]);
        msvc_detail::ExceptionRecord saved;saved.code=0xe06d7363U;saved.flags=1;saved.parameters={0x19930520U,object,runtime_.cxx_exceptions.throw_info[i]};if(!x86_)saved.parameters.push_back(runtime_.cxx_exceptions.image.base);
        msvc_detail::write_exception_record(memory,record,x86_,saved);s.exception_pointers.emplace(control,Msvcp100State::CapturedException{record,object,0,false,true,true});
        (kind==MsvcExceptionKind::BadAlloc?s.bad_alloc_pointer:s.bad_exception_pointer)=control;
    }
    static constexpr const char* units10[]{"D","G","_W"};
    s.old_facet_table=runtime_allocate(memory,{},2*l.p)+l.p;
    put(s.old_facet_table,resolve("internal-msvcp100",x86_?"FacetDelete32":"FacetDelete64").value);
    msvc_rtti::Shape old_facet;old_facet.bases={{".?AVfacet@locale@std@@",0}};
    rtti_tables.emplace_back(s.old_facet_table-l.p,rtti.add(old_facet));
    // VC10 的虛擬 basic_ios 前沒有 vtordisp。每個型別有獨立的 RTTI 與刪除解構入口。
    const auto stream_table10=[&](std::string_view kind,std::string_view unit){
        auto shape=msvcp_detail::typed_stream_shape(kind,unit,l.p,100);
        const auto bytes=kind=="ios_base"?l.ios_size:((l.ios_size+3*l.p+7U)&~7U);
        const auto storage=runtime_allocate(memory,{},2*l.p),address=storage+l.p;
        put(address,resolve("internal-msvcp100",x86_?"IosDelete32":"IosDelete64").value);
        s.stream_sizes10.emplace(address,std::pair{shape.offset,shape.offset+bytes});
        s.data.emplace("??_7"+shape.bases.front().name.substr(4)+"6B@",address);
        rtti_tables.emplace_back(storage,rtti.add(shape));return address;
    };
    s.ios_table=stream_table10("ios_base","D");
    for(const auto* unit:units10)stream_table10("ios",unit);
    const auto conversion_table=[&](bool narrow){
        const auto storage=runtime_allocate(memory,{},(narrow?9U:5U)*l.p);
        const auto address=storage+l.p;
        put(address,resolve("internal-msvcp100",x86_?"FacetDelete32":"FacetDelete64").value);
        unsigned slot=1;
        for(const auto method:{"?do_always_noconv@","?do_max_length@","?do_encoding@","?do_in@","?do_out@","?do_unshift@","?do_length@"}){
            if(!narrow && slot==4)break;
            const auto entry=std::ranges::find_if(msvcp10_codecvt::entries,[&](const auto& candidate){return candidate.x86.starts_with(method);});
            if(entry==std::end(msvcp10_codecvt::entries))throw std::logic_error("VC10 codecvt 虛擬函式未登錄");
            put(address+slot++*l.p,resolve("msvcp100.dll",x86_?entry->x86:entry->x64).value);
        }
        msvc_rtti::Shape shape;
        if(narrow)shape.bases.emplace_back(".?AV?$codecvt@DDH@std@@",2);
        shape.bases.emplace_back(".?AVcodecvt_base@std@@",1);
        shape.bases.emplace_back(".?AVfacet@locale@std@@",0);
        rtti_tables.emplace_back(storage,rtti.add(shape));
        s.data.emplace(narrow?"??_7?$codecvt@DDH@std@@6B@":"??_7codecvt_base@std@@6B@",address);
        return address;
    };
    s.codecvt_base10=conversion_table(false);
    s.codecvt_char10=conversion_table(true);
    const auto facet_image=msvcp_numeric_dispatch::image_address(x86_);
    const auto& facet_exports=runtime_.builtin_images.at(facet_image).export_names;
#include "msvcp_numeric_table_init.inc"
#include "msvcp_collate_tables.inc"
    for(auto dll:msvcp_time_lifetime::families){
        const auto ver=msvcp_detail::stream_version(dll);
        if((!x86_ && (ver==70 || ver==71)) || s.time_tables.contains(ver))continue;
        const unsigned order=msvcp_time_get_order::virtual_slot(dll);
        auto& tables=s.time_tables[ver];
        {
#include "msvcp_ctype_table_init.inc"
        }
        {
            const auto ios_base_table=runtime_allocate(memory,{},2*l.p)+l.p;
            s.ios_base_tables.emplace(ver,ios_base_table);
            put(ios_base_table,resolve(msvcp_legacy_ios::deleters[!x86_],dll).value);
            const auto shape=msvcp_detail::typed_stream_shape("ios_base","D",l.p,ver);
            rtti_tables.emplace_back(ios_base_table-l.p,rtti.add(shape));
            for(unsigned k=0;k<msvcp_basic_ios::count(ver);++k){
                auto& typed_table=s.basic_ios_tables[ver][k];
                typed_table=runtime_allocate(memory,{},msvcp_basic_ios::table_words(ver)*l.p)+l.p;
                put(typed_table,resolve(msvcp_basic_ios::deleters[!x86_],dll).value);
                if(ver==110)for(unsigned slot=1;slot<=2;++slot){
                    const auto symbol=msvcp_basic_ios::displacement_name("ios",k,slot,x86_);
                    put(typed_table+slot*l.p,resolve(dll,symbol).value);
                }
                auto typed=msvcp_detail::typed_stream_shape("ios",msvcp_basic_ios::units[k],l.p,ver);
                rtti_tables.emplace_back(typed_table-l.p,rtti.add(typed));
            }
        }
        if(ver<=90){
#include "msvcp_legacy_codecvt_tables.inc"
#include "msvcp_classic_table_init.inc"
        }else if(ver<=110){
            auto& profile=s.classic[msvcp_classic::row(ver)];
            profile.object=ver==100?s.classic_locale10:s.classic_locale11;
            profile.cell=builtin_constant_address(dll,msvcp_classic::classic_cell[!x86_]).value;
            const auto slots=ver==110?3U:1U;
            profile.table=runtime_allocate(memory,{},(1+slots)*l.p)+l.p;
            const auto seed=memory.load(GuestAddress{profile.object},static_cast<std::uint8_t>(8*l.p));
            const auto previous=ver==110?s.runtimes[1].data14.at(std::string(msvcp_classic::vtable)):
                memory.load(GuestAddress{seed},static_cast<std::uint8_t>(8*l.p));
            memory.move(GuestAddress{profile.table},GuestAddress{previous},slots*l.p);
            put(profile.table,resolve(msvcp_classic::deletion[!x86_],dll).value);
            put(seed,builtin_constant_address(dll,msvcp_classic::vtable).value);
            msvc_rtti::Shape shape;
            shape.bases={{".?AV_Locimp@locale@std@@",1},{".?AVfacet@locale@std@@",0}};
            rtti_tables.emplace_back(profile.table-l.p,rtti.add(shape));
        }
        for(unsigned kind=0;kind<(ver==60?2U:3U);++kind){
            auto& address=tables[kind];
            address=runtime_allocate(memory,{},(msvcp_time_lifetime::slots(ver)+1)*l.p)+l.p;
            const auto unit=std::string(msvcp_streambuf::unit_codes[kind]);
            if(ver<=90){
                const auto punct_table=runtime_allocate(memory,{},(msvcp_numpunct::slots+1)*l.p)+l.p;
                s.punct_tables[ver][kind]=punct_table;
                msvc_rtti::Shape shape;shape.bases={{".?AV?$numpunct@"+unit+"@std@@",1},{".?AVfacet@locale@std@@",0}};
                rtti_tables.emplace_back(punct_table-l.p,rtti.add(shape));
                put(punct_table,resolve(x86_?msvcp_numpunct::delete32:msvcp_numpunct::delete64,dll).value);
                unsigned slot=1;
                for(const auto& e:msvcp_numpunct::entries){
                    if(!e.x86.starts_with("?do_") || e.x86.find("@?$numpunct@"+unit+"@")==e.x86.npos)continue;
                    const auto routine=ver==60?e.shared:e.small;
                    put(punct_table+slot++*l.p,facet_image+facet_exports.at(std::string(routine)));
                }
                if(slot!=msvcp_numpunct::slots)throw std::logic_error("數值標點虛擬表槽數不符");
            }
            const auto root=".?AV?$time_get@"+unit+"V?$istreambuf_iterator@"+unit+"U?$char_traits@"+unit+"@std@@@std@@@std@@";
            msvc_rtti::Shape shape;
            if(ver==140)shape=msvcp_detail::facet_shape(root,l.p,".?AUtime_base@std@@");
            else if(ver>=110)shape.bases={{root,3},{".?AUtime_base@std@@",2},{".?AVfacet@locale@std@@",1},{".?AV_Facet_base@std@@",0}};
            else shape.bases={{root,2},{".?AUtime_base@std@@",1},{".?AVfacet@locale@std@@",0}};
            rtti_tables.emplace_back(address-l.p,rtti.add(shape));
            put(address,resolve(x86_?msvcp_time_lifetime::delete32:msvcp_time_lifetime::delete64,dll).value);
            if(ver>=110){
                const auto base=s.runtimes[ver<140].facet_table14;
                put(address+l.p,memory.load(GuestAddress{base+l.p},bits));
                put(address+2*l.p,memory.load(GuestAddress{base+2*l.p},bits));
            }
            const auto output_type=".?AV?$time_put@"+unit+"V?$ostreambuf_iterator@"+unit+"U?$char_traits@"+unit+"@std@@@std@@@std@@";
            msvc_rtti::Shape output_shape;
            if(ver==140)output_shape=msvcp_detail::facet_shape(output_type,l.p);
            else if(ver>=110)output_shape.bases={{output_type,2},{".?AVfacet@locale@std@@",1},{".?AV_Facet_base@std@@",0}};
            else if(ver==60)output_shape.bases={{output_type,2},{".?AUtime_base@std@@",1},{".?AVfacet@locale@std@@",0}};
            else output_shape.bases={{output_type,1},{".?AVfacet@locale@std@@",0}};
            const auto output_table=runtime_allocate(memory,{},(order+2)*l.p)+l.p;
            s.put_time_tables[ver][kind]=output_table;
            rtti_tables.emplace_back(output_table-l.p,rtti.add(output_shape));
            const auto deleter=(x86_?msvcp_time_lifetime::put_delete32:msvcp_time_lifetime::put_delete64)[kind];
            put(output_table,resolve(deleter,dll).value);
            for(unsigned slot=1;slot<order;++slot)put(output_table+slot*l.p,memory.load(GuestAddress{address+slot*l.p},bits));
            const auto format=std::ranges::find_if(msvcp_time_lifetime::entries,[&](const auto& e){
                return e.op==msvcp_time_lifetime::Op::Format && e.kind==kind && msvcp_time_lifetime::supports(e,ver,x86_);
            });
            put(output_table+order*l.p,resolve(dll,format->symbol(x86_)).value);
            const auto order_symbol=std::ranges::find_if(msvcp_time_get_order::entries,[&](const auto& e){
                return !e.dispatch && e.vc6==(ver==60) && msvcp_time_lifetime::kind(e.x86)==kind;
            });
            put(address+order*l.p,resolve(dll,x86_?order_symbol->x86:order_symbol->x64).value);
            using Method=msvcp_time_get_fields::Method;
            static constexpr Method methods[]{Method::Clock,Method::Date,Method::Weekday,Method::Month,Method::Year,Method::BaseSpecifier};
            for(unsigned slot=order+1;slot<msvcp_time_lifetime::slots(ver);++slot){
                const auto fn=msvcp_time_get_fields::component_routine(methods[slot-order-1],ver,"dgw"[kind]);
                put(address+slot*l.p,facet_image+facet_exports.at(fn));
            }
        }
    }
    const auto io_base=msvcp_iostream::image_address(x86_);
    const auto& io_methods=runtime_.builtin_images.at(io_base).export_names;
    const auto init_cells=io_base+io_methods.at("standard_init_cells");
    const std::array<std::uint8_t,4> initial_count{255,255,255,255};
    for(const auto& dll:msvcp_lockit::modules){
        if(dll.managed || !msvcp_standard_init::provider(dll.version) || (!x86_ && (dll.version==70 || dll.version==71)))continue;
        const auto row=static_cast<unsigned>(std::ranges::find(msvcp_ios_words::versions,dll.version)-msvcp_ios_words::versions.begin());
        const std::array<std::uint64_t,3> counters{
            builtin_constant_address(dll.name,msvcp_standard_init::narrow_count).value,
            dll.version==60?0:runtime_allocate(memory,initial_count),
            builtin_constant_address(dll.name,msvcp_standard_outputs::wide_count).value};
        for(unsigned k=0;k<counters.size();++k){
            const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(counters[k]);
            memory.initialize_readonly(GuestAddress{init_cells+(row*3+k)*l.p},std::span(bytes).first(l.p));
        }
    }
    for(const auto& e:msvcp_iostream::entries()){
        if(!x86_ && (e.version==70 || e.version==71))continue;
        const auto words=msvcp_basic_ios::table_words(e.version);
        const auto storage=runtime_allocate(memory,{},words*l.p);
        const auto address=storage+l.p;
        const auto owner=static_cast<unsigned>(e.owner);
        const auto index=(owner-1)*msvcp_basic_ios::count(e.version)+e.kind;
        s.iostream_tables[e.version][index]=storage;
        put(address,io_base+io_methods.at(e.routine(msvcp_iostream::Destruction::Vector)));
        if(e.version==110)for(unsigned slot=1;slot<=2;++slot){
            const auto side=slot==1?"istream":"ostream";
            const bool overrides=e.owner==msvcp_iostream::Owner::Both || msvcp_iostream::classes[owner]==side;
            put(address+slot*l.p,resolve(e.dll,msvcp_basic_ios::displacement_name(overrides?side:"ios",e.kind,slot,x86_)).value);
        }
        const auto shape=msvcp_detail::typed_stream_shape(msvcp_iostream::classes[owner],msvcp_basic_ios::units[e.kind],l.p,e.version);
        rtti_tables.emplace_back(storage,rtti.add(shape));
    }
#include "msvcp_streambuf_table_init.inc"
#include "msvcp_stringbuf_table_init.inc"
#include "msvcp_filebuf_table_init.inc"
    const auto rtti_image=runtime_allocate(memory,{},rtti.bytes.size(),l.p);rtti.relocate(rtti_image);memory.write(GuestAddress{rtti_image},rtti.bytes);
    for(auto& [ver,entries]:s.stream_tables)
        for(unsigned i=0;i<(ver==60?2U:3U);++i)entries[i][0]+=rtti_image;
    for(auto& [ver,tables]:s.file_tables)
        for(unsigned i=0;i<(ver==60?2U:3U);++i)tables[i][0]+=rtti_image;
    for(const auto& [cell,locator]:rtti_tables)put(cell,rtti_image+locator);
    for(const auto& [cell,locator]:readonly_rtti_tables){
        const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(rtti_image+locator);
        memory.initialize_readonly(GuestAddress{cell},std::span(bytes).first(l.p));
    }
    for(const auto dll:msvcp_standard_outputs::modules){
        const auto outputs=msvcp_standard_outputs::streams(dll,x86_);
        if(outputs.empty())continue;
        const unsigned ver=msvcp_detail::stream_version(dll);
        const Layout abi(x86_,ver>=110,1,ver<100,ver<140,ver);
        const auto& m=s.runtimes[abi.variant()];
        auto global=ver==100?s.global:ver==110?s.stream_global11:m.global14;
        if(ver<100){
            auto& profile=s.classic[msvcp_classic::row(ver)];
            const auto bytes=4*l.p+8+(ver==60?4*l.p:3*l.p+16);
            global=allocate_heap(memory,bytes);
            if(!global)throw std::bad_alloc{};
            GuestState initial{};
            const auto locale_table=ver>=80?builtin_constant_address(dll,msvcp_classic::vtable).value:profile.table;
            try{construct_msvcp_locimp(initial,memory,ver,global,locale_table,false,true);}
            catch(...){(void)free_heap(memory,global,initial);throw;}
            put(profile.object,global);
            if(ver!=60)put(profile.current,global);
        }
        std::array<std::uint64_t,3> buffer_tables{m.tables14[0].buffer,m.tables14[1].ushort_buffer,m.tables14[1].buffer};
        if(ver==100 || ver==110)for(unsigned k=0;k<buffer_tables.size();++k){
            // 沿用各版的 RTTI、鎖、語系及刪除入口，僅將標準 I/O 虛擬槽接至 CRT。
            auto words=s.stream_tables.at(ver)[k];
            const auto source=ver==100?(k?s.buffer_table:s.buffer_table_narrow):buffer_tables[k];
            for(unsigned slot:{3U,4U,6U,7U,8U,9U,13U})
                words[1+slot]=memory.load(GuestAddress{source+slot*l.p},bits);
            const auto storage=runtime_allocate(memory,{},words.size()*l.p);
            for(unsigned j=0;j<words.size();++j)put(storage+j*l.p,words[j]);
            buffer_tables[k]=storage+l.p;
        }
        const auto bind_locale=[&](std::uint64_t field,bool embedded){
            auto locale=field;
            if(!embedded){
                locale=ver<100?allocate_heap(memory,abi.locale_size()):runtime_allocate(memory,{},abi.locale_size());
                if(!locale)throw std::bad_alloc{};
                put(field,locale);
            }
            put(locale+abi.locale_pointer(),global);
            const auto ref_bits=ver<100?bits:std::uint8_t{32};
            memory.store(GuestAddress{global+l.p},ref_bits,memory.load(GuestAddress{global+l.p},ref_bits)+1);
        };
        auto& objects=s.standard_objects[ver];
        for(unsigned i=0;i<outputs.size();++i){
            const auto& spec=outputs[i];
            const auto target=builtin_constant_address(dll,spec.object).value;
            const auto owner=spec.input()?msvcp_iostream::Owner::Input:msvcp_iostream::Owner::Output;
            const unsigned ios_offset=spec.input()?abi.istream_base():abi.ostream_base();
            const auto stream_bytes=ios_offset+abi.ios_size+3*l.p;
            const auto vbtable=builtin_constant_address(dll,msvcp_iostream::vbtable_name(owner,false,msvcp_basic_ios::units[spec.kind])).value;
            const auto vtable=builtin_constant_address(dll,"??_7"+msvcp_iostream::scope(owner,spec.kind)+"6B@").value;
            const msvcp_filebuf::Layout file{ver,l.p,spec.kind?2U:1U};
            const auto buffer=runtime_allocate(memory,{},ver<100?file.file()+l.p:abi.buffer_size);
            put(buffer,ver<100?builtin_constant_address(dll,msvcp_filebuf::table_names[spec.kind]).value:buffer_tables[spec.kind]);
            if(abi.buffer_layout().lock){
                const auto lock=runtime_allocate(memory,{},x86_?24:40);
                put(lock,UINT64_MAX);memory.store(GuestAddress{lock+l.p},32,UINT32_MAX);
                put(buffer+l.p,lock);
            }
            const msvcp_streambuf::HostMemory mem{memory,bits};
            const auto iob=runtime_base_.value+0x800;
            const auto fields=crt_file_layout(x86_);
            if(ver<100){
                const auto borrowed=iob+spec.descriptor*fields.stride;
                msvcp_filebuf::initialize(mem,buffer,borrowed,0,0,file);
                if(ver==70)bind_locale(buffer+file.file()-l.p,true);
            }else{
                const msvcp_streambuf::Cursor cursor{mem,buffer,abi.buffer_layout(),file.unit};
                cursor.reset();
                if(spec.input() && !spec.kind)cursor.bind(false,iob+fields.base,iob,iob+fields.count);
                s.standard_buffers.emplace(buffer,spec.descriptor);
            }
            bind_locale(buffer+abi.buffer_locale(),ver==60);
            const auto stream=runtime_allocate(memory,{},stream_bytes),ios=stream+ios_offset;
            put(stream,vbtable);put(ios,vtable);
            const auto slot=s.add_standard(abi.version,target+ios_offset);
            s.standard_streams.at({abi.version,target+ios_offset}).permanent=true;
            put(ios+msvcp_ios::standard_slot({l.p,abi.version}),slot);
            memory.store(GuestAddress{ios+abi.flags},32,spec.unitbuf?0x203:0x201);
            memory.store(GuestAddress{ios+abi.precision},abi.stream_bits(),6);
            bind_locale(ios+abi.locale,ver==60);
            put(ios+abi.ios_size,buffer);
            if(spec.input() || spec.unitbuf)
                put(ios+abi.ios_size+l.p,builtin_constant_address(dll,msvcp_standard_outputs::at(spec.kind,0).object).value);
            memory.store(GuestAddress{ios+abi.ios_size+2*l.p},spec.kind?16:8,' ');
            s.ios_objects.emplace(target+ios_offset,std::pair{target,stream_bytes});
            objects[i]={GuestAddress{stream},stream_bytes};
        }
    }
    for(auto& runtime:s.runtimes)for(const auto& [type_name,offset]:rtti.types)runtime.data14.emplace("??_R0"+type_name.substr(1)+"@8",rtti_image+offset);
    {
        // 客體的串流生命週期常式：填入 classic 全域語系儲存格、內建虛擬表、宿主慢路徑與 CRT 配置入口。
        namespace life=msvcp_stream_lifetime;
        const auto base=msvcp90_string::image_address(x86_);
        const auto& exports=runtime_.builtin_images.at(base).export_names;
        const unsigned width=x86_?4:8;
        const auto bind=[&](std::string_view table,unsigned index,std::uint64_t target){
            if(!target)throw std::logic_error("缺少串流生命週期常式的對應入口："+std::string(table));
            const auto data=std::bit_cast<std::array<std::uint8_t,8>>(target);
            memory.initialize_readonly(GuestAddress{base+exports.at(std::string(table))+index*width},std::span(data).first(width));
        };
        s.stream_classic={s.stream_global11,s.runtimes[1].classic14,s.runtimes[0].classic14};
        for(unsigned row=0;row<msvcp_stream_insert::rows;++row){
            const auto dll="msvcp"+std::to_string(msvcp_stream_insert::versions[row])+".dll";
            s.stream_global_cells[row]=runtime_allocate(memory,{},width);
            bind(life::fields_table,row*life::fields,s.stream_global_cells[row]);
            bind(life::fields_table,row*life::fields+1,s.runtimes[row<2].locimp_table14);
            for(unsigned kind=0;kind<3;++kind)
                bind(life::fields_table,row*life::fields+2+kind,builtin_constant_address(dll,msvcp_streambuf::table_symbols[kind]).value);
            constexpr auto count=static_cast<unsigned>(life::Host::Count);
            for(unsigned slot=0;slot<count;++slot)bind(life::hosts_table,row*count+slot,host_service_stub(dll,life::host_symbol(slot,x86_)).value);
        }
        bind(life::heap_table,0,resolve("crt","malloc").value);bind(life::heap_table,1,resolve("crt","free").value);
        bind(life::initialize_host,0,host_service_stub("x64arm.msvc","InitializeStream").value);
        s.publish_stream_globals(memory,x86_);
    }
}
void msvcp_standard_outputs::copy_initial(const Msvcp100State& state,const GuestMemory& memory,unsigned version,
                                          std::span<std::uint8_t> page){
    const auto& objects=state.standard_objects.at(version);
    for(unsigned i=0;i<(version==60?8U:objects.size());++i){
        const auto& object=objects[i];
        if(!object.address.value || object.bytes>object_stride)throw std::logic_error("標準串流初值超過物件保留空間或尚未建立");
        memory.read(object.address,page.subspan(object_offset(i),object.bytes));
    }
}
void WindowsServices::write_msvcp_facet_tables(GuestMemory& memory,std::string_view dll,std::span<std::uint8_t> page)const{
    const unsigned ver=msvcp_detail::stream_version(dll),p=x86_?4:8;
    if(ver && dll!="msvcp120_app.dll" && dll!="msvcp_win.dll"){
        if(msvcp_facet_base::owning(ver)){
            const auto row=msvcp_facet_base::row(ver);
            const auto base=msvcp_collate::image_address(x86_);
            const auto storage=base+runtime_.builtin_images.at(base).export_names.at("facet_vtables");
            for(unsigned k=0;k<(ver>=110?2U:1U);++k){
                const auto offset=msvcp_facet_base::table_offset(k,p)-p;
                memory.read(GuestAddress{storage+(2*row+k)*4*p},page.subspan(offset,(ver>=110?4U:2U)*p));
            }
        }
        if(ver<=90){
            const auto row=static_cast<unsigned>(std::ranges::find(msvcp_numeric_lifetime::versions,ver)-msvcp_numeric_lifetime::versions.begin());
            const auto base=msvcp_collate::image_address(x86_);
            const auto tables=base+runtime_.builtin_images.at(base).export_names.at("coll_tables");
            for(unsigned k=0;k<(ver==60?2U:3U);++k)
                memory.read(GuestAddress{tables+(3*row+k)*5*p},page.subspan(msvcp_facet_tables::collate_area+k*5*8,5*p));
        }
        if(ver<=110)for(unsigned type=0;type<msvcp_numeric_lifetime::types(ver);++type){
            const auto words=2U+(type%2?8U:11U)+(ver==110?2U:0U)-(ver==60 && x86_?2U:0U);
            memory.read(GuestAddress{msvcp100_->numeric_tables.at(ver)[type]-p},
                page.subspan(msvcp_numeric_lifetime::offset(type,p)-p,words*p));
        }
        for(unsigned i=0;i<msvcp_iostream::tables(dll).size();++i)
            memory.read(GuestAddress{msvcp100_->iostream_tables.at(ver)[i]},page.subspan(msvcp_iostream::table_offset(i,p)-p,msvcp_basic_ios::table_words(ver)*p));
        for(unsigned k=0;k<msvcp_basic_ios::count(ver);++k){
            const auto offset=msvcp_facet_tables::table_offset(msvcp_basic_ios::tables[k],p);
            memory.read(GuestAddress{msvcp100_->basic_ios_tables.at(ver)[k]-p},page.subspan(offset-p,msvcp_basic_ios::table_words(ver)*p));
        }
        memory.read(GuestAddress{msvcp100_->ios_base_tables.at(ver)-p},page.subspan(msvcp_facet_tables::legacy_ios_area,2*p));
        for(unsigned k=0;k<msvcp_ctype_lifetime::kinds(ver);++k){
            const auto offset=msvcp_facet_tables::table_offset(msvcp_ctype_lifetime::tables[k],p);
            const auto slots=msvcp_ctype_lifetime::slots(ver,static_cast<msvcp_ctype_lifetime::Kind>(k));
            memory.read(GuestAddress{msvcp100_->ctype_tables.at(ver)[k]-p},page.subspan(offset-p,(slots+1)*p));
        }
    }
    if(ver && ver<=90){
        for(unsigned index=0;index<msvcp_fstream::tables(dll).size();++index)
            memory.read(GuestAddress{msvcp100_->fstream_tables.at(ver)[index]-p},page.subspan(msvcp_fstream::table_offset(index,p)-p,2*p));
        for(unsigned unit=0;unit<msvcp_filebuf::tables(dll).size();++unit){
            const auto first=msvcp_filebuf::table_offset(unit,p)-p;
            const auto& words=msvcp100_->file_tables.at(ver)[unit];
            for(unsigned i=0;i<msvcp_streambuf::virtual_slot(ver,14)+2;++i)
                for(unsigned b=0;b<p;++b)page[first+i*p+b]=static_cast<std::uint8_t>(words[i]>>(b*8));
        }
        for(unsigned unit=0;unit<msvcp_stringbuf::own_tables(dll).size();++unit){
            const auto word_count=unit<msvcp_stringbuf::unit_count(ver)?msvcp_streambuf::virtual_slot(ver,14)+2:2;
            memory.read(GuestAddress{msvcp100_->stringbuf_tables.at(ver)[unit]-p},
                        page.subspan(msvcp_stringbuf::table_offset(unit,p)-p,word_count*p));
        }
        for(unsigned i=0;i<msvcp_legacy_cvt::kind_count(ver);++i){
            const auto offset=msvcp_facet_tables::table_offset(msvcp_legacy_cvt::tables[i],p);
            const auto slots=msvcp_legacy_cvt::slots(ver,static_cast<msvcp_legacy_cvt::Kind>(i));
            memory.read(GuestAddress{msvcp100_->conversion_tables.at(ver)[i]-p},page.subspan(offset-p,(slots+1)*p));
        }
        for(unsigned kind=0;kind<(ver==60?2U:3U);++kind){
            const auto offset=msvcp_facet_tables::table_offset(msvcp_numpunct::vtables[kind],p);
            memory.read(GuestAddress{msvcp100_->punct_tables.at(ver)[kind]-p},page.subspan(offset-p,(msvcp_numpunct::slots+1)*p));
        }
    }
    if(ver>=80 && ver<=110){
        const auto offset=msvcp_facet_tables::table_offset(msvcp_classic::vtable,p);
        const auto& classic=msvcp100_->classic[msvcp_classic::row(ver)];
        memory.read(GuestAddress{classic.table-p},page.subspan(offset-p,(ver==110?4U:2U)*p));
    }
    if(ver==100 || ver==110){
        namespace cv=msvcp_conversion_facets;
        const auto base=msvcp_collate::image_address(x86_);
        const auto storage=base+runtime_.builtin_images.at(base).export_names.at("cvt_tables");
        for(unsigned k=ver==110?0U:2U;k<4;++k){
            const auto kind=static_cast<cv::Kind>(k);
            const unsigned row=(unsigned(ver==110)*4+k)*11;
            memory.read(GuestAddress{storage+row*p},page.subspan(cv::table_offset(kind,p)-p,(cv::slot_count(ver,kind)+1)*p));
        }
    }
    if(dll=="msvcp120.dll" || dll=="msvcp140.dll"){
        const auto& source=msvcp100_->runtimes[ver==120].data14;
        for(const auto& entry:msvcp_facet_tables::modern_locale_tables){
            const auto name=entry.symbol(ver);
            if(name.empty())continue;
            const auto offset=msvcp_facet_tables::table_offset(name,p,dll);
            memory.read(GuestAddress{source.at(std::string(name))-p},page.subspan(offset-p,(entry.slots+1)*p));
        }
    }
    if(dll=="msvcp_win.dll"){
        const auto base=msvcp_collate::image_address(x86_);
        const auto row=std::find(std::begin(msvcp_time_lifetime::families),std::end(msvcp_time_lifetime::families),dll)-std::begin(msvcp_time_lifetime::families);
        const auto table=base+runtime_.builtin_images.at(base).export_names.at("time_base_tables")+static_cast<unsigned>(row)*4*p;
        const auto offset=msvcp_facet_tables::table_offset(msvcp_time_lifetime::base_table,p);
        memory.read(GuestAddress{table},page.subspan(offset-p,4*p));
    }
    for(auto symbol:msvcp_time_lifetime::own_tables(dll)){
        const auto kind=msvcp_time_lifetime::kind(symbol);
        const bool output=msvcp_time_lifetime::output(symbol);
        const auto address=(output?msvcp100_->put_time_tables:msvcp100_->time_tables).at(ver)[kind];
        const auto count=output?msvcp_time_lifetime::put_slots(ver):msvcp_time_lifetime::slots(ver);
        memory.read(GuestAddress{address-p},page.subspan(msvcp_time_lifetime::table_offset(symbol,p)-p,(count+1)*p));
    }
}
void WindowsServices::write_msvcp_streambuf_tables(std::string_view dll,std::span<std::uint8_t> page)const{
    const auto ver=msvcp_detail::stream_version(dll),width=x86_?4U:8U;
    const auto& tables=msvcp100_->stream_tables.at(ver);
    for(unsigned i=0;i<msvcp_streambuf::own_table_symbols(dll).size();++i){
        const auto first=msvcp_streambuf::table_offset(i,width)-width;
        for(unsigned word=0;word<msvcp_streambuf::virtual_slot(ver,14)+2;++word)
            for(unsigned b=0;b<width;++b)page[first+word*width+b]=static_cast<std::uint8_t>(tables[i][word]>>(b*8));
    }
}
// 分組與兩個布林名稱均由 facet 個別擁有。完成整批配置後才發布至客體物件。
std::array<std::uint64_t,3> WindowsServices::initialize_msvcp_punctuation(GuestMemory& memory,GuestState& state,
        std::uint64_t object,unsigned characters,std::string_view grouping,std::uint16_t decimal,std::uint16_t thousands){
    const unsigned p=x86_?4:8;
    const auto bits=static_cast<std::uint8_t>(p*8),charbits=static_cast<std::uint8_t>(characters*8);
    memory.check(GuestAddress{object+2*p},4*p,Access::Write);
    std::array<std::uint64_t,3> blocks{};
    const std::array<std::string_view,3> values{grouping,"false","true"};
    try{
        for(unsigned i=0;i<blocks.size();++i){
            const auto width=i?characters:1U;
            std::vector<std::uint8_t> bytes((values[i].size()+1)*width,0);
            for(std::size_t j=0;j<values[i].size();++j)bytes[j*width]=static_cast<std::uint8_t>(values[i][j]);
            blocks[i]=allocate_heap(memory,bytes.size());if(!blocks[i])throw std::bad_alloc{};
            memory.write(GuestAddress{blocks[i]},bytes);
        }
        memory.store(GuestAddress{object+2*p},bits,blocks[0]);
        memory.store(GuestAddress{object+3*p},charbits,decimal);
        memory.store(GuestAddress{object+3*p+characters},charbits,thousands);
        memory.store(GuestAddress{object+4*p},bits,blocks[1]);
        memory.store(GuestAddress{object+5*p},bits,blocks[2]);
    }catch(...){for(auto block:blocks)if(block)(void)free_heap(memory,block,state);throw;}
    return blocks;
}
void WindowsServices::initialize_msvcp_numeric_facet(GuestState& state,GuestMemory& memory,std::uint64_t object,bool punct,bool wide,const CrtLocaleCategory& category,std::uint32_t references,bool defaults,unsigned variant){
    auto& s=*msvcp100_;const unsigned unit=x86_?4:8,characters=wide?2:1;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto& tables=s.runtimes[variant].tables14[wide?1:0];Msvcp100State::FacetLocale metadata;metadata.category=category;metadata.resources.reserve(3);
    const auto put=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},bits,value);};
    try{
        memory.fill(GuestAddress{object},0,(punct?6U:2U)*unit);put(object,punct?tables.numpunct:tables.num_put);memory.store(GuestAddress{object+unit},32,references);
        if(punct){const auto numeric=defaults?CrtNumericData{}:windows_crt_numeric(category);
            const auto character=[&](std::u16string_view text)->std::uint16_t{
                if(text.empty())return 0;
                if(wide || !category.codepage)return text.front();
                // 窄字元 numpunct 讀取 lconv 的第一個位元組，沿用 Windows 碼頁的替代字元契約。
                const auto encoded=windows_nls_encode(text,category.codepage,false,"?");
                if(!encoded || encoded->bytes.empty())throw std::invalid_argument("numpunct 分隔符無法轉為客體碼頁");
                return encoded->bytes.front();
            };
            const auto separator=defaults || !category.codepage?static_cast<std::uint16_t>(','):character(numeric.thousands);
            const auto blocks=initialize_msvcp_punctuation(memory,state,object,characters,numeric.grouping,character(numeric.decimal),separator);
            metadata.resources.assign(blocks.begin(),blocks.end());
        }
        if(!s.facet_locales.emplace(object,metadata).second)throw HostCallFault("數值 facet 已有未釋放的來源資料");metadata.resources.clear();
    }catch(...){for(const auto address:metadata.resources)(void)free_heap(memory,address,state);throw;}
}
void WindowsServices::queue_msvcp_facet_retirement(std::uint64_t facet){
    if(!facet || !threads_.items.contains(threads_.current) || threads_.items.at(threads_.current).status==ThreadStatus::Exited)return;
    if(gui_.sent_messages.size()>=8192)throw std::bad_alloc();GuiSentMessage request;request.receiver=threads_.current;request.abandoned=true;
    request.rpc=GuestCallback{resolve("internal-msvcp140",x86_?"DFacetRetire32":"DFacetRetire64").value,{facet}};
    gui_.sent_messages.emplace(gui_.next_object++,std::move(request));
}
void WindowsServices::construct_msvcp_locimp(GuestState& cpu,GuestMemory& m,unsigned ver,std::uint64_t imp,
        std::uint64_t imp_table,bool transparent,bool classic){
    const unsigned p=x86_?4U:8U;
    const bool compact=ver>=100;
    const unsigned object_size=4*p+8+(compact?2*p:ver==60?4*p:3*p+16);
    const msvcp_streambuf::HostMemory mem{m,static_cast<std::uint8_t>(8*p)};
    m.check(GuestAddress{imp},object_size,Access::Write);
    MsvcpStringMemory strings{*this,m,cpu,p,1,x86_?UINT32_MAX:UINT64_MAX};
    const auto name=imp+4*p+8;
    // MSVC 的 VC6 string 使用一個前綴參考計數；VC7～9 有 16 位元組短字串空間。
    if(compact){
        const auto text=allocate_heap(m,2);
        if(!text)throw std::bad_alloc{};
        m.store(GuestAddress{text},16,classic?'C':'*');mem.put_pointer(name,text);m.store(GuestAddress{name+p},8,0);
    }else if(ver==60){
        const msvcp_string_storage::String<true,MsvcpStringMemory> label{strings,name};
        label.initialize();label.assign_fill(1,classic?'C':'*');
    }else{
        const msvcp_string_storage::String<false,MsvcpStringMemory> label{strings,name};
        label.initialize();label.assign_fill(1,classic?'C':'*');
    }
    mem.put_pointer(imp,imp_table);mem.put_pointer(imp+p,classic?2:1);
    mem.put_pointer(imp+2*p,0);mem.put_pointer(imp+3*p,0);
    m.store(GuestAddress{imp+4*p},32,classic?63:0);
    m.store(GuestAddress{imp+4*p+4},8,transparent);
}
void WindowsServices::register_msvcp_classic_cleanup(GuestState& cpu,GuestMemory& m,std::string_view dll,unsigned ver){
    auto& profile=msvcp100_->classic[msvcp_classic::row(ver)];
    if(profile.cleanup_registered)return;
    const auto crt=ver==60?"msvcrt.dll":ver==70?"msvcr70.dll":ver==71?"msvcr71.dll":ver==80?"msvcr80.dll":ver==90?"msvcr90.dll":ver==100?"msvcr100.dll":"msvcr110.dll";
    const auto addr=resolve(msvcp_classic::cleanup,dll).value;
    crt_exit::Table table{m,legacy_crt_exit_state(cpu,m,crt),x86_};
    if(!table.append(addr,[&](auto bytes){return allocate_heap(m,bytes);},[&](auto old){
        if(allocations_.contains(old) || guest_heap_contains(old))(void)free_heap(m,old,cpu);
    }))throw std::bad_alloc{};
    profile.cleanup_registered=true;
}
std::uint64_t WindowsServices::initial_msvcp_classic(const GuestMemory& memory,std::string_view dll)const{
    const auto ver=msvcp_detail::stream_version(dll);
    if(!msvcp100_)return 0;
    if(ver==120 || ver==140)return msvcp100_->runtimes[ver==120].classic14;
    if(!msvcp_standard_init::provider(ver))return 0;
    const auto cell=msvcp100_->classic[msvcp_classic::row(ver)].object;
    return cell?memory.load(GuestAddress{cell},x86_?32:64):0;
}
GuestAddress WindowsServices::msvcp100_data(std::string_view name,bool modern,bool vc12)const{
    if(!msvcp100_)return GuestAddress{};const auto& data=modern?msvcp100_->runtimes[vc12?1:0].data14:msvcp100_->data;const auto it=data.find(name);return it==data.end()?GuestAddress{}:GuestAddress{it->second};
}
void WindowsServices::prepare_msvcp_exception_capture(GuestState& state,GuestMemory& memory,std::uint64_t token){
    auto& s=*msvcp100_;auto& op=s.operations.at(token);const Layout l(x86_,true,1);const auto bits=static_cast<std::uint8_t>(l.p*8);
    if(op.scratch){s.exception_pointers.erase(op.scratch);(void)free_heap(memory,op.scratch,state);op.scratch=0;}
    op.phase=0;op.callback=0;op.buffer=0;op.object=0;op.started=false;op.skip=false;
    if(op.copy_failures>1 || op.exception_record.code==0xe0434f4dU || op.exception_record.code==0xe0434352U){op.final_result=s.bad_exception_pointer;return;}
    try{
        const auto type=op.exception_record.cpp()?msvc_detail::exception_type(memory,op.exception_record,x86_):msvc_detail::ExceptionType{};
        const auto header=x86_?96U:176U;const auto allocation=allocate_heap(memory,header+type.size);if(!allocation){op.final_result=s.bad_alloc_pointer;return;}
        try{
            const auto record=allocation+l.p+8,object=type.size?allocation+header:0;memory.fill(GuestAddress{allocation},0,static_cast<std::size_t>(header+type.size));
            if(type.size){if(!type.copy)memory.move(GuestAddress{object},GuestAddress{type.source},static_cast<std::size_t>(type.size));op.exception_record.parameters[1]=object;}
            memory.store(GuestAddress{allocation},bits,s.exception_control_table);memory.store(GuestAddress{allocation+l.p},32,1);memory.store(GuestAddress{allocation+l.p+4},32,1);
            msvc_detail::write_exception_record(memory,record,x86_,op.exception_record);s.exception_pointers.emplace(allocation,Msvcp100State::CapturedException{record,object,type.destroy,type.interface_handle(),false,false});
            op.scratch=allocation;op.final_result=allocation;op.object=object;op.buffer=type.copy;op.count=type.source;op.skip=type.virtual_base();op.started=type.interface_handle();
        }catch(...){s.exception_pointers.erase(allocation);(void)free_heap(memory,allocation,state);throw;}
    }catch(const std::bad_alloc&){op.final_result=s.bad_alloc_pointer;}
}
std::optional<std::uint32_t> WindowsServices::finish_msvcp_callback_exception(GuestState& state,GuestMemory& memory,std::size_t depth){
    if(depth>=runtime_.callbacks.size())throw HostCallFault("STL 例外邊界沒有 callback");const auto frame=runtime_.callbacks[depth];auto& s=*msvcp100_;auto& op=s.operations.at(frame.value);
    auto record=msvc_detail::exception_record(memory,exceptions_.stack.back().record,x86_);record.flags&=~(2U|4U|0x10U|0x20U|0x40U);
    const auto captured_depth=exceptions_.stack.size()-1;if(op.caught_exception_base==SIZE_MAX)op.caught_exception_base=frame.exception_depth;
    discard_callbacks(depth+1,state,memory);if(runtime_.callbacks.size()!=depth+1)throw HostCallFault("STL callback 邊界深度無效");
    const auto finished=runtime_.callbacks.back();runtime_.callbacks.pop_back();finish_shell_callbacks(memory,finished);state=frame.saved;
    exceptions_.stack.at(captured_depth).msvc.catching=true;exceptions_.stack.at(captured_depth).msvc.entered_catch=true;
    exceptions_.stack.at(captured_depth).protected_callback_depth=SIZE_MAX;(void)msvc_exception_cells(state,memory,false,true);
    if(op.constructing_stream){
        op.rethrow_exception=true;op.exception_record=std::move(record);op.callback=0;
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.file_stream || op.kind=="fstream_vector"){
        op.rethrow_exception=true;op.exception_record=std::move(record);
        if(op.kind=="fstream_construct")op.kind="fstream_destroy";
        op.callback=0;
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.kind=="filebuf_destroy"){
        op.rethrow_exception=true;op.exception_record=std::move(record);
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.kind=="ios_imbue"){
        op.rethrow_exception=true;op.exception_record=std::move(record);op.phase=7;op.callback=0;
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.typed_ios){
        op.rethrow_exception=true;op.exception_record=std::move(record);
        // 只有建構子負責解開已建構的 ios_base。init 由呼叫端管理既有物件。
        if(op.owns_virtual_ios){
            op.kind="destroy_ios";op.objects={op.object};op.output=0;
        }else op.completed=true;
        op.callback=0;
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.kind=="ios_base_init"){
        op.rethrow_exception=true;op.exception_record=std::move(record);
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.kind=="money_field" || op.kind=="ios_copyfmt" || op.kind=="ios_word_events"){
        op.rethrow_exception=true;op.exception_record=std::move(record);op.callback=0;op.completed=true;
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.kind=="stringstream_construct"){
        op.rethrow_exception=true;op.exception_record=std::move(record);op.phase=8;op.callback=0;
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.kind=="stringbuf_construct"){
        op.rethrow_exception=true;op.exception_record=std::move(record);
        op.phase=7;op.callback=0;
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.kind=="streambuf_locale"){
        op.rethrow_exception=true;op.exception_record=std::move(record);op.callback=0;op.phase=5;
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.kind=="future_rethrow" || op.kind=="ppl_context_call"){
        op.rethrow_exception=true;op.exception_record=std::move(record);
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.kind=="exception_capture"){op.exception_record=std::move(record);++op.copy_failures;prepare_msvcp_exception_capture(state,memory,frame.value);return resume_msvcp100(state,memory,frame.value,0);}
    if(op.manipulator && op.manipulator->transfer() && op.callback>=82 && op.callback<=84){
        const auto l=msvcp_detail::abi(x86_,op.service,op.modern,op.element);
        const bool input=op.manipulator->method==msvcp_istream_manip::Method::ExtractBuffer;
        const bool write=op.callback==83;
        const unsigned mask=static_cast<unsigned>(memory.load(GuestAddress{op.ios+l.state+4},32));
        const unsigned cause=input?(write?0U:4U):(write?4U:2U);
        op.rethrow_exception=(cause&mask)!=0;
        const auto bits=cause|(!op.rethrow_exception && !op.count?2U:0U);
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(l.p*8)};
        op.failure_bits=msvcp_ios::change_state(mem,op.ios,{l.p,l.version},msvcp_ios::Change::SetStream,bits).exception;
        if(!input && !op.rethrow_exception)memory.store(GuestAddress{op.ios+l.width},l.stream_bits(),0);
        op.final_result=op.object;op.completed=true;op.callback=0;op.exception_record=std::move(record);
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.input){
        const auto l=msvcp_detail::abi(x86_,op.service,op.modern,op.element);
        const auto addr=op.ios+l.state;
        const auto mask=memory.load(GuestAddress{addr+4},32);
        const bool propagate=op.callback==65 || op.callback==10 || op.callback==11 || op.input->readsome();
        const bool sink=op.kind=="istream_buffer" && op.callback==71;
        op.rethrow_exception=propagate || (!sink && (mask&4U));
        unsigned add=propagate || sink?0U:4U;
        if(!op.rethrow_exception && !op.count && (op.input->array() || op.kind=="istream_buffer"))add|=2U;
        const auto flags=memory.load(GuestAddress{addr},32)|add;
        if(add)memory.store(GuestAddress{addr},32,flags);
        if(!op.rethrow_exception && (add&2U))op.failure_bits=static_cast<unsigned>(flags&mask);
        if(op.input->array() && op.limit && op.callback!=65)
            memory.store(GuestAddress{op.output+op.count*l.element},l.character_bits(),0);
        if(!op.rethrow_exception && op.input->method==msvcp_istream_get::Method::Reference)
            memory.store(GuestAddress{op.output},l.character_bits(),op.input_character);
        op.final_result=op.input->scalar()?op.input_character:op.object;
        op.exception_record=std::move(record);op.completed=true;op.callback=0;
        return resume_msvcp100(state,memory,frame.value,0);
    }
    if(op.ios){
        const auto l=operation_layout(x86_,op);const auto at=op.ios+l.state;
        const bool suffix=op.callback==52;
        const bool before_sentry=(op.number_member && op.callback==80) || (op.manipulator && op.manipulator->transfer() && op.callback==80) || (op.string_field && !op.started && (op.callback==70 || op.callback==71 || op.callback==73)) || (op.string_field && op.string_field->character_field() && (op.callback==80 || op.callback==70)) || ((op.kind=="istream_ws" || op.kind=="input_prefix") && op.callback==70);
        const bool body=op.callback!=10 && op.callback!=11 && !suffix && !before_sentry;const auto flags=memory.load(GuestAddress{at},32)|(body?4U:0U);if(body)memory.store(GuestAddress{at},32,flags);
        op.rethrow_exception=!suffix && (!body || (memory.load(GuestAddress{at+4},32)&4U));op.failure_bits=0;op.exception_record=std::move(record);op.callback=0;
        op.completed=true;if(!suffix)op.final_result=(op.kind=="prefix" || op.kind=="input_prefix")?0:op.kind=="peek"?l.eof():op.kind=="ostream_suffix"?0:op.object;
        if(op.kind=="istream_sync")op.final_result=UINT32_MAX;
        if(op.kind=="getline" && op.limit)memory.store(GuestAddress{op.output+op.count*l.element},l.character_bits(),0);
        if(body && !op.rethrow_exception && op.string_field && op.string_field->character_field()){
            using Method=msvcp_string_stream::Method;
            const auto method=op.string_field->method;
            if(method==Method::PutChar || method==Method::GetText)memory.store(GuestAddress{op.ios+l.width},l.stream_bits(),0);
            if(method==Method::GetText){
                const auto used=op.scratch?memory.load(GuestAddress{op.scratch},static_cast<std::uint8_t>(l.p*8)):0;
                memory.store(GuestAddress{op.output+used*l.element},l.character_bits(),0);
                if(!used){
                    memory.store(GuestAddress{at},32,flags|2);
                    op.failure_bits=static_cast<unsigned>((flags|2)&memory.load(GuestAddress{at+4},32));
                }
            }
        }
        if(!suffix && !op.rethrow_exception && op.position && op.position->method==msvcp_stream_position::Method::Tell){
            write_invalid_position(memory,op.output);op.final_result=op.output;
        }
        return resume_msvcp100(state,memory,frame.value,0);
    }
    throw HostCallFault("STL 例外邊界沒有恢復流程");
}
void WindowsServices::discard_msvcp100(std::uint64_t token,GuestState& state,GuestMemory& memory){
    if(!msvcp100_)return;const auto found=msvcp100_->operations.find(token);if(found==msvcp100_->operations.end())return;
    auto operation=std::move(found->second);msvcp100_->operations.erase(found);
    if(operation.kind=="clone_locale_imp"){
        const auto bits=static_cast<std::uint8_t>(x86_?32:64);const unsigned unit=x86_?4:8;
        for(std::uint64_t i=0;i<operation.count;++i){const auto facet=memory.load(GuestAddress{operation.output+i*unit},bits);if(facet)queue_msvcp_facet_retirement(facet);}
        const auto label=operation.object?memory.load(GuestAddress{operation.object+4*unit+8},bits):0;
        msvcp100_->owned_locale_imps.erase(operation.object);
        if(label)(void)free_heap(memory,label,state);if(operation.output)(void)free_heap(memory,operation.output,state);if(operation.object)(void)free_heap(memory,operation.object,state);
    }
    if(operation.locale_facet_owned && operation.locale_pending)queue_msvcp_facet_retirement(operation.locale_pending);
    if(operation.locale_source_owned && operation.locale_source)queue_msvcp_facet_retirement(operation.locale_source);
    if(operation.locale_lock_owned && threads_.items.contains(threads_.current) && threads_.items.at(threads_.current).status!=ThreadStatus::Exited){
        GuiSentMessage request;request.receiver=threads_.current;request.abandoned=true;
        request.rpc=operation.locale_lock_storage
            ?GuestCallback{resolve("internal-msvcp140",x86_?"DLocaleUnlock32":"DLocaleUnlock64").value,{operation.locale_lock_storage}}
            :GuestCallback{resolve("crt","_unlock_locales").value,{}};
        gui_.sent_messages.emplace(gui_.next_object++,std::move(request));operation.locale_lock_storage=0;
    }
    if(operation.locale_lock_storage)(void)free_heap(memory,operation.locale_lock_storage,state);
    if(operation.kind=="money_field")release_msvcp_money_field(state,memory,operation.output,operation.input_value,
        operation.money_temporary,operation.stream_version,operation.element);
    release_msvcp_field_cow(state,memory,operation.field_cow_data,operation.field_cow_width);
    for(const auto address:operation.numeric_allocations)(void)free_heap(memory,address,state);
    while(operation.numeric_held)queue_msvcp_facet_retirement(operation.numeric_facets[--operation.numeric_held]);
    if(operation.scratch){msvcp100_->exception_pointers.erase(operation.scratch);(void)free_heap(memory,operation.scratch,state);}
}

// worker 端（x64，持共用映射鎖）：ctype<char>::toupper(char)／tolower(char) 的公開包裝在虛擬表仍是內建基底實作時，
// 直接查 facet 語系的大小寫表（與下方 CtypeUpper／CtypeLower 的 convert 相同）。facet 表只在協調者完整路徑增刪
// （全停或獨占映射鎖），這裡唯讀。衍生 facet、表內沒有紀錄或記憶體不可讀時交回協調者，不改任何狀態。
bool WindowsServices::msvcp_ctype_case_worker(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(x86_ || !msvcp100_)return false;
    const auto l=msvcp_detail::abi(x86_,service);if(!l.modern || l.element!=1)return false;
    const bool upper=service.symbol.starts_with("?toupper@");
    const auto object=state.reg(Gpr::Rcx);const unsigned slot=3U+(upper?2U:0U)+1U;
    const auto entry=resolve_service(msvcp_detail::modern_internal(l.variant()),upper?"DCtypeUpper64":"DCtypeLower64",false);if(!entry.value)return false;
    const auto table_pointer=memory.load(GuestAddress{object},64);
    if(memory.load(GuestAddress{table_pointer+slot*8U},64)!=entry.value)return false;
    const auto locale=msvcp100_->facet_locales.find(object);if(locale==msvcp100_->facet_locales.end())return false;
    const auto& table=windows_crt_character_table(locale->second.category);
    const auto target=memory.load(GuestAddress{state.reg(Gpr::Rsp)},64);
    state.reg(Gpr::Rax)=(upper?table.upper:table.lower)[state.reg(Gpr::Rdx)&255U];state.reg(Gpr::Rsp)+=8;state.rip=GuestAddress{target};return true;
}
// VC6 的 grouping() 按值回傳共用字串。在正常返回及客體例外展開時各釋放一次。
void WindowsServices::release_msvcp_field_cow(GuestState& state,GuestMemory& memory,std::uint64_t data,unsigned width){
    if(!data)return;
    const GuestAddress refs{data-1};
    const auto n=memory.load(refs,8);
    if(n && n!=255)memory.store(refs,8,n-1);
    else (void)free_heap(memory,data-width,state);
}
void WindowsServices::release_msvcp_money_field(GuestState& state,GuestMemory& memory,std::uint64_t context,
    std::uint64_t owned,std::uint64_t temporary,unsigned ver,unsigned width){
    const unsigned p=x86_?4:8;
    const auto release=[&](std::uint64_t object,unsigned unit){
        MsvcpStringMemory mem{*this,memory,state,p,unit,x86_?UINT32_MAX:UINT64_MAX};
        if(msvcp_money::modern(ver)){
            const auto bits=static_cast<std::uint8_t>(p*8);
            if(memory.load(GuestAddress{object+16+p},bits)>=16/unit)
                (void)free_heap(memory,memory.load(GuestAddress{object},bits),state);
        }else if(ver==60)msvcp_string_storage::String<true,MsvcpStringMemory>{mem,object}.tidy(true);
        else msvcp_string_storage::String<false,MsvcpStringMemory>{mem,object}.tidy(true);
    };
    const auto clean=[&]<class Word>(){
        using Field=msvcp_money::Field<Word>;
        const auto built=memory.load(GuestAddress{context+offsetof(Field,built)},sizeof(Word)*8);
        for(unsigned i=6;i--;)if(built&(1U<<i))release(context+offsetof(Field,strings)+i*sizeof(Field::strings[0]),i>=1 && i<=3?width:1);
    };
    if(x86_)clean.template operator()<std::uint32_t>();else clean.template operator()<std::uint64_t>();
    if(owned)release(owned,width);
    if(temporary){
        auto& facets=msvcp100_->facet_locales;
        if(const auto it=facets.find(temporary);it!=facets.end()){
            for(const auto resource:it->second.resources)(void)free_heap(memory,resource,state);
            facets.erase(it);
        }
        (void)free_heap(memory,temporary,state);
    }
}
std::optional<std::uint32_t> WindowsServices::invoke_msvcp100(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(msvcp_locale_vectors::member(service.symbol,x86_) || service.symbol=="_Getctype" || service.symbol=="_Getcvt")
        return invoke_msvcp_runtime(state,memory,service);
    const WindowsCall call(state,memory,service);
    if(service.family=="msvcp140.dll" && service.symbol.starts_with("?_CallInContext@_ContextCallback@")){
        // x86 thiscall 將十個指標寬度的值放在堆疊；x64 的第二個引數指向八個指標寬度的複本。
        // 桌面版在目前執行緒呼叫，並由被呼叫端銷毀該份 std::function。
        const unsigned unit=x86_?4U:8U;
        const auto function=x86_?state.reg(Gpr::Rsp)+unit:call(1);
        const auto slot=function+(x86_?9U:7U)*unit;
        const auto callable=memory.load(GuestAddress{slot},static_cast<std::uint8_t>(unit*8));
        if(!callable){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadFunction);return {};}
        Operation op;op.service=service;op.kind="ppl_context_call";op.modern=true;op.element=1;
        op.object=function;op.buffer=callable;op.output=slot;
        auto& shared=*msvcp100_;const auto id=shared.next++;shared.operations.emplace(id,std::move(op));
        return resume_msvcp100(state,memory,id,0);
    }
#include "msvcp_fstream_lifetime_host.inc"
    if(service.family=="internal-msvcp-filebuf" && service.symbol=="Destroy"){
        const auto self=call(0);
        const auto& e=msvcp_filebuf::initializer(static_cast<unsigned>(call(1)),static_cast<unsigned>(call(2)),x86_);
        const unsigned p=x86_?4U:8U;
        const msvcp_filebuf::Layout layout{e.version,p,e.kind?2U:1U};
        Operation op;op.service=service;op.kind="filebuf_destroy";op.object=self;op.output=call(3);
        op.stream_version=e.version;op.input_character=e.kind;op.element=layout.unit;
        op.stream_table=builtin_constant_address(e.dll,msvcp_filebuf::table_names[e.kind]).value;
        op.limit=(op.output&2)?memory.load(GuestAddress{self-p},static_cast<std::uint8_t>(p*8)):1;
        const unsigned stride=layout.file()+p;
        if(op.limit>GuestMemory::maximum_capacity/stride)throw HostCallFault("filebuf 陣列長度超出位址範圍");
        if(op.limit)memory.check(GuestAddress{self},static_cast<std::size_t>(op.limit*stride),Access::Write);
        auto& shared=*msvcp100_;const auto id=shared.next++;shared.operations.emplace(id,std::move(op));
        return resume_msvcp100(state,memory,id,0);
    }
#include "msvcp_facet_base_host.inc"
#include "msvcp_conversion_facets_host.inc"
#include "msvcp_ctype_lifetime_host.inc"
#include "msvcp_string_stream_locale.inc"
#include "msvcp_classic_locale_host.inc"
    if(service.family=="x64arm.msvc" && service.symbol=="InitializeStream"){
        const auto index=call(2);
        const auto& types=msvcp_iostream::entries();
        const auto e=std::ranges::find_if(types,[&](const auto& t){return msvcp_iostream::class_index(t.row,t.owner,t.kind)==index;});
        if(e==types.end())throw HostCallFault("串流建構型別無效");
        Operation op;op.service=service;op.kind="stream_ctor_init";op.constructing_stream=&*e;
        op.object=call(0);op.buffer=call(1);op.stream_argument=call(3)&1U;op.owns_virtual_ios=(call(3)&2U)!=0;
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(service.family=="x64arm.msvc" && service.symbol==msvcp_stream_insert::text_service){
        // 客體已取得緩衝區鎖並排好整數文字，但輸出區不足；在宿主逐字元 sputc，才能承接 overflow 拋出的例外並解鎖。
        const auto tag=static_cast<unsigned>(call(3)),ver=tag/4,kind=tag%4;
        if(msvcp_stream_insert::row(ver)==msvcp_stream_insert::rows || kind>=msvcp_stream_insert::kinds || call(2)>msvcp_stream_insert::text_limit)
            throw HostCallFault("串流文字輸出參數無效");
        Operation op;op.service=service;op.kind="ostream_text";op.stream_version=ver;op.modern=true;op.element=kind?2:1;
        op.object=call(0);op.output=call(1);op.limit=call(2);
        const auto l=operation_layout(x86_,op);
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*l.p)};
        op.ios=op.object+static_cast<std::uint64_t>(static_cast<std::int64_t>(mem.count(mem.pointer(op.object)+4)));
        op.buffer=op.locked_buffer=mem.pointer(op.ios+l.ios_size);
        op.lock_started=op.locked=true;
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(service.family=="x64arm.msvc" && service.symbol=="CopyStreamIos"){
        const unsigned p=x86_?4U:8U;
        const msvcp_ios::Layout layout{p,60};
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
        const auto target=call(0),source=call(1),width=call(2);
        if(width!=1 && width!=2)throw HostCallFault("VC6 串流字元寬度無效");
        const auto stride=msvcp_basic_ios::stride(layout);
        memory.check(GuestAddress{source},stride,Access::Read);memory.check(GuestAddress{target},stride,Access::Write);
        // 順序與索引均須保留，兩個串流各自負責釋放自己的 iword、pword 與回呼節點。
        std::vector<std::uint64_t> allocated;
        try{
            const auto clone=[&](unsigned offset,unsigned size){
                std::uint64_t head=0,last=0;
                for(auto node=mem.pointer(source+offset);node;node=mem.pointer(node)){
                    memory.check(GuestAddress{node},size,Access::Read);
                    allocated.push_back(0);const auto copy=allocated.back()=allocate_heap(memory,size);
                    if(!copy)throw std::bad_alloc{};
                    memory.move(GuestAddress{copy},GuestAddress{node},size);mem.put_pointer(copy,0);
                    if(last)mem.put_pointer(last,copy);else head=copy;
                    last=copy;
                }
                return head;
            };
            const auto words=clone(msvcp_ios::word_head(layout),2*p+8);
            const auto events=clone(msvcp_ios::event_head(layout),3*p);
            msvcp_ios::construct_copy(mem,target,source,layout,[&](auto locale){msvcp_streambuf::adjust_legacy_reference(mem,locale,true);});
            msvcp_ios::after_copyfmt(mem,target,source,layout,msvcp_ios::CopyFormat::AssignTyped,static_cast<unsigned>(width));
            mem.put_pointer(target+msvcp_ios::word_head(layout),words);
            mem.put_pointer(target+msvcp_ios::event_head(layout),events);
        }catch(const std::bad_alloc&){
            for(auto address:allocated)if(address)(void)free_heap(memory,address,state);
            throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};
        }catch(...){
            for(auto address:allocated)if(address)(void)free_heap(memory,address,state);
            throw;
        }
        call.return_to(state,target);return {};
    }
    if(service.family=="x64arm.msvc" && service.symbol=="RegisterStandardStream"){
        const unsigned ver=static_cast<unsigned>(call(1)),p=x86_?4U:8U;
        if(std::ranges::find(msvcp_ios_words::versions,ver)==msvcp_ios_words::versions.end())throw HostCallFault("標準串流的 CRT 版本無效");
        const auto self=call(0);
        const auto slot=GuestAddress{self+msvcp_ios::standard_slot({p,ver})};
        memory.check(slot,p,Access::Write);
        memory.store(slot,static_cast<std::uint8_t>(p*8),msvcp100_->add_standard(ver,self));
        call.return_to(state,0);return {};
    }
    if(service.family=="x64arm.msvc" && service.symbol=="AllocateIosNode"){
        if(const auto node=allocate_heap(memory,call(0)))call.return_to(state,node);
        else throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);
        return {};
    }
    if(service.family=="x64arm.msvc" && service.symbol=="RaiseIosFailure")
        return change_msvc_ios_exception(state,memory,service,static_cast<unsigned>(call(0)),static_cast<unsigned>(call(1)),call(2)!=0,msvcp100_->error_categories[2]);
    if(service.family=="x64arm.msvc" && service.symbol=="ThrowCtypeError"){
        throw_msvc_exception(state,memory,service,call(0)?MsvcExceptionKind::RuntimeError:MsvcExceptionKind::BadAlloc);
        return {};
    }
#include "msvcp_numeric_category_host.inc"
#include "msvcp_messages_host.inc"
#include "msvcp_money_punctuation_host.inc"
    if(service.family=="x64arm.msvc" && (service.symbol=="WithMoneyOutput" || service.symbol=="WithMoneyInput")){
        Operation op;op.service=service;op.kind="money_field";op.money_input=service.symbol=="WithMoneyInput";
        op.stream_version=static_cast<unsigned>(call(0));op.number_kind=static_cast<unsigned>(call(1));
        if((!msvcp_money::modern(op.stream_version) && msvcp_classic::row(op.stream_version)>=5) ||
           op.number_kind>=(op.stream_version==60?2U:3U))
            throw HostCallFault("貨幣 facet 的版本或字元類別無效");
        op.output=call(2);op.ios=call(3);op.numeric_value.value=call(4)&1;op.input_value=call(5);
        op.element=op.number_kind?2:1;
        const auto token=msvcp100_->next++;msvcp100_->operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
#include "msvcp_num_integer_host.inc"
    if(service.family=="x64arm.msvc" && service.symbol=="LookupCtype"){
        // 呼叫端持有客體 CRT locale 鎖及 _Locimp 參考，回傳後先釋放兩者再傳遞配置／名稱錯誤。
        const unsigned ver=static_cast<unsigned>(call(0)),kind=static_cast<unsigned>(call(1));
        if((ver!=100 && ver!=110 && ver!=120 && ver!=140) || kind>=3)throw HostCallFault("未知的 ctype 版面");
        const auto imp=call(2);
        const Layout layout(x86_,ver>=110,kind?2U:1U,false,ver<140,ver);
        const auto bits=static_cast<std::uint8_t>(8*layout.p);
        const auto ptr=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
        auto& s=*msvcp100_;
        auto& runtime=s.runtimes[layout.variant()];
        const auto id_cell=msvcp_ctype_id(ver,kind);
        const auto count=ver<=110?builtin_constant_address(ver==100?"msvcp100.dll":"msvcp110.dll",msvcp_locale_ids::counter):GuestAddress{runtime.id_count14};
        const auto id=msvcp_locale_ids::facet_id(memory,id_cell,count,bits);
        const auto facet_at=[&](std::uint64_t source){
            return id<ptr(source+3*layout.p)?ptr(ptr(source+2*layout.p)+id*layout.p):std::uint64_t{};
        };
        auto facet=facet_at(imp);
        if(!facet && memory.load(GuestAddress{imp+4*layout.p+4},8)){
            const auto global=ver==100?s.global:ver==110?s.stream_global11:runtime.global14;
            if(global && global!=imp)facet=facet_at(global);
        }
        if(!facet){
            auto& lazy=s.lazy_ctype[ver==100?0:ver==110?1:ver==120?2:3][kind];
            if(!lazy){
                try{
                    const auto name=ptr(imp+4*layout.p+8);
                    const auto text=name?ansi_to_utf16(read_ansi(memory,name,4095)):std::u16string{u"C"};
                    const auto category=text==u"*"?std::optional<CrtLocaleCategory>{current_crt_locale(state,memory).categories[2]}:windows_crt_locale(text);
                    if(!category){call.return_to(state,1);return {};}
                    lazy=create_msvcp_ctype(state,memory,ver,kind,*category,1);
                }catch(const std::bad_alloc&){call.return_to(state,0);return {};}
            }
            facet=lazy;
        }
        call.return_to(state,facet);return {};
    }
    if(service.family==msvcp_stringbuf::stream_delete[!x86_]){
        const unsigned p=x86_?4U:8U,ver=msvcp_detail::stream_version(service.symbol);
        const auto bits=static_cast<std::uint8_t>(8*p);
        const auto ios=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const auto vt=memory.load(GuestAddress{ios},bits);
        const auto tables=msvcp_stringbuf::own_tables(service.symbol);
        const unsigned units=msvcp_stringbuf::unit_count(ver);
        unsigned index=units;
        while(index<tables.size() && builtin_constant_address(service.symbol,tables[index]).value!=vt)++index;
        if(index==tables.size())throw HostCallFault("字串串流刪除入口收到無效的虛擬表");
        const auto owner=static_cast<msvcp_stringbuf::Owner>(index/units);
        const auto distance=msvcp_stringbuf::ios_offset(owner,ver,p);
        const auto root=ios-distance;
        const auto stride=distance+msvcp_ios::Layout{p,ver}.fill()+p;
        const auto flags=call(unsigned(!x86_));
        const auto n=(flags&2U)?memory.load(GuestAddress{root-p},bits):1;
        if(n>GuestMemory::maximum_capacity/stride)throw HostCallFault("字串串流陣列長度超出客體範圍");
        if(n)memory.check(GuestAddress{root},static_cast<std::size_t>(n*stride),Access::Write);
        const auto& table=tables[index];
        const auto name="??_D"+table.substr(4,table.size()-7)+(x86_?"QAEXXZ":"QEAAXXZ");
        Operation op;op.service=service;op.kind="stringbuf_vector";op.object=root;op.limit=n;
        op.output=flags;op.count=stride;op.stream_table=resolve(service.symbol,name).value;
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const int unit=msvcp_stringbuf::deleting_unit(service.family,x86_);unit>=0){
        const auto ver=msvcp_detail::stream_version(service.symbol);
        const unsigned p=x86_?4U:8U;
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const auto flags=call(unsigned(!x86_));
        const unsigned stride=msvcp_stringbuf::buffer_size(ver,p);
        const auto n=(flags&2U)?memory.load(GuestAddress{self-p},static_cast<std::uint8_t>(8*p)):1;
        if(n>GuestMemory::maximum_capacity/stride)throw HostCallFault("字串緩衝區陣列長度超出客體範圍");
        if(n)memory.check(GuestAddress{self},static_cast<std::size_t>(n*stride),Access::Write);
        const auto vt=msvcp_stringbuf::tables[static_cast<unsigned>(unit)];
        const auto name="??1"+std::string(vt.substr(4,vt.size()-7))+(x86_?"UAE@XZ":"UEAA@XZ");
        Operation op;op.service=service;op.kind="stringbuf_vector";op.object=self;op.limit=n;
        op.output=flags;op.count=stride;op.stream_table=resolve(service.symbol,name).value;
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(service.family==msvcp_legacy_ios::deleters[!x86_] || service.family==msvcp_basic_ios::deleters[!x86_]){
        const unsigned p=x86_?4:8,ver=msvcp_detail::stream_version(service.symbol);
        const auto bits=static_cast<std::uint8_t>(8*p);
        const auto object=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        Operation op;op.service=service;op.service.family=service.symbol;op.modern=ver>=110;op.kind="destroy_ios";
        op.object=object;op.final_result=object;op.output=call(unsigned(!x86_));
        if(op.output&2U){
            const auto n=memory.load(GuestAddress{object-p},bits);
            const msvcp_ios::Layout layout{p,ver};
            const auto stride=service.family==msvcp_basic_ios::deleters[!x86_]?msvcp_basic_ios::stride(layout):layout.buffer();
            if(n>GuestMemory::maximum_capacity/stride)throw HostCallFault("ios_base 陣列長度超出客體範圍");
            if(n)memory.check(GuestAddress{object},static_cast<std::size_t>(n*stride),Access::Write);
            for(auto i=n;i>0;--i)op.objects.push_back(object+(i-1)*stride);
        }else op.objects.push_back(object);
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    const auto version=msvcp_detail::stream_version(service.family);
    if(const auto* entry=msvcp_stringbuf::find(service.family,service.symbol,x86_);entry && msvcp_stringbuf::constructing(entry->method)){
        using msvcp_stringbuf::Method;
        const unsigned p=x86_?4U:8U,unit=entry->width==1?0U:entry->name.find("@GU?$char_traits@")!=std::string::npos?1U:2U;
        const auto arg=[&](unsigned i){return call(i+unsigned(!x86_));};
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        memory.check(GuestAddress{self},msvcp_stringbuf::ios_offset(entry->owner,version,p),Access::Write);
        Operation op;op.service=service;op.kind="stringbuf_construct";op.element=entry->width;op.object=self;
        const auto table=builtin_constant_address(service.family,msvcp_stringbuf::tables[unit]);
        if(!memory.mapped(table)){
            std::vector<std::uint64_t> created;
            load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(service.family),0,created,{},&state);
        }
        op.stream_table=table.value;
        const auto mode=entry->method==Method::ConstructDefault?3U:static_cast<unsigned>(arg(entry->method==Method::ConstructString?1U:0U));
        op.string_constructor=entry;
        op.buffer=self+msvcp_stringbuf::offset(entry->owner,p);
        if(entry->owner!=msvcp_stringbuf::Owner::Buffer){
            op.kind="stringstream_construct";
            op.owns_virtual_ios=entry->method==Method::ConstructDefault || static_cast<std::uint32_t>(arg(entry->method==Method::ConstructString?2:1));
            const auto character=msvcp_streambuf::unit_codes[unit];
            const auto bits=static_cast<std::uint8_t>(8*p);
            if(op.owns_virtual_ios){
                const auto bind=[&](bool output_side,unsigned offset){
                    const auto vb=builtin_constant_address(service.family,msvcp_stringbuf::vbtable_name(entry->owner,output_side,character));
                    memory.store(GuestAddress{self+offset},bits,vb.value);
                };
                bind(false,0);
                if(entry->owner==msvcp_stringbuf::Owner::Both)bind(true,2*p);
            }
            const auto vb=memory.load(GuestAddress{self},bits);
            op.ios=self+static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(memory.load(GuestAddress{vb+4},32))));
            const auto index=static_cast<unsigned>(entry->owner)*msvcp_stringbuf::unit_count(version)+unit;
            op.stream_argument=builtin_constant_address(service.family,msvcp_stringbuf::own_tables(service.family)[index]).value;
        }
        unsigned requested=mode;
        if(entry->owner==msvcp_stringbuf::Owner::Input)requested=entry->method==Method::ConstructDefault?1U:mode|1U;
        if(entry->owner==msvcp_stringbuf::Owner::Output)requested=entry->method==Method::ConstructDefault?2U:mode|2U;
        op.output=msvcp_stringbuf::mode(version,requested);
        if(entry->method==Method::ConstructString){
            MsvcpStringMemory mem{*this,memory,state,p,entry->width,x86_?UINT32_MAX:UINT64_MAX};
            const auto input=[&](const auto& string){op.stream_source=string.data();op.limit=string.size();};
            if(version==60)input(msvcp_string_storage::String<true,MsvcpStringMemory>{mem,arg(0)});
            else input(msvcp_string_storage::String<false,MsvcpStringMemory>{mem,arg(0)});
        }
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const auto* entry=msvcp_stringbuf::find(service.family,service.symbol,x86_);
       entry && (entry->method==msvcp_stringbuf::Method::Destroy || entry->method==msvcp_stringbuf::Method::DestroyVirtual)){
        const unsigned p=x86_?4:8;
        const auto bits=static_cast<std::uint8_t>(8*p);
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const bool complete=entry->method==msvcp_stringbuf::Method::DestroyVirtual;
        // 普通串流解構入口收到已依靜態類別調整的 this；完整解構入口則收到根物件。
        const auto root=complete || entry->owner==msvcp_stringbuf::Owner::Buffer?self:
            self-msvcp_stringbuf::ios_offset(entry->owner,version,p);
        Operation op;op.service=service;op.kind="stringbuf_destroy";op.element=entry->width;
        op.buffer=root+msvcp_stringbuf::offset(entry->owner,p);
        if(complete){
            const auto vb=memory.load(GuestAddress{root},bits);
            const auto displacement=static_cast<std::int32_t>(memory.load(GuestAddress{vb+4},32));
            op.objects.push_back(root+static_cast<std::uint64_t>(static_cast<std::int64_t>(displacement)));
        }
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const auto* e=msvcp_stream_number::find(service.family,service.symbol,x86_)){
        Operation op;op.service=service;op.number_member=e;op.kind=e->input()?"number":"ostream_insert_number";
        op.modern=version>=110;op.element=e->type->kind?2:1;
        const auto l=msvcp_detail::abi(x86_,service,op.modern,op.element);
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*l.p)};
        op.object=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        op.ios=op.object+static_cast<std::uint64_t>(static_cast<std::int64_t>(mem.count(mem.pointer(op.object)+4)));
        op.buffer=mem.pointer(op.ios+l.ios_size);
        op.count=call(unsigned(!x86_));
        const auto code=e->overload->code;
        if(e->input())op.output=op.count;
        else if(code=="M" || code=="N" || code=="O"){
            if(!x86_){
                op.count=0;
                for(unsigned i=0;i<(code=="M"?4U:8U);++i)op.count|=std::uint64_t(state.xmm[1][i])<<(i*8);
            }
            if(code=="M")op.count=std::bit_cast<std::uint64_t>(static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(op.count))));
        }
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const auto* e=msvcp_stream_position::find(service.family,service.symbol,x86_)){
        using msvcp_stream_position::Method;
        Operation op;op.service=service;op.position=e;op.modern=version>=110;op.element=e->kind?2:1;
        const auto l=msvcp_detail::abi(x86_,service,op.modern,op.element);
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(l.p*8)};
        const unsigned first=unsigned(!x86_);
        op.object=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        op.ios=op.object+static_cast<std::uint64_t>(static_cast<std::int64_t>(mem.count(mem.pointer(op.object)+4)));
        op.buffer=mem.pointer(op.ios+l.ios_size);
        if(e->input && e->method!=Method::Tell){
            const auto flags=static_cast<unsigned>(mem.count(op.ios+l.state));
            op.failure_bits=msvcp_ios::change_state(mem,op.ios,{l.p,version},msvcp_ios::Change::ClearStream,flags&~1U).exception;
        }
        if(e->method==Method::Tell)op.output=call(first);
        else if(!op.failure_bits){
            std::array<std::uint8_t,sizeof(msvcp_streambuf::Position)> argument{};
            if(e->method==Method::Position)memory.read(GuestAddress{x86_?state.reg(Gpr::Rsp)+4:call(first)},argument);
            op.scratch=allocate_heap(memory,e->method==Method::Position?64:24);
            if(!op.scratch){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
            if(e->method==Method::Position)memory.write(GuestAddress{op.scratch+32},argument);
            else{op.output=call(first);op.limit=call(first+1);}
        }
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const auto* e=msvcp_istream_get::find(service.family,service.symbol,x86_)){
        using msvcp_istream_get::Method;
        const unsigned p=x86_?4U:8U,first=unsigned(!x86_);
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
        Operation op;op.service=service;op.input=e;op.modern=version>=110;op.element=e->kind?2:1;
        op.object=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const auto displacement=static_cast<std::int32_t>(memory.load(GuestAddress{mem.pointer(op.object)+4},32));
        op.ios=op.object+static_cast<std::uint64_t>(static_cast<std::int64_t>(displacement));
        op.kind=e->method==Method::Peek?"peek":e->array()?"getline":e->method==Method::Buffer?"istream_buffer":"istream_get";
        op.keep_delimiter=e->method==Method::Array || e->method==Method::Buffer;
        if(e->backs_up())op.kind="putback";
        if(e->block_read())op.kind=e->readsome()?"readsome":"istream_read";
        if(e->method==Method::Ignore){
            op.kind="ignore";
            op.delimiter=call(first+1)&(e->kind?0xffffU:UINT32_MAX);
        }else if(!e->scalar() && e->method!=Method::Unget)op.output=call(first);
        if(e->block_read())op.read_capacity=e->bounded()?call(first+1):x86_?UINT32_MAX:UINT64_MAX;
        if(e->array() || e->block_read() || e->method==Method::Ignore){
            const auto n=call(e->method==Method::Ignore?first:first+1+unsigned(e->bounded()));
            op.limit=n<=(x86_ && version<100?std::uint64_t{INT32_MAX}:std::uint64_t{INT64_MAX})?n:0;
        }else if(e->method==Method::Buffer)op.limit=op.output;
        if(e->widen.empty() && (e->array() || e->method==Method::Buffer))
            op.delimiter=call(first+(e->array()?2:1))&(e->kind?0xffffU:0xffU);
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const auto* entry=msvcp_istream_manip::find(service.family,service.symbol,x86_)){
        using msvcp_istream_manip::Method;
        if(entry->output_function()){
            const auto base=msvcp90_string::image_address(x86_);
            const auto address=base+runtime_.builtin_images.at(base).export_names.at(entry->body);
            const auto stream=call(0);
            start_callbacks(state,memory,{{address,{stream}}},Continuation::Return,stream);
            return {};
        }
        const unsigned p=x86_?4U:8U;
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
        Operation op;op.service=service;op.manipulator=entry;op.modern=version>=110;op.element=entry->unit?2:1;
        op.kind=entry->method==Method::Whitespace?"istream_ws":entry->method==Method::MemberPut?"ostream_put":"ostream_flush";
        if(entry->method==Method::InputSuffix){call.return_to(state,0);return {};}
        if(entry->method==Method::InputPrefix){op.kind="input_prefix";op.skip=!(call(unsigned(!x86_))&255U);}
        if(entry->method==Method::OutputPrefix)op.kind="output_prefix";
        if(entry->method==Method::OutputSuffix)op.kind="ostream_suffix";
        if(entry->method==Method::MemberSync)op.kind="istream_sync";
        if(entry->method==Method::MemberWrite){
            op.kind="ostream_write";op.output=call(unsigned(!x86_));
            const auto n=call(unsigned(!x86_)+1);
            op.limit=n<=(x86_ && version<100?std::uint64_t{INT32_MAX}:std::uint64_t{INT64_MAX})?n:0;
        }
        if(entry->transfer()){
            op.kind=entry->method==Method::ExtractBuffer?"istream_buffer":"ostream_buffer";
            op.limit=call(unsigned(!x86_));
        }
        if(entry->method==Method::MemberPut)op.output=call(unsigned(!x86_))&(entry->unit?0xffffU:0xffU);
        op.object=entry->member() && x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const auto displacement=static_cast<std::int32_t>(memory.load(GuestAddress{mem.pointer(op.object)+4},32));
        op.ios=op.object+static_cast<std::uint64_t>(static_cast<std::int64_t>(displacement));
        op.buffer=mem.pointer(op.ios+msvcp_ios::Layout{p,version}.buffer());
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const auto* entry=msvcp_ios_locale::find(service.family,service.symbol,x86_)){
        const unsigned p=x86_?4U:8U;
        const auto bits=static_cast<std::uint8_t>(8*p);
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0),out=call(unsigned(!x86_));
        const msvcp_streambuf::HostMemory mem{memory,bits};
        const unsigned offset=version==140?p:0;
        memory.check(GuestAddress{out},p+offset,Access::Write);
        if(entry->name==msvcp_ios_locale::get(x86_)){
            const auto holder=msvcp_ios::format_locale(mem,self,{p,version});
            const auto imp=mem.pointer(holder+offset);
            if(offset)mem.put_pointer(out,0);
            mem.put_pointer(out+offset,imp);
            if(version<110){
                msvcp_streambuf::adjust_legacy_reference(mem,imp,true);
                call.return_to(state,out);return {};
            }
            GuestCallback cb{mem.pointer(mem.pointer(imp)+p),{imp}};
            cb.x86_register_arguments=x86_?1:0;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
            start_callbacks(state,memory,{std::move(cb)},Continuation::Return,out);return {};
        }
        Operation op;op.kind="ios_imbue";op.service=service;op.modern=version>=110;
        op.ios_locale=entry;op.object=self;op.output=out;op.stream_argument=call(1+unsigned(!x86_));
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const auto* entry=msvcp_basic_ios::find(service.family,service.symbol,x86_)){
        using msvcp_basic_ios::Method;
        if(entry->method==Method::Displacement){call.return_to(state,0);return {};}
        const unsigned p=x86_?4U:8U;
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const auto arg=[&](unsigned i){return call(i+unsigned(!x86_));};
        const msvcp_ios::Layout layout{p,version};
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
        const auto table=builtin_constant_address(entry->dll,msvcp_basic_ios::tables[entry->kind]);
        const unsigned width=entry->kind?2:1;
        if(entry->method==Method::Default || entry->method==Method::Copy){
            if(entry->method==Method::Copy){
                const auto source=arg(0);
                msvcp_ios::construct_copy(mem,self,source,layout,[&](auto facet){msvcp_streambuf::adjust_legacy_reference(mem,facet,true);});
                msvcp_ios::after_copyfmt(mem,self,source,layout,msvcp_ios::CopyFormat::AssignTyped,width);
                mem.put_pointer(self,table.value);
            }else msvcp_basic_ios::construct_default(mem,self,layout,width,table.value);
            call.return_to(state,self);return {};
        }
        Operation op;op.service=service;op.modern=version>=110;op.element=width;op.object=self;
        op.typed_ios=entry;
        if(entry->method==Method::Destroy){
            op.kind="destroy_ios";op.objects={self};
        }else if(entry->method==Method::Widen || entry->method==Method::Narrow){
            op.kind="basic_ios_convert";op.stream_argument=arg(0);
            if(entry->method==Method::Narrow)op.output=arg(1);
        }else{
            op.kind="basic_ios_init";op.buffer=arg(0);
            op.owns_virtual_ios=entry->method!=Method::Init;
            if(op.owns_virtual_ios)mem.put_pointer(self,table.value);
            op.stream_argument=entry->method!=Method::Buffer && static_cast<std::uint8_t>(arg(1))!=0;
        }
        auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const auto* entry=msvcp_ios_base::find(service.family,service.symbol,x86_)){
        using msvcp_ios_base::Method;
        auto& shared=*msvcp100_;
        const unsigned p=x86_?4U:8U;
        const auto self=x86_ && !entry->stat?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const msvcp_ios::Layout layout{p,version};
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
        const auto table=builtin_constant_address(service.family,msvcp_legacy_ios::table);
        if(entry->method==Method::Default || entry->method==Method::Copy){
            if(entry->method==Method::Copy){
                const auto source=call(unsigned(!x86_));
                msvcp_ios::construct_copy(mem,self,source,layout,[&](auto facet){msvcp_streambuf::adjust_legacy_reference(mem,facet,true);});
            }
            mem.put_pointer(self,table.value);
            call.return_to(state,self);return {};
        }
        const auto standard=msvcp_ios::standard_slot(layout);
        if(entry->method==Method::Add){
            memory.check(GuestAddress{self+standard},p,Access::Write);
            const auto acquire=version==60?(x86_?"??0_Lockit@std@@QAE@XZ":"??0_Lockit@std@@QEAA@XZ"):
                (x86_?"??0_Lockit@std@@QAE@H@Z":"??0_Lockit@std@@QEAA@H@Z");
            const auto release=x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ";
            const auto image=msvcp90_string::image_address(x86_);
            const auto wrapper=image+runtime_.builtin_images.at(image).export_names.at("ios_base_register_locked");
            GuestCallback cb{wrapper,{self,version,resolve(service.family,acquire).value,resolve(service.family,release).value}};
            start_callbacks(state,memory,{std::move(cb)},Continuation::Return,0);return {};
        }
        if(entry->method==Method::Init){
            memory.check(GuestAddress{self},layout.buffer(),Access::Write);
            mem.put_pointer(self+standard,0);
            mem.put_count(self+layout.state(),0);mem.put_count(self+layout.state()+4,0);mem.put_count(self+layout.flags(),0x201);
            mem.put_number(self+layout.precision(),layout.count_bytes(),6);mem.put_number(self+layout.width(),layout.count_bytes(),0);
            mem.put_pointer(self+msvcp_ios::word_head(layout),0);mem.put_pointer(self+msvcp_ios::event_head(layout),0);
            mem.put_pointer(self+layout.locale(),0);
            const auto loc=version==60?self+layout.locale():allocate_heap(memory,version==140?2*p:p);
            if(!loc){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
            GuestCallback init;
            if(version<=110){
                const auto ctor=version>=100?resolve(msvcp_classic::compact_default,service.family):
                    resolve(service.family,x86_?"??0locale@std@@QAE@XZ":"??0locale@std@@QEAA@XZ");
                init.target=ctor.value;init.arguments={loc};init.x86_register_arguments=x86_ && version<100?1U:0U;
            }else{
                auto& runtime=shared.runtimes[version==120];
                const auto imp=runtime.global14?runtime.global14:runtime.classic14;
                mem.put_pointer(loc,0);mem.put_pointer(loc+(version==140?p:0),imp);
                init.target=mem.pointer(mem.pointer(imp)+p);init.arguments={imp};init.x86_register_arguments=x86_?1U:0U;
                init.exception_policy=GuestExceptionPolicy::NoexceptCpp;
            }
            Operation op;op.service=service;op.modern=version>=110;op.kind="ios_base_init";op.object=self;op.output=loc;
            op.callback=1;
            if(version<=110)init.exception_policy=GuestExceptionPolicy::CaptureCpp;
            const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
            start_callbacks(state,memory,{std::move(init)},Continuation::Msvcp100Operation,token);return {};
        }
        Operation op;op.service=service;op.modern=version>=110;op.kind="destroy_ios";op.object=self;op.objects.push_back(self);
        op.skip=entry->method==Method::Cleanup;
        const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    const auto flush_standard=[&](std::string_view dll,unsigned kind){
        Operation op;op.service=service;op.modern=msvcp_detail::stream_version(dll)>=110;op.element=kind?2:1;op.kind="ios_init_flush";
        const auto order=kind?std::array{0U,1U,2U}:std::array{1U,2U,0U};
        const bool direct=dll=="msvcp60.dll";
        if(direct && kind)kind=1;
        for(const auto i:order){
            const auto& stream=msvcp_standard_outputs::at(kind,i);
            op.objects.push_back(builtin_constant_address(dll,direct?stream.object:stream.pointer(x86_)).value);
        }
        const auto flush="?flush@"+msvcp_iostream::scope(msvcp_iostream::Owner::Output,kind)+(x86_?"QAEAAV12@XZ":"QEAAAEAV12@XZ");
        op.stream_argument=resolve(dll,flush).value;
        const auto token=msvcp100_->next++;msvcp100_->operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
    };
    if(const auto* e=msvcp_standard_init::find(version,service.symbol,x86_)){
        using msvcp_standard_init::Op;
        if(e->op==Op::Assign){call.return_to(state,x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0));return {};}
        const auto base=msvcp_iostream::image_address(x86_);
        const auto table=base+runtime_.builtin_images.at(base).export_names.at("standard_init_cells");
        const auto slot=static_cast<unsigned>(std::ranges::find(msvcp_ios_words::versions,version)-msvcp_ios_words::versions.begin());
        const unsigned p=x86_?4U:8U;
        const GuestAddress counter{memory.load(GuestAddress{table+(slot*3+e->kind)*p},static_cast<std::uint8_t>(8*p))};
        if(e->op==Op::Counter){call.return_to(state,counter.value);return {};}
        const auto value=static_cast<std::uint32_t>(memory.load(counter,32));
        if(e->op==Op::Destroy || e->op==Op::StaticDestroy){
            memory.store(counter,32,value-1);
            if(value==1)return flush_standard(service.family,e->kind);
            call.return_to(state,0);return {};
        }
        memory.store(counter,32,static_cast<std::int32_t>(value)<0?1U:value+1);
        const auto result=e->op==Op::StaticConstruct?0:x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        call.return_to(state,result);return {};
    }
    if(const auto* entry=msvcp_ios_words::find(version,service.symbol,x86_)){
        using msvcp_ios_words::Method;
        const unsigned p=x86_?4U:8U;
        if(entry->method==Method::Index || entry->method==Method::Allocate){
            const auto cell=builtin_constant_address(service.family,msvcp_ios_words::index);
            call.return_to(state,entry->method==Method::Index?cell.value:memory.atomic_rmw(cell,32,GuestMemory::AtomicRmw::Add,1));
            return {};
        }
        const auto self=x86_ && !entry->cdecl?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const auto arg=[&](unsigned i){return call(i+unsigned(!x86_ || entry->cdecl));};
        const msvcp_ios::Layout l{p,version};
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
        const auto alloc=[&](unsigned size){return allocate_heap(memory,size);};
        if(entry->method==Method::Call || entry->method==Method::Tidy){
            Operation op;op.kind="ios_word_events";op.service=service;op.modern=version>=110;
            op.object=self;op.skip=entry->method==Method::Tidy;op.output=op.skip?0:arg(0);
            op.ios_node=mem.pointer(self+msvcp_ios::event_head(l));
            const auto token=msvcp100_->next++;msvcp100_->operations.emplace(token,std::move(op));
            return resume_msvcp100(state,memory,token,0);
        }
        if(entry->method==Method::Register){
            if(msvcp_ios::register_event(mem,self,l,arg(0),static_cast<unsigned>(arg(1)),alloc))call.return_to(state,0);
            else throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);
            return {};
        }
        const auto node=msvcp_ios::find_word(mem,self,l,static_cast<unsigned>(arg(0)),alloc);
        if(node)call.return_to(state,node+(entry->method==Method::Integer?p+4:entry->method==Method::Pointer?p+8:0U));
        else throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);
        return {};
    }
    const bool format_bridge=service.family=="x64arm.msvc" && service.symbol=="CopyIosFormat";
    const auto* format_member=msvcp_streambuf::member_binding(version,service.symbol);
    if(format_bridge || (format_member && format_member->copy_format!=msvcp_ios::CopyFormat::None)){
        const unsigned ver=format_bridge?static_cast<unsigned>(call(2)):version;
        if(format_bridge && std::ranges::none_of(msvcp_lockit::modules,[&](const auto& dll){return !dll.managed && dll.version==ver;}))
            throw HostCallFault("格式複製的執行階段版本無效");
        const unsigned p=x86_?4U:8U,width=format_bridge?1:msvcp_detail::element(service);
        const auto target=format_bridge?call(0):x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const auto source=format_bridge?call(1):call(unsigned(!x86_));
        const auto op_kind=format_bridge?msvcp_ios::CopyFormat::Base:format_member->copy_format;
        if(target==source){call.return_to(state,target);return {};}
        const msvcp_streambuf::HostMemory mem{memory,static_cast<std::uint8_t>(8*p)};
        const msvcp_ios::Layout layout{p,ver};
        msvcp_ios::before_copyfmt(mem,target,source,layout,op_kind,width);
        Operation op;op.service=service;op.element=width;op.stream_version=ver;op.copy_format=op_kind;
        op.kind="ios_copyfmt";op.object=target;op.limit=source;
        const auto token=msvcp100_->next++;msvcp100_->operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const auto* entry=format_member;entry && (entry->ios_accessor!=msvcp_ios::Accessor::None || entry->ios_change!=msvcp_ios::Change::None || entry->ios_transfer!=msvcp_ios::Transfer::None)){
        const unsigned p=x86_?4U:8U;
        const msvcp_streambuf::HostMemory access{memory,static_cast<std::uint8_t>(8*p)};
        const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
        const auto count=entry->parameters-unsigned(!x86_);
        const auto value=count?call(unsigned(!x86_)):0;
        const msvcp_ios::Layout layout{p,version};
        if(entry->ios_transfer!=msvcp_ios::Transfer::None){
            msvcp_ios::transfer(access,self,value,layout,entry->ios_transfer,msvcp_detail::element(service));
            call.return_to(state,self);
        }else if(entry->ios_change!=msvcp_ios::Change::None){
            const auto argument=service.symbol.ends_with("XF@Z")?static_cast<std::uint16_t>(value):value;
            const auto result=msvcp_ios::change_state(access,self,layout,entry->ios_change,argument);
            if(result.exception){
                const bool rethrow=count==2 && static_cast<std::uint8_t>(call(1+unsigned(!x86_)))!=0;
                return change_msvc_ios_exception(state,memory,service,version,result.exception,rethrow,msvcp100_->error_categories[2]);
            }
            call.return_to(state,result.previous);
        }else if(entry->ios_accessor==msvcp_ios::Accessor::InputCount){
            call.return_to(state,msvcp_ios::input_count(access,self,layout),layout.count_bytes()==8);
        }else if(msvcp_ios::formatting(entry->ios_accessor)){
            const auto mask=count==2?static_cast<unsigned>(call(1+unsigned(!x86_))):0;
            const auto result=msvcp_ios::format(access,self,layout,entry->ios_accessor,value,mask);
            call.return_to(state,result,msvcp_ios::returns_count(entry->ios_accessor) && layout.count_bytes()==8);
        }else call.return_to(state,msvcp_ios::access(access,self,layout,msvcp_detail::element(service),entry->ios_accessor,value));
        return {};
    }
#include "msvcp_streambuf_cursor_host.inc"
#include "msvcp_streambuf_lifetime_host.inc"
    auto& s=*msvcp100_;const bool vc11_locale=version==110 && (msvcp_ctype_lifetime::modern_member(version,service.symbol,x86_) || msvcp_locale_ids::locale_query(service.symbol) || msvcp_time_lifetime::output(service.symbol));
    const auto l=vc11_locale?msvcp_detail::abi(x86_,service,true,msvcp_detail::element(service)):msvcp_detail::abi(x86_,service);const auto bits=static_cast<std::uint8_t>(l.p*8);
    auto& m=s.runtimes[l.variant()];const auto* const modern_internal=msvcp_detail::modern_internal(l.variant());
    const auto name=service.symbol;const bool internal=service.family=="internal-msvcp100" || service.family=="internal-msvcp140" || service.family=="internal-msvcp120" || service.family=="internal-msvcp90";
    if(l.modern && !m.global14){m.global14=m.classic14;s.publish_stream_globals(memory,x86_);}
    const auto global=vc11_locale?s.stream_global11:l.modern?m.global14:s.global;
    const auto& tables=m.tables14[l.element==1?0:1];const auto buffer_table=l.modern?tables.buffer:l.legacy?s.buffer_table9[l.element==1?0:1]:l.element==1?s.buffer_table_narrow:s.buffer_table;
    const bool stat=service.caller_cleanup || name.starts_with("?_Getcat@") || name.starts_with("?_Getgloballocale@");
    const auto object=stat?0:x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
    const auto a=[&](unsigned i){return call(i+(!x86_ && !stat?1:0));};
    const auto ptr=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto put=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},bits,value);};
    const auto done=[&](std::uint64_t value,bool wide=false)->std::optional<std::uint32_t>{call.return_to(state,value,wide);return {};};
    const bool prefixed=l.modern || name.starts_with("DStream") || name.starts_with("WStream");
    const auto method=internal?name.substr(prefixed?1:0,name.size()-(prefixed?3:2)):name.substr(1,name.find('@')-1);
    const auto refs=[&](std::uint64_t imp){return memory.load(GuestAddress{imp+l.p},l.reference_bits());};
    const auto put_refs=[&](std::uint64_t imp,std::uint64_t n){memory.store(GuestAddress{imp+l.p},l.reference_bits(),n);};
    const auto virtual_call=[&](std::uint64_t self,unsigned slot,std::vector<std::uint64_t> args)->std::optional<std::uint32_t>{
        args.insert(args.begin(),self);GuestCallback cb{ptr(ptr(self)+l.slot(slot)*l.p),std::move(args)};cb.x86_register_arguments=x86_?1:0;
        start_callbacks(state,memory,{std::move(cb)},Continuation::ReturnCallback);return {};
    };
    // _Cvtvec／_Ctypevec 與 VC11／VC12 的 C 匯出共用 windows_msvcp_runtime.cpp；表配置失敗時退回常駐 classic 表。
    const auto write_cvtvec=[&](std::uint64_t output){msvcp_cvt_vector(state,memory,output);};
    const auto write_ctypevec=[&](std::uint64_t output){msvcp_ctype_vector(state,memory,output);};
    // ctype 的 _Tidy：_Ctypevec＝{碼頁, 表, _Delfl, 語系名稱}；_Delfl>0 以 free、<0 以 delete[] 配置（兩者都是本執行階段的堆積），語系名稱以 free。
    // 釋放後把 _Delfl 與名稱清零，避免解構與刪除重複釋放。
    const auto tidy_msvcp_ctype=[&](std::uint64_t facet){
        msvcp_ctype_lifetime::tidy_modern(msvcp_streambuf::HostMemory{memory,bits},facet,l.p,m.ctype_masks14,
            [&](std::uint64_t resource){(void)free_heap(memory,resource,state);});
        s.facet_locales.erase(facet);
    };
    if(!internal && name.starts_with('_')){
        // C 匯出：x64 浮點引數在與參數序相同的 XMM，Win32 cdecl 在堆疊；回傳值分別走 XMM0 與 x87 ST(0)。
        if(name=="_Lock_shared_ptr_spin_lock"){
            // 協調者上的旗標只由這對匯出存取；被占用時讓出客體執行緒再試，不佔住宿主服務。
            if(!s.shared_ptr_locked){s.shared_ptr_locked=true;return done(0);}
            Operation op;op.service=service;op.modern=true;op.element=1;op.kind="shared_ptr_lock";
            const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
        }
        if(name=="_Unlock_shared_ptr_spin_lock"){s.shared_ptr_locked=false;return done(0);}
        throw HostCallFault("未知 STL C 匯出");
    }
    if(const auto* e=msvcp_string_stream::find(service.family,name,x86_)){
        Operation op;op.service=service;op.string_field=e;op.object=call(0);op.output=call(1);op.element=e->kind?2:1;
        op.ios=op.object+static_cast<std::uint64_t>(static_cast<std::int64_t>(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{ptr(op.object)+4},32)))));
        op.buffer=ptr(op.ios+l.ios_size);
        op.kind=e->output()?"ostream_string":"istream_string";
        if(e->method==msvcp_string_stream::Method::Delimited)op.delimiter=call(2);
        const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
    }
    if(l.legacy && msvcp90_stream::complex_stream(name)){
        Operation op;
        op.service=service;op.object=a(0);op.output=a(1);op.element=l.element;
        const auto displacement=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{ptr(op.object)+4},32)));
        op.ios=op.object+static_cast<std::uint64_t>(static_cast<std::int64_t>(displacement));op.buffer=ptr(op.ios+l.ios_size);
        const bool input=name.find("?$basic_istream@")!=name.npos;
        op.numeric_value={name.find("?$complex@M@")!=name.npos?msvcp_detail::NumberType::Floating32:msvcp_detail::NumberType::Floating64,0,l.p};
        op.numeric_punctuation=legacy_stream_punctuation(memory,l,op.ios,s.global);
        op.kind=input?"complex_input":"ostream_complex";
        const auto token=s.next++;s.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
#include "msvcp90_file_handlers.inc"
    if(method=="FacetRetire"){
        Operation op;op.service=service;op.modern=true;op.element=l.element;op.kind="retire_facet";op.object=a(0);
        const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
    }
    if(method=="LocaleUnlock"){
        GuestCallback callback{resolve("msvcp140.dll",x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ").value,{a(0)}};
        callback.x86_register_arguments=x86_?1:0;callback.exception_policy=GuestExceptionPolicy::NoexceptCpp;
        start_callbacks(state,memory,{std::move(callback)},Continuation::ReturnZeroFreeHeap,a(0));return {};
    }
    if(l.modern && method=="_Setgloballocale"){
        m.global14=a(0);s.publish_stream_globals(memory,x86_);
        return done(0);
    }
    if(l.modern && method=="global" && name.find("@locale@")!=name.npos){
        memory.check(GuestAddress{a(0)},l.locale_size(),Access::Write);const auto replacement=ptr(a(1)+l.locale_pointer());
        if(!replacement)throw HostCallFault("STL 全域 locale 來源為空");memory.check(GuestAddress{replacement},x86_?32:56,Access::Read);
        Operation op;op.service=service;op.modern=true;op.element=1;op.kind="global_locale";op.object=replacement;op.output=a(0);op.locale_lock_storage=allocate_heap(memory,16);
        if(!op.locale_lock_storage){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
        memory.fill(GuestAddress{op.locale_lock_storage},0,16);const auto token=s.next++;
        try{s.operations.emplace(token,std::move(op));}catch(...){(void)free_heap(memory,op.locale_lock_storage,state);throw;}return resume_msvcp100(state,memory,token,0);
    }
#include "msvcp_legacy_codecvt_host.inc"
#include "msvcp_numpunct_lifetime_host.inc"
    const bool numeric_punct=name.find("numpunct@")!=name.npos || name.find("numpunct_byname@")!=name.npos;
    const bool numeric_put=name.find("num_put@")!=name.npos;
    // unsigned short 與 wchar_t 共用字元寬度，保留各自的 facet 型別。
    const bool numeric_ushort=name.find("num_put@G")!=name.npos || name.find("numpunct@G")!=name.npos;
    const auto create_numeric_facet=[this,variant=l.variant(),width=l.p](GuestState& cpu,GuestMemory& mem,
            bool punct,unsigned kind,const CrtLocaleCategory& category,bool defaults){
        const auto facet=allocate_heap(mem,(punct?6U:2U)*width);
        if(!facet)throw std::bad_alloc{};
        try{
            initialize_msvcp_numeric_facet(cpu,mem,facet,punct,kind!=0,category,0,defaults,variant);
        }catch(...){
            (void)free_heap(mem,facet,cpu);
            throw;
        }
        if(kind==1){
            const auto& wide=msvcp100_->runtimes[variant].tables14[1];
            mem.store(GuestAddress{facet},static_cast<std::uint8_t>(8*width),punct?wide.numpunct16:wide.num_put16);
        }
        return facet;
    };
    const auto select_category=[this](GuestState& cpu,GuestMemory& mem,std::uint64_t label,unsigned category){
        auto locale=current_crt_locale(cpu,mem);
        const auto text=label?ansi_to_utf16(read_ansi(mem,label,4095)):std::u16string{u"C"};
        if(text!=u"*" && !windows_crt_select_categories(locale,0,text))throw MsvcExceptionKind::RuntimeError;
        return locale.categories[category];
    };
    if(l.modern && (numeric_punct || numeric_put) && (name.starts_with("??0") || (numeric_put && name.starts_with("??_F")))){
        auto category=current_crt_locale(state,memory).categories[4];const bool byname=name.find("numpunct_byname@")!=name.npos,closure=name.starts_with("??_F");
        if(byname){const auto named=windows_crt_locale(ansi_to_utf16(read_ansi(memory,a(0),4095)));if(!named){throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);return {};}category=*named;}
        // refs 位於 byname 名稱或 _Locinfo 之後；預設建構閉包為 refs 0、無回傳值。
        const auto references=closure?0U:static_cast<std::uint32_t>(a(byname || name.find("_Locinfo@")!=name.npos?1:0));
        initialize_msvcp_numeric_facet(state,memory,object,numeric_punct,l.element==2,category,references,false,l.variant());if(byname)put(object,tables.numpunct_byname);if(numeric_ushort)put(object,numeric_punct?tables.numpunct16:tables.num_put16);
        return done(closure?0:object);
    }
    if(l.modern && numeric_put && method=="_Init")return done(0); // num_put::_Init 不從 _Locinfo 載入任何資料。
    if(l.modern && (numeric_punct || numeric_put) && name.starts_with("??1")){
        if(const auto found=s.facet_locales.find(object);found!=s.facet_locales.end()){for(const auto resource:found->second.resources)(void)free_heap(memory,resource,state);s.facet_locales.erase(found);}
        put(object,m.facet_table14);return done(0);
    }
    if(l.modern && (numeric_punct || numeric_put) && method=="_Getcat"){
        if(a(0) && !ptr(a(0))){
            const auto imp=a(1)?ptr(a(1)+l.locale_pointer()):global;
            const auto kind=l.element==1?0U:numeric_ushort?1U:2U;
            memory.check(GuestAddress{a(0)},l.p,Access::Write);
            try{
                const auto category=select_category(state,memory,ptr(imp+4*l.p+8),4);
                put(a(0),create_numeric_facet(state,memory,numeric_punct,kind,category,numeric_punct));
            }catch(const std::bad_alloc&){
                throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};
            }catch(MsvcExceptionKind error){
                throw_msvc_exception(state,memory,service,error);return {};
            }
        }return done(8);
    }
    if(numeric_punct && !internal){
        const auto slot=method=="decimal_point"?3U:method=="thousands_sep"?4U:method=="grouping"?5U:method=="falsename"?6U:method=="truename"?7U:0U;
        if(slot)return virtual_call(object,slot,slot<5?std::vector<std::uint64_t>{}:std::vector<std::uint64_t>{a(0)});
    }
    if(method.starts_with("NumPunct")){
        if(method=="NumPunctDecimal" || method=="NumPunctThousands")return done(memory.load(GuestAddress{object+3*l.p+(method=="NumPunctThousands"?l.element:0U)},l.character_bits()));
        const bool grouping=method=="NumPunctGrouping";const unsigned characters=grouping?1:l.element;
        const auto source=ptr(object+(grouping?2U:method=="NumPunctFalseName"?4U:5U)*l.p),output=a(0);
        std::u16string text;if(characters==2)text=read_utf16(memory,GuestAddress{source},1048576);else{const auto bytes=read_ansi(memory,source,1048576);text.assign(bytes.begin(),bytes.end());}
        const auto inline_capacity=16U/characters-1;memory.check(GuestAddress{output},16+2*l.p,Access::Write);std::uint64_t storage=0;
        if(text.size()>inline_capacity){storage=allocate_heap(memory,(text.size()+1)*characters);if(!storage)throw std::bad_alloc();}
        try{memory.fill(GuestAddress{output},0,16+2*l.p);const auto data=storage?storage:output;if(storage)put(output,storage);
            for(std::size_t i=0;i<text.size();++i)memory.store(GuestAddress{data+i*characters},static_cast<std::uint8_t>(characters*8),text[i]);
            memory.store(GuestAddress{data+text.size()*characters},static_cast<std::uint8_t>(characters*8),0);put(output+16,text.size());put(output+16+l.p,storage?text.size():inline_capacity);
        }catch(...){if(storage)(void)free_heap(memory,storage,state);throw;}return done(output);
    }
    if(numeric_put && method=="put"){
        const auto type=msvcp_number_type(name);using Type=msvcp_detail::NumberType;
        const auto slot=type==Type::Boolean?10U:type==Type::Unsigned32?8U:type==Type::Signed64?7U:type==Type::Unsigned64?6U:type==Type::Floating64?(name.ends_with("O@Z")?4U:5U):type==Type::Pointer?3U:9U;
        std::vector<std::uint64_t> arguments{object};for(unsigned i=0;i<(x86_?6U:5U);++i)arguments.push_back(a(i));
        GuestCallback callback{ptr(ptr(object)+slot*l.p),std::move(arguments)};callback.x86_register_arguments=x86_?1:0;
        callback.wide_arguments=x86_ && (type==Type::Signed64 || type==Type::Unsigned64 || type==Type::Floating64)?64U:0U;
        start_callbacks(state,memory,{std::move(callback)},Continuation::ReturnCallback);return {};
    }
    if(method.starts_with("NumPut") || (numeric_put && method=="do_put")){
        // do_put 匯出與虛擬表的 NumPut* 同一實作；型別取自修飾名的最後一個參數。
        using Type=msvcp_detail::NumberType;const auto type=method=="do_put"?msvcp_number_type(name):method=="NumPutBoolean"?Type::Boolean:method=="NumPutUnsigned32"?Type::Unsigned32:method=="NumPutSigned64"?Type::Signed64:method=="NumPutUnsigned64"?Type::Unsigned64:method=="NumPutDouble" || method=="NumPutLongDouble"?Type::Floating64:method=="NumPutPointer"?Type::Pointer:Type::Signed32;
        Operation op;op.service=service;op.object=object;op.modern=true;op.element=l.element;op.kind="num_put";op.output=a(0);op.ios=a(x86_?3:2);op.limit=a(x86_?4:3);op.count=a(x86_?5:4);
        op.buffer=x86_?a(2):ptr(a(1)+l.p);op.numeric_failed=(x86_?a(1):memory.load(GuestAddress{a(1)},8))&255U;
        op.numeric_value={type,type==Type::Boolean?op.count&255U:op.count,l.p};memory.check(GuestAddress{op.output},2*l.p,Access::Write);
        const auto locale=ptr(op.ios+l.locale),imp=locale?ptr(locale+l.locale_pointer()):global;const auto id=l.element==1?5U:8U;
        op.numeric_punct=ptr(imp+3*l.p)>id?ptr(ptr(imp+2*l.p)+id*l.p):0;
        if(!op.numeric_punct)op.numeric_punct=ptr(ptr(global+2*l.p)+id*l.p);
        const auto ctype_id=l.element==1?1U:6U;op.numeric_ctype=ptr(imp+3*l.p)>ctype_id?ptr(ptr(imp+2*l.p)+ctype_id*l.p):0;
        if(!op.numeric_ctype)op.numeric_ctype=ptr(ptr(global+2*l.p)+ctype_id*l.p);
        for(const auto facet:{object,op.numeric_punct,op.numeric_ctype})if(refs(facet)){if(refs(facet)==UINT32_MAX)throw std::bad_alloc();op.numeric_facets.push_back(facet);}
        op.numeric_format=msvcp_number_format(memory,l,op.ios,static_cast<char16_t>(op.limit));
        op.numeric_allocations.reserve(8);op.scratch=allocate_heap(memory,64);if(!op.scratch)throw std::bad_alloc();memory.fill(GuestAddress{op.scratch},0,64);
        const auto token=s.next++;try{s.operations.emplace(token,std::move(op));}catch(...){(void)free_heap(memory,op.scratch,state);throw;}return resume_msvcp100(state,memory,token,0);
    }
    if(l.modern && (name.find("num_get@")!=name.npos || method.starts_with("NumGet"))){
        // num_get 沒有資料成員：facet 只有 vtable 與參考數，locale 名稱不影響解析（小數點、千分位與 bool 名稱於解析時向 ios_base 的 numpunct 取得）。
        const auto table=l.element==2 && name.find("num_get@G")!=name.npos?tables.num_get16:tables.num_get;
        if(name.starts_with("??0") || name.starts_with("??_F")){
            const bool closure=name.starts_with("??_F");const auto references=closure?0U:static_cast<std::uint32_t>(a(name.find("_Locinfo@")!=name.npos?1U:0U));
            memory.fill(GuestAddress{object},0,2*l.p);put(object,table);memory.store(GuestAddress{object+l.p},32,references);return done(closure?0:object);
        }
        if(name.starts_with("??1")){put(object,m.facet_table14);return done(0);}
        if(method=="_Init")return done(0); // num_get::_Init 不從 _Locinfo 載入任何資料。
        if(method=="_Getcat"){
            if(a(0) && !ptr(a(0))){
                const auto facet=allocate_heap(memory,2*l.p);if(!facet){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
                memory.fill(GuestAddress{facet},0,2*l.p);put(facet,table);put(a(0),facet);
            }
            return done(4); // _X_NUMERIC
        }
        using Type=msvcp_detail::NumberType;
        if(method=="get"){
            // 公開 get 轉給虛擬 do_get（客體衍生 facet 的覆寫也生效）；槽位依參考目標型別。
            const auto slot=name.ends_with("PEAX@Z") || name.ends_with("PAX@Z")?3U:name.ends_with("O@Z")?4U:name.ends_with("_N@Z")?13U:name.ends_with("N@Z")?5U:name.ends_with("M@Z")?6U:
                name.ends_with("_K@Z")?7U:name.ends_with("_J@Z")?8U:name.ends_with("K@Z")?9U:name.ends_with("J@Z")?10U:name.ends_with("I@Z")?11U:name.ends_with("G@Z")?12U:0U;
            if(!slot)throw HostCallFault("未知 num_get::get 型別");
            std::vector<std::uint64_t> arguments{object};for(unsigned i=0;i<(x86_?8U:6U);++i)arguments.push_back(a(i));
            GuestCallback callback{ptr(ptr(object)+slot*l.p),std::move(arguments)};callback.x86_register_arguments=x86_?1:0;
            start_callbacks(state,memory,{std::move(callback)},Continuation::ReturnCallback);return {};
        }
        if(method!="do_get" && !method.starts_with("NumGet"))throw HostCallFault("未知 num_get 成員");
        const auto type=method=="do_get"?msvcp_number_type(name):method=="NumGetPointer"?Type::Pointer:method=="NumGetLongDouble" || method=="NumGetDouble"?Type::Floating64:
            method=="NumGetFloat"?Type::Floating32:method=="NumGetUnsigned64"?Type::Unsigned64:method=="NumGetSigned64"?Type::Signed64:
            method=="NumGetUnsignedLong" || method=="NumGetUnsigned32"?Type::Unsigned32:method=="NumGetUnsigned16"?Type::Unsigned16:method=="NumGetBoolean"?Type::Boolean:Type::Signed32;
        // x64：a(0) 回傳的迭代器、a(1)／a(2) first／last 副本的位址；x86 的迭代器以值傳遞，各占 a(1..2)、a(3..4)。之後為 ios_base、iostate 與目標。
        // 迭代器的 _Got／_Val 只是 sgetc 的快取，解析時直接向 streambuf 前瞻；last 不是結尾迭代器時依 MSVC 的比較規則與 first 立即相等。
        Operation op;op.service=service;op.object=object;op.modern=true;op.element=l.element;op.kind="num_get";op.started=true;
        const unsigned at=x86_?5U:3U;op.output=a(0);op.buffer=x86_?a(1):ptr(a(1));op.limit=x86_?a(3):ptr(a(2));
        op.ios=a(at);op.time_state=a(at+1);op.input_value=a(at+2);op.numeric_value.type=type;
        memory.check(GuestAddress{op.output},2*l.p,Access::Write);memory.check(GuestAddress{op.time_state},4,Access::Write);
        const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
    }
    if(method=="ThrowBadAlloc"){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
    if(method=="generic_category" || method=="system_category" || method=="iostream_category")return done(s.error_categories[method=="generic_category"?0:method=="system_category"?1:2]);
    const bool winerror_string=method=="_Winerror_map" && name.find("@@YAHH@Z")==std::string_view::npos;
    if(method=="_Winerror_map" && !winerror_string)return done(windows_generic_error_condition(static_cast<std::uint32_t>(a(0))).value_or(0));
    // std::_Winerror_message：與 STL 相同以 FormatMessageA（FROM_SYSTEM｜IGNORE_INSERTS）取系統訊息，回傳字元數。
    if(method=="_Winerror_message"){start_callbacks(state,memory,{{resolve("kernel32.dll","FormatMessageA").value,{0x1200,0,a(0)&UINT32_MAX,0,a(1),a(2)&UINT32_MAX,0}}},Continuation::ReturnCallback);return {};}
    if(method=="_Syserror_map" || winerror_string){
        const auto code=winerror_string?windows_generic_error_condition(static_cast<std::uint32_t>(a(0))).value_or(0):static_cast<std::uint32_t>(a(0));
        const auto text=windows_generic_error_message(code);
        if(service.family!="msvcp140.dll" && text=="unknown error")return done(0);
        if(const auto found=s.generic_error_messages.find(text);found!=s.generic_error_messages.end())return done(found->second);
        std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);const auto address=runtime_allocate(memory,bytes);
        s.generic_error_messages.emplace(text,address);return done(address);
    }
    if(method=="_Throw_Cpp_error"){
        // std::_Throw_Cpp_error：以 generic_category 拋出 system_error，訊息為「原因: 錯誤說明」。
        static constexpr std::array<std::pair<std::uint32_t,const char*>,7> codes{{{16,"device or resource busy"},{22,"invalid argument"},
            {3,"no such process"},{12,"not enough memory"},{1,"operation not permitted"},{36,"resource deadlock would occur"},{11,"resource unavailable try again"}}};
        const auto index=static_cast<std::uint32_t>(a(0));if(index>=codes.size())return 3;
        const auto error=codes[index].first;auto text=std::string(codes[index].second)+": "+std::string(windows_generic_error_message(error));
        const auto scratch=allocate_heap(memory,text.size()+1);
        if(scratch){memory.write(GuestAddress{scratch},{reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});memory.store(GuestAddress{scratch+text.size()},8,0);}
        try{throw_msvc_exception(state,memory,service,MsvcExceptionKind::SystemError,scratch,error,s.error_categories[0]);}catch(...){if(scratch)(void)free_heap(memory,scratch,state);throw;}
        if(scratch)(void)free_heap(memory,scratch,state);return {};
    }
    if(method=="_Throw_C_error" || method=="_XGetLastError"){
        const bool system=method=="_XGetLastError";const auto result=system?last_error_:static_cast<std::uint32_t>(a(0));
        if(!system && (!result || result>4)){
            if(msvcp_launch::owner(service.family))return done(0);
            return 3;
        }
        const auto error=system?result:result==1 || result==2?11U:result==3?16U:22U;
        auto text=system?utf16_to_utf8(windows_error_message(error)):std::string(windows_crt_error_message(error));
        if(text.empty())text="unknown error";const auto scratch=allocate_heap(memory,text.size()+1);
        if(scratch){memory.write(GuestAddress{scratch},{reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});memory.store(GuestAddress{scratch+text.size()},8,0);}
        try{throw_msvc_exception(state,memory,service,MsvcExceptionKind::SystemError,scratch,error,s.error_categories[system?1:0]);}catch(...){if(scratch)(void)free_heap(memory,scratch,state);throw;}
        if(scratch)(void)free_heap(memory,scratch,state);return {};
    }
    if(method.starts_with("ErrorCategory")){
        const auto found=std::find(s.error_categories.begin(),s.error_categories.end(),object);if(found==s.error_categories.end())throw HostCallFault("STL 錯誤分類物件無效");const auto index=static_cast<unsigned>(found-s.error_categories.begin());
        if(method=="ErrorCategoryDelete")return done(object);if(method=="ErrorCategoryName")return done(s.error_category_names[index]);
        const auto condition=[&](std::uint32_t error){
            if(index!=1)return std::pair{error,object};const auto mapped=windows_generic_error_condition(error);
            return std::pair{mapped.value_or(error),mapped?s.error_categories[0]:object};
        };
        if(method=="ErrorCategoryCondition"){const auto output=a(0);const auto value=condition(static_cast<std::uint32_t>(a(1)));memory.write(GuestAddress{output},std::vector<std::uint8_t>(2*l.p));memory.store(GuestAddress{output},32,value.first);put(output+l.p,value.second);return done(output);}
        if(method=="ErrorCategoryEquivalentA"){const auto value=condition(static_cast<std::uint32_t>(a(0)));return done(static_cast<std::uint32_t>(memory.load(GuestAddress{a(1)},32))==value.first && ptr(a(1)+l.p)==value.second);}
        if(method=="ErrorCategoryEquivalentB")return done(static_cast<std::uint32_t>(memory.load(GuestAddress{a(0)},32))==static_cast<std::uint32_t>(a(1)) && ptr(a(0)+l.p)==object);
        if(method=="ErrorCategoryMessage"){
            const auto output=a(0);const auto code=static_cast<std::uint32_t>(a(1));auto text=index==1?utf16_to_utf8(windows_error_message(code)):std::string(index==2 && code==1?"iostream stream error":windows_generic_error_message(code));
            if(text.empty())text="unknown error";
            memory.check(GuestAddress{output},16+2*l.p,Access::Write);std::uint64_t storage=0;if(text.size()>15){storage=allocate_heap(memory,text.size()+1);if(!storage){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}}
            memory.write(GuestAddress{output},std::vector<std::uint8_t>(16+2*l.p));const auto data=storage?storage:output;if(storage)put(output,storage);
            memory.write(GuestAddress{data},{reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});memory.store(GuestAddress{data+text.size()},8,0);put(output+16,text.size());put(output+16+l.p,storage?text.size():15);return done(output);
        }throw HostCallFault("未知 STL 錯誤分類操作");
    }
    if(const auto* calendar=msvcp_locinfo_calendar::binding(name,x86_)){
        const bool cow=l.version==60;
        const bool yarn=!l.legacy;
        const auto storage=cow?l.p:16U;
        const auto stride=yarn?2*l.p:storage+3*l.p;
        const auto slot=object+(cow?0:l.p)+calendar->slot*stride;
        const auto data=slot+(yarn?0:l.p);
        memory.check(GuestAddress{slot},stride,Access::Write);
        const bool local=!yarn && !cow && ptr(data+storage+l.p)<storage;
        const auto previous=local?data:ptr(data);
        const auto shares=cow && previous?memory.load(GuestAddress{previous-1},8):0;
        const auto fresh=nested_service(state,memory,"crt",calendar->crt,{});
        if(fresh){
            auto text=fresh;
            if(!yarn){
                // CRT 已依 LC_TIME 的字碼頁產生完整窄字串。VC6 在字串前另存共享計數。
                const auto bytes=read_ansi(memory,fresh);
                if(cow){
                    const auto base=allocate_heap(memory,bytes.size()+2);
                    if(!base){
                        (void)free_heap(memory,fresh,state);
                        throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};
                    }
                    memory.store(GuestAddress{base},8,0);text=base+1;
                    memory.write(GuestAddress{text},{reinterpret_cast<const std::uint8_t*>(bytes.c_str()),bytes.size()+1});
                    (void)free_heap(memory,fresh,state);
                }
                put(data+storage,bytes.size());put(data+storage+l.p,bytes.size());
            }
            put(data,text);
            if(previous && !local){
                if(cow && shares && shares!=255)memory.store(GuestAddress{previous-1},8,shares-1);
                else (void)free_heap(memory,cow?previous-1:previous,state);
            }
            return done(text);
        }
        const bool wide=calendar->slot>=2;
        if(previous && memory.load(GuestAddress{previous},wide?16:8))return done(previous);
        const auto key=std::string(calendar->crt);
        if(const auto known=m.data14.find(key);known!=m.data14.end())return done(known->second);
        const std::string_view fallback=calendar->slot%2==0?
            ":Sun:Sunday:Mon:Monday:Tue:Tuesday:Wed:Wednesday:Thu:Thursday:Fri:Friday:Sat:Saturday":
            ":Jan:January:Feb:February:Mar:March:Apr:April:May:May:Jun:June:Jul:July:Aug:August:Sep:September:Oct:October:Nov:November:Dec:December";
        std::vector<std::uint8_t> bytes((fallback.size()+1)*(wide?2:1));
        for(std::size_t i=0;i<fallback.size();++i)bytes[i*(wide?2:1)]=static_cast<std::uint8_t>(fallback[i]);
        const auto address=runtime_allocate(memory,bytes);m.data14.emplace(key,address);return done(address);
    }
#include "msvcp_legacy_locinfo_handlers.inc"
    // 只處理 _Locinfo 類別本身的成員；以 _Locinfo 為參數的 facet 建構子（codecvt、num_put…）由各 facet 處理。
    const bool yarn_lifetime=msvcp_locinfo_lifetime::provider(service.family) && msvcp_locinfo_lifetime::binding(name,x86_);
    if((l.modern || yarn_lifetime) && (name.find("@_Locinfo@std@@")!=name.npos || name.starts_with("??0_Locinfo@") || name.starts_with("??1_Locinfo@") || name.starts_with("??_F_Locinfo@"))){
        const auto count=msvcp_locinfo_lifetime::yarn_count(service.family);
        const auto size=(1+2*count)*l.p;
        const bool wide_saved=msvcp_locinfo_lifetime::wide_saved_name(service.family);
        if((method=="_Locinfo_ctor" && name.find("@HP")==name.npos) || method=="_Locinfo_dtor"){ // 依類別的 _Locinfo_ctor 見下方 categories。
            // 靜態入口由客體內聯的 _Locinfo 呼叫：鎖與各 _Yarn 的建構解構都在客體，這裡只切換 CRT locale 並填入新舊名稱。
            const bool destroy=method=="_Locinfo_dtor";memory.check(GuestAddress{a(0)},size,Access::Write);
            Operation op;op.service=service;op.modern=true;op.element=1;op.kind=destroy?"locinfo_destroy":"locinfo_construct";op.object=a(0);op.buffer=destroy?0:a(1);op.skip=true;
            const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
        }
        // _Newlocname 的 C 字串：_Yarn 沒有字串時回傳其內嵌的結尾字元（空字串）。
        if(method=="_Getname"){const auto at=object+l.p+(count-1)*2*l.p;const auto text=ptr(at);return done(text?text:at+l.p);}
        // 依類別建立或增補 locale 名稱（_Locinfo(int, const char*)、_Locinfo_ctor(_Locinfo*, int, const char*)、_Addcats、_Locinfo_Addcats）：
        // 建構時先記錄舊的完整 locale 名稱；再依 MSVC：名稱為 "*" 不變更、類別 0 只查詢、全部類別一次設定、其餘逐一設定 LC_COLLATE～LC_TIME，
        // 選擇部分類別後，再以完整名稱設定 LC_ALL，依回傳值更新 _Newlocname（失敗為 "*"，原本已是 "*" 時維持）。
        const bool categories=name.find("@HP")!=name.npos && (name.starts_with("??0_Locinfo@") || method=="_Locinfo_ctor" || method=="_Addcats" || method=="_Locinfo_Addcats");
        if(categories){
            const bool static_form=method=="_Locinfo_ctor" || method=="_Locinfo_Addcats";const bool member_ctor=name.starts_with("??0"),construct=member_ctor || method=="_Locinfo_ctor";
            const auto info=static_form?a(0):object;const auto category=static_cast<std::uint32_t>(a(static_form?1:0));const auto locale_name=a(static_form?2:1);
            if(!locale_name){throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);return {};}
            // nested_continuation 完成後會重新進入本服務取回結果：清零等副作用都放在續行內，避免重入時覆寫已寫好的名稱。
            memory.check(GuestAddress{info},size,Access::Write);
            const auto lockit=member_ctor?resolve("msvcp140.dll",x86_?"??0_Lockit@std@@QAE@H@Z":"??0_Lockit@std@@QEAA@H@Z").value:0;
            const auto setlocale_entry=resolve("crt","setlocale").value,saved_entry=resolve("crt",wide_saved?"_wsetlocale":"setlocale").value;const auto layout=l;
            const std::uint64_t result=method=="_Locinfo_ctor"?0:info;
            return nested_continuation(state,memory,"locinfo categories",[this,service,info,category,locale_name,construct,lockit,setlocale_entry,saved_entry,layout,bits,result,count,size,wide_saved](GuestState& s2,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                const auto load=[&](std::uint64_t at){return m.load(GuestAddress{at},bits);};const auto store=[&](std::uint64_t at,std::uint64_t value){m.store(GuestAddress{at},bits,value);};
                const auto yarns=info+layout.p,old_name=yarns+(count-2)*2*layout.p,new_name=old_name+2*layout.p;
                const auto replace=[&](std::uint64_t at,std::uint64_t text){if(const auto previous=load(at);previous && allocations_.contains(previous))(void)free_heap(m,previous,s2);store(at,text);};
                if(lockit)m.fill(GuestAddress{info},0,size);
                if(lockit){GuestCallback lock{lockit,{info,0}};lock.x86_register_arguments=x86_?1:0;(void)co_await service_callback::call_native(std::move(lock));}
                if(construct){const auto current=co_await service_callback::call_value(saved_entry,{0,0});replace(old_name,current?crt_duplicate_string(m,current,wide_saved):0);}
                const bool star=m.load(GuestAddress{locale_name},8)=='*' && !m.load(GuestAddress{locale_name+1},8);
                std::uint64_t updated=0;
                if(star)updated=0;
                else if(!category)updated=co_await service_callback::call_value(setlocale_entry,{0,0});
                else if(category==63U)updated=co_await service_callback::call_value(setlocale_entry,{0,locale_name});
                else{for(unsigned index=1;index<=5;++index)if(category&(1U<<(index-1)))(void)co_await service_callback::call_value(setlocale_entry,{index,locale_name});
                    updated=co_await service_callback::call_value(setlocale_entry,{0,locale_name});}
                const auto current=load(new_name);const bool already_star=current && m.load(GuestAddress{current},8)=='*' && !m.load(GuestAddress{current+1},8);
                if(!updated){const auto marker=allocate_heap(m,2);if(marker){m.store(GuestAddress{marker},16,'*');replace(new_name,marker);}}
                else if(!already_star)replace(new_name,crt_duplicate_string(m,updated));
                const WindowsCall done_call(s2,m,service);done_call.return_to(s2,result);co_return std::nullopt;
            });
        }
        // 預設建構閉包（??_F）：等同 _Locinfo("C")。
        if(name.starts_with("??_F_Locinfo@")){
            auto found=m.data14.find("#locinfo-C");if(found==m.data14.end()){const std::array<std::uint8_t,2> text{'C',0};found=m.data14.emplace("#locinfo-C",runtime_allocate(memory,text)).first;}
            Operation op;op.service=service;op.modern=true;op.element=1;op.kind="locinfo_construct";op.object=object;op.buffer=found->second;
            memory.fill(GuestAddress{object},0,size);
            const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
        }
        if(name.starts_with("??0") || name.starts_with("??1")){
            const bool destroy=name.starts_with("??1");if(!destroy && !a(0)){throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);return {};}
            Operation op;op.service=service;op.modern=true;op.element=1;op.kind=destroy?"locinfo_destroy":"locinfo_construct";op.object=object;op.buffer=destroy?0:a(0);
            if(!destroy)memory.fill(GuestAddress{object},0,size);
            const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
        }
        throw HostCallFault("未知 STL _Locinfo 操作");
    }
    if(method=="_Rethrow_future_exception"){
        // Win32 的值複本在堆疊上，Win64 的 RCX 指向複本。兩者都由被呼叫端解構。
        Operation op;op.service=service;op.kind="future_rethrow";op.element=1;op.modern=true;
        op.object=x86_?state.reg(Gpr::Rsp)+4:a(0);
        const auto token=s.next++;s.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(method=="_Throw_future_error"){
        // std::_Throw_future_error(const error_code&)：error_code｛int 值, const error_category*｝，訊息依 future_errc。
        const auto code=a(0);throw_msvc_exception(state,memory,service,MsvcExceptionKind::FutureError,0,static_cast<std::uint32_t>(memory.load(GuestAddress{code},32)),ptr(code+l.p));return {};
    }
    if(l.modern && (method.starts_with("__ExceptionPtr") || method.starts_with("ExceptionControl"))){
        const auto control_entry=[&](std::uint64_t control)->Msvcp100State::CapturedException&{const auto found=s.exception_pointers.find(control);if(found==s.exception_pointers.end())throw HostCallFault("STL exception_ptr 控制區不存在");return found->second;};
        const auto retain=[&](std::uint64_t control){if(!control)return;auto& entry=control_entry(control);if(entry.immortal)return;const auto at=control+l.p,n=memory.load(GuestAddress{at},32);if(!n || n>=UINT32_MAX)throw HostCallFault("STL exception_ptr 引用計數無效");memory.store(GuestAddress{at},32,n+1);};
        const auto publish=[&](std::uint64_t target,std::uint64_t control){memory.check(GuestAddress{target},2*l.p,Access::Write);put(target,control?control_entry(control).record:0);put(target+l.p,control);};
        const auto release=[&](std::uint64_t control)->std::optional<std::uint32_t>{
            if(!control)return done(0);Operation op;op.service=service;op.modern=true;op.element=1;op.kind="exception_release";op.object=control;const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
        };
        if(method=="__ExceptionPtrCreate"){memory.check(GuestAddress{a(0)},2*l.p,Access::Write);put(a(0),0);put(a(0)+l.p,0);return done(0);}
        if(method=="__ExceptionPtrToBool")return done(ptr(a(0))!=0);
        if(method=="__ExceptionPtrCompare")return done(ptr(a(0))==ptr(a(1)));
        if(method=="__ExceptionPtrSwap"){
            const auto left=a(0),right=a(1);memory.check(GuestAddress{left},2*l.p,Access::Write);memory.check(GuestAddress{right},2*l.p,Access::Write);
            const auto record=ptr(left),control=ptr(left+l.p);put(left,ptr(right));put(left+l.p,ptr(right+l.p));put(right,record);put(right+l.p,control);return done(0);
        }
        if(method=="__ExceptionPtrCopy" || method=="__ExceptionPtrAssign"){
            const auto target=a(0),source=a(1);if(target==source)return done(0);const auto record=ptr(source),control=ptr(source+l.p);
            if((control && record!=control_entry(control).record) || (!control && record))throw HostCallFault("STL exception_ptr 物件不一致");
            memory.check(GuestAddress{target},2*l.p,Access::Write);const auto old=method=="__ExceptionPtrAssign"?ptr(target+l.p):0;retain(control);publish(target,control);return release(old);
        }
        if(method=="__ExceptionPtrDestroy"){const auto target=a(0),old=ptr(target+l.p);memory.check(GuestAddress{target},2*l.p,Access::Write);put(target,0);put(target+l.p,0);return release(old);}
        if(method=="ExceptionControlRelease")return release(object);
        if(method=="ExceptionControlDeleter")return done(0); // 沒有自訂 deleter 的 shared_ptr 控制區。
        if(method=="ExceptionControlDelete" || method=="ExceptionControlDestructor"){
            const auto immortal=control_entry(object).immortal;if(!immortal && (method=="ExceptionControlDelete" || (a(0)&1U))){s.exception_pointers.erase(object);(void)free_heap(memory,object,state);}return done(method=="ExceptionControlDestructor"?object:0);
        }
        if(method=="ExceptionControlDestroy"){
            auto& entry=control_entry(object);if(entry.immortal || !entry.constructed)return done(0);entry.constructed=false;
            Operation op;op.service=service;op.modern=true;op.element=1;op.kind="exception_destroy";op.object=object;
            const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
        }
        msvc_detail::ExceptionRecord record;std::uint64_t target=0,old=0;
        const bool rethrow=method=="__ExceptionPtrRethrow";
        if(rethrow){
            const auto address=a(0),control=ptr(address+l.p);if(!ptr(address)){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadException);return {};}
            if(!control || ptr(address)!=control_entry(control).record)throw HostCallFault("STL exception_ptr 物件不一致");record=msvc_detail::exception_record(memory,ptr(address),x86_);
        }else if(method=="__ExceptionPtrCopyException"){
            target=a(0);memory.check(GuestAddress{target},2*l.p,Access::Write);old=ptr(target+l.p);const auto image=module_image(a(2),true);
            if(!image || !a(1))throw HostCallFault("STL exception_ptr 的 ThrowInfo 沒有所屬客體映像");
            record.code=0xe06d7363U;record.flags=1;record.parameters={0x19930520U,a(1),a(2)};if(!x86_)record.parameters.push_back(image->base);
        }else if(method=="__ExceptionPtrCurrentException"){
            target=a(0);memory.check(GuestAddress{target},2*l.p,Access::Write);old=ptr(target+l.p);const auto cells=msvc_exception_cells(state,memory,true),current=ptr(cells);
            if(!current)return done(0);record=msvc_detail::exception_record(memory,current,x86_);if(record.code==0xe0434f4dU || record.code==0xe0434352U)return done(0);
        }else throw HostCallFault("未知 STL exception_ptr 操作");
        if(rethrow && !record.cpp()){
            auto caller=state;call.return_to(caller,0);begin_exception(caller,memory,record.code,record.flags,record.parameters);state=caller;return {};
        }
        const auto type=record.cpp()?msvc_detail::exception_type(memory,record,x86_):msvc_detail::ExceptionType{};
        const auto header=x86_?96U:176U;const auto allocation=allocate_heap(memory,(rethrow?0:header)+type.size);
        if(!allocation){if(rethrow){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
            publish(target,s.bad_alloc_pointer);return release(old);}
        std::uint64_t operation_token=0;
        try{
            const auto object_copy=type.size?allocation+(rethrow?0:header):0;
            if(type.size){memory.write(GuestAddress{object_copy},std::vector<std::uint8_t>(static_cast<std::size_t>(type.size)));if(!type.copy)memory.move(GuestAddress{object_copy},GuestAddress{type.source},static_cast<std::size_t>(type.size));record.parameters[1]=object_copy;}
            if(!rethrow){const auto saved=allocation+l.p+8;put(allocation,s.exception_control_table);memory.store(GuestAddress{allocation+l.p},32,1);memory.store(GuestAddress{allocation+l.p+4},32,1);
                msvc_detail::write_exception_record(memory,saved,x86_,record);s.exception_pointers.emplace(allocation,Msvcp100State::CapturedException{saved,object_copy,type.destroy,type.interface_handle(),false,false});}
            Operation op;op.service=service;op.modern=true;op.element=1;op.kind=rethrow?"exception_rethrow":"exception_capture";op.object=object_copy;op.buffer=type.copy;op.output=target;op.limit=old;op.scratch=allocation;op.final_result=allocation;op.count=type.source;op.skip=type.virtual_base();op.started=type.interface_handle();op.exception_record=std::move(record);
            operation_token=s.next++;s.operations.emplace(operation_token,std::move(op));return resume_msvcp100(state,memory,operation_token,0);
        }catch(...){if(operation_token)s.operations.erase(operation_token);s.exception_pointers.erase(allocation);(void)free_heap(memory,allocation,state);throw;}
    }
    if(method=="_Getgloballocale")return done(global);
    if(l.modern && method=="classic")return done(m.classic_locale14);
    const bool narrow_init=name.find("Init@ios_base@std@@")!=name.npos && !name.starts_with("?_Init_cnt_func@");
    const bool wide_init=name.find("_Winit@std@@")!=name.npos;
    const bool ushort_init=name.find("_UShinit@std@@")!=name.npos;
    if(l.modern && (narrow_init || wide_init || ushort_init)){
        if(name.starts_with("??4"))return done(object);
        const auto dll=msvcp_detail::modern_dll(l.variant());
        const unsigned kind=wide_init?2U:ushort_init?1U:0U;
        const auto counter=narrow_init?m.init_count14:builtin_constant_address(dll,
            wide_init?msvcp_standard_outputs::wide_count:msvcp_standard_outputs::ushort_count).value;
        const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{counter},32));
        if(name.starts_with("??0") || method=="_Init_ctor"){
            memory.store(GuestAddress{counter},32,static_cast<std::int32_t>(count)<0?1U:count+1);
            return done(object);
        }
        memory.store(GuestAddress{counter},32,count-1);
        if(count!=1)return done(0);
        return flush_standard(dll,kind);
    }
    if(l.modern && name.find("_Init_locks@std@@")!=name.npos){
        // std::_Init_locks：_Init_cnt 由 -1 起算，首個建構初始化 STL 鎖、計數回到 -1 時銷毀。這裡的 _Lockit 鎖由 InitOnce
        // 延遲初始化並常駐（其他模組仍可能持有），所以只維持相同的配對計數；成員建構回傳 this，靜態版本無回傳值。
        const bool constructor=name.starts_with("??0") || method=="_Init_locks_ctor";
        m.init_locks14+=constructor?1:-1;
        return done(name.starts_with("??0")?object:0);
    }
    if(l.modern && method=="_Init" && name.find("@locale@")!=name.npos){if(static_cast<std::uint8_t>(a(0)))put_refs(global,refs(global)+1);return done(global);}
    if(const auto* lifetime=msvcp_classic::find_lifetime(version,name,x86_)){
        using msvcp_classic::Op;
        if(lifetime->op==Op::Construct || lifetime->op==Op::NewTransparent){
            const bool allocate=lifetime->op==Op::NewTransparent;
            const auto imp=allocate?allocate_heap(memory,6*l.p+8):object;
            try{
                if(!imp && allocate)throw std::bad_alloc{};
                s.owned_locale_imps.insert(imp);
                construct_msvcp_locimp(state,memory,version,imp,m.locimp_table14,static_cast<std::uint8_t>(a(0))!=0,false);
            }catch(const std::bad_alloc&){
                s.owned_locale_imps.erase(imp);
                if(allocate && imp)(void)free_heap(memory,imp,state);
                throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);
                return {};
            }catch(...){
                s.owned_locale_imps.erase(imp);
                if(allocate && imp)(void)free_heap(memory,imp,state);
                throw;
            }
            return done(imp);
        }
        const bool body=lifetime->op==Op::DestroyBody;
        const auto imp=body?a(0):object;
        memory.check(GuestAddress{imp},6*l.p+8,Access::Write);
        Operation op;op.service=service;op.modern=true;op.element=l.element;op.kind="destroy_locale_imp";op.object=imp;op.skip=body;
        const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
    }
    if(const auto* builder=msvcp_classic::find_builder(version,name,x86_)){
        using msvcp_classic::Op;
        constexpr std::uint32_t collate=1,ctype=2,monetary=4,numeric=8,time=16,messages=32;
        const auto info=a(0),imp=a(2),from=a(3);
        const auto category=static_cast<std::uint32_t>(a(1));
        // 先驗證整個類別遮罩，再改動目的物件。
        if(l.compact_locale && (category&~(collate|ctype|monetary|numeric|time|messages))){
            throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);
            return {};
        }
        const auto yarns=msvcp_locinfo_lifetime::yarn_count(service.family);
        memory.check(GuestAddress{imp},6*l.p+8,Access::Write);
        memory.check(GuestAddress{info},(1+2*yarns)*l.p,Access::Read);
        if(from)memory.check(GuestAddress{from},l.locale_size(),Access::Read);
        enum class Factory { Getcat, Collate, Numeric, Messages, MoneyPunct, MoneyIo };
        struct Recipe {std::string_view name;unsigned category;const char* iterator;Factory factory=Factory::Getcat;};
        static constexpr Recipe recipes[]{
            {"collate",collate,nullptr,Factory::Collate},{"ctype",ctype,nullptr},{"codecvt",ctype,nullptr},
            {"numpunct",numeric,nullptr,Factory::Numeric},{"messages",messages,nullptr,Factory::Messages},
            {"num_get",numeric,"istream"},{"num_put",numeric,"ostream"},
            {"time_get",time,"istream"},{"time_put",time,"ostream"}
        };
        const auto dll=msvcp_detail::modern_dll(l.variant());
        const auto operation=builder->op;
        const unsigned first=operation==Op::MakeWide?2U:operation==Op::MakeUnsignedShort?1U:0U;
        const unsigned last=operation==Op::MakeAll?3U:first+1;
        struct Planned {std::uint64_t getcat,id_cell;unsigned kind;Factory factory;unsigned money_index{};};
        std::vector<Planned> planned;
        for(unsigned kind=first;kind<last;++kind){
            const std::string unit(msvcp_streambuf::unit_codes[kind]);
            for(const auto& recipe:recipes){
                if(!(recipe.category&category) || (operation==Op::MakeExotic && !(recipe.category&(collate|time|messages))))continue;
                auto type=std::string(recipe.name)+"@"+unit;
                if(recipe.name=="codecvt")type+="DU_Mbstatet@@";
                if(recipe.iterator)type+=std::string("V?$")+recipe.iterator+"buf_iterator@"+unit+"U?$char_traits@"+unit+"@std@@@std@@";
                auto id_name="?id@?$"+type+"@std@@2V0locale@2@A";
                auto getcat_name="?_Getcat@?$"+type+(x86_?"@std@@SAIPAPBVfacet@locale@2@PBV42@@Z":"@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z");
                if(l.compact_locale){
                    id_name=msvcp120_symbol(std::move(id_name));
                    getcat_name=msvcp120_symbol(std::move(getcat_name));
                }
                const auto id_cell=m.data14.find(id_name);
                const bool use_getcat=recipe.factory==Factory::Getcat;
                const auto function=use_getcat?resolve(dll,getcat_name):GuestAddress{};
                if(id_cell==m.data14.end() || (!function.value && use_getcat))
                    throw HostCallFault("STL locale 缺少此版本的 facet 定義");
                planned.push_back({function.value,id_cell->second,kind,recipe.factory});
            }
            if(category&monetary){
                for(unsigned international=0;international<2;++international)
                    planned.push_back({0,m.data14.at(std::string(msvcp_money::punct_ids[kind][international])),kind,Factory::MoneyPunct,
                        msvcp_money::punct_index(kind,international)});
                for(unsigned output=0;output<msvcp_money::io_ids.size();++output)
                    planned.push_back({0,m.data14.at(std::string(msvcp_money::io_ids[output][kind])),kind,Factory::MoneyIo,
                        msvcp_money::io_index(output,kind)});
            }
        }
        const auto new_name=info+(1+2*(yarns-1))*l.p;
        const auto info_name=ptr(new_name)?ptr(new_name):new_name+l.p;
        const auto addfac=resolve(dll,x86_?"?_Locimp_Addfac@_Locimp@locale@std@@CAXPAV123@PAVfacet@23@I@Z":"?_Locimp_Addfac@_Locimp@locale@std@@CAXPEAV123@PEAVfacet@23@_K@Z").value;
        const auto lock=resolve("crt","_lock_locales").value,unlock=resolve("crt","_unlock_locales").value;
        const GuestAddress id_count{m.id_count14};
        const auto layout=l;const auto global_imp=m.global14;const bool makeloc=operation==Op::MakeAll;
        const auto money_image=msvcp_numeric_lifetime::image_address(x86_);
        const auto create_money_punct=money_image+runtime_.builtin_images.at(money_image).export_names.at("modern_mp_create");
        const auto create_collate_facet=[this,width=l.p,tables=m.collate_tables](GuestState& cpu,GuestMemory& mem,
                unsigned kind,const CrtLocaleCategory& data){
            const auto facet=allocate_heap(mem,4*width);
            if(!facet)throw std::bad_alloc{};
            std::uint64_t label=0;
            try{
                if(data.codepage){
                    const auto text=utf16_bytes(data.name);
                    label=allocate_heap(mem,text.size());
                    if(!label)throw std::bad_alloc{};
                    mem.write(GuestAddress{label},text);
                }
                const auto pointer_bits=static_cast<std::uint8_t>(8*width);
                mem.fill(GuestAddress{facet},0,4*width);
                mem.store(GuestAddress{facet},pointer_bits,tables[kind]);
                mem.store(GuestAddress{facet+2*width},32,data.codepage);
                mem.store(GuestAddress{facet+3*width},pointer_bits,label);
                if(label)msvcp100_->facet_locales.emplace(facet,Msvcp100State::FacetLocale{data,{label}});
            }catch(...){
                if(label)(void)free_heap(mem,label,cpu);
                (void)free_heap(mem,facet,cpu);
                throw;
            }
            return facet;
        };
        return nested_continuation(state,memory,"locale facet build",
            [this,service,planned,imp,from,info_name,category,addfac,lock,unlock,id_count,layout,bits,global_imp,makeloc,
             message_tables=m.message_tables,money_tables=m.money_tables,create_money_punct,create_collate_facet,
             create_numeric_facet,select_category](GuestState& s2,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const auto load=[&](std::uint64_t at){return m.load(GuestAddress{at},bits);};const auto store=[&](std::uint64_t at,std::uint64_t value){m.store(GuestAddress{at},bits,value);};
            const auto imp_size=6*layout.p+8;const auto scratch=allocate_heap(m,imp_size+layout.locale_size()+layout.p);
            if(!scratch){throw_msvc_exception(s2,m,service,MsvcExceptionKind::BadAlloc);co_return std::nullopt;}
            struct FreeScratch {
                WindowsServices& services;
                GuestState& cpu;
                GuestMemory& memory;
                std::uint64_t pointer;
                ~FreeScratch(){(void)services.free_heap(memory,pointer,cpu);}
            } cleanup{*this,s2,m,scratch};
            const auto temp_imp=scratch,temp_locale=scratch+imp_size,cell=temp_locale+layout.locale_size();
            m.write(GuestAddress{scratch},std::vector<std::uint8_t>(imp_size+layout.locale_size()+layout.p));store(temp_imp+4*layout.p+8,info_name);store(temp_locale+layout.locale_pointer(),temp_imp);
            // 透明的 _Locimp 找不到 facet 時改查全域 locale（與 _Locimp::_Getfacet 相同）。
            const auto facet_in=[&](std::uint64_t locimp,std::uint64_t id)->std::uint64_t{
                for(unsigned step=0;step<2 && locimp;++step){
                    const auto count=load(locimp+3*layout.p),array=load(locimp+2*layout.p);
                    if(id<count && array)if(const auto facet=load(array+id*layout.p))return facet;
                    if(!m.load(GuestAddress{locimp+4*layout.p+4},8) || locimp==global_imp)break;
                    locimp=global_imp;
                }
                return 0;
            };
            // 宿主工廠的 facet 在 _Addfac 保留之前仍由本呼叫擁有。
            struct UnpublishedFacet {
                WindowsServices& services;
                GuestState& cpu;
                GuestMemory& memory;
                unsigned width;
                std::uint64_t pointer{};
                ~UnpublishedFacet(){
                    if(!pointer || !services.allocations_.contains(pointer) || memory.load(GuestAddress{pointer+width},32))return;
                    auto& locales=services.msvcp100_->facet_locales;
                    if(const auto facet=locales.find(pointer);facet!=locales.end()){
                        for(const auto resource:facet->second.resources)(void)services.free_heap(memory,resource,cpu);
                        locales.erase(facet);
                    }
                    (void)services.free_heap(memory,pointer,cpu);
                }
            } unpublished{*this,s2,m,layout.p};
            for(const auto& item:planned){
                const auto id=co_await msvcp_locale_ids::locked_facet_id(m,GuestAddress{item.id_cell},id_count,bits,lock,unlock);
                std::uint64_t facet=from?facet_in(load(from+layout.locale_pointer()),id):0;
                if(!facet && item.getcat){
                    store(cell,0);
                    (void)co_await service_callback::call_value(item.getcat,{cell,from?from:temp_locale});
                    facet=load(cell);
                }else if(!facet && item.factory==Factory::MoneyPunct){
                    store(cell,0);
                    const auto source=from?load(load(from+layout.locale_pointer())+4*layout.p+8):info_name;
                    (void)co_await service_callback::call_value(create_money_punct,
                        {layout.version,item.kind,money_tables[item.money_index],item.money_index%2,source,from!=0,cell});
                    facet=load(cell);unpublished.pointer=facet;
                }else if(!facet){
                    try{
                        if(item.factory==Factory::Messages || item.factory==Factory::MoneyIo){
                            facet=allocate_heap(m,2*layout.p);
                            if(!facet)throw std::bad_alloc{};
                            unpublished.pointer=facet;
                            m.fill(GuestAddress{facet},0,2*layout.p);
                            store(facet,item.factory==Factory::Messages?message_tables[item.kind]:money_tables[item.money_index]);
                        }else{
                            const auto source_imp=from?load(from+layout.locale_pointer()):temp_imp;
                            const bool use_collation=item.factory==Factory::Collate;
                            const auto data=select_category(s2,m,load(source_imp+4*layout.p+8),use_collation?1U:4U);
                            facet=use_collation?create_collate_facet(s2,m,item.kind,data):create_numeric_facet(s2,m,true,item.kind,data,from!=0);
                            unpublished.pointer=facet;
                        }
                    }catch(const std::bad_alloc&){
                        throw_msvc_exception(s2,m,service,MsvcExceptionKind::BadAlloc);co_return std::nullopt;
                    }catch(MsvcExceptionKind error){
                        throw_msvc_exception(s2,m,service,error);co_return std::nullopt;
                    }
                }
                if(!facet)throw HostCallFault("STL locale facet 工廠未建立物件");
                (void)co_await service_callback::call_value(addfac,{imp,facet,id});
                unpublished.pointer=0;
            }
            if(makeloc){
                const auto label=crt_duplicate_string(m,info_name);
                if(!label){throw_msvc_exception(s2,m,service,MsvcExceptionKind::BadAlloc);co_return std::nullopt;}
                m.store(GuestAddress{imp+4*layout.p},32,static_cast<std::uint32_t>(m.load(GuestAddress{imp+4*layout.p},32))|category);
                if(const auto previous=load(imp+4*layout.p+8);previous && allocations_.contains(previous))(void)free_heap(m,previous,s2);
                store(imp+4*layout.p+8,label);
            }
            const WindowsCall done_call(s2,m,service);done_call.return_to(s2,makeloc?imp:0);co_return std::nullopt;
        });
    }
    if(l.modern && method=="_New_Locimp"){
        const auto source=a(0);memory.check(GuestAddress{source},x86_?32:56,Access::Read);
        Operation op;op.service=service;op.modern=true;op.element=l.element;op.kind="clone_locale_imp";op.locale_source=source;
        op.locale_lock_storage=allocate_heap(memory,16);if(!op.locale_lock_storage){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
        memory.fill(GuestAddress{op.locale_lock_storage},0,16);const auto token=s.next++;
        try{s.operations.emplace(token,std::move(op));}catch(...){(void)free_heap(memory,op.locale_lock_storage,state);throw;}
        return resume_msvcp100(state,memory,token,0);
    }
    if(l.modern && (method=="_Locimp_Addfac" || method=="_Addfac")){
        // _Addfac 是 _Locimp 的成員版本（this 為 _Locimp），語義與 static _Locimp_Addfac 相同。
        const bool member=method=="_Addfac";const auto imp=member?object:a(0),facet=a(member?0:1),id=a(member?1:2);if(id>=65536)throw HostCallFault("STL facet id 超過上限");memory.check(GuestAddress{imp},x86_?32:56,Access::Write);
        Operation op;op.service=service;op.modern=true;op.element=l.element;op.kind="add_locale_facet";op.object=imp;op.output=id;op.buffer=facet;
        op.locale_lock_storage=allocate_heap(memory,16);if(!op.locale_lock_storage){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
        memory.fill(GuestAddress{op.locale_lock_storage},0,16);const auto token=s.next++;
        try{s.operations.emplace(token,std::move(op));}catch(...){(void)free_heap(memory,op.locale_lock_storage,state);throw;}
        return resume_msvcp100(state,memory,token,0);
    }
    if(method=="SetBase" || method=="SetFlags" || method=="ResetFlags"){
        const msvcp_ios::Layout layout{l.p,140};
        const auto op=method=="SetBase"?msvcp_ios::FlagManip::Base:method=="SetFlags"?msvcp_ios::FlagManip::Set:msvcp_ios::FlagManip::Reset;
        const GuestAddress at{a(0)+layout.flags()};
        memory.store(at,32,msvcp_ios::apply_flags(layout,op,static_cast<unsigned>(memory.load(at,32)),static_cast<unsigned>(a(1))));
        return done(0);
    }
    if(name=="?set_new_handler@std@@YAP6AXXZP6AXXZ@Z" || method=="NewHandlerAdapter"){
        const auto base=crt_output_format::image_address(x86_);
        const GuestAddress cell{base+runtime_.builtin_images.at(base).export_names.at("vc14StdNewHandler")};
        const auto handler=memory.load(cell,x86_?32:64);
        if(method=="NewHandlerAdapter"){
            if(!handler)return done(0);
            start_callbacks(state,memory,{{handler,{}}},Continuation::Return,1);return {};
        }
        const auto next=a(0);
        const auto adapter=next?resolve("internal-msvcp140",x86_?"DNewHandlerAdapter32":"DNewHandlerAdapter64").value:0;
        memory.store(cell,x86_?32:64,next);
        runtime_.new_handler=adapter;return done(handler);
    }
    if(name.starts_with("?_Getcat@facet@locale@"))return done(x86_?UINT32_MAX:UINT64_MAX); // locale::facet 本身沒有類別：(size_t)-1。
    if(l.modern && (name.starts_with("??0ctype_base@") || name.starts_with("??_Fctype_base@") || name.starts_with("??1ctype_base@"))){
        if(name.starts_with("??1")){put(object,m.facet_table14);return done(0);}
        const bool closure=name.starts_with("??_F");memory.write(GuestAddress{object},std::vector<std::uint8_t>(2*l.p));put(object,builtin_constant_address(service.family,msvcp_ctype_lifetime::tables[0]).value);put_refs(object,closure?0:a(0));return done(closure?0:object);
    }
    if(name.starts_with("?_Init_cnt_func@Init@ios_base@"))return done(m.init_count14);
    if(method=="SetWidth" || method=="SetPrecision"){
        memory.store(GuestAddress{a(0)+(method=="SetWidth"?l.width:l.precision)},64,a(1));return done(0);
    }
    if(method=="setw" || method=="setprecision"){
        const auto output=a(0);memory.check(GuestAddress{output},16,Access::Write);
        memory.write(GuestAddress{output},std::array<std::uint8_t,16>{});
        put(output,resolve("internal-msvcp140",std::string("D")+(method=="setw"?"SetWidth":"SetPrecision")+(x86_?"32":"64")).value);
        memory.store(GuestAddress{output+8},64,a(1));return done(output);
    }
    if(method=="_Incref" || method=="_Decref" || method=="FacetIncref" || method=="FacetDecref"){
        if(!l.modern){
            const bool retain=method=="_Incref" || method=="FacetIncref";
            const bool last=msvcp_streambuf::adjust_legacy_reference({memory,bits},object,retain);
            return done(!retain && last?object:0);
        }
        auto n=refs(object);
        if(method=="_Incref" || method=="FacetIncref"){put_refs(object,n+1);return done(0);}
        if(n)put_refs(object,--n);return done(n?0:object);
    }
    constexpr auto time_order_slot=msvcp_time_get_order::modern_order_slot;
#include "msvcp_time_lifetime_host.inc"
    if(l.modern && !internal && (name.find("time_get@")!=name.npos || name.find("time_put@")!=name.npos)){
        const bool getter=name.find("time_get@")!=name.npos;
        // 公開 get_*／date_order／get(規格) 轉給虛擬函式（衍生 facet 的覆寫也生效）。
        const unsigned slot=method=="date_order"?3U:method=="get_time"?4U:method=="get_date"?5U:method=="get_weekday"?6U:method=="get_monthname"?7U:method=="get_year"?8U:
            method=="get" && getter && name.ends_with("DD@Z")?9U:0U;
        if(slot){std::vector<std::uint64_t> args;const unsigned count=slot==3?0U:slot==9?(x86_?10U:8U):(x86_?8U:6U);for(unsigned i=0;i<count;++i)args.push_back(a(i));return virtual_call(object,slot,std::move(args));}
    }

    if(l.modern && (method.starts_with("TimeGet") || ((method=="get" || method=="_Getfmt" || method.starts_with("do_")) && name.find("time_get@")!=name.npos))){
        // x64：a(0) 回傳的 istreambuf_iterator、a(1)／a(2) first／last 的副本、a(3) ios_base、a(4) iostate、a(5) tm，之後為格式；
        // x86 的迭代器以值傳遞（各 2 個 DWORD），ios_base 起的引數往後移兩格。do_* 匯出即虛擬函式本身，直接執行同一實作。
        const std::string_view operation=method=="do_date_order"?"TimeGetDateOrder":method=="do_get_time"?"TimeGetTime":method=="do_get_date"?"TimeGetDate":
            method=="do_get_weekday"?"TimeGetWeekday":method=="do_get_monthname"?"TimeGetMonth":method=="do_get_year"?"TimeGetYear":method=="do_get"?"TimeGetDoGet":method;
        if(operation=="TimeGetDateOrder")return done(memory.load(GuestAddress{object+time_order_slot*l.p},32));
        if(operation.starts_with("do_"))throw HostCallFault("未知 time_get 虛擬函式");
        const unsigned at=x86_?5U:3U;std::u16string format;
        if(operation=="get"){
            const auto first=a(at+3),last=a(at+4);if(last<first || (last-first)/l.element>65536)throw HostCallFault("time_get 格式範圍無效");
            for(auto cursor=first;cursor<last;cursor+=l.element)format.push_back(static_cast<char16_t>(memory.load(GuestAddress{cursor},l.character_bits())));
        }else if(operation=="_Getfmt"){
            // 受保護的 _Getfmt 以窄字元、NUL 結尾的格式字串解析（與 get(格式範圍) 共用解析器）。
            for(const auto c:read_ansi(memory,a(at+3),65536))format.push_back(static_cast<char16_t>(static_cast<unsigned char>(c)));
        }else if(operation=="TimeGetDoGet"){
            const auto mask=0xffU;format=u"%"; // 規格與修飾字元一律為 char。
            if(const auto modifier=static_cast<char16_t>(a(at+4)&mask))format.push_back(modifier);format.push_back(static_cast<char16_t>(a(at+3)&mask));
        }else format=operation=="TimeGetTime"?u"%H:%M:%S":operation=="TimeGetDate"?u"%m/%d/%y":operation=="TimeGetWeekday"?u"%a":operation=="TimeGetMonth"?u"%b":u"%Y";
        Operation op;op.service=service;op.object=object;op.modern=true;op.element=l.element;op.kind="time_get";
        op.output=a(0);op.buffer=x86_?a(1):ptr(a(1));op.limit=x86_?a(3):ptr(a(2));op.time_state=a(at+1);op.time_tm=a(at+2);op.numeric_text=std::move(format);
        op.time_cache=x86_?a(2):ptr(a(1)+l.p);
        op.time_last_ready=!op.limit || ((x86_?a(4):ptr(a(2)+l.p))&0xff);
        if(op.time_cache&0xff)op.time_look=op.buffer?static_cast<int>((op.time_cache>>(8*l.element))&((1U<<(8*l.element))-1)):msvcp_time_get::end_of_input;
        memory.check(GuestAddress{op.output},2*l.p,Access::Write);memory.check(GuestAddress{op.time_state},4,Access::Write);memory.check(GuestAddress{op.time_tm},36,Access::Write);
        const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
    }
    if((time_entry && time_entry->op==msvcp_time_lifetime::Op::Format) ||
       (l.modern && (method=="TimePutDoPut" || (method=="put" && msvcp_time_lifetime::output(name))))){
        const unsigned ver=time_entry?msvcp_detail::stream_version(service.family):l.version;
        const unsigned kind=time_entry?time_entry->kind:l.element==1?0:2;
        const bool range=method=="put" && !name.ends_with("DD@Z");
        const auto output=a(0);
        const unsigned prefix=ver==80?1:0, words=prefix+2;
        const auto iter=[&](unsigned index){return x86_?a(1+index):ptr(a(1)+index*l.p);};
        const auto buffer=iter(prefix+1),container=prefix?iter(0):0;
        const bool failed=(iter(prefix)&255)!=0;
        const unsigned at=x86_?1+words:2,field=at+(ver==60?1:2);
        const auto ios=a(at),time=a(field);
        std::u16string format;
        if(range){
            const auto first=a(field+1),last=a(field+2);if(last<first || (last-first)/l.element>65536)throw HostCallFault("time_put 格式範圍無效");
            for(auto cursor=first;cursor<last;cursor+=l.element)format.push_back(static_cast<char16_t>(memory.load(GuestAddress{cursor},l.character_bits())));
        }else{
            // 格式與修飾參數皆為 char；Win64 的引數槽高位元可保留先前的值。
            format=u"%";
            if(const auto modifier=static_cast<unsigned char>(a(field+2)))format.push_back(modifier);
            format.push_back(static_cast<unsigned char>(a(field+1)));
        }
        std::tm value{};const std::array fields{&value.tm_sec,&value.tm_min,&value.tm_hour,&value.tm_mday,&value.tm_mon,&value.tm_year,&value.tm_wday,&value.tm_yday,&value.tm_isdst};
        if(time)for(std::size_t i=0;i<fields.size();++i)*fields[i]=static_cast<std::int32_t>(memory.load(GuestAddress{time+i*4},32));
        const auto runtime=crt_time::runtime(ver);
        select_crt_locale_context(memory,runtime);
        const auto category=current_crt_locale(state,memory).categories[5];
        const auto snapshot=ptr(object+2*l.p);
        const auto abi=crt_time::layout(runtime);
        const bool raw=snapshot && abi.narrow_formatter();
        const auto data=snapshot?crt_time::read(memory,snapshot,l.p,abi,raw):windows_crt_time_data(category);
        refresh_crt_timezone(memory);
        const auto zone_address=ptr(runtime_base_.value+crt_time::names_offset+(value.tm_isdst>0?l.p:0));
        auto zone=zone_address?crt_time::decode(read_ansi(memory,zone_address,256),category.codepage):std::optional<std::u16string>{runtime_.timezone_name?u"":u"UTC"};
        const auto offset=-crt_time::timezone(memory,runtime_base_).west_of_utc(value.tm_isdst>0);
        crt_time::Formatter formatter(data,value,zone.value_or(u""),offset,output_limit);
        auto converted=time?formatter.run(format):crt_time::Result{{},crt_time::Error::Invalid};
        Operation op;op.service=service;op.object=object;op.modern=ver>=110;op.element=l.element;op.kind="num_put";
        op.output=output;op.ios=ios;op.buffer=buffer;op.numeric_failed=failed;op.phase=4;op.stream_source=container;
        memory.check(GuestAddress{output},words*l.p,Access::Write);
        if(converted.error==crt_time::Error::Invalid){
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            op.skip=ver>=140; // CRT 無效參數處理常式返回後才設定 badbit。
        }else if(converted.error==crt_time::Error::None){
            if(kind && (ver>=120 || (ver==110 && kind==2)))op.numeric_text=std::move(converted.text);
            else if(const auto bytes=windows_crt_encode(converted.text,raw?0U:category.codepage)){
                // VC7～10 的 wchar_t 特化逐個多位元組字元轉換；模板版 unsigned short 依各代逐位元組擴充。
                const bool multibyte=kind==2 && ver>=70 && ver<=100;
                unsigned page=0;
                if((multibyte || (kind==1 && ver==100)) && memory.load(GuestAddress{object+3*l.p},32))
                    page=static_cast<unsigned>(memory.load(GuestAddress{object+3*l.p+4},32));
                if(multibyte){
                    std::span<const std::uint8_t> remaining=*bytes;
                    while(!remaining.empty()){
                        const auto c=windows_crt_decode(remaining,page);
                        if(c.status!=CrtDecodedCharacter::Status::Complete || c.character>0xffff){
                            if(c.status==CrtDecodedCharacter::Status::Invalid || c.character>0xffff)
                                memory.store(GuestAddress{runtime_.errno_cell},32,42);
                            break;
                        }
                        op.numeric_text.push_back(static_cast<char16_t>(c.character));remaining=remaining.subspan(c.bytes);
                    }
                }else for(const auto byte:*bytes){
                    char16_t c=byte;
                    if(kind==1 && byte>=128){
                        if(ver==60)c=0xffff;
                        else if(ver==110)c=static_cast<char16_t>(static_cast<signed char>(byte));
                        else if(ver==100){
                            const auto ch=windows_crt_decode(std::span{&byte,1},page);
                            if(ch.status==CrtDecodedCharacter::Status::Invalid)memory.store(GuestAddress{runtime_.errno_cell},32,42);
                            c=ch.status==CrtDecodedCharacter::Status::Complete?static_cast<char16_t>(ch.character):0;
                        }
                    }
                    op.numeric_text.push_back(c);
                }
            }else memory.store(GuestAddress{runtime_.errno_cell},32,42);
        }
        const auto token=s.next++;s.operations.emplace(token,std::move(op));
        if(converted.error==crt_time::Error::Invalid && current_invalid_parameter_handler()){
            start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Msvcp100Operation,token);
            return {};
        }
        return resume_msvcp100(state,memory,token,0);
    }
    const bool narrow10=service.family=="msvcp100.dll" && name.find("?$codecvt@DDH@")!=name.npos;
    const bool base10=service.family=="msvcp100.dll" && name.find("codecvt_base@")!=name.npos;
    const bool facet10=service.family=="msvcp100.dll" && name.find("facet@locale@std@@")!=name.npos;
    if(narrow10 || base10 || facet10){
        if(name.starts_with("??0") || name.starts_with("??_F")){
            const bool closure=name.starts_with("??_F");
            const auto count=closure?0:a(name.find("_Locinfo@")!=name.npos?1:0);
            memory.check(GuestAddress{object},2*l.p,Access::Write);
            put(object,narrow10?s.codecvt_char10:base10?s.codecvt_base10:s.old_facet_table);
            put_refs(object,count);
            return done(closure?0:object);
        }
        if(name.starts_with("??1")){s.facet_locales.erase(object);put(object,s.old_facet_table);return done(0);}
        if(narrow10 && method=="_Init")return done(0);
        if(base10 && method.starts_with("do_"))return done(1);
        if(narrow10 && method=="do_length")return done(static_cast<std::uint32_t>(std::min(a(2)-a(1),a(3))));
    }
    if(method=="_Getcat"){
        if(a(0) && !ptr(a(0))){
            const auto loc=a(1)?ptr(a(1)+l.locale_pointer()):global;
            const auto locale_name=ptr(loc+4*l.p+8);
            const auto text=locale_name?ansi_to_utf16(read_ansi(memory,locale_name,4095)):std::u16string{u"C"};
            const auto category=text==u"*"?std::optional<CrtLocaleCategory>{current_crt_locale(state,memory).categories[2]}:windows_crt_locale(text);
            if(!category){throw_msvc_exception(state,memory,service,MsvcExceptionKind::RuntimeError);return {};}
            memory.check(GuestAddress{a(0)},l.p,Access::Write);
            if(name.find("codecvt@")==name.npos){
                const auto kind=l.element==1?0U:name.find("ctype@G@")!=name.npos?1U:2U;
                try{put(a(0),create_msvcp_ctype(state,memory,l.version,kind,*category,0));}
                catch(const std::bad_alloc&){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
                return done(2);
            }
            const bool cvt16=name.find("codecvt@_SD")!=name.npos,cvt32=name.find("codecvt@_UD")!=name.npos,cvt_char=name.find("codecvt@DD")!=name.npos;
            const bool cvt_ushort=name.find("codecvt@GD")!=name.npos,cvt_plain=cvt16 || cvt32 || cvt_char;
            const auto size=(l.modern || narrow10) && cvt_plain?(cvt_char?2*l.p:2*l.p+8):64U;
            const auto facet=allocate_heap(memory,size);
            if(!facet){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
            Msvcp100State::FacetLocale metadata;metadata.category=*category;
            try{
                memory.fill(GuestAddress{facet},0,size);
                put(facet,l.modern?(cvt16?tables.codecvt16:cvt32?tables.codecvt32:cvt_ushort?tables.codecvt_ushort:tables.codecvt):narrow10?s.codecvt_char10:s.codecvt_table);
                if(l.modern && cvt_plain){if(!cvt_char)memory.store(GuestAddress{facet+2*l.p},32,0x10ffffU);}
                else if(l.modern)memory.write(GuestAddress{facet+2*l.p},msvcp_locale_vectors::conversion(*category));
                s.facet_locales.emplace(facet,metadata);put(a(0),facet);
            }catch(...){for(const auto resource:metadata.resources)(void)free_heap(memory,resource,state);s.facet_locales.erase(facet);(void)free_heap(memory,facet,state);throw;}
        }
        return done(2);
    }
    if(method=="FacetDelete"){
        if(a(0)&2U)throw HostCallFault("VC10 facet 不接受陣列刪除");
        if(s.owned_locale_imps.contains(object)){
            Operation op;op.service=service;op.modern=true;op.element=l.element;op.kind="destroy_locale_imp";op.object=object;op.final_result=a(0);
            const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
        }
        if(const auto locale=s.facet_locales.find(object);locale!=s.facet_locales.end()){for(const auto resource:locale->second.resources)(void)free_heap(memory,resource,state);s.facet_locales.erase(locale);}
        else if(l.modern){const auto type=ptr(object);if(type && (type==m.tables14[0].ctype || type==m.tables14[1].ctype || type==m.tables14[1].ctype16))tidy_msvcp_ctype(object);}
        if((a(0)&1U) && !free_heap(memory,object,state))throw HostCallFault("VC10 facet 配置無效");return done(object);
    }
    if(!l.modern && method=="is" && name.find("ctype@")!=name.npos)return done((character_mask(static_cast<char16_t>(a(1)))&a(0))!=0);
    if(method=="always_noconv")return virtual_call(object,l.facet_slot(1),{});
    if((l.modern || narrow10 || base10) && (name.find("codecvt@")!=name.npos || name.find("codecvt_base@")!=name.npos)){
        if(method=="length")return virtual_call(object,l.facet_slot(7),{a(0),a(1),a(2),a(3)});
        if(method=="encoding")return virtual_call(object,l.facet_slot(3),{});
        if(method=="max_length")return virtual_call(object,l.facet_slot(2),{});
        if(method=="_Init"){
            // codecvt<wchar_t／unsigned short>::_Init 由 locale 取得碼頁向量；其他 codecvt 沒有 locale 資料。
            if(name.find("codecvt@_WD")!=name.npos || name.find("codecvt@GD")!=name.npos){
                const auto category=current_crt_locale(state,memory).categories[2];const auto vector=object+2*l.p;memory.write(GuestAddress{vector},std::vector<std::uint8_t>(44));
                memory.store(GuestAddress{vector},32,category.codepage);memory.store(GuestAddress{vector+4},32,category.maximum_character_bytes);memory.store(GuestAddress{vector+8},32,category.codepage==0);
                for(unsigned c=0;c<256;++c)if(category.lead[c]){const auto at=vector+12+c/8;memory.store(GuestAddress{at},8,memory.load(GuestAddress{at},8)|(1U<<(c%8)));}
                Msvcp100State::FacetLocale metadata;metadata.category=category;s.facet_locales.insert_or_assign(object,std::move(metadata));
            }
            return done(0);
        }
    }
    if(method=="in" || method=="out" || method=="unshift"){
        std::vector<std::uint64_t> args;for(unsigned i=0;i<(method=="unshift"?4U:7U);++i)args.push_back(a(i));
        return virtual_call(object,l.facet_slot(method=="in"?4:method=="out"?5:6),std::move(args));
    }
    // do_* 匯出就是虛擬函式本身：直接執行同一實作（不經虛擬表，避免衍生類別呼叫基底版本時遞迴）。
    std::string codecvt_method(method);
    if((l.modern || narrow10) && method.starts_with("do_") && (name.find("codecvt@")!=name.npos || name.find("codecvt_base@")!=name.npos)){
        const std::string family=name.find("codecvt@_SD")!=name.npos?"Codecvt16":name.find("codecvt@_UD")!=name.npos?"Codecvt32":name.find("codecvt_base@")!=name.npos?"CodecvtBase":"Codecvt";
        const auto suffix=method=="do_always_noconv"?"Noconv":method=="do_max_length"?"MaxLength":method=="do_encoding"?"Encoding":method=="do_in"?"In":method=="do_out"?"Out":method=="do_unshift"?"Unshift":method=="do_length"?"Length":"";
        if(!*suffix)throw HostCallFault("未知 codecvt 虛擬函式");
        codecvt_method=family+suffix;
    }
    if(codecvt_method.starts_with("CodecvtBase")){
        // codecvt_base：do_always_noconv 為 false，do_max_length 與 do_encoding 為 1。
        return done(codecvt_method=="CodecvtBaseNoconv"?0U:1U);
    }
    if((l.modern || narrow10) && l.element==1 && codecvt_method.starts_with("Codecvt") && !codecvt_method.starts_with("Codecvt16") && !codecvt_method.starts_with("Codecvt32")){
        // codecvt<char, char, mbstate_t>：always_noconv；in／out／unshift 回 noconv（3）並把 next 設為起點，length 為 min(範圍, max)。
        if(codecvt_method=="CodecvtNoconv" || codecvt_method=="CodecvtMaxLength" || codecvt_method=="CodecvtEncoding")return done(1);
        if(codecvt_method=="CodecvtLength"){if(a(2)<a(1))throw HostCallFault("STL codecvt length 範圍無效");return done(static_cast<std::uint32_t>(std::min<std::uint64_t>({a(2)-a(1),a(3),INT32_MAX})));}
        if(codecvt_method=="CodecvtUnshift"){put(a(3),a(1));return done(3);}
        put(a(3),a(1));put(a(6),a(4));return done(3);
    }
    if(l.modern && (codecvt_method.starts_with("Codecvt16") || codecvt_method.starts_with("Codecvt32"))){
        // codecvt<char16_t／char32_t, char>：UTF-16／UTF-32 與 UTF-8 互轉。超過 _Maxcode、代理字元或不合法序列回 error（2），輸入不完整或輸出不足回 partial（1）。
        // _Mode：consume_header（4）在輸入開頭略過 UTF-8 BOM，generate_header（2）在輸出開頭寫入 BOM；是否已處理記在 _Mbstatet 的 _State 位元 0。
        const bool wide32=codecvt_method.starts_with("Codecvt32");const std::string_view operation=std::string_view(codecvt_method).substr(9);
        const auto maxcode=std::min<std::uint32_t>(0x10ffffU,static_cast<std::uint32_t>(memory.load(GuestAddress{object+2*l.p},32)));
        const auto mode=static_cast<std::uint32_t>(memory.load(GuestAddress{object+2*l.p+4},32));const unsigned unit=wide32?4U:2U;
        if(operation=="Noconv" || operation=="Encoding")return done(0);
        if(operation=="MaxLength")return done((mode&4U)?7U:4U);
        if(operation=="Unshift"){put(a(3),a(1));return done(3);}
        const auto state_at=a(0);memory.check(GuestAddress{state_at},8,Access::Write);
        const auto header_done=[&]{return (memory.load(GuestAddress{state_at+6},16)&1U)!=0;};
        const auto mark_header=[&]{memory.store(GuestAddress{state_at+6},16,memory.load(GuestAddress{state_at+6},16)|1U);};
        const auto byte=[&](std::uint64_t at){return static_cast<std::uint32_t>(memory.load(GuestAddress{at},8));};
        if(operation=="In" || operation=="Length"){
            auto from=a(1);const auto last=a(2);if(last<from)throw HostCallFault("STL codecvt 輸入範圍無效");
            const bool counting=operation=="Length";auto to=counting?0:a(4);const auto end=counting?0:a(5);
            if(!counting && (end<to || (end-to)%unit))throw HostCallFault("STL codecvt 輸出範圍無效");
            std::uint64_t produced=0;unsigned result=0;
            if((mode&4U) && !header_done()){
                const std::array<std::uint32_t,3> bom{0xefU,0xbbU,0xbfU};std::size_t matched=0;
                while(matched<3 && from+matched<last && byte(from+matched)==bom[matched])++matched;
                if(matched==3){from+=3;mark_header();}
                else if(from+matched==last && matched)result=1; // 只收到 BOM 的前段，等待其餘位元組。
                else if(from<last)mark_header();
            }
            while(!result && from<last){
                if(counting && produced>=a(3))break;
                const auto lead=byte(from);const unsigned length=lead<0x80U?1U:lead<0xc2U?0U:lead<0xe0U?2U:lead<0xf0U?3U:lead<0xf5U?4U:0U;
                if(!length){result=2;break;}
                std::uint32_t code=length==1?lead:lead&(0xffU>>(length+1));bool incomplete=false,invalid=false;
                for(unsigned i=1;i<length;++i){if(from+i>=last){incomplete=true;break;}const auto next=byte(from+i);if((next&0xc0U)!=0x80U){invalid=true;break;}code=(code<<6)|(next&0x3fU);}
                if(invalid){result=2;break;}
                if(incomplete){result=1;break;}
                if((length==3 && code<0x800U) || (length==4 && code<0x10000U) || (code>=0xd800U && code<=0xdfffU) || code>maxcode){result=2;break;}
                const unsigned units=!wide32 && code>0xffffU?2U:1U;
                if(counting){if(produced+units>a(3))break;produced+=units;from+=length;continue;}
                if((end-to)/unit<units){result=1;break;}
                if(wide32)memory.store(GuestAddress{to},32,code);
                else if(units==1)memory.store(GuestAddress{to},16,code);
                else{memory.store(GuestAddress{to},16,0xd800U+((code-0x10000U)>>10));memory.store(GuestAddress{to+2},16,0xdc00U+((code-0x10000U)&0x3ffU));}
                to+=units*unit;from+=length;
            }
            if(counting)return done(static_cast<std::uint32_t>(std::min<std::uint64_t>(from-a(1),INT32_MAX)));
            put(a(3),from);put(a(6),to);return done(result);
        }
        if(operation=="Out"){
            auto from=a(1);const auto last=a(2);auto to=a(4);const auto end=a(5);unsigned result=0;
            if(last<from || end<to || (last-from)%unit)throw HostCallFault("STL codecvt 範圍無效");
            if((mode&2U) && !header_done()){if(end-to<3)result=1;else{memory.store(GuestAddress{to},8,0xefU);memory.store(GuestAddress{to+1},8,0xbbU);memory.store(GuestAddress{to+2},8,0xbfU);to+=3;mark_header();}}
            while(!result && from<last){
                std::uint32_t code=static_cast<std::uint32_t>(memory.load(GuestAddress{from},static_cast<std::uint8_t>(unit*8)));unsigned consumed=unit;
                if(!wide32 && code>=0xd800U && code<=0xdbffU){
                    if(last-from<4){result=1;break;}
                    const auto low=static_cast<std::uint32_t>(memory.load(GuestAddress{from+2},16));if(low<0xdc00U || low>0xdfffU){result=2;break;}
                    code=0x10000U+((code-0xd800U)<<10)+(low-0xdc00U);consumed=4;
                }
                if((code>=0xd800U && code<=0xdfffU) || code>maxcode){result=2;break;}
                std::array<std::uint8_t,4> bytes{};unsigned count=0;
                if(code<0x80U)bytes[count++]=static_cast<std::uint8_t>(code);
                else if(code<0x800U){bytes[count++]=static_cast<std::uint8_t>(0xc0U|(code>>6));bytes[count++]=static_cast<std::uint8_t>(0x80U|(code&0x3fU));}
                else if(code<0x10000U){bytes[count++]=static_cast<std::uint8_t>(0xe0U|(code>>12));bytes[count++]=static_cast<std::uint8_t>(0x80U|((code>>6)&0x3fU));bytes[count++]=static_cast<std::uint8_t>(0x80U|(code&0x3fU));}
                else{bytes[count++]=static_cast<std::uint8_t>(0xf0U|(code>>18));bytes[count++]=static_cast<std::uint8_t>(0x80U|((code>>12)&0x3fU));bytes[count++]=static_cast<std::uint8_t>(0x80U|((code>>6)&0x3fU));bytes[count++]=static_cast<std::uint8_t>(0x80U|(code&0x3fU));}
                if(end-to<count){result=1;break;}
                memory.write(GuestAddress{to},std::span(bytes).first(count));to+=count;from+=consumed;
            }
            put(a(3),from);put(a(6),to);return done(result);
        }
        throw HostCallFault("未知 codecvt<char16_t／char32_t> 操作");
    }
    if(codecvt_method!=method){
        // wchar_t／unsigned short 的 do_* 匯出：以內部方法名稱重新進入同一處理（引數順序相同）。
        const auto internal_name=std::string(1,'W')+codecvt_method+(x86_?"32":"64");
        for(const auto& entry:runtime_service_descriptors())if(entry.family==modern_internal && entry.symbol==internal_name)return invoke_msvcp100(state,memory,entry);
        throw HostCallFault("codecvt 虛擬函式缺少內部入口");
    }
    if(method=="CodecvtNoconv")return done(0);
    if(method=="CodecvtMaxLength")return done(l.modern?memory.load(GuestAddress{object+2*l.p+4},32):1);
    if(method=="CodecvtEncoding")return done(l.modern?memory.load(GuestAddress{object+2*l.p+4},32)==1:0);
    if(method=="CodecvtUnshift" || method=="CodecvtLength" || method=="CodecvtIn" || method=="CodecvtOut"){
        const auto found=s.facet_locales.find(object);const auto page=found!=s.facet_locales.end()?found->second.category.codepage:l.modern?static_cast<std::uint32_t>(memory.load(GuestAddress{object+2*l.p},32)):0U;
        const auto category=windows_crt_codepage(page);if(!category)throw HostCallFault("STL codecvt 碼頁無效");
        if(l.modern){
            // VC14 wchar_t codecvt 每次只轉換一個 UTF-16 單元。半個輸入字元留給
            // 呼叫者補齊；_Mbrtowc／_Wcrtomb 不把它存入 mbstate_t。
            const auto invalid=[&]{memory.store(GuestAddress{runtime_.errno_cell},32,42);};
            const auto decode=[&](std::uint64_t from,std::uint64_t last){
                std::array<std::uint8_t,4> bytes{};
                const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(last-from,category->maximum_character_bytes));
                memory.read(GuestAddress{from},std::span(bytes).first(count));
                // UTF-8 的四位元組前導立即失敗，即使其餘位元組尚未到齊。
                if(page==65001 && bytes[0]>=0xf0)return CrtDecodedCharacter{};
                auto value=windows_crt_decode(std::span(bytes).first(count),page);
                if(value.status==CrtDecodedCharacter::Status::Complete && value.character>0xffff)return CrtDecodedCharacter{};
                return value;
            };
            if(method=="CodecvtUnshift"){
                if(a(2)<a(1))throw HostCallFault("STL codecvt unshift 範圍無效");
                put(a(3),a(1));return done(0);
            }
            auto from=a(1);const auto last=a(2);
            if(last<from)throw HostCallFault("STL codecvt 輸入範圍無效");
            if(method=="CodecvtLength"){
                for(std::uint64_t count=0;from<last && count<a(3);++count){
                    const auto value=decode(from,last);
                    if(value.status!=CrtDecodedCharacter::Status::Complete){if(value.status==CrtDecodedCharacter::Status::Invalid)invalid();break;}
                    from+=value.bytes;
                }
                return done(static_cast<std::uint32_t>(std::min<std::uint64_t>(from-a(1),INT32_MAX)));
            }
            const bool input=method=="CodecvtIn";auto to=a(4);const auto end=a(5);unsigned result=0;
            if(end<to || (input?(end-to)%2:(last-from)%2))throw HostCallFault("STL codecvt 輸出範圍無效");
            while(from<last){
                if(to==end){result=1;break;}
                if(input){
                    const auto value=decode(from,last);
                    if(value.status!=CrtDecodedCharacter::Status::Complete){result=value.status==CrtDecodedCharacter::Status::Partial?1:2;if(result==2)invalid();break;}
                    memory.store(GuestAddress{to},16,value.character);from+=value.bytes;to+=2;
                }else{
                    const auto value=static_cast<char16_t>(memory.load(GuestAddress{from},16));
                    const auto bytes=windows_crt_encode(std::u16string_view(&value,1),page);
                    if(!bytes){invalid();result=2;break;}
                    if(bytes->size()>end-to){result=1;break;}
                    memory.write(GuestAddress{to},*bytes);from+=2;to+=bytes->size();
                }
            }
            put(a(3),from);put(a(6),to);return done(result);
        }
        std::array<std::uint8_t,8> pending{};memory.read(GuestAddress{a(0)},pending);
        const auto reset=[&]{pending={};};const auto save=[&]{memory.write(GuestAddress{a(0)},pending);};
        if(method=="CodecvtUnshift"){put(a(3),a(1));return done(pending[7]?2:3);}
        if(method=="CodecvtLength"){
            auto from=a(1);const auto last=a(2);std::uint64_t chars=0;if(last<from)throw HostCallFault("STL codecvt length 範圍無效");
            if(pending[7]==0x73 && a(3)){++chars;reset();}
            while(from<last && chars<a(3)){
                const auto prefix=pending[7]==0x6d?pending[6]:0U;if(prefix>6 || (pending[7] && pending[7]!=0x6d))break;
                const auto maximum=std::min<unsigned>(6-prefix,category->maximum_character_bytes);const auto n=static_cast<std::size_t>(std::min<std::uint64_t>(last-from,maximum));
                if(!n)break;std::array<std::uint8_t,8> bytes{};std::copy_n(pending.begin(),prefix,bytes.begin());memory.read(GuestAddress{from},std::span(bytes).subspan(prefix,n));
                const auto decoded=windows_crt_decode(std::span(bytes).first(prefix+n),page);
                if(decoded.status==CrtDecodedCharacter::Status::Partial){if(prefix+n<6){reset();std::copy_n(bytes.begin(),prefix+n,pending.begin());pending[6]=static_cast<std::uint8_t>(prefix+n);pending[7]=0x6d;}break;}
                if(decoded.status!=CrtDecodedCharacter::Status::Complete || decoded.bytes<prefix)break;
                const auto units=decoded.character>0xffff?2U:1U;if(units>a(3)-chars)break;
                from+=decoded.bytes-prefix;chars+=units;reset();
            }save();return done(static_cast<std::uint32_t>(std::min<std::uint64_t>(from-a(1),INT32_MAX)));
        }
        const bool input=method=="CodecvtIn";auto from=a(1),to=a(4);unsigned result=0;
        if(a(2)<from || a(5)<to || (input?(a(5)-to)%2:(a(2)-from)%2))throw HostCallFault("STL codecvt 範圍無效");
        if(input && pending[7]==0x73){if(a(5)-to<2)result=1;else{memory.store(GuestAddress{to},16,pending[0]|(unsigned(pending[1])<<8));to+=2;reset();}}
        while(!result && from<a(2)){
            if(input){
                if(a(5)-to<2){result=1;break;}const auto prefix=pending[7]==0x6d?pending[6]:0U;if(prefix>6 || (pending[7] && pending[7]!=0x6d)){result=2;break;}
                std::array<std::uint8_t,8> bytes{};std::copy_n(pending.begin(),prefix,bytes.begin());const auto take=static_cast<std::size_t>(std::min<std::uint64_t>(a(2)-from,std::min<unsigned>(6-prefix,category->maximum_character_bytes)));
                memory.read(GuestAddress{from},std::span(bytes).subspan(prefix,take));const auto decoded=windows_crt_decode(std::span(bytes).first(prefix+take),page);
                if(decoded.status==CrtDecodedCharacter::Status::Invalid || (decoded.status==CrtDecodedCharacter::Status::Complete && decoded.bytes<prefix)){result=2;break;}
                if(decoded.status==CrtDecodedCharacter::Status::Partial){if(prefix+take>=6){result=2;break;}reset();std::copy_n(bytes.begin(),prefix+take,pending.begin());pending[6]=static_cast<std::uint8_t>(prefix+take);pending[7]=0x6d;from+=take;result=1;break;}
                from+=decoded.bytes-prefix;reset();const auto value=decoded.character;
                if(value>0xffff){const auto high=0xd800U+((value-0x10000U)>>10),low=0xdc00U+((value-0x10000U)&1023U);memory.store(GuestAddress{to},16,high);to+=2;
                    if(a(5)-to<2){pending[0]=static_cast<std::uint8_t>(low);pending[1]=static_cast<std::uint8_t>(low>>8);pending[7]=0x73;result=1;break;}memory.store(GuestAddress{to},16,low);to+=2;
                }else{memory.store(GuestAddress{to},16,value);to+=2;}
            }else{
                std::array<char16_t,2> text{};const bool prefix=pending[7]==0x74;const auto current=static_cast<char16_t>(memory.load(GuestAddress{from},16));unsigned units=1,consume=2;
                if(prefix){text[0]=static_cast<char16_t>(pending[0]|(unsigned(pending[1])<<8));text[1]=current;units=2;if(current<0xdc00 || current>0xdfff){result=2;break;}}
                else {if(pending[7]){result=2;break;}text[0]=current;
                    if(current>=0xd800 && current<=0xdbff){if(a(2)-from<4){pending[0]=static_cast<std::uint8_t>(current);pending[1]=static_cast<std::uint8_t>(current>>8);pending[7]=0x74;from+=2;result=1;break;}text[1]=static_cast<char16_t>(memory.load(GuestAddress{from+2},16));units=2;consume=4;}
                }
                const auto encoded=windows_crt_encode(std::u16string_view(text.data(),units),page);if(!encoded){result=2;break;}if(encoded->size()>a(5)-to){result=1;break;}
                memory.write(GuestAddress{to},*encoded);to+=encoded->size();from+=consume;reset();
            }
        }
        if(!result && pending[7])result=1;save();put(a(3),from);put(a(6),to);return done(result);
    }
    if(l.modern && (name.starts_with("??0facet@") || name.starts_with("??_Ffacet@") || name.starts_with("??0?$codecvt@") || name.starts_with("??_F?$codecvt@") || name.starts_with("??0codecvt_base@"))){
        // refs 在 _Locinfo 之後；char16_t／char32_t 的 (_Locinfo, maxcode, mode, refs) 另存最大碼點與標頭模式（預設 0x10FFFF、0）；預設建構閉包 refs 0。
        const bool closure=name.starts_with("??_F"),base=name.starts_with("??0codecvt_base@"),codecvt=!name.starts_with("??0facet@") && !name.starts_with("??_Ffacet@") && !base;
        const bool cvt16=name.find("codecvt@_SD")!=name.npos,cvt32=name.find("codecvt@_UD")!=name.npos,cvt_char=name.find("codecvt@DD")!=name.npos,cvt_ushort=name.find("codecvt@GD")!=name.npos;
        const bool extended=name.find("W4_Codecvt_mode@")!=name.npos,locinfo=name.find("_Locinfo@")!=name.npos;
        const unsigned size=codecvt?(cvt16 || cvt32?2*l.p+8:cvt_char?2*l.p:64U):2*l.p;
        memory.write(GuestAddress{object},std::vector<std::uint8_t>(size));
        put(object,base?m.codecvt_base14:!codecvt?m.facet_table14:cvt16?tables.codecvt16:cvt32?tables.codecvt32:cvt_ushort?tables.codecvt_ushort:tables.codecvt);
        put_refs(object,closure?0:a(extended?3:locinfo?1:0));
        if(cvt16 || cvt32){memory.store(GuestAddress{object+2*l.p},32,extended?static_cast<std::uint32_t>(a(1)):0x10ffffU);memory.store(GuestAddress{object+2*l.p+4},32,extended?static_cast<std::uint32_t>(a(2)):0U);}
        if(codecvt && !cvt16 && !cvt32 && !cvt_char){const auto category=current_crt_locale(state,memory).categories[2];const auto vector=object+2*l.p;
            memory.store(GuestAddress{vector},32,category.codepage);memory.store(GuestAddress{vector+4},32,category.maximum_character_bytes);memory.store(GuestAddress{vector+8},32,category.codepage==0);
            for(unsigned c=0;c<256;++c)if(category.lead[c]){const auto at=vector+12+c/8;memory.store(GuestAddress{at},8,memory.load(GuestAddress{at},8)|(1U<<(c%8)));}
            Msvcp100State::FacetLocale metadata;metadata.category=category;s.facet_locales.insert_or_assign(object,std::move(metadata));
        }return done(closure?0:object);
    }
    if(l.modern && (name.starts_with("??1facet@") || name.starts_with("??1?$codecvt@"))){s.facet_locales.erase(object);put(object,m.facet_table14);return done(0);}
    // ctype<char／wchar_t／unsigned short> 的建構、解構、_Init 與 _Tidy：只寫 MSVC 物件本身的欄位，不越過 sizeof(ctype)——
    // vptr、refs、_Ctypevec（2 個指標寬之後），寬字元版另有 _Cvtvec（x86 +24、x64 +48，44 位元組）。
    if(l.modern && name.find("?$ctype@")!=name.npos && (name.starts_with("??0?$ctype@") || name.starts_with("??_F?$ctype@") || name.starts_with("??1?$ctype@") || method=="_Init" || method=="_Tidy")){
        const auto vector=object+2*l.p,table_at=vector+(x86_?4U:8U),delfl_at=vector+2*l.p,cvt_at=object+(x86_?24U:48U);
        const bool narrow_type=l.element==1,ushort_type=name.find("ctype@G@")!=name.npos;
        if(method=="_Tidy"){tidy_msvcp_ctype(object);return done(0);}
        if(method=="_Init"){write_ctypevec(vector);if(!narrow_type)write_cvtvec(cvt_at);return done(0);}
        if(name.starts_with("??1")){
            tidy_msvcp_ctype(object);
            put(object,m.facet_table14);return done(0);
        }
        // 建構：(_Locinfo, refs) 依該 _Locinfo 目前套用的 CRT locale 填入；char 的 (表, 是否刪除, refs) 與寬字元的 (refs) 以預設 _Locinfo（"C"）初始化。
        const bool closure=name.starts_with("??_F"),by_locinfo=name.find("_Locinfo@")!=name.npos,table_constructor=narrow_type && !by_locinfo;
        const auto size=narrow_type?6*l.p:(x86_?24U:48U)+44U;memory.check(GuestAddress{object},size,Access::Write);memory.fill(GuestAddress{object},0,size);
        put(object,builtin_constant_address(service.family,msvcp_ctype_lifetime::tables[narrow_type?1:ushort_type?2:3]).value);put_refs(object,closure?0:a(by_locinfo?1:table_constructor?2:0));
        if(by_locinfo){write_ctypevec(vector);if(!narrow_type)write_cvtvec(cvt_at);}
        else if(table_constructor){
            // MSVC 在 "C" 的 _Init 之後立即 _Tidy 再換表：最終碼頁 0、無名稱；未給表時用 classic 表且不擁有。
            const auto table=closure?0:a(0);put(table_at,table?table:m.ctype_masks14);memory.store(GuestAddress{delfl_at},32,table && (a(1)&255U)?UINT32_MAX:0U);
        }else{
            const auto copy=allocate_heap(memory,512);if(!copy){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
            std::array<std::uint8_t,512> masks{};memory.read(GuestAddress{m.ctype_masks14},masks);memory.write(GuestAddress{copy},masks);
            put(table_at,copy);memory.store(GuestAddress{delfl_at},32,1);
            std::array<std::uint8_t,44> classic{};classic[4]=1;classic[8]=1;memory.write(GuestAddress{cvt_at},classic); // 碼頁 0、最大 1 位元組、C locale
        }
        return done(closure?0:object);
    }
    // 區間多載的簽章含指標；x64 與 x86 裝飾名都只在此處出現 P。
    const bool ctype_range=name.find("@?$ctype@")!=name.npos && name.substr(name.rfind("@@")+2).find('P')!=name.npos;
    // 公開包裝轉呼叫的虛擬函式仍是本引擎的基底實作（facet 沒有覆寫）時直接計算，不經客體回呼；引數與虛擬函式相同。
    std::string devirtualized;
    const auto base_virtual=[&](unsigned slot,std::string_view operation){
        const auto entry=std::string(1,l.element==1?'D':'W')+std::string(operation)+(x86_?"32":"64");
        return ptr(ptr(object)+slot*l.p)==resolve(msvcp_detail::modern_internal(l.variant()),entry).value;
    };
    // ctype 分類公開成員：char 版依物件自己的 _Ctypevec 表（MSVC 標頭內聯語義，不經虛擬函式）；
    // 寬字元版轉呼叫 do_is／do_scan_is／do_scan_not（衍生 facet 的覆寫一併生效，基底實作直接計算）。
    if(l.modern && name.find("@?$ctype@")!=name.npos && (method=="is" || method=="scan_is" || method=="scan_not" || method=="table" || method=="classic_table")){
        if(method=="classic_table")return done(m.ctype_masks14);
        const auto own_table=[&]{const auto value=ptr(object+2*l.p+(x86_?4U:8U));return value?value:m.ctype_masks14;};
        if(method=="table")return done(own_table());
        const bool scan=method!="is";
        if(l.element==1){
            const auto masks=own_table();const auto mask_of=[&](std::uint64_t c){return static_cast<std::uint32_t>(memory.load(GuestAddress{masks+(c&255U)*2},16));};
            if(!scan && !ctype_range)return done((mask_of(a(1))&a(0)&0xffffU)!=0);
            if(!scan){
                const auto first=a(0),last=a(1),output=a(2);if(last<first)throw HostCallFault("STL ctype 分類範圍無效");const auto count=last-first;
                memory.check(GuestAddress{first},static_cast<std::size_t>(count),Access::Read);memory.check(GuestAddress{output},static_cast<std::size_t>(count*2),Access::Write);
                for(std::uint64_t i=0;i<count;++i)memory.store(GuestAddress{output+i*2},16,mask_of(memory.load(GuestAddress{first+i},8)));return done(last);
            }
            auto first=a(1);const auto last=a(2);if(last<first)throw HostCallFault("STL ctype 掃描範圍無效");
            const auto wanted=static_cast<std::uint32_t>(a(0)&0xffffU);const bool want_match=method=="scan_is";
            while(first<last && ((mask_of(memory.load(GuestAddress{first},8))&wanted)!=0)!=want_match)++first;return done(first);
        }
        const unsigned slot=method=="scan_is"?5U:method=="scan_not"?6U:ctype_range?3U:4U;
        const std::string operation=method=="scan_is"?"CtypeScanIs":method=="scan_not"?"CtypeScanNot":ctype_range?"CtypeIsRange":"CtypeIs";
        if(!base_virtual(slot,operation))return virtual_call(object,slot,scan?std::vector<std::uint64_t>{a(0)&0xffffU,a(1),a(2)}:
            ctype_range?std::vector<std::uint64_t>{a(0),a(1),a(2)}:std::vector<std::uint64_t>{a(0)&0xffffU,a(1)&0xffffU});
        devirtualized=operation;
    }
    if(l.modern && (method=="tolower" || method=="toupper")){
        const auto slot=(l.element==1?3U:7U)+(method=="toupper"?2U:0U)+(ctype_range?0U:1U);
        const std::string operation=std::string(method=="toupper"?"CtypeUpper":"CtypeLower")+(ctype_range?"Range":"");
        if(!base_virtual(slot,operation))return virtual_call(object,slot,ctype_range?std::vector<std::uint64_t>{a(0),a(1)}:std::vector<std::uint64_t>{a(0)});
        devirtualized=operation;
    }
    // ctype::widen／narrow 單字元公開包裝：與標頭內聯版本相同轉呼叫 do_widen／do_narrow（衍生 facet 的覆寫一併生效）。
    if(l.modern && (method=="widen" || method=="narrow") && name.find("@?$ctype@")!=name.npos){
        const bool widen=method=="widen";const auto slot=(l.element==1?8U:12U)+(widen?0U:2U)-(ctype_range?1U:0U);
        const std::string operation=std::string(widen?"CtypeWiden":"CtypeNarrow")+(ctype_range?"Range":"");
        if(!base_virtual(slot,operation)){
            if(ctype_range)return virtual_call(object,slot,widen?std::vector<std::uint64_t>{a(0),a(1),a(2)}:std::vector<std::uint64_t>{a(0),a(1),a(2)&255U,a(3)});
            return virtual_call(object,slot,widen?std::vector<std::uint64_t>{a(0)&255U}:std::vector<std::uint64_t>{a(0)&(l.element==1?255U:65535U),a(1)&255U});
        }
        devirtualized=operation;
    }
    // ctype 虛擬函式的基底實作：衍生 facet 直接呼叫時與內部 vtable 入口走同一流程。
    const bool ctype_virtual=method.starts_with("do_") && name.find("@?$ctype@")!=name.npos;
    if(method.starts_with("Ctype") || ctype_virtual || !devirtualized.empty()){
        const std::string_view operation=!devirtualized.empty()?std::string_view(devirtualized):!ctype_virtual?method:method=="do_is"?(ctype_range?"CtypeIsRange":"CtypeIs"):method=="do_scan_is"?"CtypeScanIs":method=="do_scan_not"?"CtypeScanNot":
            method=="do_tolower"?(ctype_range?"CtypeLowerRange":"CtypeLower"):method=="do_toupper"?(ctype_range?"CtypeUpperRange":"CtypeUpper"):method=="do_widen"?(ctype_range?"CtypeWidenRange":"CtypeWiden"):(ctype_range?"CtypeNarrowRange":"CtypeNarrow");
        if(operation=="CtypeIs")return done((character_mask(static_cast<char16_t>(a(1)))&a(0))!=0);
        if(operation=="CtypeIsRange"){
            if(a(1)<a(0) || (a(1)-a(0))%l.element)throw HostCallFault("STL ctype 分類範圍無效");const auto count=(a(1)-a(0))/l.element;
            for(std::uint64_t i=0;i<count;++i)memory.store(GuestAddress{a(2)+i*2},16,character_mask(static_cast<char16_t>(memory.load(GuestAddress{a(0)+i*l.element},l.character_bits()))));return done(a(1));
        }
        if(operation=="CtypeScanIs" || operation=="CtypeScanNot"){
            auto first=a(1);if(a(2)<first || (a(2)-first)%l.element)throw HostCallFault("STL ctype 掃描範圍無效");
            while(first<a(2)){const bool matches=(character_mask(static_cast<char16_t>(memory.load(GuestAddress{first},l.character_bits())))&a(0))!=0;if(matches==(operation=="CtypeScanIs"))break;first+=l.element;}return done(first);
        }
        const bool lower=operation.starts_with("CtypeLower"),upper=operation.starts_with("CtypeUpper"),range=operation.ends_with("Range");
        const bool widen=operation.starts_with("CtypeWiden"),narrow=operation.starts_with("CtypeNarrow");
        const auto locale=s.facet_locales.find(object);auto category=locale==s.facet_locales.end()?CrtLocaleCategory{}:locale->second.category;
        // 客體內聯建構的衍生 ctype 不在表內，語系名稱保存在它自己的 _Ctypevec。
        if(locale==s.facet_locales.end() && l.modern)if(const auto locale_name=ptr(object+(x86_?20U:40U)))if(const auto named=windows_crt_locale(read_utf16(memory,GuestAddress{locale_name})))category=*named;
        const auto convert=[&](std::uint32_t c,std::uint32_t fallback=0)->std::uint32_t{
            if(l.element==1){if(lower || upper){const auto& table=windows_crt_character_table(category);return (upper?table.upper:table.lower)[c&255U];}return c&255U;}
            if(lower || upper)return windows_crt_map_character(static_cast<char16_t>(c),category,upper);
            if(widen){const std::array<std::uint8_t,1> input{static_cast<std::uint8_t>(c)};const auto character=windows_crt_decode(input,category.codepage);
                return character.status==CrtDecodedCharacter::Status::Complete && character.character<=65535?character.character:65535U;}
            if(narrow){const char16_t character=static_cast<char16_t>(c);const auto bytes=windows_crt_encode(std::u16string_view(&character,1),category.codepage);
                return bytes && bytes->size()==1?bytes->front():fallback&255U;}
            return c;
        };
        if(!range){const auto c=static_cast<std::uint32_t>(a(0))&((1U<<((widen?1:l.element)*8))-1U);return done(convert(c,static_cast<std::uint32_t>(a(1))));}
        const auto first=a(0),last=a(1);if(last<first || (last-first)%(widen?1:l.element))throw HostCallFault("STL ctype 範圍無效");
        if(lower || upper){memory.check(GuestAddress{first},static_cast<std::size_t>(last-first),Access::Read);memory.check(GuestAddress{first},static_cast<std::size_t>(last-first),Access::Write);
            for(auto at=first;at<last;at+=l.element)memory.store(GuestAddress{at},l.character_bits(),convert(static_cast<std::uint32_t>(memory.load(GuestAddress{at},l.character_bits()))));}
        else {const auto target=a(widen?2:3);const auto count=(last-first)/(widen?1:l.element);
            memory.check(GuestAddress{first},static_cast<std::size_t>(last-first),Access::Read);memory.check(GuestAddress{target},static_cast<std::size_t>(count*(widen?l.element:1)),Access::Write);
            for(std::uint64_t i=0;i<count;++i){const auto c=memory.load(GuestAddress{first+i*(widen?1:l.element)},widen?8:l.character_bits());memory.store(GuestAddress{target+i*(widen?l.element:1)},widen?l.character_bits():8,convert(static_cast<std::uint32_t>(c),static_cast<std::uint32_t>(a(2))));}}
        return done(last);
    }
    if(const auto standard=s.standard_buffers.find(object);standard!=s.standard_buffers.end() && standard->second==0 &&
       (method=="StreamUnderflow" || method=="StreamUflow" || method=="StreamPbackfail" || method=="StreamXsgetn")){
        Operation op;op.service=service;op.modern=l.modern;op.element=l.element;op.kind="standard_input";
        op.buffer=runtime_base_.value+0x800;
        if(method=="StreamPbackfail"){
            if((a(0)&l.int_mask())==l.eof())return done(l.eof());
            op.output=a(0)&(l.element==1?255U:65535U);
        }else if(method=="StreamXsgetn"){
            op.limit=a(1);
            if(!op.limit || op.limit>INT64_MAX)return done(0,true);
            op.output=a(0);
        }
        const auto token=s.next++;s.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    if(const auto standard=s.standard_buffers.find(object);standard!=s.standard_buffers.end() &&
       (method=="StreamOverflow" || method=="StreamXsputn" || method=="StreamSync")){
        Operation op;op.service=service;op.modern=l.modern;op.element=l.element;op.kind="standard_output";
        op.buffer=runtime_base_.value+0x800+128*standard->second;
        if(method=="StreamOverflow"){
            if((a(0)&l.int_mask())==l.eof())return done(0);
            op.output=a(0)&(l.element==1?255U:65535U);
        }else if(method=="StreamXsputn"){
            const auto count=a(1);
            if(!count || count>INT64_MAX)return done(0,true);
            op.output=a(0);op.limit=count;
        }
        const auto token=s.next++;s.operations.emplace(token,std::move(op));
        return resume_msvcp100(state,memory,token,0);
    }
    const auto class_owner=name.substr(name.find('@')+1);
    const bool buffer=class_owner.starts_with("?$basic_streambuf@") || name.starts_with("??0?$basic_streambuf@") || name.starts_with("??1?$basic_streambuf@") || method.starts_with("Stream");
    if(buffer){
        if(method=="setbuf" || method=="StreamSetbuf")return done(object);
        if(method=="sync" || method=="StreamSync")return done(0);
        if(method=="seekoff" || method=="seekpos" || method=="StreamSeekoff" || method=="StreamSeekpos"){
            const auto output=a(0);
            write_invalid_position(memory,output);
            return done(output);
        }
    }
    if(buffer && (method=="_Lock" || method=="_Unlock" || method=="StreamLock" || method=="StreamUnlock")){
        if(l.modern)return done(0); // VC14 basic_streambuf 的基底契約；filebuf 以覆寫方法鎖定 FILE。
        start_callbacks(state,memory,{{resolve("kernel32.dll",method=="_Lock" || method=="StreamLock"?"EnterCriticalSection":"LeaveCriticalSection").value,{ptr(object+l.p)}}},Continuation::Return,0);return {};
    }
    if(method=="getloc"){
        const auto loc=ptr(object+(buffer?l.buffer_locale():l.locale));const auto imp=ptr(loc+l.locale_pointer());memory.check(GuestAddress{a(0)},l.locale_size(),Access::Write);
        if(!l.modern){put(a(0),imp);const auto n=refs(imp);if(n!=(x86_?UINT32_MAX:UINT64_MAX))put_refs(imp,n+1);return done(a(0));}
        Operation op;op.service=service;op.modern=true;op.element=l.element;op.kind="copy_locale";op.object=imp;op.output=a(0);
        const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
    }
    const bool ios=name.find("basic_ios@")!=name.npos;
    const bool input_stream=name.find("basic_istream@")!=name.npos;
    const bool output_stream=name.find("basic_ostream@")!=name.npos;
    // VC14 ios_base 狀態（goodbit 0、eofbit 1、failbit 2、badbit 4，例外遮罩緊接其後）與格式欄位的存取子。
    // 靜態成員（_Ios_base_dtor 等）沒有 this，不讀取物件狀態。

    if(buffer && !name.starts_with("??")){
        const msvcp_streambuf::HostMemory access{memory,bits};
        const msvcp_streambuf::BufferedIO<msvcp_streambuf::HostMemory> io{{access,object,l.buffer_layout(),l.element}};
        if(method=="in_avail"){
            if(const auto n=io.cursor.available(false);n>0)return done(static_cast<unsigned>(n),l.stream_bits()==64);
            const bool promote=!x86_ && l.version==60;
            if(!promote && (!x86_ || l.stream_bits()==32))return virtual_call(object,5,{});
            // VC6 Win64 的 showmanyc 回傳有號 int；VC10 起 Win32 的 streamsize 回傳使用 EDX:EAX。
            GuestCallback cb{ptr(ptr(object)+l.slot(5)*l.p),{object}};
            cb.x86_register_arguments=x86_?1:0;cb.wide_result=x86_;
            return nested_continuation(state,memory,"msvcp virtual streamsize",[service,cb,promote](GuestState& cpu,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
                auto value=co_await service_callback::call_native(cb);
                if(promote)value=static_cast<std::uint64_t>(static_cast<std::int64_t>(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value))));
                WindowsCall(cpu,m,service).return_to(cpu,value,true);co_return std::nullopt;
            });
        }
        if(method=="sgetc")return io.cursor.available(false)>0?done(io.peek()):virtual_call(object,6,{});
        if(method=="sbumpc")return io.cursor.available(false)>0?done(io.take()):virtual_call(object,7,{});
        if(method=="pubsync")return virtual_call(object,13,{});
        if(method=="swap"){
            // 與 MSVC 相同經 setg／setp 交換讀寫區（間接指標維持指向各自欄位），並交換 locale 指標。
            const auto other=a(0);
            if(other!=object){
                const auto area=[&](std::uint64_t self,bool put_side){
                    const auto next=ptr(ptr(self+l.next_indirect(put_side)));const auto count=static_cast<std::int32_t>(memory.load(GuestAddress{ptr(self+l.count_indirect(put_side))},32));
                    return std::array<std::uint64_t,3>{ptr(ptr(self+l.first_indirect(put_side))),next,next?next+static_cast<std::uint64_t>(static_cast<std::int64_t>(count)*l.element):0};};
                const auto assign=[&](std::uint64_t self,bool put_side,const std::array<std::uint64_t,3>& value){
                    put(ptr(self+l.first_indirect(put_side)),value[0]);put(ptr(self+l.next_indirect(put_side)),value[1]);
                    memory.store(GuestAddress{ptr(self+l.count_indirect(put_side))},32,static_cast<std::uint32_t>(static_cast<std::int64_t>(value[2]-value[1])/l.element));};
                for(const bool put_side:{true,false}){const auto mine=area(object,put_side),theirs=area(other,put_side);assign(object,put_side,theirs);assign(other,put_side,mine);}
                const auto locale_mine=ptr(object+l.buffer_locale());put(object+l.buffer_locale(),ptr(other+l.buffer_locale()));put(other+l.buffer_locale(),locale_mine);
            }
            return done(0);
        }
        // 基底沒有後備來源。
        if(method=="pbackfail" || method=="underflow" || method=="overflow")return done(l.eof());
        // sungetc／sputbackc：讀取區有前一個字元（sputbackc 另須相符）時退回一格，否則交給 pbackfail（第 4 格）。
        if(method=="sungetc" || method=="sputbackc"){
            const bool match=method=="sputbackc";
            const auto wanted=match?static_cast<unsigned>(a(0))&((1U<<l.character_bits())-1U):l.eof();
            unsigned result;
            return io.putback(match,wanted,result)?done(result):virtual_call(object,4,{wanted});
        }
        // stossc：丟棄一個字元；讀取區用完時呼叫 uflow（第 7 格），結果不回傳。
        if(method=="stossc"){
            if(io.cursor.available(false)>0){io.cursor.advance(false,1,false);return done(0);}
            GuestCallback callback{ptr(ptr(object)+l.slot(7)*l.p),{object}};callback.x86_register_arguments=x86_?1:0;start_callbacks(state,memory,{std::move(callback)},Continuation::Return,0);return {};
        }
        // pubseekoff／pubseekpos／pubsetbuf 轉給虛擬 seekoff（10）、seekpos（11）、setbuf（12）：x86 VC10／VC14 的 64 位元 streamoff／streamsize 拆成兩個 DWORD，
        // fpos 以 6 個 DWORD 傳值（x64 以指標）；VC9 x86 的 streamoff／streamsize 為 32 位元。
        const bool split_wide=x86_ && !l.legacy;
        const auto push=[&](std::vector<std::uint64_t>& out,std::uint64_t value,bool wide){out.push_back(x86_?value&UINT32_MAX:value);if(wide)out.push_back(value>>32);};
        const auto seek_flag=[&](unsigned i){
            const auto v=a(i);
            return name.ends_with("F@Z")?static_cast<std::uint32_t>(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(v))):static_cast<std::uint32_t>(v);
        };
        if(method=="pubseekoff"){
            std::vector<std::uint64_t> args{a(0)};push(args,a(1),split_wide);
            args.push_back(seek_flag(2));args.push_back(seek_flag(3));return virtual_call(object,10,std::move(args));
        }
        if(method=="pubseekpos"){
            std::vector<std::uint64_t> args{a(0)};
            if(x86_)for(unsigned i=1;i<=sizeof(msvcp_streambuf::Position)/4;++i)args.push_back(a(i));
            else{
                // Win64 的 32-byte home area 屬於當前成員。虛擬呼叫另有框架，可在此保存獨立的 fpos 傳值副本。
                const auto local=state.reg(Gpr::Rsp)+8;
                memory.move(GuestAddress{local},GuestAddress{a(1)},sizeof(msvcp_streambuf::Position));args.push_back(local);
            }
            args.push_back(seek_flag(x86_?7:2));return virtual_call(object,11,std::move(args));
        }
        if(method=="pubsetbuf"){std::vector<std::uint64_t> args{a(0)};push(args,a(1),split_wide);return virtual_call(object,12,std::move(args));}
        // VC8／9 基底 xsgetn 與 _Sgetn_s 都派送 _Xsgetn_s；無容量參數的多載傳入 size_t(-1)。
        if((l.version==80 || l.version==90) && (method=="_Sgetn_s" || method=="xsgetn" || method=="StreamXsgetn")){
            const bool bounded=method=="_Sgetn_s";
            GuestCallback cb{ptr(ptr(object)+7*l.p),{object,a(0),bounded?a(1):x86_?UINT32_MAX:UINT64_MAX,a(bounded?2:1)}};
            cb.x86_register_arguments=x86_?1:0;start_callbacks(state,memory,{std::move(cb)},Continuation::ReturnCallback);return {};
        }

    }
    if(input_stream && method=="isfx")return done(0); // MSVC 的 isfx 沒有收尾工作。
    if(class_owner.starts_with("Init@ios_base@") && name.starts_with("??4"))return done(object);
    const auto destroy_ios_object=[&](std::uint64_t self)->std::optional<std::uint32_t>{
        Operation op;op.service=service;op.modern=l.modern;op.element=l.element;op.kind="destroy_ios";op.object=self;op.objects.push_back(self);
        const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
    };
    if(ios && name.starts_with("??1"))return destroy_ios_object(object);
    if(method=="IosDelete"){
        const auto recorded=s.ios_objects.find(object);
        std::uint64_t owner,size;
        if(recorded!=s.ios_objects.end()){owner=recorded->second.first;size=recorded->second.second;}
        else if(const auto t=s.stream_sizes10.find(ptr(object));!l.modern && t!=s.stream_sizes10.end()){
            owner=object-t->second.first;size=t->second.second;
        }else throw HostCallFault("STL ios 物件生命週期無效");
        const auto offset=object-owner;
        Operation op;op.service=service;op.modern=l.modern;op.element=l.element;op.kind="destroy_ios";op.object=owner;op.output=a(0);op.final_result=owner;
        if(a(0)&2U){const auto count=ptr(owner-l.p);if(count>1048576)throw HostCallFault("STL ios 陣列長度無效");for(auto i=count;i>0;--i)op.objects.push_back(owner+(i-1)*size+offset);}
        else op.objects.push_back(object);
        const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
    }
    if(method=="StreamOverflow" || method=="StreamPbackfail" || method=="StreamUnderflow")return done(l.eof());
    if(method=="StreamShowmany" || (buffer && method=="showmanyc"))return done(0,l.stream_bits()==64);
    if(method=="StreamImbue" || (buffer && method=="imbue"))return done(0);
    const auto transfer_count=[&](unsigned index){
        const auto n=a(index);return n<=(l.stream_bits()==32?static_cast<std::uint64_t>(INT32_MAX):INT64_MAX)?n:std::uint64_t{0};
    };
    Operation op;op.service=service;op.object=object;op.buffer=object;op.kind=std::string(method);op.modern=l.modern;op.element=l.element;
    if(buffer && (name.starts_with("??1") || method=="StreamDelete")){
        put(object,buffer_table);
        op.kind="destroy_buffer";op.output=method=="StreamDelete"?a(0):0;op.final_result=method=="StreamDelete"?object:0;
        if(op.output&2U){const auto count=ptr(object-l.p);if(count>1048576)throw HostCallFault("STL streambuf 陣列長度無效");for(auto i=count;i>0;--i)op.objects.push_back(object+(i-1)*l.buffer_size);}
        else op.objects.push_back(object);
    }else if(method=="sgetc" || method=="snextc" || method=="uflow" || method=="StreamUflow"){}
    else if(method=="sputc"){op.output=a(0)&((1U<<(l.element*8))-1U);}
    else if(method=="sputn" || method=="sgetn"){op.output=a(0);op.limit=a(1);}
    else if(method=="_Xsgetn_s" || method=="StreamXsgetnSafe"){
        // VC9 基底 _Xsgetn_s {緩衝區, 緩衝區大小, 數量}：讀取 min(大小, 數量) 個字元，其餘與 xsgetn 相同。
        op.kind="read";op.output=a(0);op.limit=std::min(a(1),transfer_count(2));
    }else if(method=="xsgetn" || method=="xsputn" || method=="StreamXsgetn" || method=="StreamXsputn"){
        op.kind=method=="xsputn" || method=="StreamXsputn"?"write":"read";op.output=a(0);op.limit=transfer_count(1);
    }else if(input_stream || output_stream){
        op.ios=object+static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(memory.load(GuestAddress{ptr(object)+4},32))));op.buffer=ptr(op.ios+l.ios_size);
        if((name.starts_with("??6") || name.starts_with("??5")) && name.find("P6A")!=name.npos){
            const bool ios_manipulator=name.find("ios_base@")!=name.npos || name.find("basic_ios@")!=name.npos;
            start_callbacks(state,memory,{{a(0),{ios_manipulator?op.ios:object}}},ios_manipulator?Continuation::Return:Continuation::ReturnCallback,object);return {};
        }
        if(output_stream){
            if(method=="_Osfx" || method=="osfx" || method=="flush")op.kind=method=="flush"?"ostream_flush":"ostream_suffix";
            // opfx：輸出 sentry 的前置（good 時 flush tie），回傳 good()。
            else if(method=="opfx")op.kind="prefix_output";
            else if(method=="put"){op.kind="ostream_put";op.output=a(0)&((1U<<(l.element*8))-1U);op.limit=1;}
            else if(name.starts_with("??6") && name.find("V?$basic_streambuf@")!=name.npos){op.kind="ostream_buffer";op.limit=a(0);}
            else if(name.starts_with("??6")){
                const auto locale=ptr(op.ios+l.locale),imp=locale?ptr(locale+l.locale_pointer()):0;const auto id=l.element==1?4U:7U;
                const auto num_put=l.modern && imp && ptr(imp+3*l.p)>id?ptr(ptr(imp+2*l.p)+id*l.p):0;
                if(num_put){
                    const bool single=name.ends_with("@M@Z"),floating=single || name.ends_with("@N@Z") || name.ends_with("@O@Z"),pointer=name.ends_with("@PEBX@Z") || name.ends_with("@PBX@Z");
                    const bool wide=name.ends_with("@_J@Z") || name.ends_with("@_K@Z") || pointer;
                    op.kind="ostream_number_facet";op.limit=num_put;op.count=a(0);op.final_wide=wide || floating;
                    if(floating){std::uint64_t raw=x86_?a(0):0;if(!x86_)for(unsigned i=0;i<(single?4U:8U);++i)raw|=std::uint64_t{state.xmm[1][i]}<<(i*8);
                        op.count=single?std::bit_cast<std::uint64_t>(static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(raw)))):raw;op.output=name.ends_with("@O@Z")?4:5;
                    }else if(pointer){op.output=3; // num_put 虛擬表依 MSVC 反向宣告順序：3 const void*、4 long double、5 double…10 bool。
                    }else if(name.ends_with("@_N@Z")){op.count=static_cast<std::uint8_t>(a(0))!=0;op.output=10;}
                    else if(wide)op.output=name.ends_with("@_J@Z")?7:6;
                    else {op.output=name.ends_with("@G@Z") || name.ends_with("@I@Z") || name.ends_with("@K@Z")?8:9;
                        if(name.ends_with("@F@Z")){const auto flags=memory.load(GuestAddress{op.ios+l.flags},32)&0xe00U;op.count=flags==0x400 || flags==0x800?static_cast<std::uint16_t>(a(0)):static_cast<std::uint32_t>(static_cast<std::int32_t>(std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(a(0)))));}
                        else if(name.ends_with("@G@Z"))op.count=static_cast<std::uint16_t>(a(0));else op.count=static_cast<std::uint32_t>(a(0));}
                    op.scratch=allocate_heap(memory,32);if(!op.scratch){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
                    memory.fill(GuestAddress{op.scratch},0,32);put(op.scratch+16+l.p,op.buffer);
                    const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
                }
                op.kind="ostream_number";op.count=a(0);
                if(!x86_ && (name.ends_with("@M@Z") || name.ends_with("@N@Z") || name.ends_with("@O@Z"))){op.count=0;for(unsigned i=0;i<(name.ends_with("@M@Z")?4U:8U);++i)op.count|=std::uint64_t{state.xmm[1][i]}<<(i*8);}
            }else throw HostCallFault("未知 STL ostream 操作");
        }else if(method=="_Ipfx" || method=="ipfx"){op.kind="prefix";op.skip=!a(0);}
        else if(name.starts_with("??5") && name.find("basic_streambuf@")!=name.npos){
            op.kind="istream_buffer";op.limit=a(0);op.skip=true;op.delimiter=UINT64_MAX;
        }
        else if(name.starts_with("??5")){op.kind="number";op.output=a(0);op.skip=true;}
        else throw HostCallFault("未知 VC10 istream 操作");
    }else throw HostCallFault("未知 VC10 STL 操作");
    const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
}

std::optional<std::uint32_t> WindowsServices::resume_msvcp100(GuestState& state,GuestMemory& memory,std::uint64_t token,std::uint64_t value){
    auto& s=*msvcp100_;auto& op=s.operations.at(token);
    const auto l=operation_layout(x86_,op);
    const auto bits=static_cast<std::uint8_t>(l.p*8);
    auto& m=s.runtimes[l.variant()];const auto* const modern_dll=msvcp_detail::modern_dll(l.variant());
    const WindowsCall call(state,memory,op.service);
    const auto ptr=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto put=[&](std::uint64_t at,std::uint64_t v){memory.store(GuestAddress{at},bits,v);};
    const auto finish=[&](std::uint64_t result,bool wide=false)->std::optional<std::uint32_t>{
        // 所有輸出 sentry 共用收尾；_Osfx 本身沒有 sentry，也不重複鎖定或 flush tie。
        if(!op.suffix_done && op.ios && (op.kind.starts_with("ostream_") || (op.position && !op.position->input))){
            op.suffix_done=true;
            const bool unwinding=op.kind!="ostream_suffix" && std::any_of(exceptions_.stack.begin(),exceptions_.stack.end(),[](const ExceptionDispatch& item){return item.code==0xe06d7363U && !item.msvc.entered_catch;});
            if(op.buffer && !op.failure_bits && !op.rethrow_exception && !op.allocation_failure && !unwinding &&
               !memory.load(GuestAddress{op.ios+l.state},32) && (memory.load(GuestAddress{op.ios+l.flags},32)&2U)){
                op.completed=true;op.final_result=result;op.final_wide=wide;op.callback=52;
                GuestCallback cb{ptr(ptr(op.buffer)+l.slot(13)*l.p),{op.buffer}};cb.x86_register_arguments=x86_?1:0;cb.exception_policy=GuestExceptionPolicy::CaptureCpp;
                start_callbacks(state,memory,{std::move(cb)},Continuation::Msvcp100Operation,token);return {};
            }
        }
        if(op.numeric_held){
            const auto facet=op.numeric_facets[op.numeric_held-1];op.completed=true;op.final_result=result;op.final_wide=wide;
            GuestCallback cb{resolve("internal-msvcp140",x86_?"DFacetRetire32":"DFacetRetire64").value,{facet}};cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
            start_callbacks(state,memory,{std::move(cb)},Continuation::Msvcp100Operation,token);--op.numeric_held;return {};
        }
        if(op.locked){
            op.locked=false;op.completed=true;op.final_result=result;op.final_wide=wide;
            GuestCallback cb{l.legacy?resolve("kernel32.dll","LeaveCriticalSection").value:ptr(ptr(op.locked_buffer)+2*l.p),{l.legacy?ptr(op.locked_buffer+l.p):op.locked_buffer}};cb.x86_register_arguments=x86_ && !l.legacy?1:0;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
            start_callbacks(state,memory,{std::move(cb)},Continuation::Msvcp100Operation,token);return {};
        }
        if(op.caught_exception_base!=SIZE_MAX){
            if(op.retire_cursor==SIZE_MAX)op.retire_cursor=exceptions_.stack.size();
            if(op.retire_callback_pending){auto& caught=exceptions_.stack.at(op.retire_cursor);if(caught.msvc_owned_object){(void)free_heap(memory,caught.msvc_owned_object,state);caught.msvc_owned_object=0;}op.retire_callback_pending=false;}
            while(op.retire_cursor>op.caught_exception_base){
                const auto index=--op.retire_cursor;auto& caught=exceptions_.stack.at(index);const auto record=msvc_detail::exception_record(memory,caught.record,x86_);
                caught.msvc.catching=false;caught.msvc.entered_catch=true;(void)msvc_exception_cells(state,memory,false,true);
                if(record.cpp()){
                    const auto object=record.parameters[1];
                    if(op.rethrow_exception && op.exception_record.cpp() && object==op.exception_record.parameters[1]){if(caught.msvc_owned_object){op.rethrow_owned_object=caught.msvc_owned_object;caught.msvc_owned_object=0;}continue;}
                    const auto retained=std::find_if(exceptions_.stack.begin(),exceptions_.stack.begin()+static_cast<std::ptrdiff_t>(op.caught_exception_base),[&](const auto& outer){return outer.msvc.catching && outer.code==0xe06d7363U && ptr(outer.record+(x86_?24U:40U))==object;});
                    if(retained!=exceptions_.stack.begin()+static_cast<std::ptrdiff_t>(op.caught_exception_base)){if(caught.msvc_owned_object){retained->msvc_owned_object=caught.msvc_owned_object;caught.msvc_owned_object=0;}continue;}
                    if(!op.retired_objects.insert(object).second)continue;const auto type=msvc_detail::exception_type(memory,record,x86_);std::uint64_t destructor=type.destroy,self=object;
                    if(!destructor && type.interface_handle()){self=ptr(object);if(self)destructor=ptr(ptr(self)+2*l.p);}
                    if(destructor){op.completed=true;op.final_result=result;op.final_wide=wide;op.retire_callback_pending=true;
                        GuestCallback cb{destructor,{self}};cb.x86_register_arguments=x86_?1:0;cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;start_callbacks(state,memory,{std::move(cb)},Continuation::Msvcp100Operation,token);return {};}
                }
                if(caught.msvc_owned_object){(void)free_heap(memory,caught.msvc_owned_object,state);caught.msvc_owned_object=0;}
            }
            exceptions_.stack.resize(op.caught_exception_base);op.caught_exception_base=SIZE_MAX;(void)msvc_exception_cells(state,memory,false,true);
        }
        const auto rethrow=op.rethrow_exception;const auto record=op.exception_record;const auto owned_object=op.rethrow_owned_object;
        if(op.kind=="money_field")release_msvcp_money_field(state,memory,op.output,op.input_value,
            op.money_temporary,op.stream_version,op.element);
        release_msvcp_field_cow(state,memory,op.field_cow_data,op.field_cow_width);
        for(const auto address:op.numeric_allocations)(void)free_heap(memory,address,state);
        const auto scratch=op.scratch,locale_lock=op.locale_lock_storage;const auto failure_bits=op.failure_bits;const bool allocation_failure=op.allocation_failure;const auto service=op.service;s.operations.erase(token);
        if(scratch)(void)free_heap(memory,scratch,state);if(locale_lock)(void)free_heap(memory,locale_lock,state);
        if(rethrow){auto caller=state;call.return_to(caller,0);begin_exception(caller,memory,record.code,record.flags,record.parameters);exceptions_.stack.back().msvc_owned_object=owned_object;state=caller;return {};}
        if(allocation_failure){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return {};}
        if(failure_bits)return change_msvc_ios_exception(state,memory,service,l.version,failure_bits,false,s.error_categories[2]);
        call.return_to(state,result,wide);return {};
    };
    const auto callback=[&](std::uint64_t target,std::vector<std::uint64_t> args,unsigned next,bool member=true,std::uint32_t wide_args=0,bool wide_result=false)->std::optional<std::uint32_t>{
        GuestCallback cb{target,std::move(args)};cb.x86_register_arguments=x86_ && member?1:0;cb.wide_arguments=wide_args;cb.wide_result=wide_result;op.callback=next;
        if(op.constructing_stream)cb.exception_policy=op.rethrow_exception?GuestExceptionPolicy::NoexceptCpp:GuestExceptionPolicy::CaptureCpp;
        else if(op.kind=="basic_ios_init" || op.kind=="basic_ios_convert" || op.kind=="ios_word_events")cb.exception_policy=GuestExceptionPolicy::CaptureCpp;
        else if(op.file_stream || op.kind=="fstream_vector")cb.exception_policy=op.rethrow_exception || next==5?GuestExceptionPolicy::NoexceptCpp:GuestExceptionPolicy::CaptureCpp;
        else if(op.kind=="filebuf_destroy")cb.exception_policy=next==1 && !op.rethrow_exception?GuestExceptionPolicy::CaptureCpp:GuestExceptionPolicy::NoexceptCpp;
        else if(op.kind=="ios_imbue")cb.exception_policy=next==4 || next==5?GuestExceptionPolicy::CaptureCpp:GuestExceptionPolicy::NoexceptCpp;
        else if(op.kind=="ios_copyfmt")cb.exception_policy=next==1 || next==5?GuestExceptionPolicy::CaptureCpp:GuestExceptionPolicy::NoexceptCpp;
        else if(op.kind=="stringstream_construct")cb.exception_policy=next==7?GuestExceptionPolicy::NoexceptCpp:GuestExceptionPolicy::CaptureCpp;
        else if(op.kind=="stringbuf_construct")cb.exception_policy=next==1?GuestExceptionPolicy::CaptureCpp:GuestExceptionPolicy::NoexceptCpp;
        else if(op.kind=="stringbuf_vector")cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
        else if(op.kind=="streambuf_locale")cb.exception_policy=next==21?GuestExceptionPolicy::CaptureCpp:GuestExceptionPolicy::NoexceptCpp;
        else if(op.kind=="future_rethrow")cb.exception_policy=next==1?GuestExceptionPolicy::CaptureAll:GuestExceptionPolicy::NoexceptCpp;
        else if(op.kind=="ppl_context_call")cb.exception_policy=next==1?GuestExceptionPolicy::CaptureCpp:GuestExceptionPolicy::NoexceptCpp;
        else if(op.kind=="exception_capture")cb.exception_policy=op.phase==1?GuestExceptionPolicy::CaptureAll:GuestExceptionPolicy::NoexceptCpp;
        else if(op.ios && op.kind!="num_put" && op.kind!="num_get" && op.kind!="number_field" && next!=10)cb.exception_policy=GuestExceptionPolicy::CaptureCpp;
        else if(op.kind=="stringbuf_destroy" || op.kind=="streambuf_destroy" || op.kind=="global_locale" || op.kind=="copy_locale" || op.kind=="retire_facet" || (op.kind=="num_put" && next==21) || op.kind=="exception_destroy" || op.kind=="exception_release" || op.kind=="destroy_ios" || op.kind=="destroy_buffer" || op.kind=="destroy_locale_imp" || op.kind=="clone_locale_imp" || op.kind=="add_locale_facet" || op.kind=="ios_init_flush")cb.exception_policy=GuestExceptionPolicy::NoexceptCpp;
        start_callbacks(state,memory,{std::move(cb)},Continuation::Msvcp100Operation,token);return {};
    };
    const auto virt=[&](unsigned slot,std::vector<std::uint64_t> args,unsigned next){
        if(l.legacy && (slot==1 || slot==2))return callback(resolve("kernel32.dll",slot==1?"EnterCriticalSection":"LeaveCriticalSection").value,{ptr(op.buffer+l.p)},next,false);
        args.insert(args.begin(),op.buffer);
        return callback(ptr(ptr(op.buffer)+l.slot(slot)*l.p),std::move(args),next,true,!l.legacy && (slot==8 || slot==9 || slot==10 || slot==12)?4U:0U,!l.legacy && (slot==5 || slot==8 || slot==9));};
    const auto count_address=[&](bool output){return ptr(op.buffer+l.count_indirect(output));};
    const auto position_address=[&](bool output){return ptr(op.buffer+l.next_indirect(output));};
    const msvcp_streambuf::HostMemory stream_memory{memory,bits};
    const auto stream_io=[&]{return msvcp_streambuf::BufferedIO<msvcp_streambuf::HostMemory>{{stream_memory,op.buffer,l.buffer_layout(),l.element}};};
    const auto available=[&](bool output){return stream_io().cursor.available(output);};
    const auto consume=[&](bool output){stream_io().cursor.advance(output,1,false);};
    const msvcp_streambuf::HostMemory state_memory{memory,bits};
    const auto setstate=[&](unsigned flags){
        op.failure_bits|=msvcp_ios::change_state(state_memory,op.ios,{l.p,l.version},msvcp_ios::Change::SetStream,flags).exception;
    };
    const auto finish_readsome=[&]{
        return finish(memory.load(GuestAddress{op.object+l.count_offset()},l.stream_bits()),l.stream_bits()==64);
    };
    const auto returned=op.callback;op.callback=0;
#include "msvcp_money_field_resume.inc"
    // 共用字串、短字串與對齊配置都由本次操作持有，虛擬呼叫展開時一併釋放。
    const auto hold_numeric_string=[&](std::uint64_t at,unsigned ver,unsigned width){
        const bool cow=ver==60;
        const auto storage=at+(ver<100?l.p:0);
        const auto size_at=storage+(cow?l.p:16);
        const auto size=ptr(size_at),capacity=ptr(size_at+l.p);
        const bool external=cow || capacity>=16/width;
        const auto data=external?ptr(storage):storage;
        if(cow){op.field_cow_data=data;op.field_cow_width=width;}
        else if(external){
            auto block=data;
            if(ver>=140 && capacity>=4096/width-1 && !allocations_.contains(block)){
                block=ptr(data-l.p);
                if(block>=data || data-block<l.p || data-block>31+l.p)throw HostCallFault("數值分組字串的對齊配置無效");
            }
            const auto host=allocations_.find(block);
            const auto bytes=host!=allocations_.end()?host->second:guest_heap_contains(block)?guest_heap_block_size(memory,block):0;
            if(!bytes || data-block>=bytes || capacity>=(bytes-(data-block))/width)throw HostCallFault("數值分組字串超出客體配置");
            op.numeric_allocations.push_back(block);
        }
        if(size>capacity || size>GuestMemory::maximum_capacity/width)throw HostCallFault("數值分組字串的長度無效");
        if(size)memory.check(GuestAddress{data},size*width,Access::Read);
        return std::pair{data,size};
    };
#include "msvcp_num_integer_resume.inc"
#include "msvcp_streambuf_lifetime_resume.inc"
    // _Osfx 的同步失敗會設定 badbit，但其 noexcept 邊界吞掉例外遮罩觸發的 failure。
    if(returned==52 && static_cast<std::uint32_t>(value)==UINT32_MAX){const auto at=op.ios+l.state;memory.store(GuestAddress{at},32,memory.load(GuestAddress{at},32)|4U);}
    if(op.completed)return finish(op.final_result,op.final_wide);
    if(op.kind=="basic_ios_convert"){
        const auto& entry=*op.typed_ios;
        const bool narrow=entry.method==msvcp_basic_ios::Method::Narrow;
        const bool identity=l.version==60 && !entry.kind;
        if(!returned)return callback(resolve(msvcp_string_stream::lookup,entry.dll).value,{op.object,entry.kind},1,false);
        if(identity)return finish(op.stream_argument&255U);
        if(returned==1){
            const auto slot=msvcp_basic_ios::conversion_slot(l.version,entry.kind,narrow);
            std::vector<std::uint64_t> args{value,op.stream_argument&(narrow && entry.kind?65535U:255U)};
            if(narrow)args.push_back(op.output&255U);
            return callback(ptr(ptr(value)+slot*l.p),std::move(args),2);
        }
        return finish(value&(narrow || !entry.kind?255U:65535U));
    }
    if(op.constructing_stream){
        const auto& e=*op.constructing_stream;
        if(!returned){
            if(!op.rethrow_exception)return callback(resolve(e.dll,msvcp_basic_ios::name(msvcp_basic_ios::Method::Init,e.kind,x86_)).value,
                {op.object,op.buffer,op.stream_argument},1);
            if(op.owns_virtual_ios)return callback(resolve(e.dll,msvcp_basic_ios::name(msvcp_basic_ios::Method::Destroy,e.kind,x86_)).value,{op.object},2);
        }
        return finish(0);
    }
    if(op.kind=="basic_ios_init"){
        const auto& entry=*op.typed_ios;
        const auto self=op.object;
        const msvcp_ios::Layout layout{l.p,l.version};
        if(!returned)return callback(resolve(entry.dll,x86_?"?_Init@ios_base@std@@IAEXXZ":"?_Init@ios_base@std@@IEAAXXZ").value,{self},1);
        if(returned==1){
            put(self+layout.buffer(),op.buffer);put(self+layout.tie(),0);
            const auto widen=msvcp_basic_ios::name(msvcp_basic_ios::Method::Widen,entry.kind,x86_);
            return callback(resolve(entry.dll,widen).value,{self,' '},2);
        }
        if(returned==2){
            memory.store(GuestAddress{self+layout.fill()},entry.kind?16:8,value);
            if(!ptr(self+layout.buffer())){
                const auto set=std::string("?setstate@ios_base@std@@")+(x86_?"QAEX":"QEAAX")+(l.version==60?"F@Z":"H@Z");
                return callback(resolve(entry.dll,set).value,{self,4},3);
            }
        }
        if(returned<4 && op.stream_argument){
            for(const auto& base:msvcp_ios_base::entries())if(base.dll==entry.dll && base.win32==x86_ && base.method==msvcp_ios_base::Method::Add)
                return callback(resolve(entry.dll,base.symbol).value,{self},4,!base.stat);
            throw HostCallFault("找不到標準串流登錄入口");
        }
        return finish(op.owns_virtual_ios?self:0);
    }
    if(op.kind=="ios_base_init"){
        if(l.version!=60){
            if(op.rethrow_exception)(void)free_heap(memory,op.output,state);
            else put(op.object+l.locale,op.output);
        }
        return finish(0);
    }
    if(op.ios_event_pending){
        op.ios_node=ptr(op.ios_node);op.ios_event_pending=false;
    }
    if(op.kind=="filebuf_destroy"){
        const auto& e=msvcp_filebuf::initializer(op.stream_version,static_cast<unsigned>(op.input_character),x86_);
        const msvcp_filebuf::Layout layout{e.version,l.p,op.element};
        while(op.limit){
            const auto object=op.object+(op.limit-1)*(layout.file()+l.p);
            if(op.phase==0){
                ++op.phase;put(object,op.stream_table);
                if(memory.load(GuestAddress{object+layout.owned()},8) && ptr(object+layout.file())){
                    const auto symbol="?close@?$basic_filebuf@"+e.traits+"std@@"+(x86_?"QAEPAV12@XZ":"QEAAPEAV12@XZ");
                    return callback(resolve(e.dll,symbol).value,{object},1);
                }
            }
            if(op.phase==1){
                ++op.phase;
                if(e.version==70)return callback(resolve(e.dll,"??1locale@std@@QAE@XZ").value,{object+layout.file()-l.p},2);
            }
            if(op.phase==2){
                ++op.phase;
                const auto symbol="??1?$basic_streambuf@"+e.traits+"std@@"+(x86_?"UAE@XZ":"UEAA@XZ");
                return callback(resolve(e.dll,symbol).value,{object},3);
            }
            --op.limit;op.phase=0;
        }
        if(op.output&3U)(void)free_heap(memory,op.object-((op.output&2U)?l.p:0),state);
        return finish(op.object);
    }
#include "msvcp_fstream_lifetime_resume.inc"
#include "msvcp90_file_resume.inc"
    if(op.kind=="input_prefix" || op.kind=="output_prefix"){
        const bool input=op.kind=="input_prefix";
        const auto& entry=*op.manipulator;
        const auto good=[&]{return !memory.load(GuestAddress{op.ios+l.state},32);};
        if(!returned){
            if(!good()){if(input)setstate(2);return finish(0);}
            const auto tie=ptr(op.ios+l.ios_size+l.p);
            if(tie && (input || tie!=op.object))return callback(resolve(entry.dll,entry.flush).value,{tie},11);
        }
        if(returned==72){if(value)setstate(3);return finish(good());}
        if(!input || (returned!=70 && (!op.skip || !(memory.load(GuestAddress{op.ios+l.flags},32)&1U))))return finish(good());
        if(returned!=70)return callback(resolve(msvcp_string_stream::lookup,entry.dll).value,{op.ios,entry.unit},70,false);
        const auto buffer=ptr(op.ios+l.ios_size);
        if(!buffer){setstate(4);return finish(0);}
        const auto base=msvcp90_string::image_address(x86_);
        const auto whitespace_entry=base+runtime_.builtin_images.at(base).export_names.at(entry.body);
        return callback(whitespace_entry,{buffer,value,resolve(entry.dll,entry.classify).value,l.legacy?0x48U:8U},72,false);
    }
    if(op.kind=="ostream_suffix")return finish(0);
    const auto parse_iterators=[&](unsigned event)->std::optional<std::uint32_t>{
        const bool numeric=op.kind=="number_field";
        // 先前瞻 first，再前瞻 last。兩個有效的迭代器即使分屬不同 streambuf 也相等。
        const auto eof=msvcp_time_get::end_of_input;
        const auto cache_unit=[&](int c){
            op.time_look=c;
            op.time_cache=(op.time_cache&~std::uint64_t{0xff})|1;
            if(c==eof)op.buffer=0;
            else{
                const auto shift=8*l.element;
                const auto mask=(std::uint64_t{1}<<shift)-1;
                op.time_cache=(op.time_cache&~(mask<<shift))|(std::uint64_t(c)<<shift);
            }
        };
        if(event==61)cache_unit((value&l.int_mask())==l.eof()?eof:static_cast<int>(value&l.int_mask()));
        if(event==62){
            if(!numeric)op.time_seen.push_back(static_cast<char16_t>(op.time_look));
            if((value&l.int_mask())==l.eof())cache_unit(eof);
            else op.time_look=msvcp_time_get::unknown;
        }
        if(event==63){op.time_last_ready=true;if((value&l.int_mask())==l.eof())op.limit=0;}
        for(;;){
            if(op.time_look==msvcp_time_get::unknown){
                if(!op.buffer)cache_unit(eof);
                else if(available(false)>0)cache_unit(static_cast<int>(stream_io().peek()));
                else return virt(6,{},61);
            }
            if(!op.time_last_ready){
                const msvcp_streambuf::BufferedIO<msvcp_streambuf::HostMemory> last{{stream_memory,op.limit,l.buffer_layout(),l.element}};
                if(last.cursor.available(false)<=0)
                    return callback(ptr(ptr(op.limit)+l.slot(6)*l.p),{op.limit},63);
                (void)last.peek();
                op.time_last_ready=true;
            }
            const auto look=(op.buffer!=0)==(op.limit!=0)?eof:op.time_look;
            if(numeric){
                if(look==eof || !op.number_field.accept(static_cast<char16_t>(look))){
                    const auto result=op.number_field.conclude(look==eof);
                    if(!result.failed || l.version>=100)
                        memory.store(GuestAddress{op.input_value},op.number_field.store_bits(),result.bits);
                    auto status=static_cast<unsigned>(memory.load(GuestAddress{op.time_state},32));
                    if(result.failed)status=l.version>=100?2U:status|2U;
                    if(l.version>=100?look==eof:!op.buffer)status|=1U;
                    memory.store(GuestAddress{op.time_state},32,status);
                    put(op.output,op.buffer);put(op.output+l.p,op.time_cache);
                    return finish(0);
                }
            }else try{
                const auto result=msvcp_time_get::parse(op.numeric_text,op.time_seen,look);
                const std::array<std::pair<const std::optional<std::int32_t>*,unsigned>,8> fields{{{&result.fields.sec,0},{&result.fields.min,4},{&result.fields.hour,8},
                    {&result.fields.mday,12},{&result.fields.mon,16},{&result.fields.year,20},{&result.fields.wday,24},{&result.fields.yday,28}}};
                for(const auto& [field,offset]:fields)if(*field)memory.store(GuestAddress{op.time_tm+offset},32,static_cast<std::uint32_t>(**field));
                if(!result.fields.hour && result.fields.hour_delta){
                    const auto hour=GuestAddress{op.time_tm+8};
                    memory.store(hour,32,memory.load(hour,32)+result.fields.hour_delta);
                }
                memory.store(GuestAddress{op.time_state},32,result.state);
                put(op.output,op.buffer);put(op.output+l.p,op.time_cache);
                return finish(op.output);
            }catch(const msvcp_time_get::Need& need){
                if(need.kind!=msvcp_time_get::Need::Kind::Consume)throw HostCallFault("時間解析器的前瞻狀態不一致");
            }
            if(available(false)<=0)return virt(7,{},62);
            consume(false);
            if(!numeric)op.time_seen.push_back(static_cast<char16_t>(op.time_look));
            op.time_look=msvcp_time_get::unknown;
        }
    };
    if(op.kind=="time_get" || (op.kind=="number_field" && op.number_ready))return parse_iterators(returned);
    if(op.kind=="shared_ptr_lock"){
        if(!s.shared_ptr_locked){s.shared_ptr_locked=true;return finish(0);}
        return callback(resolve("kernel32.dll","SwitchToThread").value,{},1,false);
    }
    if(op.kind=="standard_input" || op.kind=="standard_output"){
        const auto symbol=op.service.symbol;
        const bool wide=l.element==2;
        const auto get=wide?"fgetwc":"fgetc",back=wide?"ungetwc":"ungetc",put_char=wide?"fputwc":"fputc";
        const bool peek=symbol.find("StreamUnderflow")!=symbol.npos;
        if(peek || symbol.find("StreamUflow")!=symbol.npos){
            if(!returned)return callback(resolve("ucrtbase.dll",get).value,{op.buffer},1,false);
            const auto ch=static_cast<std::uint32_t>(value)&l.int_mask();
            if(peek && returned==1 && ch!=l.eof())
                return callback(resolve("ucrtbase.dll",back).value,{ch,op.buffer},2,false);
            return finish(ch);
        }
        if(symbol.find("StreamPbackfail")!=symbol.npos){
            if(returned)return finish(static_cast<std::uint32_t>(value));
            return callback(resolve("ucrtbase.dll",back).value,{op.output,op.buffer},1,false);
        }
        if(symbol.find("StreamSync")!=symbol.npos){
            if(returned)return finish(static_cast<std::uint32_t>(value));
            return callback(resolve("ucrtbase.dll","fflush").value,{op.buffer},1,false);
        }
        if(symbol.find("StreamOverflow")!=symbol.npos){
            if(returned)return finish(static_cast<std::uint32_t>(value));
            return callback(resolve("ucrtbase.dll",put_char).value,{op.output,op.buffer},1,false);
        }
        // 寬串流的 CRT 邊界按碼元轉換，保留 NUL，並以實際完成的碼元數回報短讀寫。
        if(wide){
            const bool reading=op.kind=="standard_input";
            if(returned){
                const auto ch=static_cast<unsigned>(value)&65535U;
                if(ch==l.eof())return finish(op.count,true);
                if(reading)memory.store(GuestAddress{op.output+2*op.count},16,ch);
                if(++op.count==op.limit)return finish(op.count,true);
            }
            if(reading)return callback(resolve("ucrtbase.dll",get).value,{op.buffer},1,false);
            const auto ch=memory.load(GuestAddress{op.output+2*op.count},16);
            return callback(resolve("ucrtbase.dll",put_char).value,{ch,op.buffer},1,false);
        }
        // streamsize 為 64 位；Win32 的 fread／fwrite 一次僅能接受 size_t 個元素。
        if(returned){
            const auto received=x86_?static_cast<std::uint32_t>(value):value;
            op.count+=received;
            if(received<op.input_value || op.count==op.limit)return finish(op.count,true);
        }
        op.input_value=std::min<std::uint64_t>(op.limit-op.count,x86_?UINT32_MAX:UINT64_MAX);
        const auto transfer=resolve("ucrtbase.dll",op.kind=="standard_input"?"fread":"fwrite").value;
        return callback(transfer,{op.output+op.count,1,op.input_value,op.buffer},1,false);
    }
    if(op.kind=="ios_init_flush"){
        while(op.count<op.objects.size()){
            const auto address=op.objects[static_cast<std::size_t>(op.count++)];
            const auto stream=op.service.family=="msvcp60.dll"?address:ptr(address);
            if(!stream)continue;
            return callback(op.stream_argument,{stream},1);}
        return finish(0);
    }
    const auto retire_facet=[&](std::uint64_t facet,unsigned next){return callback(resolve("internal-msvcp140",x86_?"DFacetRetire32":"DFacetRetire64").value,{facet},next,false);};
    // ios_base::_Callfns：event_callback 為 __cdecl，依 _Calls 串列順序（最新註冊在前）逐一呼叫；回呼傳回後才讀目前節點的後繼。
    const auto ios_event=[&](std::uint64_t base,unsigned event,unsigned next){
        const auto node=op.ios_node;op.ios_event_pending=true;
        return callback(ptr(node+2*l.p),{event,base,memory.load(GuestAddress{node+l.p},32)},next,false);
    };
    // ios_base::_Tidy 的釋放部分：iword／pword 與回呼節點都是 CRT 配置。
    const auto free_ios_lists=[&](std::uint64_t base){
        for(const auto at:{l.array_head(),l.callback_head()}){
            auto node=ptr(base+at);put(base+at,0);
            while(node){const auto next=ptr(node);(void)free_heap(memory,node,state);node=next;}
        }
    };
    if(op.kind=="ios_word_events"){
        if(op.ios_node)return ios_event(op.object,static_cast<unsigned>(op.output),1);
        if(op.skip)free_ios_lists(op.object);
        return finish(0);
    }
    if(op.kind=="ios_imbue"){
        const auto& entry=*op.ios_locale;
        const auto offset=l.locale_pointer();
        const auto holder=msvcp_ios::format_locale(state_memory,op.object,{l.p,l.version});
        const auto release=[&](std::uint64_t imp,unsigned next){
            if(!imp)return false;
            if(l.modern){retire_facet(imp,next);return true;}
            if(msvcp_streambuf::adjust_legacy_reference(state_memory,imp,false)){
                callback(ptr(ptr(imp)),{imp,1},next);return true;
            }
            return false;
        };
        for(;;)switch(op.phase++){
        case 0:
            // 先建構回傳語系。之後的事件或串流緩衝區覆寫若丟出例外，由本操作解構它。
            return callback(resolve(entry.dll,msvcp_ios_locale::get(x86_)).value,{op.object,op.output},1);
        case 1:{
            const auto old=ptr(holder+offset),fresh=ptr(op.stream_argument+offset);
            if(old==fresh){op.phase=3;break;}
            if(release(old,2))return {};
            break;
        }
        case 2:{
            const auto fresh=ptr(op.stream_argument+offset);
            put(holder+offset,fresh);
            if(l.modern)return callback(ptr(ptr(fresh)+l.p),{fresh},3);
            msvcp_streambuf::adjust_legacy_reference(state_memory,fresh,true);
            break;
        }
        case 3:
            if(ptr(op.object+l.callback_head())){
                const auto event=x86_?"?_Callfns@ios_base@std@@AAEXW4event@12@@Z":"?_Callfns@ios_base@std@@AEAAXW4event@12@@Z";
                return callback(resolve(entry.dll,event).value,{op.object,1},4);
            }
            break;
        case 4:
            // 回呼可以更換 rdbuf 或語系引數。兩者都在事件完成後才交給 pubimbue。
            if(!entry.pubimbue.empty()){
                const auto buffer=ptr(op.object+l.ios_size);
                if(buffer){
                    const auto base=msvcp90_string::image_address(x86_);
                    const auto wrapper=runtime_.builtin_images.at(base).export_names.at("ios_buffer_imbue");
                    return callback(base+wrapper,{buffer,op.stream_argument,resolve(entry.dll,entry.pubimbue).value,offset/l.p},5,false);
                }
            }
            return finish(op.output);
        case 5:
            if(release(value,6))return {};
            break;
        case 6:return finish(op.output);
        case 7:{
            const auto old=ptr(op.output+offset);put(op.output+offset,0);
            if(release(old,8))return {};
            break;
        }
        default:return finish(0);
        }
    }
    if(op.kind=="ios_copyfmt"){
        // ios_base::copyfmt：_Tidy（erase_event 後釋放）→ locale、格式、非零 iword／pword 與回呼 → copyfmt_event → exceptions()。不複製 _Mystate。
        const auto target=op.object,source=op.limit;
        const msvcp_ios::Layout layout{l.p,l.version};
        const auto locale=[&](std::uint64_t at){return msvcp_ios::format_locale(state_memory,at,layout);};
        if(!op.phase){op.phase=1;op.ios_node=ptr(target+l.callback_head());}
        if(op.phase==1){
            if(op.ios_node)return ios_event(target,0,1);
            free_ios_lists(target);op.phase=4;
            const auto dest=locale(target),src=locale(source);
            const auto old=ptr(dest+l.locale_pointer()),fresh=ptr(src+l.locale_pointer());
            if(old!=fresh){
                if(l.version<100){
                    const auto dll="msvcp"+std::to_string(l.version)+".dll";
                    const auto assign=x86_?"??4locale@std@@QAEAAV01@ABV01@@Z":"??4locale@std@@QEAAAEAV01@AEBV01@@Z";
                    return callback(resolve(dll,assign).value,{dest,src},3);
                }
                if(l.modern){op.stream_source=fresh;op.phase=2;if(fresh)return callback(ptr(ptr(fresh)+l.p),{fresh},2);}
                else{
                    if(fresh)msvcp_streambuf::adjust_legacy_reference(state_memory,fresh,true);
                    put(dest,fresh);
                    if(old && msvcp_streambuf::adjust_legacy_reference(state_memory,old,false))return callback(ptr(ptr(old)),{old,1},3);
                }
            }
        }
        if(op.phase==2){
            const auto cell=locale(target)+l.locale_pointer(),previous=ptr(cell);
            put(cell,op.stream_source);op.phase=4;
            if(previous)return retire_facet(previous,3);
        }
        if(op.phase==4){
            msvcp_ios::copy_format_fields(state_memory,target,source,layout);
            const auto allocate=[&](std::uint64_t size){return allocate_heap(memory,size);};
            for(auto node=ptr(source+l.array_head());node;node=ptr(node)){
                const auto word=memory.load(GuestAddress{node+l.p+4},32),pointer=ptr(node+l.p+8);if(!word && !pointer)continue;
                const auto copy=msvcp_ios_array(memory,l,target,static_cast<std::uint32_t>(memory.load(GuestAddress{node+l.p},32)),allocate);
                if(!copy){op.allocation_failure=true;break;}
                memory.store(GuestAddress{copy+l.p+4},32,word);put(copy+l.p+8,pointer);
            }
            for(auto node=ptr(source+l.callback_head());node && !op.allocation_failure;node=ptr(node)){
                const auto copy=allocate(3*l.p);if(!copy){op.allocation_failure=true;break;}
                const auto head=target+l.callback_head();memory.fill(GuestAddress{copy},0,3*l.p);put(copy,ptr(head));
                memory.store(GuestAddress{copy+l.p},32,memory.load(GuestAddress{node+l.p},32));put(copy+2*l.p,ptr(node+2*l.p));put(head,copy);
            }
            if(op.allocation_failure)return finish(target);
            op.ios_node=ptr(target+l.callback_head());op.phase=5;
        }
        if(op.ios_node)return ios_event(target,2,5);
        const auto mask=memory.load(GuestAddress{source+l.state+4},32);
        op.failure_bits=msvcp_ios::change_state(state_memory,target,{l.p,l.version},msvcp_ios::Change::Exceptions,mask).exception;
        if(!op.failure_bits)msvcp_ios::after_copyfmt(state_memory,target,source,layout,op.copy_format,op.element);
        return finish(target);
    }
    if(op.kind=="retire_facet"){
        if(!op.phase){op.phase=1;return callback(ptr(ptr(op.object)+2*l.p),{op.object},1);}
        if(returned==1 && value){op.phase=2;return callback(ptr(ptr(value)),{value,1},2);}return finish(0);
    }
    if(op.kind=="copy_locale"){
        if(!op.phase){op.phase=1;return callback(ptr(ptr(op.object)+l.p),{op.object},1);}
        memory.fill(GuestAddress{op.output},0,l.locale_size());put(op.output+l.locale_pointer(),op.object);return finish(op.output);
    }
    if(op.kind=="global_locale"){
        auto& active=op.service.family=="msvcp110.dll"?s.stream_global11:m.global14;
        if(!op.phase){op.phase=1;return callback(resolve("msvcp140.dll",x86_?"??0_Lockit@std@@QAE@H@Z":"??0_Lockit@std@@QEAA@H@Z").value,{op.locale_lock_storage,0},40);}
        if(returned==40){op.locale_lock_owned=true;op.locale_source=active;op.phase=2;return callback(ptr(ptr(op.locale_source)+l.p),{op.locale_source},41);}
        if(returned==41){op.locale_source_owned=true;
            if(op.object==op.locale_source)op.phase=5;
            else{op.phase=3;return callback(ptr(ptr(op.object)+l.p),{op.object},42);}
        }
        if(returned==42){op.locale_facet_owned=true;op.locale_pending=op.object;active=op.object;s.publish_stream_globals(memory,x86_);op.locale_facet_owned=false;op.locale_pending=0;
            op.phase=4;return callback(resolve("internal-msvcp140",x86_?"DFacetRetire32":"DFacetRetire64").value,{op.locale_source},43,false);
        }
        if(op.phase==4){const auto label=ptr(op.object+4*l.p+8);const auto mask=memory.load(GuestAddress{op.object+4*l.p},32)&0x3fU;
            if(label){if(mask==0x3fU){if(!op.count++){return callback(resolve("crt","setlocale").value,{0,label},44,false);}}
                else while(op.count<5){const auto category=++op.count;if(mask&(1U<<(category-1)))return callback(resolve("crt","setlocale").value,{category,label},44,false);}
            }op.phase=5;
        }
        if(op.phase==5){memory.fill(GuestAddress{op.output},0,l.locale_size());put(op.output+l.locale_pointer(),op.locale_source);op.locale_source_owned=false;op.phase=6;
            return callback(resolve("msvcp140.dll",x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ").value,{op.locale_lock_storage},45);
        }
        if(returned==45){op.locale_lock_owned=false;return finish(op.output);}
        throw HostCallFault("STL 全域 locale 延續狀態無效");
    }
    // num_put 與 operator>> 共用：呼叫 numpunct 虛擬函式，字串經 op.scratch 回傳後讀出並釋放。
    const auto punct=[&](unsigned slot,unsigned next){
        const auto physical=l.modern?slot:slot-2;
        return callback(ptr(ptr(op.numeric_punct)+physical*l.p),slot<5?std::vector<std::uint64_t>{op.numeric_punct}:std::vector<std::uint64_t>{op.numeric_punct,op.scratch},next);
    };
    const auto lookup_field_punct=[&]{
        const auto base=msvcp_numeric_dispatch::image_address(x86_);
        return callback(base+runtime_.builtin_images.at(base).export_names.at("lookup_num_punct"),{l.version,op.number_kind,op.ios},93,false);
    };
    const auto read_string=[&](unsigned width){
        const auto previous=op.numeric_allocations.size();
        const auto [data,size]=hold_numeric_string(op.scratch,l.version,width);
        std::u16string result(static_cast<std::size_t>(size),0);
        for(std::size_t i=0;i<result.size();++i)result[i]=static_cast<char16_t>(memory.load(GuestAddress{data+i*width},static_cast<std::uint8_t>(width*8)));
        release_msvcp_field_cow(state,memory,std::exchange(op.field_cow_data,0),width);
        if(previous!=op.numeric_allocations.size()){
            (void)free_heap(memory,op.numeric_allocations.back(),state);op.numeric_allocations.pop_back();
        }
        memory.fill(GuestAddress{op.scratch},0,64);
        return result;
    };
    if(op.kind=="num_put"){
        try{
            if(op.skip && msvcp_time_lifetime::output(op.service.symbol)){
                op.skip=false;
                op.failure_bits=msvcp_ios::change_state(state_memory,op.ios,{l.p,l.version},msvcp_ios::Change::SetStream,4).exception;
            }
            if(returned==21 && op.numeric_hold_pending){++op.numeric_held;op.numeric_hold_pending=false;}
            if(op.numeric_held<op.numeric_facets.size()){
                const auto facet=op.numeric_facets[op.numeric_held];op.numeric_hold_pending=true;return callback(ptr(ptr(facet)+l.p),{facet},21);
            }
            const bool boolalpha=op.numeric_value.type==msvcp_detail::NumberType::Boolean && (op.numeric_format.flags&0x4000U);
            const bool floating=op.numeric_value.type==msvcp_detail::NumberType::Floating32 || op.numeric_value.type==msvcp_detail::NumberType::Floating64;
            if(!op.phase){op.phase=1;
                if(boolalpha)return punct(op.numeric_value.value?7U:6U,23);
                auto unpadded=op.numeric_format;unpadded.width=0;op.numeric_raw=msvcp_detail::format_number(op.numeric_value,unpadded);
                const auto count=op.numeric_raw.size();const auto narrow=allocate_heap(memory,std::max<std::size_t>(1,count));if(!narrow)throw std::bad_alloc();op.numeric_allocations.push_back(narrow);
                op.numeric_widened=allocate_heap(memory,std::max<std::size_t>(1,count*l.element));if(!op.numeric_widened)throw std::bad_alloc();op.numeric_allocations.push_back(op.numeric_widened);
                std::vector<std::uint8_t> bytes(count);for(std::size_t i=0;i<count;++i)bytes[i]=static_cast<std::uint8_t>(op.numeric_raw[i]);memory.write(GuestAddress{narrow},bytes);
                return callback(ptr(ptr(op.numeric_ctype)+(l.element==1?7U:11U)*l.p),{op.numeric_ctype,narrow,narrow+count,op.numeric_widened},22);
            }
            if(returned==22){op.numeric_text.resize(op.numeric_raw.size());for(std::size_t i=0;i<op.numeric_text.size();++i)op.numeric_text[i]=static_cast<char16_t>(memory.load(GuestAddress{op.numeric_widened+i*l.element},l.character_bits()));return punct(5,24);}
            if(returned==23){auto text=read_string(l.element);(op.numeric_value.value?op.numeric_punctuation.true_name:op.numeric_punctuation.false_name)=std::move(text);op.phase=3;}
            if(returned==24){const auto group=read_string(1);op.numeric_punctuation.grouping.clear();for(const auto byte:group)op.numeric_punctuation.grouping.push_back(static_cast<char>(byte));
                if(floating){
                    if(op.numeric_raw.find(u'.')!=op.numeric_raw.npos)return punct(3,25);
                    return punct(4,26);
                }
                if(!group.empty() && group.front()>0 && group.front()<127)return punct(4,26);op.phase=3;
            }
            if(returned==25){op.numeric_punctuation.decimal=static_cast<char16_t>(value);return punct(4,26);}
            if(returned==26){op.numeric_punctuation.thousands=static_cast<char16_t>(value);op.phase=3;}
            if(op.phase==3){auto format=op.numeric_format;const auto current=msvcp_number_format(memory,l,op.ios,static_cast<char16_t>(op.limit));
                format.width=current.width;format.flags=(format.flags&~0x1c0U)|(current.flags&0x1c0U);
                if(boolalpha)op.numeric_text=op.numeric_value.value?op.numeric_punctuation.true_name:op.numeric_punctuation.false_name;
                op.numeric_text=msvcp_detail::localize_number(std::move(op.numeric_text),op.numeric_raw,floating,boolalpha,format,op.numeric_punctuation);
                memory.store(GuestAddress{op.ios+l.width},l.stream_bits(),0);op.phase=4;
            }
            if(op.phase==4){
                if(returned==31){if((value&l.int_mask())==l.eof())op.numeric_failed=true;++op.numeric_written;}
                while(op.numeric_written<op.numeric_text.size()){
                    if(!op.buffer){op.numeric_failed=true;op.numeric_written=op.numeric_text.size();break;}
                    const auto available_bytes=available(true);
                    if(available_bytes<=0)return virt(3,{op.numeric_text[op.numeric_written]},31);
                    const auto count=std::min<std::size_t>(static_cast<std::size_t>(available_bytes),op.numeric_text.size()-op.numeric_written);
                    std::vector<std::uint8_t> bytes(count*l.element);for(std::size_t i=0;i<count;++i){const auto character=op.numeric_text[op.numeric_written+i];bytes[i*l.element]=static_cast<std::uint8_t>(character);if(l.element==2){
                        bytes[i*2+1]=static_cast<std::uint8_t>(character>>8);
                        if(character==0xffff)op.numeric_failed=true;
                    }}
                    const auto position=position_address(true),at=ptr(position);memory.write(GuestAddress{at},bytes);put(position,at+count*l.element);
                    const auto counter=count_address(true);memory.store(GuestAddress{counter},32,memory.load(GuestAddress{counter},32)-count);op.numeric_written+=count;
                }
                const unsigned prefix=l.version==80 && msvcp_time_lifetime::output(op.service.symbol)?l.p:0;
                if(prefix)put(op.output,op.stream_source);
                memory.fill(GuestAddress{op.output+prefix},0,2*l.p);memory.store(GuestAddress{op.output+prefix},8,op.numeric_failed);put(op.output+prefix+l.p,op.buffer);return finish(op.output);
            }
            throw HostCallFault("num_put 延續狀態無效");
        }catch(const std::bad_alloc&){return callback(resolve("internal-msvcp140",x86_?"DThrowBadAlloc32":"DThrowBadAlloc64").value,{},32,false);}
    }
    if(op.kind=="stringbuf_vector"){
        if(op.limit)return callback(op.stream_table,{op.object+(--op.limit)*op.count},1);
        if((op.output&1U) && !free_heap(memory,op.object-((op.output&2U)?l.p:0U),state))throw HostCallFault("字串緩衝區刪除位址無效");
        return finish(op.object);
    }
    if(op.kind=="stringbuf_construct" || op.kind=="stringstream_construct"){
        const auto& entry=*op.string_constructor;
        const unsigned index=op.element==1?0U:entry.name.find("@GU?$char_traits@")!=std::string::npos?1U:2U;
        const std::string unit(msvcp_streambuf::unit_codes[index]);
        const auto traits=unit+"U?$char_traits@"+unit+"@std@@";
        const bool outer=entry.owner!=msvcp_stringbuf::Owner::Buffer;
        if(outer){
            const msvcp_ios::Layout layout{l.p,l.version};
            if(op.phase==0){
                memory.fill(GuestAddress{op.ios},0,layout.fill()+l.p);
                put(op.ios,op.stream_argument);
                put(op.ios+layout.buffer(),op.buffer);
                memory.store(GuestAddress{op.ios+layout.flags()},32,0x201);
                memory.store(GuestAddress{op.ios+layout.precision()},l.stream_bits(),6);
                memory.store(GuestAddress{op.ios+layout.fill()},l.character_bits(),' ');
                if(entry.owner!=msvcp_stringbuf::Owner::Output)put(op.object+l.p,0);
                const auto loc=l.version==60?op.ios+layout.locale():allocate_heap(memory,l.p);
                if(!loc){op.allocation_failure=true;op.phase=8;}
                else{
                    if(l.version!=60){put(loc,0);put(op.ios+layout.locale(),loc);}
                    op.phase=1;
                    return callback(resolve(entry.dll,x86_?"??0locale@std@@QAE@XZ":"??0locale@std@@QEAA@XZ").value,{loc},1);
                }
            }
            if(op.phase==1 && l.version>=71){
                op.phase=2;return callback(resolve(msvcp_string_stream::lookup,entry.dll).value,{op.ios,index},2,false);
            }
            if(op.phase==2){
                op.phase=3;return callback(ptr(ptr(value)+(index?10U:6U)*l.p),{value,' '},3);
            }
            if(op.phase==3)memory.store(GuestAddress{op.ios+layout.fill()},l.character_bits(),value);
            if(op.phase<4)op.phase=4;
            if(op.phase==8){
                if(!op.owns_virtual_ios)return finish(op.object);
                op.kind="destroy_ios";op.objects={op.ios};op.object=op.ios;op.output=0;op.count=0;op.phase=0;
                return resume_msvcp100(state,memory,token,0);
            }
        }else if(op.phase==0)op.phase=4;
        if(op.phase==4){
            op.phase=5;return callback(resolve(entry.dll,"??0?$basic_streambuf@"+traits+"@std@@"+(x86_?"IAE@XZ":"IEAA@XZ")).value,{op.buffer},1);
        }
        if(op.phase==5){
            put(op.buffer,op.stream_table);
            msvcp_streambuf::HostMemory access{memory,bits};
            const msvcp_stringbuf::Buffer<msvcp_streambuf::HostMemory> buffer{{access,op.buffer,l.buffer_layout(),op.element},l.version};
            MsvcpStringMemory heap{*this,memory,state,l.p,op.element,x86_?UINT32_MAX:UINT64_MAX};
            if(buffer.initialize(op.stream_source,op.limit,static_cast<unsigned>(op.output),heap))return finish(op.object);
            op.allocation_failure=true;op.phase=outer?8:7;
            return callback(resolve(entry.dll,"??1?$basic_streambuf@"+traits+"@std@@"+(x86_?"UAE@XZ":"UEAA@XZ")).value,{op.buffer},7);
        }
        return finish(op.object);
    }
    if(op.kind=="stringbuf_destroy"){
        const std::string unit=op.element==1?"D":op.service.symbol.find("@GU?$char_traits@")!=std::string_view::npos?"G":"_W";
        const auto traits=unit+"U?$char_traits@"+unit+"@std@@";
        if(op.phase++==0){
            const auto tidy="?_Tidy@?$basic_stringbuf@"+traits+"V?$allocator@"+unit+"@2@@std@@"+(x86_?"IAEXXZ":"IEAAXXZ");
            return callback(resolve(op.service.family,tidy).value,{op.buffer},1);
        }
        if(op.phase==2){
            const auto destroy="??1?$basic_streambuf@"+traits+"@std@@"+(x86_?"UAE@XZ":"UEAA@XZ");
            return callback(resolve(op.service.family,destroy).value,{op.buffer},2);
        }
        if(op.objects.empty())return finish(0);
        op.kind="destroy_ios";op.phase=0;op.object=op.objects.front();
    }
    if(op.kind=="destroy_ios"){
        if(returned==1 && value)return callback(ptr(ptr(value)),{value,1},2);
        while(op.count<op.objects.size()){
            const auto base=op.objects[static_cast<std::size_t>(op.count)];
            {
                if(!op.started){
                    const auto slot=ptr(base+msvcp_ios::standard_slot({l.p,l.version}));
                    if(slot && slot<9){
                        const auto found=s.standard_streams.find({l.version,base});
                        if(found!=s.standard_streams.end()){
                            auto& stream=found->second;
                            if(!stream.permanent || stream.references>1)--stream.references;
                            if(stream.references){++op.count;continue;}
                            s.standard_streams.erase(found);
                            auto& registered=s.standard_slots[l.version][slot];
                            if(registered==base)registered=0;
                        }
                    }
                    const auto dll="msvcp"+std::to_string(l.version)+".dll";
                    if(!op.skip){
                        const auto table=builtin_constant_address(dll,msvcp_legacy_ios::table);
                        if(!memory.mapped(table)){
                            std::vector<std::uint64_t> created;
                            load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(dll),0,created,{},&state);
                        }
                        put(base,table.value);
                    }
                    op.started=true;
                    op.ios_node=ptr(base+l.callback_head());
                }
                if(op.ios_node)return ios_event(base,0,4);
                free_ios_lists(base);op.started=false;
            }
            ++op.count;
            const bool embedded=l.version==60;
            const auto loc=embedded?base+l.locale:ptr(base+l.locale);
            const auto imp=loc?ptr(loc+l.locale_pointer()):0;
            put(base+l.locale,0);s.ios_objects.erase(base);
            if(!loc)continue;
            if(!embedded && !free_heap(memory,loc,state))throw HostCallFault("STL locale 配置無效");
            if(!imp)continue;
            if(l.modern)return callback(ptr(ptr(imp)+2*l.p),{imp},1);
            if(imp && msvcp_streambuf::adjust_legacy_reference(stream_memory,imp,false))return callback(ptr(ptr(imp)),{imp,1},2);
        }
        if(op.output&1U){if(!free_heap(memory,op.object-((op.output&2U)?l.p:0),state))throw HostCallFault("STL ios 配置無效");}return finish(op.final_result);
    }
    if(op.kind=="locinfo_construct" || op.kind=="locinfo_destroy"){
        const auto count=msvcp_locinfo_lifetime::yarn_count(op.service.family);
        const bool wide_saved=msvcp_locinfo_lifetime::wide_saved_name(op.service.family);
        const auto saved_api=wide_saved?"_wsetlocale":"setlocale";
        const auto yarns=op.object+l.p;const auto yarn_size=2*l.p;const auto old=yarns+(count-2)*yarn_size,new_name=old+yarn_size;
        const auto family="msvcp140.dll";
        // op.skip：靜態 _Locinfo_ctor／_Locinfo_dtor，鎖與 _Yarn 的生命週期都在客體內聯程式碼；名稱空白時恢復為系統預設 locale。
        const auto replace_name=[&](std::uint64_t at,std::uint64_t text){if(op.skip)if(const auto previous=ptr(at))(void)free_heap(memory,previous,state);put(at,text);};
        if(op.kind=="locinfo_construct"){
            if(!op.phase){op.phase=1;if(!op.skip)return callback(resolve(family,x86_?"??0_Lockit@std@@QAE@H@Z":"??0_Lockit@std@@QEAA@H@Z").value,{op.object,0},1);}
            if(op.phase==1){op.phase=2;return callback(resolve("crt",saved_api).value,{0,0},2,false);}
            if(op.phase==2){replace_name(old,value?crt_duplicate_string(memory,value,wide_saved):0);op.phase=3;
                if(op.buffer)return callback(resolve("crt","setlocale").value,{0,op.buffer},3,false);value=0;}
            if(value)replace_name(new_name,crt_duplicate_string(memory,value));
            else{const auto star=allocate_heap(memory,2);if(star){memory.store(GuestAddress{star},16,'*');replace_name(new_name,star);}}
            return finish(op.skip || op.service.symbol.starts_with("??_F")?0:op.object);
        }
        if(!op.phase){op.phase=1;return callback(resolve("crt",saved_api).value,{0,ptr(old)?ptr(old):m.empty_wide14},1,false);}
        if(op.skip)return finish(0);
        if(op.phase==1){for(unsigned i=0;i<count;++i){const auto at=yarns+i*yarn_size,text=ptr(at);if(text)(void)free_heap(memory,text,state);put(at,0);}op.phase=2;
            return callback(resolve(family,x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ").value,{op.object},2);}
        return finish(0);
    }
    if(op.kind=="ppl_context_call"){
        if(!op.phase){
            op.phase=1;
            return callback(ptr(ptr(op.buffer)+2*l.p),{op.buffer},1);
        }
        if(op.phase==1){
            op.phase=2;
            return callback(ptr(ptr(op.buffer)+4*l.p),{op.buffer,op.buffer!=op.object?1U:0U},2);
        }
        put(op.output,0);
        return finish(0);
    }
    if(op.kind=="future_rethrow"){
        if(op.phase==0){
            op.phase=1;
            return callback(resolve("msvcp140.dll",x86_?"?__ExceptionPtrRethrow@@YAXPBX@Z":"?__ExceptionPtrRethrow@@YAXPEBX@Z").value,{op.object},1,false);
        }
        if(op.phase==1){
            op.phase=2;
            return callback(resolve("msvcp140.dll",x86_?"?__ExceptionPtrDestroy@@YAXPAX@Z":"?__ExceptionPtrDestroy@@YAXPEAX@Z").value,{op.object},2,false);
        }
        return finish(0);
    }
    if(op.kind=="exception_release"){
        auto& entry=s.exception_pointers.at(op.object);if(entry.immortal)return finish(0);
        if(!op.phase){const auto at=op.object+l.p,n=memory.load(GuestAddress{at},32);if(!n)throw HostCallFault("STL exception_ptr 已被釋放");memory.store(GuestAddress{at},32,n-1);if(n>1)return finish(0);op.phase=1;return callback(ptr(ptr(op.object)),{op.object},1);}
        const auto at=op.object+l.p+4,n=memory.load(GuestAddress{at},32);if(!n)throw HostCallFault("STL exception_ptr weak 計數無效");memory.store(GuestAddress{at},32,n-1);
        if(n==1){const auto control=op.object;s.exception_pointers.erase(control);(void)free_heap(memory,control,state);}return finish(0);
    }
    if(op.kind=="exception_destroy"){
        auto& entry=s.exception_pointers.at(op.object);
        if(!op.phase++){if(entry.destroy)return callback(entry.destroy,{entry.object},1);
            if(entry.interface_handle && entry.object){const auto unknown=ptr(entry.object);if(unknown)return callback(ptr(ptr(unknown)+2*l.p),{unknown},1);}}
        return finish(0);
    }
    if(op.kind=="exception_capture" || op.kind=="exception_rethrow"){
        if(!op.phase){op.phase=1;if(op.buffer){std::vector<std::uint64_t> args{op.object,op.count};if(op.skip)args.push_back(1);return callback(op.buffer,std::move(args),1);}
            if(op.started && op.object){const auto unknown=ptr(op.object);if(unknown)return callback(ptr(ptr(unknown)+l.p),{unknown},1);}}
        if(op.kind=="exception_rethrow"){
            const auto allocation=op.scratch;const auto record=op.exception_record;auto caller=state;call.return_to(caller,0);
            begin_exception(caller,memory,record.code,record.flags,record.parameters);exceptions_.stack.back().msvc_owned_object=allocation;s.operations.erase(token);state=caller;return {};
        }
        if(op.phase==1){const auto control=op.final_result;auto& entry=s.exception_pointers.at(control);entry.constructed=true;
            put(op.output,entry.record);put(op.output+l.p,control);op.scratch=0;op.phase=2;
            if(op.limit)return callback(resolve("internal-msvcp140",std::string("DExceptionControlRelease")+(x86_?"32":"64")).value,{op.limit},2);
        }
        return finish(0);
    }
    if(op.kind=="clone_locale_imp"){
        if(!op.phase){op.phase=1;return callback(resolve("msvcp140.dll",x86_?"??0_Lockit@std@@QAE@H@Z":"??0_Lockit@std@@QEAA@H@Z").value,{op.locale_lock_storage,0},40);}
        if(returned==40){
            op.locale_lock_owned=true;const auto source=op.locale_source;const auto count=ptr(source+3*l.p),facets=ptr(source+2*l.p);
            if(count>65536 || (count && !facets))throw HostCallFault("STL locale facet 清單無效");
            memory.check(GuestAddress{facets},static_cast<std::size_t>(count*l.p),Access::Read);
            std::uint64_t copy=0,array=0,label=0;
            try{
                copy=op.scratch?op.scratch:allocate_heap(memory,x86_?32:56);if(!copy)throw std::bad_alloc{};memory.move(GuestAddress{copy},GuestAddress{source},x86_?32:56);
                if(count){array=allocate_heap(memory,count*l.p);if(!array)throw std::bad_alloc{};memory.move(GuestAddress{array},GuestAddress{facets},static_cast<std::size_t>(count*l.p));}
                if(const auto name=ptr(source+4*l.p+8)){label=crt_duplicate_string(memory,name);if(!label)throw std::bad_alloc{};}
                put(copy,m.locimp_table14);memory.store(GuestAddress{copy+l.p},l.reference_bits(),1);put(copy+2*l.p,array);put(copy+4*l.p+8,label);
                s.owned_locale_imps.insert(copy);op.object=copy;op.output=array;op.limit=count;op.phase=2;
            }catch(const std::bad_alloc&){
                s.owned_locale_imps.erase(copy);if(label)(void)free_heap(memory,label,state);if(array)(void)free_heap(memory,array,state);if(copy && !op.scratch)(void)free_heap(memory,copy,state);
                op.allocation_failure=true;op.phase=3;
            }catch(...){if(label)(void)free_heap(memory,label,state);if(array)(void)free_heap(memory,array,state);if(copy && !op.scratch)(void)free_heap(memory,copy,state);throw;}
        }
        if(returned==1){++op.count;op.locale_pending=0;}
        if(op.phase==2){while(op.count<op.limit){const auto facet=ptr(op.output+op.count*l.p);if(facet){op.locale_pending=facet;return callback(ptr(ptr(facet)+l.p),{facet},1);}++op.count;}op.phase=3;}
        if(op.phase==3){op.phase=4;return callback(resolve("msvcp140.dll",x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ").value,{op.locale_lock_storage},45);}
        if(returned==45){op.locale_lock_owned=false;return finish(op.object);}
        throw HostCallFault("STL locale clone 延續狀態無效");
    }
    if(op.kind=="add_locale_facet"){
        if(!op.phase){op.phase=1;return callback(resolve("msvcp140.dll",x86_?"??0_Lockit@std@@QAE@H@Z":"??0_Lockit@std@@QEAA@H@Z").value,{op.locale_lock_storage,0},40);}
        if(returned==40){
            op.locale_lock_owned=true;const auto count=ptr(op.object+3*l.p),array=ptr(op.object+2*l.p);
            if(count>65536 || (count && !array))throw HostCallFault("STL locale facet 清單無效");
            memory.check(GuestAddress{array},static_cast<std::size_t>(count*l.p),Access::Read);op.limit=op.output<count?ptr(array+op.output*l.p):0;
            try{
                if(op.output>=count){
                    op.locale_capacity=std::max<std::uint64_t>(op.output+1,40);op.scratch=allocate_heap(memory,op.locale_capacity*l.p);
                    if(!op.scratch)throw std::bad_alloc{};memory.fill(GuestAddress{op.scratch},0,static_cast<std::size_t>(op.locale_capacity*l.p));
                    if(count)memory.move(GuestAddress{op.scratch},GuestAddress{array},static_cast<std::size_t>(count*l.p));
                }
                op.phase=2;if(op.buffer){op.locale_pending=op.buffer;return callback(ptr(ptr(op.buffer)+l.p),{op.buffer},1);}
            }catch(const std::bad_alloc&){if(op.scratch)(void)free_heap(memory,op.scratch,state);op.scratch=0;op.allocation_failure=true;op.phase=4;}
        }
        if(returned==1)op.locale_facet_owned=true;
        if(op.phase==2){
            auto array=ptr(op.object+2*l.p);if(op.scratch){const auto previous=array;array=op.scratch;put(op.object+2*l.p,array);put(op.object+3*l.p,op.locale_capacity);op.scratch=0;if(previous && allocations_.contains(previous))(void)free_heap(memory,previous,state);}
            put(array+op.output*l.p,op.buffer);op.locale_facet_owned=false;op.locale_pending=0;op.phase=3;if(op.limit)return callback(ptr(ptr(op.limit)+2*l.p),{op.limit},2);
        }
        if(returned==2 && value){op.phase=4;return callback(ptr(ptr(value)),{value,1},3);}
        if(op.phase==3)op.phase=4;
        if(op.phase==4){op.phase=5;return callback(resolve("msvcp140.dll",x86_?"??1_Lockit@std@@QAE@XZ":"??1_Lockit@std@@QEAA@XZ").value,{op.locale_lock_storage},45);}
        if(returned==45){op.locale_lock_owned=false;return finish(0);}
        throw HostCallFault("STL locale facet 新增延續狀態無效");
    }
    if(op.kind=="destroy_locale_imp"){
        const auto owner=op.object;
        if(!op.phase){
            op.phase=1;
            return callback(resolve("crt","_lock_locales").value,{},40,false);
        }
        if(returned==40){
            op.locale_lock_owned=true;
            op.output=ptr(owner+2*l.p);op.limit=ptr(owner+3*l.p);
            if(op.limit>65536 || (op.limit && !op.output))throw HostCallFault("STL locale facet 清單無效");
            if(op.limit)memory.check(GuestAddress{op.output},op.limit*l.p,Access::Read);
        }
        if(returned==45){
            op.locale_lock_owned=false;
            // 靜態 _Locimp_dtor 只解構 facet 清單。呼叫端隨後解構自己的 _Yarn。
            if(!op.skip){
                const auto name=ptr(owner+4*l.p+8);
                if(name && allocations_.contains(name))(void)free_heap(memory,name,state);
                put(owner+4*l.p+8,0);
            }
            if(op.final_result&1U)(void)free_heap(memory,owner,state);
            return finish(owner);
        }
        if(returned==1 && value)return callback(ptr(ptr(value)),{value,1},2);
        while(op.limit){const auto facet=ptr(op.output+(--op.limit)*l.p);if(facet)return callback(ptr(ptr(facet)+2*l.p),{facet},1);}
        if(op.output && allocations_.contains(op.output))(void)free_heap(memory,op.output,state);
        put(owner+2*l.p,0);put(owner+3*l.p,0);s.owned_locale_imps.erase(owner);
        return callback(resolve("crt","_unlock_locales").value,{},45,false);
    }
    if(op.input && !op.field_widened){
        if(!op.input->widen.empty()){
            if(returned!=65)return callback(resolve(op.input->dll,op.input->widen).value,{op.ios,'\n'},65);
            op.delimiter=value&(l.element==1?0xffU:0xffffU);
        }
        op.field_widened=true;op.buffer=ptr(op.ios+l.ios_size);
        memory.store(GuestAddress{op.object+l.count_offset()},l.stream_bits(),0);
        if(op.input->backs_up()){
            op.putback_state=static_cast<unsigned>(memory.load(GuestAddress{op.ios+l.state},32));
            op.failure_bits=msvcp_ios::change_state(state_memory,op.ios,{l.p,l.version},msvcp_ios::Change::ClearStream,op.putback_state&~1U).exception;
            if(op.failure_bits)return finish(op.object);
        }
    }
    const bool default_line=op.string_field && op.string_field->method==msvcp_string_stream::Method::Line;
    if(op.string_field && returned==70){op.numeric_ctype=value;op.field_lookup_done=true;}
    if(default_line && !op.field_widened){
        if(!op.field_lookup_done)return callback(resolve(msvcp_string_stream::lookup,op.service.family).value,{op.ios,op.string_field->kind},70,false);
        if(returned==71){op.delimiter=value;op.field_widened=true;}
        else if(l.version==60 && l.element==1)op.field_widened=true;
        else return callback(ptr(ptr(op.numeric_ctype)+(l.element==1?6U:10U)*l.p),{op.numeric_ctype,'\n'},71);
    }
    const auto field_body=[&](const std::string& name){
        const auto base=msvcp90_string::image_address(x86_);
        return base+runtime_.builtin_images.at(base).export_names.at(name);
    };
    // C 字串長度與補位量在 sentry 前決定，tie 的 flush 可能改變欄寬。
    if(op.string_field && op.string_field->method==msvcp_string_stream::Method::PutText && !op.phase){
        if(returned!=73)return callback(field_body(l.element==1?"str_putlengthd":"str_putlengthw"),{op.output},73,false);
        op.limit=x86_?static_cast<std::uint32_t>(value):value;
        const auto width=memory.load(GuestAddress{op.ios+l.width},l.stream_bits());
        const bool positive=!(width>>(l.stream_bits()-1));
        op.count=positive && width>op.limit?width-op.limit:0;
        op.phase=1;
    }
    if(op.position && op.failure_bits)return finish(op.object);
    if(op.ios && l.version!=60 && (op.kind=="istream_ws" || op.kind=="istream_string" || op.kind=="complex_input" || op.kind=="number" || op.kind=="getline" || op.kind=="peek" || op.kind=="istream_get" || op.kind=="putback" || op.kind=="ignore" || op.kind=="istream_read" || op.position || op.kind.starts_with("ostream_") ||
                   op.kind=="istream_sync" || op.kind=="readsome" || op.kind=="istream_buffer") && !op.lock_started && op.buffer){
        op.lock_started=true;return virt(1,{},10);
    }
    if(returned==10){op.locked=true;op.locked_buffer=op.buffer;}
    if(op.string_field && op.string_field->character_field()){
        using Method=msvcp_string_stream::Method;
        const auto& entry=*op.string_field;
        const bool array=entry.method==Method::PutText || entry.method==Method::GetText;
        if(!op.started){
            op.started=true;
            const auto fn=resolve(entry.module,entry.prefix).value;
            if(entry.output())return callback(fn,{op.object},80);
            return callback(fn,{op.object,0},80);
        }
        if(returned==72){if(value)setstate(static_cast<unsigned>(value));return finish(op.object);}
        if(returned==80 && (!(value&255U) || !ptr(op.ios+l.ios_size))){
            if(entry.method==Method::GetText)memory.store(GuestAddress{op.output},l.character_bits(),0);
            if(entry.method==Method::PutChar || entry.method==Method::GetText)
                memory.store(GuestAddress{op.ios+l.width},l.stream_bits(),0);
            if(entry.method==Method::PutText)setstate(4);
            else if(!entry.output())setstate(2);
            return finish(op.object);
        }
        const auto suffix=std::to_string(l.version)+(l.element==1?"d":"w");
        if(entry.output())return callback(field_body("str_putraw"+suffix),{op.ios,op.output,array?op.limit:1,op.count,!array},72,false);
        if(array && !op.field_lookup_done)
            return callback(resolve(msvcp_string_stream::lookup,entry.module).value,{op.ios,entry.kind},70,false);
        if(array){
            op.scratch=allocate_heap(memory,l.p);
            if(!op.scratch)throw std::bad_alloc();
            put(op.scratch,0);
        }
        return callback(field_body("str_getraw"+suffix),{op.ios,op.output,op.numeric_ctype,op.scratch},72,false);
    }
    if(op.number_member){
        const auto& e=*op.number_member;
        const unsigned extra=l.version==80?1U:0U;
        if(!op.started){
            op.started=true;
            const auto target=resolve(e.type->dll,e.prefix).value;
            if(e.input())return callback(target,{op.object,0},80);
            return callback(target,{op.object},80);
        }
        if(e.input() && returned==86){
            const auto code=e.overload->code;
            unsigned flags=static_cast<unsigned>(memory.load(GuestAddress{op.scratch+128},32));
            if(code=="F" || code=="H"){
                const auto n=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{op.scratch+132},32)));
                const auto bounded=code=="F"?std::clamp(n,-32768,32767):n;
                if(n!=bounded)flags|=2;
                if(code!="F" || l.version>=100 || !(flags&2U))
                    memory.store(GuestAddress{op.output},code=="F"?16:32,static_cast<std::uint32_t>(bounded));
            }
            if(flags)setstate(flags);
            return finish(op.object);
        }
        if(returned==17){
            if(memory.load(GuestAddress{op.scratch+extra*l.p},8))setstate(4);
            return finish(op.object);
        }
        if(returned==80 && !(value&255U))return finish(op.object);
        auto cell=builtin_constant_address(e.type->dll,e.id);
        if(!cell.value && l.version>=120)cell=GuestAddress{m.data14.at(e.id)};
        if(!memory.mapped(cell)){
            std::vector<std::uint64_t> loaded;
            load_module(memory,utf8_to_utf16(e.type->dll),0,loaded,{},&state);
        }
        const auto id=ptr(cell.value);
        if(!id && returned!=85){
            const auto& convert=msvcp_locale_ids::methods[3];
            return callback(resolve(e.type->dll,x86_?convert.win32:convert.win64).value,{cell.value},85);
        }
        const auto loc=l.version==60?op.ios+l.locale:ptr(op.ios+l.locale);
        const auto imp=ptr(loc+l.locale_pointer());
        const auto facet_at=[&](std::uint64_t owner){
            return owner && id<ptr(owner+3*l.p)?ptr(ptr(owner+2*l.p)+id*l.p):std::uint64_t{};
        };
        auto facet=facet_at(imp);
        if(!facet && memory.load(GuestAddress{imp+4*l.p+4},8)){
            const auto global=l.version<100?ptr(s.classic[msvcp_classic::row(l.version)].current):
                l.version==100?s.global:l.version==110?s.stream_global11:m.global14;
            facet=facet_at(global);
        }
        op.buffer=ptr(op.ios+l.ios_size);
        const auto fill=memory.load(GuestAddress{op.ios+l.ios_size+2*l.p},l.character_bits());
        const auto flags=memory.load(GuestAddress{op.ios+l.flags},32);
        unsigned slot=e.overload->slot;
        const auto code=e.overload->code;
        if(e.input()){
            op.scratch=allocate_heap(memory,192);
            if(!op.scratch){op.allocation_failure=true;return finish(op.object);}
            memory.fill(GuestAddress{op.scratch},0,192);
            const auto first=op.scratch+32,last=op.scratch+64;
            put(first+extra*l.p,op.buffer);
            const auto& tables=m.tables14[l.element!=1];
            const bool vc6=l.version==60 && x86_;
            std::uint64_t target;
            if(!facet || (l.modern && (ptr(facet)==tables.num_get || ptr(facet)==tables.num_get16)) || (vc6 && (slot==5 || slot==6))){
                const auto image=msvcp_iostream::image_address(x86_);
                const auto routine=msvcp_numeric_dispatch::base_input_routine(l.version,e.type->kind,slot);
                target=image+runtime_.builtin_images.at(image).export_names.at(routine);
                if(!facet)facet=op.scratch+144;
            }else{
                const auto offset=l.modern?slot+2:vc6 && slot>6?slot-2:slot;
                target=ptr(ptr(facet)+offset*l.p);
            }
            std::vector<std::uint64_t> args{facet,op.scratch};
            if(x86_){
                for(const auto iter:{first,last})for(unsigned i=0;i<2+extra;++i)args.push_back(ptr(iter+i*l.p));
            }else args.insert(args.end(),{first,last});
            const bool temporary=code=="F" || code=="H";
            if(temporary){
                const auto old=memory.load(GuestAddress{op.output},code=="F"?16:32);
                const auto promoted=code=="F"?static_cast<std::uint32_t>(static_cast<std::int16_t>(old)):static_cast<std::uint32_t>(old);
                memory.store(GuestAddress{op.scratch+132},32,promoted);
            }
            args.insert(args.end(),{op.ios,op.scratch+128,temporary?op.scratch+132:op.output});
            return callback(target,std::move(args),86);
        }
        if(code=="F"){
            const auto short_value=static_cast<std::uint16_t>(op.count);
            const auto base=flags&0xe00U;
            op.count=base==0x400 || base==0x800?short_value:static_cast<std::uint32_t>(static_cast<std::int32_t>(std::bit_cast<std::int16_t>(short_value)));
        }else if(code=="G")op.count=static_cast<std::uint16_t>(op.count);
        else if(slot==6 || slot==7)op.count=static_cast<std::uint32_t>(op.count);
        else if(slot==8)op.count=static_cast<std::uint8_t>(op.count)!=0;
        op.scratch=allocate_heap(memory,96);
        if(!op.scratch){op.allocation_failure=true;return finish(op.object);}
        memory.fill(GuestAddress{op.scratch},0,96);
        const bool old_table=l.version==60 && x86_;
        const auto& standard=m.tables14[l.element!=1];
        const bool builtin=(!facet || (l.version==110 && (ptr(facet)==standard.num_put || ptr(facet)==standard.num_put16)));
        std::uint64_t target;
        if(builtin || (old_table && (slot==4 || slot==5))){
            // 基底的非 boolalpha 路徑呼叫 long 的虛擬槽。未安裝自訂 facet 時直接使用同版基底。
            if(builtin && slot==8 && !(flags&0x4000U) && l.version!=60)slot=7;
            const auto base=msvcp_numeric_dispatch::base_image_address(x86_);
            const auto routine="npbase"+std::to_string(l.version)+"_"+std::to_string(e.type->kind)+"_"+std::to_string(slot);
            target=base+runtime_.builtin_images.at(base).export_names.at(routine);
            if(!facet)facet=op.scratch+64; // 舊版基底的 classic _Cvtvec 為零。
        }else{
            const auto offset=l.version>=110?slot+2:old_table && slot>5?slot-2:slot;
            target=ptr(ptr(facet)+offset*l.p);
        }
        const auto iterator=op.scratch+32;
        put(iterator+(extra+1)*l.p,op.buffer);
        std::vector<std::uint64_t> args{facet,op.scratch};
        if(x86_){
            if(extra)args.push_back(0);
            args.insert(args.end(),{0,op.buffer});
        }else args.push_back(iterator);
        args.insert(args.end(),{op.ios,fill,op.count});
        const auto mask=x86_ && slot>=2 && slot<=5?1U<<(args.size()-1):0;
        return callback(target,std::move(args),17,true,mask);
    }
    if(op.manipulator && op.manipulator->transfer()){
        const bool input=op.manipulator->method==msvcp_istream_manip::Method::ExtractBuffer;
        const auto complete=[&](unsigned flags){
            if(!input)memory.store(GuestAddress{op.ios+l.width},l.stream_bits(),0);
            if(flags)setstate(flags);
            return finish(op.object);
        };
        if(!op.started){
            op.started=true;
            const auto prefix=resolve(op.manipulator->dll,op.manipulator->buffer_member).value;
            if(input)return callback(prefix,{op.object,0},80);
            return callback(prefix,{op.object},80);
        }
        if(returned==80){
            op.buffer=ptr(op.ios+l.ios_size);
            if(!(value&255U) || !op.limit || !op.buffer)return complete(!input && !op.limit?4U:2U);
        }
        const auto src=input?op.buffer:op.limit,dst=input?op.limit:op.buffer;
        using IO=msvcp_streambuf::BufferedIO<msvcp_streambuf::HostMemory>;
        const IO source{{stream_memory,src,l.buffer_layout(),l.element}},sink{{stream_memory,dst,l.buffer_layout(),l.element}};
        const auto read_virtual=[&](unsigned slot,unsigned next){
            return callback(ptr(ptr(src)+l.slot(slot)*l.p),{src},next);
        };
        const auto end=[&]{return complete((input?1U:0U)|(op.count?0U:2U));};
        if(returned==81){
            if(!value)return end();
            source.cursor.advance(false,static_cast<int>(value),false);
            sink.cursor.advance(true,static_cast<int>(value),false);
            op.count=1;
        }
        if(returned==84 && (value&l.int_mask())==l.eof())return end();
        bool peeked=returned==82,written=returned==83;
        if(written && (value&l.int_mask())==l.eof())return complete((input?0U:4U)|(op.count?0U:2U));
        for(;;){
            if(!written){
                const auto readable=source.cursor.available(false),writable=sink.cursor.available(true);
                const auto span=std::min(readable,writable);
                if(!peeked && span>1 &&
                   source.cursor.slot(l.next_indirect(false))!=sink.cursor.slot(l.next_indirect(true)) &&
                   source.cursor.slot(l.count_indirect(false))!=sink.cursor.slot(l.count_indirect(true))){
                    const auto base=msvcp90_string::image_address(x86_);
                    const auto scan=runtime_.builtin_images.at(base).export_names.at(l.element==1?"input_span_d":"input_span_w");
                    return callback(base+scan,{sink.cursor.next(true),source.cursor.next(false),static_cast<unsigned>(span),UINT32_MAX},81,false);
                }
                if(!peeked && readable<=0)return read_virtual(6,82);
                const auto unit=peeked?value&l.int_mask():source.peek();
                peeked=false;
                if(unit==l.eof())return end();
                if(writable<=0)return callback(ptr(ptr(dst)+l.slot(3)*l.p),{dst,unit},83);
                sink.put(static_cast<unsigned>(unit));
            }
            written=false;op.count=1;
            if(source.cursor.available(false)<=0)return read_virtual(7,84);
            source.cursor.advance(false,1,false);
        }
    }
    if(returned==11 && !op.position && !op.input && !op.manipulator && !l.modern && static_cast<std::uint32_t>(value)==UINT32_MAX){
        const auto at=op.tie_ios+l.state;memory.store(GuestAddress{at},32,memory.load(GuestAddress{at},32)|4U);
    }
    if(op.kind=="getline_delimiter"){
        if(op.limit)memory.store(GuestAddress{op.output+op.count*l.element},l.character_bits(),0);
        return finish(op.object);
    }
    if(op.kind=="destroy_buffer"){
        while(op.count<op.objects.size()){
            const auto current=op.objects[static_cast<std::size_t>(op.count)],lock=l.modern?0:ptr(current+l.p);
            if(!op.phase){op.phase=1;if(lock)return callback(resolve("kernel32.dll","DeleteCriticalSection").value,{lock},1,false);}
            if(op.phase==1){op.phase=2;const auto loc=ptr(current+l.buffer_locale());put(current+l.buffer_locale(),0);
                if(loc){const auto imp=ptr(loc+l.locale_pointer());if(!free_heap(memory,loc,state))throw HostCallFault("STL streambuf locale 配置無效");
                    if(l.modern){op.decref_pending=true;return callback(ptr(ptr(imp)+2*l.p),{imp},2);}
                    const auto n=memory.load(GuestAddress{imp+l.p},l.reference_bits());if(n)memory.store(GuestAddress{imp+l.p},l.reference_bits(),n-1);}
            }
            if(op.phase==2){op.phase=3;const auto pending=op.decref_pending;op.decref_pending=false;if(pending && returned==2 && value)return callback(ptr(ptr(value)),{value,1},3);}
            if(lock){if(!free_heap(memory,lock,state))throw HostCallFault("STL streambuf 鎖配置無效");put(current+l.p,0);}++op.count;op.phase=0;
        }
        if(op.output&1U){if(!free_heap(memory,op.object-((op.output&2U)?l.p:0),state))throw HostCallFault("STL streambuf 配置無效");}return finish(op.final_result);
    }
    if(op.kind=="sgetc")return returned?finish(value&l.int_mask()):available(false)>0?finish(stream_io().peek()):virt(6,{},1);
    if(op.kind=="sputc"){
        if(returned)return finish(value&l.int_mask());
        if(available(true)<=0)return virt(3,{op.output},1);
        stream_io().put(static_cast<unsigned>(op.output));return finish(op.output);
    }
    if(op.kind=="sputn" || op.kind=="sgetn")return returned?finish(value,!l.legacy):virt(op.kind=="sputn"?9:8,{op.output,op.limit},1);
    if(op.kind=="uflow" || op.kind=="StreamUflow"){
        if(returned && (value&l.int_mask())==l.eof())return finish(l.eof());
        if(returned)return finish(stream_io().take());
        return virt(6,{},1);
    }
    if(op.kind=="snextc"){
        if(returned==2)return finish(value&l.int_mask());
        if(returned==1 && (value&l.int_mask())==l.eof())return finish(l.eof());
        if(!returned){
            const auto io=stream_io();const auto n=io.cursor.available(false);
            if(n>1)return finish(io.read(io.cursor.advance(false,1,true)));
            if(n<=0)return virt(7,{},1);
            if(io.take()==l.eof())return finish(l.eof());
        }
        return available(false)>0?finish(stream_io().peek()):virt(6,{},2);
    }
    if(op.kind=="read" || op.kind=="write"){
        const bool output=op.kind=="write";
        if(returned){if((value&l.int_mask())==l.eof())return finish(op.count,true);if(!output)memory.store(GuestAddress{op.output+op.count*l.element},l.character_bits(),value);++op.count;}
        while(op.count<op.limit){
            const auto at=op.output+op.count*l.element;
            if(const auto n=stream_io().copy_buffered(output,at,op.limit-op.count))op.count+=n;
            else return virt(output?3:7,output?std::vector<std::uint64_t>{stream_io().read(at)}:std::vector<std::uint64_t>{},1);
        }
        return finish(op.count,true);
    }
    const bool prefix=op.kind=="prefix",number=op.kind=="number" || op.kind=="number_field" || op.kind=="num_get",line=op.kind=="getline";
    const auto stream_facet=[&](unsigned id){
        // locale 自身沒有此 facet 時依序退回全域與 classic，與 _Getfacet 相同。
        const auto locale=ptr(op.ios+l.locale);
        for(const auto imp:{locale?ptr(locale+l.locale_pointer()):0,m.global14,m.classic14})if(imp && ptr(imp+3*l.p)>id)if(const auto facet=ptr(ptr(imp+2*l.p)+id*l.p))return facet;
        return std::uint64_t{};
    };
    const auto is_space=[&](std::uint64_t c){
        // ctype<char>::is 查 facet 的遮罩表，客體自訂表（例如把逗號視為空白）也生效；寬字元依分類語義。
        if(l.modern && l.element==1){
            if(!op.space_table){const auto facet=stream_facet(1);op.space_table=facet?ptr(facet+2*l.p+(x86_?4U:8U)):0;if(!op.space_table)op.space_table=m.ctype_masks14;}
            return (memory.load(GuestAddress{op.space_table+(c&255U)*2},16)&8U)!=0;
        }
        return (character_mask(static_cast<char16_t>(c))&8U)!=0;
    };
    if(!op.started){
        op.started=true;
        const auto initial_state=memory.load(GuestAddress{op.ios+l.state},32);
        const bool output_position=op.position && !op.position->input;
        if(op.kind=="istream_sync"){
            // sentry 檢查仍設定 failbit；sync 接著取目前的 rdbuf，即使 sentry 回傳 false。
            if(initial_state)setstate(2);
            if(op.failure_bits)return finish(UINT32_MAX);
        }else if((output_position?(initial_state&6U):initial_state) || !op.buffer){
            if(op.kind=="prefix_output")return finish(0);
            if(op.position){
                if(op.position->input)setstate(2);
                if(op.position->method==msvcp_stream_position::Method::Tell){
                    write_invalid_position(memory,op.output);return finish(op.output);
                }
                return finish(op.object);
            }
            if(op.kind=="ostream_suffix")return finish(0);
            if(op.kind=="ostream_flush")return finish(op.object);
            // operator<<(basic_streambuf*)：sentry 失敗時沒有複製任何字元，與 MSVC 相同清 width 並設 failbit（來源為空設 badbit）。
            if(op.kind=="ostream_buffer"){memory.store(GuestAddress{op.ios+l.width},l.stream_bits(),0);setstate(op.limit?2:4);return finish(op.object);}
            if(op.string_field && (op.string_field->method==msvcp_string_stream::Method::Insert || op.string_field->method==msvcp_string_stream::Method::Extract))
                memory.store(GuestAddress{op.ios+l.width},l.stream_bits(),0);
            // 算術多載的 sentry 失敗時不改變狀態；只有 put、write 與字串多載會加上 badbit。
            if(op.kind=="ostream_text" || op.kind=="ostream_number" || op.kind=="ostream_number_facet")return finish(op.object);
            if(op.kind.starts_with("ostream_")){setstate(4);return finish(op.object);}
            if(op.kind=="getline" && op.limit)memory.store(GuestAddress{op.output},l.character_bits(),0);
            setstate(2);
            if(op.kind=="readsome")return finish_readsome();
            return finish(prefix?0:op.kind=="peek" || (op.kind=="istream_get" && !op.output)?l.eof():op.object);}
        op.skip=op.skip && (memory.load(GuestAddress{op.ios+l.flags},32)&1U);
        if(const auto tied=ptr(op.ios+l.ios_size+l.p);tied && tied!=op.object && !initial_state){
            if(op.position)return callback(resolve(op.position->dll,op.position->flush).value,{tied},11);
            if(op.input)return callback(resolve(op.input->dll,op.input->flush).value,{tied},11);
            if(op.manipulator)return callback(resolve(op.manipulator->dll,op.manipulator->flush).value,{tied},11);
            op.tie_ios=tied+static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(memory.load(GuestAddress{ptr(tied)+4},32))));const auto tied_buffer=ptr(op.tie_ios+l.ios_size);
            if(l.modern){
                const std::string character=l.element==1?"D":"_W";
                const auto name="?flush@?$basic_ostream@"+character+"U?$char_traits@"+character+"@std@@@std@@"+(x86_?"QAEAAV":"QEAAAEAV")+"12@XZ";
                return callback(resolve(modern_dll,name).value,{tied},11);
            }
            if(tied_buffer && !memory.load(GuestAddress{op.tie_ios+l.state},32))return callback(ptr(ptr(tied_buffer)+l.slot(13)*l.p),{tied_buffer},11);
        }
    }
    if(op.input){
        op.buffer=ptr(op.ios+l.ios_size);
        if((!op.buffer && (!op.input->block_read() || returned==10 || returned==11)) || (returned==11 && memory.load(GuestAddress{op.ios+l.state},32))){
            if(op.input->array() && op.limit)memory.store(GuestAddress{op.output},l.character_bits(),0);
            setstate(2);if(op.input->readsome())return finish_readsome();
            return finish(op.input->scalar()?l.eof():op.object);
        }
    }
    if(op.kind=="istream_ws"){
        const auto& e=*op.manipulator;
        if(returned==72){if(value)setstate(static_cast<unsigned>(value));return finish(op.object);}
        if(memory.load(GuestAddress{op.ios+l.state},32)){setstate(2);return finish(op.object);}
        if(returned!=70)return callback(resolve(msvcp_string_stream::lookup,e.dll).value,{op.ios,e.unit},70,false);
        const auto buffer=ptr(op.ios+l.ios_size);
        if(!buffer){setstate(4);return finish(op.object);}
        const auto image=msvcp90_string::image_address(x86_);
        const auto fn=image+runtime_.builtin_images.at(image).export_names.at(e.body);
        return callback(fn,{buffer,value,resolve(e.dll,e.classify).value,8U},72,false);
    }
    if(op.string_field){
        using Method=msvcp_string_stream::Method;
        if(returned==72){if(value)setstate(static_cast<unsigned>(value));return finish(op.object);}
        const auto method=op.string_field->method;
        if(method==Method::Extract && !op.field_lookup_done)
            return callback(resolve(msvcp_string_stream::lookup,op.service.family).value,{op.ios,op.string_field->kind},70,false);
        const auto image=msvcp90_string::image_address(x86_);
        const auto entry=std::string(method==Method::Insert?"str_put":"str_get")+std::to_string(l.version)+(l.element==1?"d":"w");
        const auto fn=image+runtime_.builtin_images.at(image).export_names.at(entry);
        if(method==Method::Insert)return callback(fn,{op.ios,op.output},72,false);
        return callback(fn,{op.ios,op.output,op.numeric_ctype,method!=Method::Extract,op.delimiter},72,false);
    }
    if(op.kind=="complex_input"){
        using Field=msvcp_detail::ComplexField;
        if(!op.complex_field)
            op.complex_field.emplace(op.numeric_value.type,msvcp_number_format(memory,l,op.ios,u' '),op.numeric_punctuation,l.p);
        auto& field=*op.complex_field;
        if(returned==2 && (value&l.int_mask())==l.eof()){setstate(3);return finish(op.object);}
        bool peeked=returned==1;
        while(!field.done()){
            std::uint64_t c;
            if(peeked){c=value&l.int_mask();peeked=false;}
            else if(available(false)>0)c=memory.load(GuestAddress{ptr(position_address(false))},l.character_bits());
            else return virt(6,{},1);
            const bool eof=c==l.eof();
            const auto step=field.peek(static_cast<char16_t>(c),eof,!eof && is_space(c));
            if(eof)setstate(1);
            if(step==Field::Step::Fail){setstate(2);return finish(op.object);}
            if(step==Field::Step::Complete)break;
            if(available(false)>0)consume(false);
            else return virt(7,{},2);
        }
        if(!op.failure_bits){
            const auto scalar=static_cast<std::uint8_t>(op.numeric_value.type==msvcp_detail::NumberType::Floating32?32:64);
            memory.check(GuestAddress{op.output},scalar/4,Access::Write);
            memory.store(GuestAddress{op.output},scalar,field.real);
            memory.store(GuestAddress{op.output+scalar/8},scalar,field.imag);
        }
        return finish(op.object);
    }
    if(op.position){
        using msvcp_stream_position::Method;
        const auto& e=*op.position;
        op.buffer=ptr(op.ios+l.ios_size);
        if(returned==1){
            if(e.method==Method::Tell)return finish(op.output);
            const auto width=l.stream_bits();
            const auto off=memory.load(GuestAddress{op.scratch},width),pos=memory.load(GuestAddress{op.scratch+8},64);
            const auto displacement=width==32?static_cast<std::uint64_t>(static_cast<std::int32_t>(off)):off;
            if(pos+displacement==UINT64_MAX)setstate(2);
            return finish(op.object);
        }
        const auto flags=memory.load(GuestAddress{op.ios+l.state},32);
        if(!op.buffer || (flags&6U)){
            if(e.method!=Method::Tell)return finish(op.object);
            write_invalid_position(memory,op.output);return finish(op.output);
        }
        const auto target=resolve(e.dll,e.buffer_member).value;const unsigned mode=e.input?1U:2U;
        if(e.method==Method::Position){
            std::vector<std::uint64_t> args{op.buffer,op.scratch};
            if(x86_)for(unsigned i=0;i<sizeof(msvcp_streambuf::Position);i+=4)args.push_back(memory.load(GuestAddress{op.scratch+32+i},32));
            else args.push_back(op.scratch+32);
            args.push_back(mode);return callback(target,std::move(args),1);
        }
        const bool tell=e.method==Method::Tell;
        return callback(target,{op.buffer,tell?op.output:op.scratch,tell?0:op.output,tell?1:op.limit,mode},1,true,l.stream_bits()==64?4U:0U);
    }
    if(op.kind.starts_with("ostream_")){
        if(op.kind=="ostream_text"){
            // 與 ostreambuf_iterator 相同：sputc 失敗只記錄，其餘字元仍逐一嘗試。
            if(returned==33 && (value&l.int_mask())==l.eof())++op.copy_failures;
            while(op.count<op.limit){
                const auto at=op.output+op.count*l.element;
                if(const auto n=stream_io().copy_buffered(true,at,op.limit-op.count)){op.count+=n;continue;}
                ++op.count;return virt(3,{memory.load(GuestAddress{at},l.character_bits())},33);
            }
            memory.store(GuestAddress{op.ios+l.width},l.stream_bits(),0);
            if(op.copy_failures)setstate(4);
            return finish(op.object);
        }
        if(op.kind=="ostream_buffer"){
            // MSVC operator<<(basic_streambuf*)：先 sgetc，之後每次 snextc，逐字元交給 rdbuf()->sputc；來源讀到 eof 或寫入失敗即停。
            // 一個字元都沒複製設 failbit，寫入失敗加 badbit，結束時清 width。op.phase：20 取第一字元、21 取下一字元、22 寫出 op.output。
            const auto source=op.limit;
            const auto source_count=[&]{return ptr(source+l.count_indirect(false));};
            const auto source_position=[&]{return ptr(source+l.next_indirect(false));};
            const auto source_available=[&]{return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{source_count()},32)));};
            const auto source_character=[&]{return memory.load(GuestAddress{ptr(source_position())},l.character_bits());};
            const auto source_virtual=[&](unsigned slot,unsigned next){return callback(ptr(ptr(source)+slot*l.p),{source},next);};
            const auto complete=[&](unsigned flags){memory.store(GuestAddress{op.ios+l.width},l.stream_bits(),0);if(flags)setstate(flags);return finish(op.object);};
            if(!source)return complete(4);
            if(!op.phase)op.phase=20;
            if(returned==31){op.output=value&l.int_mask();op.phase=22;}
            else if(returned==32){
                if((value&l.int_mask())==l.eof()){op.output=l.eof();op.phase=22;}
                else if(source_available()>0){op.output=source_character();op.phase=22;}
                else return source_virtual(6,31);
            }else if(returned==33){
                if((value&l.int_mask())==l.eof())return complete(op.count?4U:6U);
                op.count=1;op.phase=21;
            }
            for(;;){
                if(op.phase==20){
                    if(source_available()<=0)return source_virtual(6,31);
                    op.output=source_character();op.phase=22;
                }else if(op.phase==21){
                    if(source_available()<=0)return source_virtual(7,32);
                    const auto position=source_position(),count=source_count();put(position,ptr(position)+l.element);
                    memory.store(GuestAddress{count},32,memory.load(GuestAddress{count},32)-1);
                    if(source_available()<=0)return source_virtual(6,31);
                    op.output=source_character();op.phase=22;
                }else{
                    if(op.output==l.eof())return complete(op.count?0U:2U);
                    if(available(true)<=0)return virt(3,{op.output},33);
                    memory.store(GuestAddress{ptr(position_address(true))},l.character_bits(),op.output);consume(true);op.count=1;op.phase=21;
                }
            }
        }
        if(op.kind=="ostream_number" || op.kind=="ostream_complex"){
            try{const auto text=format_msvcp_number(op,memory,l);op.limit=text.size();op.scratch=allocate_heap(memory,std::max<std::uint64_t>(1,op.limit*l.element));
                if(!op.scratch)throw std::bad_alloc{};op.output=op.scratch;for(std::size_t i=0;i<text.size();++i)memory.store(GuestAddress{op.output+i*l.element},l.character_bits(),text[i]);op.kind="ostream_write";
            }catch(const std::bad_alloc&){return callback(resolve("internal-msvcp140",std::string("DThrowBadAlloc")+(x86_?"32":"64")).value,{},18,false);}
        }
        if(op.kind=="ostream_number_facet"){
            if(returned==17){if(memory.load(GuestAddress{op.scratch},8))setstate(4);return finish(op.object);}
            const auto fill=memory.load(GuestAddress{op.ios+l.ios_size+2*l.p},l.character_bits());std::vector<std::uint64_t> args;
            if(x86_)args={op.limit,op.scratch,0,op.buffer,op.ios,fill,op.count};else args={op.limit,op.scratch,op.scratch+16,op.ios,fill,op.count};
            return callback(ptr(ptr(op.limit)+op.output*l.p),std::move(args),17,true,x86_ && op.final_wide?64U:0U);
        }
        if(op.kind=="ostream_write" && op.manipulator){
            op.buffer=ptr(op.ios+l.ios_size);
            if(returned==1){
                const auto written=l.stream_bits()==32?static_cast<std::uint32_t>(value):value;
                if(written!=op.limit)setstate(4);
            }else if(!op.buffer || memory.load(GuestAddress{op.ios+l.state},32))setstate(4);
            else if(op.limit){
                const auto target=resolve(op.manipulator->dll,op.manipulator->buffer_member).value;
                const bool wide=l.stream_bits()==64;
                return callback(target,{op.buffer,op.output,op.limit},1,true,wide?4U:0U,wide);
            }
            return finish(op.object);
        }
        if(returned==1){
            if(op.kind=="ostream_flush"){if(static_cast<std::uint32_t>(value)==UINT32_MAX)setstate(4);}
            else if(op.kind=="ostream_put"){if((value&l.int_mask())==l.eof())setstate(4);}
            else if(value!=op.limit)setstate(4);
            op.phase=1;
        }
        if(op.kind=="ostream_write" && (!op.limit || op.limit>INT64_MAX))op.phase=1;
        if(op.phase==1)return finish(op.object);
        if(op.kind=="ostream_flush")return virt(13,{},1);
        if(op.kind=="ostream_put"){
            if(available(true)<=0)return virt(3,{op.output},1);
            memory.store(GuestAddress{ptr(position_address(true))},l.character_bits(),op.output);consume(true);op.phase=1;
            if(op.output==l.eof())setstate(4);
            return finish(op.object);
        }
        if(op.limit>INT64_MAX){setstate(4);return finish(op.object);}
        return virt(9,{op.output,op.limit},1);
    }
    if(op.kind=="istream_read"){
        const bool wide=l.stream_bits()==64;
        if(returned==1){
            const auto got=wide?value:static_cast<std::uint32_t>(value);
            memory.store(GuestAddress{op.object+l.count_offset()},l.stream_bits(),got);
            if(got!=op.limit)setstate(3);
            return finish(op.object);
        }
        if(!op.limit)return finish(op.object);
        const auto target=resolve(op.input->dll,op.input->buffer_member).value;
        if(l.version==80 || l.version==90)return callback(target,{op.buffer,op.output,op.read_capacity,op.limit},1,true,wide?8U:0U,wide);
        return callback(target,{op.buffer,op.output,op.limit},1,true,wide?4U:0U,wide);
    }
    if(op.kind=="prefix_output")return finish(memory.load(GuestAddress{op.ios+l.state},32)==0);
    if(op.kind=="istream_sync"){
        // rdbuf()->pubsync()：回 -1 時設 badbit 並回 -1，否則 0。
        if(returned==24){if(static_cast<std::uint32_t>(value)==UINT32_MAX){setstate(4);return finish(UINT32_MAX);}return finish(0);}
        op.buffer=ptr(op.ios+l.ios_size);
        if(!op.buffer)return finish(UINT32_MAX);
        return callback(resolve(op.manipulator->dll,op.manipulator->buffer_member).value,{op.buffer},24);
    }
    if(op.kind=="readsome"){
        const bool wide=l.stream_bits()==64;
        if(returned==26)return finish_readsome();
        if(returned!=25)return callback(resolve(op.input->dll,op.input->buffer_member).value,{op.buffer},25,true,0,wide);
        const auto available_count=wide?std::bit_cast<std::int64_t>(value):std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value));
        if(available_count<0){setstate(1);return finish_readsome();}
        const auto n=std::min(op.limit,static_cast<std::uint64_t>(available_count));
        if(!n)return finish_readsome();
        // readsome 委派到同版 read，讓內層重新建立 sentry 並處理短讀與例外遮罩。
        const auto target=resolve(op.input->dll,op.input->nested_read).value;
        if(op.input->bounded())return callback(target,{op.object,op.output,op.read_capacity,n},26,true,wide?8U:0U);
        return callback(target,{op.object,op.output,n},26,true,wide?4U:0U);
    }
    if(op.kind=="istream_buffer"){
        // 70：underflow 前瞻結果、71：目標 overflow 結果、72：取走已寫出的字元（uflow）、73：略過空白（uflow）。
        const auto target=op.limit;
        const msvcp_streambuf::BufferedIO<msvcp_streambuf::HostMemory> sink{{stream_memory,target,l.buffer_layout(),l.element}};
        const auto complete=[&](unsigned flags){
            if(op.keep_delimiter)memory.store(GuestAddress{op.object+l.count_offset()},l.stream_bits(),op.count);
            if(!op.count)flags|=2U;if(flags)setstate(flags);return finish(op.object);
        };
        if(!target)return complete(0);
        const auto accepted=[&]{
            const auto maximum=l.stream_bits()==32?std::uint64_t{INT32_MAX}:std::uint64_t{INT64_MAX};
            if(op.count<maximum)++op.count;
            if(op.keep_delimiter)memory.store(GuestAddress{op.object+l.count_offset()},l.stream_bits(),op.count);
        };
        const auto advance=[&](unsigned next)->std::optional<std::uint32_t>{
            if(available(false)>0){consume(false);return std::nullopt;}
            return virt(7,{},next);
        };
        if(returned==72 && (value&l.int_mask())==l.eof())return complete(1);
        bool have=returned==70;std::uint64_t c=have?value&l.int_mask():0;
        if(returned==71){
            if((value&l.int_mask())==l.eof())return complete(0);
            accepted();if(auto pending=advance(72))return pending;
        }
        for(;;){
            if(!have){
                if(available(false)>0)c=memory.load(GuestAddress{ptr(position_address(false))},l.character_bits());
                else return virt(6,{},70);
            }
            have=false;
            if(c==l.eof())return complete(1);
            if(op.skip && is_space(c)){if(auto pending=advance(73))return pending;continue;}
            op.skip=false;
            if(op.keep_delimiter && c==op.delimiter)return complete(0);
            if(sink.cursor.available(true)>0)sink.put(static_cast<unsigned>(c));
            else return callback(ptr(ptr(target)+l.slot(3)*l.p),{target,c},71);
            accepted();if(auto pending=advance(72))return pending;
        }
    }
    if(op.kind=="istream_get"){
        if(returned!=23){
            if(returned==22)op.input_character=value&l.int_mask();
            else if(available(false)>0)op.input_character=stream_io().peek();
            else return virt(6,{},22);
            if(op.input_character==l.eof()){setstate(3);return finish(op.output?op.object:l.eof());}
            if(available(false)>0)consume(false);
            else return virt(7,{},23);
        }
        memory.store(GuestAddress{op.object+l.count_offset()},l.stream_bits(),1);
        if(op.output)memory.store(GuestAddress{op.output},l.character_bits(),op.input_character);
        return finish(op.output?op.object:op.input_character);
    }
    if(op.kind=="putback"){
        if(returned==23){
            if((value&l.int_mask())==l.eof())setstate(op.putback_state|4U);
            return finish(op.object);
        }
        const auto target=resolve(op.input->dll,op.input->buffer_member).value;
        if(op.input->method==msvcp_istream_get::Method::Unget)return callback(target,{op.buffer},23);
        return callback(target,{op.buffer,op.output&(l.element==1?0xffU:0xffffU)},23);
    }
    if(op.kind=="peek"){
        const auto c=returned==21?value&l.int_mask():available(false)>0?memory.load(GuestAddress{ptr(position_address(false))},l.character_bits()):UINT64_MAX;
        if(c==UINT64_MAX)return virt(6,{},21);
        if(c==l.eof())setstate(1);return finish(c);
    }
    if(op.kind=="ignore"){
        const auto maximum=l.stream_bits()==32?std::uint64_t{INT32_MAX}:std::uint64_t{INT64_MAX};
        const auto count_at=GuestAddress{op.object+l.count_offset()};
        const auto accept=[&](std::uint64_t units,bool eof,bool delimiter){
            const auto extracted=units-unsigned(eof);
            // uflow 可重入同一串流。延續當下的 gcount，但獨立遞減本次呼叫的剩餘數。
            const auto previous=memory.load(count_at,l.stream_bits());
            memory.store(count_at,l.stream_bits(),std::min(previous+extracted,maximum));
            if(op.limit!=maximum)op.limit-=extracted;
            if(eof)setstate(1);
            return eof || delimiter;
        };
        if(returned==91){
            const auto units=value>>2;
            stream_io().cursor.advance(false,static_cast<int>(units),false);
            if(accept(units,value&2U,value&1U))return finish(op.object);
        }else if(returned==20){
            const auto c=value&l.int_mask();
            if(accept(1,c==l.eof(),c==op.delimiter))return finish(op.object);
        }
        const auto base=msvcp90_string::image_address(x86_);
        const auto& exports=runtime_.builtin_images.at(base).export_names;
        const auto scan=exports.find(l.element==1?"input_span_ignore_d":"input_span_ignore_w");
        while(op.limit){
            const auto span=available(false);
            if(span<=0)return virt(7,{},20);
            if(span>1 && scan!=exports.end()){
                const auto n=std::min<std::uint64_t>(static_cast<unsigned>(span),op.limit);
                return callback(base+scan->second,{ptr(position_address(false)),n,op.delimiter},91,false,0,true);
            }
            const auto c=stream_io().take();
            if(accept(1,c==l.eof(),c==op.delimiter))break;
        }
        return finish(op.object);
    }
    const auto complete_input=[&](bool eof)->std::optional<std::uint32_t>{
        if(eof)setstate(1);
        if(prefix){if(eof)setstate(2);return finish(eof?0:1);}
        if(line){if(op.limit)memory.store(GuestAddress{op.output+op.count*l.element},l.character_bits(),0);if(!op.count)setstate(2);return finish(op.object);}
        if(op.kind=="num_get"){
            // 與現行 MSVC 相同：iostate 先設為 goodbit／failbit（失敗時目標為 0 或極值），讀到結尾再加 eofbit；回傳指向第一個未用字元的迭代器。
            const auto result=op.number_field.conclude(eof);memory.store(GuestAddress{op.input_value},op.number_field.store_bits(),result.bits);
            memory.store(GuestAddress{op.time_state},32,(result.failed?2U:0U)|(eof?1U:0U));
            put(op.output,eof && !op.limit?0:op.buffer);memory.store(GuestAddress{op.output+l.p},16,0);return finish(op.output);
        }
        if(number){
            // sentry 在略過空白時就遇到 EOF：提取未開始，目標值不變。
            if(op.skip){setstate(2);return finish(op.object);}
            const auto result=op.number_field.conclude(eof);if(result.failed)setstate(2);
            memory.store(GuestAddress{op.output},op.number_field.store_bits(),result.bits);
            return finish(op.object);
        }
        throw HostCallFault("VC10 輸入狀態無效");
    };
    if(line && !op.limit){setstate(2);return finish(op.object);}
    if(line && returned==90 && value){
        stream_io().cursor.advance(false,static_cast<int>(value),false);
        op.count+=value;memory.store(GuestAddress{op.object+l.count_offset()},l.stream_bits(),op.count);
    }
    if(number && !op.number_ready){
        using Type=msvcp_detail::NumberType;
        const auto type=(op.kind=="num_get" || op.kind=="number_field")?op.numeric_value.type:msvcp_number_type(op.service.symbol);const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{op.ios+l.flags},32));
        const bool names=type==Type::Boolean && (flags&0x4000U);auto& punctuation=op.numeric_punctuation;const auto character_mask_value=l.element==1?255U:65535U;
        if(op.kind=="number_field"){
            if(!returned){
                if(type!=Type::Boolean && l.modern)return callback(resolve(msvcp_string_stream::lookup,op.number_dll).value,{op.ios,op.number_kind},88,false);
                return lookup_field_punct();
            }
            if(returned==88){
                constexpr auto atoms=msvcp_detail::NumberField::float_atoms;
                const auto count=atoms.size()+unsigned(l.version>=140);
                const auto narrow=op.scratch+64,wide=op.scratch+96;
                memory.write(GuestAddress{narrow},{reinterpret_cast<const std::uint8_t*>(atoms.data()),count});
                return callback(ptr(ptr(value)+(l.element==1?7:11)*l.p),{value,narrow,narrow+count,wide},89);
            }
            if(returned==89){
                for(unsigned i=0;i<msvcp_detail::NumberField::float_atoms.size();++i)
                    op.numeric_raw.push_back(static_cast<char16_t>(memory.load(GuestAddress{op.scratch+96+i*l.element},l.character_bits())));
                return lookup_field_punct();
            }
            if(returned==93){
                op.numeric_punct=value;
                if(op.numeric_punct)return names?punct(6,63):punct(5,65);
            }
            if(returned==65){
                const auto grouping=read_string(1);punctuation.grouping.assign(grouping.begin(),grouping.end());
                if(!grouping.empty())return punct(4,66);
                return punct(3,67);
            }
            if(returned==66){punctuation.thousands=static_cast<char16_t>(value&character_mask_value);return punct(3,67);}
            if(returned==67)punctuation.decimal=static_cast<char16_t>(value&character_mask_value);
        }
        if(returned==60){punctuation.decimal=static_cast<char16_t>(value&character_mask_value);return punct(4,61);}
        if(returned==61){punctuation.thousands=static_cast<char16_t>(value&character_mask_value);return punct(5,62);}
        if(returned==62){
            const auto group=read_string(1);punctuation.grouping.clear();for(const auto byte:group)punctuation.grouping.push_back(static_cast<char>(byte));
            if(names)return punct(6,63);
        }else if(returned==63){punctuation.false_name=read_string(l.element);return punct(7,64);}
        else if(returned==64)punctuation.true_name=read_string(l.element);
        else if(l.modern && op.kind!="number_field"){
            // 內建 numpunct 直接讀欄位；只有客體衍生的 facet 才需要虛擬回呼。
            const auto facet=stream_facet(l.element==1?5U:8U);const auto& facet_tables=m.tables14[l.element==1?0:1];const auto table=facet?ptr(facet):0;
            if(facet && table!=facet_tables.numpunct && table!=facet_tables.numpunct_byname){
                op.numeric_punct=facet;op.scratch=allocate_heap(memory,64);if(!op.scratch){setstate(4);return finish(op.object);}
                memory.fill(GuestAddress{op.scratch},0,64);return punct(3,60);
            }
            if(facet){
                punctuation.decimal=static_cast<char16_t>(memory.load(GuestAddress{facet+3*l.p},l.character_bits()));
                punctuation.thousands=static_cast<char16_t>(memory.load(GuestAddress{facet+3*l.p+l.element},l.character_bits()));
                if(const auto group=ptr(facet+2*l.p))punctuation.grouping=read_ansi(memory,group,256);
                const auto guest_name=[&](std::uint64_t at){std::u16string text;if(!at)return text;
                    for(std::size_t i=0;i<256;++i){const auto c=static_cast<char16_t>(memory.load(GuestAddress{at+i*l.element},l.character_bits()));if(!c)break;text.push_back(c);}return text;};
                if(names){punctuation.false_name=guest_name(ptr(facet+4*l.p));punctuation.true_name=guest_name(ptr(facet+5*l.p));}
            }
        }
        op.number_field.configure(type,flags,std::move(punctuation),l.p);
        if(op.kind=="number_field")op.number_field.set_float_profile(l.version,std::move(op.numeric_raw));
        op.number_ready=true;
        if(op.kind=="number_field")return parse_iterators(0);
    }
    if(op.kind=="num_get" && (!op.buffer || op.limit))return complete_input(true);
    if(prefix && !op.skip)return complete_input(false);
    if(returned==2 && (value&l.int_mask())==l.eof())return complete_input(!(line && op.keep_delimiter && op.count+1>=op.limit));
    bool have=returned==1;
    for(;;){
        std::uint64_t c=0;
        if(have){c=value&l.int_mask();have=false;}
        else if(available(false)>0)c=memory.load(GuestAddress{ptr(position_address(false))},l.character_bits());
        else return virt(6,{},1);
        if(line && op.keep_delimiter && op.count+1>=op.limit)return complete_input(false);
        if(c==l.eof())return complete_input(true);
        if(op.skip && is_space(c)){}
        else{
            op.skip=false;if(prefix)return complete_input(false);
            if(line){
                if(c==op.delimiter && op.keep_delimiter)return complete_input(false);
                if(c==op.delimiter){
                    memory.store(GuestAddress{op.object+l.count_offset()},l.stream_bits(),op.count+1);
                    if(available(false)>0){consume(false);if(op.limit)memory.store(GuestAddress{op.output+op.count*l.element},l.character_bits(),0);return finish(op.object);}
                    op.kind="getline_delimiter";return virt(7,{},3);
                }
                if(!op.limit || op.count+1>=op.limit){if(!op.keep_delimiter || !op.limit)setstate(2);return complete_input(false);}
                // 虛擬 underflow 可提供未存入 get area 的碼元，須逐字接受該回傳值。
                const auto span=available(false);
                if(span>1 && returned!=1){
                    const auto n=std::min<std::uint64_t>(static_cast<unsigned>(span),op.limit-1-op.count);
                    const auto image=msvcp90_string::image_address(x86_);
                    const auto fn=image+runtime_.builtin_images.at(image).export_names.at(l.element==1?"input_span_d":"input_span_w");
                    return callback(fn,{op.output+op.count*l.element,ptr(position_address(false)),n,op.delimiter},90,false);
                }
                memory.store(GuestAddress{op.output+op.count*l.element},l.character_bits(),c);++op.count;memory.store(GuestAddress{op.object+l.count_offset()},l.stream_bits(),op.count);
            }else if(number){
                if(!op.number_field.accept(static_cast<char16_t>(c)))return complete_input(false);
            }
        }
        if(available(false)>0)consume(false);else return virt(7,{},2);
    }
}
}
