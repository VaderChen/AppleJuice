#include "windows_esent_session.hpp"
#include "windows_esent_open_info.hpp"
#include "windows_esent_instance_info.hpp"
#include "windows_locale_data.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/windows_version.hpp"
#include <bit>

namespace x64arm {
namespace {
constexpr WindowsServiceDescriptor ese_descriptor(std::string_view name,unsigned stack_bytes,std::uint32_t wide=0){
    return {"esent.dll",name,stack_bytes/4-static_cast<unsigned>(std::popcount(wide)),wide};
}
}
std::span<const WindowsServiceDescriptor> esent_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
#define ESE_API(name, ...) ese_descriptor(#name, __VA_ARGS__),
#define ESE_TEXT(name, bytes) {"esent.dll", #name "A", bytes / 4}, {"esent.dll", #name "W", bytes / 4},
#include "esent_exports.inc"
#undef ESE_TEXT
#undef ESE_API
    };return table;
}
EsentState& WindowsServices::esent_bridge(){if(!esent_)esent_=std::make_shared<EsentState>();else if(esent_.use_count()>1)esent_=std::make_shared<EsentState>(*esent_);return *esent_;}
bool WindowsServices::same_esent(const WindowsServices& other)const{return !esent_ || !other.esent_?esent_==other.esent_:*esent_==*other.esent_;}

