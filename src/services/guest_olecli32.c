/* OLE 1 的應用程式及物件處理常式共用 OLEOBJECTVTBL，所有回呼均採 x86 stdcall。
   olesvr32.dll 的伺服器程式庫也在本映像（NONAME 序號 102～112），用戶端與伺服器共用同程序的登錄表。 */
#define WIN32_LEAN_AND_MEAN
#define STRICT 1
#include <windows.h>
#ifndef _Analysis_noreturn_
#define _Analysis_noreturn_
#endif
#include <ole.h>

#define OBJECT_METHOD(result,name,parameters,arguments,invalid)  \
    result WINAPI Ole##name parameters {                          \
        if(!object || !object->lpvtbl || !object->lpvtbl->name)   \
            return invalid;                                       \
        return object->lpvtbl->name arguments;                     \
    }
#define STATUS(name,parameters,arguments) OBJECT_METHOD(OLESTATUS,name,parameters,arguments,OLE_ERROR_OBJECT)
#define UNARY(name) STATUS(name,(LPOLEOBJECT object),(object))

UNARY(Close)
UNARY(Update)
UNARY(Reconnect)
UNARY(CopyToClipboard)
UNARY(QueryOpen)
UNARY(QueryOutOfDate)
UNARY(QueryReleaseStatus)
UNARY(QueryReleaseError)
STATUS(SaveToStream,(LPOLEOBJECT object,LPOLESTREAM stream),(object,stream))
STATUS(Equal,(LPOLEOBJECT object,LPOLEOBJECT other),(object,other))
STATUS(SetHostNames,(LPOLEOBJECT object,LPCSTR client,LPCSTR doc),(object,client,doc))
STATUS(QueryName,(LPOLEOBJECT object,LPSTR name,UINT *capacity),(object,name,capacity))
STATUS(QueryType,(LPOLEOBJECT object,LONG *type),(object,type))
STATUS(QueryBounds,(LPOLEOBJECT object,RECT *bounds),(object,bounds))
STATUS(QuerySize,(LPOLEOBJECT object,DWORD *size),(object,size))
STATUS(SetBounds,(LPOLEOBJECT object,const RECT *bounds),(object,bounds))
STATUS(SetTargetDevice,(LPOLEOBJECT object,HGLOBAL device),(object,device))
STATUS(SetColorScheme,(LPOLEOBJECT object,const LOGPALETTE *palette),(object,palette))
STATUS(GetData,(LPOLEOBJECT object,OLECLIPFORMAT format,HANDLE *data),(object,format,data))
STATUS(SetData,(LPOLEOBJECT object,OLECLIPFORMAT format,HANDLE data),(object,format,data))
STATUS(RequestData,(LPOLEOBJECT object,OLECLIPFORMAT format),(object,format))
STATUS(GetLinkUpdateOptions,(LPOLEOBJECT object,OLEOPT_UPDATE *options),(object,options))
STATUS(SetLinkUpdateOptions,(LPOLEOBJECT object,OLEOPT_UPDATE options),(object,options))
STATUS(Execute,(LPOLEOBJECT object,HGLOBAL data,UINT index),(object,data,index))
STATUS(Draw,(LPOLEOBJECT object,HDC destination,const RECT *bounds,const RECT *window,HDC target),
            (object,destination,bounds,window,target))
STATUS(Activate,(LPOLEOBJECT object,UINT verb,BOOL show,BOOL activate,HWND window,const RECT *bounds),
                (object,verb,show,activate,window,bounds))
OBJECT_METHOD(void *,QueryProtocol,(LPOLEOBJECT object,LPCSTR protocol),(object,protocol),NULL)
OBJECT_METHOD(OLECLIPFORMAT,EnumFormats,(LPOLEOBJECT object,OLECLIPFORMAT previous),(object,previous),0)
OBJECT_METHOD(OLE_RELEASE_METHOD,QueryReleaseMethod,(LPOLEOBJECT object),(object),(OLE_RELEASE_METHOD)OLE_ERROR_OBJECT)

static OLEOBJECTVTBL stored_methods;
static void destroy_stream_object(LPOLEOBJECT);
static void release_server_state(void);
#include "guest_olecli_documents.inc"
#include "guest_olecli_stream.inc"
#include "guest_olecli_image.inc"
#include "guest_olecli_server.inc"

BOOL WINAPI OleIsDcMeta(HDC dc){
    DWORD type=GetObjectType(dc);
    return type==OBJ_METADC || type==OBJ_ENHMETADC;
}
