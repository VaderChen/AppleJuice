// 裝置與表面的各代介面共用同一個 COM 身分。DIB 鎖定直接讀寫客體掃描列，繪圖交由 GDI 點陣後端。
typedef struct DrawDevice DrawDevice;
typedef struct DrawSurface DrawSurface;
typedef struct {const FARPROC *table; void *object; unsigned version;} DrawView;
typedef struct {HDC dc; HBITMAP bitmap,previous; BYTE *bits; LONG pitch;} DrawImage;
enum {draw_v3_index=4,draw_view_count=5};
static LONG ddrawex_objects;

struct DrawDevice {
    DrawView views[draw_view_count];
    LONG refs;
    HWND window;
    HDC volatile display_dc;
    DWORD cooperative, generation;
    DEVMODEW saved_mode;
    BOOL initialized, mode_changed, extended;
    DrawSurface *primary;
};

struct DrawSurface {
    DrawView views[5];
    LONG refs;
    DrawDevice *device;
    DrawSurface *next, *front, *back;
    DrawImage image;
    IDirectDrawClipper *clipper;
    DDPIXELFORMAT format;
    DDCOLORKEY source_key;
    DWORD width,height,caps,generation;
    const void *locked_address;
    RECT lock_rect;
    BOOL dc_acquired,has_key,lock_read_only;
};

static const FARPROC draw_v1[],draw_v3[],draw_later[],surface_methods[];
static DrawSurface *draw_surfaces;
static DrawDevice *draw_exclusive;
static SRWLOCK draw_registry_lock;
static const GUID primary_draw_guid={0x81bdcbca,0x64d4,0x426d,{0xae,0x8d,0xad,0x01,0x47,0xf4,0x27,0x5c}};
static const IID iid_draw3={0x618f8ad4,0x8b7a,0x11d0,{0x8f,0xcc,0,0xc0,0x4f,0xd9,0x18,0x9d}};
static const IID *const draw_iids[]={&IID_IDirectDraw,&IID_IDirectDraw2,&IID_IDirectDraw4,&IID_IDirectDraw7,&iid_draw3};
static const IID *const surface_iids[]={&IID_IDirectDrawSurface,&IID_IDirectDrawSurface2,&IID_IDirectDrawSurface3,
                                      &IID_IDirectDrawSurface4,&IID_IDirectDrawSurface7};
static const unsigned draw_versions[]={1,2,4,7,3}, surface_versions[]={1,2,3,4,7};

static void dd_zero(void *target,SIZE_T size){
    volatile BYTE *bytes=target;
    for(SIZE_T i=0;i<size;++i)bytes[i]=0;
}
static BOOL dd_guid(REFGUID left,REFGUID right){return left && !__builtin_memcmp(left,right,sizeof(*left));}
static unsigned dd_iid(REFIID iid,const IID *const *list,unsigned count){
    if(dd_guid(iid,&IID_IUnknown))return 0;
    for(unsigned i=0;i<count;++i)if(dd_guid(iid,list[i]))return i;
    return count;
}
static unsigned dd_surface_version(unsigned version){return version>=4?(version==7?4:3):(version-1);}
static unsigned dd_created_surface_version(unsigned device_version){return device_version<4?0:dd_surface_version(device_version);}
static unsigned dd_device_version(const DrawDevice *device,unsigned version){
    if(version==3 && device->extended)return draw_v3_index;
    return version>=4?(version==7?3:2):(version==1?0:1);
}
static DrawSurface *dd_surface(DrawView *view){return view && view->table==surface_methods?view->object:NULL;}

static ULONG WINAPI dd_device_add(DrawView *view){return InterlockedIncrement(&((DrawDevice *)view->object)->refs);}
static ULONG WINAPI dd_surface_add(DrawView *view){return InterlockedIncrement(&((DrawSurface *)view->object)->refs);}
static HRESULT WINAPI dd_device_query(DrawView *view,REFIID iid,void **output){
    if(!output)return E_POINTER;
    *output=NULL;
    DrawDevice *device=view->object;
    const unsigned n=dd_iid(iid,draw_iids,draw_view_count);
    if(n==draw_view_count || (n==draw_v3_index && !device->extended))return E_NOINTERFACE;
    dd_device_add(view);
    *output=&device->views[n];
    return S_OK;
}
static HRESULT WINAPI dd_surface_query(DrawView *view,REFIID iid,void **output){
    if(!output)return E_POINTER;
    *output=NULL;
    const unsigned n=dd_iid(iid,surface_iids,5);
    if(n==5)return E_NOINTERFACE;
    dd_surface_add(view);
    *output=&((DrawSurface *)view->object)->views[n];
    return S_OK;
}
static HRESULT dd_restore_mode(DrawDevice *device){
    if(device->mode_changed){
        if(ChangeDisplaySettingsW(&device->saved_mode,0)!=DISP_CHANGE_SUCCESSFUL)return DDERR_GENERIC;
        device->mode_changed=FALSE;
        ++device->generation;
    }
    return DD_OK;
}
static ULONG WINAPI dd_device_release(DrawView *view){
    DrawDevice *device=view->object;
    const ULONG refs=InterlockedDecrement(&device->refs);
    if(!refs){
        dd_restore_mode(device);
        AcquireSRWLockExclusive(&draw_registry_lock);
        if(draw_exclusive==device)draw_exclusive=NULL;
        ReleaseSRWLockExclusive(&draw_registry_lock);
        if(device->display_dc)DeleteDC(device->display_dc);
        const BOOL extended=device->extended;
        HeapFree(GetProcessHeap(),0,device);
        if(extended)InterlockedDecrement(&ddrawex_objects);
        InterlockedDecrement(&ddraw_objects);
    }
    return refs;
}
static void dd_drop_image(DrawImage *image){
    if(image->dc){
        if(image->previous)SelectObject(image->dc,image->previous);
        DeleteDC(image->dc);
    }
    if(image->bitmap)DeleteObject(image->bitmap);
}
static ULONG WINAPI dd_surface_release(DrawView *view){
    DrawSurface *surface=view->object;
    AcquireSRWLockExclusive(&draw_registry_lock);
    const ULONG refs=InterlockedDecrement(&surface->refs);
    if(!refs){
        DrawDevice *device=surface->device;
        DrawSurface **at=&draw_surfaces;
        while(*at!=surface)at=&(*at)->next;
        *at=surface->next;
        if(device->primary==surface)device->primary=NULL;
        for(DrawSurface *back=surface->back;back;back=back->back)
            if(back->front==surface)back->front=NULL;
        ReleaseSRWLockExclusive(&draw_registry_lock);
        if(surface->back)dd_surface_release(&surface->back->views[0]);
        if(surface->clipper)IDirectDrawClipper_Release(surface->clipper);
        dd_drop_image(&surface->image);
        HeapFree(GetProcessHeap(),0,surface);
        InterlockedDecrement(&ddraw_objects);
        dd_device_release(&device->views[0]);
    }else ReleaseSRWLockExclusive(&draw_registry_lock);
    return refs;
}

