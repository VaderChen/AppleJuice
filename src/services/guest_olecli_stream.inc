/* OLE 1 容器自己提供 Get／Put，串流沒有 Seek 或 EOF 方法。依 MS-OLEDS 的欄位長度
   恰好取走一個物件，保留原始位元組供嵌入資料、自訂格式與再次儲存使用。 */
typedef struct {DWORD offset,size;} StreamField;
typedef struct {
    OLEOBJECT iface;
    BYTE *bytes;
    DWORD size,capacity,type,extent,update;
    StreamField native,presentation;
    OLECLIPFORMAT format,native_format;
    BOOL has_extent;
} StreamObject;

typedef struct {
    LPOLESTREAM source;
    StreamObject *object;
    OLESTATUS error;
} StreamReader;

static DWORD read_le32(const BYTE *p){
    return (DWORD)p[0]|((DWORD)p[1]<<8)|((DWORD)p[2]<<16)|((DWORD)p[3]<<24);
}
static void copy_bytes(BYTE *out,const BYTE *in,DWORD size){
    for(DWORD i=0;i<size;++i)out[i]=in[i];
}
static BOOL take_bytes(StreamReader *reader,DWORD count){
    StreamObject *o=reader->object;
    if(count>MAXDWORD-o->size){reader->error=OLE_ERROR_STREAM;return FALSE;}
    while(count){
        DWORD chunk=count>16384?16384:count;
        DWORD needed=o->size+chunk;
        if(needed>o->capacity){
            DWORD capacity=o->capacity<=MAXDWORD/2?o->capacity*2:needed;
            if(capacity<needed)capacity=needed;
            if(capacity<128)capacity=128;
            BYTE *bytes=LocalAlloc(LMEM_FIXED,capacity);
            if(!bytes){reader->error=OLE_ERROR_MEMORY;return FALSE;}
            copy_bytes(bytes,o->bytes,o->size);LocalFree(o->bytes);
            o->bytes=bytes;o->capacity=capacity;
        }
        DWORD got=reader->source->lpstbl->Get(reader->source,o->bytes+o->size,chunk);
        if(!got || got>chunk){reader->error=OLE_ERROR_STREAM;return FALSE;}
        o->size+=got;count-=got;
    }
    return TRUE;
}
static BOOL read_number(StreamReader *r,DWORD *out){
    if(!take_bytes(r,4))return FALSE;
    *out=read_le32(r->object->bytes+r->object->size-4);return TRUE;
}
static BOOL read_field(StreamReader *r,StreamField *field,BOOL string){
    if(!read_number(r,&field->size))return FALSE;
    field->offset=r->object->size;
    if(!take_bytes(r,field->size))return FALSE;
    if(string && field->size && r->object->bytes[r->object->size-1]){
        r->error=OLE_ERROR_FORMAT;return FALSE;
    }
    return TRUE;
}
static BOOL read_presentation(StreamReader *r,DWORD type){
    StreamObject *o=r->object;
    if(!type)return TRUE;
    if(type!=5 && type!=OT_STATIC)return FALSE;
    StreamField cls;
    if(!read_field(r,&cls,TRUE) || !cls.size)return FALSE;
    LPCSTR name=(LPCSTR)(o->bytes+cls.offset);
    if(!lstrcmpiA(name,"DIB"))o->format=CF_DIB;
    else if(!lstrcmpiA(name,"BITMAP"))o->format=CF_BITMAP;
    else if(!lstrcmpiA(name,"METAFILEPICT"))o->format=CF_METAFILEPICT;
    if(o->format){
        o->extent=o->size;o->has_extent=TRUE;
        if(!take_bytes(r,8))return FALSE;
    }else{
        DWORD clip;
        if(!read_number(r,&clip) || clip>0xffff)return FALSE;
        if(!clip){
            StreamField encoded;
            if(!read_field(r,&encoded,FALSE) || encoded.size<5)return FALSE;
            const BYTE *data=o->bytes+encoded.offset;
            DWORD length=read_le32(data);
            if(length==encoded.size-4 && !data[encoded.size-1])
                clip=RegisterClipboardFormatA((LPCSTR)data+4);
            else if(length && length==(encoded.size-4)/2 && !(encoded.size&1) &&
                    !data[encoded.size-1] && !data[encoded.size-2])
                clip=RegisterClipboardFormatW((LPCWSTR)(data+4));
            if(!clip)return FALSE;
        }
        o->format=(OLECLIPFORMAT)clip;
    }
    if(!read_field(r,&o->presentation,FALSE))return FALSE;
    if(o->has_extent && o->format==CF_METAFILEPICT){
        if(o->presentation.size<8)return FALSE;
        o->presentation.offset+=8;o->presentation.size-=8;
    }
    return TRUE;
}
static OLESTATUS read_object(StreamReader *r,BOOL want_static){
    StreamObject *o=r->object;
    DWORD version,type;
    if(!read_number(r,&version) || !read_number(r,&type))return r->error;
    o->type=type;
    if(type==OT_STATIC || type==5){
        if(!want_static)return OLE_ERROR_PROTOCOL;
        o->type=OT_STATIC;
        return read_presentation(r,type)?OLE_OK:r->error;
    }
    if(type!=OT_EMBEDDED && type!=OT_LINK)return OLE_ERROR_FORMAT;
    if(want_static)return OLE_ERROR_PROTOCOL;
    StreamField cls,topic,item;
    if(!read_field(r,&cls,TRUE) || !cls.size || !read_field(r,&topic,TRUE) || !read_field(r,&item,TRUE))return r->error;
    if(type==OT_EMBEDDED){
        if(!read_field(r,&o->native,FALSE))return r->error;
        o->native_format=(OLECLIPFORMAT)RegisterClipboardFormatA("Native");
        if(!o->native_format)return OLE_ERROR_MEMORY;
    }else{
        StreamField network;
        DWORD reserved;
        if(!read_field(r,&network,TRUE) || !read_number(r,&reserved) || reserved)return r->error;
        o->update=o->size;
        if(!take_bytes(r,4))return r->error;
    }
    if(!read_number(r,&version) || !read_number(r,&type) || (type!=0 && type!=5))return r->error;
    return read_presentation(r,type)?OLE_OK:r->error;
}

