// 輸入與輸出各保留自己的 vbptr，兩條繼承路徑指向同一個 ios。
typedef struct TwoWay { Input input; Output output; } TwoWay;
typedef struct CompleteTwoWay { TwoWay stream; Ios ios; } CompleteTwoWay;
_Static_assert(offsetof(TwoWay,output)==sizeof(Input),"iostream output base");
_Static_assert(offsetof(CompleteTwoWay,ios)==(sizeof(void*)==8?32:20),"iostream virtual base");
extern const int two_way_input_vbtable[],two_way_output_vbtable[];
extern void *two_way_vtable[];

TwoWay *MEMBER two_way_ctor(TwoWay *s,int complete){
    if(complete){
        s->input.vbtable=two_way_input_vbtable;
        s->output.vbtable=two_way_output_vbtable;
        ios_ctor(input_ios(&s->input));
    }
    input_ctor(&s->input,0);
    output_ctor(&s->output,0);
    input_ios(&s->input)->vtable=two_way_vtable;
    return s;
}
TwoWay *MEMBER two_way_buffer_ctor(TwoWay *s,Buffer *b,int complete){
    two_way_ctor(s,complete);
    ios_init(input_ios(&s->input),b);
    return s;
}
TwoWay *MEMBER two_way_copy_ctor(TwoWay *s,const TwoWay *other,int complete){
    return two_way_buffer_ctor(s,input_ios(&other->input)->buffer,complete);
}
TwoWay *MEMBER two_way_assign_buffer(TwoWay *s,Buffer *b){
    s->input.count=0;
    output_assign_buffer(&s->output,b);
    return s;
}
TwoWay *MEMBER two_way_assign(TwoWay *s,TwoWay *other){
    return two_way_assign_buffer(s,input_ios(&other->input)->buffer);
}
void MEMBER two_way_destroy(Ios *adjusted){
    TwoWay *s=(TwoWay*)((char*)adjusted-sizeof(TwoWay));
    // 各基底的一般解構入口以該基底自己的固定 this 調整量接收參數。
    output_destroy((Ios*)(&s->output+1));
    input_destroy((Ios*)(&s->input+1));
}
void MEMBER two_way_complete_destroy(CompleteTwoWay *s){
    two_way_destroy(&s->ios);
    ios_destroy(&s->ios);
}
void *MEMBER two_way_dispose(Ios *adjusted,unsigned flags){
    CompleteTwoWay *s=(CompleteTwoWay*)((char*)adjusted-sizeof(TwoWay));
    void *storage=s;
    if(flags&2){
        size_t *count=(size_t*)s-1;
        storage=count;
        for(size_t n=*count;n;--n)two_way_complete_destroy(s+n-1);
    }else two_way_complete_destroy(s);
    if(flags&1)free(storage);
    return storage;
}
#ifdef __i386__
void *MEMBER two_way_scalar_delete(Ios *adjusted,unsigned flags){
    return two_way_dispose(adjusted,flags&1U);
}
#endif

// 虛擬基底的位置由最外層物件提供。各衍生類別只指定基底種類與自己的表。
enum StreamDirection { StreamInput,StreamOutput,StreamDuplex };
typedef struct DerivedStreamType {
    enum StreamDirection direction;
    void **vtable;
    const int *primary,*secondary;
} DerivedStreamType;
#define DERIVED_STREAM_TYPE(prefix,direction,secondary) \
    extern void *prefix##_vtable[]; \
    extern const int prefix##_vbtable[]; \
    static const DerivedStreamType prefix##_type={direction,prefix##_vtable,prefix##_vbtable,secondary}

static Ios *derived_stream_ios(const void *s){
    const int *table=*(const int *const *)s;
    return (Ios*)((char*)s+table[1]);
}
Buffer *MEMBER derived_stream_rdbuf(const void *s){return derived_stream_ios(s)->buffer;}
static void *derived_stream_construct(void *s,const DerivedStreamType *type,Buffer *buffer,const Ios *source,int complete){
    if(complete){
        *(const int **)s=type->primary;
        if(type->secondary)((TwoWay*)s)->output.vbtable=type->secondary;
        if(source)ios_copy(derived_stream_ios(s),source);
        else ios_ctor(derived_stream_ios(s));
    }
    if(type->direction==StreamDuplex)two_way_buffer_ctor(s,buffer,0);
    else if(type->direction==StreamInput)input_buffer_ctor(s,buffer,0);
    else output_buffer_ctor(s,buffer,0);
    Ios *ios=derived_stream_ios(s);
    ios->vtable=type->vtable;
    ios->delete_buffer=source==NULL;
    return s;
}
#define DERIVED_STREAM_COPY(prefix) \
void *MEMBER prefix##_copy_ctor(void *s,const void *other,int complete){ \
    const Ios *source=derived_stream_ios(other); \
    return derived_stream_construct(s,&prefix##_type,source->buffer,source,complete); \
}
