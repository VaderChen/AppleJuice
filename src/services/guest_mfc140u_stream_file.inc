// COleStreamFile：以 IStream 實作 CFile 介面（x86 MFC 14，sizeof 28）。
// 串流錯誤依 _AfxFillOleFileException 轉成 CFileException：儲存設施的 Win32 錯誤取低 16 位元對應原因，
// STG_E_SHAREREQUIRED 類（0x80030100、0x80030106）為共用違規，其餘為一般錯誤。

typedef struct MfcOleStreamFile {
    MfcFile base;
    IStream *stream;
    MfcString storage_name;
} MfcOleStreamFile;

_Static_assert(sizeof(MfcOleStreamFile) == 28 && offsetof(MfcOleStreamFile, stream) == 20, "x86 COleStreamFile");

void MfcDefault_zero_16(void);

typedef struct MfcOleStreamFileVtable {
    MfcFileVtable base;
    MfcString *(__attribute__((thiscall)) *get_storage_name)(const MfcOleStreamFile *, MfcString *);
} MfcOleStreamFileVtable;

static const MfcOleStreamFileVtable ole_stream_file_vtable_full;
#define ole_stream_file_vtable (ole_stream_file_vtable_full.base)

static void ole_fill_file_exception(MfcFileException *exception, HRESULT result) {
    int cause = file_generic;
    LONG os_error = result;
    if (result < 0 && (result & 0x1fff0000) == 0x30000 && (result & 0xffff) < 0x100) {
        os_error = result & 0xffff;
        cause = MfcFileExceptionOsErrorToException(os_error);
    } else if (result == (HRESULT)0x80030100 || result == (HRESULT)0x80030106) {
        cause = file_sharing_violation;
    }
    exception->cause = cause;
    exception->os_error = os_error;
}

static void ole_throw_file_exception(HRESULT result) {
    if (result >= 0)
        return;
    MfcFileException exception = {.cause = file_none, .os_error = -1};
    ole_fill_file_exception(&exception, result);
    AfxThrowFileException(exception.cause, exception.os_error, NULL);
}

// 由 IStorage／IStream 的 STATSTG 名稱取得完整路徑（超過 MAX_PATH 視為錯誤路徑）。
static void ole_stream_store_name(MfcOleStreamFile *file, WCHAR *name, BOOL throw_long) {
    if (!name)
        return;
    if (throw_long && lstrlenW(name) >= MAX_PATH) {
        CoTaskMemFree(name);
        AfxThrowFileException(file_bad_path, -1, NULL);
    }
    WCHAR full[MAX_PATH];
    if (lstrlenW(name) >= MAX_PATH || !file_full_path(full, name, NULL))
        copy_truncated(full, MAX_PATH, name);
    CoTaskMemFree(name);
    string_assign_pointer(&file->storage_name, full);
}

MfcOleStreamFile *__attribute__((thiscall)) MfcOleStreamFileConstruct(MfcOleStreamFile *file, IStream *stream) {
    MfcFileConstruct(&file->base);
    file->base.vtable = &ole_stream_file_vtable;
    MfcStringInit(&file->storage_name);
    file->stream = stream;
    string_empty(&file->storage_name, string_wide);
    STATSTG stat;
    if (stream && stream->lpVtbl->Stat(stream, &stat, STATFLAG_DEFAULT) == S_OK)
        ole_stream_store_name(file, stat.pwcsName, TRUE);
    return file;
}

static void ole_stream_close_guarded(void *context) {
    MfcFile *file = context;
    file->vtable->close(file);
}

void __attribute__((thiscall)) MfcOleStreamFileDestruct(MfcOleStreamFile *file) {
    file->base.vtable = &ole_stream_file_vtable;
    if (file->stream && file->base.close_on_delete) {
        MfcException *exception = mfc_call_guarded(ole_stream_close_guarded, file, NULL);
        if (exception)
            MfcExceptionDelete(exception);
    }
    MfcStringDestroy(&file->storage_name);
    MfcFileDestruct(&file->base);
}

static void *__attribute__((thiscall)) ole_stream_file_destroy(MfcOleStreamFile *file, UINT flags) {
    return object_delete(file, flags, (MfcObjectDestructor)MfcOleStreamFileDestruct, sizeof(MfcOleStreamFile));
}

void __attribute__((thiscall)) MfcOleStreamFileAttach(MfcOleStreamFile *file, IStream *stream) {
    if (!stream)
        AfxThrowInvalidArgException();
    file->base.close_on_delete = FALSE;
    file->stream = stream;
}

IStream *__attribute__((thiscall)) MfcOleStreamFileDetach(MfcOleStreamFile *file) {
    IStream *stream = file->stream;
    file->stream = NULL;
    return stream;
}

