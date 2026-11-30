// Configuration Manager 的資源範圍含兩端。兩個公開 DLL 轉到同一映像，共用清單與列舉代號。
#define _CFGMGR32_
#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cfgmgr32.h>
#include <stdint.h>

typedef struct { DWORDLONG low,high; RANGE_ELEMENT cursor; } Interval;
typedef struct { Interval *items; size_t count,capacity; } Ranges;
typedef struct List {
    struct List *next;
    RANGE_LIST handle;
    Ranges ranges;
} List;

static SRWLOCK lock;
static List *lists;
static ULONG_PTR serial;

static ULONG_PTR new_id(void) {
    return serial==UINTPTR_MAX?0:++serial;
}
static List *lookup(RANGE_LIST handle) {
    for(List *p=lists;p;p=p->next)if(p->handle==handle)return p;
    return NULL;
}
static void clear(Ranges *ranges) {
    if(ranges->items)HeapFree(GetProcessHeap(),0,ranges->items);
    *ranges=(Ranges){0};
}
// 所有建構器依起點遞增寫入，重疊或相鄰區間一次合併；端點為 UINT64_MAX 時不做加一。
static BOOL append(Ranges *ranges,DWORDLONG low,DWORDLONG high) {
    if(ranges->count){
        Interval *last=&ranges->items[ranges->count-1];
        if(low<=last->high || (last->high!=UINT64_MAX && low==last->high+1)){
            if(high>last->high)last->high=high;
            return TRUE;
        }
    }
    if(ranges->count==ranges->capacity){
        if(ranges->capacity>SIZE_MAX/sizeof(Interval)/2)return FALSE;
        size_t capacity=ranges->capacity?2*ranges->capacity:4;
        Interval *items=ranges->items?HeapReAlloc(GetProcessHeap(),0,ranges->items,capacity*sizeof(*items)):
                                     HeapAlloc(GetProcessHeap(),0,capacity*sizeof(*items));
        if(!items)return FALSE;
        ranges->items=items;
        ranges->capacity=capacity;
    }
    ranges->items[ranges->count++]=(Interval){low,high,0};
    return TRUE;
}
static BOOL merge(const Ranges *left,const Ranges *right,Ranges *out) {
    size_t a=0,b=0;
    while(a<left->count || b<right->count){
        const Interval *item=(b==right->count || (a<left->count && left->items[a].low<=right->items[b].low))
            ?&left->items[a++]:&right->items[b++];
        if(!append(out,item->low,item->high))return FALSE;
    }
    return TRUE;
}
static BOOL intersect(const Ranges *left,const Ranges *right,Ranges *out) {
    size_t a=0,b=0;
    while(a<left->count && b<right->count){
        const Interval x=left->items[a],y=right->items[b];
        DWORDLONG low=x.low>y.low?x.low:y.low,high=x.high<y.high?x.high:y.high;
        if(low<=high && !append(out,low,high))return FALSE;
        if(x.high<=y.high)++a;
        if(y.high<=x.high)++b;
    }
    return TRUE;
}
// 發出 [low,high] 內尚未占用的區間。
static BOOL gaps(const Ranges *claimed,DWORDLONG low,DWORDLONG high,Ranges *out) {
    for(size_t i=0;i<claimed->count;++i){
        const Interval r=claimed->items[i];
        if(r.high<low)continue;
        if(r.low>high)break;
        if(r.low>low && !append(out,low,r.low-1))return FALSE;
        if(r.high>=high)return TRUE;
        low=r.high+1;
    }
    return append(out,low,high);
}
static BOOL available(const Ranges *ranges,DWORDLONG low,DWORDLONG high) {
    for(size_t i=0;i<ranges->count && ranges->items[i].low<=high;++i)
        if(ranges->items[i].high>=low)return FALSE;
    return TRUE;
}

