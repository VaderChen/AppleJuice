// ATL 10 起屬性表在前段另存串流允許的類別，DISPID 與頁面指標均改了位置。
const auto dll=service.family.substr(atl_persist_prefix.size());
const bool legacy=dll=="atl.dll";
const bool typed=!legacy && dll!="atl80.dll";
const bool extended=typed && dll!="atl90.dll";
const bool load=name.ends_with("_Load");
const bool stream_format=name.starts_with("AtlIPersistStreamInit");
const unsigned map_arg=(load?1U:2U)+(stream_format?0U:1U);
const auto storage=call(0), map=call(map_arg), object=call(map_arg+1), unknown=call(map_arg+2);
if (!legacy && (!storage || !map || !object || !unknown)) co_return finish(e_invalidarg);
if (!map || (!storage && (stream_format || !load))) co_return finish(e_pointer);
const unsigned page_field=extended?unit:2*unit;
const unsigned iid_field=extended?2*unit:3*unit;
const unsigned dispid_field=extended?4*unit+4:unit;
const unsigned offset_field=4*unit+(extended?8:0);
const unsigned stride=(offset_field+10+unit-1)/unit*unit;
const auto pointer=[&](std::uint64_t at){return m.load(GuestAddress{at},bits);};
const auto failed=[](std::uint64_t hr){return (hr&0x80000000U)!=0;};
const unsigned variant_size=x86_?16:24;
const auto variant=scratch(variant_size), value=variant+8;
const auto iid_null=scratch(16), out=scratch(unit);
const auto no_args=scratch(2*unit+8), put_args=scratch(2*unit+8), named=scratch(4);
m.store(GuestAddress{named},32,0xfffffffdU); // DISPID_PROPERTYPUT
m.store(GuestAddress{put_args},bits,variant);
m.store(GuestAddress{put_args+unit},bits,named);
m.store(GuestAddress{put_args+2*unit},32,1);
m.store(GuestAddress{put_args+2*unit+4},32,1);
std::uint64_t dispatch=0, last_iid=0;
const auto vt=[&](){return m.load(GuestAddress{variant},16);};
const auto set_type=[&](std::uint64_t type){m.store(GuestAddress{variant},16,type);};
const auto clear=[&]()->service_callback::Task<std::uint64_t>{
    const auto status=vt()?co_await api("oleaut32.dll","VariantClear",{variant}):0;
    m.fill(GuestAddress{variant},0,variant_size);
    co_return status;
};
const auto invoke=[&](std::uint64_t dispid,unsigned flags)->service_callback::Task<std::uint64_t>{
    const bool get=flags==2;
    co_return co_await com(dispatch,6,{dispid,iid_null,0x400,flags,get?no_args:put_args,get?variant:0,0,0});
};
const auto put_property=[&](std::uint64_t dispid)->service_callback::Task<std::uint64_t>{
    const auto actual=vt();
    if ((actual==9 || actual==13 || (actual&0x6000U)) && !failed(co_await invoke(dispid,8))) co_return 0;
    co_return failed(co_await invoke(dispid,4))?0x80004005U:0;
};
const auto select_dispatch=[&](std::uint64_t iid)->service_callback::Task<std::uint64_t>{
    if (iid!=last_iid) {
        if (dispatch) (void)co_await com(dispatch,2,{});
        dispatch=0;
        m.store(GuestAddress{out},bits,0);
        if (!iid || !unknown || failed(co_await com(unknown,0,{iid,out}))) co_return 0x80004005U;
        dispatch=pointer(out);
        last_iid=iid;
    }
    if (!dispatch) co_return 0x80004005U;
    co_return 0;
};
if (stream_format) {
#include "windows_atl_persist_stream.inc"
}
#include "windows_atl_property_bag.inc"
