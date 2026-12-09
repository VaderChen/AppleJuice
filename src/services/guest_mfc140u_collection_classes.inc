// 集合類別的 vtable、建構／解構、CreateObject 與 Serialize（IMPLEMENT_SERIAL／IMPLEMENT_DYNAMIC）。
// vtable 依 CObject 次序：GetRuntimeClass、deleting destructor、Serialize、AssertValid、Dump。

#define MFC_OBJECT_VTABLE(name, class_function, destroy, serialize) \
    static const MfcSlot name[] = {MFC_SLOT(class_function), MFC_SLOT(destroy), MFC_SLOT(serialize), \
                                   MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4)}

// 暫存 CString 在 C++ 會隨例外展開解構；這裡攔截後釋放再以原型別重新擲出。
static void call_with_strings(MfcGuardedCall body, void *context, MfcString *temporaries, int count) {
    for (int index = 0; index < count; ++index)
        MfcStringInit(&temporaries[index]);
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(body, context, &info);
    for (int index = 0; index < count; ++index)
        MfcStringDestroy(&temporaries[index]);
    if (exception)
        mfc_rethrow(exception, info);
}

// ---- CObList／CPtrList／CStringList ----

void __attribute__((thiscall)) MfcObListSerialize(MfcList *list, MfcArchive *archive);
void __attribute__((thiscall)) MfcStringListSerialize(MfcList *list, MfcArchive *archive);

void __attribute__((thiscall)) MfcObListDestruct(MfcList *list) { MfcObListRemoveAll(list); }
void __attribute__((thiscall)) MfcStringListDestruct(MfcList *list) { MfcStringListRemoveAll(list); }

static void *__attribute__((thiscall)) ob_list_destroy(MfcList *list, UINT flags) {
    return object_delete(list, flags, (MfcObjectDestructor)MfcObListDestruct, sizeof(MfcList));
}
static void *__attribute__((thiscall)) string_list_destroy(MfcList *list, UINT flags) {
    return object_delete(list, flags, (MfcObjectDestructor)MfcStringListDestruct, sizeof(MfcList));
}

MFC_OBJECT_VTABLE(ob_list_vtable, MfcClassCObList, ob_list_destroy, MfcObListSerialize);
MFC_OBJECT_VTABLE(ptr_list_vtable, MfcClassCPtrList, ob_list_destroy, MfcDefault_ret_4);
MFC_OBJECT_VTABLE(string_list_vtable, MfcClassCStringList, string_list_destroy, MfcStringListSerialize);

MfcList *__attribute__((thiscall)) MfcObListConstruct(MfcList *list, INT_PTR block_size) {
    return list_construct(list, ob_list_vtable, block_size);
}
MfcList *__attribute__((thiscall)) MfcPtrListConstruct(MfcList *list, INT_PTR block_size) {
    return list_construct(list, ptr_list_vtable, block_size);
}
MfcList *__attribute__((thiscall)) MfcStringListConstruct(MfcList *list, INT_PTR block_size) {
    return list_construct(list, string_list_vtable, block_size);
}

void *__cdecl MfcCObListCreateObject(void) { return MfcObListConstruct(mfc_allocate(sizeof(MfcList)), 10); }
void *__cdecl MfcCStringListCreateObject(void) {
    return MfcStringListConstruct(mfc_allocate(sizeof(MfcList)), 10);
}

void __attribute__((thiscall)) MfcObListSerialize(MfcList *list, MfcArchive *archive) {
    if (!archive_loading(archive)) {
        MfcArchiveWriteCount(archive, (DWORD_PTR)list->count);
        for (MfcListNode *node = list->head; node; node = node->next)
            MfcArchiveWriteObject(archive, node->data);
        return;
    }
    for (DWORD_PTR count = MfcArchiveReadCount(archive); count; --count)
        MfcObListAddTail(list, MfcArchiveReadObject(archive, NULL));
}

typedef struct MfcStringLoadCall { MfcArchive *archive; void *target; DWORD_PTR count; MfcString *values; } MfcStringLoadCall;

static void string_list_load(void *context) {
    MfcStringLoadCall *call = context;
    for (; call->count; --call->count) {
        archive_load_string(call->archive, &call->values[0]);
        MfcStringListAddTail(call->target, &call->values[0]);
    }
}

void __attribute__((thiscall)) MfcStringListSerialize(MfcList *list, MfcArchive *archive) {
    if (!archive_loading(archive)) {
        MfcArchiveWriteCount(archive, (DWORD_PTR)list->count);
        for (MfcListNode *node = list->head; node; node = node->next)
            archive_store_string(archive, (const MfcString *)&node->data);
        return;
    }
    MfcString value;
    MfcStringLoadCall call = {archive, list, MfcArchiveReadCount(archive), &value};
    call_with_strings(string_list_load, &call, &value, 1);
}

