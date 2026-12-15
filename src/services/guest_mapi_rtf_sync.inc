/* mapi32 RTFSync：讓 PR_BODY 與 PR_RTF_COMPRESSED 的文字一致。由 guest_mapi_packed.c 包含（需在 guest_mapi_rtf_stream.inc 之後）。
   設計決策與限制：
   - 「有效字元」的判定規則沒有公開規格，本實作定義為去除空白類字元（空白、定位、換行、換頁、NUL、不換行空白）後的 UTF-16
     字元；PR_RTF_SYNC_BODY_COUNT 為其數量，PR_RTF_SYNC_BODY_CRC 為這些字元 UTF-16LE 位元組的 CRC-32（與壓縮 RTF 標頭相同的
     CRC），PR_RTF_SYNC_BODY_TAG 為前 12 個有效字元（ANSI），PR_RTF_SYNC_PREFIX_COUNT／PR_RTF_SYNC_TRAILING_COUNT 為 0。
     這些輔助屬性只供本函式自己比對，與其他實作寫入的值不同時視為未同步，會依旗標重新同步一次。
   - RTF_SYNC_RTF_CHANGED（含兩個旗標都設定）：RTF 為準，解出純文字（略過 \* 與字型表、色彩表、樣式表、圖片、頁首頁尾等目的地群組，
     \fromhtml 封裝也取其呈現文字）寫成 PR_BODY_W；RTF 不存在時改以本文為準。8 位元文字依目前字型（\fN，群組結束時恢復，
     \plain 回到 \deffN）在字型表中的 \cpgN 或 \fcharsetN 轉換，沒有時依文件的 \ansicpgN／\ansi／\mac／\pc／\pca；
     DBCS 與 UTF-8 字元不會在轉換批次的邊界被切開；尾位元組以 \\、\{、\} 跳脫時併入同一個字元。\binN 在任何群組（含字型表與
     略過的目的地）都略過 N 個位元組。字型表最多記 256 個字型，其餘字型的文字依文件字碼頁。
   - 只有 RTF_SYNC_BODY_CHANGED：本文的有效字元與 RTF 一致（只改了空白）時保留 RTF；否則由純文字重新產生 RTF（\fromtext，
     原有格式不保留），以壓縮格式寫回 PR_RTF_COMPRESSED。
   - 同步後設定 PR_RTF_IN_SYNC 為 TRUE；寫入任何屬性時 *lpfMessageUpdated 為 TRUE，呼叫端須自行 SaveChanges。
     旗標為 0 時不做任何事。本文與 RTF 都不存在時不更新。 */

