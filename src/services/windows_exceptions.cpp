#include "callback_return_sites.hpp"
#include "windows_callback_stack.hpp"
#include "vectored_fast_frame.hpp"
#include "seh_fast_frame.hpp"
#include "crt_search_guest.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "windows_write_watch.hpp"
#include "x64arm/interpreter.hpp"
#include "x64arm/windows_unwind.hpp"
#include "windows_memory_diagnostics.hpp"
#include "windows_exception_diagnostics.hpp"
#include "windows_trace_peek.hpp"
#include "windows_image_dump.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <tuple>
// 走訪失敗診斷沿用的 API 環形紀錄（windows_parallel_services.cpp）。
namespace x64arm::detail {bool api_ring_enabled() noexcept;std::vector<std::array<std::uint64_t,4>> api_ring_snapshot(std::uint64_t rsp);}
// 診斷（X64ARM_TRACE_API_RING 開啟時）：例外走訪失敗或沒有任何框架處理時，印出這條執行緒最近的 API 呼叫、前 8 格框架的保留暫存器，
// 以及第 2～6 格框架之間的堆疊內容（x64）。where 把位址轉成「模組+偏移」，api_name 轉成 API 名稱，code 判斷位址是否落在映像內。
template<class Where,class ApiName,class Code>
static void trace_exception_api_context(const x64arm::ExceptionDispatch& dispatch,x64arm::GuestMemory& memory,Where&& where,ApiName&& api_name,Code&& code){
    using namespace x64arm;
    if(!detail::api_ring_enabled())return;
    try{
            const auto now_ms=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
            for(const auto& item:detail::api_ring_snapshot(dispatch.original.reg(Gpr::Rsp))){const GuestAddress entry{item[0]&~(3ULL<<62)};
                std::fprintf(stderr,"[exception_walk_api] age_ms=%llu %s%s a0=%llx a1=%llx\n",static_cast<unsigned long long>(now_ms-item[3]),(item[0]>>63)?"w:":((item[0]>>62)&1U)?"c:":"",
                    api_name(entry).c_str(),static_cast<unsigned long long>(item[1]),static_cast<unsigned long long>(item[2]));}
            for(std::size_t i=0;i<dispatch.frames.size() && i<8;++i){const auto& c=dispatch.frames[i].context;
                std::fprintf(stderr,"[exception_walk_regs] %zu rbx=%llx rbp=%llx rsi=%llx rdi=%llx r12=%llx r13=%llx r14=%llx r15=%llx\n",i,
                    static_cast<unsigned long long>(c.reg(Gpr::Rbx)),static_cast<unsigned long long>(c.reg(Gpr::Rbp)),static_cast<unsigned long long>(c.reg(Gpr::Rsi)),static_cast<unsigned long long>(c.reg(Gpr::Rdi)),
                    static_cast<unsigned long long>(c.reg(Gpr::R12)),static_cast<unsigned long long>(c.reg(Gpr::R13)),static_cast<unsigned long long>(c.reg(Gpr::R14)),static_cast<unsigned long long>(c.reg(Gpr::R15)));}
            if(dispatch.frames.size()>2){
                const auto low=dispatch.frames[2].context.reg(Gpr::Rsp),high=dispatch.frames[std::min<std::size_t>(6,dispatch.frames.size()-1)].context.reg(Gpr::Rsp);
                for(std::uint64_t at=low;at<high && at<low+0x800;at+=8){const auto value=memory.load(GuestAddress{at},64);
                    std::fprintf(stderr,"[exception_walk_slot] 0x%llx %016llx%s%s\n",static_cast<unsigned long long>(at),static_cast<unsigned long long>(value),code(value)?" ":"",code(value)?where(value).c_str():"");}
            }
    }catch(const MemoryFault&){}
}
// 例外派送每次都會查的診斷旗標：只讀一次環境變數。
static bool exception_trace_faults() noexcept {static const bool value=std::getenv("X64ARM_TRACE_FAULTS")!=nullptr;return value;}