BOOL __attribute__((thiscall)) MfcOleStreamFileOpenStream(MfcOleStreamFile *file, IStorage *storage, const WCHAR *name,
                                                          DWORD flags, MfcException *exception) {
    if (!storage || !name)
        return FALSE;
    const HRESULT result = storage->lpVtbl->OpenStream(storage, name, NULL, flags, 0, &file->stream);
    if (FAILED(result) && exception)
        ole_fill_file_exception((MfcFileException *)exception, result);
    return SUCCEEDED(result);
}

BOOL __attribute__((thiscall)) MfcOleStreamFileCreateStream(MfcOleStreamFile *file, IStorage *storage,
                                                            const WCHAR *name, DWORD flags, MfcException *exception) {
    if (!storage || !name)
        return FALSE;
    STATSTG stat;
    if (storage->lpVtbl->Stat(storage, &stat, STATFLAG_DEFAULT) == S_OK)
        ole_stream_store_name(file, stat.pwcsName, FALSE);
    const HRESULT result = storage->lpVtbl->CreateStream(storage, name, flags, 0, 0, &file->stream);
    if (FAILED(result) && exception)
        ole_fill_file_exception((MfcFileException *)exception, result);
    return SUCCEEDED(result);
}

BOOL __attribute__((thiscall)) MfcOleStreamFileCreateMemoryStream(MfcOleStreamFile *file, MfcException *exception) {
    const HRESULT result = CreateStreamOnHGlobal(NULL, TRUE, &file->stream);
    if (FAILED(result) && exception)
        ole_fill_file_exception((MfcFileException *)exception, result);
    return SUCCEEDED(result);
}

typedef struct OleStreamDuplicate { MfcOleStreamFile *copy; IStream *clone; } OleStreamDuplicate;

static void ole_stream_duplicate_guarded(void *context) {
    OleStreamDuplicate *duplicate = context;
    duplicate->copy = MfcOleStreamFileConstruct(mfc_allocate(sizeof(MfcOleStreamFile)), duplicate->clone);
}

MfcFile *__attribute__((thiscall)) MfcOleStreamFileDuplicate(const MfcOleStreamFile *file) {
    OleStreamDuplicate duplicate = {NULL, NULL};
    const HRESULT result = file->stream->lpVtbl->Clone(file->stream, &duplicate.clone);
    if (FAILED(result))
        ole_throw_file_exception(result);
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(ole_stream_duplicate_guarded, &duplicate, &throw_info);
    if (exception) {
        // 建立失敗時釋放複製出的串流，再以原型別重新擲出。
        duplicate.clone->lpVtbl->Release(duplicate.clone);
        mfc_rethrow(exception, throw_info);
    }
    duplicate.copy->base.close_on_delete = file->base.close_on_delete;
    return &duplicate.copy->base;
}

ULONGLONG __attribute__((thiscall)) MfcOleStreamFileSeek(MfcOleStreamFile *file, LONGLONG offset, UINT from) {
    ULARGE_INTEGER position = {.QuadPart = 0};
    const LARGE_INTEGER move = {.QuadPart = offset};
    const HRESULT result = file->stream->lpVtbl->Seek(file->stream, move, from, &position);
    if (result != S_OK)
        ole_throw_file_exception(result);
    return position.QuadPart;
}

ULONGLONG __attribute__((thiscall)) MfcOleStreamFileGetPosition(const MfcOleStreamFile *file) {
    ULARGE_INTEGER position = {.QuadPart = 0};
    const LARGE_INTEGER zero = {.QuadPart = 0};
    const HRESULT result = file->stream->lpVtbl->Seek(file->stream, zero, STREAM_SEEK_CUR, &position);
    if (result != S_OK)
        ole_throw_file_exception(result);
    return position.QuadPart;
}

void __attribute__((thiscall)) MfcOleStreamFileSetLength(MfcOleStreamFile *file, ULONGLONG length) {
    const ULARGE_INTEGER size = {.QuadPart = length};
    const HRESULT result = file->stream->lpVtbl->SetSize(file->stream, size);
    if (result != S_OK)
        ole_throw_file_exception(result);
}

ULONGLONG __attribute__((thiscall)) MfcOleStreamFileGetLength(const MfcOleStreamFile *file) {
    STATSTG stat = {0};
    const HRESULT result = file->stream->lpVtbl->Stat(file->stream, &stat, STATFLAG_NONAME);
    if (result != S_OK)
        ole_throw_file_exception(result);
    return stat.cbSize.QuadPart;
}

UINT __attribute__((thiscall)) MfcOleStreamFileRead(MfcOleStreamFile *file, void *buffer, UINT count) {
    ULONG read = 0;
    HRESULT result = S_OK;
    if (count == 0)
        read = 0;
    else if (!file->stream || !buffer)
        result = E_INVALIDARG;
    else
        result = file->stream->lpVtbl->Read(file->stream, buffer, count, &read);
    if (result != S_OK)
        ole_throw_file_exception(result);
    return read;
}

void __attribute__((thiscall)) MfcOleStreamFileWrite(MfcOleStreamFile *file, const void *buffer, UINT count) {
    if (count == 0)
        return;
    if (!buffer)
        AfxThrowInvalidArgException();
    ULONG written = 0;
    const HRESULT result = file->stream->lpVtbl->Write(file->stream, buffer, count, &written);
    if (result != S_OK)
        ole_throw_file_exception(result);
}

