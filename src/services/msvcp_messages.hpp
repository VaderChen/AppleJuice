#pragma once
#include <array>
#include <string>
#include <string_view>

namespace x64arm::msvcp_messages {
struct Entry {
    std::string_view x86,x64,target;
    unsigned first,last,kind;
    std::string_view name(bool win32)const{return win32?x86:x64;}
    std::string routine(unsigned ver)const{
        if(target.ends_with('_'))return std::string(target)+std::to_string(ver)+"_"+std::to_string(kind);
        if(target=="msg_do_open")return ver<80?"msg_open_old":"msg_open_new";
        if(target=="msg_destroy")return ver==60 && kind!=3?"msg_destroy60":"destroy_old";
        if(target=="msg_init")return ver==60?(kind?"msg_init_w":"msg_init_d"):"init_empty";
        return std::string(target);
    }
    bool supports(unsigned ver,bool win32)const{
        return ver>=first && ver<=last && (win32 || (ver!=70 && ver!=71)) && (ver!=60 || kind!=2);
    }
};
#define MSG_STRING(T) "?AV?$basic_string@" T "U?$char_traits@" T "@std@@V?$allocator@" T "@2@@2@"
#define MSG_OPEN32 "HABV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@2@ABVlocale@2@@Z"
#define MSG_OPEN64 "HAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@2@AEBVlocale@2@@Z"
#define MSG_FAMILY(T,K,MSG_OWNER) \
    MSG_ROW("??0",MSG_OWNER,"QAE@I@Z","QEAA@_K@Z","msg_refs_",60,90,K), \
    MSG_ROW("??0",MSG_OWNER,"QAE@ABV_Locinfo@1@I@Z","QEAA@AEBV_Locinfo@1@_K@Z","msg_info_",60,90,K), \
    MSG_ROW("??0",MSG_OWNER,"IAE@PBDI@Z","IEAA@PEBD_K@Z","msg_named_",80,90,K), \
    MSG_ROW("??_F",MSG_OWNER,"QAEXXZ","QEAAXXZ","msg_default_",60,90,K), \
    MSG_ROW("??1",MSG_OWNER,"UAE@XZ","UEAA@XZ","msg_destroy",60,71,K), \
    MSG_ROW("??1",MSG_OWNER,"MAE@XZ","MEAA@XZ","msg_destroy",80,90,K), \
    MSG_ROW("?_Init@",MSG_OWNER,"IAEXABV_Locinfo@2@@Z","IEAAXAEBV_Locinfo@2@@Z","msg_init",60,90,K), \
    MSG_ROW("?_Getcat@",MSG_OWNER,"SAIXZ","SA_KXZ","msg_cat60",60,60,K), \
    MSG_ROW("?_Getcat@",MSG_OWNER,"SAIPAPBVfacet@locale@2@@Z","SA_KPEAPEBVfacet@locale@2@@Z","msg_cat_",70,80,K), \
    MSG_ROW("?_Getcat@",MSG_OWNER,"SAIPAPBVfacet@locale@2@PBV42@@Z","SA_KPEAPEBVfacet@locale@2@PEBV42@@Z","msg_cat_",90,90,K), \
    MSG_ROW("?open@",MSG_OWNER,"QBE" MSG_OPEN32,"QEBA" MSG_OPEN64,"msg_open",60,90,K), \
    MSG_ROW("?do_open@",MSG_OWNER,"MBE" MSG_OPEN32,"MEBA" MSG_OPEN64,"msg_do_open",60,90,K), \
    MSG_ROW("?get@",MSG_OWNER,"QBE" MSG_STRING(T) "HHHABV32@@Z","QEBA" MSG_STRING(T) "HHHAEBV32@@Z","msg_get",60,90,K), \
    MSG_ROW("?do_get@",MSG_OWNER,"MBE" MSG_STRING(T) "HHHABV32@@Z","MEBA" MSG_STRING(T) "HHHAEBV32@@Z","msg_value_",60,90,K), \
    MSG_ROW("?close@",MSG_OWNER,"QBEXH@Z","QEBAXH@Z","msg_close",60,90,K), \
    MSG_ROW("?do_close@",MSG_OWNER,"MBEXH@Z","MEBAXH@Z","msg_do_close",60,90,K)
#define MSG_ROW(P,C,X,Y,F,A,B,K) {P C X,P C Y,F,A,B,K}
inline constexpr Entry entries[]{
    MSG_FAMILY("D",0,"?$messages@D@std@@"),MSG_FAMILY("G",1,"?$messages@G@std@@"),
    MSG_FAMILY("_W",2,"?$messages@_W@std@@"),
    MSG_ROW("??0","messages_base@std@@","QAE@I@Z","QEAA@_K@Z","msg_refs_",60,90,3),
    MSG_ROW("??_F","messages_base@std@@","QAEXXZ","QEAAXXZ","msg_default_",60,90,3),
    MSG_ROW("??1","messages_base@std@@","UAE@XZ","UEAA@XZ","msg_destroy",60,90,3)
};
#undef MSG_ROW
#undef MSG_FAMILY
#undef MSG_OPEN64
#undef MSG_OPEN32
#undef MSG_STRING
inline constexpr std::array<std::string_view,3> ids{
    "?id@?$messages@D@std@@2V0locale@2@A","?id@?$messages@G@std@@2V0locale@2@A","?id@?$messages@_W@std@@2V0locale@2@A"};
}
