if(name.starts_with("MsiCreateTransformSummaryInfo")){
    const auto first=bridge.get(d(0),Type::Database).document;
    const auto second=bridge.get(d(1),Type::Database).document;
    if(!args(2))return done(87);
    MsiState::Operation op;op.kind=Kind::Open;op.transform=true;op.summary_only=true;op.mode=2;
    op.path=msi_api::input(memory,args(2),wide);
    if(op.path.empty() || op.path.find(u';')!=op.path.npos)return done(87);
    op.transform_fields=msi::summary::transform(bridge.documents.at(first).data,bridge.documents.at(second).data,d(3),d(4),process_ansi_codepage());
    return start(std::move(op));
}
// 摘要 handle 持有獨立的欄位快照與未發布的修改；資料庫生命期由既有 handle 回收流程管理。
if(name.starts_with("MsiGetSummaryInformation")){
    if(!args(3))return done(87);
    memory.store(GuestAddress{args(3)},32,0);
    if(d(0)){
        if(args(1))return done(87);
        const auto docid=bridge.get(d(0),Type::Database).document;
        auto& document=bridge.documents.at(docid);
        MsiState::Object summary;summary.owner=threads_.current;summary.document=docid;summary.type=Type::Summary;
        summary.summary=msi::summary::Editor::read(document.data.storage,d(2),process_ansi_codepage());
        memory.store(GuestAddress{args(3)},32,bridge.add(std::move(summary)));return done(0);
    }
    if(!args(1))return done(87);
    MsiState::Operation op;op.kind=Kind::Open;op.summary_only=true;op.updates=d(2);op.mode=d(2)?2U:0U;
    op.path=msi_api::input(memory,args(1),wide);op.output=args(3);return start(std::move(op));
}
if(name.starts_with("MsiSummaryInfo")){
    auto& object=bridge.get(d(0),Type::Summary);
    auto& editor=object.summary;
    if(name=="MsiSummaryInfoGetPropertyCount"){
        if(!args(1))return done(87);
        memory.store(GuestAddress{args(1)},32,editor.values.size());return done(0);
    }
    if(name=="MsiSummaryInfoPersist"){
        auto& document=bridge.documents.at(object.document);
        if(!editor.limit || !document.mode || document.busy || document.failed)return done(1627);
        if(document.raw_summary){
            MsiState::Operation op;op.kind=Kind::Commit;op.document=object.document;op.file=document.file;
            op.previous=document.committed;op.summary_only=true;op.record=d(0);
            op.initial.storage=document.data.storage;editor.publish(op.initial.storage,process_ansi_codepage());
            ++op.initial.storage.transaction;op.bytes=compound::serialize_append(op.initial.storage,op.previous);
            return start(std::move(op));
        }
        editor.publish(document.data.storage,process_ansi_codepage());editor.edits.clear();return done(0);
    }
    const auto id=d(1);
    const auto type=msi::summary::type(id);
    if(name.starts_with("MsiSummaryInfoSetProperty")){
        if(!type || type!=d(2))return done(1629);
        if(bridge.documents.at(object.document).busy)return done(1627);
        msi::summary::Value value;
        if(type==2 || type==3)value=std::bit_cast<std::int32_t>(d(3));
        else if(type==64){
            if(!args(4))return done(87);
            value=memory.load(GuestAddress{args(4)},64);
        }else{
            if(!args(5))return done(87);
            value=msi_api::input(memory,args(5),wide);
        }
        editor.set(id,std::move(value));return done(0);
    }
    if(!type)return done(87);
    const auto it=editor.values.find(id);
    if(args(2))memory.store(GuestAddress{args(2)},32,it==editor.values.end()?0:type);
    if(it==editor.values.end())return done(0);
    if(type==2 || type==3){if(args(3))memory.store(GuestAddress{args(3)},32,static_cast<unsigned>(std::get<std::int32_t>(it->second)));}
    else if(type==64){if(args(4))memory.store(GuestAddress{args(4)},64,std::get<std::uint64_t>(it->second));}
    else return done(msi_api::output(memory,std::get<std::u16string>(it->second),wide,args(5),args(6)));
    return done(0);
}
