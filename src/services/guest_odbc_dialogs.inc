/* ODBC 安裝程式的互動入口：SQLGetTranslator（選擇翻譯器）、SQLCreateDataSource（選擇驅動程式後交給 ConfigDSN）、
 * SQLManageDataSources（資料來源管理員：新增／設定／移除使用者與系統資料來源），以及 ODBC 2.x 的 SQLInstallODBC。
 * 對話框範本在記憶體中產生（DialogBoxIndirectParamW），不需要資源區段；資料來源的設定一律交給驅動程式的 ConfigDSN。 */
enum {dialog_list=1001,dialog_add=1002,dialog_configure=1003,dialog_remove=1004};

typedef struct {WCHAR **names,**labels;DWORD *tags;DWORD count,capacity;} NameList;
static void free_names(NameList *list){
    for(DWORD i=0;i<list->count;++i){release(list->names[i]);release(list->labels[i]);}
    release(list->names);release(list->labels);release(list->tags);
    list->names=list->labels=NULL;list->tags=NULL;list->count=list->capacity=0;
}
/* label 為 NULL 時顯示名稱本身。 */
static DWORD add_name(NameList *list,const WCHAR *name,const WCHAR *label,DWORD tag){
    if(list->count==list->capacity){
        DWORD next=list->capacity?list->capacity*2:16;
        if(next>4096)return ODBC_ERROR_OUT_OF_MEM;
        WCHAR **names=allocate(next*sizeof(*names)),**labels=allocate(next*sizeof(*labels));DWORD *tags=allocate(next*sizeof(*tags));
        if(!names || !labels || !tags){release(names);release(labels);release(tags);return ODBC_ERROR_OUT_OF_MEM;}
        for(DWORD i=0;i<list->count;++i){names[i]=list->names[i];labels[i]=list->labels[i];tags[i]=list->tags[i];}
        release(list->names);release(list->labels);release(list->tags);
        list->names=names;list->labels=labels;list->tags=tags;list->capacity=next;
    }
    WCHAR *copy=duplicate(name),*shown=label?duplicate(label):NULL;
    if(!copy || (label && !shown)){release(copy);release(shown);return ODBC_ERROR_OUT_OF_MEM;}
    list->names[list->count]=copy;list->labels[list->count]=shown;list->tags[list->count]=tag;++list->count;
    return 0;
}
/* 登錄機碼下的 REG_SZ 值名稱；suffix 不為 NULL 時以「名稱（值＋suffix）」顯示（資料來源列出驅動程式與範圍）。 */
static DWORD collect_values(NameList *list,HKEY root,const WCHAR *path,DWORD tag,const WCHAR *suffix){
    HKEY key;
    LSTATUS status=RegOpenKeyExW(root,path,0,KEY_QUERY_VALUE,&key);
    if(absent(status))return 0;
    if(status!=ERROR_SUCCESS)return registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_REQUEST_FAILED;
    WCHAR *name=allocate(16384*sizeof(WCHAR));
    DWORD error=name?0:ODBC_ERROR_OUT_OF_MEM;
    for(DWORD index=0;!error;++index){
        DWORD length=16384,type=0;
        status=RegEnumValueW(key,index,name,&length,NULL,&type,NULL,NULL);
        if(status==ERROR_NO_MORE_ITEMS)break;
        if(status!=ERROR_SUCCESS){error=registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_REQUEST_FAILED;break;}
        if(type!=REG_SZ || !*name)continue;
        if(!suffix){error=add_name(list,name,NULL,tag);continue;}
        WCHAR *data=NULL;
        status=registry_string(key,NULL,name,&data);
        if(status!=ERROR_SUCCESS){release(data);continue;}
        SIZE_T n=wide_length(name),d=wide_length(data),x=wide_length(suffix);
        WCHAR *label=allocate((n+d+x+4)*sizeof(WCHAR));
        if(!label){release(data);error=ODBC_ERROR_OUT_OF_MEM;break;}
        SIZE_T at=0;
        for(SIZE_T i=0;i<n;++i)label[at++]=name[i];
        label[at++]=L'（';
        for(SIZE_T i=0;i<d;++i)label[at++]=data[i];
        for(SIZE_T i=0;i<x;++i)label[at++]=suffix[i];
        label[at++]=L'）';label[at]=0;
        error=add_name(list,name,label,tag);
        release(label);release(data);
    }
    release(name);RegCloseKey(key);
    return error;
}

