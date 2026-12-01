/* C++/CX 純量值在物件開頭直接保存數值。Win32 的公開成員是 __cdecl，
 * this 在堆疊第一格；IPropertyValue 的虛擬函式則遵循 COM 的呼叫慣例。 */
#include <stdint.h>
#if defined(__i386__) && defined(_WIN32)
#define COMCALL __attribute__((stdcall))
#else
#define COMCALL
#endif

typedef struct {void **vtable;} Inspectable;
typedef int32_t (COMCALL *QueryInterface)(Inspectable *,const void *,Inspectable **);
typedef uint32_t (COMCALL *Release)(Inspectable *);
typedef int32_t (COMCALL *GetProperty)(Inspectable *,void *);
static const struct {uint32_t a;uint16_t b,c;unsigned char d[8];} iid_property_value={
    0x4bd682dd,0x7554,0x40e9,{0x9a,0x9b,0x82,0x65,0x4e,0xde,0x7e,0x62}
};

static int unbox(Inspectable *object,unsigned slot,void *destination){
    /* WinRT PropertyType 未定義帶符號的 8 位元整數，沒有相應的取值槽。 */
    if(!slot || !object)return 0;
    Inspectable *property=0;
    if(((QueryInterface)object->vtable[0])(object,&iid_property_value,&property)<0 || !property)return 0;
    int32_t result=((GetProperty)property->vtable[slot])(property,destination);
    ((Release)property->vtable[2])(property);
    return result>=0;
}

static uint32_t hash_integer(uint32_t value){return value;}
static uint32_t hash_boolean(unsigned char value){return value!=0;}
static uint32_t hash_repeat16(uint16_t value){return (uint32_t)value*UINT32_C(0x10001);}
static uint32_t hash_fold64(uint64_t value){return (uint32_t)value^(uint32_t)(value>>32);}
static uint32_t hash_single(float value){
    uint32_t bits;__builtin_memcpy(&bits,&value,sizeof(bits));
    return (bits&UINT32_C(0x7fffffff))?bits:0;
}
static uint32_t hash_real64(double value){
    uint64_t bits;__builtin_memcpy(&bits,&value,sizeof(bits));
    return (bits&UINT64_C(0x7fffffffffffffff))?hash_fold64(bits):0;
}
static unsigned char normal_Boolean(unsigned char value){return value!=0;}
#define NORMAL_boolean(v) normal_Boolean(v)
#define NORMAL_repeat16(v) (v)
#define NORMAL_integer(v) (v)
#define NORMAL_fold64(v) (v)
#define NORMAL_single(v) (v)
#define NORMAL_real64(v) (v)
#define VCCORLIB_SCALAR(tag,type,owner,abi,hash,slot) \
    type* init_##tag(type *self,type value){*self=NORMAL_##hash(value);return self;} \
    uint32_t hash_##tag(const type *self){return hash_##hash(*self);} \
    unsigned char equals_##tag(const type *self,Inspectable *object){ \
        type other;return unbox(object,slot,&other) && NORMAL_##hash(*self)==NORMAL_##hash(other); \
    }
#include "vccorlib_scalar_types.inc"
#undef VCCORLIB_SCALAR

uint32_t hash_Guid(const uint32_t *data1){return *data1;}

typedef struct { float x, y; } Point;
typedef struct { float width, height; } Size;
typedef struct { float x, y, width, height; } Rect;
typedef struct { int64_t ticks; int32_t kind; } Duration;
enum { Automatic, TimeSpan, Forever };

_Static_assert(sizeof(Point) == 8 && sizeof(Size) == 8 && sizeof(Rect) == 16, "WinRT geometry ABI");
_Static_assert(sizeof(Duration) == 16 && __builtin_offsetof(Duration, kind) == 8, "WinRT Duration ABI");

static float smaller(float a, float b) { return a < b ? a : b; }
static float larger(float a, float b) { return a > b ? a : b; }
static float span(float start, float end) { return larger(end - start, 0.0f); }

/* C++/CX 的靜態成員以呼叫端提供的空間傳回這些值型別，包括 8 位元組的 Size。 */
Size *size_empty(Size *out) {
    *out = (Size){-__builtin_inff(), -__builtin_inff()};
    return out;
}

Rect *rect_empty(Rect *out) {
    *out = (Rect){__builtin_inff(), __builtin_inff(), -__builtin_inff(), -__builtin_inff()};
    return out;
}

