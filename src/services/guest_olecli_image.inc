/* 依 MS-OLEDS 寫出物件位元組，再交給 read_object 解析成 StreamObject：寫出與讀取共用同一份欄位規則。
   剪貼簿與伺服器資料轉成串流內容的規則：
   - 原生資料：HGLOBAL 的全部位元組（GlobalSize）。
   - METAFILEPICT：8 位元組前綴（mm、xExt、yExt 各 16 位元，再一個 0）＋ GetMetaFileBitsEx 的內容；寬高取 xExt／yExt。
   - DIB：HGLOBAL 的全部位元組；寬高依 biXPelsPerMeter／biYPelsPerMeter 換成 HIMETRIC，沒有解析度時以 96 DPI 計算。
   - BITMAP：10 位元組 BITMAP16 標頭＋ GetBitmapBits 的 WORD 對齊列；寬高以 96 DPI 換成 HIMETRIC。寬高不能超過 32767。
   - 其他格式：CF_ENHMETAFILE 取 GetEnhMetaFileBits，其他 HGLOBAL 格式取全部位元組；以 GDI 物件表示的
     CF_PALETTE、CF_OWNERDISPLAY、CF_DSPBITMAP、CF_DSPMETAFILEPICT 與 CF_DSPENHMETAFILE 不能做為呈現資料：olerender_format 指定
     這些格式時建立與查詢都回 OLE_ERROR_FORMAT。轉換失敗時不留下部分結果（Picture 全為 0）。
   - 自 OleCreateFromClip／OleQuery*FromClip 依序找 CF_METAFILEPICT、CF_DIB、CF_BITMAP 做為 olerender_draw 的圖片；
     剪貼簿由呼叫端開啟（GetClipboardData 失敗為 OLE_ERROR_CLIPBOARD），需要的格式不在剪貼簿為 OLE_ERROR_FORMAT。 */
typedef struct { BYTE *bytes; DWORD size,capacity; BOOL failed; } ImageWriter;
typedef struct {
    OLECLIPFORMAT format;   /* 0：沒有呈現資料 */
    const BYTE *data;
    BYTE *owned;            /* data 由本結構擁有時與 data 相同 */
    DWORD size;
    LONG width,height;      /* HIMETRIC；只寫入 METAFILEPICT、DIB、BITMAP */
} Picture;
typedef struct {
    DWORD type;
    LPCSTR cls,topic,item,network;
    DWORD update;
    const BYTE *native;
    DWORD native_size;
    Picture picture;
} ImageParts;