static DDPIXELFORMAT dd_rgb(DWORD bits){
    DDPIXELFORMAT format={.dwSize=sizeof(format),.dwFlags=DDPF_RGB,.dwRGBBitCount=bits};
    if(bits==16){format.dwRBitMask=0xf800;format.dwGBitMask=0x07e0;format.dwBBitMask=0x001f;}
    else{format.dwRBitMask=0x00ff0000;format.dwGBitMask=0x0000ff00;format.dwBBitMask=0x000000ff;}
    return format;
}
static BOOL dd_format_supported(const DDPIXELFORMAT *format){
    if(format->dwSize!=sizeof(*format) || format->dwFlags!=DDPF_RGB || format->dwFourCC || format->dwRGBAlphaBitMask)return FALSE;
    if(format->dwRGBBitCount==16 && format->dwRBitMask==0x7c00 && format->dwGBitMask==0x03e0 && format->dwBBitMask==0x001f)return TRUE;
    if(format->dwRGBBitCount!=16 && format->dwRGBBitCount!=24 && format->dwRGBBitCount!=32)return FALSE;
    const DDPIXELFORMAT native=dd_rgb(format->dwRGBBitCount);
    return format->dwRBitMask==native.dwRBitMask && format->dwGBitMask==native.dwGBitMask && format->dwBBitMask==native.dwBBitMask;
}
static BOOL dd_current_mode(DEVMODEW *mode){
    dd_zero(mode,sizeof(*mode));mode->dmSize=sizeof(*mode);
    return EnumDisplaySettingsW(NULL,ENUM_CURRENT_SETTINGS,mode);
}
static HRESULT dd_image(DrawImage *output,DWORD width,DWORD height,const DDPIXELFORMAT *format){
    const DWORD bits=format->dwRGBBitCount;
    if(!width || !height || width>16384 || height>16384 || (uint64_t)width*height>64U*1024*1024)return DDERR_INVALIDPARAMS;
    struct {BITMAPINFOHEADER header; DWORD masks[3];} info={0};
    info.header.biSize=sizeof(info.header);
    info.header.biWidth=(LONG)width;
    info.header.biHeight=-(LONG)height;
    info.header.biPlanes=1;
    info.header.biBitCount=(WORD)bits;
    info.header.biCompression=bits==16?BI_BITFIELDS:BI_RGB;
    info.masks[0]=format->dwRBitMask;info.masks[1]=format->dwGBitMask;info.masks[2]=format->dwBBitMask;
    DrawImage next={0};
    next.dc=CreateCompatibleDC(NULL);
    void *pixels=NULL;
    if(next.dc)next.bitmap=CreateDIBSection(next.dc,(BITMAPINFO *)&info,DIB_RGB_COLORS,&pixels,NULL,0);
    if(!next.bitmap || !pixels){dd_drop_image(&next);return DDERR_OUTOFMEMORY;}
    next.previous=SelectObject(next.dc,next.bitmap);
    if(!next.previous || next.previous==HGDI_ERROR){next.previous=NULL;dd_drop_image(&next);return DDERR_GENERIC;}
    next.bits=pixels;
    next.pitch=(LONG)(((width*bits+31)/32)*4);
    *output=next;
    return DD_OK;
}
static HRESULT dd_make_surface(DrawDevice *device,DWORD width,DWORD height,DWORD caps,DDPIXELFORMAT format,DrawSurface **output){
    DrawSurface *surface=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*surface));
    if(!surface)return DDERR_OUTOFMEMORY;
    HRESULT hr=dd_image(&surface->image,width,height,&format);
    if(FAILED(hr)){HeapFree(GetProcessHeap(),0,surface);return hr;}
    for(unsigned i=0;i<5;++i)surface->views[i]=(DrawView){surface_methods,surface,surface_versions[i]};
    surface->device=device;surface->width=width;surface->height=height;surface->caps=caps;surface->format=format;
    surface->generation=device->generation;
    surface->refs=1;
    dd_device_add(&device->views[0]);
    InterlockedIncrement(&ddraw_objects);
    AcquireSRWLockExclusive(&draw_registry_lock);
    surface->next=draw_surfaces;draw_surfaces=surface;
    ReleaseSRWLockExclusive(&draw_registry_lock);
    *output=surface;
    return DD_OK;
}
static BOOL dd_lost(const DrawSurface *surface){
    return (surface->caps&(DDSCAPS_PRIMARYSURFACE|DDSCAPS_BACKBUFFER)) && surface->generation!=surface->device->generation;
}
static BOOL dd_busy(const DrawSurface *surface){
    return surface->locked_address || (surface->dc_acquired && !(surface->caps&DDSCAPS_OWNDC));
}

static size_t dd_desc_size(unsigned version){return version>=4?sizeof(DDSURFACEDESC2):sizeof(DDSURFACEDESC);}
static HRESULT dd_describe(unsigned version,void *output,DWORD width,DWORD height,DWORD caps,DDPIXELFORMAT format,
                          LONG pitch,void *bits,DWORD refresh,DWORD back_count){
    if(!output || *(DWORD *)output!=dd_desc_size(version))return DDERR_INVALIDPARAMS;
    dd_zero(output,dd_desc_size(version));
    const DWORD flags=DDSD_WIDTH|DDSD_HEIGHT|DDSD_PIXELFORMAT|DDSD_CAPS|(pitch?DDSD_PITCH:0)|
        (bits?DDSD_LPSURFACE:0)|(refresh?DDSD_REFRESHRATE:0)|(back_count?DDSD_BACKBUFFERCOUNT:0);
    if(version>=4){
        DDSURFACEDESC2 *desc=output;
        desc->dwSize=sizeof(*desc);desc->dwFlags=flags;desc->dwWidth=width;desc->dwHeight=height;
        desc->ddpfPixelFormat=format;desc->ddsCaps.dwCaps=caps;desc->lPitch=pitch;desc->lpSurface=bits;
        desc->dwRefreshRate=refresh;desc->dwBackBufferCount=back_count;
    }else{
        DDSURFACEDESC *desc=output;
        desc->dwSize=sizeof(*desc);desc->dwFlags=flags;desc->dwWidth=width;desc->dwHeight=height;
        desc->ddpfPixelFormat=format;desc->ddsCaps.dwCaps=caps;desc->lPitch=pitch;desc->lpSurface=bits;
        desc->dwRefreshRate=refresh;desc->dwBackBufferCount=back_count;
    }
    return DD_OK;
}
static DWORD dd_back_count(const DrawSurface *surface){
    DWORD count=0;
    for(const DrawSurface *back=surface->back;back;back=back->back)++count;
    return count;
}
static HRESULT WINAPI dd_create_surface(DrawView *view,const void *input,void **output,IUnknown *outer){
    if(!output)return DDERR_INVALIDPARAMS;
    *output=NULL;
    if(outer)return CLASS_E_NOAGGREGATION;
    if(!input || *(const DWORD *)input!=dd_desc_size(view->version))return DDERR_INVALIDPARAMS;
    DrawDevice *device=view->object;
    if(!device->initialized)return DDERR_NOTINITIALIZED;
    if(!device->cooperative)return DDERR_NOCOOPERATIVELEVELSET;
    const DDSURFACEDESC *old=input;
    const DDSURFACEDESC2 *modern=input;
    const DWORD flags=old->dwFlags;
    DWORD caps=view->version>=4?modern->ddsCaps.dwCaps:old->ddsCaps.dwCaps;
    const BOOL primary=(caps&DDSCAPS_PRIMARYSURFACE)!=0;
    const DWORD exchange=DDSCAPS_SYSTEMMEMORY|DDSCAPS_VIDEOMEMORY;
    const BOOL data_exchange=device->extended && !primary && (caps&exchange)==exchange;
    const DWORD accepted_caps=DDSCAPS_PRIMARYSURFACE|DDSCAPS_OFFSCREENPLAIN|DDSCAPS_FLIP|DDSCAPS_COMPLEX|
        DDSCAPS_3DDEVICE|    // 可作為 3D 裝置的繪製目標（Direct3D Retained Mode 的 CreateDeviceFromSurface）；表面本身與一般離屏表面相同
        exchange|DDSCAPS_LOCALVIDMEM|(data_exchange?DDSCAPS_OWNDC:0);
    if(!(flags&DDSD_CAPS) || (caps&~accepted_caps) ||
       (view->version>=4 && (modern->ddsCaps.dwCaps2 || modern->ddsCaps.dwCaps3 || modern->ddsCaps.dwCaps4)))return DDERR_INVALIDCAPS;
    if((caps&exchange)==exchange && !data_exchange)return DDERR_INVALIDCAPS;
    if(flags&~(DDSD_CAPS|DDSD_WIDTH|DDSD_HEIGHT|DDSD_BACKBUFFERCOUNT|DDSD_PIXELFORMAT))return DDERR_UNSUPPORTED;
    if(primary && ((flags&(DDSD_WIDTH|DDSD_HEIGHT|DDSD_PIXELFORMAT)) || (caps&DDSCAPS_OFFSCREENPLAIN)))return DDERR_INVALIDPARAMS;
    const DWORD backs=(flags&DDSD_BACKBUFFERCOUNT)?old->dwBackBufferCount:0;
    if(backs>16 || ((caps&DDSCAPS_FLIP)!=0)!=(backs!=0) || ((caps&DDSCAPS_COMPLEX)!=0)!=(backs!=0) ||
       (backs && !primary))return DDERR_INVALIDCAPS;
    if(backs && !(device->cooperative&DDSCL_EXCLUSIVE))return DDERR_NOEXCLUSIVEMODE;
    if(!primary && (flags&(DDSD_WIDTH|DDSD_HEIGHT))!=(DDSD_WIDTH|DDSD_HEIGHT))return DDERR_INVALIDPARAMS;
    DEVMODEW mode;
    if(!dd_current_mode(&mode))return DDERR_UNSUPPORTEDMODE;
    const DWORD width=primary?mode.dmPelsWidth:old->dwWidth,height=primary?mode.dmPelsHeight:old->dwHeight;
    DDPIXELFORMAT format=(flags&DDSD_PIXELFORMAT)?old->ddpfPixelFormat:dd_rgb(mode.dmBitsPerPel);
    if(!dd_format_supported(&format))return DDERR_INVALIDPIXELFORMAT;
    // 交換表面以可由 GDI 直接取用的 DIB 保存像素。點陣繪製共用既有 Metal 路徑。
    if(data_exchange)caps&=~(DDSCAPS_VIDEOMEMORY|DDSCAPS_LOCALVIDMEM);
    else if(!(caps&DDSCAPS_SYSTEMMEMORY))caps|=DDSCAPS_VIDEOMEMORY|DDSCAPS_LOCALVIDMEM;
    if(primary)caps|=DDSCAPS_VISIBLE|(backs?DDSCAPS_FRONTBUFFER:0);
    DrawSurface *surface=NULL;
    HRESULT hr=dd_make_surface(device,width,height,caps,format,&surface);
    if(FAILED(hr))return hr;
    DrawSurface *tail=surface;
    for(DWORD i=0;i<backs;++i){
        const DWORD back_caps=(caps&~(DDSCAPS_PRIMARYSURFACE|DDSCAPS_VISIBLE|DDSCAPS_FRONTBUFFER))|DDSCAPS_BACKBUFFER;
        hr=dd_make_surface(device,width,height,back_caps,format,&tail->back);
        if(FAILED(hr)){dd_surface_release(&surface->views[0]);return hr;}
        tail->back->front=surface;
        tail=tail->back;
    }
    if(primary){
        AcquireSRWLockExclusive(&draw_registry_lock);
        BOOL exists=device->primary!=NULL;
        if(!exists)device->primary=surface;
        ReleaseSRWLockExclusive(&draw_registry_lock);
        if(exists){dd_surface_release(&surface->views[0]);return DDERR_PRIMARYSURFACEALREADYEXISTS;}
    }
    *output=&surface->views[dd_created_surface_version(view->version)];
    return DD_OK;
}

