// 同一個 aspect 的 WMF、DIB、EMF 可各自保存。CF_BITMAP 的資料保存為可落盤的 DIB。
static const CLIPFORMAT picture_formats[]={CF_METAFILEPICT,CF_DIB,CF_ENHMETAFILE};
_Static_assert(sizeof picture_formats/sizeof picture_formats[0]*presentation_aspects==presentation_slots,
               "呈現格式與快取欄位數一致");

static BOOL image_aspect(DWORD aspect) {return aspect==DVASPECT_CONTENT || aspect==DVASPECT_ICON;}
static unsigned aspect_index(DWORD aspect) {return aspect==DVASPECT_ICON?1:0;}
static DWORD presentation_aspect(unsigned index) {return index%presentation_aspects?DVASPECT_ICON:DVASPECT_CONTENT;}
static CLIPFORMAT presentation_type(unsigned index) {return picture_formats[index/presentation_aspects];}
static CLIPFORMAT normal_format(CLIPFORMAT format) {return format==CF_BITMAP?CF_DIB:format;}
static unsigned presentation_index(DWORD aspect,CLIPFORMAT format) {
    for(unsigned i=0;i<presentation_slots;i+=presentation_aspects)
        if(presentation_type(i)==normal_format(format))return i+aspect_index(aspect);
    return presentation_slots;
}
static DWORD presentation_medium(CLIPFORMAT format) {
    switch(format){
    case CF_METAFILEPICT:return TYMED_MFPICT;
    case CF_DIB:return TYMED_HGLOBAL;
    case CF_ENHMETAFILE:return TYMED_ENHMF;
    case CF_BITMAP:return TYMED_GDI;
    default:return TYMED_NULL;
    }
}
static FORMATETC presentation_format(unsigned index) {
    const CLIPFORMAT format=presentation_type(index);
    return (FORMATETC){format,NULL,presentation_aspect(index),-1,presentation_medium(format)};
}
static CLIPFORMAT static_picture_format(REFCLSID clsid) {
    if(IsEqualCLSID(clsid,&CLSID_Picture_Metafile))return CF_METAFILEPICT;
    if(IsEqualCLSID(clsid,&CLSID_Picture_Dib))return CF_DIB;
    if(IsEqualCLSID(clsid,&CLSID_Picture_EnhMetafile))return CF_ENHMETAFILE;
    return 0;
}
static CLIPFORMAT static_presentation(const Package *package) {
    return package->standalone?static_picture_format(&package->class_id):0;
}
static const WCHAR *static_picture_type(CLIPFORMAT format) {
    if(format==CF_METAFILEPICT)return L"Picture (Metafile)";
    if(format==CF_ENHMETAFILE)return L"Picture (Enhanced Metafile)";
    return L"Picture (Device Independent Bitmap)";
}
static void init_static_presentation(Package *package) {
    const unsigned index=presentation_index(DVASPECT_CONTENT,static_presentation(package));
    if(index<presentation_slots && !package->presentations[index].connection)
        package->presentations[index].connection=++package->next_connection;
}

typedef struct PackedDib {
    DWORD bits,width,height;
    LONG himetric_width,himetric_height;
    DWORD palette_offset,colors,entry_size;
} PackedDib;

static WORD picture_word(const BYTE *p) {return (WORD)(p[0]|((unsigned)p[1]<<8));}