static void zero_bytes(void *target,DWORD size){
    BYTE *p=target;
    for(DWORD i=0;i<size;++i)p[i]=0;
}
static void image_put(ImageWriter *w,const void *data,DWORD count){
    if(w->failed || !count)return;
    if(count>MAXDWORD-w->size){w->failed=TRUE;return;}
    DWORD need=w->size+count;
    if(need>w->capacity){
        DWORD capacity=w->capacity<=MAXDWORD/2?w->capacity*2:need;
        if(capacity<need)capacity=need;
        if(capacity<256)capacity=256;
        BYTE *bytes=LocalAlloc(LMEM_FIXED,capacity);
        if(!bytes){w->failed=TRUE;return;}
        copy_bytes(bytes,w->bytes,w->size);LocalFree(w->bytes);
        w->bytes=bytes;w->capacity=capacity;
    }
    copy_bytes(w->bytes+w->size,data,count);w->size+=count;
}
static void image_put32(ImageWriter *w,DWORD value){
    BYTE b[4]={(BYTE)value,(BYTE)(value>>8),(BYTE)(value>>16),(BYTE)(value>>24)};
    image_put(w,b,4);
}
static void image_field(ImageWriter *w,const void *data,DWORD size){image_put32(w,size);image_put(w,data,size);}
/* LengthPrefixedAnsiString：長度含結尾 NUL，空字串寫成長度 0。 */
static void image_string(ImageWriter *w,LPCSTR text){
    if(!text || !*text){image_put32(w,0);return;}
    image_field(w,text,(DWORD)lstrlenA(text)+1);
}
static BOOL standard_picture(OLECLIPFORMAT format){
    return format==CF_METAFILEPICT || format==CF_DIB || format==CF_BITMAP;
}
static BOOL gdi_only_format(OLECLIPFORMAT format){
    return format==CF_PALETTE || format==CF_OWNERDISPLAY || format==CF_DSPBITMAP || format==CF_DSPMETAFILEPICT || format==CF_DSPENHMETAFILE;
}
static void image_presentation(ImageWriter *w,LPCSTR cls,const Picture *p){
    LPCSTR name=p->format==CF_METAFILEPICT?"METAFILEPICT":p->format==CF_DIB?"DIB":p->format==CF_BITMAP?"BITMAP":NULL;
    if(name){
        image_string(w,name);image_put32(w,(DWORD)p->width);image_put32(w,(DWORD)p->height);
    }else{
        /* 一般呈現：類別名稱、標準格式編號，登錄格式則寫 0 再寫「長度＋名稱」欄位（與 read_presentation 相同）。 */
        if(!cls || !*cls){w->failed=TRUE;return;}
        image_string(w,cls);
        if(p->format<0xC000)image_put32(w,p->format);
        else{
            char text[256];
            int length=GetClipboardFormatNameA(p->format,text,(int)sizeof(text));
            if(length<=0 || length>=(int)sizeof(text)){w->failed=TRUE;return;}
            image_put32(w,0);image_put32(w,(DWORD)length+5);image_put32(w,(DWORD)length+1);image_put(w,text,(DWORD)length+1);
        }
    }
    image_field(w,p->data,p->size);
}
static BOOL write_image(const ImageParts *p,ImageWriter *w){
    image_put32(w,0x0501);
    image_put32(w,p->type);
    if(p->type==OT_STATIC)image_presentation(w,p->cls,&p->picture);
    else{
        image_string(w,p->cls);image_string(w,p->topic);image_string(w,p->item);
        if(p->type==OT_EMBEDDED)image_field(w,p->native,p->native_size);
        else{image_string(w,p->network);image_put32(w,0);image_put32(w,p->update);}
        image_put32(w,0x0501);
        image_put32(w,p->picture.format?5:0);
        if(p->picture.format)image_presentation(w,p->cls,&p->picture);
    }
    return !w->failed;
}

