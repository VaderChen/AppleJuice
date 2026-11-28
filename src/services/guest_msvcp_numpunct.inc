// VC6～VC9 的 numpunct 在十進位符號前存放 facet 基底與 grouping 指標。
template<class Unit> struct LegacyNumPunct {
    void** methods;
    __SIZE_TYPE__ references;
    const unsigned char* grouping;
    Unit decimal,thousands;
    const Unit* false_name;
    const Unit* true_name;
};
template<class Unit> using PunctScalar=Unit (MEMBER *)(const LegacyNumPunct<Unit>*);
#define PUNCT_SCALARS(Unit,tag) \
    EXPORT Unit MEMBER punct_decimal##tag(const LegacyNumPunct<Unit>* p){return p->decimal;} \
    EXPORT Unit MEMBER punct_thousands##tag(const LegacyNumPunct<Unit>* p){return p->thousands;} \
    EXPORT Unit MEMBER punct_call_decimal##tag(const LegacyNumPunct<Unit>* p){return reinterpret_cast<PunctScalar<Unit>>(p->methods[1])(p);} \
    EXPORT Unit MEMBER punct_call_thousands##tag(const LegacyNumPunct<Unit>* p){return reinterpret_cast<PunctScalar<Unit>>(p->methods[2])(p);}
PUNCT_SCALARS(unsigned char,8)
PUNCT_SCALARS(unsigned short,16)
#undef PUNCT_SCALARS

using PunctString=void* (MEMBER *)(void***,void*);
#define PUNCT_CALL(name,slot) \
    EXPORT void* MEMBER punct_call_##name(void*** self,void* result){ \
        reinterpret_cast<PunctString>((*self)[slot])(self,result);return result; \
    }
PUNCT_CALL(group,3)
PUNCT_CALL(false,4)
PUNCT_CALL(true,5)
#undef PUNCT_CALL

// 分別交由 VC6 的共用字串及 VC7～VC9 的短字串建構函式管理配置與例外。
template<class Unit,bool Shared> struct PunctConstructor;
#define PUNCT_CTOR(Unit,shared,tag) \
    extern "C" __declspec(dllimport) void* MEMBER tag(void*,const Unit*,const void*); \
    template<> struct PunctConstructor<Unit,shared>{static void construct(void* out,const Unit* value,const void* allocator){tag(out,value,allocator);}};
PUNCT_CTOR(unsigned char,true,punct_cow8)
PUNCT_CTOR(unsigned short,true,punct_cow16)
PUNCT_CTOR(unsigned char,false,punct_small8)
PUNCT_CTOR(unsigned short,false,punct_small16)
#undef PUNCT_CTOR

template<class Unit,bool Shared>
static void* punct_string(void* result,const Unit* source){
    const unsigned char allocator{};
    PunctConstructor<Unit,Shared>::construct(result,source,&allocator);
    return result;
}
#define PUNCT_NAMES(prefix,shared,Unit,tag) \
    EXPORT void* MEMBER prefix##false##tag(const LegacyNumPunct<Unit>* p,void* result){return punct_string<Unit,shared>(result,p->false_name);} \
    EXPORT void* MEMBER prefix##true##tag(const LegacyNumPunct<Unit>* p,void* result){return punct_string<Unit,shared>(result,p->true_name);}
#define PUNCT_TEXT(prefix,shared) \
    EXPORT void* MEMBER prefix##group(const LegacyNumPunct<unsigned char>* p,void* result){return punct_string<unsigned char,shared>(result,p->grouping);} \
    PUNCT_NAMES(prefix,shared,unsigned char,8) PUNCT_NAMES(prefix,shared,unsigned short,16)
PUNCT_TEXT(punct_,false)
PUNCT_TEXT(punct_cow_,true)
#undef PUNCT_TEXT
#undef PUNCT_NAMES

// _Tidy 釋放物件擁有的三筆 CRT 配置。三個指標的偏移在窄字元與寬字元版相同。
extern "C" __declspec(dllimport) void __cdecl punct_free(const void*);
static_assert(__builtin_offsetof(LegacyNumPunct<unsigned char>,false_name)==4*sizeof(void*));
static_assert(__builtin_offsetof(LegacyNumPunct<unsigned short>,false_name)==4*sizeof(void*));
EXPORT void MEMBER punct_tidy(const LegacyNumPunct<unsigned char>* self){
    punct_free(self->grouping);
    punct_free(self->false_name);
    punct_free(self->true_name);
}