#define RTF_SYNC_TAG_LENGTH 12
static const GUID rtf_sync_iid_stream = {0x0000000c, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

typedef struct RtfSyncDigest {
    ULONG crc, count;
    char tag[RTF_SYNC_TAG_LENGTH * 2 + 1]; /* 前 12 個有效字元的 ANSI（DBCS 最多兩位元組） */
} RtfSyncDigest;

static BOOL rtf_sync_blank(WCHAR c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'\v' || c == L'\f' || !c || c == 0x00a0; }

static HRESULT rtf_sync_digest(const WCHAR *text, ULONG chars, RtfSyncDigest *out)
{
    RtfBuffer significant = {0};
    HRESULT hr = S_OK;
    WCHAR tag[RTF_SYNC_TAG_LENGTH + 1];
    ULONG tagged = 0;
    for (ULONG i = 0; SUCCEEDED(hr) && i < chars; ++i) {
        if (rtf_sync_blank(text[i])) continue;
        hr = rtf_append(&significant, (const BYTE *)&text[i], sizeof(WCHAR));
        if (tagged < RTF_SYNC_TAG_LENGTH) tag[tagged++] = text[i];
    }
    if (SUCCEEDED(hr)) {
        out->count = significant.size / (ULONG)sizeof(WCHAR);
        out->crc = significant.size ? rtf_crc(significant.bytes, significant.size) : 0;
        tag[tagged] = 0;
        const int n = WideCharToMultiByte(CP_ACP, 0, tag, -1, out->tag, (int)sizeof(out->tag), NULL, NULL);
        if (n <= 0) out->tag[0] = 0;
    }
    CoTaskMemFree(significant.bytes);
    return hr;
}

static HRESULT rtf_sync_drain(IStream *stream, RtfBuffer *out)
{
    BYTE block[4096];
    for (;;) {
        ULONG got = 0;
        const HRESULT hr = stream->lpVtbl->Read(stream, block, sizeof(block), &got);
        if (FAILED(hr)) return hr;
        if (got > sizeof(block)) return STG_E_READFAULT;
        if (got) {
            const HRESULT appended = rtf_append(out, block, got);
            if (FAILED(appended)) return appended;
        }
        if (!got || hr == S_FALSE) return S_OK;
    }
}

/* 讀取二進位或字串屬性的原始位元組（先以 IStream 開啟，不支援時改用 GetProps）。MAPI_E_NOT_FOUND：不存在 */
static HRESULT rtf_sync_read(LPMESSAGE message, ULONG tag, RtfBuffer *out)
{
    LPUNKNOWN unknown = NULL;
    HRESULT hr = message->lpVtbl->OpenProperty(message, tag, &rtf_sync_iid_stream, STGM_READ, 0, &unknown);
    if (SUCCEEDED(hr) && unknown) {
        hr = rtf_sync_drain((IStream *)unknown, out);
        unknown->lpVtbl->Release(unknown);
        return hr;
    }
    if (hr == MAPI_E_NOT_FOUND) return hr;
    SizedSPropTagArray(1, tags) = {1, {tag}};
    ULONG count = 0;
    LPSPropValue value = NULL;
    hr = message->lpVtbl->GetProps(message, (LPSPropTagArray)(void *)&tags, 0, &count, &value);
    if (FAILED(hr)) return hr;
    if (!value || count != 1 || PROP_TYPE(value->ulPropTag) == PT_ERROR) {
        hr = value && count == 1 && value->Value.err != MAPI_E_NOT_FOUND ? value->Value.err : MAPI_E_NOT_FOUND;
    } else if (PROP_TYPE(tag) == PT_BINARY) {
        hr = rtf_append(out, value->Value.bin.lpb, value->Value.bin.cb);
    } else if (PROP_TYPE(tag) == PT_UNICODE) {
        hr = rtf_append(out, (const BYTE *)value->Value.lpszW, (ULONG)lstrlenW(value->Value.lpszW) * (ULONG)sizeof(WCHAR));
    } else {
        hr = rtf_append(out, (const BYTE *)value->Value.lpszA, (ULONG)lstrlenA(value->Value.lpszA));
    }
    MAPIFreeBuffer(value);
    return hr;
}

/* 本文（UTF-16，不含結尾）；PR_BODY_W 不存在時讀 PR_BODY_A 以 CP_ACP 轉換 */
static HRESULT rtf_sync_body(LPMESSAGE message, RtfBuffer *out)
{
    HRESULT hr = rtf_sync_read(message, PR_BODY_W, out);
    if (hr != MAPI_E_NOT_FOUND) {
        out->size &= ~1u;
        while (out->size >= 2 && !out->bytes[out->size - 1] && !out->bytes[out->size - 2]) out->size -= 2; /* 串流可能含結尾 NUL */
        return hr;
    }
    RtfBuffer ansi = {0};
    hr = rtf_sync_read(message, PR_BODY_A, &ansi);
    while (SUCCEEDED(hr) && ansi.size && !ansi.bytes[ansi.size - 1]) --ansi.size;
    if (SUCCEEDED(hr) && ansi.size > INT32_MAX) hr = MAPI_E_TOO_BIG;
    if (SUCCEEDED(hr) && ansi.size) {
        const int chars = MultiByteToWideChar(CP_ACP, 0, (const char *)ansi.bytes, (int)ansi.size, NULL, 0);
        if (chars <= 0 || (ULONG)chars > UINT32_MAX / sizeof(WCHAR)) hr = MAPI_E_CALL_FAILED;
        if (SUCCEEDED(hr)) hr = rtf_reserve(out, (ULONG)chars * (ULONG)sizeof(WCHAR));
        if (SUCCEEDED(hr) && MultiByteToWideChar(CP_ACP, 0, (const char *)ansi.bytes, (int)ansi.size, (WCHAR *)(void *)out->bytes, chars) != chars)
            hr = MAPI_E_CALL_FAILED;
        if (SUCCEEDED(hr)) out->size = (ULONG)chars * (ULONG)sizeof(WCHAR);
    }
    CoTaskMemFree(ansi.bytes);
    return hr;
}

/* ---------- RTF 轉純文字 ---------- */

typedef struct RtfTextState {
    BOOL skip;
    BOOL fonttbl;     /* 在 \fonttbl 群組內：\fN／\fcharsetN／\cpgN 定義字型 */
    ULONG skip_chars; /* \ucN */
    LONG font;        /* 目前的 \fN；-1 為預設字型（\deffN） */
    LONG defining;    /* 進入群組時字型表中正在定義的字型；巢狀目的地（\panose、\fname、\fontemb）結束後回到同一個項目 */
} RtfTextState;

enum { RTF_FONT_LIMIT = 256 };

typedef struct RtfFont {
    LONG number;
    UINT codepage; /* 0：沒有 \fcharset／\cpg，沿用文件字碼頁 */
    BOOL explicit_codepage; /* 由 \cpgN 指定，優先於 \fcharsetN */
} RtfFont;

typedef struct RtfText {
    RtfBuffer *out;
    UINT document;    /* \ansicpgN（或 \ansi／\mac／\pc／\pca）的文件字碼頁 */
    LONG font;        /* 目前字型，與群組堆疊同步 */
    LONG default_font;
    LONG defining;    /* 字型表中正在定義的字型（RtfFont 索引，-1 為無） */
    RtfFont fonts[RTF_FONT_LIMIT];
    ULONG font_count; /* 超過上限的字型定義略過，文字改用文件字碼頁 */
    BYTE pending[64]; /* 連續的 \'hh 位元組，一起依字碼頁轉換（DBCS） */
    ULONG pending_count;
    ULONG skip_left; /* \u 之後還要略過的替代字元數 */
} RtfText;

static HRESULT rtf_text_char(RtfText *t, WCHAR c) { return rtf_append(t->out, (const BYTE *)&c, sizeof(c)); }

/* \fcharsetN 對應的 Windows 字碼頁（0 為不明，沿用文件字碼頁） */
static UINT rtf_charset_codepage(LONG charset)
{
    switch (charset) {
    case 0: return 1252;   /* ANSI_CHARSET */
    case 1: return 0;      /* DEFAULT_CHARSET：沿用文件字碼頁 */
    case 2: return 42;     /* SYMBOL_CHARSET（CP_SYMBOL） */
    case 77: return 10000; /* MAC_CHARSET（Mac Roman） */
    case 78: return 10001; /* Mac Shift-JIS */
    case 79: return 10003; /* Mac Hangul */
    case 80: return 10008; /* Mac GB2312 */
    case 81: return 10002; /* Mac Big5 */
    case 83: return 10005; /* Mac Hebrew */
    case 84: return 10004; /* Mac Arabic */
    case 85: return 10006; /* Mac Greek */
    case 86: return 10081; /* Mac Turkish */
    case 87: return 10021; /* Mac Thai */
    case 88: return 10029; /* Mac East Europe */
    case 89: return 10007; /* Mac Russian */
    case 128: return 932;  /* SHIFTJIS_CHARSET */
    case 129: return 949;  /* HANGEUL_CHARSET */
    case 130: return 1361; /* JOHAB_CHARSET */
    case 134: return 936;  /* GB2312_CHARSET */
    case 136: return 950;  /* CHINESEBIG5_CHARSET */
    case 161: return 1253; /* GREEK_CHARSET */
    case 162: return 1254; /* TURKISH_CHARSET */
    case 163: return 1258; /* VIETNAMESE_CHARSET */
    case 177: return 1255; /* HEBREW_CHARSET */
    case 178: return 1256; /* ARABIC_CHARSET */
    case 179: return 1256; /* Arabic Traditional */
    case 180: return 1256; /* Arabic user */
    case 181: return 1255; /* Hebrew user */
    case 186: return 1257; /* BALTIC_CHARSET */
    case 204: return 1251; /* RUSSIAN_CHARSET */
    case 222: return 874;  /* THAI_CHARSET */
    case 238: return 1250; /* EASTEUROPE_CHARSET */
    case 254: return 437;  /* PC 437 */
    case 255: return CP_OEMCP; /* OEM_CHARSET */
    default: return 0;
    }
}

static const RtfFont *rtf_text_find_font(const RtfText *t, LONG number)
{
    for (ULONG i = 0; i < t->font_count; ++i)
        if (t->fonts[i].number == number) return &t->fonts[i];
    return NULL;
}

/* 目前文字的字碼頁：目前字型（沒有時為 \deff 字型）的字元集，否則文件字碼頁 */
static UINT rtf_text_codepage(const RtfText *t)
{
    const RtfFont *font = rtf_text_find_font(t, t->font >= 0 ? t->font : t->default_font);
    return font && font->codepage ? font->codepage : t->document;
}

/* pending 中完整字元的位元組數（DBCS 前導位元組或 UTF-8 多位元組序列不在結尾被切開） */
static ULONG rtf_text_complete(const RtfText *t, UINT codepage)
{
    ULONG i = 0;
    while (i < t->pending_count) {
        const BYTE b = t->pending[i];
        ULONG n = 1;
        if (codepage == CP_UTF8) n = b >= 0xf0 ? 4 : b >= 0xe0 ? 3 : b >= 0xc0 ? 2 : 1;
        else if (IsDBCSLeadByteEx(codepage, b)) n = 2;
        if (n > t->pending_count - i) break;
        i += n;
    }
    return i;
}

/* partial 為 TRUE（緩衝區已滿）時只轉換完整字元，剩下的前導位元組留到下一批 */
static HRESULT rtf_text_flush_part(RtfText *t, BOOL partial)
{
    if (!t->pending_count) return S_OK;
    const UINT codepage = rtf_text_codepage(t);
    ULONG count = partial ? rtf_text_complete(t, codepage) : t->pending_count;
    if (!count) count = t->pending_count; /* 整批都不完整：不可能再補齊，直接轉換 */
    WCHAR wide[64];
    int n = MultiByteToWideChar(codepage, 0, (const char *)t->pending, (int)count, wide, 64);
    if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, (const char *)t->pending, (int)count, wide, 64);
    for (ULONG i = count; i < t->pending_count; ++i) t->pending[i - count] = t->pending[i];
    t->pending_count -= count;
    return n > 0 ? rtf_append(t->out, (const BYTE *)wide, (ULONG)n * (ULONG)sizeof(WCHAR)) : S_OK;
}

