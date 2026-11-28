/* Win32 FLOATING_SAVE_AREA 的暫存器陣列按 ST(i) 排列，tag 則依實體暫存器排列。
   例外發生後保存的指令與資料位址已由 FPU 算出，不需要重新解算有效位址。 */
#include "crt_ieee_record.h"
#ifndef _WIN64
/* 兩版紀錄共用 16 位元組環境與相同的數值內容，只有數值槽的對齊和間距不同。
   直接建構回呼所用的 ABI，續行時從同一份紀錄取出結果。 */
typedef struct { unsigned char value[16]; unsigned type; } X87Value;
typedef struct { _Alignas(8) X87Value data; } ClassicSlot;
typedef struct { _Alignas(16) X87Value data; } ModernSlot;
typedef struct {
    unsigned environment,cause,enable,status;
    union { ClassicSlot classic[3]; ModernSlot modern[3]; } operands;
} X87Record;
_Static_assert(sizeof(ClassicSlot)==24 && __builtin_offsetof(X87Record,operands.classic[2])==64 &&
               __builtin_offsetof(X87Record,operands.classic[2])+sizeof(ClassicSlot)==88,"早期 Win32 浮點回呼 ABI");
_Static_assert(sizeof(X87Record)==sizeof(IeeeRecord) && sizeof(ModernSlot)==sizeof(IeeeValue) &&
               __builtin_offsetof(X87Record,operands.modern[2])==__builtin_offsetof(IeeeRecord,result),
               "現代 Win32 浮點回呼 ABI");

typedef struct { unsigned char bytes[10]; } Extended80;
typedef struct {
    unsigned control, status, tags;
    const unsigned char *instruction;
    unsigned code_selector;
    unsigned char *data;
    unsigned data_selector;
    Extended80 registers[8];
    unsigned cr0;
} SavedX87;
_Static_assert(sizeof(SavedX87)==112 && __builtin_offsetof(SavedX87, registers)==28, "Win32 FP save ABI");

enum Location { St0, St1, St7=7, ConditionCodes, MemFloat, MemDouble, MemExtended, MemShort,
                MemInt, MemLongLong, MemBcd, Zero, Absent };
enum Operation { Unknown, Add, Subtract, Multiply, Divide, SquareRoot, Remainder, Compare, Convert };
typedef struct { unsigned operation, first, second, result; int pops; } X87Form;

static X87Form conversion(unsigned src, unsigned dst, int pops) {
    return (X87Form){Convert,src,Absent,dst,pops};
}
static X87Form comparison(unsigned rhs, int pops) {
    return (X87Form){Compare,St0,rhs,ConditionCodes,pops};
}
static X87Form x87_form(unsigned opcode, unsigned modrm, int classic) {
    unsigned group=(modrm>>3)&7, reg=modrm&7;
    int memory=modrm<0xc0;
    if (!(opcode&1)) {
        if (!memory && opcode==0xda)
            return modrm==0xe9 ? comparison(St1,2) : (X87Form){0};
        if (group==2 || group==3) {
            if (!memory && opcode==0xde)
                return modrm==0xd9 ? comparison(St1,2) : (X87Form){0};
            if (!memory && opcode==0xdc) return (X87Form){0};
        }
        const unsigned memory_types[]={MemFloat,MemInt,MemDouble,MemShort};
        unsigned other=memory ? memory_types[(opcode-0xd8)/2] : reg;
        if (group==2 || group==3) return comparison(other,group==3);
        const unsigned arithmetic[]={Add,Multiply,Compare,Compare,Subtract,Subtract,Divide,Divide};
        int dest_other=!memory && opcode!=0xd8;
        unsigned dest=dest_other ? other : St0;
        unsigned lhs=dest, rhs=dest_other ? St0 : other;
        if ((group==5 || group==7) && (memory || dest_other)) {
            unsigned temp=lhs; lhs=rhs; rhs=temp;
        }
        return (X87Form){arithmetic[group],lhs,rhs,dest,!memory && opcode==0xde};
    }
    if (memory) {
        const unsigned kinds[]={MemFloat,MemInt,MemDouble,MemShort};
        unsigned kind=kinds[(opcode-0xd9)/2];
        if (group==0) return conversion(kind,St0,-1);
        if (group==2 || group==3) return conversion(St0,kind,group==3);
        if (!classic && group==1 && opcode!=0xd9)
            return conversion(St0,opcode==0xdd ? MemLongLong : kind,1);
        if (opcode==0xdb && group==5) return conversion(MemExtended,St0,-1);
        if (opcode==0xdb && group==7) return conversion(St0,MemExtended,1);
        if (opcode==0xdf && group>=4) {
            unsigned extended=(group&1) ? MemLongLong : MemBcd;
            return group<6 ? conversion(extended,St0,-1) : conversion(St0,extended,1);
        }
    } else {
        if (opcode==0xd9 && group==0) return conversion(reg,St0,-1);
        if (opcode==0xd9 && modrm==0xe4) return comparison(Zero,0);
        if (opcode==0xdd && (group==2 || group==3)) return conversion(St0,reg,group==3);
        if (opcode==0xdd && (group==4 || group==5)) return comparison(reg,group==5);
    }
    return (X87Form){0};
}

