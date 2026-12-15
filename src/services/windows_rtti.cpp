#include "msvcp_numeric_lifetime.hpp"
#include "x64arm/windows_services.hpp"
#include "msvc_exception_exports.hpp"
#include "concrt_exception.hpp"
#include "msvcp_string_host.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>

namespace x64arm {
namespace {
// MSVC x86 使用絕對指標；x64 的 RTTI／throw metadata 使用 32-bit image RVA。
// 結構依 Clang MicrosoftCXXABI 的編譯器輸出，不依物件名稱或呼叫位址判斷。
enum ExceptionKind : unsigned { BadCast,BadTypeid,NonRtti,Exception,BadAlloc,BadFunction,LogicError,LengthError,OutOfRange,RuntimeError,RegexError,InvalidArgument,OverflowError,SystemError,IosFailure,BadException,FutureError,ImproperLock,ImproperSchedulerAttach,ImproperSchedulerDetach,InvalidMultipleScheduling,InvalidSchedulerPolicyKey,InvalidSchedulerPolicyThreadSpecification,InvalidSchedulerPolicyValue,MissingWait,SchedulerResourceAllocationError,LegacyBadCast,LegacyBadTypeid,LegacyNonRtti,LegacyException,BadAlloc60,BadException60,BadCast60,BadTypeid60,NonRtti60,LogicError60,RuntimeError60,DomainError60,LengthError60,OutOfRange60,OverflowError60,RangeError60,UnderflowError60,
    IoFailure60,IoRuntime70,IoFailure70,IoRuntime90,IoFailure90,LogicError89,InvalidArgument89,IoSystemBase12,IoSystem12,IoFailure12,FutureError11,BadAlloc70,RangeError,
    ThreadLockError,ThreadResourceError,
#define CONCRT_EXCEPTION(kind,scope,versions,parent,sig) kind,
#include "concrt_exception_types.inc"
#undef CONCRT_EXCEPTION
    TypeCount };
static_assert(IoFailure60==static_cast<unsigned>(MsvcExceptionKind::Count));
struct ExceptionType {std::string_view name,message;unsigned parent;bool error_code;};
constexpr unsigned no_parent=UINT32_MAX;
constexpr std::array<ExceptionType,TypeCount> exception_types{{
    {".?AVbad_cast@std@@","Bad dynamic_cast",Exception,false},
    {".?AVbad_typeid@std@@","Attempted typeid of null pointer",Exception,false},
    {".?AV__non_rtti_object@std@@","Object has no readable RTTI",BadTypeid,false},
    {".?AVexception@std@@","Unknown exception",no_parent,false},
    {".?AVbad_alloc@std@@","bad allocation",Exception,false},
    {".?AVbad_function_call@std@@","bad function call",Exception,false},
    {".?AVlogic_error@std@@","logic error",Exception,false},
    {".?AVlength_error@std@@","length error",LogicError,false},
    {".?AVout_of_range@std@@","out of range",LogicError,false},
    {".?AVruntime_error@std@@","runtime error",Exception,false},
    {".?AVregex_error@std@@","regex_error",RuntimeError,true},
    {".?AVinvalid_argument@std@@","invalid argument",LogicError,false},
    {".?AVoverflow_error@std@@","overflow error",RuntimeError,false},
    {".?AVsystem_error@std@@","system error",RuntimeError,true},
    {".?AVfailure@ios_base@std@@","ios_base failure",SystemError,true},
    {".?AVbad_exception@std@@","bad exception",Exception,false},
    {".?AVfuture_error@std@@","future error",LogicError,true},
    {".?AVimproper_lock@Concurrency@@","Already locked",Exception,false},
    // 其他 Concurrency 例外：預設建構與 std::exception 相同沒有訊息。
    {".?AVimproper_scheduler_attach@Concurrency@@","Unknown exception",Exception,false},
    {".?AVimproper_scheduler_detach@Concurrency@@","Unknown exception",Exception,false},
    {".?AVinvalid_multiple_scheduling@Concurrency@@","Unknown exception",Exception,false},
    {".?AVinvalid_scheduler_policy_key@Concurrency@@","Unknown exception",Exception,false},
    {".?AVinvalid_scheduler_policy_thread_specification@Concurrency@@","Unknown exception",Exception,false},
    {".?AVinvalid_scheduler_policy_value@Concurrency@@","Unknown exception",Exception,false},
    {".?AVmissing_wait@Concurrency@@","Unknown exception",Exception,false},
    {".?AVscheduler_resource_allocation_error@Concurrency@@","Unknown exception",Exception,false},
    {".?AVbad_cast@@","Bad dynamic_cast",LegacyException,false},
    {".?AVbad_typeid@@","Attempted typeid of null pointer",LegacyException,false},
    {".?AV__non_rtti_object@@","Object has no readable RTTI",LegacyBadTypeid,false},
    {".?AVexception@@","Unknown exception",no_parent,false},
    {".?AVbad_alloc@std@@","bad allocation",LegacyException,false},
    {".?AVbad_exception@std@@","bad exception",LegacyException,false},
    {".?AVbad_cast@std@@","bad cast",LegacyException,false},
    {".?AVbad_typeid@std@@","bad typeid",LegacyException,false},
    {".?AV__non_rtti_object@std@@","Unknown exception",BadTypeid60,false},
    {".?AVlogic_error@std@@","logic_error",LegacyException,false},
    {".?AVruntime_error@std@@","runtime_error",LegacyException,false},
    {".?AVdomain_error@std@@","domain_error",LogicError60,false},
    {".?AVlength_error@std@@","length_error",LogicError60,false},
    {".?AVout_of_range@std@@","out_of_range",LogicError60,false},
    {".?AVoverflow_error@std@@","overflow_error",RuntimeError60,false},
    {".?AVrange_error@std@@","range_error",RuntimeError60,false},
    {".?AVunderflow_error@std@@","underflow_error",RuntimeError60,false},
    {".?AVfailure@ios_base@std@@","ios_base failure",RuntimeError60,false},
    {".?AVruntime_error@std@@","runtime error",LegacyException,false},
    {".?AVfailure@ios_base@std@@","ios_base failure",IoRuntime70,false},
    {".?AVruntime_error@std@@","runtime error",Exception,false},
    {".?AVfailure@ios_base@std@@","ios_base failure",IoRuntime90,false},
    {".?AVlogic_error@std@@","logic error",Exception,false},
    {".?AVinvalid_argument@std@@","invalid string argument",LogicError89,false},
    {".?AV_System_error@std@@","system error",RuntimeError,true},
    {".?AVsystem_error@std@@","system error",IoSystemBase12,true},
    {".?AVfailure@ios_base@std@@","ios_base failure",IoSystem12,true},
    {".?AVfuture_error@std@@","future error",LogicError,true},
    {".?AVbad_alloc@std@@","bad allocation",LegacyException,false},
    {".?AVrange_error@std@@","range error",RuntimeError,false},
    {".?AVlock_error@threads@stdext@@","lock error",RuntimeError,false},
    {".?AVthread_resource_error@threads@stdext@@","thread resource error",RuntimeError,false},
#define CONCRT_EXCEPTION(kind,scope,versions,parent,sig) {".?AV" scope "@@","Unknown exception",parent,concrt_exception::sig==concrt_exception::Hresult},
#include "concrt_exception_types.inc"
#undef CONCRT_EXCEPTION
}};
// future_error 與 system_error 相同帶 error_code（值＋分類指標）；what 依 MSVC _Future_error_map。
constexpr bool vc6_exception_object(unsigned kind){return kind>=BadAlloc60 && kind<=NonRtti60;}
constexpr bool category_error(unsigned kind){return kind==SystemError || kind==IosFailure || kind==FutureError || kind==FutureError11 || (kind>=IoSystemBase12 && kind<=IoFailure12);}
constexpr bool shared_error_string(unsigned kind){return kind>=LogicError60 && kind<=IoFailure60;}
constexpr bool has_error_string(unsigned kind){return kind>=LogicError60 && kind<=InvalidArgument89;}
constexpr unsigned exception_size(unsigned kind,unsigned p){
    if(has_error_string(kind))return shared_error_string(kind)?7*p:6*p+16;
    return (category_error(kind)?5U:exception_types[kind].error_code || kind==SchedulerResourceAllocationError?4U:3U)*p;
}
template<class Memory,class Function>
decltype(auto) with_error_string(Memory& mem,std::uint64_t object,unsigned kind,Function fn){
    const auto at=object+3*mem.word_bytes;
    using namespace msvcp_string_storage;
    if(shared_error_string(kind))return fn(String<true,Memory>{mem,at});
    return fn(String<false,Memory>{mem,at});
}
constexpr std::array<std::string_view,6> ios_failure_messages{
    "ios_base::badbit set","ios_base::failbit set","ios_base::eofbit set",
    "ios_base::badbit set: iostream stream error","ios_base::failbit set: iostream stream error",
    "ios_base::eofbit set: iostream stream error"};
constexpr unsigned ios_messages_start=0x100+TypeCount*0x80,ios_message_stride=64;
constexpr std::array<std::string_view,3> vector_messages{
    "concurrent_vector index out of range","concurrent_vector segment out of range",
    "concurrent_vector segment allocation failed"};
constexpr unsigned vector_messages_start=ios_messages_start+ios_failure_messages.size()*ios_message_stride;
constexpr unsigned metadata_start=(vector_messages_start+vector_messages.size()*ios_message_stride+4095)&~4095U,metadata_stride=0x300;
constexpr unsigned type_block(unsigned kind){return metadata_start+kind*metadata_stride;}
constexpr unsigned code_page=(type_block(TypeCount)+4095)&~4095U;
constexpr unsigned what_offset=64,copy_start=96,copy_stride=32;
constexpr unsigned bad_function_what_offset=copy_start+TypeCount*copy_stride;
constexpr unsigned string_what_offset=bad_function_what_offset+32,raise_copy_offset=string_what_offset+32;
constexpr unsigned vc6_what_offset=raise_copy_offset+32,concrt_ctor_start=vc6_what_offset+32,concrt_ctor_stride=48;
constexpr unsigned code_size=(concrt_ctor_start+std::size(concrt_exception::classes)*concrt_ctor_stride+4095U)&~4095U;
static_assert(TypeCount-BadTarget==std::size(concrt_exception::classes));
constexpr std::uint64_t type_vtable(std::uint64_t base,unsigned kind,unsigned p){return base+type_block(kind)+0xd0+p;}
std::optional<unsigned> exception_kind(std::uint64_t base,std::uint64_t table,unsigned p){
    const auto first=type_vtable(base,0,p);
    if(table<first || table>=first+TypeCount*metadata_stride || (table-first)%metadata_stride)return {};
    return static_cast<unsigned>((table-first)/metadata_stride);
}

// 公開 error_type 值與訊息語義；what 文字不依賴宿主 libc++ 的 enum 編碼。
constexpr std::array<std::string_view,15> regex_messages{
    "regex_error(error_collate): invalid collating element", "regex_error(error_ctype): invalid character class",
    "regex_error(error_escape): invalid escape", "regex_error(error_backref): invalid back reference",
    "regex_error(error_brack): mismatched square brackets", "regex_error(error_paren): mismatched parentheses",
    "regex_error(error_brace): mismatched braces", "regex_error(error_badbrace): invalid repeat range",
    "regex_error(error_range): invalid character range", "regex_error(error_space): insufficient compilation memory",
    "regex_error(error_badrepeat): repeat operator has no preceding expression", "regex_error(error_complexity): match complexity limit exceeded",
    "regex_error(error_stack): insufficient matching memory", "regex_error(error_parse)", "regex_error(error_syntax)"
};
// 共用映像開頭在 0x40 存放訊息，0x100 起為標準例外目錄。
constexpr unsigned atl_throw_info=0x80;
struct InvalidRtti {};
std::int32_t signed_word(std::uint64_t value){return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value));}
std::uint64_t offset(std::uint64_t base,std::int64_t delta){
    if(delta>=0){if(static_cast<std::uint64_t>(delta)>UINT64_MAX-base)throw InvalidRtti{};return base+static_cast<std::uint64_t>(delta);}
    const auto distance=static_cast<std::uint64_t>(-(delta+1))+1;if(distance>base)throw InvalidRtti{};return base-distance;
}
struct RttiReader {
    const GuestMemory& memory;bool small;std::uint64_t image{};
    unsigned unit()const{return small?4U:8U;}
    std::uint64_t word(std::uint64_t p)const{return memory.load(GuestAddress{p},32);}
    std::uint64_t pointer(std::uint64_t p)const{return memory.load(GuestAddress{p},small?32:64);}
    std::uint64_t reference(std::uint64_t p)const{return offset(small?0:image,static_cast<std::int64_t>(word(p)));}
    std::string name(std::uint64_t type)const{
        if(!type)throw InvalidRtti{};
        std::string value;const auto begin=offset(type,2*unit());
        for(std::uint64_t i=0;i<memory.limit();++i){const auto ch=memory.load(GuestAddress{offset(begin,static_cast<std::int64_t>(i))},8);if(!ch)return value;value.push_back(static_cast<char>(ch));}
        throw InvalidRtti{};
    }
    // 與 MSVC 執行階段的 TypeidsEqual 相同：同一個 TypeDescriptor，或裝飾名稱相同（跨映像的同名型別），遇到第一個不同字元即停，
    // 不先讀完整個名稱。Win64 的 TypeDescriptor 為 8 位元組對齊，名稱（+16）也是；對齊的 8 位元組讀取不會跨頁，相同且不含 NUL 才往下比。
    bool same_type(std::uint64_t left,std::uint64_t right)const{
        if(left==right)return true;
        if(!left || !right)throw InvalidRtti{};
        const auto a=offset(left,2*unit()),b=offset(right,2*unit());std::uint64_t i=0;
        if(!small && !(a&7) && !(b&7))
            for(;i<memory.limit();i+=8){
                const auto x=memory.load(GuestAddress{offset(a,static_cast<std::int64_t>(i))},64),y=memory.load(GuestAddress{offset(b,static_cast<std::int64_t>(i))},64);
                if(x!=y)break;
                if((x-UINT64_C(0x0101010101010101))&~x&UINT64_C(0x8080808080808080))return true;
            }
        for(;i<memory.limit();++i){
            const auto x=memory.load(GuestAddress{offset(a,static_cast<std::int64_t>(i))},8),y=memory.load(GuestAddress{offset(b,static_cast<std::int64_t>(i))},8);
            if(x!=y)return false;
            if(!x)return true;
        }
        throw InvalidRtti{};
    }
    std::uint64_t adjust(std::uint64_t object,std::uint64_t pmd)const{
        const auto member=signed_word(word(pmd)),vbptr=signed_word(word(pmd+4)),vbase=signed_word(word(pmd+8));
        if(vbptr>=0){const auto cell=offset(object,vbptr);object=offset(cell,signed_word(word(offset(pointer(cell),vbase))));}
        else if(vbptr!=-1)throw InvalidRtti{};
        return offset(object,member);
    }
};
struct RttiNode {
    std::uint64_t descriptor{},type{},object{};std::size_t parent{},end{};std::uint32_t flags{};
};
// 型別名稱不預先讀取（比對時才以 same_type 逐段比較）；節點表與祖先堆疊重用執行緒區域緩衝，worker 每次轉型不配置記憶體。
// 只供 dynamic_cast_pointer 使用（不重入），回傳的參考在同一執行緒下一次呼叫前有效。
const std::vector<RttiNode>& hierarchy(const RttiReader& reader,std::uint64_t table,std::uint64_t object){
    reader.memory.check(GuestAddress{table},16,Access::Read);
    const auto count=reader.word(table+8),array=reader.reference(table+12);
    if(!count || count>reader.memory.limit()/sizeof(RttiNode))throw InvalidRtti{};
    reader.memory.check(GuestAddress{array},static_cast<std::size_t>(count)*4,Access::Read);
    static thread_local std::vector<RttiNode> result;static thread_local std::vector<std::size_t> ancestors;
    result.clear();ancestors.clear();result.reserve(static_cast<std::size_t>(count));
    for(std::size_t i=0;i<count;++i){
        const auto descriptor=reader.reference(array+i*4);reader.memory.check(GuestAddress{descriptor},24,Access::Read);
        const auto bases=reader.word(descriptor+4);if(bases>=count-i)throw InvalidRtti{};
        while(!ancestors.empty() && result[ancestors.back()].end<=i)ancestors.pop_back();
        const auto end=i+1+static_cast<std::size_t>(bases);
        if((i==0 && end!=count) || (i && (ancestors.empty() || end>result[ancestors.back()].end)))throw InvalidRtti{};
        const auto type=reader.reference(descriptor);if(!type)throw InvalidRtti{};
        result.push_back({descriptor,type,reader.adjust(object,descriptor+8),ancestors.empty()?i:ancestors.back(),end,static_cast<std::uint32_t>(reader.word(descriptor+20))});
        ancestors.push_back(i);
    }
    return result;
}
bool public_base(const RttiReader& reader,const std::vector<RttiNode>& tree,std::size_t derived,std::size_t base){
    if(base<derived || base>=tree[derived].end)return false;
    if(base==derived)return true;
    if(tree[derived].flags&64U){
        // 新 ABI 附有目標類別自己的 hierarchy，避免完整物件的 private 路徑
        // 錯誤地遮蔽目標類別內部仍屬 public 的 base。
        const auto own=reader.reference(tree[derived].descriptor+24);
        const auto count=reader.word(own+8),array=reader.reference(own+12);const auto index=base-derived;
        if(index>=count)throw InvalidRtti{};
        const auto descriptor=reader.reference(array+index*4);
        return (reader.word(descriptor+20)&(1U|4U|8U))==0;
    }
    // 舊 metadata 仍保留每一條直接繼承邊的 access bit。
    for(auto i=base;i!=derived;i=tree[i].parent)if(tree[i].flags&4U)return false;
    return true;
}
// 小型清單：節點數通常個位數，前 16 項放在堆疊、線性搜尋去重，超過才配置。
template<class T> struct RttiSmallList {
    std::array<T,16> head{};std::vector<T> tail;std::size_t size=0;
    T operator[](std::size_t i)const{return i<head.size()?head[i]:tail[i-head.size()];}
    void push(T value){if(size<head.size())head[size]=value;else tail.push_back(value);++size;}
    void insert(T value){for(std::size_t i=0;i<size;++i)if((*this)[i]==value)return;push(value);}
};
std::uint64_t dynamic_cast_pointer(const RttiReader& reader,std::uint64_t hierarchy_address,std::uint64_t complete,std::uint64_t source,std::uint64_t source_type,std::uint64_t target_type){
    const auto& tree=hierarchy(reader,hierarchy_address,complete);
    RttiSmallList<std::size_t> sources,targets;
    for(std::size_t i=0;i<tree.size();++i){
        if(tree[i].object==source && reader.same_type(tree[i].type,source_type))sources.push(i);
        if(reader.same_type(tree[i].type,target_type))targets.push(i);
    }
    RttiSmallList<std::uint64_t> down;
    for(std::size_t t=0;t<targets.size;++t)for(std::size_t f=0;f<sources.size;++f)if(public_base(reader,tree,targets[t],sources[f]))down.insert(tree[targets[t]].object);
    if(down.size==1)return down[0];
    if(down.size>1)return 0;
    bool visible=false;
    for(std::size_t f=0;f<sources.size;++f)if((tree[sources[f]].flags&(1U|8U))==0)visible=true;
    if(!visible)return 0;
    RttiSmallList<std::uint64_t> all,accessible;
    for(std::size_t t=0;t<targets.size;++t){const auto& node=tree[targets[t]];all.insert(node.object);if((node.flags&(1U|8U))==0)accessible.insert(node.object);}
    // 同一個 virtual base 可以出現在多條路徑；依實際 subobject 位址消除重複。
    return all.size==1 && accessible.size==1?accessible[0]:0;
}
}

