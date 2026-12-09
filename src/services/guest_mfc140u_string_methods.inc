// CStringT／CSimpleStringT 其餘成員：跨寬度轉換、VARIANT、字串資源、格式化、比較、大小寫、取代、切詞、
// 環境變數、BSTR、OEM 轉換與私有緩衝區操作。轉換與 CRT 呼叫依 ChTraitsCRT 的契約（CP_THREAD_ACP、旗標 0）。
#include <errno.h>
#include <mbstring.h>
#include <oleauto.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#ifndef STRUNCATE
#define STRUNCATE 80
#endif

// 模組的 __local_stdio_printf_options 儲存值為 0；求長度另加標準 snprintf 語義，寬字元另加舊式 %s／%c。
enum { printf_standard_snprintf = 2, printf_legacy_wide = 4 };

// AtlThrowImpl：E_OUTOFMEMORY 丟 CMemoryException，其餘丟 COleException。
static void __attribute__((noreturn)) string_atl_throw(HRESULT error) {
    if (error == E_OUTOFMEMORY)
        AfxThrowMemoryException();
    AfxThrowOleException(error);
}

// AfxCrtErrorCheck：0 與 STRUNCATE 通過，ENOMEM 丟記憶體例外，其餘丟無效引數例外。
static int string_crt_check(int error) {
    if (error == 0 || error == STRUNCATE)
        return error;
    if (error == ENOMEM)
        AfxThrowMemoryException();
    AfxThrowInvalidArgException();
}

static unsigned string_other(unsigned width) { return width == string_wide ? string_ansi : string_wide; }

// 以 C 取代 C++ 例外展開：body 期間擲出的 CException* 先釋放暫存資源，再以原型別重新擲出。
static void string_guarded(MfcGuardedCall body, void *context, void (*cleanup)(void *), void *resource) {
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(body, context, &info);
    cleanup(resource);
    if (exception)
        mfc_rethrow(exception, info);
}

static void string_destroy_cleanup(void *string) { MfcStringDestroy(string); }
static void string_local_free_cleanup(void *memory) { LocalFree(memory); }
static void string_variant_cleanup(void *variant) { VariantClear(variant); }

// ---- 跨寬度轉換 ----

// 將 count 個「另一寬度」單位轉成 width 寬度；target 為 NULL 時只求所需長度。
static int string_convert(void *target, int capacity, const void *source, int count, unsigned width) {
    if (width == string_wide)
        return MultiByteToWideChar(CP_THREAD_ACP, 0, source, count, target, capacity);
    return WideCharToMultiByte(CP_THREAD_ACP, 0, source, count, target, capacity, NULL, NULL);
}

// GetBaseTypeLength＋ConvertToBaseType＋ReleaseBufferSetLength；轉換結果為空時清空。
static void string_set_converted(MfcString *string, const void *source, int count, unsigned width) {
    const int length = count > 0 ? string_convert(NULL, 0, source, count, width) : 0;
    if (length <= 0) {
        string_empty(string, width);
        return;
    }
    void *buffer = string_prepare(string, length, width);
    string_convert(buffer, length, source, count, width);
    string_set_length(string, length, width);
}

// operator=(PCYSTR)：來源以 NUL 結尾。
static void string_assign_other(MfcString *string, const void *source, unsigned width) {
    string_set_converted(string, source, source ? string_length(source, string_other(width)) : 0, width);
}

// ---- 字串資源 ----

// AtlGetStringResourceImage：取字串表區塊 (id>>4)+1 的第 id&15 項；長度 0 視為不存在。
static const WCHAR *string_resource_image(HINSTANCE module, UINT id, const WORD *language, int *length) {
    const LPCWSTR block = MAKEINTRESOURCEW((id >> 4) + 1);
    const HRSRC info = language ? FindResourceExW(module, (LPCWSTR)RT_STRING, block, *language)
                                : FindResourceW(module, block, (LPCWSTR)RT_STRING);
    if (!info)
        return NULL;
    const HGLOBAL handle = LoadResource(module, info);
    const WORD *at = handle ? LockResource(handle) : NULL;
    if (!at)
        return NULL;
    const WORD *end = (const WORD *)((const BYTE *)at + SizeofResource(module, info));
    for (UINT index = id & 15; index; --index) {
        if (at >= end)
            return NULL;
        at += 1 + *at;
    }
    if (at >= end || !*at || at + 1 + *at > end)
        return NULL;
    *length = *at;
    return (const WCHAR *)(at + 1);
}

static BOOL string_load_instance(MfcString *string, HINSTANCE module, UINT id, const WORD *language, unsigned width) {
    int length = 0;
    const WCHAR *text = string_resource_image(module, id, language, &length);
    if (!text)
        return FALSE;
    if (width == string_wide)
        string_set(string, text, length, width);
    else
        string_set_converted(string, text, length, width);
    return TRUE;
}

