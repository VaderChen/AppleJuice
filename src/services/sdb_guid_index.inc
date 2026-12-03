/* GUID 的剖析與格式沿用系統常式，索引鍵直接在客體組成。 */
#include <winternl.h>
#include <strsafe.h>

NTSYSAPI NTSTATUS NTAPI RtlGUIDFromString(const UNICODE_STRING *, GUID *);
NTSYSAPI WCHAR NTAPI RtlUpcaseUnicodeChar(WCHAR);

BOOL WINAPI SdbGUIDFromString(LPCWSTR text, GUID *id) {
    if (!text || !id) return FALSE;
    unsigned length = 0;
    while (length < 39 && text[length]) ++length;
    if (length != 38) return FALSE;
    UNICODE_STRING counted = {76, 78, (PWSTR)text};
    return RtlGUIDFromString(&counted, id) >= 0;
}

BOOL WINAPI SdbGUIDToString(const GUID *id, LPWSTR text, SIZE_T capacity) {
    WCHAR formatted[39];
    if (!id || !text || !StringFromGUID2(id, formatted, 39)) return FALSE;
    return SUCCEEDED(StringCchCopyW(text, capacity, formatted));
}

BOOL WINAPI SdbIsNullGUID(const GUID *id) {
    static const GUID zero = {0};
    return !id || !memcmp(id, &zero, sizeof(*id));
}

static const struct { DWORD selector; GUID id; } standard_databases[] = {
    {0x80020000, {0xd8ff6d16, 0x6a3a, 0x468a, {0x8b,0x44,0x01,0x71,0x4d,0xdc,0x49,0xea}}},
    {0x80030000, {0x11111111, 0x1111, 0x1111, {0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11}}},
    {0x80040000, {0xf9ab2228, 0x3312, 0x4a73, {0xb6,0xf9,0x93,0x6d,0x70,0xe1,0x12,0xef}}},
    /* Apphelp.sdb 也是標準資料庫，沒有 SdbInitDatabase 的主資料庫選擇旗標。 */
    {0, {0x22222222, 0x2222, 0x2222, {0x22,0x22,0x22,0x22,0x22,0x22,0x22,0x22}}}
};

BOOL WINAPI SdbGetStandardDatabaseGUID(DWORD flags, GUID *id) {
    const DWORD selector = flags & 0xf00f0000;
    if (!selector) return FALSE;
    for (unsigned i = 0; i < ARRAYSIZE(standard_databases); ++i) {
        if (selector == standard_databases[i].selector) {
            if (id) *id = standard_databases[i].id;
            return TRUE;
        }
    }
    return FALSE;
}

BOOL WINAPI SdbIsStandardDatabase(GUID id) {
    for (unsigned i = 0; i < ARRAYSIZE(standard_databases); ++i)
        if (!memcmp(&id, &standard_databases[i].id, sizeof(id))) return TRUE;
    return FALSE;
}

ULONGLONG WINAPI SdbMakeIndexKeyFromString(LPCWSTR text) {
    unsigned limit = 0, bytes = 0;
    while (limit < 8 && text[limit]) ++limit;
    ULONGLONG key = 0;
    /* 長度以 UTF-16 單元決定。開始一個字元後，會連同非零高位元組寫入。 */
    for (unsigned i = 0; bytes < limit; ++i) {
        WCHAR c = text[i];
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        else if (c >= 0x80) c = RtlUpcaseUnicodeChar(c);
        key |= (ULONGLONG)(BYTE)c << (56 - bytes++ * 8);
        if (c >= 256 && bytes < 8) key |= (ULONGLONG)(c >> 8) << (56 - bytes++ * 8);
    }
    return key;
}

LPCWSTR WINAPI SdbTagToString(WORD tag) {
    static const struct { WORD tag; LPCWSTR name; } names[] = {
#define SDB_WIDEN(text) L##text
#define SDB_TAG(value, name) {value, SDB_WIDEN(#name)},
#include "sdb_tag_names.inc"
#undef SDB_TAG
#undef SDB_WIDEN
    };
    unsigned lo = 0, hi = ARRAYSIZE(names);
    while (lo < hi) {
        const unsigned mid = lo + (hi - lo) / 2;
        if (names[mid].tag < tag) lo = mid + 1;
        else hi = mid;
    }
    return lo < ARRAYSIZE(names) && names[lo].tag == tag ? names[lo].name : L"InvalidTag";
}