static BOOL dd_valid_rect(const RECT *r){
    const int64_t w=(int64_t)r->right-r->left,h=(int64_t)r->bottom-r->top;
    return w>0 && h>0 && w<=INT32_MAX && h<=INT32_MAX;
}
static HRESULT dd_present(const DrawSurface *surface){
    if(!(surface->caps&DDSCAPS_PRIMARYSURFACE))return DD_OK;
    HWND window=surface->device->window;
    if(surface->clipper){
        HWND clipped=NULL;
        if(SUCCEEDED(IDirectDrawClipper_GetHWnd(surface->clipper,&clipped)) && clipped)window=clipped;
    }
    HDC dc=GetDC(window);
    if(!dc)return window?DDERR_INVALIDOBJECT:DDERR_GENERIC;
    RECT client={0,0,(LONG)surface->width,(LONG)surface->height};
    BOOL drawn=FALSE;
    if((!window || GetClientRect(window,&client)) && dd_valid_rect(&client)){
        const int width=client.right-client.left,height=client.bottom-client.top;
        drawn=StretchBlt(dc,client.left,client.top,width,height,surface->image.dc,0,0,surface->width,surface->height,SRCCOPY);
    }
    ReleaseDC(window,dc);
    return drawn?DD_OK:DDERR_GENERIC;
}
static unsigned dd_component(DWORD value,DWORD mask){
    const unsigned shift=(unsigned)__builtin_ctz(mask),maximum=mask>>shift;
    return (((value&mask)>>shift)*255U+maximum/2)/maximum;
}
static COLORREF dd_color(const DrawSurface *surface,DWORD value){
    const DDPIXELFORMAT *p=&surface->format;
    return RGB(dd_component(value,p->dwRBitMask),dd_component(value,p->dwGBitMask),dd_component(value,p->dwBBitMask));
}
static HRESULT dd_clip(const DrawSurface *surface,HRGN *out){
    *out=NULL;
    if(!surface->clipper)return DD_OK;
    DWORD bytes=0;
    HRESULT hr=IDirectDrawClipper_GetClipList(surface->clipper,NULL,NULL,&bytes);
    if(hr==DDERR_NOCLIPLIST)return DD_OK;
    if(FAILED(hr))return hr;
    RGNDATA *data=HeapAlloc(GetProcessHeap(),0,bytes);
    if(!data)return DDERR_OUTOFMEMORY;
    hr=IDirectDrawClipper_GetClipList(surface->clipper,NULL,data,&bytes);
    if(SUCCEEDED(hr)){
        *out=ExtCreateRegion(NULL,bytes,data);
        if(!*out)hr=DDERR_GENERIC;
        else{
            HWND window=NULL;
            IDirectDrawClipper_GetHWnd(surface->clipper,&window);
            if(window){
                POINT origin={0,0};
                if(!ClientToScreen(window,&origin) || OffsetRgn(*out,-origin.x,-origin.y)==ERROR)hr=DDERR_GENERIC;
            }
        }
    }
    HeapFree(GetProcessHeap(),0,data);
    if(FAILED(hr) && *out){DeleteObject(*out);*out=NULL;}
    return hr;
}
static HRESULT WINAPI dd_blt(DrawView *view,const RECT *destination,DrawView *other,const RECT *source,DWORD flags,const DDBLTFX *fx){
    DrawSurface *surface=view->object,*input=dd_surface(other);
    const DWORD accepted=DDBLT_WAIT|DDBLT_DONOTWAIT|DDBLT_ASYNC|DDBLT_COLORFILL|DDBLT_KEYSRC|DDBLT_KEYSRCOVERRIDE|DDBLT_ROP;
    const BOOL fill=(flags&DDBLT_COLORFILL)!=0,keyed=(flags&(DDBLT_KEYSRC|DDBLT_KEYSRCOVERRIDE))!=0;
    if((flags&~accepted) || (fill && (other || keyed || (flags&DDBLT_ROP))) ||
       ((flags&DDBLT_KEYSRC) && (flags&DDBLT_KEYSRCOVERRIDE)) || (keyed && (flags&DDBLT_ROP)))return DDERR_UNSUPPORTED;
    if((flags&(DDBLT_COLORFILL|DDBLT_KEYSRCOVERRIDE|DDBLT_ROP)) && (!fx || fx->dwSize!=sizeof(*fx)))return DDERR_INVALIDPARAMS;
    if(!fill && (!input || input->device!=surface->device))return DDERR_INVALIDOBJECT;
    if(dd_lost(surface) || (input && dd_lost(input)))return DDERR_SURFACELOST;
    if(dd_busy(surface) || (input && dd_busy(input)))return DDERR_SURFACEBUSY;
    const RECT dst=destination?*destination:(RECT){0,0,(LONG)surface->width,(LONG)surface->height};
    if(!dd_valid_rect(&dst))return DDERR_INVALIDRECT;
    RECT src={0};
    if(input){
        src=source?*source:(RECT){0,0,(LONG)input->width,(LONG)input->height};
        if(!dd_valid_rect(&src) || src.left<0 || src.top<0 || src.right>(LONG)input->width || src.bottom>(LONG)input->height)return DDERR_INVALIDRECT;
    }
    HRGN clip=NULL;
    HRESULT hr=dd_clip(surface,&clip);
    if(FAILED(hr))return hr;
    const HDC dc=surface->image.dc;
    if(clip && SelectClipRgn(dc,clip)==ERROR){DeleteObject(clip);return DDERR_GENERIC;}
    if(fill){
        HBRUSH brush=CreateSolidBrush(dd_color(surface,fx->dwFillColor));
        if(!brush)hr=DDERR_OUTOFMEMORY;
        else{
            if(!FillRect(dc,&dst,brush))hr=DDERR_GENERIC;
            DeleteObject(brush);
        }
    }else if(keyed){
        const DDCOLORKEY key=(flags&DDBLT_KEYSRCOVERRIDE)?fx->ddckSrcColorkey:input->source_key;
        if(!(flags&DDBLT_KEYSRCOVERRIDE) && !input->has_key)hr=DDERR_NOCOLORKEY;
        else if(key.dwColorSpaceLowValue!=key.dwColorSpaceHighValue)hr=DDERR_UNSUPPORTED;
        else if(!TransparentBlt(dc,dst.left,dst.top,dst.right-dst.left,dst.bottom-dst.top,input->image.dc,
            src.left,src.top,src.right-src.left,src.bottom-src.top,dd_color(input,key.dwColorSpaceLowValue)))hr=DDERR_GENERIC;
    }else{
        const DWORD rop=(flags&DDBLT_ROP)?fx->dwROP:SRCCOPY;
        if(!StretchBlt(dc,dst.left,dst.top,dst.right-dst.left,dst.bottom-dst.top,input->image.dc,
                       src.left,src.top,src.right-src.left,src.bottom-src.top,rop))hr=DDERR_GENERIC;
    }
    if(clip){SelectClipRgn(dc,NULL);DeleteObject(clip);}
    return SUCCEEDED(hr)?dd_present(surface):hr;
}
static HRESULT WINAPI dd_blt_fast(DrawView *view,DWORD x,DWORD y,DrawView *other,const RECT *source,DWORD flags){
    DrawSurface *input=dd_surface(other);
    if(!input)return DDERR_INVALIDOBJECT;
    if(flags&~(DDBLTFAST_SRCCOLORKEY|DDBLTFAST_WAIT|DDBLTFAST_DONOTWAIT))return DDERR_UNSUPPORTED;
    const RECT src=source?*source:(RECT){0,0,(LONG)input->width,(LONG)input->height};
    if(!dd_valid_rect(&src))return DDERR_INVALIDRECT;
    const int64_t right=(int64_t)x+src.right-src.left,bottom=(int64_t)y+src.bottom-src.top;
    if(right>INT32_MAX || bottom>INT32_MAX)return DDERR_INVALIDRECT;
    const RECT dst={(LONG)x,(LONG)y,(LONG)right,(LONG)bottom};
    return dd_blt(view,&dst,other,&src,(flags&DDBLTFAST_SRCCOLORKEY)?DDBLT_KEYSRC:0,NULL);
}
static HRESULT WINAPI dd_flip(DrawView *view,DrawView *override,DWORD flags){
    DrawSurface *front=view->object;
    if(!front->back || front->front)return DDERR_NOTFLIPPABLE;
    if(flags&~(DDFLIP_WAIT|DDFLIP_DONOTWAIT))return DDERR_UNSUPPORTED;
    DrawSurface *target=override?dd_surface(override):front->back;
    if(!target)return DDERR_INVALIDOBJECT;
    BOOL attached=FALSE;
    for(DrawSurface *s=front;s;s=s->back){
        if(dd_lost(s))return DDERR_SURFACELOST;
        if(dd_busy(s))return DDERR_SURFACEBUSY;
        if(s==target && s!=front)attached=TRUE;
    }
    if(!attached)return DDERR_INVALIDPARAMS;
    DrawImage saved=front->image;
    if(override){front->image=target->image;target->image=saved;}
    else{
        DrawSurface *tail=front;
        while(tail->back){tail->image=tail->back->image;tail=tail->back;}
        tail->image=saved;
    }
    const HRESULT hr=dd_present(front);
    if(FAILED(hr)){
        if(override){target->image=front->image;front->image=saved;}
        else{
            DrawImage previous=front->image;front->image=saved;
            for(DrawSurface *s=front->back;s;s=s->back){DrawImage next=s->image;s->image=previous;previous=next;}
        }
    }
    return hr;
}
static HRESULT WINAPI dd_get_attached(DrawView *view,const DDSCAPS *caps,void **output){
    if(!output || !caps || !caps->dwCaps)return DDERR_INVALIDPARAMS;
    *output=NULL;
    DrawSurface *surface=view->object;
    AcquireSRWLockShared(&draw_registry_lock);
    DrawSurface *attached=(caps->dwCaps&DDSCAPS_FRONTBUFFER)?surface->front:surface->back;
    if(attached && (attached->caps&caps->dwCaps)==caps->dwCaps){
        dd_surface_add(&attached->views[0]);
        *output=&attached->views[dd_surface_version(view->version)];
    }
    ReleaseSRWLockShared(&draw_registry_lock);
    return *output?DD_OK:DDERR_NOTFOUND;
}
static HRESULT WINAPI dd_surface_caps(DrawView *view,DDSCAPS *caps){
    if(!caps)return DDERR_INVALIDPARAMS;
    dd_zero(caps,view->version>=4?sizeof(DDSCAPS2):sizeof(DDSCAPS));
    caps->dwCaps=((DrawSurface *)view->object)->caps;
    return DD_OK;
}
static HRESULT WINAPI dd_surface_desc(DrawView *view,void *output){
    DrawSurface *surface=view->object;
    return dd_describe(view->version,output,surface->width,surface->height,surface->caps,surface->format,surface->image.pitch,NULL,0,dd_back_count(surface));
}
static HRESULT WINAPI dd_pixel_format(DrawView *view,DDPIXELFORMAT *output){
    if(!output || output->dwSize!=sizeof(*output))return DDERR_INVALIDPARAMS;
    *output=((DrawSurface *)view->object)->format;
    return DD_OK;
}
static HRESULT WINAPI dd_lock(DrawView *view,const RECT *rect,void *output,DWORD flags,HANDLE event){
    DrawSurface *surface=view->object;
    if(event || (flags&~(DDLOCK_WAIT|DDLOCK_DONOTWAIT|DDLOCK_READONLY|DDLOCK_WRITEONLY|DDLOCK_NOSYSLOCK)) ||
       ((flags&DDLOCK_READONLY) && (flags&DDLOCK_WRITEONLY)))return DDERR_INVALIDPARAMS;
    if(dd_lost(surface))return DDERR_SURFACELOST;
    if(dd_busy(surface))return DDERR_SURFACEBUSY;
    const RECT area=rect?*rect:(RECT){0,0,(LONG)surface->width,(LONG)surface->height};
    if(!dd_valid_rect(&area) || area.left<0 || area.top<0 || area.right>(LONG)surface->width || area.bottom>(LONG)surface->height)
        return DDERR_INVALIDRECT;
    BYTE *bits=surface->image.bits+(SIZE_T)area.top*surface->image.pitch+(SIZE_T)area.left*(surface->format.dwRGBBitCount/8);
    HRESULT hr=dd_describe(view->version,output,area.right-area.left,area.bottom-area.top,surface->caps,
                           surface->format,surface->image.pitch,bits,0,dd_back_count(surface));
    if(SUCCEEDED(hr)){GdiFlush();surface->locked_address=bits;surface->lock_rect=area;surface->lock_read_only=(flags&DDLOCK_READONLY)!=0;}
    return hr;
}
static HRESULT WINAPI dd_unlock(DrawView *view,const void *where){
    DrawSurface *surface=view->object;
    if(!surface->locked_address)return DDERR_NOTLOCKED;
    if(where && (view->version<4?where!=surface->locked_address:__builtin_memcmp(where,&surface->lock_rect,sizeof(RECT))!=0))
        return DDERR_INVALIDRECT;
    surface->locked_address=NULL;
    return surface->lock_read_only?DD_OK:dd_present(surface);
}
static HRESULT WINAPI dd_get_dc(DrawView *view,HDC *output){
    if(!output)return DDERR_INVALIDPARAMS;
    DrawSurface *surface=view->object;
    *output=NULL;
    if(dd_lost(surface))return DDERR_SURFACELOST;
    if(surface->dc_acquired && !(surface->caps&DDSCAPS_OWNDC))return DDERR_DCALREADYCREATED;
    if(surface->locked_address)return DDERR_SURFACEBUSY;
    surface->dc_acquired=TRUE;
    *output=surface->image.dc;
    return DD_OK;
}
static HRESULT WINAPI dd_release_dc(DrawView *view,HDC dc){
    DrawSurface *surface=view->object;
    if(!surface->dc_acquired || dc!=surface->image.dc)return DDERR_NODC;
    GdiFlush();
    if(!(surface->caps&DDSCAPS_OWNDC))surface->dc_acquired=FALSE;
    return dd_present(surface);
}
static DrawSurface *dd_find_dc(const DrawDevice *device,HDC dc){
    DrawSurface *found=NULL;
    AcquireSRWLockShared(&draw_registry_lock);
    for(DrawSurface *surface=draw_surfaces;surface;surface=surface->next){
        if((!device || surface->device==device) && surface->dc_acquired && dc==surface->image.dc){
            dd_surface_add(&surface->views[0]);
            found=surface;
            break;
        }
    }
    ReleaseSRWLockShared(&draw_registry_lock);
    return found;
}
static HRESULT WINAPI dd_from_dc(DrawView *view,HDC dc,void **output){
    if(!output)return DDERR_INVALIDPARAMS;
    *output=NULL;
    DrawDevice *device=view->object;
    if(!device->initialized)return DDERR_NOTINITIALIZED;
    DrawSurface *surface=dd_find_dc(device,dc);
    if(!surface)return DDERR_NOTFOUND;
    *output=&surface->views[dd_created_surface_version(view->version)];
    return DD_OK;
}
HRESULT WINAPI GetSurfaceFromDC(HDC dc,IDirectDrawSurface **output,HDC *display_dc){
    if(!output)return E_INVALIDARG;
    *output=NULL;
    if(!display_dc)return E_INVALIDARG;
    *display_dc=NULL;
    DrawSurface *surface=dd_find_dc(NULL,dc);
    if(!surface)return DDERR_NOTFOUND;

    // 顯示 DC 由裝置持有，呼叫端借用；表面的記憶體 DC 仍由 ReleaseDC 配對。
    DrawDevice *device=surface->device;
    PVOID volatile *slot=(PVOID volatile *)&device->display_dc;
    HDC display=InterlockedCompareExchangePointer(slot,NULL,NULL);
    if(!display){
        HDC created=CreateDCW(L"DISPLAY",NULL,NULL,NULL);
        if(!created){dd_surface_release(&surface->views[0]);return DDERR_OUTOFMEMORY;}
        display=InterlockedCompareExchangePointer(slot,created,NULL);
        if(display)DeleteDC(created);
        else display=created;
    }
    *output=(IDirectDrawSurface *)&surface->views[0];
    *display_dc=display;
    return DD_OK;
}
static HRESULT WINAPI dd_get_clip(DrawView *view,IDirectDrawClipper **output){
    if(!output)return DDERR_INVALIDPARAMS;
    *output=((DrawSurface *)view->object)->clipper;
    if(!*output)return DDERR_NOCLIPPERATTACHED;
    IDirectDrawClipper_AddRef(*output);
    return DD_OK;
}
static HRESULT WINAPI dd_set_clip(DrawView *view,IDirectDrawClipper *clipper){
    DrawSurface *surface=view->object;
    if(clipper)IDirectDrawClipper_AddRef(clipper);
    if(surface->clipper)IDirectDrawClipper_Release(surface->clipper);
    surface->clipper=clipper;
    return DD_OK;
}
static HRESULT WINAPI dd_set_key(DrawView *view,DWORD flags,const DDCOLORKEY *key){
    DrawSurface *surface=view->object;
    if(flags!=DDCKEY_SRCBLT)return DDERR_UNSUPPORTED;
    if(key && key->dwColorSpaceLowValue!=key->dwColorSpaceHighValue)return DDERR_UNSUPPORTED;
    if(key)surface->source_key=*key;
    surface->has_key=key!=NULL;
    return DD_OK;
}
static HRESULT WINAPI dd_get_key(DrawView *view,DWORD flags,DDCOLORKEY *key){
    DrawSurface *surface=view->object;
    if(!key)return DDERR_INVALIDPARAMS;
    if(flags!=DDCKEY_SRCBLT)return DDERR_UNSUPPORTED;
    if(!surface->has_key)return DDERR_NOCOLORKEY;
    *key=surface->source_key;
    return DD_OK;
}
static HRESULT WINAPI dd_is_lost(DrawView *view){return dd_lost(view->object)?DDERR_SURFACELOST:DD_OK;}
static HRESULT WINAPI dd_blt_status(DrawView *view,DWORD flags){
    if(flags!=DDGBS_CANBLT && flags!=DDGBS_ISBLTDONE)return DDERR_INVALIDPARAMS;
    return dd_busy(view->object)?DDERR_WASSTILLDRAWING:dd_is_lost(view);
}
static HRESULT WINAPI dd_flip_status(DrawView *view,DWORD flags){
    if(flags!=DDGFS_CANFLIP && flags!=DDGFS_ISFLIPDONE)return DDERR_INVALIDPARAMS;
    return dd_busy(view->object)?DDERR_WASSTILLDRAWING:dd_is_lost(view);
}
static HRESULT WINAPI dd_device_of_surface(DrawView *view,void **output){
    if(!output)return DDERR_INVALIDPARAMS;
    DrawDevice *device=((DrawSurface *)view->object)->device;
    DrawView *device_view=&device->views[dd_device_version(device,view->version)];
    dd_device_add(device_view);*output=device_view;
    return DD_OK;
}
static HRESULT WINAPI dd_new_clipper(DrawView *view,DWORD flags,IDirectDrawClipper **output,IUnknown *outer){
    if(!((DrawDevice *)view->object)->initialized)return DDERR_NOTINITIALIZED;
    return DirectDrawCreateClipper(flags,output,outer);
}
static HRESULT dd_validate_adapter(const GUID *adapter){
    if((ULONG_PTR)adapter==DDCREATE_EMULATIONONLY)return DDERR_NOEMULATION;
    if(adapter && (ULONG_PTR)adapter!=DDCREATE_HARDWAREONLY && !dd_guid(adapter,&primary_draw_guid))return DDERR_INVALIDDIRECTDRAWGUID;
    return DD_OK;
}
static HRESULT WINAPI dd_initialize(DrawView *view,const GUID *adapter){
    DrawDevice *device=view->object;
    if(device->initialized)return DDERR_ALREADYINITIALIZED;
    const HRESULT hr=dd_validate_adapter(adapter);
    if(SUCCEEDED(hr))device->initialized=TRUE;
    return hr;
}
static HRESULT WINAPI dd_surface_initialize(DrawView *view,const void *device,const void *desc){
    (void)view;(void)device;(void)desc;
    return DDERR_ALREADYINITIALIZED;
}
static HRESULT WINAPI dd_cooperative(DrawView *view,HWND window,DWORD flags){
    DrawDevice *device=view->object;
    if(!device->initialized)return DDERR_NOTINITIALIZED;
    const DWORD accepted=DDSCL_NORMAL|DDSCL_EXCLUSIVE|DDSCL_FULLSCREEN|DDSCL_ALLOWREBOOT|DDSCL_NOWINDOWCHANGES|
        DDSCL_FPUSETUP|DDSCL_FPUPRESERVE;
    if(flags&~accepted)return DDERR_UNSUPPORTED;
    const BOOL full=(flags&DDSCL_EXCLUSIVE)!=0;
    if(full==((flags&DDSCL_NORMAL)!=0) || full!=((flags&DDSCL_FULLSCREEN)!=0) || (full && !window))return DDERR_INVALIDPARAMS;
    if(window){
        DWORD owner=0;
        if(!GetWindowThreadProcessId(window,&owner) || owner!=GetCurrentProcessId())return DDERR_INVALIDPARAMS;
    }
    if(!full && device->mode_changed){
        const HRESULT hr=dd_restore_mode(device);
        if(FAILED(hr))return hr;
    }
    AcquireSRWLockExclusive(&draw_registry_lock);
    HRESULT hr=DD_OK;
    if(full && draw_exclusive && draw_exclusive!=device)hr=DDERR_EXCLUSIVEMODEALREADYSET;
    else{
        if(full)draw_exclusive=device;
        else if(draw_exclusive==device)draw_exclusive=NULL;
        device->window=window;device->cooperative=flags;
    }
    ReleaseSRWLockExclusive(&draw_registry_lock);
    return hr;
}
static HRESULT WINAPI dd_mode(DrawView *view,DWORD width,DWORD height,DWORD bits,DWORD refresh,DWORD flags){
    DrawDevice *device=view->object;
    if(!device->initialized)return DDERR_NOTINITIALIZED;
    if(!(device->cooperative&DDSCL_EXCLUSIVE))return DDERR_NOEXCLUSIVEMODE;
    if(flags || !width || !height)return DDERR_INVALIDPARAMS;
    if(bits!=16 && bits!=24 && bits!=32)return DDERR_UNSUPPORTEDMODE;
    if(!device->mode_changed && !dd_current_mode(&device->saved_mode))return DDERR_GENERIC;
    DEVMODEW mode;
    dd_zero(&mode,sizeof(mode));mode.dmSize=sizeof(mode);
    mode.dmFields=DM_PELSWIDTH|DM_PELSHEIGHT|DM_BITSPERPEL|(refresh?DM_DISPLAYFREQUENCY:0);
    mode.dmPelsWidth=width;mode.dmPelsHeight=height;mode.dmBitsPerPel=bits;mode.dmDisplayFrequency=refresh;
    if(ChangeDisplaySettingsW(&mode,0)!=DISP_CHANGE_SUCCESSFUL)return DDERR_UNSUPPORTEDMODE;
    device->mode_changed=TRUE;
    ++device->generation;
    return DD_OK;
}
static HRESULT WINAPI dd_mode_v1(DrawView *view,DWORD width,DWORD height,DWORD bits){return dd_mode(view,width,height,bits,0,0);}
static HRESULT WINAPI dd_restore_display(DrawView *view){
    DrawDevice *device=view->object;
    return device->initialized?dd_restore_mode(device):DDERR_NOTINITIALIZED;
}
static HRESULT WINAPI dd_display_mode(DrawView *view,void *output){
    if(!((DrawDevice *)view->object)->initialized)return DDERR_NOTINITIALIZED;
    DEVMODEW mode;
    if(!dd_current_mode(&mode))return DDERR_GENERIC;
    return dd_describe(view->version,output,mode.dmPelsWidth,mode.dmPelsHeight,0,dd_rgb(mode.dmBitsPerPel),0,NULL,mode.dmDisplayFrequency,0);
}
typedef HRESULT (CALLBACK *DrawEnumMode)(void*,void*);
static HRESULT WINAPI dd_enum_modes(DrawView *view,DWORD flags,const DDSURFACEDESC *filter,void *context,DrawEnumMode callback){
    if(!((DrawDevice *)view->object)->initialized)return DDERR_NOTINITIALIZED;
    if(!callback || (flags&~DDEDM_REFRESHRATES) || (filter && filter->dwSize!=dd_desc_size(view->version)))return DDERR_INVALIDPARAMS;
    DWORD previous_width=0,previous_height=0,previous_depth=0;
    DEVMODEW mode;
    dd_zero(&mode,sizeof(mode));mode.dmSize=sizeof(mode);
    for(DWORD n=0;EnumDisplaySettingsW(NULL,n,&mode);++n){
        if(mode.dmBitsPerPel!=16 && mode.dmBitsPerPel!=24 && mode.dmBitsPerPel!=32)continue;
        if(filter && (((filter->dwFlags&DDSD_WIDTH) && filter->dwWidth!=mode.dmPelsWidth) ||
            ((filter->dwFlags&DDSD_HEIGHT) && filter->dwHeight!=mode.dmPelsHeight) ||
            ((filter->dwFlags&DDSD_PIXELFORMAT) && filter->ddpfPixelFormat.dwRGBBitCount!=mode.dmBitsPerPel) ||
            ((filter->dwFlags&DDSD_REFRESHRATE) && filter->dwRefreshRate!=mode.dmDisplayFrequency)))continue;
        if(!(flags&DDEDM_REFRESHRATES) && previous_width==mode.dmPelsWidth && previous_height==mode.dmPelsHeight && previous_depth==mode.dmBitsPerPel)continue;
        previous_width=mode.dmPelsWidth;previous_height=mode.dmPelsHeight;previous_depth=mode.dmBitsPerPel;
        DDSURFACEDESC2 desc;
        desc.dwSize=(DWORD)dd_desc_size(view->version);
        HRESULT hr=dd_describe(view->version,&desc,mode.dmPelsWidth,mode.dmPelsHeight,0,dd_rgb(mode.dmBitsPerPel),0,NULL,
                               (flags&DDEDM_REFRESHRATES)?mode.dmDisplayFrequency:0,0);
        if(FAILED(hr))return hr;
        if(callback(&desc,context)!=DDENUMRET_OK)break;
    }
    return DD_OK;
}
static HRESULT WINAPI dd_frequency(DrawView *view,DWORD *output){
    if(!((DrawDevice *)view->object)->initialized)return DDERR_NOTINITIALIZED;
    DEVMODEW mode;
    if(!output)return DDERR_INVALIDPARAMS;
    if(!dd_current_mode(&mode) || !mode.dmDisplayFrequency)return DDERR_GENERIC;
    *output=mode.dmDisplayFrequency;
    return DD_OK;
}
static HRESULT WINAPI dd_caps(DrawView *view,DDCAPS *hardware,DDCAPS *software){
    if(!((DrawDevice *)view->object)->initialized)return DDERR_NOTINITIALIZED;
    if(!hardware && !software)return DDERR_INVALIDPARAMS;
    DDCAPS *items[]={hardware,software};
    for(unsigned i=0;i<2;++i)if(items[i] && (items[i]->dwSize<sizeof(DWORD)*2 || items[i]->dwSize>sizeof(DDCAPS)))return DDERR_INVALIDPARAMS;
    for(unsigned i=0;i<2;++i){
        DDCAPS *caps=items[i];
        if(!caps)continue;
        const DWORD size=caps->dwSize;
        dd_zero(caps,size);caps->dwSize=size;
        if(!i){
            caps->dwCaps=DDCAPS_BLT|DDCAPS_BLTSTRETCH|DDCAPS_BLTCOLORFILL|DDCAPS_COLORKEY;
            if(size>=offsetof(DDCAPS,dwCKeyCaps)+sizeof(DWORD))caps->dwCKeyCaps=DDCKEYCAPS_SRCBLT;
            if(size>=offsetof(DDCAPS,ddsCaps)+sizeof(DDSCAPS2))
                caps->ddsCaps.dwCaps=DDSCAPS_PRIMARYSURFACE|DDSCAPS_OFFSCREENPLAIN|DDSCAPS_FLIP|DDSCAPS_COMPLEX|DDSCAPS_VIDEOMEMORY|DDSCAPS_SYSTEMMEMORY;
        }
    }
    return DD_OK;
}
static HRESULT WINAPI dd_fourcc(DrawView *view,DWORD *count,DWORD *codes){
    (void)codes;
    if(!((DrawDevice *)view->object)->initialized)return DDERR_NOTINITIALIZED;
    if(!count)return DDERR_INVALIDPARAMS;
    *count=0;
    return DD_OK;
}
static HRESULT WINAPI dd_gdi_surface(DrawView *view,void **output){
    if(!output)return DDERR_INVALIDPARAMS;
    *output=NULL;
    DrawDevice *device=view->object;
    if(!device->initialized)return DDERR_NOTINITIALIZED;
    AcquireSRWLockShared(&draw_registry_lock);
    DrawSurface *surface=device->primary;
    if(surface){
        dd_surface_add(&surface->views[0]);
        *output=&surface->views[dd_created_surface_version(view->version)];
    }
    ReleaseSRWLockShared(&draw_registry_lock);
    return *output?DD_OK:DDERR_NOTFOUND;
}
static HRESULT WINAPI dd_test_cooperative(DrawView *view){
    DrawDevice *device=view->object;
    if(!device->initialized)return DDERR_NOTINITIALIZED;
    if(!device->cooperative)return DDERR_NOCOOPERATIVELEVELSET;
    return device->window && !IsWindow(device->window)?DDERR_INVALIDOBJECT:DD_OK;
}
static HRESULT WINAPI dd_restore_surface(DrawView *view){
    DrawSurface *surface=view->object;
    if(!dd_lost(surface))return DD_OK;
    if(surface->front)return DDERR_IMPLICITLYCREATED;
    DEVMODEW mode;
    if(!dd_current_mode(&mode))return DDERR_GENERIC;
    DDPIXELFORMAT format=dd_rgb(mode.dmBitsPerPel);
    if(!dd_format_supported(&format))return DDERR_UNSUPPORTEDMODE;
    DrawImage images[17];
    unsigned total=0;
    for(DrawSurface *at=surface;at;at=at->back){
        HRESULT hr=dd_busy(at)?DDERR_SURFACEBUSY:dd_image(&images[total],mode.dmPelsWidth,mode.dmPelsHeight,&format);
        if(FAILED(hr)){
            while(total)dd_drop_image(&images[--total]);
            return hr;
        }
        ++total;
    }
    total=0;
    for(DrawSurface *at=surface;at;at=at->back){
        dd_drop_image(&at->image);at->image=images[total++];
        at->width=mode.dmPelsWidth;at->height=mode.dmPelsHeight;at->format=format;at->generation=at->device->generation;
    }
    return DD_OK;
}
static HRESULT WINAPI dd_restore_all(DrawView *view){
    DrawView *primary=NULL;
    HRESULT hr=dd_gdi_surface(view,(void **)&primary);
    if(hr==DDERR_NOTFOUND)return DD_OK;
    if(FAILED(hr))return hr;
    hr=dd_restore_surface(primary);
    dd_surface_release(primary);
    return hr;
}

