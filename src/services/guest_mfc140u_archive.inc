// CArchive、CFile／CMemFile／CSharedFile／CStdioFile、CFileException／CArchiveException。
// 版面、緩衝與標記格式依 x86 MFC 14：客體 inline 的 operator<<／>> 直接操作緩衝欄位。
#include <fcntl.h>
#include <io.h>
#include <stdio.h>

typedef void (*MfcSlot)(void);
#define MFC_SLOT(function) ((MfcSlot)(function))
void MfcDefault_ret_0(void);
void MfcDefault_ret_4(void);

typedef struct MfcFile MfcFile;
typedef struct MfcArchive MfcArchive;

typedef struct MfcFileVtable {
    MfcSlot runtime_class, destroy, serialize, assert_valid, dump;
    ULONGLONG (__attribute__((thiscall)) *get_position)(const MfcFile *);
    MfcString *(__attribute__((thiscall)) *get_file_name)(const MfcFile *, MfcString *);
    MfcString *(__attribute__((thiscall)) *get_file_title)(const MfcFile *, MfcString *);
    MfcString *(__attribute__((thiscall)) *get_file_path)(const MfcFile *, MfcString *);
    void (__attribute__((thiscall)) *set_file_path)(MfcFile *, const WCHAR *);
    BOOL (__attribute__((thiscall)) *open_transacted)(MfcFile *, const WCHAR *, UINT, void *, MfcException *);
    BOOL (__attribute__((thiscall)) *open)(MfcFile *, const WCHAR *, UINT, MfcException *);
    MfcFile *(__attribute__((thiscall)) *duplicate)(const MfcFile *);
    ULONGLONG (__attribute__((thiscall)) *seek)(MfcFile *, LONGLONG, UINT);
    void (__attribute__((thiscall)) *set_length)(MfcFile *, ULONGLONG);
    ULONGLONG (__attribute__((thiscall)) *get_length)(const MfcFile *);
    UINT (__attribute__((thiscall)) *read)(MfcFile *, void *, UINT);
    void (__attribute__((thiscall)) *write)(MfcFile *, const void *, UINT);
    void (__attribute__((thiscall)) *lock_range)(MfcFile *, ULONGLONG, ULONGLONG);
    void (__attribute__((thiscall)) *unlock_range)(MfcFile *, ULONGLONG, ULONGLONG);
    void (__attribute__((thiscall)) *abort)(MfcFile *);
    void (__attribute__((thiscall)) *flush)(MfcFile *);
    void (__attribute__((thiscall)) *close)(MfcFile *);
    UINT (__attribute__((thiscall)) *get_buffer_ptr)(MfcFile *, UINT, UINT, void **, void **);
} MfcFileVtable;

struct MfcFile {
    const MfcFileVtable *vtable;
    HANDLE handle;
    BOOL close_on_delete;
    MfcString name;
    void *transaction;
};

typedef struct MfcMemFile {
    MfcFile base;
    SIZE_T grow_bytes, position, buffer_size, file_size;
    BYTE *buffer;
    BOOL auto_delete;
} MfcMemFile;

typedef struct MfcMemFileVtable {
    MfcFileVtable base;
    BYTE *(__attribute__((thiscall)) *alloc)(MfcMemFile *, SIZE_T);
    BYTE *(__attribute__((thiscall)) *realloc)(MfcMemFile *, BYTE *, SIZE_T);
    BYTE *(__attribute__((thiscall)) *memcpy)(MfcMemFile *, BYTE *, const BYTE *, SIZE_T);
    void (__attribute__((thiscall)) *free)(MfcMemFile *, BYTE *);
    void (__attribute__((thiscall)) *grow_file)(MfcMemFile *, SIZE_T);
} MfcMemFileVtable;

typedef struct MfcSharedFile {
    MfcMemFile base;
    UINT alloc_flags;
    HGLOBAL memory;
    BOOL allow_grow;
} MfcSharedFile;

typedef struct MfcStdioFile {
    MfcFile base;
    FILE *stream;
} MfcStdioFile;

typedef struct MfcStdioFileVtable {
    MfcFileVtable base;
    void (__attribute__((thiscall)) *write_string)(MfcStdioFile *, const WCHAR *);
    BOOL (__attribute__((thiscall)) *read_string)(MfcStdioFile *, MfcString *);
    WCHAR *(__attribute__((thiscall)) *read_buffer)(MfcStdioFile *, WCHAR *, UINT);
} MfcStdioFileVtable;

typedef struct MfcTime { __int64 value; } MfcTime;
typedef struct MfcFileStatus {
    MfcTime created, modified, accessed;
    ULONGLONG size;
    DWORD attribute;
    WCHAR full_name[MAX_PATH];
} MfcFileStatus;

struct MfcArchive {
    void *document;
    BOOL force_flat, direct_buffer, blocking;
    UINT object_schema;
    MfcString file_name;
    UINT mode;
    BOOL user_buffer;
    int buffer_size;
    MfcFile *file;
    BYTE *current, *max, *start;
    UINT map_count;
    void *map; // 載入時為 CPtrArray*，儲存時為 CMapPtrToPtr*。
    MfcMap *schema_map;
    INT_PTR grow_size, hash_size;
};

typedef struct MfcFileException { MfcException base; int cause; LONG os_error; MfcString file_name; } MfcFileException;
typedef struct MfcArchiveException { MfcException base; int cause; MfcString file_name; } MfcArchiveException;

_Static_assert(sizeof(MfcFile) == 20 && sizeof(MfcMemFile) == 44 && sizeof(MfcSharedFile) == 56 &&
               sizeof(MfcStdioFile) == 24, "x86 CFile 家族");
_Static_assert(offsetof(MfcFileVtable, get_buffer_ptr) == 23 * 4 && sizeof(MfcMemFileVtable) == 29 * 4 &&
               sizeof(MfcStdioFileVtable) == 27 * 4, "CFile vtable 槽位");
_Static_assert(sizeof(MfcFileStatus) == 560 && offsetof(MfcFileStatus, full_name) == 36, "x86 CFileStatus");
_Static_assert(sizeof(MfcArchive) == 72 && offsetof(MfcArchive, file) == 36 && offsetof(MfcArchive, map) == 56 &&
               offsetof(MfcArchive, hash_size) == 68, "x86 CArchive");
_Static_assert(sizeof(MfcFileException) == 20 && sizeof(MfcArchiveException) == 16, "x86 檔案例外");

enum {
    file_mode_write = 0x1, file_mode_read_write = 0x2, file_share_mask = 0x70, file_share_exclusive = 0x10,
    file_share_deny_write = 0x20, file_share_deny_read = 0x30, file_share_deny_none = 0x40,
    file_mode_no_inherit = 0x80, file_mode_create = 0x1000, file_mode_no_truncate = 0x2000,
    file_type_text = 0x4000, file_type_binary = 0x8000, file_os_no_buffer = 0x10000,
    file_os_write_through = 0x20000, file_os_random_access = 0x40000, file_os_sequential_scan = 0x80000,
};
enum { buffer_read, buffer_write, buffer_commit, buffer_check };
enum { buffer_direct = 1, buffer_blocking = 2 };
enum {
    file_none, file_generic, file_not_found, file_bad_path, file_too_many_open, file_access_denied,
    file_invalid, file_remove_current_dir, file_directory_full, file_bad_seek, file_hard_io,
    file_sharing_violation, file_lock_violation, file_disk_full, file_end_of_file,
};
enum {
    archive_none, archive_generic, archive_read_only, archive_end_of_file, archive_write_only,
    archive_bad_index, archive_bad_class, archive_bad_schema, archive_buffer_full,
};
enum { load_type_undefined, load_type_class, load_type_object };
enum { archive_null_tag = 0, archive_new_class_tag = 0xffff, archive_class_tag = 0x8000,
       archive_big_object_tag = 0x7fff };
#define ARCHIVE_BIG_CLASS_TAG 0x80000000u
#define ARCHIVE_MAX_MAP_COUNT 0x3ffffffeu
#define MFC_VERSIONABLE_SCHEMA 0x80000000u
#define MFC_IDP_FILE_NONE 0xf1a0u
#define MFC_IDP_ARCHIVE_NONE 0xf1b0u
#define MFC_IDS_UNNAMED_FILE 0xf006u

const HANDLE MfcFileHandleNull = INVALID_HANDLE_VALUE;

// ---- 共用：刪除 CObject、時間換算 ----

typedef void (__attribute__((thiscall)) *MfcObjectDestructor)(void *);

// MSVC 的 vector deleting destructor：旗標 2 代表陣列，元素個數存在物件前 4 位元組。
static void *object_delete(void *object, UINT flags, MfcObjectDestructor destructor, size_t size) {
    if (flags & 2) {
        INT_PTR *count = (INT_PTR *)object - 1;
        for (INT_PTR index = *count; index-- > 0;)
            destructor((BYTE *)object + (size_t)index * size);
        if (flags & 1)
            MfcOperatorDelete(count);
        return count;
    }
    destructor(object);
    if (flags & 1)
        MfcOperatorDelete(object);
    return object;
}

static void object_release(void *object) {
    if (!object)
        return;
    typedef void *(__attribute__((thiscall)) *Destroy)(void *, UINT);
    ((Destroy)(*(const MfcSlot *const *)object)[1])(object, 1);
}

static void object_serialize(void *object, MfcArchive *archive) {
    typedef void (__attribute__((thiscall)) *Serialize)(void *, MfcArchive *);
    ((Serialize)(*(const MfcSlot *const *)object)[2])(object, archive);
}

#define MFC_FILETIME_EPOCH 116444736000000000ULL

static MfcTime time_from_filetime(const FILETIME *time) {
    const ULONGLONG ticks = ((ULONGLONG)time->dwHighDateTime << 32) | time->dwLowDateTime;
    // CTime 以 _mktime64 建立，1970 年以前不是有效值，維持 0（CTime()）。
    return (MfcTime){ticks >= MFC_FILETIME_EPOCH ? (__int64)((ticks - MFC_FILETIME_EPOCH) / 10000000ULL) : 0};
}

static FILETIME time_to_filetime(MfcTime time) {
    const ULONGLONG ticks = (ULONGLONG)time.value * 10000000ULL + MFC_FILETIME_EPOCH;
    return (FILETIME){(DWORD)ticks, (DWORD)(ticks >> 32)};
}

static const WCHAR *path_file_part(const WCHAR *path) {
    const WCHAR *part = path;
    for (const WCHAR *at = path; *at; ++at)
        if ((*at == '\\' || *at == '/' || *at == ':') && at[1])
            part = at + 1;
    return part;
}

static UINT copy_truncated(WCHAR *target, UINT size, const WCHAR *source) {
    if (!target || !size)
        return 0;
    UINT at = 0;
    while (source && source[at] && at + 1 < size) {
        target[at] = source[at];
        ++at;
    }
    target[at] = 0;
    return at;
}

UINT WINAPI AfxGetFileName(const WCHAR *path, WCHAR *title, UINT size) {
    if (!path)
        AfxThrowInvalidArgException();
    const WCHAR *part = path_file_part(path);
    if (!title)
        return (UINT)string_length(part, string_wide) + 1;
    copy_truncated(title, size, part);
    return 0;
}

__declspec(dllimport) short WINAPI GetFileTitleW(LPCWSTR, LPWSTR, WORD);

UINT WINAPI AfxGetFileTitle(const WCHAR *path, WCHAR *title, UINT size) {
    WCHAR temporary[MAX_PATH];
    WCHAR *target = title ? title : temporary;
    if (!title)
        size = ARRAYSIZE(temporary);
    if (GetFileTitleW(path, target, (WORD)size) != 0)
        return AfxGetFileName(path, title, size);
    return title ? 0 : (UINT)string_length(temporary, string_wide) + 1;
}

void WINAPI AfxGetRoot(const WCHAR *path, MfcString *root) {
    if (!path || !root)
        AfxThrowInvalidArgException();
    WCHAR *buffer = string_prepare(root, MAX_PATH, string_wide);
    copy_truncated(buffer, MAX_PATH, path);
    WCHAR *at = buffer;
    if (at[0] == '\\' && at[1] == '\\') {
        // UNC：\\server\share 之後截斷。
        at += 2;
        for (int separators = 0; *at; ++at)
            if (*at == '\\' && ++separators == 2)
                break;
        *at = 0;
    } else {
        while (*at && *at != ':')
            ++at;
        if (*at == ':')
            ++at;
        if (*at == '\\')
            ++at;
        *at = 0;
    }
    string_set_length(root, (int)(at - buffer), string_wide);
}

BOOL WINAPI AfxComparePath(const WCHAR *first, const WCHAR *second) {
    if (!first || !second)
        AfxThrowInvalidArgException();
    // MFC 以不分大小寫的序數比較完整路徑。
    return CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, first, -1, second, -1) == CSTR_EQUAL;
}

// ---- CFileException／CArchiveException ----