std::uint64_t concrt_exception::constructor(std::uint64_t image_base,const Class& type){
    if(!image_base)return 0;
    const auto index=static_cast<unsigned>(&type-classes);
    return image_base+code_page+concrt_ctor_start+index*concrt_ctor_stride;
}
bool concrt_exception::constructor_address(std::uint64_t image_base,std::uint64_t address){
    if(!image_base)return false;
    const auto offset=address-constructor(image_base,classes[0]);
    return offset<std::size(classes)*concrt_ctor_stride && !(offset%concrt_ctor_stride);
}
void WindowsServices::initialize_msvc_exception_types(GuestMemory& memory){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        auto& data=runtime_.cxx_exceptions;
        if(!data.image.base){
            data.image.private_code=true;
            // 每個程序共用型別目錄、繼承圖、throw metadata 與唯讀 helper 程式頁。
            // RTTI 與 STL 拋出入口沿用同一個執行緒例外物件及 unwind 生命週期。
            // 每個型別 metadata 佔 0x300；型別增加時程式頁跟著後移，避免與 metadata 重疊。
            constexpr unsigned image_size=code_page+code_size;
            static_assert(0x100+exception_types.size()*0x80<=metadata_start);
            const auto base=runtime_allocate(memory,{},image_size,4096);
            memory.write(GuestAddress{base},std::array<std::uint8_t,image_size>{});
            const auto put=[&](std::uint64_t at,std::uint64_t value,unsigned width=32){memory.store(GuestAddress{base+at},static_cast<std::uint8_t>(width),value);};
            const auto relative=[&](std::uint64_t at,std::uint64_t target){put(at,x86_?base+target:target);};
            const auto text=[&](std::uint64_t at,std::string_view value){std::vector<std::uint8_t> bytes(value.begin(),value.end());bytes.push_back(0);memory.write(GuestAddress{base+at},bytes);};
            const auto immediate=[&](std::vector<std::uint8_t>& code,std::uint64_t value){for(unsigned b=0;b<unit;++b)code.push_back(static_cast<std::uint8_t>(value>>(8*b)));};
            text(0x40,"invalid random_device value");
            for(unsigned i=0;i<ios_failure_messages.size();++i)text(ios_messages_start+i*ios_message_stride,ios_failure_messages[i]);
            for(unsigned i=0;i<vector_messages.size();++i)text(vector_messages_start+i*ios_message_stride,vector_messages[i]);
            // CAtlException 唯一成員是 HRESULT；可按值複製，沒有基類或解構函式。
            constexpr unsigned atl_types=atl_throw_info+16,atl_type=atl_types+8,atl_descriptor=atl_type+32;
            constexpr char atl_name[]=".?AVCAtlException@ATL@@";
            static_assert(atl_descriptor+16+sizeof(atl_name)<=0x100);
            relative(atl_throw_info+12,atl_types);put(atl_types,1);relative(atl_types+4,atl_type);
            relative(atl_type+4,atl_descriptor);put(atl_type+12,UINT32_MAX);put(atl_type+20,4);
            text(atl_descriptor+2*unit,atl_name);
            for(unsigned i=0;i<exception_types.size();++i)text(0x100+i*0x80+2*unit,exception_types[i].name);
            const auto trampoline=[&](unsigned offset,std::string_view name){
                std::vector<std::uint8_t> code;if(!x86_)code.push_back(0x48);code.push_back(0xb8);
                immediate(code,resolve("x64arm.msvc",name).value);
                code.insert(code.end(),{0xff,0xe0});
                memory.write(GuestAddress{base+code_page+offset},code);
            };
            trampoline(0,"ExceptionDestroy");
            trampoline(32,"ExceptionDelete");
            static const bool what_lowering=[]{
                const auto* value=std::getenv("X64ARM_GUEST_CRT_EXCEPTION_WHAT");
                return !value || std::string_view(value)!="0";
            }();
            trampoline(string_what_offset,"ExceptionWhat");
            trampoline(raise_copy_offset,"ExceptionRaiseCopy");
            if(what_lowering && trace_services_.empty()){
                const auto emit_what=[&](unsigned offset,unsigned field,std::uint64_t fallback){
                    auto code=x86_?std::vector<std::uint8_t>{0x8b,0x41}:
                        std::vector<std::uint8_t>{0x48,0x8b,0x41};
                    code.push_back(static_cast<std::uint8_t>(field));
                    if(x86_)code.insert(code.end(),{0x85,0xc0,0x75,0x05,0xb8});
                    else code.insert(code.end(),{0x48,0x85,0xc0,0x75,0x0a,0x48,0xb8});
                    immediate(code,fallback);
                    code.push_back(0xc3);
                    const auto address=base+code_page+offset;
                    memory.write(GuestAddress{address},code);
                    return address;
                };
                data.image.entry=emit_what(what_offset,unit,base+type_block(Exception)+0x100);
                data.vc6_string_what=emit_what(vc6_what_offset,4*unit,base+0x3f);
                std::vector<std::uint8_t> code;
                if(!x86_)code.push_back(0x48);code.push_back(0xb8);
                immediate(code,base+metadata_start+BadFunction*metadata_stride+0x100);
                code.push_back(0xc3);
                memory.write(GuestAddress{base+code_page+bad_function_what_offset},code);
            }else trampoline(what_offset,"ExceptionWhat");
            std::array<std::uint64_t,TypeCount> raise_entries{};
            for(const auto& entry:detail::msvc_exception_exports)
                if(entry.operation==detail::MsvcExceptionOperation::Raise && entry.supports(x86_))
                    raise_entries[static_cast<unsigned>(entry.type)]=resolve(entry.library,entry.name).value;
            for(unsigned i=0;i<exception_types.size();++i){
                const auto block=metadata_start+i*metadata_stride,table=block+0x20,locator=block+0xb0,vtable=block+0xd0;
                std::vector<unsigned> chain;for(auto type=i;type!=no_parent;type=exception_types[type].parent)chain.push_back(type);
                const auto count=static_cast<unsigned>(chain.size());relative(block+4,code_page);relative(block+12,table);put(table,count);
                if(count>5)throw std::logic_error("例外型別基底數超出 RTTI 保留區");
                for(unsigned j=0;j<count;++j){
                    const auto type=chain[j],item=block+0x240+j*28;
                    relative(table+4+j*4,item);relative(item+4,0x100+type*0x80);put(item+12,UINT32_MAX);
                    put(item+20,exception_size(type,unit));relative(item+24,code_page+copy_start+type*copy_stride);
                }
                const auto hierarchy=block+0x180,base_array=block+0x190;
                put(hierarchy+8,count);relative(hierarchy+12,base_array);
                for(unsigned j=0;j<count;++j){
                    const auto type=chain[j],item=block+0x1b0+j*28;
                    relative(base_array+j*4,item);relative(item,0x100+type*0x80);put(item+4,count-j-1);put(item+12,UINT32_MAX);put(item+20,64);
                    relative(item+24,metadata_start+type*metadata_stride+0x180);
                }
                put(locator,x86_?0:1);relative(locator+12,0x100+i*0x80);relative(locator+16,hierarchy);if(!x86_)relative(locator+20,locator);
                const auto what=has_error_string(i)?string_what_offset:data.image.entry && i==BadFunction?bad_function_what_offset:what_offset;
                put(vtable,base+locator,bits);put(vtable+unit,base+code_page+32,bits);auto what_entry=base+code_page+what;
                const bool small_string_what=has_error_string(i) && !shared_error_string(i) && data.image.entry;
                if(i==FutureError || i==FutureError11 || small_string_what){
                    const auto image=msvcp_numeric_lifetime::money_image_address(x86_);
                    const auto name=small_string_what?"legacy_string_what":i==FutureError?"future_what":"future_what11";
                    what_entry=image+runtime_.builtin_images.at(image).export_names.at(name);
                }
                put(vtable+2*unit,what_entry,bits);
                if(shared_error_string(i) && data.vc6_string_what)put(vtable+2*unit,data.vc6_string_what,bits);
                if(vc6_exception_object(i) || (shared_error_string(i) && i!=IoFailure60)){
                    // 未覆寫 _Doraise 的衍生類別繼承基底入口，由該入口的靜態型別決定拋出物件。
                    if(!raise_entries[i])raise_entries[i]=raise_entries[exception_types[i].parent];
                    put(vtable+3*unit,raise_entries[i],bits);
                }else if(shared_error_string(i))put(vtable+3*unit,base+code_page+raise_copy_offset,bits);
                text(block+0x100,exception_types[i].message);
                const auto own_table=type_vtable(base,i,unit);
                if(i<data.vtable.size()){
                    data.throw_info[i]=base+block;data.vtable[i]=own_table;data.message[i]=base+block+0x100;
                }
                // 每個 copy ctor 只設定目標型別 vptr，再進入共用資料複製。
                // catch(exception value) 必須切片成 exception，不能沿用來源 derived vptr。
                std::vector<std::uint8_t> code;
                if(x86_){code.insert(code.end(),{0xc7,0x01});immediate(code,own_table);}
                else {code.insert(code.end(),{0x48,0xb8});immediate(code,own_table);code.insert(code.end(),{0x48,0x89,0x01});}
                if(!x86_)code.push_back(0x48);code.push_back(0xb8);immediate(code,resolve("x64arm.msvc","ExceptionCopy").value);code.insert(code.end(),{0xff,0xe0});
                memory.write(GuestAddress{base+code_page+copy_start+i*copy_stride},code);
                if(i>=BadTarget){
                    // 無字串的建構子只設 vptr、清空訊息及擁有權，HRESULT 從正常 thiscall／Win64 參數取得。
                    const auto& type=concrt_exception::classes[i-BadTarget];code.clear();
                    if(x86_){
                        code.insert(code.end(),{0xc7,0x01});immediate(code,own_table);
                        code.insert(code.end(),{0x31,0xc0,0x89,0x41,0x04,0x89,0x41,0x08,0x89,0xc8});
                        if(type.signature==concrt_exception::Hresult)code.insert(code.end(),{0x8b,0x54,0x24,0x04,0x89,0x51,0x0c,0xc2,0x04,0x00});
                        else code.push_back(0xc3);
                    }else{
                        code.insert(code.end(),{0x48,0xb8});immediate(code,own_table);
                        code.insert(code.end(),{0x48,0x89,0x01,0x31,0xc0,0x48,0x89,0x41,0x08,0x48,0x89,0x41,0x10});
                        if(type.signature==concrt_exception::Hresult)code.insert(code.end(),{0x89,0x51,0x18});
                        code.insert(code.end(),{0x48,0x89,0xc8,0xc3});
                    }
                    if(code.size()>concrt_ctor_stride)throw std::logic_error("Concurrency 建構入口超出保留區");
                    memory.write(GuestAddress{concrt_exception::constructor(base,type)},code);
                }
            }
            memory.protect(GuestAddress{base+code_page},code_size,read_execute);
            data.image.base=base;data.image.size=image_size;
        }
}
std::uint64_t WindowsServices::begin_msvc_value_exception(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,std::uint64_t throw_info){
    WindowsCall(state,memory,service).return_to(state,0);
    const std::array<std::uint64_t,4> parameters{0x19930520U,0,throw_info,runtime_.cxx_exceptions.image.base};
    begin_exception(state,memory,0xe06d7363U,1,std::span(parameters).first(x86_?3U:4U));
    const auto record=exceptions_.stack.back().record, object=record+0x1800;
    memory.store(GuestAddress{record+(x86_?24U:40U)},x86_?32:64,object);
    return object;
}
void WindowsServices::throw_atl_exception(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,std::uint32_t hresult){
    initialize_msvc_exception_types(memory);
    const auto object=begin_msvc_value_exception(state,memory,service,runtime_.cxx_exceptions.image.base+atl_throw_info);
    memory.store(GuestAddress{object},32,hresult);
}
void WindowsServices::throw_concrt_exception(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,
                                            concrt_exception::Kind type,std::uint32_t error){
    const auto kind=BadTarget+static_cast<unsigned>(type);
    if(kind>=TypeCount)throw HostCallFault("ConcRT 例外型別無效");
    initialize_msvc_exception_types(memory);
    const auto base=runtime_.cxx_exceptions.image.base;
    const unsigned unit=x86_?4U:8U;
    const auto object=begin_msvc_value_exception(state,memory,service,base+type_block(kind));
    memory.fill(GuestAddress{object},0,exception_size(kind,unit));
    memory.store(GuestAddress{object},static_cast<std::uint8_t>(unit*8),type_vtable(base,kind,unit));
    if(exception_types[kind].error_code)memory.store(GuestAddress{object+3*unit},32,error);
}
void WindowsServices::throw_concrt_vector_exception(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,unsigned reason){
    initialize_msvc_exception_types(memory);
    const unsigned unit=x86_?4U:8U;
    const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto base=runtime_.cxx_exceptions.image.base;
    const auto kind=reason==2?RangeError:OutOfRange;
    const auto object=begin_msvc_value_exception(state,memory,service,base+type_block(kind));
    memory.store(GuestAddress{object},bits,type_vtable(base,kind,unit));
    memory.store(GuestAddress{object+unit},bits,base+vector_messages_start+reason*ios_message_stride);
    memory.store(GuestAddress{object+2*unit},bits,0);
}
void WindowsServices::throw_msvc_exception(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,MsvcExceptionKind type,std::uint64_t custom_message,std::uint32_t error_code,std::uint64_t category,bool random_error){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const auto public_kind=static_cast<unsigned>(type);
    auto kind=public_kind;
    if(kind==FutureError && service.family=="msvcp110.dll")kind=FutureError11;
    if(kind==SystemError && service.family=="msvcp120.dll")kind=IoSystem12;
    if(kind==BadAlloc && (service.family=="msvcp70.dll" || service.family=="msvcp71.dll"))kind=BadAlloc70;
    if(public_kind>=static_cast<unsigned>(MsvcExceptionKind::Count))throw HostCallFault("MSVC 例外型別無效");
        initialize_msvc_exception_types(memory);auto& data=runtime_.cxx_exceptions;
        auto message=random_error?data.image.base+0x40:kind==BadFunction?0:type==MsvcExceptionKind::FutureError?data.image.base+0x3f:data.message[public_kind];bool owned=false;
        // VC7／7.1 的預設例外擁有訊息，拋出時依該版 copy ctor 複製。
        if(kind==BadAlloc70 && !custom_message){message=crt_duplicate_string(memory,message);owned=message!=0;}
        if(custom_message){message=crt_duplicate_string(memory,custom_message);owned=message!=0;}
        if(kind==RegexError){
            const auto value=error_code<regex_messages.size()?regex_messages[error_code]:std::string_view("regex_error");
            message=allocate_heap(memory,value.size()+1);owned=message!=0;
            if(message){std::vector<std::uint8_t> bytes(value.begin(),value.end());bytes.push_back(0);memory.write(GuestAddress{message},bytes);}
        }
        const auto object=begin_msvc_value_exception(state,memory,service,data.image.base+type_block(kind));
        memory.store(GuestAddress{object},bits,type_vtable(data.image.base,kind,unit));memory.store(GuestAddress{object+unit},bits,message);memory.store(GuestAddress{object+2*unit},bits,owned?1:0);
        if(exception_types[kind].error_code)memory.store(GuestAddress{object+3*unit},32,error_code);
        if(category_error(kind))memory.store(GuestAddress{object+4*unit},bits,category);
}

