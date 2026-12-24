#include "x64arm/windows_unwind.hpp"
#include "x64arm/x87_fp.hpp"
#include "x64arm/host_services.hpp"
#include "x64arm/decoder.hpp"
#include "x64arm/startup_profile.hpp"
#include <algorithm>
#include <array>
#include <type_traits>
#include <atomic>
#include <string_view>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <set>
#if defined(__APPLE__) && defined(__aarch64__)
#include <sys/mman.h>
#endif

namespace x64arm {
#if defined(__APPLE__) && defined(__aarch64__)
void* detail::allocate_pe_table_pages(std::size_t bytes){
    auto* p=::mmap(nullptr,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
    if(p==MAP_FAILED)throw std::bad_alloc();
    return p;
}
void detail::release_pe_table_pages(void* p,std::size_t bytes) noexcept {
    ::munmap(p,bytes);
}
#endif
namespace {
std::uint64_t checked_add(std::uint64_t base, std::uint64_t offset) {
    if (offset > UINT64_MAX - base) throw HostCallFault("unwind 地址溢位");
    return base + offset;
}
std::uint64_t rva(const RuntimeImage& image, std::uint64_t offset, std::size_t size) {
    if (offset > image.size || size > image.size - offset) throw HostCallFault("unwind RVA 超出映像");
    return image.base + offset;
}
bool nonvolatile(unsigned reg) { return reg == 3 || reg == 5 || reg == 6 || reg == 7 || reg >= 12; }
struct Code { unsigned offset, operation, info; std::uint64_t argument; };
struct Info { unsigned flags, prolog, frame, frame_offset; std::vector<Code> codes; std::uint64_t tail; unsigned version{}, epilog_size{}; std::vector<unsigned> epilogs; };
class ImageMemoryView {
    std::vector<UnwindMappingView> mappings_;
    mutable const UnwindMappingView* recent_{};
    const UnwindMappingView* locate(GuestAddress address) const {
        const auto contains=[&](const auto& mapping){return address.value>=mapping.base.value && address.value-mapping.base.value<mapping.bytes.size();};
        if(recent_ && contains(*recent_))return recent_;
        auto found=std::upper_bound(mappings_.begin(),mappings_.end(),address.value,
            [](auto value,const auto& mapping){return value<mapping.base.value;});
        if(found==mappings_.begin() || !contains(*--found))return nullptr;
        return recent_=&*found;
    }
public:
    explicit ImageMemoryView(std::span<const UnwindMappingView> mappings):mappings_(mappings.begin(),mappings.end()){
        std::sort(mappings_.begin(),mappings_.end(),[](const auto& a,const auto& b){return a.base.value<b.base.value;});
        std::uint64_t end=0;
        for(const auto& mapping:mappings_){
            if(mapping.bytes.empty() || mapping.bytes.size()>UINT64_MAX-mapping.base.value || mapping.base.value<end || (mapping.permissions&~7U))
                throw HostCallFault("unwind 區段視圖範圍或權限不合法");
            end=mapping.base.value+mapping.bytes.size();
        }
    }
    bool mapped(GuestAddress address)const{return locate(address)!=nullptr;}
    void check(GuestAddress address,std::size_t size,Access access)const{
        if(size>UINT64_MAX-address.value)throw MemoryFault(address,access,size,"客體存取地址加法溢位");
        auto cursor=address;auto remaining=size;
        while(remaining){
            const auto* mapping=locate(cursor);
            if(!mapping)throw MemoryFault(cursor,access,size,"客體地址未映射");
            if(!(mapping->permissions&permission(access)))throw MemoryFault(cursor,access,size,"客體記憶體權限不足");
            const auto count=std::min(remaining,mapping->bytes.size()-static_cast<std::size_t>(cursor.value-mapping->base.value));
            cursor.value+=count;remaining-=count;
        }
    }
    std::uint64_t load(GuestAddress address,std::uint8_t width)const{
        const unsigned size=width/8U;check(address,size,Access::Read);
        std::uint64_t result=0;unsigned shift=0;
        for(unsigned remaining=size;remaining;){
            const auto* mapping=locate(address);
            const auto offset=static_cast<std::size_t>(address.value-mapping->base.value);
            const auto count=static_cast<unsigned>(std::min<std::size_t>(remaining,mapping->bytes.size()-offset));
            for(unsigned n=0;n<count;++n,shift+=8)result|=std::uint64_t{mapping->bytes[offset+n]}<<shift;
            address.value+=count;remaining-=count;
        }
        return result;
    }
};
template<class Memory>
Info parse(const Memory& memory, const RuntimeImage& image, std::uint64_t unwind, bool executing = true) {
    const auto at = rva(image, unwind, 4);
    const auto load = [&](std::uint64_t offset, std::uint8_t width) { return memory.load(GuestAddress{rva(image, unwind + offset, width / 8U)}, width); };
    const auto header = load(0, 8), count = load(2, 8), fp = load(3, 8);
    // 純 header／WORD codes 的手寫 assembly 紀錄可緊接前一紀錄，不必
    // 為不存在的 DWORD handler／chain 欄位補齊；有尾端欄位時仍要求 DWORD 對齊。
    if((unwind&1U) || ((unwind&2U) && (header>>3)))throw HostCallFault("UNWIND_INFO 未對齊");
    if (((header & 7) != 1 && (header & 7) != 2) || header >> 3 > 7 || ((header & 32) && (header & 24))) throw HostCallFault("UNWIND_INFO 只支援合法的版本 1／2 旗標");
    Info result{static_cast<unsigned>(header >> 3), static_cast<unsigned>(load(1, 8)), static_cast<unsigned>(fp & 15), static_cast<unsigned>(fp >> 4), {}, at + 4 + ((header>>3)?((count + 1) & ~UINT64_C(1)):count) * 2, 0, 0, {}};
    result.version=static_cast<unsigned>(header&7);
    // 手寫 leaf assembly 可使用 CONTEXT 中的 R10/R11 保存原 RSP；
    // 依四位元暫存器編碼還原，不把編譯器的非揮發保存慣例當作載入限制。
    if (!result.frame && result.frame_offset) throw HostCallFault("unwind frame register 不合法");
    bool saw_code=false;
    for (std::uint64_t i = 0; i < count;) {
        const auto offset = static_cast<unsigned>(load(4 + i * 2, 8)), opcode = static_cast<unsigned>(load(5 + i * 2, 8));
        const auto op = opcode & 15, info = opcode >> 4;
        if(op==6 && result.version==2 && !saw_code) {
            if(i==0) {
                if(!offset || info>1)throw HostCallFault("unwind v2 epilog 標頭不合法");
                result.epilog_size=offset;if(info)result.epilogs.push_back(offset);
            } else {
                const auto distance=(info<<8)|offset;
                if(distance)result.epilogs.push_back(distance);
            }
            ++i;continue;
        }
        // Windows 的 prolog 還原只比對「PC 偏移 ≥ CodeOffset」才套用，不要求 codes 遞減或落在 SizeOfProlog 內；
        // 保護殼／混淆產生的非典型紀錄仍可載入，執行時沿 virtual_unwind 的同一規則還原。
        unsigned slots = 1; std::uint64_t argument = 0;
        switch (op) {
        // OpInfo 是完整的四位元暫存器編號；手寫 assembly 也會保存揮發暫存器。
        // 沿用共同還原流程，不能以編譯器的 callee-saved 慣例拒絕有效紀錄。
        case 0: break;
        case 1: if (info > 1) throw HostCallFault("ALLOC_LARGE OpInfo 不合法"); slots = info ? 3U : 2U; break;
        case 2: argument = info * 8U + 8U; break;
        case 3: if (!result.frame) throw HostCallFault("SET_FPREG 缺少 frame register"); break;
        case 4: case 5: slots = op == 4 ? 2U : 3U; break;
        case 8: case 9: slots = op == 8 ? 2U : 3U; break;
        case 10: if (info > 1) throw HostCallFault("PUSH_MACHFRAME 不合法"); break;
        // 11：Intel 編譯器的 AVX-512 遮罩暫存器保存（kmov k<OpInfo>, [RSP+下一槽×8]），佔 2 槽；JVM 的 jsvml.dll 等使用。
        // Windows 載入時不驗證 unwind 資料；客體狀態不含 k 暫存器，還原時只需跳過，不影響整數／XMM 還原。
        case 11: if (info > 7) throw HostCallFault("SAVE_KREG OpInfo 不合法"); slots = 2U; break;
        default: throw HostCallFault("未支援的 unwind opcode");
        }
        if (slots > count - i) throw HostCallFault("unwind code 額外 slot 截斷");
        if (slots > 1) {
            argument = load(4 + (i + 1) * 2, slots == 2 ? 16 : 32);
            if (slots == 2) argument *= op == 8 ? 16U : 8U;
            if (argument % ((op == 8 || op == 9) ? 16U : 8U)) throw HostCallFault("unwind stack offset 未對齊");
        }
        // 載入驗證只需要完整檢查 opcode；真正還原堆疊時才保存執行清單。
        if(executing)result.codes.push_back({offset, op, info, argument});
        saw_code=true;i += slots;
    }
    // handler／chain 之前的 padding 必須存在；沒有尾端資料時只讀取實際 codes。
    memory.check(GuestAddress{rva(image, unwind, static_cast<std::size_t>(result.tail - at))}, static_cast<std::size_t>(result.tail - at), Access::Read);
    if (result.flags & 4) memory.check(GuestAddress{rva(image, result.tail - image.base, 12)}, 12, Access::Read);
    else if (result.flags & 3) {
        const auto handler = memory.load(GuestAddress{rva(image, result.tail - image.base, 4)}, 32);
        const GuestAddress target{rva(image, handler, 1)};
        // 載入只驗證 metadata 與映射；程式可在啟動後調整頁面保護。
        // 真正 unwind／派送時才要求 handler 可執行，不能因未使用的 handler 拒絕整個映像。
        if(executing)memory.check(target,1,Access::Execute);
        else if(!memory.mapped(target))throw HostCallFault("unwind handler 未映射");
    }
    return result;
}
template<class Memory>
RuntimeFunction chain(const Memory& memory, const RuntimeImage& image, std::uint64_t address) {
    const auto begin = memory.load(GuestAddress{address}, 32), end = memory.load(GuestAddress{address + 4}, 32), unwind = memory.load(GuestAddress{address + 8}, 32);
    // Windows 還原 chained 紀錄只讀其 UnwindData（之後套用全部 codes），起訖範圍不參與；保護殼可留下 begin>=end 的紀錄，
    // 此時不檢查範圍。合法範圍仍須落在可執行映像內，UnwindData 由 parse 驗證。
    if (begin < end)
        memory.check(GuestAddress{rva(image, begin, static_cast<std::size_t>(end - begin))}, static_cast<std::size_t>(end - begin), Access::Execute);
    return {static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end), static_cast<std::uint32_t>(unwind)};
}
RuntimeFunction primary_function(const GuestMemory& memory, const RuntimeImage& image, RuntimeFunction function) {
    std::array<std::uint32_t,32> visited{};std::size_t depth=0;
    for(;;) {
        if(depth==visited.size() || std::find(visited.begin(),visited.begin()+depth,function.unwind)!=visited.begin()+depth)
            throw HostCallFault("chained unwind 循環或過深");
        visited[depth++]=function.unwind;
        const auto info=parse(memory,image,function.unwind,false);
        if(!(info.flags&4))return function;
        function=chain(memory,image,info.tail);
    }
}
struct EpilogResult {GuestState caller;std::array<std::uint64_t,16> integer_sources{};};
std::optional<EpilogResult> epilog(const GuestMemory& memory, const RuntimeImage& image, const RuntimeFunction& function, const GuestState& context) {
    EpilogResult result{context};auto& next=result.caller;bool first = true;
    // x64 ABI epilog 僅允許 stack adjustment、POP 與 RET／向函式外 JMP。
    for (unsigned i = 0; i < 20; ++i) {
        const auto decoded = Decoder{}.decode_at(memory, next.rip);
        if (decoded.status != DecodeStatus::Ok) return std::nullopt;
        const auto& instruction = decoded.instruction;
        const auto& a = instruction.operands[0]; const auto& b = instruction.operands[1];
        const auto following = GuestAddress{checked_add(next.rip.value, instruction.length)};
        if (first && instruction.opcode == Opcode::Add && a.kind == OperandKind::Register && a.reg.index == Gpr::Rsp && a.width == 64 && b.kind == OperandKind::Immediate) {
            next.reg(Gpr::Rsp) = checked_add(next.reg(Gpr::Rsp), b.immediate);
        } else if (first && instruction.opcode == Opcode::Lea && a.kind == OperandKind::Register && a.reg.index == Gpr::Rsp && b.kind == OperandKind::Memory && b.memory.base && nonvolatile(static_cast<unsigned>(b.memory.base->index)) && !b.memory.index) {
            next.reg(Gpr::Rsp) = effective_address(b, instruction, next, following).value;
        } else if (instruction.opcode == Opcode::Pop && a.kind == OperandKind::Register && a.width == 64 && nonvolatile(static_cast<unsigned>(a.reg.index))) {
            result.integer_sources[static_cast<unsigned>(a.reg.index)]=next.reg(Gpr::Rsp);
            next.reg(a.reg.index) = memory.load(GuestAddress{next.reg(Gpr::Rsp)}, 64); next.reg(Gpr::Rsp) = checked_add(next.reg(Gpr::Rsp), 8);
        } else if (instruction.opcode == Opcode::Ret) {
            next.rip = GuestAddress{memory.load(GuestAddress{next.reg(Gpr::Rsp)}, 64)};
            next.reg(Gpr::Rsp) = checked_add(next.reg(Gpr::Rsp), 8 + (instruction.operand_count ? a.immediate : 0)); return result;
        } else if (instruction.opcode == Opcode::Jmp) {
            // 尾呼叫的 caller context 仍取 return slot，不執行跳躍目標。
            if (a.kind == OperandKind::Immediate) {
                const auto target = following.value + a.immediate;
                if (target >= image.base + function.begin && target < image.base + function.end) return std::nullopt;
                // MSVC 可將同一函式拆成多個 RUNTIME_FUNCTION；跨分段跳躍不是尾呼叫。
                // 比對完整 primary 身分，避免合併僅共用相同 xdata 的獨立函式。
                if(const auto* destination=lookup_function(image,target);destination &&
                   primary_function(memory,image,*destination)==primary_function(memory,image,function))return std::nullopt;
            } else {
                // ABI 以編碼區分尾呼叫與一般間接分支：記憶體 JMP 僅允許
                // ModRM.mod=00；暫存器 JMP 必須明確帶 REX.W。
                // 例如不帶 W 的 JMP R9 可用於函式內跳躍表，應改走 xdata，
                // 不能拒絕展開或把尚未釋放的 stack allocation 當成 return slot。
                std::size_t opcode=0;unsigned rex=0;
                if (instruction.bytes[0]>=0x40 && instruction.bytes[0]<=0x4f) {
                    rex=instruction.bytes[0];++opcode;
                }
                if (opcode+1>=instruction.length || instruction.bytes[opcode]!=0xff) return std::nullopt;
                const auto modrm=instruction.bytes[opcode+1];
                if (((modrm>>3)&7U)!=4U || a.width!=64) return std::nullopt;
                if (a.kind==OperandKind::Memory) {
                    if ((modrm&0xc0U)!=0) return std::nullopt;
                } else if (a.kind==OperandKind::Register) {
                    if ((modrm&0xc0U)!=0xc0U || !(rex&8U)) return std::nullopt;
                } else return std::nullopt;
            }
            next.rip = GuestAddress{memory.load(GuestAddress{next.reg(Gpr::Rsp)}, 64)};
            next.reg(Gpr::Rsp) = checked_add(next.reg(Gpr::Rsp), 8); return result;
        } else return std::nullopt;
        next.rip = following; first = false;
        if (next.rip.value >= image.base + function.end) return std::nullopt;
    }
    return std::nullopt;
}
}
const RuntimeFunction* lookup_function(const RuntimeImage& image, std::uint64_t pc, std::uint64_t function_entry) {
    if (pc < image.base || pc - image.base >= image.size) return nullptr;
    const auto offset = pc - image.base;
    if(function_entry){
        if(function_entry<image.function_table)return nullptr;
        const auto delta=function_entry-image.function_table;
        if(delta%12 || delta/12>=image.functions.size())return nullptr;
        const auto& row=image.functions[static_cast<std::size_t>(delta/12)];
        return row.begin<=offset && offset<row.end?&row:nullptr;
    }
    if(image.unsorted_functions){
        // 未排序的動態表：與 Windows 的 RF_UNSORTED 相同逐筆比對，取第一筆涵蓋位址的項目。
        for(const auto& function:image.functions)if(function.begin<=offset && offset<function.end)return &function;
        return nullptr;
    }
    auto found = std::upper_bound(image.functions.begin(), image.functions.end(), offset,
        [](std::uint64_t value, const RuntimeFunction& function) { return value < function.begin; });
    while(found!=image.functions.begin()){
        const auto& function=*--found;
        if(function.begin>=function.end)continue;
        return offset<function.end?&function:nullptr;
    }
    return nullptr;
}
namespace {
template<class Memory>
void validate_unwind_impl(const Memory& memory, const RuntimeImage& image) {
    // Windows 載入器不解析 UNWIND_INFO，只在查詢／展開時讀當下內容。加殼映像的 xdata 在載入時可能還是零
    //（只有虛擬大小的 section，執行期才解開），版本／旗標尚不合法的紀錄留給執行期 parse 驗證，不在載入時拒絕整個映像。
    const auto unpacked=[&](std::uint64_t unwind){
        const auto header=memory.load(GuestAddress{rva(image,unwind,1)},8);
        return ((header&7)==1 || (header&7)==2) && !((header&32) && (header&24));
    };
    // 只在本次不可變映像的驗證期間重用完整 RVA。相同 xdata 可對應大量
    // 不同函式。帶 epilog 的記錄仍須按各自長度驗證，鏈結仍須重走父層。
    // 可變的 GuestMemory 一律讀取目前內容。
    constexpr bool immutable=std::is_same_v<Memory,ImageMemoryView>;
    std::array<std::uint32_t,immutable?1024:1> verified{};
    for (const auto& function : image.functions) {
        if(function.begin>=function.end)continue;
        const auto slot=(function.unwind>>2)%verified.size();
        if constexpr(immutable){
            if(function.unwind && verified[slot]==function.unwind)continue;
        }
        auto current = function;std::array<std::uint32_t,32> visited{};std::size_t depth=0;
        for (;;) {
            if(depth==visited.size() || std::find(visited.begin(),visited.begin()+depth,current.unwind)!=visited.begin()+depth)throw HostCallFault("chained unwind 循環或過深");
            visited[depth++]=current.unwind;
            if(!unpacked(current.unwind))break;
            const auto info = parse(memory, image, current.unwind, false);
            // Windows 以 ControlPc 相對 CodeOffset 決定要還原的操作；SizeOfProlog
            // 可大於此筆函式範圍（例如重排後共用 xdata），不是載入時的範圍限制。
            // v2 的實際 epilog 描述仍須完整落在函式內，避免減法下溢。
            const auto length=current.end-current.begin;
            for(const auto distance:info.epilogs)
                if(info.prolog>length || distance<info.epilog_size || distance>length-info.prolog)
                    throw HostCallFault("unwind v2 epilog 超出函式範圍");
            if (!(info.flags & 4)) {
                if constexpr(immutable){
                    if(depth==1 && info.epilogs.empty())verified[slot]=function.unwind;
                }
                break;
            }
            const auto linked = chain(memory, image, info.tail);
            if(!unpacked(linked.unwind))break;
            const auto parent = parse(memory, image, linked.unwind, false);
            if (info.frame != parent.frame || info.frame_offset != parent.frame_offset) throw HostCallFault("chained unwind frame register 不一致");
            current = linked;
        }
    }
}
}
void validate_unwind(const GuestMemory& memory, const RuntimeImage& image) {
    startup_profile::Scope measurement("unwind","validate_memory",true);
    validate_unwind_impl(memory,image);
}
void validate_unwind(std::span<const UnwindMappingView> mappings, const RuntimeImage& image) {
    startup_profile::Scope measurement("unwind","validate_image",true);
    validate_unwind_impl(ImageMemoryView{mappings},image);
}
UnwindResult virtual_unwind(const GuestMemory& memory, const RuntimeImage& image, std::uint64_t pc, const GuestState& context, unsigned handler_type, std::uint64_t function_entry) {
    UnwindResult result{context, context.reg(Gpr::Rsp), 0, 0, 0};
    auto& next = result.caller;
    const auto* found = lookup_function(image, pc, function_entry);
    if(function_entry && !found)throw HostCallFault("RUNTIME_FUNCTION entry 不符合 ControlPc");
    if (!found) {
        next.rip = GuestAddress{memory.load(GuestAddress{next.reg(Gpr::Rsp)}, 64)};
        next.reg(Gpr::Rsp) = checked_add(next.reg(Gpr::Rsp), 8); return result;
    }
    result.function_entry = image.function_table + static_cast<std::uint64_t>(found - image.functions.data()) * 12;
    auto current = *found;
    const auto initial = parse(memory, image, current.unwind);
    const auto prolog_offset = pc - image.base - current.begin;
    bool frame_set = prolog_offset >= initial.prolog;
    for (const auto& code : initial.codes) if (code.operation == 3 && code.offset <= prolog_offset) frame_set = true;
    if (initial.frame && frame_set) result.establisher = context.gpr[initial.frame] - initial.frame_offset * 16U;
    const bool in_epilog=initial.version==1 || std::any_of(initial.epilogs.begin(),initial.epilogs.end(),[&](unsigned distance){const auto begin=std::uint64_t{current.end}-distance;return pc-image.base>=begin && pc-image.base-begin<initial.epilog_size;});
    if (prolog_offset >= initial.prolog && in_epilog) {
        auto at_pc = context; at_pc.rip = GuestAddress{pc};
        if (const auto caller = epilog(memory, image, current, at_pc)) { result.caller = caller->caller;result.integer_sources=caller->integer_sources;return result; }
    }
    std::set<std::uint32_t> visited;
    bool first = true;
    for (;;) {
        if (visited.size() >= 32 || !visited.insert(current.unwind).second) throw HostCallFault("chained unwind 循環或過深");
        const auto info = parse(memory, image, current.unwind);
        for (const auto& code : info.codes) {
            if (first && code.offset > prolog_offset) continue;
            auto& sp = next.reg(Gpr::Rsp);
            switch (code.operation) {
            case 0: result.integer_sources[code.info]=sp;next.gpr[code.info] = memory.load(GuestAddress{sp}, 64); sp = checked_add(sp, 8); break;
            case 1: case 2: sp = checked_add(sp, code.argument); break;
            case 3: sp = next.gpr[info.frame] - info.frame_offset * 16U; break;
            case 4: case 5: result.integer_sources[code.info]=checked_add(sp, code.argument);next.gpr[code.info] = memory.load(GuestAddress{result.integer_sources[code.info]}, 64); break;
            case 8: case 9: result.floating_sources[code.info]=checked_add(sp, code.argument);memory.read(GuestAddress{result.floating_sources[code.info]}, next.xmm[code.info]); break;
            case 11: break; // 遮罩暫存器不在客體狀態內
            case 10: {
                const auto frame = checked_add(sp, code.info * 8U);
                next.rip = GuestAddress{memory.load(GuestAddress{frame}, 64)};
                next.rflags = memory.load(GuestAddress{frame + 16}, 64);
                sp = memory.load(GuestAddress{frame + 24}, 64); result.machine_frame = true; return result;
            }
            default: throw HostCallFault("未支援的 unwind code");
            }
        }
        if (info.flags & 4) { current = chain(memory, image, info.tail); first = false; continue; }
        if ((info.flags & handler_type) && prolog_offset >= initial.prolog) {
            result.handler = image.base + memory.load(GuestAddress{info.tail}, 32); result.handler_data = info.tail + 4; result.handler_flags = info.flags;
        }
        break;
    }
    next.rip = GuestAddress{memory.load(GuestAddress{next.reg(Gpr::Rsp)}, 64)};
    next.reg(Gpr::Rsp) = checked_add(next.reg(Gpr::Rsp), 8); return result;
}
void write_context(GuestMemory& memory, std::uint64_t address, const GuestState& state) {
    write_context(memory,address,state,memory.execution_mode());
}
namespace {
// 客體可見的 EFLAGS：使用者模式 IF 恆為 1（POPF 不能清除），與 PUSHF 推入值一致；內部狀態不保存 IF。
std::uint64_t visible_flags(const GuestState& state) noexcept {return state.rflags|UINT64_C(0x200);}
// Windows 由 trap frame 轉 CONTEXT 時，DR7 沒有任何本地啟用位元（0x55）就把 DR0～DR7 全部回報為 0；
// 有啟用時回報保存的值，DR6 只保留使用者模式合法位元（0xe00f），不回報 CPU 重設值的保留位元。
std::array<std::uint64_t,6> visible_debug_registers(const GuestState& state) noexcept {
    const auto& d=state.debug_registers;
    if(!(d[5]&0x55U))return {};
    return {d[0],d[1],d[2],d[3],d[4]&0xe00fU,d[5]};
}
}
void write_context(GuestMemory& memory, std::uint64_t address, const GuestState& state, ExecutionMode mode) {
    const auto debug=visible_debug_registers(state);
    if(mode==ExecutionMode::X86) {
        memory.write(GuestAddress{address},std::array<std::uint8_t,716>{});
        memory.store(GuestAddress{address},32,0x1002f); // i386 CONTROL／INTEGER／SEGMENTS／FLOAT／EXTENDED
        for(std::size_t i=0;i<6;++i)memory.store(GuestAddress{address+4+i*4},32,debug[i]);
        constexpr std::array registers{Gpr::Rdi,Gpr::Rsi,Gpr::Rbx,Gpr::Rdx,Gpr::Rcx,Gpr::Rax,Gpr::Rbp};
        for(std::size_t i=0;i<registers.size();++i)memory.store(GuestAddress{address+156+i*4},32,state.reg(registers[i]));
        constexpr std::array<unsigned,6> segments{148,188,200,152,144,140};
        for(std::size_t i=0;i<segments.size();++i)memory.store(GuestAddress{address+segments[i]},32,state.segments[i]);
        memory.store(GuestAddress{address+184},32,state.rip.value);memory.store(GuestAddress{address+192},32,visible_flags(state));memory.store(GuestAddress{address+196},32,state.reg(Gpr::Rsp));
        memory.store(GuestAddress{address+28},32,state.x87_control);memory.store(GuestAddress{address+32},32,state.x87_status);memory.store(GuestAddress{address+36},32,state.x87_tag);
        memory.store(GuestAddress{address+40},32,state.x87_instruction_pointer);memory.store(GuestAddress{address+44},32,state.x87_code_selector|(std::uint32_t{state.x87_opcode}<<16));
        memory.store(GuestAddress{address+48},32,state.x87_data_pointer);memory.store(GuestAddress{address+52},32,state.x87_data_selector);
        const auto fx=address+204;
        memory.store(GuestAddress{fx},16,state.x87_control);memory.store(GuestAddress{fx+2},16,state.x87_status);memory.store(GuestAddress{fx+6},16,state.x87_opcode);
        memory.store(GuestAddress{fx+8},32,state.x87_instruction_pointer);memory.store(GuestAddress{fx+12},16,state.x87_code_selector);
        memory.store(GuestAddress{fx+16},32,state.x87_data_pointer);memory.store(GuestAddress{fx+20},16,state.x87_data_selector);
        memory.store(GuestAddress{fx+24},32,state.mxcsr);memory.store(GuestAddress{fx+28},32,0xffff);
        unsigned abridged=0;
        for(unsigned i=0;i<8;++i){
            if(((state.x87_tag>>(i*2))&3U)!=3)abridged|=1U<<i;
            const auto physical=(((state.x87_status>>11)&7U)+i)&7U;
            for(const auto at:{address+56+i*10,fx+32+i*16}){memory.store(GuestAddress{at},64,state.x87[physical].significand);memory.store(GuestAddress{at+8},16,state.x87[physical].sign_exponent);}
            memory.write(GuestAddress{fx+160+i*16},state.xmm[i]);
        }
        memory.store(GuestAddress{fx+4},8,abridged);return;
    }
    memory.write(GuestAddress{address}, std::array<std::uint8_t, 1232>{});
    memory.store(GuestAddress{address + 48}, 32, 0x10000b); // AMD64 CONTROL | INTEGER | FLOATING_POINT
    memory.store(GuestAddress{address + 52}, 32, state.mxcsr);
    constexpr std::array<unsigned,6> segment_offsets{60,56,66,58,62,64};
    for(std::size_t i=0;i<6;++i)memory.store(GuestAddress{address+segment_offsets[i]},16,state.segments[i]);
    memory.store(GuestAddress{address + 68}, 32, visible_flags(state));
    for(std::size_t i=0;i<6;++i)memory.store(GuestAddress{address+72+i*8},64,debug[i]);
    for (std::size_t i = 0; i < 16; ++i) memory.store(GuestAddress{address + 120 + i * 8}, 64, state.gpr[i]);
    memory.store(GuestAddress{address + 248}, 64, state.rip.value);
    memory.store(GuestAddress{address + 256}, 16, state.x87_control); memory.store(GuestAddress{address + 258}, 16, state.x87_status);
    memory.store(GuestAddress{address + 262},16,state.x87_opcode);
    memory.store(GuestAddress{address + 264},32,state.x87_instruction_pointer);memory.store(GuestAddress{address + 268},16,state.x87_code_selector);
    memory.store(GuestAddress{address + 272},32,state.x87_data_pointer);memory.store(GuestAddress{address + 276},16,state.x87_data_selector);
    unsigned abridged = 0;
    for (unsigned i = 0; i < 8; ++i) {
        if (((state.x87_tag >> (i * 2)) & 3U) != 3) abridged |= 1U << i;
        const auto physical = (((state.x87_status >> 11) & 7U) + i) & 7U;
        memory.store(GuestAddress{address + 288 + i * 16}, 64, state.x87[physical].significand);
        memory.store(GuestAddress{address + 296 + i * 16}, 16, state.x87[physical].sign_exponent);
    }
    memory.store(GuestAddress{address + 260}, 8, abridged);
    memory.store(GuestAddress{address + 280}, 32, state.mxcsr); memory.store(GuestAddress{address + 284}, 32, 0xffff);
    for (std::size_t i = 0; i < 16; ++i) memory.write(GuestAddress{address + 416 + i * 16}, state.xmm[i]);
}
namespace {
GuestState read_context_flags(const GuestMemory& memory, std::uint64_t address, const GuestState& previous, std::optional<std::uint32_t> forced);
}
GuestState read_context(const GuestMemory& memory, std::uint64_t address, const GuestState& previous) {
    return read_context_flags(memory,address,previous,std::nullopt);
}
GuestState read_exception_context(const GuestMemory& memory,std::uint64_t address,const GuestState& original) {
    auto state=read_context(memory,address,original);
    if(memory.execution_mode()!=ExecutionMode::X86 || (memory.load(GuestAddress{address},32)&0x28)!=0x28)
        return state;
    // 兩份保存區在派送時來自同一個快照。CRT 可以只修改 FloatSave，
    // SIMD 處理常式則可只修改 FXSAVE（含 MMX）。保留各自修改的欄位。
    const auto legacy=read_context_flags(memory,address,original,0x10008u);
    const auto overlay=[&](auto member){
        if(legacy.*member!=original.*member)state.*member=legacy.*member;
    };
    overlay(&GuestState::x87_control);
    overlay(&GuestState::x87_status);
    overlay(&GuestState::x87_opcode);
    overlay(&GuestState::x87_instruction_pointer);
    overlay(&GuestState::x87_code_selector);
    overlay(&GuestState::x87_data_pointer);
    overlay(&GuestState::x87_data_selector);
    for(unsigned i=0;i<8;++i){
        if(legacy.x87[i]!=original.x87[i])state.x87[i]=legacy.x87[i];
        const auto mask=3U<<(2*i);
        if((legacy.x87_tag^original.x87_tag)&mask)
            state.x87_tag=static_cast<std::uint16_t>((state.x87_tag&~mask)|(legacy.x87_tag&mask));
    }
    return state;
}
GuestState read_context_registers(const GuestMemory& memory, std::uint64_t address, const GuestState& previous) {
    if(memory.execution_mode()==ExecutionMode::X86)throw HostCallFault("RtlVirtualUnwind 僅支援 AMD64 CONTEXT");
    // 只取控制與整數暫存器，再直接讀 XMM（展開會還原 XMM6～15）；MXCSR 與 x87 欄位不讀也不驗證（呼叫端可能未初始化）。
    auto state=read_context_flags(memory,address,previous,0x100003U);
    for (std::size_t i = 0; i < 16; ++i) memory.read(GuestAddress{address + 416 + i * 16}, state.xmm[i]);
    return state;
}
void write_context_registers(GuestMemory& memory, std::uint64_t address, const GuestState& state) {
    memory.check(GuestAddress{address},1232,Access::Write);
    memory.store(GuestAddress{address + 68}, 32, visible_flags(state));
    for (std::size_t i = 0; i < 16; ++i) memory.store(GuestAddress{address + 120 + i * 8}, 64, state.gpr[i]);
    memory.store(GuestAddress{address + 248}, 64, state.rip.value);
    for (std::size_t i = 0; i < 16; ++i) memory.write(GuestAddress{address + 416 + i * 16}, state.xmm[i]);
}
namespace {
namespace {
// 診斷（X64ARM_TRACE_TRAP_FLAG=1，預設關閉）：客體以 CONTEXT 要求設定 TF（單步）時記錄位址與次數；目前 TF 不保存。
// TF 單步（X64ARM_CPU_TRAP_FLAG=1）：CONTEXT 的 TF 隨 NtContinue／SetThreadContext 生效，由核心在下一條指令後產生單步陷阱。
std::uint64_t context_flag_mask() noexcept {
    static const bool trap=[] {const auto* value=std::getenv("X64ARM_CPU_TRAP_FLAG");return value && std::string_view(value)=="1";}();
    return trap?UINT64_C(0x10dd5):UINT64_C(0x10cd5);
}
void trace_trap_flag(std::uint64_t eflags,std::uint64_t rip) noexcept {
    static const bool enabled=std::getenv("X64ARM_TRACE_TRAP_FLAG")!=nullptr;
    if(!enabled || !(eflags&0x100U))return;
    static std::atomic<std::uint64_t> total{0};
    const auto count=total.fetch_add(1,std::memory_order_relaxed)+1;
    if(count<=64 || !(count&(count-1)))std::fprintf(stderr,"[trap_flag] count=%llu rip=%#llx eflags=%#llx\n",static_cast<unsigned long long>(count),static_cast<unsigned long long>(rip),static_cast<unsigned long long>(eflags));
}
}
GuestState read_context_flags(const GuestMemory& memory, std::uint64_t address, const GuestState& previous, std::optional<std::uint32_t> forced) {
    if(memory.execution_mode()==ExecutionMode::X86){
        memory.check(GuestAddress{address},716,Access::Read);auto state=previous;state.rep_compare={};
        const auto flags=forced ? *forced : memory.load(GuestAddress{address},32);if(!(flags&0x10000))throw HostCallFault("CONTEXT 缺少 i386 標記");
        if(flags&0x10){
            std::array<std::uint64_t,6> debug{};for(std::size_t i=0;i<6;++i)debug[i]=memory.load(GuestAddress{address+4+i*4},32);
            if(!cpu_debug::execution_control_supported(debug[5]))throw HostCallFault("CPU 尚未支援資料／I/O breakpoint comparator 或 general detect");
            debug[4]=(debug[4]&0xe00fU)|0xffff0ff0U;debug[5]=(debug[5]&0xffff0f55U)|0x400U;state.debug_registers=debug;
        }
        if(flags&2){constexpr std::array registers{Gpr::Rdi,Gpr::Rsi,Gpr::Rbx,Gpr::Rdx,Gpr::Rcx,Gpr::Rax};for(std::size_t i=0;i<registers.size();++i)state.reg(registers[i])=memory.load(GuestAddress{address+156+i*4},32);}
        if(flags&1){state.reg(Gpr::Rbp)=memory.load(GuestAddress{address+180},32);state.reg(Gpr::Rsp)=memory.load(GuestAddress{address+196},32);state.rip=GuestAddress{memory.load(GuestAddress{address+184},32)};state.rflags=(memory.load(GuestAddress{address+192},32)&context_flag_mask())|2U;trace_trap_flag(memory.load(GuestAddress{address+192},32),state.rip.value);}
        // Selector 只能回復目前的平面區段；任意 LDT／TEB 基底重設不屬 CONTEXT 子集。
        constexpr std::array<unsigned,6> segments{148,188,200,152,144,140};
        for(std::size_t i=0;i<segments.size();++i)if((flags&((i==1 || i==2)?1U:4U)) && memory.load(GuestAddress{address+segments[i]},16)!=state.segments[i])throw HostCallFault("CONTEXT 要求未支援的區段 selector 切換");
        if(flags&0x20){
            const auto fx=address+204;state.x87_control=static_cast<std::uint16_t>(memory.load(GuestAddress{fx},16));state.x87_status=static_cast<std::uint16_t>(memory.load(GuestAddress{fx+2},16));
            const auto abridged=memory.load(GuestAddress{fx+4},8);state.x87_tag=0;
            state.x87_opcode=static_cast<std::uint16_t>(memory.load(GuestAddress{fx+6},16));state.x87_instruction_pointer=memory.load(GuestAddress{fx+8},32);state.x87_code_selector=static_cast<std::uint16_t>(memory.load(GuestAddress{fx+12},16));
            state.x87_data_pointer=memory.load(GuestAddress{fx+16},32);state.x87_data_selector=static_cast<std::uint16_t>(memory.load(GuestAddress{fx+20},16));
            for(unsigned i=0;i<8;++i){const auto physical=(((state.x87_status>>11)&7U)+i)&7U;auto& value=state.x87[physical];value.significand=memory.load(GuestAddress{fx+32+i*16},64);value.sign_exponent=static_cast<std::uint16_t>(memory.load(GuestAddress{fx+40+i*16},16));state.x87_tag=static_cast<std::uint16_t>(state.x87_tag|(((abridged&(1U<<physical))?x87_tag(value):3U)<<(physical*2)));memory.read(GuestAddress{fx+160+i*16},state.xmm[i]);}
            state.mxcsr=static_cast<std::uint32_t>(memory.load(GuestAddress{fx+24},32));if(state.mxcsr&0xffff0000U)throw HostCallFault("CONTEXT 包含無效 MXCSR 保留位元");
        }else if(flags&8){
            state.x87_control=static_cast<std::uint16_t>(memory.load(GuestAddress{address+28},32));state.x87_status=static_cast<std::uint16_t>(memory.load(GuestAddress{address+32},32));state.x87_tag=static_cast<std::uint16_t>(memory.load(GuestAddress{address+36},32));
            state.x87_instruction_pointer=memory.load(GuestAddress{address+40},32);state.x87_code_selector=static_cast<std::uint16_t>(memory.load(GuestAddress{address+44},16));state.x87_opcode=static_cast<std::uint16_t>(memory.load(GuestAddress{address+46},16));state.x87_data_pointer=memory.load(GuestAddress{address+48},32);state.x87_data_selector=static_cast<std::uint16_t>(memory.load(GuestAddress{address+52},16));
            for(unsigned i=0;i<8;++i){auto& value=state.x87[(((state.x87_status>>11)&7U)+i)&7U];value.significand=memory.load(GuestAddress{address+56+i*10},64);value.sign_exponent=static_cast<std::uint16_t>(memory.load(GuestAddress{address+64+i*10},16));}
        }
        return state;
    }
    // CONTEXT 只包含架構狀態；外部還原後重新開始 REP，不能沿用宿主切片的續跑資訊。
    memory.check(GuestAddress{address}, 1232, Access::Read); auto state = previous;state.rep_compare={};
    const auto flags_value = forced?*forced:static_cast<std::uint32_t>(memory.load(GuestAddress{address + 48}, 32));
    if (!(flags_value & 0x100000)) throw HostCallFault("CONTEXT 缺少 AMD64 標記");
    if(flags_value&0x10){
        std::array<std::uint64_t,6> debug{};for(std::size_t i=0;i<6;++i)debug[i]=memory.load(GuestAddress{address+72+i*8},64);
        if(!cpu_debug::execution_control_supported(debug[5]))throw HostCallFault("CPU 尚未支援資料／I/O breakpoint comparator 或 general detect");
        debug[4]=(debug[4]&0xe00fU)|0xffff0ff0U;debug[5]=(debug[5]&0xffff0f55U)|0x400U;state.debug_registers=debug;
    }
    if (flags_value & 2) for (std::size_t i = 0; i < 16; ++i) if (i != 4) state.gpr[i] = memory.load(GuestAddress{address + 120 + i * 8}, 64);
    if (flags_value & 1) {
        state.reg(Gpr::Rsp) = memory.load(GuestAddress{address + 152}, 64);
        state.rip = GuestAddress{memory.load(GuestAddress{address + 248}, 64)};
        state.rflags = (memory.load(GuestAddress{address + 68}, 32) & context_flag_mask()) | 2;
        trace_trap_flag(memory.load(GuestAddress{address + 68}, 32),state.rip.value);
    }
    if (flags_value & 8) {
        state.x87_control = static_cast<std::uint16_t>(memory.load(GuestAddress{address + 256}, 16));
        state.x87_status = static_cast<std::uint16_t>(memory.load(GuestAddress{address + 258}, 16));
        state.x87_opcode=static_cast<std::uint16_t>(memory.load(GuestAddress{address + 262},16));
        state.x87_instruction_pointer=memory.load(GuestAddress{address + 264},32);state.x87_code_selector=static_cast<std::uint16_t>(memory.load(GuestAddress{address + 268},16));
        state.x87_data_pointer=memory.load(GuestAddress{address + 272},32);state.x87_data_selector=static_cast<std::uint16_t>(memory.load(GuestAddress{address + 276},16));
        const auto abridged = memory.load(GuestAddress{address + 260}, 8);
        state.x87_tag = 0;
        for (unsigned i = 0; i < 8; ++i) {
            const auto physical = (((state.x87_status >> 11) & 7U) + i) & 7U;
            auto& value = state.x87[physical];
            value.significand = memory.load(GuestAddress{address + 288 + i * 16}, 64);
            value.sign_exponent = static_cast<std::uint16_t>(memory.load(GuestAddress{address + 296 + i * 16}, 16));
            const auto tag = (abridged & (1U << physical)) ? x87_tag(value) : 3U;
            state.x87_tag = static_cast<std::uint16_t>(state.x87_tag | (tag << (physical * 2)));
        }
        state.mxcsr = static_cast<std::uint32_t>(memory.load(GuestAddress{address + 52}, 32));
        if (state.mxcsr & 0xffff0000U) throw HostCallFault("CONTEXT 包含無效 MXCSR 保留位元");
        for (std::size_t i = 0; i < 16; ++i) memory.read(GuestAddress{address + 416 + i * 16}, state.xmm[i]);
    }
    return state;
}
}
}
