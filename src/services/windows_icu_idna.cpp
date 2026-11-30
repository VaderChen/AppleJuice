#include "x64arm/windows_services.hpp"
#include "icu_guest_abi.hpp"
#include "icu_idna_layout.hpp"
#include "icu_resource_files.hpp"
#include <unicode/usprep.h>
#include <unicode/uidna.h>

namespace x64arm {
namespace {
using namespace icu_abi;
using IdnaHandle=std::unique_ptr<UIDNA,decltype(&uidna_close)>;

struct StringPrepProfile {
    std::unique_ptr<UStringPrepProfile,decltype(&usprep_close)> native{nullptr,usprep_close};
    std::size_t references{1};
};

std::shared_ptr<const icu_resource_files::Package> stringprep_package(ReadOnlyFiles& filesystem,
        std::string path,const std::string& name,UErrorCode& status){
    using namespace icu_resource_files;
    std::replace(path.begin(),path.end(),'\\','/');
    const bool archive=path.ends_with(".dat");
    auto source=filesystem.open(archive?path:path+(path.ends_with('/')?"":"/")+name+".spp");
    Files files;
    if(!archive && source.bytes){
        if(!valid_stringprep(*source.bytes)){status=U_INVALID_FORMAT_ERROR;return {};}
        files.emplace(name,*source.bytes);
    }else{
        auto package=path.substr(path.find_last_of('/')+1);
        std::string tree;
        if(archive)package.resize(package.size()-4);
        else if(source.error==2 || source.error==3){
            source=filesystem.open(path+".dat");
            const auto separator=package.find('-');
            if((source.error==2 || source.error==3) && separator!=package.npos){
                tree=package.substr(separator+1);
                package.resize(separator);
                source=filesystem.open(path.substr(0,path.size()-tree.size()-1)+".dat");
            }
        }
        if(!source.bytes){status=source.error==8?U_MEMORY_ALLOCATION_ERROR:U_FILE_ACCESS_ERROR;return {};}
        const auto key=package+"/"+(tree.empty()?"":tree+"/")+name+".spp";
        files=unpack(*source.bytes,tree,status,ItemType::StringPrep,key);
        if(files.empty()){if(status==U_MISSING_RESOURCE_ERROR)status=U_FILE_ACCESS_ERROR;return {};}
        if(!valid_stringprep(files.begin()->second)){status=U_INVALID_FORMAT_ERROR;return {};}
    }
    return stage(files,{},status,ItemType::StringPrep);
}

static_assert(sizeof(UParseError)==72 && offsetof(UParseError,preContext)==8);
static_assert(sizeof(UIDNAInfo)==16 && offsetof(UIDNAInfo,errors)==4);
}

struct IcuIdnaState {
    std::map<std::uint64_t,IdnaHandle> handles;
    // ICU 以路徑與名稱快取已載入的設定檔。讓每個客體在重開時沿用同一份已驗證的快照。
    using ProfileKey=std::pair<std::string,std::string>;
    std::map<ProfileKey,std::shared_ptr<const icu_resource_files::Package>> packages;
    std::map<std::uint64_t,StringPrepProfile> profiles;
};

std::span<const WindowsServiceDescriptor> icu_idna_service_descriptors(){
    static constexpr WindowsServiceDescriptor entries[]{
#define ICU_IDNA_API(name,count) {"icu.dll",#name,count,0,0,0,true},
#define ICU_IDNA_QUERY(name,count,type,label) {"icu.dll",#name,count,0,0,0,true},
#include "icu_idna_services.inc"
#undef ICU_IDNA_QUERY
#undef ICU_IDNA_API
    };
    return entries;
}

std::optional<std::uint32_t> WindowsServices::invoke_icu_idna(GuestState& state,GuestMemory& memory,
        const WindowsServiceDescriptor& service){
    const WindowsCall call(state,memory,service);
    const auto name=service.symbol;
    const auto finish=[&](std::uint64_t value=0){
        call.return_to(state,value);
        return std::optional<std::uint32_t>{};
    };
    if(name=="usprep_close"){
        if(icu_idna_){
            auto& profiles=icu_idna_->profiles;
            const auto found=profiles.find(call(0));
            if(found!=profiles.end() && !--found->second.references){
                profiles.erase(found);
                (void)free_heap(memory,call(0),state);
            }
        }
        return finish();
    }
    if(name=="uidna_close"){
        if(icu_idna_ && icu_idna_->handles.erase(call(0)))(void)free_heap(memory,call(0),state);
        return finish();
    }
    IcuStatus status(memory,call(service.arguments-1));
    const auto result=[&](std::uint64_t value=0){status.commit();return finish(value);};
    const auto invalid=[&](){status.value=U_ILLEGAL_ARGUMENT_ERROR;return result();};
    if(U_FAILURE(status.value))return finish();
    try{
        if(name=="usprep_open" || name=="usprep_openByType"){
            if(!icu_idna_)icu_idna_=std::make_shared<IcuIdnaState>();
            auto& profiles=icu_idna_->profiles;
            StringPrepProfile profile;
            bool builtin=true;
            if(name=="usprep_open"){
                if(!call(1))return invalid();
                IcuIdnaState::ProfileKey key{call(0)?read_ansi(memory,call(0)):std::string{},read_ansi(memory,call(1))};
                const auto& [path,file]=key;
                if(!icu_resource_files::item_name(file) || (call(0) && path.empty())){
                    status.value=U_FILE_ACCESS_ERROR;return result();
                }
                builtin=path.empty() || path=="ICUDATA";
                if(builtin){
                    profile.native.reset(usprep_open(path.empty()?nullptr:"ICUDATA",file.c_str(),&status.value));
                }else{
                    const auto cached=icu_idna_->packages.find(key);
                    const auto package=cached==icu_idna_->packages.end()?
                        stringprep_package(filesystem_,path,file,status.value):cached->second;
                    if(!package)return result();
                    profile.native.reset(usprep_open(package->native_path.c_str(),file.c_str(),&status.value));
                    if(profile.native && cached==icu_idna_->packages.end())
                        icu_idna_->packages.emplace(std::move(key),package);
                }
            }else{
                const auto type=signed_argument(call(0));
                if(type<USPREP_RFC3491_NAMEPREP || type>USPREP_RFC4518_LDAP_CI)return invalid();
                profile.native.reset(usprep_openByType(static_cast<UStringPrepProfileType>(type),&status.value));
            }
            if(!profile.native)return result();
            for(auto& [handle,item]:profiles){
                if(item.native==profile.native){++item.references;return result(handle);}
            }
            icu_idna::StringPrepView view;
            view.fallback=host_service_stub("icu.dll","usprep_prepare").value;
            if(builtin){
                view.builtin=1;
                for(UChar c=0x20;c<=0x7e;++c){
                    UErrorCode check=U_ZERO_ERROR;
                    UChar out[2]{};
                    const auto size=usprep_prepare(profile.native.get(),&c,1,out,2,0,nullptr,&check);
                    if(U_SUCCESS(check) && size==1 && out[0]>=0x20 && out[0]<=0x7e)
                        view.ascii[c-0x20]=static_cast<std::uint8_t>(out[0]);
                }
            }
            const auto handle=allocate_heap(memory,sizeof(view));
            if(!handle){status.value=U_MEMORY_ALLOCATION_ERROR;return result();}
            try{
                write_icu_record(memory,handle,view);
                profiles.emplace(handle,std::move(profile));
            }
            catch(...){(void)free_heap(memory,handle,state);throw;}
            return result(handle);
        }
        if(name=="usprep_prepare"){
            if(!icu_idna_)return invalid();
            const auto found=icu_idna_->profiles.find(call(0));
            if(found==icu_idna_->profiles.end())return invalid();
            const IcuTextInput<UChar> input(memory,call(1),signed_argument(call(2)),status.value);
            if(U_FAILURE(status.value))return result();
            UParseError detail{};
            read_icu_record(memory,call(6),detail);
            auto length=icu_output<UChar>(memory,call(3),signed_argument(call(4)),status,IcuOutput::String,
                [&](UChar* dest,std::int32_t capacity,UErrorCode* error){
                    return usprep_prepare(found->second.native.get(),input.get(),input.length,dest,capacity,
                                          signed_argument(call(5)),call(6)?&detail:nullptr,error);
                });
            if(status.value==U_STRINGPREP_PROHIBITED_ERROR || status.value==U_STRINGPREP_UNASSIGNED_ERROR ||
               status.value==U_STRINGPREP_CHECK_BIDI_ERROR)write_icu_record(memory,call(6),detail);
            return finish(length);
        }
        if(name=="uidna_openUTS46"){
            IdnaHandle native(uidna_openUTS46(static_cast<std::uint32_t>(call(0)),&status.value),uidna_close);
            if(!native)return result();
            if(!icu_idna_)icu_idna_=std::make_shared<IcuIdnaState>();
            icu_idna::View view;
#define ICU_IDNA_API(...)
#define ICU_IDNA_QUERY(name,count,type,label) \
            view.fallback[static_cast<std::size_t>(icu_idna::Conversion::name)]=host_service_stub("icu.dll",#name).value;
#include "icu_idna_services.inc"
#undef ICU_IDNA_QUERY
#undef ICU_IDNA_API
            const auto handle=allocate_heap(memory,sizeof(view));
            if(!handle){status.value=U_MEMORY_ALLOCATION_ERROR;return result();}
            try{
                write_icu_record(memory,handle,view);
                icu_idna_->handles.emplace(handle,std::move(native));
            }
            catch(...){(void)free_heap(memory,handle,state);throw;}
            return result(handle);
        }
        if(!icu_idna_)return invalid();
        const auto found=icu_idna_->handles.find(call(0));
        if(found==icu_idna_->handles.end())return invalid();
        const auto* idna=found->second.get();
        const auto source=call(1),dest=call(3),details=call(5);
        const auto input_length=signed_argument(call(2)),capacity=signed_argument(call(4));
        if(!details || (source?input_length< -1:input_length!=0) ||
           (dest?capacity<0:capacity!=0) || (source && source==dest))return invalid();
        const auto info_size=std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(memory.load(GuestAddress{details},16)));
        if(info_size<static_cast<std::int16_t>(sizeof(UIDNAInfo)))return invalid();
        const auto extent=static_cast<std::size_t>(info_size);
        memory.check(GuestAddress{details},extent,Access::Write);
        UIDNAInfo info=UIDNA_INFO_INITIALIZER;
        const UIDNAInfo clean=UIDNA_INFO_INITIALIZER;
        const auto convert=[&]<class Char>(auto operation){
            const IcuTextInput<Char> input(memory,source,input_length,status.value);
            if(U_FAILURE(status.value))return std::uint32_t{};
            return icu_preserving_output<Char>(memory,dest,capacity,status,
                [&](Char* output,std::int32_t count,UErrorCode* error){
                    info=clean;
                    return operation(idna,input.get(),input.length,output,count,&info,error);
                });
        };
        const bool label=name.starts_with("uidna_label");
        const bool ascii=name.find("ToASCII")!=name.npos;
        // UTF-8 的 Unicode 入口在歷史 ABI 中沒有 UTF8 前的底線。
        const auto output_length=name.ends_with("UTF8")?convert.template operator()<char>(label?
            (ascii?uidna_labelToASCII_UTF8:uidna_labelToUnicodeUTF8):
            (ascii?uidna_nameToASCII_UTF8:uidna_nameToUnicodeUTF8)):
            convert.template operator()<UChar>(label?(ascii?uidna_labelToASCII:uidna_labelToUnicode):
                                                     (ascii?uidna_nameToASCII:uidna_nameToUnicode));
        info.size=info_size;
        if(extent>sizeof(info))memory.write(GuestAddress{details+sizeof(info)},
            std::vector<std::uint8_t>(extent-sizeof(info)));
        write_icu_record(memory,details,info);
        return result(output_length);
    }catch(const std::bad_alloc&){
        status.value=U_MEMORY_ALLOCATION_ERROR;
        return result();
    }
}
}