static const MfcRuntimeClass *__attribute__((thiscall)) file_exception_class(const MfcException *e) {
    (void)e;
    return &mfc_class_CFileException;
}
static const MfcRuntimeClass *__attribute__((thiscall)) archive_exception_class(const MfcException *e) {
    (void)e;
    return &mfc_class_CArchiveException;
}

static void __attribute__((thiscall)) file_exception_destruct(MfcFileException *e) { MfcStringDestroy(&e->file_name); }
static void __attribute__((thiscall)) archive_exception_destruct(MfcArchiveException *e) {
    MfcStringDestroy(&e->file_name);
}
static MfcException *__attribute__((thiscall)) file_exception_destroy(MfcException *e, UINT flags) {
    return object_delete(e, flags, (MfcObjectDestructor)file_exception_destruct, sizeof(MfcFileException));
}
static MfcException *__attribute__((thiscall)) archive_exception_destroy(MfcException *e, UINT flags) {
    return object_delete(e, flags, (MfcObjectDestructor)archive_exception_destruct, sizeof(MfcArchiveException));
}

// MFC 資源表沒有對應字串時使用的說明（本專案撰寫的英文敘述）。
static const WCHAR *const file_cause_text[] = {
    L"No error occurred.",
    L"An unexpected error occurred while accessing %1.",
    L"%1 was not found.",
    L"%1 contains an invalid path.",
    L"%1 could not be opened because too many files are open.",
    L"Access to %1 was denied.",
    L"An invalid file handle was associated with %1.",
    L"%1 could not be removed because it is the current directory.",
    L"%1 could not be created because the directory is full.",
    L"Seek failed on %1.",
    L"A hardware I/O error was reported while accessing %1.",
    L"A sharing violation occurred while accessing %1.",
    L"A locking violation occurred while accessing %1.",
    L"The disk became full while accessing %1.",
    L"An attempt was made to access %1 past its end.",
};
static const WCHAR *const archive_cause_text[] = {
    L"No error occurred.",
    L"An unexpected format error occurred in %1.",
    L"Tried to write to %1 while it was opened for reading.",
    L"Unexpected end of file while reading %1.",
    L"Tried to read from %1 while it was opened for writing.",
    L"%1 has an invalid format.",
    L"%1 contains an unexpected object.",
    L"%1 contains an incorrect schema.",
    L"The archive buffer for %1 is full.",
};

