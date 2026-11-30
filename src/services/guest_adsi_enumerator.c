#include "adsi_enumerator_layout.h"

/* COM 方法於 x86 使用 stdcall，於 x64 使用 Windows 的統一呼叫慣例。 */
#define ENTRY __declspec(dllexport)
#if defined(__i386__)
#define CALL __attribute__((stdcall))
#else
#define CALL
#endif

typedef __UINT32_TYPE__ Result;
typedef struct Interface Interface;
typedef struct UnknownVtable {
    Result (CALL *query)(Interface *, const unsigned char *, Interface **);
    Result (CALL *add_ref)(Interface *);
    Result (CALL *release)(Interface *);
} UnknownVtable;
struct Interface { const UnknownVtable *vtable; };

typedef struct Container Container;
typedef struct {
    UnknownVtable unknown;
    void (CALL *dispatch[4])(void);
    void (CALL *get_count)(void);
    Result (CALL *get_new_enum)(Container *, Interface **);
} ContainerVtable;
struct Container { const ContainerVtable *vtable; };

typedef struct Enumerator Enumerator;
typedef struct {
    UnknownVtable unknown;
    Result (CALL *next)(Enumerator *, unsigned, void *, unsigned *);
} EnumeratorVtable;
struct Enumerator { const EnumeratorVtable *vtable; };
_Static_assert(__builtin_offsetof(ContainerVtable, get_new_enum) == 8 * sizeof(void *), "IADsContainer ABI");
_Static_assert(__builtin_offsetof(EnumeratorVtable, next) == 3 * sizeof(void *), "IEnumVARIANT ABI");

ENTRY Result CALL ADsBuildEnumerator(Container *container, Interface **enumerator) {
    if (!enumerator) return 0x80005008U;
    *enumerator = 0;
    if (!container) return 0x80005008U;
    Interface *unknown = 0;
    Result status = container->vtable->get_new_enum(container, &unknown);
    if (status & 0x80000000U) return status;
    if (!unknown) return 0x80004002U;
    status = unknown->vtable->query(unknown, adsi_enum_iid, enumerator);
    unknown->vtable->release(unknown);
    return status;
}

ENTRY Result CALL ADsEnumerateNext(Enumerator *enumerator, unsigned count, void *values, unsigned *fetched) {
    if (!enumerator || (!values && count) || (!fetched && count != 1)) return 0x80005008U;
    return enumerator->vtable->next(enumerator, count, values, fetched);
}

ENTRY Result CALL ADsFreeEnumerator(Interface *enumerator) {
    if (!enumerator) return 0x80005008U;
    enumerator->vtable->release(enumerator);
    return 0;
}

#include "ntds_mangled_name.h"

static Result crack_rdn(const unsigned char *name, unsigned length, unsigned width,
                        unsigned char *guid, unsigned *kind) {
    struct NtdsMangledName parsed;
    if (!ntds_mangled_name(name,length,width,NtdsUnquotedValue,&parsed)) return 0;
    if (guid) for (unsigned i=0;i<sizeof(parsed.guid);++i) guid[i]=parsed.guid[i];
    if (kind) *kind=parsed.kind;
    return 1;
}

static Result is_mangled(const unsigned char *name, size_t length, unsigned width,
                         enum NtdsNameForm form, unsigned desired) {
    struct NtdsMangledName parsed;
    return (desired==1 || desired==2) && ntds_mangled_name(name,length,width,form,&parsed)==desired;
}
#define NTDS_NAME_APIS(suffix, unit) \
    ENTRY Result CALL DsCrackUnquotedMangledRdn##suffix(const unit *s,unsigned n,unsigned char *id,unsigned *kind) { \
        return crack_rdn((const unsigned char *)s,n,sizeof(unit),id,kind); \
    } \
    ENTRY Result CALL DsIsMangledRdnValue##suffix(const unit *s,unsigned n,unsigned desired) { \
        return is_mangled((const unsigned char *)s,n,sizeof(unit),NtdsRdnValue,desired); \
    } \
    ENTRY Result CALL DsIsMangledDn##suffix(const unit *s,unsigned desired) { \
        if (!s || (desired!=1 && desired!=2)) return 0; \
        size_t n=0; while (s[n]) ++n; \
        return is_mangled((const unsigned char *)s,n,sizeof(unit),NtdsDistinguishedName,desired); \
    }
