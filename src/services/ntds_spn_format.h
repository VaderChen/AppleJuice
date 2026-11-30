#pragma once
#include <stdint.h>
#include <stddef.h>

/* ANSI 與 UTF-16 原樣複製。斜線及數字是 ASCII，在支援的 DBCS 中不會出現在尾位元組。 */
static inline unsigned ntds_spn_unit(const void *text, size_t at, unsigned width) {
    const unsigned char *p=(const unsigned char *)text+at*width;
    return width==1?p[0]:p[0]+((unsigned)p[1]<<8);
}

static inline void ntds_spn_put(void *text, size_t at, unsigned width, unsigned unit) {
    unsigned char *p=(unsigned char *)text+at*width;
    p[0]=(unsigned char)unit;
    if (width==2) p[1]=(unsigned char)(unit>>8);
}

struct NtdsSpnLayout {
    const void *parts[3];
    size_t sizes[3];
    unsigned width, length, digits;
    unsigned short port;
};

static inline unsigned ntds_measure_spn(const void *service_class,const void *host,unsigned short port,
                                        const void *suffix,unsigned width,struct NtdsSpnLayout *layout) {
    if (!service_class || !host) return 87;
    layout->parts[0]=service_class;
    layout->parts[1]=host;
    layout->parts[2]=suffix;
    layout->width=width;
    layout->port=port;
    layout->digits=0;
    for (unsigned n=port;n;n/=10) ++layout->digits;
    uint64_t needed=2U+(suffix!=NULL)+(port?layout->digits+1:0);
    for (unsigned i=0;i<3;++i) {
        size_t size=0;
        if (layout->parts[i]) {
            unsigned ch;
            while ((ch=ntds_spn_unit(layout->parts[i],size,width))!=0) {
                if (ch=='/') return 87;
                ++size;
            }
            if (!size) return 87;
        }
        layout->sizes[i]=size;
        needed+=size;
    }
    if (needed>UINT32_MAX || needed>SIZE_MAX/width) return 534;
    layout->length=(unsigned)needed;
    return 0;
}

/* 呼叫端已驗證完整容量。長度以 ANSI 位元組或 UTF-16 單元計算，包含 NUL。 */
static inline void ntds_write_spn(const struct NtdsSpnLayout *layout,void *output) {
    unsigned width=layout->width, port=layout->port;
    size_t at=0;
    for (unsigned i=0;i<3;++i) {
        if (!layout->parts[i]) continue;
        if (i) ntds_spn_put(output,at++,width,'/');
        for (size_t j=0;j<layout->sizes[i];++j)
            ntds_spn_put(output,at++,width,ntds_spn_unit(layout->parts[i],j,width));
        if (i==1 && port) {
            ntds_spn_put(output,at++,width,':');
            at+=layout->digits;
            for (unsigned j=0;j<layout->digits;++j,port/=10)
                ntds_spn_put(output,at-1-j,width,'0'+port%10);
        }
    }
    ntds_spn_put(output,at,width,0);
}
