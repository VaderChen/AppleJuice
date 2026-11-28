#include "crt_uchar.h"
#include "crt_secure_fill.h"
#include "crt_secure_append.h"
#include "crt_path_parts.h"

typedef __UINTPTR_TYPE__ Address;
typedef unsigned char Byte;
typedef unsigned short Wide;
typedef struct {
    const Byte* mbc;
    const Wide* ctype;
    CrtUcharState* uchar_states;
} CrtMbcView;

static inline Address current_teb(void){
    Address teb;
#ifdef _WIN64
    __asm__("movq %%gs:0x30, %0" : "=r"(teb));
#else
    __asm__("movl %%fs:0x18, %0" : "=r"(teb));
#endif
    return teb;
}

static inline const CrtMbcView* current_view(void){
#ifdef _WIN64
    return (const CrtMbcView*)(current_teb()+CRT_MBC_TEB64_VIEW);
#else
    return (const CrtMbcView*)(current_teb()+CRT_MBC_TEB32_VIEW);
#endif
}

#define CRT_MBC_BYTE(name, ctype_mask, type_mask) \
    __declspec(dllexport) int name(unsigned value) { \
        if (value > 255) return 0; \
        const CrtMbcView* view = current_view(); \
        return crt_mbc_test_byte(value, ctype_mask ? view->ctype[value] : 0, \
            type_mask ? view->mbc[CRT_MBC_TYPES_OFFSET + 1 + value] : 0, ctype_mask, type_mask); \
    }
#include "crt_mbc_byte_operations.inc"
#undef CRT_MBC_BYTE

__declspec(dllexport) unsigned char* __p__mbctype(void){
    return (unsigned char*)current_view()->mbc + CRT_MBC_TYPES_OFFSET;
}

__declspec(dllexport) unsigned char* __p__mbcasemap(void){
    return (unsigned char*)current_view()->mbc + CRT_MBC_CASE_OFFSET;
}

/* 非驗證型 MBCS 計數沿用 _setmbcp 發布的每執行緒前導位元組表。 */
__declspec(dllexport) Address _mbsnlen(const Byte* text, Address limit){
    if(!limit)return 0;
    const Byte* mbc=current_view()->mbc;
    const Byte* types=mbc+CRT_MBC_TYPES_OFFSET+1;
    Address offset=0,count=0;
    while(offset<limit){
        const unsigned first=text[offset++];
        if(!first)return count;
        if(types[first]&CRT_MBC_LEAD){
            if(offset==limit)return limit;
            if(!text[offset++])return count;
        }
        ++count;
    }
    return limit;
}

#ifndef _WIN64
/* Win64 的相同常式已由 guest_crt_algorithms 提供。 */
__declspec(dllexport) Address strnlen(const char* text,Address limit){
    Address n=0;while(n<limit && text[n])++n;
    return n;
}
__declspec(dllexport) Address wcsnlen(const Wide* text,Address limit){
    Address n=0;while(n<limit && text[n])++n;
    return n;
}
#endif

typedef struct {
    const void* locinfo;
    const Byte* mbc;
} CrtGuestLocale;

static inline const Byte* lead_table(const CrtGuestLocale* locale) {
    const Byte* mbc=locale ? locale->mbc : current_view()->mbc;
    return *(const unsigned*)(mbc+8) ? mbc+CRT_MBC_TYPES_OFFSET+1 : 0;
}

static unsigned read_byte(const void* unused, Address at) {
    (void)unused;
    return *(const Byte*)at;
}

__declspec(dllimport) int __cdecl _set_errno(int);
__declspec(dllimport) void __cdecl _invalid_parameter_noinfo(void);

