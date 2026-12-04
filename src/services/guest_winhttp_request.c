// WinHttpRequest 的客體 COM 介面共用 WinHTTP handle、排程與原生 HTTP 傳輸。
#define COBJMACROS
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <httprequest.h>
#include <httprequestid.h>
#include <winhttp.h>
#include <shlwapi.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include "winhttp_com_registration.h"

#define HR_WINHTTP(code) HRESULT_FROM_WIN32(ERROR_WINHTTP_##code)
#define DEFAULT_AGENT L"Mozilla/4.0 (compatible; Win32; WinHttp.WinHttpRequest.5)"
#define STRING_LIMIT 32767U

static const CLSID request_class={0x2087c2f4,0x2cef,0x4953,{0xa8,0xab,0x66,0x77,0x9b,0x67,0x04,0x95}};
static const IID request_iid={0x016fe2ec,0xb2c8,0x45f8,{0xb2,0x3b,0x39,0xe5,0x3a,0x75,0x39,0x6b}};
static volatile LONG live_objects,server_locks;

enum RequestState { CLOSED, OPEN, PENDING, DONE };
typedef struct {
    IWinHttpRequest iface;
    LONG refs;
    SRWLOCK mutex;
    enum RequestState state;
    HINTERNET session,request;
    HANDLE finished;
    DWORD access,certificate_flags,max_redirects,protocols;
    LONG timeouts[4];
    BSTR agent,proxy,bypass,url;
    BSTR username[2],password[2];
    BYTE *body;
    DWORD body_size;
    HRESULT result;
    BOOL cached,async,redirects,allow_downgrade;
} Request;

typedef struct {
    Request *owner;
    HINTERNET request;
    HMODULE module;
} Transfer;

