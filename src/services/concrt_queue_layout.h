/* Concurrency::details::_Concurrent_queue_base_v4（VC14 concurrent_queue.h）的 ABI 佈局。
 * 客體常式（guest_concrt_queue.c）與宿主初始化共用；欄位以指標寬度為單位。
 * 物件：vptr、_My_rep、_Items_per_page、_Item_size；衍生類別的內嵌程式碼直接讀後兩欄。
 * vtable：_Move_item、_Copy_item、_Assign_and_destroy_item、解構、_Allocate_page、_Deallocate_page。 */
#ifndef X64ARM_CONCRT_QUEUE_LAYOUT_H
#define X64ARM_CONCRT_QUEUE_LAYOUT_H
#define CONCRT_IDENTITY_RTTI_BYTES 640
/* 共用資料頁記錄客體 NT 版本及啟用的處理器；VC10 的版本列舉至 Windows 7。 */
#define CONCRT_SHARED_NT_MAJOR 0x7ffe026cU
#define CONCRT_SHARED_NT_MINOR 0x7ffe0270U
#define CONCRT_SHARED_PROCESSORS 0x7ffe03c0U
static inline unsigned concrt_resource_os(unsigned major,unsigned minor,int vc10){
    if(major<5 || (major==5 && minor==0))return 0;
    if(major==5)return minor==1?1U:2U;
    if(major==6 && minor==0)return 3;
    if(vc10 || (major==6 && minor==1))return 4;
    return 6;
}
#define CONCRT_QUEUE_VTABLE 0
#define CONCRT_QUEUE_REP 1
#define CONCRT_QUEUE_ITEMS_PER_PAGE 2
#define CONCRT_QUEUE_ITEM_SIZE 3
#define CONCRT_QUEUE_SLOT_MOVE_ITEM 0
#define CONCRT_QUEUE_SLOT_COPY_ITEM 1
#define CONCRT_QUEUE_SLOT_ASSIGN_AND_DESTROY 2
#define CONCRT_QUEUE_SLOT_DESTRUCTOR 3
#define CONCRT_QUEUE_SLOT_ALLOCATE_PAGE 4
#define CONCRT_QUEUE_SLOT_DEALLOCATE_PAGE 5
/* 微佇列數量與分配乘數（ticket*3 mod 8），與 ConcRT 的 _N_queue／_Phi 相同。 */
#define CONCRT_QUEUE_MICRO_QUEUES 8
#define CONCRT_QUEUE_PHI 3
/* 宿主在映射前填入的入口（guest_concrt_host[]）；映像本身沒有匯入表。 */
#define CONCRT_QUEUE_HOST_ALLOCATE 0 /* crt!_aligned_malloc(size,alignment) */
#define CONCRT_QUEUE_HOST_FREE 1     /* crt!_aligned_free(pointer) */
#define CONCRT_QUEUE_HOST_YIELD 2    /* kernel32!SwitchToThread() */
#define CONCRT_QUEUE_HOST_BAD_ALLOC 3 /* concrt140!_Internal_throw_exception：拋出 std::bad_alloc */
#define CONCRT_QUEUE_HOST_PURECALL 4 /* crt!_purecall */
#define CONCRT_QUEUE_HOST_LENGTH_ERROR 5 /* msvcp140!std::_Xlength_error(const char*) */
#define CONCRT_QUEUE_HOST_XBAD_ALLOC 6   /* msvcp140!std::_Xbad_alloc() */
#define CONCRT_QUEUE_HOST_MALLOC 7      /* crt!malloc(size) */
#define CONCRT_QUEUE_HOST_RAW_FREE 8    /* crt!free(pointer) */
#define CONCRT_QUEUE_HOST_PROCESSORS 9  /* CurrentScheduler::GetNumberOfVirtualProcessors() */
#define CONCRT_QUEUE_HOST_CAPTURE_STACK 10 /* ntdll!RtlCaptureStackBackTrace */
#define CONCRT_HOST_CREATE_TIMER_QUEUE 11
#define CONCRT_HOST_DELETE_TIMER_QUEUE 12
#define CONCRT_HOST_CREATE_TP_TIMER 13
#define CONCRT_HOST_SET_TP_TIMER 14
#define CONCRT_HOST_WAIT_TP_TIMER 15
#define CONCRT_HOST_CLOSE_TP_TIMER 16
#define CONCRT_HOST_CURRENT_CONTEXT 17
#define CONCRT_QUEUE_HOST_COUNT 18
/* Context 的 vptr 後保存可由客體直接修改的 size_t。TEB 只快取目前 Context 的地址。 */
#define CONCRT_CONTEXT_DEPTH_SLOT 1
#define CONCRT_TEB32_CONTEXT 0x3fc8
#define CONCRT_TEB64_CONTEXT 0x4048
/* _Concurrent_vector_base_v4（VC14 concurrent_vector.h，TBB 2.x 衍生）：配置函式指標、內嵌 _My_storage[3]、
 * _My_first_block、_My_early_size、_My_segment；欄位依序佔指標槽 0、1～3、4、5、6。
 * 衍生類別直接讀分段表（分段 k 起於 (1<<k)&~1、長度 1<<k，分段 0 長度 2）。 */
#define CONCRT_VECTOR_SHORT_TABLE 3
#define CONCRT_VECTOR_WORDS 7
#endif