// 各代 COM 介面規格定義的呼叫槽及參數數量須保留，包含後端尚未提供的操作。
static HRESULT WINAPI dd_unsup0(DrawView *a){(void)a;return DDERR_UNSUPPORTED;}
static HRESULT WINAPI dd_unsup1(DrawView *a,ULONG_PTR b){(void)b;return dd_unsup0(a);}
static HRESULT WINAPI dd_unsup2(DrawView *a,ULONG_PTR b,ULONG_PTR c){(void)c;return dd_unsup1(a,b);}
static HRESULT WINAPI dd_unsup3(DrawView *a,ULONG_PTR b,ULONG_PTR c,ULONG_PTR d){(void)d;return dd_unsup2(a,b,c);}
static HRESULT WINAPI dd_unsup4(DrawView *a,ULONG_PTR b,ULONG_PTR c,ULONG_PTR d,ULONG_PTR e){(void)e;return dd_unsup3(a,b,c,d);}
static HRESULT WINAPI dd_unsup5(DrawView *a,ULONG_PTR b,ULONG_PTR c,ULONG_PTR d,ULONG_PTR e,ULONG_PTR f){(void)f;return dd_unsup4(a,b,c,d,e);}
#define DD_METHOD(fn) (FARPROC)(void*)(fn)
#define DD_BASE(set_mode) \
    DD_METHOD(dd_device_query),DD_METHOD(dd_device_add),DD_METHOD(dd_device_release), \
    DD_METHOD(dd_unsup0),DD_METHOD(dd_new_clipper),DD_METHOD(dd_unsup4),DD_METHOD(dd_create_surface), \
    DD_METHOD(dd_unsup2),DD_METHOD(dd_enum_modes),DD_METHOD(dd_unsup4),DD_METHOD(dd_unsup0), \
    DD_METHOD(dd_caps),DD_METHOD(dd_display_mode),DD_METHOD(dd_fourcc),DD_METHOD(dd_gdi_surface), \
    DD_METHOD(dd_frequency),DD_METHOD(dd_unsup1),DD_METHOD(dd_unsup1),DD_METHOD(dd_initialize), \
    DD_METHOD(dd_restore_display),DD_METHOD(dd_cooperative),DD_METHOD(set_mode),DD_METHOD(dd_unsup2)