static HRESULT win_error(void) {
    DWORD error=GetLastError();
    return error?HRESULT_FROM_WIN32(error):E_FAIL;
}
static void *alloc(SIZE_T size) { return HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,size); }
static void dealloc(void *p) { if(p)HeapFree(GetProcessHeap(),0,p); }
static BOOL valid_text(BSTR s) {
    UINT n=SysStringLen(s);
    return n<=STRING_LIMIT && (!n || (UINT)lstrlenW(s)==n);
}
static HRESULT convert_variant(VARIANT *out,VARIANT *in,VARTYPE type) {
    VariantInit(out);
    return VariantChangeType(out,in,VARIANT_NOVALUEPROP,type);
}
static BOOL optional(const VARIANT *v) {
    return V_VT(v)==VT_EMPTY || (V_VT(v)==VT_ERROR && V_ERROR(v)==DISP_E_PARAMNOTFOUND);
}
static HRESULT ready(Request *r) {
    return r->state==DONE?r->result:HR_WINHTTP(INCORRECT_HANDLE_STATE);
}
static DWORD redirect_policy(BOOL enabled,BOOL allow_downgrade) {
    if(!enabled)return WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    return allow_downgrade?WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS:WINHTTP_OPTION_REDIRECT_POLICY_DEFAULT;
}
static void close_request(Request *r) {
    if(r->request)WinHttpCloseHandle(r->request);
    if(r->session)WinHttpCloseHandle(r->session);
    r->session=r->request=NULL;
    if(r->finished){SetEvent(r->finished);CloseHandle(r->finished);r->finished=NULL;}
    SysFreeString(r->url);r->url=NULL;
    for(unsigned i=0;i<2;++i){
        SysFreeString(r->username[i]);r->username[i]=NULL;
        SysFreeString(r->password[i]);r->password[i]=NULL;
    }
    dealloc(r->body);r->body=NULL;r->body_size=0;r->cached=FALSE;
    r->state=CLOSED;
}
static HRESULT WINAPI request_query(IWinHttpRequest *self,REFIID id,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!id)return E_INVALIDARG;
    if(!IsEqualGUID(id,&IID_IUnknown) && !IsEqualGUID(id,&IID_IDispatch) && !IsEqualGUID(id,&request_iid))
        return E_NOINTERFACE;
    *out=self;IWinHttpRequest_AddRef(self);return S_OK;
}
static ULONG WINAPI request_add(IWinHttpRequest *self) {
    return InterlockedIncrement(&((Request *)self)->refs);
}
static ULONG WINAPI request_release(IWinHttpRequest *self) {
    Request *r=(Request *)self;
    ULONG refs=InterlockedDecrement(&r->refs);
    if(!refs){
        close_request(r);
        SysFreeString(r->agent);SysFreeString(r->proxy);SysFreeString(r->bypass);
        dealloc(r);InterlockedDecrement(&live_objects);
    }
    return refs;
}
static HRESULT WINAPI open_request(IWinHttpRequest *self,BSTR method,BSTR url,VARIANT async) {
    Request *r=(Request *)self;
    if(!SysStringLen(method) || !SysStringLen(url) || !valid_text(method) || !valid_text(url))return E_INVALIDARG;
    BOOL asynchronous=FALSE;
    if(!optional(&async)){
        VARIANT flag;
        HRESULT hr=convert_variant(&flag,&async,VT_BOOL);
        if(FAILED(hr))return hr;
        asynchronous=V_BOOL(&flag)!=VARIANT_FALSE;
    }
    URL_COMPONENTS parts={.dwStructSize=sizeof(parts),.dwHostNameLength=1,.dwUrlPathLength=1,.dwExtraInfoLength=1};
    if(!WinHttpCrackUrl(url,SysStringLen(url),ICU_REJECT_USERPWD,&parts))return win_error();
    BSTR hostname=SysAllocStringLen(parts.lpszHostName,parts.dwHostNameLength);
    BSTR address=SysAllocStringLen(url,SysStringLen(url));
    // 路徑及 query 保留原編碼，URL fragment 留在客體。
    DWORD query=0;
    while(query<parts.dwExtraInfoLength && parts.lpszExtraInfo[query]!=L'#')++query;
    DWORD path_size=parts.dwUrlPathLength?parts.dwUrlPathLength:1;
    WCHAR *path=alloc((path_size+query+1)*sizeof(WCHAR));
    if(!hostname || !address || !path){
        SysFreeString(hostname);SysFreeString(address);dealloc(path);return E_OUTOFMEMORY;
    }
    if(parts.dwUrlPathLength)memcpy(path,parts.lpszUrlPath,path_size*sizeof(WCHAR));
    else path[0]=L'/';
    if(query)memcpy(path+path_size,parts.lpszExtraInfo,query*sizeof(WCHAR));
    AcquireSRWLockExclusive(&r->mutex);
    close_request(r);
    HINTERNET connection=NULL;
    HRESULT hr=S_OK;
    r->session=WinHttpOpen(r->agent?r->agent:DEFAULT_AGENT,r->access,r->proxy,r->bypass,0);
    if(r->session)connection=WinHttpConnect(r->session,hostname,parts.nPort,0);
    if(connection)
        r->request=WinHttpOpenRequest(connection,method,path,NULL,NULL,NULL,
                                      parts.nScheme==INTERNET_SCHEME_HTTPS?WINHTTP_FLAG_SECURE:0);
    DWORD redirects=redirect_policy(r->redirects,r->allow_downgrade);
    if(!r->request || !WinHttpSetTimeouts(r->request,r->timeouts[0],r->timeouts[1],r->timeouts[2],r->timeouts[3]) ||
       (r->certificate_flags && !WinHttpSetOption(r->request,WINHTTP_OPTION_SECURITY_FLAGS,&r->certificate_flags,sizeof(DWORD))) ||
       (r->protocols && !WinHttpSetOption(r->request,WINHTTP_OPTION_SECURE_PROTOCOLS,&r->protocols,sizeof(DWORD))) ||
       !WinHttpSetOption(r->request,WINHTTP_OPTION_REDIRECT_POLICY,&redirects,sizeof(DWORD)) ||
       !WinHttpSetOption(r->request,WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS,&r->max_redirects,sizeof(DWORD)))
        hr=win_error();
    if(SUCCEEDED(hr)){
        r->finished=CreateEventW(NULL,TRUE,FALSE,NULL);
        if(!r->finished)hr=win_error();
    }
    if(SUCCEEDED(hr)){
        r->url=address;address=NULL;r->async=asynchronous;r->state=OPEN;
    }else close_request(r);
    ReleaseSRWLockExclusive(&r->mutex);
    SysFreeString(hostname);SysFreeString(address);dealloc(path);return hr;
}
static HRESULT WINAPI set_proxy(IWinHttpRequest *self,HTTPREQUEST_PROXY_SETTING setting,VARIANT server,VARIANT bypass) {
    Request *r=(Request *)self;
    if(setting!=HTTPREQUEST_PROXYSETTING_DEFAULT && setting!=HTTPREQUEST_PROXYSETTING_DIRECT &&
       setting!=HTTPREQUEST_PROXYSETTING_PROXY)return E_INVALIDARG;
    VARIANT proxy={0},list={0};
    DWORD access=setting==HTTPREQUEST_PROXYSETTING_PROXY?WINHTTP_ACCESS_TYPE_NAMED_PROXY:
                 setting==HTTPREQUEST_PROXYSETTING_DIRECT?WINHTTP_ACCESS_TYPE_NO_PROXY:WINHTTP_ACCESS_TYPE_DEFAULT_PROXY;
    HRESULT hr=S_OK;
    if(access==WINHTTP_ACCESS_TYPE_NAMED_PROXY){
        hr=convert_variant(&proxy,&server,VT_BSTR);
        if(SUCCEEDED(hr) && !optional(&bypass))hr=convert_variant(&list,&bypass,VT_BSTR);
        if(SUCCEEDED(hr) && (!SysStringLen(V_BSTR(&proxy)) || !valid_text(V_BSTR(&proxy)) || !valid_text(V_BSTR(&list))))
            hr=E_INVALIDARG;
    }
    if(SUCCEEDED(hr)){
        AcquireSRWLockExclusive(&r->mutex);
        WINHTTP_PROXY_INFO info={access,V_BSTR(&proxy),V_BSTR(&list)};
        if(r->state==PENDING)hr=HR_WINHTTP(INCORRECT_HANDLE_STATE);
        else if(r->state==OPEN && !WinHttpSetOption(r->request,WINHTTP_OPTION_PROXY,&info,sizeof(info)))hr=win_error();
        if(SUCCEEDED(hr)){
            SysFreeString(r->proxy);SysFreeString(r->bypass);
            r->access=access;r->proxy=V_BSTR(&proxy);r->bypass=V_BSTR(&list);
            VariantInit(&proxy);VariantInit(&list);
        }
        ReleaseSRWLockExclusive(&r->mutex);
    }
    VariantClear(&proxy);VariantClear(&list);return hr;
}
static HRESULT WINAPI set_credentials(IWinHttpRequest *self,BSTR user,BSTR password,HTTPREQUEST_SETCREDENTIALS_FLAGS target) {
    Request *r=(Request *)self;
    if((target!=HTTPREQUEST_SETCREDENTIALS_FOR_SERVER && target!=HTTPREQUEST_SETCREDENTIALS_FOR_PROXY) ||
       !valid_text(user) || !valid_text(password))return E_INVALIDARG;
    BSTR name=SysAllocStringLen(user,SysStringLen(user));
    BSTR secret=SysAllocStringLen(password,SysStringLen(password));
    if(!name || !secret){SysFreeString(name);SysFreeString(secret);return E_OUTOFMEMORY;}
    AcquireSRWLockExclusive(&r->mutex);
    HRESULT hr=HR_WINHTTP(INCORRECT_HANDLE_STATE);
    if(r->state==OPEN){
        SysFreeString(r->username[target]);SysFreeString(r->password[target]);
        r->username[target]=name;r->password[target]=secret;
        name=secret=NULL;hr=S_OK;
    }
    ReleaseSRWLockExclusive(&r->mutex);
    SysFreeString(name);SysFreeString(secret);return hr;
}
static HRESULT WINAPI set_header(IWinHttpRequest *self,BSTR name,BSTR value) {
    Request *r=(Request *)self;
    UINT n=SysStringLen(name),v=SysStringLen(value);
    if(!n || !valid_text(name) || !valid_text(value) || wcspbrk(name,L":\r\n") ||
       (value && wcspbrk(value,L"\r\n")))return E_INVALIDARG;
    WCHAR *header=alloc((n+v+3)*sizeof(WCHAR));
    if(!header)return E_OUTOFMEMORY;
    memcpy(header,name,n*sizeof(WCHAR));header[n]=L':';header[n+1]=L' ';
    if(v)memcpy(header+n+2,value,v*sizeof(WCHAR));
    AcquireSRWLockExclusive(&r->mutex);
    HRESULT hr=r->state!=OPEN?HR_WINHTTP(INCORRECT_HANDLE_STATE):
        WinHttpAddRequestHeaders(r->request,header,n+v+2,WINHTTP_ADDREQ_FLAG_ADD|WINHTTP_ADDREQ_FLAG_REPLACE)?S_OK:win_error();
    ReleaseSRWLockExclusive(&r->mutex);dealloc(header);return hr;
}