void WindowsServices::copy_msvc_exception_value(GuestState& state,GuestMemory& memory,unsigned kind,std::uint64_t source,std::uint64_t dest){
    const unsigned p=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(8*p);
    memory.check(GuestAddress{source},exception_size(kind,p),Access::Read);
    memory.check(GuestAddress{dest},exception_size(kind,p),Access::Write);
    memory.store(GuestAddress{dest},bits,type_vtable(runtime_.cxx_exceptions.image.base,kind,p));
    memory.store(GuestAddress{dest+2*p},32,0);
    crt_exception_data(state,memory,source+p,dest+p,false);
    if(has_error_string(kind)){
        MsvcpStringMemory mem{*this,memory,state,p,1,x86_?UINT32_MAX:UINT64_MAX};
        with_error_string(mem,dest,kind,[&](auto str){
            str.initialize();
            str.assign_slice(source+3*p,0,mem.largest);
        });
    }
    if(exception_types[kind].error_code || kind==SchedulerResourceAllocationError)
        memory.store(GuestAddress{dest+3*p},32,memory.load(GuestAddress{source+3*p},32));
    if(category_error(kind))memory.store(GuestAddress{dest+4*p},bits,memory.load(GuestAddress{source+4*p},bits));
}

void WindowsServices::throw_msvc_ios_value(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,
                                          unsigned kind,std::uint64_t message,std::uint64_t category,std::uint64_t source){
    const unsigned p=x86_?4U:8U;
    const auto base=runtime_.cxx_exceptions.image.base;
    const auto object=allocate_heap(memory,exception_size(kind,p));
    if(!object){throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);return;}
    MsvcpStringMemory mem{*this,memory,state,p,1,x86_?UINT32_MAX:UINT64_MAX};
    memory.fill(GuestAddress{object},0,exception_size(kind,p));
    try{
        if(source)copy_msvc_exception_value(state,memory,kind,source,object);
        else{
            mem.put_word(object,type_vtable(base,kind,p));
            // VC6 的 exception 基底以空字串建構。VC7～9 的訊息只由 runtime_error 內嵌的字串持有。
            if(!has_error_string(kind) || shared_error_string(kind)){
                const auto text=crt_duplicate_string(memory,shared_error_string(kind)?base+0x3f:message);
                if(!text)throw MsvcExceptionKind::BadAlloc;
                mem.put_word(object+p,text);mem.put_word(object+2*p,1);
            }
            if(has_error_string(kind))with_error_string(mem,object,kind,[&](auto str){str.initialize();str.assign_text(message);});
            if(category_error(kind)){memory.store(GuestAddress{object+3*p},32,1);mem.put_word(object+4*p,category);}
        }
    }catch(MsvcExceptionKind error){
        if(has_error_string(kind))with_error_string(mem,object,kind,[](auto str){str.tidy(true);});
        crt_exception_data(state,memory,object+p,object+p,true);
        (void)free_heap(memory,object,state);
        throw_msvc_exception(state,memory,service,error);return;
    }
    WindowsCall(state,memory,service).return_to(state,0);
    const std::array<std::uint64_t,4> args{0x19930520U,object,base+type_block(kind),base};
    begin_exception(state,memory,0xe06d7363U,1,std::span(args).first(x86_?3U:4U));
    exceptions_.stack.back().msvc_owned_object=object;
}

