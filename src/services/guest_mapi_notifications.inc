/* NOTIFICATION 的聯集欄位及內嵌 SPropValue 沿用同一套計數、深層複製與重定位。 */
static int notification_bytes(struct Walk *w, void *pointer_field, ULONG bytes)
{
    void *stored;
    BYTE *updated;
    __builtin_memcpy(&stored, pointer_field, sizeof(stored));
    if (!payload(w, stored, bytes, &updated)) return 0;
    __builtin_memcpy(pointer_field, &updated, sizeof(updated));
    return 1;
}

static int notification_text(struct Walk *w, LPTSTR *field, int wide)
{
    if (!*field) return 1;
    ULONG size;
    return string_bytes(w, *field, wide, &size) && align_payload(w, wide ? 2 : 1) &&
           notification_bytes(w, field, size);
}

static int notification_tags(struct Walk *w, LPSPropTagArray *field)
{
    if (!*field) return 1;
    BYTE *src;
    ULONG count, size;
    if (!address(w, *field, w->physical, &src) || IsBadReadPtr(src, sizeof(count))) return 0;
    __builtin_memcpy(&count, src, sizeof(count));
    if (!product(count, sizeof(ULONG), &size) || size > UINT32_MAX - sizeof(count)) return 0;
    return align_payload(w, sizeof(ULONG)) && notification_bytes(w, field, size + sizeof(count));
}

static int notification_error(struct Walk *w, ERROR_NOTIFICATION *err)
{
    if (!notification_bytes(w, &err->lpEntryID, err->cbEntryID)) return 0;
    if (!err->lpMAPIError) return 1;
    BYTE *src, *dst, *updated;
    if (!block(w, err->lpMAPIError, sizeof(MAPIERROR), 1, &src, &dst, &updated)) return 0;
    MAPIERROR error;
    __builtin_memcpy(&error, src, sizeof(error));
    int wide = (err->ulFlags & MAPI_UNICODE) != 0;
    if (!notification_text(w, &error.lpszError, wide) || !notification_text(w, &error.lpszComponent, wide)) return 0;
    if (dst) __builtin_memcpy(dst, &error, sizeof(error));
    err->lpMAPIError = (LPMAPIERROR)updated;
    return 1;
}

static int notification_properties(struct Walk *w, LPSPropValue *field, ULONG count)
{
    BYTE *src, *dst, *updated;
    ULONG bytes;
    if (!product(count, sizeof(SPropValue), &bytes) ||
        !block(w, *field, bytes, 1, &src, &dst, &updated)) return 0;
    for (ULONG i = 0; i < count; ++i) {
        SPropValue value;
        ULONG offset = i * sizeof(value);
        __builtin_memcpy(&value, src + offset, sizeof(value));
        if (!property(w, &value)) return 0;
        if (dst) __builtin_memcpy(dst + offset, &value, sizeof(value));
    }
    *field = (LPSPropValue)updated;
    return 1;
}

static int notification(struct Walk *w, NOTIFICATION *item)
{
    switch (item->ulEventType) {
    case fnevCriticalError:
        return notification_error(w, &item->info.err);
    case fnevNewMail: {
        NEWMAIL_NOTIFICATION *mail = &item->info.newmail;
        return notification_bytes(w, &mail->lpEntryID, mail->cbEntryID) &&
               notification_bytes(w, &mail->lpParentID, mail->cbParentID) &&
               notification_text(w, &mail->lpszMessageClass, (mail->ulFlags & MAPI_UNICODE) != 0);
    }
    case fnevObjectCreated: case fnevObjectDeleted: case fnevObjectModified:
    case fnevObjectMoved: case fnevObjectCopied: case fnevSearchComplete: {
        OBJECT_NOTIFICATION *obj = &item->info.obj;
        return notification_bytes(w, &obj->lpEntryID, obj->cbEntryID) &&
               notification_bytes(w, &obj->lpParentID, obj->cbParentID) &&
               notification_bytes(w, &obj->lpOldID, obj->cbOldID) &&
               notification_bytes(w, &obj->lpOldParentID, obj->cbOldParentID) &&
               notification_tags(w, &obj->lpPropTagArray);
    }
    case fnevTableModified: {
        TABLE_NOTIFICATION *tab = &item->info.tab;
        if (tab->ulTableEvent < TABLE_CHANGED || tab->ulTableEvent > TABLE_RELOAD) return 0;
        return property(w, &tab->propIndex) && property(w, &tab->propPrior) &&
               notification_properties(w, &tab->row.lpProps, tab->row.cValues);
    }
    case fnevStatusObjectModified: {
        STATUS_OBJECT_NOTIFICATION *status = &item->info.statobj;
        return notification_bytes(w, &status->lpEntryID, status->cbEntryID) &&
               notification_properties(w, &status->lpPropVals, status->cValues);
    }
    case fnevExtended:
        return notification_bytes(w, &item->info.ext.pbEventParameters, item->info.ext.cb);
    default:
        return 0;
    }
}

