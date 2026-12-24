#include "shared_file_lock.hpp"
#include "kmt_primary_surface.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <random>
#include <stdexcept>
#include <system_error>
#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace x64arm {
#if !defined(_WIN32)
namespace {
constexpr std::uint32_t signature=0x31504d4b,initial_share=0xd0000001U,final_share=0xdfffffffU;
constexpr char current_name[]="kmt-primary-source-0-v1";
constexpr char lock_name[]="kmt-primary-source-0-lock-v1";
constexpr char pending_name[]="kmt-primary-source-0-pending-v1";
// 目前唯一的 adapter LUID 與 VidPn source 0 由上層核對。
struct Header { std::uint32_t magic{},share{},stride{},explicit_mode{}; KmtPrimaryMode mode{}; };
static_assert(sizeof(Header)==32);

struct Fd {
    int value;
    explicit Fd(int fd):value(fd){}
    ~Fd(){if(value>=0)::close(value);}
    Fd(const Fd&)=delete;
    Fd& operator=(const Fd&)=delete;
};
[[noreturn]] void os_error(){throw std::system_error(errno,std::generic_category(),"KMT 主要顯示表面");}
void require_file(int fd,struct stat& info) {
    if(::fstat(fd,&info))os_error();
    if(!S_ISREG(info.st_mode) || info.st_uid!=::geteuid() || (info.st_mode&077) || info.st_nlink>1)
        throw std::runtime_error("KMT 主要顯示表面檔案無效");
}
bool valid_mode(const KmtPrimaryMode& mode){
    return (mode.bits_per_pixel==32 || mode.bits_per_pixel==16) && mode.width && mode.width<=16384 && mode.height && mode.height<=16384;
}
std::uint32_t row_bytes(const KmtPrimaryMode& mode){return (mode.width*4U+255U)&~255U;}
std::size_t mapped_bytes(const Header& header){
    // 目前 Metal 的共用 scan-out 格式是 BGRA8；其餘模式只發布世代，GDI 繼續使用既有表面。
    if(header.mode.bits_per_pixel!=32 || std::uint64_t{header.mode.width}*header.mode.height>64U*1024U*1024U)return 0;
    const auto page=::sysconf(_SC_PAGESIZE);
    if(page<=0 || KmtPrimarySurface::pixel_offset%static_cast<unsigned long>(page))
        throw std::runtime_error("KMT 主要顯示表面分頁對齊無效");
    const auto unit=static_cast<std::size_t>(page);
    return (std::size_t{header.stride}*header.mode.height+unit-1)/unit*unit;
}
std::shared_ptr<KmtPrimarySurface> map_surface(Fd& file,const Header& header,std::size_t length){
    auto surface=std::make_shared<KmtPrimarySurface>();
    void* bytes=length?::mmap(nullptr,length,PROT_READ|PROT_WRITE,MAP_SHARED,file.value,KmtPrimarySurface::pixel_offset):nullptr;
    if(bytes==MAP_FAILED)os_error();
    surface->mode=header.mode;
    surface->explicit_mode=header.explicit_mode!=0;
    surface->share=header.share;
    surface->stride=header.stride;
    surface->length=length;
    surface->pixels=bytes;
    surface->descriptor=file.value;
    file.value=-1;
    return surface;
}
std::shared_ptr<KmtPrimarySurface> current(int directory,std::uint32_t share,const std::shared_ptr<KmtPrimarySurface>& cached){
    Fd file(::openat(directory,current_name,O_RDWR|O_CLOEXEC|O_NOFOLLOW));
    if(file.value<0){if(errno==ENOENT)return {};os_error();}
    struct stat info{};
    require_file(file.value,info);
    Header header{};
    ssize_t count;
    do{count=::pread(file.value,&header,sizeof(header),0);}while(count<0 && errno==EINTR);
    if(count<0)os_error();
    if(count!=sizeof(header) || header.magic!=signature || header.share<initial_share || header.share>final_share ||
       !valid_mode(header.mode) || header.stride!=row_bytes(header.mode) || header.explicit_mode>1)
        throw std::runtime_error("KMT 主要顯示表面標頭無效");
    if(share && share!=header.share)return {};
    const auto length=mapped_bytes(header);
    if(share && !length)return {};
    if(info.st_size!=static_cast<off_t>(KmtPrimarySurface::pixel_offset+length))
        throw std::runtime_error("KMT 主要顯示表面長度無效");
    // token 只在當前 namespace 裡唯一；即使呼叫者切換 namespace，也不能沿用另一個 inode 的像素。
    if(cached && cached->share==header.share && cached->explicit_mode==(header.explicit_mode!=0)){
        struct stat prior{};
        if(!::fstat(cached->descriptor,&prior) && info.st_dev==prior.st_dev && info.st_ino==prior.st_ino)return cached;
    }
    return map_surface(file,header,length);
}
}
#endif

