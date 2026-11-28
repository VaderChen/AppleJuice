/* OLE 屬性頁保留在客體 COM apartment；視窗、分頁與模態訊息迴圈由 PropertySheetW 管理。 */
#define COBJMACROS
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <olectl.h>
#include <commctrl.h>
#include <limits.h>

static const IID unknown_iid={0,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const IID page_iid={0xb196b28d,0xbab4,0x101a,{0xb6,0x9c,0,0xaa,0,0x34,0x1d,7}};
static const IID site_iid={0xb196b28c,0xbab4,0x101a,{0xb6,0x9c,0,0xaa,0,0x34,0x1d,7}};
static const IID page2_iid={0x01e44665,0x24ac,0x101b,{0x84,0xed,8,0,0x2b,0x2e,0xc7,0x13}};
static const IID browsing_iid={0x376bd3aa,0x3845,0x101b,{0x84,0xed,8,0,0x2b,0x2e,0xc7,0x13}};

typedef struct PageSite PageSite;
typedef struct {
    PageSite* visible;
    HRESULT activation_result;
} Frame;

struct PageSite {
    IPropertyPageSite iface;
    LONG refs;
    LCID locale;
    CLSID clsid;
    Frame* frame;
    IPropertyPage* page;
    PROPPAGEINFO info;
    HWND window;
    DISPID edit_property;
    BOOL attached,has_objects,active,dirty;
    struct {DLGTEMPLATE header; WORD menu,window_class,title;} dialog;
};

static BOOL same_guid(REFGUID a,REFGUID b){
    const BYTE* x=(const BYTE*)a;
    const BYTE* y=(const BYTE*)b;
    for(UINT i=0;i<sizeof(GUID);++i)if(x[i]!=y[i])return FALSE;
    return TRUE;
}
static ULONG STDMETHODCALLTYPE site_addref(IPropertyPageSite* iface){
    return (ULONG)InterlockedIncrement(&((PageSite*)iface)->refs);
}
static ULONG STDMETHODCALLTYPE site_release(IPropertyPageSite* iface){
    PageSite* site=(PageSite*)iface;
    ULONG refs=(ULONG)InterlockedDecrement(&site->refs);
    if(!refs)LocalFree(site);
    return refs;
}
static HRESULT STDMETHODCALLTYPE site_query(IPropertyPageSite* iface,REFIID iid,void** out){
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_POINTER;
    if(!same_guid(iid,&unknown_iid) && !same_guid(iid,&site_iid))return E_NOINTERFACE;
    site_addref(iface);
    *out=iface;
    return S_OK;
}
static BOOL page_dirty(PageSite* site){
    HRESULT hr=IPropertyPage_IsPageDirty(site->page);
    if(hr==S_OK || hr==S_FALSE)site->dirty=hr==S_OK;
    return site->dirty;
}
static HRESULT STDMETHODCALLTYPE site_status(IPropertyPageSite* iface,DWORD flags){
    PageSite* site=(PageSite*)iface;
    if(!flags || (flags&~(PROPPAGESTATUS_DIRTY|PROPPAGESTATUS_CLEAN|PROPPAGESTATUS_VALIDATE)))return E_INVALIDARG;
    if(flags&PROPPAGESTATUS_DIRTY)site->dirty=TRUE;
    if(flags&PROPPAGESTATUS_CLEAN)site->dirty=FALSE;
    if(site->window && site->page){
        HWND sheet=GetParent(site->window);
        SendMessageW(sheet,page_dirty(site)?PSM_CHANGED:PSM_UNCHANGED,(WPARAM)site->window,0);
    }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE site_locale(IPropertyPageSite* iface,LCID* out){
    if(!out)return E_POINTER;
    *out=((PageSite*)iface)->locale;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE site_container(IPropertyPageSite* iface,IUnknown** out){
    (void)iface;
    if(!out)return E_POINTER;
    *out=NULL;
    return E_NOTIMPL;
}
static HRESULT STDMETHODCALLTYPE site_accelerator(IPropertyPageSite* iface,MSG* message){
    (void)iface;(void)message;
    return E_NOTIMPL;
}
static IPropertyPageSiteVtbl site_vtable={site_query,site_addref,site_release,site_status,
                                          site_locale,site_container,site_accelerator};

static void close_page(PageSite* site){
    HWND window=site->window;
    site->window=NULL;
    if(site->frame && site->frame->visible==site){
        site->frame->visible=NULL;
        if(site->active)IPropertyPage_Show(site->page,SW_HIDE);
    }
    if(site->active){
        site->active=FALSE;
        IPropertyPage_Deactivate(site->page);
    }
    if(window)SetWindowLongPtrW(window,DWLP_USER,0);
}
static void release_page(PageSite* site){
    close_page(site);
    site->frame=NULL;
    if(site->page){
        if(site->has_objects)IPropertyPage_SetObjects(site->page,0,NULL);
        if(site->attached)IPropertyPage_SetPageSite(site->page,NULL);
        IPropertyPage_Release(site->page);
        site->page=NULL;
    }
    CoTaskMemFree(site->info.pszTitle);
    CoTaskMemFree(site->info.pszDocString);
    CoTaskMemFree(site->info.pszHelpFile);
    site_release(&site->iface);
}

static HRESULT show_page(PageSite* site){
    HRESULT hr;
    if(!site->active){
        RECT area;
        if(!GetClientRect(site->window,&area))return E_UNEXPECTED;
        hr=IPropertyPage_Activate(site->page,site->window,&area,TRUE);
        if(FAILED(hr))return hr;
        site->active=TRUE;
    }
    Frame* frame=site->frame;
    if(frame->visible!=site){
        hr=IPropertyPage_Show(site->page,SW_SHOW);
        if(FAILED(hr))return hr;
        if(frame->visible)IPropertyPage_Show(frame->visible->page,SW_HIDE);
        frame->visible=site;
    }
    if(site->edit_property!=DISPID_UNKNOWN){
        IPropertyPage2* extended=NULL;
        DISPID property=site->edit_property;
        site->edit_property=DISPID_UNKNOWN;
        if(SUCCEEDED(IPropertyPage_QueryInterface(site->page,&page2_iid,(void**)&extended))){
            IPropertyPage2_EditProperty(extended,property);
            IPropertyPage2_Release(extended);
        }
    }
    SendMessageW(GetParent(site->window),page_dirty(site)?PSM_CHANGED:PSM_UNCHANGED,(WPARAM)site->window,0);
    return S_OK;
}

static WCHAR* help_directory(REFCLSID clsid){
    WCHAR key[64]=L"CLSID\\";
    if(!StringFromGUID2(clsid,key+6,39))return NULL;
    for(unsigned i=0;i<2;++i){
        lstrcpyW(key+44,i?L"\\InprocServer32":L"\\HelpDir");
        DWORD bytes=0;
        if(RegGetValueW(HKEY_CLASSES_ROOT,key,NULL,RRF_RT_REG_SZ,NULL,NULL,&bytes)!=ERROR_SUCCESS || bytes<sizeof(WCHAR))continue;
        WCHAR* path=LocalAlloc(LMEM_FIXED,bytes);
        if(!path)return NULL;
        if(RegGetValueW(HKEY_CLASSES_ROOT,key,NULL,RRF_RT_REG_SZ,NULL,path,&bytes)!=ERROR_SUCCESS){
            LocalFree(path);
            continue;
        }
        if(i){
            WCHAR* separator=NULL;
            for(WCHAR* p=path;*p;++p)if(*p==L'\\' || *p==L'/')separator=p;
            if(!separator){LocalFree(path);continue;}
            separator[1]=0;
        }
        return path;
    }
    return NULL;
}
static void page_help(PageSite* site){
    WCHAR* dir=help_directory(&site->clsid);
    if(FAILED(IPropertyPage_Help(site->page,dir)) && site->info.pszHelpFile){
        const WCHAR* file=site->info.pszHelpFile;
        WCHAR* joined=NULL;
        if(dir && *dir && *file && file[0]!=L'\\' && file[0]!=L'/' && file[1]!=L':'){
            SIZE_T a=(SIZE_T)lstrlenW(dir),b=(SIZE_T)lstrlenW(file);
            SIZE_T limit=(SIZE_T)-1/sizeof(WCHAR);
            if(a<=limit-2 && b<=limit-2-a)joined=LocalAlloc(LMEM_FIXED,(a+b+2)*sizeof(WCHAR));
            if(joined){
                lstrcpyW(joined,dir);
                if(dir[a-1]!=L'\\' && dir[a-1]!=L'/')joined[a++]=L'\\';
                lstrcpyW(joined+a,file);
                file=joined;
            }
        }
        WinHelpW(site->window,file,site->info.dwHelpContext?HELP_CONTEXT:HELP_CONTENTS,site->info.dwHelpContext);
        LocalFree(joined);
    }
    LocalFree(dir);
}

/* 模態迴圈及 PSM_ISDIALOGMESSAGE 共用通知；每次通知在自身客體堆疊保有 MSG 指標。 */
__declspec(dllexport) BOOL WINAPI SheetDialogMessage(HWND sheet,HWND page,MSG* message,BOOL wide){
    if(!message || (message->hwnd!=sheet && !IsChild(sheet,message->hwnd)))return FALSE;
    if(page && message->message>=WM_KEYFIRST && message->message<=WM_KEYLAST){
        PSHNOTIFY key={{sheet,0,PSN_TRANSLATEACCELERATOR},(LPARAM)message};
        if(SendMessageW(page,WM_NOTIFY,0,(LPARAM)&key)==PSNRET_MESSAGEHANDLED)return TRUE;
    }
    return wide?IsDialogMessageW(sheet,message):IsDialogMessageA(sheet,message);
}

static INT_PTR CALLBACK page_dialog(HWND window,UINT message,WPARAM wparam,LPARAM lparam){
    (void)wparam;
    if(message==WM_INITDIALOG){
        const PROPSHEETPAGEW* descriptor=(const PROPSHEETPAGEW*)lparam;
        PageSite* site=(PageSite*)descriptor->lParam;
        site->window=window;
        SetWindowLongPtrW(window,DWLP_USER,(LONG_PTR)site);
        return TRUE;
    }
    PageSite* site=(PageSite*)GetWindowLongPtrW(window,DWLP_USER);
    if(!site)return FALSE;
    if(message==WM_DESTROY){
        close_page(site);
        return FALSE;
    }
    if(message==WM_SIZE && site->active){
        RECT area;
        if(GetClientRect(window,&area))IPropertyPage_Move(site->page,&area);
    }
    if(message!=WM_NOTIFY || !lparam)return FALSE;
    const PSHNOTIFY* notification=(const PSHNOTIFY*)lparam;
    if(notification->hdr.hwndFrom!=GetParent(window))return FALSE;
    LONG_PTR result=0;
    switch(notification->hdr.code){
    case PSN_SETACTIVE:{
        HRESULT hr=show_page(site);
        if(FAILED(hr)){
            site->frame->activation_result=hr;
            PostMessageW(GetParent(window),WM_COMMAND,IDCANCEL,0);
            result=-1;
        }
        break;
    }
    case PSN_APPLY:
        if(page_dirty(site) && FAILED(IPropertyPage_Apply(site->page)))result=PSNRET_INVALID;
        else site->dirty=FALSE;
        break;
    case PSN_HELP:
        page_help(site);
        break;
    case PSN_TRANSLATEACCELERATOR:
        if(notification->lParam && IPropertyPage_TranslateAccelerator(site->page,(MSG*)notification->lParam)==S_OK)
            result=PSNRET_MESSAGEHANDLED;
        break;
    default:
        return FALSE;
    }
    SetWindowLongPtrW(window,DWLP_MSGRESULT,result);
    return TRUE;
}

static HRESULT prepare_page(Frame* frame,const OCPFIPARAMS* params,REFCLSID clsid,DWORD units,PROPSHEETPAGEW* desc){
    PageSite* site=LocalAlloc(LPTR,sizeof(*site));
    if(!site)return E_OUTOFMEMORY;
    site->iface.lpVtbl=&site_vtable;
    site->refs=1;
    site->locale=params->lcid;
    site->frame=frame;
    site->clsid=*clsid;
    site->edit_property=DISPID_UNKNOWN;
    HRESULT hr=CoCreateInstance(clsid,NULL,CLSCTX_INPROC_SERVER,&page_iid,(void**)&site->page);
    if(SUCCEEDED(hr)){
        hr=IPropertyPage_SetPageSite(site->page,&site->iface);
        site->attached=SUCCEEDED(hr);
    }
    if(SUCCEEDED(hr)){
        hr=IPropertyPage_SetObjects(site->page,params->cObjects,params->lplpUnk);
        site->has_objects=SUCCEEDED(hr) && params->cObjects!=0;
    }
    if(SUCCEEDED(hr)){
        site->info.cb=sizeof(site->info);
        hr=IPropertyPage_GetPageInfo(site->page,&site->info);
    }
    if(SUCCEEDED(hr)){
        int width=MulDiv(site->info.size.cx,4,LOWORD(units));
        int height=MulDiv(site->info.size.cy,8,HIWORD(units));
        if(width<0 || height<0 || width>SHRT_MAX || height>SHRT_MAX)hr=E_INVALIDARG;
        else{
            site->dialog.header.style=WS_CHILD|DS_CONTROL|WS_CLIPCHILDREN;
            site->dialog.header.cx=(short)width;
            site->dialog.header.cy=(short)height;
            desc->dwSize=sizeof(*desc);
            desc->dwFlags=PSP_DLGINDIRECT|PSP_USETITLE;
            if(site->info.pszHelpFile || site->info.dwHelpContext)desc->dwFlags|=PSP_HASHELP;
            desc->pResource=&site->dialog.header;
            desc->pszTitle=site->info.pszTitle?site->info.pszTitle:L"";
            desc->pfnDlgProc=page_dialog;
            desc->lParam=(LPARAM)site;
        }
    }
    if(FAILED(hr))release_page(site);
    return hr;
}

static BOOL initial_page(const OCPFIPARAMS* params,CLSID* clsid){
    if(params->dispidInitialProperty==DISPID_UNKNOWN || !params->cObjects)return FALSE;
    IPerPropertyBrowsing* browser=NULL;
    HRESULT hr=IUnknown_QueryInterface(params->lplpUnk[0],&browsing_iid,(void**)&browser);
    if(FAILED(hr))return FALSE;
    hr=IPerPropertyBrowsing_MapPropertyToPage(browser,params->dispidInitialProperty,clsid);
    IPerPropertyBrowsing_Release(browser);
    return hr==S_OK;
}

__declspec(dllexport) HRESULT WINAPI FrameFromParams(OCPFIPARAMS* params){
    if(!params)return E_POINTER;
    if(params->cbStructSize!=sizeof(*params))return E_INVALIDARG;
    if(!params->lpPages || (params->cObjects && !params->lplpUnk))return E_POINTER;
    if(!params->cPages)return E_INVALIDARG;
    for(ULONG i=0;i<params->cObjects;++i)if(!params->lplpUnk[i])return E_POINTER;
    SIZE_T bytes;
    if(__builtin_mul_overflow((SIZE_T)params->cPages,sizeof(PROPSHEETPAGEW),&bytes))return E_OUTOFMEMORY;
    PROPSHEETPAGEW* pages=LocalAlloc(LPTR,bytes);
    if(!pages)return E_OUTOFMEMORY;
    CLSID focus;
    BOOL mapped=initial_page(params,&focus);
    Frame frame={NULL,S_OK};
    PROPSHEETHEADERW header={0};
    header.dwSize=sizeof(header);
    header.dwFlags=PSH_PROPSHEETPAGE;
    header.hwndParent=params->hWndOwner;
    header.pszCaption=params->lpszCaption?params->lpszCaption:L"Properties";
    header.ppsp=pages;
    DWORD units=GetDialogBaseUnits();
    HRESULT result=E_UNEXPECTED;
    for(ULONG i=0;i<params->cPages;++i){
        PROPSHEETPAGEW* page=&pages[header.nPages];
        HRESULT hr=prepare_page(&frame,params,&params->lpPages[i],units,page);
        if(FAILED(hr)){
            result=hr;
            if(hr==E_OUTOFMEMORY)goto finished;
            continue;
        }
        if(mapped && same_guid(&focus,&params->lpPages[i])){
            header.nStartPage=header.nPages;
            ((PageSite*)page->lParam)->edit_property=params->dispidInitialProperty;
            mapped=FALSE;
        }
        ++header.nPages;
    }
    if(header.nPages){
        INT_PTR rc=PropertySheetW(&header);
        result=frame.activation_result;
        if(rc==-1 && SUCCEEDED(result)){
            DWORD error=GetLastError();
            result=error?HRESULT_FROM_WIN32(error):E_UNEXPECTED;
        }
    }
finished:
    while(header.nPages)release_page((PageSite*)pages[--header.nPages].lParam);
    LocalFree(pages);
    return result;
}

__declspec(dllexport) HRESULT WINAPI FrameFromArgs(HWND owner,UINT x,UINT y,LPCOLESTR caption,
        ULONG object_count,IUnknown** objects,ULONG page_count,CLSID* classes,LCID locale,DWORD reserved,void* extra){
    if(reserved || extra)return E_INVALIDARG;
    OCPFIPARAMS params={sizeof(params),owner,(int)x,(int)y,caption,object_count,objects,page_count,classes,locale,DISPID_UNKNOWN};
    return FrameFromParams(&params);
}