typedef struct { OLESTREAM stream; const BYTE *bytes; DWORD size,at; } MemoryStream;
static DWORD CALLBACK memory_get(LPOLESTREAM stream,void *out,DWORD count){
    MemoryStream *m=(MemoryStream*)stream;
    DWORD left=m->size-m->at;
    if(count>left)count=left;
    copy_bytes(out,m->bytes+m->at,count);m->at+=count;
    return count;
}
static OLESTREAMVTBL memory_methods={memory_get,NULL};
/* 解析整段位元組；多出的位元組表示寫出與讀取的欄位規則不一致，視為格式錯誤。 */
static OLESTATUS parse_image(const BYTE *bytes,DWORD size,BOOL want_static,StreamObject *o){
    MemoryStream m;
    m.stream.lpstbl=&memory_methods;m.bytes=bytes;m.size=size;m.at=0;
    StreamReader reader={&m.stream,o,OLE_ERROR_FORMAT};
    OLESTATUS status=read_object(&reader,want_static);
    return status==OLE_OK && m.at!=size?OLE_ERROR_FORMAT:status;
}
/* 寫出並解析成新的本程式庫物件（尚未登錄、沒有用戶端）。 */
static OLESTATUS build_object(const ImageParts *p,BOOL want_static,StreamObject **out){
    *out=NULL;
    ImageWriter w;
    zero_bytes(&w,sizeof(w));
    OLESTATUS status=OLE_ERROR_MEMORY;
    StreamObject *t=NULL;
    if(write_image(p,&w) && (t=LocalAlloc(LPTR,sizeof(*t)))){t->iface.lpvtbl=&stored_methods;status=parse_image(w.bytes,w.size,want_static,t);}
    LocalFree(w.bytes);
    if(status==OLE_OK)*out=t;
    else if(t)destroy_stream_object(&t->iface);
    return status;
}
static LPCSTR field_text(const StreamObject *o,StreamField f){return f.size?(LPCSTR)(o->bytes+f.offset):"";}
/* 目前快取的呈現資料（借用 o->bytes，不擁有）。 */
static void current_picture(const StreamObject *o,Picture *p){
    zero_bytes(p,sizeof(*p));
    if(!o->format)return;
    p->format=o->format;p->data=o->bytes+o->presentation.offset;p->size=o->presentation.size;
    if(o->format==CF_METAFILEPICT && o->has_extent){p->data-=8;p->size+=8;}
    if(o->has_extent){p->width=(LONG)read_le32(o->bytes+o->extent);p->height=(LONG)read_le32(o->bytes+o->extent+4);}
}
static void free_picture(Picture *p){LocalFree(p->owned);zero_bytes(p,sizeof(*p));}
/* 以新解析的內容取代物件的串流欄位，保留執行期狀態。 */
static void adopt_image(StreamObject *o,StreamObject *t){
    LocalFree(o->bytes);
    o->bytes=t->bytes;o->size=t->size;o->capacity=t->capacity;o->type=t->type;o->extent=t->extent;o->update=t->update;
    o->native=t->native;o->presentation=t->presentation;o->cls=t->cls;o->topic=t->topic;o->item=t->item;o->network=t->network;
    o->format=t->format;o->native_format=t->native_format;o->has_extent=t->has_extent;
    t->bytes=NULL;
}
/* 改寫物件：topic 為 NULL 保留原主題；replace_native 為 FALSE 保留原生資料；picture 為 NULL 保留呈現資料。 */
static OLESTATUS rewrite_object(StreamObject *o,LPCSTR topic,const BYTE *native,DWORD native_size,BOOL replace_native,const Picture *picture){
    ImageParts p;
    zero_bytes(&p,sizeof(p));
    p.type=o->type;p.cls=field_text(o,o->cls);p.topic=topic?topic:field_text(o,o->topic);p.item=field_text(o,o->item);
    p.network=field_text(o,o->network);p.update=o->type==OT_LINK?read_le32(o->bytes+o->update):0;
    p.native=replace_native?native:o->bytes+o->native.offset;p.native_size=replace_native?native_size:o->native.size;
    if(picture)p.picture=*picture;
    else current_picture(o,&p.picture);
    ImageWriter w;
    zero_bytes(&w,sizeof(w));
    OLESTATUS status=OLE_ERROR_MEMORY;
    StreamObject *t=NULL;
    if(write_image(&p,&w) && (t=LocalAlloc(LPTR,sizeof(*t))))status=parse_image(w.bytes,w.size,o->type==OT_STATIC,t);
    LocalFree(w.bytes);
    if(t){
        if(status==OLE_OK)adopt_image(o,t);
        LocalFree(t->bytes);LocalFree(t);
    }
    return status;
}

