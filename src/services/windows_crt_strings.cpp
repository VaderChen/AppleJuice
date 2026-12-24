#include "ansi_codepage.hpp"
#include "native_segments.hpp"
#include "crt_string_copy.hpp"
#include "windows_locale_data.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "crt_mbcs.hpp"
#include "crt_token_exports.hpp"
#include "crt_path_parts.h"
#include "crt_secure_string_contract.h"
#include "crt_text_integer_exports.hpp"
#include "windows_crt_character.hpp"
#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstdlib>

namespace x64arm {
// memcpy_s／memmove_s 與 STL char_traits::_Copy_s／_Move_s 共用：容量與筆數以元素計，回傳 errno（0 為成功）。
// memcpy 類失敗時清空整個目的緩衝區；memmove 類保留原內容。
std::uint32_t WindowsServices::secure_memory_copy(GuestMemory& memory,std::uint64_t destination,std::uint64_t capacity,std::uint64_t source,std::uint64_t count,unsigned unit,bool move){
    if(!count)return 0;
    if(!destination)return 22;
    const auto byte_size=[&](std::uint64_t units){
        if(units>(x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX)/unit)throw HostCallFault("CRT 複製的位元組數溢位");
        return static_cast<std::size_t>(units*unit);
    };
    if(!source || count>capacity){
        if(!move && capacity)memory.fill(GuestAddress{destination},0,byte_size(capacity));
        return !source?22:34;
    }
    move_crt_range(memory,destination,source,byte_size(count));
    return 0;
}
std::span<const WindowsServiceDescriptor> crt_string_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"ntdll.dll","RtlMultiByteToUnicodeN",5},{"ntdll.dll","RtlOemToUnicodeN",5},
        {"ntdll.dll","RtlUnicodeToMultiByteN",5},{"ntdll.dll","RtlUnicodeToOemN",5},
        {"ntdll.dll","RtlMultiByteToUnicodeSize",3},{"ntdll.dll","RtlUnicodeToMultiByteSize",3},
        {"ntdll.dll","RtlInitUnicodeString",2},{"ntdll.dll","RtlInitUnicodeStringEx",2},
        {"ntdll.dll","RtlInitAnsiString",2},{"ntdll.dll","RtlInitAnsiStringEx",2},{"ntdll.dll","RtlInitString",2},
        {"ntdll.dll","RtlCreateUnicodeString",2},{"ntdll.dll","RtlCreateUnicodeStringFromAsciiz",2},
        {"ntdll.dll","RtlUnicodeStringToAnsiString",3},{"ntdll.dll","RtlUnicodeStringToOemString",3},{"ndis.sys","NdisUnicodeStringToAnsiString",2},
        {"ntdll.dll","RtlFreeAnsiString",1},{"ntdll.dll","RtlFormatCurrentUserKeyPath",1},