/* ---- 記憶體中的對話框範本 ---- */
typedef struct {WORD *at,*end;BOOL overflow;} TemplateWriter;
static void put_word(TemplateWriter *w,WORD value){if(w->at<w->end)*w->at++=value;else w->overflow=TRUE;}
static void put_dword(TemplateWriter *w,DWORD value){put_word(w,LOWORD(value));put_word(w,HIWORD(value));}
static void put_string(TemplateWriter *w,const WCHAR *text){do put_word(w,*text);while(*text++);}
static void put_align(TemplateWriter *w,const WORD *base){if((w->at-base)&1)put_word(w,0);}
static void put_item(TemplateWriter *w,const WORD *base,DWORD style,short x,short y,short cx,short cy,WORD id,WORD atom,const WCHAR *text){
    put_align(w,base);
    put_dword(w,style|WS_CHILD|WS_VISIBLE);put_dword(w,0);
    put_word(w,(WORD)x);put_word(w,(WORD)y);put_word(w,(WORD)cx);put_word(w,(WORD)cy);put_word(w,id);
    put_word(w,0xffff);put_word(w,atom);put_string(w,text);put_word(w,0);
}
enum {atom_button=0x80,atom_static=0x82,atom_listbox=0x83};

typedef struct ListDialog ListDialog;
struct ListDialog {
    const WCHAR *title,*label;
    BOOL manage;                 /* 管理模式：新增／設定／移除與「關閉」；否則「確定」／「取消」 */
    NameList items;
    int selected;
    void (*command)(ListDialog *,HWND,WORD);   /* 管理按鈕 */
    void *context;
};
static void fill_dialog_list(HWND dialog,ListDialog *d){
    HWND list=GetDlgItem(dialog,dialog_list);
    SendMessageW(list,LB_RESETCONTENT,0,0);
    for(DWORD i=0;i<d->items.count;++i)SendMessageW(list,LB_ADDSTRING,0,(LPARAM)(d->items.labels[i]?d->items.labels[i]:d->items.names[i]));
    int selected=d->selected>=0 && (DWORD)d->selected<d->items.count?d->selected:d->items.count?0:-1;
    SendMessageW(list,LB_SETCURSEL,(WPARAM)selected,0);
    const BOOL any=d->items.count!=0;
    if(d->manage){EnableWindow(GetDlgItem(dialog,dialog_configure),any);EnableWindow(GetDlgItem(dialog,dialog_remove),any);}
    else EnableWindow(GetDlgItem(dialog,IDOK),any);
}
static INT_PTR CALLBACK list_dialog_proc(HWND dialog,UINT message,WPARAM wparam,LPARAM lparam){
    ListDialog *d=(ListDialog *)GetWindowLongPtrW(dialog,DWLP_USER);
    if(message==WM_INITDIALOG){
        SetWindowLongPtrW(dialog,DWLP_USER,lparam);
        fill_dialog_list(dialog,(ListDialog *)lparam);
        return TRUE;
    }
    if(message!=WM_COMMAND || !d)return FALSE;
    WORD id=LOWORD(wparam);
    if(id==dialog_list){
        if(HIWORD(wparam)!=LBN_DBLCLK)return FALSE;
        id=d->manage?dialog_configure:IDOK;
    }
    const int current=(int)SendDlgItemMessageW(dialog,dialog_list,LB_GETCURSEL,0,0);
    if(id==IDOK || id==IDCANCEL){
        if(id==IDOK && !d->manage && current<0)return TRUE;
        d->selected=current;EndDialog(dialog,id);return TRUE;
    }
    if(d->manage && (id==dialog_add || ((id==dialog_configure || id==dialog_remove) && current>=0))){
        d->selected=current;
        d->command(d,dialog,id);
        fill_dialog_list(dialog,d);
        return TRUE;
    }
    return FALSE;
}
/* 回傳 IDOK／IDCANCEL；範本無法建立或對話框失敗時回 0 並設定 *error。 */
static INT_PTR run_list_dialog(HWND owner,ListDialog *d,DWORD *error){
    *error=0;
    const SIZE_T capacity=2048;
    WORD *base=allocate(capacity*sizeof(WORD));
    if(!base){*error=ODBC_ERROR_OUT_OF_MEM;return 0;}
    TemplateWriter w={base,base+capacity,FALSE};
    const WORD items=d->manage?6:4;
    put_dword(&w,DS_MODALFRAME|DS_SETFONT|WS_POPUP|WS_CAPTION|WS_SYSMENU);put_dword(&w,0);
    put_word(&w,items);put_word(&w,0);put_word(&w,0);put_word(&w,240);put_word(&w,150);
    put_word(&w,0);put_word(&w,0);put_string(&w,d->title);put_word(&w,9);put_string(&w,L"MS Shell Dlg");
    put_item(&w,base,SS_LEFT,7,7,226,10,0xffff,atom_static,d->label);
    if(d->manage){
        put_item(&w,base,LBS_NOTIFY|LBS_NOINTEGRALHEIGHT|WS_TABSTOP|WS_VSCROLL|WS_BORDER,7,20,166,100,dialog_list,atom_listbox,L"");
        put_item(&w,base,BS_PUSHBUTTON|WS_TABSTOP,179,20,54,14,dialog_add,atom_button,L"新增(&D)...");
        put_item(&w,base,BS_PUSHBUTTON|WS_TABSTOP,179,38,54,14,dialog_configure,atom_button,L"設定(&C)...");
        put_item(&w,base,BS_PUSHBUTTON|WS_TABSTOP,179,56,54,14,dialog_remove,atom_button,L"移除(&R)");
        put_item(&w,base,BS_DEFPUSHBUTTON|WS_TABSTOP,179,128,54,14,IDOK,atom_button,L"關閉");
    }else{
        put_item(&w,base,LBS_NOTIFY|LBS_NOINTEGRALHEIGHT|WS_TABSTOP|WS_VSCROLL|WS_BORDER,7,20,226,100,dialog_list,atom_listbox,L"");
        put_item(&w,base,BS_DEFPUSHBUTTON|WS_TABSTOP,124,128,52,14,IDOK,atom_button,L"確定");
        put_item(&w,base,BS_PUSHBUTTON|WS_TABSTOP,181,128,52,14,IDCANCEL,atom_button,L"取消");
    }
    INT_PTR result=0;
    if(w.overflow)*error=ODBC_ERROR_GENERAL_ERR;
    else{
        HMODULE self=NULL;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)(void *)list_dialog_proc,&self);
        result=DialogBoxIndirectParamW(self,(LPCDLGTEMPLATEW)base,owner,list_dialog_proc,(LPARAM)d);
        if(result!=IDOK && result!=IDCANCEL){*error=ODBC_ERROR_GENERAL_ERR;result=0;}
    }
    release(base);
    return result;
}
static BOOL valid_owner(HWND owner){return owner && IsWindow(owner);}

