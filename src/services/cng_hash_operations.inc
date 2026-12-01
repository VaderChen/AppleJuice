// 物件緩衝區的大小由提供者回報。宿主物件與客體位址分開保存。
constexpr unsigned multi_header_length=16;
std::uint64_t hash_buffer_length(std::size_t lanes){
    return lanes?multi_header_length+std::uint64_t{object_length}*lanes:object_length;
}

const CryptoAlgorithm* find_crypto_provider(const RuntimeState& runtime,std::uint64_t handle){
    const auto opened=runtime.crypto_algorithms.find(handle);
    if(opened!=runtime.crypto_algorithms.end())return &opened->second;
    struct Predefined {std::uint64_t handle;CryptoAlgorithm algorithm;};
    static const Predefined predefined[]{
        {0x21,{"MD5",false,false,true}},    {0x91,{"MD5",true,false,true}},
        {0x31,{"SHA1",false,false,true}},   {0xa1,{"SHA1",true,false,true}},
        {0x41,{"SHA256",false,false,true}}, {0xb1,{"SHA256",true,false,true}},
        {0x51,{"SHA384",false,false,true}}, {0xc1,{"SHA384",true,false,true}},
        {0x61,{"SHA512",false,false,true}}, {0xd1,{"SHA512",true,false,true}},
    };
    for(const auto& item:predefined)if(item.handle==handle)return &item.algorithm;
    return nullptr;
}

std::uint32_t create_hash_object(RuntimeState& runtime,GuestMemory& memory,const WindowsCall& arg,
                                 bool x86,std::string_view symbol,std::size_t limit){
    const bool duplicate=symbol=="BCryptDuplicateHash", multi=symbol=="BCryptCreateMultiHash";
    const auto number=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    const CryptoHashObject* source=nullptr;
    if(duplicate){
        const auto found=runtime.crypto_hashes.find(arg(0));
        if(found==runtime.crypto_hashes.end())return invalid_handle;
        source=&found->second;
    }
    const auto* algorithm=source?&source->algorithm:find_crypto_provider(runtime,arg(0));
    if(!algorithm)return invalid_handle;
    if(!hash_info(algorithm->name))return not_supported;
    const auto flags=number(duplicate?4U:multi?7U:6U);
    if(!arg(1) || (flags&~(duplicate?0U:32U)))return invalid_parameter;
    if(multi && (!algorithm->multi || !number(2)))return invalid_parameter;
    const std::size_t lanes=source?source->lanes.size():multi?number(2):0U;
    const auto required=hash_buffer_length(lanes);
    const auto address=arg(multi?3U:2U);
    const auto capacity=number(multi?4U:3U);
    if(!address && capacity)return invalid_parameter;
    if(address && capacity<required)return 0xc0000023U;
    if(required>limit || runtime.crypto_hashes.size()>=4096)return 0xc0000017U;
    const auto unit=x86?4U:8U;
    memory.check(GuestAddress{arg(1)},unit,Access::Write);
    if(address)memory.check(GuestAddress{address},static_cast<std::size_t>(required),Access::Write);
    CryptoHashObject object;
    if(source)object=*source;
    else {
        const auto secret=arg(multi?5U:4U), length=std::uint64_t{number(multi?6U:5U)};
        if(length && (!secret || !algorithm->hmac))return invalid_parameter;
        if(length>limit)return 0xc0000017U;
        if(length){
            object.key.resize(static_cast<std::size_t>(length));
            memory.read(GuestAddress{secret},object.key);
        }
        object.algorithm=*algorithm;
        object.algorithm.reusable|=multi || (flags&32U)!=0;
        object.hash=CryptoHash(algorithm->name,algorithm->hmac,object.key);
        object.lanes.assign(lanes,object.hash);
    }
    object.buffer=address;
    const auto handle=runtime.next_crypto_handle++;
    const auto saved=runtime.crypto_hashes.emplace(handle,std::move(object)).first;
    try {
        if(address){
            memory.fill(GuestAddress{address},0,static_cast<std::size_t>(required));
            memory.store(GuestAddress{address},64,handle);
            if(lanes)memory.store(GuestAddress{address+8},32,lanes);
        }
        memory.store(GuestAddress{arg(1)},static_cast<std::uint8_t>(unit*8),handle);
    }catch(...){runtime.crypto_hashes.erase(saved);throw;}
    return 0;
}

std::uint32_t process_hash_operations(RuntimeState& runtime,GuestMemory& memory,
                                      const WindowsCall& arg,bool x86,std::size_t limit){
    const auto found=runtime.crypto_hashes.find(arg(0));
    if(found==runtime.crypto_hashes.end() || found->second.lanes.empty())return invalid_handle;
    const auto bytes=static_cast<std::uint32_t>(arg(3));
    const unsigned unit=x86?4U:8U,stride=x86?16U:24U;
    if(static_cast<std::uint32_t>(arg(1))!=1 || static_cast<std::uint32_t>(arg(4)) ||
       bytes%stride || (bytes && !arg(2)))return invalid_parameter;
    if(!bytes)return 0;
    if(bytes>limit)return 0xc0000017U;
    memory.check(GuestAddress{arg(2)},bytes,Access::Read);
    auto& object=found->second;
    const auto digest_length=hash_info(object.algorithm.name)->digest;
    auto lanes=object.lanes;
    struct Output {std::uint64_t address;std::vector<std::uint8_t> digest;};
    std::vector<Output> outputs;
    // 先在共享的雜湊快照運算。後方操作或客體位址無效時，呼叫端仍可重試原批次。
    for(std::uint32_t offset=0;offset<bytes;offset+=stride){
        const auto entry=arg(2)+offset;
        const auto index=memory.load(GuestAddress{entry},32), operation=memory.load(GuestAddress{entry+4},32);
        auto address=memory.load(GuestAddress{entry+8},static_cast<std::uint8_t>(unit*8));
        auto size=static_cast<std::size_t>(memory.load(GuestAddress{entry+8+unit},32));
        if(index>=lanes.size() || (size && !address))return invalid_parameter;
        auto& lane=lanes[static_cast<std::size_t>(index)];
        if(operation==1){
            if(size)memory.check(GuestAddress{address},size,Access::Read);
            while(size){
                const auto chunk=memory.readable_prefix(GuestAddress{address},size);
                lane.update(chunk);
                address+=chunk.size();
                size-=chunk.size();
            }
        }else if(operation==2){
            if(size!=digest_length)return invalid_parameter;
            memory.check(GuestAddress{address},size,Access::Write);
            outputs.push_back({address,lane.digest()});
            lane=object.hash;
        }else return invalid_parameter;
    }
    for(const auto& output:outputs)memory.write(GuestAddress{output.address},output.digest);
    object.lanes=std::move(lanes);
    return 0;
}