// LoadString(UINT)：由模組資源鏈找出含該字串的模組。
static BOOL string_load_id(MfcString *string, UINT id, unsigned width) {
    const HINSTANCE module = AfxFindStringResourceHandle(id);
    return module && string_load_instance(string, module, id, NULL, width);
}

// CheckImplicitLoad：MAKEINTRESOURCE 形式的指標視為字串資源編號，載入成功與否都視為已處理。
static BOOL string_implicit_load(MfcString *string, const void *source, unsigned width) {
    if (!source || !IS_INTRESOURCE(source))
        return FALSE;
    string_load_id(string, LOWORD((uintptr_t)source), width);
    return TRUE;
}

static MfcString *string_init_other(MfcString *out, const void *source, MfcStringManager *manager, BOOL implicit,
                                    unsigned width) {
    MfcStringInitManager(out, manager);
    if (!implicit || !string_implicit_load(out, source, width))
        string_assign_other(out, source, width);
    return out;
}

static MfcString *string_init_other_count(MfcString *out, const void *source, int count, MfcStringManager *manager,
                                          unsigned width) {
    MfcStringInitManager(out, manager);
    if (count > 0) {
        if (!source)
            AfxThrowOleException(E_INVALIDARG);
        string_set_converted(out, source, count, width);
    }
    return out;
}

// operator+=(PCYSTR)：先以 CStringT(psz, GetManager()) 轉換（含資源編號），再以 Append 附加。
typedef struct StringAppendOther { MfcString *string, *temporary; const void *source; unsigned width; } StringAppendOther;

static void string_append_other_body(void *context) {
    StringAppendOther *call = context;
    MfcString *temporary = call->temporary;
    if (!string_implicit_load(temporary, call->source, call->width))
        string_assign_other(temporary, call->source, call->width);
    string_append_text(call->string, temporary->characters, string_data(temporary)->length, call->width);
}

static void string_append_other(MfcString *string, const void *source, unsigned width) {
    MfcString temporary;
    MfcStringInitManager(&temporary, string_clone_manager(string_data(string)->manager));
    StringAppendOther call = {string, &temporary, source, width};
    string_guarded(string_append_other_body, &call, string_destroy_cleanup, &temporary);
}

// ---- VARIANT ----

// VariantChangeType 轉為 VT_BSTR；失敗時依 AtlThrow 丟出。
static void string_variant_text(VARIANT *result, const VARIANT *source) {
    VariantInit(result);
    const HRESULT error = VariantChangeType(result, (VARIANT *)source, 0, VT_BSTR);
    if (FAILED(error))
        string_atl_throw(error);
}

typedef struct StringVariantCall { MfcString *string; const WCHAR *text; unsigned width; BOOL append; } StringVariantCall;

static void string_variant_body(void *context) {
    StringVariantCall *call = context;
    if (call->append) {
        if (call->width == string_wide)
            string_append_text(call->string, call->text, string_length(call->text, string_wide), string_wide);
        else
            string_append_other(call->string, call->text, call->width);
    } else if (call->width == string_wide) {
        string_set(call->string, call->text, string_length(call->text, string_wide), string_wide);
    } else {
        string_assign_other(call->string, call->text, call->width);
    }
}

static void string_variant_apply(MfcString *string, const VARIANT *variant, unsigned width, BOOL append) {
    VARIANT text;
    string_variant_text(&text, variant);
    StringVariantCall call = {string, V_BSTR(&text), width, append};
    string_guarded(string_variant_body, &call, string_variant_cleanup, &text);
}

static MfcString *string_init_variant(MfcString *out, const VARIANT *variant, MfcStringManager *manager, unsigned width) {
    MfcStringInitManager(out, manager);
    string_variant_apply(out, variant, width, FALSE);
    return out;
}

// ---- 格式化 ----

static int string_formatted_length(const void *format, va_list args, unsigned width) {
    va_list copy;
    va_copy(copy, args);
    const int length = width == string_wide
        ? __stdio_common_vswprintf(printf_standard_snprintf | printf_legacy_wide, NULL, 0, format, NULL, copy)
        : __stdio_common_vsprintf(printf_standard_snprintf, NULL, 0, format, NULL, copy);
    va_end(copy);
    return length < 0 ? -1 : length;
}

static void string_format_into(void *buffer, int capacity, const void *format, va_list args, unsigned width) {
    if (width == string_wide)
        __stdio_common_vswprintf_s(printf_legacy_wide, buffer, (size_t)capacity, format, NULL, args);
    else
        __stdio_common_vsprintf_s(0, buffer, (size_t)capacity, format, NULL, args);
}