static unsigned path_read(void* unused,Address at,unsigned size){
    (void)unused;return size==1?*(const Byte*)at:*(const Wide*)at;
}
static void path_write(void* unused,Address at,unsigned size,unsigned value){
    (void)unused;
    if(size==1)*(Byte*)at=(Byte)value;else *(Wide*)at=(Wide)value;
}
static inline int path_status(int code,int making){
    if(code){
        _set_errno(code);
        if(code==22 || making)_invalid_parameter_noinfo();
    }
    return code;
}
#define PATH_ENTRIES(make,split,T) \
    __declspec(dllexport) int make##_s(T* dest,Address size,const T* drive,const T* dir,const T* file,const T* ext){ \
        const CrtPathAccess access={0,path_read,path_write,sizeof(T)==1?lead_table(0):0,sizeof(T)}; \
        const Address parts[]={(Address)drive,(Address)dir,(Address)file,(Address)ext}; \
        return path_status(crt_path_make(&access,(CrtPathBuffer){(Address)dest,size},parts),1); \
    } \
    __declspec(dllexport) void make(T* dest,const T* drive,const T* dir,const T* file,const T* ext){ \
        (void)make##_s(dest,(Address)-1,drive,dir,file,ext); \
    } \
    __declspec(dllexport) int split##_s(const T* path,T* drive,Address ds,T* dir,Address ps,T* file,Address fs,T* ext,Address es){ \
        const CrtPathAccess access={0,path_read,path_write,sizeof(T)==1?lead_table(0):0,sizeof(T)}; \
        const CrtPathBuffer outputs[]={{(Address)drive,ds},{(Address)dir,ps},{(Address)file,fs},{(Address)ext,es}}; \
        return path_status(crt_path_split(&access,(Address)path,outputs),0); \
    } \
    __declspec(dllexport) void split(const T* path,T* drive,T* dir,T* file,T* ext){ \
        (void)split##_s(path,drive,drive?(Address)-1:0,dir,dir?(Address)-1:0,file,file?(Address)-1:0,ext,ext?(Address)-1:0); \
    }
PATH_ENTRIES(_makepath,_splitpath,Byte)
PATH_ENTRIES(_wmakepath,_wsplitpath,Wide)
#undef PATH_ENTRIES

__declspec(dllexport) Byte* _mbsninc_l(const Byte* text, Address count, const CrtGuestLocale* locale) {
    if (!text || !count) return (Byte*)text;
    const Address bytes=crt_mbc_character_bytes(0,read_byte,lead_table(locale),(Address)text,count);
    return (Byte*)text+(unsigned)bytes;
}

__declspec(dllexport) Byte* _mbsninc(const Byte* text, Address count) {
    return _mbsninc_l(text,count,0);
}

__declspec(dllexport) Byte* _mbsstr_l(const Byte* text, const Byte* pattern, const CrtGuestLocale* locale) {
    if (pattern && !*pattern) return (Byte*)text;
    if (!text || !pattern) {
        _set_errno(22);
        _invalid_parameter_noinfo();
        return 0;
    }
    return (Byte*)crt_mbc_find_string(0,read_byte,lead_table(locale),(Address)text,(Address)pattern);
}

__declspec(dllexport) Byte* _mbsstr(const Byte* text, const Byte* pattern) {
    return _mbsstr_l(text,pattern,0);
}

static int compare_strings(const Byte* lhs,const Byte* rhs,Address count,int bytes,const CrtGuestLocale* locale) {
    if (!count) return 0;
    if (!lhs || !rhs) {
        _set_errno(22);
        _invalid_parameter_noinfo();
        return 0x7fffffff;
    }
    return crt_mbc_compare(0,read_byte,lead_table(locale),(Address)lhs,(Address)rhs,count,bytes);
}

