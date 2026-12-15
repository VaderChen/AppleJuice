// EVR 預設混合器與簡報器（evr.dll：MFCreateVideoMixer／MFCreateVideoPresenter／MFCreateVideoMixerAndPresenter）。
// 由 guest_mf_video_renderer.cpp 引入，與視訊轉譯器共用宿主 Metal 視訊輸出（YUV 轉換、縮放與子串流合成在 GPU）。
// - 混合器（IMFTransform）：主串流（識別碼 0）加最多 15 個子串流；輸出 RGB32／ARGB32。
//   輸出樣本帶有本簡報器的標記時，只把各串流的輸入樣本組成影格掛在樣本上，由簡報器在呈現時直接上傳 Metal 合成；
//   其他樣本則在 Metal 離屏合成後讀回寫入樣本緩衝區（支援 IMF2DBuffer 與一般緩衝區）。
// - 簡報器（IMFVideoPresenter）：以 IMFTopologyServiceLookup 取得時鐘、混合器與 IMediaEventSink，
//   協商輸出型別、向混合器取樣本、依簡報時鐘排程顯示，處理清除、逐格、串流結束（EC_COMPLETE）與 IMFVideoDisplayControl。
// 已知限制：不提供 IDirect3DDeviceManager9（MR_VIDEO_ACCELERATION_SERVICE）；ProcAmp／雜訊與細節濾鏡不支援（能力回報為 0）；
// 不提供 IMFVideoMixerBitmap；交錯視訊不支援。
namespace {
constexpr GUID evr_frame_key{0x4a6b3f10,0x2c7e,0x4d1a,{0x9b,0x61,0x0e,0x5f,0x37,0xa2,0xc4,0x81}};
constexpr GUID evr_frame_iid{0x4a6b3f11,0x2c7e,0x4d1a,{0x9b,0x61,0x0e,0x5f,0x37,0xa2,0xc4,0x81}};
constexpr GUID evr_token_key{0x4a6b3f12,0x2c7e,0x4d1a,{0x9b,0x61,0x0e,0x5f,0x37,0xa2,0xc4,0x81}};
constexpr GUID evr_mixer_iid{0x4a6b3f13,0x2c7e,0x4d1a,{0x9b,0x61,0x0e,0x5f,0x37,0xa2,0xc4,0x81}};
constexpr DWORD evr_stream_limit=MF_VIDEO_OVERLAY_LIMIT+1;
constexpr DWORD presenter_slots=4;
constexpr DWORD no_slot=~0U;
constexpr LONGLONG untimed=static_cast<LONGLONG>(0x8000000000000000ULL);

HRESULT copy_media_type(IMFMediaType *source,IMFMediaType **out){
    if(!source)return E_POINTER;
    Ref<IMFMediaType> copy;
    HRESULT hr=MFCreateMediaType(copy.put());
    if(SUCCEEDED(hr))hr=source->CopyAllItems(copy.get());
    if(SUCCEEDED(hr)){*out=copy.get();(*out)->AddRef();}
    return hr;
}

bool rgb_output(IMFMediaType *type){
    GUID major{},subtype{};
    return type && SUCCEEDED(type->GetMajorType(&major)) && major==MFMediaType_Video &&
           SUCCEEDED(type->GetGUID(MF_MT_SUBTYPE,&subtype)) && (subtype==MFVideoFormat_RGB32 || subtype==MFVideoFormat_ARGB32);
}

// 非委派 IUnknown：未聚合時外部 IUnknown 就是它；聚合時由外部物件持有。
template<class T> struct Inner final : IUnknown {
    T *owner{};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {return owner->query(iid,out);}
    ULONG STDMETHODCALLTYPE AddRef() override {return owner->life_.add();}
    ULONG STDMETHODCALLTYPE Release() override {return owner->life_.release(owner);}
};

template<class T> HRESULT create_aggregate(IUnknown *outer,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=nullptr;
    if(outer && iid!=IID_IUnknown)return CLASS_E_NOAGGREGATION;
    auto *object=make<T>(outer);
    if(!object)return E_OUTOFMEMORY;
    HRESULT hr=object->initialize();
    if(SUCCEEDED(hr))hr=object->inner_.QueryInterface(iid,out);
    object->inner_.Release();
    return hr;
}

// 混合器一次輸出的組成：主串流與依 Z 順序的子串流樣本；簡報器呈現時直接上傳到 Metal 合成。
class Frame final : public IUnknown {
    Lifetime life_;
public:
    struct Layer {
        Ref<IMFSample> sample;
        MfVideoPixels pixels{};
        DWORD id{};
        MFVideoNormalizedRect rect=entire;   // 在主畫面中的位置
        MFVideoNormalizedRect area=entire;   // 子串流的顯示區域（孔徑）
    };
    Layer layers[evr_stream_limit];
    DWORD count{};
    MFVideoNormalizedRect source=entire;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(iid!=IID_IUnknown && iid!=evr_frame_iid)return E_NOINTERFACE;
        *out=this;AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return life_.add();}
    ULONG STDMETHODCALLTYPE Release() override {return life_.release(this);}
    void fill(MfVideoOutputLayout& layout) const {
        for(DWORD i=1;i<count;++i){
            const auto& r=layers[i].rect;const auto& a=layers[i].area;
            layout.overlays[layout.overlay_count++]={layers[i].id,{r.left,r.top,r.right,r.bottom},{a.left,a.top,a.right,a.bottom}};
        }
    }
};

// 宿主圖層集合：只保留目前影格用到的串流圖層，避免已刪除子串流的圖層累積超過宿主上限。
struct LayerSet {
    DWORD ids[evr_stream_limit]{};
    DWORD count{};
    HRESULT apply(IUnknown *output,const Frame& frame){
        for(DWORD i=0;i<count;++i){
            bool keep=false;
            for(DWORD j=0;j<frame.count && !keep;++j)keep=frame.layers[j].id==ids[i];
            if(!keep){const HRESULT hr=ResetVideoOutput(output,ids[i],FALSE);if(FAILED(hr))return hr;}
        }
        count=frame.count;
        for(DWORD j=0;j<frame.count;++j)ids[j]=frame.layers[j].id;
        for(DWORD j=0;j<frame.count;++j){
            const auto& layer=frame.layers[j];
            const HRESULT hr=upload_sample(output,layer.id,layer.pixels,layer.sample.get());
            if(FAILED(hr))return hr;
        }
        return S_OK;
    }
    HRESULT keep_reference(IUnknown *output){
        for(DWORD i=0;i<count;++i)if(ids[i]){const HRESULT hr=ResetVideoOutput(output,ids[i],FALSE);if(FAILED(hr))return hr;}
        ids[0]=0;count=1;return S_OK;
    }
};