Rect *rect_from_points(Rect *out, Point a, Point b) {
    float x = smaller(a.x, b.x), y = smaller(a.y, b.y);
    *out = (Rect){x, y, span(x, larger(a.x, b.x)), span(y, larger(a.y, b.y))};
    return out;
}

Rect *rect_from_size(Rect *out, Point origin, Size size) {
    if (size.width < 0.0f) return rect_empty(out);
    *out = (Rect){origin.x, origin.y, size.width, size.height};
    return out;
}

float rect_right(const Rect *r) { return r->width < 0.0f ? -__builtin_inff() : r->x + r->width; }
float rect_bottom(const Rect *r) { return r->width < 0.0f ? -__builtin_inff() : r->y + r->height; }

static int contains_axis(float start, float extent, float point) {
    return point >= start && point - extent <= start;
}

unsigned char rect_contains(const Rect *r, Point p) {
    return contains_axis(r->x, r->width, p.x) && contains_axis(r->y, r->height, p.y);
}

static int overlaps_axis(float a, float a_extent, float b, float b_extent) {
    return b <= a + a_extent && a <= b + b_extent;
}

unsigned char rect_intersects(const Rect *a, Rect b) {
    return a->width >= 0.0f && b.width >= 0.0f &&
           overlaps_axis(a->x, a->width, b.x, b.width) &&
           overlaps_axis(a->y, a->height, b.y, b.height);
}

void rect_intersect(Rect *a, Rect b) {
    if (!rect_intersects(a, b)) {
        a->width = a->height = -1.0f;
        return;
    }
    float x = larger(a->x, b.x), y = larger(a->y, b.y);
    *a = (Rect){x, y, span(x, smaller(rect_right(a), rect_right(&b))),
                      span(y, smaller(rect_bottom(a), rect_bottom(&b)))};
}

static float union_extent(float a, float a_extent, float b, float b_extent) {
    if (a_extent == -__builtin_inff() || b_extent == -__builtin_inff()) return -__builtin_inff();
    return span(smaller(a, b), larger(a + a_extent, b + b_extent));
}

void rect_union(Rect *a, Rect b) {
    if (a->width < 0.0f) {
        rect_empty(a);
    } else if (!(b.width < 0.0f)) {
        *a = (Rect){smaller(a->x, b.x), smaller(a->y, b.y),
                    union_extent(a->x, a->width, b.x, b.width),
                    union_extent(a->y, a->height, b.y, b.height)};
    }
}

void rect_union_point(Rect *a, Point p) {
    Rect point_rect;
    rect_from_points(&point_rect, p, p);
    rect_union(a, point_rect);
}

static Duration *duration_result(Duration *out, int kind, uint64_t ticks) {
    out->kind = kind;
    __builtin_memcpy(&out->ticks, &ticks, sizeof(ticks));
    return out;
}

Duration *duration_add(Duration *out, Duration a, Duration b) {
    if (a.kind == TimeSpan && b.kind == TimeSpan)
        return duration_result(out, TimeSpan, (uint64_t)a.ticks + (uint64_t)b.ticks);
    return duration_result(out, a.kind == Automatic || b.kind == Automatic ? Automatic : Forever, 0);
}

Duration *duration_subtract(Duration *out, Duration a, Duration b) {
    if (a.kind == TimeSpan && b.kind == TimeSpan)
        return duration_result(out, TimeSpan, (uint64_t)a.ticks - (uint64_t)b.ticks);
    return duration_result(out, a.kind == Forever && b.kind == TimeSpan ? Forever : Automatic, 0);
}

unsigned char duration_less(Duration a, Duration b) {
    return a.kind == TimeSpan && (b.kind == Forever || (b.kind == TimeSpan && a.ticks < b.ticks));
}
unsigned char duration_greater(Duration a, Duration b) { return duration_less(b, a); }
unsigned char duration_less_equal(Duration a, Duration b) {
    if (a.kind == Automatic || b.kind == Automatic) return a.kind == b.kind;
    return !duration_less(b, a);
}
unsigned char duration_greater_equal(Duration a, Duration b) { return duration_less_equal(b, a); }

int duration_compare(Duration a, Duration b) {
    if (a.kind == Automatic || b.kind == Automatic) return (b.kind == Automatic) - (a.kind == Automatic);
    return (int)duration_less(b, a) - (int)duration_less(a, b);
}

#include "guest_vccorlib_runtime.inc"
