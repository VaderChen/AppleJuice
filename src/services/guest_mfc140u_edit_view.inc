// CEditView 透過一般 EDIT 控制項交換文字與選取區，列印走共用的 CDC／預覽 DC。
typedef struct MfcCtrlView {
    MfcView view;
    MfcString window_class;
    DWORD default_style;
} MfcCtrlView;

typedef struct MfcEditView {
    MfcCtrlView control;
    int tab_stops;
    WCHAR *buffer;
    UINT buffer_locks;
    MfcArray pages;
    MfcGdiObject *printer_font, *generated_font;
} MfcEditView;

typedef struct MfcEditViewVtable {
    MfcViewVtable view;
    void (MFC_THISCALL *find_next)(MfcEditView *, LPCWSTR, BOOL, BOOL);
    void (MFC_THISCALL *replace_selection)(MfcEditView *, LPCWSTR, BOOL, BOOL, LPCWSTR);
    void (MFC_THISCALL *replace_all)(MfcEditView *, LPCWSTR, LPCWSTR, BOOL);
    void (MFC_THISCALL *text_not_found)(MfcEditView *, LPCWSTR);
    void (MFC_THISCALL *delete_contents)(MfcEditView *);
} MfcEditViewVtable;

_Static_assert(sizeof(MfcCtrlView) == 0x90 && sizeof(MfcEditView) == 0xb8 &&
               offsetof(MfcEditView, pages) == 0x9c && offsetof(MfcEditView, printer_font) == 0xb0 &&
               offsetof(MfcEditViewVtable, text_not_found) == 114 * 4, "x86 CEditView");

const DWORD MfcEditViewDefaultStyle = 0x50b001c4;
const UINT MfcEditViewMaxSize = 0xfffff;
static const MfcEditViewVtable edit_view_vtable;
static MfcThreadStorage *edit_view_thread(void);
static void edit_view_find_parameters(MfcThreadStorage *, LPCWSTR, LPCWSTR, DWORD);

static const MfcEditViewVtable *edit_view_methods(const MfcEditView *view) {
    return (const MfcEditViewVtable *)view->control.view.window.vtable;
}

static HWND edit_view_handle(const MfcEditView *view) {
    return view->control.view.window.handle;
}

MfcCtrlView *MFC_THISCALL MfcCtrlViewConstruct(MfcCtrlView *view, LPCWSTR window_class, DWORD style) {
    MfcViewConstruct(&view->view);
    MfcStringInit(&view->window_class);
    string_set(&view->window_class, window_class, window_class ? lstrlenW(window_class) : 0, string_wide);
    view->default_style = style;
    return view;
}

void MFC_THISCALL MfcCtrlViewDestruct(MfcCtrlView *view) {
    MfcStringDestroy(&view->window_class);
    MfcViewDestruct(&view->view);
}

BOOL MFC_THISCALL MfcCtrlViewPreCreateWindow(MfcWindow *window, CREATESTRUCTW *create) {
    MfcCtrlView *view = (MfcCtrlView *)window;
    create->lpszClass = view->window_class.characters;
    if (((DWORD)create->style | WS_BORDER) == (WS_CHILD | WS_VISIBLE | WS_BORDER))
        create->style = view->default_style & ((DWORD)create->style | ~WS_BORDER);
    return MfcViewPreCreateWindow(window, create);
}

MfcEditView *MFC_THISCALL MfcEditViewConstruct(MfcEditView *view) {
    MfcCtrlViewConstruct(&view->control, L"EDIT", 0);
    view->control.view.window.vtable = &edit_view_vtable.view.window;
    view->tab_stops = 32;
    view->buffer = NULL;
    view->buffer_locks = 0;
    MfcUIntArrayConstruct(&view->pages);
    view->printer_font = view->generated_font = NULL;
    return view;
}

void *WINAPI MfcEditViewCreateObject(void) {
    return MfcEditViewConstruct(mfc_allocate(sizeof(MfcEditView)));
}

static void edit_view_release_font(MfcEditView *view) {
    if (view->generated_font) {
        if (view->printer_font == view->generated_font)
            view->printer_font = NULL;
        MfcGdiObjectDestruct(view->generated_font);
        mfc_release(view->generated_font);
        view->generated_font = NULL;
    }
}

void MFC_THISCALL MfcEditViewDestruct(MfcEditView *view) {
    view->control.view.window.vtable = &edit_view_vtable.view.window;
    mfc_release(view->buffer);
    view->buffer = NULL;
    view->buffer_locks = 0;
    MfcPlainArrayDestruct(&view->pages);
    edit_view_release_font(view);
    MfcCtrlViewDestruct(&view->control);
}

static MfcWindow *MFC_THISCALL edit_view_delete(MfcWindow *window, UINT flags) {
    return object_delete(window, flags, (MfcObjectDestructor)MfcEditViewDestruct, sizeof(MfcEditView));
}

