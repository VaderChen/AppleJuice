/* 文件登錄以程序為範圍，物件處理常式則在鎖外呼叫。保留尚待 OLE_RELEASE 的物件名稱。 */
typedef struct Document Document;
typedef enum { Creating, Live, Disposing } ObjectPhase;
typedef struct ObjectEntry {
    OLECLIENT notify;
    LPOLECLIENT client;
    LPOLEOBJECT object;
    void (*destroy_owned)(LPOLEOBJECT);
    Document *document;
    struct ObjectEntry *next;
    char *name,*new_name;
    unsigned refs,generation;
    OLE_RELEASE_METHOD operation;
    ObjectPhase phase;
    OLESTATUS completion;
    BOOL handed_out;        /* 非同步建立已把物件交給用戶端：失敗時保留，由用戶端刪除 */
} ObjectEntry;
struct Document {
    Document *next;
    LHCLIENTDOC handle;
    char *category,*name;
    ObjectEntry *objects;
};

static SRWLOCK document_lock=SRWLOCK_INIT;
static Document *documents;
static DWORD last_handle;

static char *copy_name(LPCSTR text){
    SIZE_T size=(SIZE_T)lstrlenA(text)+1;
    char *copy=LocalAlloc(LMEM_FIXED,size);
    if(copy)for(SIZE_T i=0;i<size;++i)copy[i]=text[i];
    return copy;
}
static Document *find_document(LHCLIENTDOC handle){
    for(Document *doc=documents;doc;doc=doc->next)if(doc->handle==handle)return doc;
    return NULL;
}
static BOOL document_name_taken(LPCSTR category,LPCSTR name,const Document *except){
    for(Document *doc=documents;doc;doc=doc->next){
        if(doc!=except && !lstrcmpiA(doc->category,category) && !lstrcmpiA(doc->name,name))return TRUE;
    }
    return FALSE;
}
static BOOL valid_item_name(LPCSTR name){
    if(!name || !*name)return FALSE;
    for(;*name;++name)if(*name=='/')return FALSE;
    return TRUE;
}
static BOOL item_name_taken(const Document *doc,LPCSTR name,const ObjectEntry *except){
    for(ObjectEntry *it=doc->objects;it;it=it->next){
        if(it!=except && (!lstrcmpiA(it->name,name) || (it->new_name && !lstrcmpiA(it->new_name,name))))return TRUE;
    }
    return FALSE;
}
static ObjectEntry *find_object(LPOLEOBJECT object){
    for(Document *doc=documents;doc;doc=doc->next)
        for(ObjectEntry *it=doc->objects;it;it=it->next)if(it->object==object)return it;
    return NULL;
}
static void drop_entry(ObjectEntry *entry){
    if(!--entry->refs){
        if(entry->destroy_owned)entry->destroy_owned(entry->object);
        LocalFree(entry->name);
        LocalFree(entry->new_name);
        LocalFree(entry);
    }
}
static void unlink_entry(ObjectEntry *entry){
    if(!entry->document)return;
    ObjectEntry **slot=&entry->document->objects;
    while(*slot!=entry)slot=&(*slot)->next;
    *slot=entry->next;
    entry->document=NULL;
    drop_entry(entry);
}
static void finish_operation(ObjectEntry *entry,ObjectPhase phase,unsigned generation,OLESTATUS status){
    if(!entry->document || entry->phase!=phase || entry->generation!=generation || status==OLE_WAIT_FOR_RELEASE)return;
    entry->completion=status;
    if((phase==Creating && status!=OLE_OK && !entry->handed_out) || (phase==Disposing && status==OLE_OK))unlink_entry(entry);
    else entry->phase=Live;
}
static int CALLBACK client_notification(LPOLECLIENT proxy,OLE_NOTIFICATION notice,LPOLEOBJECT object){
    ObjectEntry *entry=(ObjectEntry*)proxy;
    AcquireSRWLockExclusive(&document_lock);
    ++entry->refs;
    ObjectPhase phase=entry->phase;
    unsigned generation=entry->generation;
    OLE_RELEASE_METHOD expected=entry->operation;
    if(phase==Creating && entry->document && !entry->object)entry->object=object;
    LPOLECLIENT client=entry->client;
    ReleaseSRWLockExclusive(&document_lock);
    if(notice==OLE_RELEASE && phase!=Live && object && object->lpvtbl && object->lpvtbl->QueryReleaseError){
        OLE_RELEASE_METHOD actual=object->lpvtbl->QueryReleaseMethod?object->lpvtbl->QueryReleaseMethod(object):expected;
        if(actual==expected || (phase==Disposing && actual==OLE_CLOSE)){
            OLESTATUS status=object->lpvtbl->QueryReleaseError(object);
            AcquireSRWLockExclusive(&document_lock);
            finish_operation(entry,phase,generation,status);
            ReleaseSRWLockExclusive(&document_lock);
        }
    }
    int result=client && client->lpvtbl && client->lpvtbl->CallBack?client->lpvtbl->CallBack(client,notice,object):0;
    AcquireSRWLockExclusive(&document_lock);
    drop_entry(entry);
    ReleaseSRWLockExclusive(&document_lock);
    return result;
}
static OLECLIENTVTBL client_methods={client_notification};