static void finish_transfer(Request *r,HINTERNET request,HRESULT result) {
    AcquireSRWLockExclusive(&r->mutex);
    if(r->state==PENDING && r->request==request){
        r->result=result;r->state=DONE;SetEvent(r->finished);
    }
    ReleaseSRWLockExclusive(&r->mutex);
}
static DWORD WINAPI receive_async(void *context) {
    Transfer work=*(Transfer *)context;
    dealloc(context);
    HRESULT hr=WinHttpReceiveResponse(work.request,NULL)?S_OK:win_error();
    finish_transfer(work.owner,work.request,hr);
    IWinHttpRequest_Release(&work.owner->iface);
    FreeLibraryAndExitThread(work.module,0);
    return 0;
}
static HRESULT encode_body(const VARIANT *value,BYTE **encoded,DWORD *size,SAFEARRAY **locked) {
    if(optional(value) || V_VT(value)==VT_NULL)return S_OK;
    if(V_VT(value)==VT_BSTR){
        UINT count=SysStringLen(V_BSTR(value));
        if(!count)return S_OK;
        if(count>INT_MAX)return E_INVALIDARG;
        int bytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,V_BSTR(value),count,NULL,0,NULL,NULL);
        if(!bytes)return win_error();
        if(bytes>16*1024*1024)return E_INVALIDARG;
        BYTE *data=alloc(bytes);if(!data)return E_OUTOFMEMORY;
        if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,V_BSTR(value),count,(char *)data,bytes,NULL,NULL)){
            HRESULT hr=win_error();dealloc(data);return hr;
        }
        *encoded=data;*size=bytes;return S_OK;
    }
    if(V_VT(value)!=(VT_ARRAY|VT_UI1))return DISP_E_TYPEMISMATCH;
    SAFEARRAY *array=V_ARRAY(value);
    if(!array || SafeArrayGetDim(array)!=1)return DISP_E_TYPEMISMATCH;
    LONG first,last;
    HRESULT hr=SafeArrayGetLBound(array,1,&first);
    if(SUCCEEDED(hr))hr=SafeArrayGetUBound(array,1,&last);
    if(FAILED(hr))return hr;
    int64_t count=(int64_t)last-first+1;
    if(count<0 || count>16*1024*1024)return E_INVALIDARG;
    hr=SafeArrayAccessData(array,(void **)encoded);
    if(SUCCEEDED(hr)){*locked=array;*size=(DWORD)count;}
    return hr;
}
static HRESULT apply_credentials(Request *r) {
    static const DWORD options[2][2]={
        {WINHTTP_OPTION_USERNAME,WINHTTP_OPTION_PASSWORD},{WINHTTP_OPTION_PROXY_USERNAME,WINHTTP_OPTION_PROXY_PASSWORD}
    };
    // WinHTTP 的選項保留原生傳輸的認證協商與跨來源重新導向限制。
    for(unsigned i=0;i<2;++i)if(r->username[i]){
        if(!WinHttpSetOption(r->request,options[i][0],r->username[i],(SysStringLen(r->username[i])+1)*sizeof(WCHAR)) ||
           !WinHttpSetOption(r->request,options[i][1],r->password[i],(SysStringLen(r->password[i])+1)*sizeof(WCHAR)))
            return win_error();
    }
    return S_OK;
}
static HRESULT WINAPI send_request(IWinHttpRequest *self,VARIANT input) {
    Request *r=(Request *)self;
    VARIANT indirect;
    VariantInit(&indirect);
    HRESULT hr=S_OK;
    BYTE *body=NULL;DWORD size=0;SAFEARRAY *locked=NULL;
    if(V_VT(&input)&VT_BYREF){
        hr=VariantCopyInd(&indirect,&input);
        if(SUCCEEDED(hr))input=indirect;
    }
    if(SUCCEEDED(hr))hr=encode_body(&input,&body,&size,&locked);
    if(SUCCEEDED(hr)){
        AcquireSRWLockExclusive(&r->mutex);
        HINTERNET request=r->request;
        BOOL synchronous=!r->async;
        hr=r->state==OPEN?apply_credentials(r):HR_WINHTTP(INCORRECT_HANDLE_STATE);
        if(SUCCEEDED(hr) && !WinHttpSendRequest(request,NULL,0,body,size,size,0))hr=win_error();
        if(SUCCEEDED(hr)){
            r->state=PENDING;
            if(!synchronous){
                Transfer *work=alloc(sizeof(*work));
                HMODULE module=NULL;
                if(!work)hr=E_OUTOFMEMORY;
                else if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,(const WCHAR *)(uintptr_t)receive_async,&module))
                    hr=win_error();
                if(SUCCEEDED(hr)){
                    *work=(Transfer){r,request,module};
                    IWinHttpRequest_AddRef(self);
                    HANDLE thread=CreateThread(NULL,0,receive_async,work,0,NULL);
                    if(thread)CloseHandle(thread);
                    else{hr=win_error();IWinHttpRequest_Release(self);}
                }
                if(FAILED(hr)){
                    dealloc(work);if(module)FreeLibrary(module);close_request(r);
                }
            }
        }
        ReleaseSRWLockExclusive(&r->mutex);
        if(SUCCEEDED(hr) && synchronous){
            hr=WinHttpReceiveResponse(request,NULL)?S_OK:win_error();
            finish_transfer(r,request,hr);
        }
    }
    if(locked)SafeArrayUnaccessData(locked);else dealloc(body);
    VariantClear(&indirect);return hr;
}
static HRESULT WINAPI abort_request(IWinHttpRequest *self) {
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    HRESULT hr=r->state==CLOSED?HR_WINHTTP(INCORRECT_HANDLE_STATE):S_OK;
    if(r->state==OPEN || r->state==PENDING)close_request(r);
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}
static HRESULT WINAPI wait_response(IWinHttpRequest *self,VARIANT timeout,VARIANT_BOOL *out) {
    Request *r=(Request *)self;
    if(!out)return E_POINTER;
    *out=VARIANT_FALSE;
    DWORD milliseconds=INFINITE;
    if(!optional(&timeout)){
        VARIANT seconds;
        HRESULT hr=convert_variant(&seconds,&timeout,VT_I4);
        if(FAILED(hr))return hr;
        LONG n=V_I4(&seconds);
        if(n< -1 || n>(LONG)((INFINITE-1U)/1000U))return E_INVALIDARG;
        if(n>=0)milliseconds=(DWORD)n*1000U;
    }
    AcquireSRWLockExclusive(&r->mutex);
    if(r->state!=PENDING){
        HRESULT hr=ready(r);
        if(SUCCEEDED(hr))*out=VARIANT_TRUE;
        ReleaseSRWLockExclusive(&r->mutex);return hr;
    }
    HANDLE event=NULL;
    HINTERNET request=r->request;
    BOOL duplicated=DuplicateHandle(GetCurrentProcess(),r->finished,GetCurrentProcess(),&event,
                                    0,FALSE,DUPLICATE_SAME_ACCESS);
    HRESULT hr=duplicated?S_OK:win_error();
    ReleaseSRWLockExclusive(&r->mutex);
    if(FAILED(hr))return hr;
    DWORD wait=WaitForSingleObject(event,milliseconds);
    if(wait==WAIT_FAILED)hr=win_error();
    CloseHandle(event);
    if(wait!=WAIT_OBJECT_0)return hr;
    AcquireSRWLockExclusive(&r->mutex);
    hr=r->request==request?ready(r):HR_WINHTTP(OPERATION_CANCELLED);
    if(SUCCEEDED(hr))*out=VARIANT_TRUE;
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}