BOOL MFC_THISCALL MfcEditViewPreCreateWindow(MfcWindow *window, CREATESTRUCTW *create) {
    ((MfcEditView *)window)->control.default_style = MfcEditViewDefaultStyle;
    return MfcCtrlViewPreCreateWindow(window, create);
}

void MFC_THISCALL MfcEditViewCalcWindowRect(MfcWindow *window, RECT *rect, UINT type) {
    MFC_ENSURE(rect);
    const DWORD style = MfcWindowGetStyle(window);
    if (type) {
        if (style & WS_VSCROLL)
            rect->right += GetSystemMetrics(SM_CXVSCROLL);
        if (style & WS_HSCROLL)
            rect->bottom += GetSystemMetrics(SM_CYHSCROLL);
    } else {
        AdjustWindowRectEx(rect, style | WS_BORDER, FALSE, MfcWindowGetExStyle(window) & ~WS_EX_CLIENTEDGE);
    }
}

void MFC_THISCALL MfcEditViewDeleteContents(MfcEditView *view) {
    SetWindowTextW(edit_view_handle(view), L"");
}

UINT MFC_THISCALL MfcEditViewGetBufferLength(const MfcEditView *view) {
    return (UINT)GetWindowTextLengthW(edit_view_handle(view));
}

LPCWSTR MFC_THISCALL MfcEditViewLockBuffer(MfcEditView *view) {
    if (!view->buffer_locks) {
        const UINT count = MfcEditViewGetBufferLength(view);
        WCHAR *text = mfc_allocate((count + 1) * sizeof(WCHAR));
        text[0] = 0;
        GetWindowTextW(edit_view_handle(view), text, count + 1);
        view->buffer = text;
    }
    ++view->buffer_locks;
    return view->buffer;
}

void MFC_THISCALL MfcEditViewUnlockBuffer(MfcEditView *view) {
    if (view->buffer_locks && !--view->buffer_locks) {
        mfc_release(view->buffer);
        view->buffer = NULL;
    }
}

static void edit_view_selection(HWND handle, DWORD *start, DWORD *end) {
    *start = *end = 0;
    SendMessageW(handle, EM_GETSEL, (WPARAM)start, (LPARAM)end);
}

void MFC_THISCALL MfcEditViewGetSelectedText(MfcEditView *view, MfcString *selected) {
    DWORD start, end;
    edit_view_selection(edit_view_handle(view), &start, &end);
    LPCWSTR text = MfcEditViewLockBuffer(view);
    const UINT length = lstrlenW(text);
    if (end > length)
        end = length;
    DWORD stop = start;
    while (stop < end && text[stop] != L'\r')
        ++stop;
    string_set(selected, start < stop ? text + start : NULL, stop - start, string_wide);
    MfcEditViewUnlockBuffer(view);
}

static BOOL edit_view_equal(LPCWSTR a, LPCWSTR b, int length, BOOL match_case) {
    return CompareStringOrdinal(a, length, b, length, !match_case) == CSTR_EQUAL;
}

static int edit_view_search(LPCWSTR text, UINT length, LPCWSTR match, UINT count, UINT from, BOOL down, BOOL match_case) {
    if (!count || count > length)
        return -1;
    const UINT last = length - count;
    if (down) {
        for (UINT at = from; at <= last; ++at)
            if (edit_view_equal(text + at, match, count, match_case))
                return (int)at;
    } else {
        for (int at = (int)(from < last ? from : last); at >= 0; --at)
            if (edit_view_equal(text + at, match, count, match_case))
                return at;
    }
    return -1;
}

BOOL MFC_THISCALL MfcEditViewFindText(MfcEditView *view, LPCWSTR match, BOOL down, BOOL match_case) {
    if (!match || !*match)
        return FALSE;
    const HWND window = edit_view_handle(view);
    DWORD start, end;
    edit_view_selection(window, &start, &end);
    LPCWSTR text = MfcEditViewLockBuffer(view);
    const UINT length = lstrlenW(text), count = lstrlenW(match);
    const BOOL selected = start < end && end <= length && end - start == count &&
                          edit_view_equal(text + start, match, count, match_case);
    const UINT from = down ? start + selected : start ? start - 1 : 0;
    int found = down || start ? edit_view_search(text, length, match, count, from, down, match_case) : -1;
    if (found < 0)
        found = edit_view_search(text, length, match, count, down ? 0 : length, down, match_case);
    MfcEditViewUnlockBuffer(view);
    if (found < 0)
        return FALSE;
    SendMessageW(window, EM_SETSEL, found, found + count);
    SendMessageW(window, EM_SCROLLCARET, 0, 0);
    return TRUE;
}

BOOL MFC_THISCALL MfcEditViewSameAsSelected(MfcEditView *view, LPCWSTR match, BOOL match_case) {
    DWORD start, end;
    edit_view_selection(edit_view_handle(view), &start, &end);
    if (!match || start == end || (UINT)lstrlenW(match) != end - start)
        return FALSE;
    LPCWSTR text = MfcEditViewLockBuffer(view);
    const BOOL same = end <= (UINT)lstrlenW(text) && edit_view_equal(text + start, match, end - start, match_case);
    MfcEditViewUnlockBuffer(view);
    return same;
}

