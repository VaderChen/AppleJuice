#include "crt_ieee_simd_lane.h"

typedef unsigned long long Xmm __attribute__((vector_size(16)));
typedef union { Xmm xmm; IeeeBits bits[2]; } Register;

/* 直接執行固定 SSE 純量指令，讓直譯與 resident AOT 共用核心的運算、
   NaN 傳遞與捨入語義。只在重算單一元素期間暫時遮罩例外。 */
#define BINARY(insn) __asm__ volatile(insn " %1,%0" : "+x"(a.xmm) : "x"(b.xmm))
#define IMMEDIATE(insn,imm) __asm__ volatile(insn " $" #imm ",%1,%0" : "+x"(a.xmm) : "x"(b.xmm))
#define PREDICATES(insn) do { switch (control & 7) { \
    case 0: IMMEDIATE(insn,0); break; case 1: IMMEDIATE(insn,1); break; \
    case 2: IMMEDIATE(insn,2); break; case 3: IMMEDIATE(insn,3); break; \
    case 4: IMMEDIATE(insn,4); break; case 5: IMMEDIATE(insn,5); break; \
    case 6: IMMEDIATE(insn,6); break; case 7: IMMEDIATE(insn,7); break; } } while (0)

static unsigned compare_flags(Register a, Register b, unsigned operation) {
    unsigned char less, equal, unordered;
#define COMPARE(insn) __asm__ volatile(insn " %4,%3; setb %0; sete %1; setp %2" \
        : "=qm"(less), "=qm"(equal), "=qm"(unordered) : "x"(a.xmm), "x"(b.xmm) : "cc")
    switch (operation) {
    case 59: COMPARE("comiss"); break;
    case 60: COMPARE("ucomiss"); break;
    case 89: COMPARE("comisd"); break;
    default: COMPARE("ucomisd"); break;
    }
#undef COMPARE
    return less | ((unsigned)unordered << 2) | ((unsigned)equal << 6);
}

static IeeeBits to_integer(Register value, unsigned operation, unsigned width) {
    const int wide = (operation >= 91 && operation <= 94) || operation >= 102;
    const int truncate = (operation >= 65 && operation <= 66) || operation == 93 ||
                         operation == 94 || operation == 100 || operation == 102;
#define CONVERT(out,suffix) do { \
    if (wide && truncate) __asm__ volatile("cvttsd2si" suffix " %1,%0" : "=r"(out) : "x"(value.xmm)); \
    else if (wide) __asm__ volatile("cvtsd2si" suffix " %1,%0" : "=r"(out) : "x"(value.xmm)); \
    else if (truncate) __asm__ volatile("cvttss2si" suffix " %1,%0" : "=r"(out) : "x"(value.xmm)); \
    else __asm__ volatile("cvtss2si" suffix " %1,%0" : "=r"(out) : "x"(value.xmm)); \
    } while (0)
#ifdef _WIN64
    if (width == 64) { IeeeBits out; CONVERT(out,"q"); return out; }
#else
    (void)width;
#endif
    unsigned out;
    CONVERT(out,"l");
#undef CONVERT
    return out;
}

