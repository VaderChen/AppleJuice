#include "mfc140u_app_abi.h"

typedef HWND (WINAPI *HtmlHelpProc)(HWND, const MfcAppChar *, UINT, DWORD_PTR);
#define MFC_HELP_TEXT_IMPL(name) #name
#define MFC_HELP_TEXT(name) MFC_HELP_TEXT_IMPL(name)
typedef void (__attribute__((thiscall)) *MfcWindowHelp)(MfcWindow *, DWORD_PTR, UINT);

enum {
    mfc_winhelp_slot=33,
    mfc_htmlhelp_slot=34,
    mfc_winhelp_internal_slot=35,
};

static HWND prepare_window_help(MfcWindow *window) {
    if(!window || !window->handle || !IsWindow(window->handle))
        return NULL;
    const HWND root=GetAncestor(window->handle,GA_ROOTOWNER);
    const HWND target=root?root:window->handle;
    SendMessageW(target,WM_CANCELMODE,0,0);
    return target;
}

static HtmlHelpProc html_help_proc(void) {
    EnterCriticalSection(&library_lock);
    HMODULE module=GetModuleHandleW(L"hhctrl.ocx");
    if(!module)
        module=LoadLibraryW(L"hhctrl.ocx");
    const HtmlHelpProc proc=module?(HtmlHelpProc)(void *)GetProcAddress(module,MFC_HELP_TEXT(MFC_APP_VARIANT(HtmlHelp))):NULL;
    LeaveCriticalSection(&library_lock);
    return proc;
}

void __attribute__((thiscall)) MfcWindowHtmlHelp(MfcWindow *window,DWORD_PTR data,UINT command) {
    const MfcWinApp *app=(const MfcWinApp *)AfxGetModuleState()->application;
    if(!app || !app->help_path)
        return;
    const HWND target=prepare_window_help(window);
    const HtmlHelpProc show=target?html_help_proc():NULL;
    if(show)
        show(target,app->help_path,command,data);
}

void __attribute__((thiscall)) MfcWindowWinHelp(MfcWindow *window,DWORD_PTR data,UINT command) {
    const MfcWinApp *app=(const MfcWinApp *)AfxGetModuleState()->application;
    if(!app || !app->help_path)
        return;
    const HWND target=prepare_window_help(window);
    if(target)
        MFC_APP_VARIANT(WinHelp)(target,app->help_path,command==HELP_FINDER?HELP_CONTENTS:command,data);
}

static void window_help(MfcWindow *window,unsigned slot,MfcWindowHelp fallback,DWORD_PTR data,UINT command) {
    const void * const *vtable=(const void * const *)window->vtable;
    const MfcWindowHelp method=vtable?(MfcWindowHelp)vtable[slot]:NULL;
    (method?method:fallback)(window,data,command);
}

void __attribute__((thiscall)) MfcWindowWinHelpInternal(MfcWindow *window,DWORD_PTR data,UINT command) {
    const MfcWinApp *app=(const MfcWinApp *)AfxGetModuleState()->application;
    if(app && app->help_type==1){
        if(command==HELP_CONTEXT)command=0xf;
        else if(command==HELP_CONTENTS)command=1;
        else if(command==HELP_FINDER)command=0;
        window_help(window,mfc_htmlhelp_slot,MfcWindowHtmlHelp,data,command);
    }else
        window_help(window,mfc_winhelp_slot,MfcWindowWinHelp,data,command);
}

static void app_help(MfcWinApp *app,unsigned slot,MfcWindowHelp fallback,DWORD_PTR data,UINT command) {
    const MfcWinThreadVtable *vtable=app->thread.vtable;
    const MfcGetMainWindow find=vtable?vtable->get_main_window:NULL;
    MfcWindow *window=find?find(&app->thread):app->thread.main_window;
    if(!window)
        return;
    app->help_mode=0;
    PostMessageW(window->handle,MFC_WM_KICKIDLE,0,0);
    window_help(window,slot,fallback,data,command);
}

void __attribute__((thiscall)) MfcAppHtmlHelp(MfcWinApp *app,DWORD_PTR data,UINT command) {
    app_help(app,mfc_htmlhelp_slot,MfcWindowHtmlHelp,data,command);
}

void __attribute__((thiscall)) MfcAppWinHelpInternal(MfcWinApp *app,DWORD_PTR data,UINT command) {
    app_help(app,mfc_winhelp_internal_slot,MfcWindowWinHelpInternal,data,command);
}

void __attribute__((thiscall)) MfcAppWinHelp(MfcWinApp *app,DWORD_PTR data,UINT command) {
    app_help(app,mfc_winhelp_slot,MfcWindowWinHelp,data,command);
}