static unsigned value_size(unsigned location) {
    switch(location) {
    case MemFloat: case MemInt: return 4;
    case MemDouble: case MemLongLong: return 8;
    case MemShort: return 2;
    default: return 10;
    }
}
static unsigned value_format(unsigned location) {
    switch(location) {
    case MemFloat:return 0;
    case MemDouble:return 1;
    case MemShort:return 4;
    case MemInt:return 5;
    case MemLongLong:return 6;
    case MemBcd:return 10;
    case ConditionCodes:return 11;
    default:return 2;
    }
}
static void read_x87_value(X87Value *v,const SavedX87 *fp,unsigned loc) {
    if (loc==Absent) { v->type=0; return; }
    v->type=1|(value_format(loc)<<1);
    if (loc==ConditionCodes) {
        unsigned cc=fp->status&0x4500;
        unsigned result=cc==0x4000 ? 0 : cc==0 ? 1 : cc==0x100 ? 2 : 3;
        __builtin_memcpy(v->value,&result,sizeof(result));
    } else if (loc!=Zero) {
        const unsigned char *src=loc<=St7 ? fp->registers[loc].bytes : fp->data;
        __builtin_memcpy(v->value,src,value_size(loc));
    }
}
static void set_tag(SavedX87 *fp,unsigned physical,unsigned tag) {
    unsigned shift=2*physical;
    fp->tags=(fp->tags&~(3u<<shift))|(tag<<shift);
}
static void write_x87_value(SavedX87 *fp,unsigned loc,const X87Value *v, unsigned interrupted_sp) {
    if (loc<=St7) {
        const unsigned top=(fp->status>>11)&7;
        Extended80 *st=&fp->registers[loc];
        __builtin_memcpy(st->bytes,v->value,10);
        unsigned exponent=((unsigned)st->bytes[9]<<8|st->bytes[8])&0x7fff;
        unsigned long long fraction;
        __builtin_memcpy(&fraction,st->bytes,8);
        unsigned tag=exponent==0 && fraction==0 ? 1 : (exponent==0 || exponent==0x7fff ? 2 : 0);
        set_tag(fp,(top+loc)&7,tag);
    } else if (loc==ConditionCodes) {
        static const unsigned cc[]={0x4000,0,0x100,0x4500};
        unsigned result;
        __builtin_memcpy(&result,v->value,4);
        if (result<4) fp->status=(fp->status&~0x4500u)|cc[result];
    } else if (loc!=Absent && loc!=Zero) {
        /* 避開中斷點下方已被本次例外派送覆用的堆疊。 */
        unsigned sp;
        __asm__ volatile("movl %%esp,%0":"=r"(sp));
        unsigned address=(unsigned)fp->data;
        if (address<interrupted_sp && address+4>sp) return;
        __builtin_memcpy(fp->data,v->value,value_size(loc));
    }
}
static void shift_x87(SavedX87 *fp,int pops) {
    while (pops) {
        unsigned top=(fp->status>>11)&7;
        int pop=pops>0;
        unsigned new_top=(top+(pop ? 1 : 7))&7;
        set_tag(fp,pop ? top : new_top,3);
        fp->status=(fp->status&~0x3800u)|(new_top<<11);
        Extended80 saved=fp->registers[pop ? 0 : 7];
        if (pop) __builtin_memmove(fp->registers,fp->registers+1,7*sizeof(saved));
        else __builtin_memmove(fp->registers+1,fp->registers,7*sizeof(saved));
        fp->registers[pop ? 7 : 0]=saved;
        pops+=pop ? -1 : 1;
    }
}
static unsigned post_location(unsigned loc,int pops) {
    if (loc>St7) return loc;
    int shifted=(int)loc-pops;
    return shifted<0 || shifted>7 ? Absent : (unsigned)shifted;
}
static void scaled_store(X87Value *v,const SavedX87 *fp,int overflow,unsigned loc) {
    /* x87 浮點存回的溢位／下溢例外把尚待縮放的 extended 結果留在 ST(0)。 */
    int power=loc==MemFloat ? 192 : 1536;
    if (overflow) power=-power;
    if (loc==MemFloat)
        __asm__ volatile("fildl %1; fldt %2; fscale; fstp %%st(1); fstps %0; fnclex"
                         :"=m"(v->value):"m"(power),"m"(fp->registers[0]):"st","st(1)");
    else
        __asm__ volatile("fildl %1; fldt %2; fscale; fstp %%st(1); fstpl %0; fnclex"
                         :"=m"(v->value):"m"(power),"m"(fp->registers[0]):"st","st(1)");
    v->type=loc==MemFloat ? 1 : 3;
}

