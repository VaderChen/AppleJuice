// OLE 剪貼簿與呈現沿用客體 IStorage 與 GDI。
static HRESULT cache_store(Package *package,FORMATETC *format,STGMEDIUM *medium,BOOL transfer);

static HRESULT package_wmf(const Package *package,STGMEDIUM *medium) {
    if(!package->native)return OLE_E_BLANK;
    NativeLabel label={0};
    if(!parse_native(package->native,package->size,&label,NULL))return STG_E_INVALIDHEADER;
    WCHAR title[MAX_PATH];
    native_label_text(&label,title,MAX_PATH);
    if(!*title)lstrcpynW(title,package_type,MAX_PATH);
    HICON icon=LoadIconW(NULL,MAKEINTRESOURCEW(32512));
    if(!icon)return file_error();
    HGLOBAL picture=OleMetafilePictFromIconAndLabel(icon,title,NULL,0);
    if(!picture)return E_FAIL;
    medium->tymed=TYMED_MFPICT;
    medium->hMetaFilePict=picture;
    medium->pUnkForRelease=NULL;
    return S_OK;
}

static const CachedPicture *view_picture(const Package *package,DWORD aspect) {
    // EMF 保留向量，WMF 也可縮放，DIB 作為點陣呈現。
    const CLIPFORMAT ordered[]={CF_ENHMETAFILE,CF_METAFILEPICT,CF_DIB};
    for(unsigned i=0;i<sizeof ordered/sizeof ordered[0];++i){
        const CachedPicture *picture=&package->presentations[presentation_index(aspect,ordered[i])].picture;
        if(picture->data)return picture;
    }
    return NULL;
}

static HRESULT view_medium(Package *package,DWORD aspect,STGMEDIUM *medium) {
    const HRESULT hr=ensure_presentations(package);
    if(FAILED(hr))return hr;
    const CachedPicture *picture=view_picture(package,aspect);
    return picture?cached_medium(picture,picture->format,medium):package_wmf(package,medium);
}

static HRESULT picture_extent(Package *package,DWORD aspect,SIZEL *size) {
    if(!size)return E_POINTER;
    if(!image_aspect(aspect))return DV_E_DVASPECT;
    HRESULT hr=ensure_presentations(package);
    if(FAILED(hr))return hr;
    const CachedPicture *cached=view_picture(package,aspect);
    if(cached){*size=(SIZEL){cached->width,cached->height};return S_OK;}
    STGMEDIUM preview={0};
    hr=package_wmf(package,&preview);
    if(FAILED(hr))return hr;
    const METAFILEPICT *picture=GlobalLock(preview.hMetaFilePict);
    if(picture){*size=(SIZEL){picture->xExt,picture->yExt};GlobalUnlock(preview.hMetaFilePict);}
    else hr=E_FAIL;
    ReleaseStgMedium(&preview);
    return hr;
}

static HRESULT WINAPI data_query_format(IDataObject *self,FORMATETC *format) {
    if(!format)return E_POINTER;
    if(format->lindex!=-1)return DV_E_LINDEX;
    if(format->ptd)return DV_E_DVTARGETDEVICE;
    Package *package=OWNER(self,data);
    const unsigned index=presentation_index(format->dwAspect,format->cfFormat);
    if(index<presentation_slots){
        if(!image_aspect(format->dwAspect))return DV_E_DVASPECT;
        if(!(format->tymed&presentation_medium(format->cfFormat)))return DV_E_TYMED;
        const HRESULT hr=ensure_presentations(package);
        if(FAILED(hr))return hr;
        return package->presentations[index].picture.data ||
               (format->cfFormat==CF_METAFILEPICT && package->native)?S_OK:OLE_E_BLANK;
    }
    if(package->standalone)return DV_E_FORMATETC;
    if(!package->native)return OLE_E_BLANK;
    const UINT embedded=RegisterClipboardFormatW(L"Embedded Object"),source=RegisterClipboardFormatW(L"Embed Source");
    if(!format->cfFormat || (format->cfFormat!=embedded && format->cfFormat!=source))return DV_E_FORMATETC;
    if(format->dwAspect!=DVASPECT_CONTENT)return DV_E_DVASPECT;
    return format->tymed&TYMED_ISTORAGE?S_OK:DV_E_TYMED;
}