static const FARPROC draw_v1[]={DD_BASE(dd_mode_v1)};
static const FARPROC draw_v3[]={DD_BASE(dd_mode),DD_METHOD(dd_unsup3),DD_METHOD(dd_from_dc)};
static const FARPROC draw_later[]={DD_BASE(dd_mode),DD_METHOD(dd_unsup3),DD_METHOD(dd_from_dc),
    DD_METHOD(dd_restore_all),DD_METHOD(dd_test_cooperative),DD_METHOD(dd_unsup2),DD_METHOD(dd_unsup3),DD_METHOD(dd_unsup2)};
static const FARPROC surface_methods[]={
    DD_METHOD(dd_surface_query),DD_METHOD(dd_surface_add),DD_METHOD(dd_surface_release),
    DD_METHOD(dd_unsup1),DD_METHOD(dd_unsup1),DD_METHOD(dd_blt),DD_METHOD(dd_unsup3),DD_METHOD(dd_blt_fast),
    DD_METHOD(dd_unsup2),DD_METHOD(dd_unsup2),DD_METHOD(dd_unsup3),DD_METHOD(dd_flip),DD_METHOD(dd_get_attached),
    DD_METHOD(dd_blt_status),DD_METHOD(dd_surface_caps),DD_METHOD(dd_get_clip),DD_METHOD(dd_get_key),DD_METHOD(dd_get_dc),
    DD_METHOD(dd_flip_status),DD_METHOD(dd_unsup2),DD_METHOD(dd_unsup1),DD_METHOD(dd_pixel_format),DD_METHOD(dd_surface_desc),
    DD_METHOD(dd_surface_initialize),DD_METHOD(dd_is_lost),DD_METHOD(dd_lock),DD_METHOD(dd_release_dc),DD_METHOD(dd_restore_surface),
    DD_METHOD(dd_set_clip),DD_METHOD(dd_set_key),DD_METHOD(dd_unsup2),DD_METHOD(dd_unsup1),DD_METHOD(dd_unlock),
    DD_METHOD(dd_unsup5),DD_METHOD(dd_unsup1),DD_METHOD(dd_unsup2),DD_METHOD(dd_device_of_surface),DD_METHOD(dd_unsup1),
    DD_METHOD(dd_unsup1),DD_METHOD(dd_unsup2),DD_METHOD(dd_unsup4),DD_METHOD(dd_unsup3),DD_METHOD(dd_unsup1),
    DD_METHOD(dd_unsup1),DD_METHOD(dd_unsup0),DD_METHOD(dd_unsup1),DD_METHOD(dd_unsup1),DD_METHOD(dd_unsup1),DD_METHOD(dd_unsup1),
};
_Static_assert(sizeof(draw_v1)==sizeof(IDirectDrawVtbl) && sizeof(draw_later)==sizeof(IDirectDraw7Vtbl),"DirectDraw vtable ABI");
_Static_assert(sizeof(draw_v3)==sizeof(IDirectDraw3Vtbl),"DirectDraw3 vtable ABI");
_Static_assert(sizeof(surface_methods)==sizeof(IDirectDrawSurface7Vtbl),"DirectDrawSurface vtable ABI");
#undef DD_BASE
#undef DD_METHOD

