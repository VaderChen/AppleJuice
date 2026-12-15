/* OLE 1 伺服器程式庫（olesvr32.dll 的匯出以 forwarder 指向本映像的 NONAME 序號）與用戶端物件的伺服器連線。
   決策：
   - 本引擎沒有跨程序 DDE（DDEML 也只連同一程序的伺服器），OLE 1 伺服器只在同一程序內登錄與連線。類別沒有登錄中的伺服器時，
     建立、啟用與更新回 OLE_ERROR_LAUNCH，不啟動外部伺服器程式；OLE_SERVER_SINGLE 的伺服器已有文件時亦同。
   - OleRegisterServer 要求 HKEY_CLASSES_ROOT\類別 存在（否則 OLE_ERROR_CLASS）；同一程序重複登錄同一類別為 OLE_ERROR_ALREADY_REGISTERED；
     使用方式不是 OLE_SERVER_MULTI／SINGLE 為 OLE_ERROR_OPTION。hInstance 不使用。OleCreate 等建立函式同樣要求類別已登錄；
     檔案建立的類別省略時取 HKEY_CLASSES_ROOT\.副檔名 的預設值，OleCreateFromTemplate 一律依範本的副檔名。
   - 程式庫開啟的文件（伺服器的 Create、CreateFromTemplate、Edit、Open）在最後一個連線中斷時呼叫文件的 Close；Close 沒有撤銷文件時
     由程式庫撤銷。撤銷文件時對每個連線的用戶端物件送 OLE_CLOSED、呼叫伺服器物件的 Release，最後呼叫文件的 Release；
     這些 Release 在 OleRevokeServerDoc 返回前完成，因此一律回 OLE_OK。
   - 伺服器送 OLE_CLOSED 時只中斷用戶端物件；伺服器物件在文件撤銷或 OleRevokeObject 時才 Release，不在伺服器自己的回呼中釋放。
   - OleRevokeServer 撤銷該伺服器的全部文件（不呼叫 Close、不詢問儲存），佇列中的作業以 OLE_ERROR_COMM 結束，再呼叫伺服器的
     Release；仍有 OleLockServer 鎖定時回 OLE_WAIT_FOR_RELEASE，最後一次 OleUnlockServer 才呼叫 Release。程式庫不呼叫伺服器的 Exit
     （伺服器不是由程式庫啟動）。
   - OleBlockServer 之後，送往該伺服器的建立、啟用、更新與關閉排入佇列並回 OLE_WAIT_FOR_RELEASE；OleUnblockServer 每次處理一個，
     完成時對用戶端物件送 OLE_RELEASE（OleQueryReleaseError 為結果）；佇列處理完或原本就空時解除封鎖。封鎖期間其他需要伺服器的
     作業（Release／Delete、SetBounds、SetColorScheme、SetHostNames、Reconnect、CopyFromLink）回 OLE_BUSY，物件狀態不變。
     已回 OLE_WAIT_FOR_RELEASE 的建立之後失敗時，物件保留（OleQueryReleaseError 為失敗原因），由用戶端 OleDelete／OleRelease。
   - OleRevokeServer 撤銷期間的 OleUnlockServer 只減少鎖定數；伺服器的 Release 一律在全部文件撤銷之後呼叫。
   - 嵌入物件的伺服器文件名稱為「用戶端文件名稱/物件名稱」；Create、CreateFromTemplate、Edit 之後以 SetHostNames 傳入
     OleSetHostNames 的名稱，沒有設定時為用戶端文件的類別與名稱。Edit 之後以伺服器物件的 SetData 傳入原生資料（新的 HGLOBAL，
     成功時由伺服器擁有，失敗時程式庫釋放）。OleCreate 與 OleCreateFromTemplate 連線後呼叫物件的 Show(TRUE)；
     OleCreateInvisible 不顯示，fActivate 為 FALSE 時只建立沒有原生資料的嵌入物件。
   - OleCreateFromFile 取得原生與呈現資料後即關閉文件；OleCreateLinkFromFile 連到伺服器已登錄的同名文件時保持連線，
     否則開啟、取得資料後關閉。OleUpdate 對未連線的物件暫時連線、更新後關閉；OleActivate 的連線保留到 OleClose、刪除或伺服器關閉。
   - 嵌入物件在 OLE_CHANGED 與 OLE_SAVED 時重新取得原生資料與呈現資料再轉送通知；連結依更新選項：oleupdate_always 兩者都更新，
     oleupdate_onsave 只在 OLE_SAVED，oleupdate_oncall 只在 OleUpdate；
     伺服器沒有可用的圖片時保留原呈現資料。OleRenameServerDoc 更新連結物件的主題並送 OLE_RENAMED。
   - 同一物件的方法不應由多個執行緒同時呼叫（OLE 1 的單執行緒模型）；伺服器回呼更新快取時不與用戶端的讀取同步。
   - OleCopyFromLink：連結物件（未連線時暫時以連結開啟文件）向伺服器取得原生資料，產生沿用連結呈現資料的嵌入物件。
     OleObjectConvert 只支援 "Static"：以目前的標準圖片（METAFILEPICT、DIB、BITMAP）產生靜態物件，其他呈現為 OLE_ERROR_FORMAT、
     沒有呈現為 OLE_ERROR_BLANK。
   - Draw 支援 METAFILEPICT、DIB、BITMAP 與 ENHMETAFILE 呈現。
   - 本程式庫的物件不提供 SetData、RequestData、SetTargetDevice、Execute、Equal、CopyToClipboard、QueryOutOfDate（OLE_ERROR_OBJECT）。 */
typedef struct ServerRecord ServerRecord;
typedef struct ServerDocument ServerDocument;
typedef enum { DoCreate,DoTemplate,DoFromFile,DoLinkFile,DoInvisible,DoActivate,DoUpdate,DoClose } RequestKind;
typedef enum { ConnectCreate,ConnectTemplate,ConnectEdit,ConnectOpen,ConnectLink } ConnectMode;
typedef struct ServerRequest {
    struct ServerRequest *next;
    RequestKind kind;
    StreamObject *object;
    ObjectEntry *entry;     /* 排入佇列時增加的參照 */
    LPCSTR path;
    char *copy;             /* 排入佇列時 path 的複本 */
    UINT verb;
    BOOL show,focus;
} ServerRequest;
struct ServerRecord {
    ServerRecord *next;
    char *cls;
    LPOLESERVER server;
    OLE_SERVER_USE use;
    unsigned refs,locks;
    BOOL listed,revoked,released,blocked;
    BOOL revoking;          /* OleRevokeServer 正在撤銷文件：Release 留給它呼叫 */
    ServerRequest *queue;
};
struct ServerDocument {
    ServerDocument *next;
    ServerRecord *server;
    char *name;
    LPOLESERVERDOC doc;
    Connection *connections;
    unsigned refs;
    BOOL listed,revoked,library_opened;
};
struct Connection {
    OLECLIENT proxy;        /* 交給伺服器 GetObject 的通知介面 */
    Connection *next;
    ServerDocument *document;
    LPOLEOBJECT object;
    StreamObject *owner;
    unsigned refs;
    BOOL listed;
};
static ServerRecord *servers;
static ServerDocument *server_documents;

