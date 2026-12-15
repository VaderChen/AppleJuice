// 使用 MF 工作佇列排程；Metal 呈現資源由宿主擁有。
#define _WIN32_WINNT 0x0a00
#define INITGUID
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <d3d9.h>
#include <evr9.h>
#include <evcode.h>
#include "guest_mf_com.hpp"
#include "mf_video_present_abi.h"

extern "C" HRESULT WINAPI MakeVideoOutput(IUnknown **);
extern "C" HRESULT WINAPI UploadVideoOutput(IUnknown *, DWORD, const MfVideoPixels *, const BYTE *, DWORD);
extern "C" HRESULT WINAPI DrawVideoOutput(IUnknown *, HWND, const MfVideoOutputLayout *);
extern "C" HRESULT WINAPI ResetVideoOutput(IUnknown *, DWORD, BOOL);
extern "C" HRESULT WINAPI CaptureVideoOutput(IUnknown *, SIZE *, BYTE **, DWORD *);

namespace {
using namespace guest_mf;
constexpr GUID no_extension{};
constexpr MFVideoNormalizedRect entire{0,0,1,1};
constexpr DWORD max_streams=MF_VIDEO_OVERLAY_LIMIT+1;
constexpr DWORD queue_limit=8;
constexpr LONGLONG current_position=0x7fffffffffffffffLL;

const GUID* const video_formats[]{&MFVideoFormat_RGB32,&MFVideoFormat_ARGB32,&MFVideoFormat_NV12,
    &MFVideoFormat_YUY2,&MFVideoFormat_UYVY,&MFVideoFormat_I420,&MFVideoFormat_YV12,&MFVideoFormat_RGB24};
static_assert(sizeof(video_formats)/sizeof(video_formats[0])==MF_VIDEO_BGR24+1);

bool valid_rect(const MFVideoNormalizedRect& r) {
    return r.left>=0 && r.top>=0 && r.right<=1 && r.bottom<=1 && r.left<r.right && r.top<r.bottom;
}

// 外層正規化矩形內再取內層矩形（例如顯示孔徑內的縮放矩形）。
MFVideoNormalizedRect inner_rect(const MFVideoNormalizedRect& o,const MFVideoNormalizedRect& i) {
    const float w=o.right-o.left,h=o.bottom-o.top;
    return {o.left+i.left*w,o.top+i.top*h,o.left+i.right*w,o.top+i.bottom*h};
}

// 視訊的顯示區域（正規化）：啟用 pan-scan 時取 MF_MT_PAN_SCAN_APERTURE，否則依序取 MF_MT_MINIMUM_DISPLAY_APERTURE、
// MF_MT_GEOMETRIC_APERTURE；都沒有或超出編碼框時為整個畫面。解碼器的對齊填充列（例如 1920x1088 的下方 8 列）不顯示。
MFVideoNormalizedRect aperture_of(IMFMediaType *type,UINT32 width,UINT32 height) {
    if(!type || !width || !height) return entire;
    const auto area=[&](REFGUID key,MFVideoArea& value) {
        UINT32 size=0;
        return SUCCEEDED(type->GetBlob(key,reinterpret_cast<UINT8 *>(&value),sizeof(value),&size)) && size==sizeof(value);
    };
    MFVideoArea value{};
    const bool pan=MFGetAttributeUINT32(type,MF_MT_PAN_SCAN_ENABLED,FALSE)!=0;
    if(!(pan && area(MF_MT_PAN_SCAN_APERTURE,value)) && !area(MF_MT_MINIMUM_DISPLAY_APERTURE,value) &&
       !area(MF_MT_GEOMETRIC_APERTURE,value)) return entire;
    const float x=value.OffsetX.value+value.OffsetX.fract/65536.0f,y=value.OffsetY.value+value.OffsetY.fract/65536.0f;
    const MFVideoNormalizedRect r{x/width,y/height,(x+value.Area.cx)/width,(y+value.Area.cy)/height};
    return valid_rect(r)?r:entire;
}

// 正規化區域換算成像素大小（四捨五入，至少 1）：混合器輸出大小與顯示控制的原生大小共用。
UINT32 area_extent(float fraction,UINT32 full) {const auto v=static_cast<UINT32>(fraction*full+0.5f);return v?v:1U;}
SIZE area_size(const MFVideoNormalizedRect& a,UINT32 width,UINT32 height) {
    return {static_cast<LONG>(area_extent(a.right-a.left,width)),static_cast<LONG>(area_extent(a.bottom-a.top,height))};
}

HRESULT format_of(IMFMediaType *type,MfVideoPixels& pixels) {
    if(!type) return E_POINTER;
    GUID major{},subtype{};
    if(FAILED(type->GetMajorType(&major)) || major!=MFMediaType_Video || FAILED(type->GetGUID(MF_MT_SUBTYPE,&subtype)))
        return MF_E_INVALIDMEDIATYPE;
    UINT32 format=0;
    while(format<=MF_VIDEO_BGR24 && subtype!=*video_formats[format]) ++format;
    UINT64 extent=0,aspect=0;
    if(format>MF_VIDEO_BGR24 || FAILED(type->GetUINT64(MF_MT_FRAME_SIZE,&extent))) return MF_E_INVALIDMEDIATYPE;
    const auto width=static_cast<UINT32>(extent>>32),height=static_cast<UINT32>(extent);
    if(!width || !height || width>16384 || height>16384) return MF_E_INVALIDMEDIATYPE;
    const auto bytes_per_pixel=format<=MF_VIDEO_BGRA32?4U:format==MF_VIDEO_BGR24?3U:
        format==MF_VIDEO_YUY2 || format==MF_VIDEO_UYVY?2U:1U;
    const auto default_stride=(width*bytes_per_pixel+3U)&~3U;
    UINT32 stride=default_stride,range=0,matrix=0,interlace=0;
    const auto attribute=[&](REFGUID key,UINT32& value) {
        UINT32 result=0;
        const HRESULT hr=type->GetUINT32(key,&result);
        if(SUCCEEDED(hr)) value=result;
        return hr==MF_E_ATTRIBUTENOTFOUND?S_OK:hr;
    };
    if(FAILED(attribute(MF_MT_DEFAULT_STRIDE,stride)) || FAILED(attribute(MF_MT_VIDEO_NOMINAL_RANGE,range)) ||
       FAILED(attribute(MF_MT_YUV_MATRIX,matrix)) || FAILED(attribute(MF_MT_INTERLACE_MODE,interlace)) ||
       (interlace && interlace!=MFVideoInterlace_Progressive)) return MF_E_INVALIDMEDIATYPE;
    const HRESULT ratio=type->GetUINT64(MF_MT_PIXEL_ASPECT_RATIO,&aspect);
    if(ratio==MF_E_ATTRIBUTENOTFOUND) aspect=0x100000001ULL;
    else if(FAILED(ratio)) return MF_E_INVALIDMEDIATYPE;
    UINT32 flags=0;
    if(stride&0x80000000U) {flags|=MF_VIDEO_BOTTOM_UP;stride=0U-stride;}
    if(range==MFNominalRange_0_255) flags|=MF_VIDEO_FULL_RANGE;
    if(matrix==MFVideoTransferMatrix_BT709 || (!matrix && height>=720)) flags|=MF_VIDEO_BT709;
    pixels={width,height,stride,format,flags,static_cast<UINT32>(aspect>>32),static_cast<UINT32>(aspect),height};
    return mf_video_pixel_bytes(&pixels)?S_OK:MF_E_INVALIDMEDIATYPE;
}

// 樣本的連續緩衝區上傳到宿主 Metal 圖層（YUV 轉換與合成在 GPU）；轉譯器與 EVR 混合器／簡報器共用。
HRESULT upload_sample(IUnknown *output,DWORD id,MfVideoPixels pixels,IMFSample *sample){
    Ref<IMFMediaBuffer> buffer;
    HRESULT hr=sample->ConvertToContiguousBuffer(buffer.put());
    if(FAILED(hr))return hr;
    BYTE *data=nullptr;
    DWORD length=0,capacity=0;
    hr=buffer->Lock(&data,&capacity,&length);
    if(FAILED(hr))return hr;
    const bool planar=pixels.format==MF_VIDEO_NV12 || pixels.format==MF_VIDEO_I420 || pixels.format==MF_VIDEO_YV12;
    const auto expected=mf_video_pixel_bytes(&pixels);
    // 部分解碼器以額外的 luma rows 對齊 UV；依實際完整 plane 大小推算，不讀比樣本長度更多的位元組。
    if(planar && length>expected && ((static_cast<UINT64>(length)*2)%(3ULL*pixels.stride))==0)
        pixels.plane_rows=static_cast<UINT32>((static_cast<UINT64>(length)*2)/(3ULL*pixels.stride));
    const auto required=mf_video_pixel_bytes(&pixels);
    if(!data || !required || required>length || length>capacity)hr=MF_E_INVALID_STREAM_DATA;
    else hr=UploadVideoOutput(output,id,&pixels,data,static_cast<DWORD>(required));
    const HRESULT unlocked=buffer->Unlock();
    return FAILED(hr)?hr:unlocked;
}

// IMFVideoDisplayControl：轉譯器與 EVR 簡報器共用同一份顯示狀態與宿主 Metal 繪製。
// D 提供 native()（主串流像素，尚未設定型別時為 nullptr）、display_area()（主串流的顯示區域，原生大小與無視窗輸出依此換算）
// 與 overlays(layout)（依 Z 順序填入子串流）。
template<class D> class VideoDisplay : public IMFVideoDisplayControl {
protected:
    CRITICAL_SECTION lock_;
    Ref<IUnknown> output_;
    HWND window_{};
    RECT destination_{},windowed_rect_{};
    LONG_PTR windowed_style_{};
    MFVideoNormalizedRect source_=entire;
    DWORD aspect_{MFVideoARMode_PreservePicture},prefs_{};
    COLORREF border_{};
    bool automatic_rect_{},fullscreen_{},closed_{};
    LONGLONG last_time_{};

    VideoDisplay(){InitializeCriticalSection(&lock_);}
    ~VideoDisplay(){DeleteCriticalSection(&lock_);}
    D& self(){return *static_cast<D *>(this);}
    HRESULT draw(){
        static constexpr MfVideoPixels none{};
        const MfVideoPixels *native=self().native();
        const auto& reference=native?*native:none;
        RECT client{};
        if(window_ && !GetClientRect(window_,&client))return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        const SIZE shown=native?area_size(self().display_area(),reference.width,reference.height):SIZE{0,0};
        const LONG width=window_?client.right:shown.cx;
        const LONG height=window_?client.bottom:shown.cy;
        if(width<=0 || height<=0)return S_OK;
        const RECT dest=automatic_rect_?(window_?client:RECT{0,0,width,height}):destination_;
        const auto source=self().map_source(source_);
        MfVideoOutputLayout layout{static_cast<UINT32>(width),static_cast<UINT32>(height),border_,aspect_,
            {source.left,source.top,source.right,source.bottom},{dest.left,dest.top,dest.right,dest.bottom},0,{}};
        self().overlays(layout);
        return DrawVideoOutput(output_.get(),window_,&layout);
    }
    HRESULT set_fullscreen(bool fullscreen){
        if(fullscreen==fullscreen_)return S_OK;
        if(!window_)return MF_E_INVALIDREQUEST;
        if(fullscreen){
            RECT previous{};MONITORINFO monitor{sizeof(monitor),{}, {},0};
            if(!GetWindowRect(window_,&previous) || !GetMonitorInfoW(MonitorFromWindow(window_,MONITOR_DEFAULTTONEAREST),&monitor))
                return HRESULT_FROM_WIN32(GetLastError());
            const auto style=GetWindowLongPtrW(window_,GWL_STYLE);
            SetWindowLongPtrW(window_,GWL_STYLE,style&~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW));
            const RECT r=monitor.rcMonitor;
            if(!SetWindowPos(window_,HWND_TOP,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_FRAMECHANGED|SWP_NOACTIVATE)){
                const HRESULT hr=HRESULT_FROM_WIN32(GetLastError());SetWindowLongPtrW(window_,GWL_STYLE,style);return hr;
            }
            windowed_rect_=previous;windowed_style_=style;
        }else{
            SetWindowLongPtrW(window_,GWL_STYLE,windowed_style_);
            const auto& r=windowed_rect_;
            if(!SetWindowPos(window_,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOZORDER))
                return HRESULT_FROM_WIN32(GetLastError());
        }
        fullscreen_=fullscreen;return S_OK;
    }

public:
    HRESULT STDMETHODCALLTYPE GetNativeVideoSize(SIZE *native,SIZE *aspect) override {
        if(!native && !aspect)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        const MfVideoPixels *reference=self().native();if(!reference)return MF_E_NOT_INITIALIZED;
        const auto& p=*reference;
        // 原生大小是顯示區域（孔徑）的大小，不含解碼器的對齊填充。
        const SIZE shown=area_size(self().display_area(),p.width,p.height);
        if(native)*native=shown;
        if(aspect){const auto width=(static_cast<UINT64>(shown.cx)*p.par_x+p.par_y/2)/p.par_y;
            *aspect={static_cast<LONG>(width>MAXLONG?MAXLONG:width?width:1),shown.cy};}
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetIdealVideoSize(SIZE *min,SIZE *max) override {
        if(!min && !max)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        if(min)*min={1,1};
        if(max){RECT r{};MONITORINFO monitor{sizeof(monitor),{}, {},0};
            if(GetMonitorInfoW(MonitorFromWindow(window_,MONITOR_DEFAULTTOPRIMARY),&monitor))r=monitor.rcMonitor;
            else {r.right=GetSystemMetrics(SM_CXSCREEN);r.bottom=GetSystemMetrics(SM_CYSCREEN);}
            *max={r.right-r.left,r.bottom-r.top};}
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVideoPosition(const MFVideoNormalizedRect *source,const LPRECT dest) override {
        if(!source && !dest)return E_POINTER;
        if((source && !valid_rect(*source)) || (dest && (dest->left>dest->right || dest->top>dest->bottom)))return E_INVALIDARG;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        if(source)source_=*source;
        if(dest){destination_=*dest;automatic_rect_=false;}
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVideoPosition(MFVideoNormalizedRect *source,LPRECT dest) override {
        if(!source && !dest)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        if(source)*source=source_;
        if(dest){*dest=destination_;if(automatic_rect_ && window_ && !GetClientRect(window_,dest))return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);}
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetAspectRatioMode(DWORD value) override {
        if(value&~3U)return E_INVALIDARG;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;aspect_=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAspectRatioMode(DWORD *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;*out=aspect_;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVideoWindow(HWND window) override {
        if(window && !IsWindow(window))return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;if(fullscreen_ && window!=window_)return MF_E_INVALIDREQUEST;
        window_=window;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVideoWindow(HWND *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;*out=window_;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE RepaintVideo() override {Lock lock(lock_);return closed_?MF_E_SHUTDOWN:draw();}
    HRESULT STDMETHODCALLTYPE GetCurrentImage(BITMAPINFOHEADER *header,BYTE **data,DWORD *length,LONGLONG *time) override {
        if(!header || !data || !length || !time)return E_POINTER;
        *data=nullptr;*length=0;*time=0;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        SIZE size{};
        const HRESULT hr=CaptureVideoOutput(output_.get(),&size,data,length);
        if(SUCCEEDED(hr)){
            *header={sizeof(*header),size.cx,size.cy,1,32,BI_RGB,*length,0,0,0,0};
            *time=last_time_;
        }
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetBorderColor(COLORREF color) override {
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;border_=color&0xffffffU;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBorderColor(COLORREF *color) override {
        if(!color)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;*color=border_;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetRenderingPrefs(DWORD value) override {
        if(value&~static_cast<DWORD>(MFVideoRenderPrefs_Mask))return E_INVALIDARG;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;prefs_=value;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRenderingPrefs(DWORD *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;*out=prefs_;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFullscreen(BOOL value) override {Lock lock(lock_);return closed_?MF_E_SHUTDOWN:set_fullscreen(value!=FALSE);}
    HRESULT STDMETHODCALLTYPE GetFullscreen(BOOL *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;*out=fullscreen_;return S_OK;
    }
};

class Renderer final : public VideoDisplay<Renderer>,public IMFMediaSink,public IMFMediaSinkPreroll,public IMFClockStateSink,public IMFShutdown,
                       public IMFGetService,public IMFVideoRenderer,
                       public IMFVideoMixerControl,public IMFAsyncCallback {
    struct Packet {
        Packet *next{};
        Ref<IMFSample> sample;
        PROPVARIANT marker{};
        LONGLONG time{};
        ~Packet() {if(!sample) PropVariantClear(&marker);}
    };
    class Stream final : public IMFStreamSink,public IMFMediaTypeHandler {
        // 接收端持有一份串流參照。外部的串流參照也各自持有接收端。
        LONG references_{1};
        Renderer& owner_;
    public:
        const DWORD identifier;
        DWORD z{};
        MFVideoNormalizedRect rectangle=entire;
        Ref<IMFMediaEventQueue> events;
        Ref<IMFMediaType> type;
        MfVideoPixels pixels{};
        MFVideoNormalizedRect aperture=entire;
        Packet *head{},*tail{};
        DWORD queued{};
        bool removed{},requested{},prerolled{};

        Stream(Renderer *owner,DWORD id,DWORD layer):owner_(*owner),identifier(id),z(layer) {}
        ~Stream(){while(head) pop();}
        void append(Packet *packet){if(tail) tail->next=packet;else head=packet;tail=packet;++queued;}
        void pop(){auto *packet=head;head=packet->next;if(!head)tail=nullptr;--queued;packet->~Packet();HeapFree(GetProcessHeap(),0,packet);}
        void drop_owner(){if(!InterlockedDecrement(&references_)){this->~Stream();HeapFree(GetProcessHeap(),0,this);}}
        HRESULT post(MediaEventType kind,HRESULT status=S_OK,const PROPVARIANT *value=nullptr){return events->QueueEventParamVar(kind,no_extension,status,value);}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {
            if(!out)return E_POINTER;
            *out=nullptr;
            if(iid==IID_IUnknown || iid==__uuidof(IMFStreamSink) || iid==__uuidof(IMFMediaEventGenerator))*out=static_cast<IMFStreamSink *>(this);
            else if(iid==__uuidof(IMFMediaTypeHandler))*out=static_cast<IMFMediaTypeHandler *>(this);
            else return E_NOINTERFACE;
            AddRef();return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override {owner_.AddRef();return InterlockedIncrement(&references_);}
        ULONG STDMETHODCALLTYPE Release() override {
            auto& owner=owner_;
            const ULONG remaining=InterlockedDecrement(&references_);
            if(!remaining){this->~Stream();HeapFree(GetProcessHeap(),0,this);}
            owner.Release();return remaining;
        }
        HRESULT STDMETHODCALLTYPE GetEvent(DWORD flags,IMFMediaEvent **out) override {return events->GetEvent(flags,out);}
        HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback *callback,IUnknown *state) override {return events->BeginGetEvent(callback,state);}
        HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult *result,IMFMediaEvent **out) override {return events->EndGetEvent(result,out);}
        HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType event,REFGUID key,HRESULT status,const PROPVARIANT *value) override {
            return events->QueueEventParamVar(event,key,status,value);
        }
        HRESULT STDMETHODCALLTYPE GetMediaSink(IMFMediaSink **out) override {
            if(!out)return E_POINTER;
            *out=nullptr;Lock lock(owner_.lock_);
            if(removed)return MF_E_STREAMSINK_REMOVED;
            owner_.AddRef();*out=&owner_;return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetIdentifier(DWORD *out) override {
            if(!out)return E_POINTER;
            Lock lock(owner_.lock_);if(removed)return MF_E_STREAMSINK_REMOVED;*out=identifier;return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetMediaTypeHandler(IMFMediaTypeHandler **out) override {
            if(!out)return E_POINTER;
            *out=nullptr;Lock lock(owner_.lock_);if(removed)return MF_E_STREAMSINK_REMOVED;*out=this;AddRef();return S_OK;
        }
        HRESULT STDMETHODCALLTYPE ProcessSample(IMFSample *sample) override {return owner_.enqueue(*this,sample,nullptr);}
        HRESULT STDMETHODCALLTYPE PlaceMarker(MFSTREAMSINK_MARKER_TYPE kind,const PROPVARIANT *,const PROPVARIANT *context) override {
            if(kind<MFSTREAMSINK_MARKER_DEFAULT || kind>MFSTREAMSINK_MARKER_EVENT)return E_INVALIDARG;
            return owner_.enqueue(*this,nullptr,context,true);
        }
        HRESULT STDMETHODCALLTYPE Flush() override {return owner_.flush_stream(*this);}
        HRESULT STDMETHODCALLTYPE IsMediaTypeSupported(IMFMediaType *input,IMFMediaType **nearest) override {
            if(nearest)*nearest=nullptr;
            Lock lock(owner_.lock_);if(removed)return MF_E_STREAMSINK_REMOVED;
            MfVideoPixels candidate{};return format_of(input,candidate);
        }
        HRESULT STDMETHODCALLTYPE GetMediaTypeCount(DWORD *out) override {
            if(!out)return E_POINTER;
            Lock lock(owner_.lock_);if(removed)return MF_E_STREAMSINK_REMOVED;*out=MF_VIDEO_BGR24+1;return S_OK;
        }
        HRESULT STDMETHODCALLTYPE GetMediaTypeByIndex(DWORD index,IMFMediaType **out) override {
            if(!out)return E_POINTER;
            *out=nullptr;Lock lock(owner_.lock_);if(removed)return MF_E_STREAMSINK_REMOVED;
            if(index>MF_VIDEO_BGR24)return MF_E_NO_MORE_TYPES;
            Ref<IMFMediaType> value;
            HRESULT hr=MFCreateMediaType(value.put());
            if(SUCCEEDED(hr))hr=value->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);
            if(SUCCEEDED(hr))hr=value->SetGUID(MF_MT_SUBTYPE,*video_formats[index]);
            if(SUCCEEDED(hr)){*out=value.get();(*out)->AddRef();}
            return hr;
        }
        HRESULT STDMETHODCALLTYPE SetCurrentMediaType(IMFMediaType *value) override {
            Lock lock(owner_.lock_);
            if(removed)return MF_E_STREAMSINK_REMOVED;
            if(owner_.busy_ || owner_.state_!=MFCLOCK_STATE_STOPPED || owner_.preroll_)return MF_E_INVALIDREQUEST;
            return owner_.assign_type(*this,value);
        }
        HRESULT STDMETHODCALLTYPE GetCurrentMediaType(IMFMediaType **out) override {
            if(!out)return E_POINTER;
            *out=nullptr;Lock lock(owner_.lock_);if(removed)return MF_E_STREAMSINK_REMOVED;
            if(!type)return MF_E_NOT_INITIALIZED;
            return owner_.copy_type(type.get(),out);
        }
        HRESULT STDMETHODCALLTYPE GetMajorType(GUID *out) override {
            if(!out)return E_POINTER;
            Lock lock(owner_.lock_);if(removed)return MF_E_STREAMSINK_REMOVED;*out=MFMediaType_Video;return S_OK;
        }
    };

    friend class VideoDisplay<Renderer>;
    Lifetime life_;
    Ref<IMFPresentationClock> clock_;
    Stream *streams_[max_streams]{};
    DWORD count_{};
    bool busy_{},preroll_{};
    MFCLOCK_STATE state_{MFCLOCK_STATE_STOPPED};
    IMFAsyncResult *pending_{};
    MFWORKITEM_KEY pending_key_{};

    const MfVideoPixels *native() const {return streams_[0]->type?&streams_[0]->pixels:nullptr;}
    MFVideoNormalizedRect display_area() const {return streams_[0]->type?streams_[0]->aperture:entire;}
    // 顯示控制的來源矩形以視訊顯示區域（孔徑）為準。
    MFVideoNormalizedRect map_source(const MFVideoNormalizedRect& source) const {
        return streams_[0]->type?inner_rect(streams_[0]->aperture,source):source;
    }
    void overlays(MfVideoOutputLayout& layout) const {
        for(DWORD z=1;z<count_;++z)for(DWORD i=1;i<count_;++i)if(streams_[i]->z==z){
            const auto& r=streams_[i]->rectangle;const auto& a=streams_[i]->aperture;
            layout.overlays[layout.overlay_count++]={streams_[i]->identifier,{r.left,r.top,r.right,r.bottom},{a.left,a.top,a.right,a.bottom}};
        }
    }

    struct Busy {
        bool& flag;
        explicit Busy(bool& value):flag(value){flag=true;}
        ~Busy(){flag=false;}
    };

    Stream *find(DWORD id) const {
        for(DWORD i=0;i<count_;++i)if(streams_[i]->identifier==id)return streams_[i];
        return nullptr;
    }
    HRESULT copy_type(IMFMediaType *source,IMFMediaType **out){
        if(!source)return E_POINTER;
        Ref<IMFMediaType> copy;
        HRESULT hr=MFCreateMediaType(copy.put());
        if(SUCCEEDED(hr))hr=source->CopyAllItems(copy.get());
        if(SUCCEEDED(hr)){*out=copy.get();(*out)->AddRef();}
        return hr;
    }
    HRESULT assign_type(Stream& stream,IMFMediaType *input){
        Busy busy(busy_);
        Ref<IMFMediaType> copied;
        MfVideoPixels pixels{};
        HRESULT hr=copy_type(input,copied.put());
        if(SUCCEEDED(hr))hr=format_of(copied.get(),pixels);
        if(SUCCEEDED(hr)) {stream.type.reset(copied.get());stream.pixels=pixels;stream.aperture=aperture_of(copied.get(),pixels.width,pixels.height);}
        return hr;
    }
    HRESULT add(DWORD id,IMFMediaType *type,IMFStreamSink **out){
        if(count_>=max_streams)return MF_E_STREAMSINKS_OUT_OF_SYNC;
        if(find(id))return MF_E_STREAMSINK_EXISTS;
        auto *stream=make<Stream>(this,id,count_);
        if(!stream)return E_OUTOFMEMORY;
        HRESULT hr=MFCreateEventQueue(stream->events.put());
        if(SUCCEEDED(hr) && type)hr=assign_type(*stream,type);
        if(FAILED(hr)){stream->drop_owner();return hr;}
        streams_[count_++]=stream;
        if(out){*out=stream;stream->AddRef();}
        return S_OK;
    }
    HRESULT emit_request(Stream& stream){
        if(stream.requested || !stream.type || stream.queued>=queue_limit ||
           (state_!=MFCLOCK_STATE_RUNNING && (!preroll_ || stream.prerolled)))return S_OK;
        stream.requested=true;
        const HRESULT hr=stream.post(MEStreamSinkRequestSample);
        if(FAILED(hr))stream.requested=false;
        return hr;
    }
    void cancel(){if(pending_){pending_=nullptr;MFCancelWorkItem(pending_key_);}}
    HRESULT schedule(LONGLONG wait){
        cancel();
        const LONGLONG milliseconds=wait>0 ? 1+(wait-1)/10000 : 1;
        Ref<IMFAsyncResult> result;
        HRESULT hr=MFCreateAsyncResult(nullptr,this,nullptr,result.put());
        if(SUCCEEDED(hr))hr=MFScheduleWorkItemEx(result.get(),-milliseconds,&pending_key_);
        if(SUCCEEDED(hr))pending_=result.get();
        return hr;
    }
    HRESULT pump(){
        if(state_!=MFCLOCK_STATE_RUNNING)return S_OK;
        MFTIME now=0;
        HRESULT hr=clock_->GetTime(&now);
        if(FAILED(hr))return hr;
        bool render=false;
        LONGLONG next=current_position;
        for(DWORD i=0;i<count_;++i){
            auto& stream=*streams_[i];
            while(stream.head && (!stream.head->sample || stream.head->time<=now)){
                auto& item=*stream.head;
                if(item.sample){
                    if(item.next && item.next->sample && item.next->time<=now){stream.pop();continue;}
                    hr=upload_sample(output_.get(),stream.identifier,stream.pixels,item.sample.get());
                    if(SUCCEEDED(hr) && !i){last_time_=item.time;render=true;}
                }else{
                    if(render){hr=draw();render=false;if(FAILED(hr))return hr;}
                    hr=stream.post(MEStreamSinkMarker,S_OK,&item.marker);
                }
                stream.pop();if(FAILED(hr))return hr;
            }
            if(stream.head && stream.head->time<next)next=stream.head->time;
        }
        if(render){hr=draw();if(FAILED(hr))return hr;}
        for(DWORD i=0;i<count_;++i){hr=emit_request(*streams_[i]);if(FAILED(hr))return hr;}
        return next!=current_position?schedule(next-now):S_OK;
    }
    HRESULT enqueue(Stream& stream,IMFSample *sample,const PROPVARIANT *context,bool marker=false){
        if(!marker && !sample)return E_POINTER;
        Lock lock(lock_);
        if(stream.removed)return MF_E_STREAMSINK_REMOVED;
        if(!clock_)return MF_E_NO_CLOCK;
        if(!stream.type)return MF_E_NOT_INITIALIZED;
        if(busy_ || stream.queued>=queue_limit || (!marker && state_!=MFCLOCK_STATE_RUNNING && !preroll_))return MF_E_NOTACCEPTING;
        Busy busy(busy_);
        auto *raw=HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(Packet));
        if(!raw)return E_OUTOFMEMORY;
        auto *item=new(raw) Packet;
        item->sample.reset(sample);
        HRESULT hr=sample?sample->GetSampleTime(&item->time):context?PropVariantCopy(&item->marker,context):S_OK;
        if(FAILED(hr)){item->~Packet();HeapFree(GetProcessHeap(),0,item);return hr;}
        stream.append(item);
        if(sample)stream.requested=false;
        if(preroll_ && sample && !stream.prerolled){
            stream.prerolled=true;
            return stream.post(MEStreamSinkPrerolled);
        }
        return pump();
    }
    void discard(Stream& stream){
        while(stream.head){if(!stream.head->sample)stream.post(MEStreamSinkMarker,E_ABORT,&stream.head->marker);stream.pop();}
        stream.requested=stream.prerolled=false;
    }
    HRESULT flush_stream(Stream& stream){
        Lock lock(lock_);if(stream.removed)return MF_E_STREAMSINK_REMOVED;if(busy_)return MF_E_INVALIDREQUEST;
        Busy busy(busy_);cancel();discard(stream);
        HRESULT hr=ResetVideoOutput(output_.get(),stream.identifier,FALSE);
        if(SUCCEEDED(hr))hr=pump();
        return hr;
    }
    HRESULT transition(MFCLOCK_STATE state,MediaEventType event){
        if(closed_)return MF_E_SHUTDOWN;
        if(busy_)return MF_E_INVALIDREQUEST;
        state_=state;
        for(DWORD i=0;i<count_;++i){const HRESULT hr=streams_[i]->post(event);if(FAILED(hr))return hr;}
        return pump();
    }

public:
    Renderer()=default;
    ~Renderer(){for(DWORD i=0;i<count_;++i)streams_[i]->drop_owner();}
    HRESULT initialize(HWND window,bool automatic){
        if(window && !IsWindow(window))return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        window_=window;automatic_rect_=automatic;
        HRESULT hr=MakeVideoOutput(output_.put());return FAILED(hr)?hr:add(0,nullptr,nullptr);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(iid==IID_IUnknown || iid==__uuidof(IMFMediaSink))*out=static_cast<IMFMediaSink *>(this);
        else if(iid==__uuidof(IMFMediaSinkPreroll))*out=static_cast<IMFMediaSinkPreroll *>(this);
        else if(iid==__uuidof(IMFClockStateSink))*out=static_cast<IMFClockStateSink *>(this);
        else if(iid==__uuidof(IMFShutdown))*out=static_cast<IMFShutdown *>(this);
        else if(iid==__uuidof(IMFGetService))*out=static_cast<IMFGetService *>(this);
        else if(iid==__uuidof(IMFVideoRenderer))*out=static_cast<IMFVideoRenderer *>(this);
        else if(iid==__uuidof(IMFAsyncCallback))*out=static_cast<IMFAsyncCallback *>(this);
        else return E_NOINTERFACE;
        AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return life_.add();}
    ULONG STDMETHODCALLTYPE Release() override {return life_.release(this);}
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;*out=MEDIASINK_CAN_PREROLL;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddStreamSink(DWORD id,IMFMediaType *type,IMFStreamSink **out) override {
        if(out)*out=nullptr;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        if(busy_ || state_!=MFCLOCK_STATE_STOPPED || preroll_)return MF_E_INVALIDREQUEST;
        return add(id,type,out);
    }
    HRESULT STDMETHODCALLTYPE RemoveStreamSink(DWORD id) override {
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        if(!id || busy_ || state_!=MFCLOCK_STATE_STOPPED || preroll_)return MF_E_INVALIDREQUEST;
        DWORD i=1;while(i<count_ && streams_[i]->identifier!=id)++i;
        if(i==count_)return MF_E_INVALIDSTREAMNUMBER;
        Busy busy(busy_);auto *stream=streams_[i];discard(*stream);stream->removed=true;stream->events->Shutdown();
        for(DWORD j=0;j<count_;++j)if(streams_[j]->z>stream->z)--streams_[j]->z;
        for(;i+1<count_;++i)streams_[i]=streams_[i+1];
        streams_[--count_]=nullptr;stream->drop_owner();return ResetVideoOutput(output_.get(),id,FALSE);
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkCount(DWORD *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;*out=count_;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkByIndex(DWORD index,IMFStreamSink **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;if(index>=count_)return MF_E_INVALIDINDEX;
        *out=streams_[index];(*out)->AddRef();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamSinkById(DWORD id,IMFStreamSink **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        auto *stream=find(id);if(!stream)return MF_E_INVALIDSTREAMNUMBER;*out=stream;stream->AddRef();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetPresentationClock(IMFPresentationClock *clock) override {
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        if(busy_ || state_!=MFCLOCK_STATE_STOPPED || preroll_)return MF_E_INVALIDREQUEST;
        if(clock==clock_.get())return S_OK;
        Busy busy(busy_);HRESULT hr=clock?clock->AddClockStateSink(this):S_OK;
        if(SUCCEEDED(hr) && clock_){hr=clock_->RemoveClockStateSink(this);if(FAILED(hr) && clock)clock->RemoveClockStateSink(this);}
        if(SUCCEEDED(hr))clock_.reset(clock);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetPresentationClock(IMFPresentationClock **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;if(!clock_)return MF_E_NO_CLOCK;
        *out=clock_.get();(*out)->AddRef();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Shutdown() override {
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;if(busy_)return MF_E_INVALIDREQUEST;
        closed_=true;cancel();if(fullscreen_)set_fullscreen(false);
        if(clock_)clock_->RemoveClockStateSink(this);
        clock_.reset();
        for(DWORD i=0;i<count_;++i){auto& stream=*streams_[i];discard(stream);stream.removed=true;stream.events->Shutdown();}
        output_.reset();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetShutdownStatus(MFSHUTDOWN_STATUS *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);if(!closed_)return MF_E_INVALIDREQUEST;*out=MFSHUTDOWN_COMPLETED;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE NotifyPreroll(MFTIME) override {
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;if(!clock_)return MF_E_NO_CLOCK;
        if(busy_ || state_!=MFCLOCK_STATE_STOPPED || preroll_)return MF_E_INVALIDREQUEST;
        if(!streams_[0]->type)return MF_E_NOT_INITIALIZED;
        preroll_=true;
        for(DWORD i=0;i<count_;++i){const HRESULT hr=emit_request(*streams_[i]);if(FAILED(hr))return hr;}
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnClockStart(MFTIME,LONGLONG at) override {
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;if(busy_)return MF_E_INVALIDREQUEST;
        if(!streams_[0]->type)return MF_E_NOT_INITIALIZED;
        if(state_==MFCLOCK_STATE_RUNNING && at!=current_position){cancel();for(DWORD i=0;i<count_;++i)discard(*streams_[i]);}
        preroll_=false;return transition(MFCLOCK_STATE_RUNNING,MEStreamSinkStarted);
    }
    HRESULT STDMETHODCALLTYPE OnClockStop(MFTIME) override {
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;if(busy_)return MF_E_INVALIDREQUEST;
        cancel();preroll_=false;state_=MFCLOCK_STATE_STOPPED;
        for(DWORD i=0;i<count_;++i)discard(*streams_[i]);
        HRESULT hr=ResetVideoOutput(output_.get(),0,TRUE);
        if(SUCCEEDED(hr) && !(prefs_&MFVideoRenderPrefs_DoNotRepaintOnStop))hr=draw();
        if(FAILED(hr))return hr;
        return transition(MFCLOCK_STATE_STOPPED,MEStreamSinkStopped);
    }
    HRESULT STDMETHODCALLTYPE OnClockPause(MFTIME) override {
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;if(busy_)return MF_E_INVALIDREQUEST;
        cancel();return transition(MFCLOCK_STATE_PAUSED,MEStreamSinkPaused);
    }
    HRESULT STDMETHODCALLTYPE OnClockRestart(MFTIME when) override {return OnClockStart(when,current_position);}
    HRESULT STDMETHODCALLTYPE OnClockSetRate(MFTIME,float rate) override {
        Lock lock(lock_);return closed_?MF_E_SHUTDOWN:rate==1?S_OK:MF_E_UNSUPPORTED_RATE;
    }
    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *,DWORD *) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *result) override {
        Lock lock(lock_);if(result!=pending_ || closed_)return S_OK;
        pending_=nullptr;Busy busy(busy_);
        const HRESULT hr=pump();if(FAILED(hr))streams_[0]->post(MEError,hr);return hr;
    }
    HRESULT STDMETHODCALLTYPE GetService(REFGUID service,REFIID iid,void **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        if(service==MR_VIDEO_RENDER_SERVICE){if(iid==__uuidof(IMFVideoDisplayControl))*out=static_cast<IMFVideoDisplayControl *>(this);}
        else if(service==MR_VIDEO_MIXER_SERVICE){if(iid==__uuidof(IMFVideoMixerControl))*out=static_cast<IMFVideoMixerControl *>(this);}
        else return MF_E_UNSUPPORTED_SERVICE;
        if(!*out)return E_NOINTERFACE;
        AddRef();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE InitializeRenderer(IMFTransform *mixer,IMFVideoPresenter *presenter) override {
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        if(busy_ || state_!=MFCLOCK_STATE_STOPPED || preroll_)return MF_E_INVALIDREQUEST;
        return mixer || presenter?E_NOTIMPL:S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetStreamZOrder(DWORD id,DWORD z) override {
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;
        if(z>=count_ || (!id && z) || (id && !z))return E_INVALIDARG;
        auto *stream=find(id);if(!stream)return MF_E_INVALIDSTREAMNUMBER;
        const auto before=stream->z;
        for(DWORD i=1;i<count_;++i){auto& other=*streams_[i];if(&other==stream)continue;
            if(before<z && before<other.z && other.z<=z)--other.z;
            if(z<before && z<=other.z && other.z<before)++other.z;}
        stream->z=z;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamZOrder(DWORD id,DWORD *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;const auto *stream=find(id);if(!stream)return MF_E_INVALIDSTREAMNUMBER;
        *out=stream->z;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetStreamOutputRect(DWORD id,const MFVideoNormalizedRect *rect) override {
        if(!rect)return E_POINTER;
        if(!id || !valid_rect(*rect))return E_INVALIDARG;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;auto *stream=find(id);if(!stream)return MF_E_INVALIDSTREAMNUMBER;
        stream->rectangle=*rect;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamOutputRect(DWORD id,MFVideoNormalizedRect *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);if(closed_)return MF_E_SHUTDOWN;const auto *stream=find(id);if(!stream)return MF_E_INVALIDSTREAMNUMBER;
        *out=stream->rectangle;return S_OK;
    }
};

HRESULT create_renderer(REFIID iid,void **out,HWND window,bool automatic){
    if(!out)return E_POINTER;
    *out=nullptr;
    auto *renderer=make<Renderer>();if(!renderer)return E_OUTOFMEMORY;
    HRESULT hr=renderer->initialize(window,automatic);
    if(SUCCEEDED(hr))hr=renderer->QueryInterface(iid,out);
    renderer->Release();return hr;
}
}

extern "C" HRESULT WINAPI MFCreateVideoRenderer(REFIID iid,void **out){
    return create_renderer(iid,out,nullptr,false);
}
extern "C" HRESULT WINAPI CreateVideoRendererForWindow(HWND window,IMFMediaSink **out){
    return create_renderer(__uuidof(IMFMediaSink),reinterpret_cast<void **>(out),window,true);
}

#include "guest_mf_evr.inc"
