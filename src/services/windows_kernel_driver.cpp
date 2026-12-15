#include "kernel_clock_layout.h"
#include "visible_processors.hpp"
#include "x64arm/windows_version.hpp"
#include "fsrtl_mcb_guest.hpp"
#include "ndis_buffers_guest.hpp"
#include "kernel_mdl_pages.hpp"
#include "kernel_pool.hpp"
#include "kernel_identity.hpp"
#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "guest_service_store.hpp"
#include "virtual_firmware.hpp"
#include "x64arm/security_access.hpp"
#include "x64arm/processor_information.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <map>
#include <numeric>
#include <thread>

namespace x64arm {
// 核心模式驅動宿主：在呼叫端程序內載入 x64 驅動映像，提供 ntoskrnl／HAL 子集、IRP 分派與虛擬硬體存取。
// 驅動程式碼與一般客體程式碼共用直譯／JIT；特權指令由 CPU 例外交回此處依虛擬平台模擬。
// 參考：https://learn.microsoft.com/windows-hardware/drivers/kernel/ （IRP、DRIVER_OBJECT、IO_STACK_LOCATION 版面）
struct WindowsServices::KernelDriverState {
    struct Driver {std::u16string service;std::uint64_t image{},image_size{},object{},unload{};bool running{};};
    struct Device {std::uint64_t driver{};std::u16string name;};
    struct OpenFile {std::uint64_t device{},file_object{};std::uint32_t access{};};
    struct Request {
        enum class Kind {Entry,Create,Control,Close,Unload} kind{};
        std::u16string service;std::uint64_t driver{},handle{},device{},file_object{},block{},system_buffer{},direct_mdl{};
        std::uint64_t input{},output{},returned{},overlapped{},iosb{},event{};std::uint32_t input_size{},output_size{},code{},access{};bool nt{};
        std::vector<std::uint64_t> irps;std::size_t index{};
    };
    std::map<std::u16string,Driver> drivers; // 以摺疊後的服務名稱為鍵。
    std::map<std::uint64_t,Device> devices;  // DEVICE_OBJECT 位址。
    std::map<std::u16string,std::uint64_t> links; // 摺疊後的 DOS 裝置名稱 → DEVICE_OBJECT。
    std::map<std::uint64_t,OpenFile> files;  // 客體 handle。
    enum class IoStorage {Heap,Alias,Existing};
    struct IoView {std::uint64_t size,physical;IoStorage storage;};
    std::multimap<std::uint64_t,IoView> io_mappings;
    struct ReservedMapping {
        std::uint64_t size;
        std::uint32_t tag;
        std::uint64_t data{};
        KernelMdlPages::View view{};
    };
    std::map<std::uint64_t,ReservedMapping> reserved_mappings;
    KernelPhysicalPages physical_pages;
    KernelMdlPages mdl_pages;
    KernelPool pool;
    std::uint64_t process_object{};
    std::u16string process_native_name;
    struct ThreadObject {std::uint64_t address{}; unsigned irps{}; bool exited{};};
    std::map<std::uint64_t,ThreadObject> thread_objects;
    std::map<std::uint64_t,std::uint64_t> irp_threads;
    std::map<std::uint64_t,Request> requests;std::uint64_t next_request{1};
    std::uint32_t pci_address{}; // 0xCF8 CONFIG_ADDRESS 鎖存值。
    std::uint32_t read_port(std::uint16_t port,unsigned width) const;
    void write_port(std::uint16_t port,unsigned width,std::uint32_t value);
    std::chrono::steady_clock::time_point shared_refresh{};
};
std::span<const WindowsServiceDescriptor> kernel_driver_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"ntoskrnl.exe","KeGetCurrentThread",0},{"ntoskrnl.exe","IoGetCurrentProcess",0},
        {"ntoskrnl.exe","PsGetCurrentProcessId",0},{"ntoskrnl.exe","PsGetCurrentThreadId",0},
        {"ntoskrnl.exe","PsGetCurrentProcessSessionId",0},
        {"ntoskrnl.exe","IoGetRequestorProcess",1},{"ntoskrnl.exe","IoGetRequestorProcessId",1},
        {"ntoskrnl.exe","IoGetRequestorSessionId",2},{"ntoskrnl.exe","SeLocateProcessImageName",2},