static HRESULT WINAPI data_here(IDataObject *self,FORMATETC *format,STGMEDIUM *medium) {
    if(!medium)return E_POINTER;
    const HRESULT hr=data_query_format(self,format);
    if(FAILED(hr))return hr;
    if(format->tymed!=TYMED_ISTORAGE || medium->tymed!=TYMED_ISTORAGE || !medium->pstg)return DV_E_TYMED;
    Package *package=OWNER(self,data);
    const HRESULT saved=OleSave(&package->persist,medium->pstg,FALSE);
    if(SUCCEEDED(saved))medium->pUnkForRelease=NULL;
    return saved;
}

static HRESULT WINAPI data_get(IDataObject *self,FORMATETC *format,STGMEDIUM *medium) {
    if(!medium)return E_POINTER;
    memset(medium,0,sizeof(*medium));
    HRESULT hr=data_query_format(self,format);
    if(FAILED(hr))return hr;
    Package *package=OWNER(self,data);
    const unsigned index=presentation_index(format->dwAspect,format->cfFormat);
    if(index<presentation_slots){
        const CachedPicture *picture=&package->presentations[index].picture;
        return picture->data?cached_medium(picture,format->cfFormat,medium):package_wmf(package,medium);
    }
    ILockBytes *bytes=NULL;
    hr=CreateILockBytesOnHGlobal(NULL,TRUE,&bytes);
    if(FAILED(hr))return hr;
    IStorage *storage=NULL;
    hr=StgCreateDocfileOnILockBytes(bytes,STGM_CREATE|STGM_READWRITE|STGM_SHARE_EXCLUSIVE,0,&storage);
    ILockBytes_Release(bytes);
    if(FAILED(hr))return hr;
    hr=OleSave(&OWNER(self,data)->persist,storage,FALSE);
    if(SUCCEEDED(hr))hr=IStorage_Commit(storage,STGC_DEFAULT);
    if(FAILED(hr)){IStorage_Release(storage);return hr;}
    medium->tymed=TYMED_ISTORAGE;medium->pstg=storage;
    return S_OK;
}

static HRESULT WINAPI data_canonical(IDataObject *self,FORMATETC *format,FORMATETC *out) {
    if(!out)return E_POINTER;
    const HRESULT hr=data_query_format(self,format);
    if(FAILED(hr))return hr;
    *out=*format;out->ptd=NULL;
    if(out->cfFormat==CF_BITMAP){out->cfFormat=CF_DIB;out->tymed=TYMED_HGLOBAL;return S_OK;}
    return DATA_S_SAMEFORMATETC;
}
static HRESULT WINAPI data_set(IDataObject *self,FORMATETC *format,STGMEDIUM *medium,BOOL transfer) {
    return cache_store(OWNER(self,data),format,medium,transfer);
}
static HRESULT WINAPI data_formats(IDataObject *self,DWORD direction,IEnumFORMATETC **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    Package *package=OWNER(self,data);
    if(direction!=DATADIR_GET && !package->standalone)return E_NOTIMPL;
    if(direction!=DATADIR_GET && direction!=DATADIR_SET)return E_INVALIDARG;
    if(direction==DATADIR_GET){
        const HRESULT hr=ensure_presentations(package);
        if(FAILED(hr))return hr;
    }
    FORMATETC formats[presentation_slots+2];
    UINT count=0;
    if(package->native){
        const CLIPFORMAT embedded=(CLIPFORMAT)RegisterClipboardFormatW(L"Embedded Object"),
                         source=(CLIPFORMAT)RegisterClipboardFormatW(L"Embed Source");
        if(!embedded || !source)return file_error();
        formats[count++]=(FORMATETC){embedded,NULL,DVASPECT_CONTENT,-1,TYMED_ISTORAGE};
        formats[count++]=(FORMATETC){source,NULL,DVASPECT_CONTENT,-1,TYMED_ISTORAGE};
    }
    for(unsigned index=0;index<presentation_slots;++index){
        const CacheEntry *entry=&package->presentations[index];
        const BOOL available=entry->picture.data || (package->native && presentation_type(index)==CF_METAFILEPICT);
        if(direction==DATADIR_GET?available:entry->connection!=0)formats[count++]=presentation_format(index);
    }
    return SHCreateStdEnumFmtEtc(count,count?formats:NULL,out);
}
static HRESULT WINAPI data_advise(IDataObject *self,FORMATETC *format,DWORD flags,IAdviseSink *sink,DWORD *cookie) {
    if(!cookie || !sink)return E_POINTER;
    *cookie=0;
    Package *package=OWNER(self,data);
    if(package->standalone)return OLE_E_ADVISENOTSUPPORTED;
    const HRESULT hr=data_query_format(self,format);
    if(FAILED(hr))return hr;
    if(!package->data_advises){
        const HRESULT create=CreateDataAdviseHolder(&package->data_advises);
        if(FAILED(create))return create;
    }
    return IDataAdviseHolder_Advise(package->data_advises,self,format,flags,sink,cookie);
}
static HRESULT WINAPI data_unadvise(IDataObject *self,DWORD cookie) {
    const Package *package=OWNER(self,data);
    if(package->standalone)return OLE_E_ADVISENOTSUPPORTED;
    IDataAdviseHolder *holder=package->data_advises;
    return holder?IDataAdviseHolder_Unadvise(holder,cookie):OLE_E_NOCONNECTION;
}
static HRESULT WINAPI data_enum_advise(IDataObject *self,IEnumSTATDATA **out) {
    if(!out)return E_POINTER;
    *out=NULL;
    Package *package=OWNER(self,data);
    if(package->standalone)return OLE_E_ADVISENOTSUPPORTED;
    if(!package->data_advises){
        const HRESULT hr=CreateDataAdviseHolder(&package->data_advises);
        if(FAILED(hr))return hr;
    }
    return IDataAdviseHolder_EnumAdvise(package->data_advises,out);
}