static BOOL exception_cause_message(UINT base, int cause, const WCHAR *const *fallback, size_t fallback_count,
                                    const MfcString *file_name, WCHAR *buffer, UINT size, UINT *help) {
    if (!buffer || !size)
        return FALSE;
    if (help)
        *help = base + (UINT)cause;
    MfcString name, message, format;
    MfcStringInit(&name);
    MfcStringInit(&message);
    MfcStringInit(&format);
    string_assign(&name, file_name, string_wide);
    if (string_data(&name)->length == 0)
        string_load_resource(&name, MFC_IDS_UNNAMED_FILE);
    const WCHAR *argument = name.characters;
    if (string_load_resource(&format, base + (UINT)cause))
        MfcAfxFormatStringsText(&message, format.characters, &argument, 1);
    else if ((unsigned)cause < fallback_count)
        MfcAfxFormatStringsText(&message, fallback[cause], &argument, 1);
    copy_truncated(buffer, size, message.characters);
    MfcStringDestroy(&format);
    MfcStringDestroy(&message);
    MfcStringDestroy(&name);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcFileExceptionGetErrorMessage(const MfcFileException *e, WCHAR *buffer, UINT size,
                                                              UINT *help) {
    return exception_cause_message(MFC_IDP_FILE_NONE, e->cause, file_cause_text, ARRAYSIZE(file_cause_text),
                                   &e->file_name, buffer, size, help);
}

BOOL __attribute__((thiscall)) MfcArchiveExceptionGetErrorMessage(const MfcArchiveException *e, WCHAR *buffer,
                                                                 UINT size, UINT *help) {
    return exception_cause_message(MFC_IDP_ARCHIVE_NONE, e->cause, archive_cause_text, ARRAYSIZE(archive_cause_text),
                                   &e->file_name, buffer, size, help);
}

static const MfcExceptionVtable file_exception_vtable = {
    file_exception_class, file_exception_destroy, exception_serialize, exception_assert_valid, exception_dump,
    (void *)MfcFileExceptionGetErrorMessage, (void *)MfcFileExceptionGetErrorMessage, MfcExceptionReportError};
static const MfcExceptionVtable archive_exception_vtable = {
    archive_exception_class, archive_exception_destroy, exception_serialize, exception_assert_valid, exception_dump,
    (void *)MfcArchiveExceptionGetErrorMessage, (void *)MfcArchiveExceptionGetErrorMessage, MfcExceptionReportError};

#define MFC_POINTER_TYPE(tag, decorated) \
    static const MfcThrowTypeDescriptor tag##_desc = {.name = decorated}; \
    static const MfcCatchableType tag##_type = {1, &tag##_desc, 0, -1, 0, sizeof(void *), NULL}
MFC_POINTER_TYPE(file_exception, ".PAVCFileException@@");
MFC_POINTER_TYPE(archive_exception, ".PAVCArchiveException@@");
MFC_POINTER_TYPE(not_supported, ".PAVCNotSupportedException@@");
MFC_POINTER_TYPE(resource, ".PAVCResourceException@@");
#undef MFC_POINTER_TYPE

static const MfcCatchableTypes file_exception_types = {4, {&file_exception_type, &exception_type, &object_type, &pointer_type}};
static const MfcCatchableTypes archive_exception_types = {4, {&archive_exception_type, &exception_type, &object_type, &pointer_type}};
static const MfcCatchableTypes not_supported_types = {5, {&not_supported_type, &simple_type, &exception_type, &object_type, &pointer_type}};
static const MfcCatchableTypes resource_types = {5, {&resource_type, &simple_type, &exception_type, &object_type, &pointer_type}};
static const MfcThrowInfo file_exception_throw = {.types = &file_exception_types};
static const MfcThrowInfo archive_exception_throw = {.types = &archive_exception_types};
static const MfcThrowInfo not_supported_throw = {.types = &not_supported_types};
static const MfcThrowInfo resource_throw = {.types = &resource_types};

static void string_init_text(MfcString *string, const WCHAR *text) {
    string_init_chars(string, text, text ? string_length(text, string_wide) : 0, AfxGetStringManager(), string_wide);
}

void WINAPI __attribute__((noreturn)) AfxThrowFileException(int cause, LONG os_error, const WCHAR *name) {
    MfcFileException *exception = mfc_allocate(sizeof(*exception));
    exception->base = (MfcException){&file_exception_vtable, TRUE};
    exception->cause = cause;
    exception->os_error = os_error;
    string_init_text(&exception->file_name, name);
    _CxxThrowException(&exception, &file_exception_throw);
}

void WINAPI __attribute__((noreturn)) AfxThrowArchiveException(int cause, const WCHAR *name) {
    MfcArchiveException *exception = mfc_allocate(sizeof(*exception));
    exception->base = (MfcException){&archive_exception_vtable, TRUE};
    exception->cause = cause;
    string_init_text(&exception->file_name, name);
    _CxxThrowException(&exception, &archive_exception_throw);
}

static const MfcRuntimeClass *__attribute__((thiscall)) not_supported_class(const MfcException *e) {
    (void)e;
    return &mfc_class_CNotSupportedException;
}
static const MfcRuntimeClass *__attribute__((thiscall)) resource_class(const MfcException *e) {
    (void)e;
    return &mfc_class_CResourceException;
}
static BOOL __attribute__((thiscall)) not_supported_message(const MfcException *e, WCHAR *buffer, UINT size, UINT *help) {
    (void)e;
    return exception_message(ERROR_NOT_SUPPORTED, buffer, size, help);
}
static BOOL __attribute__((thiscall)) resource_message(const MfcException *e, WCHAR *buffer, UINT size, UINT *help) {
    (void)e;
    return exception_message(ERROR_RESOURCE_NAME_NOT_FOUND, buffer, size, help);
}
static const MfcExceptionVtable not_supported_vtable = {
    not_supported_class, exception_destroy, exception_serialize, exception_assert_valid, exception_dump,
    not_supported_message, not_supported_message, MfcExceptionReportError};
static const MfcExceptionVtable resource_vtable = {
    resource_class, exception_destroy, exception_serialize, exception_assert_valid, exception_dump,
    resource_message, resource_message, MfcExceptionReportError};
static MfcSimpleException not_supported_exception = {.base = {&not_supported_vtable, FALSE}};
static MfcSimpleException resource_exception = {.base = {&resource_vtable, FALSE}};

void WINAPI __attribute__((noreturn)) AfxThrowNotSupportedException(void) {
    MfcException *exception = &not_supported_exception.base;
    _CxxThrowException(&exception, &not_supported_throw);
}

void WINAPI __attribute__((noreturn)) AfxThrowResourceException(void) {
    MfcException *exception = &resource_exception.base;
    _CxxThrowException(&exception, &resource_throw);
}

// CFileException::OsErrorToException 的 Win32 錯誤對照。
static const struct { USHORT error; BYTE cause; } os_error_causes[] = {
    {ERROR_FILE_NOT_FOUND, file_not_found}, {ERROR_PATH_NOT_FOUND, file_bad_path},
    {ERROR_TOO_MANY_OPEN_FILES, file_too_many_open}, {ERROR_ACCESS_DENIED, file_access_denied},
    {ERROR_INVALID_HANDLE, file_not_found}, {ERROR_BAD_FORMAT, file_invalid},
    {ERROR_INVALID_ACCESS, file_access_denied}, {ERROR_INVALID_DRIVE, file_bad_path},
    {ERROR_CURRENT_DIRECTORY, file_remove_current_dir}, {ERROR_NOT_SAME_DEVICE, file_bad_path},
    {ERROR_NO_MORE_FILES, file_not_found}, {ERROR_WRITE_PROTECT, file_access_denied},
    {ERROR_BAD_UNIT, file_hard_io}, {ERROR_NOT_READY, file_hard_io}, {ERROR_BAD_COMMAND, file_hard_io},
    {ERROR_CRC, file_hard_io}, {ERROR_BAD_LENGTH, file_bad_seek}, {ERROR_SEEK, file_bad_seek},
    {ERROR_NOT_DOS_DISK, file_invalid}, {ERROR_SECTOR_NOT_FOUND, file_bad_seek},
    {ERROR_WRITE_FAULT, file_access_denied}, {ERROR_READ_FAULT, file_bad_seek},
    {ERROR_SHARING_VIOLATION, file_sharing_violation}, {ERROR_LOCK_VIOLATION, file_lock_violation},
    {ERROR_WRONG_DISK, file_bad_path}, {ERROR_SHARING_BUFFER_EXCEEDED, file_too_many_open},
    {ERROR_HANDLE_EOF, file_end_of_file}, {ERROR_HANDLE_DISK_FULL, file_disk_full},
    {ERROR_DUP_NAME, file_bad_path}, {ERROR_BAD_NETPATH, file_bad_path}, {ERROR_NETWORK_BUSY, file_access_denied},
    {ERROR_DEV_NOT_EXIST, file_bad_path}, {ERROR_ADAP_HDW_ERR, file_hard_io},
    {ERROR_BAD_NET_RESP, file_access_denied}, {ERROR_UNEXP_NET_ERR, file_hard_io},
    {ERROR_BAD_REM_ADAP, file_invalid}, {ERROR_NO_SPOOL_SPACE, file_directory_full},
    {ERROR_NETNAME_DELETED, file_access_denied}, {ERROR_NETWORK_ACCESS_DENIED, file_access_denied},
    {ERROR_BAD_DEV_TYPE, file_invalid}, {ERROR_BAD_NET_NAME, file_bad_path},
    {ERROR_TOO_MANY_NAMES, file_too_many_open}, {ERROR_SHARING_PAUSED, file_bad_path},
    {ERROR_REQ_NOT_ACCEP, file_access_denied}, {ERROR_FILE_EXISTS, file_access_denied},
    {ERROR_CANNOT_MAKE, file_access_denied}, {ERROR_ALREADY_ASSIGNED, file_bad_path},
    {ERROR_INVALID_PASSWORD, file_access_denied}, {ERROR_NET_WRITE_FAULT, file_hard_io},
    {ERROR_DISK_CHANGE, file_not_found}, {ERROR_DRIVE_LOCKED, file_lock_violation},
    {ERROR_BUFFER_OVERFLOW, file_bad_path}, {ERROR_DISK_FULL, file_disk_full},
    {ERROR_NO_MORE_SEARCH_HANDLES, file_too_many_open}, {ERROR_INVALID_TARGET_HANDLE, file_invalid},
    {ERROR_INVALID_CATEGORY, file_hard_io}, {ERROR_INVALID_NAME, file_bad_path},
    {ERROR_INVALID_LEVEL, file_bad_path}, {ERROR_NO_VOLUME_LABEL, file_bad_path},
    {ERROR_NEGATIVE_SEEK, file_bad_seek}, {ERROR_SEEK_ON_DEVICE, file_bad_seek},
    {ERROR_DIR_NOT_ROOT, file_bad_path}, {ERROR_DIR_NOT_EMPTY, file_remove_current_dir},
    {ERROR_LABEL_TOO_LONG, file_bad_path}, {ERROR_BAD_PATHNAME, file_bad_path},
    {ERROR_LOCK_FAILED, file_lock_violation}, {ERROR_BUSY, file_access_denied},
    {ERROR_INVALID_ORDINAL, file_invalid}, {ERROR_ALREADY_EXISTS, file_access_denied},
    {ERROR_INVALID_EXE_SIGNATURE, file_invalid}, {ERROR_BAD_EXE_FORMAT, file_invalid},
    {ERROR_FILENAME_EXCED_RANGE, file_bad_path}, {ERROR_META_EXPANSION_TOO_LONG, file_bad_path},
    {ERROR_DIRECTORY, file_bad_path}, {ERROR_OPERATION_ABORTED, file_hard_io},
    {ERROR_IO_INCOMPLETE, file_hard_io}, {ERROR_IO_PENDING, file_hard_io}, {ERROR_SWAPERROR, file_access_denied},
};

int WINAPI MfcFileExceptionOsErrorToException(LONG error) {
    if (error == 0)
        return file_none;
    for (size_t index = 0; index < ARRAYSIZE(os_error_causes); ++index)
        if ((LONG)os_error_causes[index].error == error)
            return os_error_causes[index].cause;
    return file_generic;
}

int WINAPI MfcFileExceptionErrnoToException(int error) {
    switch (error) {
    case 1: case 13: return file_access_denied;     // EPERM、EACCES
    case 9: return file_invalid;                    // EBADF
    case 36: return file_sharing_violation;         // EDEADLOCK
    case 24: return file_too_many_open;             // EMFILE
    case 2: case 23: return file_not_found;         // ENOENT、ENFILE
    case 28: return file_disk_full;                 // ENOSPC
    case 22: case 5: return file_hard_io;           // EINVAL、EIO
    default: return file_generic;
    }
}

void WINAPI MfcFileExceptionThrowOsError(LONG error, const WCHAR *name) {
    if (error != 0)
        AfxThrowFileException(MfcFileExceptionOsErrorToException(error), error, name);
}

void WINAPI MfcFileExceptionThrowErrno(int error, const WCHAR *name) {
    if (error != 0)
        AfxThrowFileException(MfcFileExceptionErrnoToException(error), (LONG)_doserrno, name);
}

static void __attribute__((noreturn)) file_throw_last_error(const MfcFile *file) {
    const LONG error = (LONG)GetLastError();
    AfxThrowFileException(MfcFileExceptionOsErrorToException(error), error, file ? file->name.characters : NULL);
}

static void file_exception_store(MfcException *exception, int cause, LONG os_error, const WCHAR *name) {
    if (!exception)
        return;
    MfcFileException *target = (MfcFileException *)exception;
    target->cause = cause;
    if (os_error != -1)
        target->os_error = os_error;
    string_assign_pointer(&target->file_name, name);
}

// ---- CFile ----

static const MfcFileVtable file_vtable;

static MfcFile *file_base_init(MfcFile *file, const MfcFileVtable *vtable, HANDLE handle, void *transaction) {
    file->vtable = vtable;
    file->handle = handle;
    file->close_on_delete = FALSE;
    MfcStringInit(&file->name);
    file->transaction = transaction;
    return file;
}

MfcFile *__attribute__((thiscall)) MfcFileConstruct(MfcFile *file) {
    return file_base_init(file, &file_vtable, INVALID_HANDLE_VALUE, NULL);
}

MfcFile *__attribute__((thiscall)) MfcFileConstructHandle(MfcFile *file, HANDLE handle) {
    return file_base_init(file, &file_vtable, handle, NULL);
}

MfcFile *__attribute__((thiscall)) MfcFileConstructTransacted(MfcFile *file, void *transaction) {
    return file_base_init(file, &file_vtable, INVALID_HANDLE_VALUE, transaction);
}

// Open 失敗時把暫存的 CFileException 內容（含檔名字串的所有權）移入新配置的例外物件後擲出。
static void __attribute__((noreturn)) file_open_failed(MfcFileException *error) {
    MfcString name_copy = error->file_name;
    const int cause = error->cause;
    const LONG os_error = error->os_error;
    MfcFileException *exception = mfc_allocate(sizeof(*exception));
    *exception = (MfcFileException){{&file_exception_vtable, TRUE}, cause, os_error, name_copy};
    _CxxThrowException(&exception, &file_exception_throw);
}

static void file_open_or_throw(MfcFile *file, const WCHAR *name, UINT flags) {
    if (!name)
        AfxThrowInvalidArgException();
    MfcFileException error = {.base = {NULL, FALSE}, .cause = file_none, .os_error = -1};
    MfcStringInit(&error.file_name);
    if (!file->vtable->open(file, name, flags, &error.base))
        file_open_failed(&error);
    MfcStringDestroy(&error.file_name);
}

void __attribute__((thiscall)) MfcFileCommonBaseInit(MfcFile *file, HANDLE handle, void *transaction) {
    file->handle = handle;
    file->close_on_delete = FALSE;
    file->transaction = transaction;
}

void __attribute__((thiscall)) MfcFileCommonInit(MfcFile *file, const WCHAR *name, UINT flags, void *transaction) {
    MfcFileCommonBaseInit(file, INVALID_HANDLE_VALUE, transaction);
    file_open_or_throw(file, name, flags);
}

MfcFile *__attribute__((thiscall)) MfcFileConstructOpen(MfcFile *file, const WCHAR *name, UINT flags) {
    MfcFileConstruct(file);
    file_open_or_throw(file, name, flags);
    return file;
}

MfcFile *__attribute__((thiscall)) MfcFileConstructOpenTransacted(MfcFile *file, const WCHAR *name, UINT flags,
                                                                 void *transaction) {
    MfcFileConstructTransacted(file, transaction);
    file_open_or_throw(file, name, flags);
    return file;
}

static void file_close_guarded(void *context) {
    MfcFile *file = context;
    file->vtable->close(file);
}

// AFX_BEGIN_DESTRUCTOR／AFX_END_DESTRUCTOR：解構時吞下 CException 並刪除。
static void destructor_close(MfcFile *file) {
    MfcException *exception = mfc_call_guarded(file_close_guarded, file, NULL);
    if (exception)
        MfcExceptionDelete(exception);
}

void __attribute__((thiscall)) MfcFileDestruct(MfcFile *file) {
    file->vtable = &file_vtable;
    if (file->handle != INVALID_HANDLE_VALUE && file->close_on_delete)
        destructor_close(file);
    MfcStringDestroy(&file->name);
}

static void *__attribute__((thiscall)) file_destroy(MfcFile *file, UINT flags) {
    return object_delete(file, flags, (MfcObjectDestructor)MfcFileDestruct, sizeof(MfcFile));
}

static BOOL file_full_path(WCHAR *out, const WCHAR *in, MfcException *exception) {
    WCHAR *part = NULL;
    const DWORD length = GetFullPathNameW(in, MAX_PATH, out, &part);
    if (length == 0) {
        const LONG error = (LONG)GetLastError();
        file_exception_store(exception, MfcFileExceptionOsErrorToException(error), error, in);
        copy_truncated(out, MAX_PATH, in);
        return FALSE;
    }
    if (length >= MAX_PATH) {
        file_exception_store(exception, file_bad_path, -1, in);
        return FALSE;
    }
    return TRUE;
}

BOOL WINAPI AfxFullPath(WCHAR *out, const WCHAR *in) {
    if (!out || !in)
        AfxThrowInvalidArgException();
    return file_full_path(out, in, NULL);
}

BOOL __attribute__((thiscall)) MfcFileOpen(MfcFile *file, const WCHAR *name, UINT flags, MfcException *exception) {
    file->close_on_delete = FALSE;
    file->handle = INVALID_HANDLE_VALUE;
    string_empty(&file->name, string_wide);
    // CFile 不支援文字模式；typeBinary 被忽略。
    flags &= ~(UINT)file_type_binary;
    WCHAR path[MAX_PATH];
    if (!name || string_length(name, string_wide) >= MAX_PATH) {
        file_exception_store(exception, file_bad_path, -1, name);
        return FALSE;
    }
    if (!file_full_path(path, name, exception))
        return FALSE;
    string_assign_pointer(&file->name, path);

    DWORD access;
    switch (flags & 3) {
    case 0: access = GENERIC_READ; break;
    case file_mode_write: access = GENERIC_WRITE; break;
    case file_mode_read_write: access = GENERIC_READ | GENERIC_WRITE; break;
    default: AfxThrowInvalidArgException();
    }
    DWORD share;
    switch (flags & file_share_mask) {
    case 0: case file_share_exclusive: share = 0; break;
    case file_share_deny_write: share = FILE_SHARE_READ; break;
    case file_share_deny_read: share = FILE_SHARE_WRITE; break;
    case file_share_deny_none: share = FILE_SHARE_READ | FILE_SHARE_WRITE; break;
    default: AfxThrowInvalidArgException();
    }
    SECURITY_ATTRIBUTES security = {sizeof(security), NULL, (flags & file_mode_no_inherit) == 0};
    const DWORD creation = flags & file_mode_create ? (flags & file_mode_no_truncate ? OPEN_ALWAYS : CREATE_ALWAYS)
                                                   : OPEN_EXISTING;
    DWORD attributes = FILE_ATTRIBUTE_NORMAL;
    if (flags & file_os_no_buffer)
        attributes |= FILE_FLAG_NO_BUFFERING;
    if (flags & file_os_write_through)
        attributes |= FILE_FLAG_WRITE_THROUGH;
    if (flags & file_os_random_access)
        attributes |= FILE_FLAG_RANDOM_ACCESS;
    if (flags & file_os_sequential_scan)
        attributes |= FILE_FLAG_SEQUENTIAL_SCAN;
    // CAtlTransactionManager 在沒有交易式檔案系統時退回一般 CreateFile。
    const HANDLE handle = CreateFileW(path, access, share, &security, creation, attributes, NULL);
    if (handle == INVALID_HANDLE_VALUE) {
        const LONG error = (LONG)GetLastError();
        file_exception_store(exception, MfcFileExceptionOsErrorToException(error), error, name);
        return FALSE;
    }
    file->handle = handle;
    file->close_on_delete = TRUE;
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcFileOpenTransacted(MfcFile *file, const WCHAR *name, UINT flags, void *transaction,
                                                    MfcException *exception) {
    file->transaction = transaction;
    return file->vtable->open(file, name, flags, exception);
}

UINT __attribute__((thiscall)) MfcFileRead(MfcFile *file, void *buffer, UINT count) {
    if (count == 0)
        return 0;
    if (!buffer)
        AfxThrowInvalidArgException();
    DWORD read = 0;
    if (!ReadFile(file->handle, buffer, count, &read, NULL))
        file_throw_last_error(file);
    return (UINT)read;
}

void __attribute__((thiscall)) MfcFileWrite(MfcFile *file, const void *buffer, UINT count) {
    if (count == 0)
        return;
    if (!buffer)
        AfxThrowInvalidArgException();
    DWORD written = 0;
    if (!WriteFile(file->handle, buffer, count, &written, NULL))
        file_throw_last_error(file);
    if (written != count)
        AfxThrowFileException(file_disk_full, -1, file->name.characters);
}

ULONGLONG __attribute__((thiscall)) MfcFileSeek(MfcFile *file, LONGLONG offset, UINT from) {
    LARGE_INTEGER distance = {.QuadPart = offset}, position;
    if (!SetFilePointerEx(file->handle, distance, &position, from))
        file_throw_last_error(file);
    return (ULONGLONG)position.QuadPart;
}

ULONGLONG __attribute__((thiscall)) MfcFileGetPosition(const MfcFile *file) {
    LARGE_INTEGER zero = {.QuadPart = 0}, position;
    if (!SetFilePointerEx(file->handle, zero, &position, FILE_CURRENT))
        file_throw_last_error(file);
    return (ULONGLONG)position.QuadPart;
}

void __attribute__((thiscall)) MfcFileFlush(MfcFile *file) {
    if (file->handle == INVALID_HANDLE_VALUE)
        return;
    if (!FlushFileBuffers(file->handle))
        file_throw_last_error(file);
}

void __attribute__((thiscall)) MfcFileClose(MfcFile *file) {
    BOOL failed = FALSE;
    if (file->handle != INVALID_HANDLE_VALUE)
        failed = !CloseHandle(file->handle);
    const LONG error = failed ? (LONG)GetLastError() : 0;
    file->handle = INVALID_HANDLE_VALUE;
    file->close_on_delete = FALSE;
    string_empty(&file->name, string_wide);
    if (failed)
        MfcFileExceptionThrowOsError(error, file->name.characters);
}

void __attribute__((thiscall)) MfcFileAbort(MfcFile *file) {
    if (file->handle != INVALID_HANDLE_VALUE) {
        CloseHandle(file->handle);
        file->handle = INVALID_HANDLE_VALUE;
    }
    string_empty(&file->name, string_wide);
}

void __attribute__((thiscall)) MfcFileLockRange(MfcFile *file, ULONGLONG position, ULONGLONG count) {
    if (!LockFile(file->handle, (DWORD)position, (DWORD)(position >> 32), (DWORD)count, (DWORD)(count >> 32)))
        file_throw_last_error(file);
}

void __attribute__((thiscall)) MfcFileUnlockRange(MfcFile *file, ULONGLONG position, ULONGLONG count) {
    if (!UnlockFile(file->handle, (DWORD)position, (DWORD)(position >> 32), (DWORD)count, (DWORD)(count >> 32)))
        file_throw_last_error(file);
}

void __attribute__((thiscall)) MfcFileSetLength(MfcFile *file, ULONGLONG length) {
    file->vtable->seek(file, (LONGLONG)length, FILE_BEGIN);
    if (!SetEndOfFile(file->handle))
        file_throw_last_error(file);
}

ULONGLONG __attribute__((thiscall)) MfcFileGetLength(const MfcFile *file) {
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file->handle, &size))
        file_throw_last_error(file);
    return (ULONGLONG)size.QuadPart;
}

