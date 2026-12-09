// CMFCDynamicLayout、CMFCDynamicLayoutData 與 CWnd 的動態版面配置：依 AFX_DIALOG_LAYOUT 資源記錄的百分比，
// 在宿主視窗大小改變時移動或縮放子控制項。

void *__cdecl AfxDynamicDownCast(const MfcRuntimeClass *cls, void *object) {
    return object && MfcObjectIsKindOf(object, cls) ? object : NULL;
}

// MoveSettings／SizeSettings：橫向與縱向的百分比（0～100）。
typedef struct MfcLayoutRatios { int x, y; } MfcLayoutRatios;

// AFX_DYNAMIC_LAYOUT_ITEM：x／y／cx／cy 是宿主大小為 0 時回推的位置與大小。
typedef struct MfcDynamicLayoutItem {
    HWND window;
    double x, y, cx, cy;
    MfcLayoutRatios move, size;
} MfcDynamicLayoutItem;

typedef struct MfcDynamicLayout {
    const void *vtable;
    MfcWindow *host;
    SIZE min_size;
    MfcList items; // CList<AFX_DYNAMIC_LAYOUT_ITEM*>
} MfcDynamicLayout;

// CMFCDynamicLayoutData 只有 CList<Item>；節點的資料區直接放兩組百分比（16 位元組）。
typedef struct MfcDynamicLayoutData { MfcList items; } MfcDynamicLayoutData;
enum { mfc_layout_data_node_size = 24, mfc_layout_data_offset = 8 };

_Static_assert(offsetof(MfcDynamicLayoutItem, x) == 8 && offsetof(MfcDynamicLayoutItem, move) == 40 &&
               sizeof(MfcDynamicLayoutItem) == 56, "AFX_DYNAMIC_LAYOUT_ITEM");
_Static_assert(sizeof(MfcDynamicLayout) == 44 && offsetof(MfcDynamicLayout, min_size) == 8 &&
               offsetof(MfcDynamicLayout, items) == 16, "x86 CMFCDynamicLayout");
_Static_assert(sizeof(MfcDynamicLayoutData) == 28, "x86 CMFCDynamicLayoutData");

static const WCHAR mfc_rt_dialog_layout[] = L"AFX_DIALOG_LAYOUT";

// ---- MoveSettings／SizeSettings 的建立函式（兩組共用同一份實作） ----

MfcLayoutRatios *__cdecl MfcDynamicLayoutRatiosNone(MfcLayoutRatios *result) {
    *result = (MfcLayoutRatios){0, 0};
    return result;
}

MfcLayoutRatios *__cdecl MfcDynamicLayoutRatiosHorizontal(MfcLayoutRatios *result, int ratio) {
    *result = (MfcLayoutRatios){ratio, 0};
    return result;
}

MfcLayoutRatios *__cdecl MfcDynamicLayoutRatiosVertical(MfcLayoutRatios *result, int ratio) {
    *result = (MfcLayoutRatios){0, ratio};
    return result;
}

MfcLayoutRatios *__cdecl MfcDynamicLayoutRatiosBoth(MfcLayoutRatios *result, int x, int y) {
    *result = (MfcLayoutRatios){x, y};
    return result;
}

// ---- CMFCDynamicLayout ----

void __attribute__((thiscall)) MfcDynamicLayoutDestruct(MfcDynamicLayout *layout);
static void *__attribute__((thiscall)) dynamic_layout_destroy(MfcDynamicLayout *layout, UINT flags) {
    return object_delete(layout, flags, (MfcObjectDestructor)MfcDynamicLayoutDestruct, sizeof(*layout));
}

// CObject 次序：GetRuntimeClass、deleting destructor、Serialize、AssertValid、Dump。
static const MfcSlot dynamic_layout_vtable[] = {
    MFC_SLOT(MfcClassCMFCDynamicLayout), MFC_SLOT(dynamic_layout_destroy), MFC_SLOT(MfcDefault_ret_4),
    MFC_SLOT(MfcDefault_ret_0), MFC_SLOT(MfcDefault_ret_4),
};

MfcDynamicLayout *__attribute__((thiscall)) MfcDynamicLayoutConstruct(MfcDynamicLayout *layout) {
    layout->vtable = dynamic_layout_vtable;
    layout->host = NULL;
    layout->min_size = (SIZE){0, 0};
    list_construct(&layout->items, ptr_list_vtable, 10);
    return layout;
}