CONFIGRET WINAPI CM_Create_Range_List(PRANGE_LIST output,ULONG flags) {
    if(IsBadWritePtr(output,sizeof(*output)))return CR_INVALID_POINTER;
    if(flags)return CR_INVALID_FLAG;
    List *list=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*list));
    if(!list)return CR_OUT_OF_MEMORY;
    AcquireSRWLockExclusive(&lock);
    list->handle=new_id();
    if(!list->handle){
        ReleaseSRWLockExclusive(&lock);
        HeapFree(GetProcessHeap(),0,list);
        return CR_OUT_OF_MEMORY;
    }
    list->next=lists;
    lists=list;
    *output=list->handle;
    ReleaseSRWLockExclusive(&lock);
    return CR_SUCCESS;
}
CONFIGRET WINAPI CM_Free_Range_List(RANGE_LIST handle,ULONG flags) {
    if(flags)return CR_INVALID_FLAG;
    AcquireSRWLockExclusive(&lock);
    List **link=&lists;
    while(*link && (*link)->handle!=handle)link=&(*link)->next;
    List *list=*link;
    CONFIGRET status=list?CR_SUCCESS:CR_INVALID_RANGE_LIST;
    if(list){
        *link=list->next;
        clear(&list->ranges);
        HeapFree(GetProcessHeap(),0,list);
    }
    ReleaseSRWLockExclusive(&lock);
    return status;
}
CONFIGRET WINAPI CM_Test_Range_Available(DWORDLONG low,DWORDLONG high,RANGE_LIST handle,ULONG flags) {
    if(flags)return CR_INVALID_FLAG;
    if(low>high)return CR_INVALID_RANGE;
    AcquireSRWLockShared(&lock);
    const List *list=lookup(handle);
    CONFIGRET status=!list?CR_INVALID_RANGE_LIST:available(&list->ranges,low,high)?CR_SUCCESS:CR_FAILURE;
    ReleaseSRWLockShared(&lock);
    return status;
}
static CONFIGRET edit(RANGE_LIST handle,DWORDLONG low,DWORDLONG high,BOOL add,ULONG flags) {
    if(flags>(add?CM_ADD_RANGE_DONOTADDIFCONFLICT:0u))return CR_INVALID_FLAG;
    if(low>high)return CR_INVALID_RANGE;
    AcquireSRWLockExclusive(&lock);
    List *list=lookup(handle);
    CONFIGRET status=CR_SUCCESS;
    if(!list)status=CR_INVALID_RANGE_LIST;
    else if(flags && !available(&list->ranges,low,high))status=CR_FAILURE;
    else{
        Interval item={low,high,0};
        Ranges change={&item,1,1},next={0};
        BOOL ok=TRUE;
        if(add)ok=merge(&list->ranges,&change,&next);
        else for(size_t i=0;ok && i<list->ranges.count;++i){
            const Interval r=list->ranges.items[i];
            ok=gaps(&change,r.low,r.high,&next);
        }
        if(ok){clear(&list->ranges);list->ranges=next;}
        else {clear(&next);status=CR_OUT_OF_MEMORY;}
    }
    ReleaseSRWLockExclusive(&lock);
    return status;
}
CONFIGRET WINAPI CM_Add_Range(DWORDLONG low,DWORDLONG high,RANGE_LIST handle,ULONG flags) {
    return edit(handle,low,high,TRUE,flags);
}
CONFIGRET WINAPI CM_Delete_Range(DWORDLONG low,DWORDLONG high,RANGE_LIST handle,ULONG flags) {
    return edit(handle,low,high,FALSE,flags);
}

enum Operation { Duplicate,Merge,Intersect,Invert };
static CONFIGRET combine(enum Operation op,RANGE_LIST a,RANGE_LIST b,RANGE_LIST destination,DWORDLONG maximum,ULONG flags) {
    if(flags)return CR_INVALID_FLAG;
    AcquireSRWLockExclusive(&lock);
    List *left=lookup(a),*right=lookup(b),*target=lookup(destination);
    CONFIGRET status=CR_SUCCESS;
    if(!left || !target || ((op==Merge || op==Intersect) && !right))status=CR_INVALID_RANGE_LIST;
    else{
        Ranges result={0},empty={0};
        BOOL ok;
        switch(op){
        case Duplicate: ok=merge(&left->ranges,&empty,&result);break;
        case Merge: ok=merge(&left->ranges,&right->ranges,&result);break;
        case Intersect: ok=intersect(&left->ranges,&right->ranges,&result);break;
        default: ok=gaps(&left->ranges,0,maximum,&result);break;
        }
        clear(&target->ranges);
        if(ok)target->ranges=result;
        else {clear(&result);status=CR_OUT_OF_MEMORY;}
    }
    ReleaseSRWLockExclusive(&lock);
    return status;
}
CONFIGRET WINAPI CM_Dup_Range_List(RANGE_LIST old,RANGE_LIST dest,ULONG flags) {
    return combine(Duplicate,old,0,dest,0,flags);
}
CONFIGRET WINAPI CM_Merge_Range_List(RANGE_LIST a,RANGE_LIST b,RANGE_LIST dest,ULONG flags) {
    return combine(Merge,a,b,dest,0,flags);
}
CONFIGRET WINAPI CM_Intersect_Range_List(RANGE_LIST a,RANGE_LIST b,RANGE_LIST dest,ULONG flags) {
    return combine(Intersect,a,b,dest,0,flags);
}
CONFIGRET WINAPI CM_Invert_Range_List(RANGE_LIST old,RANGE_LIST dest,DWORDLONG max,ULONG flags) {
    return combine(Invert,old,0,dest,max,flags);
}