/* 剪貼簿或伺服器資料轉成串流內容；不釋放 data。 */
static BYTE *global_bytes(HGLOBAL data,DWORD *size){
    SIZE_T length=GlobalSize(data);
    if(!length || length>0x7fffffff)return NULL;
    const BYTE *source=GlobalLock(data);
    if(!source)return NULL;
    BYTE *copy=LocalAlloc(LMEM_FIXED,length);
    if(copy){copy_bytes(copy,source,(DWORD)length);*size=(DWORD)length;}
    GlobalUnlock(data);
    return copy;
}
static LONG pixels_to_himetric(LONG pixels,LONG per_meter){
    LONGLONG value=per_meter>0?(LONGLONG)pixels*100000/per_meter:(LONGLONG)pixels*2540/96;
    return value>0x7fffffff?0x7fffffff:(LONG)value;
}
static OLESTATUS picture_from_handle(OLECLIPFORMAT format,HANDLE data,Picture *out){
    zero_bytes(out,sizeof(*out));
    if(!data)return OLE_ERROR_BLANK;
    if(format==CF_METAFILEPICT){
        const METAFILEPICT *pic=GlobalLock(data);
        if(!pic)return OLE_ERROR_FORMAT;
        HMETAFILE meta=pic->hMF;
        LONG mm=pic->mm,x=pic->xExt,y=pic->yExt;
        GlobalUnlock(data);
        UINT length=meta?GetMetaFileBitsEx(meta,0,NULL):0;
        if(!length || length>0x7fffff00)return OLE_ERROR_METAFILE;
        if(!(out->owned=LocalAlloc(LMEM_FIXED,length+8)))return OLE_ERROR_MEMORY;
        BYTE *b=out->owned;
        b[0]=(BYTE)mm;b[1]=(BYTE)(mm>>8);b[2]=(BYTE)x;b[3]=(BYTE)(x>>8);b[4]=(BYTE)y;b[5]=(BYTE)(y>>8);b[6]=b[7]=0;
        if(GetMetaFileBitsEx(meta,length,b+8)!=length){free_picture(out);return OLE_ERROR_METAFILE;}
        out->size=length+8;out->width=x;out->height=y;
    }else if(format==CF_DIB){
        if(!(out->owned=global_bytes(data,&out->size)))return OLE_ERROR_MEMORY;
        if(out->size<sizeof(BITMAPINFOHEADER) || read_le32(out->owned)<sizeof(BITMAPINFOHEADER)){free_picture(out);return OLE_ERROR_FORMAT;}
        const BYTE *h=out->owned;
        LONG width=(LONG)read_le32(h+4),height=(LONG)read_le32(h+8);
        if(height<0 && height!=(LONG)MINLONG)height=-height;
        out->width=pixels_to_himetric(width,(LONG)read_le32(h+24));
        out->height=pixels_to_himetric(height,(LONG)read_le32(h+28));
    }else if(format==CF_BITMAP){
        BITMAP bm;
        if(GetObjectA(data,(int)sizeof(bm),&bm)!=(int)sizeof(bm) || bm.bmPlanes!=1 || !bm.bmBitsPixel || bm.bmBitsPixel>32 ||
           bm.bmWidth<=0 || bm.bmHeight<=0 || bm.bmWidth>0x7fff || bm.bmHeight>0x7fff)return OLE_ERROR_FORMAT;
        DWORD row=(((DWORD)bm.bmWidth*bm.bmBitsPixel+15)/16)*2;
        if(row>0x7fff || row>(0x7fffff00/(DWORD)bm.bmHeight))return OLE_ERROR_FORMAT;
        DWORD bits=row*(DWORD)bm.bmHeight;
        if(!(out->owned=LocalAlloc(LMEM_FIXED,bits+10)))return OLE_ERROR_MEMORY;
        BYTE *b=out->owned;
        b[0]=b[1]=0;b[2]=(BYTE)bm.bmWidth;b[3]=(BYTE)(bm.bmWidth>>8);b[4]=(BYTE)bm.bmHeight;b[5]=(BYTE)(bm.bmHeight>>8);
        b[6]=(BYTE)row;b[7]=(BYTE)(row>>8);b[8]=1;b[9]=(BYTE)bm.bmBitsPixel;
        if(GetBitmapBits(data,(LONG)bits,b+10)!=(LONG)bits){free_picture(out);return OLE_ERROR_FORMAT;}
        out->size=bits+10;out->width=pixels_to_himetric(bm.bmWidth,0);out->height=pixels_to_himetric(bm.bmHeight,0);
    }else if(format==CF_ENHMETAFILE){
        UINT length=GetEnhMetaFileBits(data,0,NULL);
        if(!length || length>0x7fffffff)return OLE_ERROR_METAFILE;
        if(!(out->owned=LocalAlloc(LMEM_FIXED,length)))return OLE_ERROR_MEMORY;
        if(GetEnhMetaFileBits(data,length,out->owned)!=length){free_picture(out);return OLE_ERROR_METAFILE;}
        out->size=length;
    }else{
        if(gdi_only_format(format))return OLE_ERROR_FORMAT;
        if(!(out->owned=global_bytes(data,&out->size)))return OLE_ERROR_MEMORY;
    }
    out->format=format;out->data=out->owned;
    return OLE_OK;
}
/* 伺服器 GetData 交出的資料由程式庫釋放。 */
static void free_data(OLECLIPFORMAT format,HANDLE data){
    if(!data)return;
    if(format==CF_METAFILEPICT || format==CF_DSPMETAFILEPICT){
        METAFILEPICT *pic=GlobalLock(data);
        if(pic){if(pic->hMF)DeleteMetaFile(pic->hMF);GlobalUnlock(data);}
        GlobalFree(data);
    }else if(format==CF_BITMAP || format==CF_DSPBITMAP || format==CF_PALETTE)DeleteObject(data);
    else if(format==CF_ENHMETAFILE || format==CF_DSPENHMETAFILE)DeleteEnhMetaFile(data);
    else GlobalFree(data);
}

