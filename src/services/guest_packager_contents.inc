// 靜態物件的 CONTENTS 是 BMP、placeable WMF 或附有標頭副本的 EMF。
static const WCHAR contents_stream[]=L"CONTENTS";
enum { bmp_file_header=14, placeable_header=22, emf_header_min=88 };

static HRESULT read_stream_bytes(IStream *stream,void *data,ULONG size) {
    ULONG read=0;
    const HRESULT hr=IStream_Read(stream,data,size,&read);
    return FAILED(hr)?hr:read==size?S_OK:STG_E_INVALIDHEADER;
}

static WORD placeable_checksum(const BYTE *header) {
    WORD sum=0;
    for(unsigned offset=0;offset<20;offset+=2)sum^=picture_word(header+offset);
    return sum;
}

static BOOL picture_bmp(const BYTE *header,CachedPicture *picture) {
    const DWORD total=get32(header+2),offset=get32(header+10);
    if(picture_word(header)!=0x4d42 || (total && total!=picture->size+bmp_file_header) ||
       (offset && offset<=bmp_file_header))return FALSE;
    BYTE *data=picture->data;
    const DWORD file_bits=offset?offset-bmp_file_header:0;
    PackedDib dib;
    if(!dib_layout(data,picture->size,file_bits,&dib))return FALSE;
    if(file_bits>dib.bits){
        const DWORD padding=file_bits-dib.bits;
        if(get32(data)==124 && get32(data+116))put32(data+112,get32(data+112)-padding);
        for(DWORD i=file_bits;i<picture->size;++i)data[i-padding]=data[i];
        picture->size-=padding;
    }
    picture->width=dib.himetric_width;
    picture->height=dib.himetric_height;
    return TRUE;
}

static BOOL picture_wmf(const BYTE *header,CachedPicture *picture) {
    const WORD inch=picture_word(header+14);
    if(get32(header)!=0x9ac6cdd7U || placeable_checksum(header)!=picture_word(header+20) || !inch)return FALSE;
    const int width=(SHORT)picture_word(header+10)-(SHORT)picture_word(header+6);
    const int height=(SHORT)picture_word(header+12)-(SHORT)picture_word(header+8);
    if(width<=0 || height<=0)return FALSE;
    picture->width=MulDiv(width,2540,inch);
    picture->height=MulDiv(height,2540,inch);
    if(picture->width<=0 || picture->height<=0)return FALSE;
    HMETAFILE meta=SetMetaFileBitsEx(picture->size,picture->data);
    return meta && DeleteMetaFile(meta);
}

static BOOL picture_emf(CachedPicture *picture) {
    const BYTE *data=picture->data;
    if(picture->size<emf_header_min || get32(data+48)!=picture->size)return FALSE;
    const LONGLONG width=(LONGLONG)(LONG)get32(data+32)-(LONG)get32(data+24);
    const LONGLONG height=(LONGLONG)(LONG)get32(data+36)-(LONG)get32(data+28);
    if(width<=0 || width>LONG_MAX || height<=0 || height>LONG_MAX)return FALSE;
    picture->width=(LONG)width;
    picture->height=(LONG)height;
    HENHMETAFILE meta=SetEnhMetaFileBits(picture->size,data);
    return meta && DeleteEnhMetaFile(meta);
}