void __attribute__((thiscall)) MfcOleStreamFileLockRange(MfcOleStreamFile *file, ULONGLONG position,
                                                         ULONGLONG count) {
    const ULARGE_INTEGER offset = {.QuadPart = position}, length = {.QuadPart = count};
    const HRESULT result = file->stream->lpVtbl->LockRegion(file->stream, offset, length, LOCK_EXCLUSIVE);
    if (result != S_OK)
        ole_throw_file_exception(result);
}

void __attribute__((thiscall)) MfcOleStreamFileUnlockRange(MfcOleStreamFile *file, ULONGLONG position,
                                                           ULONGLONG count) {
    const ULARGE_INTEGER offset = {.QuadPart = position}, length = {.QuadPart = count};
    const HRESULT result = file->stream->lpVtbl->UnlockRegion(file->stream, offset, length, LOCK_EXCLUSIVE);
    if (result != S_OK)
        ole_throw_file_exception(result);
}

static void ole_stream_release(MfcOleStreamFile *file) {
    IStream *stream = file->stream;
    file->stream = NULL;
    if (stream)
        stream->lpVtbl->Release(stream);
}

void __attribute__((thiscall)) MfcOleStreamFileAbort(MfcOleStreamFile *file) {
    if (file->stream) {
        file->stream->lpVtbl->Revert(file->stream);
        ole_stream_release(file);
    }
    string_empty(&file->storage_name, string_wide);
}

void __attribute__((thiscall)) MfcOleStreamFileFlush(MfcOleStreamFile *file) {
    const HRESULT result = file->stream->lpVtbl->Commit(file->stream, STGC_DEFAULT);
    if (result != S_OK)
        ole_throw_file_exception(result);
}

void __attribute__((thiscall)) MfcOleStreamFileClose(MfcOleStreamFile *file) {
    if (file->stream) {
        file->base.vtable->flush(&file->base);
        ole_stream_release(file);
    }
    string_empty(&file->storage_name, string_wide);
}

static BOOL ole_filetime_valid(const FILETIME *time) {
    FILETIME local;
    SYSTEMTIME system;
    return FileTimeToLocalFileTime(time, &local) && FileTimeToSystemTime(&local, &system);
}

// GetStatus：時間取自 STATSTG；大小只保留低 32 位元，屬性為 0，完整名稱取串流名稱。
BOOL __attribute__((thiscall)) MfcOleStreamFileGetStatus(const MfcOleStreamFile *file, MfcFileStatus *status) {
    STATSTG stat = {0};
    if (file->stream->lpVtbl->Stat(file->stream, &stat, STATFLAG_DEFAULT) != S_OK)
        return FALSE;
    if (!ole_filetime_valid(&stat.mtime) || !ole_filetime_valid(&stat.ctime) || !ole_filetime_valid(&stat.atime)) {
        if (stat.pwcsName)
            CoTaskMemFree(stat.pwcsName);
        return FALSE;
    }
    status->modified = time_from_filetime(&stat.mtime);
    status->created = time_from_filetime(&stat.ctime);
    status->accessed = time_from_filetime(&stat.atime);
    status->size = stat.cbSize.LowPart;
    status->attribute = 0;
    status->full_name[0] = 0;
    if (stat.pwcsName) {
        copy_truncated(status->full_name, MAX_PATH, stat.pwcsName);
        CoTaskMemFree(stat.pwcsName);
    }
    return TRUE;
}

MfcString *__attribute__((thiscall)) MfcOleStreamFileGetStorageName(const MfcOleStreamFile *file, MfcString *out) {
    MfcStringInit(out);
    string_assign(out, &file->storage_name, string_wide);
    return out;
}

static const MfcOleStreamFileVtable ole_stream_file_vtable_full = {
    {MFC_SLOT(MfcClassCOleStreamFile), MFC_SLOT(ole_stream_file_destroy), MFC_SLOT(MfcDefault_ret_4),
     MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4), (void *)MfcOleStreamFileGetPosition, MfcFileGetFileName,
     MfcFileGetFileTitle, MfcFileGetFilePath, MfcFileSetFilePath, MfcFileOpenTransacted, MfcFileOpen,
     (void *)MfcOleStreamFileDuplicate, (void *)MfcOleStreamFileSeek, (void *)MfcOleStreamFileSetLength,
     (void *)MfcOleStreamFileGetLength, (void *)MfcOleStreamFileRead, (void *)MfcOleStreamFileWrite,
     (void *)MfcOleStreamFileLockRange, (void *)MfcOleStreamFileUnlockRange, (void *)MfcOleStreamFileAbort,
     (void *)MfcOleStreamFileFlush, (void *)MfcOleStreamFileClose, (void *)MfcDefault_zero_16},
    MfcOleStreamFileGetStorageName,
};
