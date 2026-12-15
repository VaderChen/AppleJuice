if(name=="MFCreateMediaSession"){
    out(arg(1));require(!bridge.startups.empty(),0xc00d36b0U);
    if(arg(0))require(mf::attributes(entry(arg(0)).object->kind),no_interface);
    const auto p=make(mf::Session);object(p,mf::Session)->session=std::make_shared<SessionState>();put(arg(1),p,bits);
}else if(name=="MFCreateTopology"){
    out(arg(0));const auto p=make(mf::Topology);object(p,mf::Topology)->topo_id=bridge.next_topology_id++;put(arg(0),p,bits);
}else if(name=="MFCreateTopologyNode"){
    out(arg(1));require(d(0)<=3);const auto p=make(mf::TopologyNode);auto node=object(p,mf::TopologyNode);node->node_type=d(0);node->topo_id=bridge.next_topology_id++;put(arg(1),p,bits);
}else if(name=="MFCreateCollection"){
    out(arg(0));put(arg(0),make(mf::Collection),bits);
}else if(name=="MFCreateSampleGrabberSinkActivate"){
    out(arg(2));require(arg(0)!=0 && arg(1)!=0,pointer_error);(void)object(arg(0),mf::MediaType);
    const auto type=copy_media_type(arg(0));const auto p=make(mf::Activate);auto activate=object(p,mf::Activate);
    activate->identifier=4;activate->output_type=type;activate->callback=arg(1);hold(arg(1));put(arg(2),p,bits);
}else if(name=="MFCreateAudioRendererActivate"){
    out(arg(0));const auto p=make(mf::Activate);object(p,mf::Activate)->identifier=mf::audio_renderer_activation;put(arg(0),p,bits);
}else if(name=="MFCreateVideoRendererActivate"){
    out(arg(1));
    const auto p=make(mf::Activate);
    const auto activation=object(p,mf::Activate);
    activation->identifier=mf::video_renderer_activation;
    activation->render_window=arg(0);
    put(arg(1),p,bits);
}else if(name=="MFPutWorkItem" || name=="MFPutWorkItem2" || name=="MFPutWorkItemEx" || name=="MFPutWorkItemEx2"){
    // 工作佇列共用 MF 工作執行緒，由 poll_media_foundation 派送；Invoke 不在呼叫端執行緒重入。
    // 標準佇列（MFASYNC_CALLBACK_QUEUE_*）或仍有參照的使用者佇列；其他識別碼回報 MF_E_INVALID_WORKQUEUE。
    require(bridge.work_queues_available(),shutdown);
    const auto queue=d(0);require(queue<=8 || bridge.queues.contains(queue),0xc00d36ffU);
    const unsigned shift=name.ends_with('2')?1U:0U;std::uint64_t result_pointer=0;
    if(name.starts_with("MFPutWorkItemEx")){
        auto completion=object(arg(1+shift),mf::Async);require(completion->callback!=0);hold(arg(1+shift));result_pointer=arg(1+shift);
    }else {
        require(arg(1+shift)!=0,pointer_error);(void)foreign_method(arg(1+shift),4);
        result_pointer=make(mf::Async);auto completion=object(result_pointer,mf::Async);hold(arg(1+shift));hold(arg(2+shift));completion->callback=arg(1+shift);completion->state=arg(2+shift);
    }
    const auto callback=object(result_pointer,mf::Async)->callback;
    const auto priority=shift?static_cast<std::int32_t>(d(1)):0;
    bridge.enqueue({result_pointer,foreign_method(callback,4),callback,queue,priority},runtime_.clock_ticks);
}else if(name=="SessionEngineEvent"){
    // 客體工作階段引擎（guest_mf_session_engine.inc）的事件放回宿主工作階段的事件佇列。GetFullTopology 依事件追蹤拓撲：
    // 成功的 MESessionTopologySet（完整拓撲）排入 s.queued，MESessionTopologyStatus 為 READY 時移為目前拓撲。
    // 工作階段已 Shutdown 時回報 MF_E_SHUTDOWN。
    const auto found=bridge.objects.find(arg(0));
    require(found!=bridge.objects.end() && found->second.object->kind==mf::Session && found->second.object->session,0x80070057U);
    auto target=found->second.object;require(!target->closed,shutdown);
    require(arg(1)!=0,pointer_error);auto notice=object(arg(1),mf::Event);require(target->events.size()<65536,0x8007000eU);
    const auto topology=notice->value.type==13 && notice->value.scalar && bridge.objects.contains(notice->value.scalar) &&
                        entry(notice->value.scalar).object->kind==mf::Topology?notice->value.scalar:0;
    auto& s=*target->session;
    if(topology && notice->identifier==101 && !(notice->status&0x80000000U) && s.queued.size()<4096 &&
       std::find(s.queued.begin(),s.queued.end(),topology)==s.queued.end()){hold(topology);s.queued.push_back(topology);}
    if(topology && notice->identifier==111){
        const auto status=notice->attributes.find(mf::MF_EVENT_TOPOLOGY_STATUS);
        if(status!=notice->attributes.end() && status->second.type==19 && status->second.scalar==100 && topology!=s.topology){
            hold(topology);release(std::exchange(s.topology,topology));
            if(const auto queued=std::find(s.queued.begin(),s.queued.end(),topology);queued!=s.queued.end()){s.queued.erase(queued);release(topology);}
        }
    }
    hold(arg(1));target->events.push_back(arg(1));session_sync_job(target);
}else if(name=="SessionPump"){
    session_pump(object(arg(0),mf::Session),arg(0));
}else if(name=="SessionPumpDone"){
    auto target=object(arg(0),mf::Session);target->poll_queued=false;
    if(target->closed)session_teardown(target);
    else if(std::exchange(target->session->close_notification_pending,false))session_post(target,106);
    session_sync_job(target);
}else if(name=="SessionDeliver"){
    auto target=object(arg(0),mf::Session);target->event_dispatching=false;if(!target->closed)deliver(arg(0),target);session_sync_job(target);
}
