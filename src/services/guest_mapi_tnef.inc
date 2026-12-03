#include <tnef.h>

/* S_FALSE 只代表欄位開始前的 EOF。截斷的欄位不能當作未提供字碼頁。 */
static HRESULT tnef_read(IStream *stream, void *data, ULONG length)
{
    ULONG offset = 0;
    while (offset < length) {
        ULONG got = 0;
        HRESULT hr = stream->lpVtbl->Read(stream, (BYTE *)data + offset, length - offset, &got);
        if (FAILED(hr)) return hr;
        if (got > length - offset) return STG_E_READFAULT;
        offset += got;
        if (offset == length) break;
        if (!got || hr == S_FALSE) return offset ? STG_E_READFAULT : S_FALSE;
    }
    return S_OK;
}

static HRESULT tnef_codepages(IStream *stream, ULONG pages[2])
{
    BYTE header[6];
    if (tnef_read(stream, header, sizeof(header)) != S_OK) return MAPI_E_CORRUPT_DATA;
    ULONG signature;
    __builtin_memcpy(&signature, header, sizeof(signature));
    if (signature != TNEF_SIGNATURE) return MAPI_E_CORRUPT_DATA;
    for (;;) {
        BYTE level;
        HRESULT hr = tnef_read(stream, &level, 1);
        if (hr == S_FALSE) { pages[0] = 437; pages[1] = 0; return S_OK; }
        if (FAILED(hr)) return MAPI_E_NOT_ENOUGH_DISK;
        if (level != LVL_MESSAGE && level != LVL_ATTACHMENT) return MAPI_E_CORRUPT_DATA;
        ULONG tag, size;
        if (tnef_read(stream, &tag, sizeof(tag)) != S_OK) return MAPI_E_NOT_ENOUGH_DISK;
        BOOL wanted = level == LVL_MESSAGE && tag == attOemCodepage;
        HRESULT read_error = wanted ? MAPI_E_CORRUPT_DATA : MAPI_E_NOT_ENOUGH_DISK;
        if (tnef_read(stream, &size, sizeof(size)) != S_OK) return read_error;
        if (wanted && size != 2 * sizeof(ULONG)) return MAPI_E_CORRUPT_DATA;
        WORD sum = 0, expected;
        while (size) {
            BYTE data[512];
            ULONG count = size < sizeof(data) ? size : sizeof(data);
            if (tnef_read(stream, data, count) != S_OK) return read_error;
            for (ULONG i=0; i<count; ++i) sum += data[i];
            if (wanted) __builtin_memcpy(pages, data, 2 * sizeof(ULONG));
            size -= count;
        }
        if (tnef_read(stream, &expected, sizeof(expected)) != S_OK) return read_error;
        if (expected != sum) return MAPI_E_CORRUPT_DATA;
        if (wanted) return S_OK;
    }
}

HRESULT WINAPI GetTnefStreamCodepage(IStream *stream, ULONG *codepage, ULONG *subcodepage)
{
    if (!stream || !codepage || !subcodepage) return MAPI_E_INVALID_PARAMETER;
    LARGE_INTEGER zero = {.QuadPart = 0};
    ULARGE_INTEGER at;
    BOOL seekable = SUCCEEDED(stream->lpVtbl->Seek(stream, zero, STREAM_SEEK_CUR, &at));
    ULONG pages[2];
    HRESULT hr = S_OK;
    if (seekable && at.QuadPart) hr = stream->lpVtbl->Seek(stream, zero, STREAM_SEEK_SET, NULL);
    if (SUCCEEDED(hr)) hr = tnef_codepages(stream, pages);
    if (seekable) {
        LARGE_INTEGER previous = {.QuadPart = (LONGLONG)at.QuadPart};
        HRESULT restore = stream->lpVtbl->Seek(stream, previous, STREAM_SEEK_SET, NULL);
        if (SUCCEEDED(hr) && FAILED(restore)) hr = restore;
    }
    if (SUCCEEDED(hr)) { *codepage = pages[0]; *subcodepage = pages[1]; }
    return hr;
}