static HRESULT query_header(Request *r,DWORD query,LPCWSTR name,BOOL skip_status,BSTR *out) {
    DWORD bytes=0;
    *out=NULL;
    HRESULT hr=ready(r);
    if(FAILED(hr))return hr;
    if(!WinHttpQueryHeaders(r->request,query,name,NULL,&bytes,NULL) && GetLastError()!=ERROR_INSUFFICIENT_BUFFER)
        return win_error();
    if(bytes<sizeof(WCHAR) || bytes%sizeof(WCHAR))return E_UNEXPECTED;
    WCHAR *data=alloc(bytes);
    if(!data)return E_OUTOFMEMORY;
    if(!WinHttpQueryHeaders(r->request,query,name,data,&bytes,NULL))hr=win_error();
    else{
        WCHAR *start=data;
        if(skip_status){
            WCHAR *line=wcschr(data,L'\n');
            if(line)start=line+1;
        }
        *out=SysAllocStringLen(start,bytes/sizeof(WCHAR)-(UINT)(start-data));
        if(!*out)hr=E_OUTOFMEMORY;
    }
    dealloc(data);return hr;
}
static HRESULT header_string(IWinHttpRequest *self,DWORD query,BSTR name,BOOL skip_status,BSTR *out) {
    if(!out)return E_POINTER;
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    HRESULT hr=query_header(r,query,name,skip_status,out);
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}
static HRESULT WINAPI get_header(IWinHttpRequest *self,BSTR name,BSTR *out) {
    if(!SysStringLen(name) || !valid_text(name))return E_INVALIDARG;
    return header_string(self,WINHTTP_QUERY_CUSTOM,name,FALSE,out);
}
static HRESULT WINAPI get_all_headers(IWinHttpRequest *self,BSTR *out) {
    return header_string(self,WINHTTP_QUERY_RAW_HEADERS_CRLF,NULL,TRUE,out);
}
static HRESULT WINAPI status_text(IWinHttpRequest *self,BSTR *out) {
    return header_string(self,WINHTTP_QUERY_STATUS_TEXT,NULL,FALSE,out);
}
static HRESULT WINAPI status_code(IWinHttpRequest *self,LONG *out) {
    if(!out)return E_POINTER;
    *out=0;
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    HRESULT hr=ready(r);
    DWORD code=0,bytes=sizeof(code);
    if(SUCCEEDED(hr)){
        if(!WinHttpQueryHeaders(r->request,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,NULL,&code,&bytes,NULL))
            hr=win_error();
        else *out=(LONG)code;
    }
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}
static HRESULT response_bytes(Request *r) {
    HRESULT hr=ready(r);
    if(FAILED(hr) || r->cached)return hr;
    DWORD size=0,read=0;
    if(!WinHttpQueryDataAvailable(r->request,&size))return win_error();
    BYTE *data=size?alloc(size):NULL;
    if(size && !data)return E_OUTOFMEMORY;
    if(size && !WinHttpReadData(r->request,data,size,&read)){hr=win_error();dealloc(data);return hr;}
    r->cached=TRUE;r->body=data;r->body_size=read;
    return S_OK;
}
static UINT response_codepage(Request *r) {
    BSTR type=NULL;
    if(FAILED(query_header(r,WINHTTP_QUERY_CONTENT_TYPE,NULL,FALSE,&type)))return CP_UTF8;
    static const struct { const WCHAR *name; UINT code; } encodings[]={
        {L"utf-8",CP_UTF8},{L"utf8",CP_UTF8},{L"us-ascii",20127},
        {L"iso-8859-1",28591},{L"windows-1252",1252},{L"utf-16le",1200},{L"utf-16be",1201},
        {L"utf-16",1200},{L"shift_jis",932},{L"gbk",936},{L"big5",950}
    };
    UINT code=CP_UTF8;
    for(WCHAR *p=wcschr(type,L';');p;){
        ++p;while(*p==L' ' || *p==L'\t')++p;
        if(lstrlenW(p)>=7 && CompareStringOrdinal(p,7,L"charset",7,TRUE)==CSTR_EQUAL){
            p+=7;while(*p==L' ' || *p==L'\t')++p;
            if(*p==L'='){
                ++p;while(*p==L' ' || *p==L'\t')++p;
                if(*p==L'"')++p;
                SIZE_T n=wcscspn(p,L"\"; \t");
                for(unsigned i=0;i<sizeof(encodings)/sizeof(*encodings);++i)
                    if(CompareStringOrdinal(p,(int)n,encodings[i].name,-1,TRUE)==CSTR_EQUAL){code=encodings[i].code;break;}
                break;
            }
        }
        p=wcschr(p,L';');
    }
    SysFreeString(type);return code;
}
static HRESULT decode_response(Request *r,BSTR *out) {
    UINT code=response_codepage(r);
    const BYTE *data=r->body;
    DWORD size=r->body_size;
    if(size>=3 && data[0]==0xef && data[1]==0xbb && data[2]==0xbf){data+=3;size-=3;code=CP_UTF8;}
    else if(size>=2 && ((data[0]==0xff && data[1]==0xfe) || (data[0]==0xfe && data[1]==0xff))){
        code=data[0]==0xff?1200:1201;data+=2;size-=2;
    }
    if(!size){*out=SysAllocStringLen(NULL,0);return *out?S_OK:E_OUTOFMEMORY;}
    if(code==1200 || code==1201){
        if(size&1)return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
        BSTR text=SysAllocStringLen(NULL,size/2);
        if(!text)return E_OUTOFMEMORY;
        for(DWORD i=0;i<size;i+=2)
            text[i/2]=(WCHAR)(code==1200?(data[i]|data[i+1]<<8):(data[i]<<8|data[i+1]));
        *out=text;return S_OK;
    }
    int count=MultiByteToWideChar(code,0,(const char *)data,size,NULL,0);
    if(!count)return win_error();
    BSTR text=SysAllocStringLen(NULL,count);
    if(!text)return E_OUTOFMEMORY;
    if(!MultiByteToWideChar(code,0,(const char *)data,size,text,count)){
        HRESULT hr=win_error();SysFreeString(text);return hr;
    }
    *out=text;return S_OK;
}
static HRESULT WINAPI response_text(IWinHttpRequest *self,BSTR *out) {
    if(!out)return E_POINTER;
    *out=NULL;
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    HRESULT hr=response_bytes(r);
    if(SUCCEEDED(hr))hr=decode_response(r,out);
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}
static HRESULT WINAPI response_body(IWinHttpRequest *self,VARIANT *out) {
    if(!out)return E_POINTER;
    VariantInit(out);
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    HRESULT hr=response_bytes(r);
    if(SUCCEEDED(hr)){
        SAFEARRAY *array=SafeArrayCreateVector(VT_UI1,0,r->body_size);
        if(!array)hr=E_OUTOFMEMORY;
        else{
            void *data=NULL;
            hr=SafeArrayAccessData(array,&data);
            if(SUCCEEDED(hr)){
                if(r->body_size)memcpy(data,r->body,r->body_size);
                SafeArrayUnaccessData(array);
                V_VT(out)=VT_ARRAY|VT_UI1;V_ARRAY(out)=array;
            }else SafeArrayDestroy(array);
        }
    }
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}
static HRESULT WINAPI response_stream(IWinHttpRequest *self,VARIANT *out) {
    if(!out)return E_POINTER;
    VariantInit(out);
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    HRESULT hr=response_bytes(r);
    if(SUCCEEDED(hr)){
        IStream *stream=SHCreateMemStream(r->body,r->body_size);
        if(!stream)hr=E_OUTOFMEMORY;
        else {V_VT(out)=VT_UNKNOWN;V_UNKNOWN(out)=(IUnknown *)stream;}
    }
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}

