#include "msvcp_ios_words.hpp"
extern "C" __declspec(dllimport) Size __cdecl AllocateIosNode(unsigned);
using WordEvent=void (__cdecl *)(unsigned,Size,int);
EXPORT const volatile Size ios_word_cells[9]={};
template<unsigned version> static Size find_ios_word(Size object,unsigned index){
    return x64arm::msvcp_ios::find_word(DirectIosFormat{},object,{sizeof(Size),version},index,AllocateIosNode);
}
template<unsigned version> static void call_ios_events(Size object,unsigned event){
    const auto head=x64arm::msvcp_ios::event_head({sizeof(Size),version});
    for(auto node=DirectIosFormat::pointer(object+head);node;node=DirectIosFormat::pointer(node)){
        const auto fn=reinterpret_cast<WordEvent>(DirectIosFormat::pointer(node+2*sizeof(Size)));
        fn(event,object,DirectIosFormat::count(node+sizeof(Size)));
    }
}
template<unsigned version> static void tidy_ios_words(Size object){
    call_ios_events<version>(object,0);
    const auto words=x64arm::msvcp_ios::word_head({sizeof(Size),version});
    for(unsigned i=0;i<2;++i){
        const auto head=object+words+i*sizeof(Size);
        auto node=DirectIosFormat::pointer(head);
        while(node){const auto next=DirectIosFormat::pointer(node);free(reinterpret_cast<void*>(node));node=next;}
        DirectIosFormat::put_pointer(head,0);
    }
}
#define IOS_WORDS(ver) \
    EXPORT Size MEMBER ios_words##ver##_find(Size s,unsigned idx){return find_ios_word<ver>(s,idx);} \
    EXPORT Size MEMBER ios_words##ver##_integer(Size s,unsigned idx){return find_ios_word<ver>(s,idx)+sizeof(Size)+4;} \
    EXPORT Size MEMBER ios_words##ver##_pointer(Size s,unsigned idx){return find_ios_word<ver>(s,idx)+sizeof(Size)+8;} \
    EXPORT void MEMBER ios_words##ver##_register(Size s,Size fn,unsigned idx){x64arm::msvcp_ios::register_event(DirectIosFormat{},s,{sizeof(Size),ver},fn,idx,AllocateIosNode);} \
    EXPORT void MEMBER ios_words##ver##_call(Size s,unsigned event){call_ios_events<ver>(s,event);} \
    EXPORT void MEMBER ios_words##ver##_tidy(Size s){tidy_ios_words<ver>(s);}
IOS_WORDS(60)
IOS_WORDS(90)
IOS_WORDS(100)
#undef IOS_WORDS
#ifdef __i386__
EXPORT void __cdecl ios_words90_tidy_cdecl(Size s){tidy_ios_words<90>(s);}
#endif
#define IOS_INDEX(ver,i) \
    EXPORT unsigned __cdecl ios_words##ver##_allocate(){return __atomic_fetch_add(reinterpret_cast<unsigned*>(ios_word_cells[i]),1U,__ATOMIC_SEQ_CST);}
IOS_INDEX(60,0)
#ifdef __i386__
IOS_INDEX(70,1)
IOS_INDEX(71,2)
#endif
IOS_INDEX(80,3)
IOS_INDEX(90,4)
IOS_INDEX(100,5)
IOS_INDEX(110,6)
IOS_INDEX(120,7)
IOS_INDEX(140,8)
#undef IOS_INDEX
EXPORT Size __cdecl ios_words80_index(){return ios_word_cells[3];}
EXPORT Size __cdecl ios_words90_index(){return ios_word_cells[4];}