static HRESULT rtf_text_flush(RtfText *t) { return rtf_text_flush_part(t, FALSE); }

/* 加入一個 \'hh 或高位元位元組 */
static HRESULT rtf_text_byte(RtfText *t, BYTE c)
{
    HRESULT hr = S_OK;
    if (t->pending_count == sizeof(t->pending)) hr = rtf_text_flush_part(t, TRUE);
    if (SUCCEEDED(hr)) t->pending[t->pending_count++] = c;
    return hr;
}

static BOOL rtf_text_word(const char *word, const char *const *list)
{
    for (; *list; ++list)
        if (!lstrcmpA(word, *list)) return TRUE;
    return FALSE;
}

/* 略過的目的地群組（其中的文字不是本文） */
static const char *const rtf_text_hidden[] = {
    "fonttbl", "colortbl", "stylesheet", "info", "pict", "header", "headerl", "headerr", "headerf", "footer", "footerl", "footerr",
    "footerf", "fldinst", "xe", "tc", "bkmkstart", "bkmkend", "themedata", "colorschememapping", "latentstyles", "datastore",
    "listtable", "listoverridetable", "rsidtbl", "generator", "filetbl", "revtbl", "pgdsctbl", "xmlnstbl", "objdata", "objclass",
    "nonshppict", "pntxta", "pntxtb", "author", "operator", "title", "subject", "keywords", "comment", "doccomm", "template",
    NULL};