static int walk_notifications(struct Walk *w, int count, const NOTIFICATION *items)
{
    if (count < 0 || !product((ULONG)count, sizeof(*items), &w->used) ||
        (w->used && IsBadReadPtr(items, w->used))) return 0;
    w->source_extent = w->used;
    for (int i = 0; i < count; ++i) {
        NOTIFICATION value;
        size_t offset = (size_t)i * sizeof(value);
        __builtin_memcpy(&value, (const BYTE *)items + offset, sizeof(value));
        if (!notification(w, &value)) return 0;
        if (w->commit) __builtin_memcpy(w->output + offset, &value, sizeof(value));
    }
    return 1;
}

SCODE WINAPI ScCountNotifications(int count, LPNOTIFICATION items, ULONG *size)
{
    struct Walk w = {.op = PACKED_BYTES, .notification_layout = 1};
    if ((size && IsBadWritePtr(size, sizeof(*size))) || !walk_notifications(&w, count, items)) return E_INVALIDARG;
    if (size) *size = w.used;
    return S_OK;
}

SCODE WINAPI ScCopyNotifications(int count, LPNOTIFICATION items, void *dst, ULONG *size)
{
    ULONG bytes;
    SCODE result = ScCountNotifications(count, items, &bytes);
    if (result != S_OK || !size) return result;
    if (IsBadWritePtr(size, sizeof(*size)) || (bytes && IsBadWritePtr(dst, bytes))) return E_INVALIDARG;
    struct Walk w = {.op = COPY_VALUES, .output = dst, .commit = 1, .notification_layout = 1};
    if (!walk_notifications(&w, count, items)) return E_INVALIDARG;
    *size = w.used;
    return S_OK;
}

SCODE WINAPI ScRelocNotifications(int count, LPNOTIFICATION items, void *old_base, void *new_base, ULONG *size)
{
    struct Walk w = {.op = RELOCATE, .physical = (uintptr_t)items, .old_base = (uintptr_t)old_base,
                     .new_base = (uintptr_t)new_base, .notification_layout = 1};
    ULONG headers;
    if (count < 0 || !product((ULONG)count, sizeof(*items), &headers) ||
        (headers && IsBadWritePtr(items, headers)) || (size && IsBadWritePtr(size, sizeof(*size))) ||
        !walk_notifications(&w, count, items)) return E_INVALIDARG;
    if (old_base != new_base && w.source_extent) {
        /* 合法的通知可共用同一份屬性表或 MAPIERROR。先保存來源，第二次走訪
         * 一律讀原指標，避免先改寫的共享欄位再被加上一次位移。 */
        if (IsBadReadPtr(items, w.source_extent)) return E_INVALIDARG;
        HANDLE heap = GetProcessHeap();
        BYTE *snapshot = HeapAlloc(heap, 0, w.source_extent);
        if (!snapshot) return E_OUTOFMEMORY;
        copy_bytes(snapshot, (const BYTE *)items, w.source_extent);
        w.output = w.reloc_destination = (BYTE *)items;
        w.physical = (uintptr_t)snapshot;
        w.commit = 1;
        int ok = walk_notifications(&w, count, (const NOTIFICATION *)snapshot);
        HeapFree(heap, 0, snapshot);
        if (!ok) return E_INVALIDARG;
    }
    if (size) *size = w.used;
    return S_OK;
}