// FormatV：格式為 NULL 丟 E_INVALIDARG，長度計算失敗丟 E_FAIL。
static void string_format_v(MfcString *string, const void *format, va_list args, unsigned width) {
    if (!format)
        string_atl_throw(E_INVALIDARG);
    const int length = string_formatted_length(format, args, width);
    if (length < 0)
        string_atl_throw(E_FAIL);
    void *buffer = string_prepare(string, length, width);
    string_format_into(buffer, length + 1, format, args, width);
    string_set_length(string, length, width);
}

static void string_append_format_v(MfcString *string, const void *format, va_list args, unsigned width) {
    const int current = string_data(string)->length;
    const int length = string_formatted_length(format, args, width);
    if (length < 0)
        string_atl_throw(E_FAIL);
    if (length > INT_MAX - current)
        string_atl_throw(E_INVALIDARG);
    unsigned char *buffer = string_prepare(string, current + length, width);
    string_format_into(buffer + (size_t)current * width, length + 1, format, args, width);
    string_set_length(string, current + length, width);
}

static void string_set_body_cast(void *context) {
    StringAppendOther *call = context;
    string_set(call->string, call->source, string_length(call->source, call->width), call->width);
}

// FormatMessageV：FORMAT_MESSAGE_ALLOCATE_BUFFER | FROM_STRING；失敗且有錯誤碼時丟記憶體例外。
static void string_format_message_v(MfcString *string, const void *format, va_list *args, unsigned width) {
    const DWORD saved = GetLastError();
    SetLastError(0);
    void *text = NULL;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_STRING;
    const DWORD result = width == string_wide ? FormatMessageW(flags, format, 0, 0, (WCHAR *)&text, 0, args)
                                              : FormatMessageA(flags, format, 0, 0, (char *)&text, 0, args);
    if (!result && GetLastError())
        AfxThrowMemoryException();
    SetLastError(saved);
    const int length = text ? string_length(text, width) : 0;
    if (!length) {
        string_empty(string, width);
        LocalFree(text);
        return;
    }
    StringAppendOther call = {string, NULL, text, width};
    string_guarded(string_set_body_cast, &call, string_local_free_cleanup, text);
}

// 以 UINT 指定格式的成員：先把資源字串載入同寬度暫存，C++ 的暫存解構改由守護呼叫負責。
enum StringFormatKind { format_plain, format_append, format_message };
typedef struct StringFormatCall {
    MfcString *string, *format;
    const void *text;
    UINT id;
    va_list args;
    unsigned width;
    enum StringFormatKind kind;
} StringFormatCall;

static void string_format_dispatch(StringFormatCall *call, const void *format) {
    switch (call->kind) {
    case format_plain: string_format_v(call->string, format, call->args, call->width); break;
    case format_append: string_append_format_v(call->string, format, call->args, call->width); break;
    case format_message: string_format_message_v(call->string, format, &call->args, call->width); break;
    }
}

static void string_format_resource_body(void *context) {
    StringFormatCall *call = context;
    if (!string_load_id(call->format, call->id, call->width))
        string_atl_throw(E_FAIL);
    string_format_dispatch(call, call->format->characters);
}

static void string_format_resource(StringFormatCall *call) {
    MfcString format;
    MfcStringInitManager(&format, string_clone_manager(string_data(call->string)->manager));
    call->format = &format;
    string_guarded(string_format_resource_body, call, string_destroy_cleanup, &format);
}

// ---- 比較、大小寫、取代、插入、切詞 ----

static int string_compare_text(const MfcString *string, const void *text, unsigned width, int kind) {
    const void *own = string->characters;
    if (width == string_wide) {
        switch (kind) {
        case 0: return wcscmp(own, text);
        case 1: return _wcsicmp(own, text);
        case 2: return wcscoll(own, text);
        default: return _wcsicoll(own, text);
        }
    }
    switch (kind) {
    case 0: return _mbscmp(own, text);
    case 1: return _mbsicmp(own, text);
    case 2: return _mbscoll(own, text);
    default: return _mbsicoll(own, text);
    }
}

enum StringCaseKind { case_lower, case_upper, case_reverse };

static MfcString *string_change_case(MfcString *string, enum StringCaseKind kind, unsigned width) {
    const int length = string_data(string)->length;
    void *buffer = string_prepare(string, length, width);
    if (width == string_wide) {
        if (kind == case_lower)
            _wcslwr_s(buffer, (size_t)length + 1);
        else if (kind == case_upper)
            _wcsupr_s(buffer, (size_t)length + 1);
        else
            _wcsrev(buffer);
    } else {
        if (kind == case_lower)
            string_crt_check(_mbslwr_s(buffer, (size_t)length + 1));
        else if (kind == case_upper)
            string_crt_check(_mbsupr_s(buffer, (size_t)length + 1));
        else
            _mbsrev(buffer);
    }
    string_set_length(string, length, width);
    return string;
}

