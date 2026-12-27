// 各 context 擁有自己的查詢名稱。活動查詢與條件繪製持有物件，刪除名稱不影響已排入的 GPU 工作。
namespace {
constexpr unsigned gl_samples_passed=0x8914,gl_any_samples_passed=0x8c2f,gl_any_samples_conservative=0x8d6a;
constexpr unsigned gl_time_elapsed=0x88bf,gl_timestamp=0x8e28;
constexpr unsigned gl_feedback_primitives_written=0x8c88;
bool gl_visibility_target(unsigned target){
    return target==gl_samples_passed || target==gl_any_samples_passed || target==gl_any_samples_conservative;
}
bool gl_boolean_visibility(unsigned target){return gl_visibility_target(target) && target!=gl_samples_passed;}
bool gl_query_type_matches(unsigned previous,unsigned target){
    return !previous || previous==target || (gl_boolean_visibility(previous) && gl_boolean_visibility(target));
}
}

MetalGl::GlVisibilitySlot MetalGl::gl_visibility_slot(){
    if(!gl_occlusion_query_)return {};
    constexpr unsigned bytes=65536;
    if(!gl_visibility_pool_ || gl_visibility_cursor_==bytes){
        GraphicsResourceDesc desc;
        desc.width=bytes;
        gl_visibility_pool_=graphics_resource(desc);
        gl_visibility_cursor_=0;
    }
    auto& ranges=gl_occlusion_query_->ranges;
    const auto offset=gl_visibility_cursor_;
    if(!ranges.empty() && ranges.back().buffer==gl_visibility_pool_)++ranges.back().count;
    else ranges.push_back({gl_visibility_pool_,offset,1});
    gl_visibility_cursor_+=sizeof(std::uint64_t);
    const auto mode=gl_boolean_visibility(gl_occlusion_query_->target)?MTLVisibilityResultModeBoolean:MTLVisibilityResultModeCounting;
    return {gl_visibility_pool_,offset,mode};
}

void MetalGl::gl_poll_query(const GlQuery& query){
    if(query.ready() || !commands_ || commands_done_!=query.done)return;
    reap();
    if(flights_.size()<flight_limit_)flush(false,"query_poll");
}

void MetalGl::gl_wait_query(GlQuery& query,const char* reason){
    if(query.ready())return;
    if(commands_ && commands_done_==query.done)flush(false,reason);
    // 等到包含查詢結尾的批次，不提交後續無關的指令。
    const auto flight=std::find_if(flights_.begin(),flights_.end(),[&](const auto& item){return item.done==query.done;});
    if(flight!=flights_.end()){
        [flight->command waitUntilCompleted];
        reap();
    }
    if(query.done)query.done->wait(false,std::memory_order_acquire);
    if(query.start)query.start->done.wait(false,std::memory_order_acquire);
    if(query.end)query.end->done.wait(false,std::memory_order_acquire);
}

std::uint64_t MetalGl::gl_query_result(GlQuery& query){
    if(query.end){
        const auto end=query.end->value;
        const auto start=query.start?query.start->value:GraphicsTimestamp{};
        query.result=!end.disjoint && !start.disjoint && end.ticks>=start.ticks?end.ticks-start.ticks:0;
        query.start.reset();query.end.reset();
    }
    const bool boolean=gl_boolean_visibility(query.target);
    for(const auto& range:query.ranges){
        const auto* bytes=static_cast<const std::uint8_t*>(metal_resource(range.buffer).buffer.contents)+range.first;
        for(unsigned i=0;i<range.count;++i){
            std::uint64_t samples;
            std::memcpy(&samples,bytes+i*sizeof(samples),sizeof(samples));
            if(boolean)query.result|=samples!=0;
            else query.result+=std::min(samples,UINT64_MAX-query.result);
        }
    }
    query.ranges.clear();query.done.reset();
    return query.result;
}