std::optional<std::uint32_t> WindowsServices::change_msvc_ios_exception(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,
                                                                     unsigned version,unsigned selected,bool rethrow,std::uint64_t category){
    if(rethrow){
        // 無目前例外時由串流所屬的 CRT 執行 terminate。常駐入口亦傳入原始串流版本。
        const std::string owner=version==60?"msvcrt.dll":version>=140?"ucrtbase.dll":"msvcr"+std::to_string(version)+".dll";
        auto caller=service;
        caller.family=owner;
        return rethrow_msvc_exception(state,memory,caller);
    }
    const auto lock=runtime_.heap_locks.find(process_heap);
    if(lock!=runtime_.heap_locks.end() && lock->second.owner && lock->second.owner!=threads_.current){
        // 串流狀態已提交。只在配置例外時等候 HeapUnlock，醒來後不重做公開成員。
        start_callbacks(state,memory,{{resolve("x64arm.msvc","RaiseIosFailure").value,{version,selected,0}}},Continuation::Return,0);
        return {};
    }
    initialize_msvc_exception_types(memory);
    const unsigned kind=version==60?IoFailure60:version<=71?IoFailure70:version<100?IoFailure90:version<120?IosFailure:IoFailure12;
    const unsigned index=(version>=120?3U:0U)+((selected&4U)?0U:(selected&2U)?1U:2U);
    const auto message=runtime_.cxx_exceptions.image.base+ios_messages_start+index*ios_message_stride;
    throw_msvc_ios_value(state,memory,service,kind,message,category,0);
    return {};
}