void MFC_THISCALL MfcEditViewOnTextNotFound(MfcEditView *view, LPCWSTR match) {
    (void)view;
    (void)match;
    MessageBeep(MB_OK);
}

void MFC_THISCALL MfcEditViewOnFindNext(MfcEditView *view, LPCWSTR match, BOOL down, BOOL match_case) {
    MfcThreadStorage *thread = edit_view_thread();
    if (thread)
        edit_view_find_parameters(thread, match, NULL, (down ? FR_DOWN : 0) | (match_case ? FR_MATCHCASE : 0));
    if (!MfcEditViewFindText(view, match, down, match_case))
        edit_view_methods(view)->text_not_found(view, match);
}

void MFC_THISCALL MfcEditViewOnReplaceSelection(MfcEditView *view, LPCWSTR match, BOOL down, BOOL match_case,
                                                LPCWSTR replacement) {
    MfcThreadStorage *thread = edit_view_thread();
    if (thread)
        edit_view_find_parameters(thread, match, replacement, (down ? FR_DOWN : 0) | (match_case ? FR_MATCHCASE : 0));
    if (!MfcEditViewSameAsSelected(view, match, match_case)) {
        edit_view_methods(view)->find_next(view, match, down, match_case);
        return;
    }
    SendMessageW(edit_view_handle(view), EM_REPLACESEL, FALSE, (LPARAM)replacement);
    edit_view_methods(view)->find_next(view, match, down, match_case);
}