static IeeeBits evaluate(unsigned operation, IeeeBits left, IeeeBits right, unsigned control,
                         unsigned width, unsigned csr, unsigned *raised) {
    Register a = {.bits={left,0}}, b = {.bits={right,0}};
    /* ROUND* 的 bit 2 選 MXCSR 的 RC，bit 3 抑制 precision exception。
       將立即值的 RC 放入暫用 MXCSR，可共用相同兩條 ROUND 指令。 */
    const int rounding = operation == 70 || operation == 71 || operation == 107 || operation == 108;
    if (rounding && !(control & 4)) csr = (csr & ~0x6000u) | ((control & 3) << 13);
    /* 下溢未遮罩時，FTZ 不適用。暫時遮罩以取得重算結果時仍保留此差異。 */
    if (!(csr & (1u << 11))) csr &= ~(1u << 15);
    unsigned saved, flags, scratch = (csr & 0xe040u) | 0x1f80u;
    __asm__ volatile("stmxcsr %0; ldmxcsr %1" : "=&m"(saved) : "m"(scratch) : "memory");
    switch (operation) {
    case 43: case 44: BINARY("addss"); break;
    case 45: case 46: BINARY("subss"); break;
    case 47: case 48: BINARY("mulss"); break;
    case 49: case 50: BINARY("divss"); break;
    case 51: case 52: BINARY("sqrtss"); break;
    case 53: case 54: BINARY("maxss"); break;
    case 55: case 56: BINARY("minss"); break;
    case 57: case 58: PREDICATES("cmpss"); break;
    case 59: case 60: case 89: case 90: a.bits[0]=compare_flags(a,b,operation); break;
    case 61: case 62: case 99:
#ifdef _WIN64
        if (width == 64) __asm__ volatile("cvtsi2ssq %1,%0" : "+x"(a.xmm) : "r"(right));
        else
#endif
        __asm__ volatile("cvtsi2ssl %1,%0" : "+x"(a.xmm) : "r"((unsigned)right));
        break;
    case 63: case 64: case 65: case 66: case 91: case 92: case 93: case 94:
    case 100: case 101: case 102: case 103:
        a.bits[0]=to_integer(b,operation,width); break;
    case 70: case 71:
        if (control & 8) { IMMEDIATE("roundss",12); } else { IMMEDIATE("roundss",4); }
        break;
    case 73: case 74: BINARY("addsd"); break;
    case 75: case 76: BINARY("subsd"); break;
    case 77: case 78: BINARY("mulsd"); break;
    case 79: case 80: BINARY("divsd"); break;
    case 81: case 82: BINARY("sqrtsd"); break;
    case 83: case 84: BINARY("maxsd"); break;
    case 85: case 86: BINARY("minsd"); break;
    case 87: case 88: PREDICATES("cmpsd"); break;
    case 95: case 96: BINARY("cvtss2sd"); break;
    case 97: case 98: BINARY("cvtsd2ss"); break;
    case 107: case 108:
        if (control & 8) { IMMEDIATE("roundsd",12); } else { IMMEDIATE("roundsd",4); }
        break;
    }
    __asm__ volatile("stmxcsr %0; ldmxcsr %1" : "=m"(flags) : "m"(saved) : "memory");
    *raised=flags & 63;
    const int integer_result = (operation >= 63 && operation <= 66) ||
                               (operation >= 91 && operation <= 94);
    if ((operation < 73 && !(integer_result && width == 64)) ||
        operation == 97 || operation == 98 || (operation >= 99 && operation <= 103))
        return (unsigned)a.bits[0];
    return a.bits[0];
}
#undef IMMEDIATE
#undef PREDICATES
#undef BINARY

/* 回呼看到原始 packed operation；交錯、水平、內積指令則依 CRT 契約
   暴露目前執行的加、減、乘。回呼未要求續行時保留整個目的運算元。 */
__declspec(dllexport) int __cdecl frameEvaluateSimd(IeeeSimdVector *v,
                                                    IeeeLaneVisitor visit, void *user) {
    const unsigned op=v->operation, n=v->lanes;
    if (op < 43 || op > 109 || (n!=1 && n!=2 && n!=4)) return 0;
    if (((op>=67 && op<=69) || op==72) && n!=4) return 0;
    if (((op>=104 && op<=106) || op==109) && n!=2) return 0;
    const int dot=op==72 || op==109;
    const int horizontal=op==68 || op==69 || op==105 || op==106;
    const unsigned stages=dot ? (op==72 ? 3 : 2) : 1;
    IeeeBits previous[4]={0};
    unsigned accumulated=0;
    for (unsigned stage=0; stage<stages; ++stage) {
        IeeeBits current[4]={0};
        for (unsigned lane=0; lane<n; ++lane) {
            IeeeSimdLane step={v->first[lane],v->second[lane],0,op,0};
            if (dot) {
                if (stage==0 && !(v->immediate & (16u<<lane))) continue;
                if (stage==0) step.operation=op==72 ? 47 : 77;
                else {
                    const unsigned swap=1u<<(stage-1);
                    /* 第二層單精度加法的左／右輸入由高半及低半交錯。 */
                    step.first=previous[stage==2 ? lane^swap : lane];
                    step.second=previous[stage==2 ? lane : lane^swap];
                    step.operation=op==72 ? 43 : 73;
                }
            } else if (horizontal) {
                const IeeeBits *source=lane<n/2 ? v->first : v->second;
                unsigned offset=(lane%(n/2))*2;
                step.first=source[offset]; step.second=source[offset+1];
                step.operation=op==68 ? 43 : op==69 ? 45 : op==105 ? 73 : 75;
            } else if (op==67 || op==104) {
                step.operation=(op==67 ? 43u : 73u)+((lane&1) ? 0 : 2);
            }
            step.result=evaluate(step.operation,step.first,step.second,v->immediate,
                                 v->integer_width,v->mxcsr,&step.raised);
            /* 遮罩狀態重算只會為 tiny 且不精確的結果設 UE。原本未遮罩時，
               精確但非零的次正規算術結果也會觸發下溢。 */
            const unsigned k=step.operation;
            if (!(v->mxcsr&(1u<<11)) && ((k>=43 && k<=50) || (k>=73 && k<=80) || k==97 || k==98)) {
                const int wide=k>=73 && k<=80;
                IeeeBits magnitude=step.result & (wide?0x7fffffffffffffffULL:0x7fffffffu);
                if (magnitude && magnitude<(wide?0x0010000000000000ULL:0x00800000u)) step.raised|=16u;
            }
            accumulated |= step.raised;
            if (step.raised & ~(v->mxcsr>>7)) {
                int disposition=visit(&step,user);
                if (disposition!=-1) return disposition;
            }
            current[lane]=step.result;
        }
        for (unsigned lane=0;lane<n;++lane) previous[lane]=current[lane];
    }
    for (unsigned lane=0;lane<n;++lane)
        v->result[lane]=dot && !(v->immediate & (1u<<lane)) ? 0 : previous[lane];
    v->raised=accumulated;
    return -1;
}

