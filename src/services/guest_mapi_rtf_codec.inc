/* PR_RTF_COMPRESSED 的兩種線上格式。客體負責字典與位元組序，
 * CRC 共用 ntdll 的 IEEE CRC-32，交由宿主原生函式庫運算。 */
__declspec(dllimport) ULONG NTAPI RtlComputeCrc32(ULONG, const BYTE *, INT);

enum { RTF_LZFU = 0x75465a4c, RTF_MELA = 0x414c454d, RTF_WINDOW = 4096, RTF_MASK = 4095 };
static const BYTE rtf_seed[] =
    "{\\rtf1\\ansi\\mac\\deff0\\deftab720{\\fonttbl;}{\\f0\\fnil \\froman \\fswiss "
    "\\fmodern \\fscript \\fdecor MS Sans SerifSymbolArialTimes New RomanCourier"
    "{\\colortbl\\red0\\green0\\blue0\r\n\\par \\pard\\plain\\f0\\fs20\\b\\i\\u\\tab\\tx";
_Static_assert(sizeof(rtf_seed)-1 == 207, "RTF dictionary");

typedef struct {
    BYTE *bytes;
    ULONG size, capacity;
} RtfBuffer;

static HRESULT rtf_reserve(RtfBuffer *b, ULONG extra)
{
    if (extra > UINT32_MAX - b->size) return MAPI_E_TOO_BIG;
    ULONG need = b->size + extra;
    if (need <= b->capacity) return S_OK;
    ULONG capacity = b->capacity ? b->capacity : 128;
    while (capacity < need)
        capacity = capacity > UINT32_MAX / 2 ? need : capacity * 2;
    BYTE *p = b->bytes ? CoTaskMemRealloc(b->bytes, capacity) : CoTaskMemAlloc(capacity);
    if (!p) return E_OUTOFMEMORY;
    b->bytes = p;
    b->capacity = capacity;
    return S_OK;
}

static HRESULT rtf_append(RtfBuffer *b, const BYTE *src, ULONG count)
{
    HRESULT hr = rtf_reserve(b, count);
    if (SUCCEEDED(hr) && count) {
        copy_bytes(b->bytes + b->size, src, count);
        b->size += count;
    }
    return hr;
}

static ULONG rtf_crc(const BYTE *bytes, ULONG size)
{
    ULONG crc = UINT32_MAX;
    while (size) {
        INT chunk = size > INT32_MAX ? INT32_MAX : (INT)size;
        crc = RtlComputeCrc32(crc, bytes, chunk);
        bytes += chunk;
        size -= chunk;
    }
    return ~crc;
}

/* 已產出的明文與固定前綴就構成解碼字典。只依實際收到的 token 擴充輸出。 */
static HRESULT rtf_decode(const RtfBuffer *stored, RtfBuffer *plain)
{
    if (stored->size < 16) return MAPI_E_CORRUPT_DATA;
    ULONG header[4];
    __builtin_memcpy(header, stored->bytes, sizeof(header));
    const BYTE *p = stored->bytes + sizeof(header);
    const BYTE *end = stored->bytes + stored->size;
    if (header[2] == RTF_MELA)
        return rtf_append(plain, p, stored->size - sizeof(header));
    if (header[2] != RTF_LZFU || header[0] != stored->size - 4 ||
        header[3] != rtf_crc(p, stored->size - sizeof(header))) return MAPI_E_CORRUPT_DATA;

    while (p < end) {
        BYTE flags = *p++;
        for (unsigned bit = 1; bit < 256; bit <<= 1) {
            if (p == end) return MAPI_E_CORRUPT_DATA;
            unsigned count = 1, distance = 0;
            if (flags & bit) {
                if (end - p < 2) return MAPI_E_CORRUPT_DATA;
                unsigned token = ((unsigned)p[0] << 8) | p[1];
                p += 2;
                unsigned cursor = (plain->size + sizeof(rtf_seed) - 1) & RTF_MASK;
                distance = (cursor - (token >> 4)) & RTF_MASK;
                if (!distance) {
                    /* 空輸入的標準編碼會在結束符號前寫入一個 NUL。 */
                    if (!header[1] && plain->size == 1 && !plain->bytes[0]) plain->size = 0;
                    return plain->size == header[1] ? S_OK : MAPI_E_CORRUPT_DATA;
                }
                if (distance > (uint64_t)plain->size + sizeof(rtf_seed) - 1) return MAPI_E_CORRUPT_DATA;
                count = (token & 15) + 2;
            }
            ULONG limit = header[1] ? header[1] : 1;
            if (count > limit - plain->size) return MAPI_E_CORRUPT_DATA;
            HRESULT hr = rtf_reserve(plain, count);
            if (FAILED(hr)) return hr;
            if (!distance) {
                plain->bytes[plain->size++] = *p++;
            } else {
                while (count--) {
                    BYTE c = distance > plain->size
                        ? rtf_seed[sizeof(rtf_seed) - 1 - (distance - plain->size)]
                        : plain->bytes[plain->size - distance];
                    plain->bytes[plain->size++] = c;
                }
            }
        }
    }
    return MAPI_E_CORRUPT_DATA;
}