void MFC_THISCALL MfcEditViewOnReplaceAll(MfcEditView *view, LPCWSTR match, LPCWSTR replacement, BOOL match_case) {
    if (!match || !*match)
        return;
    MfcThreadStorage *thread = edit_view_thread();
    if (thread)
        edit_view_find_parameters(thread, match, replacement, FR_DOWN | (match_case ? FR_MATCHCASE : 0));
    const HWND window = edit_view_handle(view);
    if (GetWindowLongW(window, GWL_STYLE) & ES_READONLY)
        return;
    LPCWSTR text = MfcEditViewLockBuffer(view);
    const UINT length = lstrlenW(text), count = lstrlenW(match);
    UINT from = 0;
    int found = edit_view_search(text, length, match, count, from, TRUE, match_case);
    if (found < 0) {
        MfcEditViewUnlockBuffer(view);
        edit_view_methods(view)->text_not_found(view, match);
        return;
    }
    // 從舊文字決定所有位置。置換內容含搜尋字串時，也只處理原本的匹配。
    LONG delta = 0;
    SendMessageW(window, WM_SETREDRAW, FALSE, 0);
    do {
        DWORD caret, end;
        SendMessageW(window, EM_SETSEL, found + delta, found + delta + count);
        SendMessageW(window, EM_REPLACESEL, FALSE, (LPARAM)replacement);
        edit_view_selection(window, &caret, &end);
        from = found + count;
        delta = (LONG)caret - from;
        found = edit_view_search(text, length, match, count, from, TRUE, match_case);
    } while (found >= 0);
    SendMessageW(window, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(window, NULL, TRUE);
    MfcEditViewUnlockBuffer(view);
}

typedef struct MfcEditArchiveIo {
    MfcArchive *archive;
    WCHAR *text;
    UINT bytes;
} MfcEditArchiveIo;

static void edit_view_archive_io(void *argument) {
    MfcEditArchiveIo *io = argument;
    if (!(io->archive->mode & 1))
        MfcArchiveWrite(io->archive, io->text, io->bytes);
    else if (MfcArchiveRead(io->archive, io->text, io->bytes) != io->bytes)
        archive_throw(io->archive, archive_end_of_file);
}

void MFC_THISCALL MfcEditViewReadArchive(MfcEditView *view, MfcArchive *archive, UINT count) {
    const HWND window = edit_view_handle(view);
    UINT limit = (UINT)SendMessageW(window, EM_GETLIMITTEXT, 0, 0);
    if (count > MfcEditViewMaxSize || (limit && count > limit))
        archive_throw(archive, archive_generic);
    WCHAR *text = mfc_allocate((count + 1) * sizeof(WCHAR));
    MfcEditArchiveIo io = {archive, text, count * sizeof(WCHAR)};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(edit_view_archive_io, &io, &throw_info);
    if (!exception) {
        text[count] = 0;
        SetWindowTextW(window, text);
        SendMessageW(window, EM_SETMODIFY, FALSE, 0);
    }
    mfc_release(text);
    if (exception)
        mfc_rethrow(exception, throw_info);
}

void MFC_THISCALL MfcEditViewWriteArchive(MfcEditView *view, MfcArchive *archive) {
    LPCWSTR text = MfcEditViewLockBuffer(view);
    MfcEditArchiveIo io = {archive, (WCHAR *)text, (UINT)lstrlenW(text) * sizeof(WCHAR)};
    const void *throw_info = NULL;
    MfcException *exception = mfc_call_guarded(edit_view_archive_io, &io, &throw_info);
    MfcEditViewUnlockBuffer(view);
    if (exception)
        mfc_rethrow(exception, throw_info);
}

void MFC_THISCALL MfcEditViewSerialize(MfcEditView *view, MfcArchive *archive) {
    UINT count;
    if (archive->mode & 1) {
        if (MfcArchiveRead(archive, &count, sizeof(count)) != sizeof(count))
            archive_throw(archive, archive_end_of_file);
        MfcEditViewReadArchive(view, archive, count);
    } else {
        count = MfcEditViewGetBufferLength(view);
        MfcArchiveWrite(archive, &count, sizeof(count));
        MfcEditViewWriteArchive(view, archive);
    }
}

void MFC_THISCALL MfcEditViewSerializeRaw(MfcEditView *view, MfcArchive *archive) {
    if (!(archive->mode & 1)) {
        MfcEditViewWriteArchive(view, archive);
        return;
    }
    const MfcFile *file = archive->file;
    const ULONGLONG length = file->vtable->get_length(file);
    if (length / sizeof(WCHAR) > MfcEditViewMaxSize)
        archive_throw(archive, archive_generic);
    MfcEditViewReadArchive(view, archive, (UINT)(length / sizeof(WCHAR)));
}

MfcGdiObject *MFC_THISCALL MfcEditViewGetPrinterFont(const MfcEditView *view) { return view->printer_font; }

void MFC_THISCALL MfcEditViewSetPrinterFont(MfcEditView *view, MfcGdiObject *font) {
    if (font != view->generated_font)
        edit_view_release_font(view);
    view->printer_font = font;
}

void MFC_THISCALL MfcEditViewSetTabStops(MfcEditView *view, int tabs) {
    if (tabs < 0)
        AfxThrowInvalidArgException();
    view->tab_stops = tabs;
    const HWND window = edit_view_handle(view);
    SendMessageW(window, EM_SETTABSTOPS, 1, (LPARAM)&view->tab_stops);
    InvalidateRect(window, NULL, TRUE);
}

static void edit_view_clear_pages(MfcEditView *view) {
    MfcDWordArraySetSize(&view->pages, 0, -1);
}

BOOL MFC_THISCALL MfcEditViewOnPreparePrinting(MfcView *view, void *info) {
    return MfcViewDoPreparePrinting(view, info);
}

void MFC_THISCALL MfcEditViewOnBeginPrinting(MfcView *base, void *dc_object, void *info) {
    (void)info;
    MfcEditView *view = (MfcEditView *)base;
    MfcDC *dc = dc_object;
    edit_view_clear_pages(view);
    edit_view_release_font(view);
    MfcDWordArraySetSize(&view->pages, 1, -1);
    if (view->printer_font || !dc)
        return;
    const HWND window = edit_view_handle(view);
    const HFONT screen_font = (HFONT)SendMessageW(window, WM_GETFONT, 0, 0);
    const HDC target = dc->attribute ? dc->attribute : dc->handle;
    LOGFONTW logical;
    if (!screen_font || !target || !GetObjectW(screen_font, sizeof(logical), &logical))
        return;
    HDC screen = GetDC(window);
    if (!screen)
        return;
    const int dpi_x = GetDeviceCaps(screen, LOGPIXELSX), dpi_y = GetDeviceCaps(screen, LOGPIXELSY);
    ReleaseDC(window, screen);
    if (!dpi_x || !dpi_y)
        return;
    logical.lfHeight = MulDiv(logical.lfHeight, GetDeviceCaps(target, LOGPIXELSY), dpi_y);
    logical.lfWidth = MulDiv(logical.lfWidth, GetDeviceCaps(target, LOGPIXELSX), dpi_x);
    MfcGdiObject *font = mfc_allocate(sizeof(*font));
    font_construct(font);
    const HFONT handle = CreateFontIndirectW(&logical);
    if (!handle || !MfcGdiObjectAttach(font, handle)) {
        if (handle)
            DeleteObject(handle);
        mfc_release(font);
        return;
    }
    view->printer_font = view->generated_font = font;
}

void MFC_THISCALL MfcEditViewOnEndPrinting(MfcView *base, void *dc, void *info) {
    (void)dc;
    (void)info;
    MfcEditView *view = (MfcEditView *)base;
    edit_view_clear_pages(view);
    edit_view_release_font(view);
}

static UINT edit_view_line_fit(HDC dc, LPCWSTR text, UINT count, int width, int tab_width, BOOL wrap) {
    UINT used = 0;
    int x = 0;
    while (used < count) {
        UINT segment = used;
        while (segment < count && text[segment] != L'\t')
            ++segment;
        if (segment > used) {
            SIZE extent;
            int fit = 0;
            if (!GetTextExtentExPointW(dc, text + used, segment - used, width - x, &fit, NULL, &extent))
                break;
            used += (UINT)fit;
            if (used < segment)
                break;
            x += extent.cx;
        }
        if (used == count)
            break;
        const int advance = tab_width - x % tab_width;
        if (advance > width - x)
            break;
        x += advance;
        ++used;
    }
    if (used && used < count && text[used] >= 0xdc00 && text[used] <= 0xdfff)
        --used;
    if (!wrap)
        return used;
    if (!used && count)
        used = count >= 2 && text[0] >= 0xd800 && text[0] <= 0xdbff &&
              text[1] >= 0xdc00 && text[1] <= 0xdfff ? 2 : 1;
    for (UINT word = used; word && used < count; --word)
        if (text[word - 1] == L' ' || text[word - 1] == L'\t')
            return word;
    return used;
}

static UINT edit_view_print_rect(MfcEditView *view, MfcDC *dc, RECT *rect, UINT first, UINT last, BOOL render) {
    if (!dc || !dc->handle || rect->bottom <= rect->top || rect->right <= rect->left)
        return first;
    LPCWSTR text = MfcEditViewLockBuffer(view);
    const UINT length = lstrlenW(text);
    if (last > length)
        last = length;
    const HDC attribute = dc->attribute ? dc->attribute : dc->handle;
    const int saved = dc->vtable->save_dc(dc);
    if (saved && view->printer_font)
        dc->vtable->select_font(dc, view->printer_font);
    TEXTMETRICW metrics;
    if (!GetTextMetricsW(attribute, &metrics)) {
        if (saved)
            dc->vtable->restore_dc(dc, saved);
        MfcEditViewUnlockBuffer(view);
        return first;
    }
    const int height = metrics.tmHeight + metrics.tmExternalLeading;
    int tabs = MulDiv(view->tab_stops, metrics.tmAveCharWidth, 4);
    if (tabs < 1)
        tabs = metrics.tmAveCharWidth > 0 ? metrics.tmAveCharWidth * 8 : 8;
    const BOOL wrap = !(GetWindowLongW(edit_view_handle(view), GWL_STYLE) & ES_AUTOHSCROLL);
    int y = rect->top;
    UINT at = first;
    while (height > 0 && at < last && y <= rect->bottom - height) {
        UINT end = at;
        while (end < last && text[end] != L'\r' && text[end] != L'\n')
            ++end;
        const UINT count = edit_view_line_fit(attribute, text + at, end - at, rect->right - rect->left, tabs, wrap);
        if (render && count) {
            SIZE measured;
            dc->vtable->tabbed_text_out(dc, &measured, rect->left, y, text + at, count, 1, &tabs, rect->left);
        }
        at = wrap ? at + count : end;
        if (at == end && at < last) {
            if (text[at++] == L'\r' && at < last && text[at] == L'\n')
                ++at;
        }
        y += height;
    }
    rect->bottom = y;
    if (saved)
        dc->vtable->restore_dc(dc, saved);
    MfcEditViewUnlockBuffer(view);
    return at;
}

UINT MFC_THISCALL MfcEditViewPrintInsideRect(MfcEditView *view, MfcDC *dc, RECT *rect, UINT first, UINT last) {
    return edit_view_print_rect(view, dc, rect, first, last, TRUE);
}

static BOOL edit_view_next_page(MfcEditView *view, MfcDC *dc, MfcPrintInfo *info, UINT page, BOOL render) {
    RECT draw = info->draw;
    if (IsRectEmpty(&draw) && dc) {
        const HDC target = dc->attribute ? dc->attribute : dc->handle;
        SetRect(&draw, 0, 0, GetDeviceCaps(target, HORZRES), GetDeviceCaps(target, VERTRES));
        DPtoLP(target, (POINT *)&draw, 2);
    }
    const UINT first = ((const UINT *)view->pages.data)[page - 1];
    const UINT length = MfcEditViewGetBufferLength(view);
    const UINT next = edit_view_print_rect(view, dc, &draw, first, length, render);
    if (next <= first || next >= length) {
        if (info->dialog)
            print_dialog_data(info)->nMaxPage = (WORD)page;
        return FALSE;
    }
    if (page >= (UINT)view->pages.size)
        MfcDWordArraySetSize(&view->pages, page + 1, -1);
    ((UINT *)view->pages.data)[page] = next;
    return TRUE;
}

BOOL MFC_THISCALL MfcEditViewPaginateTo(MfcEditView *view, MfcDC *dc, MfcPrintInfo *info) {
    if (!info->current_page || info->current_page > 0xffff)
        return FALSE;
    if (!view->pages.size)
        MfcDWordArraySetSize(&view->pages, 1, -1);
    while ((UINT)view->pages.size < info->current_page)
        if (!edit_view_next_page(view, dc, info, (UINT)view->pages.size, FALSE))
            return FALSE;
    return TRUE;
}

void MFC_THISCALL MfcEditViewOnPrepareDC(MfcView *base, void *dc, void *print_info) {
    MfcPrintInfo *info = print_info;
    if (info && !MfcEditViewPaginateTo((MfcEditView *)base, dc, info))
        info->continue_printing = FALSE;
}

void MFC_THISCALL MfcEditViewOnPrint(MfcView *base, void *dc, void *print_info) {
    MfcEditView *view = (MfcEditView *)base;
    MfcPrintInfo *info = print_info;
    if (info && MfcEditViewPaginateTo(view, dc, info))
        edit_view_next_page(view, dc, info, info->current_page, TRUE);
}

static UINT edit_view_find_message;

static MfcThreadStorage *edit_view_thread(void) { return (MfcThreadStorage *)AfxGetThreadState(); }

static void edit_view_find_parameters(MfcThreadStorage *thread, LPCWSTR match, LPCWSTR replacement, DWORD flags) {
    copy_truncated(thread->edit_find_text, ARRAYSIZE(thread->edit_find_text), match ? match : L"");
    if (replacement)
        copy_truncated(thread->edit_replace_text, ARRAYSIZE(thread->edit_replace_text), replacement);
    thread->edit_find_flags = flags & (FR_DOWN | FR_MATCHCASE);
}

int MFC_THISCALL MfcEditViewOnCreate(MfcEditView *view, CREATESTRUCTW *create) {
    const int result = MfcViewOnCreate(&view->control.view, create);
    if (result != -1) {
        SendMessageW(edit_view_handle(view), EM_LIMITTEXT, MfcEditViewMaxSize, 0);
        MfcEditViewSetTabStops(view, view->tab_stops);
    }
    return result;
}

void MFC_THISCALL MfcEditViewOnDestroy(MfcEditView *view) {
    MfcThreadStorage *thread = edit_view_thread();
    if (thread && thread->edit_find_owner == edit_view_handle(view)) {
        const HWND dialog = thread->edit_find_dialog;
        thread->edit_find_dialog = thread->edit_find_owner = NULL;
        if (dialog)
            DestroyWindow(dialog);
    }
    MfcViewOnDestroy(&view->control.view);
}

BOOL MFC_THISCALL MfcEditViewOnEditChange(MfcEditView *view) {
    MfcDocument *document = view->control.view.document;
    if (document)
        document->vtable->set_modified_flag(document, TRUE);
    return FALSE;
}

void MFC_THISCALL MfcEditViewOnSetFont(MfcEditView *view, MfcGdiObject *font, BOOL redraw) {
    (void)font;
    (void)redraw;
    MfcWindowDefault(&view->control.view.window);
    MfcEditViewSetTabStops(view, view->tab_stops);
}

void MFC_THISCALL MfcEditViewOnEditFindReplace(MfcEditView *view, BOOL find_only) {
    MfcThreadStorage *thread = edit_view_thread();
    if (!thread)
        return;
    if (IsWindow(thread->edit_find_dialog)) {
        if (thread->edit_find_only == find_only) {
            SetActiveWindow(thread->edit_find_dialog);
            return;
        }
        DestroyWindow(thread->edit_find_dialog);
    }
    MfcWindow *owner = &view->control.view.window;
    MfcString selection;
    MfcStringInit(&selection);
    MfcEditViewGetSelectedText(view, &selection);
    if (string_data(&selection)->length)
        copy_truncated(thread->edit_find_text, ARRAYSIZE(thread->edit_find_text), selection.characters);
    MfcStringDestroy(&selection);
    MfcFindReplaceDialog *dialog = MfcFindReplaceDialogConstruct(mfc_allocate(sizeof(*dialog)));
    if (MfcFindReplaceDialogCreate(dialog, find_only, thread->edit_find_text, thread->edit_replace_text,
                                   (thread->edit_find_flags & FR_MATCHCASE) | FR_DOWN | FR_HIDEWHOLEWORD, owner)) {
        thread->edit_find_dialog = dialog->dialog.window.handle;
        thread->edit_find_owner = owner->handle;
        thread->edit_find_only = find_only;
    }
}

void MFC_THISCALL MfcEditViewOnEditFind(MfcEditView *view) { MfcEditViewOnEditFindReplace(view, TRUE); }
void MFC_THISCALL MfcEditViewOnEditReplace(MfcEditView *view) { MfcEditViewOnEditFindReplace(view, FALSE); }

void MFC_THISCALL MfcEditViewOnEditRepeat(MfcEditView *view) {
    MfcThreadStorage *thread = edit_view_thread();
    if (thread && *thread->edit_find_text)
        edit_view_methods(view)->find_next(view, thread->edit_find_text,
                                          !!(thread->edit_find_flags & FR_DOWN), !!(thread->edit_find_flags & FR_MATCHCASE));
    else
        MfcEditViewOnEditFind(view);
}

LRESULT MFC_THISCALL MfcEditViewOnFindReplaceCommand(MfcEditView *view, WPARAM unused, LPARAM parameter) {
    (void)unused;
    const FINDREPLACEW *request = (const FINDREPLACEW *)parameter;
    if (!request || request->lStructSize != sizeof(*request) || request->hwndOwner != edit_view_handle(view))
        return 0;
    MfcThreadStorage *thread = edit_view_thread();
    const BOOL match_case = (request->Flags & FR_MATCHCASE) != 0, down = (request->Flags & FR_DOWN) != 0;
    if (request->Flags & FR_DIALOGTERM) {
        if (thread)
            thread->edit_find_dialog = thread->edit_find_owner = NULL;
        return 0;
    }
    if (thread)
        edit_view_find_parameters(thread, request->lpstrFindWhat, request->lpstrReplaceWith, request->Flags);
    const MfcEditViewVtable *methods = edit_view_methods(view);
    if (request->Flags & FR_REPLACEALL)
        methods->replace_all(view, request->lpstrFindWhat, request->lpstrReplaceWith, match_case);
    else if (request->Flags & FR_REPLACE)
        methods->replace_selection(view, request->lpstrFindWhat, down, match_case, request->lpstrReplaceWith);
    else if (request->Flags & FR_FINDNEXT)
        methods->find_next(view, request->lpstrFindWhat, down, match_case);
    return 0;
}

BOOL MFC_THISCALL MfcEditViewInitializeReplace(MfcEditView *view) {
    const HWND window = edit_view_handle(view);
    MfcThreadStorage *thread = edit_view_thread();
    if (!window || (GetWindowLongW(window, GWL_STYLE) & ES_READONLY) || !thread || !*thread->edit_find_text)
        return FALSE;
    const BOOL match_case = (thread->edit_find_flags & FR_MATCHCASE) != 0;
    if (MfcEditViewSameAsSelected(view, thread->edit_find_text, match_case))
        return TRUE;
    if (!MfcEditViewFindText(view, thread->edit_find_text, (thread->edit_find_flags & FR_DOWN) != 0, match_case))
        edit_view_methods(view)->text_not_found(view, thread->edit_find_text);
    return FALSE;
}

#define EDIT_VIEW_COMMAND(Name, Message, First, Second) \
    void MFC_THISCALL MfcEditViewOnEdit##Name(MfcEditView *view) { \
        SendMessageW(edit_view_handle(view), Message, First, Second); \
    }