class Mixer final : public IMFTransform,public IMFVideoDeviceID,public IMFTopologyServiceLookupClient,
                    public IMFVideoMixerControl2,public IMFGetService,public IMFVideoProcessor,public IMFVideoPositionMapper {
    template<class> friend struct Inner;
    template<class T> friend HRESULT create_aggregate(IUnknown *,REFIID,void **);
    struct Input {
        DWORD id{},z{};
        MFVideoNormalizedRect rect=entire,aperture=entire;
        Ref<IMFMediaType> type;
        MfVideoPixels pixels{};
        Ref<IMFSample> sample;
        Ref<IMFAttributes> attributes;
    };
    Inner<Mixer> inner_;
    IUnknown *outer_;
    Lifetime life_;
    CRITICAL_SECTION lock_;
    Input *inputs_[evr_stream_limit]{};
    DWORD count_{};
    Ref<IMFMediaType> output_type_;
    UINT32 output_width_{},output_height_{};
    LONG output_stride_{};
    Ref<IMFAttributes> attributes_;
    Ref<IUnknown> device_manager_;
    Ref<IUnknown> render_;
    LayerSet layers_;
    DWORD mix_prefs_{};
    COLORREF background_{};

    static void destroy(Input *input){input->~Input();HeapFree(GetProcessHeap(),0,input);}
    Input *find(DWORD id) const {
        for(DWORD i=0;i<count_;++i)if(inputs_[i]->id==id)return inputs_[i];
        return nullptr;
    }
    HRESULT add(DWORD id){
        auto *input=make<Input>();
        if(!input)return E_OUTOFMEMORY;
        input->id=id;input->z=count_;
        const HRESULT hr=MFCreateAttributes(input->attributes.put(),1);
        if(FAILED(hr)){destroy(input);return hr;}
        inputs_[count_++]=input;return S_OK;
    }
    MFVideoNormalizedRect zoom() const {
        MFVideoNormalizedRect value=entire;UINT32 size=0;
        if(FAILED(attributes_->GetBlob(VIDEO_ZOOM_RECT,reinterpret_cast<UINT8 *>(&value),sizeof(value),&size)) ||
           size!=sizeof(value) || !valid_rect(value))value=entire;
        return value;
    }
    // 主串流的來源區域：顯示孔徑內再取 VIDEO_ZOOM_RECT。
    MFVideoNormalizedRect source_rect() const {return inner_rect(inputs_[0]->aperture,zoom());}
    HRESULT compose(Frame **out){
        auto *frame=make<Frame>();
        if(!frame)return E_OUTOFMEMORY;
        frame->layers[0].sample.reset(inputs_[0]->sample.get());
        frame->layers[0].pixels=inputs_[0]->pixels;
        frame->count=1;
        for(DWORD z=1;z<count_;++z)for(DWORD i=1;i<count_;++i){
            const auto& input=*inputs_[i];
            if(input.z!=z || !input.sample || !input.type)continue;
            auto& layer=frame->layers[frame->count++];
            layer.sample.reset(input.sample.get());layer.pixels=input.pixels;layer.id=input.id;layer.rect=input.rect;layer.area=input.aperture;
        }
        frame->source=source_rect();
        *out=frame;return S_OK;
    }
    // Metal 離屏合成後讀回（由下而上 BGRX）寫入輸出樣本。
    HRESULT render(const Frame& frame,IMFSample *sample){
        HRESULT hr=render_?S_OK:MakeVideoOutput(render_.put());
        if(SUCCEEDED(hr))hr=layers_.apply(render_.get(),frame);
        if(FAILED(hr))return hr;
        const auto& s=frame.source;
        MfVideoOutputLayout layout{output_width_,output_height_,background_,0,{s.left,s.top,s.right,s.bottom},
            {0,0,static_cast<int32_t>(output_width_),static_cast<int32_t>(output_height_)},0,{}};
        frame.fill(layout);
        hr=DrawVideoOutput(render_.get(),nullptr,&layout);
        if(FAILED(hr))return hr;
        SIZE size{};BYTE *image=nullptr;DWORD length=0;
        hr=CaptureVideoOutput(render_.get(),&size,&image,&length);
        if(FAILED(hr))return hr;
        const DWORD row=output_width_*4;
        if(!image || size.cx!=static_cast<LONG>(output_width_) || size.cy!=static_cast<LONG>(output_height_) ||
           length!=row*output_height_)hr=E_UNEXPECTED;
        else hr=write(sample,image,row);
        CoTaskMemFree(image);
        return hr;
    }
    HRESULT write(IMFSample *sample,const BYTE *image,DWORD row){
        Ref<IMFMediaBuffer> buffer;
        HRESULT hr=sample->GetBufferByIndex(0,buffer.put());
        if(FAILED(hr))return hr;
        const DWORD height=output_height_;
        Ref<IMF2DBuffer> plane;
        if(SUCCEEDED(plane.query(buffer.get()))){
            BYTE *scan=nullptr;LONG pitch=0;
            hr=plane->Lock2D(&scan,&pitch);
            if(FAILED(hr))return hr;
            if(!scan || static_cast<DWORD>(pitch<0?-pitch:pitch)<row)hr=MF_E_BUFFERTOOSMALL;
            else for(DWORD y=0;y<height;++y)memcpy(scan+static_cast<LONG_PTR>(y)*pitch,image+static_cast<size_t>(height-1-y)*row,row);
            const HRESULT unlocked=plane->Unlock2D();
            return FAILED(hr)?hr:unlocked;
        }
        const DWORD stride=static_cast<DWORD>(output_stride_<0?-output_stride_:output_stride_);
        const UINT64 needed=static_cast<UINT64>(stride)*height;
        BYTE *data=nullptr;DWORD capacity=0,current=0;
        hr=buffer->Lock(&data,&capacity,&current);
        if(FAILED(hr))return hr;
        if(!data || needed>capacity)hr=MF_E_BUFFERTOOSMALL;
        else for(DWORD y=0;y<height;++y){
            const DWORD target=output_stride_<0?height-1-y:y;
            memcpy(data+static_cast<size_t>(target)*stride,image+static_cast<size_t>(height-1-y)*row,row);
        }
        const HRESULT unlocked=buffer->Unlock();
        if(SUCCEEDED(hr))hr=unlocked;
        return SUCCEEDED(hr)?buffer->SetCurrentLength(static_cast<DWORD>(needed)):hr;
    }

public:
    explicit Mixer(IUnknown *outer):outer_(outer?outer:&inner_){inner_.owner=this;InitializeCriticalSection(&lock_);}
    ~Mixer(){for(DWORD i=0;i<count_;++i)destroy(inputs_[i]);DeleteCriticalSection(&lock_);}
    HRESULT initialize(){
        HRESULT hr=MFCreateAttributes(attributes_.put(),2);
        if(SUCCEEDED(hr))hr=attributes_->SetUINT32(MF_SA_D3D_AWARE,1);
        if(SUCCEEDED(hr))hr=add(0);
        return hr;
    }
    HRESULT query(REFIID iid,void **out){
        if(!out)return E_POINTER;
        *out=nullptr;
        if(iid==IID_IUnknown){*out=static_cast<IUnknown *>(&inner_);inner_.AddRef();return S_OK;}
        if(iid==__uuidof(IMFTransform) || iid==evr_mixer_iid)*out=static_cast<IMFTransform *>(this);
        else if(iid==__uuidof(IMFVideoDeviceID))*out=static_cast<IMFVideoDeviceID *>(this);
        else if(iid==__uuidof(IMFTopologyServiceLookupClient))*out=static_cast<IMFTopologyServiceLookupClient *>(this);
        else if(iid==__uuidof(IMFVideoMixerControl) || iid==__uuidof(IMFVideoMixerControl2))*out=static_cast<IMFVideoMixerControl2 *>(this);
        else if(iid==__uuidof(IMFGetService))*out=static_cast<IMFGetService *>(this);
        else if(iid==IID_IMFVideoProcessor)*out=static_cast<IMFVideoProcessor *>(this);
        else if(iid==__uuidof(IMFVideoPositionMapper))*out=static_cast<IMFVideoPositionMapper *>(this);
        else return E_NOINTERFACE;
        static_cast<IUnknown *>(*out)->AddRef();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {return outer_->QueryInterface(iid,out);}
    ULONG STDMETHODCALLTYPE AddRef() override {return outer_->AddRef();}
    ULONG STDMETHODCALLTYPE Release() override {return outer_->Release();}

    // IMFTransform
    HRESULT STDMETHODCALLTYPE GetStreamLimits(DWORD *input_min,DWORD *input_max,DWORD *output_min,DWORD *output_max) override {
        if(!input_min || !input_max || !output_min || !output_max)return E_POINTER;
        *input_min=1;*input_max=evr_stream_limit;*output_min=*output_max=1;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamCount(DWORD *inputs,DWORD *outputs) override {
        if(!inputs || !outputs)return E_POINTER;
        Lock lock(lock_);*inputs=count_;*outputs=1;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamIDs(DWORD input_size,DWORD *inputs,DWORD output_size,DWORD *outputs) override {
        if(!inputs || !outputs)return E_POINTER;
        Lock lock(lock_);
        if(input_size<count_ || output_size<1)return MF_E_BUFFERTOOSMALL;
        for(DWORD i=0;i<count_;++i)inputs[i]=inputs_[i]->id;
        outputs[0]=0;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputStreamInfo(DWORD id,MFT_INPUT_STREAM_INFO *info) override {
        if(!info)return E_POINTER;
        Lock lock(lock_);if(!find(id))return MF_E_INVALIDSTREAMNUMBER;
        *info={};
        if(id)info->dwFlags=MFT_INPUT_STREAM_REMOVABLE|MFT_INPUT_STREAM_OPTIONAL;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStreamInfo(DWORD id,MFT_OUTPUT_STREAM_INFO *info) override {
        if(!info)return E_POINTER;
        if(id)return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        *info={};
        info->dwFlags=MFT_OUTPUT_STREAM_WHOLE_SAMPLES|MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER|MFT_OUTPUT_STREAM_FIXED_SAMPLE_SIZE;
        if(output_type_)info->cbSize=static_cast<DWORD>((output_stride_<0?-output_stride_:output_stride_)*output_height_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAttributes(IMFAttributes **out) override {
        if(!out)return E_POINTER;
        *out=attributes_.get();(*out)->AddRef();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputStreamAttributes(DWORD id,IMFAttributes **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;Lock lock(lock_);
        auto *input=find(id);if(!input)return MF_E_INVALIDSTREAMNUMBER;
        *out=input->attributes.get();(*out)->AddRef();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStreamAttributes(DWORD,IMFAttributes **) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE DeleteInputStream(DWORD id) override {
        Lock lock(lock_);
        DWORD i=0;while(i<count_ && inputs_[i]->id!=id)++i;
        if(i==count_)return MF_E_INVALIDSTREAMNUMBER;
        if(!id)return MF_E_INVALIDREQUEST;
        auto *input=inputs_[i];
        for(DWORD j=1;j<count_;++j)if(inputs_[j]->z>input->z)--inputs_[j]->z;
        for(;i+1<count_;++i)inputs_[i]=inputs_[i+1];
        inputs_[--count_]=nullptr;destroy(input);return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddInputStreams(DWORD count,DWORD *ids) override {
        if(!ids)return E_POINTER;
        Lock lock(lock_);
        if(!count || count>evr_stream_limit-count_)return E_INVALIDARG;
        for(DWORD i=0;i<count;++i){
            if(!ids[i] || find(ids[i]))return E_INVALIDARG;
            for(DWORD j=0;j<i;++j)if(ids[j]==ids[i])return E_INVALIDARG;
        }
        const DWORD before=count_;
        for(DWORD i=0;i<count;++i){
            const HRESULT hr=add(ids[i]);
            if(FAILED(hr)){while(count_>before)destroy(inputs_[--count_]),inputs_[count_]=nullptr;return hr;}
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputAvailableType(DWORD id,DWORD index,IMFMediaType **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        {Lock lock(lock_);if(!find(id))return MF_E_INVALIDSTREAMNUMBER;}
        if(index>MF_VIDEO_BGR24)return MF_E_NO_MORE_TYPES;
        Ref<IMFMediaType> type;
        HRESULT hr=MFCreateMediaType(type.put());
        if(SUCCEEDED(hr))hr=type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);
        if(SUCCEEDED(hr))hr=type->SetGUID(MF_MT_SUBTYPE,*video_formats[index]);
        if(SUCCEEDED(hr)){*out=type.get();(*out)->AddRef();}
        return hr;
    }
    HRESULT STDMETHODCALLTYPE GetOutputAvailableType(DWORD id,DWORD index,IMFMediaType **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(id)return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        const auto& reference=*inputs_[0];
        if(!reference.type)return MF_E_TRANSFORM_TYPE_NOT_SET;
        if(index>1)return MF_E_NO_MORE_TYPES;
        Ref<IMFMediaType> type;
        HRESULT hr=copy_media_type(reference.type.get(),type.put());
        // 輸出大小取顯示孔徑（不含解碼器的對齊填充）；輸出整個畫面都是顯示區域，不帶孔徑屬性。
        const auto& a=reference.aperture;
        const SIZE shown=area_size(a,reference.pixels.width,reference.pixels.height);
        const UINT32 width=static_cast<UINT32>(shown.cx),height=static_cast<UINT32>(shown.cy);
        if(SUCCEEDED(hr))hr=MFSetAttributeSize(type.get(),MF_MT_FRAME_SIZE,width,height);
        if(SUCCEEDED(hr)){
            (void)type->DeleteItem(MF_MT_MINIMUM_DISPLAY_APERTURE);(void)type->DeleteItem(MF_MT_GEOMETRIC_APERTURE);
            (void)type->DeleteItem(MF_MT_PAN_SCAN_APERTURE);(void)type->DeleteItem(MF_MT_PAN_SCAN_ENABLED);
        }
        if(SUCCEEDED(hr))hr=type->SetGUID(MF_MT_SUBTYPE,index?MFVideoFormat_ARGB32:MFVideoFormat_RGB32);
        if(SUCCEEDED(hr))hr=type->SetUINT32(MF_MT_DEFAULT_STRIDE,width*4);
        if(SUCCEEDED(hr))hr=type->SetUINT32(MF_MT_SAMPLE_SIZE,width*4*height);
        if(SUCCEEDED(hr))hr=type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES,1);
        if(SUCCEEDED(hr))hr=type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT,1);
        if(SUCCEEDED(hr))hr=type->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive);
        if(SUCCEEDED(hr))hr=type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE,MFNominalRange_0_255);
        if(SUCCEEDED(hr))(void)type->DeleteItem(MF_MT_YUV_MATRIX);
        if(SUCCEEDED(hr)){*out=type.get();(*out)->AddRef();}
        return hr;
    }
    HRESULT STDMETHODCALLTYPE SetInputType(DWORD id,IMFMediaType *type,DWORD flags) override {
        if(flags&~static_cast<DWORD>(MFT_SET_TYPE_TEST_ONLY))return E_INVALIDARG;
        Lock lock(lock_);
        auto *input=find(id);if(!input)return MF_E_INVALIDSTREAMNUMBER;
        if(input->sample)return MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;
        MfVideoPixels pixels{};
        if(type){const HRESULT hr=format_of(type,pixels);if(FAILED(hr))return hr;}
        if(flags&MFT_SET_TYPE_TEST_ONLY)return S_OK;
        Ref<IMFMediaType> copy;
        if(type){const HRESULT hr=copy_media_type(type,copy.put());if(FAILED(hr))return hr;}
        input->type.reset(copy.get());input->pixels=pixels;
        input->aperture=type?aperture_of(copy.get(),pixels.width,pixels.height):entire;
        if(!id)output_type_.reset();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOutputType(DWORD id,IMFMediaType *type,DWORD flags) override {
        if(flags&~static_cast<DWORD>(MFT_SET_TYPE_TEST_ONLY))return E_INVALIDARG;
        if(id)return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        if(!inputs_[0]->type)return MF_E_TRANSFORM_TYPE_NOT_SET;
        if(!type){if(!(flags&MFT_SET_TYPE_TEST_ONLY))output_type_.reset();return S_OK;}
        MfVideoPixels pixels{};
        if(!rgb_output(type) || FAILED(format_of(type,pixels)))return MF_E_INVALIDMEDIATYPE;
        if(flags&MFT_SET_TYPE_TEST_ONLY)return S_OK;
        Ref<IMFMediaType> copy;
        const HRESULT hr=copy_media_type(type,copy.put());
        if(FAILED(hr))return hr;
        output_type_.reset(copy.get());
        output_width_=pixels.width;output_height_=pixels.height;
        output_stride_=pixels.flags&MF_VIDEO_BOTTOM_UP?-static_cast<LONG>(pixels.stride):static_cast<LONG>(pixels.stride);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInputCurrentType(DWORD id,IMFMediaType **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;Lock lock(lock_);
        auto *input=find(id);if(!input)return MF_E_INVALIDSTREAMNUMBER;
        if(!input->type)return MF_E_TRANSFORM_TYPE_NOT_SET;
        return copy_media_type(input->type.get(),out);
    }
    HRESULT STDMETHODCALLTYPE GetOutputCurrentType(DWORD id,IMFMediaType **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(id)return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);if(!output_type_)return MF_E_TRANSFORM_TYPE_NOT_SET;
        return copy_media_type(output_type_.get(),out);
    }
    HRESULT STDMETHODCALLTYPE GetInputStatus(DWORD id,DWORD *flags) override {
        if(!flags)return E_POINTER;
        Lock lock(lock_);
        auto *input=find(id);if(!input)return MF_E_INVALIDSTREAMNUMBER;
        *flags=id && input->type?MFT_INPUT_STATUS_ACCEPT_DATA:!input->sample && input->type?MFT_INPUT_STATUS_ACCEPT_DATA:0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOutputStatus(DWORD *flags) override {
        if(!flags)return E_POINTER;
        Lock lock(lock_);
        if(!output_type_)return MF_E_TRANSFORM_TYPE_NOT_SET;
        *flags=inputs_[0]->sample?MFT_OUTPUT_STATUS_SAMPLE_READY:0;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOutputBounds(LONGLONG,LONGLONG) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE ProcessEvent(DWORD,IMFMediaEvent *) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE ProcessMessage(MFT_MESSAGE_TYPE message,ULONG_PTR param) override {
        Lock lock(lock_);
        switch(message){
        case MFT_MESSAGE_COMMAND_FLUSH:
            for(DWORD i=0;i<count_;++i)inputs_[i]->sample.reset();
            return S_OK;
        case MFT_MESSAGE_COMMAND_DRAIN:
            // 主串流最多只保留一個樣本，下一次 ProcessOutput 就會輸出；子串流樣本不單獨輸出。
            return S_OK;
        case MFT_MESSAGE_SET_D3D_MANAGER:
            device_manager_.reset(reinterpret_cast<IUnknown *>(param));
            return S_OK;
        case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
        case MFT_MESSAGE_NOTIFY_END_STREAMING:
        case MFT_MESSAGE_NOTIFY_START_OF_STREAM:
        case MFT_MESSAGE_NOTIFY_END_OF_STREAM:
            return S_OK;
        default:
            return E_NOTIMPL;
        }
    }
    HRESULT STDMETHODCALLTYPE ProcessInput(DWORD id,IMFSample *sample,DWORD flags) override {
        if(!sample)return E_POINTER;
        if(flags)return E_INVALIDARG;
        Lock lock(lock_);
        auto *input=find(id);if(!input)return MF_E_INVALIDSTREAMNUMBER;
        if(!input->type)return MF_E_TRANSFORM_TYPE_NOT_SET;
        // 子串流保留最新一張與主串流合成；主串流一次只收一張，輸出後才接受下一張。
        if(!id && input->sample)return MF_E_NOTACCEPTING;
        input->sample.reset(sample);return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ProcessOutput(DWORD flags,DWORD count,MFT_OUTPUT_DATA_BUFFER *buffers,DWORD *status) override {
        if(!buffers || !status)return E_POINTER;
        *status=0;
        if(flags || count!=1)return E_INVALIDARG;
        buffers[0].dwStatus=0;buffers[0].pEvents=nullptr;
        if(buffers[0].dwStreamID)return MF_E_INVALIDSTREAMNUMBER;
        auto *sample=buffers[0].pSample;
        if(!sample)return E_INVALIDARG;
        Lock lock(lock_);
        if(!output_type_)return MF_E_TRANSFORM_TYPE_NOT_SET;
        auto& reference=*inputs_[0];
        if(!reference.sample)return MF_E_TRANSFORM_NEED_MORE_INPUT;
        Frame *raw=nullptr;
        HRESULT hr=compose(&raw);
        if(FAILED(hr))return hr;
        Ref<IUnknown> frame;frame.reset(raw);raw->Release();
        UINT32 token=0;
        if(SUCCEEDED(sample->GetUINT32(evr_token_key,&token)) && token)hr=sample->SetUnknown(evr_frame_key,frame.get());
        else hr=render(*static_cast<Frame *>(frame.get()),sample);
        LONGLONG value=0;
        if(SUCCEEDED(hr) && SUCCEEDED(reference.sample->GetSampleTime(&value)))hr=sample->SetSampleTime(value);
        if(SUCCEEDED(hr) && SUCCEEDED(reference.sample->GetSampleDuration(&value)))hr=sample->SetSampleDuration(value);
        reference.sample.reset();
        return hr;
    }

    // IMFVideoDeviceID
    HRESULT STDMETHODCALLTYPE GetDeviceID(IID *out) override {
        if(!out)return E_POINTER;
        *out=IID_IDirect3DDevice9;return S_OK;
    }

    // IMFTopologyServiceLookupClient：裝置管理員為選用（本實作不需要 Direct3D 9 裝置）。
    HRESULT STDMETHODCALLTYPE InitServicePointers(IMFTopologyServiceLookup *lookup) override {
        if(!lookup)return E_POINTER;
        IUnknown *manager=nullptr;DWORD count=1;
        if(FAILED(lookup->LookupService(MF_SERVICE_LOOKUP_GLOBAL,0,MR_VIDEO_ACCELERATION_SERVICE,IID_IDirect3DDeviceManager9,
                                        reinterpret_cast<void **>(&manager),&count)))manager=nullptr;
        Lock lock(lock_);
        device_manager_.reset(manager);
        if(manager)manager->Release();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ReleaseServicePointers() override {Lock lock(lock_);device_manager_.reset();return S_OK;}

    // IMFVideoMixerControl2
    HRESULT STDMETHODCALLTYPE SetStreamZOrder(DWORD id,DWORD z) override {
        Lock lock(lock_);
        auto *input=find(id);if(!input)return MF_E_INVALIDSTREAMNUMBER;
        if(z>=count_ || (!id && z) || (id && !z))return E_INVALIDARG;
        const auto before=input->z;
        for(DWORD i=1;i<count_;++i){auto& other=*inputs_[i];if(&other==input)continue;
            if(before<z && before<other.z && other.z<=z)--other.z;
            if(z<before && z<=other.z && other.z<before)++other.z;}
        input->z=z;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamZOrder(DWORD id,DWORD *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);auto *input=find(id);if(!input)return MF_E_INVALIDSTREAMNUMBER;
        *out=input->z;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetStreamOutputRect(DWORD id,const MFVideoNormalizedRect *rect) override {
        if(!rect)return E_POINTER;
        if(!valid_rect(*rect))return E_INVALIDARG;
        Lock lock(lock_);auto *input=find(id);if(!input)return MF_E_INVALIDSTREAMNUMBER;
        // 主串流永遠鋪滿輸出；只有子串流可以放到輸出的部分區域。
        if(!id && (rect->left!=0 || rect->top!=0 || rect->right!=1 || rect->bottom!=1))return E_INVALIDARG;
        input->rect=*rect;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamOutputRect(DWORD id,MFVideoNormalizedRect *out) override {
        if(!out)return E_POINTER;
        Lock lock(lock_);auto *input=find(id);if(!input)return MF_E_INVALIDSTREAMNUMBER;
        *out=input->rect;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetMixingPrefs(DWORD flags) override {
        if(flags&~static_cast<DWORD>(MFVideoMixPrefs_Mask))return E_INVALIDARG;
        Lock lock(lock_);mix_prefs_=flags;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMixingPrefs(DWORD *flags) override {
        if(!flags)return E_POINTER;
        Lock lock(lock_);*flags=mix_prefs_;return S_OK;
    }

    // IMFGetService
    HRESULT STDMETHODCALLTYPE GetService(REFGUID service,REFIID iid,void **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        const bool mixing=service==MR_VIDEO_MIXER_SERVICE;
        if(!mixing && service!=MR_VIDEO_RENDER_SERVICE)return MF_E_UNSUPPORTED_SERVICE;
        if(iid==__uuidof(IMFVideoPositionMapper) ||
           (mixing && (iid==__uuidof(IMFVideoMixerControl) || iid==__uuidof(IMFVideoMixerControl2) || iid==IID_IMFVideoProcessor)))
            return query(iid,out);
        return E_NOINTERFACE;
    }

    // IMFVideoProcessor：GPU 做 YUV→RGB、縮放與子串流合成；沒有 ProcAmp 與濾鏡能力。
    HRESULT STDMETHODCALLTYPE GetAvailableVideoProcessorModes(UINT *count,GUID **modes) override {
        if(!count || !modes)return E_POINTER;
        *count=0;*modes=static_cast<GUID *>(CoTaskMemAlloc(sizeof(GUID)));
        if(!*modes)return E_OUTOFMEMORY;
        **modes=DXVA2_VideoProcProgressiveDevice;*count=1;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVideoProcessorCaps(GUID *mode,DXVA2_VideoProcessorCaps *caps) override {
        if(!mode || !caps)return E_POINTER;
        if(*mode!=DXVA2_VideoProcProgressiveDevice)return E_INVALIDARG;
        *caps={};
        caps->DeviceCaps=DXVA2_VPDev_HardwareDevice;caps->InputPool=D3DPOOL_DEFAULT;
        caps->VideoProcessorOperations=DXVA2_VideoProcess_YUV2RGB|DXVA2_VideoProcess_StretchX|DXVA2_VideoProcess_StretchY|
            DXVA2_VideoProcess_SubRects|DXVA2_VideoProcess_SubStreams|DXVA2_VideoProcess_SubStreamsExtended|DXVA2_VideoProcess_YUV2RGBExtended;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVideoProcessorMode(GUID *mode) override {
        if(!mode)return E_POINTER;
        *mode=DXVA2_VideoProcProgressiveDevice;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetVideoProcessorMode(GUID *mode) override {
        if(!mode)return E_POINTER;
        return *mode==DXVA2_VideoProcProgressiveDevice?S_OK:E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE GetProcAmpRange(DWORD,DXVA2_ValueRange *range) override {return range?E_INVALIDARG:E_POINTER;}
    HRESULT STDMETHODCALLTYPE GetProcAmpValues(DWORD flags,DXVA2_ProcAmpValues *values) override {
        if(!values)return E_POINTER;
        return flags?E_INVALIDARG:S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetProcAmpValues(DWORD flags,DXVA2_ProcAmpValues *values) override {
        if(!values)return E_POINTER;
        return flags?E_INVALIDARG:S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFilteringRange(DWORD,DXVA2_ValueRange *range) override {return range?E_INVALIDARG:E_POINTER;}
    HRESULT STDMETHODCALLTYPE GetFilteringValue(DWORD,DXVA2_Fixed32 *value) override {return value?E_INVALIDARG:E_POINTER;}
    HRESULT STDMETHODCALLTYPE SetFilteringValue(DWORD,DXVA2_Fixed32 *value) override {return value?E_INVALIDARG:E_POINTER;}
    HRESULT STDMETHODCALLTYPE GetBackgroundColor(COLORREF *color) override {
        if(!color)return E_POINTER;
        Lock lock(lock_);*color=background_;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetBackgroundColor(COLORREF color) override {
        Lock lock(lock_);background_=color&0xffffffU;return S_OK;
    }

    // IMFVideoPositionMapper：輸出正規化座標換算成指定輸入串流的正規化座標。
    HRESULT STDMETHODCALLTYPE MapOutputCoordinateToInputStream(float x,float y,DWORD output,DWORD input,float *x_in,float *y_in) override {
        if(!x_in || !y_in)return E_POINTER;
        if(output)return MF_E_INVALIDSTREAMNUMBER;
        Lock lock(lock_);
        if(input>=count_)return MF_E_INVALIDSTREAMNUMBER;
        if(!output_type_)return MF_E_TRANSFORM_TYPE_NOT_SET;
        if(!input){
            const auto r=source_rect();
            *x_in=r.left+x*(r.right-r.left);*y_in=r.top+y*(r.bottom-r.top);
        }else{
            // 先換算到子串流在主畫面中的位置，再對應到子串流的顯示區域（孔徑）。
            const auto& r=inputs_[input]->rect;const auto& a=inputs_[input]->aperture;
            const float u=(x-r.left)/(r.right-r.left),v=(y-r.top)/(r.bottom-r.top);
            *x_in=a.left+u*(a.right-a.left);*y_in=a.top+v*(a.bottom-a.top);
        }
        return S_OK;
    }
};

class Presenter final : public VideoDisplay<Presenter>,public IMFVideoPresenter,public IMFVideoDeviceID,
                        public IMFTopologyServiceLookupClient,public IMFGetService,public IMFAsyncCallback {
    friend class VideoDisplay<Presenter>;
    template<class> friend struct Inner;
    template<class T> friend HRESULT create_aggregate(IUnknown *,REFIID,void **);
    struct Slot {
        Ref<IMFSample> sample;
        LONGLONG time{};
        bool timed{},busy{};
    };
    struct Note {long code;LONG_PTR param;};
    Inner<Presenter> inner_;
    IUnknown *outer_;
    Lifetime life_;
    Ref<IMFClock> clock_;
    Ref<IMFTransform> mixer_;
    Ref<IMediaEventSink> events_;
    Ref<IMFMediaType> type_;
    MfVideoPixels pixels_{};
    Ref<IUnknown> current_;
    LayerSet layers_;
    Slot slots_[presenter_slots];
    DWORD queue_[presenter_slots]{};
    DWORD queued_{};
    DWORD step_{};
    float rate_{1};
    MFCLOCK_STATE state_{MFCLOCK_STATE_STOPPED};
    bool ours_{},end_of_stream_{},complete_sent_{},previewed_{};
    IMFAsyncResult *pending_{};
    MFWORKITEM_KEY pending_key_{};
    Note notes_[4]{};
    DWORD note_count_{};

    const MfVideoPixels *native() const {return type_?&pixels_:nullptr;}
    // 混合器的輸出已是主串流顯示區域的大小。
    MFVideoNormalizedRect display_area() const {return entire;}
    const Frame *frame() const {return current_?static_cast<const Frame *>(static_cast<IUnknown *>(current_.get())):nullptr;}
    void overlays(MfVideoOutputLayout& layout) const {if(const auto *f=frame())f->fill(layout);}
    // 混合器縮放矩形（VIDEO_ZOOM_RECT）再套用顯示控制的來源矩形。
    MFVideoNormalizedRect map_source(const MFVideoNormalizedRect& s) const {
        const auto *f=frame();if(!f)return s;
        const auto& z=f->source;const float w=z.right-z.left,h=z.bottom-z.top;
        return {z.left+s.left*w,z.top+s.top*h,z.left+s.right*w,z.top+s.bottom*h};
    }
    void note(long code,LONG_PTR param){if(note_count_<4)notes_[note_count_++]={code,param};}
    // 在鎖內執行，解鎖後才送出 IMediaEventSink 通知，避免 EVR 在通知中回呼簡報器時死結。
    template<class F> HRESULT run(F body){
        Ref<IMediaEventSink> sink;Note notes[4];DWORD count=0;HRESULT hr;
        {
            Lock lock(lock_);
            hr=body();
            count=note_count_;note_count_=0;
            for(DWORD i=0;i<count;++i)notes[i]=notes_[i];
            sink.reset(events_.get());
        }
        if(sink)for(DWORD i=0;i<count;++i)sink->Notify(notes[i].code,notes[i].param,0);
        return hr;
    }
    void cancel(){if(pending_){pending_=nullptr;MFCancelWorkItem(pending_key_);}}
    HRESULT schedule(LONGLONG wait){
        cancel();
        const LONGLONG milliseconds=wait>0?1+(wait-1)/10000:1;
        Ref<IMFAsyncResult> result;
        HRESULT hr=MFCreateAsyncResult(nullptr,this,nullptr,result.put());
        if(SUCCEEDED(hr))hr=MFScheduleWorkItemEx(result.get(),-milliseconds,&pending_key_);
        if(SUCCEEDED(hr))pending_=result.get();
        return hr;
    }
    void release(DWORD slot){
        auto& s=slots_[slot];
        if(s.sample)(void)s.sample->DeleteItem(evr_frame_key);
        s.busy=false;
    }
    DWORD pop(){
        const DWORD slot=queue_[0];
        for(DWORD i=1;i<queued_;++i)queue_[i-1]=queue_[i];
        --queued_;return slot;
    }
    void flush(){
        cancel();
        while(queued_)release(pop());
        previewed_=false;
    }
    void reset_pool(){
        flush();
        for(auto& s:slots_){s.sample.reset();s.busy=false;}
    }
    void check_complete(){
        if(end_of_stream_ && !queued_ && !complete_sent_){complete_sent_=true;note(EC_COMPLETE,S_OK);}
    }
    HRESULT make_sample(Slot& s){
        HRESULT hr=MFCreateSample(s.sample.put());
        if(FAILED(hr))return hr;
        // 本實作的混合器只需標記，影格內容留在輸入樣本由 GPU 合成；外部混合器則寫入 RGB32 緩衝區。
        if(ours_)return s.sample->SetUINT32(evr_token_key,1);
        Ref<IMFMediaBuffer> buffer;
        hr=MFCreateMemoryBuffer(pixels_.stride*pixels_.height,buffer.put());
        if(SUCCEEDED(hr))hr=s.sample->AddBuffer(buffer.get());
        if(FAILED(hr))s.sample.reset();
        return hr;
    }
    HRESULT negotiate(){
        if(!mixer_)return MF_E_INVALIDREQUEST;
        reset_pool();
        type_.reset();current_.reset();
        for(DWORD index=0;;++index){
            Ref<IMFMediaType> candidate;
            HRESULT hr=mixer_->GetOutputAvailableType(0,index,candidate.put());
            if(hr==MF_E_NO_MORE_TYPES)return MF_E_INVALIDMEDIATYPE;
            if(FAILED(hr))return hr;
            MfVideoPixels pixels{};
            if(!rgb_output(candidate.get()) || FAILED(format_of(candidate.get(),pixels)))continue;
            Ref<IMFMediaType> mine;
            hr=copy_media_type(candidate.get(),mine.put());
            if(FAILED(hr))return hr;
            if(FAILED(mixer_->SetOutputType(0,mine.get(),MFT_SET_TYPE_TEST_ONLY)))continue;
            hr=mixer_->SetOutputType(0,mine.get(),0);
            if(FAILED(hr))return hr;
            type_.reset(mine.get());pixels_=pixels;
            return S_OK;
        }
    }
    // 向混合器取出所有可用影格，放進呈現佇列。
    HRESULT pull(){
        if(!mixer_ || !type_)return S_OK;
        for(;;){
            DWORD slot=0;while(slot<presenter_slots && slots_[slot].busy)++slot;
            if(slot==presenter_slots)return S_OK;
            auto& s=slots_[slot];
            HRESULT hr=s.sample?S_OK:make_sample(s);
            if(FAILED(hr))return hr;
            // 主串流樣本沒有時間戳記時混合器不設定輸出時間；先放入哨兵值，區分重複使用的樣本留下的舊時間。
            hr=s.sample->SetSampleTime(untimed);
            if(FAILED(hr))return hr;
            MFT_OUTPUT_DATA_BUFFER buffer{0,s.sample.get(),0,nullptr};DWORD status=0;
            hr=mixer_->ProcessOutput(0,1,&buffer,&status);
            if(buffer.pEvents)buffer.pEvents->Release();
            if(hr==MF_E_TRANSFORM_NEED_MORE_INPUT)return S_OK;
            if(hr==MF_E_TRANSFORM_STREAM_CHANGE){hr=negotiate();if(FAILED(hr))return hr;continue;}
            if(FAILED(hr)){(void)s.sample->DeleteItem(evr_frame_key);return hr;}
            LONGLONG time=0;
            s.timed=SUCCEEDED(s.sample->GetSampleTime(&time)) && time!=untimed;s.time=s.timed?time:0;s.busy=true;
            queue_[queued_++]=slot;
        }
    }
    HRESULT present(DWORD slot){
        auto& s=slots_[slot];
        IUnknown *object=nullptr;
        HRESULT hr;
        if(SUCCEEDED(s.sample->GetUnknown(evr_frame_key,evr_frame_iid,reinterpret_cast<void **>(&object))) && object){
            current_.reset(object);object->Release();
            hr=layers_.apply(output_.get(),*frame());
        }else{
            current_.reset();
            hr=layers_.keep_reference(output_.get());
            if(SUCCEEDED(hr))hr=upload_sample(output_.get(),0,pixels_,s.sample.get());
        }
        if(FAILED(hr))return hr;
        last_time_=s.time;previewed_=true; // flush 後已有影格上屏：暫停期間保持這張，不提前呈現佇列頭
        return draw();
    }
    bool due(const Slot& s,LONGLONG now) const {
        if(!clock_ || !s.timed)return true;
        return rate_<0?s.time>=now:s.time<=now;
    }
    HRESULT pump(){
        cancel();
        HRESULT hr=pull();
        if(FAILED(hr))return hr;
        if(step_){
            // 逐格：不依時鐘，跳過前 N-1 張、顯示第 N 張後通知 EC_STEP_COMPLETE。
            while(queued_ && step_){
                const DWORD slot=pop();
                if(!--step_){hr=present(slot);note(EC_STEP_COMPLETE,FALSE);}
                release(slot);
                if(FAILED(hr))return hr;
                hr=pull();
                if(FAILED(hr))return hr;
            }
            check_complete();
            return S_OK;
        }
        if(state_!=MFCLOCK_STATE_RUNNING){
            // 暫停或停止後重新定位：先顯示第一張並消耗它（之後逐格從下一張算起），其餘影格開始播放時再依時間呈現。
            if(queued_ && !previewed_){
                const DWORD slot=pop();hr=present(slot);release(slot);
                if(SUCCEEDED(hr))hr=pull();
            }
            return hr;
        }
        LONGLONG now=0;MFTIME system=0;
        if(clock_){hr=clock_->GetCorrelatedTime(0,&now,&system);if(FAILED(hr))return hr;}
        DWORD show=no_slot;
        while(queued_ && due(slots_[queue_[0]],now)){
            if(show!=no_slot)release(show);
            show=pop();
        }
        if(show!=no_slot){
            hr=present(show);release(show);
            if(FAILED(hr))return hr;
            hr=pull();
            if(FAILED(hr))return hr;
        }
        if(queued_){
            const auto& head=slots_[queue_[0]];
            if(due(head,now))return schedule(0);
            if(rate_!=0){
                const LONGLONG distance=head.time>now?head.time-now:now-head.time;
                const float speed=rate_<0?-rate_:rate_;
                return schedule(static_cast<LONGLONG>(static_cast<double>(distance)/speed));
            }
        }
        check_complete();
        return S_OK;
    }

public:
    explicit Presenter(IUnknown *outer):outer_(outer?outer:&inner_){inner_.owner=this;aspect_=MFVideoARMode_PreservePicture;}
    ~Presenter()=default;
    HRESULT initialize(){return MakeVideoOutput(output_.put());}
    HRESULT query(REFIID iid,void **out){
        if(!out)return E_POINTER;
        *out=nullptr;
        if(iid==IID_IUnknown){*out=static_cast<IUnknown *>(&inner_);inner_.AddRef();return S_OK;}
        if(iid==__uuidof(IMFVideoPresenter) || iid==__uuidof(IMFClockStateSink))*out=static_cast<IMFVideoPresenter *>(this);
        else if(iid==__uuidof(IMFVideoDeviceID))*out=static_cast<IMFVideoDeviceID *>(this);
        else if(iid==__uuidof(IMFTopologyServiceLookupClient))*out=static_cast<IMFTopologyServiceLookupClient *>(this);
        else if(iid==__uuidof(IMFVideoDisplayControl))*out=static_cast<IMFVideoDisplayControl *>(this);
        else if(iid==__uuidof(IMFGetService))*out=static_cast<IMFGetService *>(this);
        else return E_NOINTERFACE;
        static_cast<IUnknown *>(*out)->AddRef();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void **out) override {return outer_->QueryInterface(iid,out);}
    ULONG STDMETHODCALLTYPE AddRef() override {return outer_->AddRef();}
    ULONG STDMETHODCALLTYPE Release() override {return outer_->Release();}

    // IMFClockStateSink
    HRESULT STDMETHODCALLTYPE OnClockStart(MFTIME,LONGLONG offset) override {
        return run([&]{
            // 只有播放或暫停中以新位置開始才是 seek；從停止狀態開始時保留 preroll 期間取出的影格。
            if(state_!=MFCLOCK_STATE_STOPPED && offset!=current_position)flush();
            state_=MFCLOCK_STATE_RUNNING;return pump();
        });
    }
    HRESULT STDMETHODCALLTYPE OnClockStop(MFTIME) override {
        return run([&]{state_=MFCLOCK_STATE_STOPPED;step_=0;flush();return S_OK;});
    }
    HRESULT STDMETHODCALLTYPE OnClockPause(MFTIME) override {
        return run([&]{state_=MFCLOCK_STATE_PAUSED;cancel();return S_OK;});
    }
    HRESULT STDMETHODCALLTYPE OnClockRestart(MFTIME) override {
        return run([&]{state_=MFCLOCK_STATE_RUNNING;return pump();});
    }
    HRESULT STDMETHODCALLTYPE OnClockSetRate(MFTIME,float rate) override {
        return run([&]{rate_=rate;return state_==MFCLOCK_STATE_RUNNING?pump():S_OK;});
    }

    // IMFVideoPresenter
    HRESULT STDMETHODCALLTYPE ProcessMessage(MFVP_MESSAGE_TYPE message,ULONG_PTR param) override {
        return run([&]()->HRESULT{
            switch(message){
            case MFVP_MESSAGE_FLUSH:
                flush();return S_OK;
            case MFVP_MESSAGE_INVALIDATEMEDIATYPE:
                return negotiate();
            case MFVP_MESSAGE_PROCESSINPUTNOTIFY:
                if(!mixer_)return MF_E_INVALIDREQUEST;
                if(!type_)return MF_E_TRANSFORM_TYPE_NOT_SET;
                return pump();
            case MFVP_MESSAGE_BEGINSTREAMING:
                end_of_stream_=complete_sent_=false;return S_OK;
            case MFVP_MESSAGE_ENDSTREAMING:
                return S_OK;
            case MFVP_MESSAGE_ENDOFSTREAM:{
                end_of_stream_=true;complete_sent_=false;
                if(mixer_){const HRESULT hr=mixer_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN,0);if(FAILED(hr))return hr;}
                return pump();
            }
            case MFVP_MESSAGE_STEP:
                if(!param || param>0xffffffffU)return E_INVALIDARG;
                step_=static_cast<DWORD>(param);return pump();
            case MFVP_MESSAGE_CANCELSTEP:
                step_=0;return S_OK;
            default:
                return E_INVALIDARG;
            }
        });
    }
    HRESULT STDMETHODCALLTYPE GetCurrentMediaType(IMFVideoMediaType **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;Lock lock(lock_);
        if(!type_)return MF_E_NOT_INITIALIZED;
        return type_->QueryInterface(__uuidof(IMFVideoMediaType),reinterpret_cast<void **>(out));
    }

    // IMFVideoDeviceID
    HRESULT STDMETHODCALLTYPE GetDeviceID(IID *out) override {
        if(!out)return E_POINTER;
        *out=IID_IDirect3DDevice9;return S_OK;
    }

    // IMFTopologyServiceLookupClient：時鐘選用；混合器與 IMediaEventSink 必須存在。
    HRESULT STDMETHODCALLTYPE InitServicePointers(IMFTopologyServiceLookup *lookup) override {
        if(!lookup)return E_POINTER;
        {Lock lock(lock_);if(state_!=MFCLOCK_STATE_STOPPED)return MF_E_INVALIDREQUEST;}
        const auto find=[&](REFGUID service,REFIID iid,IUnknown **out){
            DWORD count=1;*out=nullptr;
            const HRESULT hr=lookup->LookupService(MF_SERVICE_LOOKUP_GLOBAL,0,service,iid,reinterpret_cast<void **>(out),&count);
            if(FAILED(hr))*out=nullptr;
            return SUCCEEDED(hr) && !*out?E_NOINTERFACE:hr;
        };
        IUnknown *clock=nullptr,*mixer=nullptr,*events=nullptr;
        (void)find(MR_VIDEO_RENDER_SERVICE,__uuidof(IMFClock),&clock);
        HRESULT hr=find(MR_VIDEO_MIXER_SERVICE,__uuidof(IMFTransform),&mixer);
        if(SUCCEEDED(hr))hr=find(MR_VIDEO_RENDER_SERVICE,IID_IMediaEventSink,&events);
        bool ours=false;
        if(SUCCEEDED(hr)){
            Ref<IMFVideoDeviceID> device;IID id{};
            if(FAILED(device.query(mixer)) || FAILED(device->GetDeviceID(&id)) || id!=IID_IDirect3DDevice9)hr=MF_E_INVALIDREQUEST;
            IUnknown *probe=nullptr;
            if(SUCCEEDED(hr) && SUCCEEDED(mixer->QueryInterface(evr_mixer_iid,reinterpret_cast<void **>(&probe))) && probe){ours=true;probe->Release();}
        }
        if(SUCCEEDED(hr)){
            Lock lock(lock_);
            reset_pool();type_.reset();current_.reset();
            clock_.reset(static_cast<IMFClock *>(clock));
            mixer_.reset(static_cast<IMFTransform *>(mixer));
            events_.reset(static_cast<IMediaEventSink *>(events));
            ours_=ours;
        }
        if(clock)clock->Release();
        if(mixer)mixer->Release();
        if(events)events->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE ReleaseServicePointers() override {
        Lock lock(lock_);
        reset_pool();type_.reset();current_.reset();
        clock_.reset();mixer_.reset();events_.reset();
        state_=MFCLOCK_STATE_STOPPED;step_=0;
        return S_OK;
    }

    // IMFGetService：視訊顯示控制。
    HRESULT STDMETHODCALLTYPE GetService(REFGUID service,REFIID iid,void **out) override {
        if(!out)return E_POINTER;
        *out=nullptr;
        if(service!=MR_VIDEO_RENDER_SERVICE)return MF_E_UNSUPPORTED_SERVICE;
        if(iid!=__uuidof(IMFVideoDisplayControl))return E_NOINTERFACE;
        return query(iid,out);
    }

    // IMFAsyncCallback：排程的呈現。
    HRESULT STDMETHODCALLTYPE GetParameters(DWORD *,DWORD *) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult *result) override {
        return run([&]()->HRESULT{
            if(result!=pending_)return S_OK;
            pending_=nullptr;return pump();
        });
    }
};
}

extern "C" HRESULT WINAPI MFCreateVideoMixer(IUnknown *owner,REFIID device,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=nullptr;
    if(device!=IID_IDirect3DDevice9)return E_INVALIDARG;
    return create_aggregate<Mixer>(owner,iid,out);
}
extern "C" HRESULT WINAPI MFCreateVideoPresenter(IUnknown *owner,REFIID device,REFIID iid,void **out){
    if(!out)return E_POINTER;
    *out=nullptr;
    if(device!=IID_IDirect3DDevice9)return E_INVALIDARG;
    return create_aggregate<Presenter>(owner,iid,out);
}
extern "C" HRESULT WINAPI MFCreateVideoMixerAndPresenter(IUnknown *mixer_owner,IUnknown *presenter_owner,REFIID mixer_iid,void **mixer,
                                                         REFIID presenter_iid,void **presenter){
    if(!mixer || !presenter)return E_POINTER;
    *mixer=*presenter=nullptr;
    HRESULT hr=create_aggregate<Mixer>(mixer_owner,mixer_iid,mixer);
    if(SUCCEEDED(hr))hr=create_aggregate<Presenter>(presenter_owner,presenter_iid,presenter);
    if(FAILED(hr) && *mixer){static_cast<IUnknown *>(*mixer)->Release();*mixer=nullptr;}
    return hr;
}
