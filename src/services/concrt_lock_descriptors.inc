// Concrt 鎖與輔助（concrt140；msvcr100／110／120 與 msvcp100／110／120 的同名匯出經提供者對應共用）：
// reader_writer_lock（含 scoped_lock／scoped_lock_read）、event、_NonReentrantBlockingLock／_ReentrantBlockingLock、
// _NonReentrantPPLLock／_ReentrantPPLLock（含 _Scoped_lock）、_ReaderWriterLock、_SpinWait<0>／<1>、_SpinCount、
// Context／_Context 的讓出、Alloc／Free、wait 與 _GetConcurrency。x86 成員為 thiscall（this 在 ECX），靜態函式為 cdecl。
{"concrt140.dll","??0reader_writer_lock@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0reader_writer_lock@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??1reader_writer_lock@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??1reader_writer_lock@Concurrency@@QAE@XZ",0},
{"concrt140.dll","?lock@reader_writer_lock@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?lock@reader_writer_lock@Concurrency@@QAEXXZ",0},
{"concrt140.dll","?lock_read@reader_writer_lock@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?lock_read@reader_writer_lock@Concurrency@@QAEXXZ",0},
{"concrt140.dll","?try_lock@reader_writer_lock@Concurrency@@QEAA_NXZ",1},{"concrt140.dll","?try_lock@reader_writer_lock@Concurrency@@QAE_NXZ",0},
{"concrt140.dll","?try_lock_read@reader_writer_lock@Concurrency@@QEAA_NXZ",1},{"concrt140.dll","?try_lock_read@reader_writer_lock@Concurrency@@QAE_NXZ",0},
{"concrt140.dll","?unlock@reader_writer_lock@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?unlock@reader_writer_lock@Concurrency@@QAEXXZ",0},
{"concrt140.dll","??0scoped_lock@reader_writer_lock@Concurrency@@QEAA@AEAV12@@Z",2},{"concrt140.dll","??0scoped_lock@reader_writer_lock@Concurrency@@QAE@AAV12@@Z",1},
{"concrt140.dll","??1scoped_lock@reader_writer_lock@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??1scoped_lock@reader_writer_lock@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0scoped_lock_read@reader_writer_lock@Concurrency@@QEAA@AEAV12@@Z",2},{"concrt140.dll","??0scoped_lock_read@reader_writer_lock@Concurrency@@QAE@AAV12@@Z",1},
{"concrt140.dll","??1scoped_lock_read@reader_writer_lock@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??1scoped_lock_read@reader_writer_lock@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0event@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0event@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??1event@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??1event@Concurrency@@QAE@XZ",0},
{"concrt140.dll","?set@event@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?set@event@Concurrency@@QAEXXZ",0},
{"concrt140.dll","?reset@event@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?reset@event@Concurrency@@QAEXXZ",0},
{"concrt140.dll","?wait@event@Concurrency@@QEAA_KI@Z",2},{"concrt140.dll","?wait@event@Concurrency@@QAEII@Z",1},
{"concrt140.dll","?wait_for_multiple@event@Concurrency@@SA_KPEAPEAV12@_K_NI@Z",4,0,0,0,true},{"concrt140.dll","?wait_for_multiple@event@Concurrency@@SAIPAPAV12@I_NI@Z",4,0,0,0,true},
{"concrt140.dll","??0_NonReentrantBlockingLock@details@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0_NonReentrantBlockingLock@details@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??1_NonReentrantBlockingLock@details@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??1_NonReentrantBlockingLock@details@Concurrency@@QAE@XZ",0},
{"concrt140.dll","?_Acquire@_NonReentrantBlockingLock@details@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?_Acquire@_NonReentrantBlockingLock@details@Concurrency@@QAEXXZ",0},
{"concrt140.dll","?_TryAcquire@_NonReentrantBlockingLock@details@Concurrency@@QEAA_NXZ",1},{"concrt140.dll","?_TryAcquire@_NonReentrantBlockingLock@details@Concurrency@@QAE_NXZ",0},
{"concrt140.dll","?_Release@_NonReentrantBlockingLock@details@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?_Release@_NonReentrantBlockingLock@details@Concurrency@@QAEXXZ",0},
{"concrt140.dll","??0_ReentrantBlockingLock@details@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0_ReentrantBlockingLock@details@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??1_ReentrantBlockingLock@details@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??1_ReentrantBlockingLock@details@Concurrency@@QAE@XZ",0},
{"concrt140.dll","?_Acquire@_ReentrantBlockingLock@details@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?_Acquire@_ReentrantBlockingLock@details@Concurrency@@QAEXXZ",0},
{"concrt140.dll","?_TryAcquire@_ReentrantBlockingLock@details@Concurrency@@QEAA_NXZ",1},{"concrt140.dll","?_TryAcquire@_ReentrantBlockingLock@details@Concurrency@@QAE_NXZ",0},
{"concrt140.dll","?_Release@_ReentrantBlockingLock@details@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?_Release@_ReentrantBlockingLock@details@Concurrency@@QAEXXZ",0},
{"concrt140.dll","??0_NonReentrantPPLLock@details@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0_NonReentrantPPLLock@details@Concurrency@@QAE@XZ",0},
{"concrt140.dll","?_Acquire@_NonReentrantPPLLock@details@Concurrency@@QEAAXPEAX@Z",2},{"concrt140.dll","?_Acquire@_NonReentrantPPLLock@details@Concurrency@@QAEXPAX@Z",1},
{"concrt140.dll","?_Release@_NonReentrantPPLLock@details@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?_Release@_NonReentrantPPLLock@details@Concurrency@@QAEXXZ",0},
{"concrt140.dll","??0_Scoped_lock@_NonReentrantPPLLock@details@Concurrency@@QEAA@AEAV123@@Z",2},{"concrt140.dll","??0_Scoped_lock@_NonReentrantPPLLock@details@Concurrency@@QAE@AAV123@@Z",1},
{"concrt140.dll","??1_Scoped_lock@_NonReentrantPPLLock@details@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??1_Scoped_lock@_NonReentrantPPLLock@details@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0_ReentrantPPLLock@details@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0_ReentrantPPLLock@details@Concurrency@@QAE@XZ",0},
{"concrt140.dll","?_Acquire@_ReentrantPPLLock@details@Concurrency@@QEAAXPEAX@Z",2},{"concrt140.dll","?_Acquire@_ReentrantPPLLock@details@Concurrency@@QAEXPAX@Z",1},
{"concrt140.dll","?_Release@_ReentrantPPLLock@details@Concurrency@@QEAAXXZ",1},{"concrt140.dll","?_Release@_ReentrantPPLLock@details@Concurrency@@QAEXXZ",0},
{"concrt140.dll","??0_Scoped_lock@_ReentrantPPLLock@details@Concurrency@@QEAA@AEAV123@@Z",2},{"concrt140.dll","??0_Scoped_lock@_ReentrantPPLLock@details@Concurrency@@QAE@AAV123@@Z",1},
{"concrt140.dll","??1_Scoped_lock@_ReentrantPPLLock@details@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??1_Scoped_lock@_ReentrantPPLLock@details@Concurrency@@QAE@XZ",0},
#define CONCRT_PRIVATE_MEMBER(prefix,type,abi32,abi64,routine,args,vc10) \
    {"concrt140.dll",prefix type "@details@Concurrency@@" abi32,args},{"concrt140.dll",prefix type "@details@Concurrency@@" abi64,1+args},