void __attribute__((thiscall)) MfcDynamicLayoutDestruct(MfcDynamicLayout *layout) {
    layout->vtable = dynamic_layout_vtable;
    for (MfcListNode *node = layout->items.head; node; node = node->next)
        free(node->data);
    list_remove_all(&layout->items, list_pointer);
}

BOOL __attribute__((thiscall)) MfcDynamicLayoutCreate(MfcDynamicLayout *layout, MfcWindow *host) {
    if (!host || !host->handle)
        return FALSE;
    layout->host = host;
    return TRUE;
}

// 宿主工作區；表單檢視依捲動位置換算成文件座標，並以最小大小為下限。
void __attribute__((thiscall)) MfcDynamicLayoutGetHostWndRect(const MfcDynamicLayout *layout, RECT *rect) {
    SetRectEmpty(rect);
    MfcWindow *host = layout->host;
    if (!host || !host->handle)
        return;
    GetClientRect(host->handle, rect);
    // CMFCPropertyPage 放在 CMFCPropertySheet 時扣除導覽列寬度，隨該功能套件家族實作；
    // 其他情況與表單檢視以外的視窗都直接使用工作區。
    if (AfxDynamicDownCast(&mfc_class_CFormView, host)) {
        const int vertical = MfcWindowGetScrollPos(host, SB_VERT);
        const int horizontal = MfcWindowGetScrollPos(host, SB_HORZ);
        rect->bottom += vertical;
        rect->right += horizontal;
        OffsetRect(rect, -horizontal, -vertical);
    }
    const LONG width = rect->right - rect->left, height = rect->bottom - rect->top;
    rect->right = rect->left + (layout->min_size.cx > width ? layout->min_size.cx : width);
    rect->bottom = rect->top + (layout->min_size.cy > height ? layout->min_size.cy : height);
}

static BOOL rect_is_null(const RECT *rect) { return !rect->left && !rect->top && !rect->right && !rect->bottom; }

MfcDynamicLayoutItem *__attribute__((thiscall)) MfcDynamicLayoutFindItem(MfcDynamicLayout *layout, HWND window) {
    for (MfcListNode *node = layout->items.head; node; node = node->next) {
        MfcDynamicLayoutItem *item = node->data;
        if (item->window == window)
            return item;
    }
    return NULL;
}

RECT *__attribute__((thiscall)) MfcDynamicLayoutGetItemRect(const MfcDynamicLayout *layout, RECT *result,
                                                            const MfcDynamicLayoutItem *item) {
    RECT rect = {0};
    if (layout->host) {
        GetWindowRect(item->window, &rect);
        MfcWindowScreenToClientRect(layout->host, &rect);
    }
    *result = rect;
    return result;
}

// 下拉式組合方塊的視窗高度包含下拉清單，不隨宿主縱向縮放。
void __attribute__((thiscall)) MfcDynamicLayoutCorrectItem(const MfcDynamicLayout *layout, MfcDynamicLayoutItem *item) {
    (void)layout;
    WCHAR name[1024];
    if (!GetClassNameW(item->window, name, ARRAYSIZE(name)))
        name[0] = 0;
    if (_wcsicmp(name, WC_COMBOBOXW) && _wcsicmp(name, WC_COMBOBOXEXW))
        return;
    const LONG style = GetWindowLongW(item->window, GWL_STYLE);
    if (item->size.y > 0 && !(style & CBS_SIMPLE))
        item->size.y = 0;
}

// 由目前位置與宿主大小回推宿主大小為 0 時的位置與大小，之後依百分比線性換算。
BOOL __attribute__((thiscall)) MfcDynamicLayoutPrepareItem(const MfcDynamicLayout *layout, MfcDynamicLayoutItem *item) {
    RECT host;
    MfcDynamicLayoutGetHostWndRect(layout, &host);
    if (rect_is_null(&host))
        return FALSE;
    RECT rect;
    MfcDynamicLayoutGetItemRect(layout, &rect, item);
    const double unit_x = (double)(host.right - host.left) * 0.01;
    const double unit_y = (double)(host.bottom - host.top) * 0.01;
    item->x = rect.left;
    item->y = rect.top;
    if (item->move.x > 0)
        item->x = rect.left - item->move.x * unit_x;
    if (item->move.y > 0)
        item->y = rect.top - item->move.y * unit_y;
    item->cx = rect.right - rect.left;
    item->cy = rect.bottom - rect.top;
    if (item->size.x > 0)
        item->cx = (rect.right - rect.left) - item->size.x * unit_x;
    if (item->size.y > 0)
        item->cy = (rect.bottom - rect.top) - item->size.y * unit_y;
    return TRUE;
}

