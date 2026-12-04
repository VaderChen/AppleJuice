if(name=="MakeVideoOutput"){
    out(arg(0));
    auto target=std::make_shared<Object>();
    target->kind=mf::VideoOutputState;
    target->video_output=std::make_unique<mf::VideoOutput>();
    put(arg(0),create(target,mf::VideoOutputState),bits);
}else if(name=="UploadVideoOutput"){
    const auto target=object(arg(0),mf::VideoOutputState);
    MfVideoPixels pixels{};
    memory.read(GuestAddress{arg(2)},{reinterpret_cast<std::uint8_t*>(&pixels),sizeof(pixels)});
    require(arg(3)!=0 && d(4)!=0 && mf_video_pixel_bytes(&pixels)==d(4),0xc00d36b4U);
    target->video_output->upload(d(1),pixels,data(arg(3),d(4)));
}else if(name=="DrawVideoOutput"){
    const auto target=object(arg(0),mf::VideoOutputState);
    const auto window=arg(1);
    require(!window || gui_.windows.contains(window),0x80070578U);
    MfVideoOutputLayout layout{};
    memory.read(GuestAddress{arg(2)},{reinterpret_cast<std::uint8_t*>(&layout),sizeof(layout)});
    target->video_output->show(native_gui_ && window ? native_gui_->graphics_view(window) : nullptr,layout);
}else if(name=="ResetVideoOutput"){
    const auto target=object(arg(0),mf::VideoOutputState);
    if(d(2))target->video_output->clear();else target->video_output->remove(d(1));
}else if(name=="CaptureVideoOutput"){
    check(arg(1),8);out(arg(2));put(arg(3),0);
    const auto target=object(arg(0),mf::VideoOutputState);
    const auto size=target->video_output->extent();
    require(size[0] && size[1],0xc00d4e26U);
    const auto bytes=target->video_output->snapshot();
    const auto region=allocate(bytes.size());
    try {memory.write(GuestAddress{region},bytes);}
    catch(...) {(void)free_heap(memory,region,state);throw;}
    put(arg(1),size[0]);put(arg(1)+4,size[1]);put(arg(2),region,bits);put(arg(3),bytes.size());
}