/* 以寫好的物件位元組建立並登錄物件。成功時 *entry 持有呼叫期間的參照，呼叫端以 end_creation 結束。 */
static OLESTATUS begin_creation(LHCLIENTDOC doc,LPCSTR name,LPOLECLIENT client,OLE_RELEASE_METHOD method,const ImageWriter *image,
                                BOOL want_static,OLEOPT_RENDER render,OLECLIPFORMAT format,ObjectEntry **entry,StreamObject **out){
    *entry=NULL;*out=NULL;
    ObjectEntry *reserved;
    OLESTATUS status=reserve_object(doc,name,client,method,&reserved);
    if(status!=OLE_OK)return status;
    StreamObject *o=LocalAlloc(LPTR,sizeof(*o));
    if(!o)status=OLE_ERROR_MEMORY;
    else{
        o->iface.lpvtbl=&stored_methods;
        status=parse_image(image->bytes,image->size,want_static,o);
    }
    AcquireSRWLockExclusive(&document_lock);
    if(status==OLE_OK){
        o->client=&reserved->notify;o->method=method;o->render=render;o->render_format=format;
        reserved->object=&o->iface;reserved->destroy_owned=destroy_stream_object;
        *entry=reserved;*out=o;
    }else{
        if(o)destroy_stream_object(&o->iface);
        finish_operation(reserved,Creating,0,status);drop_entry(reserved);
    }
    ReleaseSRWLockExclusive(&document_lock);
    return status;
}
/* 同步失敗時物件隨文件登錄一起回收；呼叫端須先中斷伺服器連線。OLE_WAIT_FOR_RELEASE 已交出物件，之後的失敗只記錄結果，
   物件留到用戶端 OleDelete／OleRelease。 */
static OLESTATUS end_creation(ObjectEntry *entry,StreamObject *o,OLESTATUS status,LPOLEOBJECT *out){
    if(status==OLE_OK || status==OLE_WAIT_FOR_RELEASE)*out=&o->iface;
    AcquireSRWLockExclusive(&document_lock);
    if(status==OLE_WAIT_FOR_RELEASE)entry->handed_out=TRUE;
    finish_operation(entry,Creating,0,status);drop_entry(entry);
    ReleaseSRWLockExclusive(&document_lock);
    return status;
}
static OLESTATUS check_render(OLEOPT_RENDER render,OLECLIPFORMAT format,BOOL is_static){
    if(render!=olerender_none && render!=olerender_draw && render!=olerender_format)return OLE_ERROR_OPTION;
    if(is_static && render==olerender_none)return OLE_ERROR_OPTION;
    if(render==olerender_format && (!format || gdi_only_format(format) || (is_static && !standard_picture(format))))return OLE_ERROR_FORMAT;
    return OLE_OK;
}