EDIT_VIEW_COMMAND(Clear, WM_CLEAR, 0, 0)
EDIT_VIEW_COMMAND(Copy, WM_COPY, 0, 0)
EDIT_VIEW_COMMAND(Cut, WM_CUT, 0, 0)
EDIT_VIEW_COMMAND(Paste, WM_PASTE, 0, 0)
EDIT_VIEW_COMMAND(SelectAll, EM_SETSEL, 0, -1)
EDIT_VIEW_COMMAND(Undo, WM_UNDO, 0, 0)
#undef EDIT_VIEW_COMMAND

void MFC_THISCALL MfcEditViewOnUpdateEditUndo(MfcEditView *view, MfcCommandUi *ui) {
    ui->vtable->enable(ui, SendMessageW(edit_view_handle(view), EM_CANUNDO, 0, 0) != 0);
}

void MFC_THISCALL MfcEditViewOnUpdateNeedClip(MfcEditView *view, MfcCommandUi *ui) {
    (void)view;
    ui->vtable->enable(ui, IsClipboardFormatAvailable(CF_UNICODETEXT) || IsClipboardFormatAvailable(CF_TEXT));
}

void MFC_THISCALL MfcEditViewOnUpdateNeedText(MfcEditView *view, MfcCommandUi *ui) {
    ui->vtable->enable(ui, MfcEditViewGetBufferLength(view) != 0);
}