static CONFIGRET emit(Ranges *ranges,size_t index,PDWORDLONG low,PDWORDLONG high,PRANGE_ELEMENT cursor) {
    if(index>=ranges->count)return CR_FAILURE;
    Interval *item=&ranges->items[index];
    if(!item->cursor && !(item->cursor=new_id()))return CR_OUT_OF_MEMORY;
    *low=item->low;
    *high=item->high;
    *cursor=item->cursor;
    return CR_SUCCESS;
}
CONFIGRET WINAPI CM_First_Range(RANGE_LIST handle,PDWORDLONG low,PDWORDLONG high,PRANGE_ELEMENT cursor,ULONG flags) {
    if(IsBadWritePtr(low,sizeof(*low)) || IsBadWritePtr(high,sizeof(*high)) ||
       IsBadWritePtr(cursor,sizeof(*cursor)))return CR_INVALID_POINTER;
    if(flags)return CR_INVALID_FLAG;
    AcquireSRWLockExclusive(&lock);
    List *list=lookup(handle);
    CONFIGRET status=list?emit(&list->ranges,0,low,high,cursor):CR_INVALID_RANGE_LIST;
    ReleaseSRWLockExclusive(&lock);
    return status;
}
CONFIGRET WINAPI CM_Next_Range(PRANGE_ELEMENT cursor,PDWORDLONG low,PDWORDLONG high,ULONG flags) {
    if(IsBadWritePtr(low,sizeof(*low)) || IsBadWritePtr(high,sizeof(*high)) ||
       IsBadWritePtr(cursor,sizeof(*cursor)))return CR_INVALID_POINTER;
    if(flags)return CR_INVALID_FLAG;
    AcquireSRWLockExclusive(&lock);
    CONFIGRET status=CR_INVALID_RANGE;
    if(*cursor)for(List *list=lists;list;list=list->next){
        for(size_t i=0;i<list->ranges.count;++i)if(list->ranges.items[i].cursor==*cursor){
            status=emit(&list->ranges,i+1,low,high,cursor);
            goto finished;
        }
    }
finished:
    ReleaseSRWLockExclusive(&lock);
    return status;
}
// 由下限開始搜尋，跳過已占用的整段。以差值判斷最後一個位址，避免跨越 64 位元上限。
CONFIGRET WINAPI CM_Find_Range(PDWORDLONG output,DWORDLONG low,ULONG length,DWORDLONG alignment,
                               DWORDLONG high,RANGE_LIST handle,ULONG flags) {
    if(IsBadWritePtr(output,sizeof(*output)))return CR_INVALID_POINTER;
    if(flags)return CR_INVALID_FLAG;
    if(!length || low>high)return CR_INVALID_RANGE;
    if(!alignment)alignment=1;
    // 資源描述元也可用高位皆一的對齊遮罩表示同一個 2 的冪次邊界。
    DWORDLONG boundary=~alignment+1;
    if(boundary && !(boundary&(boundary-1)))alignment=boundary;
    AcquireSRWLockShared(&lock);
    const List *list=lookup(handle);
    CONFIGRET status=CR_INVALID_RANGE_LIST;
    if(list){
        status=CR_FAILURE;
        for(size_t i=0;;++i){
            DWORDLONG extra=low%alignment;
            if(extra)extra=alignment-extra;
            if(low>high || extra>high-low)break;
            low+=extra;
            if(length-1>high-low)break;
            if(i==list->ranges.count || low+length-1<list->ranges.items[i].low){
                *output=low;
                status=CR_SUCCESS;
                break;
            }
            DWORDLONG end=list->ranges.items[i].high;
            if(end==UINT64_MAX)break;
            if(end>=low)low=end+1;
        }
    }
    ReleaseSRWLockShared(&lock);
    return status;
}