OLESTATUS WINAPI OleRegisterClientDoc(LPCSTR category,LPCSTR name,LONG reserved,LHCLIENTDOC *out){
    if(!out)return OLE_ERROR_ADDRESS;
    *out=0;
    if(reserved || !category || !*category || !name || !*name)return OLE_ERROR_NAME;
    AcquireSRWLockExclusive(&document_lock);
    OLESTATUS status=OLE_ERROR_ALREADY_REGISTERED;
    if(!document_name_taken(category,name,NULL)){
        Document *doc=LocalAlloc(LPTR,sizeof(*doc));
        if(doc && (doc->category=copy_name(category)) && (doc->name=copy_name(name))){
            do{++last_handle;}while(!last_handle || find_document((LHCLIENTDOC)last_handle));
            doc->handle=(LHCLIENTDOC)last_handle;
            doc->next=documents;
            documents=doc;
            *out=doc->handle;
            status=OLE_OK;
        }else{
            if(doc){LocalFree(doc->category);LocalFree(doc);}
            status=OLE_ERROR_MEMORY;
        }
    }
    ReleaseSRWLockExclusive(&document_lock);
    return status;
}
OLESTATUS WINAPI OleRevokeClientDoc(LHCLIENTDOC handle){
    AcquireSRWLockExclusive(&document_lock);
    Document **slot=&documents;
    while(*slot && (*slot)->handle!=handle)slot=&(*slot)->next;
    Document *doc=*slot;
    OLESTATUS status=OLE_ERROR_HANDLE;
    if(doc){
        status=OLE_ERROR_NOT_EMPTY;
        if(!doc->objects){
            *slot=doc->next;
            LocalFree(doc->category);LocalFree(doc->name);LocalFree(doc);
            status=OLE_OK;
        }
    }
    ReleaseSRWLockExclusive(&document_lock);
    return status;
}
OLESTATUS WINAPI OleRenameClientDoc(LHCLIENTDOC handle,LPCSTR name){
    if(!name || !*name)return OLE_ERROR_NAME;
    AcquireSRWLockExclusive(&document_lock);
    Document *doc=find_document(handle);
    OLESTATUS status=OLE_ERROR_HANDLE;
    if(doc){
        if(document_name_taken(doc->category,name,doc))status=OLE_ERROR_ALREADY_REGISTERED;
        else{
            char *copy=copy_name(name);
            if(copy){LocalFree(doc->name);doc->name=copy;status=OLE_OK;}
            else status=OLE_ERROR_MEMORY;
        }
    }
    ReleaseSRWLockExclusive(&document_lock);
    return status;
}
OLESTATUS WINAPI OleEnumObjects(LHCLIENTDOC handle,LPOLEOBJECT *cursor){
    if(!cursor)return OLE_ERROR_ADDRESS;
    AcquireSRWLockExclusive(&document_lock);
    Document *doc=find_document(handle);
    OLESTATUS status=OLE_ERROR_HANDLE;
    if(doc){
        ObjectEntry *it=doc->objects;
        status=OLE_OK;
        if(*cursor){
            while(it && it->object!=*cursor)it=it->next;
            if(it)it=it->next;
            else status=OLE_ERROR_OBJECT;
        }
        while(it && !it->object)it=it->next;
        *cursor=it?it->object:NULL;
    }
    ReleaseSRWLockExclusive(&document_lock);
    return status;
}

