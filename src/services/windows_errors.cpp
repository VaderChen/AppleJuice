#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "crt_os_error.hpp"
#include "crt_lowio_abi.hpp"
#include "crt_bounded_length.hpp"
#include "crt_error_text.h"
#include "message_table_entry.hpp"
#include "resource_language.hpp"
#include "x64arm/windows_error_support.hpp"
#include <algorithm>
#include "message_insert.hpp"

namespace x64arm {
std::span<const WindowsServiceDescriptor> error_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        {"kernel32.dll","FormatMessageA",7},{"kernel32.dll","FormatMessageW",7},
        {"ntdll.dll","RtlFormatMessage",9,0,0,0x9e},{"ntdll.dll","RtlFormatMessageEx",10,0,0,0x29e},
        {"ntdll.dll","RtlNtStatusToDosError",1},
        {"crt","__doserrno",0},{"crt","_get_errno",1},{"crt","_set_errno",1},
        {"crt","_get_doserrno",1},{"crt","_set_doserrno",1},
        {"msvcr80.dll","_dosmaperr",1,0,0,0,true},{"msvcr90.dll","_dosmaperr",1,0,0,0,true},
        {"msvcr100.dll","_dosmaperr",1,0,0,0,true},{"msvcr110.dll","_dosmaperr",1,0,0,0,true},
        {"msvcr120.dll","_dosmaperr",1,0,0,0,true},{"msvcr120_app.dll","_dosmaperr",1,0,0,0,true},
        {"msvcrtd.dll","strerror",1,0,0,0,true},{"msvcrtd.dll","_strerror",1,0,0,0,true},
        {"crt","_strerror",1},{"crt","__wcserror",1},{"crt","strerror",1},{"crt","_wcserror",1},{"crt","perror",1},{"crt","_wperror",1},
        {"msvcr80.dll","_strerror_s",3,0,0,0,true},{"msvcr90.dll","_strerror_s",3,0,0,0,true},
        {"msvcr100.dll","_strerror_s",3,0,0,0,true},{"msvcr110.dll","_strerror_s",3,0,0,0,true},
        {"msvcr120.dll","_strerror_s",3,0,0,0,true},{"ucrtbase.dll","_strerror_s",3,0,0,0,true},
        {"crt","__wcserror_s",3},
        {"crt","strerror_s",3},{"crt","_wcserror_s",3},{"crt","__sys_nerr",0},{"crt","__sys_errlist",0}
    };return table;
}
namespace {
#include "windows_generic_error_data.inc"
constexpr std::uint32_t crt_error_count=43;
std::string_view crt_message(std::uint32_t code) {return crt_errno_message(code);}
CrtErrorWriter error_writer(GuestMemory& memory) {
    return {
        &memory,
        [](void* raw,CrtErrorAddress address,CrtErrorAddress limit,unsigned unit) -> CrtErrorAddress {
            return crt_bounded_length(*static_cast<GuestMemory*>(raw),address,limit,unit);
        },
        [](void* raw,CrtErrorAddress dest,CrtErrorAddress src,CrtErrorAddress length) {
            static_cast<GuestMemory*>(raw)->move(GuestAddress{dest},GuestAddress{src},length);
        },
        [](void* raw,CrtErrorAddress address,unsigned unit,const char* text,CrtErrorAddress length) {
            std::vector<std::uint8_t> bytes((length+1)*unit,0);
            for(std::size_t i=0;i<length;++i)bytes[i*unit]=static_cast<std::uint8_t>(text[i]);
            static_cast<GuestMemory*>(raw)->write(GuestAddress{address},bytes);
        }
    };
}
std::string_view system_message(std::uint32_t code) {
    switch (code) {
    case 0:return "The operation completed successfully.";
    case 2:return "The system cannot find the file specified.";
    case 3:return "The system cannot find the path specified.";
    case 4:return "The system cannot open the file.";
    case 5:return "Access is denied.";
    case 6:return "The handle is invalid.";
    case 8:return "Not enough memory resources are available to process this command.";
    case 18:return "There are no more files.";
    case 32:return "The process cannot access the file because it is being used by another process.";
    case 38:return "Reached the end of the file.";
    case 50:return "The request is not supported.";
    case 80:return "The file exists.";
    case 87:return "The parameter is incorrect.";
    case 109:return "The pipe has been ended.";
    case 112:return "There is not enough space on the disk.";
    case 120:return "This function is not supported on this system.";
    case 122:return "The data area passed to a system call is too small.";
    case 123:return "The filename, directory name, or volume label syntax is incorrect.";
    case 126:return "The specified module could not be found.";
    case 127:return "The specified procedure could not be found.";
    case 131:return "An attempt was made to move the file pointer before the beginning of the file.";
    case 183:return "Cannot create a file when that file already exists.";
    case 203:return "The system could not find the environment option that was entered.";
    case 206:return "The filename or extension is too long.";
    case 234:return "More data is available.";
    case 258:return "The wait operation timed out.";
    case 259:return "No more data is available.";
    case 267:return "The directory name is invalid.";
    case 995:return "The I/O operation has been aborted because of either a thread exit or an application request.";
    case 996:return "Overlapped I/O event is not in a signaled state.";
    case 997:return "Overlapped I/O operation is in progress.";
    case 1117:return "The request could not be performed because of an I/O device error.";
    case 10004:return "Socket operation interrupted.";
    case 10013:return "Socket access denied.";
    case 10014:return "Invalid socket buffer or address.";
    case 10022:return "Invalid socket parameter.";
    case 10035:return "Socket operation would block.";
    case 10038:return "Invalid socket handle.";
    case 10047:return "Unsupported address family.";
    case 10048:return "Network address is already in use.";
    case 10049:return "Requested network address is unavailable.";
    case 10050:return "Network is down.";
    case 10051:return "Network is unreachable.";
    case 10053:return "Connection was aborted.";
    case 10054:return "Connection was reset by the peer.";
    case 10055:return "Insufficient socket buffer space.";
    case 10057:return "Socket is not connected.";
    case 10060:return "Connection timed out.";
    case 10061:return "Connection refused.";
    case 10065:return "Remote host is unreachable.";
    case 10093:return "Winsock has not been initialized.";
    case 10109:return "Requested network service was not found.";
    case 11001:return "Host name was not found.";
    case 11002:return "Temporary DNS lookup failure.";
    case 11003:return "DNS lookup failed.";
    case 11004:return "No address records are available for this host.";
    default:return {};
    }
}
void format_message(GuestMemory& memory,std::u16string_view text,std::uint64_t arguments,bool array,bool wide,bool ignore,
                    std::uint32_t line_width,std::size_t capacity,bool native,std::u16string& result) {
    const unsigned unit=memory.execution_mode()==ExecutionMode::X86?4U:8U;
    const auto bits=static_cast<std::uint8_t>(unit*8);
    std::vector<std::uint64_t> fetched;
    std::uint64_t cursor=0;
    std::size_t array_end=0;
    const auto take=[&](std::size_t index,unsigned width){
        // Win32 x86 的插入編號以 DWORD 為單位；同一編號可重新解讀成 I64。
        const bool split=!native && width>unit;
        const unsigned step=split?unit:width;
        while(fetched.size()<index+(split?1U:0U)){
            if(fetched.empty() && !cursor)cursor=memory.load(GuestAddress{arguments},bits);
            fetched.push_back(memory.load(GuestAddress{cursor},static_cast<std::uint8_t>(step*8)));
            cursor+=step;
            if(native)memory.store(GuestAddress{arguments},bits,cursor);
        }
        return split?fetched[index-1]|(fetched[index]<<32):fetched[index-1];
    };
    std::size_t line=0,space=text.npos;
    for(std::size_t i=0;i<text.size();++i){
        const auto start=result.size();
        const auto ch=text[i];
        if(ch=='\r' || ch=='\n'){
            if(ch=='\r' && i+1<text.size() && text[i+1]=='\n')++i;
            if(line_width){space=start;result+=u' ';}
            else{result+=u"\r\n";line=result.size();space=text.npos;}
        }else if(ch!='%'){
            if(ch==' ' || (ch=='\t' && start && space==start-1))space=start;
            result+=ch;
        }else{
            if(i+1==text.size())throw std::invalid_argument("不完整的訊息逸出字元");
            const auto c=text[++i];
            if(c=='0')break;
            if(c>='1' && c<='9' && !ignore){
                unsigned index=static_cast<unsigned>(c-'0');
                if (i+1<text.size() && text[i+1]>='0' && text[i+1]<='9') index=index*10+static_cast<unsigned>(text[++i]-'0');
                std::u16string pattern=u"s";
                if (i+1<text.size() && text[i+1]=='!') {
                    const auto end=text.find(u'!',i+2);if (end==text.npos) throw std::invalid_argument("不完整訊息插入格式");
                    pattern=text.substr(i+2,end-i-2);i=end;
                }
                if (!arguments) throw std::invalid_argument("缺少訊息插入參數");
                if(pattern.empty() || pattern.size()>30 ||
                   std::u16string_view(u"cCsSdiouxXp").find(pattern.back())==pattern.npos)
                    throw std::invalid_argument("訊息插入格式無效");
                const auto modifier=pattern.find_first_not_of(u"-+ #0*.123456789");
                const auto length=std::u16string_view(pattern).substr(modifier,pattern.size()-modifier-1);
                if(!length.empty() && length!=u"h" && length!=u"hh" && length!=u"l" && length!=u"ll" &&
                   length!=u"I64" && length!=u"I32" && length!=u"I" && length!=u"w" && length!=u"z" && length!=u"t")
                    throw std::invalid_argument("訊息插入長度修飾子無效");
                const auto stars=static_cast<unsigned>(std::count(pattern.begin(),pattern.end(),u'*'));
                if(stars>2)throw std::invalid_argument("訊息插入最多兩個動態欄位");
                const bool long64=length==u"I64" || length==u"ll";
                const unsigned value_width=long64?8U:unit;
                std::array<std::uint64_t,4> values{};
                if(array){
                    if(long64 && !native)throw std::invalid_argument("I64 訊息插入需要 va_list");
                    const auto element=[&](std::size_t slot){return memory.load(GuestAddress{arguments+slot*unit},bits);};
                    values[0]=element(index-1);
                    array_end=std::max(array_end,static_cast<std::size_t>(index));
                    // 32 位元原生 ABI 將第一個 I64 陣列項目零延伸，即使它代表欄寬。
                    unsigned at=1+(native && long64 && unit==4?1U:0U);
                    for(unsigned n=0;n<stars;++n)values[at++]=element(array_end++);
                    if(long64 && unit==4)values[stars]|=values[stars+1]<<32;
                }else{
                    if(index>1 && fetched.size()<index-1)(void)take(index-1,native?value_width:unit);
                    std::size_t slot=index;
                    for(unsigned n=0;n<stars;++n){
                        values[n]=take(slot,unit);
                        slot=fetched.size()+1;
                    }
                    // 使用星號的 va_list 會以實際值覆蓋最後一個欄寬或精度的邏輯位置。
                    if(stars){fetched.pop_back();slot=fetched.size()+1;}
                    values[stars]=take(slot,value_width);
                }
                result+=render_message_insert(memory,pattern,wide,std::span(values).first(stars+1));
            }else if(c=='n' || (c=='t' && line_width)){
                result+=u"\r\n";line=result.size();space=text.npos;
            }else if(c=='r'){result+=u'\r';line=result.size();space=text.npos;}
            else if(c=='t')result+=u'\t';
            else{
                if(ignore && (native || c!='%'))result+=u'%';
                result+=c;
            }
        }
        if(result.size()>capacity){
            result.resize(start);
            throw std::length_error("訊息超出緩衝區");
        }
        if(line_width && result.size()-line>=line_width){
            const auto next=space==text.npos?result.size():space+1;
            auto split=space==text.npos?next:space;
            while(space!=text.npos && split>line && (result[split-1]==' ' || result[split-1]=='\t'))--split;
            if(result.size()-(next-split)+2>capacity)throw std::length_error("訊息折行超出緩衝區");
            result.replace(split,next-split,u"\r\n");
            line=split+2;space=text.npos;
        }
    }
    if(result.size()>=capacity)throw std::length_error("訊息缺少結尾空間");
}
}
std::string_view windows_crt_error_message(std::uint32_t code){return crt_message(code);}
std::optional<std::uint32_t> windows_generic_error_condition(std::uint32_t code) noexcept{
    const auto entry=std::lower_bound(std::begin(windows_error_conditions),std::end(windows_error_conditions),code,
        [](const auto& value,std::uint32_t code){return value.system<code;});
    if(entry==std::end(windows_error_conditions) || entry->system!=code)return std::nullopt;
    return entry->generic;
}
std::string_view windows_generic_error_message(std::uint32_t code) noexcept{
    const auto entry=std::lower_bound(std::begin(windows_generic_messages),std::end(windows_generic_messages),code,
        [](const auto& value,std::uint32_t code){return value.code<code;});
    return entry==std::end(windows_generic_messages) || entry->code!=code?"unknown error":entry->message;
}
std::u16string windows_error_message(std::uint32_t code){
    // 共用 WinSDK winerror.h 的 HRESULT MessageText；不以客體的自訂訊息覆寫系統描述。
    std::string_view message;
    switch(code){
    case 0x80004001U:message="Not implemented";break;
    case 0x80004002U:message="No such interface supported";break;
    case 0x80004003U:message="Invalid pointer";break;
    case 0x80004004U:message="Operation aborted";break;
    case 0x80004005U:message="Unspecified error";break;
    case 0x80070005U:message="General access denied error";break;
    case 0x8007000eU:message="Ran out of memory";break;
    case 0x80070057U:message="One or more arguments are invalid";break;
    case 0x8000000bU:message="The operation attempted to access data outside the valid range";break;
    case 0x8000000cU:message="A concurrent or interleaved operation changed the state of the object, invalidating this operation.";break;
    case 0x80000013U:message="The object has been closed.";break;
    default:message=system_message((code&0xffff0000U)==0x80070000U?code&0xffffU:code);break;
    }
    return message.empty()?std::u16string{}:utf8_to_utf16(message)+u"\r\n";
}
void WindowsServices::initialize_crt_error_data(GuestMemory& memory){
    if(runtime_.crt_errlist)return;
    const unsigned unit=x86_?4U:8U;
    const auto pointers=(crt_error_count+1U)*unit;
    std::vector<std::uint8_t> contents(pointers+sizeof(std::uint32_t));
    std::array<std::size_t,crt_error_count+1U> offsets{};
    for(std::size_t code=0;code<offsets.size();++code){
        offsets[code]=contents.size();
        const auto text=crt_message(static_cast<std::uint32_t>(code));
        contents.insert(contents.end(),text.begin(),text.end());
        contents.push_back(0);
    }
    const auto base=runtime_allocate(memory,{},contents.size());
    for(std::size_t code=0;code<offsets.size();++code){
        const auto address=base+offsets[code];
        for(unsigned byte=0;byte<unit;++byte)
            contents[code*unit+byte]=static_cast<std::uint8_t>(address>>(byte*8));
    }
    for(unsigned byte=0;byte<sizeof(std::uint32_t);++byte)
        contents[pointers+byte]=static_cast<std::uint8_t>(crt_error_count>>(byte*8));
    memory.write(GuestAddress{base},contents);
    runtime_.crt_nerr_cell=base+pointers;
    runtime_.crt_errlist=base;
}
std::optional<std::uint32_t> WindowsServices::invoke_error(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const WindowsCall arg(state,memory,service);std::uint64_t result=0;
    if(service.symbol=="_dosmaperr"){
        crt_os_error::store(memory,runtime_.errno_cell,static_cast<unsigned>(arg(0)),CrtLegacyOsError);
        arg.return_to(state,0);
        return std::nullopt;
    }
    if(service.family=="crt" || service.family=="msvcrtd.dll" || service.symbol=="_strerror_s") {
        const auto name=service.symbol;
        if(name=="__doserrno" || name=="_get_errno" || name=="_set_errno" || name=="_get_doserrno" || name=="_set_doserrno") {
            const auto cell=name.find("doserrno")!=name.npos?crt_os_error::cell(runtime_.errno_cell):runtime_.errno_cell;
            if(name=="__doserrno")result=cell;
            else if(name.starts_with("_set_"))memory.store(GuestAddress{cell},32,arg(0));
            else if(!arg(0)) {
                memory.store(GuestAddress{runtime_.errno_cell},32,22);
                if(const auto handler=current_invalid_parameter_handler()){start_callbacks(state,memory,{{handler,{0,0,0,0,0}}},Continuation::Return,22);return std::nullopt;}
                return 0xc0000417U;
            } else memory.store(GuestAddress{arg(0)},32,memory.load(GuestAddress{cell},32));
            arg.return_to(state,result);return std::nullopt;
        }
        if(name=="__sys_nerr" || name=="__sys_errlist"){
            initialize_crt_error_data(memory);
            arg.return_to(state,name=="__sys_nerr"?runtime_.crt_nerr_cell:runtime_.crt_errlist);return std::nullopt;
        }
        const bool prefixed=name=="_strerror_s" || name=="__wcserror_s";
        if(prefixed || name=="strerror_s" || name=="_wcserror_s"){
            if(!arg(0) || !arg(1)){
                memory.store(GuestAddress{runtime_.errno_cell},32,22);
                if(const auto handler=current_invalid_parameter_handler()){start_callbacks(state,memory,{{handler,{0,0,0,0,0}}},Continuation::Return,22);return std::nullopt;}
                report_crt_fast_fail(state,memory,name);
                return 0xc0000409U;
            }
            const auto code=prefixed ? memory.load(GuestAddress{runtime_.errno_cell},32) : arg(2);
            const unsigned width=name=="__wcserror_s" || name=="_wcserror_s" ? 2U : 1U;
            const auto writer=error_writer(memory);
            crt_format_error(&writer,arg(0),arg(1),width,prefixed?arg(2):0,static_cast<unsigned>(code));
            arg.return_to(state,0);return std::nullopt;
        }
        const bool print=name=="perror" || name=="_wperror";
        const bool prefixed_text=name=="_strerror" || name=="__wcserror";
        const bool wide=name=="_wcserror" || name=="__wcserror" || name=="_wperror";
        const auto code=static_cast<std::uint32_t>((print || prefixed_text)?memory.load(GuestAddress{runtime_.errno_cell},32):arg(0));
        if(print){
            // 由 CRT 的 fd 2 寫出，沿用重新導向、文字換行、管線與描述元鎖。
            const auto* file=crt_file(crt_descriptor_stream(2));
            const bool unicode=file && file->text && crt_lowio::text_mode(file->lowio_extended)!=crt_lowio::TextMode::Ansi;
            const auto description=crt_message(code);
            std::vector<std::uint8_t> bytes;
            if(unicode){
                auto text=arg(0)?wide?read_utf16(memory,GuestAddress{arg(0)}):ansi_to_utf16_lossy(read_ansi(memory,arg(0))):std::u16string{};
                if(!text.empty())text+=u": ";
                text+=utf8_to_utf16(description);text+=u'\n';
                bytes=utf16_bytes(text);bytes.resize(bytes.size()-2);
            }else{
                auto text=arg(0)?wide?utf16_to_ansi(read_utf16(memory,GuestAddress{arg(0)})):read_ansi(memory,arg(0)):std::string{};
                if(!text.empty())text+=": ";
                text+=description;text+='\n';bytes.assign(text.begin(),text.end());
            }
            const auto buffer=allocate_heap(memory,bytes.size());
            if(buffer){
                memory.write(GuestAddress{buffer},bytes);
                start_callbacks(state,memory,{{resolve("ucrtbase.dll","_write").value,{2,buffer,bytes.size()}}},Continuation::ReturnZeroFreeHeap,buffer);
                return std::nullopt;
            }
            memory.store(GuestAddress{runtime_.errno_cell},32,12);
        }else{
            const unsigned width=wide?2:1;
            result=threads_.items.at(threads_.current).teb+crt_error_offset(x86_?4:8,width,service.family=="msvcrtd.dll");
            const auto writer=error_writer(memory);
            crt_format_thread_error(&writer,result,width,prefixed_text?arg(0):0,code,prefixed_text);
        }
    } else if(service.symbol.starts_with("RtlFormatMessage")){
        std::u16string formatted;
        if(!arg(0) || !arg(6) || !arg(8))result=0xc000000dU;
        else{
            try{
                format_message(memory,read_utf16(memory,GuestAddress{arg(0)}),arg(5),(arg(4)&255)!=0,(arg(3)&255)==0,
                               (arg(2)&255)!=0,static_cast<std::uint32_t>(arg(1)),static_cast<std::uint32_t>(arg(7))/2,true,formatted);
                memory.write(GuestAddress{arg(6)},utf16_bytes(formatted));
                memory.store(GuestAddress{arg(8)},32,(formatted.size()+1)*2);
            }catch(const std::length_error&){result=0x80000005U;}
            catch(const std::invalid_argument&){result=0xc000000dU;}
            if(result && !formatted.empty()){
                auto bytes=utf16_bytes(formatted);bytes.resize(bytes.size()-2);memory.write(GuestAddress{arg(6)},bytes);
            }
        }
    } else if (service.symbol=="RtlNtStatusToDosError") {
        const auto status=static_cast<std::uint32_t>(arg(0));
        // STATUS_INVALID_PARAMETER_1 到 _12 都對應 ERROR_INVALID_PARAMETER。
        switch (status>=0xc00000efU && status<=0xc00000faU ? 0xc000000dU : status) {
        case 0xc00000e7:result=1361;break;
        case 0xc0000001:result=31;break;case 0xc0000005:result=998;break;case 0xc000004b:result=5;break;
        case 0xc00000b5:result=121;break;case 0xc0000117:result=1444;break;
        case 0:result=0;break;case 0x103:result=997;break;case 0x10c:result=1022;break;case 0x105:result=234;break;case 0x80000005:result=234;break;
        case 0x80000006:result=18;break;case 0xc0000003:case 0xc000000d:case 0xc0000045:case 0xc000004e:result=87;break;case 0xc0000004:result=24;break;
        case 0x40000000:result=183;break;case 0xc0000018:case 0xc0000019:result=487;break;
        case 0xc0000225:result=1168;break;
        case 0xc0190002:result=6700;break;case 0xc0190003:result=6701;break;case 0xc0190015:result=6704;break;case 0xc0190016:result=6705;break;
        case 0xc0190001:result=6800;break;
        case 0xc0000020:result=193;break;case 0xc0000040:result=8;break;case 0xc000011e:result=1006;break;
        case 0xc000000f:result=2;break;case 0xc0000010:result=1;break;case 0xc000007f:result=112;break;case 0xc000009a:result=1450;break;case 0xc0000103:result=267;break;
        case 0xc0000008:case 0xc0000024:case 0xc0000235:result=6;break;case 0xc0000011:result=38;break;case 0xc0000017:result=8;break;
        case 0xc0000022:case 0xc0000056:case 0xc00000ba:case 0xc0000123:result=5;break;case 0xc0000023:result=122;break;case 0xc0000034:result=2;break;
        case 0xc0000035:result=183;break;case 0xc000003a:result=3;break;case 0xc0000043:result=32;break;
        case 0xc0000033:result=123;break;case 0xc000003b:result=161;break;case 0xc0000054:result=33;break;
        case 0xc00000a2:result=19;break;case 0xc0000101:result=145;break;case 0xc000014b:result=109;break;case 0xc0000185:result=1117;break;
        case 0xc00000bb:result=50;break;case 0xc0000120:result=995;break;
        // 安全性與命名：權限不足、沒有模擬權杖、模擬層級不符、泛用權限未展開、無效描述元／SID、名稱過長、沒有更多項目。
        case 0xc0000061:result=1314;break;case 0xc000005c:result=1309;break;case 0xc00000a5:result=1346;break;case 0xc000008e:result=1360;break;
        case 0xc0000079:result=1338;break;case 0xc0000078:result=1337;break;case 0xc0000106:result=206;break;case 0x8000001a:result=259;break;
        default:result=317;break;
        }
    } else {
        const auto flags=static_cast<std::uint32_t>(arg(0));const bool wide=service.symbol.back()=='W';
        const auto fail=[&](std::uint32_t error){last_error_=error;result=0;};
        if (flags&~0x3fffU || !(flags&0x1c00) || ((flags&0x400) && (flags&0x1800))) fail(87);
        // LANG_NEUTRAL 的預設／系統預設是資源選擇規則，不能當成不存在的具體語言。
        // 內建系統訊息的預設資源為英文，明確指定其他具體語言仍回報資源不存在。
        else if (arg(3) && arg(3)!=0x400 && arg(3)!=0x800 && arg(3)!=0x409 && !(flags&0xc00)) fail(1815);
        else {
            std::u16string text;
            bool found=false;
            std::uint32_t missing=1813;
            if(flags&0x400){
                text=wide?read_utf16(memory,GuestAddress{arg(1)}):ansi_to_utf16(read_ansi(memory,arg(1)));
                found=true;
            }else if(flags&0x800){
                const auto language=static_cast<std::uint16_t>(arg(3));
                const auto selected=language==0x400 || language==0x800?0x409:language;
                const auto probe=[&](int id){return gui_resource(memory,arg(1),1,11,true,false,id);};
                const auto resource=selected?probe(selected):
                    preferred_resource_language(probe,current_thread_ui_languages(),runtime_.preferred_ui_languages);
                if(resource){
                    const auto* image=resource_image(arg(1)?arg(1):runtime_.image.base);
                    const auto rva=memory.load(GuestAddress{resource},32),size=memory.load(GuestAddress{resource+4},32);
                    missing=317;
                    if(image && rva<=image->size && size<=image->size-rva){
                        const auto entry=message_table_entry(memory,image->base+rva,static_cast<std::uint32_t>(size),static_cast<std::uint32_t>(arg(2)));
                        if(entry){
                            const auto length=memory.load(GuestAddress{entry},16)-4;
                            const auto unicode=memory.load(GuestAddress{entry+2},16)&1U;
                            std::string ansi;
                            const unsigned step=unicode?2U:1U;
                            for(std::uint64_t at=0;at+step<=length;at+=step){
                                const auto c=memory.load(GuestAddress{entry+4+at},unicode?16:8);
                                if(!c)break;
                                if(unicode)text+=static_cast<char16_t>(c);else ansi+=static_cast<char>(c);
                            }
                            if(!unicode)text=utf8_to_utf16_lossy(ansi);
                            found=true;
                        }
                    }
                }else if(language && gui_resource(memory,arg(1),1,11,true))missing=1815;
            }
            if(!found && (flags&0x1000)){
                text=windows_error_message(static_cast<std::uint32_t>(arg(2)));
                found=!text.empty();missing=317;
            }
            if(!found)fail(missing);
            else try {
                std::u16string formatted;
                const auto width=flags&255U;
                format_message(memory,text,arg(6),(flags&0x2000)!=0,wide,(flags&0x200)!=0,
                               width==255?UINT32_MAX:width,65536,false,formatted);
                text=std::move(formatted);
                auto bytes=wide?utf16_bytes(text):std::vector<std::uint8_t>{};
                if (!wide) {const auto narrow=utf16_to_ansi(text);bytes.assign(narrow.begin(),narrow.end());bytes.push_back(0);}
                const auto length=bytes.size()/(wide?2:1)-1;
                if (bytes.size()>131072) fail(234);
                else if (flags&0x100) {
                    const auto bits=static_cast<std::uint8_t>(x86_?32:64);
                    memory.check(GuestAddress{arg(4)},x86_?4:8,Access::Write);
                    // 與 LocalAlloc 共用 fixed block，讓 LocalSize／LocalFree 使用相同物件生命週期。
                    const auto allocation=allocate_gui_global(memory,std::max<std::uint64_t>(bytes.size(),static_cast<std::uint32_t>(arg(5))*(wide?2ULL:1ULL)),0);
                    if (!allocation) fail(8);else {memory.write(GuestAddress{allocation},bytes);memory.store(GuestAddress{arg(4)},bits,allocation);result=length;}
                } else if (static_cast<std::uint32_t>(arg(5))<=length) fail(122);
                else {memory.write(GuestAddress{arg(4)},bytes);result=length;}
            } catch (const std::invalid_argument&) {fail(87);} catch (const std::length_error&) {fail(234);}
        }
    }
    arg.return_to(state,result);return std::nullopt;
}
}
