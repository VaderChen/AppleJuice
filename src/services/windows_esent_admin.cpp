#include "windows_esent_data.hpp"
#include "windows_esent_instance_info.hpp"
#include "x64arm/windows_paths.hpp"

// 不需呼叫客體的實例管理：多實例模式、停止服務、外部備份串流、作業系統快照（凍結以外）、記錄簽章與線上重組。
// 沒有交易記錄檔：記錄檔清單為空，增量備份無法進行；資料庫串流內容是開啟檔案時已提交內容的整份映像。
namespace x64arm {
namespace {
namespace es=esent::store;
using ese_api::require;
using Phase=EsentState::SnapshotPhase;
}

std::optional<std::uint32_t> WindowsServices::invoke_esent_admin(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall args(state,memory,service);const auto name=service.symbol;const bool wide=name.ends_with('W');const auto saved=last_error_;
    const std::uint8_t bits=x86_?32:64;const std::uint64_t nil=x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX;
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(args(i));};
    const auto done=[&](std::int32_t result){last_error_=saved;args.return_to(state,static_cast<std::uint32_t>(result));return std::optional<std::uint32_t>{};};
    const bool instance_api=name.find("Instance")!=std::string_view::npos;   // *Instance 變體的第一個引數是實例
    const unsigned shift=instance_api?1U:0U;
    try{
        // JetEnableMultiInstance(psetsysparam, csetsysparam, pcsetsucceed)：參數經 JetSetSystemParameter 套用於全域預設值；
        // 依序套用，第一個失敗即停止（錯誤寫入該項），已套用者保留，模式不變。
        if(name.starts_with("JetEnableMultiInstance")){
            const auto array=args(0),succeeded=args(2);const auto count=d(1);
            {auto& b=esent_bridge();require(!b.legacy_instance,-1080);require(!b.multi_instance && b.instances.empty(),-1082);}   // 單一實例模式／參數已設定
            const unsigned size=x86_?16U:32U,lparam=x86_?4U:8U,text=x86_?8U:16U,error=x86_?12U:24U;
            require(count<=1024 && (!count || array));if(count)ese_api::writable(memory,array,static_cast<std::size_t>(size)*count);if(succeeded)ese_api::writable(memory,succeeded,4);
            struct Entry {std::uint64_t id{},value{},text{};};std::vector<Entry> entries;
            for(std::uint32_t i=0;i<count;++i){const auto at=array+std::uint64_t{i}*size;entries.push_back({memory.load(GuestAddress{at},32),memory.load(GuestAddress{at+lparam},bits),memory.load(GuestAddress{at+text},bits)});}
            esent_bridge().multi_instance=true;
            std::uint32_t applied=0;std::int32_t result=0;
            for(std::uint32_t i=0;i<count;++i){
                const auto r=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(nested_service(state,memory,"esent.dll",wide?"JetSetSystemParameterW":"JetSetSystemParameterA",
                    {0,0,entries[i].id,entries[i].value,entries[i].text})));
                memory.store(GuestAddress{array+std::uint64_t{i}*size+error},32,static_cast<std::uint32_t>(r));
                if(r<0){result=r;break;}++applied;
            }
            if(result<0)esent_bridge().multi_instance=false;
            if(succeeded)memory.store(GuestAddress{succeeded},32,applied);
            return done(result);
        }
        auto& bridge=esent_bridge();
        if(name=="JetStopService" || name=="JetStopServiceInstance"){
            // 之後大多數 API 回傳 JET_errClientRequestToStopJetService；終止、回復、關閉與結束工作階段仍可呼叫。
            const bool legacy=name=="JetStopService";std::uint64_t id=legacy?0:args(0);
            if(legacy){require(!bridge.multi_instance,-1081);id=bridge.legacy_instance;}else if(!id || id==nil){require(!bridge.multi_instance,-1003);id=bridge.legacy_instance;}
            const auto it=bridge.instances.find(id);require(it!=bridge.instances.end() && it->second.initialized,-1003);
            it->second.stopping=true;return done(0);
        }
        if(name=="JetComputeStats"){
            // 統計資料（記錄與索引項目數）一律即時計算，這裡只核對游標。
            auto& c=bridge.cursor(args(0),args(1));(void)ese_api::table_of(bridge,c);return done(0);
        }
        if(name=="JetGetInstanceMiscInfo"){
            // JetGetInstanceMiscInfo(instance, pvResult, cbMax, InfoLevel)：JET_InstanceMiscInfoLogSignature＝JET_SIGNATURE（28 位元組）
            auto& inst=ese_api::running_instance(bridge,args(0),false,nil);require(d(3)==0,-1003);
            require(args(1)!=0);require(d(2)>=28,-1038);ese_api::writable(memory,args(1),28);memory.fill(GuestAddress{args(1)},0,28);
            memory.write(GuestAddress{args(1)},inst.signature);return done(0);
        }
        // ===== 外部備份 =====
        if(name.starts_with("JetBeginExternalBackup")){
            std::uint64_t resolved{};auto& inst=ese_api::running_instance(bridge,args(0),!instance_api,nil,&resolved);const auto grbit=d(shift);
            require(!(grbit&~1U),-900);                          // JET_bitBackupAtomic 已停用、JET_bitBackupSnapshot 保留
            require(!inst.backup,-505);                          // JET_errBackupInProgress
            require(!(grbit&1U),-526);                           // 沒有交易記錄檔：增量備份無法進行（JET_errInvalidBackup）
            require(!bridge.snapshot || bridge.snapshot->phase!=Phase::Frozen || !bridge.snapshot->instances.contains(resolved),-2403);
            inst.backup.emplace();return done(0);
        }
        if(name.starts_with("JetEndExternalBackup")){
            std::uint64_t id{};
            if(!instance_api){require(!bridge.multi_instance,-1081);id=bridge.legacy_instance;}else{id=args(0);if(!id || id==nil){require(!bridge.multi_instance,-1003);id=bridge.legacy_instance;}}
            const auto it=bridge.instances.find(id);require(it!=bridge.instances.end(),-1003);require(it->second.initialized,-1029);
            if(name=="JetEndExternalBackupInstance2"){const auto grbit=d(1);require(!(grbit&~0x103U) && (grbit&3U)!=3U,-900);}   // Normal／Abort／TruncateDone
            require(it->second.backup.has_value(),-520);
            const bool aborted=it->second.backup->aborted;it->second.backup.reset();
            return done(aborted?-801:0);
        }
        if(name.starts_with("JetGetAttachInfo")){
            std::uint64_t id{};auto& inst=ese_api::running_instance(bridge,args(0),!instance_api,nil,&id);auto& backup=ese_api::active_backup(inst);
            require(!backup.logs_listed,-521);                   // JET_errInvalidBackupSequence
            std::vector<std::u16string> paths;for(const auto doc:ese_api::backup_documents(bridge,id))paths.push_back(bridge.documents.at(doc).path);
            ese_api::multi_string(memory,paths,wide,args(shift),d(shift+1),args(shift+2));return done(0);
        }
        if(name.starts_with("JetOpenFile")){
            // JetOpenFile(Instance)(…, szFileName, phfFile, pulFileSizeLow, pulFileSizeHigh)：同一時間只能開啟一個檔案。
            std::uint64_t id{};auto& inst=ese_api::running_instance(bridge,args(0),!instance_api,nil,&id);auto& backup=ese_api::active_backup(inst);
            auto file_name=ese_api::input(memory,args(shift),wide);require(!file_name.empty());
            for(unsigned i=1;i<=3;++i)ese_api::writable(memory,args(shift+i),i==1?bits/8U:4U);
            require(!backup.file,-1011);require(!backup.logs_listed,-521);
            const auto key=ese_api::folded(full_windows_environment_path(std::move(file_name),runtime_.current_directory,runtime_.environment));
            std::optional<std::uint32_t> found;for(const auto doc:ese_api::backup_documents(bridge,id))if(bridge.documents.at(doc).key==key)found=doc;
            require(found.has_value(),-569);                     // JET_errMissingFileToBackup
            const auto& doc=bridge.documents.at(*found);
            auto bytes=es::serialize(doc.store,ese_api::serialize_options(doc.requested_pages),ese_api::sort_key());
            backup.file=bridge.handle();backup.database=*found;backup.page_size=doc.store.page_size;backup.offset=0;backup.read=false;
            memory.store(GuestAddress{args(shift+1)},bits,backup.file);memory.store(GuestAddress{args(shift+2)},32,bytes.size()&0xFFFFFFFFULL);
            memory.store(GuestAddress{args(shift+3)},32,static_cast<std::uint64_t>(bytes.size())>>32);
            backup.bytes=std::move(bytes);return done(0);
        }
        if(name.starts_with("JetReadFile")){
            // JetReadFile(Instance)(…, hfFile, pv, cb, pcb)：cb 為頁大小的倍數，第一次至少三頁；讀完後再讀回傳 0 位元組。
            auto& inst=ese_api::running_instance(bridge,args(0),!instance_api,nil);auto& backup=ese_api::active_backup(inst);
            require(backup.file && args(shift)==backup.file);const auto capacity=d(shift+2);
            require(capacity && capacity%backup.page_size==0);require(backup.read || capacity>=3*backup.page_size);
            const auto n=std::min<std::size_t>(capacity,backup.bytes.size()-backup.offset);
            if(n){ese_api::writable(memory,args(shift+1),n);memory.write(GuestAddress{args(shift+1)},std::span(backup.bytes).subspan(backup.offset,n));}
            if(args(shift+3)){ese_api::writable(memory,args(shift+3),4);memory.store(GuestAddress{args(shift+3)},32,n);}
            backup.offset+=n;backup.read=true;return done(0);
        }
        if(name.starts_with("JetCloseFile")){
            auto& inst=ese_api::running_instance(bridge,args(0),!instance_api,nil);require(inst.backup.has_value(),-520);
            require(inst.backup->file && args(shift)==inst.backup->file);
            inst.backup->file=0;inst.backup->bytes.clear();inst.backup->offset=0;return done(0);
        }
        if(name.starts_with("JetGetLogInfo") || name.starts_with("JetGetTruncateLogInfo") || name.starts_with("JetTruncateLog")){
            // 沒有交易記錄檔：清單為空。之後只能再開啟記錄檔（資料庫檔案不再可串流）。
            auto& inst=ese_api::running_instance(bridge,args(0),!instance_api,nil);auto& backup=ese_api::active_backup(inst);
            require(!backup.file,-521);
            if(name.starts_with("JetTruncateLog")){backup.logs_listed=true;return done(0);}
            const bool second=name.starts_with("JetGetLogInfoInstance2");
            if(second && args(4)){
                // JET_LOGINFO_A／W：cbSize、ulGenLow、ulGenHigh、szBaseName[4]
                const unsigned size=wide?20U:16U;memory.check(GuestAddress{args(4)},size,Access::Read);require(memory.load(GuestAddress{args(4)},32)==size);
                ese_api::writable(memory,args(4),size);memory.fill(GuestAddress{args(4)+4},0,size-4);
                const auto base=inst.parameters.at(3).text.substr(0,3);
                for(std::size_t i=0;i<base.size();++i)memory.store(GuestAddress{args(4)+12+(wide?2*i:i)},wide?16:8,wide?base[i]:static_cast<char16_t>(base[i]<0x80?base[i]:u'?'));
            }
            ese_api::multi_string(memory,{},wide,args(shift),d(shift+1),args(shift+2));backup.logs_listed=true;return done(0);
        }
        // ===== 作業系統快照 =====
        if(name.starts_with("JetOSSnapshot")){
            const auto snapshot_ok=[&](std::uint64_t id)->EsentState::Snapshot&{require(bridge.snapshot.has_value() && bridge.snapshot->id==id,-2404);return *bridge.snapshot;};
            if(name=="JetOSSnapshotPrepare"){
                // JET_bitIncrementalSnapshot 1、JET_bitCopySnapshot 2、JET_bitContinueAfterThaw 4、JET_bitExplicitPrepare 8
                require(args(0)!=0);ese_api::writable(memory,args(0),bits/8);require(!(d(1)&~0xFU));require(!bridge.snapshot,-2401);
                EsentState::Snapshot snap;snap.id=bridge.handle();snap.flags=d(1);bridge.snapshot=std::move(snap);
                memory.store(GuestAddress{args(0)},bits,bridge.snapshot->id);return done(0);
            }
            if(name=="JetOSSnapshotPrepareInstance"){
                require(d(2)==0);auto& snap=snapshot_ok(args(0));require(snap.phase==Phase::Prepared && !snap.failed,-2401);
                std::uint64_t id{};(void)ese_api::running_instance(bridge,args(1),false,nil,&id);snap.prepared.insert(id);return done(0);
            }
            if(name.starts_with("JetOSSnapshotGetFreezeInfo")){
                require(d(3)==0);require(args(1) && args(2));ese_api::writable(memory,args(1),4);ese_api::writable(memory,args(2),bits/8);
                require(bridge.snapshot.has_value(),-2401);auto& snap=snapshot_ok(args(0));
                std::set<std::uint64_t> members=snap.instances;
                if(snap.phase==Phase::Prepared){members=snap.prepared;if(members.empty() && !(snap.flags&8U))for(const auto& [id,inst]:bridge.instances)if(inst.initialized)members.insert(id);}
                ese_api::InstanceInfoImage image(bridge,wide,bits/8,&members);
                const auto buffer=allocate_heap(memory,std::max<std::size_t>(image.size(),1));require(buffer!=0,-1011);
                try{image.write(memory,buffer);bridge.info_buffers.insert(buffer);}catch(...){(void)free_heap(memory,buffer,state);throw;}
                memory.store(GuestAddress{args(1)},32,image.count());memory.store(GuestAddress{args(2)},bits,buffer);return done(0);
            }
            if(name=="JetOSSnapshotThaw"){require(d(1)==0);return done(ese_api::snapshot_thaw(bridge,args(0)));}   // 有延後的寫回時由寫回協程處理
            if(name=="JetOSSnapshotTruncateLog" || name=="JetOSSnapshotTruncateLogInstance"){
                const bool per_instance=name.ends_with("Instance");const auto grbit=d(per_instance?2:1);require(!(grbit&~1U),-900);   // JET_bitAllDatabasesSnapshot
                auto& snap=snapshot_ok(args(0));require(snap.phase==Phase::Thawed && !(snap.flags&2U),-2401);   // 只在 ContinueAfterThaw 解凍後；複製快照不截斷
                if(per_instance){std::uint64_t id{};(void)ese_api::running_instance(bridge,args(1),false,nil,&id);require(snap.instances.contains(id));}
                return done(0);   // 沒有交易記錄檔可截斷
            }
            if(name=="JetOSSnapshotEnd"){
                require(!(d(1)&~1U),-900);auto& snap=snapshot_ok(args(0));require(snap.phase==Phase::Thawed,-2401);   // JET_bitAbortSnapshot
                bridge.snapshot.reset();return done(0);
            }
            if(name=="JetOSSnapshotAbort"){require(d(1)==0);ese_api::snapshot_abort(bridge,args(0));return done(0);}
            return done(-1003);
        }
        // ===== 線上重組 =====
        if(name.starts_with("JetDefragment")){
            // JetDefragment(2)(sesid, dbid, szTableName, pcPasses, pcSeconds[, callback], grbit)：寫回一律產生緊密的檔案，
            // 重組工作在啟動時即完成（之後停止回報 JET_wrnDefragNotRunning）；回呼在協程入口呼叫。
            const bool v2=name.starts_with("JetDefragment2");
            return done(ese_api::defragment(bridge,memory,args(0),d(1),ese_api::input(memory,args(2),wide),args(3),args(4),d(v2?6:5)));
        }
        return done(-1003);
    }catch(const ese_api::Error& error){return done(error.code);}
    catch(const esent::Error& error){return done(ese_api::format_error(error));}
    catch(const MemoryFault&){return done(-1003);}
    catch(const std::bad_alloc&){return done(-1011);}
    catch(const std::invalid_argument&){return done(-1003);}
}
}
