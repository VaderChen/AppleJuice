/* OLE 的選單項目來自客體物件；在呼叫執行緒上依序列舉，交給共用 User32 選單。 */
#define COBJMACROS
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <ole2.h>
#include <limits.h>

typedef struct {const WCHAR *object,*convert;} VerbLabels;
static const VerbLabels* menu_labels(void){
    static const VerbLabels labels[]={
        {L"&Object", L"&Convert..."},
        {L"物件(&O)", L"轉換(&C)..."},
        {L"对象(&O)", L"转换(&C)..."},
        {L"オブジェクト(&O)", L"変換(&C)..."},
        {L"개체(&O)", L"변환(&C)..."}
    };
    const LANGID lang=GetThreadUILanguage();
    switch(PRIMARYLANGID(lang)){
    case LANG_CHINESE:return &labels[SUBLANGID(lang)==SUBLANG_CHINESE_SIMPLIFIED || SUBLANGID(lang)==SUBLANG_CHINESE_SINGAPORE?2:1];
    case LANG_JAPANESE:return &labels[3];
    case LANG_KOREAN:return &labels[4];
    default:return &labels[0];
    }
}

static WCHAR* menu_caption(const WCHAR* verb,const WCHAR* type,const WCHAR* object){
    const WCHAR *parts[]={verb,type,object};
    SIZE_T count=0,limit=(SIZE_T)-1/sizeof(WCHAR);
    for(unsigned i=0;i<3;++i){
        if(!parts[i] || !*parts[i])continue;
        SIZE_T n=(SIZE_T)lstrlenW(parts[i]);
        if(n>=limit-count)return NULL;
        count+=n+1;
    }
    WCHAR *caption=LocalAlloc(LMEM_FIXED,count*sizeof(WCHAR));
    if(!caption)return NULL;
    WCHAR *end=caption;
    for(unsigned i=0;i<3;++i){
        if(!parts[i] || !*parts[i])continue;
        if(end!=caption)*end++=L' ';
        for(const WCHAR *p=parts[i];*p;++p)*end++=*p;
    }
    *end=0;
    return caption;
}

static BOOL place_item(HMENU menu,UINT pos,UINT flags,UINT_PTR command,const WCHAR *text){
    int count=GetMenuItemCount(menu);
    if(count<0)return FALSE;
    if(pos<(UINT)count)return ModifyMenuW(menu,pos,MF_BYPOSITION|flags,command,text);
    return InsertMenuW(menu,(UINT)-1,MF_BYPOSITION|flags,command,text);
}
static UINT menu_flags(const OLEVERB *verb){
    return verb->fuFlags&(MF_GRAYED|MF_DISABLED|MF_CHECKED|MF_DEFAULT|MF_MENUBREAK|MF_MENUBARBREAK);
}
static BOOL append_verb(HMENU submenu,UINT id,const OLEVERB *verb){
    return InsertMenuW(submenu,(UINT)-1,MF_BYPOSITION|MF_STRING|menu_flags(verb),id,verb->lpszVerbName);
}

__declspec(dllexport) BOOL WINAPI AddVerbMenuW(IOleObject *object,LPCWSTR type,HMENU parent,UINT pos,
        UINT first,UINT last,BOOL convert,UINT convert_id,HMENU *output){
    if(!output)return FALSE;
    *output=NULL;
    if(!parent || GetMenuItemCount(parent)<0)return FALSE;
    const VerbLabels *labels=menu_labels();
    IEnumOLEVERB *verbs=NULL;
    WCHAR *owned_type=NULL,*caption=NULL;
    HMENU menu=NULL;
    OLEVERB single={0};
    BOOL have_verb=FALSE,success=FALSE;
    UINT first_id=0;
    if(object && SUCCEEDED(IOleObject_EnumVerbs(object,&verbs)) && verbs){
        if(!type && SUCCEEDED(IOleObject_GetUserType(object,USERCLASSTYPE_SHORT,&owned_type)))type=owned_type;
        for(;;){
            OLEVERB item={0};
            ULONG fetched=0;
            HRESULT hr=IEnumOLEVERB_Next(verbs,1,&item,&fetched);
            if(FAILED(hr) || !fetched){CoTaskMemFree(item.lpszVerbName);break;}
            if(item.lVerb>=0 && (UINT)item.lVerb<=UINT_MAX-first && (!last || first+(UINT)item.lVerb<=last) &&
               (item.grfAttribs&OLEVERBATTRIB_ONCONTAINERMENU) && item.lpszVerbName){
                UINT id=first+(UINT)item.lVerb;
                if(!have_verb){first_id=id;single=item;item.lpszVerbName=NULL;have_verb=TRUE;}
                else{
                    if(!menu){
                        menu=CreatePopupMenu();
                        if(!menu || !append_verb(menu,first_id,&single)){CoTaskMemFree(item.lpszVerbName);goto done;}
                    }
                    if(!append_verb(menu,id,&item)){CoTaskMemFree(item.lpszVerbName);goto done;}
                }
            }
            CoTaskMemFree(item.lpszVerbName);
            if(hr==S_FALSE)break;
        }
    }
    if(!have_verb){place_item(parent,pos,MF_STRING|MF_GRAYED,first,labels->object);goto done;}
    if(convert){
        if(!menu){menu=CreatePopupMenu();if(!menu || !append_verb(menu,first_id,&single))goto done;}
        if(!InsertMenuW(menu,(UINT)-1,MF_BYPOSITION|MF_SEPARATOR,0,NULL) ||
           !InsertMenuW(menu,(UINT)-1,MF_BYPOSITION|MF_STRING,convert_id,labels->convert))goto done;
    }
    caption=menu_caption(menu?NULL:single.lpszVerbName,type,labels->object);
    if(!caption)goto done;
    if(menu){
        success=place_item(parent,pos,MF_POPUP,(UINT_PTR)menu,caption);
        if(success){*output=menu;menu=NULL;}
    }else success=place_item(parent,pos,MF_STRING|menu_flags(&single),first_id,caption);
done:
    if(menu)DestroyMenu(menu);
    LocalFree(caption);
    CoTaskMemFree(single.lpszVerbName);
    CoTaskMemFree(owned_type);
    if(verbs)IEnumOLEVERB_Release(verbs);
    return success;
}

__declspec(dllexport) BOOL WINAPI AddVerbMenuA(IOleObject *object,LPCSTR type,HMENU parent,UINT pos,
        UINT first,UINT last,BOOL convert,UINT convert_id,HMENU *output){
    if(!type)return AddVerbMenuW(object,NULL,parent,pos,first,last,convert,convert_id,output);
    if(!output)return FALSE;
    *output=NULL;
    int count=MultiByteToWideChar(CP_ACP,0,type,-1,NULL,0);
    if(count<=0 || (SIZE_T)count>(SIZE_T)-1/sizeof(WCHAR))return FALSE;
    WCHAR *wide=LocalAlloc(LMEM_FIXED,(SIZE_T)count*sizeof(WCHAR));
    if(!wide)return FALSE;
    BOOL result=MultiByteToWideChar(CP_ACP,0,type,-1,wide,count) &&
                AddVerbMenuW(object,wide,parent,pos,first,last,convert,convert_id,output);
    LocalFree(wide);
    return result;
}