/* ---- 驅動程式設定 ---- */
static DWORD installed_driver_names(NameList *list){
    return collect_values(list,HKEY_LOCAL_MACHINE,driver_list,0,NULL);
}
/* 以呼叫執行緒的設定模式執行 dispatch_source（system 決定使用者或系統資料來源）。 */
static BOOL configure_dsn(HWND owner,WORD request,const WCHAR *driver,const WCHAR *attributes){
    return dispatch_source(TRUE,owner,request,driver,attributes,FALSE);
}
/* 「DSN=名稱\0\0」；name 為 NULL 或空字串時回傳 NULL（交由驅動程式詢問名稱）。 */
static WCHAR *dsn_attribute(const WCHAR *name){
    if(!name || !*name)return NULL;
    SIZE_T n=wide_length(name);
    WCHAR *text=allocate((n+6)*sizeof(WCHAR));
    if(text){
        text[0]=L'D';text[1]=L'S';text[2]=L'N';text[3]=L'=';
        for(SIZE_T i=0;i<n;++i)text[4+i]=name[i];
        text[4+n]=0;text[5+n]=0;
    }
    return text;
}
/* 選擇已安裝的驅動程式；取消時回 ODBC_ERROR_USER_CANCELED。 */
static DWORD choose_driver(HWND owner,const WCHAR *title,WCHAR **driver){
    *driver=NULL;
    ListDialog d={title,L"選擇要設定資料來源的驅動程式：",FALSE,{0},-1,NULL,NULL};
    DWORD error=installed_driver_names(&d.items);
    if(!error){
        INT_PTR answer=run_list_dialog(owner,&d,&error);
        if(!error){
            if(answer!=IDOK || d.selected<0 || (DWORD)d.selected>=d.items.count)error=ODBC_ERROR_USER_CANCELED;
            else if(!(*driver=duplicate(d.items.names[d.selected])))error=ODBC_ERROR_OUT_OF_MEM;
        }
    }
    free_names(&d.items);
    return error;
}
static BOOL create_data_source(BOOL wide,HWND owner,const void *name){
    begin_call();
    if(!valid_owner(owner))return failure(ODBC_ERROR_INVALID_HWND);
    WCHAR *converted=wide?NULL:convert_setup_text(FALSE,name,FALSE);
    if(!wide && name && !converted)return failure(ODBC_ERROR_OUT_OF_MEM);
    const WCHAR *dsn=wide?name:converted;
    if(dsn && *dsn && !valid_dsn(dsn)){release(converted);return failure(ODBC_ERROR_INVALID_DSN);}
    WCHAR *attributes=dsn_attribute(dsn),*driver=NULL;
    DWORD error=dsn && *dsn && !attributes?ODBC_ERROR_OUT_OF_MEM:0;
    if(!error)error=choose_driver(owner,L"建立新資料來源",&driver);
    BOOL ok=FALSE;
    if(!error){
        const WORD request=effective_mode()==ODBC_SYSTEM_DSN?ODBC_ADD_SYS_DSN:ODBC_ADD_DSN;
        ok=configure_dsn(owner,request,driver,attributes);
    }
    release(driver);release(attributes);release(converted);
    reset_setup_mode();
    return error?failure(error):ok;
}
BOOL WINAPI aj_SQLCreateDataSourceW(HWND owner,LPCWSTR name){return create_data_source(TRUE,owner,name);}
BOOL WINAPI aj_SQLCreateDataSource(HWND owner,LPCSTR name){return create_data_source(FALSE,owner,name);}