MfcFile *__attribute__((thiscall)) MfcFileDuplicate(const MfcFile *file) {
    MfcFile *copy = MfcFileConstruct(mfc_allocate(sizeof(MfcFile)));
    HANDLE handle;
    if (!DuplicateHandle(GetCurrentProcess(), file->handle, GetCurrentProcess(), &handle, 0, FALSE,
                         DUPLICATE_SAME_ACCESS)) {
        const LONG error = (LONG)GetLastError();
        object_release(copy);
        MfcFileExceptionThrowOsError(error, NULL);
    }
    copy->handle = handle;
    copy->close_on_delete = file->close_on_delete;
    return copy;
}

UINT __attribute__((thiscall)) MfcFileGetBufferPtr(MfcFile *file, UINT command, UINT count, void **start, void **max) {
    (void)file;
    (void)command;
    (void)count;
    (void)start;
    (void)max;
    return 0; // CFile 不提供直接緩衝。
}

void __attribute__((thiscall)) MfcFileSetFilePath(MfcFile *file, const WCHAR *path) {
    if (!path)
        AfxThrowInvalidArgException();
    string_assign_pointer(&file->name, path);
}

MfcString *__attribute__((thiscall)) MfcFileGetFilePath(const MfcFile *file, MfcString *out) {
    MfcStringInit(out);
    return string_assign(out, &file->name, string_wide);
}

BOOL __attribute__((thiscall)) MfcFileGetStatusInstance(const MfcFile *file, MfcFileStatus *status) {
    mfc_zero(status, sizeof(*status));
    copy_truncated(status->full_name, MAX_PATH, file->name.characters);
    if (file->handle == INVALID_HANDLE_VALUE)
        return TRUE;
    FILETIME created, accessed, modified;
    LARGE_INTEGER size;
    if (!GetFileTime(file->handle, &created, &accessed, &modified) || !GetFileSizeEx(file->handle, &size))
        return FALSE;
    status->size = (ULONGLONG)size.QuadPart;
    const DWORD attributes = string_data(&file->name)->length ? GetFileAttributesW(file->name.characters)
                                                               : INVALID_FILE_ATTRIBUTES;
    status->attribute = attributes == INVALID_FILE_ATTRIBUTES ? 0 : attributes;
    status->created = time_from_filetime(&created);
    status->accessed = time_from_filetime(&accessed);
    status->modified = time_from_filetime(&modified);
    if (!status->created.value)
        status->created = status->modified;
    if (!status->accessed.value)
        status->accessed = status->modified;
    return TRUE;
}

MfcString *__attribute__((thiscall)) MfcFileGetFileName(const MfcFile *file, MfcString *out) {
    MfcFileStatus status;
    MfcFileGetStatusInstance(file, &status);
    MfcStringInit(out);
    string_assign_pointer(out, path_file_part(status.full_name));
    return out;
}

MfcString *__attribute__((thiscall)) MfcFileGetFileTitle(const MfcFile *file, MfcString *out) {
    MfcFileStatus status;
    MfcFileGetStatusInstance(file, &status);
    MfcStringInit(out);
    WCHAR *buffer = string_prepare(out, MAX_PATH, string_wide);
    AfxGetFileTitle(status.full_name, buffer, MAX_PATH);
    string_set_length(out, string_length(buffer, string_wide), string_wide);
    return out;
}

BOOL WINAPI MfcFileGetStatus(const WCHAR *name, MfcFileStatus *status, void *transaction) {
    (void)transaction;
    if (!name || string_length(name, string_wide) >= MAX_PATH)
        return FALSE;
    if (!AfxFullPath(status->full_name, name)) {
        status->full_name[0] = 0;
        return FALSE;
    }
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(name, GetFileExInfoStandard, &data))
        return FALSE;
    status->attribute = data.dwFileAttributes & ~FILE_ATTRIBUTE_NORMAL;
    status->size = ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    status->created = time_from_filetime(&data.ftCreationTime);
    status->accessed = time_from_filetime(&data.ftLastAccessTime);
    status->modified = time_from_filetime(&data.ftLastWriteTime);
    if (!status->created.value)
        status->created = status->modified;
    if (!status->accessed.value)
        status->accessed = status->modified;
    return TRUE;
}

void WINAPI MfcFileSetStatus(const WCHAR *name, const MfcFileStatus *status, void *transaction) {
    (void)transaction;
    const DWORD current = GetFileAttributesW(name);
    if (current == INVALID_FILE_ATTRIBUTES)
        MfcFileExceptionThrowOsError((LONG)GetLastError(), name);
    if (status->attribute != current && (current & FILE_ATTRIBUTE_READONLY) &&
        !SetFileAttributesW(name, status->attribute))
        MfcFileExceptionThrowOsError((LONG)GetLastError(), name);
    if (status->modified.value) {
        FILETIME modified = time_to_filetime(status->modified), accessed, created;
        FILETIME *accessed_at = NULL, *created_at = NULL;
        if (status->accessed.value) {
            accessed = time_to_filetime(status->accessed);
            accessed_at = &accessed;
        }
        if (status->created.value) {
            created = time_to_filetime(status->created);
            created_at = &created;
        }
        const HANDLE handle = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                          FILE_ATTRIBUTE_NORMAL, NULL);
        if (handle == INVALID_HANDLE_VALUE)
            MfcFileExceptionThrowOsError((LONG)GetLastError(), name);
        if (!SetFileTime(handle, created_at, accessed_at, &modified)) {
            const LONG error = (LONG)GetLastError();
            CloseHandle(handle);
            MfcFileExceptionThrowOsError(error, name);
        }
        if (!CloseHandle(handle))
            MfcFileExceptionThrowOsError((LONG)GetLastError(), name);
    }
    if (status->attribute != current && !(current & FILE_ATTRIBUTE_READONLY) &&
        !SetFileAttributesW(name, status->attribute))
        MfcFileExceptionThrowOsError((LONG)GetLastError(), name);
}

void WINAPI MfcFileRemove(const WCHAR *name, void *transaction) {
    (void)transaction;
    if (!DeleteFileW(name))
        MfcFileExceptionThrowOsError((LONG)GetLastError(), name);
}

void WINAPI MfcFileRename(const WCHAR *old_name, const WCHAR *new_name, void *transaction) {
    (void)transaction;
    if (!MoveFileW(old_name, new_name))
        MfcFileExceptionThrowOsError((LONG)GetLastError(), old_name);
}

static const MfcFileVtable file_vtable = {
    MFC_SLOT(MfcClassCFile), MFC_SLOT(file_destroy), MFC_SLOT(MfcDefault_ret_4), MFC_SLOT(MfcDefault_ret_0),
    MFC_SLOT(MfcDefault_ret_4), MfcFileGetPosition, MfcFileGetFileName, MfcFileGetFileTitle, MfcFileGetFilePath,
    MfcFileSetFilePath, MfcFileOpenTransacted, MfcFileOpen, MfcFileDuplicate, MfcFileSeek, MfcFileSetLength,
    MfcFileGetLength, MfcFileRead, MfcFileWrite, MfcFileLockRange, MfcFileUnlockRange, MfcFileAbort, MfcFileFlush,
    MfcFileClose, MfcFileGetBufferPtr,
};

// ---- CMemFile／CSharedFile ----

static const MfcMemFileVtable mem_file_vtable;
static const MfcMemFileVtable shared_file_vtable;

static const MfcMemFileVtable *mem_vtable(const MfcMemFile *file) {
    return (const MfcMemFileVtable *)file->base.vtable;
}

MfcMemFile *__attribute__((thiscall)) MfcMemFileConstruct(MfcMemFile *file, UINT grow_bytes) {
    file_base_init(&file->base, &mem_file_vtable.base, INVALID_HANDLE_VALUE, NULL);
    file->grow_bytes = grow_bytes;
    file->position = file->buffer_size = file->file_size = 0;
    file->buffer = NULL;
    file->auto_delete = TRUE;
    return file;
}

MfcMemFile *__attribute__((thiscall)) MfcMemFileConstructBuffer(MfcMemFile *file, BYTE *buffer, UINT size,
                                                               UINT grow_bytes) {
    if (!buffer && size)
        AfxThrowInvalidArgException();
    file_base_init(&file->base, &mem_file_vtable.base, INVALID_HANDLE_VALUE, NULL);
    file->grow_bytes = grow_bytes;
    file->position = 0;
    file->buffer_size = size;
    file->file_size = grow_bytes == 0 ? size : 0;
    file->buffer = buffer;
    file->auto_delete = FALSE;
    return file;
}

void __attribute__((thiscall)) MfcMemFileAttach(MfcMemFile *file, BYTE *buffer, UINT size, UINT grow_bytes) {
    if (!buffer && size)
        AfxThrowInvalidArgException();
    file->grow_bytes = grow_bytes;
    file->position = 0;
    file->buffer_size = size;
    file->file_size = grow_bytes == 0 ? size : 0;
    file->buffer = buffer;
    file->auto_delete = FALSE;
}

BYTE *__attribute__((thiscall)) MfcMemFileDetach(MfcMemFile *file) {
    BYTE *buffer = file->buffer;
    file->buffer = NULL;
    file->file_size = file->buffer_size = file->position = 0;
    return buffer;
}

BYTE *__attribute__((thiscall)) MfcMemFileAlloc(MfcMemFile *file, SIZE_T bytes) {
    (void)file;
    return malloc(bytes);
}
BYTE *__attribute__((thiscall)) MfcMemFileRealloc(MfcMemFile *file, BYTE *memory, SIZE_T bytes) {
    (void)file;
    return realloc(memory, bytes);
}
BYTE *__attribute__((thiscall)) MfcMemFileMemcpy(MfcMemFile *file, BYTE *target, const BYTE *source, SIZE_T bytes) {
    (void)file;
    mfc_move(target, source, bytes);
    return target;
}
void __attribute__((thiscall)) MfcMemFileFree(MfcMemFile *file, BYTE *memory) {
    (void)file;
    free(memory);
}

void __attribute__((thiscall)) MfcMemFileGrowFile(MfcMemFile *file, SIZE_T length) {
    if (length <= file->buffer_size)
        return;
    if (file->grow_bytes == 0)
        AfxThrowMemoryException();
    SIZE_T size = file->buffer_size;
    while (size < length) {
        if (size > SIZE_MAX - file->grow_bytes)
            AfxThrowMemoryException();
        size += file->grow_bytes;
    }
    BYTE *buffer = file->buffer ? mem_vtable(file)->realloc(file, file->buffer, size) : mem_vtable(file)->alloc(file, size);
    if (!buffer)
        AfxThrowMemoryException();
    file->buffer = buffer;
    file->buffer_size = size;
}

ULONGLONG __attribute__((thiscall)) MfcMemFileGetPosition(const MfcMemFile *file) { return file->position; }
ULONGLONG __attribute__((thiscall)) MfcMemFileGetLength(const MfcMemFile *file) { return file->file_size; }

void __attribute__((thiscall)) MfcMemFileSetLength(MfcMemFile *file, ULONGLONG length) {
    if (length > ULONG_MAX)
        AfxThrowMemoryException();
    if (length > file->buffer_size)
        mem_vtable(file)->grow_file(file, (SIZE_T)length);
    if (length < file->position)
        file->position = (SIZE_T)length;
    file->file_size = (SIZE_T)length;
}

UINT __attribute__((thiscall)) MfcMemFileRead(MfcMemFile *file, void *buffer, UINT count) {
    if (count == 0)
        return 0;
    if (!buffer)
        AfxThrowInvalidArgException();
    if (file->position > file->file_size)
        return 0;
    const UINT read = file->position + count > file->file_size || file->position + count < file->position
                          ? (UINT)(file->file_size - file->position) : count;
    mem_vtable(file)->memcpy(file, buffer, file->buffer + file->position, read);
    file->position += read;
    return read;
}

