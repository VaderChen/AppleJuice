/* VC9 純讀取字串常式。以客體 ABI 編譯後交 resident AOT lowering，
 * 正常查詢／比較／搜尋不經宿主服務；配置、例外與其餘操作仍有完整 provider。 */
#include "guest_crt_state.h"
#include "msvcp_locinfo_words.h"
typedef __SIZE_TYPE__ Size;
#if defined(__i386__)
#define MEMBER __attribute__((thiscall))
#else
#define MEMBER
#endif
#define EXPORT __declspec(dllexport)
#define INLINE static __attribute__((always_inline)) inline
/* 宿主慢路徑與客體函式共用同一份 .rdata；位置由 PE 重定位。 */
#define MSVCP_WORD_READER(word,vc6) \
    EXPORT const char guest_locinfo_text_##word[]=#word; \
    EXPORT const char* MEMBER guest_locinfo_get_##word(const void* self){(void)self;return guest_locinfo_text_##word;}
MSVCP_LOCINFO_WORDS(MSVCP_WORD_READER)
#undef MSVCP_WORD_READER
/* _Newlocname 是最後一個 _Yarn<char>；空名稱使用其內嵌終止字元。 */
typedef struct {const char* data;char empty;} LocinfoName;
INLINE const char* locinfo_name(const void* self,Size count){
    const LocinfoName* yarn=(const LocinfoName*)((const char*)self+sizeof(void*))+count-1;
    return yarn->data?yarn->data:&yarn->empty;
}
EXPORT const char* MEMBER guest_locinfo_name4(const void* self){return locinfo_name(self,4);}
EXPORT const char* MEMBER guest_locinfo_name6(const void* self){return locinfo_name(self,6);}
/* C 與成員入口均無堆疊引數；查詢只讀目前執行緒的 LC_TIME。 */
EXPORT unsigned guest_date_order(void){
    unsigned value;
#if defined(__i386__)
    __asm__ volatile("movl %%fs:%c1, %0" : "=r"(value) : "i"(GUEST_CRT_X86_DATE_ORDER_OFFSET));
#else
    __asm__ volatile("movl %%gs:%c1, %0" : "=r"(value) : "i"(GUEST_CRT_X64_DATE_ORDER_OFFSET));
#endif
    return value;
}
typedef struct {unsigned lcid,page;} LegacyLocaleVector;
#if defined(__i386__)
#define VECTOR_SEGMENT "%%fs:"
#define VECTOR_OFFSET(name) GUEST_CRT_X86_##name##_OFFSET
#else
#define VECTOR_SEGMENT "%%gs:"
#define VECTOR_OFFSET(name) GUEST_CRT_X64_##name##_OFFSET
#endif
#define LEGACY_VECTOR(reader,member,name) \
    EXPORT unsigned long long reader(void){ \
        unsigned long long value; \
        __asm__ volatile("movq " VECTOR_SEGMENT "%c1, %0":"=x"(value):"i"(VECTOR_OFFSET(name))); \
        return value; \
    } \
    EXPORT LegacyLocaleVector* MEMBER member(const void* self,LegacyLocaleVector* out){ \
        (void)self;const unsigned long long value=reader(); \
        out->lcid=(unsigned)value;out->page=(unsigned)(value>>32);return out; \
    }