/* 以下 drop_*／unlist_* 在文件鎖內呼叫，只釋放記憶體。 */
static void drop_server(ServerRecord *s){if(!--s->refs){LocalFree(s->cls);LocalFree(s);}}
static void drop_document(ServerDocument *d){
    if(!--d->refs){ServerRecord *s=d->server;LocalFree(d->name);LocalFree(d);if(s)drop_server(s);}
}
static void drop_connection(Connection *c){if(!--c->refs){ServerDocument *d=c->document;LocalFree(c);drop_document(d);}}
static void unlist_server(ServerRecord *s){
    if(!s->listed)return;
    ServerRecord **slot=&servers;
    while(*slot!=s)slot=&(*slot)->next;
    *slot=s->next;s->listed=FALSE;drop_server(s);
}
static void unlist_document(ServerDocument *d){
    if(!d->listed)return;
    ServerDocument **slot=&server_documents;
    while(*slot!=d)slot=&(*slot)->next;
    *slot=d->next;d->listed=FALSE;drop_document(d);
}
static void unlist_connection(Connection *c){
    if(!c->listed)return;
    Connection **slot=&c->document->connections;
    while(*slot!=c)slot=&(*slot)->next;
    *slot=c->next;c->listed=FALSE;drop_connection(c);
}
static ServerRecord *find_server(LHSERVER handle){
    for(ServerRecord *s=servers;s;s=s->next)if((LHSERVER)s==handle)return s;
    return NULL;
}
static ServerRecord *running_server(LPCSTR cls){
    for(ServerRecord *s=servers;s;s=s->next)if(!s->revoked && !lstrcmpiA(s->cls,cls))return s;
    return NULL;
}
static ServerDocument *find_server_document(LHSERVERDOC handle){
    for(ServerDocument *d=server_documents;d;d=d->next)if((LHSERVERDOC)d==handle)return d;
    return NULL;
}
static ServerDocument *open_document(const ServerRecord *s,LPCSTR name){
    for(ServerDocument *d=server_documents;d;d=d->next)
        if(d->server==s && !d->revoked && d->doc && !lstrcmpiA(d->name,name))return d;
    return NULL;
}
static BOOL server_has_document(const ServerRecord *s){
    for(ServerDocument *d=server_documents;d;d=d->next)if(d->server==s && !d->revoked)return TRUE;
    return FALSE;
}
static BOOL class_registered(LPCSTR cls){
    HKEY key;
    if(RegOpenKeyA(HKEY_CLASSES_ROOT,cls,&key)!=ERROR_SUCCESS)return FALSE;
    RegCloseKey(key);
    return TRUE;
}
static BOOL class_from_file(LPCSTR path,char *out,LONG size){
    LPCSTR dot=NULL;
    for(LPCSTR p=path;*p;p=CharNextA(p)){
        if(*p=='.')dot=p;
        else if(*p=='\\' || *p=='/' || *p==':')dot=NULL;
    }
    if(!dot || !dot[1])return FALSE;
    LONG length=size;
    if(RegQueryValueA(HKEY_CLASSES_ROOT,dot,out,&length)!=ERROR_SUCCESS)return FALSE;
    out[size-1]=0;
    return out[0]!=0;
}
static int notify_client(StreamObject *o,OLE_NOTIFICATION notice){
    LPOLECLIENT client=o->client;
    return client && client->lpvtbl && client->lpvtbl->CallBack?client->lpvtbl->CallBack(client,notice,&o->iface):0;
}
static ObjectEntry *pin_entry(StreamObject *o){
    ObjectEntry *entry=find_object(&o->iface);
    if(entry)++entry->refs;
    return entry;
}
static void unpin_entry(ObjectEntry *entry){
    AcquireSRWLockExclusive(&document_lock);drop_entry(entry);ReleaseSRWLockExclusive(&document_lock);
}
static Connection *pin_link(StreamObject *o){
    AcquireSRWLockExclusive(&document_lock);
    Connection *c=o->link;
    if(c)++c->refs;
    ReleaseSRWLockExclusive(&document_lock);
    return c;
}
static void unpin_link(Connection *c){
    AcquireSRWLockExclusive(&document_lock);drop_connection(c);ReleaseSRWLockExclusive(&document_lock);
}
static void unpin_document(ServerDocument *d){
    AcquireSRWLockExclusive(&document_lock);drop_document(d);ReleaseSRWLockExclusive(&document_lock);
}

static void revoke_document(ServerDocument *d);
/* 呼叫端已持有 c 與 d 的參照。 */
static void close_library_document(ServerDocument *d){
    LPOLESERVERDOC doc=d->doc;
    if(doc && doc->lpvtbl && doc->lpvtbl->Close)(void)doc->lpvtbl->Close(doc);
    revoke_document(d);
}
static void release_connection(Connection *c,BOOL notify){
    AcquireSRWLockExclusive(&document_lock);
    if(!c->listed){ReleaseSRWLockExclusive(&document_lock);return;}
    StreamObject *o=c->owner;
    ObjectEntry *entry=NULL;
    if(o){o->link=NULL;c->owner=NULL;if(notify)entry=pin_entry(o);}
    ServerDocument *d=c->document;
    ++d->refs;
    LPOLEOBJECT object=c->object;
    unlist_connection(c);
    ReleaseSRWLockExclusive(&document_lock);
    if(entry)(void)notify_client(o,OLE_CLOSED);
    if(object && object->lpvtbl && object->lpvtbl->Release)(void)object->lpvtbl->Release(object);
    AcquireSRWLockExclusive(&document_lock);
    if(entry)drop_entry(entry);
    BOOL close=d->library_opened && d->listed && !d->revoked && !d->connections && d->doc;
    ReleaseSRWLockExclusive(&document_lock);
    if(close)close_library_document(d);
    unpin_document(d);
}
static void revoke_document(ServerDocument *d){
    AcquireSRWLockExclusive(&document_lock);
    if(d->revoked){ReleaseSRWLockExclusive(&document_lock);return;}
    d->revoked=TRUE;++d->refs;
    ReleaseSRWLockExclusive(&document_lock);
    for(;;){
        AcquireSRWLockExclusive(&document_lock);
        Connection *c=d->connections;
        if(c)++c->refs;
        ReleaseSRWLockExclusive(&document_lock);
        if(!c)break;
        release_connection(c,TRUE);
        unpin_link(c);
    }
    LPOLESERVERDOC doc=d->doc;
    if(doc && doc->lpvtbl && doc->lpvtbl->Release)(void)doc->lpvtbl->Release(doc);
    AcquireSRWLockExclusive(&document_lock);
    unlist_document(d);drop_document(d);
    ReleaseSRWLockExclusive(&document_lock);
}
static OLESTATUS disconnect_object(StreamObject *o){
    Connection *c=pin_link(o);
    if(c){release_connection(c,FALSE);unpin_link(c);}
    return OLE_OK;
}