static HRESULT rtf_to_text(const BYTE *rtf, ULONG size, RtfBuffer *out)
{
    RtfText *t = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(RtfText)); /* 字型表約 2 KiB，不放堆疊 */
    if (!t) return MAPI_E_NOT_ENOUGH_MEMORY;
    t->out = out;
    t->document = 1252;
    t->font = t->default_font = t->defining = -1;
    RtfTextState stack[128];
    ULONG depth = 0;
    RtfTextState state = {FALSE, FALSE, 1, -1, -1};
    HRESULT hr = S_OK;
    BOOL ignorable = FALSE; /* 剛讀到 \* */
    for (ULONG i = 0; SUCCEEDED(hr) && i < size;) {
        const BYTE c = rtf[i];
        if (c == '{' || c == '}') {
            hr = rtf_text_flush(t);
            t->skip_left = 0;
            if (c == '{') {
                state.defining = t->defining;
                if (depth < sizeof(stack) / sizeof(stack[0])) stack[depth] = state;
                ++depth;
            } else if (depth) {
                --depth;
                const BOOL saved = depth < sizeof(stack) / sizeof(stack[0]);
                if (saved) state = stack[depth];
                t->font = state.font;                     /* 群組結束時恢復字型 */
                t->defining = saved ? state.defining : -1; /* 回到進入群組前正在定義的字型（字型項目群組結束時為 -1） */
            }
            ignorable = FALSE;
            ++i;
            continue;
        }
        if (c == '\r' || c == '\n' || !c) {
            ++i;
            continue;
        }
        if (c != '\\') {
            if (state.fonttbl && c == ';') t->defining = -1; /* 不用群組分隔的字型表項目 */
            if (t->skip_left) {
                --t->skip_left;
            } else if (!state.skip) {
                /* 高位元位元組，或補在未完成 DBCS 前導位元組之後的尾位元組（可能小於 0x80），一起依字碼頁轉換 */
                if (c >= 0x80 || (t->pending_count && rtf_text_complete(t, rtf_text_codepage(t)) < t->pending_count)) {
                    hr = rtf_text_byte(t, c);
                } else {
                    hr = rtf_text_flush(t);
                    if (SUCCEEDED(hr)) hr = rtf_text_char(t, c);
                }
            }
            ++i;
            continue;
        }
        if (++i >= size) break;
        const BYTE s = rtf[i];
        if (!((s >= 'a' && s <= 'z') || (s >= 'A' && s <= 'Z'))) { /* 控制符號 */
            ++i;
            if (s == '*') {
                ignorable = TRUE;
                continue;
            }
            if (s == '\'') {
                ULONG value = 0;
                unsigned digits = 0;
                while (digits < 2 && i < size) {
                    const BYTE h = rtf[i];
                    const int v = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
                    if (v < 0) break;
                    value = value << 4 | (ULONG)v;
                    ++digits;
                    ++i;
                }
                if (t->skip_left) {
                    --t->skip_left;
                } else if (!state.skip && digits) {
                    hr = rtf_text_byte(t, (BYTE)value);
                }
                continue;
            }
            if (t->skip_left) {
                --t->skip_left;
                continue;
            }
            if (state.skip) continue;
            if ((s == '\\' || s == '{' || s == '}') && t->pending_count && rtf_text_complete(t, rtf_text_codepage(t)) < t->pending_count) {
                hr = rtf_text_byte(t, s); /* DBCS 尾位元組 0x5C／0x7B／0x7D 依規則跳脫，與前導位元組一起轉換 */
                continue;
            }
            hr = rtf_text_flush(t);
            if (FAILED(hr)) break;
            if (s == '\\' || s == '{' || s == '}') hr = rtf_text_char(t, s);
            else if (s == '~') hr = rtf_text_char(t, 0x00a0);
            else if (s == '_') hr = rtf_text_char(t, L'-');
            else if (s == '\r' || s == '\n') hr = rtf_append(out, (const BYTE *)L"\r\n", 2 * sizeof(WCHAR));
            continue;
        }
        char word[33];
        ULONG length = 0;
        while (i < size && ((rtf[i] >= 'a' && rtf[i] <= 'z') || (rtf[i] >= 'A' && rtf[i] <= 'Z'))) {
            if (length < sizeof(word) - 1) word[length++] = (char)rtf[i];
            ++i;
        }
        word[length] = 0;
        BOOL negative = FALSE, has_value = FALSE;
        LONG value = 0;
        if (i < size && rtf[i] == '-') {
            negative = TRUE;
            ++i;
        }
        while (i < size && rtf[i] >= '0' && rtf[i] <= '9') {
            if (value < 100000000) value = value * 10 + (rtf[i] - '0');
            has_value = TRUE;
            ++i;
        }
        if (negative) value = -value;
        if (i < size && rtf[i] == ' ') ++i;
        if (!lstrcmpA(word, "bin") && has_value && value > 0) { /* 二進位資料：任何狀態都直接略過 N 個位元組 */
            if (ignorable) state.skip = TRUE;
            ignorable = FALSE;
            if (!state.skip && t->skip_left) --t->skip_left; /* \binN 與其資料在 \ucN 的計數中算一個字元 */
            i = (ULONG)value > size - i ? size : i + (ULONG)value;
            continue;
        }
        if (!lstrcmpA(word, "fonttbl")) state.fonttbl = TRUE; /* 群組內容不是本文，但要讀字型定義 */
        if (ignorable || rtf_text_word(word, rtf_text_hidden)) {
            state.skip = TRUE;
            ignorable = FALSE;
            continue;
        }
        if (!lstrcmpA(word, "uc")) {
            state.skip_chars = has_value && value >= 0 ? (ULONG)value : 1;
            continue;
        }
        if (state.fonttbl) { /* 字型定義：\fN 開始一個項目，\fcharsetN／\cpgN 決定該字型的字碼頁 */
            if (!lstrcmpA(word, "f") && has_value) {
                t->defining = -1;
                for (ULONG k = 0; k < t->font_count && t->defining < 0; ++k)
                    if (t->fonts[k].number == value) t->defining = (LONG)k;
                if (t->defining < 0 && t->font_count < RTF_FONT_LIMIT) {
                    t->fonts[t->font_count] = (RtfFont){value, 0, FALSE};
                    t->defining = (LONG)t->font_count++;
                }
            } else if (t->defining >= 0 && has_value && !lstrcmpA(word, "fcharset")) {
                RtfFont *font = &t->fonts[t->defining];
                if (!font->explicit_codepage) font->codepage = rtf_charset_codepage(value);
            } else if (t->defining >= 0 && has_value && value > 0 && !lstrcmpA(word, "cpg")) {
                t->fonts[t->defining].codepage = (UINT)value;
                t->fonts[t->defining].explicit_codepage = TRUE;
            }
            continue;
        }
        UINT document = 0;
        if (!lstrcmpA(word, "ansicpg") && has_value && value > 0) document = (UINT)value;
        else if (!lstrcmpA(word, "ansi")) document = 1252;
        else if (!lstrcmpA(word, "mac")) document = 10000;
        else if (!lstrcmpA(word, "pc")) document = 437;
        else if (!lstrcmpA(word, "pca")) document = 850;
        if (document) {
            hr = rtf_text_flush(t);
            t->document = document;
            continue;
        }
        if (!lstrcmpA(word, "deff") && has_value) {
            hr = rtf_text_flush(t);
            t->default_font = value;
            continue;
        }
        if (state.skip) continue;
        if ((!lstrcmpA(word, "f") && has_value) || !lstrcmpA(word, "plain")) { /* 換字型（\plain 回到預設字型）：之前的位元組先依舊字碼頁轉換 */
            hr = rtf_text_flush(t);
            state.font = t->font = word[1] ? -1 : value;
            continue;
        }
        if (!lstrcmpA(word, "u") && has_value) {
            hr = rtf_text_flush(t);
            if (SUCCEEDED(hr)) hr = rtf_text_char(t, (WCHAR)(value < 0 ? value + 65536 : value));
            t->skip_left = state.skip_chars;
            continue;
        }
        if (t->skip_left) { /* 替代字元以控制字表示時同樣略過 */
            --t->skip_left;
            continue;
        }
        WCHAR special = 0;
        const WCHAR *text = NULL;
        if (!lstrcmpA(word, "par") || !lstrcmpA(word, "line") || !lstrcmpA(word, "sect") || !lstrcmpA(word, "page") || !lstrcmpA(word, "row"))
            text = L"\r\n";
        else if (!lstrcmpA(word, "tab") || !lstrcmpA(word, "cell")) special = L'\t';
        else if (!lstrcmpA(word, "emdash")) special = 0x2014;
        else if (!lstrcmpA(word, "endash")) special = 0x2013;
        else if (!lstrcmpA(word, "bullet")) special = 0x2022;
        else if (!lstrcmpA(word, "lquote")) special = 0x2018;
        else if (!lstrcmpA(word, "rquote")) special = 0x2019;
        else if (!lstrcmpA(word, "ldblquote")) special = 0x201c;
        else if (!lstrcmpA(word, "rdblquote")) special = 0x201d;
        else if (!lstrcmpA(word, "emspace") || !lstrcmpA(word, "enspace") || !lstrcmpA(word, "qmspace")) special = L' ';
        if (!text && !special) continue;
        hr = rtf_text_flush(t);
        if (SUCCEEDED(hr)) hr = text ? rtf_append(out, (const BYTE *)text, 2 * sizeof(WCHAR)) : rtf_text_char(t, special);
    }
    if (SUCCEEDED(hr)) hr = rtf_text_flush(t);
    HeapFree(GetProcessHeap(), 0, t);
    return hr;
}