/* ---- 資料來源管理員 ---- */
enum {source_user=0,source_system=1};
static DWORD collect_sources(NameList *list){
    DWORD error=collect_values(list,HKEY_CURRENT_USER,data_source_list,source_user,L"，使用者");
    if(!error)error=collect_values(list,HKEY_LOCAL_MACHINE,data_source_list,source_system,L"，系統");
    return error;
}
/* 安裝程式錯誤佇列的第一筆訊息（沒有時用一般訊息），顯示後清除佇列。 */
static void report_failure(HWND dialog,const WCHAR *fallback){
    ErrorQueue *queue=FlsGetValue(error_slot);
    const WCHAR *text=fallback;
    if(queue && queue->count)text=queue->records[0].message?queue->records[0].message:messages[queue->records[0].code];
    MessageBoxW(dialog,text,L"ODBC 資料來源管理員",MB_OK|MB_ICONERROR);
    begin_call();
}
/* 驅動程式無法載入時，仍讓使用者移除資料來源（只移除登錄項目）。 */
static BOOL remove_source_entry(const WCHAR *name,BOOL system){
    ErrorQueue *queue=thread_queue();
    if(!queue)return failure(ODBC_ERROR_OUT_OF_MEM);
    const BOOL nested=queue->in_setup;const UWORD previous=queue->setup_mode;
    queue->in_setup=TRUE;queue->setup_mode=system?ODBC_SYSTEM_DSN:ODBC_USER_DSN;
    BOOL ok=change_data_source(name,NULL,FALSE);
    queue->in_setup=nested;queue->setup_mode=previous;
    return ok;
}
static void manage_command(ListDialog *d,HWND dialog,WORD id){
    begin_call();
    if(id==dialog_add){
        WCHAR *driver=NULL;
        DWORD error=choose_driver(dialog,L"建立新資料來源",&driver);
        if(!error){
            /* 目前選取的是系統資料來源時新增系統資料來源，否則新增使用者資料來源。 */
            const BOOL system=d->selected>=0 && (DWORD)d->selected<d->items.count && d->items.tags[d->selected]==source_system;
            if(!configure_dsn(dialog,system?ODBC_ADD_SYS_DSN:ODBC_ADD_DSN,driver,NULL))report_failure(dialog,L"無法建立資料來源。");
        }else if(error!=ODBC_ERROR_USER_CANCELED)report_failure(dialog,messages[error]);
        release(driver);
    }else{
        const DWORD at=(DWORD)d->selected;
        const BOOL system=d->items.tags[at]==source_system;
        WCHAR *name=duplicate(d->items.names[at]),*driver=NULL,*attributes=NULL;
        /* 資料來源清單的值是它的驅動程式描述。 */
        LSTATUS status=name?registry_string(system?HKEY_LOCAL_MACHINE:HKEY_CURRENT_USER,data_source_list,name,&driver):ERROR_NOT_ENOUGH_MEMORY;
        attributes=name?dsn_attribute(name):NULL;
        if(!name || !attributes || registry_memory_error(status))report_failure(dialog,messages[ODBC_ERROR_OUT_OF_MEM]);
        else if(id==dialog_configure){
            if(status!=ERROR_SUCCESS || !configure_dsn(dialog,system?ODBC_CONFIG_SYS_DSN:ODBC_CONFIG_DSN,driver,attributes))
                report_failure(dialog,L"無法設定資料來源：找不到它的驅動程式。");
        }else{
            WCHAR question[400];
            wsprintfW(question,L"確定要移除資料來源「%.255s」嗎？",name);
            if(MessageBoxW(dialog,question,L"ODBC 資料來源管理員",MB_YESNO|MB_ICONQUESTION)==IDYES){
                BOOL ok=status==ERROR_SUCCESS && configure_dsn(dialog,system?ODBC_REMOVE_SYS_DSN:ODBC_REMOVE_DSN,driver,attributes);
                if(!ok){begin_call();ok=remove_source_entry(name,system);}
                if(!ok)report_failure(dialog,L"無法移除資料來源。");
            }
        }
        release(name);release(driver);release(attributes);
    }
    begin_call();
    /* 重新列出資料來源。 */
    free_names(&d->items);
    if(collect_sources(&d->items))free_names(&d->items);
}
BOOL WINAPI aj_SQLManageDataSources(HWND owner){
    begin_call();
    if(!valid_owner(owner))return failure(ODBC_ERROR_INVALID_HWND);
    ListDialog d={L"ODBC 資料來源管理員",L"資料來源（名稱、驅動程式、範圍）：",TRUE,{0},-1,manage_command,NULL};
    DWORD error=collect_sources(&d.items);
    if(!error)run_list_dialog(owner,&d,&error);
    free_names(&d.items);
    reset_setup_mode();
    return error?failure(error):TRUE;
}

