#pragma once
#include "ntds_mangled_name.h"

static inline int ntds_space(unsigned c) {
    return c==' ' || (c>='\t' && c<='\r');
}
static inline int ntds_reserved(unsigned c) {
    return ntds_separator(c) || c=='"' || c=='\\' || c=='<' || c=='>' || c=='=';
}
static inline void ntds_put_unit(unsigned char *out,size_t pos,unsigned width,unsigned c) {
    out[pos*width]=(unsigned char)c;
    if (width==2) out[pos*width+1]=(unsigned char)(c>>8);
}
static inline unsigned ntds_escape_size(unsigned c,unsigned at,unsigned length) {
    if (c<32 || c==127) return 3;
    if (ntds_reserved(c) || (!at && c=='#') || (c==' ' && (!at || at==length-1))) return 2;
    return 1;
}

/* 從尾端寫入，允許呼叫端在原緩衝區擴展字串。輸出長度不含結尾字元。 */
static inline unsigned ntds_quote(const unsigned char *in,unsigned n,unsigned width,
                                  unsigned *size,unsigned char *out) {
    if (!size || (!in && n) || n>SIZE_MAX/width) return 87;
    unsigned needed=0;
    for (unsigned i=0;i<n;++i) {
        unsigned add=ntds_escape_size(ntds_name_char(in,i,width),i,n);
        if (UINT32_MAX-needed<add) return 8;
        needed+=add;
    }
    unsigned capacity=*size;
    *size=needed;
    if (needed>capacity || (needed && !out)) return 111;
    if (needed>SIZE_MAX/width) return 8;
    static const unsigned char hex[]="0123456789ABCDEF";
    for (unsigned i=n;i;) {
        --i;
        unsigned c=ntds_name_char(in,i,width), count=ntds_escape_size(c,i,n);
        if (count>needed) return 87;
        needed-=count;
        if (count>1) ntds_put_unit(out,needed,width,'\\');
        if (count==3) ntds_put_unit(out,needed+1,width,hex[c>>4]);
        ntds_put_unit(out,needed+count-1,width,count==3?(unsigned)hex[c&15]:c);
    }
    return 0;
}

struct NtdsRdnOutput {
    unsigned char *data;
    unsigned width, used, capacity;
};
static inline void ntds_emit_unit(struct NtdsRdnOutput *out,unsigned c) {
    if (out->data && out->used<out->capacity) ntds_put_unit(out->data,out->used,out->width,c);
    ++out->used;
}
static inline void ntds_emit_scalar(struct NtdsRdnOutput *out,unsigned cp) {
    if (out->width==2) {
        if (cp>0xffff) {
            cp-=0x10000;
            ntds_emit_unit(out,0xd800+(cp>>10));
            cp=0xdc00+(cp&1023);
        }
        ntds_emit_unit(out,cp);
    } else if (cp<128) ntds_emit_unit(out,cp);
    else {
        unsigned extra=cp<0x800?1:cp<0x10000?2:3;
        ntds_emit_unit(out,(extra==1?0xc0:extra==2?0xe0:0xf0)|(cp>>(6*extra)));
        while (extra) {
            --extra;
            ntds_emit_unit(out,0x80|((cp>>(6*extra))&63));
        }
    }
}
static inline int ntds_hex_octet(const unsigned char *in,unsigned pos,unsigned width) {
    int hi=ntds_hex(ntds_name_char(in,pos,width)),lo=ntds_hex(ntds_name_char(in,pos+1,width));
    return hi<0 || lo<0 ? -1 : (hi<<4)|lo;
}