// 回傳 DeferWindowPos 的 SWP_NOMOVE／SWP_NOSIZE：位置或大小與回推的初始值相同時不必更新。
UINT __attribute__((thiscall)) MfcDynamicLayoutAdjustItemRect(const MfcDynamicLayout *layout, MfcDynamicLayoutItem *item,
                                                             RECT *rect) {
    SetRectEmpty(rect);
    RECT host;
    MfcDynamicLayoutGetHostWndRect(layout, &host);
    if (rect_is_null(&host))
        return SWP_NOMOVE | SWP_NOSIZE;
    const double unit_x = (double)(host.right - host.left) * 0.01;
    const double unit_y = (double)(host.bottom - host.top) * 0.01;
    const double x = item->move.x > 0 ? item->move.x * unit_x + item->x : item->x;
    const double y = item->move.y > 0 ? item->move.y * unit_y + item->y : item->y;
    const double cx = item->size.x > 0 ? item->size.x * unit_x + item->cx : item->cx;
    const double cy = item->size.y > 0 ? item->size.y * unit_y + item->cy : item->cy;
    const int width = (int)cx, height = (int)cy;
    rect->left = host.left + (int)x;
    rect->top = host.top + (int)y;
    rect->right = rect->left + width;
    rect->bottom = rect->top + height;
    UINT flags = 0;
    if ((double)rect->left == host.left + item->x && (double)rect->top == host.top + item->y)
        flags |= SWP_NOMOVE;
    if ((double)width == item->cx && (double)height == item->cy)
        flags |= SWP_NOSIZE;
    return flags;
}

BOOL __attribute__((thiscall)) MfcDynamicLayoutAddItemHandle(MfcDynamicLayout *layout, HWND window, int move_x, int move_y,
                                                            int size_x, int size_y) {
    if (!window || !IsWindow(window) || !IsChild(layout->host ? layout->host->handle : NULL, window) ||
        MfcDynamicLayoutFindItem(layout, window))
        return FALSE;
    MfcDynamicLayoutItem *item = mfc_allocate(sizeof(*item));
    *item = (MfcDynamicLayoutItem){
        .window = window, .move = {move_x, move_y}, .size = {size_x, size_y},
    };
    MfcDynamicLayoutCorrectItem(layout, item);
    if (MfcDynamicLayoutPrepareItem(layout, item))
        MfcObListAddTail(&layout->items, item);
    else
        free(item);
    return TRUE;
}

BOOL __attribute__((thiscall)) MfcDynamicLayoutAddItemId(MfcDynamicLayout *layout, UINT id, int move_x, int move_y,
                                                        int size_x, int size_y) {
    if (!layout->host || !layout->host->handle)
        return FALSE;
    MfcWindow *control = MfcWindowGetDialogItem(layout->host, (int)id);
    return MfcDynamicLayoutAddItemHandle(layout, control ? control->handle : NULL, move_x, move_y, size_x, size_y);
}

void __attribute__((thiscall)) MfcDynamicLayoutAdjust(MfcDynamicLayout *layout) {
    if (!layout->items.count)
        return;
    HDWP defer = BeginDeferWindowPos((int)layout->items.count);
    for (MfcListNode *node = layout->items.head; node && defer; node = node->next) {
        MfcDynamicLayoutItem *item = node->data;
        if (!IsWindow(item->window))
            continue;
        RECT rect;
        const UINT flags = MfcDynamicLayoutAdjustItemRect(layout, item, &rect);
        if ((flags & (SWP_NOMOVE | SWP_NOSIZE)) == (SWP_NOMOVE | SWP_NOSIZE))
            continue;
        // DeferWindowPos 失敗時已釋放整批結構，之後不再使用舊控制代碼。
        defer = DeferWindowPos(defer, item->window, NULL, rect.left, rect.top, rect.right - rect.left,
                               rect.bottom - rect.top,
                               flags | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_NOOWNERZORDER);
    }
    if (defer)
        EndDeferWindowPos(defer);
}

