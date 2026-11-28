// CRT 內建 messages facet，公開包裝一律轉發至物件自身的虛擬表。
CELL message_tables[5][4][5]{},message_strings[2][2][2]{},message_prepare{},message_classic{},message_locinfo[2][2]{};
using MessageOpen=int (MEMBER *)(NumericFacet*,const void*,const void*);
using MessageGet=void* (MEMBER *)(NumericFacet*,void*,int,int,int,const void*);
using MessageClose=void (MEMBER *)(NumericFacet*,int);
using MessagePrepare=void* (__cdecl *)(void*,unsigned);
EXPORT int MEMBER msg_open(NumericFacet* self,const void* name,const void* locale){
    return reinterpret_cast<MessageOpen*>(self->table)[1](self,name,locale);
}
EXPORT void* MEMBER msg_get(NumericFacet* self,void* result,int catalog,int set,int message,const void* fallback){
    return reinterpret_cast<MessageGet*>(self->table)[2](self,result,catalog,set,message,fallback);
}
EXPORT void MEMBER msg_close(NumericFacet* self,int catalog){
    reinterpret_cast<MessageClose*>(self->table)[3](self,catalog);
}
EXPORT int MEMBER msg_open_old(NumericFacet*,const void*,const void*){return 0;}
EXPORT int MEMBER msg_open_new(NumericFacet*,const void*,const void*){return -1;}
EXPORT void MEMBER msg_do_close(NumericFacet*,int){}
EXPORT Word __cdecl msg_cat60(){return 6;}

static void message_labels(NumericFacet* self,bool wide){
    reinterpret_cast<MessagePrepare>(message_prepare)(self,wide);
}
EXPORT void MEMBER msg_init_d(NumericFacet* self,const void*){message_labels(self,false);}
EXPORT void MEMBER msg_init_w(NumericFacet* self,const void*){message_labels(self,true);}
EXPORT void MEMBER msg_destroy60(NumericFacet* self){
    auto labels=reinterpret_cast<void**>(self+1);
    const auto release=reinterpret_cast<Release>(release_storage);
    release(labels[0]);release(labels[1]);
    destroy_old(self);
}
EXPORT void* MEMBER msg_delete60(NumericFacet* self,unsigned flags){
    Word* block=reinterpret_cast<Word*>(self);
    auto count=(flags&2)?*--block:1;
    while(count)msg_destroy60(self+2*(--count));
    if(flags&1)reinterpret_cast<Release>(release_storage)(block);
    return self;
}
template<unsigned V,unsigned K> static void* message_value(NumericFacet* self,void* result,int id,const void* fallback){
    if constexpr(V==60){
        if(id==0 || id==1){
            using Text=void* (MEMBER *)(void*,const void*,Word);
            return reinterpret_cast<Text>(message_strings[0][K!=0][1])(result,reinterpret_cast<void**>(self+1)[id],0);
        }
    }
    using Copy=void* (MEMBER *)(void*,const void*);
    return reinterpret_cast<Copy>(message_strings[V!=60][K!=0][0])(result,fallback);
}
template<unsigned V,unsigned R,unsigned K> static NumericFacet* message_construct(NumericFacet* self,Word refs){
    if constexpr(V==60 && K!=3)message_labels(self,K!=0);
    self->table=reinterpret_cast<Word>(&message_tables[R][K][1]);self->refs=refs;
    return self;
}
// _Locinfo 的四個字串與鎖在同一個客體堆疊框架，建構及解構共用對應 CRT。
template<unsigned V> static void message_named_locale(const char* name){
    alignas(Word) unsigned char temp[sizeof(Word)+4*(16+3*sizeof(Word))];
    using Begin=void* (MEMBER *)(void*,const char*);
    using End=void (MEMBER *)(void*);
    reinterpret_cast<Begin>(message_locinfo[V==90][0])(temp,name);
    reinterpret_cast<End>(message_locinfo[V==90][1])(temp);
}
template<unsigned V,unsigned R,unsigned K> static Word message_category(NumericFacet** cell,const void* locale){
    if(cell && !*cell){
        if constexpr(V==90){
            // 共用 C 語系以指標保存名稱；VC9 的 _Locimp 則內嵌 basic_string<char>。
            const auto imp=*static_cast<const Word*>(locale);
            const auto field=imp+4*sizeof(Word)+8;
            const char* name;
            if(imp==message_classic)name=*reinterpret_cast<const char* const*>(field);
            else{
                const auto data=field+sizeof(Word);
                const auto capacity=*reinterpret_cast<const Word*>(data+16+sizeof(Word));
                name=capacity<16?reinterpret_cast<const char*>(data):*reinterpret_cast<const char* const*>(data);
            }
            message_named_locale<V>(name);
        }
        using Make=void* (__cdecl *)(unsigned,unsigned,void**,const void*);
        reinterpret_cast<Make>(create_facet)(V,12+K,reinterpret_cast<void**>(cell),locale);
    }
    return 6;
}
#define MSG_BASE(V,R,K) \
    EXPORT NumericFacet* MEMBER msg_refs_##V##_##K(NumericFacet* self,Word refs){return message_construct<V,R,K>(self,refs);} \
    EXPORT void MEMBER msg_default_##V##_##K(NumericFacet* self){message_construct<V,R,K>(self,0);}
#define MSG_KIND(V,R,K) MSG_BASE(V,R,K) \
    EXPORT NumericFacet* MEMBER msg_info_##V##_##K(NumericFacet* self,const void*,Word refs){return message_construct<V,R,K>(self,refs);} \
    EXPORT void* MEMBER msg_value_##V##_##K(NumericFacet* self,void* result,int,int,int id,const void* fallback){return message_value<V,K>(self,result,id,fallback);}
#define MSG_CAT1(V,R,K) MSG_KIND(V,R,K) \
    EXPORT Word __cdecl msg_cat_##V##_##K(NumericFacet** slot){return message_category<V,R,K>(slot,nullptr);}
#define MSG_CAT2(V,R,K) MSG_KIND(V,R,K) \
    EXPORT Word __cdecl msg_cat_##V##_##K(NumericFacet** slot,const void* loc){return message_category<V,R,K>(slot,loc);}
#define MSG_NAMED(V,R,K) \
    EXPORT NumericFacet* MEMBER msg_named_##V##_##K(NumericFacet* self,const char* name,Word refs){ \
        message_named_locale<V>(name);return message_construct<V,R,K>(self,refs);}
#define MSG_SET(M,V,R) M(V,R,0) M(V,R,1) M(V,R,2)
MSG_BASE(60,0,3) MSG_KIND(60,0,0) MSG_KIND(60,0,1)
#ifdef __i386__
MSG_BASE(70,1,3) MSG_SET(MSG_CAT1,70,1)
MSG_BASE(71,2,3) MSG_SET(MSG_CAT1,71,2)
#endif
MSG_BASE(80,3,3) MSG_SET(MSG_CAT1,80,3) MSG_SET(MSG_NAMED,80,3)
MSG_BASE(90,4,3) MSG_SET(MSG_CAT2,90,4) MSG_SET(MSG_NAMED,90,4)
#undef MSG_SET
#undef MSG_NAMED
#undef MSG_CAT2
#undef MSG_CAT1
#undef MSG_KIND
#undef MSG_BASE