static OLESTATUS reserve_object(LHCLIENTDOC handle,LPCSTR name,LPOLECLIENT client,
                                OLE_RELEASE_METHOD operation,ObjectEntry **result){
    AcquireSRWLockExclusive(&document_lock);
    Document *doc=find_document(handle);
    ObjectEntry *entry=NULL;
    OLESTATUS status=OLE_ERROR_HANDLE;
    if(doc){
        status=OLE_ERROR_NAME;
        if(!item_name_taken(doc,name,NULL)){
            status=OLE_ERROR_MEMORY;
            entry=LocalAlloc(LPTR,sizeof(*entry));
            if(entry && !(entry->name=copy_name(name))){LocalFree(entry);entry=NULL;}
            if(entry){
                entry->refs=2; /* 文件持有一份；呼叫期間持有一份，允許回呼重入。 */
                entry->notify.lpvtbl=&client_methods;
                entry->client=client;
                entry->operation=operation;
                entry->document=doc;
                entry->next=doc->objects;
                doc->objects=entry;
            }
        }
    }
    ReleaseSRWLockExclusive(&document_lock);
    *result=entry;
    return entry?OLE_OK:status;
}

typedef enum { CloneItem,CopyLink,ConvertItem } CreateMethod;
static OLESTATUS create_from_object(CreateMethod method,LPOLEOBJECT source,LPCSTR protocol,LPOLECLIENT client,
                                    LHCLIENTDOC handle,LPCSTR name,LPOLEOBJECT *out){
    if(!out)return OLE_ERROR_ADDRESS;
    *out=NULL;
    if(!source || !source->lpvtbl)return OLE_ERROR_OBJECT;
    if(!valid_item_name(name))return OLE_ERROR_NAME;
    if(method==CopyLink && (!protocol || lstrcmpiA(protocol,"StdFileEditing")))return OLE_ERROR_PROTOCOL;
    if(method==ConvertItem && (!protocol || lstrcmpiA(protocol,"Static")))return OLE_ERROR_PROTOCOL;
    ObjectEntry *entry;
    OLESTATUS status=reserve_object(handle,name,client,method==CopyLink?OLE_COPYFROMLNK:OLE_OTHER,&entry);
    if(status!=OLE_OK)return status;
    status=OLE_ERROR_OBJECT;
    BOOL owns_created=source->lpvtbl==&stored_methods; /* 本程式庫的物件產生的新物件也是本程式庫配置的 */
    LPOLEOBJECT created=NULL;
    if(method==CloneItem && source->lpvtbl->Clone)
        status=source->lpvtbl->Clone(source,&entry->notify,handle,name,&created);
    if(method==CopyLink && source->lpvtbl->CopyFromLink)
        status=source->lpvtbl->CopyFromLink(source,&entry->notify,handle,name,&created);
    if(method==ConvertItem && source->lpvtbl->ObjectConvert)
        status=source->lpvtbl->ObjectConvert(source,protocol,&entry->notify,handle,name,&created);
    AcquireSRWLockExclusive(&document_lock);
    if(status==OLE_OK || status==OLE_WAIT_FOR_RELEASE){
        if(!created)status=OLE_ERROR_OBJECT;
        else if(entry->document){
            entry->object=created;*out=created;
            if(owns_created)entry->destroy_owned=destroy_stream_object;
            if(status==OLE_WAIT_FOR_RELEASE)entry->handed_out=TRUE;
        }
        else status=entry->completion!=OLE_OK?entry->completion:OLE_ERROR_OBJECT;
    }
    finish_operation(entry,Creating,0,status);
    drop_entry(entry);
    ReleaseSRWLockExclusive(&document_lock);
    return status;
}
OLESTATUS WINAPI OleClone(LPOLEOBJECT obj,LPOLECLIENT client,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out){
    return create_from_object(CloneItem,obj,NULL,client,doc,name,out);
}
OLESTATUS WINAPI OleCopyFromLink(LPOLEOBJECT obj,LPCSTR protocol,LPOLECLIENT client,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out){
    return create_from_object(CopyLink,obj,protocol,client,doc,name,out);
}
OLESTATUS WINAPI OleObjectConvert(LPOLEOBJECT obj,LPCSTR protocol,LPOLECLIENT client,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out){
    return create_from_object(ConvertItem,obj,protocol,client,doc,name,out);
}
static OLESTATUS dispose_object(LPOLEOBJECT object,BOOL deleting){
    if(!object || !object->lpvtbl)return OLE_ERROR_OBJECT;
    OLESTATUS (CALLBACK *method)(LPOLEOBJECT)=deleting?object->lpvtbl->Delete:object->lpvtbl->Release;
    if(!method)return OLE_ERROR_OBJECT;
    AcquireSRWLockExclusive(&document_lock);
    ObjectEntry *entry=find_object(object);
    unsigned generation=0;
    if(entry){
        if(entry->phase!=Live || entry->new_name){ReleaseSRWLockExclusive(&document_lock);return OLE_BUSY;}
        entry->phase=Disposing;
        entry->operation=OLE_DELETE;
        generation=++entry->generation;
        ++entry->refs;
    }
    ReleaseSRWLockExclusive(&document_lock);
    OLESTATUS status=method(object);
    if(entry){
        AcquireSRWLockExclusive(&document_lock);
        finish_operation(entry,Disposing,generation,status);
        drop_entry(entry);
        ReleaseSRWLockExclusive(&document_lock);
    }
    return status;
}
OLESTATUS WINAPI OleDelete(LPOLEOBJECT object){return dispose_object(object,TRUE);}
OLESTATUS WINAPI OleRelease(LPOLEOBJECT object){return dispose_object(object,FALSE);}