// 封裝 DIB 的色表、位元遮罩與像素界線在客體驗證；GDI 共用路徑負責解碼及繪圖。
static BOOL dib_layout(const BYTE *data,DWORD size,DWORD file_bits,PackedDib *out) {
    if(size<12)return FALSE;
    const DWORD header=get32(data);
    const BOOL core=header==sizeof(BITMAPCOREHEADER);
    if(!core && header!=40 && header!=52 && header!=56 && header!=108 && header!=124)return FALSE;
    if(header>size)return FALSE;
    const LONG width=core?picture_word(data+4):(LONG)get32(data+4);
    const LONG signed_height=core?picture_word(data+6):(LONG)get32(data+8);
    if(width<=0 || width>8192 || !signed_height || signed_height < -8192 || signed_height>8192 ||
       picture_word(data+(core?8:12))!=1)return FALSE;
    const DWORD height=(DWORD)(signed_height<0?-signed_height:signed_height);
    if((DWORD)width*height>16U*1024*1024)return FALSE;
    const WORD depth=picture_word(data+(core?10:14));
    if(depth!=1 && depth!=4 && depth!=8 && depth!=16 && depth!=24 && depth!=32)return FALSE;
    const DWORD compression=core?BI_RGB:get32(data+16);
    if(compression!=BI_RGB && (compression!=BI_BITFIELDS || (depth!=16 && depth!=32)))return FALSE;
    if(compression==BI_BITFIELDS){
        if(size<52)return FALSE;
        const DWORD red=get32(data+40),green=get32(data+44),blue=get32(data+48);
        const DWORD alpha=header>=56?get32(data+52):0;
        if(!red || !green || !blue || (red&green) || (red&blue) || (green&blue) ||
           (alpha&(red|green|blue)) || (depth==16 && ((red|green|blue|alpha)>>16)))return FALSE;
    }
    DWORD colors=core?0:get32(data+32);
    if(!colors && depth<=8)colors=1U<<depth;
    if(colors>256 || (depth<=8 && colors>(1U<<depth)))return FALSE;
    const DWORD palette_offset=header+(header==40 && compression==BI_BITFIELDS?12:0);
    const DWORD entry_size=core?3:4;
    const DWORD packed_bits=palette_offset+colors*entry_size;
    const DWORD bits=file_bits?file_bits:packed_bits;
    const DWORD image_size=((DWORD)width*depth+31)/32*4*height;
    if(bits<packed_bits || bits>size || image_size>size-bits)return FALSE;
    if(header==124){
        const DWORD profile=get32(data+112),length=get32(data+116);
        if(length && (profile<bits+image_size || profile>size || length>size-profile))return FALSE;
    }
    const LONG x=core?0:(LONG)get32(data+24),y=core?0:(LONG)get32(data+28);
    const LONG hm_width=x>0?MulDiv(width,100000,x):MulDiv(width,2540,96);
    const LONG hm_height=y>0?MulDiv((int)height,100000,y):MulDiv((int)height,2540,96);
    *out=(PackedDib){packed_bits,(DWORD)width,height,hm_width>0?hm_width:1,hm_height>0?hm_height:1,
                     palette_offset,colors,entry_size};
    return TRUE;
}
static BOOL packed_dib(const BYTE *data,DWORD size,PackedDib *out) {
    return dib_layout(data,size,0,out);
}

static HRESULT pack_bitmap(HBITMAP bitmap,CachedPicture *out) {
    BITMAP object;
    if(GetObjectW(bitmap,sizeof object,&object)!=sizeof object ||
       object.bmWidth<=0 || object.bmWidth>8192 || object.bmHeight<=0 || object.bmHeight>8192 ||
       (DWORD)object.bmWidth*(DWORD)object.bmHeight>16U*1024*1024)return DV_E_STGMEDIUM;
    const DWORD size=sizeof(BITMAPINFOHEADER)+(DWORD)object.bmWidth*(DWORD)object.bmHeight*4;
    if(size>native_limit)return DV_E_STGMEDIUM;
    BYTE *data=allocate(size);
    if(!data)return E_OUTOFMEMORY;
    BITMAPINFO *info=(BITMAPINFO *)data;
    info->bmiHeader=(BITMAPINFOHEADER){.biSize=sizeof(BITMAPINFOHEADER),.biWidth=object.bmWidth,
        .biHeight=-object.bmHeight,.biPlanes=1,.biBitCount=32,
        .biXPelsPerMeter=3780,.biYPelsPerMeter=3780};
    HDC dc=CreateCompatibleDC(NULL);
    const int lines=dc?GetDIBits(dc,bitmap,0,object.bmHeight,data+sizeof(BITMAPINFOHEADER),info,DIB_RGB_COLORS):0;
    if(dc)DeleteDC(dc);
    PackedDib layout;
    if(lines!=object.bmHeight || !packed_dib(data,size,&layout)){deallocate(data);return DV_E_STGMEDIUM;}
    *out=(CachedPicture){data,size,layout.himetric_width,layout.himetric_height,CF_DIB};
    return S_OK;
}