NTDS_NAME_APIS(A, unsigned char)
NTDS_NAME_APIS(W, unsigned short)
#undef NTDS_NAME_APIS

#include "ntds_rdn_value.h"
#define NTDS_RDN_ENTRY(name, suffix, unit, convert) \
    ENTRY Result CALL name##suffix(unsigned n,const unit *s,unsigned *length,unit *out) { \
        return convert((const unsigned char *)s,n,sizeof(unit),length,(unsigned char *)out); \
    }
NTDS_RDN_ENTRY(DsQuoteRdnValue,A,unsigned char,ntds_quote)
NTDS_RDN_ENTRY(DsQuoteRdnValue,W,unsigned short,ntds_quote)
NTDS_RDN_ENTRY(DsUnquoteRdnValue,A,unsigned char,ntds_unquote)
NTDS_RDN_ENTRY(DsUnquoteRdnValue,W,unsigned short,ntds_unquote)
#undef NTDS_RDN_ENTRY

ENTRY Result CALL DsGetRdnW(const unsigned short **dn,unsigned *length,const unsigned short **key,
                            unsigned *key_length,const unsigned short **value,unsigned *value_length) {
    if (!dn || !length || !key || !key_length || !value || !value_length) return 87;
    struct NtdsRdnParts parts;
    const unsigned short *start=*dn;
    unsigned n=*length;
    unsigned status=ntds_first_rdn((const unsigned char *)start,n,&parts);
    if (status) return status;
    *key=start+parts.key;
    *key_length=parts.key_length;
    *value=start+parts.value;
    *value_length=parts.value_length;
    *dn=start+parts.rest;
    *length=n-parts.rest;
    return 0;
}

#include "ntds_spn_format.h"
__declspec(dllimport) void *CALL LocalAlloc(unsigned,size_t);
__declspec(dllimport) void *CALL LocalFree(void *);
__declspec(dllimport) int CALL RtlIpv4StringToAddressExW(const unsigned short *, unsigned char, void *, unsigned short *);
__declspec(dllimport) int CALL RtlIpv6StringToAddressExW(const unsigned short *, void *, unsigned *, unsigned short *);

/* 只有帶轉介且名稱可能是數值位址時，才進入既有的 ntdll 位址解析服務。 */
static int spn_numeric_host(const void *name,unsigned width) {
    unsigned short literal[257],port;
    unsigned address[4],scope;
    for (size_t i=0;i<sizeof(literal)/sizeof(*literal);++i) {
        unsigned c=ntds_spn_unit(name,i,width);
        if (c>127) return 0;
        literal[i]=(unsigned short)c;
        if (!c) {
            return !RtlIpv4StringToAddressExW(literal,0,address,&port) ||
                   !RtlIpv6StringToAddressExW(literal,address,&scope,&port);
        }
    }
    return 0;
}

static Result make_spn(const void *cls,const void *service,const void *instance,unsigned short port,
                       const void *referrer,unsigned width,unsigned *length,void *output) {
    if (!cls || !service || !length) return 87;
    const void *suffix=instance?service:0;
    if (referrer && spn_numeric_host(service,width)) suffix=referrer;
    struct NtdsSpnLayout layout;
    unsigned status=ntds_measure_spn(cls,instance?instance:service,port,suffix,width,&layout);
    if (status) return status;
    unsigned capacity=*length;
    *length=layout.length;
    if (!output || capacity<layout.length) return 111;
    const size_t bytes=(size_t)layout.length*width;
    for (unsigned i=0;i<3;++i) {
        if (!layout.parts[i]) continue;
        const uintptr_t src=(uintptr_t)layout.parts[i],dst=(uintptr_t)output;
        const size_t source_bytes=(layout.sizes[i]+1)*width;
        if (dst>=src?dst-src<source_bytes:src-dst<bytes) {
            unsigned char *copy=LocalAlloc(0,bytes);
            if (!copy) return 8;
            ntds_write_spn(&layout,copy);
            for (size_t j=0;j<bytes;++j) ((unsigned char *)output)[j]=copy[j];
            LocalFree(copy);
            return 0;
        }
    }
    ntds_write_spn(&layout,output);
    return 0;
}