static OLESTATUS server_data(LPOLEOBJECT server,OLECLIPFORMAT format,HANDLE *data){
    *data=NULL;
    if(!server->lpvtbl->GetData)return OLE_ERROR_OBJECT;
    OLESTATUS status=server->lpvtbl->GetData(server,format,data);
    if(status!=OLE_OK && status!=OLE_WARN_DELETE_DATA)return status;
    return *data?OLE_OK:OLE_ERROR_BLANK;
}
static OLECLIPFORMAT server_picture_format(LPOLEOBJECT server){
    if(!server->lpvtbl->EnumFormats)return CF_METAFILEPICT;
    OLECLIPFORMAT format=0;
    for(unsigned i=0;i<256;++i){
        format=server->lpvtbl->EnumFormats(server,format);
        if(!format)break;
        if(standard_picture(format))return format;
    }
    return 0;
}
/* 自伺服器物件取得原生資料（嵌入物件）與呈現資料，改寫快取。呈現資料失敗不妨礙原生資料更新。 */
static OLESTATUS refresh_from(StreamObject *o,LPOLEOBJECT server){
    if(!server || !server->lpvtbl)return OLE_ERROR_OBJECT;
    BYTE *native=NULL;
    DWORD native_size=0;
    Picture picture;
    zero_bytes(&picture,sizeof(picture));
    OLESTATUS status=OLE_OK,picture_status=OLE_OK;
    HANDLE data;
    if(o->type==OT_EMBEDDED){
        if(server_data(server,o->native_format,&data)!=OLE_OK)status=OLE_ERROR_REQUEST_NATIVE;
        else{
            native=global_bytes(data,&native_size);free_data(o->native_format,data);
            if(!native)status=OLE_ERROR_REQUEST_NATIVE;
        }
    }
    if(status==OLE_OK && o->render!=olerender_none){
        OLECLIPFORMAT format=o->render==olerender_format?o->render_format:server_picture_format(server);
        if(format && server_data(server,format,&data)==OLE_OK){
            picture_status=picture_from_handle(format,data,&picture);free_data(format,data);
        }else if(o->render==olerender_format)picture_status=OLE_ERROR_REQUEST_PICT;
    }
    if(status==OLE_OK)
        status=rewrite_object(o,NULL,native,native_size,o->type==OT_EMBEDDED,picture_status==OLE_OK && picture.format?&picture:NULL);
    LocalFree(native);free_picture(&picture);
    return status!=OLE_OK?status:picture_status;
}
static OLESTATUS refresh_object(StreamObject *o){
    Connection *c=pin_link(o);
    if(!c)return OLE_ERROR_NOT_OPEN;
    OLESTATUS status=refresh_from(o,c->object);
    unpin_link(c);
    return status;
}
static OLEOPT_UPDATE link_option(const StreamObject *o){
    return o->type==OT_LINK?(OLEOPT_UPDATE)read_le32(o->bytes+o->update):oleupdate_always;
}
/* 嵌入物件在變更與儲存時更新；連結依更新選項：always 兩者都更新，onsave 只在儲存時，oncall 只在 OleUpdate。 */
static BOOL refresh_on(const StreamObject *o,OLE_NOTIFICATION notice){
    OLEOPT_UPDATE option=link_option(o);
    return notice==OLE_CHANGED?option==oleupdate_always:notice==OLE_SAVED && option!=oleupdate_oncall;
}
/* 伺服器對 GetObject 取得的物件送出的通知。 */
static int CALLBACK connection_notify(LPOLECLIENT proxy,OLE_NOTIFICATION notice,LPOLEOBJECT object){
    Connection *c=(Connection*)proxy;
    (void)object;
    AcquireSRWLockExclusive(&document_lock);
    ++c->refs;
    StreamObject *o=c->owner;
    ObjectEntry *entry=o?pin_entry(o):NULL;
    if(!entry)o=NULL;
    else if(notice==OLE_CLOSED){o->link=NULL;c->owner=NULL;}
    ReleaseSRWLockExclusive(&document_lock);
    int result=0;
    if(o){
        if(refresh_on(o,notice))(void)refresh_from(o,c->object);
        if(notice!=OLE_RELEASE)result=notify_client(o,notice);
        unpin_entry(entry);
    }
    unpin_link(c);
    return result;
}
static OLECLIENTVTBL connection_methods={connection_notify};