static OLECLIPFORMAT clipboard_picture(void){
    if(IsClipboardFormatAvailable(CF_METAFILEPICT))return CF_METAFILEPICT;
    if(IsClipboardFormatAvailable(CF_DIB))return CF_DIB;
    return IsClipboardFormatAvailable(CF_BITMAP)?CF_BITMAP:0;
}
static OLECLIPFORMAT registered_format(LPCSTR name){return (OLECLIPFORMAT)RegisterClipboardFormatA(name);}
static OLESTATUS query_clipboard(LPCSTR protocol,OLEOPT_RENDER render,OLECLIPFORMAT format,BOOL link){
    if(!protocol)return OLE_ERROR_PROTOCOL;
    BOOL is_static=!lstrcmpiA(protocol,"Static");
    if((!is_static && lstrcmpiA(protocol,"StdFileEditing")) || (is_static && link))return OLE_ERROR_PROTOCOL;
    OLESTATUS status=check_render(render,format,is_static);
    if(status!=OLE_OK)return status;
    if(is_static)return (render==olerender_format?IsClipboardFormatAvailable(format):clipboard_picture()!=0)?OLE_OK:OLE_ERROR_FORMAT;
    OLECLIPFORMAT names=registered_format(link?"ObjectLink":"OwnerLink"),native=registered_format("Native");
    if(!names || !native)return OLE_ERROR_MEMORY;
    if(!IsClipboardFormatAvailable(names) || (!link && !IsClipboardFormatAvailable(native)))return OLE_ERROR_FORMAT;
    return render!=olerender_format || IsClipboardFormatAvailable(format)?OLE_OK:OLE_ERROR_FORMAT;
}
/* OwnerLink／ObjectLink：「類別\0文件\0項目\0\0」。三個指標指向 *block。 */
static OLESTATUS clipboard_names(OLECLIPFORMAT format,char **block,LPCSTR *cls,LPCSTR *topic,LPCSTR *item){
    HANDLE data=GetClipboardData(format);
    if(!data)return OLE_ERROR_CLIPBOARD;
    SIZE_T size=GlobalSize(data);
    if(!size || size>0x10000)return OLE_ERROR_FORMAT;
    const char *text=GlobalLock(data);
    if(!text)return OLE_ERROR_CLIPBOARD;
    char *copy=LocalAlloc(LPTR,size+3);
    if(copy)copy_bytes((BYTE*)copy,(const BYTE*)text,(DWORD)size);
    GlobalUnlock(data);
    if(!copy)return OLE_ERROR_MEMORY;
    const char *p=copy,*end=copy+size;
    LPCSTR parts[3];
    for(int i=0;i<3;++i){
        parts[i]=p;p+=lstrlenA(p)+1;
        if(p>end){LocalFree(copy);return OLE_ERROR_FORMAT;}
    }
    if(!*parts[0]){LocalFree(copy);return OLE_ERROR_FORMAT;}
    *block=copy;*cls=parts[0];*topic=parts[1];*item=parts[2];
    return OLE_OK;
}
static OLESTATUS clipboard_picture_data(OLECLIPFORMAT format,Picture *out){
    HANDLE data=GetClipboardData(format);
    return data?picture_from_handle(format,data,out):OLE_ERROR_CLIPBOARD;
}
static OLESTATUS create_from_clipboard(LPCSTR protocol,LPOLECLIENT client,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out,
                                       OLEOPT_RENDER render,OLECLIPFORMAT format,BOOL link){
    if(!out)return OLE_ERROR_ADDRESS;
    *out=NULL;
    OLESTATUS status=query_clipboard(protocol,render,format,link);
    if(status!=OLE_OK)return status;
    if(!valid_item_name(name))return OLE_ERROR_NAME;
    BOOL is_static=!lstrcmpiA(protocol,"Static");
    ImageParts parts;
    zero_bytes(&parts,sizeof(parts));
    char *names=NULL;
    BYTE *native=NULL;
    OLECLIPFORMAT picture=render==olerender_format?format:render==olerender_draw?clipboard_picture():0;
    if(is_static){
        parts.type=OT_STATIC;
        status=clipboard_picture_data(picture,&parts.picture);
    }else{
        parts.type=link?OT_LINK:OT_EMBEDDED;parts.update=oleupdate_always;
        status=clipboard_names(registered_format(link?"ObjectLink":"OwnerLink"),&names,&parts.cls,&parts.topic,&parts.item);
        if(status==OLE_OK && !link){
            HANDLE data=GetClipboardData(registered_format("Native"));
            if(!data)status=OLE_ERROR_CLIPBOARD;
            else if(!(native=global_bytes(data,&parts.native_size)))status=OLE_ERROR_MEMORY;
            parts.native=native;
        }
        if(status==OLE_OK && picture)status=clipboard_picture_data(picture,&parts.picture);
    }
    ImageWriter w;
    zero_bytes(&w,sizeof(w));
    if(status==OLE_OK && !write_image(&parts,&w))status=OLE_ERROR_MEMORY;
    ObjectEntry *entry=NULL;
    StreamObject *o=NULL;
    if(status==OLE_OK)
        status=begin_creation(doc,name,client,link?OLE_LNKPASTE:OLE_EMBPASTE,&w,is_static,render,picture,&entry,&o);
    if(status==OLE_OK)status=end_creation(entry,o,OLE_OK,out);
    LocalFree(w.bytes);LocalFree(names);LocalFree(native);free_picture(&parts.picture);
    return status;
}
OLESTATUS WINAPI OleQueryCreateFromClip(LPCSTR protocol,OLEOPT_RENDER render,OLECLIPFORMAT format){
    return query_clipboard(protocol,render,format,FALSE);
}
OLESTATUS WINAPI OleQueryLinkFromClip(LPCSTR protocol,OLEOPT_RENDER render,OLECLIPFORMAT format){
    return query_clipboard(protocol,render,format,TRUE);
}
OLESTATUS WINAPI OleCreateFromClip(LPCSTR protocol,LPOLECLIENT client,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out,
                                   OLEOPT_RENDER render,OLECLIPFORMAT format){
    return create_from_clipboard(protocol,client,doc,name,out,render,format,FALSE);
}
OLESTATUS WINAPI OleCreateLinkFromClip(LPCSTR protocol,LPOLECLIENT client,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out,
                                       OLEOPT_RENDER render,OLECLIPFORMAT format){
    return create_from_clipboard(protocol,client,doc,name,out,render,format,TRUE);
}

/* 用戶端文件的儲存／還原只更新程式庫的狀態：本程式庫不追蹤連結的版本，只核對文件代碼。 */
static OLESTATUS check_client_doc(LHCLIENTDOC handle){
    AcquireSRWLockExclusive(&document_lock);
    BOOL found=find_document(handle)!=NULL;
    ReleaseSRWLockExclusive(&document_lock);
    return found?OLE_OK:OLE_ERROR_HANDLE;
}
OLESTATUS WINAPI OleSavedClientDoc(LHCLIENTDOC handle){return check_client_doc(handle);}
OLESTATUS WINAPI OleRevertClientDoc(LHCLIENTDOC handle){return check_client_doc(handle);}
/* 版本：低字組的低位元組為主版本、高位元組為次版本（OLE 1.0）。 */
DWORD WINAPI OleQueryClientVersion(void){return MAKELONG(MAKEWORD(1,0),0);}
DWORD WINAPI OleQueryServerVersion(void){return MAKELONG(MAKEWORD(1,0),0);}