static BOOL draw_wmf(HDC draw,const RECTL *bounds,HGLOBAL global) {
    POINT points[]={{bounds->left,bounds->top},{bounds->right,bounds->bottom}};
    if(!LPtoDP(draw,points,2))return FALSE;
    const LONGLONG width=(LONGLONG)points[1].x-points[0].x,height=(LONGLONG)points[1].y-points[0].y;
    if(!width || !height || width<LONG_MIN || width>LONG_MAX || height<LONG_MIN || height>LONG_MAX)return FALSE;
    const METAFILEPICT *picture=GlobalLock(global);
    if(!picture)return FALSE;
    const BOOL result=SetMapMode(draw,MM_ANISOTROPIC) && SetWindowOrgEx(draw,0,0,NULL) &&
                      SetWindowExtEx(draw,picture->xExt,picture->yExt,NULL) &&
                      SetViewportOrgEx(draw,points[0].x,points[0].y,NULL) &&
                      SetViewportExtEx(draw,(int)width,(int)height,NULL) && PlayMetaFile(draw,picture->hMF);
    GlobalUnlock(global);
    return result;
}

static BOOL draw_dib(HDC draw,const RECTL *bounds,HGLOBAL global) {
    const SIZE_T size=GlobalSize(global);
    if(size>native_limit)return FALSE;
    const BYTE *data=GlobalLock(global);
    if(!data)return FALSE;
    PackedDib layout;
    int lines=0;
    if(packed_dib(data,(DWORD)size,&layout))
        lines=StretchDIBits(draw,bounds->left,bounds->top,bounds->right-bounds->left,bounds->bottom-bounds->top,
                            0,0,(int)layout.width,(int)layout.height,data+layout.bits,
                            (const BITMAPINFO *)data,DIB_RGB_COLORS,SRCCOPY);
    GlobalUnlock(global);
    return lines!=0 && (DWORD)lines!=GDI_ERROR;
}