// __RTDynamicCast 的純計算版（Win64、RTTI revision 1）：與 invoke_rtti 相同的讀取與判定，只讀客體記憶體、不拋客體例外。
// 回傳 nullopt 表示無法在此判定（無效 RTTI、記憶體故障、舊版定位表），由完整路徑重做並依原契約拋出 __non_rtti_object。
// 空物件回傳 0；轉型失敗也回傳 0，是否拋 bad_cast 由呼叫端依 isReference 決定。供常駐 worker 使用。
std::optional<std::uint64_t> rtti_dynamic_cast_x64(const GuestMemory& memory,std::uint64_t object,std::uint64_t vf_delta,std::uint64_t source_type,std::uint64_t target_type) noexcept {
    if(!object)return 0;
    try{
        RttiReader reader{memory,false};const auto vtable=reader.pointer(object),locator=reader.pointer(offset(vtable,-8));
        if(!locator)return std::nullopt;
        memory.check(GuestAddress{locator},24,Access::Read);
        if(reader.word(locator)!=1)return std::nullopt;
        reader.image=offset(locator,-static_cast<std::int64_t>(reader.word(locator+20)));
        auto complete=offset(object,-static_cast<std::int64_t>(reader.word(locator+4)));
        if(const auto displacement=reader.word(locator+8))
            complete=offset(complete,-static_cast<std::int64_t>(signed_word(reader.word(offset(object,-static_cast<std::int64_t>(displacement))))));
        return dynamic_cast_pointer(reader,reader.reference(locator+16),complete,offset(object,-static_cast<std::int64_t>(signed_word(vf_delta))),source_type,target_type);
    }catch(...){return std::nullopt;}
}
// Win32 版（RTTI revision 0，定位表內是絕對位址）：判定與 invoke_rtti 相同，契約同 rtti_dynamic_cast_x64。
std::optional<std::uint64_t> rtti_dynamic_cast_x86(const GuestMemory& memory,std::uint64_t object,std::uint64_t vf_delta,std::uint64_t source_type,std::uint64_t target_type) noexcept {
    if(!object)return 0;
    try{
        RttiReader reader{memory,true};const auto vtable=reader.pointer(object),locator=reader.pointer(offset(vtable,-4));
        if(!locator)return std::nullopt;
        memory.check(GuestAddress{locator},20,Access::Read);
        if(reader.word(locator)!=0)return std::nullopt;
        auto complete=offset(object,-static_cast<std::int64_t>(reader.word(locator+4)));
        if(const auto displacement=reader.word(locator+8))
            complete=offset(complete,-static_cast<std::int64_t>(signed_word(reader.word(offset(object,-static_cast<std::int64_t>(displacement))))));
        return dynamic_cast_pointer(reader,reader.reference(locator+16),complete,offset(object,-static_cast<std::int64_t>(signed_word(vf_delta))),source_type,target_type);
    }catch(...){return std::nullopt;}
}
// __RTCastToVoid 的純計算版：依定位表的偏移與建構位移回傳完整物件位址，空物件回傳 0。判定與 invoke_rtti 相同；
// 無效 RTTI 或記憶體故障回傳 nullopt，由完整路徑重做並拋 __non_rtti_object。供常駐 worker 使用。
std::optional<std::uint64_t> rtti_cast_to_void(const GuestMemory& memory,std::uint64_t object,bool x86) noexcept {
    if(!object)return 0;
    try{
        const unsigned unit=x86?4U:8U;
        RttiReader reader{memory,x86};const auto vtable=reader.pointer(object),locator=reader.pointer(offset(vtable,-static_cast<std::int64_t>(unit)));
        if(!locator)return std::nullopt;
        memory.check(GuestAddress{locator},x86?20U:24U,Access::Read);
        if(reader.word(locator)>(x86?0U:1U))return std::nullopt;
        auto complete=offset(object,-static_cast<std::int64_t>(reader.word(locator+4)));
        if(const auto displacement=reader.word(locator+8))
            complete=offset(complete,-static_cast<std::int64_t>(signed_word(reader.word(offset(object,-static_cast<std::int64_t>(displacement))))));
        return complete;
    }catch(...){return std::nullopt;}
}
std::optional<std::uint32_t> WindowsServices::invoke_rtti(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const auto symbol=service.symbol;
    const auto base=runtime_.cxx_exceptions.image.base;
    const auto destroy=[&](std::uint64_t address){
        const auto kind=exception_kind(base,memory.load(GuestAddress{address},bits),unit);
        if(kind && has_error_string(*kind)){
            MsvcpStringMemory mem{*this,memory,state,unit,1,x86_?UINT32_MAX:UINT64_MAX};
            with_error_string(mem,address,*kind,[](auto str){str.tidy(true);});
        }
        crt_exception_data(state,memory,address+unit,address+unit,true);
    };
    const auto delete_objects=[&](std::uint64_t object,std::uint32_t flags,bool vector,unsigned stride){
        if(vector && (flags&2U)){
            if(object<unit)throw MemoryFault(GuestAddress{object},Access::Read,unit,"C++ 陣列解構計數位址無效");
            const auto allocation=object-unit;
            const auto count=memory.load(GuestAddress{allocation},bits);
            if(count>SIZE_MAX/stride || count>(UINT64_MAX-object)/stride)
                throw MemoryFault(GuestAddress{object},Access::Write,0,"C++ 陣列解構長度溢位");
            memory.check(GuestAddress{object},static_cast<std::size_t>(count*stride),Access::Write);
            for(auto remaining=count;remaining;--remaining)destroy(object+(remaining-1)*stride);
            (void)free_heap(memory,allocation,state);
        }else{
            destroy(object);
            if(flags&1U)(void)free_heap(memory,object,state);
        }
    };
    if(const auto* entry=detail::find_msvc_exception_export(service.family,symbol,x86_)){
        using Op=detail::MsvcExceptionOperation;
        const auto operation=entry->operation;
        const bool in_ecx=x86_ && entry->thiscall;
        const WindowsCall member(state,memory,entry->parameters-(in_ecx?1U:0U),entry->thiscall);
        const auto object=in_ecx?state.reg(Gpr::Rcx)&UINT32_MAX:member(0);
        const auto argument=[&]{return member(in_ecx?0U:1U);};
        const auto finish=[&](std::uint64_t result){member.return_to(state,result);return std::optional<std::uint32_t>{};};
        initialize_msvc_exception_types(memory);
        const auto& data=runtime_.cxx_exceptions;
        const auto kind=static_cast<unsigned>(entry->type);
        const auto set_type=[&]{memory.store(GuestAddress{object},bits,data.vtable[kind]);};
        switch(operation){
        case Op::StringWhat:{
            const auto text=memory.load(GuestAddress{object+4*unit},bits);
            return finish(text?text:data.image.base+0x3f);
        }
        case Op::StringMessage:
        case Op::Copy:
        case Op::Assign:{
            const auto source=argument();
            if(object==source)return finish(object);
            if(shared_error_string(kind)){
                memory.check(GuestAddress{object},exception_size(kind,unit),Access::Write);
                MsvcpStringMemory mem{*this,memory,state,unit,1,x86_?UINT32_MAX:UINT64_MAX};
                const bool assign=operation==Op::Assign;
                if(assign)crt_exception_data(state,memory,object+unit,object+unit,true);
                else set_type();
                memory.store(GuestAddress{object+2*unit},bits,0);
                if(operation==Op::StringMessage){
                    const auto text=crt_duplicate_string(memory,data.image.base+0x3f);
                    if(!text){
                        throw_msvc_exception(state,memory,service,MsvcExceptionKind::BadAlloc);
                        return {};
                    }
                    memory.store(GuestAddress{object+unit},bits,text);
                    memory.store(GuestAddress{object+2*unit},bits,1U);
                }else crt_exception_data(state,memory,source+unit,object+unit,false);
                try{
                    with_error_string(mem,object,kind,[&](auto str){
                        if(assign)str.tidy(true);else str.initialize();
                        str.assign_slice(source+(operation==Op::StringMessage?0:3*unit),0,mem.largest);
                    });
                }catch(MsvcExceptionKind error){
                    if(!assign)crt_exception_data(state,memory,object+unit,object+unit,true);
                    throw_msvc_exception(state,memory,service,error);
                    return {};
                }
                return finish(object);
            }
            memory.check(GuestAddress{object},3U*unit,Access::Write);
            if(operation==Op::Assign)destroy(object);
            if(vc6_exception_object(kind))memory.store(GuestAddress{object+2*unit},32,0);
            crt_exception_data(state,memory,source+unit,object+unit,false);
            if(operation==Op::Copy || !vc6_exception_object(kind))set_type();
            return finish(object);
        }
        case Op::What: {
            const auto source=memory.load(GuestAddress{object+unit},bits);
            return finish(source?source:data.message[Exception]);
        }
        case Op::Raise:{
            if(shared_error_string(kind)){
                throw_msvc_ios_value(state,memory,service,kind,0,0,object);
                return {};
            }
            const auto dest=begin_msvc_value_exception(state,memory,service,data.throw_info[kind]);
            copy_msvc_exception_value(state,memory,kind,object,dest);
            return {};
        }
        case Op::Destroy:
            destroy(object);
            if(vc6_exception_object(kind) || shared_error_string(kind))memory.store(GuestAddress{object},bits,data.vtable[LegacyException]);
            return finish(0);
        case Op::ScalarDelete:
        case Op::VectorDelete:
            delete_objects(object,static_cast<std::uint32_t>(argument()),operation==Op::VectorDelete,3U*unit);
            return finish(object);
        case Op::Default:
        case Op::DefaultClosure:
        case Op::Message:
        case Op::BorrowMessage:
        case Op::IndirectMessage:{
            memory.check(GuestAddress{object},3U*unit,Access::Write);
            std::uint64_t text{};
            bool owned=false;
            if(operation==Op::Default && kind==BadAlloc60)text=data.message[kind];
            else if(operation==Op::DefaultClosure && vc6_exception_object(kind)){
                text=crt_duplicate_string(memory,data.message[kind]);
                owned=text!=0;
            }else if(operation==Op::DefaultClosure){
                const std::string_view value=kind==LegacyBadCast || kind==BadCast?"bad cast":"bad typeid";
                text=allocate_heap(memory,value.size()+1);
                if(!text)throw std::bad_alloc{};
                memory.write(GuestAddress{text},std::span(reinterpret_cast<const std::uint8_t*>(value.data()),value.size()));
                memory.store(GuestAddress{text+value.size()},8,0);
                owned=true;
            }else if(operation!=Op::Default){
                const auto source=operation==Op::Message?argument():memory.load(GuestAddress{argument()},bits);
                if(source && operation!=Op::BorrowMessage){text=crt_duplicate_string(memory,source);owned=true;}
                else text=source;
            }
            memory.store(GuestAddress{object+unit},bits,text);
            memory.store(GuestAddress{object+2*unit},bits,owned);
            set_type();
            return finish(operation==Op::DefaultClosure?0:object);
        }
        case Op::Vtable:throw HostCallFault("MSVC 例外 vftable 屬資料匯出");
        }
    }
    if(service.family=="x64arm.msvc" && (symbol=="ExceptionDelete" || symbol=="ExceptionDestroy" || symbol=="ExceptionCopy" || symbol=="ExceptionWhat" || symbol=="ExceptionRaiseCopy")){
        const bool deleting=symbol=="ExceptionDelete",what=symbol=="ExceptionWhat",copy=symbol=="ExceptionCopy";
        const WindowsCall method(state,memory,x86_?(deleting || copy?1U:0U):(deleting || copy?2U:1U));
        const auto object=x86_?static_cast<std::uint32_t>(state.reg(Gpr::Rcx)):method(0);
        const auto kind=exception_kind(base,memory.load(GuestAddress{object},bits),unit);
        if(what){
            auto text=memory.load(GuestAddress{object+unit},bits);
            if(kind && has_error_string(*kind)){
                MsvcpStringMemory mem{*this,memory,state,unit,1,x86_?UINT32_MAX:UINT64_MAX};
                text=with_error_string(mem,object,*kind,[](auto str){return str.data();});
                if(!text)text=base+0x3f;
            }else if(kind==BadFunction || !text)text=runtime_.cxx_exceptions.message[kind==BadFunction?BadFunction:Exception];
            method.return_to(state,text);return {};
        }
        if(symbol=="ExceptionRaiseCopy"){
            auto member=service;member.arguments=x86_?0U:1U;
            if(!kind || !shared_error_string(*kind))throw HostCallFault("VC6 例外缺少可複製的型別");
            throw_msvc_ios_value(state,memory,member,*kind,0,0,object);return {};
        }
        if(copy){
            if(!kind)throw HostCallFault("內建 C++ 例外複製缺少型別 metadata");
            try{copy_msvc_exception_value(state,memory,*kind,method(x86_?0U:1U),object);}
            catch(MsvcExceptionKind){return 3;}
        }else {
            const auto flags=deleting?static_cast<std::uint32_t>(method(x86_?0U:1U)):0;
            delete_objects(object,flags,true,kind?exception_size(*kind,unit):3*unit);
        }
        method.return_to(state,object);return std::nullopt;
    }
    const WindowsCall call(state,memory,service);
    const auto ensure_exception_types=[&]{initialize_msvc_exception_types(memory);};
    if(detail::thread_exception_throw(symbol)){
        const auto kind=symbol==detail::thread_lock_throw?ThreadLockError:ThreadResourceError;
        ensure_exception_types();
        const auto rtti_image=runtime_.cxx_exceptions.image.base;
        const auto metadata=rtti_image+type_block(kind);
        const auto object=begin_msvc_value_exception(state,memory,service,metadata);
        memory.store(GuestAddress{object},bits,type_vtable(rtti_image,kind,unit));
        memory.store(GuestAddress{object+unit},bits,metadata+0x100);
        memory.store(GuestAddress{object+2*unit},bits,0);
        return {};
    }
    const auto throw_exception=[&](unsigned kind,std::uint64_t custom_message=0,std::uint32_t error_code=0,bool random_error=false){throw_msvc_exception(state,memory,service,static_cast<MsvcExceptionKind>(kind),custom_message,error_code,0,random_error);};
    // VC10～VC12 exception 物件採 vptr、訊息指標、擁有權欄位；
    // x86 成員使用 ECX this 與 callee-pop，x64 使用統一暫存器 ABI。
    if(const auto* type=concrt_exception::find(symbol)){
        const bool message=type->name(x86_,true)==symbol,hresult=type->signature==concrt_exception::Hresult;
        const WindowsCall method(state,memory,static_cast<unsigned>(message)+static_cast<unsigned>(hresult)+(x86_?0U:1U));
        const auto object=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:method(0);
        const auto kind=BadTarget+static_cast<unsigned>(type-concrt_exception::classes);
        initialize_msvc_exception_types(memory);
        memory.check(GuestAddress{object},3*unit+(hresult?4U:0U),Access::Write);
        const auto source=message?method(x86_?0U:1U):0;
        const auto code=hresult?method(static_cast<unsigned>(message)+(x86_?0U:1U)):0;
        const auto text=source?crt_duplicate_string(memory,source):0;
        memory.store(GuestAddress{object},bits,type_vtable(runtime_.cxx_exceptions.image.base,kind,unit));
        memory.store(GuestAddress{object+unit},bits,text);
        memory.store(GuestAddress{object+2*unit},bits,text?1U:0U);
        if(hresult)memory.store(GuestAddress{object+3*unit},32,code);
        method.return_to(state,object);return {};
    }
    if(symbol.starts_with("??0exception@") || symbol.starts_with("??1exception@") || symbol.starts_with("??4exception@") || symbol.starts_with("??0bad_") || symbol.starts_with("??1bad_") || symbol.starts_with("?what@exception@") ||
       symbol.starts_with("??4bad_") || symbol.starts_with("??_Fbad_") || symbol.find("__non_rtti_object@")!=std::string_view::npos){
        // ??_F 是預設建構閉包：以預設訊息（"bad cast"／"bad typeid"）建構，沒有參數也沒有回傳值。
        const bool closure=symbol.starts_with("??_F"),ctor=symbol.starts_with("??0") || closure,copy=ctor && (symbol.find("AEBV01")!=std::string_view::npos || symbol.find("ABV01")!=std::string_view::npos);
        const bool default_ctor=ctor && (closure || symbol.ends_with("@XZ")),assignment=symbol.starts_with("??4");
        const bool borrowed=ctor && (symbol.find("AEBQEBDH@Z")!=std::string_view::npos || symbol.find("ABQBDH@Z")!=std::string_view::npos);
        const WindowsCall method(state,memory,((ctor && !default_ctor) || assignment?1U:0U)+(x86_?0U:1U)+(borrowed?1U:0U));
        const auto object=x86_?static_cast<std::uint32_t>(state.reg(Gpr::Rcx)):method(0);
        const auto argument=(ctor && !default_ctor) || assignment?method(x86_?0U:1U):0;
        ensure_exception_types();const auto& data=runtime_.cxx_exceptions;
        const auto kind=symbol.find("bad_cast@")!=std::string_view::npos?BadCast:symbol.find("bad_typeid@")!=std::string_view::npos?BadTypeid:
            symbol.find("__non_rtti_object@")!=std::string_view::npos?NonRtti:Exception;
        if(assignment){
            if(object!=argument){crt_exception_data(state,memory,object+unit,object+unit,true);crt_exception_data(state,memory,argument+unit,object+unit,false);}
        }else if(ctor){
            memory.check(GuestAddress{object},3*unit,Access::Write);
            if(copy)crt_exception_data(state,memory,argument+unit,object+unit,false);
            else if(closure){
                const std::string_view text=kind==BadCast?"bad cast":"bad typeid";const auto copy_text=allocate_heap(memory,text.size()+1);
                if(!copy_text)throw std::bad_alloc{};memory.write(GuestAddress{copy_text},std::span(reinterpret_cast<const std::uint8_t*>(text.data()),text.size()));memory.store(GuestAddress{copy_text+text.size()},8,0);
                memory.store(GuestAddress{object+unit},bits,copy_text);memory.store(GuestAddress{object+2*unit},bits,1);
            }else{
                // bad_cast(const char* const*) 是 __RTDynamicCast 用的私有建構子：借用指標指向的靜態訊息，不另配置。
                const bool pointer_message=symbol.find("PEBQEBD")!=std::string_view::npos || symbol.find("PBQBD")!=std::string_view::npos;
                const bool indirect=pointer_message || symbol.find("AEBQEBD")!=std::string_view::npos || symbol.find("ABQBD")!=std::string_view::npos;
                const auto source=indirect?memory.load(GuestAddress{argument},bits):argument;
                // Microsoft 的 int overload 借用訊息；int 數值不影響行為，析構不釋放借用資料。
                const bool shared=borrowed || pointer_message;const auto text=shared?source:source?crt_duplicate_string(memory,source):0;
                memory.store(GuestAddress{object+unit},bits,text);memory.store(GuestAddress{object+2*unit},bits,text && !shared?1:0);
            }
            memory.store(GuestAddress{object},bits,data.vtable[kind]);
        }else if(symbol.starts_with("?what@")){
            const auto text=memory.load(GuestAddress{object+unit},bits);method.return_to(state,text?text:data.message[kind]);return std::nullopt;
        }else crt_exception_data(state,memory,object+unit,object+unit,true);
        method.return_to(state,closure?0:object);return std::nullopt;
    }
    if(symbol.find("@Concurrency@@")!=std::string_view::npos && (symbol.starts_with("??0") || symbol.starts_with("?get_error_code@"))){
        // Concurrency 例外（衍生自 std::exception）：(const char*) 複製訊息、預設建構沒有訊息；scheduler_resource_allocation_error 在
        // std::exception 資料之後保存 HRESULT，get_error_code 讀回。x86 成員為 thiscall，由被呼叫端清理。
        static constexpr std::array<std::pair<std::string_view,unsigned>,9> classes{{{"improper_lock@",ImproperLock},{"improper_scheduler_attach@",ImproperSchedulerAttach},
            {"improper_scheduler_detach@",ImproperSchedulerDetach},{"invalid_multiple_scheduling@",InvalidMultipleScheduling},{"invalid_scheduler_policy_key@",InvalidSchedulerPolicyKey},
            {"invalid_scheduler_policy_thread_specification@",InvalidSchedulerPolicyThreadSpecification},{"invalid_scheduler_policy_value@",InvalidSchedulerPolicyValue},
            {"missing_wait@",MissingWait},{"scheduler_resource_allocation_error@",SchedulerResourceAllocationError}}};
        unsigned kind=UINT32_MAX;for(const auto& [label,value]:classes)if(symbol.find(label)!=std::string_view::npos){kind=value;break;}
        if(kind==UINT32_MAX)throw HostCallFault("未知 Concurrency 例外類別");
        const bool getter=symbol.starts_with("?get_error_code@"),message=symbol.find("@PEBD")!=std::string_view::npos || symbol.find("@PBD")!=std::string_view::npos;
        const bool hresult=kind==SchedulerResourceAllocationError && !getter;
        const WindowsCall method(state,memory,(message?1U:0U)+(hresult?1U:0U)+(x86_?0U:1U));
        const auto object=x86_?static_cast<std::uint32_t>(state.reg(Gpr::Rcx)):method(0);
        if(getter){method.return_to(state,memory.load(GuestAddress{object+3*unit},32));return std::nullopt;}
        initialize_msvc_exception_types(memory);memory.check(GuestAddress{object},3*unit+(kind==SchedulerResourceAllocationError?4U:0U),Access::Write);
        const auto source=message?method(x86_?0U:1U):0;const auto text=source?crt_duplicate_string(memory,source):0;
        memory.store(GuestAddress{object},bits,runtime_.cxx_exceptions.vtable[kind]);memory.store(GuestAddress{object+unit},bits,text);memory.store(GuestAddress{object+2*unit},bits,text?1:0);
        if(hresult)memory.store(GuestAddress{object+3*unit},32,static_cast<std::uint32_t>(method((message?1U:0U)+(x86_?0U:1U))));
        method.return_to(state,object);return std::nullopt;
    }
    if(symbol=="?_Random_device@std@@YAIXZ"){
        std::array<std::uint8_t,4> bytes{};
        if(!random_bytes(bytes))throw_exception(OutOfRange,0,0,true);
        else {std::uint32_t value=0;for(unsigned i=0;i<bytes.size();++i)value|=static_cast<std::uint32_t>(bytes[i])<<(8*i);call.return_to(state,value);}
        return std::nullopt;
    }
    if(symbol.starts_with("?_X")){
        if(symbol==msvcp_string_abi::invalid_argument){
            ensure_exception_types();
            const auto message=runtime_.cxx_exceptions.image.base+type_block(InvalidArgument89)+0x100;
            throw_msvc_ios_value(state,memory,service,InvalidArgument89,message,0,0);
        }else if(symbol.starts_with("?_Xbad_alloc@"))throw_exception(BadAlloc);
        else if(symbol.starts_with("?_Xbad_function_call@"))throw_exception(BadFunction);
        else if(symbol.starts_with("?_Xregex_error@"))throw_exception(RegexError,0,static_cast<std::uint32_t>(call(0)));
        else {
            unsigned kind=RuntimeError;
            if(symbol.starts_with("?_Xlength_error@"))kind=LengthError;
            else if(symbol.starts_with("?_Xout_of_range@"))kind=OutOfRange;
            else if(symbol.starts_with("?_Xinvalid_argument@"))kind=InvalidArgument;
            else if(symbol.starts_with("?_Xoverflow_error@"))kind=OverflowError;
            else if(!symbol.starts_with("?_Xruntime_error@"))throw HostCallFault("未知 STL 拋出入口");
            throw_exception(kind,call(0));
        }
        return std::nullopt;
    }
    const auto object=call(0);
    if(!object){if(symbol=="__RTtypeid")throw_exception(BadTypeid);else call.return_to(state,0);return std::nullopt;}
    std::uint64_t result=0;
    try {
        RttiReader reader{memory,x86_};const auto vtable=reader.pointer(object),locator=reader.pointer(offset(vtable,-static_cast<std::int64_t>(unit)));
        if(!locator)throw InvalidRtti{};
        memory.check(GuestAddress{locator},x86_?20U:24U,Access::Read);const auto revision=reader.word(locator);
        if(revision>(x86_?0U:1U))throw InvalidRtti{};
        if(!x86_){
            if(revision==1)reader.image=offset(locator,-static_cast<std::int64_t>(reader.word(locator+20)));
            else {const auto* image=module_image(locator,true);if(!image)throw InvalidRtti{};reader.image=image->base;}
        }
        if(symbol=="__RTtypeid"){
            result=reader.reference(locator+12);(void)reader.name(result);
        } else {
            auto complete=offset(object,-static_cast<std::int64_t>(reader.word(locator+4)));
            if(const auto displacement=reader.word(locator+8))complete=offset(complete,-static_cast<std::int64_t>(signed_word(reader.word(offset(object,-static_cast<std::int64_t>(displacement))))));
            if(symbol=="__RTCastToVoid")result=complete;
            else if(symbol=="__RTDynamicCast")result=dynamic_cast_pointer(reader,reader.reference(locator+16),complete,offset(object,-static_cast<std::int64_t>(signed_word(call(1)))),call(2),call(3));
            else throw HostCallFault("未知 MSVC RTTI 入口");
        }
    } catch(const MemoryFault&){throw_exception(NonRtti);return std::nullopt;}
      catch(const InvalidRtti&){throw_exception(NonRtti);return std::nullopt;}
    if(!result && symbol=="__RTDynamicCast" && static_cast<std::uint32_t>(call(4)))throw_exception(BadCast);
    else call.return_to(state,result);
    return std::nullopt;
}
}