/* ---------- 純文字轉 RTF ---------- */

static HRESULT rtf_from_text(const WCHAR *text, ULONG chars, RtfBuffer *out)
{
    static const char head[] = "{\\rtf1\\ansi\\ansicpg1252\\fromtext \\deff0{\\fonttbl{\\f0\\fswiss Arial;}}\r\n\\uc1\\pard\\plain\\f0\\fs20 ";
    HRESULT hr = rtf_append(out, (const BYTE *)head, sizeof(head) - 1);
    for (ULONG i = 0; SUCCEEDED(hr) && i < chars; ++i) {
        const WCHAR c = text[i];
        char piece[16];
        int n;
        if (c == L'\r' && i + 1 < chars && text[i + 1] == L'\n') {
            ++i;
            n = wsprintfA(piece, "\\par\r\n");
        } else if (c == L'\r' || c == L'\n') {
            n = wsprintfA(piece, "\\par\r\n");
        } else if (c == L'\t') {
            n = wsprintfA(piece, "\\tab ");
        } else if (c == L'\\' || c == L'{' || c == L'}') {
            piece[0] = '\\';
            piece[1] = (char)c;
            n = 2;
        } else if (c >= 0x20 && c < 0x80) {
            piece[0] = (char)c;
            n = 1;
        } else if (!c) {
            continue;
        } else {
            n = wsprintfA(piece, "\\u%d?", (int)(c > 0x7fff ? (int)c - 65536 : (int)c));
        }
        hr = rtf_append(out, (const BYTE *)piece, (ULONG)n);
    }
    if (SUCCEEDED(hr)) hr = rtf_append(out, (const BYTE *)"\\par\r\n}", 7);
    return hr;
}