// CharNext：寬字元逐一前進，MBCS 依 _mbsinc（前導位元組後接非 NUL 才算雙位元組）。
static int string_next(const void *buffer, int at, unsigned width) {
    if (width == string_wide)
        return at + 1;
    const unsigned char *base = buffer;
    return (int)(_mbsinc(base + at) - base);
}

static int string_replace_unit(MfcString *string, unsigned old_unit, unsigned new_unit, unsigned width) {
    if (old_unit == new_unit)
        return 0;
    const int length = string_data(string)->length;
    void *buffer = string->characters;
    BOOL copied = FALSE;
    int count = 0;
    for (int at = 0; at < length; at = string_next(buffer, at, width)) {
        if (string_unit(buffer, at, width) != old_unit)
            continue;
        if (!copied) {
            copied = TRUE;
            buffer = string_prepare(string, length, width);
        }
        string_store(buffer, at, width, new_unit);
        ++count;
    }
    if (copied)
        string_set_length(string, length, width);
    return count;
}

static const unsigned char *string_find_in(const void *start, const void *needle, unsigned width) {
    return width == string_wide ? (const unsigned char *)wcsstr(start, needle)
                                : (const unsigned char *)_mbsstr(start, needle);
}

// Replace(PCXSTR, PCXSTR)：內嵌 NUL 分段搜尋；先計數決定容量，再於原處逐一取代。
static int string_replace_text(MfcString *string, const void *old_text, const void *new_text, unsigned width) {
    const int old_length = old_text ? string_length(old_text, width) : 0;
    if (!old_length)
        return 0;
    const int new_length = new_text ? string_length(new_text, width) : 0;
    const int length = string_data(string)->length;
    const unsigned char *base = string->characters;
    long long count = 0;
    for (int at = 0; at < length;) {
        const unsigned char *segment = base + (size_t)at * width, *hit;
        while ((hit = string_find_in(segment, old_text, width))) {
            ++count;
            segment = hit + (size_t)old_length * width;
        }
        at = (int)((segment - base) / width) + string_length(segment, width) + 1;
    }
    if (!count)
        return 0;
    const long long target = length + (long long)(new_length - old_length) * count;
    if (target > INT_MAX)
        string_atl_throw(E_INVALIDARG);
    // 來源字串若指向自身緩衝區，配置後改指新位置。
    const size_t size = ((size_t)length + 1) * width;
    const uintptr_t old_offset = (uintptr_t)old_text - (uintptr_t)base, new_offset = (uintptr_t)new_text - (uintptr_t)base;
    unsigned char *buffer = string_prepare(string, target > length ? (int)target : length, width);
    if (old_offset < size)
        old_text = buffer + old_offset;
    if (new_text && new_offset < size)
        new_text = buffer + new_offset;
    int current = length;
    for (int at = 0; at < current;) {
        unsigned char *segment = buffer + (size_t)at * width;
        const unsigned char *hit;
        while ((hit = string_find_in(segment, old_text, width))) {
            unsigned char *place = (unsigned char *)hit;
            const int position = (int)((place - buffer) / width);
            const int balance = current - position - old_length;
            string_move(place + (size_t)new_length * width, place + (size_t)old_length * width, (size_t)balance * width);
            string_move(place, new_text, (size_t)new_length * width);
            current += new_length - old_length;
            string_store(buffer, current, width, 0);
            segment = place + (size_t)new_length * width;
        }
        at = (int)((segment - buffer) / width) + string_length(segment, width) + 1;
    }
    string_set_length(string, current, width);
    return (int)count;
}

// Insert：位置夾在 [0, 長度]；插入內容可指向自身緩衝區（依移動後的位置讀取）。
static int string_insert(MfcString *string, int index, const void *text, int count, unsigned width) {
    const int length = string_data(string)->length;
    if (index < 0)
        index = 0;
    if (index > length)
        index = length;
    if (count <= 0)
        return length;
    if (count > INT_MAX - length)
        string_atl_throw(E_INVALIDARG);
    const size_t size = ((size_t)length + 1) * width;
    const uintptr_t offset = (uintptr_t)text - (uintptr_t)string->characters;
    unsigned char *buffer = string_prepare(string, length + count, width);
    string_move(buffer + (size_t)(index + count) * width, buffer + (size_t)index * width,
                ((size_t)(length - index) + 1) * width);
    for (int at = 0; at < count; ++at) {
        unsigned unit;
        if (offset < size) {
            size_t source = offset + (size_t)at * width;
            if (source >= (size_t)index * width)
                source += (size_t)count * width;
            unit = string_unit(buffer + source, 0, width);
        } else {
            unit = string_unit(text, at, width);
        }
        string_store(buffer, index + at, width, unit);
    }
    string_set_length(string, length + count, width);
    return length + count;
}

