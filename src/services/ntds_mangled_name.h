#pragma once
#include <stdint.h>
#include <stddef.h>

/* AD 的刪除與名稱衝突標記位於 RDN 值末端：換行、DEL: 或 CNF:、36 個 GUID 字元。 */
enum NtdsNameForm { NtdsUnquotedValue, NtdsRdnValue, NtdsDistinguishedName };
struct NtdsMangledName { unsigned char guid[16]; unsigned kind; };

static inline unsigned ntds_name_char(const unsigned char *p, size_t i, unsigned width) {
    if (width == 1) return p[i];
    return p[2*i] | ((unsigned)p[2*i+1] << 8);
}
static inline int ntds_hex(unsigned c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    c |= 32U;
    return c >= 'a' && c <= 'f' ? (int)(c - 'a' + 10) : -1;
}
static inline unsigned ntds_parse_suffix(const unsigned char *s, struct NtdsMangledName *result) {
    unsigned kind;
    if ((s[0]|32)=='d' && (s[1]|32)=='e' && (s[2]|32)=='l') kind=1;
    else if ((s[0]|32)=='c' && (s[1]|32)=='n' && (s[2]|32)=='f') kind=2;
    else return 0;
    if (s[3]!=':') return 0;
    /* GUID 前三個欄位在 Windows 記憶體使用小端序，後八個位元組依字串順序保存。 */
    static const unsigned char order[]={3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    unsigned at=4;
    for (unsigned i=0;i<16;++i) {
        if ((i==4 || i==6 || i==8 || i==10) && s[at++]!='-') return 0;
        int hi=ntds_hex(s[at++]), lo=ntds_hex(s[at++]);
        if (hi<0 || lo<0) return 0;
        result->guid[order[i]]=(unsigned char)((hi<<4)|lo);
    }
    result->kind=kind;
    return kind;
}

static inline int ntds_separator(unsigned c) { return c==',' || c==';' || c=='+'; }
static inline unsigned ntds_mangled_name(const unsigned char *p, size_t length, unsigned width,
                                         enum NtdsNameForm form, struct NtdsMangledName *result) {
    unsigned char suffix[40];
    if (!p || length<41 || length>SIZE_MAX/width) return 0;
    if (form!=NtdsDistinguishedName) {
        const size_t start=length-41;
        if (ntds_name_char(p,start,width)=='\n') {
            for (unsigned i=0;i<40;++i) {
                const unsigned c=ntds_name_char(p,start+1+i,width);
                suffix[i]=(unsigned char)(c<=127?c:255);
            }
            /* 未加引號的值可以包含引號或反斜線；原樣辨識後綴即可。 */
            const unsigned raw=ntds_parse_suffix(suffix,result);
            if (raw) return raw;
        }
        if (form==NtdsUnquotedValue) return 0;
    }
    size_t at=0;
    if (form==NtdsDistinguishedName) {
        while (at<length && ntds_name_char(p,at,width)!='=') {
            unsigned c=ntds_name_char(p,at++,width);
            if (!c || ntds_separator(c) || c=='"' || c=='\\') return 0;
        }
        if (!at || at==length) return 0;
        ++at;
    }
    int quoted=at<length && ntds_name_char(p,at,width)=='"';
    if (quoted) ++at;
    size_t used=sizeof(suffix)+1;
    while (at<length) {
        unsigned c=ntds_name_char(p,at++,width);
        if (c=='"') {
            if (!quoted) return 0;
            quoted=0;
            while (at<length && ntds_name_char(p,at,width)==' ') ++at;
            if (at!=length && !(form==NtdsDistinguishedName && ntds_separator(ntds_name_char(p,at,width)))) return 0;
            break;
        }
        if (!quoted && form==NtdsDistinguishedName && ntds_separator(c)) break;
        if (c=='\\') {
            if (at==length) return 0;
            c=ntds_name_char(p,at++,width);
            const int hi=ntds_hex(c);
            if (hi>=0) {
                if (at==length) return 0;
                const int lo=ntds_hex(ntds_name_char(p,at++,width));
                if (lo<0) return 0;
                c=(unsigned)((hi<<4)|lo);
            }
        }
        if (c=='\n') used=0;
        else if (used<sizeof(suffix)) suffix[used++]=(unsigned char)(c<=127?c:255);
        else used=sizeof(suffix)+1;
    }
    return !quoted && used==sizeof(suffix) ? ntds_parse_suffix(suffix,result) : 0;
}