__declspec(dllexport) int _mbscmp_l(const Byte* lhs,const Byte* rhs,const CrtGuestLocale* locale) {
    return compare_strings(lhs,rhs,(Address)-1,0,locale);
}
__declspec(dllexport) int _mbscmp(const Byte* lhs,const Byte* rhs) {
    return _mbscmp_l(lhs,rhs,0);
}
__declspec(dllexport) int _mbsncmp_l(const Byte* lhs,const Byte* rhs,Address count,const CrtGuestLocale* locale) {
    return compare_strings(lhs,rhs,count,0,locale);
}
__declspec(dllexport) int _mbsncmp(const Byte* lhs,const Byte* rhs,Address count) {
    return _mbsncmp_l(lhs,rhs,count,0);
}
__declspec(dllexport) int _mbsnbcmp_l(const Byte* lhs,const Byte* rhs,Address count,const CrtGuestLocale* locale) {
    return compare_strings(lhs,rhs,count,1,locale);
}
__declspec(dllexport) int _mbsnbcmp(const Byte* lhs,const Byte* rhs,Address count) {
    return _mbsnbcmp_l(lhs,rhs,count,0);
}

static Address decode_uchar(void* destination, const Byte* source, Address count, CrtUcharState* state,
                            enum CrtUcharFunction function) {
    if (!state) state = &current_view()->uchar_states[function];
    CrtUcharState next = *state;
    unsigned value = 0;
    const int size = crt_uchar_decode(&next, function == CrtMbrtoc16, 0, read_byte, (Address)source, count, &value);
    if (source && destination && (size >= 0 || size == CrtUcharPending)) {
        if (function == CrtMbrtoc16)
            *(Wide*)destination = (Wide)value;
        else
            *(unsigned*)destination = value;
    }
    *state = next;
    if (size == CrtUcharInvalid) _set_errno(42);
    return (Address)size;
}
static Address encode_uchar(Byte* destination, unsigned value, CrtUcharState* state,
                            enum CrtUcharFunction function) {
    if (!state) state = &current_view()->uchar_states[function];
    CrtUcharState next = *state;
    Byte bytes[4];
    const int size = crt_uchar_encode(&next, function == CrtC16rtomb, destination ? value : 0, bytes);
    if (destination)
        for (int i = 0; i < size; ++i)
            destination[i] = bytes[i];
    *state = next;
    if (size == CrtUcharInvalid) _set_errno(42);
    return (Address)size;
}
__declspec(dllexport) Address mbrtoc16(Wide* out, const Byte* src, Address length, CrtUcharState* state) {
    return decode_uchar(out, src, length, state, CrtMbrtoc16);
}
__declspec(dllexport) Address mbrtoc32(unsigned* out, const Byte* src, Address length, CrtUcharState* state) {
    return decode_uchar(out, src, length, state, CrtMbrtoc32);
}
__declspec(dllexport) Address c16rtomb(Byte* out, Wide value, CrtUcharState* state) {
    return encode_uchar(out, value, state, CrtC16rtomb);
}
__declspec(dllexport) Address c32rtomb(Byte* out, unsigned value, CrtUcharState* state) {
    return encode_uchar(out, value, state, CrtC32rtomb);
}

static void write_byte(void* unused, Address at, Byte value) {
    (void)unused;
    *(Byte*)at = value;
}

static int secure_fill(Byte* text, Address size, unsigned value, enum CrtFillLimit limit, Address count,
                       const CrtGuestLocale* locale, int multibyte) {
    const Byte* types = text && size && multibyte ? lead_table(locale) : 0;
    const int error = crt_secure_fill(0, read_byte, write_byte, types, (Address)text, size, value, limit, count);
    if (error) _set_errno(error);
    if (error == 22) _invalid_parameter_noinfo();
    return error;
}
__declspec(dllexport) int _strset_s(char* text, Address size, int value) {
    return secure_fill((Byte*)text, size, (unsigned)value, CrtFillAll, 0, 0, 0);
}
__declspec(dllexport) int _mbsset_s_l(Byte* text, Address size, unsigned value, const CrtGuestLocale* locale) {
    return secure_fill(text, size, value, CrtFillAll, 0, locale, 1);
}
__declspec(dllexport) int _mbsset_s(Byte* text, Address size, unsigned value) {
    return _mbsset_s_l(text, size, value, 0);
}
#define CRT_COUNTED_FILL(name, limit) \
    __declspec(dllexport) int name##_l(Byte* text, Address size, unsigned value, Address count, const CrtGuestLocale* locale) { \
        return secure_fill(text, size, value, limit, count, locale, 1); \
    } \
    __declspec(dllexport) int name(Byte* text, Address size, unsigned value, Address count) { \
        return name##_l(text, size, value, count, 0); \
    }