static int string_span_from(const void *start, const void *set, unsigned width, BOOL include) {
    if (width == string_wide)
        return (int)(include ? wcsspn(start, set) : wcscspn(start, set));
    return (int)(include ? _mbsspn(start, set) : _mbscspn(start, set));
}

// Tokenize：跳過分隔字元後取到下一個分隔字元；結束時 *start 設為 -1 並回傳空字串。
static MfcString *string_tokenize(const MfcString *string, MfcString *out, const void *tokens, int *start,
                                  unsigned width) {
    if (*start < 0)
        string_atl_throw(E_INVALIDARG);
    const int length = string_data(string)->length;
    MfcStringManager *manager = string_clone_manager(string_data(string)->manager);
    if (!tokens || !string_unit(tokens, 0, width)) {
        if (*start < length) {
            const void *rest = string_offset(string->characters, *start, width);
            return string_init_chars(out, rest, string_length(rest, width), manager, width);
        }
    } else if (*start < length) {
        const unsigned char *place = string_offset(string->characters, *start, width);
        const int including = string_span_from(place, tokens, width, TRUE);
        if (*start + including < length) {
            place += (size_t)including * width;
            const int excluding = string_span_from(place, tokens, width, FALSE);
            const int from = *start + including;
            *start = from + excluding + 1;
            return string_slice(string, out, from, excluding, width);
        }
    }
    *start = -1;
    return MfcStringInitManager(out, manager);
}

// ---- 環境變數、BSTR、OEM ----

static BOOL string_environment(MfcString *string, const void *name, unsigned width) {
    const DWORD length = width == string_wide ? GetEnvironmentVariableW(name, NULL, 0) : GetEnvironmentVariableA(name, NULL, 0);
    if (!length) {
        string_empty(string, width);
        return FALSE;
    }
    void *buffer = string_prepare(string, (int)length, width);
    if (width == string_wide)
        GetEnvironmentVariableW(name, buffer, length);
    else
        GetEnvironmentVariableA(name, buffer, length);
    string_release_buffer(string, -1, width);
    return TRUE;
}

static BSTR string_alloc_bstr(const MfcString *string, unsigned width) {
    const int length = string_data(string)->length;
    BSTR result;
    if (width == string_wide) {
        result = SysAllocStringLen(string->characters, (UINT)length);
    } else {
        const int units = MultiByteToWideChar(CP_THREAD_ACP, 0, string->characters, length, NULL, 0);
        result = SysAllocStringLen(NULL, (UINT)units);
        if (result)
            MultiByteToWideChar(CP_THREAD_ACP, 0, string->characters, length, result, units);
    }
    if (!result)
        AfxThrowMemoryException();
    return result;
}

static BSTR string_set_bstr(const MfcString *string, BSTR *target, unsigned width) {
    const int length = string_data(string)->length;
    if (width == string_wide) {
        if (!SysReAllocStringLen(target, string->characters, (UINT)length))
            AfxThrowMemoryException();
    } else {
        const int units = MultiByteToWideChar(CP_THREAD_ACP, 0, string->characters, length, NULL, 0);
        if (!SysReAllocStringLen(target, NULL, (UINT)units))
            AfxThrowMemoryException();
        MultiByteToWideChar(CP_THREAD_ACP, 0, string->characters, length, *target, units);
    }
    return *target;
}

static void string_oem(MfcString *string, BOOL to_oem) {
    const int length = string_data(string)->length;
    char *buffer = string_prepare(string, length, string_ansi);
    const BOOL done = to_oem ? CharToOemBuffA(buffer, buffer, (DWORD)length + 1)
                             : OemToCharBuffA(buffer, buffer, (DWORD)length + 1);
    if (!done)
        string_atl_throw(HRESULT_FROM_WIN32(GetLastError()));
    string_set_length(string, length, string_ansi);
}

// ---- CSimpleStringT 私有成員 ----

static void string_fork(MfcString *string, int length, unsigned width) {
    MfcStringData *old = string_data(string);
    const int old_length = old->length;
    MfcStringData *data = string_new(string_clone_manager(old->manager), length, width);
    const int copy = (old_length < length ? old_length : length) + 1;
    string_move(data + 1, old + 1, (size_t)copy * width);
    data->length = old_length;
    string_release(old);
    string_attach(string, data);
}