KmtPrimarySurface::~KmtPrimarySurface(){
#if !defined(_WIN32)
    if(pixels)::munmap(pixels,length);
    if(descriptor>=0)::close(descriptor);
#endif
}
std::shared_ptr<KmtPrimarySurface> open_kmt_primary_surface(const std::string& session,KmtPrimaryAction action,
    const KmtPrimaryMode& mode,std::uint32_t share,const std::shared_ptr<KmtPrimarySurface>& cached){
#if !defined(_WIN32)
    if(session.empty() || (action==KmtPrimaryAction::open_share && (share<initial_share || share>final_share)))return {};
    Fd directory(::open(session.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW));
    if(directory.value<0)os_error();
    struct stat directory_info{};
    if(::fstat(directory.value,&directory_info))os_error();
    if(directory_info.st_uid!=::geteuid() || (directory_info.st_mode&077))throw std::runtime_error("KMT 顯示命名空間無效");
    auto surface=current(directory.value,action==KmtPrimaryAction::open_share?share:0,cached);
    const auto settled=[&]{
        if(action==KmtPrimaryAction::follow_host)return !surface || surface->explicit_mode || surface->mode==mode;
        if(!surface)return false;
        return action==KmtPrimaryAction::ensure || (surface->mode==mode && surface->explicit_mode);
    };
    if(action==KmtPrimaryAction::inspect || action==KmtPrimaryAction::open_share || settled())return surface;
    if(!valid_mode(mode))return {};
    Fd lock(::openat(directory.value,lock_name,O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600));
    if(lock.value<0)os_error();
    struct stat info{};
    require_file(lock.value,info);
    if(!detail::lock_shared_file(lock.value,LOCK_EX))os_error();
    surface=current(directory.value,0,cached);
    if(settled())return surface;
    if(action==KmtPrimaryAction::set_mode && surface && surface->mode==mode){
        // 相同模式只取得控制權，維持 token 及已經畫出的像素；此欄位與世代替換共用寫入鎖。
        const std::uint32_t explicit_mode=1;
        ssize_t count;
        do{count=::pwrite(surface->descriptor,&explicit_mode,sizeof(explicit_mode),offsetof(Header,explicit_mode));}while(count<0 && errno==EINTR);
        if(count!=sizeof(explicit_mode)){if(count<0)os_error();throw std::runtime_error("KMT 模式控制權更新不完整");}
        return current(directory.value,0,surface);
    }
    if(surface && surface->share==final_share)throw std::overflow_error("KMT 主要顯示表面世代已用盡");
    const auto token=surface?surface->share+1U:initial_share+(std::random_device{}()&0x07ffffffU);
    Header next{signature,token,row_bytes(mode),action==KmtPrimaryAction::set_mode?1U:0U,mode};
    const auto length=mapped_bytes(next);
    if(::unlinkat(directory.value,pending_name,0) && errno!=ENOENT)os_error();
    Fd file(::openat(directory.value,pending_name,O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600));
    if(file.value<0)os_error();
    try{
        if(::ftruncate(file.value,static_cast<off_t>(KmtPrimarySurface::pixel_offset+length)))os_error();
        ssize_t count;
        do{count=::pwrite(file.value,&next,sizeof(next),0);}while(count<0 && errno==EINTR);
        if(count<0)os_error();
        if(count!=sizeof(next))throw std::runtime_error("KMT 主要顯示表面標頭寫入不完整");
        auto fresh=map_surface(file,next,length);
        if(length)std::fill_n(static_cast<std::uint32_t*>(fresh->pixels),std::size_t{next.stride/4}*mode.height,0xffffffffU);
        if(::renameat(directory.value,pending_name,directory.value,current_name))os_error();
        return fresh;
    }catch(...){(void)::unlinkat(directory.value,pending_name,0);throw;}
#else
    (void)session;(void)action;(void)mode;(void)share;(void)cached;return {};
#endif
}
}