static HRESULT WINAPI set_timeouts(IWinHttpRequest *self,LONG resolve,LONG connect,LONG send,LONG receive) {
    if(resolve< -1 || connect< -1 || send< -1 || receive< -1)return E_INVALIDARG;
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    HRESULT hr=S_OK;
    if(r->state==PENDING)hr=HR_WINHTTP(INCORRECT_HANDLE_STATE);
    else if(r->state==OPEN && !WinHttpSetTimeouts(r->request,resolve,connect,send,receive))hr=win_error();
    if(SUCCEEDED(hr)){
        r->timeouts[0]=resolve;r->timeouts[1]=connect;r->timeouts[2]=send;r->timeouts[3]=receive;
    }
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}
static HRESULT WINAPI set_certificate(IWinHttpRequest *self,BSTR name) {
    if(!valid_text(name))return E_INVALIDARG;
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    // 宿主尚未提供沙箱憑證與 TLS 客戶端憑證的橋接。
    HRESULT hr=r->state!=OPEN?HR_WINHTTP(INCORRECT_HANDLE_STATE):
        SysStringLen(name)?HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED):S_OK;
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}
static HRESULT WINAPI set_auto_logon(IWinHttpRequest *self,WinHttpRequestAutoLogonPolicy value) {
    if(value<AutoLogonPolicy_Always || value>AutoLogonPolicy_Never)return E_INVALIDARG;
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    // 只有客體明確提供的認證資料會傳給宿主。
    HRESULT hr=r->state==PENDING?HR_WINHTTP(INCORRECT_HANDLE_STATE):
        value!=AutoLogonPolicy_Never?HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED):S_OK;
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}

typedef struct { WinHttpRequestOption id; DWORD native; SIZE_T offset; VARTYPE type; } Option;
#define REQUEST_OPTION(id,native,field,type) {WinHttpRequestOption_##id,WINHTTP_OPTION_##native,offsetof(Request,field),VT_##type}
static const Option options[]={
    REQUEST_OPTION(UserAgentString,USER_AGENT,agent,BSTR),
    REQUEST_OPTION(SslErrorIgnoreFlags,SECURITY_FLAGS,certificate_flags,I4),
    REQUEST_OPTION(EnableRedirects,REDIRECT_POLICY,redirects,BOOL),
    REQUEST_OPTION(EnableHttpsToHttpRedirects,REDIRECT_POLICY,allow_downgrade,BOOL),
    REQUEST_OPTION(MaxAutomaticRedirects,MAX_HTTP_AUTOMATIC_REDIRECTS,max_redirects,I4),
    REQUEST_OPTION(SecureProtocols,SECURE_PROTOCOLS,protocols,I4)
};
#undef REQUEST_OPTION
static const Option *find_option(WinHttpRequestOption id) {
    for(unsigned i=0;i<sizeof(options)/sizeof(*options);++i)if(options[i].id==id)return options+i;
    return NULL;
}
static HRESULT WINAPI get_option(IWinHttpRequest *self,WinHttpRequestOption id,VARIANT *out) {
    if(!out)return E_POINTER;
    VariantInit(out);
    const Option *option=find_option(id);
    if(!option && id!=WinHttpRequestOption_URL)return HR_WINHTTP(INVALID_OPTION);
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    HRESULT hr=S_OK;
    const BYTE *value=option?(const BYTE *)r+option->offset:NULL;
    if(!option || option->type==VT_BSTR){
        BSTR text=option?*(const BSTR *)value:r->url;
        if(!option && !text)hr=HR_WINHTTP(INCORRECT_HANDLE_STATE);
        else {
            V_BSTR(out)=text?SysAllocStringLen(text,SysStringLen(text)):SysAllocString(DEFAULT_AGENT);
            if(V_BSTR(out))V_VT(out)=VT_BSTR;
            else hr=E_OUTOFMEMORY;
        }
    }else{
        V_VT(out)=option->type;
        if(option->type==VT_I4)V_I4(out)=(LONG)*(const DWORD *)value;
        else V_BOOL(out)=*(const BOOL *)value?VARIANT_TRUE:VARIANT_FALSE;
    }
    ReleaseSRWLockExclusive(&r->mutex);return hr;
}
static HRESULT WINAPI put_option(IWinHttpRequest *self,WinHttpRequestOption id,VARIANT input) {
    if(id==WinHttpRequestOption_URL)return HR_WINHTTP(OPTION_NOT_SETTABLE);
    const Option *option=find_option(id);
    if(!option)return HR_WINHTTP(INVALID_OPTION);
    VARIANT val;
    HRESULT hr=convert_variant(&val,&input,option->type);
    if(FAILED(hr))return hr;
    Request *r=(Request *)self;
    AcquireSRWLockExclusive(&r->mutex);
    BYTE *field=(BYTE *)r+option->offset;
    if(r->state==PENDING)hr=HR_WINHTTP(INCORRECT_HANDLE_STATE);
    else if(option->type==VT_BSTR){
        BSTR str=V_BSTR(&val);
        static WCHAR empty[]=L"";
        if(!valid_text(str) || (str && wcspbrk(str,L"\r\n")))hr=E_INVALIDARG;
        else if(r->state==OPEN && !WinHttpSetOption(r->request,option->native,str?str:empty,(SysStringLen(str)+1)*sizeof(WCHAR)))
            hr=win_error();
        if(SUCCEEDED(hr)){
            SysFreeString(*(BSTR *)field);*(BSTR *)field=str;VariantInit(&val);
        }
    }else if(option->type==VT_BOOL){
        BOOL enabled=V_BOOL(&val)!=VARIANT_FALSE;
        DWORD policy=id==WinHttpRequestOption_EnableRedirects?redirect_policy(enabled,r->allow_downgrade):
                                                             redirect_policy(r->redirects,enabled);
        if(r->state==OPEN && !WinHttpSetOption(r->request,option->native,&policy,sizeof(policy)))hr=win_error();
        if(SUCCEEDED(hr))*(BOOL *)field=enabled;
    }else{
        DWORD n=(DWORD)V_I4(&val);
        if(id==WinHttpRequestOption_SslErrorIgnoreFlags && (n&~0x3300U))hr=E_INVALIDARG;
        else if(id==WinHttpRequestOption_SecureProtocols && (!n || (n&~0x2a80U)))hr=E_INVALIDARG;
        else if(id==WinHttpRequestOption_MaxAutomaticRedirects && (LONG)n<0)hr=E_INVALIDARG;
        else if(r->state==OPEN && !WinHttpSetOption(r->request,option->native,&n,sizeof(n)))hr=win_error();
        if(SUCCEEDED(hr))*(DWORD *)field=n;
    }
    ReleaseSRWLockExclusive(&r->mutex);
    VariantClear(&val);return hr;
}