/* 壓縮成 PR_RTF_COMPRESSED 的線上格式（16 位元組標頭＋LZFu 內容） */
static HRESULT rtf_sync_pack(const RtfBuffer *plain, RtfBuffer *packed)
{
    RtfBuffer payload = {0};
    HRESULT hr = rtf_compress(plain, &payload);
    if (SUCCEEDED(hr) && payload.size > UINT32_MAX - 16) hr = MAPI_E_TOO_BIG;
    if (SUCCEEDED(hr)) {
        const ULONG header[] = {payload.size + 12, plain->size, RTF_LZFU, rtf_crc(payload.bytes, payload.size)};
        hr = rtf_append(packed, (const BYTE *)header, sizeof(header));
        if (SUCCEEDED(hr)) hr = rtf_append(packed, payload.bytes, payload.size);
    }
    CoTaskMemFree(payload.bytes);
    return hr;
}

/* 寫入整段二進位或字串（不含結尾 NUL）：先以 IStream（MAPI_CREATE|MAPI_MODIFY），不支援時改用 SetProps */
static HRESULT rtf_sync_write(LPMESSAGE message, ULONG tag, const BYTE *data, ULONG size)
{
    LPUNKNOWN unknown = NULL;
    HRESULT hr = message->lpVtbl->OpenProperty(message, tag, &rtf_sync_iid_stream, STGM_CREATE | STGM_READWRITE, MAPI_CREATE | MAPI_MODIFY, &unknown);
    if (SUCCEEDED(hr) && unknown) {
        IStream *stream = (IStream *)unknown;
        const ULARGE_INTEGER length = {.QuadPart = size};
        hr = stream->lpVtbl->SetSize(stream, length);
        if (SUCCEEDED(hr)) {
            const LARGE_INTEGER start = {.QuadPart = 0};
            hr = stream->lpVtbl->Seek(stream, start, STREAM_SEEK_SET, NULL);
        }
        if (SUCCEEDED(hr)) hr = rtf_write_all(stream, data, size);
        if (SUCCEEDED(hr)) hr = stream->lpVtbl->Commit(stream, STGC_DEFAULT);
        unknown->lpVtbl->Release(unknown);
        return hr;
    }
    if (hr == MAPI_E_NO_ACCESS) return hr;
    RtfBuffer copy = {0};
    SPropValue value = {tag, 0, {.l = 0}};
    if (PROP_TYPE(tag) == PT_UNICODE || PROP_TYPE(tag) == PT_STRING8) { /* SetProps 需要結尾 NUL（兩個位元組涵蓋兩種寬度） */
        hr = rtf_append(&copy, data, size);
        if (SUCCEEDED(hr)) hr = rtf_append(&copy, (const BYTE *)L"", sizeof(WCHAR));
        value.Value.lpszA = SUCCEEDED(hr) ? (LPSTR)copy.bytes : NULL; /* 與 lpszW 同位置 */
    } else {
        hr = S_OK;
        value.Value.bin.cb = size;
        value.Value.bin.lpb = (LPBYTE)data;
    }
    LPSPropProblemArray problems = NULL;
    if (SUCCEEDED(hr)) hr = message->lpVtbl->SetProps(message, 1, &value, &problems);
    if (SUCCEEDED(hr) && problems) {
        if (problems->cProblem) hr = problems->aProblem[0].scode;
        MAPIFreeBuffer(problems);
    }
    CoTaskMemFree(copy.bytes);
    return hr;
}

