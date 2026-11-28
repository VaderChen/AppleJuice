#include "crt_token_scan.h"

static Address* token_cell(unsigned owner,enum CrtTokenKind kind){
    Address teb;
#ifdef _WIN64
    __asm__("movq %%gs:0x30,%0":"=r"(teb));
#else
    __asm__("movl %%fs:0x18,%0":"=r"(teb));
#endif
    return (Address*)(teb+crt_token_offset(sizeof(Address),owner,kind));
}
static __attribute__((noinline)) Address token_run(Address text,Address delims,Address* context,
        int checked,enum CrtTokenKind kind,const CrtGuestLocale* locale){
    if(!delims || !context || (!text && !*context && checked)){
        _set_errno(22);_invalid_parameter_noinfo();return 0;
    }
    if(!text && !(text=*context))return 0;
    const CrtTokenAccess access={0,path_read,path_write,kind==CrtTokenWide?2U:1U,kind==CrtTokenMbc?lead_table(locale):0};
    const CrtTokenResult result=crt_token_scan(&access,text,delims);
    *context=result.next;
    return result.token;
}
#define TOKEN_ENTRY __declspec(dllexport) Address __cdecl
TOKEN_ENTRY guest_token_as(Address t,Address d,Address* c){return token_run(t,d,c,1,CrtTokenByte,0);}
TOKEN_ENTRY guest_token_ws(Address t,Address d,Address* c){return token_run(t,d,c,1,CrtTokenWide,0);}
TOKEN_ENTRY guest_token_ms(Address t,Address d,Address* c){return token_run(t,d,c,1,CrtTokenMbc,0);}
TOKEN_ENTRY guest_token_msl(Address t,Address d,Address* c,const CrtGuestLocale* l){return token_run(t,d,c,1,CrtTokenMbc,l);}
#define TOKEN_BYTE(id) TOKEN_ENTRY guest_token_##id##a(Address t,Address d){return token_run(t,d,token_cell(id,CrtTokenByte),0,CrtTokenByte,0);}
#define TOKEN_WIDE(id) TOKEN_ENTRY guest_token_##id##w(Address t,Address d){return token_run(t,d,token_cell(id,CrtTokenWide),1,CrtTokenWide,0);}
#define TOKEN_MBC(id) TOKEN_ENTRY guest_token_##id##m(Address t,Address d){return token_run(t,d,token_cell(id,CrtTokenMbc),1,CrtTokenMbc,0);}
#define TOKEN_LOCALE(id) TOKEN_ENTRY guest_token_##id##ml(Address t,Address d,const CrtGuestLocale* l){return token_run(t,d,token_cell(id,CrtTokenMbc),1,CrtTokenMbc,l);}
#define TOKEN_Legacy(id) TOKEN_BYTE(id) TOKEN_WIDE(id) TOKEN_MBC(id)
#define TOKEN_Secure(id) TOKEN_Legacy(id) TOKEN_LOCALE(id)
#define TOKEN_Iso(id) TOKEN_BYTE(id) TOKEN_MBC(id) TOKEN_LOCALE(id) \
    TOKEN_ENTRY guest_token_##id##w(Address t,Address d,Address* c){return token_run(t,d,c?c:token_cell(id,CrtTokenWide),1,CrtTokenWide,0);}
#define TOKEN_Native(id) TOKEN_WIDE(id)
#define CRT_TOKEN_PROVIDER(dll,id,version) TOKEN_##version(id)
#include "crt_token_profiles.inc"
#undef CRT_TOKEN_PROVIDER
#undef TOKEN_Native
#undef TOKEN_Iso
#undef TOKEN_Secure
#undef TOKEN_Legacy
#undef TOKEN_LOCALE
#undef TOKEN_MBC
#undef TOKEN_WIDE
#undef TOKEN_BYTE
#undef TOKEN_ENTRY
