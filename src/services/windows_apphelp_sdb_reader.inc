enum class Form {Open,Create,Close,Version,Scalar,Pointer,Copy,Named,Information,InformationByName,FreeInformation};
struct SdbEntry {std::string_view name;SdbQuery query;Form form;};
static constexpr SdbEntry entries[]{
#define SDB_SERVICE(name,args,wide,narrow,op,form) {#name,op,Form::form},
#include "apphelp_sdb_exports.inc"
#undef SDB_SERVICE
};
const auto& api=*std::find_if(std::begin(entries),std::end(entries),[&](const auto& e){return e.name==service.symbol;});
auto handle=call(0);
const auto finish=[&](std::uint64_t value){
    call.return_to(state,value,api.query==SdbQword);
    return std::optional<std::uint32_t>{};
};
try{
    const std::uint8_t pointer_bits=x86_?32:64;
    const unsigned info_size=x86_?36U:48U,description_slot=x86_?12U:16U;
    constexpr std::uint64_t owned_info=UINT64_C(0x314f464e49424453);
    if(api.form==Form::FreeInformation){
        if(handle>=16 && allocations_.contains(handle-16) && memory.load(GuestAddress{handle-16},64)==owned_info){
            memory.store(GuestAddress{handle-16},64,0);
            (void)free_heap(memory,handle-16,state);
        }
        return finish(0);
    }
    struct TemporaryDatabase {
        WindowsServices& services;GuestMemory& memory;GuestState& state;std::uint64_t pdb{};
        ~TemporaryDatabase(){if(pdb)(void)services.free_heap(memory,pdb,state);}
    } temporary{*this,memory,state};
    if(api.form==Form::InformationByName){
        if(!call(1))return finish(0);
        memory.store(GuestAddress{call(1)},pointer_bits,0);
        temporary.pdb=nested_service(state,memory,"apphelp.dll","SdbOpenDatabase",{handle,0});
        if(!temporary.pdb)return finish(0);
        handle=temporary.pdb;
    }else if(api.form==Form::Information){
        if(!call(1))return finish(0);
        memory.write(GuestAddress{call(1)},std::vector<std::uint8_t>(info_size));
    }
    if(api.form==Form::Open || api.form==Form::Create || api.form==Form::Version){
        if(!handle)return finish(0);
        auto path=read_utf16(memory,GuestAddress{handle});
        if(path.empty())return finish(0);
        if(api.form!=Form::Version && call(1)){
            if(call(1)!=1)return finish(0);
            if(auto native=detail::globalroot_file_path<char16_t>(path,true);!native.empty())path=std::move(native);
            else if(path.starts_with(u"\\??\\"))path.replace(0,4,u"\\\\?\\");
            else return finish(0);
        }else{
            path=full_windows_environment_path(std::move(path),runtime_.current_directory,runtime_.environment);
        }
        if(api.form==Form::Create){
            GuestScratch scratch(*this,memory,state);
            const auto path_address=scratch.text(path);
            if(!path_address)return finish(0);
            const auto pdb=allocate_heap(memory,sizeof(SdbWriteState));
            if(!pdb)return finish(0);
            SdbWriteState writer{};
            writer.magic=SDB_WRITE_MAGIC;
            // 資料庫格式跟隨客體 NT 系統版本，與個別 EXE 清單的相容版本無關。
            writer.major=windows_version_major>=10?3:2;
            writer.minor=windows_version_major>=10?0:1;
            try{
                writer.heap=nested_service(state,memory,"kernel32.dll","HeapCreate",{0,0,0});
                if(writer.heap){
                    writer.file=nested_service(state,memory,"kernel32.dll","CreateFileW",
                        {path_address,0x40000000U,1,0,2,0x80,0});
                    if(writer.file!=(x86_?UINT32_MAX:UINT64_MAX) && writer.file){
                        memory.write(GuestAddress{pdb},{reinterpret_cast<const std::uint8_t*>(&writer),sizeof(writer)});
                        return finish(pdb);
                    }
                    writer.file=0;
                }
            }catch(...){
                if(writer.file)nested_service(state,memory,"kernel32.dll","CloseHandle",{writer.file});
                if(writer.heap)nested_service(state,memory,"kernel32.dll","HeapDestroy",{writer.heap});
                (void)free_heap(memory,pdb,state);
                throw;
            }
            if(writer.heap)nested_service(state,memory,"kernel32.dll","HeapDestroy",{writer.heap});
            (void)free_heap(memory,pdb,state);
            return finish(0);
        }
        const auto source=filesystem_.open_reader(utf16_to_utf8(path),runtime_.application_source,utf16_to_utf8(runtime_.application_directory));
        if(source.error || !source.file || source.metadata.size<12 || source.metadata.size>SDB_LIMIT)return finish(0);
        std::vector<std::uint8_t> bytes(api.form==Form::Version?12:static_cast<std::size_t>(source.metadata.size));
        std::size_t at=0;
        while(at<bytes.size()){
            const auto part=source.file->read(std::span(bytes).subspan(at),at);
            if(part.error || !part.bytes || part.bytes>bytes.size()-at)return finish(0);
            at+=static_cast<std::size_t>(part.bytes);
        }
        if(sdb_u32(bytes.data()+8)!=0x66626473U)return finish(0);
        const auto major=sdb_u32(bytes.data());
        if(api.form==Form::Version){
            if(!call(1) || !call(2))return finish(0);
            memory.check(GuestAddress{call(1)},4,Access::Write);memory.check(GuestAddress{call(2)},4,Access::Write);
            memory.store(GuestAddress{call(1)},32,major);memory.store(GuestAddress{call(2)},32,sdb_u32(bytes.data()+4));
            return finish(1);
        }
        if(major!=2 && major!=3)return finish(0);
        const auto image=apphelp_cache::Sdb(bytes).reader_image();
        const auto pdb=allocate_heap(memory,image.size());
        if(!pdb)return finish(0);
        try{memory.write(GuestAddress{pdb},image);}
        catch(...){(void)free_heap(memory,pdb,state);throw;}
        return finish(pdb);
    }
    const auto fallback=api.query==SdbByte?call(2)&255:api.query==SdbWord?call(2)&65535:
                        api.query==SdbDword || api.query==SdbQword?call(2):0;
    const auto allocation=allocations_.find(handle);
    if(allocation==allocations_.end() || allocation->second<SDB_HEADER)return finish(fallback);
    const auto magic=memory.load(GuestAddress{handle},32);
    if(api.form==Form::Close && allocation->second>=sizeof(SdbWriteState) &&
       (magic==SDB_WRITE_MAGIC || magic==SDB_WRITE_CLOSING)){
        const auto file=memory.load(GuestAddress{handle+offsetof(SdbWriteState,file)},64);
        const auto heap=memory.load(GuestAddress{handle+offsetof(SdbWriteState,heap)},64);
        memory.store(GuestAddress{handle},32,0);
        nested_service(state,memory,"kernel32.dll","CloseHandle",{file});
        nested_service(state,memory,"kernel32.dll","HeapDestroy",{heap});
        (void)free_heap(memory,handle,state);
        return finish(0);
    }
    std::array<std::uint8_t,SDB_HEADER> header{};memory.read(GuestAddress{handle},header);
    const auto length=sdb_extent(header.data());
    if(!length || length>allocation->second)return finish(fallback);
    if(api.form==Form::Close){
        memory.store(GuestAddress{handle},32,0);(void)free_heap(memory,handle,state);return finish(0);
    }
    // 慢路徑以快照隔離客體可寫的索引，避免核對後又被另一條客體執行緒變更。
    std::vector<std::uint8_t> copy(length);memory.read(GuestAddress{handle},copy);
    const std::span<const std::uint8_t> image=copy;
    if(sdb_extent(image.data())!=image.size())return finish(fallback);
    if(api.form==Form::Named){
        if(!call(4))return finish(0);
        auto compare=[&](std::uint32_t offset,std::uint32_t units){
            return nested_service(state,memory,"kernel32.dll","CompareStringOrdinal",{handle+offset,units,call(4),UINT32_MAX,1})==2?1:0;
        };
        return finish(sdb_find_named(image.data(),static_cast<std::uint32_t>(call(1)),static_cast<std::uint32_t>(call(2)),
                                    static_cast<std::uint32_t>(call(3)),&compare,[](void* ctx,std::uint32_t offset,std::uint32_t units){
            return (*static_cast<decltype(compare)*>(ctx))(offset,units);
        }));
    }
    if(api.form==Form::Information || api.form==Form::InformationByName){
        const auto fields=sdb_info_fields(image.data());
        const bool owned=api.form==Form::InformationByName;
        const auto guid_slot=description_slot+pointer_bits/8;
        const auto block=owned?allocate_heap(memory,16+info_size+fields.name.size):0;
        if(owned && !block)return finish(0);
        const auto out=owned?block+16:call(1);
        try{
            if(owned){
                memory.store(GuestAddress{block},64,owned_info);
                memory.write(GuestAddress{out},std::vector<std::uint8_t>(info_size));
                if(fields.name.value)memory.write(GuestAddress{out+info_size},image.subspan(fields.name.offset,fields.name.size));
            }
            memory.store(GuestAddress{out},32,fields.guid.value?1:0);
            memory.store(GuestAddress{out+4},32,fields.major);
            memory.store(GuestAddress{out+8},32,fields.minor);
            memory.store(GuestAddress{out+description_slot},pointer_bits,fields.name.value?(owned?out+info_size:handle+fields.name.offset):0);
            if(fields.guid.value)memory.write(GuestAddress{out+guid_slot},image.subspan(fields.guid.offset,16));
            memory.store(GuestAddress{out+guid_slot+16},32,fields.platform);
            if(owned)memory.store(GuestAddress{call(1)},pointer_bits,out);
        }catch(...){if(owned)(void)free_heap(memory,block,state);throw;}
        return finish(1);
    }
    const auto id=api.query==SdbDatabaseId?0:static_cast<std::uint32_t>(call(1));
    const auto aux=api.query==SdbNext || api.query==SdbFindFirst || api.query==SdbFindNext?static_cast<std::uint32_t>(call(2)):0;
    const auto answer=sdb_query(image.data(),api.query,id,aux,fallback);
    if(api.form==Form::Scalar)return finish(answer.value);
    if(!answer.value)return finish(0);
    if(api.form==Form::Pointer)return finish(handle+answer.offset);
    const auto dest=call(api.query==SdbDatabaseId?1:2);
    const auto capacity=api.query==SdbDatabaseId?16:call(3);
    if(!dest || (api.query==SdbString?answer.size/2:answer.size)>capacity)return finish(0);
    if(answer.size)memory.write(GuestAddress{dest},image.subspan(answer.offset,answer.size));
    return finish(1);
}catch(const apphelp_cache::Error&){return finish(0);}
catch(const std::invalid_argument&){return finish(0);}
catch(const std::bad_alloc&){last_error_=8;return finish(0);}
