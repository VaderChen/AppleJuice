#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
typedef char16_t FileNameUnit;
#else
typedef uint16_t FileNameUnit;
#endif

static inline int file_name_wildcard(FileNameUnit c) {
    return c=='*' || c=='?' || c=='<' || c=='>' || c=='"';
}

/* 接收已處理大小寫與碼頁的字元；Win32 搜尋另於呼叫前翻譯 Win32 樣式。 */
static inline int file_name_expression(const FileNameUnit *pattern, size_t count,
                                      const FileNameUnit *name, size_t length, uint8_t *rows) {
    size_t last_dot=length;
    uint8_t *previous=rows, *next=rows+length+1;
    previous[0]=1;
    for (size_t i=0;i<length;++i) {
        previous[i+1]=0;
        if (name[i]=='.') last_dot=i;
    }
    for (size_t i=0;i<count;++i) {
        const FileNameUnit c=pattern[i];
        if (c=='*' && i && pattern[i-1]=='*') continue;
        for (size_t j=0;j<=length;++j) {
            if (c=='*' || c=='<')
                next[j]=previous[j] || (j && next[j-1] && (c=='*' || j-1!=last_dot));
            else if (c=='>')
                next[j]=(previous[j] && (j==length || name[j]=='.')) || (j && previous[j-1] && name[j-1]!='.');
            else if (c=='"')
                next[j]=(j==length && previous[j]) || (j && previous[j-1] && name[j-1]=='.');
            else
                next[j]=j && previous[j-1] && (c=='?' || c==name[j-1]);
        }
        uint8_t *swap=previous;previous=next;next=swap;
    }
    return previous[length];
}