// ---- 陣列 ----

void __attribute__((thiscall)) MfcDWordArraySerialize(MfcArray *array, MfcArchive *archive);
void __attribute__((thiscall)) MfcWordArraySerialize(MfcArray *array, MfcArchive *archive);
void __attribute__((thiscall)) MfcByteArraySerialize(MfcArray *array, MfcArchive *archive);
void __attribute__((thiscall)) MfcObArraySerialize(MfcArray *array, MfcArchive *archive);
void __attribute__((thiscall)) MfcStringArraySerialize(MfcArray *array, MfcArchive *archive);

// delete[] (BYTE*)m_pData；元素不需解構。
void __attribute__((thiscall)) MfcPlainArrayDestruct(MfcArray *array) { mfc_release(array->data); }
void __attribute__((thiscall)) MfcStringArrayDestruct(MfcArray *array) {
    array_destroy_strings(array->data, array->size);
    mfc_release(array->data);
}

static void *__attribute__((thiscall)) plain_array_destroy(MfcArray *array, UINT flags) {
    return object_delete(array, flags, (MfcObjectDestructor)MfcPlainArrayDestruct, sizeof(MfcArray));
}
static void *__attribute__((thiscall)) string_array_destroy(MfcArray *array, UINT flags) {
    return object_delete(array, flags, (MfcObjectDestructor)MfcStringArrayDestruct, sizeof(MfcArray));
}

MFC_OBJECT_VTABLE(dword_array_vtable, MfcClassCDWordArray, plain_array_destroy, MfcDWordArraySerialize);
MFC_OBJECT_VTABLE(word_array_vtable, MfcClassCWordArray, plain_array_destroy, MfcWordArraySerialize);
MFC_OBJECT_VTABLE(byte_array_vtable, MfcClassCByteArray, plain_array_destroy, MfcByteArraySerialize);
MFC_OBJECT_VTABLE(ob_array_vtable, MfcClassCObArray, plain_array_destroy, MfcObArraySerialize);
MFC_OBJECT_VTABLE(ptr_array_vtable, MfcClassCPtrArray, plain_array_destroy, MfcDefault_ret_4);
MFC_OBJECT_VTABLE(uint_array_vtable, MfcClassCUIntArray, plain_array_destroy, MfcDefault_ret_4);
MFC_OBJECT_VTABLE(string_array_vtable, MfcClassCStringArray, string_array_destroy, MfcStringArraySerialize);

static MfcArray *array_construct(MfcArray *array, const void *vtable) {
    *array = (MfcArray){.vtable = vtable};
    return array;
}

MfcArray *__attribute__((thiscall)) MfcDWordArrayConstruct(MfcArray *array) { return array_construct(array, dword_array_vtable); }
MfcArray *__attribute__((thiscall)) MfcWordArrayConstruct(MfcArray *array) { return array_construct(array, word_array_vtable); }
MfcArray *__attribute__((thiscall)) MfcByteArrayConstruct(MfcArray *array) { return array_construct(array, byte_array_vtable); }
MfcArray *__attribute__((thiscall)) MfcObArrayConstruct(MfcArray *array) { return array_construct(array, ob_array_vtable); }
MfcArray *__attribute__((thiscall)) MfcPtrArrayConstruct(MfcArray *array) { return array_construct(array, ptr_array_vtable); }
MfcArray *__attribute__((thiscall)) MfcUIntArrayConstruct(MfcArray *array) { return array_construct(array, uint_array_vtable); }
MfcArray *__attribute__((thiscall)) MfcStringArrayConstruct(MfcArray *array) {
    return array_construct(array, string_array_vtable);
}

void *__cdecl MfcCDWordArrayCreateObject(void) { return MfcDWordArrayConstruct(mfc_allocate(sizeof(MfcArray))); }
void *__cdecl MfcCWordArrayCreateObject(void) { return MfcWordArrayConstruct(mfc_allocate(sizeof(MfcArray))); }
void *__cdecl MfcCByteArrayCreateObject(void) { return MfcByteArrayConstruct(mfc_allocate(sizeof(MfcArray))); }
void *__cdecl MfcCObArrayCreateObject(void) { return MfcObArrayConstruct(mfc_allocate(sizeof(MfcArray))); }
void *__cdecl MfcCStringArrayCreateObject(void) { return MfcStringArrayConstruct(mfc_allocate(sizeof(MfcArray))); }

// WriteCount 後整塊寫出元素；讀回時先 SetSize(count) 再整塊讀入（x86 不需位元組交換）。
static void plain_array_serialize(MfcArray *array, MfcArchive *archive, size_t element) {
    if (!archive_loading(archive)) {
        MfcArchiveWriteCount(archive, (DWORD_PTR)array->size);
        MfcArchiveWrite(archive, array->data, (UINT)((size_t)array->size * element));
        return;
    }
    array_set_size(array, (INT_PTR)MfcArchiveReadCount(archive), -1, element, array_plain);
    MfcArchiveRead(archive, array->data, (UINT)((size_t)array->size * element));
}