static void destroy_stream_object(LPOLEOBJECT object){
    StreamObject *o=(StreamObject*)object;
    LocalFree(o->bytes);LocalFree(o);
}
static OLESTATUS CALLBACK stored_delete(LPOLEOBJECT obj){
    AcquireSRWLockExclusive(&document_lock);
    ObjectEntry *entry=find_object(obj);
    if(entry)unlink_entry(entry);
    ReleaseSRWLockExclusive(&document_lock);
    return OLE_OK;
}
static void *CALLBACK stored_protocol(LPOLEOBJECT obj,LPCSTR protocol){
    if(!protocol)return NULL;
    return !lstrcmpiA(protocol,((StreamObject*)obj)->type==OT_STATIC?"Static":"StdFileEditing")?obj:NULL;
}
static OLESTATUS CALLBACK stored_type(LPOLEOBJECT obj,LONG *out){
    if(!out)return OLE_ERROR_ADDRESS;
    *out=(LONG)((StreamObject*)obj)->type;return OLE_OK;
}
static OLESTATUS CALLBACK stored_size(LPOLEOBJECT obj,DWORD *out){
    if(!out)return OLE_ERROR_ADDRESS;
    *out=((StreamObject*)obj)->size;return OLE_OK;
}
static OLESTATUS CALLBACK stored_bounds(LPOLEOBJECT obj,RECT *out){
    StreamObject *o=(StreamObject*)obj;
    if(!out)return OLE_ERROR_ADDRESS;
    if(!o->has_extent)return OLE_ERROR_BLANK;
    out->left=out->top=0;out->right=(LONG)read_le32(o->bytes+o->extent);
    out->bottom=(LONG)read_le32(o->bytes+o->extent+4);return OLE_OK;
}
static OLESTATUS CALLBACK stored_name(LPOLEOBJECT obj,LPSTR out,UINT *size){
    if(!size)return OLE_ERROR_ADDRESS;
    AcquireSRWLockExclusive(&document_lock);
    ObjectEntry *entry=find_object(obj);
    OLESTATUS status=OLE_ERROR_OBJECT;
    if(entry){
        UINT need=(UINT)lstrlenA(entry->name)+1;
        status=OLE_ERROR_SIZE;
        if(out && *size>=need){copy_bytes((BYTE*)out,(const BYTE*)entry->name,need);status=OLE_OK;}
        *size=need;
    }
    ReleaseSRWLockExclusive(&document_lock);return status;
}
static OLESTATUS CALLBACK stored_rename(LPOLEOBJECT obj,LPCSTR name){
    /* OleRename 已經檢查名稱衝突，並在方法成功後發布保留的名稱。 */
    (void)obj;return valid_item_name(name)?OLE_OK:OLE_ERROR_NAME;
}
static OLESTATUS CALLBACK stored_save(LPOLEOBJECT obj,LPOLESTREAM dest){
    if(!dest || !dest->lpstbl || !dest->lpstbl->Put)return OLE_ERROR_ADDRESS;
    AcquireSRWLockExclusive(&document_lock);
    ObjectEntry *entry=find_object(obj);
    if(entry)++entry->refs;
    ReleaseSRWLockExclusive(&document_lock);
    if(!entry)return OLE_ERROR_OBJECT;
    StreamObject *o=(StreamObject*)obj;
    DWORD at=0;
    while(at<o->size){
        DWORD written=dest->lpstbl->Put(dest,o->bytes+at,o->size-at);
        if(!written || written>o->size-at)break;
        at+=written;
    }
    OLESTATUS status=at==o->size?OLE_OK:OLE_ERROR_STREAM;
    AcquireSRWLockExclusive(&document_lock);drop_entry(entry);ReleaseSRWLockExclusive(&document_lock);
    return status;
}
static OLECLIPFORMAT CALLBACK stored_formats(LPOLEOBJECT obj,OLECLIPFORMAT prev){
    StreamObject *o=(StreamObject*)obj;
    if(!prev)return o->native_format?o->native_format:o->format;
    return prev==o->native_format && o->format!=prev?o->format:0;
}
static OLESTATUS CALLBACK stored_data(LPOLEOBJECT obj,OLECLIPFORMAT fmt,HANDLE *out){
    StreamObject *o=(StreamObject*)obj;
    if(!out)return OLE_ERROR_ADDRESS;
    *out=NULL;
    if(!fmt || (fmt!=o->native_format && fmt!=o->format))return OLE_ERROR_FORMAT;
    StreamField field=fmt==o->native_format?o->native:o->presentation;
    if(!field.size)return OLE_ERROR_BLANK;
    const BYTE *bytes=o->bytes+field.offset;
    if(fmt==CF_BITMAP){
        if(field.size<10 || bytes[8]!=1 || !bytes[9])return OLE_ERROR_FORMAT;
        LONG w=(SHORT)(bytes[2]|bytes[3]<<8),h=(SHORT)(bytes[4]|bytes[5]<<8);
        DWORD row=(DWORD)w*bytes[9];row=((row+15)/16)*2;
        if(w<=0 || h<=0 || !row || row>(field.size-10)/(DWORD)h)return OLE_ERROR_FORMAT;
        *out=CreateBitmap(w,h,1,bytes[9],bytes+10);
    }else if(fmt==CF_ENHMETAFILE){
        *out=SetEnhMetaFileBits(field.size,bytes);
    }else{
        HGLOBAL data=GlobalAlloc(GMEM_MOVEABLE,fmt==CF_METAFILEPICT?sizeof(METAFILEPICT):field.size);
        if(!data)return OLE_ERROR_MEMORY;
        BYTE *buffer=GlobalLock(data);
        if(!buffer){GlobalFree(data);return OLE_ERROR_MEMORY;}
        if(fmt==CF_METAFILEPICT){
            METAFILEPICT *pic=(METAFILEPICT*)buffer;
            pic->mm=MM_ANISOTROPIC;
            pic->xExt=o->has_extent?(LONG)read_le32(o->bytes+o->extent):0;
            pic->yExt=o->has_extent?(LONG)read_le32(o->bytes+o->extent+4):0;
            pic->hMF=SetMetaFileBitsEx(field.size,bytes);
            if(!pic->hMF){GlobalUnlock(data);GlobalFree(data);return OLE_ERROR_FORMAT;}
        }else copy_bytes(buffer,bytes,field.size);
        GlobalUnlock(data);*out=data;
    }
    return *out?OLE_WARN_DELETE_DATA:OLE_ERROR_FORMAT;
}
static OLESTATUS CALLBACK stored_update_option(LPOLEOBJECT obj,OLEOPT_UPDATE *out){
    StreamObject *o=(StreamObject*)obj;
    if(!out)return OLE_ERROR_ADDRESS;
    if(o->type!=OT_LINK)return OLE_ERROR_NOT_LINK;
    *out=(OLEOPT_UPDATE)read_le32(o->bytes+o->update);return OLE_OK;
}
static OLESTATUS CALLBACK stored_clone(LPOLEOBJECT obj,LPOLECLIENT client,LHCLIENTDOC doc,LPCSTR name,LPOLEOBJECT *out){
    (void)client;(void)doc;(void)name;
    if(!out)return OLE_ERROR_ADDRESS;
    *out=NULL;
    const StreamObject *source=(StreamObject*)obj;
    StreamObject *copy=LocalAlloc(LMEM_FIXED,sizeof(*copy));
    if(!copy)return OLE_ERROR_MEMORY;
    *copy=*source;
    copy->bytes=LocalAlloc(LMEM_FIXED,source->size);
    if(!copy->bytes){LocalFree(copy);return OLE_ERROR_MEMORY;}
    copy_bytes(copy->bytes,source->bytes,source->size);copy->capacity=source->size;
    *out=&copy->iface;return OLE_OK;
}
static OLESTATUS CALLBACK stored_draw(LPOLEOBJECT obj,HDC dc,const RECT *bounds,const RECT *window,HDC target){
    (void)window;(void)target;
    const StreamObject *o=(StreamObject*)obj;
    if(!dc || !bounds)return OLE_ERROR_ADDRESS;
    if(!o->presentation.size)return OLE_ERROR_BLANK;
    if(o->format!=CF_DIB)return OLE_ERROR_FORMAT;
    const BYTE *dib=o->bytes+o->presentation.offset;
    DWORD length=o->presentation.size;
    if(length<sizeof(BITMAPINFOHEADER))return OLE_ERROR_FORMAT;
    DWORD header=read_le32(dib),compression=read_le32(dib+16),palette=read_le32(dib+32);
    LONG width=(LONG)read_le32(dib+4),height=(LONG)read_le32(dib+8);
    WORD bits=(WORD)(dib[14]|dib[15]<<8);
    if(header<sizeof(BITMAPINFOHEADER) || header>length || width<=0 || !height || height==(LONG)MINLONG ||
       dib[12]!=1 || dib[13] || (bits!=1 && bits!=4 && bits!=8 && bits!=16 && bits!=24 && bits!=32))
        return OLE_ERROR_FORMAT;
    if(compression==BI_BITFIELDS && (bits==16 || bits==32)){
        if(header==sizeof(BITMAPINFOHEADER))header+=12;
        else if(header<52)return OLE_ERROR_FORMAT;
    }else if(compression!=BI_RGB)return OLE_ERROR_FORMAT;
    if(!palette && bits<=8)palette=1U<<bits;
    if(header>length || palette>(length-header)/4)return OLE_ERROR_FORMAT;
    const DWORD offset=header+4*palette;
    DWORD lines=(DWORD)(height<0?-height:height);
    ULONGLONG stride=(((ULONGLONG)(DWORD)width*bits+31)>>5)*4;
    if(stride>(length-offset)/lines)return OLE_ERROR_FORMAT;
    int rows=StretchDIBits(dc,bounds->left,bounds->top,bounds->right-bounds->left,bounds->bottom-bounds->top,
                           0,0,width,(int)lines,dib+offset,(const BITMAPINFO*)dib,DIB_RGB_COLORS,SRCCOPY);
    return rows && rows!=(int)GDI_ERROR?OLE_OK:OLE_ERROR_DRAW;
}
static OLESTATUS CALLBACK stored_idle(LPOLEOBJECT obj){(void)obj;return OLE_OK;}
static OLE_RELEASE_METHOD CALLBACK stored_method(LPOLEOBJECT obj){(void)obj;return OLE_LOADFROMSTREAM;}
static OLEOBJECTVTBL stored_methods={
    .QueryProtocol=stored_protocol,.Release=stored_delete,.Delete=stored_delete,.SaveToStream=stored_save,
    .Clone=stored_clone,.Draw=stored_draw,.QueryType=stored_type,.QuerySize=stored_size,.QueryBounds=stored_bounds,.QueryName=stored_name,
    .Rename=stored_rename,.GetData=stored_data,.EnumFormats=stored_formats,.GetLinkUpdateOptions=stored_update_option,
    .QueryReleaseStatus=stored_idle,.QueryReleaseError=stored_idle,.QueryReleaseMethod=stored_method
};
OLESTATUS WINAPI OleLoadFromStream(LPOLESTREAM stream,LPCSTR protocol,LPOLECLIENT client,LHCLIENTDOC doc,
                                   LPCSTR name,LPOLEOBJECT *out){
    if(!out)return OLE_ERROR_ADDRESS;
    *out=NULL;
    if(!stream || !stream->lpstbl || !stream->lpstbl->Get)return OLE_ERROR_ADDRESS;
    if(!valid_item_name(name))return OLE_ERROR_NAME;
    if(!protocol)return OLE_ERROR_PROTOCOL;
    BOOL want_static=!lstrcmpiA(protocol,"Static");
    if(!want_static && lstrcmpiA(protocol,"StdFileEditing"))return OLE_ERROR_PROTOCOL;
    ObjectEntry *entry;
    OLESTATUS status=reserve_object(doc,name,client,OLE_LOADFROMSTREAM,&entry);
    if(status!=OLE_OK)return status;
    StreamObject *o=LocalAlloc(LPTR,sizeof(*o));
    if(!o)status=OLE_ERROR_MEMORY;
    else{
        o->iface.lpvtbl=&stored_methods;
        StreamReader reader={stream,o,OLE_ERROR_FORMAT};
        status=read_object(&reader,want_static);
    }
    AcquireSRWLockExclusive(&document_lock);
    if(status==OLE_OK){entry->object=&o->iface;entry->destroy_owned=destroy_stream_object;*out=&o->iface;}
    else if(o)destroy_stream_object(&o->iface);
    finish_operation(entry,Creating,0,status);drop_entry(entry);
    ReleaseSRWLockExclusive(&document_lock);return status;
}