// ---- CMFCDynamicLayoutData ----

static MfcLayoutRatios *layout_data_ratios(MfcListNode *node) {
    return (MfcLayoutRatios *)(void *)((BYTE *)node + mfc_layout_data_offset);
}

// CList<Item>::AddTail：節點含兩組百分比，以 CPlex 區塊配置。
static void layout_data_add_tail(MfcDynamicLayoutData *data, MfcLayoutRatios move, MfcLayoutRatios size) {
    MfcList *list = &data->items;
    if (!list->free) {
        MfcPlex *block = MfcPlexCreate(&list->blocks, (UINT_PTR)list->block_size, mfc_layout_data_node_size);
        BYTE *slot = (BYTE *)plex_data(block) + (size_t)(list->block_size - 1) * mfc_layout_data_node_size;
        for (INT_PTR index = list->block_size - 1; index >= 0; --index, slot -= mfc_layout_data_node_size) {
            MfcListNode *node = (MfcListNode *)(void *)slot;
            node->next = list->free;
            list->free = node;
        }
    }
    MfcListNode *node = list->free;
    list->free = node->next;
    node->next = NULL;
    node->previous = list->tail;
    layout_data_ratios(node)[0] = move;
    layout_data_ratios(node)[1] = size;
    ++list->count;
    if (list->tail)
        list->tail->next = node;
    else
        list->head = node;
    list->tail = node;
}

void __attribute__((thiscall)) MfcDynamicLayoutDataCleanUp(MfcDynamicLayoutData *data) {
    list_remove_all(&data->items, list_pointer);
}

static int clamp_layout_ratio(short value) { return value < 0 ? 0 : value > 100 ? 100 : value; }

// AFX_DIALOG_LAYOUT：WORD 版本 0，之後每個子視窗依 Z 順序各有 4 個 short（移動 x、y，縮放 x、y）。
BOOL __attribute__((thiscall)) MfcDynamicLayoutDataReadResource(MfcDynamicLayoutData *data, void *resource, UINT size) {
    if (!resource || !size)
        return FALSE;
    list_remove_all(&data->items, list_pointer);
    const BYTE *cursor = resource, *end = cursor + size;
    if (*(const WORD *)cursor != 0)
        return FALSE;
    for (cursor += 2; cursor + 8 <= end; cursor += 8) {
        const short *values = (const short *)(const void *)cursor;
        layout_data_add_tail(data, (MfcLayoutRatios){clamp_layout_ratio(values[0]), clamp_layout_ratio(values[1])},
                             (MfcLayoutRatios){clamp_layout_ratio(values[2]), clamp_layout_ratio(values[3])});
    }
    return data->items.count > 0;
}

void __attribute__((thiscall)) MfcWindowEnableDynamicLayout(MfcWindow *window, BOOL enable);

BOOL __attribute__((thiscall)) MfcDynamicLayoutDataApplyLayoutDataTo(MfcDynamicLayoutData *data, MfcWindow *host,
                                                                    BOOL update) {
    if (!host || !host->handle || !data->items.count)
        return FALSE;
    MfcWindowEnableDynamicLayout(host, FALSE);
    MfcWindowEnableDynamicLayout(host, TRUE);
    MfcDynamicLayout *layout = host->dynamic_layout;
    if (!layout || !MfcDynamicLayoutCreate(layout, host))
        return FALSE;
    MfcListNode *node = data->items.head;
    for (HWND child = GetWindow(host->handle, GW_CHILD); child && node;
         child = GetWindow(child, GW_HWNDNEXT), node = node->next) {
        const MfcLayoutRatios *ratios = layout_data_ratios(node);
        if (ratios[0].x > 0 || ratios[0].y > 0 || ratios[1].x > 0 || ratios[1].y > 0)
            MfcDynamicLayoutAddItemHandle(layout, child, ratios[0].x, ratios[0].y, ratios[1].x, ratios[1].y);
    }
    if (update)
        MfcDynamicLayoutAdjust(layout);
    return TRUE;
}

