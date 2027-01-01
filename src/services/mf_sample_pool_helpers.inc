// 樣本池：IMFVideoSampleAllocatorEx 與 Source Reader 的 D3D11 輸出共用。
// 有 DXGI 裝置管理員時每個樣本是一張 D3D11 材質（DXGI surface 緩衝），否則為記憶體 2D 緩衝；樣本參照歸零時由 release 收回閒置清單。
const Guid pool_bind_key=mf::guid(0xeacf97ad,0x065c,0x4408,{0xbe,0xe3,0xfd,0xcb,0xfd,0x12,0x8b,0xe2}),
    pool_usage_key=mf::guid(0xe85fe442,0x2ca3,0x486e,{0xa9,0xc7,0x10,0x9d,0xda,0x60,0x98,0x80}),
    pool_shared_key=mf::guid(0x7b8f32c3,0x6d96,0x4b89,{0x92,0x03,0xdd,0x38,0xb6,0x14,0x14,0xf3}),
    pool_plain_shared_key=mf::guid(0x39dbd44d,0x2e44,0x4931,{0xa4,0xc8,0x35,0x2d,0x3d,0xc4,0x21,0x15});
const auto pool_format=[](std::uint32_t code){for(const auto& [dx9,format]:dxgi)if(dx9==code)return format;return std::uint32_t{};};
// MF_SA_D3D11_* 屬性：綁定、用途與共用方式。共用材質沒有 keyed mutex，兩種共用要求都以一般共用材質提供。
const auto pool_options=[&](SamplePool& pool,const Object& options){
    pool.bind=static_cast<std::uint32_t>(attribute_scalar(options,pool_bind_key,pool.bind));pool.usage=static_cast<std::uint32_t>(attribute_scalar(options,pool_usage_key,pool.usage));
    if(attribute_scalar(options,pool_shared_key) || attribute_scalar(options,pool_plain_shared_key))pool.misc|=2;
};
const auto pool_create_sample=[&](SamplePool& pool,std::uint64_t allocator){
    std::uint64_t buffer=0;
    if(pool.manager){
        const auto device=object(pool.manager,mf::Manager)->parent;require(device!=0,0xc00d6d76U);
        GuestScratch scratch(*this,memory,state);const auto desc=scratch.allocate(44),slot=scratch.allocate(8);require(desc && slot,0x8007000eU);
        // NV12 材質由解碼器與影片處理器使用，不能作為著色器資源或共用材質。
        const bool planar=pool.format==103;
        const std::array<std::uint32_t,11> words{pool.width,pool.height,1,1,pool.format,1,0,planar?0U:pool.usage,planar?0x200U:pool.bind,0,planar?0U:pool.misc};
        for(unsigned i=0;i<11;++i)memory.store(GuestAddress{desc+4*i},32,words[i]);
        const auto status=static_cast<std::uint32_t>(nested_service(state,memory,"internal-d3d11","CreateTexture2D",{device,desc,0,slot}));require(!status,status);
        const auto texture=memory.load(GuestAddress{slot},bits);auto surface=media_graphics_surface(texture,0);
        if(!surface){release(texture);throw Failure{0xc00d6d76U};}
        buffer=make(mf::Buffer);auto target=object(buffer,mf::Buffer);target->surface=std::move(surface);target->parent=texture;target->maximum=target->length=target->surface->size;
    }else buffer=buffer_2d(pool.width,pool.height,pool.code,pool.bottom_up);
    std::uint64_t sample=0;try{sample=make(mf::Sample);}catch(...){release(buffer);throw;}
    auto created=object(sample,mf::Sample);created->children.push_back(buffer);created->pool_owner=allocator;pool.owned.insert(sample);return sample;
};
// 取出一個閒置樣本，沒有時建立新的；回傳的樣本由呼叫端持有一個參照。
const auto pool_take_sample=[&](SamplePool& pool,std::uint64_t allocator){
    if(!pool.free.empty()){const auto sample=pool.free.back();pool.free.pop_back();object(sample,mf::Sample)->refs=1;return sample;}
    require(pool.owned.size()<pool.maximum,0xc00d4a3eU);return pool_create_sample(pool,allocator);
};