// 具名參數與 Invoke 共用同一份 Automation 簽名。參數索引與 DISPID 為零起算。
typedef struct {
    const WCHAR *name;
    DISPID id;
    WORD flags;
    BYTE required,count;
    VARTYPE result;
    const WCHAR *names[4];
    VARTYPE types[4];
} Member;
static const Member members[]={
    {L"Open",DISPID_HTTPREQUEST_OPEN,DISPATCH_METHOD,2,3,VT_EMPTY,{L"Method",L"Url",L"Async"},{VT_BSTR,VT_BSTR,VT_VARIANT}},
    {L"SetRequestHeader",DISPID_HTTPREQUEST_SETREQUESTHEADER,DISPATCH_METHOD,2,2,VT_EMPTY,{L"Header",L"Value"},{VT_BSTR,VT_BSTR}},
    {L"GetResponseHeader",DISPID_HTTPREQUEST_GETRESPONSEHEADER,DISPATCH_METHOD,1,1,VT_BSTR,{L"Header"},{VT_BSTR}},
    {L"GetAllResponseHeaders",DISPID_HTTPREQUEST_GETALLRESPONSEHEADERS,DISPATCH_METHOD,0,0,VT_BSTR,{0},{0}},
    {L"Send",DISPID_HTTPREQUEST_SEND,DISPATCH_METHOD,0,1,VT_EMPTY,{L"Body"},{VT_VARIANT}},
    {L"Option",DISPID_HTTPREQUEST_OPTION,DISPATCH_PROPERTYGET,1,1,VT_VARIANT,{L"Option"},{VT_I4}},
    {L"Option",DISPID_HTTPREQUEST_OPTION,DISPATCH_PROPERTYPUT,2,2,VT_EMPTY,{L"Option",L"Value"},{VT_I4,VT_VARIANT}},
    {L"Status",DISPID_HTTPREQUEST_STATUS,DISPATCH_PROPERTYGET,0,0,VT_I4,{0},{0}},
    {L"StatusText",DISPID_HTTPREQUEST_STATUSTEXT,DISPATCH_PROPERTYGET,0,0,VT_BSTR,{0},{0}},
    {L"ResponseText",DISPID_HTTPREQUEST_RESPONSETEXT,DISPATCH_PROPERTYGET,0,0,VT_BSTR,{0},{0}},
    {L"ResponseBody",DISPID_HTTPREQUEST_RESPONSEBODY,DISPATCH_PROPERTYGET,0,0,VT_VARIANT,{0},{0}},
    {L"ResponseStream",DISPID_HTTPREQUEST_RESPONSESTREAM,DISPATCH_PROPERTYGET,0,0,VT_VARIANT,{0},{0}},
    {L"Abort",DISPID_HTTPREQUEST_ABORT,DISPATCH_METHOD,0,0,VT_EMPTY,{0},{0}},
    {L"SetProxy",DISPID_HTTPREQUEST_SETPROXY,DISPATCH_METHOD,1,3,VT_EMPTY,{L"ProxySetting",L"ProxyServer",L"BypassList"},{VT_I4,VT_VARIANT,VT_VARIANT}},
    {L"SetCredentials",DISPID_HTTPREQUEST_SETCREDENTIALS,DISPATCH_METHOD,3,3,VT_EMPTY,{L"UserName",L"Password",L"Flags"},{VT_BSTR,VT_BSTR,VT_I4}},
    {L"WaitForResponse",DISPID_HTTPREQUEST_WAITFORRESPONSE,DISPATCH_METHOD,0,1,VT_BOOL,{L"Timeout"},{VT_VARIANT}},
    {L"SetTimeouts",DISPID_HTTPREQUEST_SETTIMEOUTS,DISPATCH_METHOD,4,4,VT_EMPTY,{L"ResolveTimeout",L"ConnectTimeout",L"SendTimeout",L"ReceiveTimeout"},{VT_I4,VT_I4,VT_I4,VT_I4}},
    {L"SetClientCertificate",DISPID_HTTPREQUEST_SETCLIENTCERTIFICATE,DISPATCH_METHOD,1,1,VT_EMPTY,{L"ClientCertificate"},{VT_BSTR}},
    {L"SetAutoLogonPolicy",DISPID_HTTPREQUEST_SETAUTOLOGONPOLICY,DISPATCH_METHOD,1,1,VT_EMPTY,{L"AutoLogonPolicy"},{VT_I4}}
};
static BOOL same_name(const WCHAR *a,const WCHAR *b) {
    return a && b && CompareStringOrdinal(a,-1,b,-1,TRUE)==CSTR_EQUAL;
}
static HRESULT WINAPI no_type_count(IWinHttpRequest *self,UINT *out) {
    (void)self;
    if(!out)return E_POINTER;
    *out=0;return S_OK;
}
static HRESULT WINAPI no_type_info(IWinHttpRequest *self,UINT index,LCID locale,ITypeInfo **out) {
    (void)self;(void)index;(void)locale;
    if(!out)return E_POINTER;
    *out=NULL;return DISP_E_BADINDEX;
}
static HRESULT WINAPI member_ids(IWinHttpRequest *self,REFIID iid,LPOLESTR *names,UINT count,LCID locale,DISPID *ids) {
    (void)self;(void)locale;
    if(!iid || !IsEqualGUID(iid,&IID_NULL))return DISP_E_UNKNOWNINTERFACE;
    if(!names || !ids || !count)return E_INVALIDARG;
    for(UINT i=0;i<count;++i)ids[i]=DISPID_UNKNOWN;
    for(unsigned i=0;i<sizeof(members)/sizeof(*members);++i){
        const Member *m=members+i;
        if(!same_name(names[0],m->name))continue;
        ids[0]=m->id;
        for(UINT n=1;n<count;++n)
            for(unsigned param=0;param<m->count;++param)
                if(same_name(names[n],m->names[param]))ids[n]=param;
    }
    for(UINT i=0;i<count;++i)if(ids[i]==DISPID_UNKNOWN)return DISP_E_UNKNOWNNAME;
    return S_OK;
}
static HRESULT call_member(IWinHttpRequest *self,const Member *member,VARIANT *a,VARIANT *result) {
    switch(member->id){
    case DISPID_HTTPREQUEST_OPEN: return open_request(self,V_BSTR(a),V_BSTR(a+1),a[2]);
    case DISPID_HTTPREQUEST_SETREQUESTHEADER: return set_header(self,V_BSTR(a),V_BSTR(a+1));
    case DISPID_HTTPREQUEST_GETRESPONSEHEADER: return get_header(self,V_BSTR(a),&V_BSTR(result));
    case DISPID_HTTPREQUEST_GETALLRESPONSEHEADERS: return get_all_headers(self,&V_BSTR(result));
    case DISPID_HTTPREQUEST_SEND: return send_request(self,a[0]);
    case DISPID_HTTPREQUEST_OPTION:
        return member->flags==DISPATCH_PROPERTYPUT?put_option(self,V_I4(a),a[1]):get_option(self,V_I4(a),result);
    case DISPID_HTTPREQUEST_STATUS: return status_code(self,&V_I4(result));
    case DISPID_HTTPREQUEST_STATUSTEXT: return status_text(self,&V_BSTR(result));
    case DISPID_HTTPREQUEST_RESPONSETEXT: return response_text(self,&V_BSTR(result));
    case DISPID_HTTPREQUEST_RESPONSEBODY: return response_body(self,result);
    case DISPID_HTTPREQUEST_RESPONSESTREAM: return response_stream(self,result);
    case DISPID_HTTPREQUEST_ABORT: return abort_request(self);
    case DISPID_HTTPREQUEST_SETPROXY: return set_proxy(self,V_I4(a),a[1],a[2]);
    case DISPID_HTTPREQUEST_SETCREDENTIALS: return set_credentials(self,V_BSTR(a),V_BSTR(a+1),V_I4(a+2));
    case DISPID_HTTPREQUEST_WAITFORRESPONSE: return wait_response(self,a[0],&V_BOOL(result));
    case DISPID_HTTPREQUEST_SETTIMEOUTS: return set_timeouts(self,V_I4(a),V_I4(a+1),V_I4(a+2),V_I4(a+3));
    case DISPID_HTTPREQUEST_SETCLIENTCERTIFICATE: return set_certificate(self,V_BSTR(a));
    case DISPID_HTTPREQUEST_SETAUTOLOGONPOLICY: return set_auto_logon(self,V_I4(a));
    default: return DISP_E_MEMBERNOTFOUND;
    }
}
static HRESULT WINAPI invoke_member(IWinHttpRequest *self,DISPID id,REFIID iid,LCID locale,WORD flags,
                                    DISPPARAMS *params,VARIANT *out,EXCEPINFO *exception,UINT *bad_arg) {
    (void)exception;
    if(out)VariantInit(out);
    if(!iid || !IsEqualGUID(iid,&IID_NULL))return DISP_E_UNKNOWNINTERFACE;
    if(!params || (params->cArgs && !params->rgvarg) || (params->cNamedArgs && !params->rgdispidNamedArgs))
        return E_INVALIDARG;
    const Member *m=NULL;
    for(unsigned i=0;i<sizeof(members)/sizeof(*members);++i)
        if(members[i].id==id && (members[i].flags&flags)){m=members+i;break;}
    if(!m)return DISP_E_MEMBERNOTFOUND;
    if(params->cArgs>m->count || params->cNamedArgs>params->cArgs)return DISP_E_BADPARAMCOUNT;
    UINT index[4]={UINT_MAX,UINT_MAX,UINT_MAX,UINT_MAX};
    for(UINT n=0;n<params->cNamedArgs;++n){
        DISPID named=params->rgdispidNamedArgs[n];
        if(named==DISPID_PROPERTYPUT && m->flags==DISPATCH_PROPERTYPUT)named=m->count-1;
        if(named<0 || named>=m->count || index[named]!=UINT_MAX)return DISP_E_PARAMNOTFOUND;
        index[named]=n;
    }
    for(UINT p=0,n=params->cArgs;n>params->cNamedArgs;){
        while(index[p]!=UINT_MAX)++p;
        index[p++]=--n;
    }
    VARIANT args[4],result;
    for(unsigned i=0;i<4;++i)VariantInit(args+i);
    VariantInit(&result);
    HRESULT hr=S_OK;
    for(unsigned i=0;i<m->count;++i){
        if(index[i]==UINT_MAX || (i>=m->required && optional(params->rgvarg+index[i]))){
            if(i<m->required){hr=DISP_E_BADPARAMCOUNT;break;}
            continue;
        }
        VARIANT *source=params->rgvarg+index[i];
        hr=m->types[i]==VT_VARIANT?VariantCopyInd(args+i,source):
            VariantChangeTypeEx(args+i,source,locale,VARIANT_NOVALUEPROP,m->types[i]);
        if(FAILED(hr)){
            if(bad_arg)*bad_arg=index[i];
            break;
        }
    }
    if(SUCCEEDED(hr)){
        hr=call_member(self,m,args,&result);
        if(SUCCEEDED(hr)){
            if(m->result!=VT_VARIANT)V_VT(&result)=m->result;
            if(out){*out=result;VariantInit(&result);}
        }
    }
    for(unsigned i=0;i<4;++i)VariantClear(args+i);
    VariantClear(&result);return hr;
}
static IWinHttpRequestVtbl request_vtable={
    request_query,request_add,request_release,no_type_count,no_type_info,member_ids,invoke_member,
    set_proxy,set_credentials,open_request,set_header,get_header,get_all_headers,send_request,
    status_code,status_text,response_text,response_body,response_stream,get_option,put_option,
    wait_response,abort_request,set_timeouts,set_certificate,set_auto_logon
};
typedef struct { IClassFactory iface; LONG refs; } Factory;
static ULONG WINAPI factory_add(IClassFactory *self) { return InterlockedIncrement(&((Factory *)self)->refs); }
static ULONG WINAPI factory_release(IClassFactory *self) {
    ULONG count=InterlockedDecrement(&((Factory *)self)->refs);
    if(!count){dealloc(self);InterlockedDecrement(&live_objects);}
    return count;
}
static HRESULT WINAPI factory_query(IClassFactory *self,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!iid)return E_INVALIDARG;
    if(!IsEqualGUID(iid,&IID_IUnknown) && !IsEqualGUID(iid,&IID_IClassFactory))return E_NOINTERFACE;
    *out=self;factory_add(self);return S_OK;
}
static HRESULT WINAPI factory_create(IClassFactory *self,IUnknown *outer,REFIID iid,void **out) {
    (void)self;
    if(!out)return E_POINTER;
    *out=NULL;
    if(outer)return CLASS_E_NOAGGREGATION;
    Request *r=alloc(sizeof(*r));
    if(!r)return E_OUTOFMEMORY;
    r->iface.lpVtbl=&request_vtable;r->refs=1;
    InitializeSRWLock(&r->mutex);
    r->timeouts[0]=0;r->timeouts[1]=60000;r->timeouts[2]=30000;r->timeouts[3]=30000;
    r->redirects=TRUE;r->max_redirects=10;
    InterlockedIncrement(&live_objects);
    HRESULT hr=request_query(&r->iface,iid,out);
    request_release(&r->iface);return hr;
}
static HRESULT WINAPI factory_lock(IClassFactory *self,BOOL lock) {
    (void)self;
    if(lock)InterlockedIncrement(&server_locks);
    else{
        LONG count;
        do{
            count=InterlockedCompareExchange(&server_locks,0,0);
            if(!count)return S_FALSE;
        }while(InterlockedCompareExchange(&server_locks,count-1,count)!=count);
    }
    return S_OK;
}
static IClassFactoryVtbl factory_vtable={factory_query,factory_add,factory_release,factory_create,factory_lock};

