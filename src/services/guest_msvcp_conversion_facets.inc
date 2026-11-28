// VC10 與 VC11 的 mbstate_t 皆為四位元組，_Cvtvec 的欄位與虛擬槽位置則依版本而異。
CELL cvt_tables[2][4][11]{},cvt_public[2][4]{},cvt_parent[2]{},cvt_slow[2][4]{};
struct CvtObject {const Word* table;Word refs;};
using CvtTransfer=int (MEMBER *)(CvtObject*,Word,Word,Word,Word,Word,Word,Word);
using CvtFinish=int (MEMBER *)(CvtObject*,Word,Word,Word,Word);
using CvtLength=int (MEMBER *)(CvtObject*,Word,Word,Word,Word);
using CvtQuery=int (MEMBER *)(CvtObject*);
EXPORT int MEMBER cvt_call11_noconv(CvtObject* s){return reinterpret_cast<CvtQuery>(s->table[3])(s);}
EXPORT int MEMBER cvt_call11_max(CvtObject* s){return reinterpret_cast<CvtQuery>(s->table[4])(s);}
EXPORT int MEMBER cvt_call11_encoding(CvtObject* s){return reinterpret_cast<CvtQuery>(s->table[5])(s);}
#define CVT_DISPATCH(op,slot) \
    EXPORT int MEMBER cvt_call11_##op(CvtObject* s,Word state,Word first,Word last,Word next,Word out,Word limit,Word end){ \
        return reinterpret_cast<CvtTransfer>(s->table[slot])(s,state,first,last,next,out,limit,end);}
CVT_DISPATCH(in,6) CVT_DISPATCH(out,7)
#undef CVT_DISPATCH
EXPORT int MEMBER cvt_call11_unshift(CvtObject* s,Word a,Word b,Word c,Word d){return reinterpret_cast<CvtFinish>(s->table[8])(s,a,b,c,d);}
EXPORT int MEMBER cvt_call11_length(CvtObject* s,Word a,Word b,Word c,Word d){return reinterpret_cast<CvtLength>(s->table[9])(s,a,b,c,d);}
template<unsigned Row> static bool cvt_classic(CvtObject* self){
    const auto* v=reinterpret_cast<const unsigned*>(self+1);
    return Row?v[2]!=0 || !v[0]:!v[0];
}
template<unsigned Row,bool Input> static int cvt_transfer(CvtObject* self,Word state,Word first,Word last,Word next,Word out,Word limit,Word end){
    // C 語系每個位元組直接對應一個 UTF-16 單元。具名碼頁交回同一 CRT 的宿主服務。
    if(!cvt_classic<Row>(self))return reinterpret_cast<CvtTransfer>(cvt_slow[Row][!Input])(self,state,first,last,next,out,limit,end);
    auto src=first,dst=out;
    *reinterpret_cast<Word*>(next)=src;*reinterpret_cast<Word*>(end)=dst;
    while(src<last && dst<limit){
        if constexpr(Input){
            if(limit-dst<2)break;
            *reinterpret_cast<Wide*>(dst)=*reinterpret_cast<const unsigned char*>(src);
            ++src;dst+=2;
        }else{
            if(last-src<2)break;
            const unsigned unit=*reinterpret_cast<const Wide*>(src);
            if(unit>255)return reinterpret_cast<CvtTransfer>(cvt_slow[Row][1])(self,state,src,last,next,dst,limit,end);
            *reinterpret_cast<unsigned char*>(dst)=static_cast<unsigned char>(unit);
            src+=2;++dst;
        }
        *reinterpret_cast<Word*>(next)=src;*reinterpret_cast<Word*>(end)=dst;
    }
    return src!=last && src==first?1:0;
}
#define CVT_RANGE(ver,row) \
    EXPORT int MEMBER cvt##ver##_in(CvtObject* s,Word a,Word b,Word c,Word d,Word e,Word f,Word g){return cvt_transfer<row,true>(s,a,b,c,d,e,f,g);} \
    EXPORT int MEMBER cvt##ver##_out(CvtObject* s,Word a,Word b,Word c,Word d,Word e,Word f,Word g){return cvt_transfer<row,false>(s,a,b,c,d,e,f,g);} \
    EXPORT int MEMBER cvt##ver##_length(CvtObject* s,Word state,Word first,Word last,Word max){ \
        if(!cvt_classic<row>(s))return reinterpret_cast<CvtLength>(cvt_slow[row][3])(s,state,first,last,max); \
        return static_cast<int>(last-first<max?last-first:max);} \
    EXPORT int MEMBER cvt##ver##_unshift(CvtObject*,Word,Word first,Word,Word next){*reinterpret_cast<Word*>(next)=first;return 0;}
CVT_RANGE(10,0) CVT_RANGE(11,1)
#undef CVT_RANGE
template<unsigned Row,unsigned Kind> static void* cvt_create(CvtObject* self,Word references){
    self->table=reinterpret_cast<const Word*>(cvt_public[Row][Kind]);
    if constexpr(Row)*reinterpret_cast<unsigned*>(&self->refs)=static_cast<unsigned>(references);
    else self->refs=references;
    if constexpr(Kind>=2){
        auto* v=reinterpret_cast<unsigned*>(self+1);
        if constexpr(Row){v[0]=0;v[1]=1;v[2]=1;for(unsigned i=3;i<11;++i)v[i]=0;}
        else{v[0]=0;v[1]=0;}
    }
    return self;
}
#define CVT_CTOR(ver,row,k) \
    EXPORT void* MEMBER cvt_refs_##ver##_##k(CvtObject* s,Word n){return cvt_create<row,k>(s,n);} \
    EXPORT void MEMBER cvt_default_##ver##_##k(CvtObject* s){cvt_create<row,k>(s,0);}
CVT_CTOR(100,0,2) CVT_CTOR(100,0,3)
CVT_CTOR(110,1,0) CVT_CTOR(110,1,1) CVT_CTOR(110,1,2) CVT_CTOR(110,1,3)
#undef CVT_CTOR
template<unsigned Row,unsigned Bytes> static void* cvt_delete(CvtObject* self,unsigned flags){
    Word* block=reinterpret_cast<Word*>(self);
    const Word count=flags&2?*--block:1;
    constexpr unsigned stride=(sizeof(CvtObject)+Bytes+sizeof(Word)-1)/sizeof(Word);
    for(auto i=count;i;--i)reinterpret_cast<Word*>(self)[(i-1)*stride]=cvt_parent[Row];
    if(flags&1)reinterpret_cast<void (__cdecl *)(void*)>(coll_free)(block);
    return self;
}
EXPORT void MEMBER cvt_destroy10(CvtObject* s){s->table=reinterpret_cast<const Word*>(cvt_parent[0]);}
EXPORT void MEMBER cvt_destroy11(CvtObject* s){s->table=reinterpret_cast<const Word*>(cvt_parent[1]);}
EXPORT void* MEMBER cvt_delete10_wide(CvtObject* s,unsigned flags){return cvt_delete<0,8>(s,flags);}
EXPORT void* MEMBER cvt_delete11_wide(CvtObject* s,unsigned flags){return cvt_delete<1,44>(s,flags);}
EXPORT void* MEMBER cvt_delete11_plain(CvtObject* s,unsigned flags){return cvt_delete<1,0>(s,flags);}