/* # 後為十六進位 BER OCTET STRING；內容為名稱的 UTF-8 位元組。 */
static inline int ntds_ber_value(const unsigned char *in,unsigned at,unsigned end,struct NtdsRdnOutput *out) {
    unsigned width=out->width;
    if (end-at<4 || ((end-at)&1) || ntds_hex_octet(in,at,width)!=4) return 0;
    int first=ntds_hex_octet(in,at+2,width);
    if (first<0) return 0;
    at+=4;
    unsigned bytes=(unsigned)first;
    if (bytes>=128) {
        unsigned count=bytes-128;
        if (!count || count>(end-at)/2 || count==127) return 0;
        bytes=0;
        while (count--) {
            int b=ntds_hex_octet(in,at,width);
            if (b<0 || bytes>UINT32_MAX/256) return 0;
            bytes=(bytes<<8)|(unsigned)b;
            at+=2;
        }
    }
    if (bytes!=(end-at)/2) return 0;
    while (at<end) {
        int b=ntds_hex_octet(in,at,width);
        at+=2;
        if (b<0 || (b>=128 && b<194) || b>244) return 0;
        unsigned extra=b<128?0:b<224?1:b<240?2:3;
        if (extra>(end-at)/2) return 0;
        unsigned cp=(unsigned)b&(extra==0?127:extra==1?31:extra==2?15:7);
        for (unsigned i=0;i<extra;++i) {
            b=ntds_hex_octet(in,at,width);
            if (b<128 || b>191) return 0;
            cp=(cp<<6)|((unsigned)b&63);
            at+=2;
        }
        if ((extra==2 && cp<0x800) || (extra==3 && cp<0x10000) ||
            (cp>=0xd800 && cp<=0xdfff) || cp>0x10ffff) return 0;
        ntds_emit_scalar(out,cp);
    }
    return 1;
}
static inline int ntds_read_rdn(const unsigned char *in,unsigned n,struct NtdsRdnOutput *out) {
    unsigned at=0,width=out->width;
    while (at<n && ntds_space(ntds_name_char(in,at,width))) ++at;
    int quoted=at<n && ntds_name_char(in,at,width)=='"';
    if (quoted) ++at;
    else if (at<n && ntds_name_char(in,at,width)=='#') return ntds_ber_value(in,at+1,n,out);
    while (at<n) {
        unsigned c=ntds_name_char(in,at++,width);
        if (quoted && c=='"') {
            while (at<n && ntds_space(ntds_name_char(in,at,width))) ++at;
            return at==n;
        }
        if (c=='\\') {
            if (at==n) return 0;
            if (!quoted && n-at>=2) {
                int octet=ntds_hex_octet(in,at,width);
                if (octet>=0) {
                    at+=2;
                    ntds_emit_scalar(out,(unsigned)octet);
                    continue;
                }
            }
            c=ntds_name_char(in,at++,width);
            if (!quoted && !ntds_reserved(c) && c!='#' && c!=' ') return 0;
        } else if (!quoted && ntds_reserved(c)) return 0;
        ntds_emit_unit(out,c);
    }
    return !quoted;
}
static inline unsigned ntds_unquote(const unsigned char *in,unsigned n,unsigned width,
                                    unsigned *size,unsigned char *out) {
    if (!size || (!in && n) || n>SIZE_MAX/width) return 87;
    struct NtdsRdnOutput writer={0,width,0,0};
    if (!ntds_read_rdn(in,n,&writer)) return 87;
    unsigned capacity=*size;
    *size=writer.used;
    if (writer.used>capacity || (writer.used && !out)) return 111;
    if (!writer.used) return 0;
    writer.data=out;
    writer.capacity=writer.used;
    writer.used=0;
    return ntds_read_rdn(in,n,&writer) && writer.used==writer.capacity ? 0 : 87;
}

/* 回傳原輸入中的範圍，分隔符留給下一次呼叫。值仍保留引號與逸出字元。 */
struct NtdsRdnParts {
    unsigned key, key_length, value, value_length, rest;
};
static inline unsigned ntds_first_rdn(const unsigned char *dn,unsigned n,struct NtdsRdnParts *parts) {
    if (!dn) return 87;
#if SIZE_MAX <= UINT32_MAX
    if (n>SIZE_MAX/2) return 87;
#endif
    unsigned at=0;
    while (at<n && ntds_space(ntds_name_char(dn,at,2))) ++at;
    if (at<n && ntds_separator(ntds_name_char(dn,at,2))) ++at;
    while (at<n && ntds_space(ntds_name_char(dn,at,2))) ++at;
    parts->key=at;
    while (at<n) {
        unsigned c=ntds_name_char(dn,at,2);
        if (c=='=' || ntds_space(c)) break;
        if (!c || ntds_reserved(c)) return 8350;
        ++at;
    }
    parts->key_length=at-parts->key;
    while (at<n && ntds_space(ntds_name_char(dn,at,2))) ++at;
    if (!parts->key_length || at==n || ntds_name_char(dn,at++,2)!='=') return 8350;
    while (at<n && ntds_space(ntds_name_char(dn,at,2))) ++at;
    parts->value=at;
    int quoted=at<n && ntds_name_char(dn,at,2)=='"';
    if (quoted) ++at;
    while (at<n) {
        unsigned c=ntds_name_char(dn,at,2);
        if (c=='\\') {
            if (n-at<2) return 8350;
            at+=2;
        } else if (c=='"' && quoted) {
            ++at;
            quoted=0;
            break;
        } else if (!quoted && ntds_separator(c)) break;
        else {
            if (!quoted && c=='"') return 8350;
            ++at;
        }
    }
    if (quoted) return 8350;
    parts->value_length=at-parts->value;
    struct NtdsRdnOutput measured={0,2,0,0};
    if (!ntds_read_rdn(dn+(size_t)parts->value*2,parts->value_length,&measured)) return 8350;
    while (at<n && ntds_space(ntds_name_char(dn,at,2))) ++at;
    if (at<n && !ntds_separator(ntds_name_char(dn,at,2))) return 8350;
    parts->rest=at;
    return 0;
}