/* 寫入同步輔助屬性；值與目前相同時不寫 */
static HRESULT rtf_sync_mark(LPMESSAGE message, const RtfSyncDigest *digest, BOOL *updated)
{
    SizedSPropTagArray(6, tags) = {6, {PR_RTF_IN_SYNC, PR_RTF_SYNC_BODY_CRC, PR_RTF_SYNC_BODY_COUNT, PR_RTF_SYNC_BODY_TAG_A,
                                       PR_RTF_SYNC_PREFIX_COUNT, PR_RTF_SYNC_TRAILING_COUNT}};
    ULONG count = 0;
    LPSPropValue current = NULL;
    HRESULT hr = message->lpVtbl->GetProps(message, (LPSPropTagArray)(void *)&tags, 0, &count, &current);
    if (FAILED(hr)) return hr;
    SPropValue values[6] = {
        {PR_RTF_IN_SYNC, 0, {.b = 1}},
        {PR_RTF_SYNC_BODY_CRC, 0, {.l = (LONG)digest->crc}},
        {PR_RTF_SYNC_BODY_COUNT, 0, {.l = (LONG)digest->count}},
        {PR_RTF_SYNC_BODY_TAG_A, 0, {.lpszA = (LPSTR)digest->tag}},
        {PR_RTF_SYNC_PREFIX_COUNT, 0, {.l = 0}},
        {PR_RTF_SYNC_TRAILING_COUNT, 0, {.l = 0}},
    };
    BOOL same = current && count == 6;
    for (ULONG i = 0; same && i < 6; ++i) {
        if (current[i].ulPropTag != values[i].ulPropTag) same = FALSE;
        else if (i == 0) same = current[i].Value.b != 0;
        else if (i == 3) same = current[i].Value.lpszA && !lstrcmpA(current[i].Value.lpszA, digest->tag);
        else same = current[i].Value.l == values[i].Value.l;
    }
    if (current) MAPIFreeBuffer(current);
    if (same) return S_OK;
    LPSPropProblemArray problems = NULL;
    hr = message->lpVtbl->SetProps(message, 6, values, &problems);
    if (problems) MAPIFreeBuffer(problems); /* 個別輔助屬性寫不進去不影響文字同步 */
    if (SUCCEEDED(hr)) *updated = TRUE;
    return SUCCEEDED(hr) ? S_OK : hr;
}