#define CRT_INTEGER_TEXT(name, unit, input, bits, sign, wide) \
        {"crt",#name,3,(bits==64)},{"crt",#name "_s",4,(bits==64)},
#include "crt_integer_text_entries.inc"
#undef CRT_INTEGER_TEXT
        {"crt","mbstowcs",3},{"crt","wcstombs",3},
        {"crt","strpbrk",2},{"crt","wcspbrk",2},{"crt","wcsspn",2},{"crt","wcscspn",2},
        {"crt","mbsrtowcs",4},{"crt","wcsrtombs",4},
        {"crt","mbstowcs_s",5},{"crt","wcstombs_s",5},{"crt","mbsrtowcs_s",6},{"crt","wcsrtombs_s",6},
        {"crt","_mbstowcs_l",4},{"crt","_wcstombs_l",4},{"crt","_mbstowcs_s_l",6},{"crt","_wcstombs_s_l",6},
        {"crt","_strlwr",1},{"crt","_strupr",1},{"crt","_wcslwr",1},{"crt","_wcsupr",1},
        {"crt","_strlwr_s",2},{"crt","_strupr_s",2},{"crt","_wcslwr_s",2},{"crt","_wcsupr_s",2},
        {"crt","_strlwr_l",2},{"crt","_strupr_l",2},{"crt","_wcslwr_l",2},{"crt","_wcsupr_l",2},
        {"crt","_strlwr_s_l",3},{"crt","_strupr_s_l",3},{"crt","_wcslwr_s_l",3},{"crt","_wcsupr_s_l",3},
        {"crt","_strrev",1},{"crt","_wcsrev",1},{"crt","_wcsdup",1},{"crt","wcscpy",2},{"crt","wcsncpy",3},
        {"crt","strcpy_s",3},{"crt","strncpy_s",4},{"crt","strcat_s",3},{"crt","strncat_s",4},
        {"crt","wcscpy_s",3},{"crt","wcsncpy_s",4},{"crt","wcscat_s",3},{"crt","wcsncat_s",4},
        {"crt","memcpy_s",4},{"crt","memmove_s",4},{"crt","wmemcpy_s",4},{"crt","wmemmove_s",4},
        {"crt","_swab",3},{"crt","swab",3},
        {"crt","_makepath",5},{"crt","_wmakepath",5},{"crt","_makepath_s",6},{"crt","_wmakepath_s",6},
        {"crt","_splitpath",5},{"crt","_wsplitpath",5},{"crt","_splitpath_s",9},{"crt","_wsplitpath_s",9},
        {"crt","__isascii",1},
        {"crt","strtok",2},{"crt","strtok_s",3},{"crt","wcstok_s",3},{"crt","wcstok",3},{"crt","_wcstok",2},
        {"crt","sscanf",2},{"crt","sscanf_s",2},{"crt","swscanf",2},{"crt","swscanf_s",2},
        {"crt","vsscanf",3},{"crt","vsscanf_s",3},{"crt","vswscanf",3},{"crt","vswscanf_s",3},
        {"crt","_snscanf",3},{"crt","_snscanf_s",3},{"crt","_snwscanf",3},{"crt","_snwscanf_s",3},
        {"crt","__stdio_common_vsscanf",6,1},{"crt","__stdio_common_vswscanf",6,1},
        {"crt","fscanf",2},{"crt","fscanf_s",2},{"crt","vfscanf",3},{"crt","vfscanf_s",3},
        {"msvcr120.dll","vfwscanf",3,0,0,0,true},{"msvcr120.dll","vfwscanf_s",3,0,0,0,true},
        {"msvcr120.dll","vscanf",2,0,0,0,true},{"msvcr120.dll","vscanf_s",2,0,0,0,true},
        {"msvcr120.dll","vwscanf",2,0,0,0,true},{"msvcr120.dll","vwscanf_s",2,0,0,0,true},
        {"crt","__stdio_common_vfscanf",5,1},{"crt","__stdio_common_vfwscanf",5,1},
        {"crt","scanf",1},{"crt","scanf_s",1},{"crt","wscanf",1},{"crt","wscanf_s",1},{"crt","fwscanf",2},{"crt","fwscanf_s",2},
        {"crt","_scanf_l",2},{"crt","_scanf_s_l",2},{"crt","_wscanf_l",2},{"crt","_wscanf_s_l",2},
        {"crt","_fscanf_l",3},{"crt","_fscanf_s_l",3},{"crt","_fwscanf_l",3},{"crt","_fwscanf_s_l",3},
        {"crt","_sscanf_l",3},{"crt","_sscanf_s_l",3},{"crt","_swscanf_l",3},{"crt","_swscanf_s_l",3},
        {"crt","_snscanf_l",4},{"crt","_snscanf_s_l",4},{"crt","_snwscanf_l",4},{"crt","_snwscanf_s_l",4}
    };
    static const auto entries=[] {
        std::vector<WindowsServiceDescriptor> result(std::begin(table),std::end(table));
        for(const auto& owner:crt_token::providers){
            for(const auto& entry:crt_token::entries){
                if(crt_token::supports(owner.version,entry))
                    result.push_back({owner.module,entry.name,2U+crt_token::has_context(owner.version,entry)+entry.localized,0,0,0,true});
            }
        }
        for(const auto& op:crt_text_integer::operations)
            result.push_back({op.internal()?"internal-crt-integer":"crt",op.name,op.arguments,0,0,0,true});
        for(const auto name:crt_text_integer::debug_exports){
            const auto* op=crt_text_integer::operation(name=="atol"?"atoi":name=="_wtol"?"_wtoi":name);
            result.push_back({"msvcrtd.dll",name,op->arguments,0,0,0,true});
        }
        for(const std::string_view dll:{"crtdll.dll","msvcrt20.dll","msvcrt40.dll","msvcrtd.dll","msvcr70.dll","msvcr71.dll",
                                        "msvcrt.dll","msvcr80.dll","msvcr90.dll","msvcr100.dll","msvcr110.dll","msvcr120.dll"}){
            result.push_back({dll,"_cscanf",1,0,0,0,true});
            if(dll=="crtdll.dll" || dll=="msvcrt20.dll" || dll=="msvcrt40.dll" || dll=="msvcrtd.dll")continue;
            result.push_back({dll,"_cwscanf",1,0,0,0,true});
            if(dll=="msvcr70.dll" || dll=="msvcr71.dll")continue;
            for(const std::string_view name:{"_cscanf_s","_cwscanf_s","_cscanf_l","_cwscanf_l","_cscanf_s_l","_cwscanf_s_l"})
                result.push_back({dll,name,name.ends_with("_l")?2U:1U,0,0,0,true});
        }
        for(const auto name:{"__conio_common_vcscanf","__conio_common_vcwscanf"})
            result.push_back({"ucrtbase.dll",name,4,1,0,0,true});
        return result;
    }();
    return entries;
}
std::optional<std::uint32_t> WindowsServices::invoke_crt_string(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;
    if(const auto* op=crt_text_integer::operation(symbol)){
        const bool wide=(op->flags&CrtIntWide)!=0, decimal=(op->flags&CrtIntDecimal)!=0;
        const auto source=arg(0),end=decimal?0:arg(1);
        const int radix=decimal?10:std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(2)));
        if(end)memory.store(GuestAddress{end},x86_?32:64,source);
        if(x86_ && (op->flags&CrtInt64))state.reg(Gpr::Rdx)=0;
        const auto invalid_integer=[&]()->std::optional<std::uint32_t>{
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            if(const auto handler=current_invalid_parameter_handler()){
                start_callbacks(state,memory,{{handler,{0,0,0,0,0}}},Continuation::Return,0);
                return std::nullopt;
            }
            return 0xc0000417U;
        };
        if(!source && (op->flags&CrtIntNullZero)){arg.return_to(state,0);return std::nullopt;}
        if(!source || (radix && (radix<2 || radix>36))){
            if(!(op->flags&CrtIntPreValidation))return invalid_integer();
            (void)memory.load(GuestAddress{source},wide?16:8);
            arg.return_to(state,0);
            return std::nullopt;
        }
        auto locale=(op->flags&CrtIntLocale)?arg(op->arguments-1):0;
        if(!locale)locale=selected_crt_locale(threads_.current).address;
        const CrtLocaleCategory* category=nullptr;
        if(!wide && locale){
            const auto found=runtime_.crt_locales.find(locale);
            if(found==runtime_.crt_locales.end())return invalid_integer();
            category=&found->second.categories[2];
        }
        struct Input {GuestMemory& memory;std::uint64_t base;unsigned unit;const CrtLocaleCategory* category;};
        Input input{memory,source,wide?2U:1U,category};
        const auto read_unit=[](void* opaque,std::size_t index)->unsigned{
            const auto& in=*static_cast<Input*>(opaque);
            if(index>(UINT64_MAX-in.base)/in.unit)throw HostCallFault("CRT 整數字串位址溢位");
            return static_cast<unsigned>(in.memory.load(GuestAddress{in.base+index*in.unit},static_cast<std::uint8_t>(in.unit*8)));
        };
        const auto space=[](void* opaque,unsigned c)->int{
            const auto& in=*static_cast<Input*>(opaque);
            if(in.unit==2)return (windows_crt_unicode_mask(static_cast<char16_t>(c))&8)!=0;
            return in.category && in.category->codepage && (windows_crt_character_table(*in.category).masks[c+1]&8);
        };
        const auto result=crt_scan_integer(&input,read_unit,space,op->flags,static_cast<unsigned>(radix));
        if(result.range_error)memory.store(GuestAddress{runtime_.errno_cell},32,34);
        if(end)memory.store(GuestAddress{end},x86_?32:64,source+result.consumed*input.unit);
        if(x86_ && (op->flags&CrtInt64))state.reg(Gpr::Rdx)=static_cast<std::uint32_t>(result.value>>32);
        arg.return_to(state,result.value);
        return std::nullopt;
    }
    if(symbol.find("scanf")!=symbol.npos)return invoke_crt_scan(state,memory,service);
    if(symbol=="mbstowcs" || symbol=="wcstombs" || symbol=="mbsrtowcs" || symbol=="wcsrtombs"
       || symbol=="mbstowcs_s" || symbol=="wcstombs_s" || symbol=="mbsrtowcs_s" || symbol=="wcsrtombs_s"
       || symbol=="_mbstowcs_l" || symbol=="_wcstombs_l" || symbol=="_mbstowcs_s_l" || symbol=="_wcstombs_s_l")
        return invoke_locale(state,memory,service);
    const bool ndis_to_ansi=symbol=="NdisUnicodeStringToAnsiString";
    if((service.family=="ntdll.dll" && symbol.starts_with("Rtl")) || ndis_to_ansi){
        const bool raw=symbol=="RtlMultiByteToUnicodeN" || symbol=="RtlOemToUnicodeN" || symbol=="RtlUnicodeToMultiByteN" || symbol=="RtlUnicodeToOemN" || symbol=="RtlMultiByteToUnicodeSize" || symbol=="RtlUnicodeToMultiByteSize";
        if(raw){
            const bool sizing=symbol.ends_with("Size"),to_unicode=!symbol.starts_with("RtlUnicodeTo"),oem=symbol.find("Oem")!=std::string_view::npos;
            const auto source=arg(sizing?1:3);const auto length=static_cast<std::uint32_t>(arg(sizing?2:4));
            const auto count_pointer=arg(sizing?0:2),destination=sizing?0:arg(0);
            const auto capacity=sizing?0U:static_cast<std::uint32_t>(arg(1));
            const auto finish=[&](std::uint32_t status){arg.return_to(state,status);return std::optional<std::uint32_t>{};};
            if((sizing && !count_pointer) || (length && !source) || (!sizing && capacity && !destination) || (!to_unicode && (length&1U)))return finish(0xc000000dU);
            if(count_pointer)memory.check(GuestAddress{count_pointer},4,Access::Write);
            if(length>output_limit)return finish(0xc0000017U);
            // ANSI／OEM 碼頁見 rtl_to_unicode（預設程序 ANSI 碼頁，RtlResetRtlTranslations 後為其碼頁表）；精確長度保留內嵌 NUL，不自動附加終止字元。
            try {
                std::vector<std::uint8_t> data;
                if(to_unicode){
                    std::string bytes(length,'\0');memory.read(GuestAddress{source},std::span(reinterpret_cast<std::uint8_t*>(bytes.data()),bytes.size()));
                    auto value=rtl_to_unicode(memory,bytes,oem);data=utf16_bytes(value);data.resize(data.size()-2);
                }else {
                    const auto bytes=rtl_from_unicode(memory,read_utf16_counted(memory,GuestAddress{source},length/2),oem);data.assign(bytes.begin(),bytes.end());
                }
                std::size_t written=data.size();
                if(!sizing){
                    written=std::min<std::size_t>(written,capacity);
                    if(to_unicode){
                        written&=~std::size_t(1);
                        if(written && written<data.size()){
                            const auto last=static_cast<unsigned>(data[written-2])|(static_cast<unsigned>(data[written-1])<<8);
                            if(last>=0xd800 && last<=0xdbff)written-=2;
                        }
                    }else if(written<data.size())written=rtl_prefix(memory,std::string_view(reinterpret_cast<const char*>(data.data()),data.size()),written,oem);
                    if(written)memory.write(GuestAddress{destination},std::span(data).first(written));
                }
                if(count_pointer)memory.store(GuestAddress{count_pointer},32,written);
                return finish(0);
            }catch(const std::bad_alloc&){return finish(0xc0000017U);}
        }
        if(!symbol.starts_with("RtlInit")){
            const unsigned pointer_size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(pointer_size*8);
            const auto finish=[&](std::uint32_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
            const auto output=arg(0);if(!output)return finish(symbol.starts_with("RtlCreate")?0U:0xc000000dU);
            memory.check(GuestAddress{output},pointer_size*2U,Access::Write);
            const auto header=[&](std::uint16_t length,std::uint16_t capacity,std::uint64_t buffer){
                memory.store(GuestAddress{output},16,length);memory.store(GuestAddress{output+2},16,capacity);
                memory.store(GuestAddress{output+pointer_size},width,buffer);
            };
            if(symbol.starts_with("RtlFree")){
                const auto buffer=memory.load(GuestAddress{output+pointer_size},width);
                if(!free_heap(memory,buffer,state))throw HostCallFault("RtlFreeString 收到非 heap 配置起始位址");
                header(0,0,0);return finish(0);
            }
            const bool create=symbol.starts_with("RtlCreate"),format=symbol=="RtlFormatCurrentUserKeyPath";
            const bool oem=symbol=="RtlUnicodeStringToOemString";
            const bool unicode=!ndis_to_ansi && symbol!="RtlUnicodeStringToAnsiString" && !oem;
            const bool allocate=create || format || (!ndis_to_ansi && (arg(2)&255U));
            std::vector<std::uint8_t> data;
            try {
                std::u16string text;
                if(format){initialize_tokens();text=u"\\Registry\\User\\"+utf8_to_utf16(token_user_sid_string(effective_token_id()));}
                else if(create){
                    if(!arg(1))return finish(0);
                    text=symbol=="RtlCreateUnicodeString"?read_utf16(memory,GuestAddress{arg(1)},32766):rtl_to_unicode(memory,read_ansi(memory,arg(1),65534),false);
                }else {
                    if(!arg(1))return finish(0xc000000dU);
                    memory.check(GuestAddress{arg(1)},pointer_size*2U,Access::Read);
                    const auto length=memory.load(GuestAddress{arg(1)},16),capacity=memory.load(GuestAddress{arg(1)+2},16),buffer=memory.load(GuestAddress{arg(1)+pointer_size},width);
                    if(length>capacity || (length && !buffer) || (!unicode && (length&1U)))return finish(0xc000000dU);
                    if(unicode){std::string source(static_cast<std::size_t>(length),'\0');memory.read(GuestAddress{buffer},std::span(reinterpret_cast<std::uint8_t*>(source.data()),source.size()));text=rtl_to_unicode(memory,source,false);}
                    else text=read_utf16_counted(memory,GuestAddress{buffer},static_cast<std::size_t>(length/2));
                }
                // 使用 Rtl 的 ANSI／OEM 碼頁（預設程序 ANSI 碼頁）；計數字串保留內嵌 NUL。
                if(unicode)data=utf16_bytes(text);
                else {
                    const auto source=rtl_from_unicode(memory,text,oem);
                    data.assign(source.begin(),source.end());data.push_back(0);
                }
            }catch(const std::invalid_argument&){return finish(create?0U:0xc000000dU);}
             catch(const std::bad_alloc&){return finish(create?0U:0xc0000017U);}
            const unsigned terminator=unicode?2U:1U;
            if(data.size()>UINT16_MAX)return finish(create?0U:0xc000000dU);
            const auto length=static_cast<std::uint16_t>(data.size()-terminator);
            if(allocate){
                const auto buffer=allocate_heap(memory,data.size());if(!buffer)return finish(create?0U:0xc0000017U);
                try{memory.write(GuestAddress{buffer},data);header(length,static_cast<std::uint16_t>(data.size()),buffer);}
                catch(...){(void)free_heap(memory,buffer,state);throw;}
            }else {
                const auto capacity=memory.load(GuestAddress{output+2},16),buffer=memory.load(GuestAddress{output+pointer_size},width);
                if(capacity<data.size()){
                    if(unicode){memory.store(GuestAddress{output},16,length);return finish(0xc0000023U);}
                    if(!capacity){memory.store(GuestAddress{output},16,0);return finish(0x80000005U);}
                    if(!buffer)return finish(0xc000000dU);
                    const std::string_view encoded(reinterpret_cast<const char*>(data.data()),length);
                    const auto count=rtl_prefix(memory,encoded,static_cast<std::size_t>(capacity-1),oem);
                    memory.check(GuestAddress{buffer},count+1,Access::Write);memory.write(GuestAddress{buffer},std::span(data).first(count));memory.store(GuestAddress{buffer+count},8,0);
                    memory.store(GuestAddress{output},16,count);return finish(0x80000005U);
                }
                if(!buffer)return finish(0xc000000dU);
                memory.write(GuestAddress{buffer},data);memory.store(GuestAddress{output},16,length);
            }
            return finish(create?1U:0U);
        }
        const bool unicode=symbol.starts_with("RtlInitUnicode"),extended=symbol.ends_with("Ex");const unsigned unit=unicode?2U:1U,pointer_size=x86_?4U:8U;
        const std::uint32_t limit=unicode?0xfffcU:0xfffeU;std::uint32_t length=0;
        if(arg(1))while(memory.load(GuestAddress{arg(1)+length},static_cast<std::uint8_t>(unit*8))){
            if(length==limit){if(extended){arg.return_to(state,0xc000000dU);return std::nullopt;}break;}length+=unit;
        }
        memory.check(GuestAddress{arg(0)},pointer_size*2U,Access::Write);
        memory.store(GuestAddress{arg(0)},16,length);memory.store(GuestAddress{arg(0)+2},16,arg(1)?length+unit:0);
        memory.store(GuestAddress{arg(0)+pointer_size},static_cast<std::uint8_t>(pointer_size*8),arg(1));
        arg.return_to(state,0);return std::nullopt;
    }
    const bool wide=symbol.starts_with("wcs") || symbol.starts_with("_wcs") || symbol.find("tow")!=symbol.npos || symbol.starts_with("wmem") || symbol.starts_with("_wmakepath") || symbol.starts_with("_wsplitpath");
    const unsigned unit=wide?2U:1U;const auto width=static_cast<std::uint8_t>(unit*8);
    constexpr std::uint64_t maximum=1048576;std::uint64_t result=0;
    const auto address=[&](std::uint64_t base,std::uint64_t offset){
        if(offset>(UINT64_MAX-base)/unit)throw HostCallFault("CRT 字串位址溢位");
        return GuestAddress{base+offset*unit};
    };
    const auto text=[&](std::uint64_t pointer){
        if(wide)return read_utf16(memory,GuestAddress{pointer},maximum-1);
        const auto bytes=read_ansi(memory,pointer,maximum-1);std::u16string value;
        for(const auto c:bytes)value.push_back(static_cast<unsigned char>(c));return value;
    };
    const auto bytes=[&](std::u16string_view value,bool nul=true){
        std::vector<std::uint8_t> data;data.reserve((value.size()+(nul?1U:0U))*unit);
        for(auto c:value){data.push_back(static_cast<std::uint8_t>(c));if(wide)data.push_back(static_cast<std::uint8_t>(c>>8));}
        if(nul)data.resize(data.size()+unit);return data;
    };
    const auto invalid=[&](std::uint32_t error,std::optional<std::uint64_t> returned={},
                           std::uint64_t clear_buffer=0)->std::optional<std::uint32_t>{
        // 本地服務不能啟動客體回呼。先交回完整流程，再變更緩衝區和 errno，
        // 否則重試會把已清空的輸入當成有效空字串。
        if(local_plain_service_)throw LocalServiceRefused{};
        if(clear_buffer)memory.store(GuestAddress{clear_buffer},width,0);
        memory.store(GuestAddress{runtime_.errno_cell},32,error);
        if(current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,returned.value_or(error));return std::nullopt;}
        return 0xc0000417U;
    };
    if(symbol=="_swab" || symbol=="swab"){
        const auto requested=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(2)));
        if(!arg(0) || !arg(1) || requested<0)return invalid(22,0);
        // CRT 的 n 是有號 int；奇數尾端既不讀取也不寫入。
        const auto count=static_cast<std::size_t>(requested)&~std::size_t(1);
        if(count>memory.limit())throw HostCallFault("CRT 位元組交換超過上限");
        if(count){
            memory.check(GuestAddress{arg(0)},count,Access::Read);
            memory.check(GuestAddress{arg(1)},count,Access::Write);
            std::array<std::uint8_t,4096> buffer{};
            for(std::size_t offset=0;offset<count;){
                const auto size=std::min(buffer.size(),count-offset);
                auto block=std::span(buffer).first(size);
                memory.read(GuestAddress{arg(0)+offset},block);
                for(std::size_t i=0;i<size;i+=2)std::swap(block[i],block[i+1]);
                memory.write(GuestAddress{arg(1)+offset},block);offset+=size;
            }
        }
    }else if(symbol=="memcpy_s" || symbol=="memmove_s" || symbol=="wmemcpy_s" || symbol=="wmemmove_s"){
        if(const auto error=secure_memory_copy(memory,arg(0),arg(1),arg(2),arg(3),unit,symbol.find("move")!=symbol.npos))return invalid(error);
    }else if(symbol=="__isascii")result=static_cast<std::uint32_t>(arg(0))<128;
    else if(symbol.find("makepath")!=symbol.npos || symbol.find("splitpath")!=symbol.npos){
        const bool secure=symbol.ends_with("_s"),making=symbol.find("makepath")!=symbol.npos;
        std::array<std::uint8_t,256> types{};
        CrtPathAccess access{&memory,
            [](void* context,CrtPathSize at,unsigned size){return static_cast<unsigned>(static_cast<GuestMemory*>(context)->load(GuestAddress{at},static_cast<std::uint8_t>(size*8)));},
            [](void* context,CrtPathSize at,unsigned size,unsigned ch){static_cast<GuestMemory*>(context)->store(GuestAddress{at},static_cast<std::uint8_t>(size*8),ch);},
            nullptr,unit};
        if(!wide){
            const auto mbc=crt_mbc_address(memory,current_crt_locale(state,memory),x86_);
            if(memory.load(GuestAddress{mbc+8},32)){memory.read(GuestAddress{mbc+CRT_MBC_TYPES_OFFSET+1},types);access.types=types.data();}
        }
        int status;
        if(making){
            const unsigned first=secure?2:1;
            const CrtPathSize inputs[]{arg(first),arg(first+1),arg(first+2),arg(first+3)};
            status=crt_path_make(&access,{arg(0),secure?arg(1):UINTPTR_MAX},inputs);
        }else{
            CrtPathBuffer outputs[4];
            for(unsigned i=0;i<4;++i){
                const auto dest=arg(1+i*(secure?2:1));
                outputs[i]={dest,secure?arg(2+i*2):(dest?UINTPTR_MAX:0)};
            }
            status=crt_path_split(&access,arg(0),outputs);
        }
        const auto code=static_cast<std::uint32_t>(status);
        if(code==22 || (making && code==34))return invalid(code,secure?code:0);
        if(code)memory.store(GuestAddress{runtime_.errno_cell},32,code);
        result=secure?code:0;
    }else if(symbol.starts_with('_') && (symbol.find("toa")!=symbol.npos || symbol.find("tow")!=symbol.npos)){
        const bool secure=symbol.ends_with("_s"),large=symbol.find("64")!=symbol.npos,signed_value=!symbol.starts_with("_u");
        const auto buffer=arg(1);
        const auto capacity=secure?arg(2):65;const auto radix=static_cast<std::uint32_t>(arg(secure?3U:2U));
        if(!buffer || !capacity)return invalid(22,secure?22:0);
        memory.store(GuestAddress{buffer},width,0);
        if(radix<2 || radix>36)return invalid(22,secure?22:0);
        const auto mask=large?UINT64_MAX:UINT32_MAX;auto magnitude=arg(0)&mask;
        const bool negative=signed_value && radix==10 && (magnitude&(UINT64_C(1)<<(large?63:31)));
        if(negative)magnitude=(UINT64_C(0)-magnitude)&mask;
        std::u16string value;constexpr std::u16string_view digits=u"0123456789abcdefghijklmnopqrstuvwxyz";
        do {value.push_back(digits[static_cast<std::size_t>(magnitude%radix)]);magnitude/=radix;}while(magnitude);
        if(negative)value.push_back(u'-');std::reverse(value.begin(),value.end());
        if(value.size()>=capacity)return invalid(22,secure?22:0);
        memory.write(GuestAddress{buffer},bytes(value));result=secure?0:buffer;
    }else if(symbol=="wcsspn" || symbol=="wcscspn"){
        // 與 strspn／strcspn 相同：回傳開頭連續（不）屬於集合的字元數。
        const auto source=text(arg(0)),set=text(arg(1));
        const auto at=symbol=="wcsspn"?source.find_first_not_of(set):source.find_first_of(set);
        result=at==source.npos?source.size():at;
    }else if(symbol=="strpbrk" || symbol=="wcspbrk"){
        const auto source=text(arg(0)),accept=text(arg(1));const auto at=source.find_first_of(accept);
        if(at!=source.npos)result=address(arg(0),at).value;
    }else if(symbol=="_wcsdup"){
        result=crt_duplicate_string(memory,arg(0),true);
    }else if(symbol=="_strrev" || symbol=="_wcsrev"){
        if(!arg(0))return invalid(22);
        auto value=text(arg(0));
        std::reverse(value.begin(),value.end());
        memory.write(GuestAddress{arg(0)},bytes(value));
        result=arg(0);
    }else if(symbol.starts_with("_strlwr") || symbol.starts_with("_strupr") ||
             symbol.starts_with("_wcslwr") || symbol.starts_with("_wcsupr")){
        const bool secure=symbol.find("_s",1)!=symbol.npos;
        const auto buffer=arg(0),capacity=secure?arg(1):UINT64_MAX;
        if(!buffer || !capacity)return invalid(22,secure?22:buffer);

        const auto locale=symbol.ends_with("_l")?arg(secure?2:1):0;
        const auto explicit_locale=runtime_.crt_locales.find(locale);
        if(locale && explicit_locale==runtime_.crt_locales.end())return invalid(22,secure?22:buffer);
        const auto& category=(locale?explicit_locale->second:current_crt_locale(state,memory)).categories[2];

        std::u16string value;
        for(std::uint64_t i=0;i<capacity;++i){
            const auto c=memory.load(address(buffer,i),width);
            if(!c)break;
            value.push_back(static_cast<char16_t>(c));
        }
        if(value.size()==capacity)return invalid(22,{},buffer);

        const bool upper=symbol.find("upr")!=symbol.npos;
        std::vector<std::uint8_t> output;
        if(wide || !category.codepage){
            output=bytes(windows_crt_map_string(std::move(value),category,upper));
        }else{
            // 先按 LC_CTYPE 的碼頁解碼整串，以保留多位元組字元與前後文。
            const std::string source(value.begin(),value.end());
            auto decoded=windows_nls_decode(source,category.codepage,true);
            if(decoded){
                const auto mapped=windows_crt_map_string(std::move(*decoded),category,upper);
                if(auto encoded=windows_nls_encode(mapped,category.codepage,false,"?")){
                    output=std::move(encoded->bytes);
                    output.push_back(0);
                }
            }
            if(output.empty()){
                memory.store(GuestAddress{runtime_.errno_cell},32,42);
                arg.return_to(state,secure?42:buffer);
                return std::nullopt;
            }
        }
        if(output.size()/unit>capacity)return invalid(34,{},buffer);
        if(!category.codepage){
            // C locale 與 Windows 相同只改寫有變動的字元：已是目標大小寫的唯讀字串（字串常數）不故障。結尾 NUL 原本就在，不重寫。
            for(std::size_t i=0;i+1<output.size()/unit;++i){
                std::uint64_t mapped=output[i*unit];if(unit==2)mapped|=std::uint64_t{output[i*unit+1]}<<8;
                if(memory.load(address(buffer,i),width)!=mapped)memory.store(address(buffer,i),width,mapped);
            }
        }else memory.write(GuestAddress{buffer},output);
        result=secure?0:buffer;
    }else if(symbol=="wcscpy" || symbol=="wcsncpy"){
        const bool bounded=symbol=="wcsncpy";
        if(detail::copy_crt_string(memory,arg(0),arg(1),true,bounded,bounded?arg(2):0,state.reg(Gpr::Rsp),x86_?4:8)){
            arg.return_to(state,arg(0));return std::nullopt;
        }
        if(symbol=="wcscpy")memory.write(GuestAddress{arg(0)},bytes(text(arg(1))));
        else {
            const auto count=arg(2);if(count>maximum)throw HostCallFault("CRT 複製長度超過上限");
            std::u16string value(static_cast<std::size_t>(count),0);
            for(std::uint64_t i=0;i<count;++i){const auto c=memory.load(address(arg(1),i),width);if(!c)break;value[static_cast<std::size_t>(i)]=static_cast<char16_t>(c);}
            memory.write(GuestAddress{arg(0)},bytes(value,false));
        }result=arg(0);
    }else if(const auto* token=crt_token::entry(symbol=="_wcstok"?"wcstok":symbol)){
        const auto* profile=crt_token::provider(service.family);
        const auto& owner=profile?*profile:crt_token::providers[0];
        const auto pointer_bytes=x86_?4U:8U;
        const auto pointer_bits=static_cast<std::uint8_t>(8*pointer_bytes);
        const bool contextual=symbol!="_wcstok" && crt_token::has_context(owner.version,*token);
        const auto external=contextual?arg(2):0;
        const auto teb=threads_.items.at(threads_.current).teb;
        const auto cursor_cell=external?external:teb+crt_token_offset(pointer_bytes,owner.slot,token->kind);
        const auto source=arg(0),delimiters=arg(1);
        const auto invalid_token=[&]()->std::optional<std::uint32_t>{
            if(current_invalid_parameter_handler())return invalid(22,0);
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            report_crt_fast_fail(state,memory,symbol);
            return 0xc0000409U;
        };
        if(!delimiters || (token->secure && !external))return invalid_token();
        if(external)memory.check(GuestAddress{external},pointer_bytes,Access::Write);
        const auto cursor=source?source:memory.load(GuestAddress{cursor_cell},pointer_bits);
        if(!cursor){
            if(token->secure || token->kind!=CrtTokenByte)return invalid_token();
            arg.return_to(state,0);return std::nullopt;
        }
        std::array<std::uint8_t,256> classes{};
        const unsigned char* lead=nullptr;
        if(token->kind==CrtTokenMbc){
            const auto locale=token->localized?arg(contextual?3:2):0;
            const auto at=locale?locale+pointer_bytes:teb+(x86_?CRT_MBC_TEB32_VIEW:CRT_MBC_TEB64_VIEW);
            const auto mbc=memory.load(GuestAddress{at},pointer_bits);
            if(memory.load(GuestAddress{mbc+8},32)){
                memory.read(GuestAddress{mbc+CRT_MBC_TYPES_OFFSET+1},classes);
                lead=classes.data();
            }
        }
        const CrtTokenAccess access{
            &memory,[](void* mem,CrtTokenAddress at,unsigned size){
                return static_cast<unsigned>(static_cast<GuestMemory*>(mem)->load(GuestAddress{at},static_cast<std::uint8_t>(8*size)));
            },[](void* mem,CrtTokenAddress at,unsigned size,unsigned val){
                static_cast<GuestMemory*>(mem)->store(GuestAddress{at},static_cast<std::uint8_t>(8*size),val);
            },token->kind==CrtTokenWide?2U:1U,lead
        };
        const auto split=crt_token_scan(&access,cursor,delimiters);
        memory.store(GuestAddress{cursor_cell},pointer_bits,split.next);
        result=split.token;
    }else {
        // 安全複製／串接以字元數計算容量；_TRUNCATE 保留 NUL 並回傳 STRUNCATE。
        const bool append=symbol.find("cat")!=symbol.npos,bounded=symbol.find("ncpy")!=symbol.npos || symbol.find("ncat")!=symbol.npos;
        const auto capacity=arg(1),count=bounded?arg(3):0;
        if(bounded && !count && !arg(0) && !capacity){arg.return_to(state,0);return std::nullopt;}
        if(!arg(0) || !capacity || capacity>x64arm_crt_secure_rsize_max(x86_?4U:8U))return invalid(22);
        memory.check(GuestAddress{arg(0)},unit,Access::Write);
        const auto fail=[&](std::uint32_t error){memory.store(GuestAddress{arg(0)},width,0);return invalid(error);};
        if(!arg(2) && (!bounded || count))return fail(22);
        std::u16string value;
        if(append){for(std::uint64_t i=0;i<capacity;++i){const auto c=memory.load(address(arg(0),i),width);if(!c)break;value.push_back(static_cast<char16_t>(c));}
            if(value.size()==capacity)return fail(22);
        }
        const auto room=capacity-value.size()-1;const bool truncate=bounded && count==(x86_?UINT32_MAX:UINT64_MAX);
        const auto limit=x64arm_crt_secure_scan_limit(capacity,value.size(),count,x86_?UINT32_MAX:UINT64_MAX,bounded);
        for(std::uint64_t i=0;i<limit;++i){const auto c=memory.load(address(arg(2),i),width);if(!c)break;
            if(i==room){if(truncate){result=80;break;}return fail(34);}
            value.push_back(static_cast<char16_t>(c));
        }
        memory.write(GuestAddress{arg(0)},bytes(value));
    }
    arg.return_to(state,result);return std::nullopt;
}
}
