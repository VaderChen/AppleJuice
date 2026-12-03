/* 核心檔名以位元組長度界定，切割結果直接參照呼叫端的字串。 */
#include "file_name_expression.h"
typedef struct { uint16_t length, maximum; unsigned char *buffer; } FsString;
__declspec(dllimport) extern const uint16_t *const NlsOemLeadByteInfo;
__declspec(dllimport) uint16_t NTAPI RtlUpcaseUnicodeChar(uint16_t c);
__declspec(dllimport) void *NTAPI ExAllocatePoolWithTag(unsigned pool, size_t size, uint32_t tag);
__declspec(dllimport) void NTAPI ExFreePool(void *block);
__declspec(dllimport) __attribute__((noreturn)) void NTAPI RtlRaiseStatus(uint32_t status);

static uint16_t fs_next(FsString text, size_t *at, int unicode, const uint16_t *lead) {
    size_t pos=*at;
    uint16_t first=text.buffer[pos++];
    if (unicode) first=(uint16_t)(first | ((uint16_t)text.buffer[pos++] << 8));
    else if (lead && lead[first] && pos<text.length) first=(uint16_t)((first << 8) | text.buffer[pos++]);
    *at=pos;
    return first;
}

static FsString fs_slice(FsString path, size_t start, size_t end) {
    uint16_t size=(uint16_t)(end-start);
    return (FsString){size,size,path.buffer+start};
}
static void fs_dissect(FsString path, FsString *first, FsString *rest, int unicode) {
    const uint16_t *lead=unicode?NULL:NlsOemLeadByteInfo;
    if (unicode) path.length &= (uint16_t)~1u;
    *first=(FsString){0};*rest=(FsString){0};
    if (!path.length) return;
    size_t start=0, pos=0;
    while (pos<path.length) {
        size_t before=pos;
        if (fs_next(path,&pos,unicode,lead)!='\\') continue;
        if (!before) {start=pos;continue;}
        *first=fs_slice(path,start,before);
        *rest=fs_slice(path,pos,path.length);
        return;
    }
    *first=fs_slice(path,start,path.length);
}
API(void,NTAPI,FsRtlDissectName,(FsString path, FsString *first, FsString *rest)) {
    fs_dissect(path,first,rest,1);
}
API(void,NTAPI,FsRtlDissectDbcs,(FsString path, FsString *first, FsString *rest)) {
    fs_dissect(path,first,rest,0);
}
API(uint8_t,NTAPI,FsRtlDoesNameContainWildCards,(const FsString *name)) {
    /* Unicode 查最後一段路徑。 */
    for (size_t pos=name->length/2;pos;--pos) {
        uint16_t c=((const uint16_t *)name->buffer)[pos-1];
        if (c=='\\') break;
        if (file_name_wildcard(c)) return 1;
    }
    return 0;
}
API(uint8_t,NTAPI,FsRtlDoesDbcsContainWildCards,(const FsString *name)) {
    /* DBCS 查完整字串；第二個位元組可能等於反斜線或萬用字元。 */
    for (size_t pos=0;pos<name->length;)
        if (file_name_wildcard(fs_next(*name,&pos,0,NlsOemLeadByteInfo))) return 1;
    return 0;
}
static uint16_t fs_upper(uint16_t c, const uint16_t *upcase) {
    if (upcase) return upcase[c];
    if (c<128) return (uint16_t)(c>='a' && c<='z'?c-32:c);
    return RtlUpcaseUnicodeChar(c);
}
API(uint8_t,NTAPI,FsRtlAreNamesEqual,(const FsString *a, const FsString *b, uint8_t ignore, const uint16_t *upcase)) {
    if (a->length!=b->length) return 0;
    const uint16_t *left=(const uint16_t *)a->buffer, *right=(const uint16_t *)b->buffer;
    for (size_t i=0;i<a->length/2;++i)
        if (left[i]!=right[i] && (!ignore || fs_upper(left[i],upcase)!=fs_upper(right[i],upcase))) return 0;
    return 1;
}

static uint8_t fs_match(FsString pat, FsString name, int unicode, int ignore, const uint16_t *upcase) {
    const uint16_t *lead=unicode?NULL:NlsOemLeadByteInfo;
    if (unicode) {pat.length &= (uint16_t)~1u;name.length &= (uint16_t)~1u;}
    if (!pat.length || !name.length) return pat.length==name.length;
    size_t p=0,n=0;
    /* 固定前綴與整段常值名稱直接比對。IgnoreCase 要求傳入的樣式已轉為大寫。 */
    while (p<pat.length) {
        size_t previous=p;
        uint16_t c=fs_next(pat,&p,unicode,lead);
        if (file_name_wildcard(c)) {
            if (c=='*' && p==pat.length) return 1;
            p=previous;break;
        }
        if (n==name.length) return 0;
        uint16_t next=fs_next(name,&n,unicode,lead);
        if (c!=(ignore?fs_upper(next,upcase):next)) return 0;
    }
    if (p==pat.length) return n==name.length;
    size_t pat_capacity=(pat.length-p)/(unicode?2u:1u), name_capacity=(name.length-n)/(unicode?2u:1u);
    const size_t bytes=(pat_capacity+name_capacity)*sizeof(uint16_t)+2*(name_capacity+1);
    uint16_t local[256];
    uint16_t *block=bytes<=sizeof local?local:ExAllocatePoolWithTag(1,bytes,0x6d4e7346u);
    if (!block) RtlRaiseStatus(0xc0000017u);
    uint16_t *pattern=block, *characters=block+pat_capacity;
    uint8_t *rows=(uint8_t *)(characters+name_capacity);
    size_t pc=0,nc=0;
    while (p<pat.length) pattern[pc++]=fs_next(pat,&p,unicode,lead);
    while (n<name.length) {
        uint16_t c=fs_next(name,&n,unicode,lead);
        characters[nc++]=ignore?fs_upper(c,upcase):c;
    }
    uint8_t matches=(uint8_t)file_name_expression(pattern,pc,characters,nc,rows);
    if (block!=local) ExFreePool(block);
    return matches;
}
API(uint8_t,NTAPI,FsRtlIsNameInExpression,(const FsString *expression, const FsString *name, uint8_t ignore, const uint16_t *upcase)) {
    return fs_match(*expression,*name,1,ignore,upcase);
}
API(uint8_t,NTAPI,FsRtlIsDbcsInExpression,(const FsString *expression, const FsString *name)) {
    return fs_match(*expression,*name,0,0,NULL);
}