static OLESTATUS mode_error(ConnectMode mode){
    return mode==ConnectCreate?OLE_ERROR_NEW:mode==ConnectTemplate?OLE_ERROR_TEMPLATE:mode==ConnectEdit?OLE_ERROR_EDIT:OLE_ERROR_OPEN;
}
static char *join_names(LPCSTR first,LPCSTR second){
    int a=lstrlenA(first),b=lstrlenA(second);
    char *text=LocalAlloc(LMEM_FIXED,(SIZE_T)a+(SIZE_T)b+2);
    if(text){copy_bytes((BYTE*)text,(const BYTE*)first,(DWORD)a);text[a]='/';copy_bytes((BYTE*)text+a+1,(const BYTE*)second,(DWORD)b+1);}
    return text;
}
/* 把物件連到同程序的伺服器：找到或開啟伺服器文件，再以 GetObject 取得伺服器物件。 */
static OLESTATUS connect_object(StreamObject *o,ConnectMode mode,LPCSTR path){
    LPCSTR cls=field_text(o,o->cls);
    LPCSTR topic=mode==ConnectLink?field_text(o,o->topic):path;
    LPCSTR item=mode==ConnectLink?field_text(o,o->item):"";
    ServerRecord *s=NULL;
    ServerDocument *d=NULL;
    char *name=NULL,*app=NULL,*host=NULL;
    BOOL created=FALSE;
    OLESTATUS status=OLE_OK;
    AcquireSRWLockExclusive(&document_lock);
    ObjectEntry *entry=find_object(&o->iface);
    if(o->link){ReleaseSRWLockExclusive(&document_lock);return OLE_OK;}
    if(!entry || !entry->document)status=OLE_ERROR_OBJECT;
    else if((mode==ConnectOpen || mode==ConnectLink) && (!topic || !*topic))status=OLE_ERROR_NAME;
    else if(!(s=running_server(cls)))status=OLE_ERROR_LAUNCH;
    else{
        ++s->refs;
        if(mode==ConnectLink && (d=open_document(s,topic)))++d->refs;
        else if(s->use==OLE_SERVER_SINGLE && server_has_document(s))status=OLE_ERROR_LAUNCH;
        else{
            name=mode==ConnectOpen || mode==ConnectLink?copy_name(topic):join_names(entry->document->name,entry->name);
            if(!name || !(d=LocalAlloc(LPTR,sizeof(*d))) || !(d->name=copy_name(name))){LocalFree(d);d=NULL;status=OLE_ERROR_MEMORY;}
            else{
                d->server=s;++s->refs;d->library_opened=TRUE;d->refs=2;d->listed=TRUE;
                d->next=server_documents;server_documents=d;created=TRUE;
            }
        }
        if(status==OLE_OK && created && mode!=ConnectOpen && mode!=ConnectLink){
            app=copy_name(o->host_app?o->host_app:entry->document->category);
            host=copy_name(o->host_doc?o->host_doc:entry->document->name);
        }
    }
    ReleaseSRWLockExclusive(&document_lock);
    if(status==OLE_OK && created){
        LPOLESERVER server=s->server;
        LHSERVERDOC handle=(LHSERVERDOC)d;
        LPOLESERVERDOC doc=NULL;
        if(mode==ConnectCreate)status=server->lpvtbl->Create?server->lpvtbl->Create(server,handle,cls,name,&doc):OLE_ERROR_NEW;
        else if(mode==ConnectTemplate)
            status=server->lpvtbl->CreateFromTemplate?server->lpvtbl->CreateFromTemplate(server,handle,cls,name,path,&doc):OLE_ERROR_TEMPLATE;
        else if(mode==ConnectEdit)status=server->lpvtbl->Edit?server->lpvtbl->Edit(server,handle,cls,name,&doc):OLE_ERROR_EDIT;
        else status=server->lpvtbl->Open?server->lpvtbl->Open(server,handle,name,&doc):OLE_ERROR_OPEN;
        if(status==OLE_OK && (!doc || !doc->lpvtbl))status=mode_error(mode);
        AcquireSRWLockExclusive(&document_lock);
        BOOL revoked=d->revoked;
        if(status==OLE_OK && !revoked)d->doc=doc;
        else unlist_document(d);
        ReleaseSRWLockExclusive(&document_lock);
        if(status==OLE_OK && revoked){
            /* 伺服器在建立期間撤銷了文件：文件從未交給程式庫，由此釋放。 */
            if(doc->lpvtbl->Release)(void)doc->lpvtbl->Release(doc);
            status=mode_error(mode);
        }
        if(status==OLE_OK && app && host && doc->lpvtbl->SetHostNames)(void)doc->lpvtbl->SetHostNames(doc,app,host);
    }
    Connection *c=NULL;
    if(status==OLE_OK){
        if(!(c=LocalAlloc(LPTR,sizeof(*c))))status=OLE_ERROR_MEMORY;
        else{
            c->proxy.lpvtbl=&connection_methods;c->document=d;
            AcquireSRWLockExclusive(&document_lock);
            if(d->revoked){LocalFree(c);c=NULL;status=mode_error(mode);}
            else{++d->refs;c->refs=2;c->listed=TRUE;c->next=d->connections;d->connections=c;}
            ReleaseSRWLockExclusive(&document_lock);
        }
    }
    if(c){
        LPOLESERVERDOC doc=d->doc;
        LPOLEOBJECT object=NULL;
        status=doc->lpvtbl->GetObject?doc->lpvtbl->GetObject(doc,item,&object,&c->proxy):OLE_ERROR_OBJECT;
        if(status==OLE_OK && (!object || !object->lpvtbl))status=OLE_ERROR_OBJECT;
        AcquireSRWLockExclusive(&document_lock);
        BOOL lost=status==OLE_OK && !c->listed;
        if(status==OLE_OK && !lost){c->object=object;c->owner=o;o->link=c;}
        ReleaseSRWLockExclusive(&document_lock);
        if(lost){
            /* 文件在 GetObject 期間被撤銷。 */
            if(object->lpvtbl->Release)(void)object->lpvtbl->Release(object);
            status=mode_error(mode);
        }
        if(status==OLE_OK && mode==ConnectEdit && o->native.size){
            status=OLE_ERROR_POKE_NATIVE;
            HGLOBAL data=object->lpvtbl->SetData?GlobalAlloc(GMEM_MOVEABLE,o->native.size):NULL;
            BYTE *bytes=data?GlobalLock(data):NULL;
            if(bytes){
                copy_bytes(bytes,o->bytes+o->native.offset,o->native.size);GlobalUnlock(data);
                status=object->lpvtbl->SetData(object,o->native_format,data);
                if(status!=OLE_OK)GlobalFree(data);
            }else if(data)GlobalFree(data);
        }
        if(status!=OLE_OK)release_connection(c,FALSE);
        unpin_link(c);
    }else if(created && d && status!=OLE_OK){
        AcquireSRWLockExclusive(&document_lock);
        BOOL open=d->listed && !d->revoked && d->doc;
        ReleaseSRWLockExclusive(&document_lock);
        if(open)close_library_document(d);
    }
    AcquireSRWLockExclusive(&document_lock);
    if(d)drop_document(d);
    if(s)drop_server(s);
    ReleaseSRWLockExclusive(&document_lock);
    LocalFree(name);LocalFree(app);LocalFree(host);
    return status;
}
static OLESTATUS call_server(StreamObject *o,BOOL show_only,UINT verb,BOOL show,BOOL focus){
    Connection *c=pin_link(o);
    if(!c)return OLE_ERROR_NOT_OPEN;
    LPOLEOBJECT object=c->object;
    OLESTATUS status=show_only?(object->lpvtbl->Show?object->lpvtbl->Show(object,TRUE):OLE_ERROR_SHOW)
                              :(object->lpvtbl->DoVerb?object->lpvtbl->DoVerb(object,verb,show,focus):OLE_ERROR_DOVERB);
    unpin_link(c);
    return status;
}
static OLESTATUS run_request(const ServerRequest *r){
    StreamObject *o=r->object;
    Connection *current=pin_link(o);
    BOOL connected=current!=NULL;
    if(current)unpin_link(current);
    OLESTATUS status;
    switch(r->kind){
    case DoClose:
        return disconnect_object(o);
    case DoActivate:
        status=connected?OLE_OK:connect_object(o,o->type==OT_LINK?ConnectLink:ConnectEdit,NULL);
        return status==OLE_OK?call_server(o,FALSE,r->verb,r->show,r->focus):status;
    case DoUpdate:
        status=connected?OLE_OK:connect_object(o,o->type==OT_LINK?ConnectLink:ConnectEdit,NULL);
        if(status!=OLE_OK)return status;
        status=refresh_object(o);
        if(!connected)(void)disconnect_object(o);
        return status;
    default:
        break;
    }
    ConnectMode mode=r->kind==DoTemplate?ConnectTemplate:r->kind==DoFromFile?ConnectOpen:r->kind==DoLinkFile?ConnectLink:ConnectCreate;
    status=connect_object(o,mode,r->path);
    if(status==OLE_OK && (r->kind==DoCreate || r->kind==DoTemplate))status=call_server(o,TRUE,0,TRUE,TRUE);
    OLESTATUS fetched=status==OLE_OK?refresh_object(o):status;
    if(r->kind==DoFromFile)status=fetched;
    BOOL temporary=r->kind==DoFromFile;
    if(r->kind==DoLinkFile){
        AcquireSRWLockExclusive(&document_lock);
        temporary=o->link && o->link->document->library_opened;
        ReleaseSRWLockExclusive(&document_lock);
    }
    if(status!=OLE_OK || temporary)(void)disconnect_object(o);
    return status;
}
/* 伺服器封鎖時排入佇列；否則立即執行。 */
static OLESTATUS start_request(StreamObject *o,RequestKind kind,LPCSTR path,UINT verb,BOOL show,BOOL focus){
    ServerRequest request;
    zero_bytes(&request,sizeof(request));
    request.kind=kind;request.object=o;request.path=path;request.verb=verb;request.show=show;request.focus=focus;
    OLESTATUS status=OLE_OK;
    BOOL queued=FALSE;
    AcquireSRWLockExclusive(&document_lock);
    ServerRecord *s=o->link?o->link->document->server:running_server(field_text(o,o->cls));
    if(s && s->blocked && !s->revoked){
        ServerRequest *r=LocalAlloc(LPTR,sizeof(*r));
        ObjectEntry *entry=find_object(&o->iface);
        if(!entry){LocalFree(r);status=OLE_ERROR_OBJECT;}
        else if(!r || (path && !(r->copy=copy_name(path)))){LocalFree(r);status=OLE_ERROR_MEMORY;}
        else{
            r->kind=kind;r->object=o;r->path=r->copy;r->verb=verb;r->show=show;r->focus=focus;
            r->entry=entry;++entry->refs;
            ServerRequest **tail=&s->queue;
            while(*tail)tail=&(*tail)->next;
            *tail=r;
            o->busy=TRUE;o->release_error=OLE_OK;
            queued=TRUE;status=OLE_WAIT_FOR_RELEASE;
        }
    }
    ReleaseSRWLockExclusive(&document_lock);
    return status==OLE_OK && !queued?run_request(&request):status;
}
static void complete_request(ServerRequest *r,OLESTATUS status){
    StreamObject *o=r->object;
    o->release_error=status;o->busy=FALSE;
    (void)notify_client(o,OLE_RELEASE);
    unpin_entry(r->entry);
    LocalFree(r->copy);LocalFree(r);
}