#define NTDS_MAKE_SPN(suffix,unit) \
    ENTRY Result CALL DsMakeSpn##suffix(const unit *cls,const unit *service,const unit *instance,unsigned short port, \
                                        const unit *referrer,unsigned *length,unit *output) { \
        return make_spn(cls,service,instance,port,referrer,sizeof(unit),length,output); \
    }
NTDS_MAKE_SPN(A,unsigned char)
NTDS_MAKE_SPN(W,unsigned short)
#undef NTDS_MAKE_SPN

#include "ntds_spn_parse.h"

static int numeric_host_slice(const void *text,size_t count,unsigned width) {
    unsigned short literal[257],port;
    unsigned address[4],scope;
    if (count>=sizeof(literal)/sizeof(*literal)) return 0;
    for (size_t i=0;i<count;++i) literal[i]=(unsigned short)ntds_spn_unit(text,i,width);
    literal[count]=0;
    return !RtlIpv6StringToAddressExW(literal,address,&scope,&port);
}

static Result crack_spn(const void *text,unsigned count,int counted,unsigned width,
                        unsigned *length[3],void *buffer[3],unsigned short *port) {
    if (!text) return 87;
    if (!counted) {
        while (ntds_spn_unit(text,count,width)) {
            if (count==SIZE_MAX/width-1 || count==UINT32_MAX) return 534;
            ++count;
        }
    }
    struct NtdsSpnParts parts;
    unsigned status=ntds_parse_spn(text,count,width,numeric_host_slice,&parts);
    if (status) return status;
    unsigned capacity[3];
    for (unsigned i=0;i<3;++i) capacity[i]=length[i] && buffer[i]?*length[i]:0;
    status=ntds_spn_output_status(&parts,capacity);
    const size_t bytes=(size_t)count*width;
    void *copy=0;
    if (!status) {
        for (unsigned i=0;i<3;++i) {
            if (!capacity[i]) continue;
            uintptr_t src=(uintptr_t)text,dst=(uintptr_t)buffer[i];
            if (dst>=src?dst-src<bytes:src-dst<(parts.field[i].count+1)*width) {
                copy=LocalAlloc(0,bytes);
                if (!copy) return 8;
                for (size_t j=0;j<bytes;++j) ((unsigned char *)copy)[j]=((const unsigned char *)text)[j];
                text=copy;
                break;
            }
        }
    }
    for (unsigned i=0;i<3;++i) {
        if (!capacity[i]) continue;
        struct NtdsSpnField field=parts.field[i];
        *length[i]=(unsigned)field.count+1;
        if (status) continue;
        for (size_t j=0;j<field.count;++j)
            ntds_spn_put(buffer[i],j,width,ntds_spn_unit(text,field.start+j,width));
        ntds_spn_put(buffer[i],field.count,width,0);
    }
    if (!status && port) *port=parts.port;
    if (copy) LocalFree(copy);
    return status;
}

#define CRACK_PARAMETERS(unit) unsigned *nc,unit *cls,unsigned *ns,unit *service,unsigned *ni,unit *instance,unsigned short *port
#define CRACK_BODY(unit,n,counted) \
    unsigned *length[]={nc,ns,ni}; void *buffers[]={cls,service,instance}; \
    return crack_spn(text,n,counted,sizeof(unit),length,buffers,port);
#define NTDS_CRACK_SPN(suffix,unit) \
    ENTRY Result CALL DsCrackSpn##suffix(const unit *text,CRACK_PARAMETERS(unit)) { CRACK_BODY(unit,0,0) } \
    ENTRY Result CALL DsCrackSpn2##suffix(const unit *text,unsigned count,CRACK_PARAMETERS(unit)) { CRACK_BODY(unit,count,1) }
NTDS_CRACK_SPN(A,unsigned char)
NTDS_CRACK_SPN(W,unsigned short)
#undef NTDS_CRACK_SPN
#undef CRACK_BODY
#undef CRACK_PARAMETERS