void __attribute__((thiscall)) MfcMemFileWrite(MfcMemFile *file, const void *buffer, UINT count) {
    if (count == 0)
        return;
    if (!buffer || file->position + count < file->position)
        AfxThrowInvalidArgException();
    if (file->position + count > file->buffer_size)
        mem_vtable(file)->grow_file(file, file->position + count);
    mem_vtable(file)->memcpy(file, file->buffer + file->position, buffer, count);
    file->position += count;
    if (file->position > file->file_size)
        file->file_size = file->position;
}

ULONGLONG __attribute__((thiscall)) MfcMemFileSeek(MfcMemFile *file, LONGLONG offset, UINT from) {
    LONGLONG position = (LONGLONG)file->position;
    if (from == FILE_BEGIN) {
        position = offset;
    } else if (from == FILE_CURRENT) {
        position += offset;
    } else if (from == FILE_END) {
        if (offset > 0)
            AfxThrowFileException(file_bad_seek, -1, NULL);
        position = (LONGLONG)file->file_size + offset;
    } else {
        return file->position;
    }
    if (position < 0)
        AfxThrowFileException(file_bad_seek, -1, NULL);
    if ((ULONGLONG)position > ULONG_MAX)
        AfxThrowMemoryException();
    if ((SIZE_T)position > file->file_size)
        mem_vtable(file)->grow_file(file, (SIZE_T)position);
    file->position = (SIZE_T)position;
    return file->position;
}

void __attribute__((thiscall)) MfcMemFileFlush(MfcMemFile *file) { (void)file; }

void __attribute__((thiscall)) MfcMemFileClose(MfcMemFile *file) {
    file->grow_bytes = file->position = file->buffer_size = file->file_size = 0;
    if (file->buffer && file->auto_delete)
        mem_vtable(file)->free(file, file->buffer);
    file->buffer = NULL;
}

void __attribute__((thiscall)) MfcMemFileAbort(MfcMemFile *file) { file->base.vtable->close(&file->base); }

void __attribute__((thiscall)) MfcMemFileLockRange(MfcMemFile *file, ULONGLONG position, ULONGLONG count) {
    (void)file;
    (void)position;
    (void)count;
    AfxThrowNotSupportedException();
}

MfcFile *__attribute__((thiscall)) MfcMemFileDuplicate(const MfcMemFile *file) {
    (void)file;
    AfxThrowNotSupportedException();
}

UINT __attribute__((thiscall)) MfcMemFileGetBufferPtr(MfcMemFile *file, UINT command, UINT count, void **start,
                                                     void **max) {
    if (command == buffer_check)
        return file->grow_bytes > 0 ? buffer_direct : 0;
    if (command == buffer_commit) {
        file->position += count;
        if (file->position > file->file_size)
            file->file_size = file->position;
        return 0;
    }
    if (!start || !max)
        return 0;
    if (command == buffer_write) {
        if (file->position + count < file->position)
            AfxThrowInvalidArgException();
        if (file->position + count > file->buffer_size)
            mem_vtable(file)->grow_file(file, file->position + count);
    }
    *start = file->buffer + file->position;
    if (command == buffer_write) {
        const SIZE_T end = file->position + count < file->buffer_size ? file->position + count : file->buffer_size;
        *max = file->buffer + end;
    } else {
        if (count == UINT_MAX)
            count = (UINT)(file->buffer_size - file->position);
        const SIZE_T end = file->position + count < file->file_size ? file->position + count : file->file_size;
        *max = file->buffer + end;
        file->position += (SIZE_T)((BYTE *)*max - (BYTE *)*start);
    }
    return (UINT)((BYTE *)*max - (BYTE *)*start);
}

BOOL __attribute__((thiscall)) MfcMemFileGetStatus(const MfcMemFile *file, MfcFileStatus *status) {
    status->created.value = status->modified.value = status->accessed.value = 0;
    status->size = file->file_size;
    status->attribute = 0;
    status->full_name[0] = 0;
    return TRUE;
}

void __attribute__((thiscall)) MfcMemFileDestruct(MfcMemFile *file) {
    file->base.vtable = &mem_file_vtable.base;
    if (file->buffer)
        file->base.vtable->close(&file->base);
    file->grow_bytes = file->position = file->buffer_size = file->file_size = 0;
    MfcFileDestruct(&file->base);
}

static void *__attribute__((thiscall)) mem_file_destroy(MfcMemFile *file, UINT flags) {
    return object_delete(file, flags, (MfcObjectDestructor)MfcMemFileDestruct, sizeof(MfcMemFile));
}

static const MfcMemFileVtable mem_file_vtable = {
    {MFC_SLOT(MfcClassCMemFile), MFC_SLOT(mem_file_destroy), MFC_SLOT(MfcDefault_ret_4), MFC_SLOT(MfcDefault_ret_0),
     MFC_SLOT(MfcDefault_ret_4), (void *)MfcMemFileGetPosition, MfcFileGetFileName, MfcFileGetFileTitle,
     MfcFileGetFilePath, MfcFileSetFilePath, MfcFileOpenTransacted, MfcFileOpen, (void *)MfcMemFileDuplicate,
     (void *)MfcMemFileSeek, (void *)MfcMemFileSetLength, (void *)MfcMemFileGetLength, (void *)MfcMemFileRead,
     (void *)MfcMemFileWrite, (void *)MfcMemFileLockRange, (void *)MfcMemFileLockRange, (void *)MfcMemFileAbort,
     (void *)MfcMemFileFlush, (void *)MfcMemFileClose, (void *)MfcMemFileGetBufferPtr},
    MfcMemFileAlloc, MfcMemFileRealloc, MfcMemFileMemcpy, MfcMemFileFree, MfcMemFileGrowFile,
};

MfcSharedFile *__attribute__((thiscall)) MfcSharedFileConstruct(MfcSharedFile *file, UINT alloc_flags, UINT grow_bytes) {
    MfcMemFileConstruct(&file->base, grow_bytes);
    file->base.base.vtable = &shared_file_vtable.base;
    file->alloc_flags = alloc_flags;
    file->memory = NULL;
    file->allow_grow = TRUE;
    return file;
}

void __attribute__((thiscall)) MfcSharedFileSetHandle(MfcSharedFile *file, HGLOBAL memory, BOOL allow_grow) {
    if (!memory)
        AfxThrowInvalidArgException();
    file->memory = memory;
    file->base.buffer = GlobalLock(memory);
    file->base.buffer_size = file->base.file_size = (SIZE_T)GlobalSize(memory);
    file->allow_grow = allow_grow;
}

BYTE *__attribute__((thiscall)) MfcSharedFileAlloc(MfcMemFile *base, SIZE_T bytes) {
    MfcSharedFile *file = (MfcSharedFile *)base;
    file->memory = GlobalAlloc(file->alloc_flags, bytes);
    return file->memory ? GlobalLock(file->memory) : NULL;
}

BYTE *__attribute__((thiscall)) MfcSharedFileRealloc(MfcMemFile *base, BYTE *memory, SIZE_T bytes) {
    (void)memory;
    MfcSharedFile *file = (MfcSharedFile *)base;
    if (!file->allow_grow)
        return NULL;
    GlobalUnlock(file->memory);
    const HGLOBAL replaced = GlobalReAlloc(file->memory, bytes, file->alloc_flags);
    if (!replaced)
        return NULL;
    file->memory = replaced;
    return GlobalLock(replaced);
}

void __attribute__((thiscall)) MfcSharedFileFree(MfcMemFile *base, BYTE *memory) {
    (void)memory;
    MfcSharedFile *file = (MfcSharedFile *)base;
    GlobalUnlock(file->memory);
    GlobalFree(file->memory);
}

HGLOBAL __attribute__((thiscall)) MfcSharedFileDetach(MfcSharedFile *file) {
    const HGLOBAL memory = file->memory;
    GlobalUnlock(memory);
    file->memory = NULL;
    file->base.buffer = NULL;
    file->base.buffer_size = 0;
    return memory;
}

void __attribute__((thiscall)) MfcSharedFileDestruct(MfcSharedFile *file) {
    file->base.base.vtable = &shared_file_vtable.base;
    if (file->base.buffer)
        file->base.base.vtable->close(&file->base.base);
    MfcMemFileDestruct(&file->base);
}

static void *__attribute__((thiscall)) shared_file_destroy(MfcSharedFile *file, UINT flags) {
    return object_delete(file, flags, (MfcObjectDestructor)MfcSharedFileDestruct, sizeof(MfcSharedFile));
}

static const MfcMemFileVtable shared_file_vtable = {
    {MFC_SLOT(MfcClassCSharedFile), MFC_SLOT(shared_file_destroy), MFC_SLOT(MfcDefault_ret_4),
     MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4), (void *)MfcMemFileGetPosition, MfcFileGetFileName,
     MfcFileGetFileTitle, MfcFileGetFilePath, MfcFileSetFilePath, MfcFileOpenTransacted, MfcFileOpen,
     (void *)MfcMemFileDuplicate, (void *)MfcMemFileSeek, (void *)MfcMemFileSetLength, (void *)MfcMemFileGetLength,
     (void *)MfcMemFileRead, (void *)MfcMemFileWrite, (void *)MfcMemFileLockRange, (void *)MfcMemFileLockRange,
     (void *)MfcMemFileAbort, (void *)MfcMemFileFlush, (void *)MfcMemFileClose, (void *)MfcMemFileGetBufferPtr},
    MfcSharedFileAlloc, MfcSharedFileRealloc, MfcMemFileMemcpy, MfcSharedFileFree, MfcMemFileGrowFile,
};

// ---- CStdioFile ----

static const MfcStdioFileVtable stdio_file_vtable;

static void __attribute__((noreturn)) stdio_throw(const MfcStdioFile *file, int cause) {
    AfxThrowFileException(cause, (LONG)_doserrno, file->base.name.characters);
}

MfcStdioFile *__attribute__((thiscall)) MfcStdioFileConstruct(MfcStdioFile *file) {
    file_base_init(&file->base, &stdio_file_vtable.base, INVALID_HANDLE_VALUE, NULL);
    file->stream = NULL;
    return file;
}

MfcStdioFile *__attribute__((thiscall)) MfcStdioFileConstructTransacted(MfcStdioFile *file, void *transaction) {
    MfcStdioFileConstruct(file);
    file->base.transaction = transaction;
    return file;
}

MfcStdioFile *__attribute__((thiscall)) MfcStdioFileConstructStream(MfcStdioFile *file, FILE *stream) {
    MfcStdioFileConstruct(file);
    if (!stream)
        AfxThrowInvalidArgException();
    file->stream = stream;
    file->base.handle = (HANDLE)_get_osfhandle(_fileno(stream));
    return file;
}

void __attribute__((thiscall)) MfcStdioFileCommonBaseInit(MfcStdioFile *file, FILE *stream, void *transaction) {
    file->stream = stream;
    file->base.transaction = transaction;
}

void __attribute__((thiscall)) MfcStdioFileCommonInit(MfcStdioFile *file, const WCHAR *name, UINT flags,
                                                     void *transaction) {
    MfcStdioFileCommonBaseInit(file, NULL, transaction);
    file_open_or_throw(&file->base, name, flags);
}

MfcStdioFile *__attribute__((thiscall)) MfcStdioFileConstructOpen(MfcStdioFile *file, const WCHAR *name, UINT flags) {
    MfcStdioFileConstruct(file);
    file_open_or_throw(&file->base, name, flags);
    return file;
}

MfcStdioFile *__attribute__((thiscall)) MfcStdioFileConstructOpenTransacted(MfcStdioFile *file, const WCHAR *name,
                                                                           UINT flags, void *transaction) {
    MfcStdioFileConstructTransacted(file, transaction);
    file_open_or_throw(&file->base, name, flags);
    return file;
}

BOOL __attribute__((thiscall)) MfcStdioFileOpen(MfcStdioFile *file, const WCHAR *name, UINT flags,
                                               MfcException *exception) {
    if (!name)
        return FALSE;
    file->stream = NULL;
    if (!MfcFileOpen(&file->base, name, flags & ~(UINT)file_type_text, exception))
        return FALSE;
    char mode[4];
    int length = 0;
    if (flags & file_mode_create)
        mode[length++] = flags & file_mode_no_truncate ? 'a' : 'w';
    else
        mode[length++] = flags & file_mode_write ? 'a' : 'r';
    if ((mode[0] == 'r' && (flags & file_mode_read_write)) || (mode[0] != 'r' && !(flags & file_mode_write)))
        mode[length++] = '+';
    int crt_flags = _O_RDONLY | _O_TEXT;
    if (flags & (file_mode_write | file_mode_read_write))
        crt_flags ^= _O_RDONLY;
    if (flags & file_type_binary) {
        mode[length++] = 'b';
        crt_flags ^= _O_TEXT;
    } else {
        mode[length++] = 't';
    }
    mode[length] = 0;
    const int descriptor = _open_osfhandle((intptr_t)file->base.handle, crt_flags);
    if (descriptor != -1)
        file->stream = _fdopen(descriptor, mode);
    if (!file->stream) {
        if (exception) {
            MfcFileException *target = (MfcFileException *)exception;
            target->os_error = (LONG)_doserrno;
            target->cause = MfcFileExceptionOsErrorToException(target->os_error);
        }
        MfcFileAbort(&file->base);
        return FALSE;
    }
    return TRUE;
}