/* 建立函式共用：寫出沒有資料的嵌入或連結物件、登錄，再交由伺服器建立或開啟。 */
static OLESTATUS create_with_server(RequestKind kind,LPCSTR protocol,LPOLECLIENT client,LPCSTR cls,LPCSTR path,LPCSTR item,
                                    LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out,OLEOPT_RENDER render,OLECLIPFORMAT format,BOOL start){
    if(!out)return OLE_ERROR_ADDRESS;
    *out=NULL;
    if(!protocol || lstrcmpiA(protocol,"StdFileEditing"))return OLE_ERROR_PROTOCOL;
    OLESTATUS status=check_render(render,format,FALSE);
    if(status!=OLE_OK)return status;
    if(!valid_item_name(name))return OLE_ERROR_NAME;
    BOOL file=kind==DoTemplate || kind==DoFromFile || kind==DoLinkFile;
    if(file && (!path || !*path))return kind==DoTemplate?OLE_ERROR_TEMPLATE:OLE_ERROR_NAME;
    char found[256];
    if(cls && *cls){if(lstrlenA(cls)>=(int)sizeof(found))return OLE_ERROR_CLASS;}
    else if(!file || !class_from_file(path,found,(LONG)sizeof(found)))return OLE_ERROR_CLASS;
    else cls=found;
    if(!class_registered(cls))return OLE_ERROR_CLASS;
    ImageParts parts;
    zero_bytes(&parts,sizeof(parts));
    parts.type=kind==DoLinkFile?OT_LINK:OT_EMBEDDED;parts.cls=cls;parts.update=oleupdate_always;
    parts.topic=kind==DoLinkFile?path:"";parts.item=kind==DoLinkFile && item?item:"";
    ImageWriter w;
    zero_bytes(&w,sizeof(w));
    if(!write_image(&parts,&w)){LocalFree(w.bytes);return OLE_ERROR_MEMORY;}
    OLE_RELEASE_METHOD method=kind==DoTemplate?OLE_CREATEFROMTEMPLATE:kind==DoFromFile?OLE_CREATEFROMFILE:
                              kind==DoLinkFile?OLE_CREATELINKFROMFILE:kind==DoInvisible?OLE_CREATEINVISIBLE:OLE_CREATE;
    ObjectEntry *entry;
    StreamObject *o;
    status=begin_creation(doc,name,client,method,&w,FALSE,render,format,&entry,&o);
    LocalFree(w.bytes);
    if(status!=OLE_OK)return status;
    status=start?start_request(o,kind,path,0,FALSE,FALSE):OLE_OK;
    if(status!=OLE_OK && status!=OLE_WAIT_FOR_RELEASE)(void)disconnect_object(o);
    return end_creation(entry,o,status,out);
}
OLESTATUS WINAPI OleCreate(LPCSTR protocol,LPOLECLIENT client,LPCSTR cls,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out,
                           OLEOPT_RENDER render,OLECLIPFORMAT format){
    return create_with_server(DoCreate,protocol,client,cls,NULL,NULL,doc,name,out,render,format,TRUE);
}
OLESTATUS WINAPI OleCreateInvisible(LPCSTR protocol,LPOLECLIENT client,LPCSTR cls,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out,
                                    OLEOPT_RENDER render,OLECLIPFORMAT format,BOOL activate){
    return create_with_server(DoInvisible,protocol,client,cls,NULL,NULL,doc,name,out,render,format,activate);
}
OLESTATUS WINAPI OleCreateFromTemplate(LPCSTR protocol,LPOLECLIENT client,LPCSTR path,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out,
                                       OLEOPT_RENDER render,OLECLIPFORMAT format){
    return create_with_server(DoTemplate,protocol,client,NULL,path,NULL,doc,name,out,render,format,TRUE);
}
OLESTATUS WINAPI OleCreateFromFile(LPCSTR protocol,LPOLECLIENT client,LPCSTR cls,LPCSTR path,LHCLIENTDOC doc,LPCSTR name,
                                   LPOLEOBJECT *out,OLEOPT_RENDER render,OLECLIPFORMAT format){
    return create_with_server(DoFromFile,protocol,client,cls,path,NULL,doc,name,out,render,format,TRUE);
}
OLESTATUS WINAPI OleCreateLinkFromFile(LPCSTR protocol,LPOLECLIENT client,LPCSTR cls,LPCSTR path,LPCSTR item,LHCLIENTDOC doc,
                                       LPCSTR name,LPOLEOBJECT *out,OLEOPT_RENDER render,OLECLIPFORMAT format){
    return create_with_server(DoLinkFile,protocol,client,cls,path,item,doc,name,out,render,format,TRUE);
}