void MFC_THISCALL MfcEditViewOnUpdateNeedFind(MfcEditView *view, MfcCommandUi *ui) {
    MfcThreadStorage *thread = edit_view_thread();
    ui->vtable->enable(ui, thread && *thread->edit_find_text && MfcEditViewGetBufferLength(view) != 0);
}

void MFC_THISCALL MfcEditViewOnUpdateNeedSelection(MfcEditView *view, MfcCommandUi *ui) {
    DWORD first, last;
    edit_view_selection(edit_view_handle(view), &first, &last);
    ui->vtable->enable(ui, first != last);
}

const MfcMessageMap *WINAPI MfcCtrlViewThisMessageMap(void) {
    static const MfcMessageMapEntry entries[] = {{0}};
    static const MfcMessageMap map = {MfcViewThisMessageMap, entries};
    return &map;
}

const MfcMessageMap *WINAPI MfcEditViewThisMessageMap(void) {
    enum {
        edit_clear = 0xe120, edit_copy = 0xe122, edit_cut = 0xe123, edit_find = 0xe124, edit_paste = 0xe125,
        edit_repeat = 0xe128, edit_replace = 0xe129, edit_select_all = 0xe12a, edit_undo = 0xe12b,
    };
#define EDIT_VIEW_ENTRY(id, method) {WM_COMMAND, 0, id, id, 58, MfcEditViewOnEdit##method}
#define EDIT_VIEW_UPDATE(id, method) {WM_COMMAND, (UINT)-1, id, id, 66, MfcEditViewOnUpdate##method}
    static const MfcMessageMapEntry entries[] = {
        EDIT_VIEW_ENTRY(edit_clear, Clear), EDIT_VIEW_ENTRY(edit_copy, Copy), EDIT_VIEW_ENTRY(edit_cut, Cut),
        EDIT_VIEW_ENTRY(edit_find, Find), EDIT_VIEW_ENTRY(edit_paste, Paste), EDIT_VIEW_ENTRY(edit_repeat, Repeat),
        EDIT_VIEW_ENTRY(edit_replace, Replace), EDIT_VIEW_ENTRY(edit_select_all, SelectAll), EDIT_VIEW_ENTRY(edit_undo, Undo),
        EDIT_VIEW_UPDATE(edit_clear, NeedSelection), EDIT_VIEW_UPDATE(edit_copy, NeedSelection),
        EDIT_VIEW_UPDATE(edit_cut, NeedSelection), EDIT_VIEW_UPDATE(edit_paste, NeedClip), EDIT_VIEW_UPDATE(edit_find, NeedText),
        EDIT_VIEW_UPDATE(edit_repeat, NeedFind), EDIT_VIEW_UPDATE(edit_replace, NeedText),
        EDIT_VIEW_UPDATE(edit_select_all, NeedText), EDIT_VIEW_UPDATE(edit_undo, EditUndo),
        {mfc_reflect_base + WM_COMMAND, EN_CHANGE, 0, 0, 59, MfcEditViewOnEditChange},
        {WM_CREATE, 0, 0, 0, 13, MfcEditViewOnCreate},
        {WM_DESTROY, 0, 0, 0, 19, MfcEditViewOnDestroy},
        {WM_SETFONT, 0, 0, 0, 88, MfcEditViewOnSetFont},
        {0xc000, 0, 0, 0, (UINT)(uintptr_t)&edit_view_find_message, MfcEditViewOnFindReplaceCommand},
        {WM_COMMAND, 0, 0xe107, 0xe107, 58, MfcViewOnFilePrint},
        {WM_COMMAND, 0, 0xe108, 0xe108, 58, MfcViewOnFilePrint},
        {0},
    };
#undef EDIT_VIEW_UPDATE
#undef EDIT_VIEW_ENTRY
    static const MfcMessageMap map = {MfcCtrlViewThisMessageMap, entries};
    if (!__atomic_load_n(&edit_view_find_message, __ATOMIC_RELAXED))
        __atomic_store_n(&edit_view_find_message, RegisterWindowMessageW(FINDMSGSTRINGW), __ATOMIC_RELAXED);
    return &map;
}