static HRESULT dd_create(const GUID *adapter,unsigned version,void **output,IUnknown *outer,BOOL initialized){
    if(!output)return DDERR_INVALIDPARAMS;
    *output=NULL;
    if(outer)return CLASS_E_NOAGGREGATION;
    HRESULT hr=dd_validate_adapter(adapter);
    if(FAILED(hr))return hr;
    DrawDevice *device=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(*device));
    if(!device)return DDERR_OUTOFMEMORY;
    device->refs=1;
    device->initialized=initialized;
    device->extended=version==draw_v3_index;
    if(device->extended)InterlockedIncrement(&ddrawex_objects);
    for(unsigned i=0;i<draw_view_count;++i)
        device->views[i]=(DrawView){i==0?draw_v1:i==draw_v3_index?draw_v3:draw_later,device,draw_versions[i]};
    InterlockedIncrement(&ddraw_objects);
    *output=&device->views[version];
    return DD_OK;
}
HRESULT WINAPI DirectDrawCreate(GUID *adapter,IDirectDraw **output,IUnknown *outer){
    return dd_create(adapter,0,(void**)output,outer,TRUE);
}
HRESULT WINAPI DirectDrawCreateEx(GUID *adapter,void **output,REFIID iid,IUnknown *outer){
    if(!dd_guid(iid,&IID_IDirectDraw7)){if(output)*output=NULL;return DDERR_INVALIDPARAMS;}
    return dd_create(adapter,3,output,outer,TRUE);
}

