#pragma once
#include "windows_esent_state.hpp"

namespace x64arm::ese_api {
enum class SessionParam : std::uint32_t {
    CommitDefault=4097, CommitContext, TransactionLevel, OperationContext, CorrelationId,
    CachePriority, Component, Action, ActionContext, ActivityId, TraceFlags, IoPriority,
    CustomerData, PrecommitCallback
};

inline std::size_t description_index(SessionParam id){
    return static_cast<unsigned>(id)-static_cast<unsigned>(SessionParam::Component);
}

inline std::int32_t set_session_parameter(EsentState::Session& s,GuestMemory& memory,
        SessionParam id,std::uint64_t address,std::uint32_t size){
    require(address || !size);
    const auto number=[&]{
        require(size==4,-1047);
        return static_cast<std::uint32_t>(memory.load(GuestAddress{address},32));
    };
    const auto read_fixed=[&](auto& target){
        require(size==target.size(),-1047);
        auto copy=target;
        memory.read(GuestAddress{address},copy);
        target=copy;
    };
    switch(id){
    case SessionParam::CommitDefault:s.commit_default=number();break;
    case SessionParam::TransactionLevel:return -1001;
    case SessionParam::CommitContext:{
        if(size>30000){s.commit_context.clear();return -1047;}
        esent::Binary bytes(size);
        if(size)memory.read(GuestAddress{address},bytes);
        else s.precommit_callback=0;
        s.commit_context=std::move(bytes);
        break;
    }
    case SessionParam::OperationContext:read_fixed(s.operation_context);break;
    case SessionParam::ActivityId:read_fixed(s.activity_id);break;
    case SessionParam::CorrelationId:s.correlation=number();break;
    case SessionParam::TraceFlags:s.trace_flags=number();break;
    case SessionParam::CachePriority:{
        const auto value=number();
        require(value<=1000);
        s.cache_priority=value;
        break;
    }
    case SessionParam::IoPriority:{
        const auto value=number();
        require(!(value&~0x4f000041U),-900);
        s.io_priority=value;
        break;
    }
    case SessionParam::CustomerData:s.customer_data=number()!=0;break;
    case SessionParam::PrecommitCallback:s.precommit_callback=number()!=0;break;
    case SessionParam::Component:case SessionParam::Action:case SessionParam::ActionContext:{
        std::array<std::uint8_t,32> bytes{};
        const bool truncated=size>=bytes.size();
        const auto copy=truncated?bytes.size()-4:size;
        if(copy)memory.read(GuestAddress{address},std::span(bytes).first(copy));
        if(truncated)std::fill_n(bytes.begin()+28,3,static_cast<std::uint8_t>('.'));
        s.descriptions[description_index(id)]=reinterpret_cast<const char*>(bytes.data());
        return truncated?1006:0;
    }
    default:return -1093;
    }
    return 0;
}

inline void get_session_parameter(const EsentState::Session& s,GuestMemory& memory,
        SessionParam id,std::uint64_t address,std::uint32_t capacity,std::uint64_t actual,
        std::uint32_t instance_priority){
    require(address || actual);
    const bool signed_capacity=id>=SessionParam::CommitContext && id<=SessionParam::TraceFlags;
    const auto output=[&](std::size_t size,bool exact,std::int32_t error){
        if(actual){writable(memory,actual,4);memory.store(GuestAddress{actual},32,size);}
        if(address){
            require((!signed_capacity || capacity<=INT32_MAX) && (exact?capacity==size:capacity>=size),error);
            if(size)writable(memory,address,size);
        }
    };
    const auto number=[&](std::uint32_t value,bool exact=false){
        output(4,exact,-1047);
        if(address)memory.store(GuestAddress{address},32,value);
    };
    const auto binary=[&](std::span<const std::uint8_t> bytes,std::int32_t error){
        output(bytes.size(),false,error);
        if(address && !bytes.empty())memory.write(GuestAddress{address},bytes);
    };
    switch(id){
    case SessionParam::CommitDefault:number(s.commit_default,true);break;
    case SessionParam::CommitContext:binary(s.commit_context,-1038);break;
    case SessionParam::TransactionLevel:number(s.transaction_level,true);break;
    case SessionParam::OperationContext:binary(s.operation_context,-1047);break;
    case SessionParam::CorrelationId:number(s.correlation);break;
    case SessionParam::CachePriority:number(s.cache_priority.value_or(instance_priority));break;
    case SessionParam::Component:case SessionParam::Action:case SessionParam::ActionContext:{
        const auto& text=s.descriptions[description_index(id)];
        binary({reinterpret_cast<const std::uint8_t*>(text.c_str()),text.size()+1},-1038);
        break;
    }
    case SessionParam::ActivityId:binary(s.activity_id,-1047);break;
    case SessionParam::TraceFlags:number(s.trace_flags);break;
    case SessionParam::IoPriority:number(s.io_priority,true);break;
    case SessionParam::CustomerData:number(s.customer_data);break;
    case SessionParam::PrecommitCallback:number(s.precommit_callback);break;
    default:require(false,-1093);
    }
}
}