static void string_reallocate(MfcString *string, int length, unsigned width) {
    MfcStringData *old = string_data(string);
    if (old->capacity >= length || length <= 0)
        AfxThrowMemoryException();
    MfcStringManager *manager = old->manager;
    MfcStringData *data = string_block_size(length, width) ? manager->vtable->reallocate(manager, old, length, width) : NULL;
    if (!data)
        AfxThrowMemoryException();
    string_attach(string, data);
}

// PrepareWrite2：共用時分叉，容量不足時依 1.5 倍（超過 1G 後每次 1M）成長。
static void string_prepare_write(MfcString *string, int length, unsigned width) {
    MfcStringData *old = string_data(string);
    if (old->length > length)
        length = old->length;
    if (string_refs(old) > 1)
        string_fork(string, length, width);
    else if (old->capacity < length)
        string_reallocate(string, string_growth(old->capacity, length), width);
}

// ---- 匯出 ----

#define MFC_STRING_METHOD(result, name, args) result __attribute__((thiscall)) MfcString##name args
#define MFC_STRING_FORMAT_EXPORTS(suffix, Char, unit_width) \
    void __cdecl MfcStringFormat##suffix(MfcString *string, const Char *format, ...) { \
        va_list args; va_start(args, format); string_format_v(string, format, args, unit_width); va_end(args); \
    } \
    void __cdecl MfcStringFormatId##suffix(MfcString *string, UINT id, ...) { \
        StringFormatCall call = {.string = string, .id = id, .width = unit_width, .kind = format_plain}; \
        va_start(call.args, id); string_format_resource(&call); va_end(call.args); \
    } \
    MFC_STRING_METHOD(void, FormatV##suffix, (MfcString *string, const Char *format, va_list args)) { \
        string_format_v(string, format, args, unit_width); \
    } \
    void __cdecl MfcStringAppendFormat##suffix(MfcString *string, const Char *format, ...) { \
        va_list args; va_start(args, format); string_append_format_v(string, format, args, unit_width); va_end(args); \
    } \
    void __cdecl MfcStringAppendFormatId##suffix(MfcString *string, UINT id, ...) { \
        StringFormatCall call = {.string = string, .id = id, .width = unit_width, .kind = format_append}; \
        va_start(call.args, id); string_format_resource(&call); va_end(call.args); \
    } \
    MFC_STRING_METHOD(void, AppendFormatV##suffix, (MfcString *string, const Char *format, va_list args)) { \
        string_append_format_v(string, format, args, unit_width); \
    } \
    void __cdecl MfcStringFormatMessage##suffix(MfcString *string, const Char *format, ...) { \
        if (!format) string_atl_throw(E_INVALIDARG); \
        va_list args; va_start(args, format); string_format_message_v(string, format, &args, unit_width); va_end(args); \
    } \
    void __cdecl MfcStringFormatMessageId##suffix(MfcString *string, UINT id, ...) { \
        StringFormatCall call = {.string = string, .id = id, .width = unit_width, .kind = format_message}; \
        va_start(call.args, id); string_format_resource(&call); va_end(call.args); \
    } \
    MFC_STRING_METHOD(void, FormatMessageV##suffix, (MfcString *string, const Char *format, va_list *args)) { \
        string_format_message_v(string, format, args, unit_width); \
    }

MFC_STRING_FORMAT_EXPORTS(W, WCHAR, string_wide)
MFC_STRING_FORMAT_EXPORTS(A, char, string_ansi)
#undef MFC_STRING_FORMAT_EXPORTS