#include "crt_ieee_simd_context.h"
_Static_assert(sizeof(IeeeSimdContext)==72,"SIMD context ABI");
__declspec(dllimport) int __cdecl DecodeIeeeSimd(void *, IeeeSimdContext *, int);

static unsigned char *guest_address(IeeeBits bits) {
    return (unsigned char *)(__UINTPTR_TYPE__)bits;
}
static IeeeBits read_element(const unsigned char *address,unsigned bytes) {
    if (bytes==4) {
        unsigned value;
        __builtin_memcpy(&value,address,sizeof(value));
        return value;
    }
    IeeeBits value;
    __builtin_memcpy(&value,address,sizeof(value));
    return value;
}
static void write_element(unsigned char *address,unsigned bytes,IeeeBits value) {
    if (bytes==4) {
        unsigned low=(unsigned)value;
        __builtin_memcpy(address,&low,sizeof(low));
    } else __builtin_memcpy(address,&value,sizeof(value));
}

/* 先快照所有運算元，再允許客體回呼。只有全部元素都能續行時才提交
   暫存器與 IP；CMP 的 EFLAGS 和窄化轉換的高半部依各自指令契約寫回。 */
static int resume_simd(void *context,const IeeeSimdContext *plan,IeeeLaneVisitor visit,void *user) {
    unsigned char *saved=context;
    IeeeSimdVector v={.operation=plan->operation,.lanes=plan->lanes,.immediate=plan->immediate,
                      .integer_width=plan->integer_width};
#ifdef _WIN64
    v.mxcsr=(unsigned)read_element(saved+52,4);
#else
    v.mxcsr=(unsigned)read_element(saved+228,4);
#endif
    for (unsigned lane=0;lane<v.lanes;++lane) {
        unsigned offset=lane*plan->input_bytes;
        if (plan->left) v.first[lane]=read_element(guest_address(plan->left)+offset,plan->input_bytes);
        v.second[lane]=read_element(guest_address(plan->right)+offset,plan->input_bytes);
    }
    int disposition=frameEvaluateSimd(&v,visit,user);
    if (disposition!=-1) return disposition;
    unsigned char *out=guest_address(plan->destination);
    if (plan->flags_result) {
        unsigned flags=(unsigned)read_element(out,4);
        write_element(out,4,(flags&~0x8d5u)|(v.result[0]&0x45u));
    } else {
        for (unsigned lane=0;lane<v.lanes;++lane)
            write_element(out+lane*plan->result_bytes,plan->result_bytes,v.result[lane]);
        if(plan->clear_tail)write_element(out+v.lanes*plan->result_bytes,plan->clear_tail,0);
    }
#ifdef _WIN64
    write_element(saved+248,8,plan->next_ip);
#else
    write_element(saved+184,4,plan->next_ip);
#endif
    return disposition;
}

