#include "x64arm/windows_services.hpp"
#include "crt_lowio_exports.hpp"
#include <algorithm>

namespace x64arm {
void WindowsServices::initialize_crt_lowio(GuestMemory& memory){
    const auto format=crt_lowio::layout(x86_);const auto width=static_cast<std::uint8_t>(format.pointer*8);
    runtime_.lowio_table=runtime_allocate(memory,{},crt_lowio::block_count*format.pointer,format.pointer);
    runtime_.versioned_lowio_table=runtime_allocate(memory,{},crt_lowio::block_count*format.pointer,format.pointer);
    runtime_.bad_ioinfo=runtime_allocate(memory,{},crt_lowio_exports::record_size(120,x86_),format.pointer);
    memory.store(GuestAddress{runtime_.bad_ioinfo},width,UINT64_MAX);
    memory.store(GuestAddress{runtime_.bad_ioinfo+format.flags},8,crt_lowio::text);
    for(unsigned fd=0;fd<3;++fd)if(auto* file=crt_file(runtime_base_.value+0x800+fd*128))publish_crt_lowio(memory,*file);
}
void WindowsServices::refresh_crt_lowio(GuestMemory& memory){
    if(!runtime_.lowio_table)return;
    for(unsigned fd=0;fd<3;++fd)if(auto* file=crt_file(crt_descriptor_stream(fd))){
        if(import_crt_lowio(memory,*file))publish_crt_lowio(memory,*file);
    }
    runtime_.lowio_standard_dirty=false;
}
void WindowsServices::import_crt_startup(GuestState& state,GuestMemory& memory){
    const auto decoded=crt_lowio::inherited_descriptors(runtime_.startup_reserved2,runtime_.startup_reserved2_pointer_bytes);
    const auto install=[&](const crt_lowio::InheritedDescriptor& entry){
        if(x86_ && entry.handle>UINT32_MAX)return false;
        CrtFile file;file.text=(entry.flags&crt_lowio::text)!=0;file.append=(entry.flags&crt_lowio::append)!=0;file.lowio_eof=(entry.flags&crt_lowio::eof)!=0;
        if(entry.handle>=0x100 && entry.handle<=0x102 && standard_open_[entry.handle-0x100]){
            file.standard_handle=entry.handle;file.readable=entry.handle==0x100;file.writable=entry.handle!=0x100;
        }else if(const auto known=files_.find(entry.handle);known!=files_.end()){
            const auto& value=known->second;file.native=value.native;file.metadata=value.metadata;file.key=value.key;file.os_handle=entry.handle;file.sharing=value.sharing;
            if(value.bytes)file.bytes=*value.bytes;file.readable=(value.access&(0x80000000U|1U))!=0;file.writable=(value.access&(0x40000000U|2U|4U))!=0;
        }else return false; // HANDLE 未實際繼承，不建立有效 fd 或回傳假成功。
        const auto installed=crt_install_file(state,memory,std::move(file),entry.descriptor);
        if(!installed)throw HostCallFault("無法安裝繼承的 CRT 描述元");
        auto& stored=runtime_.streams.at(installed);
        if(entry.descriptor<3)runtime_.descriptor_modes[entry.descriptor]=stored.text?0x4000U:0x8000U;
        stored.lowio_read_flags=static_cast<std::uint8_t>(entry.flags&crt_lowio::read_newline);
        publish_crt_lowio(memory,stored);
        return true;
    };
    std::array<bool,3> inherited{};
    if(decoded)for(const auto& entry:*decoded)if(install(entry) && entry.descriptor<3)inherited[entry.descriptor]=true;
    // CRT 先採用 RuntimeData；其餘標準 fd 與實際 ProcessParameters 的標準 handle 一致。
    for(unsigned fd=0;fd<3;++fd){
        if(inherited[fd])continue;
        const auto handle=runtime_.standard_handles[fd];
        if(handle==0x100U+fd && standard_open_[fd])continue;
        if(!install({fd,handle,crt_lowio::text})){
            standard_open_[fd]=false;close_crt_lowio(memory,fd);
        }
    }
}
std::uint64_t WindowsServices::crt_lowio_record(GuestMemory& memory,std::uint32_t descriptor,bool create){
    if(descriptor>=crt_lowio::descriptor_limit || !runtime_.lowio_table)return 0;
    const auto format=crt_lowio::layout(x86_);const auto width=static_cast<std::uint8_t>(format.pointer*8);
    const auto block=descriptor/crt_lowio::records_per_block;auto& address=runtime_.lowio_blocks.at(block);
    if(!address && create){
        const unsigned modern_stride=crt_lowio_exports::record_size(80,x86_);
        std::array<std::uint64_t,2> bases{};
        try{
            for(unsigned bank=0;bank<bases.size();++bank){
                const unsigned stride=bank?modern_stride:format.stride;
                const auto bytes=stride*crt_lowio::records_per_block;
                bases[bank]=allocate_heap(memory,bytes);
                if(!bases[bank])throw std::bad_alloc{};
                memory.write(GuestAddress{bases[bank]},std::vector<std::uint8_t>(bytes));
                for(unsigned i=0;i<crt_lowio::records_per_block;++i){
                    const auto record=bases[bank]+i*stride,critical=record+format.critical;
                    memory.store(GuestAddress{record},width,UINT64_MAX);
                    if(!bank){
                        for(unsigned j=0;j<3;++j)memory.store(GuestAddress{record+format.lookahead+j},8,10);
                        memory.store(GuestAddress{record+format.extended},32,crt_lowio::critical_initialized);
                        memory.store(GuestAddress{critical},width,UINT64_MAX);
                        memory.store(GuestAddress{critical+format.pointer},32,UINT32_MAX);
                        CriticalSection section;section.guest=guest_critical_enabled();
                        runtime_.critical_sections.emplace(critical,section);
                    }
                }
            }
            std::vector<std::pair<GuestAddress,std::uint64_t>> slots;
            const auto append=[&](std::uint64_t table,unsigned bank){
                const GuestAddress slot{table+block*format.pointer};
                memory.check(slot,format.pointer,Access::Write);
                slots.emplace_back(slot,bases[bank]);
            };
            append(runtime_.lowio_table,0);append(runtime_.versioned_lowio_table,1);
            for(const auto& owner:crt_locale_exports::providers){
                if(crt_lowio_exports::exports(owner.module,x86_).empty())continue;
                const auto loaded=runtime_.modules.find(std::string(owner.module));
                if(loaded==runtime_.modules.end() || !runtime_.builtin_images.contains(loaded->second))continue;
                append(builtin_constant_address(owner.module,crt_lowio_exports::table.name).value,owner.version>=80);
            }
            for(const auto& [slot,value]:slots)memory.store(slot,width,value);
            address=bases[0];runtime_.versioned_lowio_blocks[block]=bases[1];
        }catch(...){
            for(unsigned bank=0;bank<bases.size();++bank)if(bases[bank]){
                const auto stride=bank?modern_stride:format.stride;
                for(unsigned i=0;i<crt_lowio::records_per_block;++i)
                    runtime_.critical_sections.erase(bases[bank]+i*stride+format.critical);
                GuestState release;(void)free_heap(memory,bases[bank],release);
            }
            throw;
        }
    }
    return address?address+(descriptor%crt_lowio::records_per_block)*format.stride:0;
}
std::uint64_t WindowsServices::crt_lowio_handle(const CrtFile& file)const{
    return file.lowio_handle_override?file.lowio_handle:file.standard_handle?file.standard_handle:file.os_handle;
}
void WindowsServices::publish_crt_lowio(GuestMemory& memory,CrtFile& file){
    if(!runtime_.lowio_table)return;const auto record=crt_lowio_record(memory,file.descriptor,true);if(!record)return;
    const auto format=crt_lowio::layout(x86_);const auto handle=crt_lowio_handle(file);std::uint8_t kind=0;
    if(handle>=0x100 && handle<=0x102){const auto type=standard_file_type(static_cast<unsigned>(handle-0x100));kind=static_cast<std::uint8_t>(type==2?crt_lowio::tty:type==3?crt_lowio::pipe:0);}
    else if(const auto native=files_.find(handle);native!=files_.end())kind=static_cast<std::uint8_t>(native->second.pipe?crt_lowio::pipe:(native->second.serial || native->second.hid)?crt_lowio::tty:0);
    const auto flags=static_cast<std::uint8_t>(crt_lowio::opened|kind|(file.lowio_eof?crt_lowio::eof:0)|(file.text?crt_lowio::text:0)|(file.append?crt_lowio::append:0)|(file.noinherit?crt_lowio::noinherit:0)|file.lowio_read_flags);
    memory.store(GuestAddress{record},static_cast<std::uint8_t>(format.pointer*8),handle);
    memory.store(GuestAddress{record+format.flags},8,flags);
    memory.store(GuestAddress{record+format.extended},32,file.lowio_extended);
    for(unsigned i=0;i<3;++i)memory.store(GuestAddress{record+format.lookahead+i},8,file.lowio_lookahead[i]);
    const auto modern=crt_lowio_exports::versioned_record(runtime_.versioned_lowio_blocks,file.descriptor,x86_);
    const auto extra=crt_lowio_exports::extended_layout(x86_);
    if(!file.lowio_published){memory.store(GuestAddress{modern+extra.dbcs},8,0);memory.store(GuestAddress{modern+extra.dbcs_used},32,0);}
    const auto lock=modern+format.critical;
    if(!runtime_.critical_sections.contains(lock)){
        CriticalSection section;section.guest=guest_critical_enabled();
        runtime_.critical_sections.emplace(lock,section);
        memory.store(GuestAddress{lock},static_cast<std::uint8_t>(format.pointer*8),UINT64_MAX);
        memory.store(GuestAddress{lock+format.pointer},32,UINT32_MAX);
        memory.store(GuestAddress{modern+format.extended},32,1);
    }
    memory.store(GuestAddress{modern},static_cast<std::uint8_t>(format.pointer*8),handle);
    memory.store(GuestAddress{modern+format.flags},8,flags);
    file.lowio_published_mode=crt_lowio_exports::encode_mode(file.lowio_extended);
    memory.store(GuestAddress{modern+extra.mode},8,file.lowio_published_mode);
    file.lowio_published_lookahead=file.lowio_lookahead;
    for(unsigned i=0;i<3;++i)memory.store(GuestAddress{modern+extra.lookahead(i,x86_)},8,file.lowio_lookahead[i]);
    memory.store(GuestAddress{modern+extra.read_start},64,file.lowio_read_start);
    memory.store(GuestAddress{modern+extra.translated},32,file.lowio_utf8_translated);
    file.lowio_handle=handle;file.lowio_flags=flags;file.lowio_published=true;
}
void WindowsServices::close_crt_lowio(GuestMemory& memory,std::uint32_t descriptor){
    const auto record=crt_lowio_record(memory,descriptor,false);if(!record)return;const auto format=crt_lowio::layout(x86_);
    memory.store(GuestAddress{record},static_cast<std::uint8_t>(format.pointer*8),UINT64_MAX);
    memory.store(GuestAddress{record+format.flags},8,0);
    for(unsigned i=0;i<3;++i)memory.store(GuestAddress{record+format.lookahead+i},8,10);
    memory.store(GuestAddress{record+format.extended},32,crt_lowio::critical_initialized);
    // VC8 之後關檔仍保留編碼和已初始化的鎖，重用相同 fd 時才發布新模式。
    const auto modern=crt_lowio_exports::versioned_record(runtime_.versioned_lowio_blocks,descriptor,x86_);
    memory.store(GuestAddress{modern},static_cast<std::uint8_t>(format.pointer*8),UINT64_MAX);
    memory.store(GuestAddress{modern+format.flags},8,0);
}
bool WindowsServices::import_crt_lowio(GuestMemory& memory,CrtFile& file){
    if(!file.lowio_published)return true;const auto record=crt_lowio_record(memory,file.descriptor,false);if(!record)return true;
    const auto format=crt_lowio::layout(x86_);
    const auto modern=crt_lowio_exports::versioned_record(runtime_.versioned_lowio_blocks,file.descriptor,x86_);
    const auto extra=crt_lowio_exports::extended_layout(x86_);
    // 客體可直接寫任一 ABI 的資料。以最後發布值判斷哪一份發生改動，並在下一次讀取前同步兩份。
    const auto merge=[&](unsigned offset,unsigned modern_offset,std::uint8_t bits,std::uint64_t published){
        const GuestAddress old_cell{record+offset},new_cell{modern+modern_offset};
        const auto old_value=memory.load(old_cell,bits),new_value=memory.load(new_cell,bits);
        if(old_value==new_value)return old_value;
        if(new_value==published){memory.store(new_cell,bits,old_value);return old_value;}
        memory.store(old_cell,bits,new_value);return new_value;
    };
    const auto flags=static_cast<std::uint8_t>(merge(format.flags,format.flags,8,file.lowio_flags));
    if(!(flags&crt_lowio::opened)){file.lowio_flags=flags;memory.store(GuestAddress{runtime_.errno_cell},32,9);return false;}
    auto extended=static_cast<std::uint32_t>(memory.load(GuestAddress{record+format.extended},32));
    const auto new_mode=static_cast<std::uint8_t>(memory.load(GuestAddress{modern+extra.mode},8));
    if(new_mode!=file.lowio_published_mode){
        extended=crt_lowio_exports::decode_mode(new_mode,extended);
        memory.store(GuestAddress{record+format.extended},32,extended);
    }else if(new_mode!=crt_lowio_exports::encode_mode(extended)){
        memory.store(GuestAddress{modern+extra.mode},8,crt_lowio_exports::encode_mode(extended));
    }
    file.lowio_published_mode=crt_lowio_exports::encode_mode(extended);
    if(crt_lowio::text_mode(extended)!=crt_lowio::text_mode(file.lowio_extended)){file.lowio_low_surrogate.reset();file.lowio_multibyte_size=0;}
    file.lowio_extended=extended;
    for(unsigned i=0;i<3;++i)file.lowio_lookahead[i]=static_cast<std::uint8_t>(
        merge(format.lookahead+i,extra.lookahead(i,x86_),8,file.lowio_published_lookahead[i]));
    file.lowio_published_lookahead=file.lowio_lookahead;
    if(flags!=file.lowio_flags){file.text=(flags&crt_lowio::text)!=0;file.append=(flags&crt_lowio::append)!=0;file.lowio_eof=(flags&crt_lowio::eof)!=0;file.noinherit=(flags&crt_lowio::noinherit)!=0;file.lowio_read_flags=static_cast<std::uint8_t>(flags&crt_lowio::read_newline);
        file.lowio_flags=flags;}
    if(file.descriptor<3)runtime_.descriptor_modes[file.descriptor]=crt_lowio::mode_value(file.text,crt_lowio::text_mode(extended));
    const auto handle=merge(0,0,static_cast<std::uint8_t>(format.pointer*8),file.lowio_handle);
    if(handle!=file.lowio_handle){
        file.lowio_handle_override=true;file.lowio_handle=handle;file.standard_handle=0;file.os_handle=handle;
        file.native.reset();file.bytes.clear();file.buffer.used=file.buffer.cursor=0;
        file.lowio_low_surrogate.reset();file.lowio_needed_input=0;
        if(handle>=0x100 && handle<=0x102){file.standard_handle=handle;file.os_handle=0;file.readable=handle==0x100;file.writable=handle!=0x100;}
        else if(const auto target=files_.find(handle);target!=files_.end()){
            const auto& value=target->second;file.native=value.native;file.metadata=value.metadata;file.key=value.key;
            if(value.bytes)file.bytes=*value.bytes;file.readable=(value.access&(0x80000000U|1U))!=0;file.writable=(value.access&(0x40000000U|2U|4U))!=0;
        }
    }
    return true;
}
WindowsServices::CrtIoScope::CrtIoScope(WindowsServices& host,GuestState& state,GuestMemory& guest,std::span<const CrtIoLock> locks)
    :services(host),memory(guest),owner(host.threads_.current),operation(host.begin_crt_io_locks(state,guest,locks)){}
WindowsServices::CrtIoScope::CrtIoScope(WindowsServices& host,GuestState& state,GuestMemory& guest,std::uint64_t stream)
    :CrtIoScope(host,state,guest,stream,false){}
WindowsServices::CrtIoScope::CrtIoScope(WindowsServices& host,GuestState& state,GuestMemory& guest,std::uint64_t stream,bool console)
    :services(host),memory(guest),owner(host.threads_.current){
    std::array<CrtIoLock,3> locks{};std::size_t count=0;
    // _CONIO_LOCK 是 CRT 編號鎖 3，與公開 _lock／_unlock 共用。
    if(console)locks[count++]={(UINT64_C(1)<<63)|3U,false};
    else if(auto* file=host.crt_file(stream)){
        locks[count++]={file->stream_address,false};
        if(const auto row=host.crt_lowio_record(guest,file->descriptor,false))locks[count++]={row+crt_lowio::layout(host.x86_).critical,true};
        if(const auto row=crt_lowio_exports::versioned_record(host.runtime_.versioned_lowio_blocks,file->descriptor,host.x86_))
            locks[count++]={row+crt_lowio::layout(host.x86_).critical,true};
    }
    operation=host.begin_crt_io_locks(state,guest,std::span(locks).first(count));
}
WindowsServices::CrtIoScope::~CrtIoScope(){if(operation)services.retire_crt_io_lock_scope(memory,owner,*operation);}
std::optional<std::uint64_t> WindowsServices::begin_crt_io_locks(GuestState& state,GuestMemory& memory,std::span<const CrtIoLock> requested){
    const auto owner=threads_.current;
    auto found=runtime_.crt_io_operations.find(owner);
    CrtIoOperation* operation=nullptr;
    if(found!=runtime_.crt_io_operations.end())for(auto& candidate:found->second)if(candidate.id && candidate.call==state.rip.value && candidate.stack==state.reg(Gpr::Rsp)){operation=&candidate;break;}
    if(requested.empty())return operation?operation->id:0;
    std::vector<CrtIoLock> pending;pending.reserve(requested.size());
    for(const auto lock:requested){
        if(operation && std::find(operation->locks.begin(),operation->locks.end(),lock)!=operation->locks.end())continue;
        if(std::find(pending.begin(),pending.end(),lock)!=pending.end())continue;
        pending.push_back(lock);
        auto& locks=lock.lowio?runtime_.critical_sections:runtime_.file_locks;
        const auto section=locks.find(lock.key);
        if(section!=locks.end() && (lock.lowio?critical_wait_needed(memory,lock.key,section->second,owner):section->second.owner && section->second.owner!=owner)){
            auto& thread=threads_.items.at(owner);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::CrtLockRetry;thread.wait.handles={lock.key};thread.wait.critical=lock.lowio;schedule(state,memory);return {};
        }
        if(section!=locks.end() && (lock.lowio?critical_recursion(memory,lock.key,section->second):section->second.recursion)==UINT32_MAX)throw HostCallFault("CRT I/O 鎖遞迴過深");
        if(lock.lowio){if(section==locks.end())throw HostCallFault("CRT lowio critical section 未初始化");memory.check(GuestAddress{lock.key},x86_?24U:40U,Access::Write);}
        else locks.try_emplace(lock.key);
    }
    if(pending.empty())return operation->id;
    if(!operation){
        auto& operations=runtime_.crt_io_operations[owner];
        for(auto& candidate:operations)if(!candidate.id){operation=&candidate;break;}
        if(!operation){operations.emplace_back();operation=&operations.back();}
        if(!runtime_.crt_io_next || runtime_.crt_io_next==UINT64_MAX)throw HostCallFault("CRT I/O operation ID 已耗盡");
        operation->id=runtime_.crt_io_next++;operation->call=state.rip.value;operation->stack=state.reg(Gpr::Rsp);
    }
    const auto id=operation->id;
    try{
        operation->locks.reserve(operation->locks.size()+pending.size());
        for(const auto lock:pending){
            auto& section=(lock.lowio?runtime_.critical_sections:runtime_.file_locks).at(lock.key);
            if(lock.lowio){
                // 客體常式可能在預檢後取得鎖；CAS 失敗時保留已取得的部分，從原 CRT 呼叫重試。
                if(!critical_acquire(memory,lock.key,section,owner,true)){
                    auto& thread=threads_.items.at(owner);thread.status=ThreadStatus::Waiting;thread.wait={};
                    thread.wait.kind=ThreadWaitKind::CrtLockRetry;thread.wait.handles={lock.key};thread.wait.critical=true;
                    schedule(state,memory);return {};
                }
            }else {section.owner=owner;++section.recursion;}
            operation->locks.push_back(lock);
        }
    }catch(...){retire_crt_io_lock_scope(memory,owner,id,true);throw;}
    return id;
}
void WindowsServices::retire_crt_io_lock_scope(GuestMemory& memory,std::uint64_t owner,std::uint64_t id,bool force)noexcept{
    if(!id)return;
    if(!force)if(const auto thread=threads_.items.find(owner);thread!=threads_.items.end() && thread->second.status==ThreadStatus::Waiting && (thread->second.wait.kind==ThreadWaitKind::StandardInput || thread->second.wait.kind==ThreadWaitKind::CrtFileRetry || thread->second.wait.kind==ThreadWaitKind::CrtLockRetry))return;
    const auto found=runtime_.crt_io_operations.find(owner);if(found==runtime_.crt_io_operations.end())return;
    for(auto& operation:found->second)if(operation.id==id){
        for(auto at=operation.locks.rbegin();at!=operation.locks.rend();++at){
            auto& locks=at->lowio?runtime_.critical_sections:runtime_.file_locks;const auto section=locks.find(at->key);
            if(section==locks.end())continue;
            auto& value=section->second;
            if(at->lowio)try{
                if(critical_owned_by(memory,at->key,value,owner) && critical_recursion(memory,at->key,value) && critical_release(memory,at->key,value)){
                    resolve_thread_waits(memory,ThreadWakeScope::Critical,at->key);
                    critical_settle_waiters(memory,at->key,value);
                }
            }catch(const MemoryFault&){} // 已解除映射的未定義 guest 用法仍回收 operation。
            else if(value.owner==owner && value.recursion){if(!--value.recursion)value.owner=0;}
        }
        operation.id=operation.call=operation.stack=0;operation.locks.clear();return;
    }
}
void WindowsServices::discard_crt_io_locks(GuestMemory& memory,std::uint64_t owner)noexcept{
    const auto found=runtime_.crt_io_operations.find(owner);if(found==runtime_.crt_io_operations.end())return;
    for(auto& operation:found->second)if(operation.id)retire_crt_io_lock_scope(memory,owner,operation.id,true);
    runtime_.crt_io_operations.erase(found);
}
}