// Char 為本身寬度、Other 為另一寬度。
#define MFC_STRING_METHOD_EXPORTS(suffix, Char, Other, width) \
    MFC_STRING_METHOD(MfcString *, InitOther##suffix, (MfcString *out, const Other *p)) { \
        return string_init_other(out, p, AfxGetStringManager(), TRUE, width); \
    } \
    MFC_STRING_METHOD(MfcString *, InitOtherManager##suffix, (MfcString *out, const Other *p, MfcStringManager *m)) { \
        return string_init_other(out, p, m, TRUE, width); \
    } \
    MFC_STRING_METHOD(MfcString *, InitOtherCount##suffix, (MfcString *out, const Other *p, int count)) { \
        return string_init_other_count(out, p, count, AfxGetStringManager(), width); \
    } \
    MFC_STRING_METHOD(MfcString *, InitOtherCountManager##suffix, \
                      (MfcString *out, const Other *p, int count, MfcStringManager *m)) { \
        return string_init_other_count(out, p, count, m, width); \
    } \
    MFC_STRING_METHOD(MfcString *, InitVariant##suffix, (MfcString *out, const VARIANT *variant)) { \
        return string_init_variant(out, variant, AfxGetStringManager(), width); \
    } \
    MFC_STRING_METHOD(MfcString *, InitVariantManager##suffix, (MfcString *out, const VARIANT *variant, MfcStringManager *m)) { \
        return string_init_variant(out, variant, m, width); \
    } \
    MFC_STRING_METHOD(MfcString *, AssignVariant##suffix, (MfcString *s, const VARIANT *variant)) { \
        string_variant_apply(s, variant, width, FALSE); return s; \
    } \
    MFC_STRING_METHOD(MfcString *, AppendVariant##suffix, (MfcString *s, const VARIANT *variant)) { \
        string_variant_apply(s, variant, width, TRUE); return s; \
    } \
    MFC_STRING_METHOD(MfcString *, AssignOther##suffix, (MfcString *s, const Other *p)) { \
        string_assign_other(s, p, width); return s; \
    } \
    MFC_STRING_METHOD(MfcString *, AssignOtherUnit##suffix, (MfcString *s, Other ch)) { \
        const Other pair[2] = {ch, 0}; string_assign_other(s, pair, width); return s; \
    } \
    MFC_STRING_METHOD(MfcString *, AssignUnit##suffix, (MfcString *s, Char ch)) { \
        const Char pair[2] = {ch, 0}; string_set(s, pair, ch ? 1 : 0, width); return s; \
    } \
    MFC_STRING_METHOD(MfcString *, AppendOther##suffix, (MfcString *s, const Other *p)) { \
        string_append_other(s, p, width); return s; \
    } \
    MFC_STRING_METHOD(int, Compare##suffix, (const MfcString *s, const Char *text)) { \
        if (!text) string_atl_throw(E_FAIL); \
        return string_compare_text(s, text, width, 0); \
    } \
    MFC_STRING_METHOD(int, CompareNoCase##suffix, (const MfcString *s, const Char *text)) { \
        if (!text) string_atl_throw(E_FAIL); \
        return string_compare_text(s, text, width, 1); \
    } \
    MFC_STRING_METHOD(int, Collate##suffix, (const MfcString *s, const Char *text)) { \
        return string_compare_text(s, text, width, 2); \
    } \
    MFC_STRING_METHOD(int, CollateNoCase##suffix, (const MfcString *s, const Char *text)) { \
        return string_compare_text(s, text, width, 3); \
    } \
    MFC_STRING_METHOD(MfcString *, MakeLower##suffix, (MfcString *s)) { return string_change_case(s, case_lower, width); } \
    MFC_STRING_METHOD(MfcString *, MakeUpper##suffix, (MfcString *s)) { return string_change_case(s, case_upper, width); } \
    MFC_STRING_METHOD(MfcString *, MakeReverse##suffix, (MfcString *s)) { return string_change_case(s, case_reverse, width); } \
    MFC_STRING_METHOD(int, ReplaceUnit##suffix, (MfcString *s, Char old_unit, Char new_unit)) { \
        return string_replace_unit(s, string_unit(&old_unit, 0, width), string_unit(&new_unit, 0, width), width); \
    } \
    MFC_STRING_METHOD(int, ReplaceText##suffix, (MfcString *s, const Char *old_text, const Char *new_text)) { \
        return string_replace_text(s, old_text, new_text, width); \
    } \
    MFC_STRING_METHOD(int, InsertUnit##suffix, (MfcString *s, int index, Char ch)) { \
        return string_insert(s, index, &ch, 1, width); \
    } \
    MFC_STRING_METHOD(int, InsertText##suffix, (MfcString *s, int index, const Char *text)) { \
        return string_insert(s, index, text, text ? string_length(text, width) : 0, width); \
    } \
    MFC_STRING_METHOD(MfcString *, Tokenize##suffix, (const MfcString *s, MfcString *out, const Char *tokens, int *start)) { \
        return string_tokenize(s, out, tokens, start, width); \
    } \
    MFC_STRING_METHOD(BOOL, LoadString##suffix, (MfcString *s, UINT id)) { return string_load_id(s, id, width); } \
    MFC_STRING_METHOD(BOOL, LoadStringInstance##suffix, (MfcString *s, HINSTANCE module, UINT id)) { \
        return string_load_instance(s, module, id, NULL, width); \
    } \
    MFC_STRING_METHOD(BOOL, LoadStringLanguage##suffix, (MfcString *s, HINSTANCE module, UINT id, WORD language)) { \
        return string_load_instance(s, module, id, &language, width); \
    } \
    MFC_STRING_METHOD(BOOL, CheckImplicitLoad##suffix, (MfcString *s, const void *p)) { \
        return string_implicit_load(s, p, width); \
    } \
    MFC_STRING_METHOD(BOOL, GetEnvironmentVariable##suffix, (MfcString *s, const Char *name)) { \
        return string_environment(s, name, width); \
    } \
    MFC_STRING_METHOD(BSTR, AllocSysString##suffix, (const MfcString *s)) { return string_alloc_bstr(s, width); } \
    MFC_STRING_METHOD(BSTR, SetSysString##suffix, (const MfcString *s, BSTR *target)) { \
        return string_set_bstr(s, target, width); \
    } \
    MFC_STRING_METHOD(void, Fork##suffix, (MfcString *s, int length)) { string_fork(s, length, width); } \
    MFC_STRING_METHOD(void, PrepareWrite2##suffix, (MfcString *s, int length)) { string_prepare_write(s, length, width); } \
    MFC_STRING_METHOD(void, Reallocate##suffix, (MfcString *s, int length)) { string_reallocate(s, length, width); } \
    MfcStringData *__cdecl MfcStringCloneData##suffix(MfcStringData *data) { return string_clone_data(data, width); } \
    void __cdecl MfcStringCopyChars##suffix(Char *target, const Char *source, int count) { \
        if (count > 0) string_move(target, source, (size_t)count * width); \
    }

MFC_STRING_METHOD_EXPORTS(W, WCHAR, char, string_wide)
MFC_STRING_METHOD_EXPORTS(A, char, WCHAR, string_ansi)
#undef MFC_STRING_METHOD_EXPORTS

// W 的 CStringT(char, int)：XCHAR(ch) 符號延伸後重複，不經碼頁轉換。
MFC_STRING_METHOD(MfcString *, InitRepeatOtherW, (MfcString *out, char ch, int count)) {
    return string_init_repeated(out, (WCHAR)(signed char)ch, count, string_wide);
}

// A 的 CStringT(wchar_t, int)：先將字元轉為 MBCS 序列，再重複 count 次。
MFC_STRING_METHOD(MfcString *, InitRepeatOtherA, (MfcString *out, WCHAR ch, int count)) {
    MfcStringInit(out);
    if (count <= 0)
        return out;
    const WCHAR pair[2] = {ch, 0};
    char bytes[16] = {0};
    int units = 1;
    if (ch) {
        units = WideCharToMultiByte(CP_THREAD_ACP, 0, pair, -1, NULL, 0, NULL, NULL) - 1;
        if (units <= 0)
            return out;
        if (units > (int)sizeof bytes)
            units = (int)sizeof bytes;
        WideCharToMultiByte(CP_THREAD_ACP, 0, pair, 1, bytes, units, NULL, NULL);
    }
    if (count > INT_MAX / units)
        string_atl_throw(E_INVALIDARG);
    const int total = count * units;
    char *buffer = string_prepare(out, total, string_ansi);
    for (int at = 0; at < total; ++at)
        buffer[at] = bytes[at % units];
    string_set_length(out, total, string_ansi);
    return out;
}

// CSimpleStringT<wchar_t>::operator+=(char／unsigned char)：XCHAR(ch) 後 AppendChar。
MFC_STRING_METHOD(MfcString *, AppendSignedUnitW, (MfcString *s, char ch)) {
    string_append_char(s, (WCHAR)(signed char)ch, string_wide);
    return s;
}
MFC_STRING_METHOD(MfcString *, AppendUnsignedUnitW, (MfcString *s, unsigned char ch)) {
    string_append_char(s, ch, string_wide);
    return s;
}

// const unsigned char* 版本不做 CheckImplicitLoad。
MFC_STRING_METHOD(MfcString *, InitBytesW, (MfcString *out, const unsigned char *p)) {
    return string_init_other(out, p, AfxGetStringManager(), FALSE, string_wide);
}
MFC_STRING_METHOD(MfcString *, InitBytesManagerW, (MfcString *out, const unsigned char *p, MfcStringManager *m)) {
    return string_init_other(out, p, m, FALSE, string_wide);
}
MFC_STRING_METHOD(MfcString *, InitBytesA, (MfcString *out, const unsigned char *p)) {
    return string_init_chars(out, p, string_length(p, string_ansi), AfxGetStringManager(), string_ansi);
}
MFC_STRING_METHOD(MfcString *, InitBytesManagerA, (MfcString *out, const unsigned char *p, MfcStringManager *m)) {
    return string_init_chars(out, p, string_length(p, string_ansi), m, string_ansi);
}

MFC_STRING_METHOD(void, AnsiToOemA, (MfcString *s)) { string_oem(s, TRUE); }
MFC_STRING_METHOD(void, OemToAnsiA, (MfcString *s)) { string_oem(s, FALSE); }
MFC_STRING_METHOD(void, Attach, (MfcString *s, MfcStringData *data)) { string_attach(s, data); }
#undef MFC_STRING_METHOD

void __cdecl MfcStringConstruct(MfcString *string) { MfcStringInit(string); }
void __cdecl MfcStringThrowMemoryException(void) { AfxThrowMemoryException(); }