#include "concrt_private_lock_exports.inc"
#undef CONCRT_PRIVATE_MEMBER
{"concrt140.dll",concrt_helpers::inline_depth.win32,0,0,0,0,true},
{"concrt140.dll",concrt_helpers::inline_depth.win64,0,0,0,0,true},
#define CONCRT_SPIN_DESCRIPTOR(i) {"concrt140.dll",concrt_helpers::assignments[i].win32,1},{"concrt140.dll",concrt_helpers::assignments[i].win64,2}
CONCRT_SPIN_DESCRIPTOR(0),CONCRT_SPIN_DESCRIPTOR(1),CONCRT_SPIN_DESCRIPTOR(2),CONCRT_SPIN_DESCRIPTOR(3),
#undef CONCRT_SPIN_DESCRIPTOR
{"concrt140.dll","??0?$_SpinWait@$00@details@Concurrency@@QEAA@P6AXXZ@Z",2},{"concrt140.dll","??0?$_SpinWait@$00@details@Concurrency@@QAE@P6AXXZ@Z",1},
{"concrt140.dll","??0?$_SpinWait@$0A@@details@Concurrency@@QEAA@P6AXXZ@Z",2},{"concrt140.dll","??0?$_SpinWait@$0A@@details@Concurrency@@QAE@P6AXXZ@Z",1},
{"concrt140.dll","??_F?$_SpinWait@$00@details@Concurrency@@QEAAXXZ",1},{"concrt140.dll","??_F?$_SpinWait@$00@details@Concurrency@@QAEXXZ",0},
{"concrt140.dll","??_F?$_SpinWait@$0A@@details@Concurrency@@QEAAXXZ",1},{"concrt140.dll","??_F?$_SpinWait@$0A@@details@Concurrency@@QAEXXZ",0},
{"concrt140.dll","?_SpinOnce@?$_SpinWait@$00@details@Concurrency@@QEAA_NXZ",1},{"concrt140.dll","?_SpinOnce@?$_SpinWait@$00@details@Concurrency@@QAE_NXZ",0},
{"concrt140.dll","?_SpinOnce@?$_SpinWait@$0A@@details@Concurrency@@QEAA_NXZ",1},{"concrt140.dll","?_SpinOnce@?$_SpinWait@$0A@@details@Concurrency@@QAE_NXZ",0},
{"concrt140.dll","?_Reset@?$_SpinWait@$00@details@Concurrency@@IEAAXXZ",1},{"concrt140.dll","?_Reset@?$_SpinWait@$00@details@Concurrency@@IAEXXZ",0},
{"concrt140.dll","?_Reset@?$_SpinWait@$0A@@details@Concurrency@@IEAAXXZ",1},{"concrt140.dll","?_Reset@?$_SpinWait@$0A@@details@Concurrency@@IAEXXZ",0},
{"concrt140.dll","?_SetSpinCount@?$_SpinWait@$00@details@Concurrency@@QEAAXI@Z",2},{"concrt140.dll","?_SetSpinCount@?$_SpinWait@$00@details@Concurrency@@QAEXI@Z",1},
{"concrt140.dll","?_SetSpinCount@?$_SpinWait@$0A@@details@Concurrency@@QEAAXI@Z",2},{"concrt140.dll","?_SetSpinCount@?$_SpinWait@$0A@@details@Concurrency@@QAEXI@Z",1},
{"concrt140.dll","?_ShouldSpinAgain@?$_SpinWait@$00@details@Concurrency@@IEAA_NXZ",1},{"concrt140.dll","?_ShouldSpinAgain@?$_SpinWait@$00@details@Concurrency@@IAE_NXZ",0},
{"concrt140.dll","?_ShouldSpinAgain@?$_SpinWait@$0A@@details@Concurrency@@IEAA_NXZ",1},{"concrt140.dll","?_ShouldSpinAgain@?$_SpinWait@$0A@@details@Concurrency@@IAE_NXZ",0},
{"concrt140.dll","?_NumberOfSpins@?$_SpinWait@$00@details@Concurrency@@IEAAKXZ",1},{"concrt140.dll","?_NumberOfSpins@?$_SpinWait@$00@details@Concurrency@@IAEKXZ",0},
{"concrt140.dll","?_NumberOfSpins@?$_SpinWait@$0A@@details@Concurrency@@IEAAKXZ",1},{"concrt140.dll","?_NumberOfSpins@?$_SpinWait@$0A@@details@Concurrency@@IAEKXZ",0},
{"concrt140.dll","?_DoYield@?$_SpinWait@$00@details@Concurrency@@IEAAXXZ",1},{"concrt140.dll","?_DoYield@?$_SpinWait@$00@details@Concurrency@@IAEXXZ",0},
{"concrt140.dll","?_DoYield@?$_SpinWait@$0A@@details@Concurrency@@IEAAXXZ",1},{"concrt140.dll","?_DoYield@?$_SpinWait@$0A@@details@Concurrency@@IAEXXZ",0},
{"concrt140.dll","?_Value@_SpinCount@details@Concurrency@@SAIXZ",0,0,0,0,true},
{"concrt140.dll","?Yield@Context@Concurrency@@SAXXZ",0,0,0,0,true},{"concrt140.dll","?_SpinYield@Context@Concurrency@@SAXXZ",0,0,0,0,true},
{"concrt140.dll","?_Yield@_Context@details@Concurrency@@SAXXZ",0,0,0,0,true},
{"concrt140.dll","?Alloc@Concurrency@@YAPEAX_K@Z",1,0,0,0,true},{"concrt140.dll","?Alloc@Concurrency@@YAPAXI@Z",1,0,0,0,true},
{"concrt140.dll","?Free@Concurrency@@YAXPEAX@Z",1,0,0,0,true},{"concrt140.dll","?Free@Concurrency@@YAXPAX@Z",1,0,0,0,true},
{"concrt140.dll","?wait@Concurrency@@YAXI@Z",1,0,0,0,true},
{"concrt140.dll","?_GetConcurrency@details@Concurrency@@YAIXZ",0,0,0,0,true},
// 建構子的宿主入口依各版本實際匯出共用；無訊息版本另有常駐客體入口。
#define CONCRT_OWNER_All "concrt140.dll"
#define CONCRT_OWNER_Since11 "concrt140.dll"
#define CONCRT_OWNER_Legacy "msvcr120.dll"
#define CONCRT_OWNER_Legacy11 "msvcr120.dll"
#define CONCRT_OWNER_Vc10 "msvcr100.dll"
#define CONCRT_CTORS_Plain(dll,s) {dll,"??0" s "@@QAE@XZ",0},{dll,"??0" s "@@QAE@PBD@Z",1},{dll,"??0" s "@@QEAA@XZ",1},{dll,"??0" s "@@QEAA@PEBD@Z",2},
#define CONCRT_CTORS_Hresult(dll,s) {dll,"??0" s "@@QAE@J@Z",1},{dll,"??0" s "@@QAE@PBDJ@Z",2},{dll,"??0" s "@@QEAA@J@Z",2},{dll,"??0" s "@@QEAA@PEBDJ@Z",3},
#define CONCRT_EXCEPTION(kind,scope,versions,parent,sig) CONCRT_CTORS_##sig(CONCRT_OWNER_##versions,scope)
#include "concrt_exception_types.inc"
#undef CONCRT_EXCEPTION
#undef CONCRT_CTORS_Hresult
#undef CONCRT_CTORS_Plain
#undef CONCRT_OWNER_Legacy11
#undef CONCRT_OWNER_Vc10
#undef CONCRT_OWNER_Legacy
#undef CONCRT_OWNER_Since11
#undef CONCRT_OWNER_All
// Concurrency 例外類別建構（invoke_rtti）與 SchedulerPolicy（政策值袋：鍵 0～9 的 unsigned 值）、Scheduler 的預設政策。
{"concrt140.dll","??0SchedulerPolicy@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0SchedulerPolicy@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0SchedulerPolicy@Concurrency@@QEAA@_KZZ",2,0,0,0,true},{"concrt140.dll","??0SchedulerPolicy@Concurrency@@QAA@IZZ",2,0,0,0,true},
{"concrt140.dll","??0SchedulerPolicy@Concurrency@@QEAA@AEBV01@@Z",2},{"concrt140.dll","??0SchedulerPolicy@Concurrency@@QAE@ABV01@@Z",1},
{"concrt140.dll","??1SchedulerPolicy@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??1SchedulerPolicy@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??4SchedulerPolicy@Concurrency@@QEAAAEAV01@AEBV01@@Z",2},{"concrt140.dll","??4SchedulerPolicy@Concurrency@@QAEAAV01@ABV01@@Z",1},
{"concrt140.dll","?GetPolicyValue@SchedulerPolicy@Concurrency@@QEBAIW4PolicyElementKey@2@@Z",2},{"concrt140.dll","?GetPolicyValue@SchedulerPolicy@Concurrency@@QBEIW4PolicyElementKey@2@@Z",1},
{"concrt140.dll","?SetPolicyValue@SchedulerPolicy@Concurrency@@QEAAIW4PolicyElementKey@2@I@Z",3},{"concrt140.dll","?SetPolicyValue@SchedulerPolicy@Concurrency@@QAEIW4PolicyElementKey@2@I@Z",2},
{"concrt140.dll","?SetConcurrencyLimits@SchedulerPolicy@Concurrency@@QEAAXII@Z",3},{"concrt140.dll","?SetConcurrencyLimits@SchedulerPolicy@Concurrency@@QAEXII@Z",2},
{"concrt140.dll","?SetDefaultSchedulerPolicy@Scheduler@Concurrency@@SAXAEBVSchedulerPolicy@2@@Z",1,0,0,0,true},{"concrt140.dll","?SetDefaultSchedulerPolicy@Scheduler@Concurrency@@SAXABVSchedulerPolicy@2@@Z",1,0,0,0,true},
{"concrt140.dll","?ResetDefaultSchedulerPolicy@Scheduler@Concurrency@@SAXXZ",0,0,0,0,true},
{"concrt140.dll","??0improper_lock@Concurrency@@QEAA@PEBD@Z",2},{"concrt140.dll","??0improper_lock@Concurrency@@QAE@PBD@Z",1},{"concrt140.dll","??0improper_lock@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0improper_lock@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0improper_scheduler_attach@Concurrency@@QEAA@PEBD@Z",2},{"concrt140.dll","??0improper_scheduler_attach@Concurrency@@QAE@PBD@Z",1},{"concrt140.dll","??0improper_scheduler_attach@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0improper_scheduler_attach@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0improper_scheduler_detach@Concurrency@@QEAA@PEBD@Z",2},{"concrt140.dll","??0improper_scheduler_detach@Concurrency@@QAE@PBD@Z",1},{"concrt140.dll","??0improper_scheduler_detach@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0improper_scheduler_detach@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0invalid_multiple_scheduling@Concurrency@@QEAA@PEBD@Z",2},{"concrt140.dll","??0invalid_multiple_scheduling@Concurrency@@QAE@PBD@Z",1},{"concrt140.dll","??0invalid_multiple_scheduling@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0invalid_multiple_scheduling@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0invalid_scheduler_policy_key@Concurrency@@QEAA@PEBD@Z",2},{"concrt140.dll","??0invalid_scheduler_policy_key@Concurrency@@QAE@PBD@Z",1},{"concrt140.dll","??0invalid_scheduler_policy_key@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0invalid_scheduler_policy_key@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0invalid_scheduler_policy_thread_specification@Concurrency@@QEAA@PEBD@Z",2},{"concrt140.dll","??0invalid_scheduler_policy_thread_specification@Concurrency@@QAE@PBD@Z",1},{"concrt140.dll","??0invalid_scheduler_policy_thread_specification@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0invalid_scheduler_policy_thread_specification@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0invalid_scheduler_policy_value@Concurrency@@QEAA@PEBD@Z",2},{"concrt140.dll","??0invalid_scheduler_policy_value@Concurrency@@QAE@PBD@Z",1},{"concrt140.dll","??0invalid_scheduler_policy_value@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0invalid_scheduler_policy_value@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0missing_wait@Concurrency@@QEAA@PEBD@Z",2},{"concrt140.dll","??0missing_wait@Concurrency@@QAE@PBD@Z",1},{"concrt140.dll","??0missing_wait@Concurrency@@QEAA@XZ",1},{"concrt140.dll","??0missing_wait@Concurrency@@QAE@XZ",0},
{"concrt140.dll","??0scheduler_resource_allocation_error@Concurrency@@QEAA@PEBDJ@Z",3},{"concrt140.dll","??0scheduler_resource_allocation_error@Concurrency@@QAE@PBDJ@Z",2},
{"concrt140.dll","??0scheduler_resource_allocation_error@Concurrency@@QEAA@J@Z",2},{"concrt140.dll","??0scheduler_resource_allocation_error@Concurrency@@QAE@J@Z",1},
{"concrt140.dll","?get_error_code@scheduler_resource_allocation_error@Concurrency@@QEBAJXZ",1},{"concrt140.dll","?get_error_code@scheduler_resource_allocation_error@Concurrency@@QBEJXZ",0},
