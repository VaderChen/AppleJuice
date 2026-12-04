const auto cryptnet_blob_output=[&](std::span<const std::vector<std::uint8_t>> blobs){
    CertificatePacket packet(x86_);
    packet.reserve(2*unit);
    packet.put(0,blobs.size());
    const auto table=packet.reserve(blobs.size()*2*unit,unit);
    packet.point(unit,table);
    for(std::size_t i=0;i<blobs.size();++i)packet.blob(table+i*2*unit,blobs[i]);
    const auto object=nested_service(state,memory,"crypt32.dll","CryptMemAlloc",{packet.bytes.size()});
    if(!object)throw CertificateError{8};
    try{packet.relocate(object);memory.write(GuestAddress{object},packet.bytes);}
    catch(...){(void)nested_service(state,memory,"crypt32.dll","CryptMemFree",{object});throw;}
    return object;
};
