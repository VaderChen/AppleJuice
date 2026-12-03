/* 兩種客體的 GENERATE_NAME_CONTEXT 皆為 36 位元組，重試序號由呼叫端個別持有。 */
typedef struct {
    uint16_t checksum;
    uint8_t has_checksum, stem_length;
    uint16_t stem[8];
    uint32_t extension_length;
    uint16_t extension[4];
    uint32_t index;
} DosNameContext;
_Static_assert(sizeof(DosNameContext) == 36 && offsetof(DosNameContext,index) == 32,
               "GENERATE_NAME_CONTEXT");

__declspec(dllimport) unsigned NTAPI GetOEMCP(void);
__declspec(dllimport) int NTAPI WideCharToMultiByte(unsigned, unsigned, const uint16_t *, int,
                                                    char *, int, const char *, int *);
__declspec(dllimport) int NTAPI MultiByteToWideChar(unsigned, unsigned, const char *, int,
                                                    uint16_t *, int);

static unsigned dos_oem_bytes(unsigned page, uint16_t c, char bytes[8])
{
    int replaced = 0;
    int length = WideCharToMultiByte(page,0,&c,1,bytes,8,NULL,page == 65001 ? NULL : &replaced);
    if (length <= 0 || replaced || (length == 1 && bytes[0] == '?')) return 0;
    return (unsigned)length;
}

static unsigned dos_upper_oem(uint16_t *value, unsigned page)
{
    uint16_t c = *value;
    if (c < 128) {
        if (c == '?') return 0;
        *value = fs_upper(c,NULL);
        return 1;
    }
    if (c >= 0xd800 && c <= 0xdfff) return 0;
    if (!page) page = GetOEMCP();
    char bytes[8];
    unsigned length = dos_oem_bytes(page,c,bytes);
    if (!length || MultiByteToWideChar(page,0,bytes,(int)length,&c,1) != 1) return 0;
    c = fs_upper(c,NULL);
    length = dos_oem_bytes(page,c,bytes);
    if (length) *value = c;
    return length;
}

API(uint8_t,NTAPI,RtlIsValidOemCharacter,(uint16_t *character))
{
    return dos_upper_oem(character,0) != 0;
}

static uint16_t dos_checksum(const uint16_t *name, unsigned length)
{
    if (length < 2) return length ? name[0] : 0;
    uint16_t sum = 0;
    for (unsigned i = 0; i < length; i += 2) {
        unsigned pair = (unsigned)name[i] << 8;
        if (i + 1 < length) pair += name[i+1];
        sum = (uint16_t)(((sum >> 1) | ((unsigned)sum << 15)) + pair);
    }
    return sum;
}

/* 長度限制以 OEM 位元組計。保留完整的字元，跳過空白、分隔點與無法表示的字元。 */
static unsigned dos_component(const uint16_t *input, unsigned length, uint16_t *out,
                              unsigned budget, uint8_t extended, unsigned *page)
{
    unsigned written = 0;
    for (unsigned i = 0; i < length && budget; ++i) {
        uint16_t c = input[i];
        unsigned bytes = 1;
        if (c <= ' ' || c == '.' || c == 127) continue;
        if (c > 127) {
            if (!extended) continue;
            if (!*page) *page = GetOEMCP();
            bytes = dos_upper_oem(&c,*page);
            if (!bytes) continue;
        } else c = fs_upper(c,NULL);
        if (c < 128 && !(fs_ansi_flags[c] & FS_FAT)) { c = '_'; bytes = 1; }
        if (bytes > budget) break;
        out[written++] = c;
        budget -= bytes;
    }
    return written;
}

static void dos_add_checksum(DosNameContext *ctx, const uint16_t *input, unsigned length, unsigned *page)
{
    unsigned prefix = dos_component(ctx->stem,ctx->stem_length,ctx->stem,2,1,page);
    ctx->checksum = dos_checksum(input,length);
    static const uint16_t digits[] = {'0','1','2','3','4','5','6','7','8','9','A','B','C','D','E','F'};
    for (unsigned i = 0; i < 4; ++i) ctx->stem[prefix+i] = digits[(ctx->checksum >> (i*4)) & 15];
    ctx->stem_length = (uint8_t)(prefix+4);
    ctx->has_checksum = 1;
}

API(int32_t,NTAPI,RtlGenerate8dot3Name,(const FsString *name, uint8_t extended,
                                        DosNameContext *context, FsString *output))
{
    const int32_t invalid = (int32_t)0xc000000d, small = (int32_t)0xc0000023;
    if (!name || !context || !output || (name->length & 1) || name->length > name->maximum ||
        (name->length && !name->buffer) || !output->buffer) return invalid;
    DosNameContext next = *context;
    if (next.stem_length > 8 || next.extension_length > 4) return invalid;
    if (next.index >= 1000000) return (int32_t)0xc0000427;
    const uint16_t *input = (const uint16_t *)name->buffer;
    unsigned length = name->length/2, page = 0;
    if (!next.stem_length) {
        unsigned start = 0, dot = length;
        while (start < length && input[start] == '.') ++start;
        for (unsigned i = start; i < length; ++i) if (input[i] == '.') dot = i;
        if (dot > start)
            next.stem_length = (uint8_t)dos_component(input+start,dot-start,next.stem,6,extended,&page);
        if (dot < length) {
            unsigned count = dos_component(input+dot+1,length-dot-1,next.extension+1,3,extended,&page);
            if (count) { next.extension[0] = '.'; next.extension_length = count+1; }
        }
        if (next.stem_length <= 2) dos_add_checksum(&next,input,length,&page);
    } else if (next.index >= 4 && !next.has_checksum) {
        dos_add_checksum(&next,input,length,&page);
        next.index = 0;
    }
    uint32_t index = ++next.index;
    uint16_t suffix[7], result[12];
    unsigned count = 0;
    do { suffix[count++] = (uint16_t)('0' + index%10); index /= 10; } while (index);
    unsigned end = dos_component(next.stem,next.stem_length,result,7-count,1,&page);
    result[end++] = '~';
    while (count) result[end++] = suffix[--count];
    for (unsigned i = 0; i < next.extension_length; ++i) result[end++] = next.extension[i];
    if (output->maximum < end*2) return small;
    uint16_t *dst = (uint16_t *)output->buffer;
    for (unsigned i = 0; i < end; ++i) dst[i] = result[i];
    output->length = (uint16_t)(end*2);
    *context = next;
    return 0;
}