/* 本程式庫物件（stored_methods）中需要伺服器的方法。 */
static BOOL link_blocked(Connection *c){return c->document->server->blocked;}
static OLESTATUS CALLBACK object_release(LPOLEOBJECT obj){
    StreamObject *o=(StreamObject*)obj;
    if(o->busy)return OLE_BUSY;
    Connection *c=pin_link(o);
    if(c){
        AcquireSRWLockExclusive(&document_lock);
        BOOL blocked=link_blocked(c);
        ReleaseSRWLockExclusive(&document_lock);
        if(!blocked)release_connection(c,FALSE);
        unpin_link(c);
        if(blocked)return OLE_BUSY;
    }
    AcquireSRWLockExclusive(&document_lock);
    ObjectEntry *entry=find_object(obj);
    if(entry)unlink_entry(entry);
    ReleaseSRWLockExclusive(&document_lock);
    return OLE_OK;
}
static OLESTATUS CALLBACK object_activate(LPOLEOBJECT obj,UINT verb,BOOL show,BOOL focus,HWND window,const RECT *bounds){
    StreamObject *o=(StreamObject*)obj;
    (void)window;(void)bounds;
    if(o->type==OT_STATIC)return OLE_ERROR_STATIC;
    if(o->busy)return OLE_BUSY;
    o->method=OLE_ACTIVATE;
    return start_request(o,DoActivate,NULL,verb,show,focus);
}
static OLESTATUS CALLBACK object_update(LPOLEOBJECT obj){
    StreamObject *o=(StreamObject*)obj;
    if(o->type==OT_STATIC)return OLE_ERROR_STATIC;
    if(o->busy)return OLE_BUSY;
    o->method=OLE_UPDATE;
    return start_request(o,DoUpdate,NULL,0,FALSE,FALSE);
}
static OLESTATUS CALLBACK object_close(LPOLEOBJECT obj){
    StreamObject *o=(StreamObject*)obj;
    if(o->busy)return OLE_BUSY;
    if(!o->link)return OLE_OK;
    o->method=OLE_CLOSE;
    return start_request(o,DoClose,NULL,0,FALSE,FALSE);
}
/* 只連到伺服器已開啟的文件，不開啟新文件。 */
static OLESTATUS CALLBACK object_reconnect(LPOLEOBJECT obj){
    StreamObject *o=(StreamObject*)obj;
    if(o->type!=OT_LINK)return OLE_ERROR_NOT_LINK;
    if(o->busy)return OLE_BUSY;
    if(o->link)return OLE_OK;
    AcquireSRWLockExclusive(&document_lock);
    ServerRecord *s=running_server(field_text(o,o->cls));
    BOOL open=s && open_document(s,field_text(o,o->topic)),blocked=s && s->blocked;
    ReleaseSRWLockExclusive(&document_lock);
    if(!open)return OLE_OK;
    if(blocked)return OLE_BUSY;
    o->method=OLE_RECONNECT;
    OLESTATUS status=connect_object(o,ConnectLink,NULL);
    if(status==OLE_OK && link_option(o)==oleupdate_always)(void)refresh_object(o);
    return status;
}
static OLESTATUS CALLBACK object_query_open(LPOLEOBJECT obj){return ((StreamObject*)obj)->link?OLE_OK:OLE_ERROR_NOT_OPEN;}
static OLESTATUS CALLBACK object_set_update(LPOLEOBJECT obj,OLEOPT_UPDATE option){
    StreamObject *o=(StreamObject*)obj;
    if(o->type!=OT_LINK)return OLE_ERROR_NOT_LINK;
    if(option!=oleupdate_always && option!=oleupdate_onsave && option!=oleupdate_oncall)return OLE_ERROR_OPTION;
    BYTE *p=o->bytes+o->update;
    p[0]=(BYTE)option;p[1]=(BYTE)(option>>8);p[2]=(BYTE)(option>>16);p[3]=(BYTE)(option>>24);
    return OLE_OK;
}
static OLESTATUS CALLBACK object_set_host_names(LPOLEOBJECT obj,LPCSTR app,LPCSTR doc){
    StreamObject *o=(StreamObject*)obj;
    if(o->type==OT_STATIC)return OLE_ERROR_STATIC;
    if(!app || !doc)return OLE_ERROR_ADDRESS;
    char *a=copy_name(app),*d=copy_name(doc);
    if(!a || !d){LocalFree(a);LocalFree(d);return OLE_ERROR_MEMORY;}
    /* 先交給已連線的伺服器文件；封鎖或失敗時保留原名稱。 */
    OLESTATUS status=OLE_OK;
    Connection *c=pin_link(o);
    if(c){
        AcquireSRWLockExclusive(&document_lock);
        BOOL blocked=link_blocked(c);
        ReleaseSRWLockExclusive(&document_lock);
        LPOLESERVERDOC server=c->document->doc;
        if(blocked)status=OLE_BUSY;
        else if(o->type==OT_EMBEDDED && server->lpvtbl->SetHostNames)status=server->lpvtbl->SetHostNames(server,app,doc);
        unpin_link(c);
    }
    if(status!=OLE_OK){LocalFree(a);LocalFree(d);return status;}
    AcquireSRWLockExclusive(&document_lock);
    char *old_app=o->host_app,*old_doc=o->host_doc;
    o->host_app=a;o->host_doc=d;
    ReleaseSRWLockExclusive(&document_lock);
    LocalFree(old_app);LocalFree(old_doc);
    return OLE_OK;
}
static OLESTATUS CALLBACK object_set_bounds(LPOLEOBJECT obj,const RECT *bounds){
    StreamObject *o=(StreamObject*)obj;
    if(o->type==OT_STATIC)return OLE_ERROR_STATIC;
    if(!bounds)return OLE_ERROR_ADDRESS;
    Connection *c=pin_link(o);
    if(!c)return OLE_OK;
    AcquireSRWLockExclusive(&document_lock);
    BOOL blocked=link_blocked(c);
    ReleaseSRWLockExclusive(&document_lock);
    LPOLESERVERDOC server=c->document->doc;
    OLESTATUS status=blocked?OLE_BUSY:
        o->type==OT_EMBEDDED && server->lpvtbl->SetDocDimensions?server->lpvtbl->SetDocDimensions(server,bounds):OLE_OK;
    unpin_link(c);
    return status;
}
static OLESTATUS CALLBACK object_set_colors(LPOLEOBJECT obj,const LOGPALETTE *palette){
    StreamObject *o=(StreamObject*)obj;
    if(o->type==OT_STATIC)return OLE_ERROR_STATIC;
    if(!palette)return OLE_ERROR_PALETTE;
    Connection *c=pin_link(o);
    if(!c)return OLE_OK;
    AcquireSRWLockExclusive(&document_lock);
    BOOL blocked=link_blocked(c);
    ReleaseSRWLockExclusive(&document_lock);
    LPOLESERVERDOC server=c->document->doc;
    OLESTATUS status=blocked?OLE_BUSY:
        o->type==OT_EMBEDDED && server->lpvtbl->SetColorScheme?server->lpvtbl->SetColorScheme(server,palette):OLE_OK;
    unpin_link(c);
    return status;
}

OLESTATUS WINAPI OleLockServer(LPOLEOBJECT object,LHSERVER *out){
    if(!out)return OLE_ERROR_ADDRESS;
    *out=0;
    if(!object || object->lpvtbl!=&stored_methods)return OLE_ERROR_OBJECT;
    StreamObject *o=(StreamObject*)object;
    if(o->type==OT_STATIC)return OLE_ERROR_STATIC;
    AcquireSRWLockExclusive(&document_lock);
    ServerRecord *s=o->link?o->link->document->server:running_server(field_text(o,o->cls));
    if(s && s->revoked)s=NULL;
    if(s){++s->locks;++s->refs;*out=(LHSERVER)s;}
    ReleaseSRWLockExclusive(&document_lock);
    return s?OLE_OK:OLE_ERROR_LAUNCH;
}
OLESTATUS WINAPI OleUnlockServer(LHSERVER handle){
    AcquireSRWLockExclusive(&document_lock);
    ServerRecord *s=find_server(handle);
    if(!s || !s->locks){ReleaseSRWLockExclusive(&document_lock);return OLE_ERROR_HANDLE;}
    --s->locks;
    BOOL release=s->revoked && !s->revoking && !s->locks && !s->released;
    if(release)s->released=TRUE;
    ReleaseSRWLockExclusive(&document_lock);
    if(release && s->server->lpvtbl->Release)(void)s->server->lpvtbl->Release(s->server);
    AcquireSRWLockExclusive(&document_lock);
    if(s->revoked && !s->revoking && !s->locks)unlist_server(s);
    drop_server(s);
    ReleaseSRWLockExclusive(&document_lock);
    return OLE_OK;
}

