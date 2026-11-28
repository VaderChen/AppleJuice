using Count=__SIZE_TYPE__;
using Wide=unsigned short;
#include "guest_msvcp_output_iterator.hpp"

// VC8、VC9 的 const_iterator 保存容器與目前元素。解除參照及遞增分別檢查，
// 因為兩者之間的 streambuf::overflow 可以執行客體程式並改變字串長度。
extern "C" __declspec(dllimport) void __cdecl _invalid_parameter_noinfo();
namespace {
template<class Unit> struct MoneyStringOwner {
    void* allocator;
    union {Unit local[16/sizeof(Unit)];const Unit* pointer;};
    Count size,capacity;
};
template<class Unit> struct MoneyStringCursor {
    const MoneyStringOwner<Unit>* owner;
    const Unit* current;
    void validate() const {
        if(reinterpret_cast<Count>(owner)==static_cast<Count>(-2))return;
        if(!owner)_invalid_parameter_noinfo();
        const Unit* begin=owner->capacity<16/sizeof(Unit)?owner->local:owner->pointer;
        if(reinterpret_cast<Count>(current)>=reinterpret_cast<Count>(begin)+owner->size*sizeof(Unit))
            _invalid_parameter_noinfo();
    }
};
template<class It,class Unit,class Write>
It* money_repeat(It* result,It dest,Unit value,Count count,Write write){
    while(count--)emit_numeric_unit(dest,value,write);
    *result=dest;
    return result;
}
template<class It,class Unit,class Write>
It* money_output_range(It* result,It dest,MoneyStringCursor<Unit> source,Count count,Write write){
    while(count--){
        source.validate();
        emit_numeric_unit(dest,*source.current,write);
        source.validate();
        ++source.current;
    }
    *result=dest;
    return result;
}
}
#define MONEY_OUTPUT(ver,tag,It,U,write) \
    EXPORT It* __cdecl mpout##ver##tag##_span(It* r,It d,MoneyStringCursor<U> s,Count n){return money_output_range(r,d,s,n,write);} \
    EXPORT It* __cdecl mpout##ver##tag##_repeat(It* r,It d,U c,Count n){return money_repeat(r,d,c,n,write);}
MONEY_OUTPUT(80,d,NumDest80,unsigned char,npstream90d)
MONEY_OUTPUT(80,w,NumDest80,Wide,npstream90w)
MONEY_OUTPUT(90,d,NumDest,unsigned char,npstream90d)
MONEY_OUTPUT(90,w,NumDest,Wide,npstream90w)
#undef MONEY_OUTPUT