namespace x64arm::detail {
const WindowsServiceDescriptor* runtime_stub_descriptor(GuestAddress stub_base,GuestAddress address) noexcept;
std::size_t stub_service_index(GuestAddress stub_base,GuestAddress address) noexcept;
}
namespace x64arm {
namespace {
// SDK 以同一組 NTSTATUS 傳遞 #MF 與 #XM。只有向量指令的 #XM
// 會在 Windows 例外紀錄攜帶 MXCSR；x87 可以同時留有舊的 SSE 旗標。
bool is_simd_fp_fault(const GuestState& state,const GuestMemory& memory,std::uint32_t code) {
    if(code<0xc000008dU || code>0xc0000093U || code==0xc0000092U)return false;
    if(!(state.mxcsr & ~(state.mxcsr>>7) & 0x3fU))return false;
    try {
        const auto decoded=Decoder{memory.execution_mode(),false}.decode_at(memory,state.rip);
        if(decoded.status!=DecodeStatus::Ok)return false;
        const auto& op=decoded.instruction;
        return op.avx_form!=AvxForm::None ||
               std::any_of(op.operands.begin(),op.operands.begin()+op.operand_count,
                           [](const Operand& operand){return operand.kind==OperandKind::VectorRegister;});
    } catch(const MemoryFault&) {
        return false;
    }
}
void trace_cpu_fault_instruction(const GuestState& state,const GuestMemory& memory,std::uint32_t code,std::uint64_t pid,std::uint64_t thread) noexcept {
    // 只保存故障當下的指令，供通用指令盤點；不讀取堆疊、票證或其他資料。
    // 上限是每個程序的不同「例外碼／位址／指令」數，重複故障不持續輸出。
    static const unsigned limit=[] {
        const auto* setting=std::getenv("X64ARM_TRACE_CPU_FAULTS");if(!setting || !*setting)return 0U;
        const std::string_view text{setting};unsigned value{};const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        return parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() && value<=4096?value:0U;
    }();
    if(!limit)return;
    try {
        using Key=std::tuple<std::uint32_t,std::uint64_t,std::array<std::uint8_t,15>,unsigned>;
        static std::mutex lock;static std::set<Key> recorded;
        const std::lock_guard guard(lock);if(recorded.size()>=limit)return;
        std::array<std::uint8_t,15> bytes{};unsigned size{};
        for(;size<bytes.size() && state.rip.value<=UINT64_MAX-size;++size)
            try{bytes[size]=static_cast<std::uint8_t>(memory.load(GuestAddress{state.rip.value+size},8));}catch(const MemoryFault&){break;}
        if(!recorded.emplace(code,state.rip.value,bytes,size).second)return;
        std::array<char,31> hex{};constexpr char digits[]="0123456789abcdef";
        for(unsigned i=0;i<size;++i){hex[2*i]=digits[bytes[i]>>4];hex[2*i+1]=digits[bytes[i]&15];}
        std::fprintf(stderr,"[cpu_fault_instruction] pid=%llu thread=%llu code=%08x rip=%llx bytes=%s\n",
            static_cast<unsigned long long>(pid),static_cast<unsigned long long>(thread),code,
            static_cast<unsigned long long>(state.rip.value),hex.data());
    }catch(...){/* 診斷不得變更客體例外結果。 */}
}
}
namespace detail {
void trace_handler_resume_instruction(const GuestState& state,const GuestMemory& memory,std::uint32_t code,std::uint64_t origin,std::uint64_t pid,std::uint64_t thread) noexcept {
    // handler 可能將 CONTEXT 指向另一段程式碼；唯讀記錄其返回時的指令，
    // 不將稍後的記憶體快照誤認為當時將執行的內容。continue handler 尚可修改它。
    struct Settings {
        unsigned limit{},count{};
        std::array<std::pair<std::uint64_t,std::uint64_t>,8> ranges{};
    };
    static const Settings settings=[] {
        Settings result;
        const auto* value=std::getenv("X64ARM_TRACE_HANDLER_RESUME");if(!value || !*value)return result;
        const std::string_view text{value};unsigned limit{};
        const auto number=std::from_chars(text.data(),text.data()+text.size(),limit);
        if(number.ec!=std::errc{} || number.ptr!=text.data()+text.size() || !limit || limit>4096)return result;
        const auto* filter=std::getenv("X64ARM_TRACE_HANDLER_RESUME_RANGES");
        if(filter && *filter){
            std::string_view ranges{filter};if(ranges.size()>512)return result;
            while(!ranges.empty()){
                if(result.count==result.ranges.size())return Settings{};
                const auto comma=ranges.find(',');const auto item=ranges.substr(0,comma);const auto dash=item.find('-');
                if(dash==item.npos)return Settings{};
                const auto hex=[](std::string_view text,std::uint64_t& output){
                    if(text.starts_with("0x") || text.starts_with("0X"))text.remove_prefix(2);
                    const auto parsed=std::from_chars(text.data(),text.data()+text.size(),output,16);
                    return !text.empty() && parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size();
                };
                std::uint64_t begin{},end{};
                if(!hex(item.substr(0,dash),begin) || !hex(item.substr(dash+1),end) || begin>=end)return Settings{};
                result.ranges[result.count++]={begin,end};
                if(comma==ranges.npos)break;
                ranges.remove_prefix(comma+1);if(ranges.empty())return Settings{};
            }
        }
        result.limit=limit;return result;
    }();
    if(!settings.limit)return;
    if(settings.count && std::none_of(settings.ranges.begin(),settings.ranges.begin()+settings.count,
        [&](const auto& range){return origin>=range.first && origin<range.second;}))return;
    try {
        using Key=std::tuple<std::uint32_t,std::uint64_t,std::uint64_t,std::array<std::uint8_t,32>,unsigned,
                             std::array<std::uint8_t,64>,unsigned>;
        static std::mutex lock;static std::set<Key> recorded;
        const std::lock_guard guard(lock);if(recorded.size()>=settings.limit)return;
        std::array<std::uint8_t,32> bytes{};unsigned size{};
        for(;size<bytes.size() && state.rip.value<=UINT64_MAX-size;++size)try{
            const GuestAddress address{state.rip.value+size};memory.check(address,1,Access::Execute);
            bytes[size]=static_cast<std::uint8_t>(memory.load(address,8));
        }catch(const MemoryFault&){break;}
        // handler 可以把 RIP 移到小型 trampoline；同時保存原故障位置的
        // 有界可執行前綴，避免將稍後重新加密的內容誤認為續行當下的指令。
        std::array<std::uint8_t,64> original{};unsigned original_size{};
        for(;original_size<original.size() && origin<=UINT64_MAX-original_size;++original_size)try{
            const GuestAddress address{origin+original_size};memory.check(address,1,Access::Execute);
            original[original_size]=static_cast<std::uint8_t>(memory.load(address,8));
        }catch(const MemoryFault&){break;}
        if(!size || !recorded.emplace(code,origin,state.rip.value,bytes,size,original,original_size).second)return;
        std::array<char,65> hex{};constexpr char digits[]="0123456789abcdef";
        for(unsigned i=0;i<size;++i){hex[2*i]=digits[bytes[i]>>4];hex[2*i+1]=digits[bytes[i]&15];}
        std::array<char,129> original_hex{};
        for(unsigned i=0;i<original_size;++i){original_hex[2*i]=digits[original[i]>>4];original_hex[2*i+1]=digits[original[i]&15];}
        // 暫存器來自即將恢復的 CONTEXT；同一快照仍只記第一次，並非完整呼叫序列。
        std::fprintf(stderr,"[handler_resume_instruction] pid=%llu thread=%llu code=%08x origin=%llx rip=%llx bytes=%s origin_bytes=%s rax=%llx rcx=%llx rdx=%llx r8=%llx r9=%llx rsp=%llx flags=%llx\n",
            static_cast<unsigned long long>(pid),static_cast<unsigned long long>(thread),code,
            static_cast<unsigned long long>(origin),static_cast<unsigned long long>(state.rip.value),hex.data(),original_hex.data(),
            static_cast<unsigned long long>(state.reg(Gpr::Rax)),static_cast<unsigned long long>(state.reg(Gpr::Rcx)),
            static_cast<unsigned long long>(state.reg(Gpr::Rdx)),static_cast<unsigned long long>(state.reg(Gpr::R8)),
            static_cast<unsigned long long>(state.reg(Gpr::R9)),static_cast<unsigned long long>(state.reg(Gpr::Rsp)),
            static_cast<unsigned long long>(state.rflags));
    }catch(...){/* 診斷不得改變 CONTEXT、記憶體或例外結果。 */}
}
}
namespace {
void trace_fault_memory(const GuestState& state,const GuestMemory& memory,std::uint64_t pid,std::uint64_t thread,bool terminal=false) noexcept {
    if(!std::getenv("X64ARM_TRACE_FAULT_MEMORY"))return;
    static std::atomic<unsigned> samples{};
    const auto sample=samples.fetch_add(1,std::memory_order_relaxed);if(sample>=16 && !terminal)return;
    try{
        constexpr std::array registers{Gpr::Rax,Gpr::Rcx,Gpr::Rdx,Gpr::Rbx,Gpr::Rsp,Gpr::Rbp,Gpr::Rsi,Gpr::Rdi,
            Gpr::R8,Gpr::R9,Gpr::R10,Gpr::R11,Gpr::R12,Gpr::R13,Gpr::R14,Gpr::R15};
        constexpr std::array names{"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"};
        std::ostringstream out;out<<"[fault_context] pid="<<pid<<" thread="<<thread<<" sample="<<sample
            <<" terminal="<<terminal<<" rip=0x"<<std::hex<<state.rip.value<<" rflags=0x"<<state.rflags<<'\n';
        out<<"[fault_instruction] begin=0x"<<state.rip.value;
        for(unsigned i=0;i<32 && state.rip.value<=UINT64_MAX-i;++i)try{out<<' '<<memory.load(GuestAddress{state.rip.value+i},8);}catch(const MemoryFault&){out<<" unreadable";break;}
        out<<'\n';
        if(terminal)try{
            const auto pc=memory.load(GuestAddress{state.reg(Gpr::Rsp)},memory.execution_mode()==ExecutionMode::X86?32:64);
            if(pc>=32){out<<"[fault_return_site] begin=0x"<<pc-32;
                for(unsigned i=0;i<64;++i)try{out<<' '<<memory.load(GuestAddress{pc-32+i},8);}catch(const MemoryFault&){out<<" unreadable";break;}
                out<<'\n';}
        }catch(const MemoryFault&){}
        const bool regions=sample<4 && std::getenv("X64ARM_TRACE_FAULT_REGIONS");
        const bool pointers=sample<4 && std::getenv("X64ARM_TRACE_FAULT_POINTERS");
        const bool pages=sample<2 && std::getenv("X64ARM_TRACE_FAULT_PAGES");
        struct Word {std::uint64_t address,value;};
        std::array<Word,128> roots{};std::size_t root_count=0;
        std::array<std::uint64_t,16> recorded_regions{};std::size_t recorded_count=0;
        for(std::size_t n=0;n<registers.size();++n){
            const auto value=state.reg(registers[n]);const auto aligned=value&~UINT64_C(7);
            const auto mapping=memory.query(GuestAddress{value});
            // 位址恰在映射開頭時，不因前方 16 bytes 不可讀而遺失有效資料。
            const auto begin=std::max(aligned>=16?aligned-16:0,mapping?mapping->base.value:0);
            out<<"[fault_memory] "<<names[n]<<"=0x"<<value<<" begin=0x"<<begin;
            // 每個暫存器預設讀取 64 bytes（X64ARM_TRACE_FAULT_SPAN=<位元組> 可放寬到 1024，用來看出錯物件的完整欄位）；
            // 逐字核對，以保留映射尾端的有效前綴。
            static const unsigned words=[] {const auto* value=std::getenv("X64ARM_TRACE_FAULT_SPAN");
                const auto bytes=value?std::strtoul(value,nullptr,10):64UL;return static_cast<unsigned>(std::clamp(bytes,8UL,1024UL)/8);}();
            for(unsigned i=0;i<words;++i){
                if(begin>UINT64_MAX-i*8U-7U){out<<" unreadable";break;}
                try{const auto word=memory.load(GuestAddress{begin+i*8},64);out<<" 0x"<<word;
                    if(pointers && root_count<roots.size())roots[root_count++]={begin+i*8,word};}
                catch(const MemoryFault&){out<<" unreadable";break;}
            }
            out<<'\n';
            if(!regions || !mapping)continue;
            out<<"[fault_mapping] "<<names[n]<<" base=0x"<<mapping->base.value<<" size=0x"<<mapping->size
                <<" permissions=0x"<<static_cast<unsigned>(mapping->permissions)<<'\n';
            if(std::find(recorded_regions.begin(),recorded_regions.begin()+recorded_count,mapping->base.value)!=
               recorded_regions.begin()+recorded_count)continue;
            recorded_regions[recorded_count++]=mapping->base.value;
            // 額外開啟才保存每個不同映射的前兩個客體頁；最多 16 個映射、4 次故障。
            // 只讀共用記憶體介面，不更動客體資料、頁面權限或例外處理結果。
            const auto bytes=std::min<std::size_t>(mapping->size,8192)&~std::size_t{7};
            for(std::size_t offset=0;offset<bytes;offset+=64){
                out<<"[fault_region] begin=0x"<<mapping->base.value+offset;
                bool readable=true;
                for(std::size_t i=offset;i<std::min(bytes,offset+64);i+=8){
                    try{const auto word=memory.load(GuestAddress{mapping->base.value+i},64);out<<" 0x"<<word;}
                    catch(const MemoryFault&){out<<" unreadable";readable=false;break;}
                }
                out<<'\n';if(!readable)break;
            }
        }
        if(pages){
            // 只在故障時讀取暫存器所在的 16 KiB 視窗及前方 16 bytes，涵蓋頁界前的標頭。
            // 每次最多 16 個不同視窗、全程序最多兩次；限制在原映射，不改權限或客體資料。
            std::array<std::uint64_t,16> starts{};std::size_t count=0;
            for(const auto reg:registers){
                const auto value=state.reg(reg);const auto mapping=memory.query(GuestAddress{value});
                if(!mapping)continue;
                const auto window=value&~UINT64_C(16383);
                const auto begin=std::max(window>=16?window-16:0,mapping->base.value);
                const auto end=std::min(window<=UINT64_MAX-16384?window+16384:UINT64_MAX,
                    mapping->base.value+mapping->size);
                if(end<=begin || end-begin<8 ||
                   std::find(starts.begin(),starts.begin()+count,begin)!=starts.begin()+count)continue;
                starts[count++]=begin;
                detail::trace_fault_memory_views(out,memory,GuestAddress{value},"exception");
                for(auto address=begin;end-address>=8;){
                    out<<"[fault_page] begin=0x"<<address;
                    bool readable=true;
                    for(unsigned i=0;i<8 && end-address>=8;++i,address+=8){
                        try{const auto word=memory.load(GuestAddress{address},64);out<<" 0x"<<word;}
                        catch(const MemoryFault&){out<<" unreadable";readable=false;break;}
                    }
                    out<<'\n';if(!readable)break;
                }
            }
        }
        if(pointers){
            // 故障時才沿暫存器鄰近資料追一層指標，保留中間物件；不遞迴遍歷整個 heap。
            // 同時觀察完整指標與以 4 GiB 對齊基址表示的壓縮指標。基址須來自實際暫存器且已映射，
            // 候選目標也須已映射；這只是診斷解讀，不改寫客體指標或加入執行特例。
            std::array<std::uint64_t,16> bases{};std::size_t base_count=0;
            for(const auto reg:registers){
                const auto base=state.reg(reg)&~UINT64_C(0xffffffff);
                if(!base || !memory.query(GuestAddress{base}) ||
                   std::find(bases.begin(),bases.begin()+base_count,base)!=bases.begin()+base_count)continue;
                bases[base_count++]=base;
            }
            std::array<std::uint64_t,256> targets{};std::size_t target_count=0;
            const auto record=[&](std::uint64_t from,std::uint64_t value,std::uint64_t base){
                if(target_count==targets.size())return;
                const auto aligned=value&~UINT64_C(7);
                if(std::find(targets.begin(),targets.begin()+target_count,aligned)!=targets.begin()+target_count)return;
                const auto mapping=memory.query(GuestAddress{value});if(!mapping)return;
                targets[target_count++]=aligned;
                const auto begin=std::max(aligned>=16?aligned-16:0,mapping->base.value);
                out<<"[fault_pointer] from=0x"<<from<<" value=0x"<<value<<" base=0x"<<base<<" begin=0x"<<begin;
                for(unsigned i=0;i<8;++i){
                    if(begin>UINT64_MAX-i*8U-7U){out<<" unreadable";break;}
                    try{const auto word=memory.load(GuestAddress{begin+i*8},64);out<<" 0x"<<word;}
                    catch(const MemoryFault&){out<<" unreadable";break;}
                }
                out<<'\n';
            };
            for(std::size_t i=0;i<root_count;++i)record(roots[i].address,roots[i].value,0);
            for(std::size_t i=0;i<root_count;++i)for(unsigned half=0;half<2;++half){
                const auto offset=static_cast<std::uint32_t>(roots[i].value>>(half*32));
                if(!offset)continue;
                for(std::size_t j=0;j<base_count;++j)record(roots[i].address+half*4,bases[j]|offset,bases[j]);
            }
        }
        std::cerr<<out.str();
    }catch(...){/* 診斷失敗不得取代原本的客體例外。 */}
}
constexpr std::array jump_registers{Gpr::Rbx, Gpr::Rsp, Gpr::Rbp, Gpr::Rsi, Gpr::Rdi, Gpr::R12, Gpr::R13, Gpr::R14, Gpr::R15};
GuestState read_jump_buffer(const GuestMemory& memory, std::uint64_t address, const GuestState& state, std::uint32_t value) {
    memory.check(GuestAddress{address}, 256, Access::Read);
    if(address%16)throw HostCallFault("Windows x64 jmp_buf 必須對齊 16 bytes");
    auto restored=state;
    for(std::size_t i=0;i<jump_registers.size();++i)restored.reg(jump_registers[i])=memory.load(GuestAddress{address+8+i*8},64);
    restored.rip=GuestAddress{memory.load(GuestAddress{address+80},64)};
    restored.mxcsr=static_cast<std::uint32_t>(memory.load(GuestAddress{address+88},32));
    if(restored.mxcsr&0xffff0000U)throw HostCallFault("jmp_buf 包含無效 MXCSR 保留位元");
    restored.x87_control=static_cast<std::uint16_t>(memory.load(GuestAddress{address+92},16));
    restored.x87_status=static_cast<std::uint16_t>(restored.x87_status&~0x80ffU);
    for(std::size_t i=6;i<16;++i)memory.read(GuestAddress{address+96+(i-6)*16},restored.xmm[i]);
    restored.reg(Gpr::Rax)=value?value:1;
    memory.check(restored.rip,1,Access::Execute);
    const auto sp=restored.reg(Gpr::Rsp);
    if(sp%16 || sp<memory.load(GuestAddress{state.gs_base+16},64) || sp>=memory.load(GuestAddress{state.gs_base+8},64))throw HostCallFault("longjmp 目標不在目前執行緒堆疊內");
    memory.check(GuestAddress{sp},8,Access::Read);
    return restored;
}
}
// RtlRestoreContext 的 STATUS_LONGJUMP 路徑共用同一個 jmp_buf 讀取。
GuestState restore_jump_buffer(const GuestMemory& memory,std::uint64_t address,const GuestState& state,std::uint32_t value){return read_jump_buffer(memory,address,state,value);}
bool WindowsServices::dispatch_cpu_trap(GuestState& state,GuestMemory& memory,std::uint32_t code,unsigned length){
    // CPU 保存 trap 後的 RIP；Windows breakpoint 的 EXCEPTION_RECORD／CONTEXT 指向 CC 本身。
    if(code==0x80000003U && length)state.rip.value=(state.rip.value-1)&(x86_?UINT32_MAX:UINT64_MAX);
    return dispatch_cpu_exception(state,memory,code);
}
bool WindowsServices::dispatch_cpu_exception(GuestState& state, GuestMemory& memory, std::uint32_t code) {
    d3d11_stream_quiesced();
    std::vector<std::uint64_t> parameters;
    // INT3 的 EXCEPTION_RECORD 與 Windows 相同帶一個參數 BREAKPOINT_BREAK（0）。
    if(code==0x80000003U)parameters={0};
    if(is_simd_fp_fault(state,memory,code)){
        parameters={0,state.mxcsr};
        if(x86_){
            const bool precomputation=code==0xc000008dU || code==0xc000008eU || code==0xc0000090U;
            code=precomputation?0xc00002b5U:0xc00002b4U;
        }
    }
    trace_cpu_fault_instruction(state,memory,code,process_id(),threads_.current);
    trace_fault_memory(state,memory,process_id(),threads_.current);
    // 核心驅動映像內的特權 I/O 指令由虛擬平台模擬後續跑；未模擬者仍依 #GP 交給例外處理。
    if(code==0xc0000096U && emulate_kernel_instruction(state,memory))return true;
    prune_x86_exception_callbacks(state,memory);
    if(emit_debug_event(state,memory,debugger::Exception{code,0,0,state.rip.value,parameters,true})==debugger::handled)return true;
    if(!x86_ && runtime_.modules.contains("ntdll.dll")){
        begin_exception(state,memory,code,0,parameters);enter_user_exception(state,memory);return true;
    }
    const bool module_functions=std::any_of(runtime_.loaded_modules.begin(),runtime_.loaded_modules.end(),[](const auto& entry){return !entry.second.image.functions.empty();}) ||
        std::any_of(runtime_.dynamic_function_tables.begin(),runtime_.dynamic_function_tables.end(),[](const auto& entry){return entry.count!=0 || entry.callback;});
    const bool etw_callback=std::any_of(runtime_.callbacks.begin(),runtime_.callbacks.end(),[](const auto& frame){return frame.continuation==Continuation::EtwProcess;});
    if (!runtime_.image.base || (!etw_callback && runtime_.image.functions.empty() && !module_functions && (!x86_ || memory.load(GuestAddress{state.fs_base},32)==UINT32_MAX) && exceptions_.vectors.empty() && !runtime_.unhandled_filter)) {
        if(!debugger_attached())return false;
        // 仍走既有例外終止 continuation，最後機會遭拒後必須交付退出事件並結束 guest，
        // 不可只回到 decoder 的 InvalidInstruction 停止原因。
        begin_exception(state,memory,code,0,parameters);exceptions_.stack.back().stage=ExceptionStage::Unhandled;return true;
    }
    begin_exception(state, memory, code, 0, parameters); return true;
}
bool WindowsServices::dispatch_fault(GuestState& state, GuestMemory& memory, const MemoryFault& fault) {
    d3d11_stream_quiesced();
    trace_fault_memory(state,memory,process_id(),threads_.current);
    struct Refresh { WindowsServices& self;GuestMemory& memory;~Refresh(){self.refresh_guard_table(memory);} } refresh{*this,memory};
    prune_x86_exception_callbacks(state,memory);
    if (!runtime_.image.base) return false;
    if(exception_trace_faults())std::cerr<<"[fault] rip=0x"<<std::hex<<state.rip.value<<" address=0x"<<fault.address.value<<" access="<<static_cast<unsigned>(fault.access)
        <<" teb=0x"<<(x86_?state.fs_base:state.gs_base)<<" rax=0x"<<state.reg(Gpr::Rax)<<" rbx=0x"<<state.reg(Gpr::Rbx)<<" rcx=0x"<<state.reg(Gpr::Rcx)<<" rdx=0x"<<state.reg(Gpr::Rdx)
        <<" rsi=0x"<<state.reg(Gpr::Rsi)<<" rdi=0x"<<state.reg(Gpr::Rdi)<<" r8=0x"<<state.reg(Gpr::R8)<<" rsp=0x"<<state.reg(Gpr::Rsp)<<std::dec<<'\n';
    if(exception_trace_faults()){
        // 堆疊前 24 個指標寬的值：沒有符號時用來找呼叫者。
        std::cerr<<"[fault_stack]"<<std::hex;
        for(unsigned i=0;i<24;++i)try{std::cerr<<" 0x"<<memory.load(GuestAddress{state.reg(Gpr::Rsp)+i*(x86_?4U:8U)},x86_?32:64);}catch(const std::exception&){break;}
        std::cerr<<" below:";
        for(unsigned i=16;i>=1;--i)try{std::cerr<<" 0x"<<memory.load(GuestAddress{state.reg(Gpr::Rsp)-i*(x86_?4U:8U)},x86_?32:64);}catch(const std::exception&){break;}
        std::cerr<<" code:";
        for(unsigned i=0;i<32;++i)try{std::cerr<<' '<<memory.load(GuestAddress{fault.address.value+i},8);}catch(const std::exception&){std::cerr<<" (不可讀)";break;}
        std::cerr<<std::dec<<'\n';
        // X64ARM_TRACE_FAULT_PEEK=<十六進位位址,…>：故障時順便列出這些客體位址的 32 位元值。
        if(const char* peek=std::getenv("X64ARM_TRACE_FAULT_PEEK")){
            std::cerr<<"[fault_peek]"<<std::hex;
            for(const char* cursor=peek;*cursor;){char* next=nullptr;const auto address=std::strtoull(cursor,&next,16);if(next==cursor)break;
                try{const auto value=memory.load(GuestAddress{address},32);std::cerr<<" 0x"<<address<<"=0x"<<value;
                    if(const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,GuestAddress{value}))std::cerr<<'('<<descriptor->family<<'!'<<descriptor->symbol<<" args="<<std::dec<<static_cast<unsigned>(descriptor->arguments)<<std::hex<<')';}catch(const std::exception&){std::cerr<<" 0x"<<address<<"=?";}
                cursor=*next==','?next+1:next;}
            std::cerr<<std::dec<<'\n';
        }
        // X64ARM_TRACE_FAULT_MEMORY：故障當下依 windows_trace_peek.hpp 的格式讀出暫存器、指標鏈與程式碼。
        if(const char* spec=std::getenv("X64ARM_TRACE_FAULT_MEMORY"))detail::trace_memory_peek("fault_memory",state,memory,spec);
    }
    if(release_stack_guard(state,memory,fault.address.value)){
        constexpr std::uint32_t overflow=0xc00000fdU;
        if(emit_debug_event(state,memory,debugger::Exception{overflow,0,0,state.rip.value,{},true})==debugger::handled)return true;
        begin_exception(state,memory,overflow,0,{});enter_user_exception(state,memory);return true;
    }
    const std::array<std::uint64_t, 2> parameters{fault.access == Access::Write ? 1U : fault.access == Access::Execute ? 8U : 0U, fault.address.value};
    auto code=0xc0000005U;const auto page=fault.address.value&~UINT64_C(4095);
    if(auto protection=runtime_.virtual_page_protections.find(page);protection!=runtime_.virtual_page_protections.end() && (protection->second.mode&0x100U)){
        const auto mode=protection->second.mode&~0x100U;
        const Permissions access=mode==2?1:mode==4 || mode==8?3:mode==16 || mode==32?5:7; // PAGE_EXECUTE 實際可讀（與 VirtualProtect 相同）
        if(mode==8 || mode==128)memory.make_copy_on_write(GuestAddress{page},4096,access);else memory.protect(GuestAddress{page},4096,access);
        detail::arm_write_watch(runtime_,memory,page,page+4096);
        protection->second.mode=mode;code=0x80000001U;
    }
    if(emit_debug_event(state,memory,debugger::Exception{code,0,0,state.rip.value,{parameters.begin(),parameters.end()},true})==debugger::handled)return true;
    begin_exception(state, memory, code, 0, parameters);enter_user_exception(state,memory);return true;
}
bool WindowsServices::enter_user_exception(GuestState& state,GuestMemory& memory){
    if(x86_ || exceptions_.stack.empty())return false;
    const auto module=runtime_.modules.find("ntdll.dll");if(module==runtime_.modules.end())return false;
    const auto* image=module_image(module->second);if(!image)return false;
    const auto name=image->export_names.find("KiUserExceptionDispatcher");if(name==image->export_names.end())return false;
    const auto entry=image->base+image->export_ordinals.at(name->second);
    auto& dispatch=exceptions_.stack.back();const auto& origin=dispatch.original;
    // CONTEXT(0x4d0)、EXCEPTION_RECORD(0x98)、對齊欄位及 MACHINE_FRAME(0x28)。
    constexpr std::uint64_t frame_size=0x598;
    if(origin.reg(Gpr::Rsp)<frame_size)return false;
    const auto stack=(origin.reg(Gpr::Rsp)-frame_size)&~UINT64_C(15);
    // 堆疊耗盡時仍保留既有 emergency arena 的派送，不再遞迴觸發相同 guard fault。
    try{memory.check(GuestAddress{stack},frame_size,Access::Write);}catch(const MemoryFault&){return false;}
    memory.write(GuestAddress{stack},std::array<std::uint8_t,frame_size>{});
    write_context(memory,stack,origin);
    std::array<std::uint8_t,0x98> record{};memory.read(GuestAddress{dispatch.record},record);memory.write(GuestAddress{stack+0x4d0},record);
    memory.store(GuestAddress{stack+0x570},64,origin.rip.value);memory.store(GuestAddress{stack+0x578},64,0x33);
    memory.store(GuestAddress{stack+0x580},64,memory.load(GuestAddress{stack+0x44},32));
    memory.store(GuestAddress{stack+0x588},64,origin.reg(Gpr::Rsp));memory.store(GuestAddress{stack+0x590},64,0x2b);
    dispatch.native_stack=stack;dispatch.native_entry=entry;
    state=origin;state.reg(Gpr::Rsp)=stack;state.reg(Gpr::Rcx)=stack;state.reg(Gpr::Rdx)=stack+0x4d0;state.rip=GuestAddress{entry};
    state.rflags&=~UINT64_C(0x100); // KiUserExceptionDispatcher 以清除 TF 的狀態執行；CONTEXT 保留原值。
    enter_process_instrumentation(state);
    return true;
}
std::optional<std::uint32_t> WindowsServices::finish_user_exception_entry(GuestState& state,GuestMemory& memory){
    if(x86_)throw HostCallFault("KiUserExceptionDispatcher 需要 x64 核心堆疊 ABI");
    const auto stack=state.reg(Gpr::Rsp);memory.check(GuestAddress{stack},0x598,Access::Read);
    const auto count=memory.load(GuestAddress{stack+0x4d0+24},32);if(count>15)throw HostCallFault("使用者例外紀錄參數超過上限");
    // 入口也可由客體以標準框架直接轉入；共用同一套 VEH／SEH 狀態，不假造成功。
    if(exceptions_.stack.empty() || exceptions_.stack.back().native_stack!=stack){
        auto origin=read_context(memory,stack,state);std::vector<std::uint64_t> parameters;
        for(unsigned i=0;i<count;++i)parameters.push_back(memory.load(GuestAddress{stack+0x4d0+32+i*8},64));
        begin_exception(origin,memory,static_cast<std::uint32_t>(memory.load(GuestAddress{stack+0x4d0},32)),static_cast<std::uint32_t>(memory.load(GuestAddress{stack+0x4d0+4},32)),parameters);
    }
    auto& dispatch=exceptions_.stack.back();
    std::array<std::uint8_t,0x4d0> context{};memory.read(GuestAddress{stack},context);memory.write(GuestAddress{dispatch.context},context);
    std::array<std::uint8_t,0x98> record{};memory.read(GuestAddress{stack+0x4d0},record);memory.write(GuestAddress{dispatch.record},record);
    dispatch.code=static_cast<std::uint32_t>(memory.load(GuestAddress{dispatch.record},32));dispatch.flags=static_cast<std::uint32_t>(memory.load(GuestAddress{dispatch.record+4},32));
    dispatch.original=read_context(memory,dispatch.context,dispatch.original);dispatch.walk=dispatch.original;
    dispatch.native_stack=0;dispatch.native_entry=0;state=dispatch.original;state.rip=exception_entry_;
    return advance_exception(state,memory);
}
void WindowsServices::begin_exception(GuestState& state, GuestMemory& memory, std::uint32_t code, std::uint32_t flags_value, std::span<const std::uint64_t> parameters) {
    if(exception_trace_faults())std::cerr<<"[exception] thread="<<threads_.current<<" code=0x"<<std::hex<<code<<" rip=0x"<<state.rip.value<<" rsp=0x"<<state.reg(Gpr::Rsp)<<std::dec<<'\n';
    if(std::getenv("X64ARM_TRACE_EXCEPTION_STACK"))for(unsigned slot=0;slot<4096;++slot){
        const auto stack=state.reg(Gpr::Rsp);const auto unit=x86_?4U:8U;if(stack>UINT64_MAX-slot*unit)break;
        try{const auto target=memory.load(GuestAddress{stack+slot*unit},static_cast<std::uint8_t>(unit*8));const auto mapping=memory.query(GuestAddress{target});
            if(mapping && (mapping->permissions&permission(Access::Execute)) && module_image(target,true))std::cerr<<"[exception_stack_candidate] offset="<<slot*unit<<" code=0x"<<std::hex<<target<<std::dec<<'\n';
        }catch(const MemoryFault&){break;}
    }
    // 新例外起點已在某些回呼框架之上：那些回呼（含其派送）已被客體自行續行跨過，先比照 NtContinue 結束它們，不能累積成巢狀例外。
    if(!runtime_.callbacks.empty()){
        const auto origin=state;
        const auto stack=callback_stack::throw_position(runtime_.callbacks.back(),x86_,origin.reg(Gpr::Rsp),origin.rip==callback_return_);
        abandon_callbacks_above(state,memory,stack);state=origin;
    }
    if (exceptions_.stack.size() >= 16 || parameters.size() > 15) {
        // 診斷：列出仍在作用中的派送（代碼、起點、階段、回呼深度），以辨識未隨續行結束的派送。
        for(std::size_t i=0;i<exceptions_.stack.size();++i){const auto& item=exceptions_.stack[i];
            std::fprintf(stderr,"[exception_depth] slot=%zu code=%#x rip=%#llx rsp=%#llx stage=%u callback_depth=%zu native_stack=%#llx callbacks_now=%zu new_code=%#x new_rsp=%#llx\n",i,item.code,
                static_cast<unsigned long long>(item.original.rip.value),static_cast<unsigned long long>(item.original.reg(Gpr::Rsp)),static_cast<unsigned>(item.stage),item.callback_depth,
                static_cast<unsigned long long>(item.native_stack),runtime_.callbacks.size(),code,static_cast<unsigned long long>(state.reg(Gpr::Rsp)));}
        throw HostCallFault("例外巢狀深度或參數數目超過上限");
    }
    auto area=exception_base_.value;
    if(!threads_.items.empty()){
        auto& thread=threads_.items.at(threads_.current);area=thread.exception_area;
        if(thread.fiber){
            auto& fiber=threads_.fibers.at(thread.fiber);
            if(!fiber.msvc_exception_area){fiber.msvc_exception_area=allocate_heap(memory,0x20000);if(!fiber.msvc_exception_area)throw std::bad_alloc{};}
            area=fiber.msvc_exception_area;
        }else if(thread.msvc_exception_area)area=thread.msvc_exception_area;
    }
    // 重拋時物件可能仍位於已離開 catch 的 arena；依實際紀錄／物件引用選擇空槽。
    std::array<bool,16> occupied{};const auto pin=[&](std::uint64_t address){if(address>=area && address-area<0x20000)occupied[(address-area)/8192]=true;};
    for(const auto& item:exceptions_.stack){pin(item.record);pin(item.context);if(item.code==0xe06d7363U && memory.load(GuestAddress{item.record+(x86_?16U:24U)},32)>=3)pin(memory.load(GuestAddress{item.record+(x86_?24U:40U)},x86_?32:64));}
    if(code==0xe06d7363U && parameters.size()>=3)pin(parameters[1]);
    const auto available=std::find(occupied.begin(),occupied.end(),false);if(available==occupied.end())throw HostCallFault("作用中例外物件已用完 arena");
    const auto base=area+static_cast<std::uint64_t>(available-occupied.begin())*8192;
    ExceptionDispatch dispatch;
    dispatch.original = state; dispatch.walk = state; dispatch.code = code; dispatch.flags = flags_value;
    dispatch.record = base; dispatch.context = base + 0x100; dispatch.pointers = base + 0x700;
    dispatch.dispatcher = base + 0x800; dispatch.walk_context = base + 0x1000;
    dispatch.callback_depth = runtime_.callbacks.size();
    if(x86_)dispatch.x86_next=static_cast<std::uint32_t>(memory.load(GuestAddress{state.fs_base},32));
    dispatch.walk_callback_depth=dispatch.callback_depth;dispatch.walk_exception_depth=exceptions_.stack.size();
    for (const auto& item : exceptions_.vectors) dispatch.vectors.push_back(item.second);
    memory.write(GuestAddress{base}, std::array<std::uint8_t, 8192>{});
    memory.store(GuestAddress{base}, 32, code); memory.store(GuestAddress{base + 4}, 32, flags_value);
    const std::uint8_t bits=x86_?32:64;const unsigned unit=bits/8;
    memory.store(GuestAddress{base+(x86_?12:16)},bits,state.rip.value);memory.store(GuestAddress{base+(x86_?16:24)},32,parameters.size());
    for(std::size_t i=0;i<parameters.size();++i)memory.store(GuestAddress{base+(x86_?20:32)+i*unit},bits,parameters[i]);
    write_context(memory, dispatch.context, state);
    memory.store(GuestAddress{dispatch.pointers},bits,dispatch.record);memory.store(GuestAddress{dispatch.pointers+unit},bits,dispatch.context);
    exceptions_.stack.reserve(16);
    if(code==0xe06d7363U && parameters.size()>=3)for(auto& outer:exceptions_.stack)if(outer.msvc_owned_object && outer.msvc_owned_object==parameters[1]){dispatch.msvc_owned_object=outer.msvc_owned_object;outer.msvc_owned_object=0;break;}
    exceptions_.stack.push_back(std::move(dispatch));sync_msvc_uncaught(memory); state.rip = exception_entry_;
    // CPU 進入例外處理時清除 TF：派送與處理常式不單步，CONTEXT 保留原值，續行時恢復。
    state.rflags&=~UINT64_C(0x100);
}
std::optional<bool> WindowsServices::append_exception_frame(GuestState& state,GuestMemory& memory, ExceptionDispatch& dispatch) {
    // 準備回呼內的巢狀例外可跨越核心建立的框架，從原 CONTEXT 繼續搜尋。
    if(!x86_)for(std::size_t i=exceptions_.stack.size();i>0;--i){const auto& outer=exceptions_.stack[i-1];
        if(&outer!=&dispatch && outer.native_stack && dispatch.walk.rip.value>=outer.native_entry && dispatch.walk.rip.value<outer.native_entry+32 && dispatch.walk.reg(Gpr::Rsp)==outer.native_stack){
            dispatch.walk=read_context(memory,outer.native_stack,outer.original);dispatch.unwound=false; // 框架上的 CONTEXT 是例外點本身，不是返回位址。
            dispatch.walk_exception_depth=i-1;dispatch.walk_callback_depth=outer.callback_depth;break;
        }
    }
    // 沒有宿主派送狀態的 KiUserExceptionDispatcher 框架（worker 在派送器被攔截時本地轉入，或客體自行建立框架轉入）：攔截程式經準備回呼
    // 被呼叫時返回位置在匯出樁內、RSP 正是框架。與 Windows 依 MACHINE_FRAME 展開相同，從框架上的 CONTEXT 繼續（不算一格框架）。
    if(!x86_ && dispatch.walk.rip.value)if(const auto module=runtime_.modules.find("ntdll.dll");module!=runtime_.modules.end())
        if(const auto* image=module_image(module->second))if(const auto name=image->export_names.find("KiUserExceptionDispatcher");name!=image->export_names.end()){
            const auto entry=image->base+image->export_ordinals.at(name->second);
            try{
                if(dispatch.walk.rip.value-entry<32 && detail::vectored_fast::user_frame_at(memory,dispatch.walk.reg(Gpr::Rsp))){
                    dispatch.walk=read_context(memory,dispatch.walk.reg(Gpr::Rsp),dispatch.walk);dispatch.unwound=false;
                }
            }catch(const MemoryFault&){}
        }
    // 診斷：堆疊走訪失敗會結束程序，丟出前印一次例外來源、MSVC C++ 例外的型別與訊息、已走過的框架（模組＋偏移）
    // 與失敗位置之上的返回位址候選；訊息在堆積、框架在堆疊，程序結束後無法取回。
    const auto walk_failure=[&](const char* reason){
        const auto where=[&](std::uint64_t address){const auto* image=module_image(address,true);
            char text[400];std::snprintf(text,sizeof text,"%s+0x%llx",image?utf16_to_utf8(image->path).c_str():"?",static_cast<unsigned long long>(image?address-image->base:address));return std::string(text);};
        const unsigned unit=x86_?4U:8U;
        std::fprintf(stderr,"[exception_walk_failure] pid=%u thread=%llu code=0x%x rip=%s rsp=0x%llx walk_rip=0x%llx walk_rsp=0x%llx callback_depth=%zu callbacks=%zu frames=%zu 原因=%s\n",process_id(),
            static_cast<unsigned long long>(threads_.current),dispatch.code,where(dispatch.original.rip.value).c_str(),static_cast<unsigned long long>(dispatch.original.reg(Gpr::Rsp)),
            static_cast<unsigned long long>(dispatch.walk.rip.value),static_cast<unsigned long long>(dispatch.walk.reg(Gpr::Rsp)),dispatch.walk_callback_depth,runtime_.callbacks.size(),dispatch.frames.size(),reason);
        if(dispatch.code==0xe06d7363U)try{
            const auto parameter=[&](unsigned i){return memory.load(GuestAddress{dispatch.record+(x86_?20:32)+i*unit},static_cast<std::uint8_t>(unit*8));};
            const auto text=[&](std::uint64_t p,std::size_t limit){std::string value;
                for(std::size_t i=0;i<limit;++i){const auto c=static_cast<char>(memory.load(GuestAddress{p+i},8));if(!c)break;value.push_back(c>=0x20 && c<0x7f?c:'?');}return value;};
            const auto object=parameter(1),info=parameter(2),base=x86_?0:parameter(3);
            if(info){const auto array=base+memory.load(GuestAddress{info+12},32);
                if(memory.load(GuestAddress{array},32)){const auto catchable=base+memory.load(GuestAddress{array+4},32);
                    std::fprintf(stderr,"[exception_walk_cxx] type=%s\n",text(base+memory.load(GuestAddress{catchable+4},32)+2*unit,160).c_str());}}
            if(object)if(const auto message=memory.load(GuestAddress{object+unit},static_cast<std::uint8_t>(unit*8)))
                std::fprintf(stderr,"[exception_walk_cxx] what=%s\n",text(message,240).c_str());
        }catch(const MemoryFault&){}
        for(std::size_t i=0;i<dispatch.frames.size() && i<64;++i)
            std::fprintf(stderr,"[exception_walk_frame] %zu %s rsp=0x%llx\n",i,where(dispatch.frames[i].pc).c_str(),static_cast<unsigned long long>(dispatch.frames[i].context.reg(Gpr::Rsp)));
        if(!x86_)trace_exception_api_context(dispatch,memory,where,[&](GuestAddress entry){return handles(entry)?std::string(name(entry)):where(entry.value);},[&](std::uint64_t value){return module_image(value,true)!=nullptr;});
        unsigned shown=0;
        for(unsigned slot=0;slot<1024 && shown<16;++slot)try{
            const auto target=memory.load(GuestAddress{dispatch.walk.reg(Gpr::Rsp)+slot*unit},static_cast<std::uint8_t>(unit*8));
            if(module_image(target,true) || handles(GuestAddress{target})){++shown;std::fprintf(stderr,"[exception_walk_stack] offset=0x%x %s\n",slot*unit,where(target).c_str());}
        }catch(const MemoryFault&){break;}
    };
    // 推入客體堆疊的系統映像返回跳板（callback_return_sites.hpp）對應回引擎入口，沿用既有框架契約。
    const auto normalize=[&]{dispatch.walk.rip=GuestAddress{callback_return_sites::internal(x86_,dispatch.walk.rip.value)};return true;};
    while(normalize() && handles(dispatch.walk.rip)) {
        // worker 本地派送框架（VEH +0xc0、SEH +0xd0）內的巢狀例外：與 Windows 經過 KiUserExceptionDispatcher 框架相同，
        // 從外層例外的原 CONTEXT（框架上的 CONTEXT）繼續搜尋。這些框架不留宿主狀態，不必結束任何回呼。
        if(!x86_ && (dispatch.walk.rip.value==callback_return_.value+detail::vectored_fast::return_offset ||
                     dispatch.walk.rip.value==callback_return_.value+detail::seh_fast::return_offset)){
            std::optional<std::uint64_t> origin;
            if(dispatch.walk.rip.value==callback_return_.value+detail::vectored_fast::return_offset){
                if(const auto info=detail::vectored_fast::inspect(memory,dispatch.walk,callback_return_.value))origin=info->stack;
            }else if(const auto info=detail::seh_fast::inspect(memory,dispatch.walk,callback_return_.value))origin=info->stack;
            if(!origin)throw HostCallFault("例外堆疊經過的本地派送框架不符");
            dispatch.walk=read_context(memory,*origin,dispatch.walk);dispatch.unwound=false;continue;
        }
        if(dispatch.walk.rip.value==callback_return_.value+0xe0){
            const auto& calls=threads_.items.at(threads_.current).system_calls;const auto found=std::find_if(calls.rbegin(),calls.rend(),[&](const auto& frame){return dispatch.walk.reg(Gpr::Rsp)==frame.stack+8;});
            if(found==calls.rend())throw HostCallFault("NT 系統呼叫例外框架不符");dispatch.walk.rip=GuestAddress{found->caller};continue;
        }
        // 纖程起始函式的返回位置（callback_return_+0x80，返回即以 0 結束執行緒）與執行緒起始函式的返回位置同樣是堆疊底：
        // 纖程內沒有任何框架處理的例外走到這裡，交給頂層篩選器。
        if(dispatch.walk.rip==thread_return_ || dispatch.walk.rip.value==callback_return_.value+0x80) {dispatch.walk.rip=return_sentinel;break;}
        // 一般 API gateway 在客體側沒有堆疊框架；直接呼叫或客體常式尾跳
        // 進入的記憶體故障，沿下方共用 x64 leaf unwind 讀取原返回位址。
        // 回呼、系統呼叫及執行緒入口仍使用各自已登錄的框架契約。
        if(!x86_ && detail::stub_service_index(stub_base_,dispatch.walk.rip)!=SIZE_MAX)break;
        if(dispatch.walk.rip!=callback_return_ || !dispatch.walk_callback_depth){walk_failure("主機入口沒有對應框架");throw HostCallFault("例外堆疊包含無對應框架的主機入口");}
        const auto& callback=runtime_.callbacks.at(--dispatch.walk_callback_depth);
        const auto expected=(callback.saved.reg(Gpr::Rsp)-256)&~UINT64_C(15);
        if(dispatch.walk.reg(Gpr::Rsp)!=expected){
            if(exception_trace_faults())std::cerr<<"[exception_callback] rsp=0x"<<std::hex<<dispatch.walk.reg(Gpr::Rsp)<<" expected=0x"<<expected<<" saved_rsp=0x"<<callback.saved.reg(Gpr::Rsp)<<" saved_rip=0x"<<callback.saved.rip.value<<" target=0x"<<(callback.index<callback.callbacks.size()?callback.callbacks[callback.index].target:0)<<std::dec<<" depth="<<dispatch.walk_callback_depth<<" continuation="<<static_cast<unsigned>(callback.continuation)<<'\n';
            walk_failure("callback 堆疊位置不符");throw HostCallFault("例外 callback 堆疊位置不符");
        }
        if(callback.continuation==Continuation::UnwindConsolidate && callback.unwind_target){
            // catch 內再次拋出例外時，跨過已經完成清理的框架。
            dispatch.walk=*callback.unwind_target;dispatch.walk_exception_depth=static_cast<std::size_t>(callback.value);
            dispatch.unwound=true;continue;
        }
        if(callback.continuation==Continuation::EtwProcess){dispatch.etw_thread=callback.value;dispatch.etw_callback_depth=dispatch.walk_callback_depth;
            dispatch.etw_exception_depth=callback.exception_depth;return false;}
        if(callback_protects_exception(callback,dispatch.code)){dispatch.protected_callback_depth=dispatch.walk_callback_depth;return false;}
        if((runtime_.user_mode_exception_policy&1U) && callback.index<callback.callbacks.size() && callback.callbacks[callback.index].user_mode_callback){
            dispatch.user_callback_depth=dispatch.walk_callback_depth;return false;
        }
        const bool tls_boundary=callback.index<callback.callbacks.size() && callback.callbacks[callback.index].tls_initializer;
        const bool dll_boundary=callback.index<callback.callbacks.size() && callback.callbacks[callback.index].dll_initializer;
        if(callback.continuation==Continuation::ModuleOperation || tls_boundary || dll_boundary) {
            const auto operation=runtime_.module_operations.find(callback.value);
            const bool attach=callback.continuation==Continuation::ModuleOperation && operation!=runtime_.module_operations.end() &&
                operation->second.index<operation->second.steps.size() && operation->second.steps[operation->second.index].check_result;
            if(tls_boundary || dll_boundary || attach) {
                // DLL／TLS 通知的載入器邊界不能搜尋到外層 LoadLibrary／FreeLibrary caller。
                dispatch.module_operation=callback.continuation==Continuation::ModuleOperation?callback.value:0;
                dispatch.module_continue=!attach;
                dispatch.module_callback_depth=dispatch.walk_callback_depth;
                dispatch.module_exception_depth=callback.exception_depth;
                dispatch.module_context=callback.saved;
                return false;
            }
        }
        if(callback.continuation==Continuation::MsvcCopy || callback.continuation==Continuation::MsvcUnwind || callback.continuation==Continuation::MsvcDestroy){
            // 清理函式內自行捕捉仍合法；只有逸出清理／catch 複製邊界才 terminate。
            dispatch.code=3;dispatch.unhandled_called=true;dispatch.walk.rip=return_sentinel;return false;
        }
        if(callback.continuation==Continuation::MsvcCatch && callback.exception_depth){
            const auto& parent=exceptions_.stack.at(callback.exception_depth-1);
            const auto& active=parent.frames.at(parent.target_frame);
            dispatch.walk=active.context;dispatch.walk_callback_depth=active.callback_depth;dispatch.walk_exception_depth=active.exception_depth;
            dispatch.msvc.parent=parent.msvc.parent;dispatch.msvc.function_info=parent.msvc.function_info;dispatch.msvc.rethrow_state=parent.msvc.catch_state;
            dispatch.unwound=false;
        } else if((callback.continuation==Continuation::Exception || callback.continuation==Continuation::SehFilter || callback.continuation==Continuation::SehFinally) && callback.exception_depth) {
            const auto& parent=exceptions_.stack.at(callback.exception_depth-1);
            if(parent.frames.empty())throw HostCallFault("例外 callback 沒有作用中 unwind 框架");
            const auto& active=parent.frames.at(parent.stage==ExceptionStage::Unwind?parent.index-1:parent.frames.size()-1);
            dispatch.walk=active.context;dispatch.walk_callback_depth=active.callback_depth;dispatch.walk_exception_depth=active.exception_depth;
            // finally 內再次展開時，從已離開的 scope 之後續走，不能重新執行同一個 finally。
            if(parent.stage==ExceptionStage::Unwind)dispatch.walk_scope_index=memory.load(GuestAddress{parent.dispatcher+72},32);
            dispatch.unwound=false;
        } else {
            dispatch.walk=callback.saved;dispatch.walk_exception_depth=callback.exception_depth;
            const auto operation=callback.continuation==Continuation::ModuleOperation?runtime_.module_operations.find(callback.value):runtime_.module_operations.end();
            const bool module_startup=operation!=runtime_.module_operations.end() && operation->second.startup;
            if(module_startup || callback.continuation==Continuation::Startup || callback.continuation==Continuation::Exit || callback.continuation==Continuation::ThreadExit)dispatch.walk.rip=return_sentinel;
            else WindowsCall(dispatch.walk,memory,0).return_to(dispatch.walk,0);
            dispatch.unwound=true;
        }
    }
    if(!dispatch.walk.rip.value || dispatch.walk.rip==return_sentinel)return false;
    if(dispatch.frames.size()>=256)throw HostCallFault("例外堆疊超過 256 frames");
    if(dispatch.walk.reg(Gpr::Rsp)<memory.load(GuestAddress{dispatch.walk.gs_base+16},64) || dispatch.walk.reg(Gpr::Rsp)>=memory.load(GuestAddress{dispatch.walk.gs_base+8},64))throw HostCallFault("例外堆疊超出 TEB StackLimit／StackBase");
    const auto pc=dispatch.walk.rip.value-(dispatch.unwound?1U:0U);
    const auto* callback=function_table_callback(pc);
    if(callback && (!dispatch.function_query_ready || dispatch.function_query_pc!=pc)){
        dispatch.function_query_pc=pc;dispatch.function_query_entry=0;dispatch.function_query_ready=false;
        start_callbacks(state,memory,{{callback->callback,{pc,callback->context}}},Continuation::ExceptionFunctionLookup);
        return std::nullopt;
    }
    const auto entry=callback?dispatch.function_query_entry:0;
    const auto* image=callback && !entry?nullptr:unwind_image(memory,pc,entry);
    // 未登錄的 leaf code 仍可由 return slot 展開，但不可套用其他映像的 metadata。
    static const RuntimeImage leaf_image;
    const auto unwind=virtual_unwind(memory,image?*image:leaf_image,pc,dispatch.walk,3);
    dispatch.function_query_ready=false;
    if(unwind.caller.reg(Gpr::Rsp)<=dispatch.walk.reg(Gpr::Rsp)){walk_failure("unwind 未向上推進堆疊");throw HostCallFault("例外 unwind 未向上推進堆疊");}
    // 診斷：逐框架列出查到的函式表項目、處理常式與展開後的呼叫者。
    if(exception_trace_faults())std::cerr<<"[exception_frame] index="<<dispatch.frames.size()<<" pc=0x"<<std::hex<<pc<<" rsp=0x"<<dispatch.walk.reg(Gpr::Rsp)
        <<" entry=0x"<<unwind.function_entry<<" handler=0x"<<unwind.handler<<" flags="<<unwind.handler_flags<<" establisher=0x"<<unwind.establisher
        <<" caller=0x"<<unwind.caller.rip.value<<" caller_rsp=0x"<<unwind.caller.reg(Gpr::Rsp)<<std::dec<<'\n';
    dispatch.frames.push_back({dispatch.walk,pc,unwind,dispatch.walk_callback_depth,dispatch.walk_exception_depth,dispatch.walk_scope_index});
    dispatch.walk_scope_index=0;return true;
}
namespace {
// 展開階段的工作 CONTEXT：RtlUnwindEx 呼叫端提供的緩衝；沒有時（SEH filter／C++ catch 等引擎發起的展開）用派送區的 walk_context。
std::uint64_t unwind_context_record(const ExceptionDispatch& dispatch){
    return dispatch.stage==ExceptionStage::Unwind && dispatch.unwind_context?dispatch.unwind_context:dispatch.walk_context;
}
}
void WindowsServices::prepare_handler(GuestMemory& memory, ExceptionDispatch& dispatch, const ExceptionWalkFrame& frame, bool target) {
    const auto* image=unwind_image(memory,frame.pc,frame.unwind.function_entry);
    if(!image)throw HostCallFault("例外 handler 所屬映像已不存在");
    memory.write(GuestAddress{dispatch.dispatcher}, std::array<std::uint8_t, 80>{});
    // 搜尋階段：DispatcherContext->ContextRecord 是展開到呼叫者後的狀態，handler 的 ContextRecord 參數是例外發生點。
    // 展開階段（與 Windows RtlUnwindEx 相同）：兩者是同一份工作 CONTEXT，內容為正在被展開的框架本身（展開前）、Rax＝ReturnValue；
    // .NET 在目標框架以它還原非揮發暫存器後跳進 catch，傳成呼叫者狀態會讓續行的受控程式碼讀到錯的暫存器。
    const bool unwinding=dispatch.stage == ExceptionStage::Unwind;
    const auto context_record=unwind_context_record(dispatch);
    const std::array<std::uint64_t, 9> fields{frame.pc, image->base, frame.unwind.function_entry, frame.unwind.establisher,
        unwinding ? dispatch.target_ip : 0, context_record, frame.unwind.handler, frame.unwind.handler_data, 0};
    for (std::size_t i = 0; i < fields.size(); ++i) memory.store(GuestAddress{dispatch.dispatcher + i * 8}, 64, fields[i]);
    memory.store(GuestAddress{dispatch.dispatcher+72},32,frame.scope_index);
    if(unwinding){auto current=frame.context;current.reg(Gpr::Rax)=dispatch.return_value;write_context(memory,context_record,current);}
    else write_context(memory, dispatch.walk_context, frame.unwind.caller);
    memory.store(GuestAddress{dispatch.record + 4}, 32, dispatch.flags | (dispatch.stage == ExceptionStage::Unwind ? 2U | (target ? 32U : 0U) : 0));
}
std::optional<std::uint32_t> WindowsServices::finish_user_callback_exception(GuestState& state,GuestMemory& memory){
    const auto depth=exceptions_.stack.back().user_callback_depth;
    if(depth>=runtime_.callbacks.size())throw HostCallFault("GUI 例外邊界沒有 callback 框架");
    const auto saved=runtime_.callbacks[depth].saved;const auto exception_depth=runtime_.callbacks[depth].exception_depth;
    // Legacy filter 直接回到 callback 邊界，不跨邊界執行外層 SEH，也不假裝客體已清理資源。
    discard_callbacks(depth+1,state,memory);exceptions_.stack.resize(exception_depth);sync_msvc_uncaught(memory);
    state=saved;state.reg(Gpr::Rax)=0;return resume_callback(state,memory);
}
bool WindowsServices::callback_protects_exception(const CallbackFrame& frame,std::uint32_t code)const{
    if(frame.index>=frame.callbacks.size())return false;const auto policy=frame.callbacks[frame.index].exception_policy;
    return policy==GuestExceptionPolicy::CaptureAll || (code==0xe06d7363U && (policy==GuestExceptionPolicy::CaptureCpp || policy==GuestExceptionPolicy::NoexceptCpp));
}
std::optional<std::uint32_t> WindowsServices::finish_protected_callback_exception(GuestState& state,GuestMemory& memory){
    const auto depth=exceptions_.stack.back().protected_callback_depth;if(depth>=runtime_.callbacks.size())throw HostCallFault("例外邊界的 callback 已不存在");const auto& frame=runtime_.callbacks[depth];
    if(frame.callbacks.at(frame.index).exception_policy==GuestExceptionPolicy::NoexceptCpp)return 3;
    const bool in_terminate=frame.continuation==Continuation::Return &&
        frame.saved.rip==host_service_stub("x64arm.msvc","GuardTerminationHandler");
    if(in_terminate || frame.continuation==Continuation::MsvcCopy ||
       (frame.continuation==Continuation::Return && frame.saved.rip==host_service_stub("x64arm.msvc","CallExceptionDestructor")) ||
       (frame.continuation==Continuation::ReturnCallback && frame.saved.rip==host_service_stub("x64arm.msvc","GuardCatchConstruction"))){
        const auto saved=frame.saved;
        const auto bank=frame.value;
        const auto exception_depth=frame.exception_depth;
        discard_callbacks(depth,state,memory);
        exceptions_.stack.resize(exception_depth);
        state=saved;
        (void)msvc_exception_cells(state,memory,false,true);
        if(in_terminate)state.rip=resolve("ucrtbase.dll","abort");
        else {
            const auto base=crt_search::image_address(x86_);
            state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at("frame"+std::to_string(bank)+"Terminate")};
        }
        return {};
    }
    if(frame.continuation==Continuation::Msvcp100Operation)return finish_msvcp_callback_exception(state,memory,depth);
    throw HostCallFault("例外邊界沒有對應 continuation");
}
std::optional<std::uint32_t> WindowsServices::advance_exception(GuestState& state, GuestMemory& memory) {
    if (exceptions_.stack.empty()) throw HostCallFault("例外派送入口沒有對應狀態");
    auto& dispatch = exceptions_.stack.back();
    const auto call = [&](std::uint64_t handler, std::vector<std::uint64_t> arguments) {
        state = dispatch.consolidate_record?dispatch.consolidate_origin:dispatch.original;
        if(state.reg(Gpr::Rsp)<256){
            trace_fault_memory(state,memory,process_id(),threads_.current,true);
            detail::dump_main_image(memory,runtime_.image.base,runtime_.image.size);
            if(std::getenv("X64ARM_TRACE_FAULT_MEMORY"))std::cerr<<"[exception_stack_failure] code=0x"<<std::hex<<dispatch.code<<" handler=0x"<<handler<<" context=0x"<<dispatch.context<<" record=0x"<<dispatch.record<<std::dec<<" stage="<<static_cast<unsigned>(dispatch.stage)<<'\n';
        }
        start_callbacks(state, memory, {{handler, std::move(arguments)}}, Continuation::Exception);
    };
    if (dispatch.stage == ExceptionStage::Vectored) {
        if (dispatch.index < dispatch.vectors.size()) { call(dispatch.vectors[dispatch.index++], {dispatch.pointers}); return std::nullopt; }
        // API 內 raise 並 catch；VEH 仍看得到真實 EXCEPTION_RECORD。
        // 僅標記我們建立的 frame，不能吞掉 guest 自己 RaiseException 的同碼例外。
        if(dispatch.api_exception_boundary){state=dispatch.original;resume_api_exception_boundary(state,dispatch);exceptions_.stack.pop_back();sync_msvc_uncaught(memory);return std::nullopt;}
        dispatch.stage = ExceptionStage::Search; dispatch.index = 0;
    }
    if(x86_ && (dispatch.stage==ExceptionStage::Search || dispatch.stage==ExceptionStage::Unwind))return advance_x86_exception(state,memory);
    if (dispatch.stage == ExceptionStage::Search) {
        while (dispatch.frames.size() < 256) {
            const auto appended=append_exception_frame(state,memory,dispatch);if(!appended)return std::nullopt;
            if(!*appended) {
                if(dispatch.user_callback_depth!=SIZE_MAX)return finish_user_callback_exception(state,memory);
                if(dispatch.module_operation || dispatch.module_continue || dispatch.etw_thread || dispatch.protected_callback_depth!=SIZE_MAX) {
                    // 目標是主機載入器，不屬任何 guest frame，因此不設 TARGET_UNWIND。
                    dispatch.stage=ExceptionStage::Unwind;dispatch.index=0;
                    dispatch.target_frame=dispatch.frames.size();dispatch.target_ip=0;
                    discard_callbacks(dispatch.callback_depth,state,memory);
                } else dispatch.stage=ExceptionStage::Unhandled;
                break;
            }
            const auto& unwind=dispatch.frames.back().unwind;
            if (unwind.handler && (unwind.handler_flags & 1)) {
                prepare_handler(memory, dispatch, dispatch.frames.back(), false);
                call(unwind.handler, {dispatch.record, unwind.establisher, dispatch.context, dispatch.dispatcher}); return std::nullopt;
            }
            dispatch.walk = unwind.caller; dispatch.unwound = true;
        }
        if (dispatch.stage == ExceptionStage::Search) throw HostCallFault("例外堆疊超過 256 frames");
    }
    if (dispatch.stage == ExceptionStage::Unwind) {
        while (dispatch.index < dispatch.frames.size() && dispatch.index <= dispatch.target_frame) {
            const auto index = dispatch.index++; const auto& frame = dispatch.frames[index];
            if (frame.unwind.handler && (frame.unwind.handler_flags & 2)) {
                prepare_handler(memory, dispatch, frame, index == dispatch.target_frame);
                call(frame.unwind.handler, {dispatch.record, frame.unwind.establisher, unwind_context_record(dispatch), dispatch.dispatcher}); return std::nullopt;
            }
        }
        if(dispatch.module_operation || dispatch.module_continue) {
            const auto operation=dispatch.module_operation;
            const auto depth=dispatch.module_exception_depth;
            const auto callbacks=dispatch.module_callback_depth;
            const bool proceed=dispatch.module_continue;
            state=dispatch.module_context;
            discard_callbacks(callbacks+(proceed?1U:0U),state,memory);
            exceptions_.stack.resize(depth);sync_msvc_uncaught(memory);
            if(proceed)return resume_loader_notification_exception(state,memory,callbacks);
            return fail_module_initialization(state,memory,operation);
        }
        if(dispatch.etw_thread)return finish_etw_exception(state,memory);
        if(dispatch.protected_callback_depth!=SIZE_MAX)return finish_protected_callback_exception(state,memory);
        if(dispatch.msvc.active)return start_msvc_catch(state,memory);
        state = dispatch.target_context;
        if(!dispatch.restore_jump)state.reg(Gpr::Rsp) = dispatch.frames[dispatch.target_frame].unwind.establisher;
        state.rip = GuestAddress{dispatch.target_ip}; state.reg(Gpr::Rax) = dispatch.return_value;
        if(dispatch.unwind_context)write_context(memory,dispatch.unwind_context,state);
        const auto& target=dispatch.frames[dispatch.target_frame];
        discard_callbacks(target.callback_depth,state,memory);
        const auto depth=target.exception_depth;
        if(dispatch.consolidate_record){
            const auto record=dispatch.consolidate_record;
            const auto callback=memory.load(GuestAddress{record+32},64);
            // 真正的回傳 PC 由 consolidation callback 決定；保留已展開的非揮發暫存器。
            state.rip=dispatch.frames[dispatch.target_frame].context.rip;
            const auto resumed=state;
            if(dispatch.consolidate_context)write_context(memory,dispatch.consolidate_context,resumed);
            state=dispatch.consolidate_origin;
            // 在 RtlUnwindEx 的原堆疊下方呼叫，避免覆寫 guest 的 EXCEPTION_RECORD／CONTEXT。
            start_callbacks(state,memory,{{callback,{record}}},Continuation::UnwindConsolidate,depth);
            runtime_.callbacks.back().unwind_target=resumed;return std::nullopt;
        }
        exceptions_.stack.resize(depth);sync_msvc_uncaught(memory);return std::nullopt;
    }
    if (dispatch.stage == ExceptionStage::Unhandled) {
        if(dispatch.protected_callback_depth!=SIZE_MAX)return finish_protected_callback_exception(state,memory);
        if(!dispatch.etw_thread)for(std::size_t i=runtime_.callbacks.size();i-->0;)if(runtime_.callbacks[i].continuation==Continuation::EtwProcess){
            dispatch.etw_thread=runtime_.callbacks[i].value;dispatch.etw_callback_depth=i;dispatch.etw_exception_depth=runtime_.callbacks[i].exception_depth;
            dispatch.etw_seh_boundary=runtime_.callbacks[i].etw_seh_boundary;break;}
        if(dispatch.etw_thread)return finish_etw_exception(state,memory);
        // 診斷（X64ARM_TRACE_UNHANDLED=1）：沒有任何 frame 處理的例外，進頂層篩選器前印一次原始位置與堆疊上的返回位址候選。
        if(static const bool unhandled_trace=std::getenv("X64ARM_TRACE_UNHANDLED")!=nullptr;unhandled_trace && !dispatch.unhandled_called)try{
            const auto& origin=dispatch.original;const auto* image=module_image(origin.rip.value,true);
            const auto count=memory.load(GuestAddress{dispatch.record+(x86_?16:24)},32);
            std::fprintf(stderr,"[unhandled] pid=%u thread=%llu code=0x%x rip=0x%llx module=%s+0x%llx rsp=0x%llx filter=0x%llx parameters=%u",process_id(),
                static_cast<unsigned long long>(threads_.current),dispatch.code,static_cast<unsigned long long>(origin.rip.value),image?utf16_to_utf8(image->path).c_str():"?",
                static_cast<unsigned long long>(image?origin.rip.value-image->base:0),static_cast<unsigned long long>(origin.reg(Gpr::Rsp)),
                static_cast<unsigned long long>(runtime_.unhandled_filter),static_cast<unsigned>(count));
            for(std::uint64_t i=0;i<count && i<4;++i)std::fprintf(stderr," p%llu=0x%llx",static_cast<unsigned long long>(i),
                static_cast<unsigned long long>(memory.load(GuestAddress{dispatch.record+(x86_?20:32)+i*(x86_?4:8)},x86_?32:64)));
            std::fputc('\n',stderr);
            // 故障當下的 16 個通用暫存器，以及故障位置前 96、後 32 位元組的指令（映像在磁碟上經過包裝時，事後無法由檔案反組譯）。
            std::fprintf(stderr,"[unhandled_regs]");
            for(unsigned i=0;i<(x86_?8U:16U);++i)std::fprintf(stderr," r%u=%llx",i,static_cast<unsigned long long>(origin.reg(static_cast<Gpr>(i))));
            std::fprintf(stderr,"\n[unhandled_code] base=0x%llx",static_cast<unsigned long long>(origin.rip.value-96));
            for(std::uint64_t at=origin.rip.value-96;at<origin.rip.value+32;++at){
                std::uint64_t byte=0;try{byte=memory.load(GuestAddress{at},8);}catch(...){std::fprintf(stderr," ??");continue;}
                std::fprintf(stderr," %02x",static_cast<unsigned>(byte));}
            std::fputc('\n',stderr);
            const unsigned unit=x86_?4U:8U;unsigned shown=0;
            // MSVC C++ 例外（0xE06D7363）：依 ThrowInfo→CatchableTypeArray→TypeDescriptor 印出可捕捉型別名稱，
            // 並把丟出物件第二個欄位當 std::exception 的訊息指標試讀（訊息在堆積，事後無法由映像傾印取回）。
            // x64 以 p3 映像基底加 RVA；x86 為絕對位址。
            if(dispatch.code==0xe06d7363U && count>=3)try{
                const auto parameter=[&](unsigned i){return memory.load(GuestAddress{dispatch.record+(x86_?20:32)+i*unit},static_cast<std::uint8_t>(unit*8));};
                const auto magic=parameter(0),object=parameter(1),info=parameter(2),base=count>=4?parameter(3):0;
                const auto text=[&](std::uint64_t p,std::size_t limit){std::string value;
                    for(std::size_t i=0;i<limit;++i){const auto c=static_cast<char>(memory.load(GuestAddress{p+i},8));if(!c)break;value.push_back(c>=0x20 && c<0x7f?c:'?');}return value;};
                if(info && (magic==0x19930520U || magic==0x19930521U || magic==0x19930522U)){
                    const auto at=[&](std::uint64_t value){return x86_?value:base+value;};
                    const auto array=at(memory.load(GuestAddress{info+12},32));
                    const auto types=memory.load(GuestAddress{array},32);
                    std::uint64_t object_size=0;
                    for(std::uint64_t i=0;i<types && i<8;++i){
                        const auto catchable=at(memory.load(GuestAddress{array+4+4*i},32));
                        const auto descriptor=at(memory.load(GuestAddress{catchable+4},32));
                        if(!i)object_size=memory.load(GuestAddress{catchable+20},32);
                        std::fprintf(stderr,"[unhandled_cxx] type%llu=%s\n",static_cast<unsigned long long>(i),text(descriptor+2*unit,160).c_str());
                    }
                    // 型別名稱被剝除時，從丟出物件的原始內容判斷種類（例如 HRESULT 例外的標記與錯誤碼）；最多 128 位元組。
                    if(object)try{std::fprintf(stderr,"[unhandled_cxx] object size=%llu",static_cast<unsigned long long>(object_size));
                        for(std::uint64_t at_byte=0;at_byte<std::min<std::uint64_t>(object_size?object_size:32,128);at_byte+=8)
                            std::fprintf(stderr," %016llx",static_cast<unsigned long long>(memory.load(GuestAddress{object+at_byte},64)));
                        std::fputc('\n',stderr);}catch(const MemoryFault&){std::fputc('\n',stderr);}
                    if(object)try{const auto message=memory.load(GuestAddress{object+unit},static_cast<std::uint8_t>(unit*8));
                        if(message)std::fprintf(stderr,"[unhandled_cxx] what=%s\n",text(message,240).c_str());}catch(const MemoryFault&){}
                }
            }catch(const MemoryFault&){}
            for(unsigned slot=0;slot<2048 && shown<24;++slot)try{
                const auto target=memory.load(GuestAddress{origin.reg(Gpr::Rsp)+slot*unit},static_cast<std::uint8_t>(unit*8));
                if(const auto* frame=module_image(target,true)){++shown;
                    std::fprintf(stderr,"[unhandled_stack] offset=0x%x %s+0x%llx\n",slot*unit,utf16_to_utf8(frame->path).c_str(),static_cast<unsigned long long>(target-frame->base));}
            }catch(const MemoryFault&){break;}
            if(!x86_){
                const auto where=[&](std::uint64_t address){const auto* found=module_image(address,true);
                    char text[400];std::snprintf(text,sizeof text,"%s+0x%llx",found?utf16_to_utf8(found->path).c_str():"?",static_cast<unsigned long long>(found?address-found->base:address));return std::string(text);};
                for(std::size_t i=0;i<dispatch.frames.size() && i<64;++i)std::fprintf(stderr,"[exception_walk_frame] %zu %s rsp=0x%llx\n",i,where(dispatch.frames[i].pc).c_str(),
                    static_cast<unsigned long long>(dispatch.frames[i].context.reg(Gpr::Rsp)));
                trace_exception_api_context(dispatch,memory,where,[&](GuestAddress entry){return handles(entry)?std::string(name(entry)):where(entry.value);},[&](std::uint64_t value){return module_image(value,true)!=nullptr;});
            }
            trace_fault_memory(origin,memory,process_id(),threads_.current,true);
            // 程式自帶的頂層篩選器通常不再返回（顯示自己的崩潰視窗），下方結束前的傾印不會執行；進篩選器前先寫（X64ARM_TRAP_DUMP_DIR）。
            detail::dump_main_image(memory,runtime_.image.base,runtime_.image.size);
        }catch(...){ /* 診斷不得改變派送。 */ }
        if (runtime_.unhandled_filter && !dispatch.unhandled_called) { dispatch.unhandled_called = true; call(runtime_.unhandled_filter, {dispatch.pointers}); return std::nullopt; }
        const auto code = dispatch.code;state=dispatch.original;auto disposition=debugger::not_handled;
        if(debugger_attached()){
            debugger::Exception event{code,dispatch.flags,0,state.rip.value,{},false};
            const auto count=memory.load(GuestAddress{dispatch.record+(x86_?16:24)},32);
            if(count>15)throw HostCallFault("最後機會例外參數數目超過上限");
            for(std::uint64_t i=0;i<count;++i)event.parameters.push_back(memory.load(GuestAddress{dispatch.record+(x86_?20:32)+i*(x86_?4:8)},x86_?32:64));
            disposition=emit_debug_event(state,memory,std::move(event));
        }
        exceptions_.stack.pop_back();sync_msvc_uncaught(memory);
        if(disposition==debugger::handled)return std::nullopt;
        trace_fault_memory(state,memory,process_id(),threads_.current,true);
        detail::dump_main_image(memory,runtime_.image.base,runtime_.image.size);
        (void)emit_debug_event(state,memory,debugger::ExitProcess{code==0xe06d7363U?3U:code});return code==0xe06d7363U?3U:code;
    }
    throw HostCallFault("例外派送狀態不合法");
}
std::optional<std::uint32_t> WindowsServices::resume_exception(GuestState& state, GuestMemory& memory, std::uint64_t value) {
    auto& dispatch = exceptions_.stack.back();
    const auto result = static_cast<std::uint32_t>(value);
    if(x86_)leave_x86_exception_handler(memory,dispatch);
    const bool resume = dispatch.stage == ExceptionStage::Search ? result == 0 :
        dispatch.stage != ExceptionStage::Unwind && result == UINT32_MAX;
    if (resume) {
        if (dispatch.flags & 1) throw HostCallFault("handler 嘗試繼續不可繼續的例外");
        state = read_exception_context(memory, dispatch.context, dispatch.original);
        if(state.reg(Gpr::Rsp)<256 && std::getenv("X64ARM_TRACE_FAULT_MEMORY"))
            std::fprintf(stderr,"[exception_resume_invalid_stack] thread=%llu code=0x%x stage=%u index=%zu context=0x%llx flags=0x%x original_rip=0x%llx original_rsp=0x%llx new_rip=0x%llx\n",
                static_cast<unsigned long long>(threads_.current),dispatch.code,static_cast<unsigned>(dispatch.stage),dispatch.index,
                static_cast<unsigned long long>(dispatch.context),static_cast<unsigned>(memory.load(GuestAddress{dispatch.context+(x86_?0U:48U)},32)),
                static_cast<unsigned long long>(dispatch.original.rip.value),static_cast<unsigned long long>(dispatch.original.reg(Gpr::Rsp)),
                static_cast<unsigned long long>(state.rip.value));
        detail::trace_handler_resume_instruction(state,memory,dispatch.code,dispatch.original.rip.value,process_id(),threads_.current);
        std::vector<GuestCallback> callbacks;
        for (const auto& handler : exceptions_.continue_vectors) callbacks.push_back({handler.second,{dispatch.pointers}});
        if (!callbacks.empty()) start_callbacks(state,memory,std::move(callbacks),Continuation::ContinueException);
        else {resume_api_exception_boundary(state,dispatch);exceptions_.stack.pop_back();}
        sync_msvc_uncaught(memory);
        return std::nullopt;
    }
    if(x86_ && (dispatch.stage==ExceptionStage::Search || dispatch.stage==ExceptionStage::Unwind)){
        if(dispatch.stage==ExceptionStage::Unwind){
            if(result==3){
                const auto collided=static_cast<std::uint32_t>(memory.load(GuestAddress{dispatch.dispatcher},32));
                if(collided<dispatch.x86_frame || collided==UINT32_MAX)throw HostCallFault("Win32 collided unwind 目標不合法");
                const auto low=memory.load(GuestAddress{dispatch.original.fs_base+8},32),high=memory.load(GuestAddress{dispatch.original.fs_base+4},32);
                if((collided&3U) || collided<low || collided>high || high-collided<8)throw HostCallFault("Win32 collided unwind 框架越界");
                dispatch.x86_next=static_cast<std::uint32_t>(memory.load(GuestAddress{collided},32));
                if(dispatch.x86_next!=UINT32_MAX && dispatch.x86_next<=collided)throw HostCallFault("Win32 collided unwind 未向上推進");
                memory.store(GuestAddress{dispatch.original.fs_base},32,dispatch.x86_next);
            }else if(result==1){
                if(dispatch.msvc.active && dispatch.x86_frame==dispatch.x86_target)dispatch.x86_next=dispatch.x86_target;
                else memory.store(GuestAddress{dispatch.original.fs_base},32,dispatch.x86_next);
            }
            else throw HostCallFault("Win32 unwind handler disposition 不合法");
        }else{
            if(dispatch.x86_frame==dispatch.x86_nested){dispatch.x86_nested=0;dispatch.flags&=~0x10U;}
            if(result==2){const auto nested=static_cast<std::uint32_t>(memory.load(GuestAddress{dispatch.dispatcher},32));if(nested<dispatch.x86_frame || nested==UINT32_MAX)throw HostCallFault("Win32 nested exception 目標不合法");dispatch.x86_nested=std::max(dispatch.x86_nested,nested);dispatch.flags|=0x10;}
            else if(result!=1)throw HostCallFault("Win32 exception handler disposition 不合法");
            memory.store(GuestAddress{dispatch.record+4},32,dispatch.flags);
        }
        state.rip=exception_entry_;return std::nullopt;
    }
    if (dispatch.stage == ExceptionStage::Search) {
        if(result==3){
            // ExceptionCollidedUnwind（Windows RtlDispatchException 語義）：handler 已把 DispatcherContext 改成另一個框架
            // （ControlPc、FunctionEntry、EstablisherFrame、展開前的 ContextRecord、LanguageHandler、HandlerData、ScopeIndex），
            // 派送器以這些值重新呼叫 LanguageHandler，之後從該框架的呼叫者繼續往上。.NET 的 FixContextHandler 以此把
            // NakedThrowHelper 換回原本發生硬體例外的受控框架；這一格框架也換成它，第二階段 RtlUnwind 才找得到目標。
            const auto d=dispatch.dispatcher;
            const auto control=memory.load(GuestAddress{d},64),entry=memory.load(GuestAddress{d+16},64),establisher=memory.load(GuestAddress{d+24},64);
            const auto context_record=memory.load(GuestAddress{d+40},64),language=memory.load(GuestAddress{d+48},64),handler_data=memory.load(GuestAddress{d+56},64);
            const auto scope=static_cast<std::uint32_t>(memory.load(GuestAddress{d+72},32));
            const auto* image=unwind_image(memory,control,entry);
            if(!image || !language || !context_record)throw HostCallFault("collided unwind 的 DispatcherContext 不完整");
            auto current=read_context_registers(memory,context_record,dispatch.walk);current.rip=GuestAddress{control};
            auto unwind=virtual_unwind(memory,*image,control,current,1U,entry);
            unwind.handler=language;unwind.handler_data=handler_data;unwind.establisher=establisher;unwind.function_entry=entry;unwind.handler_flags|=3U;
            auto& frame=dispatch.frames.back();
            frame.context=current;frame.pc=control;frame.unwind=unwind;frame.scope_index=scope;
            memory.store(GuestAddress{dispatch.record+4},32,dispatch.flags);
            state=dispatch.consolidate_record?dispatch.consolidate_origin:dispatch.original;
            start_callbacks(state,memory,{{language,{dispatch.record,establisher,dispatch.context,d}}},Continuation::Exception);
            return std::nullopt;
        }
        if (result != 1) throw HostCallFault("尚未支援 nested exception disposition");
        dispatch.walk = dispatch.frames.back().unwind.caller; dispatch.unwound = true;
    } else if (dispatch.stage == ExceptionStage::Vectored && result != 0) throw HostCallFault("vectored handler 回傳值不合法");
    else if (dispatch.stage == ExceptionStage::Unwind) {
        if(result!=1)throw HostCallFault("unwind handler 回傳值不合法");
        if(dispatch.index-1==dispatch.target_frame && !dispatch.restore_jump) {
            // 基準是交給 handler 的工作 CONTEXT（目標框架展開前、Rax＝ReturnValue，見 prepare_handler）。
            auto baseline=dispatch.frames[dispatch.target_frame].context;baseline.reg(Gpr::Rax)=dispatch.return_value;
            const auto changed=read_context(memory,unwind_context_record(dispatch),baseline);
            // 保留目標框架的暫存器；套用 personality handler 對 CONTEXT 的顯式修改。
            for(std::size_t i=0;i<changed.gpr.size();++i)if(changed.gpr[i]!=baseline.gpr[i])dispatch.target_context.gpr[i]=changed.gpr[i];
            for(std::size_t i=0;i<changed.xmm.size();++i)if(changed.xmm[i]!=baseline.xmm[i])dispatch.target_context.xmm[i]=changed.xmm[i];
        }
    }
    state.rip = exception_entry_; return std::nullopt;
}
void WindowsServices::begin_unwind(GuestState& state, GuestMemory& memory, std::size_t target, std::uint64_t ip, std::uint64_t result) {
    auto& dispatch = exceptions_.stack.back();
    // 與 Windows 相同不預先驗證 TargetIp：只有展開走到目標框架、而目標的 handler（帶 EXCEPTION_TARGET_UNWIND）沒有自行接手時
    // 才以它續行，屆時位址無效就照常在客體端出錯。.NET 第二階段刻意傳 INVALID_RESUME_ADDRESS（0xBAD0），由目標框架的
    // ProcessCLRException 直接跳進 catch funclet，不會回到 TargetIp。
    if (target >= dispatch.frames.size()) throw HostCallFault("unwind target frame 不合法");
    dispatch.target_frame = target; dispatch.target_ip = ip; dispatch.return_value = result;
    dispatch.target_context=dispatch.frames[target].context;
    dispatch.stage = ExceptionStage::Unwind; dispatch.index = 0;
    discard_callbacks(dispatch.callback_depth,state,memory);
    state = dispatch.consolidate_record?dispatch.consolidate_origin:dispatch.original; state.rip = exception_entry_;
}
std::optional<std::uint32_t> WindowsServices::seh_filter_result(GuestState& state, GuestMemory& memory, std::uint64_t value) {
    auto& dispatch = exceptions_.stack.back();
    const auto& frame=dispatch.frames.back();const auto* image=unwind_image(memory,frame.pc,frame.unwind.function_entry);
    if(!image)throw HostCallFault("SEH filter 所屬映像已不存在");
    const auto result = std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value));
    if (result < 0) { complete_call(state,memory,0); return std::nullopt; }
    if (result > 0) {
        begin_unwind(state, memory, dispatch.frames.size() - 1, image->base + dispatch.scopes.at(dispatch.scope_index - 1).target, dispatch.code);
        return std::nullopt;
    }
    while (dispatch.scope_index < dispatch.scopes.size()) {
        const auto& scope = dispatch.scopes[dispatch.scope_index++];
        const auto offset = frame.pc - image->base;
        if (!scope.target || offset < scope.begin || offset >= scope.end || !scope.filter) continue;
        if (scope.filter == 1) {
            begin_unwind(state, memory, dispatch.frames.size() - 1, image->base + scope.target, dispatch.code); return std::nullopt;
        }
        const auto handler = image->base + scope.filter;
        memory.check(GuestAddress{handler}, 1, Access::Execute);
        start_callbacks(state, memory, {{handler, {dispatch.pointers, frame.unwind.establisher}}}, Continuation::SehFilter); return std::nullopt;
    }
    complete_call(state,memory,1); return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::seh_finally_result(GuestState& state,GuestMemory& memory) {
    auto& dispatch=exceptions_.stack.back();
    const auto& frame=dispatch.frames.at(dispatch.index-1);
    const auto* image=unwind_image(memory,frame.pc,frame.unwind.function_entry);
    if(!image)throw HostCallFault("SEH finally 所屬映像已不存在");
    const auto pc=frame.pc-image->base;
    while(dispatch.scope_index<dispatch.scopes.size()) {
        const auto& scope=dispatch.scopes[dispatch.scope_index++];
        if(scope.target || pc<scope.begin || pc>=scope.end)continue;
        const auto target=dispatch.target_ip-image->base;
        if(dispatch.index-1==dispatch.target_frame && target>=scope.begin && target<scope.end)break;
        // DISPATCHER_CONTEXT.ScopeIndex 在呼叫前發布，供巢狀展開恢復進度。
        memory.store(GuestAddress{dispatch.dispatcher+72},32,dispatch.scope_index);
        start_callbacks(state,memory,{{image->base+scope.filter,{1,frame.unwind.establisher}}},Continuation::SehFinally);
        return std::nullopt;
    }
    complete_call(state,memory,1);return std::nullopt;
}
// invoke_exception 的描述項：登錄與處理函式放在同一個檔案（群組＝路由單位）。
std::span<const WindowsServiceDescriptor> exception_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"crt","__crtUnhandledException",1},{"crt","__crtCapturePreviousContext",1},{"crt","__crtCaptureCurrentContext",1},{"kernel32.dll", "DebugBreak", 0},{"kernel32.dll", "UnhandledExceptionFilter", 1},
        {"kernel32.dll", "RtlUnwind", 4},{"ntdll.dll", "RtlUnwind", 4},{"kernel32.dll", "RaiseFailFastException", 3},{"kernel32.dll", "RtlAddFunctionTable", 3,1U<<2},
        {"ntdll.dll", "RtlAddFunctionTable", 3,1U<<2},{"kernel32.dll", "RtlDeleteFunctionTable", 1},{"ntdll.dll", "RtlDeleteFunctionTable", 1},{"kernel32.dll", "RtlInstallFunctionTableCallback", 6},
        {"ntdll.dll", "RtlInstallFunctionTableCallback", 6},{"ntdll.dll", "RtlAddGrowableFunctionTable", 6},{"ntdll.dll", "RtlGrowFunctionTable", 2},{"ntdll.dll", "RtlDeleteGrowableFunctionTable", 1},
        {"kernel32.dll", "RaiseException", 4},{"kernel32.dll", "AddVectoredExceptionHandler", 2},{"kernel32.dll", "RemoveVectoredExceptionHandler", 1},{"kernel32.dll", "AddVectoredContinueHandler", 2},
        {"kernel32.dll", "RemoveVectoredContinueHandler", 1},{"kernel32.dll", "RtlPcToFileHeader", 2},{"ntdll.dll", "RtlPcToFileHeader", 2},{"kernel32.dll", "RtlCaptureContext", 1},
        {"kernel32.dll", "RtlLookupFunctionEntry", 3},{"ntdll.dll", "RtlLookupFunctionTable", 3},{"ntdll.dll", "RtlIsEcCode", 1},{"kernel32.dll", "RtlIsEcCode", 1},{"kernel32.dll", "RtlVirtualUnwind", 8},{"ntdll.dll", "RtlVirtualUnwind2", 13,0,0,0x1001},{"kernel32.dll", "RtlUnwindEx", 6},{"crt", "_local_unwind", 2},
        {"crt", "__C_specific_handler", 4},{"kernel32.dll", "__C_specific_handler", 4},{"ntdll.dll", "__C_specific_handler", 4},{"crt", "setjmp", 1},
        {"crt", "_setjmp", 2},{"crt", "__intrinsic_setjmp", 1},{"crt", "_setjmpex", 2},{"crt", "__intrinsic_setjmpex", 2},
        {"crt", "longjmp", 2},{"crt", "_setjmp3", 2},{"crt", "_longjmpex", 2},
    };return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_exception(GuestState& state, GuestMemory& memory, const WindowsServiceDescriptor& service) {
    const WindowsCall arg(state, memory, service); const auto symbol = service.symbol;
    if(x86_ && (symbol.find("setjmp")!=std::string_view::npos || symbol=="longjmp" || symbol=="_longjmpex"))return invoke_x86_jump(state,memory,service);
    if(!x86_ && symbol=="_setjmp3")throw HostCallFault("_setjmp3 僅適用 Win32 CRT ABI");
    if(symbol=="RtlInstallFunctionTableCallback" || symbol=="RtlAddFunctionTable" || symbol=="RtlDeleteFunctionTable" || symbol=="RtlAddGrowableFunctionTable" || symbol=="RtlGrowFunctionTable" || symbol=="RtlDeleteGrowableFunctionTable")return invoke_function_table(state,memory,service);
    std::uint64_t result = 0;
    auto& vectors=symbol.find("Continue")!=std::string_view::npos ? exceptions_.continue_vectors : exceptions_.vectors;
    if(symbol=="DebugBreak"){
        const auto address=state.rip.value;auto caller=state;arg.return_to(caller,state.reg(Gpr::Rax));
        if(emit_debug_event(caller,memory,debugger::Exception{0x80000003U,0,0,address,{},true})==debugger::handled){state=caller;return std::nullopt;}
        constexpr std::array<std::uint64_t,1> breakpoint_break{0};
        begin_exception(caller,memory,0x80000003U,0,breakpoint_break);
        memory.store(GuestAddress{exceptions_.stack.back().record+(x86_?12:16)},x86_?32:64,address);state=caller;return std::nullopt;
    }else if(symbol=="UnhandledExceptionFilter" || symbol=="__crtUnhandledException"){
        const unsigned unit=x86_?4:8;const std::uint8_t bits=x86_?32:64;
        const auto record=memory.load(GuestAddress{arg(0)},bits),context=memory.load(GuestAddress{arg(0)+unit},bits);
        memory.check(GuestAddress{record},x86_?80:152,Access::Read);memory.check(GuestAddress{context},x86_?716:1232,Access::Read);
        if(exception_trace_faults())try{
            const auto count=memory.load(GuestAddress{record+(x86_?16:24)},32);
            std::cerr<<"[unhandled_filter] pid="<<process_id()<<" thread="<<threads_.current
                <<" code=0x"<<std::hex<<memory.load(GuestAddress{record},32)
                <<" address=0x"<<memory.load(GuestAddress{record+(x86_?12:16)},bits)
                <<" flags=0x"<<memory.load(GuestAddress{record+4},32)<<" parameters=0x"<<count
                <<" parameter0=0x"<<(count?memory.load(GuestAddress{record+(x86_?20:32)},bits):0)
                <<" context_pc=0x"<<memory.load(GuestAddress{context+(x86_?184:248)},bits)<<std::dec<<'\n';
            const auto captured=read_context(memory,context,state);
            trace_fault_memory(captured,memory,process_id(),threads_.current);
        }catch(...){ /* 診斷不得改變例外篩選器的結果。 */ }
        if(runtime_.unhandled_filter){start_callbacks(state,memory,{{runtime_.unhandled_filter,{arg(0)}}},Continuation::UnhandledFilter);return std::nullopt;}
        result=1;
    }else if(x86_ && symbol=="RtlUnwind"){begin_x86_unwind(state,memory,service);return std::nullopt;
    }else if (symbol.find("setjmp") != std::string_view::npos) {
        const auto buffer=arg(0);
        memory.check(GuestAddress{buffer},256,Access::Write);
        if(buffer%16)throw HostCallFault("Windows x64 jmp_buf 必須對齊 16 bytes");
        auto caller=state;arg.return_to(caller,0);
        memory.store(GuestAddress{buffer},64,(symbol.ends_with("ex") || symbol=="_setjmp")?arg(1):0);
        for(std::size_t i=0;i<jump_registers.size();++i)memory.store(GuestAddress{buffer+8+i*8},64,caller.reg(jump_registers[i]));
        memory.store(GuestAddress{buffer+80},64,caller.rip.value);
        memory.store(GuestAddress{buffer+88},32,caller.mxcsr);memory.store(GuestAddress{buffer+92},16,caller.x87_control);
        for(std::size_t i=6;i<16;++i)memory.write(GuestAddress{buffer+96+(i-6)*16},caller.xmm[i]);
    } else if(symbol=="longjmp") {
        const auto buffer=arg(0),target=memory.load(GuestAddress{buffer},64);
        const auto restored=read_jump_buffer(memory,buffer,state,static_cast<std::uint32_t>(arg(1)));
        if(const auto* image=module_image(restored.rip.value,true);image && image->guard_long_jump &&
           !std::binary_search(image->guard_long_jump_targets.begin(),image->guard_long_jump_targets.end(),static_cast<std::uint32_t>(restored.rip.value-image->base)))return 0xc0000409U;
        if(!target) {
            // 無 SEH 的形式仍須丟棄被跨越的主機 callback，避免日後返回過期框架。
            while(!runtime_.callbacks.empty() && restored.reg(Gpr::Rsp)>=((runtime_.callbacks.back().saved.reg(Gpr::Rsp)-256)&~UINT64_C(15))) {
                exceptions_.stack.resize(runtime_.callbacks.back().exception_depth);sync_msvc_uncaught(memory);discard_callbacks(runtime_.callbacks.size()-1,state,memory);
            }
            state=restored;return std::nullopt;
        }
        const bool resuming=!exceptions_.stack.empty() && exceptions_.stack.back().unwind_origin_pc==state.rip.value && exceptions_.stack.back().unwind_origin_sp==state.reg(Gpr::Rsp);
        if(!resuming){
            auto caller=state;arg.return_to(caller,0);
            const std::array<std::uint64_t,1> parameters{buffer};begin_exception(caller,memory,0x80000026U,0,parameters);
            auto& dispatch=exceptions_.stack.back();dispatch.unwound=true;dispatch.unwind_origin_pc=state.rip.value;dispatch.unwind_origin_sp=state.reg(Gpr::Rsp);
        }
        auto& dispatch=exceptions_.stack.back();
        for(;;) {
            const auto appended=append_exception_frame(state,memory,dispatch);if(!appended)return {};if(!*appended)break;
            const auto& frame=dispatch.frames.back();
            if(frame.unwind.establisher==target)break;
            if(frame.unwind.establisher>target)throw HostCallFault("longjmp 目標堆疊順序不合法");
            dispatch.walk=frame.unwind.caller;dispatch.unwound=true;
        }
        if(dispatch.frames.empty() || dispatch.frames.back().unwind.establisher!=target)throw HostCallFault("longjmp 目標框架不在目前堆疊內");
        dispatch.unwind_origin_pc=dispatch.unwind_origin_sp=0;
        begin_unwind(state,memory,dispatch.frames.size()-1,restored.rip.value,restored.reg(Gpr::Rax));
        dispatch.target_context=restored;dispatch.restore_jump=true;return std::nullopt;
    } else if (symbol == "AddVectoredExceptionHandler" || symbol == "AddVectoredContinueHandler") {
        memory.check(GuestAddress{arg(1)}, 1, Access::Execute);
        if (vectors.size() >= 128) result = 0;
        else {
            result = exceptions_.next_handle++;
            vectors.insert(static_cast<std::uint32_t>(arg(0)) ? vectors.begin() : vectors.end(), {result, arg(1)});
        }
    } else if (symbol == "RemoveVectoredExceptionHandler" || symbol == "RemoveVectoredContinueHandler") {
        const auto found = std::find_if(vectors.begin(), vectors.end(), [&](const auto& item) { return item.first == arg(0); });
        if (found != vectors.end()) { vectors.erase(found); result = 1; }
    } else if (symbol == "RaiseFailFastException") {
        const auto record=arg(0),context=arg(1);const auto flags_value=static_cast<std::uint32_t>(arg(2));
        const unsigned size=x86_?80:152,offset=x86_?12:16;const std::uint8_t bits=x86_?32:64;
        auto captured=state;arg.return_to(captured,state.reg(Gpr::Rax));
        const auto address=captured.rip.value;
        if(context)captured=read_context(memory,context,captured);
        std::uint32_t code=0xc0000602U;std::uint64_t fault_address=(flags_value&1U)?address:0;
        if(record) {
            memory.check(GuestAddress{record},size,Access::Read);code=static_cast<std::uint32_t>(memory.load(GuestAddress{record},32));
            if(memory.load(GuestAddress{record+(x86_?16:24)},32)>15)throw HostCallFault("FailFast 例外參數過多");
            fault_address=memory.load(GuestAddress{record+offset},bits);
            if((flags_value&1U) && !fault_address)fault_address=address;
        }
        // 第二次機會致命例外不進入 vectored／frame／UnhandledExceptionFilter。
        std::ostringstream message;message<<"FailFast exception 0x"<<std::hex<<code<<" at 0x"<<fault_address<<" (context PC 0x"<<captured.rip.value<<")\n";
        const auto text=message.str();(void)write_standard_output(2,{reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});state=captured;return code;
    } else if (symbol == "RaiseException") {
        const auto code = static_cast<std::uint32_t>(arg(0)) & ~0x10000000U, flags_value = static_cast<std::uint32_t>(arg(1)), count = static_cast<std::uint32_t>(arg(2));
        if (count > 15 || (flags_value & ~1U)) throw HostCallFault("RaiseException 參數或旗標不合法");
        std::vector<std::uint64_t> parameters;
        for (unsigned i = 0; i < count; ++i) parameters.push_back(memory.load(GuestAddress{arg(3)+i*(x86_?4U:8U)},x86_?32:64));
        auto caller = state; arg.return_to(caller, 0);
        if(!x86_){
            // 與 Windows 相同，例外位址與 CONTEXT 的 RIP 落在 RaiseException 自身之內（RtlRaiseException 只往上展開一層），
            // 不是呼叫者模組：.NET 的 VEH 以「IP 是否在執行引擎內」判斷致命錯誤，LinkFrameAndThrow 重新丟出的存取違規
            // 若以呼叫者位址回報會被當成執行引擎內部故障。展開時此框架是葉框架（RSP 指向返回位址）；處理常式要求繼續執行
            // 且未改 RIP 時回到呼叫者並彈出返回位址。
            auto inside=state;
            if(emit_debug_event(inside,memory,debugger::Exception{code,flags_value,0,inside.rip.value,parameters,true})!=debugger::handled){
                begin_exception(inside, memory, code, flags_value, parameters);
                auto& dispatch=exceptions_.stack.back();dispatch.api_exception_resume=caller.rip;dispatch.api_exception_pop=caller.reg(Gpr::Rsp)-state.reg(Gpr::Rsp);
                state=inside;
            }else state=caller;
            return std::nullopt;
        }
        if(emit_debug_event(caller,memory,debugger::Exception{code,flags_value,0,caller.rip.value,parameters,true})!=debugger::handled)
            begin_exception(caller, memory, code, flags_value, parameters);
        state = caller; return std::nullopt;
    } else if (symbol == "RtlCaptureContext" || symbol=="__crtCapturePreviousContext" || symbol=="__crtCaptureCurrentContext") {
        auto caller = state; arg.return_to(caller,state.reg(Gpr::Rax));
        // 共用入口已彈出 CRT wrapper；再依實際 unwind metadata 取得上一層框架。
        if(symbol=="__crtCapturePreviousContext" && !x86_) {
            if(const auto* table=function_table_callback(caller.rip.value)){
                start_callbacks(state,memory,{{table->callback,{caller.rip.value,table->context}}},Continuation::CapturePreviousContext);return {};
            }
            if(const auto* image=unwind_image(memory,caller.rip.value);image && lookup_function(*image,caller.rip.value))
                caller=virtual_unwind(memory,*image,caller.rip.value,caller,0).caller;
        }
        write_context(memory,arg(0),caller);
    } else if (symbol == "RtlPcToFileHeader") {
        if(const auto* image=module_image(arg(0),true);image && !image->private_code)result=image->base;
        memory.store(GuestAddress{arg(1)},x86_?32:64,result);
    } else if (symbol == "RtlLookupFunctionEntry") {
        if(arg(2))memory.check(GuestAddress{arg(2)},216,Access::Write);
        if(const auto* table=function_table_callback(arg(0))){
            memory.check(GuestAddress{arg(1)},8,Access::Write);
            start_callbacks(state,memory,{{table->callback,{arg(0),table->context}}},Continuation::FunctionTableLookup);return {};
        }
        if (const auto* image=unwind_image(memory,arg(0));image) {
            if(const auto* function=lookup_function(*image,arg(0))) {
                memory.store(GuestAddress{arg(1)}, 64, image->base);
                result = image->function_table + static_cast<std::uint64_t>(function - image->functions.data()) * 12;
            }
        }
    } else if (symbol == "RtlLookupFunctionTable") {
        // (ControlPc, ImageBase*, SizeOfTable*)：與 RtlLookupFunctionEntry 同一份映像例外目錄（.pdata），或以 RtlAddFunctionTable／
        // RtlAddGrowableFunctionTable 登錄的動態表；回呼式動態表沒有固定表格，與找不到時同樣回 NULL。SizeOfTable 為位元組數。
        std::uint64_t base=0,table=0,size=0;
        if(const auto* image=module_image(arg(0),true);image && image->function_table){base=image->base;table=image->function_table;size=image->functions.size()*12U;}
        else if(!x86_)for(const auto& dynamic:runtime_.dynamic_function_tables)
            if(!dynamic.callback && arg(0)>=dynamic.image.base && arg(0)<dynamic.range_end){base=dynamic.image.base;table=dynamic.image.function_table;size=std::uint64_t{dynamic.count}*12U;break;}
        if(table){memory.store(GuestAddress{arg(1)},64,base);memory.store(GuestAddress{arg(2)},32,size);result=table;}
    } else if (symbol == "RtlIsEcCode") {
        // 是否為 ARM64EC 程式碼。客體是 x64／x86 程序，載入器拒絕帶 CHPE 中繼資料（Load Config 偏移 200）的映像，動態產碼也只有 x64，
        // 因此程序內不存在 EC 程式碼，任何位址都回 FALSE（與 x64 Windows 相同，不讀取位址內容）。
        result=0;
    } else if (symbol == "RtlVirtualUnwind") {
        RuntimeImage leaf;leaf.base=arg(1);leaf.size=UINT64_MAX-leaf.base;
        const auto* image=arg(3)?unwind_image(memory,arg(2),arg(3)):&leaf;
        if (!image || image->base!=arg(1) || arg(0) > 3) throw HostCallFault("RtlVirtualUnwind 的 image／flags 尚未支援");
        // Windows 的 RtlVirtualUnwind 不看 ContextFlags（.NET 以未設 CONTEXT_AMD64 的 CONTEXT 展開受控框架）。
        auto context = read_context_registers(memory, arg(4), state);
        const auto unwind = virtual_unwind(memory, *image, arg(2), context, static_cast<unsigned>(arg(0)), arg(3));
        if (unwind.function_entry != arg(3)) throw HostCallFault("RtlVirtualUnwind function entry 不符合 ControlPc");
        memory.check(GuestAddress{arg(4)}, 1232, Access::Write); memory.check(GuestAddress{arg(5)}, 8, Access::Write); memory.check(GuestAddress{arg(6)}, 8, Access::Write);
        if(arg(7))memory.check(GuestAddress{arg(7)},256,Access::Write);
        write_context_registers(memory, arg(4), unwind.caller); memory.store(GuestAddress{arg(5)}, 64, unwind.handler_data); memory.store(GuestAddress{arg(6)}, 64, unwind.establisher); result = unwind.handler;
        // 未保存的暫存器保留傳入欄位；已保存者指向真實客體堆疊，不是複製的 CONTEXT。
        if(arg(7))for(unsigned i=0;i<16;++i){
            if(unwind.floating_sources[i])memory.store(GuestAddress{arg(7)+i*8},64,unwind.floating_sources[i]);
            if(unwind.integer_sources[i])memory.store(GuestAddress{arg(7)+128+i*8},64,unwind.integer_sources[i]);
        }
    } else if (symbol == "RtlVirtualUnwind2") {
        // (HandlerType, ImageBase, ControlPc, FunctionEntry, ContextRecord, MachineFrameUnwound, HandlerData, EstablisherFrame,
        //  ContextPointers, LowLimit, HighLimit, HandlerRoutine, Flags)：與 RtlVirtualUnwind 共用展開，改回 NTSTATUS、處理常式經 HandlerRoutine 交回。
        // MachineFrameUnwound 回報是否展開了 UWOP_PUSH_MACHFRAME；LowLimit／HighLimit 都提供時，建立者框架須落在 [Low, High) 且 8 位元組對齊。
        // Flags 的 RTL_VIRTUAL_UNWIND2_VALIDATE_PAC 只適用 ARM64，x64 不需處理。x86 沒有表格式展開（Windows x86 的 ntdll 也沒有此入口）。
        result=[&]()->std::uint64_t{
            if(x86_)return 0xc0000002U; // STATUS_NOT_IMPLEMENTED
            if(arg(0)>3 || !arg(4))return 0xc000000dU; // STATUS_INVALID_PARAMETER
            RuntimeImage leaf;leaf.base=arg(1);leaf.size=UINT64_MAX-leaf.base;
            const auto* image=arg(3)?unwind_image(memory,arg(2),arg(3)):&leaf;
            if(!image || image->base!=arg(1))return 0xc00000ffU; // STATUS_BAD_FUNCTION_TABLE
            auto context=read_context_registers(memory,arg(4),state);
            UnwindResult unwind;
            try{unwind=virtual_unwind(memory,*image,arg(2),context,static_cast<unsigned>(arg(0)),arg(3));}
            catch(const HostCallFault&){return 0xc00000ffU;} // 展開資料不合法
            if(unwind.function_entry!=arg(3))return 0xc00000ffU;
            if(arg(9) && arg(10)){
                const auto low=memory.load(GuestAddress{arg(9)},64),high=memory.load(GuestAddress{arg(10)},64);
                if(unwind.establisher<low || unwind.establisher>=high || (unwind.establisher&7U))return 0xc0000028U; // STATUS_BAD_STACK
            }
            memory.check(GuestAddress{arg(4)},1232,Access::Write);
            for(const unsigned index:{6U,7U,11U})if(arg(index))memory.check(GuestAddress{arg(index)},8,Access::Write);
            if(arg(5))memory.check(GuestAddress{arg(5)},1,Access::Write);
            if(arg(8))memory.check(GuestAddress{arg(8)},256,Access::Write);
            write_context_registers(memory,arg(4),unwind.caller);
            if(arg(5))memory.store(GuestAddress{arg(5)},8,unwind.machine_frame?1U:0U);
            if(arg(6))memory.store(GuestAddress{arg(6)},64,unwind.handler_data);
            if(arg(7))memory.store(GuestAddress{arg(7)},64,unwind.establisher);
            if(arg(11))memory.store(GuestAddress{arg(11)},64,unwind.handler);
            if(arg(8))for(unsigned i=0;i<16;++i){
                if(unwind.floating_sources[i])memory.store(GuestAddress{arg(8)+i*8},64,unwind.floating_sources[i]);
                if(unwind.integer_sources[i])memory.store(GuestAddress{arg(8)+128+i*8},64,unwind.integer_sources[i]);
            }
            return 0;
        }();
    } else if (symbol == "RtlUnwindEx" || symbol == "RtlUnwind" || symbol == "_local_unwind") {
        if(x86_)throw HostCallFault("RtlUnwindEx 僅支援 AMD64；Win32 請使用 RtlUnwind");
        const auto target=arg(0),ip=arg(1),record=symbol=="_local_unwind"?UINT64_C(0):arg(2),value=symbol=="_local_unwind"?UINT64_C(0):arg(3);
        const auto output_context=symbol=="RtlUnwindEx"?arg(4):UINT64_C(0);
        if(output_context)memory.check(GuestAddress{output_context},1232,Access::Write);
        if(record && memory.load(GuestAddress{record},32)==0x80000026U){
            if(const auto* image=module_image(ip,true);image && image->guard_long_jump &&
               !std::binary_search(image->guard_long_jump_targets.begin(),image->guard_long_jump_targets.end(),static_cast<std::uint32_t>(ip-image->base)))return 0xc0000409U;
        }
        if(symbol=="RtlUnwindEx" && arg(5))memory.check(GuestAddress{arg(5)},216,Access::Write);
        const bool in_search=!exceptions_.stack.empty() && exceptions_.stack.back().stage==ExceptionStage::Search &&
            std::any_of(exceptions_.stack.back().frames.begin(),exceptions_.stack.back().frames.end(),[&](const auto& f){return f.unwind.establisher==target;});
        const bool resuming=!exceptions_.stack.empty() && exceptions_.stack.back().unwind_origin_pc==state.rip.value && exceptions_.stack.back().unwind_origin_sp==state.reg(Gpr::Rsp);
        if(!in_search && !resuming) {
            std::vector<std::uint64_t> parameters;std::uint32_t code=0xc0000027,flags_value=0;
            if(record) {
                code=static_cast<std::uint32_t>(memory.load(GuestAddress{record},32));flags_value=static_cast<std::uint32_t>(memory.load(GuestAddress{record+4},32))&1U;
                const auto count=memory.load(GuestAddress{record+24},32);if(count>15)throw HostCallFault("RtlUnwindEx 例外參數過多");
                for(std::uint64_t i=0;i<count;++i)parameters.push_back(memory.load(GuestAddress{record+32+i*8},64));
            }
            auto caller=state;arg.return_to(caller,0);begin_exception(caller,memory,code,flags_value,parameters);
            auto& walking=exceptions_.stack.back();walking.unwound=true;walking.unwind_origin_pc=state.rip.value;walking.unwind_origin_sp=state.reg(Gpr::Rsp);
        }
        if(!in_search){
            auto& walking=exceptions_.stack.back();
            for(;;) {
                const auto appended=append_exception_frame(state,memory,walking);if(!appended)return {};if(!*appended)break;
                const auto& frame=walking.frames.back();if(frame.unwind.establisher==target)break;
                if(frame.unwind.establisher>target)throw HostCallFault("RtlUnwindEx 目標堆疊順序不合法");
                walking.walk=frame.unwind.caller;walking.unwound=true;
            }
        }
        auto& dispatch = exceptions_.stack.back();
        dispatch.unwind_origin_pc=dispatch.unwind_origin_sp=0;
        dispatch.unwind_context=output_context;
        const auto frame = std::find_if(dispatch.frames.begin(), dispatch.frames.end(), [&](const auto& f) { return f.unwind.establisher == target; });
        if (frame == dispatch.frames.end()) throw HostCallFault("RtlUnwindEx 目標框架不在搜尋鏈內");
        if(record && memory.load(GuestAddress{record},32)==0x80000029U){
            const auto count=memory.load(GuestAddress{record+24},32);
            if(!count || count>15)throw HostCallFault("STATUS_UNWIND_CONSOLIDATE 參數數目不合法");
            memory.check(GuestAddress{record},32+static_cast<std::size_t>(count)*8,Access::Read);
            dispatch.consolidate_record=record;dispatch.consolidate_context=symbol=="RtlUnwindEx"?arg(4):0;
            dispatch.consolidate_origin=state;dispatch.record=record;dispatch.code=0x80000029U;
            dispatch.flags=static_cast<std::uint32_t>(memory.load(GuestAddress{record+4},32))&1U;
        }
        begin_unwind(state, memory, static_cast<std::size_t>(frame - dispatch.frames.begin()),ip,value);return std::nullopt;
    } else if (symbol == "__C_specific_handler") {
        if(!x86_){
            const auto base=crt_search::image_address(false);
            state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at("frameCSpecific")};
            return {};
        }
        if (exceptions_.stack.empty()) throw HostCallFault("C specific handler 沒有例外派送狀態");
        auto& dispatch = exceptions_.stack.back();
        if (arg(0) != dispatch.record || arg(3) != dispatch.dispatcher) throw HostCallFault("C specific handler 的 DispatcherContext 不符");
        const auto* image=unwind_image(memory,memory.load(GuestAddress{dispatch.dispatcher},64),memory.load(GuestAddress{dispatch.dispatcher+16},64));
        if(!image)throw HostCallFault("C specific handler 所屬映像已不存在");
        const auto data = memory.load(GuestAddress{dispatch.dispatcher + 56}, 64), count = memory.load(GuestAddress{data}, 32);
        if (count > 4096) throw HostCallFault("SEH scope table 過大");
        dispatch.scopes.clear();dispatch.scope_index=memory.load(GuestAddress{dispatch.dispatcher+72},32);
        if(dispatch.scope_index>count)throw HostCallFault("SEH ScopeIndex 超出範圍");
        for (std::uint64_t i = 0; i < count; ++i) {
            const auto at = data + 4 + i * 16;
            SehScope scope{static_cast<std::uint32_t>(memory.load(GuestAddress{at}, 32)), static_cast<std::uint32_t>(memory.load(GuestAddress{at + 4}, 32)),
                static_cast<std::uint32_t>(memory.load(GuestAddress{at + 8}, 32)), static_cast<std::uint32_t>(memory.load(GuestAddress{at + 12}, 32))};
            if (scope.begin >= scope.end || scope.end > image->size || scope.target >= image->size || (scope.filter > 1 && scope.filter >= image->size)) throw HostCallFault("SEH scope RVA 不合法");
            dispatch.scopes.push_back(scope);
        }
        if (dispatch.stage == ExceptionStage::Unwind)return seh_finally_result(state,memory);
        return seh_filter_result(state, memory, 0);
    }
    arg.return_to(state, result); return std::nullopt;
}
#include "crt_x86_jump_handlers.inc"
}
