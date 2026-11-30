// 在檔案與 IStream 使用同一種追加順序。先完整寫入新頁，最後才連結上一頁的 IFD。
struct TiffOutput {
    std::shared_ptr<HostFile> file;
    std::uint64_t stream{},origin{};
    std::uint32_t length{},link{},compression{1};
    bool busy{},broken{};
};
enum class TiffOperation {First,Append,Last,Close};
struct TiffIo {
    GuestMemory& memory;
    WindowsServices::GuestScratch& scratch;
    TiffOutput& out;
    std::uint8_t bits;
    std::uint64_t buffer{},actual{};

    std::uint64_t method(unsigned slot) const{
        const auto table=memory.load(GuestAddress{out.stream},bits);
        return memory.load(GuestAddress{table+slot*(bits/8)},bits);
    }
    service_callback::Task<bool> seek(std::uint64_t position,unsigned origin){
        GuestCallback cb{method(5),{out.stream,position,origin,actual}};
        cb.wide_arguments=2;
        const auto hr=co_await service_callback::call_native(std::move(cb));
        co_return !(hr&0x80000000U);
    }
    service_callback::Task<bool> write(std::uint32_t offset,std::span<const std::uint8_t> bytes){
        if(out.file){
            const auto io=out.file->write(bytes,offset);
            co_return !io.error && io.bytes==bytes.size();
        }
        if(out.origin>INT64_MAX-offset || !(co_await seek(out.origin+offset,0)))co_return false;
        while(!bytes.empty()){
            const auto chunk=bytes.first(std::min<std::size_t>(bytes.size(),stream_chunk));
            memory.write(GuestAddress{buffer},chunk);memory.store(GuestAddress{actual},32,0);
            const auto hr=co_await service_callback::call(method(4),{out.stream,buffer,chunk.size(),actual});
            const auto n=memory.load(GuestAddress{actual},32);
            if(hr&0x80000000U || !n || n>chunk.size())co_return false;
            bytes=bytes.subspan(n);
        }
        co_return true;
    }
    service_callback::Task<std::uint32_t> append(const texture_image::TiffPage& page,bool first){
        if(out.stream){
            buffer=scratch.allocate(std::min<std::size_t>(page.bytes.size(),stream_chunk));actual=scratch.allocate(8);
            if(!buffer || !actual)co_return out_of_memory;
            if(first){
                if(!(co_await seek(0,1)))co_return generic_error;
                out.origin=memory.load(GuestAddress{actual},64);
            }
        }
        const auto end=out.length+static_cast<std::uint32_t>(page.bytes.size());
        if(out.stream && out.origin>static_cast<std::uint64_t>(INT64_MAX)-end)co_return generic_error;
        if(!(co_await write(out.length,page.bytes)))co_return generic_error;
        if(!first){
            const auto link=std::bit_cast<std::array<std::uint8_t,4>>(page.directory);
            bool linked=co_await write(out.link,link);
            if(linked && out.stream)linked=co_await seek(out.origin+end,0);
            if(!linked){
                const std::array<std::uint8_t,4> zero{};
                if(!(co_await write(out.link,zero)))out.broken=true;
                co_return generic_error;
            }
        }
        out.length=end;out.link=page.next_field;
        co_return ok;
    }
};
