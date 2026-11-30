#pragma once
#include <stdint.h>

/* NET_LUID 的名稱使用介面類型與 24 位元 NetLuidIndex，與介面別名無關。 */
static const struct { unsigned type; char prefix[10]; } netio_prefixes[] = {
    {1,"other"}, {6,"ethernet"}, {9,"tokenring"}, {23,"ppp"}, {24,"loopback"},
    {37,"atm"}, {71,"wireless"}, {131,"tunnel"}, {144,"ieee1394"}
};

static inline unsigned netio_decimal(char *out, unsigned value) {
    char digits[10];
    unsigned size=0;
    do { digits[size++]=(char)('0'+value%10); value/=10; } while(value);
    for(unsigned i=0;i<size;i++)out[i]=digits[size-1-i];
    return size;
}

/* 最長 iftype65535_16777215 加終止字元，呼叫端提供至少 21 個字元。 */
static inline unsigned netio_format_name(uint64_t luid, char *out) {
    unsigned type=(unsigned)(luid>>48), index=(unsigned)(luid>>24)&0xffffff;
    if(!type || (luid&0xffffff))return 0;
    const char *prefix="iftype";
    unsigned numeric=1;
    for(unsigned i=0;i<sizeof(netio_prefixes)/sizeof(netio_prefixes[0]);i++){
        if(type==netio_prefixes[i].type){prefix=netio_prefixes[i].prefix;numeric=0;break;}
    }
    unsigned n=0;
    while(*prefix)out[n++]=*prefix++;
    if(numeric)n+=netio_decimal(out+n,type);
    out[n++]='_';
    n+=netio_decimal(out+n,index);
    out[n++]=0;
    return n;
}

static inline unsigned netio_read_decimal(const char **cursor, unsigned limit, unsigned *value) {
    const char *p=*cursor;
    unsigned n=0;
    if(*p<'0' || *p>'9')return 0;
    do {
        unsigned digit=(unsigned)(*p++-'0');
        if(n>(limit-digit)/10)return 0;
        n=n*10+digit;
    } while(*p>='0' && *p<='9');
    *value=n; *cursor=p;
    return 1;
}

static inline uint64_t netio_parse_name(const char *name) {
    const char *p=name;
    unsigned type=0, index=0;
    const char numeric[]="iftype";
    unsigned i=0;
    while(numeric[i] && numeric[i]==p[i])++i;
    if(!numeric[i]){
        p+=i;
        if(!netio_read_decimal(&p,65535,&type))return 0;
    }else{
        for(unsigned k=0;k<sizeof(netio_prefixes)/sizeof(netio_prefixes[0]);++k){
            const char *prefix=netio_prefixes[k].prefix;
            i=0;
            while(prefix[i] && prefix[i]==p[i])++i;
            if(!prefix[i] && p[i]=='_'){type=netio_prefixes[k].type;p+=i;break;}
        }
    }
    if(!type || *p++!='_' || !netio_read_decimal(&p,0xffffff,&index) || *p)return 0;
    return ((uint64_t)type<<48)|((uint64_t)index<<24);
}

static inline uint32_t netio_identity_status(unsigned kernel, unsigned status) {
    if(!kernel || !status)return status;
    switch(status){
    case 8:return 0xc0000017u; /* STATUS_NO_MEMORY */
    case 123:return 0xc0000033u; /* STATUS_OBJECT_NAME_INVALID */
    case 232:return 0x8000001au; /* STATUS_NO_MORE_ENTRIES */
    default:return 0xc000000du; /* STATUS_INVALID_PARAMETER */
    }
}