CRT_COUNTED_FILL(_mbsnset_s, CrtFillCharacters)
CRT_COUNTED_FILL(_mbsnbset_s, CrtFillBytes)
#undef CRT_COUNTED_FILL

static int secure_append(Byte* dest, Address size, const Byte* src, Address count,
                         const CrtGuestLocale* locale, int byte_limit) {
    const Byte* types = dest && size && (src || !count) ? lead_table(locale) : 0;
    const struct CrtAppendResult result = crt_secure_append(0, read_byte, write_byte, types,
        (Address)dest, size, (Address)src, count, byte_limit, count == (Address)-1);
    if (result.error) _set_errno(result.error);
    if (result.error == 22 || result.error == 34) _invalid_parameter_noinfo();
    return (int)result.status;
}
#define CRT_COUNTED_APPEND(name, bytes) \
    __declspec(dllexport) int name##_l(Byte* dest, Address size, const Byte* src, Address count, const CrtGuestLocale* locale) { \
        return secure_append(dest, size, src, count, locale, bytes); \
    } \
    __declspec(dllexport) int name(Byte* dest, Address size, const Byte* src, Address count) { \
        return name##_l(dest, size, src, count, 0); \
    }
CRT_COUNTED_APPEND(_mbsncat_s, 0)
CRT_COUNTED_APPEND(_mbsnbcat_s, 1)
#undef CRT_COUNTED_APPEND

#include "crt_error_text.h"
__declspec(dllimport) int* __cdecl _errno(void);
#include "guest_crt_state.h"
#include "crt_os_error_map.h"

/* 直接寫入目前執行緒的兩個 CRT 錯誤格位，保留 Windows LastError。 */
__declspec(dllexport) void __cdecl guest_dosmaperr(unsigned error) {
    int* cell = _errno();
    *(unsigned*)((Byte*)cell + GUEST_CRT_DOSERRNO_DELTA) = error;
    *cell = (int)crt_map_os_error(error, CrtLegacyOsError);
}

static Address error_prefix_length(void* unused, Address text, Address limit, unsigned width) {
    (void)unused;
    Address length=0;
    if(width==1)while(length<limit && ((const Byte*)text)[length])++length;
    if(width==2)while(length<limit && ((const Wide*)text)[length])++length;
    return length;
}
static void error_copy(void* unused, Address dest, Address src, Address count) {
    (void)unused;
    for(Address i=0;i<count;++i)((Byte*)dest)[i]=((const Byte*)src)[i];
}
static void error_ascii(void* unused, Address dest, unsigned width, const char* text, Address length) {
    (void)unused;
    if(width==1){
        for(Address i=0;i<length;++i)((Byte*)dest)[i]=(Byte)text[i];
        ((Byte*)dest)[length]=0;
    }else{
        for(Address i=0;i<length;++i)((Wide*)dest)[i]=(Byte)text[i];
        ((Wide*)dest)[length]=0;
    }
}
static int error_text(void* dest, Address capacity, unsigned width, const void* prefix, unsigned code) {
    if(!dest || !capacity){
        _set_errno(22);
        _invalid_parameter_noinfo();
        return 22;
    }
    const CrtErrorWriter writer={0,error_prefix_length,error_copy,error_ascii};
    crt_format_error(&writer,(Address)dest,capacity,width,(Address)prefix,code);
    return 0;
}
__declspec(dllexport) int strerror_s(char* dest, Address count, int code) {
    return error_text(dest,count,1,0,(unsigned)code);
}
__declspec(dllexport) int _wcserror_s(Wide* dest, Address count, int code) {
    return error_text(dest,count,2,0,(unsigned)code);
}
__declspec(dllexport) int _strerror_s(char* dest, Address count, const char* prefix) {
    return error_text(dest,count,1,prefix,(unsigned)*_errno());
}
__declspec(dllexport) int __wcserror_s(Wide* dest, Address count, const Wide* prefix) {
    return error_text(dest,count,2,prefix,(unsigned)*_errno());
}