__declspec(dllexport) int __cdecl frameResumeSimd(void *context,IeeeLaneVisitor visit,void *user) {
    IeeeSimdContext plan;
    if (!DecodeIeeeSimd(context,&plan,0)) return 0;
    return resume_simd(context,&plan,visit,user);
}

#include "crt_ieee_record.h"
#include "crt_ieee_scaled.h"
typedef struct {
    IeeeHandler handler;
    IeeeSimdContext *plan;
    unsigned mxcsr;
} IeeeTrap;

static unsigned record_operation(unsigned op) {
    if (op>=73 && op<=90) op-=30;
    if (op>=43 && op<=52) return 1+(op-43)/2;
    if (op==53 || op==54) return 41;
    if (op==55 || op==56) return 40;
    if (op>=57 && op<=60) return 7;
    if (op==70 || op==71 || op==107 || op==108) return 9;
    if (op==65 || op==66 || op==93 || op==94 || op==100 || op==102) return 42;
    return 8;
}
static void set_value(IeeeValue *v,unsigned format,int valid,IeeeBits bits) {
    v->type=(format<<1)|(unsigned)valid;
    __builtin_memcpy(v->value.bytes,&bits,sizeof(bits));
}
static int __cdecl ieee_simd_trap(IeeeSimdLane *lane,void *user) {
    const IeeeTrap *t=user;
    const IeeeSimdContext *plan=t->plan;
    unsigned csr=t->mxcsr;
    unsigned active=lane->raised & ~(csr>>7) & 63;
    unsigned cause=active & (0u-active);
    unsigned op=record_operation(lane->operation);
    unsigned precision=(csr>>8)&3;
    IeeeRecord record={0};
    record.environment=(op<<5) | ((precision==0 ? 2u : precision==2 ? 1u : 0u)<<2) | ((csr>>13)&3);
    record.enable=ieee_flags(~(csr>>7));
    record.cause=ieee_flags(cause);
    // Status 包含故障時已累積的遮罩例外；Cause 只描述正在處理的元素。
    record.status=ieee_flags(csr|cause);
    if(plan->left) {
        set_value(&record.first,plan->input_format,1,lane->first);
        set_value(&record.second,plan->input_format,1,lane->second);
    } else set_value(&record.first,plan->input_format,1,lane->second);
    IeeeBits proposed=lane->result;
    if(cause==8 || cause==16) {
        unsigned flags;
        proposed=scaled_proposal(op,plan->input_bytes,plan->result_bytes,
                                 lane->first,lane->second,csr,cause==8,&flags);
        record.status |= ieee_flags(flags);
    }
    set_value(&record.result,plan->result_format,cause>=8,proposed);
    int disposition=t->handler(&record);
    if(disposition!=-1)return disposition;
    IeeeBits value;
    __builtin_memcpy(&value,record.result.value.bytes,sizeof(value));
    if(op==7) {
        unsigned relation=(unsigned)value;
        if(relation<4){
            if(plan->flags_result) {
                const unsigned flags[]={0x40,0,1,0x45};
                lane->result=flags[relation];
            } else {
                /* 每個 predicate 是 equal／greater／less／unordered 的集合。 */
                const unsigned predicates[]={1,4,5,8,14,11,10,7};
                lane->result=(predicates[plan->immediate&7] & (1u<<relation)) ? ~(IeeeBits)0 : 0;
            }
        }
    } else lane->result=value;
    return disposition;
}

static int filter_simd(void *context,IeeeHandler handler,int vc9) {
    IeeeSimdContext plan;
    if(!DecodeIeeeSimd(context,&plan,vc9))return 0;
    unsigned char *bytes=context;
    IeeeTrap trap={handler,&plan,(unsigned)read_element(bytes+
#ifdef _WIN64
        52
#else
        228
#endif
        ,4)};
    return resume_simd(context,&plan,ieee_simd_trap,&trap);
}
__declspec(dllexport) int __cdecl frameFilterSimd(unsigned code,void *context,IeeeHandler handler) {
    (void)code;
    return filter_simd(context,handler,0);
}
__declspec(dllexport) int __cdecl frameFilterSimd90(unsigned code,void *context,IeeeHandler handler) {
    (void)code;
    return filter_simd(context,handler,1);
}