static HRESULT read_contents_picture(IStream *stream,CLIPFORMAT format,CachedPicture *picture) {
    STATSTG stat;
    HRESULT hr=IStream_Stat(stream,&stat,STATFLAG_NONAME);
    if(FAILED(hr) || !stat.cbSize.QuadPart)return hr;
    BYTE header[sizeof(ENHMETAHEADER)]={0};
    DWORD prefix=format==CF_DIB?bmp_file_header:placeable_header;
    if(format==CF_ENHMETAFILE){
        hr=read_stream_bytes(stream,header,sizeof(DWORD));
        if(FAILED(hr))return hr;
        prefix=get32(header);
        if(prefix<emf_header_min || prefix>sizeof header || (prefix&3))return STG_E_INVALIDHEADER;
    }
    hr=read_stream_bytes(stream,header,prefix);
    if(FAILED(hr))return hr;
    if(format==CF_ENHMETAFILE)prefix+=sizeof(DWORD);
    if(stat.cbSize.QuadPart<=prefix || stat.cbSize.QuadPart-prefix>native_limit)return STG_E_INVALIDHEADER;
    const DWORD size=(DWORD)(stat.cbSize.QuadPart-prefix);
    BYTE *data=allocate(size);
    if(!data)return E_OUTOFMEMORY;
    hr=read_stream_bytes(stream,data,size);
    CachedPicture next={.data=data,.size=size,.format=format};
    if(SUCCEEDED(hr)){
        const BOOL valid=format==CF_DIB?picture_bmp(header,&next):
            format==CF_METAFILEPICT?picture_wmf(header,&next):picture_emf(&next);
        if(!valid)hr=STG_E_INVALIDHEADER;
    }
    if(FAILED(hr))deallocate(data);
    else *picture=next;
    return hr;
}

static HRESULT load_static_contents(IStorage *storage,CLIPFORMAT format,CachedPicture *picture) {
    IStream *stream=NULL;
    HRESULT hr=IStorage_OpenStream(storage,contents_stream,NULL,STGM_READ|STGM_SHARE_EXCLUSIVE,0,&stream);
    if(hr==STG_E_FILENOTFOUND)return S_FALSE;
    if(FAILED(hr))return hr;
    CachedPicture next={0};
    hr=read_contents_picture(stream,format,&next);
    IStream_Release(stream);
    if(SUCCEEDED(hr)){clear_picture(picture);*picture=next;}
    return hr;
}

static HRESULT write_stream_bytes(IStream *stream,const void *data,ULONG size);

static void put_word(BYTE *at,WORD value) {
    at[0]=(BYTE)value;
    at[1]=(BYTE)(value>>8);
}

static HRESULT write_static_contents(IStorage *storage,const CachedPicture *picture) {
    BYTE header[sizeof(DWORD)+sizeof(ENHMETAHEADER)]={0};
    DWORD prefix=0;
    if(picture->data){
        if(picture->format==CF_DIB){
            PackedDib dib;
            if(!packed_dib(picture->data,picture->size,&dib))return DV_E_STGMEDIUM;
            prefix=bmp_file_header;
            put_word(header,0x4d42);
            put32(header+2,picture->size+prefix);
            put32(header+10,dib.bits+prefix);
        }else if(picture->format==CF_METAFILEPICT){
            const LONG max=picture->width>picture->height?picture->width:picture->height;
            if(max<=0 || picture->width<=0 || picture->height<=0)return DV_E_STGMEDIUM;
            const LONG inch=max<=SHRT_MAX?2540:SHRT_MAX*2540L/max;
            if(!inch)return DV_E_STGMEDIUM;
            const int width=MulDiv(picture->width,inch,2540),height=MulDiv(picture->height,inch,2540);
            prefix=placeable_header;
            put32(header,0x9ac6cdd7U);
            put_word(header+10,width>0?(WORD)width:1);
            put_word(header+12,height>0?(WORD)height:1);
            put_word(header+14,(WORD)inch);
            put_word(header+20,placeable_checksum(header));
        }else{
            if(picture->size<emf_header_min)return DV_E_STGMEDIUM;
            prefix=sizeof header;
            const DWORD available=get32(picture->data+4);
            const DWORD copy=available<sizeof(ENHMETAHEADER)?available:sizeof(ENHMETAHEADER);
            if(copy<emf_header_min || copy>picture->size)return DV_E_STGMEDIUM;
            put32(header,sizeof(ENHMETAHEADER));
            memcpy(header+sizeof(DWORD),picture->data,copy);
        }
    }
    IStream *stream=NULL;
    HRESULT hr=IStorage_CreateStream(storage,contents_stream,STGM_CREATE|STGM_WRITE|STGM_SHARE_EXCLUSIVE,0,0,&stream);
    if(FAILED(hr))return hr;
    if(prefix)hr=write_stream_bytes(stream,header,prefix);
    if(SUCCEEDED(hr) && picture->data)hr=write_stream_bytes(stream,picture->data,picture->size);
    IStream_Release(stream);
    return hr;
}