void __attribute__((thiscall)) MfcDWordArraySerialize(MfcArray *array, MfcArchive *archive) {
    plain_array_serialize(array, archive, sizeof(DWORD));
}
void __attribute__((thiscall)) MfcWordArraySerialize(MfcArray *array, MfcArchive *archive) {
    plain_array_serialize(array, archive, sizeof(WORD));
}
void __attribute__((thiscall)) MfcByteArraySerialize(MfcArray *array, MfcArchive *archive) {
    plain_array_serialize(array, archive, sizeof(BYTE));
}

void __attribute__((thiscall)) MfcObArraySerialize(MfcArray *array, MfcArchive *archive) {
    if (!archive_loading(archive)) {
        MfcArchiveWriteCount(archive, (DWORD_PTR)array->size);
        for (INT_PTR index = 0; index < array->size; ++index)
            MfcArchiveWriteObject(archive, ((void **)array->data)[index]);
        return;
    }
    array_set_size(array, (INT_PTR)MfcArchiveReadCount(archive), -1, sizeof(void *), array_plain);
    for (INT_PTR index = 0; index < array->size; ++index)
        ((void **)array->data)[index] = MfcArchiveReadObject(archive, NULL);
}

void __attribute__((thiscall)) MfcStringArraySerialize(MfcArray *array, MfcArchive *archive) {
    if (!archive_loading(archive)) {
        MfcArchiveWriteCount(archive, (DWORD_PTR)array->size);
        for (INT_PTR index = 0; index < array->size; ++index)
            archive_store_string(archive, string_array_at(array, index));
        return;
    }
    array_set_size(array, (INT_PTR)MfcArchiveReadCount(archive), -1, sizeof(MfcString), array_string);
    for (INT_PTR index = 0; index < array->size; ++index)
        archive_load_string(archive, string_array_at(array, index));
}

// ---- 雜湊對應 ----

void __attribute__((thiscall)) MfcMapStringToObSerialize(MfcMap *map, MfcArchive *archive);
void __attribute__((thiscall)) MfcMapStringToStringSerialize(MfcMap *map, MfcArchive *archive);
void __attribute__((thiscall)) MfcMapWordToObSerialize(MfcMap *map, MfcArchive *archive);

void __attribute__((thiscall)) MfcStringMapDestruct(MfcMap *map) { MfcStringMapRemoveAll(map); }
void __attribute__((thiscall)) MfcStringStringMapDestruct(MfcMap *map) { MfcStringStringMapRemoveAll(map); }
void __attribute__((thiscall)) MfcScalarMapDestruct(MfcMap *map) { MfcScalarMapRemoveAll(map); }

static void *__attribute__((thiscall)) string_map_destroy(MfcMap *map, UINT flags) {
    return object_delete(map, flags, (MfcObjectDestructor)MfcStringMapDestruct, sizeof(MfcMap));
}
static void *__attribute__((thiscall)) string_string_map_destroy(MfcMap *map, UINT flags) {
    return object_delete(map, flags, (MfcObjectDestructor)MfcStringStringMapDestruct, sizeof(MfcMap));
}
static void *__attribute__((thiscall)) scalar_map_destroy(MfcMap *map, UINT flags) {
    return object_delete(map, flags, (MfcObjectDestructor)MfcScalarMapDestruct, sizeof(MfcMap));
}

MFC_OBJECT_VTABLE(map_string_to_ptr_vtable, MfcClassCMapStringToPtr, string_map_destroy, MfcDefault_ret_4);
MFC_OBJECT_VTABLE(map_string_to_ob_vtable, MfcClassCMapStringToOb, string_map_destroy, MfcMapStringToObSerialize);
MFC_OBJECT_VTABLE(map_string_to_string_vtable, MfcClassCMapStringToString, string_string_map_destroy,
                  MfcMapStringToStringSerialize);
MFC_OBJECT_VTABLE(map_ptr_to_ptr_vtable, MfcClassCMapPtrToPtr, scalar_map_destroy, MfcDefault_ret_4);
MFC_OBJECT_VTABLE(map_ptr_to_word_vtable, MfcClassCMapPtrToWord, scalar_map_destroy, MfcDefault_ret_4);
MFC_OBJECT_VTABLE(map_word_to_ptr_vtable, MfcClassCMapWordToPtr, scalar_map_destroy, MfcDefault_ret_4);
MFC_OBJECT_VTABLE(map_word_to_ob_vtable, MfcClassCMapWordToOb, scalar_map_destroy, MfcMapWordToObSerialize);