OLESTATUS WINAPI OleRegisterServer(LPCSTR cls,LPOLESERVER server,LHSERVER *out,HINSTANCE instance,OLE_SERVER_USE use){
    (void)instance;
    if(!out)return OLE_ERROR_ADDRESS;
    *out=0;
    if(!server || !server->lpvtbl)return OLE_ERROR_ADDRESS;
    if(!cls || !*cls || !class_registered(cls))return OLE_ERROR_CLASS;
    if(use!=OLE_SERVER_MULTI && use!=OLE_SERVER_SINGLE)return OLE_ERROR_OPTION;
    ServerRecord *s=LocalAlloc(LPTR,sizeof(*s));
    if(!s || !(s->cls=copy_name(cls))){LocalFree(s);return OLE_ERROR_MEMORY;}
    s->server=server;s->use=use;s->refs=1;s->listed=TRUE;
    AcquireSRWLockExclusive(&document_lock);
    BOOL taken=running_server(cls)!=NULL;
    if(!taken){s->next=servers;servers=s;*out=(LHSERVER)s;}
    ReleaseSRWLockExclusive(&document_lock);
    if(taken){LocalFree(s->cls);LocalFree(s);return OLE_ERROR_ALREADY_REGISTERED;}
    return OLE_OK;
}
OLESTATUS WINAPI OleRevokeServer(LHSERVER handle){
    AcquireSRWLockExclusive(&document_lock);
    ServerRecord *s=find_server(handle);
    if(!s || s->revoked){ReleaseSRWLockExclusive(&document_lock);return OLE_ERROR_HANDLE;}
    s->revoked=TRUE;s->revoking=TRUE;s->blocked=FALSE;++s->refs;
    ServerRequest *queue=s->queue;
    s->queue=NULL;
    ReleaseSRWLockExclusive(&document_lock);
    while(queue){ServerRequest *r=queue;queue=r->next;complete_request(r,OLE_ERROR_COMM);}
    for(;;){
        AcquireSRWLockExclusive(&document_lock);
        ServerDocument *d=server_documents;
        while(d && (d->server!=s || d->revoked))d=d->next;
        if(d)++d->refs;
        ReleaseSRWLockExclusive(&document_lock);
        if(!d)break;
        revoke_document(d);
        unpin_document(d);
    }
    AcquireSRWLockExclusive(&document_lock);
    s->revoking=FALSE;
    BOOL release=!s->locks && !s->released;
    if(release)s->released=TRUE;
    ReleaseSRWLockExclusive(&document_lock);
    if(release && s->server->lpvtbl->Release)(void)s->server->lpvtbl->Release(s->server);
    AcquireSRWLockExclusive(&document_lock);
    if(!s->locks)unlist_server(s);
    drop_server(s);
    ReleaseSRWLockExclusive(&document_lock);
    return release?OLE_OK:OLE_WAIT_FOR_RELEASE;
}
OLESTATUS WINAPI OleBlockServer(LHSERVER handle){
    AcquireSRWLockExclusive(&document_lock);
    ServerRecord *s=find_server(handle);
    BOOL valid=s && !s->revoked;
    if(valid)s->blocked=TRUE;
    ReleaseSRWLockExclusive(&document_lock);
    return valid?OLE_OK:OLE_ERROR_HANDLE;
}
OLESTATUS WINAPI OleUnblockServer(LHSERVER handle,BOOL *more){
    if(!more)return OLE_ERROR_ADDRESS;
    *more=FALSE;
    AcquireSRWLockExclusive(&document_lock);
    ServerRecord *s=find_server(handle);
    if(!s || s->revoked){ReleaseSRWLockExclusive(&document_lock);return OLE_ERROR_HANDLE;}
    ++s->refs;
    ServerRequest *r=s->queue;
    if(r)s->queue=r->next;
    if(!s->queue)s->blocked=FALSE;
    ReleaseSRWLockExclusive(&document_lock);
    if(r)complete_request(r,run_request(r));
    AcquireSRWLockExclusive(&document_lock);
    *more=s->queue!=NULL;
    drop_server(s);
    ReleaseSRWLockExclusive(&document_lock);
    return OLE_OK;
}
OLESTATUS WINAPI OleRegisterServerDoc(LHSERVER handle,LPCSTR name,LPOLESERVERDOC doc,LHSERVERDOC *out){
    if(!out)return OLE_ERROR_ADDRESS;
    *out=0;
    if(!doc || !doc->lpvtbl)return OLE_ERROR_ADDRESS;
    if(!name || !*name)return OLE_ERROR_NAME;
    ServerDocument *d=LocalAlloc(LPTR,sizeof(*d));
    if(!d || !(d->name=copy_name(name))){LocalFree(d);return OLE_ERROR_MEMORY;}
    AcquireSRWLockExclusive(&document_lock);
    ServerRecord *s=find_server(handle);
    OLESTATUS status=!s || s->revoked?OLE_ERROR_HANDLE:open_document(s,name)?OLE_ERROR_ALREADY_REGISTERED:OLE_OK;
    if(status==OLE_OK){
        d->server=s;++s->refs;d->doc=doc;d->refs=1;d->listed=TRUE;
        d->next=server_documents;server_documents=d;*out=(LHSERVERDOC)d;
    }
    ReleaseSRWLockExclusive(&document_lock);
    if(status!=OLE_OK){LocalFree(d->name);LocalFree(d);}
    return status;
}
static ServerDocument *pin_server_document(LHSERVERDOC handle){
    AcquireSRWLockExclusive(&document_lock);
    ServerDocument *d=find_server_document(handle);
    if(d && d->revoked)d=NULL;
    if(d)++d->refs;
    ReleaseSRWLockExclusive(&document_lock);
    return d;
}
OLESTATUS WINAPI OleRevokeServerDoc(LHSERVERDOC handle){
    ServerDocument *d=pin_server_document(handle);
    if(!d)return OLE_ERROR_HANDLE;
    revoke_document(d);
    unpin_document(d);
    return OLE_OK;
}
/* 對文件目前的每個連線物件：rename 不為 NULL 時改寫連結的主題，saved 時重新取得資料，再送 notice。 */
static void notify_document(ServerDocument *d,OLE_NOTIFICATION notice,LPCSTR rename){
    AcquireSRWLockExclusive(&document_lock);
    unsigned count=0;
    for(Connection *c=d->connections;c;c=c->next)if(c->owner)++count;
    Connection **pinned=count?LocalAlloc(LPTR,count*sizeof(*pinned)):NULL;
    ObjectEntry **entries=count?LocalAlloc(LPTR,count*sizeof(*entries)):NULL;
    unsigned n=0;
    if(pinned && entries)
        for(Connection *c=d->connections;c && n<count;c=c->next){
            ObjectEntry *entry=c->owner?pin_entry(c->owner):NULL;
            if(entry){++c->refs;pinned[n]=c;entries[n]=entry;++n;}
        }
    ReleaseSRWLockExclusive(&document_lock);
    for(unsigned i=0;i<n;++i){
        /* 前一個物件的用戶端回呼可能已中斷或刪除這個物件：每次在鎖內重新確認連線仍屬於它。 */
        AcquireSRWLockExclusive(&document_lock);
        Connection *c=pinned[i];
        StreamObject *o=c->listed && c->owner && entries[i]->document && &c->owner->iface==entries[i]->object?c->owner:NULL;
        LPOLEOBJECT server=o?c->object:NULL;
        ReleaseSRWLockExclusive(&document_lock);
        if(!o || (rename && o->type!=OT_LINK))continue;
        if(rename)(void)rewrite_object(o,rename,NULL,0,FALSE,NULL);
        if(refresh_on(o,notice))(void)refresh_from(o,server);
        (void)notify_client(o,notice);
    }
    AcquireSRWLockExclusive(&document_lock);
    for(unsigned i=0;i<n;++i){drop_connection(pinned[i]);drop_entry(entries[i]);}
    ReleaseSRWLockExclusive(&document_lock);
    LocalFree(pinned);LocalFree(entries);
}
OLESTATUS WINAPI OleRenameServerDoc(LHSERVERDOC handle,LPCSTR name){
    if(!name || !*name)return OLE_ERROR_NAME;
    char *copy=copy_name(name);
    if(!copy)return OLE_ERROR_MEMORY;
    ServerDocument *d=pin_server_document(handle);
    if(!d){LocalFree(copy);return OLE_ERROR_HANDLE;}
    AcquireSRWLockExclusive(&document_lock);
    char *old=d->name;
    d->name=copy;
    ReleaseSRWLockExclusive(&document_lock);
    LocalFree(old);
    notify_document(d,OLE_RENAMED,name);
    unpin_document(d);
    return OLE_OK;
}
OLESTATUS WINAPI OleSavedServerDoc(LHSERVERDOC handle){
    ServerDocument *d=pin_server_document(handle);
    if(!d)return OLE_ERROR_HANDLE;
    notify_document(d,OLE_SAVED,NULL);
    unpin_document(d);
    return OLE_OK;
}
OLESTATUS WINAPI OleRevertServerDoc(LHSERVERDOC handle){
    ServerDocument *d=pin_server_document(handle);
    if(!d)return OLE_ERROR_HANDLE;
    unpin_document(d);
    return OLE_OK;
}
/* lpclient 是程式庫交給伺服器 GetObject 的通知介面；用戶端物件收到 OLE_CLOSED，伺服器物件收到 Release。 */
OLESTATUS WINAPI OleRevokeObject(LPOLECLIENT client){
    Connection *found=NULL;
    AcquireSRWLockExclusive(&document_lock);
    for(ServerDocument *d=server_documents;d && !found;d=d->next)
        for(Connection *c=d->connections;c;c=c->next)if(&c->proxy==client){found=c;break;}
    if(found)++found->refs;
    ReleaseSRWLockExclusive(&document_lock);
    if(!found)return OLE_ERROR_OBJECT;
    release_connection(found,TRUE);
    unpin_link(found);
    return OLE_OK;
}