/* ---- 翻譯器 ---- */
typedef BOOL (WINAPI *ConfigureTranslator)(HWND,DWORD *);
static DWORD translator_option(HWND owner,const WCHAR *section,DWORD *option){
    BOOL has_setup=FALSE;
    DWORD error=component_value(section,L"Setup",&has_setup);
    if(error || !has_setup)return error;
    HKEY key;
    LSTATUS status=RegOpenKeyExW(HKEY_LOCAL_MACHINE,section,0,KEY_QUERY_VALUE,&key);
    if(status!=ERROR_SUCCESS)return registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_REQUEST_FAILED;
    SetupEntry target={0};
    error=load_setup(key,FALSE,"ConfigTranslator","ConfigTranslator",&target,TRUE);
    RegCloseKey(key);
    if(!error && target.entry){
        DWORD value=*option;
        ConfigureTranslator call=(ConfigureTranslator)(void *)target.entry;
        if(call(owner,&value))*option=value;
        else{ErrorQueue *queue=FlsGetValue(error_slot);if(!queue || !queue->count)error=ODBC_ERROR_REQUEST_FAILED;else error=(DWORD)-1;}
    }
    if(target.library)FreeLibrary(target.library);
    return error;
}
static BOOL get_translator(BOOL wide,HWND owner,void *name,WORD name_max,WORD *name_out,void *path,WORD path_max,WORD *path_out,DWORD *option){
    begin_call();
    if(!valid_owner(owner))return failure(ODBC_ERROR_INVALID_HWND);
    if(!name || !name_max || !path || !path_max)return failure(ODBC_ERROR_INVALID_BUFF_LEN);
    /* 輸入的名稱是預設選取項目。 */
    WCHAR *initial=wide?NULL:convert_setup_text(FALSE,name,FALSE);
    if(!wide && !initial)return failure(ODBC_ERROR_OUT_OF_MEM);
    const WCHAR *wanted=wide?name:initial;
    ListDialog d={L"選擇翻譯器",L"選擇資料轉換使用的翻譯器：",FALSE,{0},0,NULL,NULL};
    DWORD error=add_name(&d.items,L"",L"<沒有翻譯器>",0);
    if(!error)error=collect_values(&d.items,HKEY_LOCAL_MACHINE,translator_list,0,NULL);
    if(!error && *wanted){
        d.selected=-1;
        for(DWORD i=1;i<d.items.count;++i)if(equal_option(d.items.names[i],wanted))d.selected=(int)i;
        if(d.selected<0)error=ODBC_ERROR_INVALID_NAME;
    }
    release(initial);
    WCHAR *section=NULL,*library=NULL;
    if(!error){
        INT_PTR answer=run_list_dialog(owner,&d,&error);
        if(!error && (answer!=IDOK || d.selected<0))error=ODBC_ERROR_USER_CANCELED;
    }
    BOOL ok=FALSE;
    if(!error){
        const WCHAR *chosen=d.items.names[d.selected];
        DWORD value=option?*option:0;
        if(*chosen){
            section=profile_key(installer_file,chosen);
            if(!section)error=ODBC_ERROR_OUT_OF_MEM;
            else{
                LSTATUS status=registry_string(HKEY_LOCAL_MACHINE,section,L"Translator",&library);
                if(status!=ERROR_SUCCESS)error=absent(status)?ODBC_ERROR_COMPONENT_NOT_FOUND:registry_memory_error(status)?ODBC_ERROR_OUT_OF_MEM:ODBC_ERROR_REQUEST_FAILED;
            }
            if(!error)error=translator_option(owner,section,&value);
        }else value=0;
        if(!error){
            DWORD n=copy_text(wide,name,name_max,chosen),p=copy_text(wide,path,path_max,library?library:L"");
            if(name_out)*name_out=(WORD)(n>UINT16_MAX?UINT16_MAX:n);
            if(path_out)*path_out=(WORD)(p>UINT16_MAX?UINT16_MAX:p);
            if(option)*option=value;
            ok=TRUE;
            if(n>=name_max || p>=path_max){post(ODBC_ERROR_OUTPUT_STRING_TRUNCATED,NULL);ok=FALSE;}
        }
    }
    free_names(&d.items);release(section);release(library);
    if(error==(DWORD)-1)return FALSE; /* 翻譯器的 ConfigTranslator 已留下診斷 */
    return error?failure(error):ok;
}
BOOL WINAPI aj_SQLGetTranslatorW(HWND owner,LPWSTR name,WORD name_max,WORD *name_out,LPWSTR path,WORD path_max,WORD *path_out,DWORD *option){
    return get_translator(TRUE,owner,name,name_max,name_out,path,path_max,path_out,option);
}
BOOL WINAPI aj_SQLGetTranslator(HWND owner,LPSTR name,WORD name_max,WORD *name_out,LPSTR path,WORD path_max,WORD *path_out,DWORD *option){
    return get_translator(FALSE,owner,name,name_max,name_out,path,path_max,path_out,option);
}