static const GUID clsid_draw_factory={0x4fd2a832,0x86c8,0x11d0,{0x8f,0xca,0,0xc0,0x4f,0xd9,0x18,0x9d}};
static const IID iid_draw_factory={0x4fd2a833,0x86c8,0x11d0,{0x8f,0xca,0,0xc0,0x4f,0xd9,0x18,0x9d}};

typedef struct DrawExFactory DrawExFactory;
typedef struct {
    HRESULT (WINAPI *query)(DrawExFactory *,REFIID,void **);
    ULONG (WINAPI *add)(DrawExFactory *);
    ULONG (WINAPI *release)(DrawExFactory *);
    HRESULT (WINAPI *create)(DrawExFactory *,GUID *,HWND,DWORD,DWORD,IUnknown *,IDirectDraw **);
    HRESULT (WINAPI *enumerate_a)(DrawExFactory *,LPDDENUMCALLBACKA,void *);
    HRESULT (WINAPI *enumerate_w)(DrawExFactory *,LPDDENUMCALLBACKW,void *);
} DrawExFactoryVtbl;
struct DrawExFactory {const DrawExFactoryVtbl *table;LONG refs;};

static ULONG WINAPI dd_ex_factory_add(DrawExFactory *self){return InterlockedIncrement(&self->refs);}
static ULONG WINAPI dd_ex_factory_release(DrawExFactory *self){
    const ULONG refs=InterlockedDecrement(&self->refs);
    if(!refs){HeapFree(GetProcessHeap(),0,self);InterlockedDecrement(&ddrawex_objects);}
    return refs;
}
static HRESULT WINAPI dd_ex_factory_query(DrawExFactory *self,REFIID iid,void **output){
    if(!output)return E_POINTER;
    *output=NULL;
    if(!dd_guid(iid,&iid_draw_factory) && !dd_guid(iid,&IID_IUnknown))return E_NOINTERFACE;
    dd_ex_factory_add(self);
    *output=self;
    return S_OK;
}
static HRESULT WINAPI dd_ex_factory_create(DrawExFactory *self,GUID *adapter,HWND window,DWORD flags,DWORD reserved,
                                            IUnknown *outer,IDirectDraw **output){
    (void)self;
    if(!output)return DDERR_INVALIDPARAMS;
    *output=NULL;
    if(reserved || outer)return DDERR_INVALIDPARAMS;
    DrawView *view=NULL;
    HRESULT hr=dd_create(adapter,draw_v3_index,(void **)&view,NULL,TRUE);
    if(FAILED(hr))return hr;
    hr=dd_cooperative(view,window,flags);
    if(FAILED(hr)){dd_device_release(view);return hr;}
    DrawDevice *device=view->object;
    *output=(IDirectDraw *)&device->views[0];
    return DD_OK;
}
static HRESULT WINAPI dd_ex_enumerate_a(DrawExFactory *self,LPDDENUMCALLBACKA callback,void *context){
    (void)self;
    return DirectDrawEnumerateA(callback,context);
}
static HRESULT WINAPI dd_ex_enumerate_w(DrawExFactory *self,LPDDENUMCALLBACKW callback,void *context){
    (void)self;
    return DirectDrawEnumerateW(callback,context);
}
static const DrawExFactoryVtbl draw_ex_methods={dd_ex_factory_query,dd_ex_factory_add,dd_ex_factory_release,
                                               dd_ex_factory_create,dd_ex_enumerate_a,dd_ex_enumerate_w};