/* 各首位元組各有一條從舊到新的候選鏈。覆寫環形字典時移除最舊位置。 */
typedef struct {
    BYTE data[RTF_WINDOW];
    USHORT next[RTF_WINDOW], first[256], last[256];
    unsigned used, cursor;
} RtfDictionary;

static void rtf_insert(RtfDictionary *d, BYTE c)
{
    unsigned index = d->cursor;
    if (d->used == RTF_WINDOW) {
        BYTE old = d->data[index];
        d->first[old] = d->next[index];
        if (d->first[old] == RTF_WINDOW) d->last[old] = RTF_WINDOW;
    } else {
        ++d->used;
    }
    if (d->first[c] == RTF_WINDOW) d->first[c] = (USHORT)index;
    else d->next[d->last[c]] = (USHORT)index;
    d->last[c] = (USHORT)index;
    d->next[index] = RTF_WINDOW;
    d->data[index] = c;
    d->cursor = (index + 1) & RTF_MASK;
}

static unsigned rtf_match(const RtfDictionary *d, const BYTE *src, ULONG remaining, unsigned *offset)
{
    const unsigned limit = remaining < 17 ? remaining : 17;
    unsigned best = 1;
    for (unsigned i = d->first[*src]; i != RTF_WINDOW; i = d->next[i]) {
        unsigned distance = (d->cursor - i) & RTF_MASK;
        if (!distance) continue;
        unsigned len = 1;
        while (len < limit) {
            BYTE next = len < distance ? d->data[(i + len) & RTF_MASK] : src[len - distance];
            if (src[len] != next) break;
            ++len;
        }
        if (len > best) {
            best = len;
            *offset = i;
            if (len == limit) break;
        }
    }
    return best;
}

static HRESULT rtf_compress(const RtfBuffer *plain, RtfBuffer *payload)
{
    RtfDictionary *d = CoTaskMemAlloc(sizeof(*d));
    if (!d) return E_OUTOFMEMORY;
    d->cursor = d->used = 0;
    for (unsigned i = 0; i < 256; ++i) d->first[i] = d->last[i] = RTF_WINDOW;
    for (unsigned i = 0; i < sizeof(rtf_seed) - 1; ++i) rtf_insert(d, rtf_seed[i]);
    BYTE empty = 0;
    const BYTE *src = plain->size ? plain->bytes : &empty;
    ULONG size = plain->size ? plain->size : 1, at = 0;
    HRESULT hr;
    BOOL finished = FALSE;
    do {
        BYTE run[17] = {0};
        unsigned used = 1;
        for (unsigned bit = 1; bit < 256; bit <<= 1) {
            unsigned offset = d->cursor, length = 0;
            if (at < size) length = rtf_match(d, src + at, size - at, &offset);
            if (length == 1) {
                run[used++] = src[at];
            } else {
                unsigned token = (offset << 4) | (length ? length - 2 : 0);
                run[0] |= (BYTE)bit;
                run[used++] = (BYTE)(token >> 8);
                run[used++] = (BYTE)token;
                if (!length) { finished = TRUE; break; }
            }
            for (unsigned i = 0; i < length; ++i) rtf_insert(d, src[at++]);
        }
        hr = rtf_append(payload, run, used);
    } while (SUCCEEDED(hr) && !finished);
    CoTaskMemFree(d);
    return hr;
}
