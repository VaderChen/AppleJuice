#include "sqlite_guest_vfs.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_paths.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <limits>
#include <new>
#include <random>
#include <thread>
#include <vector>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace x64arm::sqlite_guest {
namespace {
thread_local const FileContext* current;
constexpr std::uint64_t pending_byte=0x40000000, reserved_byte=pending_byte+1;
constexpr std::uint64_t shared_first=pending_byte+2, shared_size=510;
constexpr int shm_base=(22+SQLITE_SHM_NLOCK)*4, shm_deadman=shm_base+SQLITE_SHM_NLOCK;
constexpr unsigned generic_read=0x80000000U, generic_write=0x40000000U;

// SQLite 不接收 C++ 例外。記憶體不足及其他失敗從原本的 VFS 呼叫回報。
template<class F> int io(int failure,F&& f) noexcept {
    try{return f();}
    catch(const std::bad_alloc&){return SQLITE_NOMEM;}
    catch(...){return failure;}
}
struct Mapping {void* base{};std::size_t length{},delta{};};
struct File : sqlite3_file {
    ReadOnlyFiles& files;
    std::string path;
    std::shared_ptr<HostFile> handle,shm;
    bool readonly{},no_lock{},shared{},reserved{},pending{},exclusive{},shm_readonly{};
    std::vector<Mapping> pages;
    std::array<unsigned char,SQLITE_SHM_NLOCK> shm_locks{};