static HRESULT picture_from_medium(const STGMEDIUM *medium,CachedPicture *out) {
    if(!medium)return E_POINTER;
    UINT size=0;
    LONG width=0,height=0;
    CLIPFORMAT format;
    const BYTE *locked=NULL;
    HMETAFILE wmf=NULL;
    if(medium->tymed==TYMED_MFPICT){
        if(!medium->hMetaFilePict || GlobalSize(medium->hMetaFilePict)<sizeof(METAFILEPICT))return DV_E_STGMEDIUM;
        const METAFILEPICT *picture=GlobalLock(medium->hMetaFilePict);
        if(!picture)return DV_E_STGMEDIUM;
        const METAFILEPICT meta=*picture;
        GlobalUnlock(medium->hMetaFilePict);
        if(!meta.hMF || meta.xExt<=0 || meta.yExt<=0 ||
           (meta.mm!=MM_ANISOTROPIC && meta.mm!=MM_ISOTROPIC))return DV_E_STGMEDIUM;
        wmf=meta.hMF;
        size=GetMetaFileBitsEx(wmf,0,NULL);
        width=meta.xExt;height=meta.yExt;format=CF_METAFILEPICT;
    }else if(medium->tymed==TYMED_ENHMF){
        ENHMETAHEADER meta={0};
        if(!GetEnhMetaFileHeader(medium->hEnhMetaFile,sizeof meta,&meta))return DV_E_STGMEDIUM;
        const LONGLONG x=(LONGLONG)meta.rclFrame.right-meta.rclFrame.left,y=(LONGLONG)meta.rclFrame.bottom-meta.rclFrame.top;
        if(x<=0 || x>LONG_MAX || y<=0 || y>LONG_MAX)return DV_E_STGMEDIUM;
        size=GetEnhMetaFileBits(medium->hEnhMetaFile,0,NULL);
        width=(LONG)x;height=(LONG)y;format=CF_ENHMETAFILE;
    }else if(medium->tymed==TYMED_HGLOBAL){
        const SIZE_T bytes=GlobalSize(medium->hGlobal);
        if(bytes<12 || bytes>native_limit)return DV_E_STGMEDIUM;
        locked=GlobalLock(medium->hGlobal);
        if(!locked)return DV_E_STGMEDIUM;
        PackedDib layout;
        if(!packed_dib(locked,(DWORD)bytes,&layout)){GlobalUnlock(medium->hGlobal);return DV_E_STGMEDIUM;}
        size=(UINT)bytes;width=layout.himetric_width;height=layout.himetric_height;format=CF_DIB;
    }else if(medium->tymed==TYMED_GDI)return pack_bitmap(medium->hBitmap,out);
    else return DV_E_TYMED;
    if(!size || size>native_limit)return DV_E_STGMEDIUM;
    BYTE *data=allocate(size);
    if(locked){
        if(data)memcpy(data,locked,size);
        GlobalUnlock(medium->hGlobal);
    }
    if(!data)return E_OUTOFMEMORY;
    if(!locked){
        const UINT read=wmf?GetMetaFileBitsEx(wmf,size,data):GetEnhMetaFileBits(medium->hEnhMetaFile,size,data);
        if(read!=size){deallocate(data);return DV_E_STGMEDIUM;}
    }
    *out=(CachedPicture){data,size,width,height,format};
    return S_OK;
}

static HRESULT cached_medium(const CachedPicture *cached,CLIPFORMAT requested,STGMEDIUM *medium) {
    if(requested==CF_BITMAP){
        PackedDib layout;
        if(cached->format!=CF_DIB || !packed_dib(cached->data,cached->size,&layout))return DV_E_STGMEDIUM;
        const BITMAPINFO *info=(const BITMAPINFO *)cached->data;
        // 未選入彩色表面的記憶體 DC 預設為單色，DDB 必須以顯示裝置色深建立。
        HDC dc=GetDC(NULL);
        HBITMAP bitmap=dc?CreateDIBitmap(dc,&info->bmiHeader,CBM_INIT,cached->data+layout.bits,info,DIB_RGB_COLORS):NULL;
        if(dc)ReleaseDC(NULL,dc);
        if(!bitmap)return DV_E_STGMEDIUM;
        *medium=(STGMEDIUM){.tymed=TYMED_GDI,.hBitmap=bitmap};
        return S_OK;
    }
    if(cached->format==CF_ENHMETAFILE){
        HENHMETAFILE meta=SetEnhMetaFileBits(cached->size,cached->data);
        if(!meta)return DV_E_STGMEDIUM;
        *medium=(STGMEDIUM){.tymed=TYMED_ENHMF,.hEnhMetaFile=meta};
        return S_OK;
    }
    const BOOL dib=cached->format==CF_DIB;
    HGLOBAL global=GlobalAlloc(GMEM_MOVEABLE|GMEM_SHARE,dib?cached->size:sizeof(METAFILEPICT));
    if(!global)return E_OUTOFMEMORY;
    void *locked=GlobalLock(global);
    if(!locked){GlobalFree(global);return E_OUTOFMEMORY;}
    HMETAFILE meta=NULL;
    if(dib)memcpy(locked,cached->data,cached->size);
    else{
        meta=SetMetaFileBitsEx(cached->size,cached->data);
        *(METAFILEPICT *)locked=(METAFILEPICT){MM_ANISOTROPIC,cached->width,cached->height,meta};
    }
    GlobalUnlock(global);
    if(!dib && !meta){GlobalFree(global);return DV_E_STGMEDIUM;}
    *medium=(STGMEDIUM){.tymed=dib?TYMED_HGLOBAL:TYMED_MFPICT,.hGlobal=global};
    return S_OK;
}
