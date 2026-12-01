// MS-OLEPS：CONTENTS 保存間接名稱；同層的 prop<十進位 ID> 持有實際內容。
const auto indirect=[](unsigned type){return (type>=66 && type<=69) || type==73;};
const auto storage_value=[](unsigned type){return type==67 || type==69;};
const auto element_name=[](std::uint32_t id){return utf8_to_utf16("prop"+std::to_string(id));};
const auto indirect_record=[&](unsigned type,std::uint32_t id,unsigned page){
    auto text=element_name(id);
    property_set::Bytes bytes;
    if(page==1200)bytes=utf16_bytes(text);
    else{
        auto encoded=windows_crt_encode(text,page);
        if(!encoded)throw property_set::Invalid{};
        bytes=std::move(*encoded);bytes.push_back(0);
    }
    const size_t length_at=type==73?20:4;
    property_set::Bytes record(length_at+4+((bytes.size()+3)&~size_t{3}));
    record[0]=static_cast<std::uint8_t>(type);
    for(unsigned j=0;j<4;++j)record[length_at+j]=static_cast<std::uint8_t>(bytes.size()>>(8*j));
    std::copy(bytes.begin(),bytes.end(),record.data()+length_at+4);
    return record;
};
// 串流和獨立的 SERIALIZEDPROPERTYVALUE 共用 MS-OLEPS 的資料版面及所有權。
unsigned value_depth=0;
struct ValueFrame{
    unsigned& depth;
    explicit ValueFrame(unsigned& level):depth(level){if(depth>=32)throw property_set::Invalid{};++depth;}
    ~ValueFrame(){--depth;}
};
const auto array_width=[&](unsigned type)->unsigned{
    if(type==8)return unit;
    if(type==12)return variant_stride;
    if(type==14)return 16;
    if(type>=2 && type<=23 && type!=20 && type!=21)return property_set::scalar_width(type).value_or(0);
    return 0;
};
// SAFEARRAY 描述元的各維界限依儲存順序放進 ArrayHeader。SafeArrayCreate 接受相反的維序。
const auto array_scalar=[&](unsigned type){return type!=12 && array_width(type)!=0;};
const unsigned bounds_offset=x86_?16U:24U;
const auto pack_array=[&](unsigned type,std::uint64_t object,unsigned page,bool& version_one){
    const unsigned kind=type&0xfffU,width=array_width(kind);
    if(!width || !object)throw storage::Error{invalid};
    const auto dims=static_cast<unsigned>(m.load(GuestAddress{object},16));
    if(!dims || dims>31 || m.load(GuestAddress{object+4},32)!=width)throw storage::Error{invalid};
    const auto data_out=temp(unit);
    if(!nested_service(s,m,"oleaut32.dll","SafeArrayGetVartype",{object,data_out}) &&
       m.load(GuestAddress{data_out},16)!=kind)throw storage::Error{invalid};
    if(nested_service(s,m,"oleaut32.dll","SafeArrayAccessData",{object,data_out}))throw storage::Error{invalid};
    property_set::Bytes record;
    try{
        const auto data=ptr(data_out);std::uint64_t count=1;
        record.resize(12+8*dims);store_dword(record,0,type);store_dword(record,4,kind);store_dword(record,8,dims);
        m.read(GuestAddress{object+bounds_offset},std::span(record).subspan(12));
        for(unsigned i=0;i<dims;++i){
            const auto size=property_set::read(record,12+i*8);
            if(size && count>UINT32_MAX/size)throw storage::Error{invalid};
            count*=size;
        }
        if(count)m.check(GuestAddress{data},count*width,Access::Read);
        if(kind==8 || kind==12){
            for(std::uint64_t i=0;i<count;++i){
                if(kind==8)append_text(record,kind,ptr(data+i*unit),page);
                else {
                    const auto item=data+i*variant_stride;
                    if(!array_scalar(static_cast<unsigned>(m.load(GuestAddress{item},16))))throw storage::Error{invalid};
                    pack_item(record,item,page,version_one);
                }
            }
        }else{
            const auto start=record.size(),bytes=static_cast<size_t>(count*width);
            record.resize(start+((bytes+3)&~size_t{3}));
            if(bytes)m.read(GuestAddress{data},std::span(record).subspan(start,bytes));
        }
    }catch(...){(void)nested_service(s,m,"oleaut32.dll","SafeArrayUnaccessData",{object});throw;}
    (void)nested_service(s,m,"oleaut32.dll","SafeArrayUnaccessData",{object});
    version_one=true;return record;
};
const auto unpack_array=[&](unsigned type,std::span<const std::uint8_t> bytes,std::uint64_t at,unsigned page)->service_callback::Task<bool>{
    const unsigned kind=type&0xfffU,width=array_width(kind),dims=property_set::read(bytes,8);
    if(!width || property_set::read(bytes,4)!=kind || !dims || dims>31 || bytes.size()<12+8*dims)throw property_set::Invalid{};
    const auto bounds=temp(8*dims);
    std::uint64_t count=1;
    for(unsigned i=0;i<dims;++i){
        const auto bound=bytes.subspan(12+8*i,8);const auto size=property_set::read(bound,0);
        if(size && count>UINT32_MAX/size)throw property_set::Invalid{};
        count*=size;
        m.write(GuestAddress{bounds+8*(dims-1-i)},bound);
    }
    size_t pos=12+8*dims;
    const unsigned minimum=(kind==8 || kind==12)?4U:width;
    if(count>(bytes.size()-pos)/minimum)throw property_set::Invalid{};
    prepare_wire();
    const auto object=remember_wire(WireOwner::Array,nested_service(s,m,"oleaut32.dll","SafeArrayCreate",{kind,dims,bounds}));
    if(!object)throw std::bad_alloc{};
    m.store(GuestAddress{at+8},bits,object);m.store(GuestAddress{at},16,type);
    const ValueFrame array_frame{array_depth};
    const auto data=ptr(object+(x86_?12U:16U));
    if(kind==8 || kind==12){
        for(std::uint64_t i=0;i<count;++i){
            if(kind==8)m.store(GuestAddress{data+i*unit},bits,co_await unpack_text(bytes,pos,kind,page));
            else (void)co_await unpack_item(bytes,pos,page,data+i*variant_stride);
        }
    }else if(count)m.write(GuestAddress{data},bytes.subspan(pos,static_cast<size_t>(count*width)));
    co_return true;
};
pack_value=[&](unsigned type,std::uint64_t at,unsigned page,bool& version_one){
    const ValueFrame frame{value_depth};
    if(type&0x4000U){
        const auto reference=ptr(at+8);
        if(!reference)throw storage::Error{invalid};
        const auto direct=type&~0x4000U;
        if(direct==12)return pack_value(static_cast<unsigned>(m.load(GuestAddress{reference},16)),reference,page,version_one);
        const bool array=(direct&0xf000U)==0x2000U && array_width(direct&0xfffU);
        const auto width=property_set::scalar_width(direct).value_or(0);
        if(!array && !width && direct!=8 && direct!=14)throw storage::Error{storage::invalid_function};
        const auto normalized=temp(variant_stride);
        if(direct==14){
            std::array<std::uint8_t,16> decimal{};
            m.read(GuestAddress{reference},decimal);m.write(GuestAddress{normalized},decimal);
        }else m.store(GuestAddress{normalized+8},static_cast<std::uint8_t>((array || direct==8?unit:width)*8),
                     m.load(GuestAddress{reference},static_cast<std::uint8_t>((array || direct==8?unit:width)*8)));
        m.store(GuestAddress{normalized},16,direct);
        return pack_value(direct,normalized,page,version_one);
    }
    if((type&0xf000U)==0x1000U)return pack_vector(type,at,page,version_one);
    if((type&0xf000U)==0x2000U)return pack_array(type,ptr(at+8),page,version_one);
    property_set::Bytes record(4);
    store_dword(record,0,type);
    if(text_element(type))append_text(record,type,ptr(at+8),page);
    else if(type==71)append_clip(record,ptr(at+8));
    else if(type==14){
        record.resize(20);m.read(GuestAddress{at},std::span(record).subspan(4));
        version_one=true;record[4]=record[5]=0; // PROPVARIANT 的 vt 與 DECIMAL.wReserved 共用位置。
    }else{
        const bool blob=type==65 || type==70;
        const auto width=property_set::scalar_width(type);
        if(!width && !blob && type!=72)throw storage::Error{storage::invalid_function};
        const size_t n=width?*width:blob?static_cast<unsigned>(m.load(GuestAddress{at+8},32)):16U;
        const size_t offset=blob?8U:4U;
        const auto source=width?at+8:ptr(at+8+(blob?unit:0));
        if(n)m.check(GuestAddress{source},n,Access::Read);
        record.resize(offset+((n+3)&~size_t{3}));
        if(blob)store_dword(record,4,n);
        if(n)m.read(GuestAddress{source},std::span(record).subspan(offset,n));
        if(type==16 || type==22 || type==23)version_one=true;
    }
    return record;
};
unpack_value=[&](std::span<const std::uint8_t> bytes,std::uint64_t at,unsigned page)->service_callback::Task<bool>{
    const ValueFrame frame{value_depth};
    const auto type=property_set::read(bytes,0);
    if(array_depth && !array_scalar(type))throw property_set::Invalid{};
    if(type>UINT16_MAX)throw property_set::Invalid{};
    if((type&0xf000U)==0x1000U){
        (void)co_await unpack_vector(bytes,type,at,page);
    }else if((type&0xf000U)==0x2000U){
        (void)co_await unpack_array(type,bytes,at,page);
    }else if(text_element(type)){
        size_t pos=4;
        m.store(GuestAddress{at+8},bits,co_await unpack_text(bytes,pos,type,page));
    }else if(type==71){
        const auto clip=co_await allocate_value(8+unit);if(!clip)throw std::bad_alloc{};
        m.fill(GuestAddress{clip},0,8+unit);m.store(GuestAddress{at+8},bits,clip);
        m.store(GuestAddress{at},16,type);
        size_t pos=4;(void)co_await unpack_clip(bytes,pos,clip);
    }else if(type==14){
        if(bytes.size()<20)throw property_set::Invalid{};
        m.write(GuestAddress{at},bytes.subspan(4,16));
    }else{
        const bool blob=type==65 || type==70;
        const auto width=property_set::scalar_width(type);
        if(!width && !blob && type!=72)throw storage::Error{storage::invalid_function};
        const size_t n=width?*width:blob?property_set::read(bytes,4):16U;
        const size_t offset=blob?8U:4U;
        if(offset>bytes.size() || ((n+3)&~size_t{3})>bytes.size()-offset)throw property_set::Invalid{};
        auto dest=at+8;
        if(!width){
            dest=n?co_await allocate_value(n):0;if(n && !dest)throw std::bad_alloc{};
            m.store(GuestAddress{at+8+(blob?unit:0)},bits,dest);
            if(blob)m.store(GuestAddress{at+8},32,n);
        }
        if(n)m.write(GuestAddress{dest},bytes.subspan(offset,n));
    }
    m.store(GuestAddress{at},16,type);co_return true;
};