HRESULT WINAPI DllGetClassObject(REFCLSID id,REFIID iid,void **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    if(!id || !iid)return E_INVALIDARG;
    if(!IsEqualGUID(id,&request_class))return CLASS_E_CLASSNOTAVAILABLE;
    Factory *factory=alloc(sizeof(*factory));
    if(!factory)return E_OUTOFMEMORY;
    factory->iface.lpVtbl=&factory_vtable;factory->refs=1;InterlockedIncrement(&live_objects);
    HRESULT hr=factory_query(&factory->iface,iid,out);
    factory_release(&factory->iface);return hr;
}
HRESULT WINAPI DllCanUnloadNow(void) {
    return InterlockedCompareExchange(&live_objects,0,0) || InterlockedCompareExchange(&server_locks,0,0)?S_FALSE:S_OK;
}

static const WCHAR class_key[]=L"CLSID\\" WINHTTP_COM_CLASS;
static const WCHAR inproc_key[]=L"CLSID\\" WINHTTP_COM_CLASS "\\InprocServer32";
static const WCHAR progid[]=L"" WINHTTP_COM_PROGID;
static const WCHAR independent_progid[]=L"" WINHTTP_COM_INDEPENDENT_PROGID;
static const WCHAR module_name[]=L"" WINHTTP_COM_SERVER;
static const WCHAR class_text[]=L"" WINHTTP_COM_CLASS;
static LONG delete_tree(const WCHAR *key) {
    LONG error=RegDeleteTreeW(HKEY_CLASSES_ROOT,key);
    return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND?ERROR_SUCCESS:error;
}
static LONG read_default(const WCHAR *key,REGSAM view,WCHAR *out,DWORD capacity) {
    HKEY opened;
    LONG error=RegOpenKeyExW(HKEY_CLASSES_ROOT,key,0,KEY_QUERY_VALUE|view,&opened);
    if(error)return error;
    DWORD bytes=capacity*sizeof(WCHAR),type=0;
    error=RegQueryValueExW(opened,NULL,NULL,&type,(BYTE *)out,&bytes);
    RegCloseKey(opened);
    if(!error && (type!=REG_SZ || !bytes || bytes%sizeof(WCHAR) || out[bytes/sizeof(WCHAR)-1]))
        return ERROR_INVALID_DATATYPE;
    return error;
}
HRESULT WINAPI DllRegisterServer(void) {
    static const struct { const WCHAR *path,*name,*value; } entries[]={
#define WINHTTP_VALUE(path,name,value) {L"" path,L"" name,L"" value},
        WINHTTP_COM_REGISTRATION(WINHTTP_VALUE)
#undef WINHTTP_VALUE
    };
    for(unsigned i=0;i<sizeof(entries)/sizeof(*entries);++i){
        const WCHAR *value=entries[i].value;
        LONG error=RegSetKeyValueW(HKEY_CLASSES_ROOT,entries[i].path,entries[i].name,REG_SZ,value,(lstrlenW(value)+1)*sizeof(WCHAR));
        if(error)return HRESULT_FROM_WIN32(error);
    }
    return S_OK;
}
HRESULT WINAPI DllUnregisterServer(void) {
    WCHAR value[64];
    LONG error=read_default(inproc_key,0,value,64);
    if(!error && same_name(value,module_name))error=delete_tree(class_key);
    if(error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND && error!=ERROR_MORE_DATA && error!=ERROR_INVALID_DATATYPE && error)
        return HRESULT_FROM_WIN32(error);
    // ProgID 在兩個檢視共用。另一 ABI 仍有伺服器時保留其名稱對應。
#ifdef _WIN64
    const REGSAM sibling=KEY_WOW64_32KEY;
#else
    const REGSAM sibling=KEY_WOW64_64KEY;
#endif
    error=read_default(inproc_key,sibling,value,64);
    if(error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND)return S_OK;
    static const WCHAR *const keys[]={progid,independent_progid};
    static const WCHAR *const mappings[]={L"" WINHTTP_COM_PROGID "\\CLSID",L"" WINHTTP_COM_INDEPENDENT_PROGID "\\CLSID"};
    for(unsigned i=0;i<sizeof(keys)/sizeof(*keys);++i){
        if(read_default(mappings[i],0,value,64)!=ERROR_SUCCESS || !same_name(value,class_text))continue;
        error=delete_tree(keys[i]);
        if(error)return HRESULT_FROM_WIN32(error);
    }
    return S_OK;
}