static HRESULT dd_create_ex_factory(REFIID iid,void **output){
    if(!dd_guid(iid,&iid_draw_factory) && !dd_guid(iid,&IID_IUnknown))return E_NOINTERFACE;
    DrawExFactory *factory=HeapAlloc(GetProcessHeap(),0,sizeof(*factory));
    if(!factory)return E_OUTOFMEMORY;
    factory->table=&draw_ex_methods;
    factory->refs=1;
    InterlockedIncrement(&ddrawex_objects);
    *output=factory;
    return S_OK;
}

typedef enum {DRAW_FACTORY_DEVICE,DRAW_FACTORY_CLIPPER,DRAW_FACTORY_EXTENDED} DrawFactoryKind;
typedef struct {IClassFactory iface;LONG refs;DrawFactoryKind kind;} DrawFactory;
static LONG draw_server_locks,draw_ex_server_locks;
static LONG *dd_factory_objects(DrawFactoryKind kind){return kind==DRAW_FACTORY_EXTENDED?&ddrawex_objects:&ddraw_objects;}
static ULONG WINAPI dd_factory_add(IClassFactory *self){return InterlockedIncrement(&((DrawFactory *)self)->refs);}
static ULONG WINAPI dd_factory_release(IClassFactory *self){
    DrawFactory *factory=(DrawFactory *)self;
    const ULONG refs=InterlockedDecrement(&factory->refs);
    if(!refs){
        LONG *objects=dd_factory_objects(factory->kind);
        HeapFree(GetProcessHeap(),0,factory);
        InterlockedDecrement(objects);
    }
    return refs;
}
static HRESULT WINAPI dd_factory_query(IClassFactory *self,REFIID iid,void **output){
    if(!output)return E_POINTER;
    *output=NULL;
    if(!dd_guid(iid,&IID_IClassFactory) && !dd_guid(iid,&IID_IUnknown))return E_NOINTERFACE;
    dd_factory_add(self);*output=self;
    return S_OK;
}
static HRESULT WINAPI dd_factory_create(IClassFactory *self,IUnknown *outer,REFIID iid,void **output){
    if(!output)return E_POINTER;
    *output=NULL;
    if(outer)return CLASS_E_NOAGGREGATION;
    const DrawFactoryKind kind=((DrawFactory *)self)->kind;
    if(kind==DRAW_FACTORY_EXTENDED)return dd_create_ex_factory(iid,output);
    if(kind==DRAW_FACTORY_CLIPPER){
        if(!dd_guid(iid,&IID_IUnknown) && !dd_guid(iid,&IID_IDirectDrawClipper))return E_NOINTERFACE;
        return create_clipper(0,(IDirectDrawClipper**)output,NULL,FALSE);
    }
    const unsigned n=dd_iid(iid,draw_iids,4);
    return n<4?dd_create(NULL,n,output,NULL,FALSE):E_NOINTERFACE;
}
static HRESULT WINAPI dd_factory_lock(IClassFactory *self,BOOL lock){
    LONG *locks=((DrawFactory *)self)->kind==DRAW_FACTORY_EXTENDED?&draw_ex_server_locks:&draw_server_locks;
    if(lock)InterlockedIncrement(locks);
    else{
        LONG count;
        do{count=InterlockedCompareExchange(locks,0,0);if(!count)return E_UNEXPECTED;}
        while(InterlockedCompareExchange(locks,count-1,count)!=count);
    }
    return S_OK;
}
static IClassFactoryVtbl draw_factory_methods={dd_factory_query,dd_factory_add,dd_factory_release,dd_factory_create,dd_factory_lock};
static HRESULT dd_make_factory(DrawFactoryKind kind,REFIID iid,void **output){
    if(!dd_guid(iid,&IID_IClassFactory) && !dd_guid(iid,&IID_IUnknown))return E_NOINTERFACE;
    DrawFactory *factory=HeapAlloc(GetProcessHeap(),0,sizeof(*factory));
    if(!factory)return E_OUTOFMEMORY;
    factory->iface.lpVtbl=&draw_factory_methods;
    factory->refs=1;
    factory->kind=kind;
    InterlockedIncrement(dd_factory_objects(kind));
    *output=&factory->iface;
    return S_OK;
}
HRESULT WINAPI DllGetClassObject(REFCLSID clsid,REFIID iid,void **output){
    if(!output)return E_POINTER;
    *output=NULL;
    const BOOL clipper=dd_guid(clsid,&CLSID_DirectDrawClipper);
    if(!clipper && !dd_guid(clsid,&CLSID_DirectDraw) && !dd_guid(clsid,&CLSID_DirectDraw7))return CLASS_E_CLASSNOTAVAILABLE;
    return dd_make_factory(clipper?DRAW_FACTORY_CLIPPER:DRAW_FACTORY_DEVICE,iid,output);
}
HRESULT WINAPI DllCanUnloadNow(void){
    return InterlockedCompareExchange(&ddraw_objects,0,0) || InterlockedCompareExchange(&draw_server_locks,0,0)?S_FALSE:S_OK;
}
HRESULT WINAPI DDrawExDllGetClassObject(REFCLSID clsid,REFIID iid,void **output){
    if(!output)return E_POINTER;
    *output=NULL;
    if(!dd_guid(clsid,&clsid_draw_factory))return CLASS_E_CLASSNOTAVAILABLE;
    return dd_make_factory(DRAW_FACTORY_EXTENDED,iid,output);
}
HRESULT WINAPI DDrawExDllCanUnloadNow(void){
    return InterlockedCompareExchange(&ddrawex_objects,0,0) ||
           InterlockedCompareExchange(&draw_ex_server_locks,0,0)?S_FALSE:S_OK;
}
