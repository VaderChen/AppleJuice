// 色彩內容與點陣圖來源都可由客體實作；ABI 透過同一條 COM 回呼路徑處理。
if(name=="CT_Initialize"){
    return nested_continuation(state,memory,name,[this,service,bits](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const auto self=call(0),source=call(1),input=call(2),output=call(3);
        const auto finish=[&](std::uint32_t hr){call.return_to(s,hr);return std::optional<std::uint32_t>{};};
        try{
            if(!source || !input || !output || !call(4))co_return finish(invalid);
            if(wic_->objects.at(self).source)co_return finish(wrong_state);
            GuestScratch scratch(*this,m,s);
            MetadataCalls com{m,scratch,bits};
            const auto ptr=com.allocate(16);
            Guid target{},source_id{};
            m.read(GuestAddress{call(4)},target);
            com.check(co_await com.method(source,4,{ptr}));
            m.read(GuestAddress{ptr},source_id);
            const auto* from=find_format(source_id);
            const auto* to=find_format(target);
            if(!from || !to || !color_layout(*from) || !color_layout(*to))co_return finish(unsupported_pixel_format);
            std::vector<std::vector<std::uint8_t>> profiles;
            for(const auto ctx:{input,output}){
                auto bytes=co_await wic_profile(com,ctx);
                const auto colors=color_layout(profiles.empty()?*from:*to)->colors;
                const auto space=colors==1?0x47524159U:colors==3?0x52474220U:0x434d594bU;
                if(icc_u32(bytes,16)!=space)co_return finish(invalid_profile);
                profiles.push_back(std::move(bytes));
            }
            auto transform=native_color_transform(profiles,{0});
            if(!transform)co_return finish(invalid_profile);
            (void)co_await com.method(source,1,{});
            auto& object=wic_->objects.at(self);
            if(object.source){
                (void)co_await com.method(source,2,{});
                co_return finish(wrong_state);
            }
            object.source=source;object.target=target;object.color_transform=std::move(transform);
            if(!wic_->objects.contains(source))object.foreign_format=from;
            co_return finish(ok);
        }catch(std::uint32_t hr){co_return finish(hr);}
        catch(const MemoryFault&){co_return finish(pointer_error);}
        catch(const std::bad_alloc&){co_return finish(out_of_memory);}
    });
}
