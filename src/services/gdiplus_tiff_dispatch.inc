const auto tiff_operation=[&](std::uint64_t handle,std::shared_ptr<TiffOutput> output,TiffOperation op,texture_image::TiffPage page={}){
    return nested_continuation(state,memory,"GdipTiffOutput",[this,service,handle,output=std::move(output),op,page=std::move(page)]
        (GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        GuestScratch scratch(*this,m,s);
        TiffIo io{m,scratch,*output,static_cast<std::uint8_t>(x86_?32:64)};
        const bool first=op==TiffOperation::First;
        bool retained=false;
        std::uint32_t status=ok;
        try{
            if(first && output->stream){
                (void)co_await service_callback::call(io.method(1),{output->stream});retained=true;
            }
            if(op!=TiffOperation::Close)status=co_await io.append(page,first);
        }catch(const MemoryFault&){status=invalid_parameter;}
        catch(const std::bad_alloc&){status=out_of_memory;}
        if((first && status!=ok) || op==TiffOperation::Close || (op==TiffOperation::Last && status==ok)){
            gdiplus_->tiff_outputs.erase(handle);
            if(output->stream && (!first || retained))
                (void)co_await service_callback::call(io.method(2),{output->stream});
        }
        output->busy=false;
        call.return_to(s,status);co_return std::nullopt;
    });
};
if(service_callback::completed(this,threads_.current,"GdipTiffOutput",state))
    return tiff_operation(0,{},TiffOperation::Close);
