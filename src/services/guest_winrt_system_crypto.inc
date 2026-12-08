/* Windows.Security.Cryptography：HashAlgorithmProvider／HashAlgorithmNames／CryptographicHash 與 CryptographicBuffer。
   雜湊與亂數沿用 CNG（BCrypt*），輸入接受任何支援 IBufferByteAccess 的 IBuffer，輸出為本 DLL 的 Buffer 物件。
   由 guest_winrt_system.c 引入，共用其物件模型。 */

static const GUID iid_buffer = {0x905a0fe0, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
static const GUID iid_byte_access = {0x905a0fef, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
static const GUID iid_hash_statics = {0x9fac9741, 0x5cc4, 0x4336, {0xae, 0x38, 0x62, 0x12, 0xb7, 0x5a, 0x91, 0x5a}};
static const GUID iid_hash_provider = {0xbe9b3080, 0xb2c3, 0x422b, {0xbc, 0xe1, 0xec, 0x90, 0xef, 0xb5, 0xd7, 0xb5}};
static const GUID iid_hash_computation = {0x5904d1b6, 0xad31, 0x4603, {0xa3, 0xa4, 0xb1, 0xbd, 0xa9, 0x8e, 0x25, 0x62}};
static const GUID iid_hash_names = {0x6b5e0516, 0xde96, 0x4f0a, {0x8d, 0x57, 0xdc, 0xc9, 0xda, 0xe3, 0x6c, 0x76}};
static const GUID iid_crypt_buffer = {0x320b7e22, 0x3cb0, 0x4cdf, {0x86, 0x63, 0x1d, 0x28, 0x91, 0x00, 0x65, 0xeb}};
#define UNKNOWN_SLOTS(p) p##_query, p##_add, p##_release
#define INVALID_DATA HRESULT_FROM_WIN32(ERROR_INVALID_DATA)

/* ---- Buffer：IBuffer＋IBufferByteAccess，位元組緊接在物件之後 ---- */
typedef struct {
    Object base;
    UINT32 capacity, length;
    BYTE *bytes;
} Buffer;
INSPECT_METHODS(IBuffer, buf)
static HRESULT STDMETHODCALLTYPE buf_capacity(IBuffer *s, UINT32 *out) {
    CHECK_OUT(out);
    *out = ((Buffer *)owner(s))->capacity;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE buf_length(IBuffer *s, UINT32 *out) {
    CHECK_OUT(out);
    *out = ((Buffer *)owner(s))->length;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE buf_set_length(IBuffer *s, UINT32 value) {
    Buffer *b = (Buffer *)owner(s);
    if (value > b->capacity)
        return E_INVALIDARG;
    b->length = value;
    return S_OK;
}
UNKNOWN_METHODS(IBufferByteAccess, bacc)
static HRESULT STDMETHODCALLTYPE bacc_bytes(IBufferByteAccess *s, BYTE **out) {
    CHECK_OUT(out);
    *out = ((Buffer *)owner(s))->bytes;
    return S_OK;
}
static const IBufferVtbl buf_vt = {INSPECT_SLOTS(buf), buf_capacity, buf_length, buf_set_length};
static const IBufferByteAccessVtbl bacc_vt = {UNKNOWN_SLOTS(bacc), bacc_bytes};
static const Binding buffer_bindings[] = {{&iid_buffer, &buf_vt}, {&iid_byte_access, &bacc_vt}};
static Buffer *new_buffer(UINT32 size) {
    Buffer *b = make_object(sizeof(Buffer) + size + 1, buffer_bindings, 2, L"Windows.Storage.Streams.Buffer", NULL);
    if (!b)
        return NULL;
    b->capacity = b->length = size;
    b->bytes = (BYTE *)(b + 1);
    return b;
}
static HRESULT make_buffer(const void *data, UINT32 size, IBuffer **out) {
    *out = NULL;
    Buffer *b = new_buffer(size);
    if (!b)
        return E_OUTOFMEMORY;
    if (data)
        copy_bytes(b->bytes, data, size);
    return publish(&b->base, &iid_buffer, (void **)out);
}
/* 讀取任一 IBuffer 的有效位元組；指標在呼叫端持有 buffer 期間有效。 */
static HRESULT read_buffer(IBuffer *buffer, BYTE **data, UINT32 *size) {
    *data = NULL;
    *size = 0;
    if (!buffer)
        return E_INVALIDARG;
    HRESULT hr = buffer->lpVtbl->get_Length(buffer, size);
    if (FAILED(hr))
        return hr;
    IBufferByteAccess *access = NULL;
    hr = buffer->lpVtbl->QueryInterface(buffer, &iid_byte_access, (void **)&access);
    if (FAILED(hr))
        return hr;
    hr = access->lpVtbl->Buffer(access, data);
    access->lpVtbl->Release(access);
    if (SUCCEEDED(hr) && *size && !*data)
        hr = E_POINTER;
    return hr;
}
static HRESULT nt_result(NTSTATUS status) { return status >= 0 ? S_OK : HRESULT_FROM_NT(status); }

/* ---- 雜湊演算法 ---- */
typedef struct {
    const WCHAR *name;
    UINT32 length;
} HashAlgorithm;
static const HashAlgorithm hash_algorithms[] = {
    {L"MD5", 16}, {L"SHA1", 20}, {L"SHA256", 32}, {L"SHA384", 48}, {L"SHA512", 64},
};
static BOOL equal_ascii_nocase(const WCHAR *a, UINT32 length, const WCHAR *b) {
    UINT32 i = 0;
    for (; i < length && b[i]; ++i) {
        WCHAR x = a[i], y = b[i];
        if (x >= L'a' && x <= L'z')
            x -= 32;
        if (y >= L'a' && y <= L'z')
            y -= 32;
        if (x != y)
            return FALSE;
    }
    return i == length && !b[i];
}
typedef struct {
    Object base;
    const HashAlgorithm *algorithm;
    BCRYPT_ALG_HANDLE handle;
} HashProvider;
static void destroy_hash_provider(Object *o) {
    HashProvider *p = (HashProvider *)o;
    if (p->handle)
        BCryptCloseAlgorithmProvider(p->handle, 0);
}
typedef struct {
    Object base;
    HashProvider *provider;
    BCRYPT_HASH_HANDLE hash;
    SRWLOCK lock;
} HashComputation;
static void destroy_hash_computation(Object *o) {
    HashComputation *h = (HashComputation *)o;
    if (h->hash)
        BCryptDestroyHash(h->hash);
    drop(&h->provider->base);
}
INSPECT_METHODS(IHashComputation, hcomp)
static HRESULT STDMETHODCALLTYPE hcomp_append(IHashComputation *s, IBuffer *data) {
    HashComputation *h = (HashComputation *)owner(s);
    BYTE *bytes;
    UINT32 size;
    HRESULT hr = read_buffer(data, &bytes, &size);
    if (FAILED(hr))
        return hr;
    AcquireSRWLockExclusive(&h->lock);
    hr = h->hash ? nt_result(BCryptHashData(h->hash, bytes, size, 0)) : E_ILLEGAL_METHOD_CALL;
    ReleaseSRWLockExclusive(&h->lock);
    return hr;
}
/* 取值後回到初始狀態：結束目前雜湊並以同一演算法重新建立，等同 CryptographicHash 的重設語義。 */
static HRESULT STDMETHODCALLTYPE hcomp_value(IHashComputation *s, IBuffer **out) {
    HashComputation *h = (HashComputation *)owner(s);
    CHECK_OUT(out);
    *out = NULL;
    BYTE digest[64];
    UINT32 length = h->provider->algorithm->length;
    AcquireSRWLockExclusive(&h->lock);
    HRESULT hr = h->hash ? nt_result(BCryptFinishHash(h->hash, digest, length, 0)) : E_ILLEGAL_METHOD_CALL;
    if (h->hash) {
        BCryptDestroyHash(h->hash);
        h->hash = NULL;
        HRESULT reset = nt_result(BCryptCreateHash(h->provider->handle, &h->hash, NULL, 0, NULL, 0, 0));
        if (FAILED(reset))
            h->hash = NULL;
        if (SUCCEEDED(hr))
            hr = reset;
    }
    ReleaseSRWLockExclusive(&h->lock);
    return SUCCEEDED(hr) ? make_buffer(digest, length, out) : hr;
}
static const IHashComputationVtbl hcomp_vt = {INSPECT_SLOTS(hcomp), hcomp_append, hcomp_value};
static const Binding hash_computation_bindings[] = {{&iid_hash_computation, &hcomp_vt}};

INSPECT_METHODS(IHashAlgorithmProvider, hprov)
static HRESULT STDMETHODCALLTYPE hprov_algorithm(IHashAlgorithmProvider *s, HSTRING *out) {
    return make_string(((HashProvider *)owner(s))->algorithm->name, out);
}
static HRESULT STDMETHODCALLTYPE hprov_length(IHashAlgorithmProvider *s, UINT32 *out) {
    CHECK_OUT(out);
    *out = ((HashProvider *)owner(s))->algorithm->length;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE hprov_hash(IHashAlgorithmProvider *s, IBuffer *data, IBuffer **out) {
    HashProvider *p = (HashProvider *)owner(s);
    CHECK_OUT(out);
    *out = NULL;
    BYTE *bytes, digest[64];
    UINT32 size;
    HRESULT hr = read_buffer(data, &bytes, &size);
    if (SUCCEEDED(hr))
        hr = nt_result(BCryptHash(p->handle, NULL, 0, bytes, size, digest, p->algorithm->length));
    return SUCCEEDED(hr) ? make_buffer(digest, p->algorithm->length, out) : hr;
}
static HRESULT STDMETHODCALLTYPE hprov_create(IHashAlgorithmProvider *s, IHashComputation **out) {
    HashProvider *p = (HashProvider *)owner(s);
    CHECK_OUT(out);
    *out = NULL;
    HashComputation *h = make_object(sizeof(HashComputation), hash_computation_bindings, 1,
                                     L"Windows.Security.Cryptography.Core.CryptographicHash", destroy_hash_computation);
    if (!h)
        return E_OUTOFMEMORY;
    retain(&p->base);
    h->provider = p;
    InitializeSRWLock(&h->lock);
    HRESULT hr = nt_result(BCryptCreateHash(p->handle, &h->hash, NULL, 0, NULL, 0, 0));
    if (FAILED(hr)) {
        h->hash = NULL;
        drop(&h->base);
        return hr;
    }
    return publish(&h->base, &iid_hash_computation, (void **)out);
}
static const IHashAlgorithmProviderVtbl hprov_vt = {INSPECT_SLOTS(hprov), hprov_algorithm, hprov_length, hprov_hash, hprov_create};
static const Binding hash_provider_bindings[] = {{&iid_hash_provider, &hprov_vt}};

INSPECT_METHODS(IHashAlgorithmProviderStatics, hstat)
static HRESULT STDMETHODCALLTYPE hstat_open(IHashAlgorithmProviderStatics *s, HSTRING name, IHashAlgorithmProvider **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    UINT32 length = 0;
    const WCHAR *text = WindowsGetStringRawBuffer(name, &length);
    const HashAlgorithm *algorithm = NULL;
    for (unsigned i = 0; i < ARRAYSIZE(hash_algorithms) && !algorithm; ++i)
        if (equal_ascii_nocase(text, length, hash_algorithms[i].name))
            algorithm = &hash_algorithms[i];
    if (!algorithm)
        return E_INVALIDARG;
    HashProvider *p = make_object(sizeof(HashProvider), hash_provider_bindings, 1,
                                  L"Windows.Security.Cryptography.Core.HashAlgorithmProvider", destroy_hash_provider);
    if (!p)
        return E_OUTOFMEMORY;
    p->algorithm = algorithm;
    HRESULT hr = nt_result(BCryptOpenAlgorithmProvider(&p->handle, algorithm->name, NULL, 0));
    if (FAILED(hr)) {
        p->handle = NULL;
        drop(&p->base);
        return hr;
    }
    return publish(&p->base, &iid_hash_provider, (void **)out);
}
static const IHashAlgorithmProviderStaticsVtbl hstat_vt = {INSPECT_SLOTS(hstat), hstat_open};
static const Binding hash_factory_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_hash_statics, &hstat_vt}};

INSPECT_METHODS(IHashAlgorithmNamesStatics, hnames)
static HRESULT STDMETHODCALLTYPE hnames_md5(IHashAlgorithmNamesStatics *s, HSTRING *out) { (void)s; return make_string(L"MD5", out); }
static HRESULT STDMETHODCALLTYPE hnames_sha1(IHashAlgorithmNamesStatics *s, HSTRING *out) { (void)s; return make_string(L"SHA1", out); }
static HRESULT STDMETHODCALLTYPE hnames_sha256(IHashAlgorithmNamesStatics *s, HSTRING *out) { (void)s; return make_string(L"SHA256", out); }
static HRESULT STDMETHODCALLTYPE hnames_sha384(IHashAlgorithmNamesStatics *s, HSTRING *out) { (void)s; return make_string(L"SHA384", out); }
static HRESULT STDMETHODCALLTYPE hnames_sha512(IHashAlgorithmNamesStatics *s, HSTRING *out) { (void)s; return make_string(L"SHA512", out); }
static const IHashAlgorithmNamesStaticsVtbl hnames_vt = {INSPECT_SLOTS(hnames), hnames_md5, hnames_sha1, hnames_sha256, hnames_sha384, hnames_sha512};
static const Binding hash_names_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_hash_names, &hnames_vt}};

/* ---- CryptographicBuffer ---- */
static HRESULT owned_string(const WCHAR *text, UINT32 length, HSTRING *out) {
    *out = NULL;
    return length ? WindowsCreateString(text, length, out) : S_OK;
}
INSPECT_METHODS(ICryptographicBufferStatics, cbuf)
static HRESULT STDMETHODCALLTYPE cbuf_compare(ICryptographicBufferStatics *s, IBuffer *a, IBuffer *b, boolean *equal) {
    (void)s;
    CHECK_OUT(equal);
    *equal = FALSE;
    BYTE *x = NULL, *y = NULL;
    UINT32 nx = 0, ny = 0;
    HRESULT hr = a ? read_buffer(a, &x, &nx) : S_OK;
    if (SUCCEEDED(hr) && b)
        hr = read_buffer(b, &y, &ny);
    if (FAILED(hr))
        return hr;
    *equal = nx == ny && (!nx || !__builtin_memcmp(x, y, nx));
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE cbuf_random(ICryptographicBufferStatics *s, UINT32 length, IBuffer **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    Buffer *b = new_buffer(length);
    if (!b)
        return E_OUTOFMEMORY;
    HRESULT hr = length ? nt_result(BCryptGenRandom(NULL, b->bytes, length, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) : S_OK;
    if (FAILED(hr)) {
        drop(&b->base);
        return hr;
    }
    return publish(&b->base, &iid_buffer, (void **)out);
}
static HRESULT STDMETHODCALLTYPE cbuf_number(ICryptographicBufferStatics *s, UINT32 *out) {
    (void)s;
    CHECK_OUT(out);
    *out = 0;
    return nt_result(BCryptGenRandom(NULL, (BYTE *)out, sizeof(*out), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}
static HRESULT STDMETHODCALLTYPE cbuf_from_array(ICryptographicBufferStatics *s, UINT32 size, BYTE *value, IBuffer **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    if (size && !value)
        return E_POINTER;
    return make_buffer(value, size, out);
}
static HRESULT STDMETHODCALLTYPE cbuf_to_array(ICryptographicBufferStatics *s, IBuffer *buffer, UINT32 *size, BYTE **value) {
    (void)s;
    if (!size || !value)
        return E_POINTER;
    *size = 0;
    *value = NULL;
    BYTE *bytes;
    UINT32 length;
    HRESULT hr = read_buffer(buffer, &bytes, &length);
    if (FAILED(hr) || !length)
        return hr;
    *value = CoTaskMemAlloc(length);
    if (!*value)
        return E_OUTOFMEMORY;
    copy_bytes(*value, bytes, length);
    *size = length;
    return S_OK;
}
static BOOL text_space(WCHAR c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; }
static int hex_digit(WCHAR c) {
    if (c >= L'0' && c <= L'9')
        return c - L'0';
    if (c >= L'a' && c <= L'f')
        return c - L'a' + 10;
    if (c >= L'A' && c <= L'F')
        return c - L'A' + 10;
    return -1;
}
static HRESULT STDMETHODCALLTYPE cbuf_from_hex(ICryptographicBufferStatics *s, HSTRING value, IBuffer **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    UINT32 length = 0;
    const WCHAR *text = WindowsGetStringRawBuffer(value, &length);
    Buffer *b = new_buffer(length / 2);
    if (!b)
        return E_OUTOFMEMORY;
    UINT32 n = 0, half = 0;
    int high = 0;
    for (UINT32 i = 0; i < length; ++i) {
        if (text_space(text[i]))
            continue;
        int d = hex_digit(text[i]);
        if (d < 0) {
            drop(&b->base);
            return INVALID_DATA;
        }
        if (half++ & 1)
            b->bytes[n++] = (BYTE)(high << 4 | d);
        else
            high = d;
    }
    if (half & 1) {
        drop(&b->base);
        return INVALID_DATA;
    }
    b->length = n;
    return publish(&b->base, &iid_buffer, (void **)out);
}
static HRESULT STDMETHODCALLTYPE cbuf_to_hex(ICryptographicBufferStatics *s, IBuffer *buffer, HSTRING *out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    BYTE *bytes;
    UINT32 size;
    HRESULT hr = read_buffer(buffer, &bytes, &size);
    if (FAILED(hr) || !size)
        return hr;
    if (size > 0x7fffffffu / 2)
        return E_OUTOFMEMORY;
    WCHAR *text = alloc_zero((SIZE_T)size * 2 * sizeof(WCHAR));
    if (!text)
        return E_OUTOFMEMORY;
    static const WCHAR digits[] = L"0123456789abcdef";
    for (UINT32 i = 0; i < size; ++i) {
        text[i * 2] = digits[bytes[i] >> 4];
        text[i * 2 + 1] = digits[bytes[i] & 15];
    }
    hr = owned_string(text, size * 2, out);
    dispose_memory(text);
    return hr;
}
static const char base64_digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static int base64_value(WCHAR c) {
    if (c >= L'A' && c <= L'Z')
        return c - L'A';
    if (c >= L'a' && c <= L'z')
        return c - L'a' + 26;
    if (c >= L'0' && c <= L'9')
        return c - L'0' + 52;
    return c == L'+' ? 62 : c == L'/' ? 63 : -1;
}
static HRESULT STDMETHODCALLTYPE cbuf_from_base64(ICryptographicBufferStatics *s, HSTRING value, IBuffer **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    UINT32 length = 0;
    const WCHAR *text = WindowsGetStringRawBuffer(value, &length);
    Buffer *b = new_buffer(length / 4 * 3 + 3);
    if (!b)
        return E_OUTOFMEMORY;
    UINT32 n = 0, digits = 0, padding = 0, bits = 0;
    BOOL bad = FALSE;
    for (UINT32 i = 0; i < length && !bad; ++i) {
        if (text_space(text[i]))
            continue;
        if (text[i] == L'=') {
            ++padding;
            continue;
        }
        int v = base64_value(text[i]);
        if (v < 0 || padding) {
            bad = TRUE;
            break;
        }
        bits = bits << 6 | (UINT32)v;
        if ((++digits & 3) == 0) {
            b->bytes[n++] = (BYTE)(bits >> 16);
            b->bytes[n++] = (BYTE)(bits >> 8);
            b->bytes[n++] = (BYTE)bits;
            bits = 0;
        }
    }
    UINT32 tail = digits & 3;
    /* 有填充時須補滿四字元一組；最後一組只允許 2 或 3 個有效字元。 */
    if (bad || tail == 1 || padding > 2 || (padding && tail + padding != 4)) {
        drop(&b->base);
        return INVALID_DATA;
    }
    if (tail == 2)
        b->bytes[n++] = (BYTE)(bits >> 4);
    else if (tail == 3) {
        b->bytes[n++] = (BYTE)(bits >> 10);
        b->bytes[n++] = (BYTE)(bits >> 2);
    }
    b->length = n;
    return publish(&b->base, &iid_buffer, (void **)out);
}
static HRESULT STDMETHODCALLTYPE cbuf_to_base64(ICryptographicBufferStatics *s, IBuffer *buffer, HSTRING *out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    BYTE *bytes;
    UINT32 size;
    HRESULT hr = read_buffer(buffer, &bytes, &size);
    if (FAILED(hr) || !size)
        return hr;
    if (size > 0x5ffffffau)
        return E_OUTOFMEMORY;
    UINT32 length = (size + 2) / 3 * 4;
    WCHAR *text = alloc_zero((SIZE_T)length * sizeof(WCHAR));
    if (!text)
        return E_OUTOFMEMORY;
    UINT32 n = 0;
    for (UINT32 i = 0; i < size; i += 3) {
        UINT32 left = size - i;
        UINT32 v = (UINT32)bytes[i] << 16 | (left > 1 ? (UINT32)bytes[i + 1] << 8 : 0) | (left > 2 ? bytes[i + 2] : 0);
        text[n++] = (WCHAR)base64_digits[v >> 18 & 63];
        text[n++] = (WCHAR)base64_digits[v >> 12 & 63];
        text[n++] = left > 1 ? (WCHAR)base64_digits[v >> 6 & 63] : L'=';
        text[n++] = left > 2 ? (WCHAR)base64_digits[v & 63] : L'=';
    }
    hr = owned_string(text, length, out);
    dispose_memory(text);
    return hr;
}
static HRESULT STDMETHODCALLTYPE cbuf_from_string(ICryptographicBufferStatics *s, HSTRING value, BinaryStringEncoding encoding, IBuffer **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    UINT32 length = 0;
    const WCHAR *text = WindowsGetStringRawBuffer(value, &length);
    if (encoding == BinaryStringEncoding_Utf8) {
        int size = length ? WideCharToMultiByte(CP_UTF8, 0, text, (int)length, NULL, 0, NULL, NULL) : 0;
        if (length && size <= 0)
            return HRESULT_FROM_WIN32(GetLastError());
        Buffer *b = new_buffer((UINT32)size);
        if (!b)
            return E_OUTOFMEMORY;
        if (size && WideCharToMultiByte(CP_UTF8, 0, text, (int)length, (char *)b->bytes, size, NULL, NULL) != size) {
            HRESULT hr = HRESULT_FROM_WIN32(GetLastError());
            drop(&b->base);
            return hr;
        }
        return publish(&b->base, &iid_buffer, (void **)out);
    }
    if (encoding != BinaryStringEncoding_Utf16LE && encoding != BinaryStringEncoding_Utf16BE)
        return E_INVALIDARG;
    if (length > 0x7fffffffu / 2)
        return E_OUTOFMEMORY;
    Buffer *b = new_buffer(length * 2);
    if (!b)
        return E_OUTOFMEMORY;
    for (UINT32 i = 0; i < length; ++i) {
        BYTE low = (BYTE)text[i], high = (BYTE)(text[i] >> 8);
        b->bytes[i * 2] = encoding == BinaryStringEncoding_Utf16LE ? low : high;
        b->bytes[i * 2 + 1] = encoding == BinaryStringEncoding_Utf16LE ? high : low;
    }
    return publish(&b->base, &iid_buffer, (void **)out);
}
static HRESULT STDMETHODCALLTYPE cbuf_to_string(ICryptographicBufferStatics *s, BinaryStringEncoding encoding, IBuffer *buffer, HSTRING *out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    if (encoding != BinaryStringEncoding_Utf8 && encoding != BinaryStringEncoding_Utf16LE && encoding != BinaryStringEncoding_Utf16BE)
        return E_INVALIDARG;
    BYTE *bytes;
    UINT32 size;
    HRESULT hr = read_buffer(buffer, &bytes, &size);
    if (FAILED(hr) || !size)
        return hr;
    if (encoding != BinaryStringEncoding_Utf8 && (size & 1))
        return E_INVALIDARG;
    UINT32 length = encoding == BinaryStringEncoding_Utf8 ? 0 : size / 2;
    if (encoding == BinaryStringEncoding_Utf8) {
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes, (int)size, NULL, 0);
        if (n <= 0)
            return HRESULT_FROM_WIN32(GetLastError());
        length = (UINT32)n;
    }
    WCHAR *text = alloc_zero((SIZE_T)length * sizeof(WCHAR));
    if (!text)
        return E_OUTOFMEMORY;
    if (encoding == BinaryStringEncoding_Utf8) {
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes, (int)size, text, (int)length) != (int)length)
            hr = HRESULT_FROM_WIN32(GetLastError());
    } else
        for (UINT32 i = 0; i < length; ++i)
            text[i] = encoding == BinaryStringEncoding_Utf16LE ? (WCHAR)(bytes[i * 2] | bytes[i * 2 + 1] << 8)
                                                                : (WCHAR)(bytes[i * 2] << 8 | bytes[i * 2 + 1]);
    if (SUCCEEDED(hr))
        hr = owned_string(text, length, out);
    dispose_memory(text);
    return hr;
}
static const ICryptographicBufferStaticsVtbl cbuf_vt = {
    INSPECT_SLOTS(cbuf),   cbuf_compare,       cbuf_random,     cbuf_number,      cbuf_from_array,  cbuf_to_array,
    cbuf_from_hex,         cbuf_to_hex,        cbuf_from_base64, cbuf_to_base64,  cbuf_from_string, cbuf_to_string,
};
static const Binding crypt_buffer_bindings[] = {{&iid_activation, &activation_none_vt}, {&iid_crypt_buffer, &cbuf_vt}};
