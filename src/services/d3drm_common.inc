// d3drm 共用：介面查詢、參考計數、IDirect3DRMObject／Object2 的共用方法、各種陣列介面。
// 由 windows_d3drm.cpp 引入，使用該檔的 Ctx 與物件表輔助函式。
namespace d3drm {
namespace {
// 後續檔案實作。
std::shared_ptr<Object> clone_object(Ctx& c,const std::shared_ptr<Object>& source,const std::shared_ptr<Object>& root);

// 各版本建立函式傳回的介面槽：IDirect3DRM 1／2／3 分別對應第 0／1／2 版（物件沒有該版本時取最高版）。
unsigned version_slot(const Object& o,unsigned version){
    const auto& list=slots_of(o);
    unsigned versions=0;
    for(const auto& name:list)if(name!="IDirect3DRMObject2" && !name.starts_with("rec:"))++versions;
    if(!versions)return 0;
    return std::min(version>0?version-1:0U,versions-1);
}
std::optional<std::string_view> iid_name(const Guid& iid){
    if(iid==iid_unknown)return std::string_view("IUnknown");
    for(const auto& row:guid_rows)if(row.name.starts_with("IID_") && bytes_of(row.g)==iid)return row.name.substr(4);
    return std::nullopt;
}
bool array_kind(Kind k){return k>=Kind::FrameArray;}
std::optional<unsigned> slot_for_iid(const Object& o,const Guid& iid){
    const auto name=iid_name(iid);
    if(!name)return std::nullopt;
    if(*name=="IUnknown")return 0U;
    if(*name=="IDirect3DRMObject")return array_kind(o.kind) || o.kind==Kind::Rm?std::nullopt:std::optional<unsigned>(0U);
    if(*name=="IDirect3DRMVisual")return visual_kind(o.kind)?std::optional<unsigned>(0U):std::nullopt;
    if(*name=="IDirect3DRMArray")return array_kind(o.kind)?std::optional<unsigned>(0U):std::nullopt;
    const auto& list=slots_of(o);
    for(unsigned i=0;i<list.size();++i){
        auto slot=list[i];if(slot.starts_with("rec:"))slot=slot.substr(4);
        if(slot==*name)return i;
    }
    return std::nullopt;
}
// 傳出既有物件的介面（增加計數）。
std::uint32_t give(Ctx& c,std::uint64_t out,const std::shared_ptr<Object>& o,unsigned slot){
    need(out!=0,err_badvalue);
    if(!o){c.put(out,0);return ok;}
    add_ref(*o);c.put(out,pointer_of(c,*o,slot));return ok;
}
// 傳出新建立的物件（建立時計數已是 1）。
std::uint32_t give_new(Ctx& c,std::uint64_t out,const std::shared_ptr<Object>& o,unsigned slot){
    c.put(out,pointer_of(c,*o,slot));return ok;
}
// 以 IID 傳出物件（新物件查詢失敗時排入銷毀）。
std::uint32_t give_iid(Ctx& c,std::uint64_t out,const std::shared_ptr<Object>& o,std::uint64_t iid_ptr,bool fresh){
    need(out!=0,err_badvalue);c.put(out,0);
    need(iid_ptr!=0,err_badvalue);
    const auto slot=slot_for_iid(*o,c.guid(iid_ptr));
    if(!slot){if(fresh)release(c,o);return e_nointerface;}
    if(!fresh)add_ref(*o);
    c.put(out,pointer_of(c,*o,*slot));return ok;
}

std::uint64_t query_interface(Ctx& c){
    const auto out=c.arg(2);
    need(out!=0,e_pointer);
    c.put(out,0);
    need(c.arg(1)!=0,e_invalidarg);
    const auto slot=slot_for_iid(*c.self,c.guid(c.arg(1)));
    if(!slot)return e_nointerface;
    add_ref(*c.self);c.put(out,pointer_of(c,*c.self,*slot));
    return ok;
}

std::string read_text(const Ctx& c,std::uint64_t p,std::size_t limit=4096){return p?c.h.ansi(p,limit):std::string{};}

// IDirect3DRMObject／Object2 共用方法（各物件介面都有）；不是共用方法時傳回 nullopt。
std::optional<std::uint64_t> common_method(Ctx& c){
    const auto m=c.method;
    if(m=="QueryInterface")return query_interface(c);
    if(m=="AddRef"){add_ref(*c.self);return c.self->refs;}
    if(m=="Release"){
        const auto before=c.self->refs;
        release(c,c.self);
        return before?before-1:0;
    }
    if(array_kind(c.self->kind))return std::nullopt;
    if(m=="AddDestroyCallback"){
        need(c.arg(1)!=0,err_badvalue);
        c.self->destroy_callbacks.emplace_back(c.arg(1),c.arg(2));
        return ok;
    }
    if(m=="DeleteDestroyCallback"){
        need(c.arg(1)!=0,err_badvalue);
        auto& list=c.self->destroy_callbacks;
        for(auto it=list.begin();it!=list.end();++it)if(it->first==c.arg(1) && it->second==c.arg(2)){list.erase(it);break;}
        return ok;
    }
    if(m=="SetAppData"){c.self->app_data=c.u(1);return ok;}
    if(m=="GetAppData")return c.self->app_data;
    if(m=="SetName"){c.self->name=read_text(c,c.arg(1));return ok;}
    if(m=="GetName")return write_name(c,c.arg(1),c.arg(2),c.self->name,true);
    if(m=="GetClassName"){
        need(c.arg(1)!=0,e_invalidarg);
        const std::string name(class_name(*c.self));
        need(c.arg(2)==0 || c.get32(c.arg(1))>=name.size()+1,e_invalidarg);
        return write_name(c,c.arg(1),c.arg(2),name,false);
    }
    if(m=="GetClientData"){
        need(c.arg(2)!=0,err_badvalue);
        const auto table=c.s.client_data.find(c.self.get());
        if(table==c.s.client_data.end() || !table->second.contains(c.u(1))){c.put(c.arg(2),0);return err_notfound;}
        c.put(c.arg(2),table->second.at(c.u(1)));
        return ok;
    }
    if(m=="SetClientData"){c.s.client_data[c.self.get()][c.u(1)]=c.arg(2);return ok;}
    if(m=="GetDirect3DRM"){
        need(c.arg(1)!=0,err_badvalue);
        const auto root=root_of(c,*c.self);
        if(!root){c.put(c.arg(1),0);return err_badobject;}
        return give(c,c.arg(1),root,0);
    }
    if(m=="GetAge"){need(c.arg(2)!=0,err_badvalue);c.put32(c.arg(2),static_cast<std::uint32_t>(c.self->age));return ok;}
    if(m=="Clone"){
        need(c.arg(3)!=0,err_badvalue);c.put(c.arg(3),0);
        if(c.arg(1))return class_e_noaggregation;
        need(c.arg(2)!=0,err_badvalue); // 先檢查 riid，避免建立後無法交出的複本
        const auto copy=clone_object(c,c.self,root_of(c,*c.self));
        if(!copy)return e_notimpl;
        return give_iid(c,c.arg(3),copy,c.arg(2),true);
    }
    return std::nullopt;
}

// 陣列介面。
std::optional<std::uint64_t> array_method(Ctx& c){
    if(!array_kind(c.self->kind))return std::nullopt;
    auto& array=static_cast<Array&>(*c.self);
    const bool picked=c.self->kind==Kind::PickedArray || c.self->kind==Kind::Picked2Array;
    const auto size=picked?array.picks.size():array.items.size();
    if(c.method=="GetSize")return size;
    if(c.method=="GetElement"){
        need(c.arg(2)!=0,err_badvalue);
        if(c.u(1)>=size){c.put(c.arg(2),0);return err_badvalue;}
        const auto& item=array.items[c.u(1)];
        return give(c,c.arg(2),item.object,c.self->kind==Kind::ObjectArray?0:item.slot);
    }
    if(c.method=="GetPick"){
        if(c.u(1)>=size)return err_badvalue;
        const auto& pick=array.picks[c.u(1)];
        if(c.arg(2))(void)give(c,c.arg(2),pick.visual.object,pick.visual.slot);
        if(c.arg(3))c.put(c.arg(3),make_array(c,Kind::FrameArray,pick.frames,root_of(c,*c.self)));
        if(const auto d=c.arg(4)){
            c.put32(d,pick.face);c.put32(d+4,static_cast<std::uint32_t>(pick.group));c.putv(d+8,pick.position);
            if(c.self->kind==Kind::Picked2Array){c.putf(d+20,pick.tu);c.putf(d+24,pick.tv);c.putv(d+28,pick.normal);c.put32(d+40,pick.color);}
        }
        return ok;
    }
    return e_notimpl;
}
}
}