// _Getcat 的查詢與已存在的 facet 可完全在客體完成。首次建立才交回對應 CRT。
EXPORT __attribute__((section(".rdata"))) __UINTPTR_TYPE__ const volatile punct_category_hosts[5][3]{};
EXPORT __SIZE_TYPE__ __cdecl punct_category60(){return 4;}
#define PUNCT_CAT_ONE(row,kind) \
    EXPORT __SIZE_TYPE__ __cdecl punct_cat##row##kind(void** out){ \
        if(!out || *out)return 4; \
        return reinterpret_cast<__SIZE_TYPE__ (__cdecl *)(void**)>(punct_category_hosts[row][kind])(out); \
    }
#define PUNCT_CAT_TWO(row,kind) \
    EXPORT __SIZE_TYPE__ __cdecl punct_cat##row##kind(void** out,const void* loc){ \
        if(!out || *out)return 4; \
        return reinterpret_cast<__SIZE_TYPE__ (__cdecl *)(void**,const void*)>(punct_category_hosts[row][kind])(out,loc); \
    }
#define PUNCT_CAT_SET(row,fn) fn(row,0) fn(row,1) fn(row,2)
#ifdef __i386__
PUNCT_CAT_SET(1,PUNCT_CAT_ONE)
PUNCT_CAT_SET(2,PUNCT_CAT_ONE)
#endif
PUNCT_CAT_SET(3,PUNCT_CAT_ONE)
PUNCT_CAT_SET(4,PUNCT_CAT_TWO)
#undef PUNCT_CAT_SET
#undef PUNCT_CAT_TWO
#undef PUNCT_CAT_ONE

// _Mpunct 前綴的兩個字串指標依序存放貨幣符號與正號。其餘欄位緊接在後。
// pattern 雖只有四個位元組，MSVC 的成員函式仍以呼叫者提供的位址回傳。
template<class Unit> struct MoneyPunct {
    LegacyNumPunct<Unit> prefix;
    const Unit* negative;
    int digits;
    struct Pattern {char field[4];} positive_format,negative_format;
};
using MoneyLayout=MoneyPunct<unsigned char>;
static_assert(__builtin_offsetof(MoneyLayout,digits)==7*sizeof(void*));
static_assert(__builtin_offsetof(MoneyPunct<unsigned short>,positive_format)==7*sizeof(void*)+4);
#define MONEY_NEGATIVE(tag,unit,shared) \
    EXPORT void* MEMBER tag(const MoneyPunct<unit>* self,void* result){return punct_string<unit,shared>(result,self->negative);}
MONEY_NEGATIVE(money_negative8,unsigned char,false)
MONEY_NEGATIVE(money_negative16,unsigned short,false)
MONEY_NEGATIVE(money_cow_negative8,unsigned char,true)
MONEY_NEGATIVE(money_cow_negative16,unsigned short,true)
#undef MONEY_NEGATIVE
EXPORT int MEMBER money_digits(const MoneyLayout* self){return self->digits;}
EXPORT int MEMBER money_call_digits(void*** self){
    using Method=int (MEMBER *)(void***);
    return reinterpret_cast<Method>((*self)[7])(self);
}
EXPORT void* MEMBER money_pos(const MoneyLayout* self,MoneyLayout::Pattern* out){*out=self->positive_format;return out;}
EXPORT void* MEMBER money_neg(const MoneyLayout* self,MoneyLayout::Pattern* out){*out=self->negative_format;return out;}
#define MONEY_RESULT(name,slot) \
    EXPORT void* MEMBER name(void*** self,void* result){reinterpret_cast<PunctString>((*self)[slot])(self,result);return result;}
MONEY_RESULT(money_call_negative,6)
MONEY_RESULT(money_call_pos,8)
MONEY_RESULT(money_call_neg,9)
#undef MONEY_RESULT
EXPORT void MEMBER money_tidy(const MoneyLayout* self){
    punct_tidy(&self->prefix);
    punct_free(self->negative);
}