#define KI_FIELD(name, kind, offset) {"ntoskrnl.exe",#name,1},
#include "kernel_identity_fields.inc"
#undef KI_FIELD
        {"ndis.sys","NdisAllocateBuffer",5,0,0,0x10},
        {"ndis.sys","NdisAllocateMdl",3,0,0,4},{"ndis.sys","NdisFreeMdl",1},
        {"ntoskrnl.exe","MmProbeAndLockPages",3,0,0,6},
        {"ntoskrnl.exe","MmProbeAndLockSelectedPages",4,0,0,0xc},
        {"ntoskrnl.exe","MmGetSystemRoutineAddress",1},{"ntoskrnl.exe","MmUnlockPages",1},{"ntoskrnl.exe","MmAdvanceMdl",2,0,0,2},
        {"ntoskrnl.exe","MmAllocateMappingAddress",2,0,0,2},
        {"ntoskrnl.exe","MmAllocateMappingAddressEx",3,0,0,6},
        {"ntoskrnl.exe","MmFreeMappingAddress",2,0,0,2},
        {"ntoskrnl.exe","MmMapLockedPagesWithReservedMapping",4,0,0,0xa},
        {"ntoskrnl.exe","MmUnmapReservedMapping",3,0,0,2},
        {"ntoskrnl.exe","MmBuildMdlForNonPagedPool",1},{"ntoskrnl.exe","MmGetPhysicalAddress",1},
        {"ntoskrnl.exe","MmGetVirtualForPhysical",1,1},
        {"ndis.sys","NdisAllocateBufferPool",3,0,0,4},
        {"ndis.sys","NdisFreeBufferPool",1},
        {"ndis.sys","NdisCopyBuffer",6,0,0,0x30},
        {"ndis.sys","NdisFreeBuffer",1},
        {"ndis.sys","NdisAllocatePacketPool",4,0,0,0xc},
        {"ndis.sys","NdisAllocatePacketPoolEx",5,0,0,0x1c},
        {"ndis.sys","NdisFreePacketPool",1,0,0,0x0},
        {"ndis.sys","NdisPacketPoolUsage",1,0,0,0x0},
        {"ndis.sys","NdisPacketSize",1,0,0,0x1},
        {"ndis.sys","NdisSetPacketPoolProtocolId",2,0,0,0x2},
        {"ndis.sys","NdisAllocatePacket",3,0,0,0x0},
        {"ndis.sys","NdisDprAllocatePacket",3,0,0,0x0},
        {"ndis.sys","NdisDprAllocatePacketNonInterlocked",3,0,0,0x0},
        {"ndis.sys","NdisFreePacket",1,0,0,0x0},
        {"ndis.sys","NdisDprFreePacket",1,0,0,0x0},
        {"ndis.sys","NdisDprFreePacketNonInterlocked",1,0,0,0x0},
        {"ntoskrnl.exe","MmSizeOfMdl",2,0,0,0x0},
        {"ntoskrnl.exe","MmCreateMdl",3,0,0,0x0},
        {"ntoskrnl.exe","IoAllocateMdl",5,0,0,0xe},
        {"ntoskrnl.exe","IoFreeMdl",1,0,0,0x0},
        {"ntoskrnl.exe","IoBuildPartialMdl",4,0,0,0x8},
        {"ntoskrnl.exe","MmMapLockedPages",2,0,0,0x2},
        {"ntoskrnl.exe","MmUnmapLockedPages",2,0,0,0x0},
        {"ndis.sys","NdisGetPoolFromPacket",1},
        {"ndis.sys","NdisGetPacketCancelId",1},
        {"ndis.sys","NdisSetPacketCancelId",2},
        {"ndis.sys","NdisSetPacketStatus",4,0,0,0xa},
        {"ndis.sys","NdisIMCopySendPerPacketInfo",2},
        {"ndis.sys","NdisIMCopySendCompletePerPacketInfo",2},
        {"ndis.sys","NDIS_BUFFER_TO_SPAN_PAGES",1,0,0,0x0},
        {"ndis.sys","NdisGetBufferPhysicalArraySize",2,0,0,0x0},
        {"ndis.sys","NdisBufferLength",1,0,0,0x0},
        {"ndis.sys","NdisAdjustBufferLength",2,0,0,0x2},
        {"ndis.sys","NdisBufferVirtualAddress",1,0,0,0x0},
        {"ndis.sys","NdisQueryBufferOffset",3,0,0,0x0},
        {"ndis.sys","NdisQueryBuffer",3,0,0,0x0},
        {"ndis.sys","NdisQueryBufferSafe",4,0,0,0x8},
        {"ndis.sys","NdisGetFirstBufferFromPacket",5,0,0,0x0},
        {"ndis.sys","NdisGetFirstBufferFromPacketSafe",6,0,0,0x20},
        {"ndis.sys","NdisUnchainBufferAtFront",2,0,0,0x0},
        {"ndis.sys","NdisUnchainBufferAtBack",2,0,0,0x0},
        {"ndis.sys","NdisCopyFromPacketToPacket",6,0,0,0x16},
        {"ndis.sys","NdisCopyFromPacketToPacketSafe",7,0,0,0x56},
        {"ntoskrnl.exe","FsRtlAddBaseMcbEntry",4,0xe,0,0x0},
        {"ntoskrnl.exe","FsRtlAddBaseMcbEntryEx",4,0xe,0,0x0},
        {"ntoskrnl.exe","FsRtlAddLargeMcbEntry",4,0xe,0,0x0},
        {"ntoskrnl.exe","FsRtlAddMcbEntry",4,0x0,0,0xe},
        {"ntoskrnl.exe","FsRtlGetNextBaseMcbEntry",5,0x0,0,0x2},
        {"ntoskrnl.exe","FsRtlGetNextLargeMcbEntry",5,0x0,0,0x2},
        {"ntoskrnl.exe","FsRtlGetNextMcbEntry",5,0x0,0,0x2},
        {"ntoskrnl.exe","FsRtlInitializeBaseMcb",2,0x0,0,0x2},
        {"ntoskrnl.exe","FsRtlInitializeBaseMcbEx",3,0x0,0,0x6},
        {"ntoskrnl.exe","FsRtlInitializeLargeMcb",2,0x0,0,0x2},
        {"ntoskrnl.exe","FsRtlInitializeMcb",2,0x0,0,0x2},
        {"ntoskrnl.exe","FsRtlLookupBaseMcbEntry",7,0x2,0,0x0},
        {"ntoskrnl.exe","FsRtlLookupLargeMcbEntry",7,0x2,0,0x0},
        {"ntoskrnl.exe","FsRtlLookupLastBaseMcbEntry",3,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlLookupLastBaseMcbEntryAndIndex",4,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlLookupLastLargeMcbEntry",3,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlLookupLastLargeMcbEntryAndIndex",4,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlLookupLastMcbEntry",3,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlLookupMcbEntry",5,0x0,0,0x2},
        {"ntoskrnl.exe","FsRtlNumberOfRunsInBaseMcb",1,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlNumberOfRunsInLargeMcb",1,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlNumberOfRunsInMcb",1,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlRemoveBaseMcbEntry",3,0x6,0,0x0},
        {"ntoskrnl.exe","FsRtlRemoveLargeMcbEntry",3,0x6,0,0x0},
        {"ntoskrnl.exe","FsRtlRemoveMcbEntry",3,0x0,0,0x6},
        {"ntoskrnl.exe","FsRtlResetBaseMcb",1,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlResetLargeMcb",2,0x0,0,0x2},
        {"ntoskrnl.exe","FsRtlSplitBaseMcb",3,0x6,0,0x0},
        {"ntoskrnl.exe","FsRtlSplitLargeMcb",3,0x6,0,0x0},
        {"ntoskrnl.exe","FsRtlTruncateBaseMcb",2,0x2,0,0x0},
        {"ntoskrnl.exe","FsRtlTruncateLargeMcb",2,0x2,0,0x0},
        {"ntoskrnl.exe","FsRtlTruncateMcb",2,0x0,0,0x2},
        {"ntoskrnl.exe","FsRtlUninitializeBaseMcb",1,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlUninitializeLargeMcb",1,0x0,0,0x0},
        {"ntoskrnl.exe","FsRtlUninitializeMcb",1,0x0,0,0x0},
        {"ntoskrnl.exe","IoCreateDevice",7},{"ntoskrnl.exe","IoDeleteDevice",1},{"ntoskrnl.exe","IoCreateSymbolicLink",2},{"ntoskrnl.exe","IoDeleteSymbolicLink",1},
        {"ntoskrnl.exe","IofCompleteRequest",2},{"ntoskrnl.exe","IoCompleteRequest",2,0,0,0x2},{"ntoskrnl.exe","RtlInitUnicodeString",2},{"ntoskrnl.exe","RtlUnwindEx",6},{"ntoskrnl.exe","PsGetVersion",4},
        {"ntoskrnl.exe","ExVerifySuite",1,0,0,1},{"ntoskrnl.exe","MmIsThisAnNtAsSystem",0},
        {"ntoskrnl.exe","IoIsWdmVersionAvailable",2,0,0,3},{"ntoskrnl.exe","RtlIsNtDdiVersionAvailable",1,0,0,1},
        {"ntoskrnl.exe","RtlIsServicePackVersionInstalled",1,0,0,1},
        {"ntoskrnl.exe","SeSinglePrivilegeCheck",2},{"ntoskrnl.exe","KeBugCheckEx",5},{"ntoskrnl.exe","MmMapIoSpace",3,1,0,4},{"ntoskrnl.exe","MmUnmapIoSpace",2},
        {"ntoskrnl.exe","ExAllocatePool",2,0,0,1},{"ntoskrnl.exe","ExAllocatePoolWithTag",3,0,0,5},
        {"ntoskrnl.exe","ExAllocatePool2",3,1,0,4},{"ntoskrnl.exe","ExAllocatePoolWithTagPriority",4,0,0,0xd},
        {"ntoskrnl.exe","ExAllocatePoolWithQuota",2,0,0,1},{"ntoskrnl.exe","ExAllocatePoolWithQuotaTag",3,0,0,5},
        {"ntoskrnl.exe","FsRtlAllocatePool",2,0,0,1},{"ntoskrnl.exe","FsRtlAllocatePoolWithTag",3,0,0,5},
        {"ntoskrnl.exe","FsRtlAllocatePoolWithQuota",2,0,0,1},{"ntoskrnl.exe","FsRtlAllocatePoolWithQuotaTag",3,0,0,5},
        {"ntoskrnl.exe","ExQueryPoolBlockSize",2},{"ndis.sys","NdisFreeMemory",3},{"ntoskrnl.exe","ExFreePool",1},{"ntoskrnl.exe","ExFreePoolWithTag",2},
        {"ntoskrnl.exe","KeGetCurrentIrql",0},{"ntoskrnl.exe","MmMapLockedPagesSpecifyCache",6,0,0,0x36},{"ntoskrnl.exe","DbgPrint",1,0,0,0,true},
        {"ntoskrnl.exe","READ_REGISTER_UCHAR",1,0,0,0},
        {"ntoskrnl.exe","READ_REGISTER_BUFFER_UCHAR",3,0,0,4},
        {"ntoskrnl.exe","WRITE_REGISTER_UCHAR",2,0,0,2},
        {"ntoskrnl.exe","WRITE_REGISTER_BUFFER_UCHAR",3,0,0,4},
        {"ntoskrnl.exe","READ_REGISTER_USHORT",1,0,0,0},
        {"ntoskrnl.exe","READ_REGISTER_BUFFER_USHORT",3,0,0,4},
        {"ntoskrnl.exe","WRITE_REGISTER_USHORT",2,0,0,2},
        {"ntoskrnl.exe","WRITE_REGISTER_BUFFER_USHORT",3,0,0,4},
        {"ntoskrnl.exe","READ_REGISTER_ULONG",1,0,0,0},
        {"ntoskrnl.exe","READ_REGISTER_BUFFER_ULONG",3,0,0,4},
        {"ntoskrnl.exe","WRITE_REGISTER_ULONG",2,0,0,2},
        {"ntoskrnl.exe","WRITE_REGISTER_BUFFER_ULONG",3,0,0,4},
        {"ntoskrnl.exe","READ_REGISTER_ULONG64",1,0,0,0},
        {"ntoskrnl.exe","READ_REGISTER_BUFFER_ULONG64",3,0,0,4},
        {"ntoskrnl.exe","WRITE_REGISTER_ULONG64",2,0,0,0},
        {"ntoskrnl.exe","WRITE_REGISTER_BUFFER_ULONG64",3,0,0,4},
        {"hal.dll","READ_PORT_UCHAR",1,0,0,0},
        {"hal.dll","READ_PORT_USHORT",1,0,0,0},
        {"hal.dll","READ_PORT_ULONG",1,0,0,0},
        {"hal.dll","READ_PORT_BUFFER_UCHAR",3,0,0,4},
        {"hal.dll","READ_PORT_BUFFER_USHORT",3,0,0,4},
        {"hal.dll","READ_PORT_BUFFER_ULONG",3,0,0,4},
        {"hal.dll","WRITE_PORT_UCHAR",2,0,0,2},
        {"hal.dll","WRITE_PORT_USHORT",2,0,0,2},
        {"hal.dll","WRITE_PORT_ULONG",2,0,0,2},
        {"hal.dll","WRITE_PORT_BUFFER_UCHAR",3,0,0,4},
        {"hal.dll","WRITE_PORT_BUFFER_USHORT",3,0,0,4},
        {"hal.dll","WRITE_PORT_BUFFER_ULONG",3,0,0,4},
        {"hal.dll","HalGetBusData",5,0,0,0x17},{"hal.dll","HalSetBusData",5,0,0,0x17},
        {"hal.dll","HalGetBusDataByOffset",6},{"hal.dll","HalSetBusDataByOffset",6},{"hal.dll","KeStallExecutionProcessor",1}
    };return table;
}
namespace {
namespace gs=guest_service;
constexpr std::uint64_t driver_object_size=0x150,device_object_size=0x150,file_object_size=0xd8,irp_size=0xd0,stack_size=0x48,mdl_size=0x30,security_context_size=0x18;
constexpr std::uint32_t status_success=0,status_pending=0x103,status_invalid_device_request=0xc0000010,status_name_collision=0xc0000035,status_name_not_found=0xc0000034;
bool nt_success(std::uint32_t status){return static_cast<std::int32_t>(status)>=0;}
std::u16string fold(std::u16string_view text){return gs::fold(text);}
// DOS 裝置符號連結統一成去除命名空間前綴後的名稱，例如 \DosDevices\Global\X、\??\X、\\.\X 皆對應 x。
std::u16string link_key(std::u16string_view name){
    auto value=fold(name);
    for(const std::u16string_view prefix:{u"\\dosdevices\\",u"\\??\\",u"\\global??\\",u"\\\\.\\",u"\\\\?\\"})if(value.starts_with(prefix)){value.erase(0,prefix.size());break;}
    if(value.starts_with(u"global\\"))value.erase(0,7);
    return value;
}
// 虛擬平台：未建模的 I/O 埠如同沒有裝置回應的 LPC 匯流排，讀回全 1、寫入忽略；PCI 匯流排目前沒有裝置。
std::uint32_t pci_config_read(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,unsigned width){return width>=4?UINT32_MAX:(1U<<(width*8))-1U;}
}
std::uint32_t WindowsServices::KernelDriverState::read_port(std::uint16_t port,unsigned width) const {
    const auto open_bus=width==4?UINT32_MAX:(1U<<(width*8))-1U;
    if(port==0xcf8 && width==4)return pci_address;
    if(port<0xcfc || port>0xcff || !(pci_address&0x80000000U))return open_bus;
    const auto bus=(pci_address>>16)&255U,device=(pci_address>>11)&31U,function=(pci_address>>8)&7U;
    const auto offset=(pci_address&0xfcU)+(port-0xcfc);
    return pci_config_read(bus,device,function,offset,width);
}

void WindowsServices::KernelDriverState::write_port(std::uint16_t port,unsigned width,std::uint32_t value){
    if(port==0xcf8 && width==4)pci_address=value&0x80fffffcU;
}

void WindowsServices::sync_kernel_shared_data(GuestMemory& memory,bool throttled){
    // KUSER_SHARED_DATA 的核心模式別名（KeQueryTickCount 等巨集直接讀取）；內容與使用者頁同步，TickCount 依 InterruptTime 換算。
    constexpr std::uint64_t alias=UINT64_C(0xfffff78000000000),user=0x7ffe0000;
    auto& k=kernel_state();const auto now=std::chrono::steady_clock::now();
    if(throttled && now-k.shared_refresh<std::chrono::milliseconds(1))return;k.shared_refresh=now;
    if(!memory.mapped(GuestAddress{alias}))memory.map(GuestAddress{alias},GuestMemory::guest_page_size,permission(Access::Read));
    std::vector<std::uint8_t> page(GuestMemory::guest_page_size);memory.read(GuestAddress{user},page);
    const auto word=[&](std::size_t at){std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t{page[at+i]}<<(i*8);return v;};
    const auto put=[&](std::size_t at,std::uint32_t v){for(unsigned i=0;i<4;++i)page[at+i]=static_cast<std::uint8_t>(v>>(i*8));};
    const auto interrupt=(std::uint64_t{word(0x0c)}<<32)|word(0x08);const auto ticks=interrupt/X64ARM_KERNEL_TICK_INCREMENT;
    put(0x320,static_cast<std::uint32_t>(ticks));put(0x324,static_cast<std::uint32_t>(ticks>>32));put(0x328,static_cast<std::uint32_t>(ticks>>32));
    if(!word(0x04))put(0x04,X64ARM_KERNEL_TICK_MULTIPLIER); // TickCountMultiplier：15.625 ms × 2^24。
    memory.update_readonly(GuestAddress{alias},page);
}
WindowsServices::KernelDriverState& WindowsServices::kernel_state(){
    // 程序狀態複製（快照或子程序）時採 copy-on-write，避免兩份服務共用同一驅動狀態。
    if(!kernel_)kernel_=std::make_shared<KernelDriverState>();else if(kernel_.use_count()>1)kernel_=std::make_shared<KernelDriverState>(*kernel_);
    return *kernel_;
}
static constexpr std::uint32_t kernel_identity_tag=0x6469744b;
std::uint64_t WindowsServices::allocate_kernel_pool(GuestMemory& memory,const KernelPoolRequest& request,
                                                   std::uint64_t bytes,std::uint32_t tag) {
    const auto find_range=[&](std::uint64_t span) {
        return find_free_virtual_range(memory,span,4096,65536,user_address_limit(),runtime_.next_virtual);
    };
    return kernel_state().pool.allocate(memory,request,bytes,tag,x86_,find_range,runtime_.next_virtual);
}
std::uint64_t WindowsServices::current_kernel_thread(GuestMemory& memory) {
    auto& k=kernel_state();
    const auto id=threads_.current;
    if(const auto it=k.thread_objects.find(id);it!=k.thread_objects.end())return it->second.address;
    const auto width=static_cast<std::uint8_t>(x86_?32:64);
    const auto teb=threads_.items.at(id).teb;
    const auto slot=teb+(x86_?KI_TEB32_THREAD:KI_TEB64_THREAD);
    memory.check(GuestAddress{slot},width/8,Access::Write);
    // 核心程序與執行緒都是可等待的 dispatcher 物件。私有資料以客體指標寬度發布。
    const auto allocate=[&](unsigned size,unsigned type) {
        const auto request=KernelPoolRequest::decode("ExAllocatePool2",64,kernel_identity_tag,16,x86_);
        const auto object=allocate_kernel_pool(memory,request,size,kernel_identity_tag);
        if(!object)throw std::bad_alloc();
        try {
            memory.store(GuestAddress{object},8,type);
            memory.store(GuestAddress{object+2},8,size/4);
            memory.store(GuestAddress{object+8},width,object+8);
            memory.store(GuestAddress{object+8+width/8},width,object+8);
        } catch (...) {
            k.pool.release(memory,object,kernel_identity_tag);
            throw;
        }
        return object;
    };
    if(!k.process_object) {
        const auto path=std::u16string_view(runtime_.image.path);
        const auto basename=path.substr(path.find_last_of(u"\\/")+1);
        // ANSI 短名最多 15 bytes，保留完整字元及末尾 NUL。
        std::string short_name;
        for(std::size_t i=0;i<basename.size() && short_name.size()<15;) {
            const auto length=(basename[i]>=0xd800 && basename[i]<=0xdbff && i+1<basename.size()
                               && basename[i+1]>=0xdc00 && basename[i+1]<=0xdfff)?2U:1U;
            auto ch=utf16_to_ansi(basename.substr(i,length));
            if(short_name.size()+ch.size()>15)break;
            short_name+=ch;i+=length;
        }
        auto native_name=mapped_file_name(runtime_.image.base);
        const auto obj=allocate(KI_PROCESS_BYTES,3);
        try {
            memory.store(GuestAddress{obj+KI_ID},32,process_id());
            memory.store(GuestAddress{obj+KI_SESSION},32,KI_INTERACTIVE_SESSION);
            memory.store(GuestAddress{obj+KI_PARENT},32,process_parent_id());
            memory.store(GuestAddress{obj+KI_PEB},width,peb_base_.value);
            memory.store(GuestAddress{obj+KI_IMAGE_BASE},width,runtime_.image.base);
            memory.store(GuestAddress{obj+KI_CREATE_TIME},64,runtime_.process_creation_time);
            memory.write(GuestAddress{obj+KI_IMAGE_NAME},{reinterpret_cast<const std::uint8_t*>(short_name.data()),short_name.size()});
        } catch (...) {
            k.pool.release(memory,obj,kernel_identity_tag);
            throw;
        }
        k.process_native_name=std::move(native_name);
        k.process_object=obj;
    }
    auto [it,inserted]=k.thread_objects.try_emplace(id);
    (void)inserted;
    try {
        const auto obj=allocate(KI_THREAD_BYTES,6);
        it->second.address=obj;
        memory.store(GuestAddress{obj+KI_ID},32,thread_identifier(id));
        memory.store(GuestAddress{obj+KI_OWNER},width,k.process_object);
        memory.store(GuestAddress{obj+KI_TEB},width,teb);
        memory.store(GuestAddress{slot},width,obj);
        return obj;
    } catch (...) {
        if(it->second.address)k.pool.release(memory,it->second.address,kernel_identity_tag);
        k.thread_objects.erase(it);throw;
    }
}
void WindowsServices::retire_kernel_thread(GuestMemory& memory,std::uint64_t id) {
    if(!kernel_ || !kernel_->thread_objects.contains(id))return;
    auto& k=kernel_state();auto it=k.thread_objects.find(id);
    auto& object=it->second;
    object.exited=true;
    memory.store(GuestAddress{object.address+4},32,1);
    memory.store(GuestAddress{object.address+KI_TEB},x86_?32:64,0);
    if(!object.irps) {
        k.pool.release(memory,object.address,kernel_identity_tag);k.thread_objects.erase(it);
    }
}
void WindowsServices::release_kernel_irp(GuestMemory& memory,std::uint64_t irp,const GuestState& state) {
    auto& k=kernel_state();
    if(const auto owner=k.irp_threads.find(irp);owner!=k.irp_threads.end()) {
        auto thread=k.thread_objects.find(owner->second);
        if(!--thread->second.irps && thread->second.exited) {
            k.pool.release(memory,thread->second.address,kernel_identity_tag);k.thread_objects.erase(thread);
        }
        k.irp_threads.erase(owner);
    }
    (void)free_heap(memory,irp,state);
}
std::pair<std::uint64_t,std::uint64_t> WindowsServices::mdl_mapping_conflict(std::uint64_t address,std::uint64_t size) const {
    return kernel_?kernel_->mdl_pages.conflict(address,size):std::pair<std::uint64_t,std::uint64_t>{};
}
std::array<std::uint64_t,4> WindowsServices::kernel_pool_quota() const noexcept {
    return kernel_ ? kernel_->pool.quota() : std::array<std::uint64_t,4>{};
}
bool WindowsServices::overlaps_kernel_mapping(std::uint64_t address,std::uint64_t size) const {
    if(!kernel_)return false;
    if(kernel_->pool.overlaps(address,size) || mdl_mapping_conflict(address,size).second)return true;
    const auto& ranges=kernel_->reserved_mappings;
    const auto next=ranges.upper_bound(address);
    if(next!=ranges.end() && next->first-address<size)return true;
    if(next==ranges.begin())return false;
    const auto& [base,range]=*std::prev(next);
    return address-base<range.size;
}
std::vector<WindowsServices::KernelModuleRecord> WindowsServices::local_kernel_modules() const{
    std::vector<KernelModuleRecord> result;std::set<std::uint64_t> seen;std::map<std::uint64_t,std::uint32_t> references;
    if(!kernel_)return result;
    const auto append=[&](auto&& self,std::uint64_t base)->void{
        ++references[base]; // 驅動宿主根參照及每一條實際匯入依賴，與使用者 LoadLibrary 計數分開。
        if(!seen.insert(base).second)return;
        const auto* image=module_image(base);if(!image)return;
        const auto module=runtime_.loaded_modules.find(base);
        if(module!=runtime_.loaded_modules.end())for(auto dependency:module->second.dependencies)self(self,dependency);
        // 僅列出執行中的驅動及其實際映射依賴；內建核心 API 映像亦必須已經載入才可列出。
        result.push_back({base,image->size,module==runtime_.loaded_modules.end()?0U:module->second.references,image->path});
    };
    for(const auto& [name,driver]:kernel_->drivers){(void)name;if(driver.running)append(append,driver.image);}
    for(auto& module:result)module.references+=references.at(module.base);
    return result;
}
std::optional<std::uint32_t> WindowsServices::invoke_kernel_api(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(ndis_buffers::handles(service.family,service.symbol)){
        const auto entry=ndis_buffers::lookup(runtime_.builtin_images,x86_,service.symbol);
        if(entry.value){state.rip=entry;return std::nullopt;}
    }
    if(fsrtl_mcb::service(service.symbol)){
        const auto base=fsrtl_mcb::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(service.symbol))};
        return std::nullopt;
    }
    if(service.symbol=="MmGetSystemRoutineAddress")return invoke_module(state,memory,service);
    if(service.symbol=="RtlUnwindEx")return invoke_runtime(state,memory,{"kernel32.dll","RtlUnwindEx",6});
    if(service.symbol=="RtlInitUnicodeString")return invoke_runtime(state,memory,{"ntdll.dll","RtlInitUnicodeString",2});
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(name=="SeLocateProcessImageName") {
        const auto process=arg(0), output=arg(1);
        if(!output)return finish(0xc000000dU);
        const auto width=static_cast<std::uint8_t>(x86_?32:64);
        constexpr std::uint32_t tag=0x6d497053;
        const auto& k=kernel_state();
        std::uint64_t buffer=0;
        std::uint32_t error;
        try {
            memory.store(GuestAddress{output},width,0);
            if(!process || process!=k.process_object || k.process_native_name.empty())return finish(0xc0000225U);
            if(k.process_native_name.size()>32766)return finish(0xc0000106U);
            const auto bytes=utf16_bytes(k.process_native_name);
            const auto header=x86_?8U:16U;
            const auto request=KernelPoolRequest::decode("ExAllocatePool2",256,tag,16,x86_);
            buffer=allocate_kernel_pool(memory,request,header+bytes.size(),tag);
            if(!buffer)return finish(0xc000009aU);
            memory.store(GuestAddress{buffer},16,bytes.size()-2);
            memory.store(GuestAddress{buffer+2},16,bytes.size());
            memory.store(GuestAddress{buffer+header/2},width,buffer+header);
            memory.write(GuestAddress{buffer+header},bytes);
            memory.store(GuestAddress{output},width,buffer);
            return finish(0);
        } catch(const MemoryFault&) {
            error=0xc0000005U;
        } catch(const std::bad_alloc&) {
            error=0xc000009aU;
        } catch(const std::system_error&) {
            error=0xc000009aU;
        }
        if(buffer)kernel_state().pool.release(memory,buffer,tag);
        return finish(error);
    }
    const auto* identity_field=kernel_identity::field(name);
    if(identity_field || kernel_identity::current(name) || kernel_identity::requestor(name)) {
        const auto pointer=[&](std::uint64_t address){return memory.load(GuestAddress{address},x86_?32:64);};
        const auto word=[&](std::uint64_t address){return memory.load(GuestAddress{address},32);};
        try {
            if(identity_field) {
                const auto base=arg(0);
                const auto at=base+identity_field->offset;
                using Kind=kernel_identity::Kind;
                switch(identity_field->kind) {
                case Kind::Word: return finish(word(at));
                case Kind::Pointer: return finish(pointer(at));
                case Kind::Address: return finish(at);
                case Kind::OwnerWord: return finish(word(pointer(base+KI_OWNER)+identity_field->offset));
                case Kind::Quad: arg.return_to(state,memory.load(GuestAddress{at},64),true);return {};
                }
            }
            if(kernel_identity::requestor(name)) {
                const auto thread=pointer(arg(0)+(x86_?KI_IRP32_THREAD:KI_IRP64_THREAD));
                const auto owner=thread?pointer(thread+KI_OWNER):0;
                if(name=="IoGetRequestorSessionId") {
                    memory.store(GuestAddress{arg(1)},32,owner?word(owner+KI_SESSION):UINT32_MAX);
                    return finish(owner?0:0xc0000001U);
                }
                return finish(owner && name=="IoGetRequestorProcessId"?word(owner+KI_ID):owner);
            }
            const auto thread=current_kernel_thread(memory);
            if(name=="KeGetCurrentThread")return finish(thread);
            if(name=="PsGetCurrentThreadId")return finish(word(thread+KI_ID));
            const auto owner=pointer(thread+KI_OWNER);
            if(name=="IoGetCurrentProcess")return finish(owner);
            return finish(word(owner+(name=="PsGetCurrentProcessId"?KI_ID:KI_SESSION)));
        } catch(const MemoryFault& fault) {
            const std::array<std::uint64_t,2> info{fault.access==Access::Write?1U:0U,fault.address.value};
            begin_exception(state,memory,0xc0000005U,0,info);
        } catch(const std::bad_alloc&) {
            begin_exception(state,memory,0xc000009aU,1,{});
        }
        enter_user_exception(state,memory);return {};
    }
    if(name.starts_with("READ_REGISTER_") || name.starts_with("WRITE_REGISTER_")){
        const bool read=name.starts_with("READ_");
        const bool buffer=name.find("_BUFFER_")!=name.npos;
        const unsigned width=name.ends_with("ULONG64")?8U:name.ends_with("ULONG")?4U:name.ends_with("USHORT")?2U:1U;
        const auto bits=static_cast<std::uint8_t>(width*8);
        const auto reg=arg(0);
        std::uint64_t result=0;
        if(buffer){
            const auto data=arg(1);
            const auto count=static_cast<std::uint32_t>(arg(2));
            const auto element=[&](std::uint64_t base,std::uint32_t i){
                const auto at=base+std::uint64_t{i}*width;
                return GuestAddress{x86_?static_cast<std::uint32_t>(at):at};
            };
            const auto src=read?reg:data,dst=read?data:reg;
            for(std::uint32_t i=0;i<count;++i)memory.store(element(dst,i),bits,memory.load(element(src,i),bits));
        }else if(read)result=memory.load(GuestAddress{reg},bits);
        else memory.store(GuestAddress{reg},bits,arg(1));
        std::atomic_thread_fence(std::memory_order_seq_cst);
        return finish(result);
    }
    auto& k=kernel_state();
    if(name.starts_with("READ_PORT_") || name.starts_with("WRITE_PORT_")){
        const bool read=name.starts_with("READ_");
        const auto port=static_cast<std::uint16_t>(arg(0));
        const unsigned width=name.ends_with("UCHAR")?1U:name.ends_with("USHORT")?2U:4U;
        if(name.find("_BUFFER_")==name.npos){
            if(read)return finish(k.read_port(port,width));
            k.write_port(port,width,static_cast<std::uint32_t>(arg(1)));
        }else{
            const auto buffer=arg(1);
            const auto count=static_cast<std::uint32_t>(arg(2));
            const auto bits=static_cast<std::uint8_t>(width*8);
            // Count 為元素數；埠號固定，只有客體記憶體位置逐元素前進。
            for(std::uint32_t i=0;i<count;++i){
                const auto next=buffer+std::uint64_t{i}*width;
                const GuestAddress element{x86_?static_cast<std::uint32_t>(next):next};
                if(read)memory.store(element,bits,k.read_port(port,width));
                else k.write_port(port,width,static_cast<std::uint32_t>(memory.load(element,bits)));
            }
        }
        return finish(0);
    }
    const auto read_string=[&](std::uint64_t unicode)->std::u16string{
        if(!unicode)return {};const auto length=memory.load(GuestAddress{unicode},16),buffer=memory.load(GuestAddress{unicode+8},64);
        std::u16string text;for(std::uint64_t i=0;i<length/2;++i)text.push_back(static_cast<char16_t>(memory.load(GuestAddress{buffer+i*2},16)));return text;
    };
    try{
        if(name=="IoCreateDevice"){
            const auto driver=arg(0);const auto extension=static_cast<std::uint32_t>(arg(1));const auto device_name=read_string(arg(2));
            if(!driver || !arg(6))return finish(0xc000000dU);
            if(!device_name.empty() && std::any_of(k.devices.begin(),k.devices.end(),[&](const auto& d){return fold(d.second.name)==fold(device_name);}))return finish(status_name_collision);
            const auto extension_size=(static_cast<std::uint64_t>(extension)+15)&~std::uint64_t{15};
            const auto device=allocate_heap(memory,device_object_size+extension_size);if(!device)return finish(0xc000009aU);
            memory.fill(GuestAddress{device},0,static_cast<std::size_t>(device_object_size+extension_size));
            memory.store(GuestAddress{device},16,3);memory.store(GuestAddress{device+2},16,static_cast<std::uint16_t>(device_object_size+extension_size));
            memory.store(GuestAddress{device+8},64,driver);memory.store(GuestAddress{device+0x10},64,memory.load(GuestAddress{driver+8},64));
            memory.store(GuestAddress{device+0x30},32,0x80); // DO_DEVICE_INITIALIZING，驅動完成初始化後自行清除。
            memory.store(GuestAddress{device+0x34},32,static_cast<std::uint32_t>(arg(4)));
            memory.store(GuestAddress{device+0x40},64,extension?device+device_object_size:0);memory.store(GuestAddress{device+0x48},32,static_cast<std::uint32_t>(arg(3)));
            memory.store(GuestAddress{device+0x4c},8,1); // StackSize
            memory.store(GuestAddress{driver+8},64,device);memory.store(GuestAddress{arg(6)},64,device);
            k.devices[device]={driver,device_name};return finish(status_success);
        }
        if(name=="IoDeleteDevice"){
            const auto found=k.devices.find(arg(0));if(found==k.devices.end())return finish(0);
            // 從 DRIVER_OBJECT 的裝置單向串列移除。
            auto link=found->second.driver+8;for(unsigned guard=0;guard<4096;++guard){const auto current=memory.load(GuestAddress{link},64);if(!current)break;if(current==arg(0)){memory.store(GuestAddress{link},64,memory.load(GuestAddress{current+0x10},64));break;}link=current+0x10;}
            std::erase_if(k.links,[&](const auto& item){return item.second==arg(0);});k.devices.erase(found);(void)free_heap(memory,arg(0),state);return finish(0);
        }
        if(name=="IoCreateSymbolicLink" || name=="IoDeleteSymbolicLink"){
            const auto key=link_key(read_string(arg(0)));if(key.empty() || key.find(u'\\')!=std::u16string::npos)return finish(0xc0000033U);
            if(name=="IoDeleteSymbolicLink")return finish(k.links.erase(key)?status_success:status_name_not_found);
            if(k.links.contains(key))return finish(status_name_collision);
            const auto target=fold(read_string(arg(1)));const auto device=std::find_if(k.devices.begin(),k.devices.end(),[&](const auto& d){return fold(d.second.name)==target;});
            if(device==k.devices.end())return finish(status_name_not_found);
            k.links[key]=device->first;return finish(status_success);
        }
        if(name=="IofCompleteRequest" || name=="IoCompleteRequest")return finish(0); // 同步完成（IoCompleteRequest 是語義相同的舊版 stdcall 匯出）：IoStatus 已由驅動寫入 IRP，由分派返回後讀取。
        if(name=="ExVerifySuite"){
            const auto suite=static_cast<std::uint32_t>(arg(0));
            return finish(suite<32 && ((memory.load(GuestAddress{X64ARM_SHARED_SUITE_MASK},32)>>suite)&1U));
        }
        if(name=="MmIsThisAnNtAsSystem"){
            const auto type=memory.load(GuestAddress{X64ARM_SHARED_PRODUCT_TYPE},32);
            return finish(type==2 || type==3); // 網域控制站與伺服器
        }
        if(name=="IoIsWdmVersionAvailable"){
            const auto version=((arg(0)&0xffU)<<8)|(arg(1)&0xffU);
            return finish(version<=X64ARM_WDM_VERSION);
        }
        if(name=="RtlIsNtDdiVersionAvailable" || name=="RtlIsServicePackVersionInstalled"){
            const auto version=static_cast<std::uint32_t>(arg(0));
            const auto os=version>>16;
            if(name=="RtlIsNtDdiVersionAvailable")return finish(os<=X64ARM_NT_VERSION_PAIR);
            return finish(os==X64ARM_NT_VERSION_PAIR && ((version>>8)&0xffU)<=X64ARM_NT_SERVICE_PACK);
        }
        if(name=="PsGetVersion"){
            if(arg(0))memory.store(GuestAddress{arg(0)},32,windows_version_major);
            if(arg(1))memory.store(GuestAddress{arg(1)},32,windows_version_minor);
            if(arg(2))memory.store(GuestAddress{arg(2)},32,windows_version_build);
            if(arg(3))memory.fill(GuestAddress{arg(3)},0,x86_?8:16);
            return finish(0); // free build，沒有 Service Pack 說明字串。
        }
        if(name=="SeSinglePrivilegeCheck"){
            if(!(arg(1)&255))return finish(1); // KernelMode
            initialize_tokens();return finish(runtime_.token_objects.at(effective_token_id()).has_privilege(arg(0),true)?1:0);
        }
        if(name=="KeBugCheckEx"){
            char text[160];std::snprintf(text,sizeof text,"核心驅動呼叫 KeBugCheckEx：0x%llx (0x%llx, 0x%llx, 0x%llx, 0x%llx)",static_cast<unsigned long long>(arg(0)),static_cast<unsigned long long>(arg(1)),static_cast<unsigned long long>(arg(2)),static_cast<unsigned long long>(arg(3)),static_cast<unsigned long long>(arg(4)));
            throw HostCallFault(text);
        }
        if(name=="MmGetPhysicalAddress"){
            auto address=arg(0);
            for(const auto& [base,view]:k.io_mappings){
                if(address>=base && address-base<view.size){
                    arg.return_to(state,view.physical+(address-base),true);return {};
                }
            }
            arg.return_to(state,k.physical_pages.physical(memory,address),true);return {};
        }
        if(name=="MmGetVirtualForPhysical"){
            auto physical=arg(0);
            if(auto va=k.physical_pages.virtual_address(memory,physical))return finish(va);
            for(const auto& [base,view]:k.io_mappings)
                if(physical>=view.physical && physical-view.physical<view.size)return finish(base+(physical-view.physical));
            return finish(0);
        }
        if(name=="MmBuildMdlForNonPagedPool"){
            k.physical_pages.build_nonpaged_mdl(memory,arg(0),x86_);
            return finish(0);
        }
        if(name=="MmAdvanceMdl"){
            const auto l=KernelMdlPages::layout(memory,arg(0),x86_);
            const auto it=std::find_if(k.reserved_mappings.begin(),k.reserved_mappings.end(),
                [&](const auto& item){return item.second.view.mdl==l.mdl;});
            return finish(k.mdl_pages.advance(memory,l,static_cast<std::uint32_t>(arg(1)),
                          it==k.reserved_mappings.end()?nullptr:&it->second.view));
        }
        if(name=="MmProbeAndLockPages" || name=="MmProbeAndLockSelectedPages" || name=="MmUnlockPages"){
            std::uint32_t error=0;
            try{
                k.mdl_pages.rebind(memory);
                const auto l=KernelMdlPages::layout(memory,arg(0),x86_);
                if(name=="MmUnlockPages"){
                    k.mdl_pages.unlock(memory,l);
                }else{
                    const bool selected=name=="MmProbeAndLockSelectedPages";
                    const auto mode=static_cast<std::uint8_t>(arg(selected?2:1));
                    const auto operation=arg(selected?3:2);
                    if(mode>1 || operation>2 || (selected && !arg(1)))throw std::invalid_argument("鎖頁參數無效");
                    const auto anchor=find_free_virtual_range(memory,l.span(),4096,65536,user_address_limit(),runtime_.next_virtual);
                    if(!anchor)throw std::bad_alloc();
                    const auto limit=mode?user_address_limit():(x86_?UINT64_C(1)<<32:UINT64_MAX);
                    k.mdl_pages.lock(memory,k.physical_pages,l,anchor,selected?arg(1):0,limit,
                                     operation?Access::Write:Access::Read);
                    runtime_.next_virtual=anchor+l.span();
                }
                return finish(0);
            }catch(const MemoryFault&){error=0xc0000005U;}
            catch(const std::invalid_argument&){error=0xc000000dU;}
            catch(const std::bad_alloc&){error=0xc000009aU;}
            catch(const std::system_error&){error=0xc000009aU;}
            begin_exception(state,memory,error,1,{});
            enter_user_exception(state,memory);
            return {};
        }
        if(name=="MmAllocateMappingAddress" || name=="MmAllocateMappingAddressEx"){
            const auto bytes=arg(0),limit=user_address_limit();
            const auto tag=static_cast<std::uint32_t>(arg(1));
            const auto flags=name=="MmAllocateMappingAddressEx"?arg(2):0;
            constexpr auto page=KernelPhysicalPages::page_size;
            if(!bytes || !tag || flags>1 || bytes>limit || bytes>UINT64_MAX-(page-1))return finish(0);
            const auto span=(bytes+page-1)&~(page-1);
            if(span/page>UINT32_MAX)return finish(0);
            const auto factor=flags?bytes/std::gcd(bytes,page):1;
            if(factor>limit/page)return finish(0);
            const auto base=find_free_virtual_range(memory,span,page*factor,65536,limit,runtime_.next_virtual);
            if(!base)return finish(0);
            try{
                k.reserved_mappings.emplace(base,KernelDriverState::ReservedMapping{span,tag});
                runtime_.virtual_regions.emplace(base,VirtualRegion{span,1U});
                memory.reserve_virtual_range(GuestAddress{base},span);
            }catch(const std::exception&){
                runtime_.virtual_regions.erase(base);
                k.reserved_mappings.erase(base);
                return finish(0);
            }
            runtime_.next_virtual=base+span;
            return finish(base);
        }
        if(name=="MmFreeMappingAddress"){
            const auto base=arg(0);
            auto entry=k.reserved_mappings.find(base);
            if(entry!=k.reserved_mappings.end() && entry->second.tag==arg(1) && !entry->second.view.mdl){
                memory.release_virtual_range(GuestAddress{base},entry->second.size);
                runtime_.virtual_regions.erase(base);
                k.reserved_mappings.erase(entry);
            }
            return finish(0);
        }
        if(name=="MmMapLockedPagesWithReservedMapping" || name=="MmUnmapReservedMapping"){
            const bool map=name=="MmMapLockedPagesWithReservedMapping";
            const auto address=arg(0),mdl=arg(2);
            const auto base=address&~KernelPhysicalPages::mask;
            const auto entry=map?k.reserved_mappings.find(base):
                std::find_if(k.reserved_mappings.begin(),k.reserved_mappings.end(),[&](const auto& item){
                    const auto& r=item.second;
                    return r.view.mdl==mdl && (r.data==address || r.data+r.view.advanced==address);
                });
            if(entry==k.reserved_mappings.end() || entry->second.tag!=arg(1) || !mdl)return finish(0);
            auto& range=entry->second;
            const unsigned unit=x86_?4U:8U;
            const auto bits=static_cast<std::uint8_t>(unit*8);
            const GuestAddress flags_at{mdl+unit+2},mapped_at{mdl+3*unit};
            std::uint64_t installed=0;
            std::uint64_t span=0;
            try{
                if(map && (range.view.mdl || address!=base || arg(3)>5))return finish(0);
                const auto flags=memory.load(flags_at,16);
                memory.check(flags_at,2,Access::Write);
                memory.check(mapped_at,unit,Access::Write);
                if(!map){
                    range.view.unmap(memory);
                    memory.store(mapped_at,bits,0);
                    memory.store(flags_at,16,flags&~0x221U);
                    range.data=0;
                    range.view={};
                    return finish(0);
                }
                // 已有系統映射的 MDL 不能再次映射。部分 MDL 可繼承父描述元已鎖定的頁框。
                if(!(flags&(0x02U|0x10U)) || (flags&(0x01U|0x04U)))return finish(0);
                const auto length=memory.load(GuestAddress{mdl+5*unit},32);
                const auto offset=memory.load(GuestAddress{mdl+5*unit+4},32);
                if(!length || offset>KernelPhysicalPages::mask || offset+length>range.size)return finish(0);
                span=(offset+length+KernelPhysicalPages::mask)&~KernelPhysicalPages::mask;
                if(!memory.range_available(GuestAddress{base},span))return finish(0);
                const auto l=KernelMdlPages::layout(memory,mdl,x86_);
                if(KernelMdlPages::map_frames(memory,k.physical_pages,l,base))installed=length;
                if(installed==length){
                    // Windows 在 MDL 中保存頁首，回傳值則包含 ByteOffset。
                    memory.store(mapped_at,bits,base);
                    memory.store(flags_at,16,flags|0x01U|((flags&0x10U)?0x20U:0U));
                    range.view={mdl,base,span,false};
                    range.data=base+offset;
                    return finish(range.data);
                }
            }catch(const std::exception&){
                // PFN 陣列的後段可能未提交。先前建立的別名也須一起撤銷。
            }
            if(installed)memory.discard(GuestAddress{base},span);
            return finish(0);
        }
        if(name=="MmMapIoSpace"){
            const auto physical=arg(0),size=arg(1);
            if(!size || physical>UINT64_MAX-size)return finish(0);
            if(k.physical_pages.assigned_range(physical,size)){
                auto offset=physical&KernelPhysicalPages::mask;
                if(size>UINT64_MAX-offset)return finish(0);
                auto base=find_free_virtual_range(memory,size+offset,65536,65536,user_address_limit(),runtime_.next_virtual);
                std::optional<KernelPhysicalPages::View> mapped;
                try{
                    mapped=k.physical_pages.map(memory,physical,size,base?base+offset:0);
                    if(!mapped)return finish(0);
                    const auto storage=mapped->alias?KernelDriverState::IoStorage::Alias:KernelDriverState::IoStorage::Existing;
                    k.io_mappings.emplace(mapped->address,KernelDriverState::IoView{size,physical,storage});
                }catch(const std::exception&){
                    if(mapped && mapped->alias)memory.discard(GuestAddress{mapped->address},size);
                    return finish(0);
                }
                if(mapped->alias)runtime_.next_virtual=base+offset+size;
                return finish(mapped->address);
            }
            if(size>16U*1024U*1024U)return finish(0);
            const auto bytes=physical_memory_snapshot(physical,static_cast<std::size_t>(size),memory);
            const auto address=allocate_heap(memory,size);if(!address)return finish(0);memory.write(GuestAddress{address},bytes);
            try{k.io_mappings.emplace(address,KernelDriverState::IoView{size,physical,KernelDriverState::IoStorage::Heap});}
            catch(...){(void)free_heap(memory,address,state);throw;}
            return finish(address);
        }
        if(name=="MmUnmapLockedPages"){
            const auto address=arg(0);
            const auto l=KernelMdlPages::layout(memory,arg(1),x86_);
            const auto flags=memory.load(GuestAddress{l.flags()},16);
            auto view=k.mdl_pages.find_view(l.mdl,address);
            if(view!=k.mdl_pages.views.end() && view->second.mdl==l.mdl){
                const bool user=view->second.user;
                view->second.unmap(memory);
                k.mdl_pages.views.erase(view);
                if(user)return finish(0);
            }else if((flags&4) || ((flags&16) && !(flags&32)) || !(flags&1) ||
                     memory.load(GuestAddress{l.mapped()},l.bits)!=address)return finish(0);
            memory.store(GuestAddress{l.mapped()},l.bits,0);
            memory.store(GuestAddress{l.flags()},16,flags&~0x221U);
            return finish(0);
        }
        if(name=="MmMapLockedPagesSpecifyCache"){
            // 驅動與使用者緩衝共用客體位址空間；MDL 中指標與欄位偏移隨 ABI 改變。
            const auto mdl=arg(0);
            if(!mdl)return finish(0);
            const unsigned unit=x86_?4:8;
            const auto bits=static_cast<std::uint8_t>(unit*8);
            const GuestAddress flags_at{mdl+unit+2},mapped_at{mdl+3*unit};
            const auto flags=memory.load(flags_at,16);
            const auto user=(arg(1)&255U)!=0;
            if(!user && (flags&(0x01U|0x04U)))return finish(memory.load(mapped_at,bits));
            const auto l=KernelMdlPages::layout(memory,mdl,x86_);
            const auto pfn=(flags&(2|16)) && l.length?memory.load(GuestAddress{l.pfns()},bits):0;
            if(k.mdl_pages.owns(mdl) || (pfn>=KernelPhysicalPages::first_frame && pfn<=UINT32_MAX &&
                k.physical_pages.virtual_address(memory,pfn*4096+l.offset))){
                k.mdl_pages.rebind(memory);
                const auto span=l.span();
                const auto preferred=user && arg(3)?arg(3)&~UINT64_C(65535):0;
                const auto base=find_free_virtual_range(memory,span,preferred?65536:4096,65536,user_address_limit(),
                                                        preferred?preferred:runtime_.next_virtual);
                if(base && (!preferred || base==preferred)){
                    const auto data=k.mdl_pages.map_view(memory,k.physical_pages,l,base,user,(arg(5)&0x40000000U)!=0);
                    if(data){runtime_.next_virtual=base+span;return finish(data);}
                }
                if(user){
                    begin_exception(state,memory,0xc000009aU,1,{});
                    enter_user_exception(state,memory);
                    return {};
                }
                if(arg(4))throw HostCallFault("無法映射已鎖定的實體頁");
                return finish(0);
            }
            if(flags&(0x01U|0x04U))return finish(memory.load(mapped_at,bits));
            const auto start=memory.load(GuestAddress{mdl+4*unit},bits);
            const auto count=memory.load(GuestAddress{mdl+5*unit},32);
            const auto offset=memory.load(GuestAddress{mdl+5*unit+4},32);
            const auto address=start+offset;
            bool available=start && address>=start && (!x86_ || address<=UINT32_MAX);
            if(available && count){
                try{memory.check(GuestAddress{address},count,Access::Read);}
                catch(const MemoryFault&){available=false;}
            }
            if(!available){
                if(arg(4))throw HostCallFault("無法建立核心 MDL 的客體位址映射");
                return finish(0);
            }
            memory.store(mapped_at,bits,address);
            memory.store(flags_at,16,flags|0x01U|((flags&0x10U)?0x20U:0U));
            return finish(address);
        }
        if(name=="MmUnmapIoSpace"){
            auto [begin,end]=k.io_mappings.equal_range(arg(0));
            auto at=std::find_if(begin,end,[&](const auto& item){return item.second.size==arg(1);});
            if(at!=end){
                if(at->second.storage==KernelDriverState::IoStorage::Alias)memory.discard(GuestAddress{at->first},at->second.size);
                else if(at->second.storage==KernelDriverState::IoStorage::Heap)(void)free_heap(memory,at->first,state);
                k.io_mappings.erase(at);
            }
            return finish(0);
        }
        if(name.starts_with("ExAllocatePool") || name.starts_with("FsRtlAllocatePool")) {
            const auto tag = service.arguments >= 3 ? static_cast<std::uint32_t>(arg(2)) : 0x656e6f4eU;
            const auto priority = service.arguments == 4 ? static_cast<std::uint32_t>(arg(3)) : 16U;
            const auto request = KernelPoolRequest::decode(name,arg(0),tag,priority,x86_);
            const auto bytes = arg(1);
            const bool valid = request.valid && (!request.modern || bytes);
            std::uint64_t pointer = 0;
            if (valid) {
                try {
                    pointer = allocate_kernel_pool(memory,request,std::max<std::uint64_t>(bytes,1),tag);
                } catch (const std::bad_alloc&) {
                } catch (const std::system_error&) {
                }
            }
            if (pointer || !request.raise) return finish(pointer);
            begin_exception(state,memory,valid ? 0xc000009aU : 0xc000000dU,1,{});
            enter_user_exception(state,memory);
            return {};
        }
        if(name=="ExQueryPoolBlockSize") {
            const auto pointer = arg(0);
            try {
                const auto stamp = (pointer & 4095) ? memory.load(GuestAddress{pointer-4},32) : 4096U;
                memory.store(GuestAddress{arg(1)},8,stamp>>31);
                return finish(stamp & 0x7fffffffU);
            } catch (const MemoryFault& fault) {
                const std::array<std::uint64_t,2> info{fault.access==Access::Write ? 1U : 0U,fault.address.value};
                begin_exception(state,memory,0xc0000005U,0,info);
                enter_user_exception(state,memory);
                return {};
            }
        }
        if(name.starts_with("ExFreePool") || name=="NdisFreeMemory") {
            const auto pointer = arg(0);
            const auto tag = name=="ExFreePoolWithTag" ? static_cast<std::uint32_t>(arg(1)) : 0U;
            if(pointer && !k.pool.release(memory,pointer,tag)) (void)free_heap(memory,pointer,state);
            return finish(0);
        }
        if(name=="KeGetCurrentIrql")return finish(0); // PASSIVE_LEVEL：IRP 分派與 DriverEntry 皆在呼叫端執行緒。
        if(name=="DbgPrint"){std::fprintf(stderr,"[kernel] DbgPrint %s\n",read_ansi(memory,arg(0),1024).c_str());return finish(0);}
        if(name.starts_with("HalGetBusData") || name.starts_with("HalSetBusData")){
            const bool set=name.starts_with("HalSet");const auto type=static_cast<std::uint32_t>(arg(0)),bus=static_cast<std::uint32_t>(arg(1)),slot=static_cast<std::uint32_t>(arg(2));
            const auto buffer=arg(3);const bool by_offset=name.ends_with("ByOffset");
            const auto offset=by_offset?static_cast<std::uint32_t>(arg(4)):0U;
            const auto length=static_cast<std::uint32_t>(arg(by_offset?5:4));
            if(type!=4 || bus>255 || offset>=256 || !buffer)return finish(0); // 只有 PCIConfiguration。
            const auto device=slot&31U,function=(slot>>5)&7U;const auto count=std::min<std::uint32_t>(length,256-offset);
            if(pci_config_read(bus,device,function,0,2)==0xffffU){
                // 空插槽：Windows 回傳 2 並在 VendorID 填入 PCI_INVALID_VENDORID。
                if(set)return finish(0);if(offset==0 && count>=2){memory.store(GuestAddress{buffer},16,0xffff);return finish(2);}return finish(0);
            }
            if(set)return finish(count);
            for(std::uint32_t i=0;i<count;++i)memory.store(GuestAddress{buffer+i},8,pci_config_read(bus,device,function,offset+i,1));return finish(count);
        }
        if(name=="KeStallExecutionProcessor"){std::this_thread::sleep_for(std::chrono::microseconds(std::min<std::uint64_t>(static_cast<std::uint32_t>(arg(0)),1000000)));sync_kernel_shared_data(memory,true);return finish(0);}

    }catch(const MemoryFault&){return finish(0xc0000005U);}
    throw HostCallFault("尚未實作此核心模式 API");
}
std::vector<std::uint8_t> WindowsServices::physical_memory_snapshot(std::uint64_t physical,std::size_t size,GuestMemory& memory){
    // 實體位址空間：0–0x9FFFF 為一般記憶體（讀回 0），E0000–FFFFF 為 BIOS 區段，含 SMBIOS 3.0／2.1 進入點與結構表；
    // 其他未建模範圍如同無裝置回應的匯流排讀回全 1。
    std::vector<std::uint8_t> bytes(size,0xff);
    static thread_local std::vector<std::uint8_t> bios;bios.assign(0x20000,0);
    const auto info=filesystem_.information("C:\\");
    const auto raw=virtual_firmware::smbios(memory.processor_count(),installed_physical_memory(memory),info.metadata.id^(info.metadata.device<<32),guest_processor_information(memory),visible_processors(runtime_.processor_count,x86_).slots);
    if(raw.size()>8 && raw.size()-8<=0x10000){
        const auto table=std::span(raw).subspan(8);const std::uint64_t table_address=0xe0000,entry=0xf0000;
        std::copy(table.begin(),table.end(),bios.begin());
        const auto put=[&](std::size_t at,std::uint64_t value,unsigned width){for(unsigned i=0;i<width;++i)bios[at+i]=static_cast<std::uint8_t>(value>>(i*8));};
        const auto checksum=[&](std::size_t at,std::size_t length,std::size_t field){std::uint8_t sum=0;for(std::size_t i=0;i<length;++i)if(at+i!=field)sum=static_cast<std::uint8_t>(sum+bios[at+i]);bios[field]=static_cast<std::uint8_t>(0x100-sum);};
        auto at=static_cast<std::size_t>(entry-0xe0000);const auto major=raw[1],minor=raw[2];
        // SMBIOS 3.0 64 位進入點。
        for(unsigned i=0;i<5;++i)bios[at+i]=static_cast<std::uint8_t>("_SM3_"[i]);bios[at+6]=0x18;bios[at+7]=major;bios[at+8]=minor;bios[at+9]=raw[3];bios[at+10]=1;
        put(at+12,table.size(),4);put(at+16,table_address,8);checksum(at,0x18,at+5);
        // SMBIOS 2.1 32 位進入點與 _DMI_ 中間結構，提供只認舊格式的工具。
        at+=0x20;for(unsigned i=0;i<4;++i)bios[at+i]=static_cast<std::uint8_t>("_SM_"[i]);bios[at+5]=0x1f;bios[at+6]=major;bios[at+7]=minor;
        std::uint16_t largest=0;std::uint16_t structures=0;
        for(std::size_t p=0;p+4<=table.size();){const auto length=table[p+1];std::size_t end=p+length;while(end+1<table.size() && (table[end] || table[end+1]))++end;end+=2;largest=std::max<std::uint16_t>(largest,static_cast<std::uint16_t>(end-p));++structures;if(table[p]==127)break;p=end;}
        put(at+8,largest,2);for(unsigned i=0;i<5;++i)bios[at+0x10+i]=static_cast<std::uint8_t>("_DMI_"[i]);put(at+0x16,table.size(),2);put(at+0x18,table_address,4);put(at+0x1c,structures,2);
        bios[at+0x1e]=static_cast<std::uint8_t>(((major&15)<<4)|(minor&15));checksum(at+0x10,0x0f,at+0x15);checksum(at,0x1f,at+4);
    }
    for(std::size_t i=0;i<size;++i){
        const auto address=physical+i;
        if(address<0xa0000)bytes[i]=0;
        else if(address>=0xe0000 && address<0x100000)bytes[i]=bios[static_cast<std::size_t>(address-0xe0000)];
    }
    return bytes;
}
bool WindowsServices::emulate_kernel_instruction(GuestState& state,GuestMemory& memory){
    if(!kernel_ || x86_)return false;auto& k=kernel_state();
    const auto rip=state.rip.value;
    const bool in_driver=std::any_of(k.drivers.begin(),k.drivers.end(),[&](const auto& d){return d.second.image && rip>=d.second.image && rip-d.second.image<d.second.image_size;});
    if(!in_driver)return false;
    std::array<std::uint8_t,15> code{};std::size_t length=0;
    try{for(;length<code.size();++length)code[length]=static_cast<std::uint8_t>(memory.load(GuestAddress{rip+length},8));}catch(const MemoryFault&){}
    std::size_t at=0;bool operand16=false;std::uint8_t rex=0;
    while(at<length && (code[at]==0x66 || (code[at]>=0x40 && code[at]<=0x4f))){if(code[at]==0x66)operand16=true;else rex=code[at];++at;}
    if(at>=length)return false;
    const auto op=code[at];
    const auto rax=state.reg(Gpr::Rax);
    const auto port_width=[&](bool byte){return byte?1U:operand16?2U:4U;};
    const auto store_result=[&](unsigned width,std::uint32_t value){
        if(width==4)state.reg(Gpr::Rax)=value; // 32 位寫入清除上半部。
        else if(width==2)state.reg(Gpr::Rax)=(rax&~std::uint64_t{0xffff})|value;
        else state.reg(Gpr::Rax)=(rax&~std::uint64_t{0xff})|value;
    };
    const auto dx=static_cast<std::uint16_t>(state.reg(Gpr::Rdx));
    std::size_t size=0;
    if(op==0xe4 || op==0xe5){if(at+1>=length)return false;store_result(port_width(op==0xe4),k.read_port(code[at+1],port_width(op==0xe4)));size=at+2;}
    else if(op==0xec || op==0xed){store_result(port_width(op==0xec),k.read_port(dx,port_width(op==0xec)));size=at+1;}
    else if(op==0xe6 || op==0xe7){if(at+1>=length)return false;k.write_port(code[at+1],port_width(op==0xe6),static_cast<std::uint32_t>(rax));size=at+2;}
    else if(op==0xee || op==0xef){k.write_port(dx,port_width(op==0xee),static_cast<std::uint32_t>(rax));size=at+1;}
    else if(op==0xfa || op==0xfb){size=at+1;} // CLI／STI：驅動在呼叫端執行緒以 PASSIVE_LEVEL 執行，不改變宿主中斷。
    else if(op==0x0f && at+1<length && (code[at+1]==0x09 || code[at+1]==0x08)){size=at+2;} // WBINVD／INVD：宿主快取一致。
    else if(op==0x0f && at+2<length && code[at+1]==0x20 && (code[at+2]&0xc0U)==0xc0U && ((code[at+2]>>3)&7U)==0 && (rex&4U)){
        // MOV r64, CR8（REX.R 選 CR8）：回報 PASSIVE_LEVEL。
        const auto reg=static_cast<unsigned>(code[at+2]&7U)+((rex&1U)?8U:0U);state.reg(static_cast<Gpr>(reg))=0;size=at+3;
    }
    else return false; // RDMSR／WRMSR 等：虛擬 CPU 的 CPUID 未宣告 MSR，維持 #GP 交給驅動的例外處理。
    sync_kernel_shared_data(memory,true);state.rip=GuestAddress{rip+size};return true;
}
bool WindowsServices::kernel_device_path(std::u16string_view path) const{
    if(!kernel_)return false;const auto key=link_key(path);
    if(kernel_->links.contains(key))return true;
    const auto folded=fold(path);
    for(const std::u16string_view prefix:{u"\\\\.\\globalroot",u"\\\\?\\globalroot"})if(folded.starts_with(prefix)){const auto device=folded.substr(prefix.size());
        return std::any_of(kernel_->devices.begin(),kernel_->devices.end(),[&](const auto& d){return fold(d.second.name)==device;});}
    return false;
}
bool WindowsServices::kernel_device_handle(std::uint64_t handle) const{return kernel_ && kernel_->files.contains(handle);}
void WindowsServices::append_kernel_device_handles(std::vector<std::uint64_t>& handles)const{
    if(kernel_)for(const auto& [handle,item]:kernel_->files){(void)item;handles.push_back(handle);}
}
std::optional<WindowsServices::ObjectMetadata> WindowsServices::kernel_device_metadata(std::uint64_t handle)const{
    if(!kernel_device_handle(handle))return {};const auto& file=kernel_->files.at(handle);
    ObjectMetadata out;out.access=file.access;out.handles=1;out.pointers=1;out.identity=file.file_object;return out;
}
std::uint64_t WindowsServices::kernel_irp(GuestMemory& memory,std::uint8_t major,std::uint64_t device,std::uint64_t file_object,std::uint64_t pfn_bytes){
    const auto thread=current_kernel_thread(memory);
    const auto block=allocate_heap(memory,irp_size+stack_size+mdl_size+security_context_size+pfn_bytes);if(!block)throw std::bad_alloc();
    memory.fill(GuestAddress{block},0,static_cast<std::size_t>(irp_size+stack_size+mdl_size+security_context_size+pfn_bytes));
    const auto stack=block+irp_size;
    memory.store(GuestAddress{block},16,6);memory.store(GuestAddress{block+2},16,static_cast<std::uint16_t>(irp_size+stack_size));
    memory.store(GuestAddress{block+0x40},8,1); // RequestorMode=UserMode
    memory.store(GuestAddress{block+0x42},8,1);memory.store(GuestAddress{block+0x43},8,1); // StackCount／CurrentLocation
    memory.store(GuestAddress{block+0xb8},64,stack);memory.store(GuestAddress{block+0xc0},64,file_object);
    memory.store(GuestAddress{stack},8,major);memory.store(GuestAddress{stack+0x28},64,device);memory.store(GuestAddress{stack+0x30},64,file_object);
    memory.store(GuestAddress{block+KI_IRP64_THREAD},64,thread);
    auto& k=kernel_state();
    try {k.irp_threads.emplace(block,threads_.current);}
    catch (...) {(void)free_heap(memory,block,GuestState{});throw;}
    ++k.thread_objects.at(threads_.current).irps;
    return block;
}
std::uint64_t WindowsServices::kernel_dispatch(GuestMemory& memory,std::uint64_t device,std::uint8_t major){
    const auto driver=memory.load(GuestAddress{device+8},64);return memory.load(GuestAddress{driver+0x70+std::uint64_t{major}*8},64);
}
std::optional<std::uint32_t> WindowsServices::start_kernel_driver(GuestState& state,GuestMemory& memory,const std::u16string& service,const std::u16string& image_path){
    // 失敗時依原始入口的描述決定 x86 堆疊清理量（StartService 為 @12；與成功路徑的 complete_call 相同）。
    const auto fail=[&](std::uint32_t error){last_error_=error;complete_call(state,memory,0);return std::optional<std::uint32_t>{};};
    // 32 位程序無法承載 x64 核心映像；真實系統的核心在獨立位址空間執行。
    if(x86_)return fail(50);
    auto& k=kernel_state();
    if(const auto found=k.drivers.find(fold(service));found!=k.drivers.end() && found->second.running)return fail(1056);
    // ImagePath：\??\C:\x.sys、\SystemRoot\...、System32\drivers\x.sys 或一般 Win32 路徑。
    auto path=image_path;const auto folded=fold(path);
    if(folded.starts_with(u"\\??\\"))path.erase(0,4);
    else if(folded.starts_with(u"\\systemroot\\"))path=u"C:\\Windows\\"+path.substr(12);
    else if(folded.starts_with(u"system32\\"))path=u"C:\\Windows\\"+path;
    const auto [image,load_error]=load_kernel_image(memory,path);if(load_error)return fail(load_error==126?2U:load_error);
    const auto module=runtime_.loaded_modules.find(image);if(module==runtime_.loaded_modules.end() || !module->second.image.entry)return fail(193);
    // DRIVER_OBJECT、DRIVER_EXTENSION 與 RegistryPath／DriverName 字串置於同一配置。
    const std::u16string registry=u"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\"+service,driver_name=u"\\Driver\\"+service;
    const auto strings=driver_object_size+0x40;const auto total=strings+(registry.size()+driver_name.size()+2)*2+32;
    const auto object=allocate_heap(memory,total);if(!object)return fail(8);memory.fill(GuestAddress{object},0,static_cast<std::size_t>(total));
    const auto extension=object+driver_object_size,registry_text=object+strings,driver_text=registry_text+(registry.size()+1)*2,registry_string=driver_text+(driver_name.size()+1)*2;
    for(std::size_t i=0;i<registry.size();++i)memory.store(GuestAddress{registry_text+i*2},16,registry[i]);
    for(std::size_t i=0;i<driver_name.size();++i)memory.store(GuestAddress{driver_text+i*2},16,driver_name[i]);
    const auto unicode=[&](std::uint64_t at,std::uint64_t text,std::size_t length){memory.store(GuestAddress{at},16,length*2);memory.store(GuestAddress{at+2},16,length*2+2);memory.store(GuestAddress{at+8},64,text);};
    memory.store(GuestAddress{object},16,4);memory.store(GuestAddress{object+2},16,static_cast<std::uint16_t>(driver_object_size));
    memory.store(GuestAddress{object+0x18},64,image);memory.store(GuestAddress{object+0x20},32,static_cast<std::uint32_t>(module->second.image.size));
    memory.store(GuestAddress{object+0x30},64,extension);unicode(object+0x38,driver_text,driver_name.size());memory.store(GuestAddress{object+0x58},64,module->second.image.entry);
    memory.store(GuestAddress{extension},64,object);unicode(extension+0x18,registry_text+(registry.size()-service.size())*2,service.size());
    unicode(registry_string,registry_text,registry.size());
    // 預設分派為 IopInvalidDeviceRequest：未設定的主要功能回傳 STATUS_INVALID_DEVICE_REQUEST。
    k.drivers[fold(service)]=KernelDriverState::Driver{service,image,module->second.image.size,object,0,false};
    const auto id=k.next_request++;auto& request=k.requests[id];request.kind=KernelDriverState::Request::Kind::Entry;request.service=service;request.driver=object;
    sync_kernel_shared_data(memory);
    start_callbacks(state,memory,{{module->second.image.entry,{object,registry_string}}},Continuation::KernelRequest,id);return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::stop_kernel_driver(GuestState& state,GuestMemory& memory,const std::u16string& service,std::uint64_t status_output){
    // ControlService 為 @12、ControlServiceEx 為 @16：依原始入口的描述清理堆疊。
    const auto fail=[&](std::uint32_t error){last_error_=error;complete_call(state,memory,0);return std::optional<std::uint32_t>{};};
    if(!kernel_)return fail(1062);auto& k=kernel_state();const auto found=k.drivers.find(fold(service));if(found==k.drivers.end() || !found->second.running)return fail(1062);
    const auto unload=memory.load(GuestAddress{found->second.object+0x68},64);if(!unload)return fail(1052); // 沒有 DriverUnload 的驅動不可停止。
    if(std::any_of(k.files.begin(),k.files.end(),[&](const auto& f){return k.devices.contains(f.second.device) && k.devices.at(f.second.device).driver==found->second.object;}))return fail(1061); // 仍有開啟的裝置 handle。
    const auto id=k.next_request++;auto& request=k.requests[id];request.kind=KernelDriverState::Request::Kind::Unload;request.service=service;request.driver=found->second.object;request.output=status_output;
    sync_kernel_shared_data(memory);
    start_callbacks(state,memory,{{unload,{found->second.object}}},Continuation::KernelRequest,id);return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::open_kernel_device(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,std::u16string_view path,const FileOpenArguments& values){
    auto& k=kernel_state();const WindowsCall call(state,memory,service);
    const auto invalid=[&](std::uint32_t error){last_error_=error;call.return_to(state,UINT64_MAX);return std::optional<std::uint32_t>{};};
    // Win32 處置值轉為 NT CreateDisposition（FILE_CREATE、FILE_OVERWRITE_IF、FILE_OPEN、FILE_OPEN_IF、FILE_OVERWRITE）。
    constexpr std::array<std::uint32_t,6> dispositions{0,2,5,1,3,4};const auto disposition=static_cast<std::uint32_t>(values[4]);if(disposition<1 || disposition>5)return invalid(87);
    std::uint64_t device=0;
    if(const auto link=k.links.find(link_key(path));link!=k.links.end())device=link->second;
    else {const auto folded=fold(path);for(const auto& [address,info]:k.devices)if(folded.ends_with(fold(info.name)))device=address;}
    if(!device)return invalid(2);
    const auto file_object=allocate_heap(memory,file_object_size);if(!file_object)return invalid(8);
    memory.fill(GuestAddress{file_object},0,file_object_size);memory.store(GuestAddress{file_object},16,5);memory.store(GuestAddress{file_object+2},16,file_object_size);memory.store(GuestAddress{file_object+8},64,device);
    const auto irp=kernel_irp(memory,0,device,file_object);const auto stack=irp+irp_size,security=irp+irp_size+stack_size+mdl_size;
    memory.store(GuestAddress{security+0x10},32,static_cast<std::uint32_t>(values[1]));memory.store(GuestAddress{stack+8},64,security);
    memory.store(GuestAddress{stack+0x10},32,(dispositions[disposition]<<24)|static_cast<std::uint32_t>(values[5]&0xffffffU));memory.store(GuestAddress{stack+0x1a},16,static_cast<std::uint16_t>(values[2]));
    const auto handle=runtime_.allocate_wait_handle();
    const auto id=k.next_request++;auto& request=k.requests[id];request.kind=KernelDriverState::Request::Kind::Create;request.handle=handle;request.device=device;request.file_object=file_object;request.irps={irp};
    request.access=security::mapped_access(static_cast<std::uint32_t>(values[1]),{0x120089U,0x120116U,0x1200a0U,0x1f01ffU});
    const auto dispatch=kernel_dispatch(memory,device,0);
    if(!dispatch){memory.store(GuestAddress{irp+0x30},32,status_invalid_device_request);return resume_kernel_request(state,memory,id,status_invalid_device_request);}
    sync_kernel_shared_data(memory);
    start_callbacks(state,memory,{{dispatch,{device,irp}}},Continuation::KernelRequest,id);return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::invoke_kernel_device_io(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    auto& k=kernel_state();const WindowsCall arg(state,memory,service);const bool nt=service.symbol=="NtDeviceIoControlFile";
    const auto file=k.files.at(arg(0));
    if(service.symbol!="DeviceIoControl" && !nt){
        // 驅動裝置只支援 IOCTL；讀寫與檔案資訊查詢回報裝置不支援。
        last_error_=1;arg.return_to(state,service.symbol.starts_with("Nt")?status_invalid_device_request:0);return std::nullopt;
    }
    const auto code=static_cast<std::uint32_t>(arg(nt?5:1));const auto input=arg(nt?6:2),output=arg(nt?8:4);
    const auto input_size=static_cast<std::uint32_t>(arg(nt?7:3)),output_size=static_cast<std::uint32_t>(arg(nt?9:5));
    const auto fail=[&](std::uint32_t error){last_error_=error;arg.return_to(state,nt?0xc000000dU:0U);return std::optional<std::uint32_t>{};};
    if(!nt && !arg(6) && !arg(7))return fail(87);if((input_size && !input) || (output_size && !output))return fail(998);
    const auto method=code&3U;
    const bool direct=(method==1 || method==2) && output_size;
    if(direct){
        try{memory.check(GuestAddress{output},output_size,Access::Read);
            if(method==2)memory.check(GuestAddress{output},output_size,Access::Write);}
        catch(const MemoryFault&){return fail(998);}
    }
    const auto pfn_bytes=direct?(((output&4095U)+output_size+4095U)>>12)*8:0;
    const auto irp=kernel_irp(memory,0xe,file.device,file.file_object,pfn_bytes);const auto stack=irp+irp_size;
    const auto id=k.next_request++;auto& request=k.requests[id];request.kind=KernelDriverState::Request::Kind::Control;request.irps={irp};request.nt=nt;
    request.output=output;request.output_size=output_size;request.code=code;request.device=file.device;
    if(nt){request.iosb=arg(4);request.event=arg(1);}else{request.returned=arg(6);request.overlapped=arg(7);}
    std::uint64_t system_buffer=0;
    if(method!=3){
        // METHOD_BUFFERED 以 max(輸入, 輸出) 系統緩衝；DIRECT 只複製輸入，輸出由 MDL 描述使用者緩衝。
        const auto size=method==0?std::max(input_size,output_size):input_size;
        if(size){system_buffer=allocate_heap(memory,size);if(!system_buffer){k.requests.erase(id);release_kernel_irp(memory,irp,state);return fail(8);}
            memory.fill(GuestAddress{system_buffer},0,size);if(input_size){std::vector<std::uint8_t> bytes(input_size);memory.read(GuestAddress{input},bytes);memory.write(GuestAddress{system_buffer},bytes);}}
        if(method!=0 && output_size){
            const auto mdl=irp+irp_size+stack_size;memory.store(GuestAddress{mdl+8},16,mdl_size+pfn_bytes);
            memory.store(GuestAddress{mdl+0x20},64,output&~UINT64_C(4095));
            memory.store(GuestAddress{mdl+0x28},32,output_size);
            memory.store(GuestAddress{mdl+0x2c},32,output&4095);
            const auto l=KernelMdlPages::layout(memory,mdl,false);
            try{
                k.mdl_pages.rebind(memory);
                const auto anchor=find_free_virtual_range(memory,l.span(),4096,65536,user_address_limit(),runtime_.next_virtual);
                if(!anchor)throw std::bad_alloc();
                k.mdl_pages.lock(memory,k.physical_pages,l,anchor,0,user_address_limit(),method==2?Access::Write:Access::Read);
                const auto view=find_free_virtual_range(memory,l.span(),4096,65536,user_address_limit(),anchor+l.span());
                if(!k.mdl_pages.map_view(memory,k.physical_pages,l,view,false,false))throw std::bad_alloc();
                runtime_.next_virtual=view+l.span();
                request.direct_mdl=mdl;
            }catch(const std::exception& error){
                if(k.mdl_pages.owns(mdl))k.mdl_pages.unlock(memory,l);
                if(system_buffer)(void)free_heap(memory,system_buffer,state);
                k.requests.erase(id);
                release_kernel_irp(memory,irp,state);
                return fail(dynamic_cast<const MemoryFault*>(&error)?998:8);
            }
            memory.store(GuestAddress{irp+8},64,mdl);
        }
    }else memory.store(GuestAddress{stack+0x20},64,input);
    request.system_buffer=system_buffer;memory.store(GuestAddress{irp+0x18},64,system_buffer);memory.store(GuestAddress{irp+0x70},64,method==3 || method==0?output:0);
    memory.store(GuestAddress{stack+8},32,output_size);memory.store(GuestAddress{stack+0x10},32,input_size);memory.store(GuestAddress{stack+0x18},32,code);
    const auto dispatch=kernel_dispatch(memory,file.device,0xe);
    if(!dispatch){memory.store(GuestAddress{irp+0x30},32,status_invalid_device_request);return resume_kernel_request(state,memory,id,status_invalid_device_request);}
    sync_kernel_shared_data(memory);
    start_callbacks(state,memory,{{dispatch,{file.device,irp}}},Continuation::KernelRequest,id);return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::close_kernel_device(GuestState& state,GuestMemory& memory,std::uint64_t handle){
    auto& k=kernel_state();const auto file=k.files.at(handle);k.files.erase(handle);
    const auto id=k.next_request++;auto& request=k.requests[id];request.kind=KernelDriverState::Request::Kind::Close;request.file_object=file.file_object;request.device=file.device;
    std::vector<GuestCallback> calls;
    for(const std::uint8_t major:{std::uint8_t{0x12},std::uint8_t{2}}){
        const auto dispatch=kernel_dispatch(memory,file.device,major);const auto irp=kernel_irp(memory,major,file.device,file.file_object);request.irps.push_back(irp);
        if(dispatch)calls.push_back({dispatch,{file.device,irp}});
    }
    if(calls.empty())return resume_kernel_request(state,memory,id,0);
    sync_kernel_shared_data(memory);
    start_callbacks(state,memory,std::move(calls),Continuation::KernelRequest,id);return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::resume_kernel_request(GuestState& state,GuestMemory& memory,std::uint64_t id,std::uint64_t value){
    auto& k=kernel_state();auto request=std::move(k.requests.at(id));k.requests.erase(id);
    const auto status=static_cast<std::uint32_t>(value);
    const auto dos=[&](std::uint32_t code){return static_cast<std::uint32_t>(nested_service(state,memory,"ntdll.dll","RtlNtStatusToDosError",{code}));};
    const auto release=[&]{
        if(request.direct_mdl && k.mdl_pages.owns(request.direct_mdl))
            k.mdl_pages.unlock(memory,KernelMdlPages::layout(memory,request.direct_mdl,false));
        for(const auto irp:request.irps)release_kernel_irp(memory,irp,state);
        if(request.system_buffer)(void)free_heap(memory,request.system_buffer,state);
    };
    using Kind=KernelDriverState::Request::Kind;
    if(request.kind==Kind::Entry || request.kind==Kind::Unload){
        auto& driver=k.drivers.at(fold(request.service));const bool entry=request.kind==Kind::Entry;const bool ok=!entry || nt_success(status);
        if(ok){driver.running=entry;driver.unload=memory.load(GuestAddress{request.driver+0x68},64);}
        if(!driver.running){
            // 失敗或已卸載：移除裝置、連結並釋放映像。
            for(auto it=k.devices.begin();it!=k.devices.end();){if(it->second.driver==request.driver){const auto device=it->first;std::erase_if(k.links,[&](const auto& item){return item.second==device;});(void)free_heap(memory,device,state);it=k.devices.erase(it);}else ++it;}
            const auto image=driver.image;(void)free_heap(memory,request.driver,state);k.drivers.erase(fold(request.service));unmap_module(memory,image);
        }
        // 共享程序紀錄的 kernel_drivers_active：其他程序列舉核心模組時，據此決定要不要向本程序查詢。
        publish_process_information();
        {
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_);
            if(!transaction.error)if(const auto record=runtime_.registry.keys.find(gs::path(request.service));record!=runtime_.registry.keys.end()){
                const auto owner=process_identity::query(process_id()).identity;
                gs::put_number(record->second,u"x64arm_pid",owner.pid);gs::put_number(record->second,u"x64arm_birth",owner.birth,true);
                const std::uint32_t accepted=ok && entry && memory.load(GuestAddress{request.driver+0x68},64)?1U:0U;
                gs::put_status(record->second,std::array<std::uint32_t,7>{1,ok && entry?4U:1U,accepted,ok?0U:dos(status),ok?0U:status,0,0});(void)gs::commit(runtime_.registry,transaction);
            }
        }
        if(!ok)last_error_=dos(status);
        // ControlService(STOP) 回填停止後的 SERVICE_STATUS。
        if(!entry && request.output){const std::array<std::uint32_t,7> words{1,1,0,0,0,0,0};for(unsigned i=0;i<7;++i)memory.store(GuestAddress{request.output+i*4},32,words[i]);}
        complete_call(state,memory,ok?1:0);return std::nullopt;
    }
    if(request.kind==Kind::Create){
        const auto irp_status=static_cast<std::uint32_t>(memory.load(GuestAddress{request.irps[0]+0x30},32));const auto result=status==status_pending?irp_status:status;
        release();
        if(!nt_success(result)){(void)free_heap(memory,request.file_object,state);last_error_=dos(result);complete_call(state,memory,UINT64_MAX);return std::nullopt;}
        k.files[request.handle]={request.device,request.file_object,request.access};complete_call(state,memory,request.handle);return std::nullopt;
    }
    if(request.kind==Kind::Close){release();(void)free_heap(memory,request.file_object,state);complete_call(state,memory,1);return std::nullopt;}
    const auto irp=request.irps[0];
    const auto irp_status=static_cast<std::uint32_t>(memory.load(GuestAddress{irp+0x30},32));const auto information=memory.load(GuestAddress{irp+0x38},64);
    // 同步驅動在返回前完成 IRP；仍為 STATUS_PENDING 表示需要非同步完成，目前宿主不排程。
    const auto result=status==status_pending?(irp_status==status_pending?0xc00000bbU:irp_status):status;
    const auto method=request.code&3U;std::uint64_t transferred=method==0?std::min<std::uint64_t>(information,request.output_size):information;
    if(method==0 && request.output && transferred && (nt_success(result) || result==0x80000005U)){
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(transferred));memory.read(GuestAddress{request.system_buffer},bytes);memory.write(GuestAddress{request.output},bytes);
    }
    if(!nt_success(result) && result!=0x80000005U)transferred=0;
    release();
    if(request.nt){
        if(request.iosb){memory.store(GuestAddress{request.iosb},64,result);memory.store(GuestAddress{request.iosb+8},64,transferred);}
        if(request.event)(void)nested_service(state,memory,"kernel32.dll","SetEvent",{request.event});
        complete_call(state,memory,result);return std::nullopt;
    }
    if(request.returned)memory.store(GuestAddress{request.returned},32,transferred);
    if(request.overlapped){memory.store(GuestAddress{request.overlapped},64,result);memory.store(GuestAddress{request.overlapped+8},64,transferred);
        if(const auto event=memory.load(GuestAddress{request.overlapped+24},64))(void)nested_service(state,memory,"kernel32.dll","SetEvent",{event});}
    if(!nt_success(result))last_error_=dos(result);
    complete_call(state,memory,nt_success(result)?1:0);return std::nullopt;
}
}