/* FreeLibrary 時（不是程序結束）回收伺服器登錄；不呼叫伺服器或用戶端的回呼。 */
static void release_server_state(void){
    while(server_documents){
        ServerDocument *d=server_documents;
        server_documents=d->next;
        while(d->connections){Connection *c=d->connections;d->connections=c->next;if(c->owner)c->owner->link=NULL;LocalFree(c);}
        LocalFree(d->name);LocalFree(d);
    }
    while(servers){
        ServerRecord *s=servers;
        servers=s->next;
        while(s->queue){ServerRequest *r=s->queue;s->queue=r->next;if(r->entry)drop_entry(r->entry);LocalFree(r->copy);LocalFree(r);}
        LocalFree(s->cls);LocalFree(s);
    }
}

/* OleCopyFromLink：見檔頭。新物件尚未登錄，create_from_object 以呼叫端的名稱登錄並在回收時釋放。 */
static OLESTATUS CALLBACK stored_copy_from_link(LPOLEOBJECT obj,LPOLECLIENT client,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out){
    (void)doc;(void)name;
    if(!out)return OLE_ERROR_ADDRESS;
    *out=NULL;
    StreamObject *o=(StreamObject*)obj;
    if(o->type!=OT_LINK)return OLE_ERROR_NOT_LINK;
    if(o->busy)return OLE_BUSY;
    OLECLIPFORMAT native_format=registered_format("Native");
    if(!native_format)return OLE_ERROR_MEMORY;
    Connection *c=pin_link(o);
    BOOL temporary=!c,blocked;
    AcquireSRWLockExclusive(&document_lock);
    if(c)blocked=link_blocked(c);
    else{ServerRecord *s=running_server(field_text(o,o->cls));blocked=s && s->blocked;}
    ReleaseSRWLockExclusive(&document_lock);
    if(blocked){if(c)unpin_link(c);return OLE_BUSY;}
    if(temporary){
        OLESTATUS connected=connect_object(o,ConnectLink,NULL);
        if(connected!=OLE_OK)return connected;
        if(!(c=pin_link(o)))return OLE_ERROR_NOT_OPEN;
    }
    OLESTATUS status=OLE_OK;
    BYTE *native=NULL;
    DWORD native_size=0;
    HANDLE data;
    if(server_data(c->object,native_format,&data)!=OLE_OK)status=OLE_ERROR_REQUEST_NATIVE;
    else{
        native=global_bytes(data,&native_size);free_data(native_format,data);
        if(!native)status=OLE_ERROR_REQUEST_NATIVE;
    }
    unpin_link(c);
    if(temporary)(void)disconnect_object(o);
    StreamObject *t=NULL;
    if(status==OLE_OK){
        ImageParts p;
        zero_bytes(&p,sizeof(p));
        p.type=OT_EMBEDDED;p.cls=field_text(o,o->cls);p.topic="";p.item="";p.native=native;p.native_size=native_size;
        current_picture(o,&p.picture);
        status=build_object(&p,FALSE,&t);
    }
    LocalFree(native);
    if(status!=OLE_OK)return status;
    t->client=client;t->method=OLE_COPYFROMLNK;t->render=o->render;t->render_format=o->render_format;
    *out=&t->iface;
    return OLE_OK;
}
/* OleObjectConvert（只有 "Static"，create_from_object 已檢查通訊協定）：見檔頭。 */
static OLESTATUS CALLBACK stored_convert(LPOLEOBJECT obj,LPCSTR protocol,LPOLECLIENT client,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out){
    (void)protocol;(void)doc;(void)name;
    if(!out)return OLE_ERROR_ADDRESS;
    *out=NULL;
    const StreamObject *o=(const StreamObject*)obj;
    if(!o->format || !o->presentation.size)return OLE_ERROR_BLANK;
    if(!standard_picture(o->format))return OLE_ERROR_FORMAT;
    ImageParts p;
    zero_bytes(&p,sizeof(p));
    p.type=OT_STATIC;
    current_picture(o,&p.picture);
    StreamObject *t;
    OLESTATUS status=build_object(&p,TRUE,&t);
    if(status!=OLE_OK)return status;
    t->client=client;t->method=OLE_OTHER;default_render(t);
    *out=&t->iface;
    return OLE_OK;
}

static OLEOBJECTVTBL stored_methods={
    .QueryProtocol=stored_protocol,.Release=object_release,.Delete=object_release,.SaveToStream=stored_save,
    .Clone=stored_clone,.CopyFromLink=stored_copy_from_link,.ObjectConvert=stored_convert,.Draw=stored_draw,.QueryType=stored_type,.QuerySize=stored_size,.QueryBounds=stored_bounds,.QueryName=stored_name,
    .Rename=stored_rename,.GetData=stored_data,.EnumFormats=stored_formats,.GetLinkUpdateOptions=stored_update_option,
    .SetLinkUpdateOptions=object_set_update,.Activate=object_activate,.Update=object_update,.Close=object_close,
    .Reconnect=object_reconnect,.QueryOpen=object_query_open,.SetHostNames=object_set_host_names,.SetBounds=object_set_bounds,
    .SetColorScheme=object_set_colors,.QueryReleaseStatus=stored_release_status,.QueryReleaseError=stored_release_error,
    .QueryReleaseMethod=stored_method
};