UINT __attribute__((thiscall)) MfcStdioFileRead(MfcStdioFile *file, void *buffer, UINT count) {
    if (count == 0)
        return 0;
    if (!buffer)
        AfxThrowInvalidArgException();
    const UINT read = (UINT)fread(buffer, 1, count, file->stream);
    if (read == 0 && !feof(file->stream))
        stdio_throw(file, file_generic);
    if (ferror(file->stream)) {
        clearerr(file->stream);
        stdio_throw(file, file_generic);
    }
    return read;
}

void __attribute__((thiscall)) MfcStdioFileWrite(MfcStdioFile *file, const void *buffer, UINT count) {
    if (!buffer)
        AfxThrowInvalidArgException();
    if (fwrite(buffer, 1, count, file->stream) != count)
        stdio_throw(file, file_generic);
}

void __attribute__((thiscall)) MfcStdioFileWriteString(MfcStdioFile *file, const WCHAR *text) {
    if (!text)
        AfxThrowInvalidArgException();
    if (fputws(text, file->stream) == WEOF)
        stdio_throw(file, file_disk_full);
}

WCHAR *__attribute__((thiscall)) MfcStdioFileReadBuffer(MfcStdioFile *file, WCHAR *buffer, UINT size) {
    if (!buffer)
        AfxThrowInvalidArgException();
    WCHAR *result = fgetws(buffer, (int)size, file->stream);
    if (!result && !feof(file->stream)) {
        clearerr(file->stream);
        stdio_throw(file, file_generic);
    }
    return result;
}

BOOL __attribute__((thiscall)) MfcStdioFileReadString(MfcStdioFile *file, MfcString *string) {
    enum { chunk = 128 };
    string_empty(string, string_wide);
    WCHAR *buffer = string_prepare(string, chunk, string_wide);
    for (;;) {
        WCHAR *result = fgetws(buffer, chunk + 1, file->stream);
        string_set_length(string, string_length(string->characters, string_wide), string_wide);
        if (!result && !feof(file->stream)) {
            clearerr(file->stream);
            stdio_throw(file, file_generic);
        }
        const int length = result ? string_length(buffer, string_wide) : 0;
        if (!result || length < chunk || buffer[length - 1] == '\n')
            break;
        const int total = string_data(string)->length;
        buffer = (WCHAR *)string_prepare(string, chunk + total, string_wide) + total;
    }
    const int length = string_data(string)->length;
    WCHAR *text = string->characters;
    if (length && text[length - 1] == '\n') {
        string_prepare(string, length - 1, string_wide);
        string_set_length(string, length - 1, string_wide);
    }
    return length != 0;
}

ULONGLONG __attribute__((thiscall)) MfcStdioFileSeek(MfcStdioFile *file, LONGLONG offset, UINT from) {
    if (_fseeki64(file->stream, offset, (int)from) != 0)
        stdio_throw(file, file_bad_seek);
    return (ULONGLONG)_ftelli64(file->stream);
}

ULONGLONG __attribute__((thiscall)) MfcStdioFileGetPosition(const MfcStdioFile *file) {
    const __int64 position = _ftelli64(file->stream);
    if (position == -1)
        stdio_throw(file, file_invalid);
    return (ULONGLONG)position;
}

ULONGLONG __attribute__((thiscall)) MfcStdioFileGetLength(const MfcStdioFile *file) {
    const __int64 current = _ftelli64(file->stream);
    if (current == -1)
        stdio_throw(file, file_invalid);
    if (_fseeki64(file->stream, 0, SEEK_END) != 0)
        stdio_throw(file, file_bad_seek);
    const __int64 length = _ftelli64(file->stream);
    if (length == -1)
        stdio_throw(file, file_invalid);
    if (_fseeki64(file->stream, current, SEEK_SET) != 0)
        stdio_throw(file, file_bad_seek);
    return (ULONGLONG)length;
}

void __attribute__((thiscall)) MfcStdioFileFlush(MfcStdioFile *file) {
    if (file->stream && fflush(file->stream) != 0)
        stdio_throw(file, file_disk_full);
}

void __attribute__((thiscall)) MfcStdioFileClose(MfcStdioFile *file) {
    const int error = file->stream ? fclose(file->stream) : 0;
    file->base.handle = INVALID_HANDLE_VALUE;
    file->base.close_on_delete = FALSE;
    file->stream = NULL;
    if (error != 0)
        stdio_throw(file, file_disk_full);
}

void __attribute__((thiscall)) MfcStdioFileAbort(MfcStdioFile *file) {
    if (file->stream && file->base.close_on_delete)
        fclose(file->stream);
    file->base.handle = INVALID_HANDLE_VALUE;
    file->stream = NULL;
    file->base.close_on_delete = FALSE;
}

void __attribute__((thiscall)) MfcStdioFileDestruct(MfcStdioFile *file) {
    file->base.vtable = &stdio_file_vtable.base;
    if (file->stream && file->base.close_on_delete)
        destructor_close(&file->base);
    MfcFileDestruct(&file->base);
}

static void *__attribute__((thiscall)) stdio_file_destroy(MfcStdioFile *file, UINT flags) {
    return object_delete(file, flags, (MfcObjectDestructor)MfcStdioFileDestruct, sizeof(MfcStdioFile));
}

static const MfcStdioFileVtable stdio_file_vtable = {
    {MFC_SLOT(MfcClassCStdioFile), MFC_SLOT(stdio_file_destroy), MFC_SLOT(MfcDefault_ret_4),
     MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4), (void *)MfcStdioFileGetPosition, MfcFileGetFileName,
     MfcFileGetFileTitle, MfcFileGetFilePath, MfcFileSetFilePath, MfcFileOpenTransacted, (void *)MfcStdioFileOpen,
     (void *)MfcMemFileDuplicate, (void *)MfcStdioFileSeek, MfcFileSetLength, (void *)MfcStdioFileGetLength,
     (void *)MfcStdioFileRead, (void *)MfcStdioFileWrite, (void *)MfcMemFileLockRange, (void *)MfcMemFileLockRange,
     (void *)MfcStdioFileAbort, (void *)MfcStdioFileFlush, (void *)MfcStdioFileClose, MfcFileGetBufferPtr},
    MfcStdioFileWriteString, MfcStdioFileReadString, MfcStdioFileReadBuffer,
};

// ---- CArchive ----

MfcArray *__attribute__((thiscall)) MfcPtrArrayConstruct(MfcArray *array);
MfcArray *__attribute__((thiscall)) MfcDWordArrayConstruct(MfcArray *array);
MfcMap *__attribute__((thiscall)) MfcMapPtrToPtrConstruct(MfcMap *map, INT_PTR block_size);

static BOOL archive_loading(const MfcArchive *archive) { return (archive->mode & 1) != 0; }

static void __attribute__((noreturn)) archive_throw(MfcArchive *archive, int cause) {
    AfxThrowArchiveException(cause, archive->file_name.characters);
}

MfcArchive *__attribute__((thiscall)) MfcArchiveConstruct(MfcArchive *archive, MfcFile *file, UINT mode,
                                                         int buffer_size, void *buffer) {
    MfcStringInit(&archive->file_name);
    if (!file)
        AfxThrowInvalidArgException();
    MfcString path;
    file->vtable->get_file_path(file, &path);
    string_assign(&archive->file_name, &path, string_wide);
    MfcStringDestroy(&path);
    archive->object_schema = UINT_MAX;
    archive->mode = mode;
    archive->file = file;
    archive->schema_map = NULL;
    archive->map = NULL;
    archive->document = NULL;
    archive->force_flat = TRUE;
    archive->grow_size = archive_loading(archive) ? 64 : 16;
    archive->direct_buffer = FALSE;
    archive->hash_size = 137;
    archive->start = buffer;
    archive->user_buffer = TRUE;
    archive->blocking = file->vtable->get_buffer_ptr(file, buffer_check, 0, NULL, NULL) & buffer_blocking;
    if (buffer_size < 128) {
        archive->buffer_size = 128;
        archive->start = NULL;
    } else {
        archive->buffer_size = buffer_size;
    }
    int initial = archive->buffer_size;
    if (!archive->start) {
        archive->direct_buffer = file->vtable->get_buffer_ptr(file, buffer_check, 0, NULL, NULL) & buffer_direct;
        if (!archive->direct_buffer) {
            archive->start = MfcOperatorNew((size_t)archive->buffer_size);
            if (!archive->start)
                AfxThrowMemoryException();
            archive->user_buffer = FALSE;
        } else {
            initial = 0; // 第一次 FillBuffer／Flush 由 CFile 提供緩衝。
        }
    }
    archive->max = archive->start + initial;
    archive->current = archive_loading(archive) ? archive->max : archive->start;
    return archive;
}

void __attribute__((thiscall)) MfcArchiveAbort(MfcArchive *archive) {
    archive->file = NULL;
    if (!archive->user_buffer) {
        MfcOperatorDelete(archive->start);
        archive->start = archive->current = NULL;
    }
    object_release(archive->map);
    archive->map = NULL;
    if (archive->schema_map) {
        void *types = NULL;
        if (MfcPointerMapLookup(archive->schema_map, (void *)1, &types))
            object_release(types);
        object_release(archive->schema_map);
        archive->schema_map = NULL;
    }
}

void __attribute__((thiscall)) MfcArchiveFlush(MfcArchive *archive) {
    MfcFile *file = archive->file;
    if (archive_loading(archive)) {
        if (archive->max != archive->current)
            file->vtable->seek(file, -(LONGLONG)(archive->max - archive->current), FILE_CURRENT);
        archive->current = archive->max;
        return;
    }
    if (!archive->direct_buffer) {
        if (archive->current != archive->start)
            file->vtable->write(file, archive->start, (UINT)(archive->current - archive->start));
    } else {
        if (archive->current != archive->start)
            file->vtable->get_buffer_ptr(file, buffer_commit, (UINT)(archive->current - archive->start), NULL, NULL);
        file->vtable->get_buffer_ptr(file, buffer_write, (UINT)archive->buffer_size, (void **)&archive->start,
                                     (void **)&archive->max);
    }
    archive->current = archive->start;
}

void __attribute__((thiscall)) MfcArchiveClose(MfcArchive *archive) {
    MfcArchiveFlush(archive);
    archive->file = NULL;
}

void __attribute__((thiscall)) MfcArchiveDestruct(MfcArchive *archive) {
    if (archive->file && !(archive->mode & 2))
        MfcArchiveClose(archive);
    MfcArchiveAbort(archive);
    MfcStringDestroy(&archive->file_name);
}

void __attribute__((thiscall)) MfcArchiveFillBuffer(MfcArchive *archive, UINT needed) {
    if (!archive_loading(archive))
        archive_throw(archive, archive_write_only);
    MfcFile *file = archive->file;
    const UINT unused = (UINT)(archive->max - archive->current);
    const ULONG total = (ULONG)needed + unused;
    if (!archive->direct_buffer) {
        if (archive->current > archive->start) {
            if ((int)unused > 0) {
                mfc_move(archive->start, archive->current, unused);
                archive->current = archive->start;
                archive->max = archive->start + unused;
            }
            UINT read = unused;
            UINT left = archive->blocking ? needed : (UINT)archive->buffer_size - unused;
            BYTE *target = archive->start + unused;
            UINT bytes;
            do {
                bytes = file->vtable->read(file, target, left);
                target += bytes;
                read += bytes;
                left -= bytes;
            } while (bytes > 0 && left > 0 && read < total);
            archive->current = archive->start;
            archive->max = archive->start + read;
        }
    } else {
        if (unused)
            file->vtable->seek(file, -(LONGLONG)unused, FILE_CURRENT);
        file->vtable->get_buffer_ptr(file, buffer_read, (UINT)archive->buffer_size, (void **)&archive->start,
                                     (void **)&archive->max);
        archive->current = archive->start;
    }
    if ((ULONG)(archive->max - archive->current) < total)
        AfxThrowArchiveException(archive_end_of_file, NULL);
}

