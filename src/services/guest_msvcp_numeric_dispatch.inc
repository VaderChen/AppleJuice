// Win64 透過指標傳入迭代器，呼叫下一層時需要獨立、16 位元組對齊的副本。
template<unsigned Words> struct NumericIterator { __UINTPTR_TYPE__ word[Words]; };
#ifdef __i386__
template<class It> using NumericIteratorArg = It;
#else
template<class It> using NumericIteratorArg = const It*;
#endif

template<unsigned Slot, class It, class... Args>
static It* facet_get(void*** self, It* result, NumericIteratorArg<It> first,
                       NumericIteratorArg<It> last, Args... args) {
    using Arg = NumericIteratorArg<It>;
    using Method = It* (MEMBER *)(void***, It*, Arg, Arg, Args...);
    auto method = reinterpret_cast<Method>((*self)[Slot]);
#ifdef __i386__
    return method(self, result, first, last, args...);
#else
    alignas(16) It first_copy = *first, last_copy = *last;
    return method(self, result, &first_copy, &last_copy, args...);
#endif
}
template<unsigned Slot, class It, class... Values>
static It* facet_put(void*** self, It* result, NumericIteratorArg<It> dest,
                       Values... values) {
    using Method = It* (MEMBER *)(void***, It*, NumericIteratorArg<It>, Values...);
    auto method = reinterpret_cast<Method>((*self)[Slot]);
#ifdef __i386__
    return method(self, result, dest, values...);
#else
    alignas(16) It dest_copy = *dest;
    return method(self, result, &dest_copy, values...);
#endif
}

#define NUM_GET(words,slot) \
    EXPORT NumericIterator<words>* MEMBER ng##words##_##slot(void*** self, NumericIterator<words>* result, \
            NumericIteratorArg<NumericIterator<words>> first, NumericIteratorArg<NumericIterator<words>> last, \
            void* ios, int* state, void* value) { \
        return facet_get<slot>(self, result, first, last, ios, state, value); \
    }
#define NUM_PUT(words,slot,tag,type) \
    EXPORT NumericIterator<words>* MEMBER np##words##_##slot##tag(void*** self, NumericIterator<words>* result, \
            NumericIteratorArg<NumericIterator<words>> dest, void* ios, unsigned fill, type value) { \
        return facet_put<slot>(self, result, dest, ios, fill, value); \
    }

#define NUM_GET_BASE(w) \
    NUM_GET(w,1) NUM_GET(w,2) NUM_GET(w,3) NUM_GET(w,4) NUM_GET(w,5) NUM_GET(w,6) \
    NUM_GET(w,7) NUM_GET(w,8) NUM_GET(w,9) NUM_GET(w,10) NUM_GET(w,11)
NUM_GET_BASE(2) NUM_GET(2,12) NUM_GET(2,13)
NUM_GET_BASE(3)

// 填充字元占一個參數位置，覆寫端依 char 或 16 位元字元寬度取值。整數保留原位元。
#define NUM_PUT_SLOTS(words,ptr,ld,db,big,integer,ul,sl,flag) \
    NUM_PUT(words,ptr,p,const void*) NUM_PUT(words,ld,d,double) NUM_PUT(words,db,d,double) \
    NUM_PUT(words,big,q,unsigned long long) NUM_PUT(words,integer,q,unsigned long long) \
    NUM_PUT(words,ul,w,unsigned long) NUM_PUT(words,sl,w,unsigned long) NUM_PUT(words,flag,b,bool)
NUM_PUT_SLOTS(2,1,2,3,4,5,6,7,8)
NUM_PUT_SLOTS(2,3,4,5,6,7,8,9,10)
NUM_PUT_SLOTS(3,1,2,3,4,5,6,7,8)
#ifdef __i386__
// VC6 x86 的 facet 沒有兩個 64 位元整數槽。
NUM_PUT(2,4,w,unsigned long) NUM_PUT(2,5,w,unsigned long) NUM_PUT(2,6,b,bool)
#endif
#undef NUM_GET_BASE
#undef NUM_PUT_SLOTS
#undef NUM_GET
#undef NUM_PUT

// money_get／money_put 另帶國際格式旗標。字串參照與 Windows long double 各自使用不同虛擬槽。
#define MONEY_GET(W,S) \
    EXPORT NumericIterator<W>* MEMBER mg##W##_##S(void*** self, NumericIterator<W>* result, \
            NumericIteratorArg<NumericIterator<W>> first, NumericIteratorArg<NumericIterator<W>> last, \
            bool international, void* ios, int* state, void* value){ \
        facet_get<S>(self,result,first,last,international,ios,state,value);return result; \
    }
#define MONEY_PUT(W,S,T) \
    EXPORT NumericIterator<W>* MEMBER mp##W##_##S(void*** self, NumericIterator<W>* result, \
            NumericIteratorArg<NumericIterator<W>> dest, bool international, void* ios, unsigned fill, T value){ \
        facet_put<S>(self,result,dest,international,ios,fill,value);return result; \
    }
#define MONEY_IO(W) MONEY_GET(W,1) MONEY_GET(W,2) MONEY_PUT(W,1,const void*) MONEY_PUT(W,2,double)
MONEY_IO(2)
MONEY_IO(3)
#undef MONEY_IO
#undef MONEY_PUT
#undef MONEY_GET

// 時間格式與修飾字元是兩個獨立的 char，即使串流字元為 16 位元亦相同。
using TimeIter = NumericIterator<2>;
#define TIME_GET(slot) \
    EXPORT TimeIter* MEMBER tg##slot(void*** self,TimeIter* result,NumericIteratorArg<TimeIter> first, \
            NumericIteratorArg<TimeIter> last,void* ios,int* state,void* date,char spec,char mod){ \
        return facet_get<slot>(self,result,first,last,ios,state,date,spec,mod); \
    }
TIME_GET(7)
TIME_GET(9)
#undef TIME_GET

// VC6 的 time_put 沒有填充字元；VC8 傳遞三個指標寬度的迭代器。
EXPORT TimeIter* MEMBER tp60(void*** self,TimeIter* result,NumericIteratorArg<TimeIter> dest,
                             void* ios,const void* date,char spec,char mod){
    return facet_put<1>(self,result,dest,ios,date,spec,mod);
}
#define TIME_PUT(words,slot) \
    EXPORT NumericIterator<words>* MEMBER tp##words##_##slot(void*** self,NumericIterator<words>* result, \
            NumericIteratorArg<NumericIterator<words>> dest,void* ios,unsigned fill,const void* date,char spec,char mod){ \
        return facet_put<slot>(self,result,dest,ios,fill,date,spec,mod); \
    }
TIME_PUT(2,1)
TIME_PUT(3,1)
TIME_PUT(2,3)
#undef TIME_PUT
