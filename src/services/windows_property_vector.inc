// MS-OLEPS：定寬元素連排，只有向量尾端對齊；字串各自攜帶長度與填充。
std::function<property_set::Bytes(unsigned,std::uint64_t,unsigned,bool&)> pack_value;
std::function<service_callback::Task<bool>(std::span<const std::uint8_t>,std::uint64_t,unsigned)> unpack_value;
const auto text_element=[](unsigned type){return type==8 || type==30 || type==31;};
const auto element_width=[](unsigned type){
    if(type==72)return 16U;
    if(type<2 || type==22 || type==23)return 0U;
    return property_set::scalar_width(type).value_or(0);
};
const auto store_dword=[](property_set::Bytes& bytes,size_t at,size_t value){
    if(value>UINT32_MAX)throw storage::Error{storage::medium_full};
    for(unsigned i=0;i<4;++i)bytes[at+i]=static_cast<std::uint8_t>(value>>(8*i));
};
const auto append_text=[&](property_set::Bytes& record,unsigned type,std::uint64_t pointer,unsigned page){
    const auto start=record.size();
    record.resize(start+4);
    if(!pointer)return;
    // IPropertyStorage 的 ANSI 集直接接收該集字碼頁的 VT_LPSTR 位元組。
    // Unicode 集及獨立的 StgConvert* 仍從程序 ANSI 字串轉換成指定的序列化格式。
    if(type==30 && page!=1200 && service.family=="internal-prop-storage"){
        const auto bytes=read_ansi(m,pointer);
        store_dword(record,start,bytes.size()+1);
        record.insert(record.end(),bytes.begin(),bytes.end());
        record.push_back(0);
        record.resize((record.size()+3)&~size_t{3});
        return;
    }
    std::u16string text;
    if(type==30)text=ansi_to_utf16_lossy(read_ansi(m,pointer));
    else if(type==31)text=read_utf16(m,GuestAddress{pointer});
    else{
        const auto length=m.load(GuestAddress{pointer-4},32);
        if(length%2)throw storage::Error{invalid};
        text=read_utf16_counted(m,GuestAddress{pointer},static_cast<size_t>(length/2));
    }
    if(type==31 || page==1200){
        const auto bytes=utf16_bytes(text);
        store_dword(record,start,type==31?bytes.size()/2:bytes.size());
        record.insert(record.end(),bytes.begin(),bytes.end());
    }else{
        auto bytes=windows_crt_encode(text,page);
        if(!bytes)throw storage::Error{invalid};
        store_dword(record,start,bytes->size()+1);
        record.insert(record.end(),bytes->begin(),bytes->end());record.push_back(0);
    }
    record.resize((record.size()+3)&~size_t{3});
};
const auto unpack_text=[&](std::span<const std::uint8_t> record,size_t& pos,unsigned type,unsigned page)->service_callback::Task<std::uint64_t>{
    const size_t count=property_set::read(record,pos);pos+=4;
    if(!count)co_return 0;
    const size_t bytes=count*(type==31?2U:1U),padded=(bytes+3)&~size_t{3};
    if(padded>record.size()-pos)throw property_set::Invalid{};
    auto data=record.subspan(pos,bytes);pos+=padded;
    if(type==30 && page!=1200 && service.family=="internal-prop-storage"){
        if(data.back())throw property_set::Invalid{};
        const auto address=co_await allocate_value(bytes);
        if(!address)throw std::bad_alloc{};
        m.write(GuestAddress{address},data);
        co_return address;
    }
    std::u16string text;
    if(type==31 || page==1200){
        if(bytes%2 || property_set::read(data,bytes-2,2))throw property_set::Invalid{};
        text.reserve(bytes/2-1);
        for(size_t i=0;i+2<bytes;i+=2)text.push_back(static_cast<char16_t>(property_set::read(data,i,2)));
    }else{
        if(data.back())throw property_set::Invalid{};
        const auto decoded=windows_nls_decode({reinterpret_cast<const char*>(data.data()),bytes-1},page,true);
        if(!decoded)throw property_set::Invalid{};
        text=*decoded;
    }
    auto payload=utf16_bytes(text);
    if(type==8){
        prepare_wire();
        const auto address=remember_wire(WireOwner::Bstr,allocate_bstr(m,payload.size()-2,payload));
        if(!address)throw std::bad_alloc{};
        co_return address;
    }
    if(type==30){
        const auto narrow=utf16_to_ansi(text);
        payload.assign(narrow.begin(),narrow.end());payload.push_back(0);
    }
    const auto address=co_await allocate_value(payload.size());
    if(!address)throw std::bad_alloc{};
    m.write(GuestAddress{address},payload);co_return address;
};
const auto append_clip=[&](property_set::Bytes& record,std::uint64_t clip){
    if(!clip)throw storage::Error{invalid};
    const size_t size=m.load(GuestAddress{clip},32);
    if(size<4)throw storage::Error{invalid};
    const auto source=ptr(clip+8);
    if(size>4)m.check(GuestAddress{source},size-4,Access::Read);
    const auto start=record.size();
    record.resize(start+4+((size+3)&~size_t{3}));
    store_dword(record,start,size);
    store_dword(record,start+4,m.load(GuestAddress{clip+4},32));
    if(size>4)m.read(GuestAddress{source},std::span(record).subspan(start+8,size-4));
};
const auto unpack_clip=[&](std::span<const std::uint8_t> record,size_t& pos,std::uint64_t clip)->service_callback::Task<bool>{
    const size_t size=property_set::read(record,pos);pos+=4;
    const auto padded=(size+3)&~size_t{3};
    if(size<4 || padded>record.size()-pos)throw property_set::Invalid{};
    m.store(GuestAddress{clip},32,size);
    m.store(GuestAddress{clip+4},32,property_set::read(record,pos));
    if(size>4){
        const auto data=co_await allocate_value(size-4);
        if(!data)throw std::bad_alloc{};
        m.store(GuestAddress{clip+8},bits,data);
        m.write(GuestAddress{data},record.subspan(pos+4,size-4));
    }
    pos+=padded;co_return true;
};
const auto pack_item=[&](property_set::Bytes& record,std::uint64_t item,unsigned page,bool& version_one){
    const auto type=static_cast<unsigned>(m.load(GuestAddress{item},16));
    const auto encoded=pack_value(type,item,page,version_one);
    record.insert(record.end(),encoded.begin(),encoded.end());
};
const auto unpack_item=[&](std::span<const std::uint8_t> record,size_t& pos,unsigned page,std::uint64_t item)->service_callback::Task<bool>{
    const auto remaining=record.subspan(pos);
    const auto read_word=[&](std::uint64_t offset){return property_set::read(remaining,static_cast<size_t>(offset));};
    const auto size=property_set::ValueExtent{read_word,remaining.size()}.measure();
    (void)co_await unpack_value(remaining.first(size),item,page);pos+=size;co_return true;
};
const auto pack_vector=[&](unsigned type,std::uint64_t at,unsigned page,bool& version_one){
    const auto element=type&0xfffU,width=element_width(element);
    if(!width && !text_element(element) && element!=12 && element!=71)throw storage::Error{storage::invalid_function};
    const auto count=m.load(GuestAddress{at+8},32),elements=ptr(at+8+unit);
    if(count>1048576 || (count && !elements))throw storage::Error{invalid};
    if(element==16)version_one=true;
    property_set::Bytes record(8);
    store_dword(record,0,type);store_dword(record,4,count);
    if(width){
        const size_t bytes=count*width;
        record.resize(8+((bytes+3)&~size_t{3}));
        if(bytes)m.read(GuestAddress{elements},std::span(record).subspan(8,bytes));
    }else if(element==12){
        for(size_t i=0;i<count;++i)pack_item(record,elements+i*variant_stride,page,version_one);
    }else if(element==71){
        for(size_t i=0;i<count;++i)append_clip(record,elements+i*(8+unit));
    }else{
        for(size_t i=0;i<count;++i)append_text(record,element,ptr(elements+i*unit),page);
    }
    return record;
};
const auto unpack_vector=[&](std::span<const std::uint8_t> record,unsigned type,std::uint64_t at,unsigned page)->service_callback::Task<bool>{
    const auto element=type&0xfffU,width=element_width(element);
    if(!width && !text_element(element) && element!=12 && element!=71)throw storage::Error{storage::invalid_function};
    const size_t count=property_set::read(record,4);
    if(count>1048576 || count>(record.size()-8)/(width?width:4))throw property_set::Invalid{};
    m.store(GuestAddress{at},16,type);
    if(!count)co_return true;
    const unsigned guest_width=width?width:element==12?variant_stride:element==71?8+unit:unit;
    const size_t extent=count*guest_width;
    const auto elements=co_await allocate_value(extent);
    if(!elements)throw std::bad_alloc{};
    m.store(GuestAddress{at+8+unit},bits,elements);
    if(width){
        if(((extent+3)&~size_t{3})>record.size()-8)throw property_set::Invalid{};
        m.write(GuestAddress{elements},record.subspan(8,extent));m.store(GuestAddress{at+8},32,count);
    }else{
        m.fill(GuestAddress{elements},0,extent);
        size_t pos=8;
        for(size_t i=0;i<count;++i){
            const auto item=elements+i*guest_width;
            // 先公布已歸零的元素，內層配置失敗時由 PropVariantClear 統一回收。
            m.store(GuestAddress{at+8},32,i+1);
            if(element==12)(void)co_await unpack_item(record,pos,page,item);
            else if(element==71)(void)co_await unpack_clip(record,pos,item);
            else m.store(GuestAddress{item},bits,co_await unpack_text(record,pos,element,page));
        }
    }
    co_return true;
};