LEGACY_VECTOR(guest_coll_lcid,guest_locinfo_coll_lcid,COLLVEC)
LEGACY_VECTOR(guest_cvt_lcid,guest_locinfo_cvt_lcid,CVTVEC)
#undef LEGACY_VECTOR
#undef VECTOR_OFFSET
#undef VECTOR_SEGMENT
typedef struct {unsigned page,maximum,classic;unsigned char lead[32];} ConversionVector;
static const ConversionVector classic_conversion={0,1,1,{0}};
INLINE ConversionVector* read_conversion(ConversionVector* out){
    const ConversionVector* ptr;
#if defined(__i386__)
    __asm__ volatile("movl %%fs:%c1, %0":"=r"(ptr):"i"(GUEST_CRT_X86_CVTVEC_PTR));
#else
    __asm__ volatile("movq %%gs:%c1, %0":"=r"(ptr):"i"(GUEST_CRT_X64_CVTVEC_PTR));
#endif
    *out=*(ptr?ptr:&classic_conversion);return out;
}
EXPORT ConversionVector* guest_cvt_vector(ConversionVector* out){return read_conversion(out);}
EXPORT ConversionVector* MEMBER guest_locinfo_cvt_vector(const void* self,ConversionVector* out){(void)self;return read_conversion(out);}
/* date_order 保留衍生 facet 的虛擬覆寫；do_date_order 直接讀建構時保存的值。 */
typedef int (MEMBER *TimeOrder)(const void*);
EXPORT int MEMBER guest_time_order_dispatch1(const void* self){return (*(TimeOrder* const*)self)[1](self);}
EXPORT int MEMBER guest_time_order_dispatch3(const void* self){return (*(TimeOrder* const*)self)[3](self);}
EXPORT int MEMBER guest_time_order_read4(const void* self){return *(const int*)((const char*)self+4*sizeof(void*));}
EXPORT int MEMBER guest_time_order_read5(const void* self){return *(const int*)((const char*)self+5*sizeof(void*));}
EXPORT int MEMBER guest_time_order_vc6(const void* self){(void)self;return 2;}
/* _Timevec 的唯一欄位為 CRT 時間表指標。釋放與所有權轉移由宿主堆積服務處理。 */
/* VC10～12 的容器擁有各自的迭代器 proxy。複製建構不繼承來源，指派保留目的端的關聯。 */
EXPORT void* MEMBER guest_container_init(void** self){*self=0;return self;}
EXPORT void* MEMBER guest_container_copy(void** self,const void* other){(void)other;*self=0;return self;}
EXPORT void* MEMBER guest_container_assign(void* self,const void* other){(void)other;return self;}
EXPORT void* MEMBER guest_container_first(void*** self){return *self?(*self)+1:0;}
EXPORT void MEMBER guest_container_empty_orphan(void* self){(void)self;}
EXPORT void MEMBER guest_container_empty_swap(void* self,void* other){(void)self;(void)other;}
EXPORT void* MEMBER guest_timevec_adopt(void** self,void* pointer){*self=pointer;return self;}
EXPORT unsigned MEMBER guest_timevec_default(void** self){*self=0;return 0;}
EXPORT void* MEMBER guest_timevec_get(void* const* self){return *self;}
/* 各版 _Yarn 的首欄皆為已配置字串，其後為內嵌的空字元。查詢只讀首欄。 */
typedef struct {void* pointer; unsigned char zero;} Yarn;
EXPORT const void* MEMBER guest_yarn_data(const Yarn* object){
    return object->pointer ? object->pointer : &object->zero;
}
EXPORT unsigned char MEMBER guest_yarn_empty(const Yarn* object){return object->pointer==0;}
#define STRINGS(C,T) \
typedef struct {void* allocator;union {T small[16/sizeof(T)];T* ptr;} data;Size size,capacity;} C##_String; \
typedef struct {const C##_String* owner;const T* position;} C##_Iterator; \
INLINE const T* C##_data(const C##_String* s){return s->capacity<16/sizeof(T)?s->data.small:s->data.ptr;} \
INLINE Size C##_length(const T* p){Size n=0;while(p[n])++n;return n;} \
INLINE int C##_compare(const T* a,Size an,const T* b,Size bn){Size n=an<bn?an:bn;for(Size i=0;i<n;++i)if(a[i]!=b[i])return a[i]<b[i]?-1:1;return an<bn?-1:an>bn;} \
EXPORT Size MEMBER guest_##C##_size(const C##_String* s){return s->size;} \
EXPORT Size MEMBER guest_##C##_capacity(const C##_String* s){return s->capacity;} \
EXPORT unsigned char MEMBER guest_##C##_empty(const C##_String* s){return !s->size;} \
EXPORT Size MEMBER guest_##C##_maximum(const C##_String* s){(void)s;return (Size)-1/sizeof(T)-1;} \
EXPORT const T* MEMBER guest_##C##_data(const C##_String* s){return C##_data(s);} \
EXPORT C##_Iterator* MEMBER guest_##C##_begin(const C##_String* s,C##_Iterator* out){out->owner=s;out->position=C##_data(s);return out;} \
EXPORT C##_Iterator* MEMBER guest_##C##_end(const C##_String* s,C##_Iterator* out){out->owner=s;out->position=C##_data(s)+s->size;return out;} \
EXPORT unsigned char MEMBER guest_##C##_inside(const C##_String* s,const T* p){return (Size)p>=(Size)C##_data(s) && (Size)p-(Size)C##_data(s)<s->size*sizeof(T);}
STRINGS(D,unsigned char)
STRINGS(W,unsigned short)
EXPORT const char guest_string_position_message[]="invalid string position";
EXPORT const char guest_string_length_message[]="string too long";
EXPORT const char guest_ctype_range_message[]="out of range in ctype<T>";

typedef struct {void* table;char* cached;unsigned char decorated[1];} TypeInfo;
INLINE int type_compare(const TypeInfo* a,const TypeInfo* b){
    if(a==b)return 0;const unsigned char* x=a->decorated+1;const unsigned char* y=b->decorated+1;
    while(*x && *x==*y){++x;++y;}return *x<*y?-1:*x>*y;
}
EXPORT unsigned char MEMBER guest_type_equal(const TypeInfo* a,const TypeInfo* b){return type_compare(a,b)==0;}
EXPORT unsigned char MEMBER guest_type_not_equal(const TypeInfo* a,const TypeInfo* b){return type_compare(a,b)!=0;}
EXPORT unsigned char MEMBER guest_type_before(const TypeInfo* a,const TypeInfo* b){return type_compare(a,b)<0;}
EXPORT const unsigned char* MEMBER guest_type_raw_name(const TypeInfo* a){return a->decorated;}
/* VC6～VC10 的 type_info 比較回傳 int，呼叫端讀完整 EAX；bool 版只保證 AL，另出 int 版本。 */
EXPORT int MEMBER guest_type_equal_int(const TypeInfo* a,const TypeInfo* b){return type_compare(a,b)==0;}
EXPORT int MEMBER guest_type_not_equal_int(const TypeInfo* a,const TypeInfo* b){return type_compare(a,b)!=0;}
EXPORT int MEMBER guest_type_before_int(const TypeInfo* a,const TypeInfo* b){return type_compare(a,b)<0;}

/* VC9 的無副作用串流查詢共用此常駐映像；開檔與回呼仍由宿主 provider 承接。 */
INLINE unsigned stream_state(const void* object){return *(const unsigned*)((const char*)object+2*sizeof(void*));}
EXPORT unsigned MEMBER guest_stream_state(const void* object){return stream_state(object);}
EXPORT unsigned char MEMBER guest_stream_good(const void* object){return stream_state(object)==0;}
EXPORT unsigned char MEMBER guest_stream_eof(const void* object){return (stream_state(object)&1)!=0;}
EXPORT unsigned char MEMBER guest_stream_fail(const void* object){return (stream_state(object)&6)!=0;}
EXPORT unsigned char MEMBER guest_stream_bad(const void* object){return (stream_state(object)&4)!=0;}
EXPORT unsigned MEMBER guest_stream_exceptions(const void* object){return *(const unsigned*)((const char*)object+2*sizeof(void*)+4);}
#if defined(__i386__)
#define VC9_IOS_SIZE 40
#else
#define VC9_IOS_SIZE 72
#endif
EXPORT void* MEMBER guest_stream_buffer(const void* object){return *(void* const*)((const char*)object+VC9_IOS_SIZE);}

#include "msvcp_numeric_values.h"
/* Windows 的 long double 回傳使用 double ABI；不可採用 MinGW 的 80-bit 型別。 */
#define NUMERIC(C,T,B,F,S,D,D10,MIN,MAX,EPS,ROUND,INF,NAN,SNAN,DENORM) {MIN,MAX,EPS,ROUND,INF,NAN,SNAN,DENORM,(F)?((MAX)^(1ULL<<((B)-1))):(MIN)},
EXPORT const unsigned long long guest_numeric_values[][9]={MSVCP_NUMERIC_TYPES(NUMERIC)};
#undef NUMERIC
#define NUMERIC(C,T,B,F,S,D,D10,MIN,MAX,EPS,ROUND,INF,NAN,SNAN,DENORM) NumericIndex_##C,
enum {MSVCP_NUMERIC_TYPES(NUMERIC)};
#undef NUMERIC
/* 保留真正的浮點載入，避免編譯器先把 signaling NaN 靜態轉成 quiet NaN。 */
#define NUMERIC_FUNCTION(C,T,B,F,OP,V,INDEX) \
EXPORT T guest_numeric_##C##_##OP(void){ \
    if(F)return *(const volatile T*)&guest_numeric_values[NumericIndex_##C][INDEX];return (T)(V);}
#define NUMERIC(C,T,B,F,S,D,D10,MIN,MAX,EPS,ROUND,INF,NAN,SNAN,DENORM) \
NUMERIC_FUNCTION(C,T,B,F,min,MIN,0) NUMERIC_FUNCTION(C,T,B,F,max,MAX,1) \
NUMERIC_FUNCTION(C,T,B,F,epsilon,EPS,2) NUMERIC_FUNCTION(C,T,B,F,round_error,ROUND,3) \
NUMERIC_FUNCTION(C,T,B,F,infinity,INF,4) NUMERIC_FUNCTION(C,T,B,F,quiet_NaN,NAN,5) \
NUMERIC_FUNCTION(C,T,B,F,signaling_NaN,SNAN,6) NUMERIC_FUNCTION(C,T,B,F,denorm_min,DENORM,7) \
NUMERIC_FUNCTION(C,T,B,F,lowest,MIN,8)
MSVCP_NUMERIC_TYPES(NUMERIC)
#undef NUMERIC
/* locale::id 的物件只有一個客體 size_t。 */
EXPORT Size* MEMBER guest_locale_id_construct(Size* object,Size value){*object=value;return object;}
EXPORT void MEMBER guest_locale_id_clear(Size* object){*object=0;}
EXPORT Size* MEMBER guest_locale_id_assign(Size* object,const Size* source){*object=*source;return object;}
/* 無狀態基底的無參數建構與單參數成員在 Win32 使用不同堆疊清理大小。 */
EXPORT void MEMBER guest_empty_closure(void* object){(void)object;}
EXPORT void* MEMBER guest_string_base_assign(unsigned char* object,const unsigned char* source){*object=*source;return object;}
EXPORT void* MEMBER guest_empty_construct(void* object){return object;}
EXPORT void* MEMBER guest_numeric_assign(void* object,const void* source){(void)source;return object;}

/* MSVC complex 的兩個分量連續排列。成員與自由函式保留各自的 Win32 ABI。 */
#define COMPLEX_COMPONENTS(C,T) \
typedef struct {T real,imag;} Complex##C; \
EXPORT T guest_complex_##C##_real(const Complex##C* z){return z->real;} \
EXPORT T guest_complex_##C##_imag(const Complex##C* z){return z->imag;} \
EXPORT T MEMBER guest_complex_##C##_get_real(const Complex##C* z){return z->real;} \
EXPORT T MEMBER guest_complex_##C##_get_imag(const Complex##C* z){return z->imag;} \
EXPORT T MEMBER guest_complex_##C##_set_real(Complex##C* z,const T* x){return z->real=*x;} \
EXPORT T MEMBER guest_complex_##C##_set_imag(Complex##C* z,const T* x){return z->imag=*x;} \
EXPORT Complex##C* MEMBER guest_complex_##C##_construct(Complex##C* z,const T* x,const T* y){const Complex##C v={*x,*y};*z=v;return z;} \
EXPORT Complex##C* MEMBER guest_complex_##C##_assign(Complex##C* z,const Complex##C* v){*z=*v;return z;} \
EXPORT Complex##C* MEMBER guest_complex_##C##_assign_scalar(Complex##C* z,const T* x){const Complex##C v={*x,0};*z=v;return z;} \
EXPORT Complex##C* MEMBER guest_complex_##C##_zero(Complex##C* z){const Complex##C v={0,0};*z=v;return z;}
COMPLEX_COMPONENTS(F,float)
COMPLEX_COMPONENTS(D,double)
#undef COMPLEX_COMPONENTS

/* 直接檢查 IEEE 位元，負無窮大及 signaling NaN 也適用。 */
#define COMPLEX_TRAITS(C,T,U,SIGN,INF,NAN) \
EXPORT T guest_ctraits_##C##_Infv(T ignored){(void)ignored;union {U bits;T value;} u={INF};return u.value;} \
EXPORT T guest_ctraits_##C##_Nanv(T ignored){(void)ignored;union {U bits;T value;} u={NAN};return u.value;} \
EXPORT unsigned char guest_ctraits_##C##_Isinf(T x){union {T value;U bits;} u={x};return (u.bits&~(SIGN))==(INF);} \
EXPORT unsigned char guest_ctraits_##C##_Isnan(T x){union {T value;U bits;} u={x};return (u.bits&~(SIGN))>(INF);}
COMPLEX_TRAITS(F,float,unsigned,0x80000000U,0x7f800000U,0x7fc00000U)
COMPLEX_TRAITS(D,double,unsigned long long,0x8000000000000000ULL,0x7ff0000000000000ULL,0x7ff8000000000000ULL)
#undef COMPLEX_TRAITS

/* VC6 至 VC9 的 char_traits 靜態方法都是 cdecl。寬字元採 Windows 的 16 位元碼元。 */
#define CHAR_TRAITS(C,T,I,ORDER) \
EXPORT void guest_traits_##C##_assign(T* out,const T* value){*out=*value;} \
EXPORT T* guest_traits_##C##_fill(T* out,Size count,T value){for(Size i=0;i<count;++i)out[i]=value;return out;} \
EXPORT T* guest_traits_##C##_fill_ref(T* out,Size count,const T* value){return count?guest_traits_##C##_fill(out,count,*value):out;} \
EXPORT int guest_traits_##C##_compare(const T* lhs,const T* rhs,Size count){return C##_compare(lhs,count,rhs,count);} \
EXPORT T* guest_traits_##C##_move(T* out,const T* in,Size count){ \
    if((Size)out>(Size)in && ((Size)out-(Size)in)/sizeof(T)<count){while(count){--count;out[count]=in[count];}} \
    else for(Size i=0;i<count;++i)out[i]=in[i];return out;} \
EXPORT T* guest_traits_##C##_copy(T* out,const T* in,Size count){return guest_traits_##C##_move(out,in,count);} \
EXPORT Size guest_traits_##C##_length(const T* text){return C##_length(text);} \
EXPORT const T* guest_traits_##C##_find(const T* text,Size count,const T* needle){ \
    if(count){const T value=*needle;for(Size i=0;i<count;++i)if(text[i]==value)return text+i;}return 0;} \
EXPORT unsigned char guest_traits_##C##_eq(const T* lhs,const T* rhs){return *lhs==*rhs;} \
EXPORT unsigned char guest_traits_##C##_lt(const T* lhs,const T* rhs){return (ORDER)*lhs<(ORDER)*rhs;} \
EXPORT unsigned char guest_traits_##C##_eq_int_type(const I* lhs,const I* rhs){return *lhs==*rhs;} \
EXPORT I guest_traits_##C##_eof(void){return (I)-1;} \
EXPORT I guest_traits_##C##_not_eof(const I* value){return *value==(I)-1?0:*value;} \
EXPORT I guest_traits_##C##_to_int_type(const T* value){return (I)*value;} \
EXPORT T guest_traits_##C##_to_char_type(const I* value){return (T)*value;}
CHAR_TRAITS(D,unsigned char,int,signed char)
CHAR_TRAITS(W,unsigned short,unsigned short,unsigned short)
#undef CHAR_TRAITS