#include "guest_crt_token.inc"

static void *thread_error(unsigned width,int debug,const void *prefix,unsigned code,int newline) {
    Address dest=current_teb()+crt_error_offset(sizeof(Address),width,debug);
    const CrtErrorWriter writer={0,error_prefix_length,error_copy,error_ascii};
    crt_format_thread_error(&writer,dest,width,(Address)prefix,code,newline);
    return (void *)dest;
}
__declspec(dllexport) char *strerror(int code) {return thread_error(1,0,0,(unsigned)code,0);}
__declspec(dllexport) Wide *_wcserror(int code) {return thread_error(2,0,0,(unsigned)code,0);}
__declspec(dllexport) char *_strerror(const char *prefix) {return thread_error(1,0,prefix,(unsigned)*_errno(),1);}
__declspec(dllexport) Wide *__wcserror(const Wide *prefix) {return thread_error(2,0,prefix,(unsigned)*_errno(),1);}
#ifndef _WIN64
__declspec(dllexport) char *guest_debug_strerror(int code) {return thread_error(1,1,0,(unsigned)code,0);}
__declspec(dllexport) char *guest_debug_prefix_error(const char *prefix) {return thread_error(1,1,prefix,(unsigned)*_errno(),1);}
#endif

#include "crt_random_state.h"
static inline unsigned *random_cell(unsigned slot) {
    return (unsigned *)(current_teb()+crt_random_offset(sizeof(Address),slot));
}
static inline int random_draw(unsigned *cell) {
    unsigned seed=crt_random_next(*cell^1U);
    *cell=seed^1U;
    return (int)crt_random_value(seed);
}
#define CRT_RANDOM_PAIR(slot) \
    __declspec(dllexport) void guest_srand_##slot(unsigned seed){*random_cell(slot)=seed^1U;} \
    __declspec(dllexport) int guest_rand_##slot(void){return random_draw(random_cell(slot));}
#define CRT_RANDOM_Legacy(slot) CRT_RANDOM_PAIR(slot)
#define CRT_RANDOM_Secure(slot) CRT_RANDOM_PAIR(slot)
#define CRT_RANDOM_Iso(slot) CRT_RANDOM_PAIR(slot)
#define CRT_RANDOM_Native(slot)
#define CRT_TOKEN_PROVIDER(dll,slot,version) CRT_RANDOM_##version(slot)
#include "crt_token_profiles.inc"
#undef CRT_TOKEN_PROVIDER

#include "crt_ctype_tables.h"
static inline Address *ctype_view(unsigned owner){
    return (Address *)(current_teb()+crt_ctype_view_offset(sizeof(Address),owner));
}
#define CRT_CTYPE_EXPORT __declspec(dllexport) Address
#define CRT_CTYPE_QUERIES(id) \
    CRT_CTYPE_EXPORT guest_ctype_cell_##id(void){return ctype_view(id)[0];} \
    CRT_CTYPE_EXPORT guest_wctype_cell_##id(void){return ctype_view(id)[1];} \
    CRT_CTYPE_EXPORT guest_ctype_value_##id(void){return *(Address *)ctype_view(id)[0];} \
    CRT_CTYPE_EXPORT guest_wctype_value_##id(void){return *(Address *)ctype_view(id)[1];}
#define CRT_CTYPE_Iso(id) CRT_CTYPE_QUERIES(id)
#define CRT_CTYPE_Secure(id) CRT_CTYPE_QUERIES(id)
#define CRT_CTYPE_Legacy(id) CRT_CTYPE_QUERIES(id)
#define CRT_CTYPE_Native(id)
#define CRT_TOKEN_PROVIDER(dll,id,version) CRT_CTYPE_##version(id)
#include "crt_token_profiles.inc"
#undef CRT_TOKEN_PROVIDER
