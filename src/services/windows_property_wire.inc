if(name=="StgSerializePropVariant" || name=="StgDeserializePropVariant" ||
   name=="StgConvertVariantToProperty" || name=="StgConvertPropertyToVariant"){
    const bool low=service.family=="ole32.dll";
    const bool writing=name=="StgSerializePropVariant" || name=="StgConvertVariantToProperty";
    const auto page=low?resolve_ansi_alias(static_cast<std::uint16_t>(arg(1))):1200U;
    std::uint32_t status=0;
    try{
        if(writing){
            const auto input=arg(0),output=arg(low?2:1),size=arg(low?3:2);
            if(!size || (!low && !output))throw storage::Error{pointer};
            m.check(GuestAddress{size},4,Access::Write);
            const auto capacity=low && output?m.load(GuestAddress{size},32):0;
            if(!low){
                m.store(GuestAddress{output},bits,0);
                m.store(GuestAddress{size},32,0);
            }
            if(!input)throw storage::Error{pointer};
            if(low && (arg(5)&0xffU))throw storage::Error{invalid};
            const auto type=static_cast<unsigned>(m.load(GuestAddress{input},16));
            bool version_one=false;
            property_set::Bytes bytes;
            if(indirect(type)){
                const auto id=low?static_cast<std::uint32_t>(arg(4)):UINT32_MAX;
                if(id<2 || id>=0x80000000U)throw storage::Error{invalid};
                bytes=indirect_record(type,id,page);
                if(type==73){
                    const auto wrapper=ptr(input+8);
                    if(!wrapper)throw storage::Error{invalid};
                    m.read(GuestAddress{wrapper},std::span(bytes).subspan(4,16));
                }
            }else bytes=pack_value(type,input,page,version_one);
            if(bytes.size()>UINT32_MAX)throw storage::Error{storage::medium_full};
            if(low){
                m.store(GuestAddress{size},32,bytes.size());
                if(output && bytes.size()>capacity)co_return done(0);
                const auto counter=indirect(type)?arg(6):0;
                if(counter)m.check(GuestAddress{counter},4,Access::Write);
                if(output)m.write(GuestAddress{output},bytes);
                if(counter)m.store(GuestAddress{counter},32,m.load(GuestAddress{counter},32)+1);
                co_return done(output);
            }
            const auto block=co_await service_callback::call_value(resolve("ole32.dll","CoTaskMemAlloc").value,{bytes.size()});
            if(!block)throw std::bad_alloc{};
            // 配置器可執行客體程式；發布前重新核對兩個輸出，失敗時交還本次取得的區塊。
            std::exception_ptr failure;
            try{
                m.check(GuestAddress{output},unit,Access::Write);m.check(GuestAddress{size},4,Access::Write);
                m.write(GuestAddress{block},bytes);
                m.store(GuestAddress{output},bits,block);m.store(GuestAddress{size},32,bytes.size());
            }catch(...){failure=std::current_exception();}
            if(failure){
                (void)co_await service_callback::call(resolve("ole32.dll","CoTaskMemFree").value,{block});
                std::rethrow_exception(failure);
            }
            co_return done(0);
        }
        const auto input=arg(0),output=arg(2);
        if(!output)throw storage::Error{invalid};
        m.fill(GuestAddress{output},0,variant_stride);
        if(!input)throw storage::Error{invalid};
        const auto limit=low?UINT32_MAX:static_cast<std::uint32_t>(arg(1));
        const auto read_word=[&](std::uint64_t offset){return static_cast<std::uint32_t>(m.load(GuestAddress{input+offset},32));};
        const auto length=property_set::ValueExtent{read_word,limit}.measure();
        m.check(GuestAddress{input},length,Access::Read);
        property_set::Bytes bytes(length);m.read(GuestAddress{input},bytes);
        const auto type=property_set::read(bytes,0);
        const auto staged=temp(variant_stride);
        m.fill(GuestAddress{staged},0,variant_stride);
        if(indirect(type)){
            if(!low)throw storage::Error{invalid};
            // 此介面只有序列化資料。關聯的 IStream／IStorage 由持有容器的呼叫者依名稱開啟。
            const size_t start=type==73?20:4;
            const size_t n=property_set::read(bytes,start);
            const unsigned char_size=page==1200?2:1;
            if(n<6*char_size || n>15*char_size || n%char_size)throw property_set::Invalid{};
            const auto text=std::span(bytes).subspan(start+4,n);
            std::uint64_t id=0;
            for(size_t i=4;i+1<n/char_size;++i){
                const auto digit=property_set::read(text,i*char_size,char_size);
                if(digit<'0' || digit>'9')throw property_set::Invalid{};
                id=id*10+(digit-'0');
            }
            if(id<2 || id>=0x80000000U)throw property_set::Invalid{};
            const auto expected=indirect_record(type,static_cast<std::uint32_t>(id),page);
            if(expected.size()!=bytes.size() || !std::equal(expected.data()+start,
               expected.data()+start+4+n,bytes.data()+start))throw property_set::Invalid{};
            if(type==73){
                const auto wrapper=co_await allocate_value(16+unit);
                if(!wrapper)throw std::bad_alloc{};
                m.write(GuestAddress{wrapper},std::span(bytes).subspan(4,16));
                m.store(GuestAddress{wrapper+16},bits,0);m.store(GuestAddress{staged+8},bits,wrapper);
            }
            m.store(GuestAddress{staged},16,type);
        }else (void)co_await unpack_value(bytes,staged,page);
        std::array<std::uint8_t,24> result{};
        const auto value=std::span(result).first(variant_stride);
        m.read(GuestAddress{staged},value);m.write(GuestAddress{output},value);
        co_return done(low && indirect(type));
    }catch(const storage::Error& e){status=e.status;}
    catch(const property_set::Invalid&){status=storage::invalid_header;}
    catch(const std::bad_alloc&){status=0x8007000eU;}
    catch(const MemoryFault&){status=pointer;}
    (void)co_await release_wire();
    if(!low)co_return done(status);
    const std::uint32_t nt=status==0x8007000eU?0xc0000017U:status==storage::invalid_function?0xc00000bbU:
                          status==pointer?0xc0000005U:0xc000000dU;
    (void)co_await service_callback::call(resolve("ntdll.dll","RtlRaiseStatus").value,{nt});
    co_return done(0);
}
