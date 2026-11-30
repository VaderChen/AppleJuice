#pragma once
#include "x64arm/windows_services.hpp"
#include "native_callback_job.hpp"
#include "icu_guest_abi.hpp"
#include "icu_transliteration_layout.hpp"
#include "service_callback_task.hpp"
#include <unicode/utrans.h>
#include <unicode/uenum.h>

namespace x64arm::icu_transliteration {
extern "C" void* x64arm_icu_registry_create();
extern "C" void* x64arm_icu_registry_enter(void*);
extern "C" void x64arm_icu_registry_destroy(void*);

struct Registry {
    void* slot=x64arm_icu_registry_create();
    Registry(){if(!slot)throw std::bad_alloc();}
    Registry(const Registry&)=delete;
    ~Registry(){x64arm_icu_registry_destroy(slot);}
};
struct Scope {
    void* previous;
    explicit Scope(const Registry& table):previous(x64arm_icu_registry_enter(table.slot)){}
    Scope(const Scope&)=delete;
    ~Scope(){x64arm_icu_registry_enter(previous);}
};

using Transform=std::unique_ptr<UTransliterator,decltype(&utrans_close)>;
using Ids=std::unique_ptr<UEnumeration,decltype(&uenum_close)>;
struct Enumeration {
    Ids ids{nullptr,uenum_close};
    std::uint64_t buffer{};
    std::size_t capacity{};
};
struct State {
    Registry registry;
    std::map<std::uint64_t,Transform> transforms;
    std::map<std::uint64_t,Enumeration> enumerations;
};

enum Method : unsigned {Length,CharAt,Char32At,Replace,Extract,Copy};
struct Request {
    Method method;
    std::int32_t first{},limit{},extra{};
    const UChar* input{};
    UChar* output{};
};

class Replaceable {
    using Job=NativeCallbackJob<Request,INT32_MIN>;
    Job job_;
    static std::int32_t ask(const UReplaceable* rep,Request request){
        auto& self=*reinterpret_cast<Replaceable*>(const_cast<UReplaceable*>(rep));
        auto value=self.job_.call(request);
        // 續行被取消時離開原生呼叫，再收回等待中的工作執行緒。
        if(value==INT32_MIN)throw HostCallFault("ICU 轉寫回呼已取消");
        return value;
    }
    static constexpr UReplaceableCallbacks methods{
        [](const UReplaceable* rep){return ask(rep,{Length});},
        [](const UReplaceable* rep,std::int32_t i){return static_cast<UChar>(ask(rep,{CharAt,i}));},
        [](const UReplaceable* rep,std::int32_t i){return ask(rep,{Char32At,i});},
        [](UReplaceable* rep,std::int32_t a,std::int32_t b,const UChar* src,std::int32_t n){
            ask(rep,{Replace,a,b,n,src});
        },
        [](UReplaceable* rep,std::int32_t a,std::int32_t b,UChar* dst){ask(rep,{Extract,a,b,0,nullptr,dst});},
        [](UReplaceable* rep,std::int32_t a,std::int32_t b,std::int32_t dest){ask(rep,{Copy,a,b,dest});}
    };
public:
    template<class Run>
    service_callback::Task<bool> execute(WindowsServices& svc,GuestState& state,GuestMemory& memory,
            std::uint64_t rep,const std::array<std::uint64_t,6>& callbacks,Run& run){
        job_.start([&]{run(reinterpret_cast<UReplaceable*>(this),&methods);});
        while(auto req=job_.wait()){
            WindowsServices::GuestScratch scratch(svc,memory,state);
            std::vector<std::uint64_t> args{rep};
            if(req->method!=Length)args.push_back(static_cast<std::uint32_t>(req->first));
            if(req->method>=Replace)args.push_back(static_cast<std::uint32_t>(req->limit));
            std::uint64_t buffer{};
            std::size_t bytes{};
            if(req->method==Copy)args.push_back(static_cast<std::uint32_t>(req->extra));
            if(req->method==Extract || req->method==Replace){
                const auto units=req->method==Extract?std::int64_t(req->limit)-req->first:req->extra;
                if(units<0)throw HostCallFault("ICU 轉寫回呼的長度無效");
                bytes=static_cast<std::size_t>(units)*sizeof(UChar);
                buffer=scratch.allocate(bytes+sizeof(UChar));
                if(!buffer)throw std::bad_alloc();
                if(req->input && bytes)memory.write(GuestAddress{buffer},icu_abi::icu_bytes(req->input,static_cast<std::size_t>(units)));
                args.push_back(buffer);
                if(req->method==Replace)args.push_back(static_cast<std::uint32_t>(units));
            }
            auto result=co_await service_callback::call(callbacks[req->method],std::move(args));
            if(req->output && bytes)memory.read(GuestAddress{buffer},{reinterpret_cast<std::uint8_t*>(req->output),bytes});
            if(req->method==CharAt)result&=0xffff;
            job_.reply(req->method>=Replace?0:icu_abi::signed_argument(result));
        }
        co_return true;
    }
};
}
