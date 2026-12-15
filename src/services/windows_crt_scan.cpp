#include "x64arm/windows_services.hpp"
#include "service_callback_task.hpp"
#include "crt_lowio_abi.hpp"
#include "windows_locale_data.hpp"
#include "crt_scan_worker.hpp"
#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstdlib>
#include <functional>
#include <limits>

namespace x64arm {
namespace {
bool scan_space(char16_t c){return c==u' ' || (c>=u'\t' && c<=u'\r');}
enum class ScanSource { String, File, Stdin, Console };

ScanSource scan_source(std::string_view name){
    if(name.starts_with("__conio_common_") || name.starts_with("_cscanf") || name.starts_with("_cwscanf"))
        return ScanSource::Console;
    if(name.starts_with("__stdio_common_"))name.remove_prefix(sizeof("__stdio_common_")-1);
    else if(name.starts_with('_'))name.remove_prefix(1);
    if(name.starts_with('v'))name.remove_prefix(1);
    if(name.starts_with("scanf") || name.starts_with("wscanf"))return ScanSource::Stdin;
    if(name.starts_with("fscanf") || name.starts_with("fwscanf"))return ScanSource::File;
    return ScanSource::String;
}
// 管線與互動輸入在等待期間保留解析位置及已寫回的轉換結果。
struct ScanInput {
    std::function<std::optional<char16_t>()> read;
    std::u16string data;
    std::size_t capacity{};
    bool ended{};
    std::uint64_t get_service{},stream_argument{};
    std::uint32_t end_value{};
    std::optional<service_callback::Call> pending;
    struct Probe {
        ScanInput& input;
        std::size_t index;
        bool await_ready() const {
            if(index<input.data.size() || input.ended)return true;
            if(index!=input.data.size() || index>=input.capacity)throw HostCallFault("CRT 掃描輸入超出範圍");
            if(input.get_service)return false;
            if(const auto value=input.read())input.data.push_back(*value);else input.ended=true;
            return true;
        }
        void await_suspend(std::coroutine_handle<> next){
            std::vector<std::uint64_t> arguments;
            if(input.stream_argument)arguments.push_back(input.stream_argument);
            input.pending.emplace(service_callback::call(input.get_service,std::move(arguments))).await_suspend(next);
        }
        bool await_resume(){
            if(input.pending){
                const auto value=input.pending->await_resume();input.pending.reset();
                if(value==input.end_value)input.ended=true;else input.data.push_back(static_cast<char16_t>(value));
            }
            return index<input.data.size();
        }
    };
    Probe has(std::size_t index){return {*this,index};}
    char16_t operator[](std::size_t index)const{return data[index];}
};
}
bool crt_scan_worker::string_symbol(std::string_view name){
    return name.find("scanf")!=name.npos && scan_source(name)==ScanSource::String;
}
std::optional<std::uint32_t> WindowsServices::invoke_crt_scan(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto source=scan_source(service.symbol);
    const bool console=source==ScanSource::Console;
    if(source!=ScanSource::String){
        const WindowsCall arg(state,memory,service);
        const auto pointer=source==ScanSource::Stdin?runtime_base_.value+0x800:
            source==ScanSource::File?crt_stream(arg(service.symbol.starts_with("__stdio_common_")?1:0)):0;
        CrtIoScope scope(*this,state,memory,pointer,console);
        if(!scope)return std::nullopt;
        try{
            return nested_continuation(state,memory,"CrtFormatScan",
                [this,service,console](GuestState& s,GuestMemory& m){return run_crt_scan(s,m,service,console);});
        }catch(const service_callback::Suspended&){scope.operation.reset();throw;}
    }
    auto task=run_crt_scan(state,memory,service,false);
    task.address().resume();
    return task.take();
}
service_callback::Task<std::optional<std::uint32_t>> WindowsServices::run_crt_scan(
        GuestState& state,GuestMemory& memory,WindowsServiceDescriptor service,bool console){
    const WindowsCall arg(state,memory,service);auto name=service.symbol;
    // worker 本地模式（crt_scan_worker.hpp）：errno 寫入呼叫執行緒的格位、locale 由 worker 預先選定，需要協調者時丟出 Decline。
    const auto* worker=crt_scan_worker::active;
    const auto errno_cell=worker?worker->errno_cell:runtime_.errno_cell;
    const auto writable=[&](std::uint64_t address,std::size_t size){
        if(!worker)return;
        memory.check(GuestAddress{address},size,Access::Write);
        if(memory.is_copy_on_write(GuestAddress{address}) || memory.is_copy_on_write(GuestAddress{address+size-1}))throw crt_scan_worker::Decline{};
    };
    const auto put_output=[&](std::uint64_t address,std::uint8_t bits,std::uint64_t value){writable(address,bits/8U);memory.store(GuestAddress{address},bits,value);};
    const bool common=name.starts_with("__stdio_common_") || name.starts_with("__conio_common_");
    // 具名 _l 版本在格式字串後多一個 locale；_fscanf_l／_sscanf_l 等前導底線版本與無底線版本同形（_snscanf 系列保留 _sn 判斷容量參數）。
    const bool explicit_locale=!common && name.ends_with("_l");if(explicit_locale)name.remove_suffix(2);
    if(!common && name.starts_with('_') && !name.starts_with("_sn"))name.remove_prefix(1);
    const bool bounded=name.starts_with("_sn"),list=common || name.starts_with('v');
    // scanf／wscanf 系列讀取 CRT 的 stdin 串流（重導向時與 fscanf(stdin) 相同）。
    const auto input_kind=scan_source(service.symbol);
    const bool standard_input=input_kind==ScanSource::Stdin;
    const bool stream=standard_input || input_kind==ScanSource::File;
    const bool wide=name.find("wscanf")!=name.npos;
    const auto options=common?arg(0):UINT64_C(6)|(name.ends_with("_s")?1U:0U);
    const bool secure=options&1U;const unsigned unit=wide?2U:1U;
    const unsigned format_at=console?(common?1U:0U):common?(stream?2U:3U):standard_input?0U:bounded?2U:1U;
    const auto source=console?0:standard_input?runtime_base_.value+0x800:arg(common?1:0),format=arg(format_at);
    const auto limit=common && !stream && !console?arg(2):bounded?arg(1):UINT64_MAX;
    const auto locale=common || explicit_locale?arg(format_at+1):0;
    unsigned next=format_at+1U+(common || explicit_locale?1U:0U);auto va=list?arg(next):0;
    std::function<void()> restore=[]{};
    const auto argument=[&](){if(!list)return arg(next++);const auto value=memory.load(GuestAddress{va},x86_?32:64);va+=x86_?4:8;return value;};
    const auto finish=[&](std::uint32_t result,std::uint32_t error=0)->std::optional<std::uint32_t>{
        restore();if(error){if(worker && !errno_cell)throw crt_scan_worker::Decline{};put_output(errno_cell,32,error);}arg.return_to(state,result);return std::nullopt;
    };
    const auto invalid=[&]()->std::optional<std::uint32_t>{
        if(worker)throw crt_scan_worker::Decline{}; // 無效參數處理常式只在協調者呼叫
        restore();put_output(runtime_.errno_cell,32,22);
        if(const auto handler=current_invalid_parameter_handler()){start_callbacks(state,memory,{{handler,{0,0,0,0,0}}},Continuation::Return,UINT32_MAX);return std::nullopt;}
        return 0xc0000417U;
    };
    if((!console && !source) || !format || (options&~UINT64_C(7)) || (locale && !runtime_.crt_locales.contains(locale)))co_return invalid();
    if(worker && (console || stream))throw crt_scan_worker::Decline{};
    const auto& categories=(locale?runtime_.crt_locales.at(locale):worker?*worker->locale:current_crt_locale(state,memory)).categories;
    const auto ctype=categories[2],numeric=categories[4];
    const auto space=[&](char16_t value){
        if(!ctype.lcid || value<128)return scan_space(value);
        if(wide)return (windows_nls_character_type(value,1)&8U)!=0;
        return (windows_crt_character_table(ctype).masks[static_cast<unsigned>(value)+1]&8U)!=0;
    };
    std::u16string decimal;
    const auto read=[&](std::uint64_t address,std::uint64_t count){
        std::u16string result;
        for(std::uint64_t i=0;i<count;++i){
            if(i>=output_limit || i>(UINT64_MAX-address)/unit)throw HostCallFault("CRT 掃描輸入超出容量或位址範圍");
            const auto c=memory.load(GuestAddress{address+i*unit},static_cast<std::uint8_t>(unit*8));if(!c)break;
            result.push_back(static_cast<char16_t>(c));
        }return result;
    };
    const auto pattern=read(format,UINT64_MAX);
    std::size_t cursor=0;std::uint32_t assigned=0;bool converted=false;
    ScanInput input;input.capacity=output_limit;std::uint64_t offset=0;
    struct Checkpoint {std::uint64_t position;std::size_t pushback;bool eof,lowio_eof,has_read;std::optional<char16_t> surrogate;std::array<std::uint8_t,3> lookahead;std::uint8_t flags;};
    std::vector<Checkpoint> checkpoints;
    std::vector<std::vector<std::uint8_t>> saved_pushbacks(1);
    CrtFile* file=nullptr;std::shared_ptr<void> position_guard;
    if(console){
        input.get_service=resolve("msvcrt.dll",wide?"_getwche_nolock":"_getche_nolock").value;
        input.end_value=wide?0xffffU:UINT32_MAX;
        restore=[&](){
            if(cursor<input.data.size())nested_service(state,memory,"crt",wide?"_ungetwch_nolock":"_ungetch_nolock",{input[cursor]});
        };
    }else if(stream){
        const auto pointer=crt_stream(source);
        file=crt_file(pointer);
        if(!file || !import_crt_lowio(memory,*file))co_return finish(UINT32_MAX,9);
        if(!wide && file->text && (file->lowio_extended&3U))co_return invalid();
        if(!file->readable){file->error=true;co_return finish(UINT32_MAX,9);}
        const auto handle=files_.find(file->os_handle);
        if((file->standard_handle==0x100 && live_stdio_[0]>=0) || (handle!=files_.end() && handle->second.pipe)){
            input.get_service=resolve("ucrtbase.dll",wide?"fgetwc":"fgetc").value;
            input.stream_argument=pointer;
            input.end_value=wide?0xffffU:UINT32_MAX;
            const bool ansi=file->text && crt_lowio::text_mode(file->lowio_extended)==crt_lowio::TextMode::Ansi;
            const auto page=wide && ansi?current_crt_locale(state,memory).categories[2].codepage:0U;
            restore=[&,ansi,page](){
                if(cursor==input.data.size())return;
                for(auto i=input.data.size();i>cursor;--i){
                    const auto c=input[i-1];
                    if(wide && ansi){
                        const auto bytes=windows_crt_encode(std::u16string_view(input.data).substr(i-1,1),page);
                        if(!bytes)throw HostCallFault("無法還原 CRT 寬字元預讀");
                        file->pushback.insert(file->pushback.end(),bytes->rbegin(),bytes->rend());
                    }else{
                        if(wide)file->pushback.push_back(static_cast<std::uint8_t>(c>>8));
                        file->pushback.push_back(static_cast<std::uint8_t>(c));
                    }
                }
                file->eof=false;crt_buffer_fields(memory,*file);
            };
        }else{
            position_guard=crt_file_position(*file).lock();
            const auto checkpoint=[&](){
                if(!file->pushback.empty() && file->pushback!=saved_pushbacks.back())saved_pushbacks.push_back(file->pushback);
                return Checkpoint{crt_stream_position(memory,*file,false),file->pushback.empty()?0:saved_pushbacks.size()-1,
                    file->eof,file->lowio_eof,file->has_read,file->lowio_low_surrogate,file->lowio_lookahead,file->lowio_read_flags};
            };
            checkpoints.push_back(checkpoint());
            input.read=[&,pointer,checkpoint]()->std::optional<char16_t>{
                std::uint64_t value;
                if(wide){
                    value=nested_service(state,memory,"crt","fgetwc",{pointer});
                    if(value==0xffffU)return std::nullopt;
                }else{
                    const auto bytes=read_crt_file(memory,*file,1,true);
                    if(bytes.empty())return std::nullopt;
                    value=bytes.front();
                }
                checkpoints.push_back(checkpoint());return static_cast<char16_t>(value);
            };
            // 檔案的預讀還原到實際位移，保留 CRLF、字碼頁與 UTF-16 代理對狀態。
            restore=[&](){if(cursor<input.data.size()){
                const auto& saved=checkpoints.at(cursor);crt_file_position(*file)=saved.position;
                file->buffer.used=file->buffer.cursor=file->buffer.visible_end=0;file->buffer.direction=CrtFile::Buffer::Direction::None;
                file->pushback=saved_pushbacks.at(saved.pushback);
                file->eof=saved.eof;file->lowio_eof=saved.lowio_eof;file->has_read=saved.has_read;
                file->lowio_low_surrogate=saved.surrogate;file->lowio_lookahead=saved.lookahead;file->lowio_read_flags=saved.flags;
                crt_buffer_fields(memory,*file);publish_crt_lowio(memory,*file);
            }};
        }
    }else input.read=[&]()->std::optional<char16_t>{
        if(offset==limit)return std::nullopt;
        if(offset>(UINT64_MAX-source)/unit)throw HostCallFault("CRT 掃描輸入位址溢位");
        const auto value=memory.load(GuestAddress{source+offset++*unit},static_cast<std::uint8_t>(unit*8));
        return value?std::optional{static_cast<char16_t>(value)}:std::nullopt;
    };
    const auto failed=[&](bool eof=false){return finish(eof && !converted?UINT32_MAX:assigned);};
    for(std::size_t f=0;f<pattern.size();){
        auto c=pattern[f++];
        if(space(c)){while((co_await input.has(cursor)) && space(input[cursor]))++cursor;continue;}
        if(c!=u'%'){if(!(co_await input.has(cursor)))co_return failed(true);if(input[cursor]!=c)co_return failed();++cursor;continue;}
        if(f==pattern.size())co_return invalid();
        if(pattern[f]==u'%'){++f;if(!(co_await input.has(cursor)))co_return failed(true);if(input[cursor]!=u'%')co_return failed();++cursor;continue;}
        bool suppress=false;if(pattern[f]==u'*'){suppress=true;++f;}
        std::size_t width=0;bool has_width=false;
        while(f<pattern.size() && pattern[f]>=u'0' && pattern[f]<=u'9'){
            has_width=true;width=std::min<std::size_t>(output_limit,width*10+static_cast<unsigned>(pattern[f++]-u'0'));
        }
        if(has_width && !width)co_return failed();
        std::u16string length;
        if(f<pattern.size() && std::u16string_view(u"hlLjztIT").find(pattern[f])!=std::u16string_view::npos){
            length.push_back(pattern[f++]);
            if(f<pattern.size() && (length==u"h" || length==u"l") && pattern[f]==length[0])length.push_back(pattern[f++]);
            if(length==u"I" && f+1<pattern.size() && (pattern.substr(f,2)==u"64" || pattern.substr(f,2)==u"32")){length+=pattern.substr(f,2);f+=2;}
        }
        const bool force_wide=f<pattern.size() && pattern[f]==u'w';if(force_wide)++f;
        if(f==pattern.size())co_return invalid();c=pattern[f++];
        const bool chars=c==u'c' || c==u'C',string=c==u's' || c==u'S',set=c==u'[';
        std::vector<std::pair<char16_t,char16_t>> ranges;bool invert=false;
        if(set){
            if(f<pattern.size() && pattern[f]==u'^'){invert=true;++f;}
            if(f<pattern.size() && pattern[f]==u']'){ranges.emplace_back(u']',u']');++f;}
            while(f<pattern.size() && pattern[f]!=u']'){
                auto first=pattern[f++],last=first;
                if(f+1<pattern.size() && pattern[f]==u'-' && pattern[f+1]!=u']'){last=pattern[f+1];f+=2;}
                ranges.emplace_back(std::min(first,last),std::max(first,last));
            }
            if(f==pattern.size())co_return invalid();++f;
        }
        const bool integer=std::u16string_view(u"diouxXp").find(c)!=std::u16string_view::npos;
        const bool floating=std::u16string_view(u"aAeEfFgG").find(c)!=std::u16string_view::npos;
        if(!chars && !string && !set && !integer && !floating && c!=u'n')co_return invalid();
        const auto target=suppress?0:argument();if(!suppress && !target)co_return invalid();
        const std::uint8_t bits=c==u'p'?(x86_?32:64):length==u"hh"?8:length==u"h"?16:
            length==u"ll" || length==u"I64" || length==u"j"?64:length==u"I" || length==u"z" || length==u"t"?(x86_?32:64):32;
        if(c==u'n'){if(!suppress)put_output(target,bits,cursor);converted=true;continue;}
        const auto capacity=secure && !suppress && (chars || string || set)?static_cast<std::uint32_t>(argument()):UINT32_MAX;
        if(!chars && !set)while((co_await input.has(cursor)) && space(input[cursor]))++cursor;
        const auto extent=has_width?width:chars?1U:output_limit;
        const auto end=cursor+extent;
        if(chars || string || set){
            const bool capital=c==u'C' || c==u'S';
            const bool output_wide=length!=u"h" && (force_wide || length==u"l" || length==u"ll" || length==u"L" ||
                (wide?!capital && (length==u"T" || (options&2U)):capital));
            const auto output_bits=static_cast<std::uint8_t>(output_wide?16:8);
            if(!capacity){
                if(options&4U){
                    if(co_await input.has(cursor))++cursor;
                    put_output(target,output_bits,0);
                }
                co_return finish(assigned,12);
            }
            std::size_t matched=0,written=0;
            const auto room=capacity-(chars?0U:1U);
            for(;matched<extent && (co_await input.has(cursor));++matched){
                const auto value=input[cursor];
                if(string && space(value))break;
                if(set){const bool contained=std::any_of(ranges.begin(),ranges.end(),[&](const auto& range){return value>=range.first && value<=range.second;});if(contained==invert)break;}
                ++cursor;
                if(suppress)continue;
                if(written==room){
                    put_output(target,output_bits,0);
                    co_return finish(assigned,12);
                }
                if(wide==output_wide){
                    put_output(target+written++*unit,output_bits,value);
                }else if(output_wide){
                    std::array<std::uint8_t,4> bytes{static_cast<std::uint8_t>(value)};
                    std::size_t size=1;
                    auto decoded=windows_crt_decode(std::span(bytes).first(size),ctype.codepage);
                    while(decoded.status==CrtDecodedCharacter::Status::Partial && size<bytes.size() && (co_await input.has(cursor))){
                        bytes[size++]=static_cast<std::uint8_t>(input[cursor++]);
                        decoded=windows_crt_decode(std::span(bytes).first(size),ctype.codepage);
                    }
                    if(decoded.status!=CrtDecodedCharacter::Status::Complete)co_return finish(assigned,42);
                    auto scalar=decoded.character;
                    if(scalar>0xffff){
                        if(room-written<2){put_output(target,16,0);co_return finish(assigned,12);}
                        scalar-=0x10000;
                        put_output(target+2*written++,16,0xd800+(scalar>>10));
                        scalar=0xdc00+(scalar&0x3ff);
                    }
                    put_output(target+2*written++,16,scalar);
                }else{
                    std::array<char16_t,2> units{value};
                    std::size_t count=1;
                    if(value>=0xd800 && value<=0xdbff && matched+1<extent && (co_await input.has(cursor)) &&
                       input[cursor]>=0xdc00 && input[cursor]<=0xdfff){units[count++]=input[cursor++];++matched;}
                    const auto bytes=windows_crt_encode(std::u16string_view(units.data(),count),ctype.codepage);
                    if(!bytes)co_return finish(assigned,42);
                    if(bytes->size()>room-written){put_output(target,8,0);co_return finish(assigned,34);}
                    writable(target+written,bytes->size());memory.write(GuestAddress{target+written},*bytes);written+=bytes->size();
                }
            }
            if(!matched)co_return failed(input.ended);
            if(chars && matched<extent && !(options&4U))co_return failed(input.ended);
            if(!suppress){
                if(!chars)put_output(target+written*(output_bits/8),output_bits,0);
                ++assigned;
            }
        }else if(integer){
            if(!(co_await input.has(cursor)))co_return failed(true);
            // 數值轉換共用宿主 C runtime；Windows 的輸出寬度與客體寫回仍由相容層控制。
            const int radix=c==u'i'?0:c==u'o'?8:c==u'x' || c==u'X' || c==u'p'?16:10;
            std::string token;auto i=cursor;
            if(i<end && (co_await input.has(i)) && (input[i]==u'+' || input[i]==u'-'))token.push_back(static_cast<char>(input[i++]));
            const auto prefix=token.size();int base=radix?radix:10;
            if(i<end && (co_await input.has(i)) && input[i]==u'0'){
                token.push_back('0');++i;if(!radix)base=8;
                if((radix==0 || radix==16) && i<end && (co_await input.has(i)) && (input[i]==u'x' || input[i]==u'X')){token.push_back('x');++i;base=16;}
            }
            while(i<end && (co_await input.has(i))){
                const auto value=input[i];const unsigned digit=value>=u'0' && value<=u'9'?value-u'0':value>=u'a' && value<=u'f'?value-u'a'+10:value>=u'A' && value<=u'F'?value-u'A'+10:255;
                if(digit>=static_cast<unsigned>(base))break;token.push_back(static_cast<char>(value));++i;
            }
            char* tail=nullptr;errno=0;const auto value=std::strtoull(token.c_str(),&tail,radix);
            const auto consumed=static_cast<std::size_t>(tail-token.c_str());if(!consumed){cursor+=token.size();co_return failed();}
            // 不完整的 0x 前綴是 scanf 比對失敗，不能採用 strtoull 回退所得的 0。
            if((radix==0 || radix==16) && consumed==prefix+1 && consumed<token.size() && token[prefix]=='0' && (token[consumed]=='x' || token[consumed]=='X')){cursor+=token.size();co_return failed();}
            cursor+=consumed;
            if(!suppress){put_output(target,bits,value);++assigned;}
        }else {
            if(!(co_await input.has(cursor)))co_return failed(true);
            if(decimal.empty()){
                decimal=windows_crt_numeric(numeric).decimal;
                if(!wide){
                    const auto bytes=windows_crt_encode(decimal,numeric.codepage);
                    decimal.clear();if(bytes)decimal.assign(bytes->begin(),bytes->end());
                }
                if(decimal.empty())decimal=u".";
            }
            std::string token;auto i=cursor;
            const auto lower=[](char16_t value){return value>=u'A' && value<=u'Z'?static_cast<char16_t>(value+32):value;};
            const auto take=[&](){token.push_back(static_cast<char>(input[i++]));};
            if(i<end && (co_await input.has(i)) && (input[i]==u'+' || input[i]==u'-'))take();
            if(i<end && (co_await input.has(i)) && (lower(input[i])==u'i' || lower(input[i])==u'n')){
                const bool infinity=lower(input[i])==u'i';const std::u16string_view word=infinity?u"infinity":u"nan";
                std::size_t matched=0;for(;matched<word.size() && i<end && (co_await input.has(i)) && lower(input[i])==word[matched];++matched)take();
                if(!infinity && matched==3 && i<end && (co_await input.has(i)) && input[i]==u'('){
                    take();while(i<end && (co_await input.has(i))){
                        const auto value=lower(input[i]);
                        if(value==u')'){take();break;}
                        if(!(value>=u'a' && value<=u'z') && !(value>=u'0' && value<=u'9') && value!=u'_')break;take();
                    }
                }
            }else {
                bool hex=false;
                if(i<end && (co_await input.has(i)) && input[i]==u'0'){
                    take();if(i<end && (co_await input.has(i)) && lower(input[i])==u'x'){take();hex=true;}
                }
                bool dot=false;
                while(i<end && (co_await input.has(i))){
                    const auto value=lower(input[i]);
                    if((value>=u'0' && value<=u'9') || (hex && value>=u'a' && value<=u'f'))take();
                    else if(!dot && value==decimal.front()){
                        for(const auto part:decimal){
                            if(i==end || !(co_await input.has(i)) || input[i]!=part){cursor=i;co_return failed();}
                            ++i;
                        }
                        token.push_back('.');dot=true;
                    }else break;
                }
                if(i<end && (co_await input.has(i)) && lower(input[i])==(hex?u'p':u'e')){
                    take();if(i<end && (co_await input.has(i)) && (input[i]==u'+' || input[i]==u'-'))take();
                    while(i<end && (co_await input.has(i)) && input[i]>=u'0' && input[i]<=u'9')take();
                }
            }
            char* tail=nullptr;errno=0;const double value=std::strtod(token.c_str(),&tail);const auto consumed=static_cast<std::size_t>(tail-token.c_str());
            // scanf 消耗整個輸入項目；不完整的指數／前綴不能採用 strtod 回退結果。
            cursor=i;if(!consumed || consumed!=token.size())co_return failed();
            if(!suppress){if(length==u"l" || length==u"L")put_output(target,64,std::bit_cast<std::uint64_t>(value));
                else put_output(target,32,std::bit_cast<std::uint32_t>(static_cast<float>(value)));++assigned;}
        }
        converted=true;
    }
    co_return finish(assigned);
}
}