    File(ReadOnlyFiles& fs,std::string name,std::shared_ptr<HostFile> file,bool ro,bool unlocked)
        :sqlite3_file{},files(fs),path(std::move(name)),handle(std::move(file)),readonly(ro),no_lock(unlocked){}
    int level() const {
        if(exclusive)return SQLITE_LOCK_EXCLUSIVE;
        if(pending)return SQLITE_LOCK_PENDING;
        if(reserved)return SQLITE_LOCK_RESERVED;
        return shared?SQLITE_LOCK_SHARED:SQLITE_LOCK_NONE;
    }
};
File& file(sqlite3_file* f){return *static_cast<File*>(f);}
int range(HostFile& f,std::uint64_t at,std::uint64_t size,bool exclusive,bool release=false){
    const auto e=f.lock_range(at,size,exclusive,release);
    if(!e)return SQLITE_OK;
    if(!release && (e==33 || e==32))return SQLITE_BUSY;
    return release?SQLITE_IOERR_UNLOCK:SQLITE_IOERR_LOCK;
}
int lock_file(sqlite3_file* p,int target){
    return io(SQLITE_IOERR_LOCK,[&]{
        auto& f=file(p);
        if(f.no_lock || f.level()>=target)return SQLITE_OK;
        auto& h=*f.handle;
        if(target==SQLITE_LOCK_SHARED){
            int rc=range(h,pending_byte,1,false);
            if(rc!=SQLITE_OK)return rc;
            rc=range(h,shared_first,shared_size,false);
            f.shared=rc==SQLITE_OK;
            const int released=range(h,pending_byte,1,false,true);
            return rc!=SQLITE_OK?rc:released;
        }
        if(target==SQLITE_LOCK_RESERVED){
            const int rc=range(h,reserved_byte,1,true);
            f.reserved=rc==SQLITE_OK;
            return rc;
        }
        if(!f.pending){
            const int rc=range(h,pending_byte,1,true);
            if(rc!=SQLITE_OK)return rc;
            f.pending=true;
        }
        if(target==SQLITE_LOCK_PENDING)return SQLITE_OK;
        if(f.shared){
            const int rc=range(h,shared_first,shared_size,false,true);
            if(rc!=SQLITE_OK)return rc;
            f.shared=false;
        }
        const int rc=range(h,shared_first,shared_size,true);
        if(rc==SQLITE_OK)f.exclusive=true;
        else{
            const int restored=range(h,shared_first,shared_size,false);
            f.shared=restored==SQLITE_OK;
            if(restored!=SQLITE_OK)return SQLITE_IOERR_RDLOCK;
        }
        return rc;
    });
}
int unlock_file(sqlite3_file* p,int target){
    return io(SQLITE_IOERR_UNLOCK,[&]{
        auto& f=file(p);
        if(f.no_lock || f.level()<=target)return SQLITE_OK;
        if(target==SQLITE_LOCK_SHARED && !f.shared){
            const int rc=range(*f.handle,shared_first,shared_size,false);
            if(rc!=SQLITE_OK)return rc;
            f.shared=true;
        }
        const auto drop=[&](bool& held,std::uint64_t at,std::uint64_t size,bool exclusive){
            if(!held)return SQLITE_OK;
            const int rc=range(*f.handle,at,size,exclusive,true);
            if(rc==SQLITE_OK)held=false;
            return rc;
        };
        int rc=drop(f.exclusive,shared_first,shared_size,true);
        if(rc==SQLITE_OK)rc=drop(f.reserved,reserved_byte,1,true);
        if(rc==SQLITE_OK)rc=drop(f.pending,pending_byte,1,true);
        if(rc==SQLITE_OK && target==SQLITE_LOCK_NONE)rc=drop(f.shared,shared_first,shared_size,false);
        return rc;
    });
}
int check_reserved(sqlite3_file* p,int* value){
    return io(SQLITE_IOERR_CHECKRESERVEDLOCK,[&]{
        auto& f=file(p);
        *value=f.reserved || f.pending || f.exclusive;
        if(*value || f.no_lock)return SQLITE_OK;
        const int rc=range(*f.handle,reserved_byte,1,false);
        if(rc==SQLITE_BUSY){*value=1;return SQLITE_OK;}
        return rc==SQLITE_OK?range(*f.handle,reserved_byte,1,false,true):rc;
    });
}
int read_file(sqlite3_file* p,void* dst,int count,sqlite3_int64 offset){
    return io(SQLITE_IOERR_READ,[&]{
        if(count<0 || offset<0)return SQLITE_IOERR_READ;
        std::span buffer(static_cast<std::uint8_t*>(dst),static_cast<std::size_t>(count));
        while(!buffer.empty()){
            auto r=file(p).handle->read(buffer,static_cast<std::uint64_t>(offset));
            if(r.error)return SQLITE_IOERR_READ;
            if(!r.bytes){std::ranges::fill(buffer,0);return SQLITE_IOERR_SHORT_READ;}
            buffer=buffer.subspan(static_cast<std::size_t>(r.bytes));
            offset+=static_cast<sqlite3_int64>(r.bytes);
        }
        return SQLITE_OK;
    });
}
int write_file(sqlite3_file* p,const void* src,int count,sqlite3_int64 offset){
    return io(SQLITE_IOERR_WRITE,[&]{
        if(count<0 || offset<0)return SQLITE_IOERR_WRITE;
        auto& f=file(p);
        if(f.readonly)return SQLITE_READONLY;
        std::span buffer(static_cast<const std::uint8_t*>(src),static_cast<std::size_t>(count));
        while(!buffer.empty()){
            auto r=f.handle->write(buffer,static_cast<std::uint64_t>(offset));
            if(r.error==112 || (!r.error && !r.bytes))return SQLITE_FULL;
            if(r.error)return SQLITE_IOERR_WRITE;
            buffer=buffer.subspan(static_cast<std::size_t>(r.bytes));
            offset+=static_cast<sqlite3_int64>(r.bytes);
        }
        return SQLITE_OK;
    });
}
int size_file(sqlite3_file* p,sqlite3_int64* size){
    return io(SQLITE_IOERR_FSTAT,[&]{
        const auto result=file(p).handle->information();
        if(result.error || result.metadata.size>INT64_MAX)return SQLITE_IOERR_FSTAT;
        *size=static_cast<sqlite3_int64>(result.metadata.size);
        return SQLITE_OK;
    });
}
int truncate_file(sqlite3_file* p,sqlite3_int64 size){
    return io(SQLITE_IOERR_TRUNCATE,[&]{
        if(size<0)return SQLITE_IOERR_TRUNCATE;
        return file(p).handle->truncate(static_cast<std::uint64_t>(size))?SQLITE_IOERR_TRUNCATE:SQLITE_OK;
    });
}
int sync_file(sqlite3_file* p,int flags){
    return io(SQLITE_IOERR_FSYNC,[&]{
        const auto& h=*file(p).handle;
#if defined(F_FULLFSYNC)
        if((flags&0xf)==SQLITE_SYNC_FULL && h.local_stream_file() &&
           ::fcntl(h.transfer_descriptor(),F_FULLFSYNC)==0)return SQLITE_OK;
#else
        (void)flags;
#endif
        return h.flush()?SQLITE_IOERR_FSYNC:SQLITE_OK;
    });
}
int random_bytes(sqlite3_vfs*,int n,char* dst){
    if(n<=0)return 0;
    try{
        std::random_device entropy;
        for(int i=0;i<n;){
            const auto value=entropy();
            const int count=std::min(n-i,static_cast<int>(sizeof value));
            std::memcpy(dst+i,&value,static_cast<std::size_t>(count));
            i+=count;
        }
        return n;
    }catch(...){return 0;}
}
std::string guest_path(const char* name){
    if(!current || !name || !*name)throw std::invalid_argument("SQLite 缺少客體路徑");
    auto input=utf8_to_utf16(name);
    const auto dir=!current->data_directory.empty() && windows_dos_path_type(input)==WindowsDosPathType::Relative
                     ?current->data_directory:current->current_directory;
    return utf16_to_utf8(full_windows_dos_path(std::move(input),dir));
}
std::string temp_path(){
    if(!current)throw std::invalid_argument("SQLite 缺少暫存目錄");
    std::array<char,16> random;
    if(random_bytes(nullptr,static_cast<int>(random.size()),random.data())!=static_cast<int>(random.size()))
        throw std::runtime_error("SQLite 無法產生暫存名稱");
    std::u16string leaf=u"etilqs_";
    constexpr char16_t hex[]=u"0123456789abcdef";
    for(char value:random){
        const auto c=static_cast<unsigned char>(value);
        leaf+=hex[c>>4];leaf+=hex[c&15];
    }
    return utf16_to_utf8(full_windows_dos_path(std::move(leaf),current->temporary_directory));
}

int open_shm(File& f){
    if(f.shm)return SQLITE_OK;
    const auto name=f.path+"-shm";
    auto opened=f.files.open_host(name,generic_read|generic_write,4,0);
    if(opened.error){
        opened=f.files.open_reader(name);
        if(opened.error)return f.readonly?SQLITE_READONLY_CANTINIT:SQLITE_IOERR_SHMOPEN;
        f.shm_readonly=true;
    }
    if(!opened.file->local_stream_file())return SQLITE_IOERR_SHMMAP;
    auto& handle=*opened.file;
    // 第一個開啟者清掉上次異常結束的 WAL 索引。先取得共用鎖再放獨佔鎖，避免降級空窗。
    int rc;
    if(f.shm_readonly){
        if(handle.validate_io(shm_deadman,1,true)!=33)return SQLITE_READONLY_CANTINIT;
        rc=range(handle,shm_deadman,1,false);
    }else{
        rc=range(handle,shm_deadman,1,true);
        if(rc==SQLITE_OK){
            rc=handle.truncate(0)?SQLITE_IOERR_SHMSIZE:range(handle,shm_deadman,1,false);
            const int released=range(handle,shm_deadman,1,true,true);
            if(rc==SQLITE_OK)rc=released;
        }else if(rc==SQLITE_BUSY)rc=range(handle,shm_deadman,1,false);
    }
    if(rc==SQLITE_OK)f.shm=std::move(opened.file);
    return rc;
}
int map_shm(sqlite3_file* p,int page,int size,int extend,void volatile** dst){
    *dst=nullptr;
    return io(SQLITE_IOERR_SHMMAP,[&]{
        if(page<0 || size<=0)return SQLITE_IOERR_SHMMAP;
        auto& f=file(p);
        const int rc=open_shm(f);
        if(rc!=SQLITE_OK)return rc;
        const auto index=static_cast<unsigned>(page);
        if(index>=f.pages.size() || !f.pages[index].base){
            const auto offset=static_cast<std::uint64_t>(index)*static_cast<unsigned>(size);
            const auto end=offset+static_cast<unsigned>(size);
            const auto info=f.shm->information();
            if(info.error)return SQLITE_IOERR_SHMSIZE;
            if(info.metadata.size<end){
                if(!extend)return SQLITE_OK;
                if(f.shm_readonly)return SQLITE_READONLY;
                if(f.shm->truncate(end))return SQLITE_IOERR_SHMSIZE;
            }
            const long native_page=sysconf(_SC_PAGESIZE);
            if(native_page<=0)return SQLITE_IOERR_SHMMAP;
            const auto delta=static_cast<std::size_t>(offset%static_cast<unsigned long>(native_page));
            const auto length=delta+static_cast<unsigned>(size);
            if(index>=f.pages.size())f.pages.resize(static_cast<std::size_t>(index)+1);
            void* base=mmap(nullptr,length,PROT_READ|(f.shm_readonly?0:PROT_WRITE),MAP_SHARED,
                            f.shm->transfer_descriptor(),static_cast<off_t>(offset-delta));
            if(base==MAP_FAILED)return SQLITE_IOERR_SHMMAP;
            f.pages[index]={base,length,delta};
        }
        const auto& mapping=f.pages[index];
        *dst=static_cast<char*>(mapping.base)+mapping.delta;
        return f.shm_readonly?SQLITE_READONLY:SQLITE_OK;
    });
}
int lock_shm(sqlite3_file* p,int start,int count,int flags){
    return io(SQLITE_IOERR_SHMLOCK,[&]{
        auto& f=file(p);
        if(start<0 || count<=0 || count>SQLITE_SHM_NLOCK-start || !f.shm)return SQLITE_IOERR_SHMLOCK;
        const bool release=(flags&SQLITE_SHM_UNLOCK)!=0, exclusive=(flags&SQLITE_SHM_EXCLUSIVE)!=0;
        const unsigned char requested=exclusive?2:1;
        std::array<bool,SQLITE_SHM_NLOCK> changed{};
        for(int i=start;i<start+count;++i){
            const auto idx=static_cast<unsigned>(i);
            auto& held=f.shm_locks[idx];
            if((release && !held) || (!release && held==requested))continue;
            if((!release && held) || (release && held!=requested))return SQLITE_IOERR_SHMLOCK;
            int rc=range(*f.shm,shm_base+idx,1,exclusive,release);
            if(rc!=SQLITE_OK){
                if(!release)for(int j=start;j<i;++j){
                    const auto prev=static_cast<unsigned>(j);
                    if(changed[prev] && range(*f.shm,shm_base+prev,1,exclusive,true)==SQLITE_OK)f.shm_locks[prev]=0;
                }
                return rc==SQLITE_BUSY?rc:SQLITE_IOERR_SHMLOCK;
            }
            held=release?0:requested;
            changed[idx]=true;
        }
        return SQLITE_OK;
    });
}
int unmap_shm(sqlite3_file* p,int remove){
    return io(SQLITE_IOERR_SHMMAP,[&]{
        auto& f=file(p);
        for(auto m:f.pages)if(m.base)munmap(m.base,m.length);
        f.pages.clear();
        if(!f.shm)return SQLITE_OK;
        int rc=range(*f.shm,shm_deadman,1,false,true);
        if(rc==SQLITE_OK && remove && !f.shm_readonly && range(*f.shm,shm_deadman,1,true)==SQLITE_OK){
            const auto e=f.files.remove(f.path+"-shm",false);
            if(e && e!=2 && e!=3)rc=SQLITE_IOERR_DELETE;
        }
        f.shm.reset();f.shm_locks.fill(0);f.shm_readonly=false;
        return rc;
    });
}
int close_file(sqlite3_file* p){
    const int rc=unmap_shm(p,0);
    const int unlock=unlock_file(p,SQLITE_LOCK_NONE);
    file(p).~File();
    return rc!=SQLITE_OK?rc:unlock;
}
int control(sqlite3_file* p,int op,void* arg){
    return io(SQLITE_IOERR,[&]{
        auto& f=file(p);
        switch(op){
        case SQLITE_FCNTL_LOCKSTATE:*static_cast<int*>(arg)=f.level();return SQLITE_OK;
        case SQLITE_FCNTL_HAS_MOVED:{
            const auto actual=f.files.information(f.path),opened=f.handle->information();
            if(opened.error)return SQLITE_IOERR_FSTAT;
            *static_cast<int*>(arg)=actual.error || opened.metadata.id!=actual.metadata.id ||
                                    opened.metadata.device!=actual.metadata.device;
            return SQLITE_OK;
        }
        case SQLITE_FCNTL_TEMPFILENAME:{
            auto* out=static_cast<char**>(arg);
            *out=sqlite3_mprintf("%s",temp_path().c_str());
            return *out?SQLITE_OK:SQLITE_NOMEM;
        }
        default:return SQLITE_NOTFOUND;
        }
    });
}
const sqlite3_io_methods methods{
    2,close_file,read_file,write_file,truncate_file,sync_file,size_file,lock_file,unlock_file,check_reserved,
    control,[](sqlite3_file*){return 4096;},[](sqlite3_file*){return 0;},map_shm,lock_shm,
    [](sqlite3_file*){std::atomic_thread_fence(std::memory_order_seq_cst);},unmap_shm,nullptr,nullptr
};
int open_file(sqlite3_vfs* vfs,sqlite3_filename name,sqlite3_file* p,int flags,int* out){
    p->pMethods=nullptr;
    return io(SQLITE_CANTOPEN,[&]{
        if(!current)return SQLITE_CANTOPEN;
        const bool temporary=!name,create=(flags&SQLITE_OPEN_CREATE)!=0;
        const bool remove=(flags&SQLITE_OPEN_DELETEONCLOSE)!=0;
        bool writable=(flags&SQLITE_OPEN_READWRITE)!=0;
        auto& fs=current->files;
        for(unsigned retry=0;retry<16;++retry){
            std::string path=temporary?temp_path():guest_path(name);
            const unsigned disposition=temporary || (create && (flags&SQLITE_OPEN_EXCLUSIVE))?1U:create?4U:3U;
            OpenHostFile opened;
            if(writable){
                opened=fs.open_host(path,generic_read|generic_write|(remove?0x10000U:0U),disposition,remove?0x04000000U:0U);
                if(opened.error && temporary && (opened.error==80 || opened.error==183))continue;
                if(opened.error && !temporary && !remove && (flags&SQLITE_OPEN_MAIN_DB) && !(flags&SQLITE_OPEN_EXCLUSIVE))
                    writable=false;
            }
            if(!writable)opened=fs.open_reader(path);
            if(opened.error || (opened.metadata.attributes&0x10U) || opened.file->null_device())return SQLITE_CANTOPEN;
            auto* result=new(p) File(fs,std::move(path),std::move(opened.file),!writable,
                                     std::string_view(vfs->zName).ends_with("-none"));
            result->pMethods=&methods;
            if(out)*out=writable?flags:((flags&~(SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE))|SQLITE_OPEN_READONLY);
            return SQLITE_OK;
        }
        return SQLITE_CANTOPEN;
    });
}
int remove_file(sqlite3_vfs*,const char* name,int sync_directory){
    return io(SQLITE_IOERR_DELETE,[&]{
        const auto path=guest_path(name);
        const auto error=current->files.remove(path,false);
        if(error==2 || error==3)return SQLITE_IOERR_DELETE_NOENT;
        if(error)return SQLITE_IOERR_DELETE;
        if(sync_directory){
            const auto slash=path.find_last_of("\\/");
            if(slash==path.npos)return SQLITE_IOERR_DIR_FSYNC;
            auto dir=current->files.open_directory_observer(path.substr(0,slash+1));
            if(dir.error || dir.file->flush())return SQLITE_IOERR_DIR_FSYNC;
        }
        return SQLITE_OK;
    });
}
int access_file(sqlite3_vfs*,const char* name,int how,int* out){
    *out=0;
    return io(SQLITE_IOERR_ACCESS,[&]{
        const auto path=guest_path(name);
        std::uint32_t granted{};
        const auto info=current->files.information(path,granted);
        if(info.error==2 || info.error==3 || info.error==5)return SQLITE_OK;
        if(info.error)return SQLITE_IOERR_ACCESS;
        if(how==SQLITE_ACCESS_EXISTS)*out=info.metadata.size!=0 || (info.metadata.attributes&0x10)!=0;
        else if(how==SQLITE_ACCESS_READ)*out=(granted&1)!=0;
        else *out=current->files.writable() && (granted&3)==3 && !(info.metadata.attributes&1);
        return SQLITE_OK;
    });
}
int full_path(sqlite3_vfs*,const char* name,int count,char* out){
    return io(SQLITE_CANTOPEN_FULLPATH,[&]{
        const auto path=guest_path(name);
        if(count<=0 || path.size()>=static_cast<unsigned>(count))return SQLITE_CANTOPEN_FULLPATH;
        std::memcpy(out,path.c_str(),path.size()+1);
        return SQLITE_OK;
    });
}
int current_time(sqlite3_vfs*,sqlite3_int64* time){
    if(current)*time=199222286400000LL+static_cast<sqlite3_int64>(current->filetime/10000);
    else *time=210866760000000LL+std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return SQLITE_OK;
}
sqlite3_vfs make_vfs(const char* name,int pathname_size){
    sqlite3_vfs v{};
    v.iVersion=2;v.szOsFile=sizeof(File);v.mxPathname=pathname_size;v.zName=name;
    v.xOpen=open_file;v.xDelete=remove_file;v.xAccess=access_file;v.xFullPathname=full_path;
    v.xRandomness=random_bytes;
    v.xSleep=[](sqlite3_vfs*,int us){
        if(us>0)std::this_thread::sleep_for(std::chrono::microseconds(us));
        return std::max(0,us);
    };
    v.xCurrentTimeInt64=current_time;
    v.xCurrentTime=[](sqlite3_vfs* self,double* days){
        sqlite3_int64 ms;const int rc=current_time(self,&ms);*days=static_cast<double>(ms)/86400000.;return rc;
    };
    return v;
}
std::array vfs_list{make_vfs("win32",260*4),make_vfs("win32-longpath",32767*4),
                    make_vfs("win32-none",260*4),make_vfs("win32-longpath-none",32767*4)};
}
FileScope::FileScope(const FileContext& env) noexcept:previous_(current){current=&env;}
FileScope::~FileScope(){current=previous_;}
}

extern "C" int sqlite3_os_init(){
    auto& list=x64arm::sqlite_guest::vfs_list;
    for(auto& v:list){
        const int rc=sqlite3_vfs_register(&v,&v==list.data());
        if(rc!=SQLITE_OK)return rc;
    }
    return SQLITE_OK;
}
extern "C" int sqlite3_os_end(){
    for(auto& v:x64arm::sqlite_guest::vfs_list)sqlite3_vfs_unregister(&v);
    return SQLITE_OK;
}