const MfcMessageMap *MFC_THISCALL MfcCtrlViewMessageMap(const void *window) {
    (void)window;
    return MfcCtrlViewThisMessageMap();
}

const MfcMessageMap *MFC_THISCALL MfcEditViewMessageMap(const void *window) {
    (void)window;
    return MfcEditViewThisMessageMap();
}

static const MfcRuntimeClass *MFC_THISCALL edit_view_runtime_class(const MfcWindow *window) {
    (void)window;
    return MfcClassCEditView();
}

static void MFC_THISCALL ctrl_view_draw(MfcView *view, void *dc) {
    (void)view;
    (void)dc;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Woverride-init"
static const MfcEditViewVtable edit_view_vtable = {
    .view = {
        .window = {
            .runtime_class = edit_view_runtime_class, .destroy = edit_view_delete,
            .object_slots = {MfcEditViewSerialize, MfcDefault_ret_0, MfcDefault_ret_4},
            .message_map = MfcEditViewMessageMap,
            MFC_VIEW_WINDOW_METHODS,
            .pre_create = MfcEditViewPreCreateWindow, .calc_window_rect = MfcEditViewCalcWindowRect,
        },
        MFC_VIEW_SLOTS,
        .on_draw = ctrl_view_draw,
        .on_prepare_dc = MfcEditViewOnPrepareDC, .on_prepare_printing = MfcEditViewOnPreparePrinting,
        .on_begin_printing = MfcEditViewOnBeginPrinting, .on_end_printing = MfcEditViewOnEndPrinting,
        .on_print = MfcEditViewOnPrint,
    },
    .find_next = MfcEditViewOnFindNext, .replace_selection = MfcEditViewOnReplaceSelection,
    .replace_all = MfcEditViewOnReplaceAll, .text_not_found = MfcEditViewOnTextNotFound,
    .delete_contents = MfcEditViewDeleteContents,
};
#pragma GCC diagnostic pop