typedef struct MfcLayoutLoad { MfcDynamicLayoutData data; MfcWindow *host; void *resource; DWORD size; BOOL read; } MfcLayoutLoad;
static void load_layout_resource(void *context) {
    MfcLayoutLoad *call = context;
    call->read = MfcDynamicLayoutDataReadResource(&call->data, call->resource, call->size);
    MfcDynamicLayoutDataApplyLayoutDataTo(&call->data, call->host, FALSE);
}

BOOL __cdecl MfcDynamicLayoutLoadResource(MfcWindow *host, void *resource, DWORD size) {
    if (!host || !host->handle || !IsWindow(host->handle) || !resource)
        return FALSE;
    MfcLayoutLoad call = {.host = host, .resource = resource, .size = size};
    list_construct(&call.data.items, ptr_list_vtable, 10);
    const void *info = NULL;
    MfcException *exception = mfc_call_guarded(load_layout_resource, &call, &info);
    list_remove_all(&call.data.items, list_pointer);
    if (exception)
        mfc_rethrow(exception, info);
    return call.read;
}

// ---- CWnd 的動態版面配置 ----

void __attribute__((thiscall)) MfcWindowEnableDynamicLayout(MfcWindow *window, BOOL enable) {
    MfcDynamicLayout *layout = window->dynamic_layout;
    if (layout) {
        ((void *(__attribute__((thiscall)) *)(void *, UINT))virtual_slot(layout, 1))(layout, 1);
        window->dynamic_layout = NULL;
    }
    if (enable)
        window->dynamic_layout = MfcDynamicLayoutConstruct(mfc_allocate(sizeof(MfcDynamicLayout)));
}

// 頂層對話方塊與屬性工作表改為可調整大小的框架並保留工作區大小；目前工作區成為版面配置的最小大小。
void __attribute__((thiscall)) MfcWindowInitDynamicLayout(MfcWindow *window) {
    MfcDynamicLayout *layout = window->dynamic_layout;
    if (!layout)
        return;
    const BOOL dialog = AfxDynamicDownCast(&mfc_class_CDialog, window) != NULL;
    const BOOL sheet = AfxDynamicDownCast(&mfc_class_CPropertySheet, window) != NULL;
    if (!(MfcWindowGetStyle(window) & WS_CHILD) && (dialog || sheet)) {
        RECT rect = {0};
        GetClientRect(window->handle, &rect);
        MfcWindowModifyStyle(window, DS_MODALFRAME, WS_POPUP | WS_THICKFRAME, 0);
        const MfcWindowVtable *table = window->vtable;
        const MfcMenu *menu = table && table->get_menu ? table->get_menu(window) : MfcWindowGetMenu(window);
        AdjustWindowRectEx(&rect, MfcWindowGetStyle(window), IsMenu(menu ? menu->handle : NULL),
                           MfcWindowGetExStyle(window));
        MfcWindowSetPosition(window, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    }
    if (sheet || AfxDynamicDownCast(&mfc_class_CPropertyPage, window))
        return;
    RECT client = {0};
    GetClientRect(window->handle, &client);
    layout->min_size.cx = client.right - client.left;
    layout->min_size.cy = client.bottom - client.top;
}

BOOL __attribute__((thiscall)) MfcWindowLoadDynamicLayoutResource(MfcWindow *window, LPCWSTR name) {
    if (!window || !window->handle || !IsWindow(window->handle) || !name)
        return FALSE;
    const HINSTANCE module = AfxFindResourceHandle(name, mfc_rt_dialog_layout);
    const HRSRC resource = FindResourceW(module, name, mfc_rt_dialog_layout);
    void *data = NULL;
    DWORD size = 0;
    if (resource) {
        size = SizeofResource(module, resource);
        const HGLOBAL loaded = LoadResource(module, resource);
        if (!loaded)
            return FALSE;
        data = LockResource(loaded);
    }
    const BOOL applied = MfcDynamicLayoutLoadResource(window, data, size);
    if (applied)
        MfcWindowInitDynamicLayout(window);
    return applied;
}

void __attribute__((thiscall)) MfcWindowResizeDynamicLayout(MfcWindow *window) {
    if (window->dynamic_layout && !IsIconic(window->handle))
        MfcDynamicLayoutAdjust(window->dynamic_layout);
}