/* ---- SQLInstallODBC：依 ODBC.INF 安裝驅動程式管理員、指定的驅動程式與 INF 列出的翻譯器 ---- */
/* 把元件的驅動程式與設定 DLL 從來源目錄複製到系統目錄（來源沒有檔案而系統目錄已有時沿用）。 */
static DWORD copy_component_files(const InstallSpec *spec,const WCHAR *source,const WCHAR *target){
    for(DWORD i=0;i<spec->count;++i){
        const InstallField *field=&spec->fields[i];
        if(!equal_option(field->entry,spec->main_name) && !equal_option(field->entry,L"Setup"))continue;
        if(absolute_path(field->value))continue;
        WCHAR *from=library_path(source,field->value),*to=library_path(target,field->value);
        DWORD error=from && to?0:ODBC_ERROR_OUT_OF_MEM;
        if(!error && !CopyFileW(from,to,FALSE) && GetFileAttributesW(to)==INVALID_FILE_ATTRIBUTES)error=ODBC_ERROR_INVALID_PATH;
        release(from);release(to);
        if(error)return error;
    }
    return 0;
}
/* 先讀出全部元件（任一個不存在或 INF 錯誤時不做任何變更），再複製檔案並登錄。 */
static DWORD read_inf_components(const WCHAR *inf,const NameList *names,BOOL translator,InstallSpec **specs){
    *specs=names->count?allocate((SIZE_T)names->count*sizeof(InstallSpec)):NULL;
    if(names->count && !*specs)return ODBC_ERROR_OUT_OF_MEM;
    for(DWORD i=0;i<names->count;++i){
        const DWORD error=inf_component(&(*specs)[i],inf,names->names[i],translator);
        if(error)return error;
    }
    return 0;
}
static void free_specs(InstallSpec *specs,DWORD count){
    if(!specs)return;
    for(DWORD i=0;i<count;++i)free_spec(&specs[i]);
    release(specs);
}
static DWORD install_specs(InstallSpec *specs,DWORD count,BOOL translator,const WCHAR *source,const WCHAR *target){
    WCHAR directory[1024];
    for(DWORD i=0;i<count;++i){
        DWORD error=copy_component_files(&specs[i],source,target);
        if(!error)error=install_spec(TRUE,translator,&specs[i],target,directory,(WORD)(sizeof(directory)/sizeof(*directory)),NULL,ODBC_INSTALL_COMPLETE,NULL);
        if(error)return error;
    }
    return 0;
}
/* INF 某一節的所有項目名稱。 */
static DWORD inf_names(const WCHAR *filename,const WCHAR *section,NameList *list){
    HINF inf;
    DWORD error=open_component_inf(filename,&inf);
    if(error)return error;
    LONG rows=SetupGetLineCountW(inf,section);
    for(LONG i=0;i<rows && !error;++i){
        INFCONTEXT line;WCHAR *name=NULL;
        if(!SetupGetLineByIndexW(inf,section,(DWORD)i,&line))error=ODBC_ERROR_INVALID_INF;
        else error=inf_text(&line,0,&name);
        if(!error && *name)error=add_name(list,name,NULL,0);
        release(name);
    }
    SetupCloseInfFile(inf);
    return error;
}
/* 驅動程式清單以逗號分隔（NULL 或空字串表示 INF [ODBC Drivers] 的全部）。 */
static DWORD split_drivers(const WCHAR *text,NameList *list){
    while(text && *text){
        while(*text==L' ' || *text==L'\t' || *text==L',')++text;
        const WCHAR *end=text;while(*end && *end!=L',')++end;
        const WCHAR *last=end;while(last>text && (last[-1]==L' ' || last[-1]==L'\t'))--last;
        if(last>text){
            SIZE_T n=(SIZE_T)(last-text);
            WCHAR *name=allocate((n+1)*sizeof(WCHAR));
            if(!name)return ODBC_ERROR_OUT_OF_MEM;
            for(SIZE_T i=0;i<n;++i)name[i]=text[i];
            DWORD error=add_name(list,name,NULL,0);release(name);
            if(error)return error;
        }
        text=end;
    }
    return 0;
}
static BOOL install_odbc(BOOL wide,HWND owner,const void *inf,const void *source,const void *drivers){
    begin_call();
    if(!valid_owner(owner))return failure(ODBC_ERROR_INVALID_HWND);
    WCHAR *inf_w=wide?NULL:convert_setup_text(FALSE,inf,FALSE),*source_w=wide?NULL:convert_setup_text(FALSE,source,FALSE);
    WCHAR *drivers_w=wide?NULL:convert_setup_text(FALSE,drivers,FALSE);
    DWORD error=!wide && ((inf && !inf_w) || (source && !source_w) || (drivers && !drivers_w))?ODBC_ERROR_OUT_OF_MEM:0;
    const WCHAR *src=wide?source:source_w,*list=wide?drivers:drivers_w;
    if(!error && !absolute_path(src))error=ODBC_ERROR_INVALID_PATH;
    WCHAR *inf_path=NULL,*target=NULL;
    if(!error){
        const WCHAR *given=wide?inf:inf_w;
        inf_path=given && *given?duplicate(given):library_path(src,L"ODBC.INF");
        target=system_directory();
        if(!inf_path || !target)error=ODBC_ERROR_OUT_OF_MEM;
    }
    NameList names={0},translators={0};
    InstallSpec *driver_specs=NULL,*translator_specs=NULL;
    if(!error)error=list && *list?split_drivers(list,&names):inf_names(inf_path,L"ODBC Drivers",&names);
    if(!error)error=inf_names(inf_path,L"ODBC Translators",&translators);
    if(!error)error=read_inf_components(inf_path,&names,FALSE,&driver_specs);
    if(!error)error=read_inf_components(inf_path,&translators,TRUE,&translator_specs);
    if(!error){
        HANDLE lock=lock_components();
        if(!lock)error=ODBC_ERROR_USAGE_UPDATE_FAILED;
        else{
            error=adjust_manager(TRUE,NULL);
            if(!error)error=install_specs(driver_specs,names.count,FALSE,src,target);
            if(!error)error=install_specs(translator_specs,translators.count,TRUE,src,target);
            unlock_components(lock);
        }
    }
    free_specs(driver_specs,names.count);free_specs(translator_specs,translators.count);
    free_names(&names);free_names(&translators);
    release(inf_path);release(target);release(inf_w);release(source_w);release(drivers_w);
    return !error || failure(error);
}
BOOL WINAPI aj_SQLInstallODBCW(HWND owner,LPCWSTR inf,LPCWSTR source,LPCWSTR drivers){return install_odbc(TRUE,owner,inf,source,drivers);}
BOOL WINAPI aj_SQLInstallODBC(HWND owner,LPCSTR inf,LPCSTR source,LPCSTR drivers){return install_odbc(FALSE,owner,inf,source,drivers);}