STDAPI_(HRESULT) RTFSync(LPMESSAGE message, ULONG flags, WINBOOL *updated)
{
    if (!message || IsBadReadPtr(message, sizeof(void *)) || !updated || IsBadWritePtr(updated, sizeof(*updated))) return MAPI_E_INVALID_PARAMETER;
    *updated = FALSE;
    if (flags & ~(RTF_SYNC_RTF_CHANGED | RTF_SYNC_BODY_CHANGED)) return MAPI_E_UNKNOWN_FLAGS;
    if (!flags) return S_OK;
    RtfBuffer stored = {0}, rtf = {0}, rtf_text = {0}, body = {0}, generated = {0}, packed = {0};
    BOOL have_rtf = FALSE, have_body = FALSE, changed = FALSE;
    HRESULT hr = rtf_sync_read(message, PR_RTF_COMPRESSED, &stored);
    if (SUCCEEDED(hr)) {
        IStream *memory = NULL, *wrapped = NULL;
        hr = CreateStreamOnHGlobal(NULL, TRUE, &memory);
        if (SUCCEEDED(hr)) hr = rtf_write_all(memory, stored.bytes, stored.size);
        if (SUCCEEDED(hr)) {
            const LARGE_INTEGER start = {.QuadPart = 0};
            hr = memory->lpVtbl->Seek(memory, start, STREAM_SEEK_SET, NULL);
        }
        if (SUCCEEDED(hr)) hr = WrapCompressedRTFStream(memory, 0, &wrapped);
        if (SUCCEEDED(hr)) hr = rtf_sync_drain(wrapped, &rtf);
        if (wrapped) wrapped->lpVtbl->Release(wrapped);
        if (memory) memory->lpVtbl->Release(memory);
        if (SUCCEEDED(hr)) hr = rtf_to_text(rtf.bytes, rtf.size, &rtf_text);
        have_rtf = SUCCEEDED(hr);
    } else if (hr == MAPI_E_NOT_FOUND) {
        hr = S_OK;
    }
    if (SUCCEEDED(hr)) {
        hr = rtf_sync_body(message, &body);
        if (hr == MAPI_E_NOT_FOUND) hr = S_OK;
        else have_body = SUCCEEDED(hr);
    }
    RtfSyncDigest from_rtf = {0}, from_body = {0};
    if (SUCCEEDED(hr) && have_rtf) hr = rtf_sync_digest((const WCHAR *)(void *)rtf_text.bytes, rtf_text.size / (ULONG)sizeof(WCHAR), &from_rtf);
    if (SUCCEEDED(hr) && have_body) hr = rtf_sync_digest((const WCHAR *)(void *)body.bytes, body.size / (ULONG)sizeof(WCHAR), &from_body);
    const BOOL same = have_rtf && have_body && from_rtf.crc == from_body.crc && from_rtf.count == from_body.count;
    const RtfSyncDigest *digest = NULL;
    if (SUCCEEDED(hr) && (flags & RTF_SYNC_RTF_CHANGED) && have_rtf) { /* RTF 為準 */
        digest = &from_rtf;
        if (!same) {
            hr = rtf_sync_write(message, PR_BODY_W, rtf_text.bytes, rtf_text.size);
            changed = SUCCEEDED(hr);
        }
    } else if (SUCCEEDED(hr) && have_body) { /* 本文為準 */
        digest = &from_body;
        if (!same) {
            hr = rtf_from_text((const WCHAR *)(void *)body.bytes, body.size / (ULONG)sizeof(WCHAR), &generated);
            if (SUCCEEDED(hr)) hr = rtf_sync_pack(&generated, &packed);
            if (SUCCEEDED(hr)) hr = rtf_sync_write(message, PR_RTF_COMPRESSED, packed.bytes, packed.size);
            changed = SUCCEEDED(hr);
        }
    }
    if (SUCCEEDED(hr) && digest) hr = rtf_sync_mark(message, digest, &changed);
    if (changed) *updated = TRUE;
    CoTaskMemFree(stored.bytes);
    CoTaskMemFree(rtf.bytes);
    CoTaskMemFree(rtf_text.bytes);
    CoTaskMemFree(body.bytes);
    CoTaskMemFree(generated.bytes);
    CoTaskMemFree(packed.bytes);
    return SUCCEEDED(hr) ? S_OK : hr;
}
