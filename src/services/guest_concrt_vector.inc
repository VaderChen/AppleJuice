/* VC10 至 VC14 的分段向量共用客體物件、配置器及元素回呼。 */
typedef void (*VectorCopy)(void*,const void*,Size);
typedef void (*VectorAction)(void*);
typedef struct { VectorAction body,unwind; void* data; } VectorOperation;

/* 在呼叫客體配置器或建構子時登記清理。正常傳回由呼叫端提交；
 * 例外穿越這一框架時才執行 unwind，保留原本的 Windows 例外。 */
#if defined(CONCRT_QUEUE_NATIVE_TEST)
static void vector_guarded(VectorOperation* op){op->body(op->data);}
#else
#if defined(__i386__)
#define VECTOR_FRAME_OPERATION (2*sizeof(void*))
#else
#define VECTOR_FRAME_OPERATION 32
#endif
__attribute__((used)) int vector_unwind(const Word* record,void* frame,void* context,void* dispatcher){
    (void)context;(void)dispatcher;
    if(record[1]&0x66U){
        VectorOperation* op=*(VectorOperation**)((unsigned char*)frame+VECTOR_FRAME_OPERATION);
        op->unwind(op->data);
    }
    return 1;
}
void vector_guarded(VectorOperation*);
#if defined(__i386__)
__asm__(".text\n.globl _vector_guarded\n_vector_guarded:\n"
        "movl 4(%esp),%eax\n pushl %eax\n pushl $_vector_unwind\n pushl %fs:0\n"
        "movl %esp,%fs:0\n pushl 8(%eax)\n calll *(%eax)\n addl $4,%esp\n"
        "movl (%esp),%ecx\n movl %ecx,%fs:0\n addl $12,%esp\n retl\n");
#else
__asm__(".text\n.globl vector_guarded\n.seh_proc vector_guarded\nvector_guarded:\n"
        "subq $40,%rsp\n.seh_stackalloc 40\n.seh_endprologue\n"
        "movq %rcx,32(%rsp)\n movq (%rcx),%rax\n movq 16(%rcx),%rcx\n callq *%rax\n nop\n"
        "addq $40,%rsp\n retq\n.seh_handler vector_unwind,@unwind\n.seh_endproc\n");
#endif
#endif