OLESTATUS WINAPI OleRename(LPOLEOBJECT object,LPCSTR name){
    if(!object || !object->lpvtbl || !object->lpvtbl->Rename)return OLE_ERROR_OBJECT;
    AcquireSRWLockExclusive(&document_lock);
    ObjectEntry *entry=find_object(object);
    OLESTATUS status=OLE_OK;
    if(entry){
        if(entry->phase!=Live || entry->new_name)status=OLE_BUSY;
        else if(!valid_item_name(name) || item_name_taken(entry->document,name,entry))status=OLE_ERROR_NAME;
        else if(!(entry->new_name=copy_name(name)))status=OLE_ERROR_MEMORY;
    }
    ReleaseSRWLockExclusive(&document_lock);
    if(status!=OLE_OK)return status;
    status=object->lpvtbl->Rename(object,name);
    if(entry){
        AcquireSRWLockExclusive(&document_lock);
        if(status==OLE_OK){LocalFree(entry->name);entry->name=entry->new_name;}
        else LocalFree(entry->new_name);
        entry->new_name=NULL;
        ReleaseSRWLockExclusive(&document_lock);
    }
    return status;
}

/* 正常 FreeLibrary 也會回收尚未撤銷的文件；程序終止時由程序 heap 一併回收。 */
BOOL WINAPI OleClientModule(HINSTANCE module,DWORD reason,LPVOID reserved){
    (void)module;
    if(reason==DLL_PROCESS_DETACH && !reserved){
        release_server_state();
        while(documents){
            Document *doc=documents;
            while(doc->objects)unlink_entry(doc->objects);
            documents=doc->next;
            LocalFree(doc->name);LocalFree(doc->category);LocalFree(doc);
        }
    }
    return TRUE;
}
