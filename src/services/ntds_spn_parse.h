#pragma once
#include "ntds_spn_format.h"

struct NtdsSpnField { size_t start, count; };
struct NtdsSpnParts {
    struct NtdsSpnField field[3]; /* 類別、服務、執行個體，順序與公開 ABI 相同。 */
    unsigned short port;
};

typedef int (*NtdsNumericHost)(const void *, size_t, unsigned);

static inline unsigned ntds_parse_spn(const void *text,size_t count,unsigned width,
                                      NtdsNumericHost numeric,struct NtdsSpnParts *parts) {
    if (!text || !count || count>SIZE_MAX/width) return 87;
    if (!ntds_spn_unit(text,count-1,width)) --count;
    size_t slash[2]={count,count};
    unsigned separators=0;
    for (size_t i=0;i<count;++i) {
        unsigned c=ntds_spn_unit(text,i,width);
        if (!c) return 87;
        if (c=='/') {
            if (separators==2) return 87;
            slash[separators++]=i;
        }
    }
    if (!separators || !slash[0]) return 87;
    const size_t host=slash[0]+1, end=slash[1];
    if (host==end || (separators==2 && end+1==count)) return 87;

    size_t host_end=end;
    size_t colons=0, last_colon=0;
    for (size_t i=host;i<end;++i) {
        if (ntds_spn_unit(text,i,width)==':') {++colons;last_colon=i;}
    }
    const void *host_text=(const unsigned char *)text+host*width;
    if (ntds_spn_unit(text,host,width)=='[') {
        size_t close=host+1;
        while (close<end && ntds_spn_unit(text,close,width)!=']') ++close;
        if (close==end || !numeric(host_text,close+1-host,width)) return 87;
        host_end=close+1;
    } else if (colons==1) {
        host_end=last_colon;
    } else if (colons && !numeric(host_text,end-host,width)) return 87;

    unsigned port=0;
    if (host_end!=end) {
        if (host_end==host || ntds_spn_unit(text,host_end,width)!=':' || host_end+1==end) return 87;
        for (size_t i=host_end+1;i<end;++i) {
            unsigned digit=ntds_spn_unit(text,i,width)-'0';
            if (digit>9 || (port=port*10+digit)>65535) return 87;
        }
    }
    parts->port=(unsigned short)port;
    parts->field[0].start=0;
    parts->field[0].count=slash[0];
    parts->field[2].start=host;
    parts->field[2].count=host_end-host;
    parts->field[1]=parts->field[2];
    if (separators==2) {
        parts->field[1].start=end+1;
        parts->field[1].count=count-end-1;
    }
    return 0;
}

static inline unsigned ntds_spn_output_status(const struct NtdsSpnParts *parts,const unsigned capacity[3]) {
    for (unsigned i=0;i<3;++i)
        if (capacity[i] && capacity[i]<=parts->field[i].count) return 111;
    return 0;
}