std::optional<std::uint32_t> WindowsServices::invoke_esent(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    using ese_api::require;const WindowsCall args(state,memory,service);const auto name=service.symbol;const bool wide=name.ends_with('W');const auto saved=last_error_;
    const std::uint8_t bits=x86_?32:64;const auto d=[&](unsigned i){return static_cast<std::uint32_t>(args(i));};
    const auto text=[&](unsigned i){return ese_api::input(memory,args(i),wide);};
    const auto done=[&](std::int32_t result){last_error_=saved;args.return_to(state,static_cast<std::uint32_t>(result));return std::optional<std::uint32_t>{};};
    try{
        auto& bridge=esent_bridge();
        const auto path=[&](unsigned i){auto value=text(i);require(!value.empty(),-1217);return full_windows_environment_path(std::move(value),runtime_.current_directory,runtime_.environment);};
        const auto output_handle=[&](unsigned i){ese_api::writable(memory,args(i),bits/8);};
        if(name=="JetFreeBuffer"){
            const auto buffer=args(0);
            if(buffer){
                require(bridge.info_buffers.contains(buffer));
                require(free_heap(memory,buffer,state));
                bridge.info_buffers.erase(buffer);
            }
            return done(0);
        }
        if(name.starts_with("JetGetInstanceInfo")){
            const auto count_out=args(0),array_out=args(1);
            ese_api::writable(memory,count_out,4);
            ese_api::writable(memory,array_out,bits/8);
            if(wide){
                memory.store(GuestAddress{count_out},32,0);
                memory.store(GuestAddress{array_out},bits,0);
            }
            ese_api::InstanceInfoImage image(bridge,wide,bits/8);
            std::uint64_t buffer=0;
            if(image.size() || !wide){
                buffer=allocate_heap(memory,std::max<std::size_t>(image.size(),1));
                require(buffer!=0,-1011);
                try{
                    image.write(memory,buffer);
                    bridge.info_buffers.insert(buffer);
                }catch(...){(void)free_heap(memory,buffer,state);throw;}
            }
            memory.store(GuestAddress{count_out},32,bridge.instances.size());
            memory.store(GuestAddress{array_out},bits,buffer);
            return done(0);
        }
        if(name.starts_with("JetSetSystemParameter") || name.starts_with("JetGetSystemParameter")){
            const bool set=name.starts_with("JetSet");const auto id=d(2);std::uint64_t instance{};
            const auto nil=x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX;
            if(args(1) && args(1)!=nil)instance=bridge.session(args(1)).instance;
            else if(set && args(0))instance=memory.load(GuestAddress{args(0)},bits);
            else if(!set)instance=args(0);
            if(instance==nil)instance=0;
            if(!instance && !bridge.multi_instance)instance=bridge.legacy_instance;
            auto* inst=instance?&bridge.instance(instance):nullptr;
            if(id==72){
                auto& index=(inst?inst->parameters:bridge.defaults).at(id);
                if(!set){
                    require(args(3)!=0);
                    require(d(5)>=8,-1038);
                    ese_api::writable(memory,args(3),8);
                    memory.store(GuestAddress{args(3)},32,index.number);
                    memory.store(GuestAddress{args(3)+4},32,index.mapping_flags);
                }else if(!args(3)){
                    index=EsentState::default_unicode_index();
                }else{
                    const auto id_in=static_cast<std::uint32_t>(memory.load(GuestAddress{args(3)},32));
                    const auto locale=windows_resolved_locale_id(id_in);
                    if(!inst)require(locale.has_value());
                    auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{args(3)+4},32));
                    // ESE 會在呼叫端的 JET_UNICODEINDEX 補上 LCMAP_SORTKEY。
                    if(flags!=0x200)flags|=0x400;
                    memory.store(GuestAddress{args(3)+4},32,flags);
                    constexpr std::uint32_t sort_modifiers=0x0803183f;
                    require((flags&~sort_modifiers)==0x400);
                    index.mapping_flags=flags;
                    require(locale.has_value());
                    index.number=*locale;
                }
                return done(0);
            }
            if(id==16 || id==177 || id==38){
                auto* session=args(1) && args(1)!=nil?&bridge.session(args(1)):nullptr;
                if(id==38){
                    require(session && !set);
                    ese_api::writable(memory,args(3),bits/8);
                    memory.store(GuestAddress{args(3)},bits,session->transaction_level);
                }else{
                    auto& value=(inst?inst->parameters:bridge.defaults).at(id).number;
                    if(set){
                        if(id==16){
                            require(!(d(3)&~0x3bU));
                            if(session)session->commit_default=d(3);
                            else value=d(3);
                        }else{require(args(3)<=1000);value=args(3);}
                    }else{
                        const std::uint8_t width=id==16?32:bits;
                        ese_api::writable(memory,args(3),width/8);
                        memory.store(GuestAddress{args(3)},width,id==16 && session?session->commit_default:value);
                    }
                }
                return done(0);
            }
            if(id==104){
                if(set){require(args(3)>=1 && args(3)<=1024);require(bridge.instances.empty() || args(3)==bridge.maximum_instances,-1030);bridge.maximum_instances=static_cast<std::uint32_t>(args(3));}
                else {ese_api::writable(memory,args(3),bits/8);memory.store(GuestAddress{args(3)},bits,bridge.maximum_instances);}return done(0);
            }
            if(id==64){
                if(set){const auto value=args(3);require(value==2048 || value==4096 || value==8192 || value==16384 || value==32768);
                    require(bridge.instances.empty() || value==bridge.page_size,-1030);bridge.page_size=static_cast<std::uint32_t>(value);}
                else {ese_api::writable(memory,args(3),bits/8);memory.store(GuestAddress{args(3)},bits,bridge.page_size);}return done(0);
            }
            if(id==70){
                require(!set && args(3));const auto error=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{args(3)},bits)));
                static const std::map<std::int32_t,std::u16string_view> names{
                    {-602,u"JET_errUnicodeTranslationFail"},
                    {0,u"JET_errSuccess"},{1004,u"JET_wrnColumnNull"},{1006,u"JET_wrnBufferTruncated"},{1007,u"JET_wrnDatabaseAttached"},{1813,u"JET_wrnFileOpenReadOnly"},
                    {-550,u"JET_errDatabaseDirtyShutdown"},{-900,u"JET_errInvalidGrbit"},{-1001,u"JET_errFeatureNotAvailable"},{-1002,u"JET_errInvalidName"},{-1003,u"JET_errInvalidParameter"},
                    {-1008,u"JET_errDatabaseFileReadOnly"},{-1010,u"JET_errInvalidDatabaseId"},{-1011,u"JET_errOutOfMemory"},{-1013,u"JET_errOutOfCursors"},{-1018,u"JET_errReadVerifyFailure"},
                    {-1022,u"JET_errDiskIO"},{-1028,u"JET_errInvalidDatabase"},{-1029,u"JET_errNotInitialized"},{-1030,u"JET_errAlreadyInitialized"},{-1032,u"JET_errFileAccessDenied"},
                    {-1038,u"JET_errBufferTooSmall"},{-1047,u"JET_errInvalidBufferSize"},{-1086,u"JET_errInstanceNameInUse"},{-1093,u"JET_errInvalidSesparamId"},{-1101,u"JET_errOutOfSessions"},{-1104,u"JET_errInvalidSesid"},{-1115,u"JET_errInvalidInstance"},
                    {-1202,u"JET_errDatabaseInUse"},{-1203,u"JET_errDatabaseNotFound"},{-1206,u"JET_errDatabaseCorrupted"},{-1207,u"JET_errDatabaseLocked"},{-1213,u"JET_errPageSizeMismatch"},
                    {-1217,u"JET_errDatabaseInvalidPath"},{-1302,u"JET_errTableLocked"},{-1305,u"JET_errObjectNotFound"},{-1310,u"JET_errInvalidTableId"},{-1311,u"JET_errTooManyOpenTables"},
                    {-1507,u"JET_errColumnNotFound"},{-1601,u"JET_errRecordNotFound"},{-1603,u"JET_errNoCurrentRecord"},{-1811,u"JET_errFileNotFound"},{-1910,u"JET_errSessionSharingViolation"},{-1912,u"JET_errSessionContextAlreadySet"},{-1913,u"JET_errSessionContextNotSetByThisThread"},{-1914,u"JET_errSessionInUse"},{-1916,u"JET_errOneDatabasePerSession"}};
                const auto found=names.find(error);require(found!=names.end());return done(ese_api::text_output(memory,found->second,wide,args(4),d(5)));
            }
            auto& params=inst?inst->parameters:bridge.defaults;const auto found=params.find(id);require(found!=params.end());auto& parameter=found->second;
            const bool string=id<=3 || id==34;
            if(set){
                require(!inst || !inst->initialized,-1030);
                if(string){auto value=text(4);require(!value.empty());
                    if(id==34){value=ese_api::folded(std::move(value));require(value==u"on" || value==u"off");}
                    else if(id==3){require(value.size()==3 && value.find_first_of(u"\\/:.*?\"")==value.npos);}
                    else {value=full_windows_environment_path(std::move(value),runtime_.current_directory,runtime_.environment);if(id!=1 && value.back()!=u'\\')value+=u'\\';}
                    parameter.text=std::move(value);
                }else {require(args(3)<=(id==102?1U:id==5?30000U:2147483647U));parameter.number=args(3);}return done(0);
            }
            if(string)return done(ese_api::text_output(memory,parameter.text,wide,args(4),d(5)));
            ese_api::writable(memory,args(3),bits/8);memory.store(GuestAddress{args(3)},bits,parameter.number);return done(0);
        }
        if(name.starts_with("JetCreateInstance")){
            output_handle(0);const bool extended=name.starts_with("JetCreateInstance2");if(extended)require(d(3)==0,-900);
            require(!bridge.legacy_instance,-1080);auto instance_name=text(1);require(instance_name.size()<=255,-1002);
            for(const auto& [id,inst]:bridge.instances){(void)id;require(ese_api::folded(inst.name)!=ese_api::folded(instance_name),-1086);}
            require(bridge.instances.size()<bridge.maximum_instances,-1214);EsentState::Instance inst;inst.name=std::move(instance_name);inst.display=extended?text(2):inst.name;inst.parameters=bridge.defaults;
            const auto id=bridge.handle();bridge.instances.emplace(id,std::move(inst));bridge.multi_instance=true;memory.store(GuestAddress{args(0)},bits,id);return done(0);
        }
        if(name=="JetInit" || name=="JetInit2"){
            if(name=="JetInit2")require(d(1)==0,-900);if(args(0))output_handle(0);
            auto id=args(0)?memory.load(GuestAddress{args(0)},bits):0;if(id==(x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX))id=0;
            if(!id){require(!bridge.multi_instance,-1081);id=bridge.legacy_instance;
                if(!id){EsentState::Instance inst;inst.parameters=bridge.defaults;id=bridge.handle();bridge.instances.emplace(id,std::move(inst));bridge.legacy_instance=id;}}
            auto& inst=bridge.instance(id);require(!inst.initialized,-1030);inst.initialized=true;if(args(0))memory.store(GuestAddress{args(0)},bits,id);return done(0);
        }
        if(name=="JetTerm" || name=="JetTerm2"){
            const auto flags=name=="JetTerm2"?d(1):0U;require(!(flags&~7U) && (flags&3U)!=3U,-900);
            auto id=args(0);if(!id && !bridge.multi_instance)id=bridge.legacy_instance;(void)bridge.instance(id);
            for(const auto& [sid,s]:bridge.sessions){(void)sid;require(s.instance!=id || !s.busy,-1914);}
            std::erase_if(bridge.cursors,[&](const auto& entry){return entry.second.instance==id;});std::erase_if(bridge.sessions,[&](const auto& entry){return entry.second.instance==id;});
            for(auto it=bridge.documents.begin();it!=bridge.documents.end();){if(it->second.instance!=id){++it;continue;}if(it->second.file)close_transfer_handle(memory,it->second.file);it=bridge.documents.erase(it);}
            bridge.instances.erase(id);if(bridge.legacy_instance==id)bridge.legacy_instance=0;return done(0);
        }
        if(name.starts_with("JetBeginSession") || name=="JetDupSession"){
            output_handle(1);auto instance=args(0);if(name=="JetDupSession")instance=bridge.session(instance).instance;
            else {if(!instance && !bridge.multi_instance)instance=bridge.legacy_instance;}
            const auto id=bridge.add_session(instance);memory.store(GuestAddress{args(1)},bits,id);return done(0);
        }
        if(name=="JetSetSessionContext"){
            bridge.session(args(0)).set_context(args(1),x86_?UINT32_MAX:UINT64_MAX,thread_identifier(threads_.current));
            return done(0);
        }
        if(name=="JetResetSessionContext"){
            bridge.session(args(0)).reset_context(thread_identifier(threads_.current));
            return done(0);
        }
        if(name=="JetGetSessionInfo"){
            bridge.session(args(0)).write_info(memory,args(1),d(2),d(3),bits);
            return done(0);
        }
        if(name=="JetGetVersion"){
            (void)bridge.session(args(0));
            ese_api::writable(memory,args(1),4);
            constexpr auto version=((windows_version_major&15U)<<28) | ((windows_version_minor&15U)<<24) |
                                   ((windows_version_build&65535U)<<8) | (X64ARM_NT_SERVICE_PACK&255U);
            memory.store(GuestAddress{args(1)},32,version);
            return done(0);
        }
        if(name=="JetSetSessionParameter"){
            return done(ese_api::set_session_parameter(bridge.session(args(0)),memory,
                        static_cast<ese_api::SessionParam>(d(1)),args(2),d(3)));
        }
        if(name=="JetGetSessionParameter"){
            const auto& s=bridge.inspect_session(args(0));
            const auto priority=bridge.instance(s.instance).parameters.at(177).number;
            ese_api::get_session_parameter(s,memory,static_cast<ese_api::SessionParam>(d(1)),
                                           args(2),d(3),args(4),static_cast<std::uint32_t>(priority));
            return done(0);
        }
        // 交易：資料庫以唯讀開啟，沒有可回復的修改；這裡維護工作階段的巢狀層級（JetGetSessionInfo／JET_sesparamTransactionLevel 讀同一欄位）。
        if(name=="JetBeginTransaction" || name=="JetBeginTransaction2"){
            auto& session=bridge.session(args(0));if(name.ends_with('2'))require(!(d(1)&~1U),-900); // JET_bitTransactionReadOnly
            require(session.transaction_level<7,-1103); // JET_errTransTooDeep
            ++session.transaction_level;return done(0);
        }
        if(name=="JetCommitTransaction" || name=="JetRollback"){
            auto& session=bridge.session(args(0));const bool commit=name=="JetCommitTransaction";
            require(!(d(1)&~(commit?0x7U:0x1U)),-900); // 提交：LazyFlush／WaitLastLevel0Commit／WaitAllLevel0Commit；回復：JET_bitRollbackAll
            require(session.transaction_level!=0,-1054); // JET_errNotInTransaction
            if(!commit && (d(1)&1U))session.transaction_level=0;else --session.transaction_level;
            return done(0);
        }
        if(name=="JetIdle"){(void)bridge.session(args(0));return done(1058);} // JET_wrnNoIdleActivity：沒有背景整理工作
        if(name=="JetStopBackup" || name=="JetStopBackupInstance")return done(0); // 沒有進行中的備份
        if(name=="JetGetThreadStats"){
            // JET_THREADSTATS（cbStruct 與七個計數）；引擎不統計分頁與記錄活動，全部為 0。
            require(args(0)!=0);require(d(1)>=32,-1038);ese_api::writable(memory,args(0),32);memory.fill(GuestAddress{args(0)},0,32);memory.store(GuestAddress{args(0)},32,32);return done(0);
        }
        if(name=="JetEndSession"){require(!(d(1)&~1U),-900);bridge.end_session(args(0));return done(0);}
        if(name.starts_with("JetGetDatabaseFileInfo")){
            EsentState::Operation op;
            op.path=path(0);
            op.key=ese_api::folded(op.path);
            op.query=EsentState::FileQuery{args(1),0,d(2),d(3)};
            op.saved_error=saved;
            const auto token=bridge.next_operation++;
            bridge.operations.emplace(token,std::move(op));
            return resume_esent(state,memory,token,0);
        }
        if(name=="JetGetMaxDatabaseSize"){
            const auto& document=bridge.document(args(0),d(1));
            ese_api::writable(memory,args(2),4);
            memory.store(GuestAddress{args(2)},32,document.maximum_pages);
            return done(0);
        }
        if(name.starts_with("JetGetDatabaseInfo")){
            const auto dbid=d(1);
            const auto& doc=bridge.document(args(0),dbid);
            const auto level=ese_api::open_db_info_level(d(4));
            std::optional<FileMetadata> file;
            if(level==ese_api::OpenDbInfo::FileSize || level==ese_api::OpenDbInfo::FileSizeOnDisk){
                const auto info=file_handle_information(doc.file);
                require(!info.error,-1022);
                file=info.metadata;
            }
            const auto index_lcid=static_cast<std::uint32_t>(bridge.instance(doc.instance).parameters.at(72).number);
            ese_api::write_open_info(memory,doc,bridge.session(args(0)).databases.at(dbid).flags,index_lcid,
                                     wide,args(2),d(3),d(4),file?&*file:nullptr);
            return done(0);
        }
        if(name=="JetSetMaxDatabaseSize"){
            const auto& session=bridge.session(args(0));
            bridge.attached_document(session,d(1)).maximum_pages=d(2);
            return done(0);
        }
        if(name.starts_with("JetAttachDatabase")){
            auto& session=bridge.session(args(0));const bool extended=name.starts_with("JetAttachDatabase2");const auto flags=d(extended?3U:2U);require(!(flags&~1U),-900);
            auto value=path(1);const auto key=ese_api::folded(value);
            for(const auto& [id,doc]:bridge.documents){(void)id;if(doc.instance==session.instance && doc.key==key)return done(1007);}
            for(const auto& [id,op]:bridge.operations){(void)id;require(op.instance!=session.instance || op.key!=key,-1202);}
            EsentState::Operation op;op.instance=session.instance;op.session=args(0);op.path=std::move(value);op.key=key;op.flags=flags;op.maximum_pages=extended?d(2):0;op.saved_error=saved;
            const auto token=bridge.next_operation++;bridge.operations.emplace(token,std::move(op));session.busy=token;return resume_esent(state,memory,token,0);
        }
        if(name.starts_with("JetDetachDatabase")){
            const auto instance=bridge.session(args(0)).instance;if(name.starts_with("JetDetachDatabase2"))require(d(2)==0,-900);
            const auto key=args(1)?ese_api::folded(path(1)):std::u16string{};std::vector<std::uint32_t> selected;
            for(const auto& [id,doc]:bridge.documents)if(doc.instance==instance && (key.empty() || doc.key==key))selected.push_back(id);
            require(key.empty() || !selected.empty(),-1203);
            for(const auto id:selected)for(const auto& [sid,s]:bridge.sessions){(void)sid;require(!s.databases.contains(id),-1202);}
            for(const auto id:selected){auto& doc=bridge.documents.at(id);if(doc.file)close_transfer_handle(memory,doc.file);bridge.documents.erase(id);}return done(0);
        }
        if(name.starts_with("JetOpenDatabase")){
            auto& session=bridge.session(args(0));ese_api::writable(memory,args(3),4);require(!args(2));const auto flags=d(4);require(!(flags&~3U),-900);const auto key=ese_api::folded(path(1));
            auto found=std::find_if(bridge.documents.begin(),bridge.documents.end(),[&](const auto& entry){return entry.second.instance==session.instance && entry.second.key==key;});require(found!=bridge.documents.end(),-1203);
            const auto id=found->first;const auto& doc=found->second;
            require(!bridge.instance(session.instance).parameters.at(102).number || session.databases.empty() || session.databases.contains(id),-1916);
            for(const auto& [sid,s]:bridge.sessions){if(sid==args(0))continue;const auto other=s.databases.find(id);if(other!=s.databases.end()){require(!(other->second.flags&2),-1207);require(!(flags&2),-1202);}}
            auto& open=session.databases[id];require(open.references<UINT32_MAX,-1011);++open.references;open.flags|=flags|(doc.flags&1);memory.store(GuestAddress{args(3)},32,id);return done((doc.flags&1) && !(flags&1)?1813:0);
        }
        if(name=="JetCloseDatabase"){
            require(d(2)==0,-900);(void)bridge.document(args(0),d(1));auto& session=bridge.session(args(0));auto& open=session.databases.at(d(1));
            open.flags&=~2U;
            if(--open.references==0){session.databases.erase(d(1));std::erase_if(bridge.cursors,[&](const auto& entry){return entry.second.session==args(0) && entry.second.database==d(1);});}return done(0);
        }
        return invoke_esent_cursor(state,memory,service);
    }catch(const ese_api::Error& error){return done(error.code);}catch(const esent::Error& error){return done(ese_api::format_error(error));}
    catch(const MemoryFault&){return done(-1003);}catch(const std::bad_alloc&){return done(-1011);}catch(const std::invalid_argument&){return done(-1003);}
}
}