#define MFC_MAP_CONSTRUCT(Name, vtable)                                                    \
    MfcMap *__attribute__((thiscall)) Mfc##Name##Construct(MfcMap *map, INT_PTR block_size) { \
        return map_construct(map, vtable, block_size);                                     \
    }
MFC_MAP_CONSTRUCT(MapStringToPtr, map_string_to_ptr_vtable)
MFC_MAP_CONSTRUCT(MapStringToOb, map_string_to_ob_vtable)
MFC_MAP_CONSTRUCT(MapStringToString, map_string_to_string_vtable)
MFC_MAP_CONSTRUCT(MapPtrToPtr, map_ptr_to_ptr_vtable)
MFC_MAP_CONSTRUCT(MapPtrToWord, map_ptr_to_word_vtable)
MFC_MAP_CONSTRUCT(MapWordToPtr, map_word_to_ptr_vtable)
MFC_MAP_CONSTRUCT(MapWordToOb, map_word_to_ob_vtable)
#undef MFC_MAP_CONSTRUCT

void *__cdecl MfcCMapStringToObCreateObject(void) { return MfcMapStringToObConstruct(mfc_allocate(sizeof(MfcMap)), 10); }
void *__cdecl MfcCMapStringToStringCreateObject(void) {
    return MfcMapStringToStringConstruct(mfc_allocate(sizeof(MfcMap)), 10);
}
void *__cdecl MfcCMapWordToObCreateObject(void) { return MfcMapWordToObConstruct(mfc_allocate(sizeof(MfcMap)), 10); }

// 儲存依雜湊表順序走訪（與 MFC 相同），讀回以 SetAt 重新插入。
void __attribute__((thiscall)) MfcMapStringToObSerialize(MfcMap *map, MfcArchive *archive);

static void map_string_to_ob_load(void *context) {
    MfcStringLoadCall *call = context;
    for (; call->count; --call->count) {
        archive_load_string(call->archive, &call->values[0]);
        void *value = MfcArchiveReadObject(call->archive, NULL);
        MfcStringMapSetAt(call->target, call->values[0].characters, value);
    }
}

void __attribute__((thiscall)) MfcMapStringToObSerialize(MfcMap *map, MfcArchive *archive) {
    if (!archive_loading(archive)) {
        MfcArchiveWriteCount(archive, (DWORD_PTR)map->count);
        for (UINT bucket = 0; map->count && map->table && bucket < map->table_size; ++bucket)
            for (MfcStringAssoc *assoc = map->table[bucket]; assoc; assoc = assoc->next) {
                archive_store_string(archive, &assoc->key);
                MfcArchiveWriteObject(archive, assoc->value);
            }
        return;
    }
    MfcString key;
    MfcStringLoadCall call = {archive, map, MfcArchiveReadCount(archive), &key};
    call_with_strings(map_string_to_ob_load, &call, &key, 1);
}

static void map_string_to_string_load(void *context) {
    MfcStringLoadCall *call = context;
    for (; call->count; --call->count) {
        archive_load_string(call->archive, &call->values[0]);
        archive_load_string(call->archive, &call->values[1]);
        MfcStringStringMapSetAt(call->target, call->values[0].characters, call->values[1].characters);
    }
}

void __attribute__((thiscall)) MfcMapStringToStringSerialize(MfcMap *map, MfcArchive *archive) {
    if (!archive_loading(archive)) {
        MfcArchiveWriteCount(archive, (DWORD_PTR)map->count);
        for (UINT bucket = 0; map->count && map->table && bucket < map->table_size; ++bucket)
            for (MfcStringPairAssoc *assoc = map->table[bucket]; assoc; assoc = assoc->next) {
                archive_store_string(archive, &assoc->key);
                archive_store_string(archive, &assoc->value);
            }
        return;
    }
    MfcString pair[2];
    MfcStringLoadCall call = {archive, map, MfcArchiveReadCount(archive), pair};
    call_with_strings(map_string_to_string_load, &call, pair, 2);
}

void __attribute__((thiscall)) MfcMapWordToObSerialize(MfcMap *map, MfcArchive *archive) {
    if (!archive_loading(archive)) {
        MfcArchiveWriteCount(archive, (DWORD_PTR)map->count);
        for (UINT bucket = 0; map->count && map->table && bucket < map->table_size; ++bucket)
            for (MfcWordAssoc *assoc = map->table[bucket]; assoc; assoc = assoc->next) {
                archive_store_word(archive, assoc->key);
                MfcArchiveWriteObject(archive, assoc->value);
            }
        return;
    }
    for (DWORD_PTR count = MfcArchiveReadCount(archive); count; --count) {
        const WORD key = archive_load_word(archive);
        void *value = MfcArchiveReadObject(archive, NULL);
        *MfcWordMapAt(map, key) = value;
    }
}

#undef MFC_OBJECT_VTABLE