std::uint64_t MetalGl::gl_query(GlOperation op,std::span<const std::uint64_t> args,
                               std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    constexpr unsigned counter_bits=0x8864,current_query=0x8865,query_result=0x8866,query_available=0x8867;
    constexpr unsigned result_no_wait=0x9194,query_target=0x82ea,query_wait=0x8e13,region_no_wait=0x8e16;
    constexpr unsigned wait_inverted=0x8e17,region_no_wait_inverted=0x8e1a;
    constexpr std::size_t max_names=1U<<20;
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto put=[&](std::uint32_t value){
        std::memcpy(output.data(),&value,sizeof(value));
        return 1U;
    };
    const auto fail=[&](unsigned code){error(code);return 0U;};
    const auto find=[&](unsigned name){
        const auto entry=gl_queries_.find(name);
        return entry==gl_queries_.end()?std::shared_ptr<GlQuery>{}:entry->second;
    };
    const auto active=[&](const std::shared_ptr<GlQuery>& query){return query==gl_occlusion_query_ || query==gl_elapsed_query_ || query==gl_feedback_query_;};
    const auto counter=[&](unsigned target)->std::shared_ptr<GlQuery>&{
        if(target==gl_feedback_primitives_written)return gl_feedback_query_;
        return target==gl_time_elapsed?gl_elapsed_query_:gl_occlusion_query_;
    };
    const auto query_target_valid=[](unsigned target){
        return gl_visibility_target(target) || target==gl_time_elapsed || target==gl_feedback_primitives_written;
    };

    switch(op){
    case GlOperation::GenQueries:case GlOperation::CreateQueries:{
        const bool create=op==GlOperation::CreateQueries;
        const auto target=create?u(0):0;
        if(create && !query_target_valid(target) && target!=gl_timestamp)return fail(0x500);
        if(!create && args.size()>1 && u(1) && (gl_occlusion_query_ || gl_elapsed_query_ || gl_feedback_query_))return fail(0x502);
        const auto count=u(create?1:0);
        if(count>max_names-gl_queries_.size())return fail(0x505);
        const auto first_candidate=next_gl_query_;
        unsigned generated=0;
        try{
            for(;generated<count;++generated){
                while(!next_gl_query_ || gl_queries_.contains(next_gl_query_))++next_gl_query_;
                const auto name=next_gl_query_++;
                std::shared_ptr<GlQuery> query;
                if(create){query=std::make_shared<GlQuery>();query->name=name;query->target=target;}
                gl_queries_.emplace(name,std::move(query));
                std::memcpy(output.data()+generated*sizeof(name),&name,sizeof(name));
            }
        }catch(const std::bad_alloc&){
            for(unsigned i=0;i<generated;++i){
                unsigned name;
                std::memcpy(&name,output.data()+i*sizeof(name),sizeof(name));
                gl_queries_.erase(name);
            }
            next_gl_query_=first_candidate;
            throw;
        }
        return 1;
    }
    case GlOperation::DeleteQueries:
        if(args.size()>1 && u(1) && (gl_occlusion_query_ || gl_elapsed_query_ || gl_feedback_query_))return fail(0x502);
        for(std::size_t i=0;i<data.size();i+=sizeof(unsigned)){
            unsigned name;
            std::memcpy(&name,data.data()+i,sizeof(name));
            gl_queries_.erase(name);
        }
        return 0;
    case GlOperation::IsQuery:return find(u(0))!=nullptr;
    case GlOperation::BeginQuery:case GlOperation::BeginQueryIndexed:{
        const auto target=u(0);
        const bool indexed=op==GlOperation::BeginQueryIndexed;
        if(!query_target_valid(target))return fail(0x500);
        if(indexed && u(1))return fail(0x501);
        const auto name=u(indexed?2:1);
        auto& slot=counter(target);
        if(!name || slot)return fail(0x502);
        const auto prior=find(name);
        if(prior && (active(prior) || prior==gl_conditional_query_ || !gl_query_type_matches(prior->target,target)))return fail(0x502);
        if(gl_queries_.size()==max_names && !gl_queries_.contains(name))return fail(0x505);
        auto query=std::make_shared<GlQuery>();
        query->name=name;query->target=target;
        if(target==gl_time_elapsed && graphics_timestamp_supported())query->start=graphics_timestamp_future();
        gl_queries_.insert_or_assign(name,query);
        slot=std::move(query);
        return 0;
    }
    case GlOperation::EndQuery:case GlOperation::EndQueryIndexed:{
        const auto target=u(0);
        if(!query_target_valid(target))return fail(0x500);
        if(op==GlOperation::EndQueryIndexed && u(1))return fail(0x501);
        auto& slot=counter(target);
        if(!slot || slot->target!=target)return fail(0x502);
        if(slot->start)slot->end=graphics_timestamp_future();
        if(slot->end || !slot->ranges.empty() || (target==gl_feedback_primitives_written && slot->result))
            slot->done=graphics_fence_pending();
        slot.reset();
        return 0;
    }
    case GlOperation::GetQueryiv:case GlOperation::GetQueryIndexediv:{
        const auto target=u(0);
        const bool indexed=op==GlOperation::GetQueryIndexediv;
        const auto parameter=u(indexed?2:1);
        if(!query_target_valid(target) && target!=gl_timestamp)return fail(0x500);
        // ARB_transform_feedback3：查詢計數位元數時忽略 index；其餘項目的 index 必須在該目標的範圍內（目前都只有 0）。
        if(parameter==counter_bits){
            if(gl_visibility_target(target))return put(gl_boolean_visibility(target)?1:64);
            if(target==gl_feedback_primitives_written)return put(64);
            return put(graphics_timestamp_supported()?64:0);
        }
        if(indexed && u(1))return fail(0x501);
        if(parameter!=current_query)return fail(0x500);
        const auto& slot=counter(target);
        return put(slot && slot->target==target?slot->name:0);
    }
    case GlOperation::QueryCounter:{
        const auto name=u(0);
        if(u(1)!=gl_timestamp)return fail(0x500);
        if(!name)return fail(0x502);
        const auto prior=find(name);
        if(prior && (active(prior) || prior->target!=gl_timestamp))return fail(0x502);
        if(gl_queries_.size()==max_names && !gl_queries_.contains(name))return fail(0x505);
        auto query=std::make_shared<GlQuery>();query->name=name;query->target=gl_timestamp;
        if(prior)query->label=prior->label;
        if(graphics_timestamp_supported()){
            query->end=graphics_timestamp_future();
            query->done=graphics_fence_pending();
        }
        gl_queries_.insert_or_assign(name,std::move(query));
        return 0;
    }
    case GlOperation::GetQueryObjectiv:case GlOperation::GetQueryObjectuiv:
    case GlOperation::GetQueryObjecti64v:case GlOperation::GetQueryObjectui64v:{
        const auto parameter=u(1);
        if(parameter!=query_result && parameter!=query_available && parameter!=result_no_wait && parameter!=query_target)return fail(0x500);
        const auto query=find(u(0));
        if(!query || active(query))return fail(0x502);
        std::uint64_t value=0;
        if(parameter==query_target)value=query->target;
        else if(parameter==query_available || parameter==result_no_wait){
            gl_poll_query(*query);
            if(parameter==query_available)value=query->ready();
            else if(query->ready())value=gl_query_result(*query);
            else return 0;
        }else{
            gl_wait_query(*query,"query_result");
            value=gl_query_result(*query);
        }
        if(op==GlOperation::GetQueryObjectiv)return put(static_cast<std::uint32_t>(std::min<std::uint64_t>(value,INT32_MAX)));
        if(op==GlOperation::GetQueryObjectuiv)return put(static_cast<std::uint32_t>(std::min<std::uint64_t>(value,UINT32_MAX)));
        if(op==GlOperation::GetQueryObjecti64v)value=std::min<std::uint64_t>(value,INT64_MAX);
        std::memcpy(output.data(),&value,sizeof(value));
        return 1;
    }
    case GlOperation::BeginConditionalRender:{
        if(gl_conditional_query_)return fail(0x502);
        const auto mode=u(1),extension=u(2);
        if(mode<query_wait || mode>(extension?region_no_wait:region_no_wait_inverted))return fail(0x500);
        const auto query=find(u(0));
        if(!query)return fail(0x501);
        if(active(query) || !gl_visibility_target(query->target) || (extension==2 && query->target!=gl_samples_passed))return fail(0x502);
        const bool inverted=mode>=wait_inverted;
        const bool wait=((mode-query_wait)&1U)==0;
        // BY_REGION 模式允許以整個查詢的結果決定繪製；NO_WAIT 在尚未就緒時可執行整個區段。
        if(wait)gl_wait_query(*query,"conditional_render_wait");
        gl_conditional_discard_=query->ready() && ((gl_query_result(*query)==0)!=inverted);
        gl_conditional_query_=query;
        return 0;
    }
    case GlOperation::EndConditionalRender:
        if(!gl_conditional_query_)return fail(0x502);
        gl_conditional_query_.reset();
        gl_conditional_discard_=false;
        return 0;
    default:return 0;
    }
}
