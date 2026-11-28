// 所有可重入的語系與解構回呼都在客體排程器中執行。只有被替換的參考確實歸零才呼叫刪除解構子。
if(op.kind=="streambuf_locale" || op.kind=="streambuf_destroy"){
    const unsigned ver=op.stream_version;
    const bool virtual_refs=ver>=110;
    const unsigned offset=ver>=140?l.p:0;
    const auto layout=l.buffer_layout();
    const auto holder=[&](std::uint64_t at){return ver==60?at+layout.locale():ptr(at+layout.locale());};
    const auto acquire=[&](std::uint64_t facet){
        if(virtual_refs){callback(ptr(ptr(facet)+l.p),{facet},30);return true;}
        msvcp_streambuf::adjust_legacy_reference(stream_memory,facet,true);return false;
    };
    const auto release=[&](std::uint64_t facet){
        if(!facet)return false;
        if(virtual_refs){callback(ptr(ptr(facet)+2*l.p),{facet},31);return true;}
        if(msvcp_streambuf::adjust_legacy_reference(stream_memory,facet,false)){callback(ptr(ptr(facet)),{facet,1},32);return true;}
        return false;
    };
    if(returned==31 && value)return callback(ptr(ptr(value)),{value,1},32);
    if(op.kind=="streambuf_destroy"){
        const auto stride=layout.locale()+l.p;
        while(op.limit){
            const auto at=op.object+(op.limit-1)*stride;
            if(!op.phase){
                op.phase=1;put(at,op.stream_table);
                op.stream_argument=holder(at);
                if(op.stream_argument && release(ptr(op.stream_argument+offset)))return {};
            }
            if(op.phase==1){
                op.phase=2;
                if(ver!=60 && op.stream_argument && !free_heap(memory,op.stream_argument,state))
                    throw HostCallFault("串流 locale 配置無效");
                put(at+layout.locale(),0);
                if(layout.lock){
                    op.stream_argument=ptr(at+l.p);
                    if(op.stream_argument)return callback(resolve("kernel32.dll","DeleteCriticalSection").value,{op.stream_argument},33,false);
                }
            }
            if(layout.lock && op.stream_argument){
                if(!free_heap(memory,op.stream_argument,state))throw HostCallFault("串流鎖配置無效");
                put(at+l.p,0);
            }
            --op.limit;op.phase=0;
        }
        if(op.output&1U){
            const auto address=op.object-((op.output&2U)?l.p:0U);
            if(!free_heap(memory,address,state))throw HostCallFault("串流物件配置無效");
        }
        return finish(op.final_result);
    }
    for(;;)switch(op.phase++){
    case 0:
        // 指派持有 rhs.getloc() 的獨立物件，衍生 imbue 可在回呼中更換來源的 locale。
        if(op.stream_assign){
            op.stream_source_owned=true;
            if(acquire(op.stream_source))return {};
        }
        break;
    case 1:
        op.stream_old=ptr(holder(op.object)+offset);op.stream_old_owned=true;
        if(acquire(op.stream_old))return {};
        break;
    case 2:
        return callback(ptr(ptr(op.object)+l.slot(14)*l.p),{op.object,op.stream_argument},21);
    case 3:{
        // locale::operator= 只在實作不同時鬆開舊參考。imbue 回呼可能已改變目的或引數。
        const auto current=ptr(holder(op.object)+offset);
        if(current==ptr(op.stream_argument+offset)){op.phase=5;break;}
        if(release(current))return {};
        break;
    }
    case 4:{
        const auto fresh=ptr(op.stream_argument+offset);
        put(holder(op.object)+offset,fresh);
        if(acquire(fresh))return {};
        break;
    }
    case 5:
        if(op.stream_old_owned && (!op.stream_swap_other || op.rethrow_exception)){
            op.stream_old_owned=false;
            if(op.stream_assign || op.rethrow_exception){
                if(release(op.stream_old))return {};
            }else{
                if(offset)put(op.output,0);
                put(op.output+offset,op.stream_old);
            }
        }
        break;
    case 6:
        if(op.stream_source_owned){op.stream_source_owned=false;if(release(op.stream_source))return {};}
        break;
    case 7:
        if(op.stream_swap_other && !op.rethrow_exception){
            // VC10 的交換依序呼叫兩側的 pubimbue；第一側原本的 locale 成為第二側引數。
            op.object=op.stream_swap_other;op.stream_swap_other=0;
            op.stream_source=op.stream_old;op.stream_old_owned=false;op.stream_source_owned=true;
            put(op.stream_argument+offset,op.stream_source);op.phase=1;
        }
        break;
    default:return finish(op.stream_assign?op.object:op.output);
    }
}