UINT __attribute__((thiscall)) MfcArchiveRead(MfcArchive *archive, void *buffer, UINT count) {
    if (count == 0 || !buffer)
        return 0;
    if (!archive_loading(archive))
        archive_throw(archive, archive_write_only);
    MfcFile *file = archive->file;
    BYTE *target = buffer;
    UINT remaining = count;
    UINT take = remaining < (UINT)(archive->max - archive->current) ? remaining : (UINT)(archive->max - archive->current);
    mfc_move(target, archive->current, take);
    archive->current += take;
    target += take;
    remaining -= take;
    if (remaining) {
        const UINT whole = remaining - remaining % (UINT)archive->buffer_size;
        UINT read = 0, left = whole, bytes;
        if (left)
            do {
                bytes = file->vtable->read(file, target, left);
                target += bytes;
                read += bytes;
                left -= bytes;
            } while (bytes > 0 && left > 0);
        remaining -= read;
        if (remaining > 0 && read == whole) {
            if (!archive->direct_buffer) {
                UINT last_left = archive->blocking ? remaining
                                 : (remaining > (UINT)archive->buffer_size ? remaining : (UINT)archive->buffer_size);
                BYTE *fill = archive->start;
                read = 0;
                do {
                    bytes = file->vtable->read(file, fill, last_left);
                    fill += bytes;
                    read += bytes;
                    last_left -= bytes;
                } while (bytes > 0 && last_left > 0 && read < remaining);
                archive->current = archive->start;
                archive->max = archive->start + read;
            } else {
                file->vtable->get_buffer_ptr(file, buffer_read, (UINT)archive->buffer_size, (void **)&archive->start,
                                             (void **)&archive->max);
                archive->current = archive->start;
            }
            take = remaining < (UINT)(archive->max - archive->current) ? remaining
                                                                       : (UINT)(archive->max - archive->current);
            mfc_move(target, archive->current, take);
            archive->current += take;
            remaining -= take;
        }
    }
    return count - remaining;
}

void __attribute__((thiscall)) MfcArchiveWrite(MfcArchive *archive, const void *buffer, UINT count) {
    if (count == 0)
        return;
    if (!buffer)
        AfxThrowInvalidArgException();
    if (archive_loading(archive))
        archive_throw(archive, archive_read_only);
    const BYTE *source = buffer;
    UINT take = count < (UINT)(archive->max - archive->current) ? count : (UINT)(archive->max - archive->current);
    mfc_move(archive->current, source, take);
    archive->current += take;
    source += take;
    count -= take;
    if (count > 0) {
        MfcArchiveFlush(archive);
        const UINT whole = count - count % (UINT)archive->buffer_size;
        archive->file->vtable->write(archive->file, source, whole);
        source += whole;
        count -= whole;
        if (archive->direct_buffer) {
            archive->file->vtable->get_buffer_ptr(archive->file, buffer_write, (UINT)archive->buffer_size,
                                                  (void **)&archive->start, (void **)&archive->max);
            archive->current = archive->start;
        }
        if (count >= (UINT)archive->buffer_size || archive->current != archive->start)
            AfxThrowInvalidArgException();
        mfc_move(archive->current, source, count);
        archive->current += count;
    }
}

// 與客體 inline operator<<／>> 相同的緩衝行為。
static void archive_store(MfcArchive *archive, const void *value, UINT size) {
    if (archive_loading(archive))
        archive_throw(archive, archive_read_only);
    if ((UINT)(archive->max - archive->current) < size)
        MfcArchiveFlush(archive);
    mfc_move(archive->current, value, size);
    archive->current += size;
}

static void archive_load(MfcArchive *archive, void *value, UINT size) {
    if (!archive_loading(archive))
        archive_throw(archive, archive_write_only);
    if ((UINT)(archive->max - archive->current) < size)
        MfcArchiveFillBuffer(archive, size - (UINT)(archive->max - archive->current));
    mfc_move(value, archive->current, size);
    archive->current += size;
}

static void archive_store_word(MfcArchive *archive, WORD value) { archive_store(archive, &value, sizeof(value)); }
static void archive_store_dword(MfcArchive *archive, DWORD value) { archive_store(archive, &value, sizeof(value)); }
static WORD archive_load_word(MfcArchive *archive) {
    WORD value;
    archive_load(archive, &value, sizeof(value));
    return value;
}
static DWORD archive_load_dword(MfcArchive *archive) {
    DWORD value;
    archive_load(archive, &value, sizeof(value));
    return value;
}

void __attribute__((thiscall)) MfcArchiveWriteCount(MfcArchive *archive, DWORD_PTR count) {
    if (count < 0xffff) {
        archive_store_word(archive, (WORD)count);
    } else {
        archive_store_word(archive, 0xffff);
        archive_store_dword(archive, (DWORD)count);
    }
}

DWORD_PTR __attribute__((thiscall)) MfcArchiveReadCount(MfcArchive *archive) {
    const WORD count = archive_load_word(archive);
    return count != 0xffff ? count : archive_load_dword(archive);
}

UINT __attribute__((thiscall)) MfcArchiveGetObjectSchema(MfcArchive *archive) {
    const UINT schema = archive->object_schema;
    archive->object_schema = UINT_MAX;
    return schema;
}

void __attribute__((thiscall)) MfcArchiveCheckCount(MfcArchive *archive) {
    if (archive->map_count >= ARCHIVE_MAX_MAP_COUNT)
        archive_throw(archive, archive_bad_index);
}

// 載入陣列各項目的型別（類別或物件）存在 schema map 鍵 1，與 MFC 14 相同。
static MfcArray *archive_load_types(MfcArchive *archive) {
    if (!archive->schema_map)
        archive->schema_map = MfcMapPtrToPtrConstruct(mfc_allocate(sizeof(MfcMap)), 10);
    void **slot = MfcPointerMapAt(archive->schema_map, (void *)1);
    if (!*slot)
        *slot = MfcDWordArrayConstruct(mfc_allocate(sizeof(MfcArray)));
    return *slot;
}

void __attribute__((thiscall)) MfcArchiveEnsureSchemaMapExists(MfcArchive *archive, MfcArray **types) {
    if (!archive->schema_map)
        archive->schema_map = MfcMapPtrToPtrConstruct(mfc_allocate(sizeof(MfcMap)), 10);
    if (types)
        *types = archive_load_types(archive);
}

static DWORD archive_load_type(MfcArchive *archive, DWORD index) {
    void *types = NULL;
    if (!archive->schema_map || !MfcPointerMapLookup(archive->schema_map, (void *)1, &types) || !types)
        return load_type_undefined;
    const MfcArray *array = types;
    return (INT_PTR)index < array->size ? ((const DWORD *)array->data)[index] : load_type_undefined;
}

static void archive_insert_loaded(MfcArchive *archive, const void *item, DWORD type) {
    MfcArchiveCheckCount(archive);
    MfcDWordArrayInsertAt(archive->map, (INT_PTR)archive->map_count, (DWORD)(UINT_PTR)item, 1);
    MfcDWordArrayInsertAt(archive_load_types(archive), (INT_PTR)archive->map_count, type, 1);
    ++archive->map_count;
}

void __attribute__((thiscall)) MfcArchiveMapObject(MfcArchive *archive, const void *object) {
    if (!archive_loading(archive)) {
        if (!archive->map) {
            MfcMap *map = MfcMapPtrToPtrConstruct(mfc_allocate(sizeof(MfcMap)), archive->grow_size);
            archive->map = map;
            MfcMapInitHashTable(map, (UINT)archive->hash_size, TRUE);
            *MfcPointerMapAt(map, NULL) = NULL;
            archive->map_count = 1;
        }
        if (object) {
            MfcArchiveCheckCount(archive);
            *MfcPointerMapAt(archive->map, (void *)object) = (void *)(UINT_PTR)archive->map_count++;
        }
        return;
    }
    if (!archive->map) {
        MfcArray *array = MfcPtrArrayConstruct(mfc_allocate(sizeof(MfcArray)));
        archive->map = array;
        MfcDWordArraySetSize(array, 1, archive->grow_size);
        ((void **)array->data)[0] = NULL;
        archive->map_count = 1;
        MfcArray *types = archive_load_types(archive);
        MfcDWordArraySetSize(types, 1, archive->grow_size);
        ((DWORD *)types->data)[0] = load_type_undefined;
    }
    if (object)
        archive_insert_loaded(archive, object, load_type_object);
}

void __attribute__((thiscall)) MfcRuntimeClassStore(const MfcRuntimeClass *runtime, MfcArchive *archive) {
    const WORD length = (WORD)string_length(runtime->name, string_ansi);
    archive_store_word(archive, (WORD)runtime->schema);
    archive_store_word(archive, length);
    MfcArchiveWrite(archive, runtime->name, length);
}

const MfcRuntimeClass *WINAPI MfcRuntimeClassLoad(MfcArchive *archive, UINT *schema) {
    if (!schema)
        return NULL;
    char name[64];
    *schema = archive_load_word(archive);
    const WORD length = archive_load_word(archive);
    if (length >= sizeof(name) || MfcArchiveRead(archive, name, length) != length)
        return NULL;
    name[length] = 0;
    return MfcRuntimeClassFromNameA(name);
}

void __attribute__((thiscall)) MfcArchiveWriteClass(MfcArchive *archive, const MfcRuntimeClass *runtime) {
    if (!runtime)
        AfxThrowInvalidArgException();
    if (archive_loading(archive))
        archive_throw(archive, archive_generic);
    if (runtime->schema == 0xffff)
        AfxThrowNotSupportedException();
    MfcArchiveMapObject(archive, NULL);
    const DWORD index = (DWORD)(UINT_PTR)*MfcPointerMapAt(archive->map, (void *)runtime);
    if (index) {
        if (index < archive_big_object_tag) {
            archive_store_word(archive, (WORD)(archive_class_tag | index));
        } else {
            archive_store_word(archive, archive_big_object_tag);
            archive_store_dword(archive, ARCHIVE_BIG_CLASS_TAG | index);
        }
        return;
    }
    archive_store_word(archive, archive_new_class_tag);
    MfcRuntimeClassStore(runtime, archive);
    MfcArchiveCheckCount(archive);
    *MfcPointerMapAt(archive->map, (void *)runtime) = (void *)(UINT_PTR)archive->map_count++;
}

const MfcRuntimeClass *__attribute__((thiscall)) MfcArchiveReadClass(MfcArchive *archive, const MfcRuntimeClass *wanted,
                                                                     UINT *schema_out, DWORD *tag_out) {
    if (!archive_loading(archive))
        archive_throw(archive, archive_generic);
    if (wanted && wanted->schema == 0xffff)
        AfxThrowNotSupportedException();
    MfcArchiveMapObject(archive, NULL);
    const WORD word = archive_load_word(archive);
    const DWORD tag = word == archive_big_object_tag
                          ? archive_load_dword(archive)
                          : ((DWORD)(word & archive_class_tag) << 16) | (word & ~archive_class_tag);
    if (!(tag & ARCHIVE_BIG_CLASS_TAG)) {
        if (!tag_out)
            archive_throw(archive, archive_bad_index);
        *tag_out = tag;
        return NULL;
    }
    const MfcRuntimeClass *runtime;
    UINT schema;
    MfcArray *loaded = archive->map;
    if (word == archive_new_class_tag) {
        runtime = MfcRuntimeClassLoad(archive, &schema);
        if (!runtime)
            archive_throw(archive, archive_bad_class);
        if ((runtime->schema & ~MFC_VERSIONABLE_SCHEMA) != schema) {
            if (!(runtime->schema & MFC_VERSIONABLE_SCHEMA))
                archive_throw(archive, archive_bad_schema);
            archive_load_types(archive);
            *MfcPointerMapAt(archive->schema_map, (void *)runtime) = (void *)(UINT_PTR)schema;
        }
        archive_insert_loaded(archive, runtime, load_type_class);
    } else {
        const DWORD index = tag & ~ARCHIVE_BIG_CLASS_TAG;
        if (index == 0 || (INT_PTR)index > loaded->size - 1 || archive_load_type(archive, index) == load_type_object)
            archive_throw(archive, archive_bad_index);
        runtime = ((const MfcRuntimeClass **)loaded->data)[index];
        void *stored = NULL;
        if (archive->schema_map && MfcPointerMapLookup(archive->schema_map, (void *)runtime, &stored))
            schema = (UINT)(UINT_PTR)stored;
        else
            schema = runtime->schema & ~MFC_VERSIONABLE_SCHEMA;
    }
    if (wanted && !MfcClassIsDerivedFrom(runtime, wanted))
        archive_throw(archive, archive_bad_class);
    if (schema_out)
        *schema_out = schema;
    else
        archive->object_schema = schema;
    if (tag_out)
        *tag_out = tag;
    return runtime;
}

void __attribute__((thiscall)) MfcArchiveSerializeClass(MfcArchive *archive, const MfcRuntimeClass *runtime) {
    if (archive_loading(archive))
        MfcArchiveReadClass(archive, runtime, NULL, NULL);
    else
        MfcArchiveWriteClass(archive, runtime);
}

void __attribute__((thiscall)) MfcArchiveWriteObject(MfcArchive *archive, const void *object) {
    if (archive_loading(archive))
        archive_throw(archive, archive_read_only);
    MfcArchiveMapObject(archive, NULL);
    if (!object) {
        archive_store_word(archive, archive_null_tag);
        return;
    }
    const DWORD index = (DWORD)(UINT_PTR)*MfcPointerMapAt(archive->map, (void *)object);
    if (index) {
        if (index < archive_big_object_tag) {
            archive_store_word(archive, (WORD)index);
        } else {
            archive_store_word(archive, archive_big_object_tag);
            archive_store_dword(archive, index);
        }
        return;
    }
    typedef const MfcRuntimeClass *(__attribute__((thiscall)) *RuntimeClassMethod)(const void *);
    const MfcRuntimeClass *runtime = ((RuntimeClassMethod)(*(const MfcSlot *const *)object)[0])(object);
    MfcArchiveWriteClass(archive, runtime);
    MfcArchiveCheckCount(archive);
    *MfcPointerMapAt(archive->map, (void *)object) = (void *)(UINT_PTR)archive->map_count++;
    object_serialize((void *)object, archive);
}