static HRESULT WINAPI view_draw(IViewObject2 *self,DWORD aspect,LONG index,void *info,DVTARGETDEVICE *device,
                               HDC target,HDC draw,LPCRECTL bounds,LPCRECTL window_bounds,
                               BOOL (CALLBACK *keep_going)(ULONG_PTR),ULONG_PTR context) {
    (void)info;(void)device;(void)target;(void)window_bounds;
    if(!image_aspect(aspect))return DV_E_DVASPECT;
    if(index!=-1)return DV_E_LINDEX;
    if(!draw || !bounds || bounds->right<=bounds->left || bounds->bottom<=bounds->top ||
       (LONGLONG)bounds->right-bounds->left>LONG_MAX || (LONGLONG)bounds->bottom-bounds->top>LONG_MAX)
        return E_INVALIDARG;
    if(keep_going && !keep_going(context))return E_ABORT;
    STGMEDIUM preview={0};
    Package *package=OWNER(self,view);
    const FrozenView *frozen=&package->frozen_views[aspect_index(aspect)];
    const HRESULT hr=frozen->key?cached_medium(&frozen->picture,frozen->picture.format,&preview):
                                 view_medium(package,aspect,&preview);
    if(FAILED(hr))return hr;
    const int saved=SaveDC(draw);
    BOOL drawn=FALSE;
    if(saved){
        if(IntersectClipRect(draw,bounds->left,bounds->top,bounds->right,bounds->bottom)!=ERROR){
            switch(preview.tymed){
            case TYMED_MFPICT:drawn=draw_wmf(draw,bounds,preview.hMetaFilePict);break;
            case TYMED_HGLOBAL:drawn=draw_dib(draw,bounds,preview.hGlobal);break;
            case TYMED_ENHMF:{
                const RECT target_rect={bounds->left,bounds->top,bounds->right,bounds->bottom};
                drawn=PlayEnhMetaFile(draw,preview.hEnhMetaFile,&target_rect);
                break;
            }
            }
        }
        RestoreDC(draw,saved);
    }
    ReleaseStgMedium(&preview);
    return drawn?S_OK:E_FAIL;
}
static HRESULT WINAPI view_colors(IViewObject2 *self,DWORD aspect,LONG index,void *info,DVTARGETDEVICE *device,
                                 HDC target,LOGPALETTE **out) {
    (void)device;(void)target;
    if(!out)return E_POINTER;
    *out=NULL;
    if(!image_aspect(aspect))return DV_E_DVASPECT;
    if(index!=-1)return DV_E_LINDEX;
    if(info)return E_INVALIDARG;
    Package *package=OWNER(self,view);
    const HRESULT hr=ensure_presentations(package);
    if(FAILED(hr))return hr;
    const FrozenView *frozen=&package->frozen_views[aspect_index(aspect)];
    const CachedPicture *picture=frozen->key?&frozen->picture:view_picture(package,aspect);
    if(!picture)return package->native?S_FALSE:OLE_E_BLANK;
    if(picture->format==CF_DIB){
        PackedDib layout;
        if(!packed_dib(picture->data,picture->size,&layout))return DV_E_STGMEDIUM;
        if(!layout.colors)return S_FALSE;
        LOGPALETTE *colors=CoTaskMemAlloc(offsetof(LOGPALETTE,palPalEntry)+layout.colors*sizeof(PALETTEENTRY));
        if(!colors)return E_OUTOFMEMORY;
        colors->palVersion=0x300;
        colors->palNumEntries=(WORD)layout.colors;
        for(unsigned i=0;i<layout.colors;++i){
            const BYTE *rgb=picture->data+layout.palette_offset+i*layout.entry_size;
            colors->palPalEntry[i]=(PALETTEENTRY){rgb[2],rgb[1],rgb[0],0};
        }
        *out=colors;
        return S_OK;
    }
    if(picture->format==CF_ENHMETAFILE){
        HENHMETAFILE meta=SetEnhMetaFileBits(picture->size,picture->data);
        if(!meta)return DV_E_STGMEDIUM;
        const UINT count=GetEnhMetaFilePaletteEntries(meta,0,NULL);
        if(!count || count>0xffff){DeleteEnhMetaFile(meta);return count?DV_E_STGMEDIUM:S_FALSE;}
        LOGPALETTE *colors=CoTaskMemAlloc(offsetof(LOGPALETTE,palPalEntry)+count*sizeof(PALETTEENTRY));
        if(!colors){DeleteEnhMetaFile(meta);return E_OUTOFMEMORY;}
        const UINT obtained=GetEnhMetaFilePaletteEntries(meta,count,colors->palPalEntry);
        DeleteEnhMetaFile(meta);
        if(obtained!=count){CoTaskMemFree(colors);return E_FAIL;}
        colors->palVersion=0x300;
        colors->palNumEntries=(WORD)count;
        *out=colors;
        return S_OK;
    }
    return S_FALSE;
}
static HRESULT WINAPI view_freeze(IViewObject2 *self,DWORD aspect,LONG index,void *info,DWORD *cookie) {
    if(!cookie)return E_POINTER;
    *cookie=0;
    if(!image_aspect(aspect))return DV_E_DVASPECT;
    if(index!=-1)return DV_E_LINDEX;
    if(info)return E_INVALIDARG;
    Package *package=OWNER(self,view);
    FrozenView *frozen=&package->frozen_views[aspect_index(aspect)];
    if(frozen->key){*cookie=frozen->key;return VIEW_S_ALREADY_FROZEN;}
    if(package->next_freeze==MAXDWORD)return E_UNEXPECTED;
    STGMEDIUM medium={0};
    HRESULT hr=view_medium(package,aspect,&medium);
    if(FAILED(hr))return hr;
    hr=picture_from_medium(&medium,&frozen->picture);
    ReleaseStgMedium(&medium);
    if(FAILED(hr))return hr;
    *cookie=frozen->key=++package->next_freeze;
    return S_OK;
}
static HRESULT WINAPI view_unfreeze(IViewObject2 *self,DWORD cookie) {
    if(!cookie)return OLE_E_NOCONNECTION;
    Package *package=OWNER(self,view);
    for(unsigned index=0;index<presentation_aspects;++index){
        FrozenView *frozen=&package->frozen_views[index];
        if(frozen->key!=cookie)continue;
        const BOOL notify=frozen->pending_notification && package->view_aspect==presentation_aspect(index);
        clear_picture(&frozen->picture);
        *frozen=(FrozenView){0};
        if(notify)notify_view(package);
        return S_OK;
    }
    return OLE_E_NOCONNECTION;
}
static HRESULT WINAPI view_set_advise(IViewObject2 *self,DWORD aspect,DWORD flags,IAdviseSink *sink) {
    if(!image_aspect(aspect))return DV_E_DVASPECT;
    if(flags&~(ADVF_PRIMEFIRST|ADVF_ONLYONCE))return E_INVALIDARG;
    Package *package=OWNER(self,view);
    if(sink)IAdviseSink_AddRef(sink);
    IAdviseSink *old=package->view_advise;
    package->view_advise=sink;package->view_aspect=aspect;package->view_flags=flags;
    if(old)IAdviseSink_Release(old);
    if(flags&ADVF_PRIMEFIRST)notify_view(package);
    return S_OK;
}
static HRESULT WINAPI view_get_advise(IViewObject2 *self,DWORD *aspect,DWORD *flags,IAdviseSink **sink) {
    Package *package=OWNER(self,view);
    if(aspect)*aspect=package->view_aspect;
    if(flags)*flags=package->view_flags;
    if(sink){*sink=package->view_advise;if(*sink)IAdviseSink_AddRef(*sink);}
    return S_OK;
}
static HRESULT WINAPI view_extent(IViewObject2 *self,DWORD aspect,LONG index,DVTARGETDEVICE *device,SIZEL *size) {
    (void)device;
    if(index!=-1)return DV_E_LINDEX;
    if(!size)return E_POINTER;
    if(!image_aspect(aspect))return DV_E_DVASPECT;
    Package *package=OWNER(self,view);
    const FrozenView *frozen=&package->frozen_views[aspect_index(aspect)];
    if(!frozen->key)return picture_extent(package,aspect,size);
    *size=(SIZEL){frozen->picture.width,frozen->picture.height};
    return S_OK;
}

static IDataObjectVtbl data_methods={data_query,data_retain,data_release,data_get,data_here,data_query_format,
    data_canonical,data_set,data_formats,data_advise,data_unadvise,data_enum_advise};
static IViewObject2Vtbl view_methods={view_query,view_retain,view_release,view_draw,view_colors,
    view_freeze,view_unfreeze,view_set_advise,view_get_advise,view_extent};