#define VECTOR_PENDING ((void*)(Pointer)1)
static int allocated(const void* array){return (Pointer)array>BAD_ALLOC_MARKER;}
static Size segment_limit(const Vector* v, const Segment* table){
    return table==v->storage?CONCRT_VECTOR_SHORT_TABLE:VECTOR_LONG_TABLE;
}
static Size allocated_segments(const Vector* v){
    const Segment* table=LOAD(&v->segment);
    const Size limit=segment_limit(v,table);
    Size k=0;
    while(k<limit && allocated(LOAD(&table[k].array)))++k;
    return k;
}
static Size vector_capacity(const Vector* v){
    Size k=allocated_segments(v);
    return k==VECTOR_LONG_TABLE?(Size)-1:segment_base(k);
}
static Size vector_size(const Vector* v){
    Size size=LOAD(&v->early_size),capacity=vector_capacity(v);
    return size<capacity?size:capacity;
}
static Size first_block_for(Size count){
    Size segments=segment_index_of(count-1)+1;
    return segments<VECTOR_LONG_TABLE?segments:VECTOR_LONG_TABLE-1;
}
static void select_first_block(Vector* v,Size count){
    if(!LOAD(&v->first_block)){
        Size empty=0;
        __atomic_compare_exchange_n(&v->first_block,&empty,first_block_for(count),0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
}
static void vector_length_error(void){
    ((HostLengthError)guest_concrt_host[CONCRT_QUEUE_HOST_LENGTH_ERROR])("Invalid vector size");
    __builtin_trap();
}
static void* vector_allocate(Vector* v,Size count,Size width){
    if(!width || count>(Size)-1/width)concrt_bad_alloc();
    void* array=v->allocate(v,count);
    if(!allocated(array))concrt_bad_alloc();
    return array;
}
typedef struct { Vector* v; Segment* slot; Size count,width; } SegmentRequest;
static void allocate_vector_slot(void* context){
    SegmentRequest* r=context;
    STORE(&r->slot->array,vector_allocate(r->v,r->count,r->width));
}
static void fail_vector_slot(void* context){
    SegmentRequest* r=context;
    STORE(&r->slot->array,(void*)BAD_ALLOC_MARKER);
}
static void extend_vector_table(Vector* v){
    if(LOAD(&v->segment)!=v->storage)return;
    Segment* table=((HostAllocate)guest_concrt_host[CONCRT_QUEUE_HOST_ALLOCATE])(VECTOR_LONG_TABLE*sizeof(Segment),64);
    if(!table)concrt_bad_alloc();
    for(Size i=0;i<VECTOR_LONG_TABLE;++i)table[i].array=i<CONCRT_VECTOR_SHORT_TABLE?LOAD(&v->storage[i].array):0;
    Segment* expected=v->storage;
    if(!__atomic_compare_exchange_n(&v->segment,&expected,table,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        ((HostFree)guest_concrt_host[CONCRT_QUEUE_HOST_FREE])(table);
}
/* 新分段依序發布。長表只複製已完成的三個內嵌槽，因此競爭者可以接續其他
 * 執行緒的成長請求，無須等候特定索引持有者，也不會重複呼叫配置器。 */
static void* ensure_segment(Vector* v,Size k,Size width){
    Segment* table=LOAD(&v->segment);
    if(k<segment_limit(v,table)){
        void* array=LOAD(&table[k].array);
        if(allocated(array))return array;
    }
    if(k){
        ensure_segment(v,k-1,width);
        if(k>=CONCRT_VECTOR_SHORT_TABLE)extend_vector_table(v);
    }
    Segment* slot=&LOAD(&v->segment)[k];
    unsigned spins=0;
    for(;;){
        void* array=LOAD(&slot->array);
        if(allocated(array))return array;
        if((Pointer)array==BAD_ALLOC_MARKER)concrt_bad_alloc();
        if(array==VECTOR_PENDING){backoff(&spins);continue;}
        if(!__atomic_compare_exchange_n(&slot->array,&array,VECTOR_PENDING,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))continue;
        Size first=LOAD(&v->first_block);
        if(k && k<first){
            void* base=LOAD(&LOAD(&v->segment)[0].array);
            STORE(&slot->array,(unsigned char*)base+segment_base(k)*width);
        }else{
            SegmentRequest request={v,slot,segment_size(k?k:first),width};
            VectorOperation op={allocate_vector_slot,fail_vector_slot,&request};
            vector_guarded(&op);
        }
        return LOAD(&slot->array);
    }
}
static Size chunk_size(Size at,Size finish){
    Size k=segment_index_of(at);
    Size available=(k?segment_size(k):2)-(at-segment_base(k));
    return finish-at<available?finish-at:available;
}
static unsigned char* element_at(const Vector* v,Size at,Size width){
    Size k=segment_index_of(at);
    return (unsigned char*)LOAD(&LOAD(&v->segment)[k].array)+(at-segment_base(k))*width;
}
EXPORT Size guest_concrt_vector_segment_index_of(Size index){return segment_index_of(index);}
EXPORT void MEMBER guest_concrt_vector_destroy(Vector* v){
    if(v->segment!=v->storage){
        Segment* table=v->segment;
        for(Size i=0;i<CONCRT_VECTOR_SHORT_TABLE;++i)v->storage[i].array=0;
        v->segment=v->storage;
        ((HostFree)guest_concrt_host[CONCRT_QUEUE_HOST_FREE])(table);
    }
}
EXPORT void MEMBER guest_concrt_vector_reserve(Vector* v,Size count,Size width,Size max_size){
    if(count>max_size || (count && (!width || count>(Size)-1/width)))vector_length_error();
    if(!count)return;
    select_first_block(v,count);
    const Size last=segment_index_of(count-1);
    /* reserve 是獨佔操作，可重試先前未成功的分段配置。 */
    for(Size k=allocated_segments(v);k<=last;++k){
        Segment* table=LOAD(&v->segment);
        if(k<segment_limit(v,table) && (Pointer)LOAD(&table[k].array)==BAD_ALLOC_MARKER)STORE(&table[k].array,0);
        ensure_segment(v,k,width);
    }
}
EXPORT Size MEMBER guest_concrt_vector_capacity(Vector* v){return vector_capacity(v);}
static Size claim_growth(Vector* v,Size requested,Size width,int at_least,Size* finish){
    Size before=LOAD(&v->early_size);
    for(;;){
        if(at_least && before>=requested){*finish=before;return before;}
        Size after=requested;
        if(!at_least && __builtin_add_overflow(before,requested,&after))vector_length_error();
        if(after && (!width || after>(Size)-1/width))vector_length_error();
        if(__atomic_compare_exchange_n(&v->early_size,&before,after,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)){
            *finish=after;
            return before;
        }
    }
}
EXPORT void* MEMBER guest_concrt_vector_push_back(Vector* v,Size width,Size* index){
    Size finish;
    Size at=claim_growth(v,1,width,0,&finish);
    *index=at;
    select_first_block(v,1);
    Size k=segment_index_of(at);
    return (unsigned char*)ensure_segment(v,k,width)+(at-segment_base(k))*width;
}
static void destroy_range(Vector* v,Size begin,Size finish,Size width,VectorArrayOp destroy){
    while(finish>begin){
        Size k=segment_index_of(finish-1),start=segment_base(k);
        if(start<begin)start=begin;
        destroy(element_at(v,start,width),finish-start);
        finish=start;
    }
}
EXPORT Size MEMBER guest_concrt_vector_clear(Vector* v,VectorArrayOp destroy){
    Size used=vector_size(v),end=allocated_segments(v);
    STORE(&v->early_size,0);
    /* 每段都從首元素開始，這個 ABI 不需要傳遞元素寬度。 */
    destroy_range(v,0,used,0,destroy);
    return end;
}
typedef struct {
    Vector* v; Size cursor,end,width; VectorCopy init; const void* exemplar;
} VectorGrowth;
static void init_vector_range(void* context){
    VectorGrowth* g=context;
    ensure_segment(g->v,segment_index_of(g->end-1),g->width);
    while(g->cursor<g->end){
        Size at=g->cursor,count=chunk_size(at,g->end);
        /* 元素回呼自行處理它已開始建構的那一段。 */
        g->cursor+=count;
        g->init(element_at(g->v,at,g->width),g->exemplar,count);
    }
}
static void clear_unbuilt_range(void* context){
    VectorGrowth* g=context;
    const Size capacity=vector_capacity(g->v);
    Size finish=g->end<capacity?g->end:capacity;
    for(Size at=g->cursor;at<finish;){
        Size count=chunk_size(at,finish);
        unsigned char* data=element_at(g->v,at,g->width);
        for(Size i=0;i<count*g->width;++i)data[i]=0;
        at+=count;
    }
}
static void grow_range(Vector* v,Size start,Size end,Size width,VectorCopy init,const void* exemplar){
    if(start==end)return;
    select_first_block(v,start?1:end);
    VectorGrowth growth={v,start,end,width,init,exemplar};
    VectorOperation op={init_vector_range,clear_unbuilt_range,&growth};
    vector_guarded(&op);
}
EXPORT Size MEMBER guest_concrt_vector_grow_by(Vector* v,Size delta,Size width,VectorCopy init,const void* exemplar){
    if(!delta)return LOAD(&v->early_size);
    Size end,start=claim_growth(v,delta,width,0,&end);
    grow_range(v,start,end,width,init,exemplar);
    return start;
}
EXPORT Size MEMBER guest_concrt_vector_grow_to(Vector* v,Size count,Size width,VectorCopy init,const void* exemplar){
    Size end,start=claim_growth(v,count,width,1,&end);
    if(start<end)grow_range(v,start,end,width,init,exemplar);
    else if(count){
        select_first_block(v,1);
        ensure_segment(v,segment_index_of(count-1),width);
    }
    return start;
}
EXPORT void MEMBER guest_concrt_vector_resize(Vector* v,Size count,Size width,Size max_size,VectorArrayOp destroy,VectorCopy init,const void* exemplar){
    Size old=vector_size(v);
    if(count>max_size || (count && (!width || count>(Size)-1/width)))vector_length_error();
    STORE(&v->early_size,count);
    if(count<old)destroy_range(v,count,old,width,destroy);
    else grow_range(v,old,count,width,init,exemplar);
}
static void transfer_range(Vector* dst,const Vector* src,Size start,Size end,Size width,VectorCopy op,int constructing){
    while(start<end){
        Size count=chunk_size(start,end);
        if(constructing)STORE(&dst->early_size,start+count);
        op(element_at(dst,start,width),element_at(src,start,width),count);
        start+=count;
    }
}
EXPORT void MEMBER guest_concrt_vector_copy(Vector* dst,const Vector* src,Size width,VectorCopy copy){
    if(dst==src)return;
    Size count=vector_size(src);
    guest_concrt_vector_reserve(dst,count,width,(Size)-1);
    transfer_range(dst,src,0,count,width,copy,1);
}
EXPORT void MEMBER guest_concrt_vector_assign(Vector* dst,const Vector* src,Size width,VectorArrayOp destroy,VectorCopy assign,VectorCopy copy){
    if(dst==src)return;
    Size old=vector_size(dst),count=vector_size(src);
    Size common=old<count?old:count;
    guest_concrt_vector_reserve(dst,count,width,(Size)-1);
    transfer_range(dst,src,0,common,width,assign,0);
    if(old>count){
        STORE(&dst->early_size,count);
        destroy_range(dst,count,old,width,destroy);
    }else transfer_range(dst,src,common,count,width,copy,1);
}
EXPORT void MEMBER guest_concrt_vector_swap(Vector* a,Vector* b){
    if(a==b)return;
    Segment* left=a->segment;
    Segment* right=b->segment;
    for(Size k=0;k<CONCRT_VECTOR_SHORT_TABLE;++k){
        Segment tmp=a->storage[k];a->storage[k]=b->storage[k];b->storage[k]=tmp;
    }
    a->segment=right==b->storage?a->storage:right;
    b->segment=left==a->storage?b->storage:left;
    Size first=a->first_block,size=a->early_size;
    a->first_block=b->first_block;a->early_size=b->early_size;
    b->first_block=first;b->early_size=size;
}

/* 釋放仍由呼叫端的元素配置器負責。新首塊完成複製後才取代舊表。 */
typedef struct { Size first; void* array[VECTOR_LONG_TABLE]; } VectorRetired;
typedef struct {
    Vector* v; void* fresh; Size count,width,copied; VectorCopy copy; VectorArrayOp destroy;
} VectorMerge;
static void copy_merged_block(void* context){
    VectorMerge* m=context;
    /* 單一元素為提交單位，複製建構子拋出時能精確解構已完成的物件。 */
    for(;m->copied<m->count;++m->copied){
        unsigned char* dst=(unsigned char*)m->fresh+m->copied*m->width;
        m->copy(dst,element_at(m->v,m->copied,m->width),1);
    }
}
static void undo_merged_block(void* context){
    VectorMerge* m=context;
    if(m->copied)m->destroy(m->fresh,m->copied);
}
EXPORT void* MEMBER guest_concrt_vector_compact(Vector* v,Size width,void* output,VectorArrayOp destroy,VectorCopy copy){
    VectorRetired* old=output;
    Size size=vector_size(v),used=size?segment_index_of(size-1)+1:0;
    Size first=v->first_block,merged=first<used?first:used;
    /* 縮小過大的首塊，並合併小於一頁的獨立分段；大型分段保留原配置。 */
    while(merged<used && merged<VECTOR_LONG_TABLE-1 && width && segment_size(merged)<=4096/width)++merged;
    Segment* table=v->segment;
    Size limit=segment_limit(v,table);
    int tail=0;
    for(Size k=used;k<limit;++k)if(table[k].array){tail=1;break;}
    if(first==merged && !tail)return 0;
    old->first=0;
    for(Size k=0;k<VECTOR_LONG_TABLE;++k)old->array[k]=0;
    if(merged && merged!=first){
        void* fresh=vector_allocate(v,segment_size(merged),width);
        old->first=merged;old->array[0]=fresh;
        Size move=segment_size(merged);
        if(move>size)move=size;
        VectorMerge work={v,fresh,move,width,0,copy,destroy};
        VectorOperation op={copy_merged_block,undo_merged_block,&work};
        vector_guarded(&op);
        destroy_range(v,0,move,width,destroy);
        for(Size k=0;k<merged;++k){
            old->array[k]=table[k].array;
            table[k].array=(unsigned char*)fresh+segment_base(k)*width;
        }
    }
    old->first=first;
    for(Size k=used;k<limit;++k){old->array[k]=table[k].array;table[k].array=0;}
    v->first_block=merged;
    if(v->early_size!=size)v->early_size=size;
    return old;
}