typedef struct MfcReadObjectCall { MfcArchive *archive; void *object; UINT schema; } MfcReadObjectCall;

static void read_object_serialize(void *context) {
    MfcReadObjectCall *call = context;
    const UINT saved = call->archive->object_schema;
    call->archive->object_schema = call->schema;
    object_serialize(call->object, call->archive);
    call->archive->object_schema = saved;
}

void *__attribute__((thiscall)) MfcArchiveReadObject(MfcArchive *archive, const MfcRuntimeClass *wanted) {
    if (!archive_loading(archive))
        archive_throw(archive, archive_write_only);
    UINT schema = 0;
    DWORD tag = 0;
    const MfcRuntimeClass *runtime = MfcArchiveReadClass(archive, wanted, &schema, &tag);
    if (!runtime) {
        MfcArray *loaded = archive->map;
        if ((INT_PTR)tag > loaded->size - 1 || archive_load_type(archive, tag) == load_type_class)
            archive_throw(archive, archive_bad_index);
        void *object = ((void **)loaded->data)[tag];
        if (object && wanted && !MfcObjectIsKindOf(object, wanted))
            archive_throw(archive, archive_bad_class);
        return object;
    }
    void *object = MfcRuntimeClassCreateObject(runtime);
    if (!object)
        AfxThrowMemoryException();
    MfcReadObjectCall call = {archive, object, schema};
    const void *info = NULL;
    MfcException *exception = NULL;
    archive_insert_loaded(archive, object, load_type_object);
    exception = mfc_call_guarded(read_object_serialize, &call, &info);
    if (exception) {
        // MFC 在 Serialize 失敗時刪除新物件並重新擲出。
        object_release(object);
        mfc_rethrow(exception, info);
    }
    return object;
}

void __attribute__((thiscall)) MfcArchiveWriteString(MfcArchive *archive, const WCHAR *text) {
    if (!text)
        AfxThrowInvalidArgException();
    MfcArchiveWrite(archive, text, (UINT)string_length(text, string_wide) * sizeof(WCHAR));
}

typedef struct MfcReadLineCall { MfcArchive *archive; WCHAR *buffer; UINT max; int stop, read; } MfcReadLineCall;

static void read_line_units(void *context) {
    MfcReadLineCall *call = context;
    while (call->read < call->stop) {
        WCHAR unit = archive_load_word(call->archive);
        if (unit == '\n' || unit == '\r') {
            if (unit == '\r')
                unit = archive_load_word(call->archive);
            if ((int)call->max != call->stop)
                call->buffer[call->read++] = unit;
            break;
        }
        call->buffer[call->read++] = unit;
    }
}

WCHAR *__attribute__((thiscall)) MfcArchiveReadStringBuffer(MfcArchive *archive, WCHAR *buffer, UINT max) {
    if (!buffer)
        return NULL;
    // 負的 nMax 代表保留換行字元。
    MfcReadLineCall call = {archive, buffer, max, (int)max < 0 ? -(int)max : (int)max, 0};
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(read_line_units, &call, &info);
    if (exception) {
        if (MfcObjectIsKindOf(exception, &mfc_class_CArchiveException) &&
            ((MfcArchiveException *)exception)->cause == archive_end_of_file) {
            MfcExceptionDelete(exception);
            if (call.read == 0)
                return NULL;
        } else {
            mfc_rethrow(exception, info);
        }
    }
    buffer[call.read] = 0;
    return buffer;
}

BOOL __attribute__((thiscall)) MfcArchiveReadString(MfcArchive *archive, MfcString *string) {
    enum { chunk = 128 };
    string_empty(string, string_wide);
    WCHAR *buffer = string_prepare(string, chunk, string_wide);
    for (;;) {
        WCHAR *result = MfcArchiveReadStringBuffer(archive, buffer, (UINT)-chunk);
        string_set_length(string, string_length(string->characters, string_wide), string_wide);
        int length = 0;
        if (!result || (length = string_length(buffer, string_wide)) < chunk || buffer[length - 1] == '\n')
            break;
        const int total = string_data(string)->length;
        buffer = (WCHAR *)string_prepare(string, chunk + total, string_wide) + total;
    }
    const int length = string_data(string)->length;
    const WCHAR *text = string->characters;
    if (length && text[length - 1] == '\n') {
        string_prepare(string, length - 1, string_wide);
        string_set_length(string, length - 1, string_wide);
    }
    return length != 0;
}

// ---- CString 與時間型別的封存格式 ----

void WINAPI AfxWriteStringLength(MfcArchive *archive, UINT_PTR length, BOOL unicode) {
    if (unicode) {
        const BYTE tag = 0xff;
        archive_store(archive, &tag, 1);
        archive_store_word(archive, 0xfffe);
    }
    if (length < 255) {
        const BYTE value = (BYTE)length;
        archive_store(archive, &value, 1);
    } else {
        const BYTE tag = 0xff;
        archive_store(archive, &tag, 1);
        if (length < 0xfffe) {
            archive_store_word(archive, (WORD)length);
        } else {
            archive_store_word(archive, 0xffff);
            archive_store_dword(archive, (DWORD)length);
        }
    }
}

UINT_PTR WINAPI AfxReadStringLength(MfcArchive *archive, int *char_size) {
    BYTE byte_length;
    *char_size = sizeof(char);
    archive_load(archive, &byte_length, 1);
    if (byte_length < 0xff)
        return byte_length;
    WORD word_length = archive_load_word(archive);
    if (word_length == 0xfffe) {
        *char_size = sizeof(WCHAR);
        archive_load(archive, &byte_length, 1);
        if (byte_length < 0xff)
            return byte_length;
        word_length = archive_load_word(archive);
    }
    if (word_length < 0xffff)
        return word_length;
    const DWORD dword_length = archive_load_dword(archive);
    if (dword_length < 0xffffffffu)
        return dword_length;
    ULONGLONG long_length;
    archive_load(archive, &long_length, sizeof(long_length));
    if (long_length > INT_MAX)
        AfxThrowArchiveException(archive_generic, NULL);
    return (UINT_PTR)long_length;
}

// operator<<(CArchive&, const CStringW／CStringA&)：寬字元串前加 FF FE FF 標記。
static void archive_store_string_width(MfcArchive *archive, const MfcString *string, unsigned width) {
    const int length = string_data(string)->length;
    AfxWriteStringLength(archive, (UINT_PTR)length, width == string_wide);
    MfcArchiveWrite(archive, string->characters, (UINT)length * width);
}

static void archive_store_string(MfcArchive *archive, const MfcString *string) {
    archive_store_string_width(archive, string, string_wide);
}

// CArchive::operator>>(CStringW／CStringA&)：讀入 NUL 結尾暫存後以 operator= 指派，
// 寬度不同時依 CP_THREAD_ACP 轉換，長度止於第一個 NUL。
static void archive_load_string_width(MfcArchive *archive, MfcString *string, unsigned width) {
    int char_size;
    const UINT length = (UINT)AfxReadStringLength(archive, &char_size);
    if (length > (UINT)INT_MAX / sizeof(WCHAR))
        AfxThrowArchiveException(archive_generic, NULL);
    const unsigned stored = char_size == sizeof(char) ? string_ansi : string_wide;
    if (stored == width) {
        void *target = string_prepare(string, (int)length, width);
        if (MfcArchiveRead(archive, target, length * width) != length * width)
            AfxThrowArchiveException(archive_end_of_file, NULL);
        string_store(target, (int)length, width, 0);
        string_set_length(string, string_length(target, width), width);
        return;
    }
    void *units = mfc_allocate(((size_t)length + 1) * stored);
    if (MfcArchiveRead(archive, units, length * stored) != length * stored) {
        MfcOperatorDelete(units);
        AfxThrowArchiveException(archive_end_of_file, NULL);
    }
    string_store(units, (int)length, stored, 0);
    const int count = string_length(units, stored);
    const int converted = !count ? 0 : width == string_wide
        ? MultiByteToWideChar(CP_THREAD_ACP, 0, units, count, NULL, 0)
        : WideCharToMultiByte(CP_THREAD_ACP, 0, units, count, NULL, 0, NULL, NULL);
    if (converted <= 0) {
        string_empty(string, width);
    } else {
        void *target = string_prepare(string, converted, width);
        if (width == string_wide)
            MultiByteToWideChar(CP_THREAD_ACP, 0, units, count, target, converted);
        else
            WideCharToMultiByte(CP_THREAD_ACP, 0, units, count, target, converted, NULL, NULL);
        string_set_length(string, converted, width);
    }
    MfcOperatorDelete(units);
}

static void archive_load_string(MfcArchive *archive, MfcString *string) {
    archive_load_string_width(archive, string, string_wide);
}

static void archive_serialize_strings(MfcArchive *archive, MfcString *elements, INT_PTR count, unsigned width) {
    if (!archive_loading(archive))
        for (; count-- > 0; ++elements)
            archive_store_string_width(archive, elements, width);
    else
        for (; count-- > 0; ++elements)
            archive_load_string_width(archive, elements, width);
}

void WINAPI MfcSerializeElementsString(MfcArchive *archive, MfcString *elements, INT_PTR count) {
    archive_serialize_strings(archive, elements, count, string_wide);
}

void WINAPI MfcSerializeElementsStringA(MfcArchive *archive, MfcString *elements, INT_PTR count) {
    archive_serialize_strings(archive, elements, count, string_ansi);
}

#define MFC_TIME_MARKER 0x8000000a

MfcArchive *WINAPI MfcArchiveStoreTime(MfcArchive *archive, MfcTime time) {
    archive_store_dword(archive, MFC_TIME_MARKER);
    archive_store(archive, &time.value, sizeof(time.value));
    return archive;
}

MfcArchive *WINAPI MfcArchiveLoadTime(MfcArchive *archive, MfcTime *time) {
    const LONG marker = (LONG)archive_load_dword(archive);
    if (marker == (LONG)MFC_TIME_MARKER)
        archive_load(archive, &time->value, sizeof(time->value));
    else
        time->value = marker; // MFC 7 以前的 32 位元 time_t。
    return archive;
}

// CTimeSpan 只存 32 位元秒數：高位為正數（超出 32 位元）時 MFC 擲 CInvalidArgException，讀回時符號延伸。
MfcArchive *WINAPI MfcArchiveStoreTimeSpan(MfcArchive *archive, MfcTime span) {
    if ((LONG)(span.value >> 32) > 0)
        AfxThrowInvalidArgException();
    archive_store_dword(archive, (DWORD)span.value);
    return archive;
}

MfcArchive *WINAPI MfcArchiveLoadTimeSpan(MfcArchive *archive, MfcTime *span) {
    span->value = (LONG)archive_load_dword(archive);
    return archive;
}

typedef struct MfcOleDateTime { double value; int status; } MfcOleDateTime;
typedef struct MfcOleCurrency { CY value; int status; } MfcOleCurrency;
_Static_assert(sizeof(MfcOleDateTime) == 16 && sizeof(MfcOleCurrency) == 16, "x86 COleDateTime／COleCurrency");

MfcArchive *WINAPI MfcArchiveStoreOleDateTime(MfcArchive *archive, MfcOleDateTime date) {
    archive_store_dword(archive, (DWORD)date.status);
    archive_store(archive, &date.value, sizeof(date.value));
    return archive;
}

MfcArchive *WINAPI MfcArchiveLoadOleDateTime(MfcArchive *archive, MfcOleDateTime *date) {
    date->status = (int)archive_load_dword(archive);
    archive_load(archive, &date->value, sizeof(date->value));
    return archive;
}

MfcArchive *WINAPI MfcArchiveStoreOleCurrency(MfcArchive *archive, MfcOleCurrency currency) {
    archive_store_dword(archive, (DWORD)currency.status);
    archive_store_dword(archive, (DWORD)currency.value.Hi);
    archive_store_dword(archive, currency.value.Lo);
    return archive;
}

MfcArchive *WINAPI MfcArchiveLoadOleCurrency(MfcArchive *archive, MfcOleCurrency *currency) {
    currency->status = (int)archive_load_dword(archive);
    currency->value.Hi = (LONG)archive_load_dword(archive);
    currency->value.Lo = archive_load_dword(archive);
    return archive;
}

// IMPLEMENT_SERIAL 產生的 operator>>(CArchive&, CClass*&)：以 ReadObject 指定類別讀回。
MfcArchive *WINAPI MfcArchiveExtractObject(MfcArchive *archive, void **object, const MfcRuntimeClass *runtime) {
    *object = MfcArchiveReadObject(archive, runtime);
    return archive;
}