__attribute__((noinline)) int __cdecl filter_x87(unsigned code, void *context, IeeeHandler handler, int classic) {
    SavedX87 *fp=(SavedX87 *)((unsigned char *)context+28);
    unsigned interrupted_sp;
    __builtin_memcpy(&interrupted_sp,(unsigned char *)context+196,4);
    unsigned op=fp->instruction[0];
    if (op<0xd8 || op>0xdf) return 0;
    X87Form form=x87_form(op,fp->instruction[1],classic);
    unsigned pc=(fp->control>>8)&3;
    X87Record r={0};
    X87Value *first_value=classic ? &r.operands.classic[0].data : &r.operands.modern[0].data;
    X87Value *second_value=classic ? &r.operands.classic[1].data : &r.operands.modern[1].data;
    X87Value *result_value=classic ? &r.operands.classic[2].data : &r.operands.modern[2].data;
    r.environment=(form.operation<<5) | ((fp->control>>10)&3) | ((pc==2 ? 1u : pc==0 ? 2u : 0u)<<2);
    r.status=ieee_flags(fp->status);
    r.enable=ieee_flags(~fp->control);
    r.cause=r.status&r.enable;
    int post=code!=0xc0000090u && code!=0xc000008eu;
    int scaled=(code==0xc0000091u || code==0xc0000093u) &&
               form.result>=MemFloat && form.result<=MemBcd;
    int pops=form.pops;
    if (!classic && post && pops<0 && !(r.cause&16) &&
        (op==0xd9 || (op==0xdb && ((fp->instruction[1]>>3)&7)==5) || op==0xdd)) pops=0;
    unsigned result=form.result;
    unsigned first=form.first, second=form.second;
    if (post && !scaled) {
        result=post_location(result,pops);
        first=post_location(first,pops);
        second=post_location(second,pops);
        if (first==result) first=Absent;
        if (second==result) second=Absent;
    }
    read_x87_value(first_value,fp,first);
    if (scaled) scaled_store(result_value,fp,code==0xc0000091u,form.result);
    else {
        read_x87_value(second_value,fp,second);
        read_x87_value(result_value,fp,result);
        if (!post) result_value->type&=~1u;
    }
    int disposition=handler((IeeeRecord *)(void *)&r);
    if (disposition!=-1) return disposition;
    if (!post && pops<0) shift_x87(fp,pops);
    write_x87_value(fp,result,result_value,interrupted_sp);
    if ((!post || scaled) && pops>0) shift_x87(fp,pops);
    fp->status&=~0xffu;
    unsigned precision=(r.environment>>2)&7;
    if (precision<=2) pc=precision==0 ? 3 : precision==1 ? 2 : 0;
    fp->control=(fp->control&~0xf3du)|((r.environment&3)<<10)|(pc<<8)|fp_flags(~r.enable);
    return disposition;
}

__declspec(dllexport) int __cdecl frameFilterX87(unsigned code, void *context, IeeeHandler handler) {
    return filter_x87(code,context,handler,0);
}
#endif
