// d3drm 其他物件：光源、材質、貼圖（D3DRMIMAGE 讀寫、檔案與資源載入）、包裹、動畫與動畫組、使用者視覺物件、
// 陰影、裁切視覺物件、插值器（記錄介面的關鍵值與 Interpolate）。需要客體呼叫的貼圖表面操作在 d3drm_device.inc。
namespace d3drm {
namespace {
// ---- 檔案 ----
// 依 IDirect3DRM 的搜尋路徑（以分號分隔）尋找檔案。
std::optional<std::vector<std::uint8_t>> load_named_file(Ctx& c,const std::shared_ptr<Root>& root,const std::string& name){
    if(name.empty())return std::nullopt;
    if(auto bytes=c.h.read_file(name))return bytes;
    const bool absolute=name.size()>=2 && (name[1]==':' || name[0]=='\\' || name[0]=='/');
    if(absolute || !root)return std::nullopt;
    std::size_t at=0;
    while(at<=root->search_path.size()){
        const auto end=root->search_path.find(';',at);
        auto dir=root->search_path.substr(at,end==std::string::npos?std::string::npos:end-at);
        if(!dir.empty()){
            if(dir.back()!='\\' && dir.back()!='/')dir+='\\';
            if(auto bytes=c.h.read_file(dir+name))return bytes;
        }
        if(end==std::string::npos)break;
        at=end+1;
    }
    return std::nullopt;
}
// RT_BITMAP 資源沒有 BITMAPFILEHEADER：補上檔頭讓 BMP 解碼器使用。
std::vector<std::uint8_t> bitmap_file(std::vector<std::uint8_t> bytes){
    if(bytes.size()>=2 && bytes[0]=='B' && bytes[1]=='M')return bytes;
    if(bytes.size()<12)return bytes;
    const auto u32=[&](std::size_t at)->std::uint32_t{return at+4<=bytes.size()?std::uint32_t{bytes[at]}|std::uint32_t{bytes[at+1]}<<8|std::uint32_t{bytes[at+2]}<<16|std::uint32_t{bytes[at+3]}<<24:0U;};
    const auto u16=[&](std::size_t at)->std::uint32_t{return at+2<=bytes.size()?(std::uint32_t{bytes[at]}|std::uint32_t{bytes[at+1]}<<8):0U;};
    const auto header=u32(0);
    std::uint32_t palette=0,bits=0;
    if(header==12){bits=u16(10);palette=bits<=8?(1U<<bits)*3U:0U;}
    else if(header>=40 && header<=124){
        bits=u16(14);const auto used=u32(32),compression=u32(16);
        palette=(used?used:(bits<=8?1U<<bits:0U))*4U;
        if(header==40 && compression==3)palette+=12;
    }else return bytes;
    const std::uint32_t offset=14U+header+palette,total=static_cast<std::uint32_t>(bytes.size()+14);
    std::vector<std::uint8_t> out{'B','M',
        static_cast<std::uint8_t>(total),static_cast<std::uint8_t>(total>>8),static_cast<std::uint8_t>(total>>16),static_cast<std::uint8_t>(total>>24),0,0,0,0,
        static_cast<std::uint8_t>(offset),static_cast<std::uint8_t>(offset>>8),static_cast<std::uint8_t>(offset>>16),static_cast<std::uint8_t>(offset>>24)};
    out.insert(out.end(),bytes.begin(),bytes.end());
    return out;
}

// ---- D3DRMIMAGE ----
struct ImageLayout {std::uint64_t buffer1,red,green,blue,alpha,palette_size,palette,size;};
ImageLayout image_layout(const Ctx& c){
    if(c.x86)return {28,36,40,44,48,52,56,60};
    return {32,48,52,56,60,64,72,80};
}
unsigned mask_shift(std::uint32_t mask){unsigned s=0;while(mask && !(mask&1U)){mask>>=1;++s;}return s;}
std::uint8_t channel(std::uint32_t value,std::uint32_t mask){
    if(!mask)return 0;
    const auto shift=mask_shift(mask);const auto max=mask>>shift;
    return static_cast<std::uint8_t>(((value&mask)>>shift)*255U/(max?max:1U));
}
std::optional<Image> read_guest_image(const Ctx& c,std::uint64_t p){
    if(!p)return std::nullopt;
    const auto L=image_layout(c);
    const auto width=static_cast<std::int32_t>(c.get32(p)),height=static_cast<std::int32_t>(c.get32(p+4));
    const auto depth=c.get32(p+16),rgb=c.get32(p+20),stride=c.get32(p+24);
    const auto buffer=c.get(p+L.buffer1);
    if(width<=0 || height<=0 || width>16384 || height>16384 || !buffer)return std::nullopt;
    if(rgb?(depth==0 || depth>32 || depth%8):(depth!=1 && depth!=2 && depth!=4 && depth!=8))return std::nullopt;
    const auto needed=(static_cast<std::uint64_t>(width)*depth+7)/8;
    if(stride<needed || stride>needed+4096U || static_cast<std::uint64_t>(stride)*static_cast<std::uint64_t>(height)>(1ULL<<28))return std::nullopt;
    Image img;img.width=width;img.height=height;img.pixels.resize(static_cast<std::size_t>(width)*static_cast<std::size_t>(height));
    std::vector<std::uint8_t> row(static_cast<std::size_t>(needed)); // 每列只讀實際需要的位元組
    const auto red=c.get32(p+L.red),green=c.get32(p+L.green),blue=c.get32(p+L.blue),alpha=c.get32(p+L.alpha);
    if(!rgb){
        const auto count=std::min<std::uint32_t>(c.get32(p+L.palette_size),256U);
        const auto pal=c.get(p+L.palette);
        for(std::uint32_t i=0;i<count && pal;++i){
            const auto e=c.get32(pal+i*4U); // D3DRMPALETTEENTRY {red, green, blue, flags}
            img.palette.push_back(0xff000000U|(e&0xffU)<<16|(e>>8&0xffU)<<8|(e>>16&0xffU));
        }
        img.indices.resize(img.pixels.size());
    }
    img.has_alpha=rgb && alpha!=0;
    for(std::int32_t y=0;y<height;++y){
        c.memory.read(GuestAddress{buffer+static_cast<std::uint64_t>(y)*stride},row);
        for(std::int32_t x=0;x<width;++x){
            std::uint32_t value=0;
            const auto bit=static_cast<std::uint64_t>(x)*depth;
            if(depth%8==0){for(unsigned b=0;b<depth/8;++b)value|=std::uint32_t{row[bit/8+b]}<<(8*b);}
            else value=(row[bit/8]>>(8U-depth-static_cast<unsigned>(bit%8)))&((1U<<depth)-1U);
            const auto at=static_cast<std::size_t>(y)*static_cast<std::size_t>(width)+static_cast<std::size_t>(x);
            if(rgb)img.pixels[at]=(alpha?std::uint32_t{channel(value,alpha)}<<24:0xff000000U)|std::uint32_t{channel(value,red)}<<16|std::uint32_t{channel(value,green)}<<8|channel(value,blue);
            else{img.indices[at]=static_cast<std::uint8_t>(value);img.pixels[at]=value<img.palette.size()?img.palette[value]:0xff000000U;}
        }
    }
    if(!rgb && img.palette.empty()){img.indices.clear();} // 沒有調色盤時只保留 ARGB
    return img;
}
// 客體緩衝區：容量足夠時沿用（指標保持穩定），不足時重新配置。
void ensure_buffer(Ctx& c,std::uint64_t& address,std::uint64_t& capacity,std::uint64_t size){
    if(address && capacity>=size)return;
    if(address){c.h.release(address);address=0;capacity=0;}
    if(!size)return;
    address=c.h.allocate(size);need(address!=0,e_outofmemory);capacity=size;
}
// GetImage：建立自 D3DRMIMAGE 者傳回原結構；其餘配置客體影像（貼圖銷毀時釋放）：
// 調色盤影像為 8 位元調色盤格式，其餘不透明影像為 24 位元 RGB，有 alpha 者為 32 位元 ARGB。
// 內容未變更（generation 相同）時直接傳回同一結構，客體經 buffer1 的修改由 Changed 讀回。
std::uint64_t texture_image(Ctx& c,Texture& t){
    if(t.guest_image)return t.guest_image;
    if(t.image.pixels.empty())return 0;
    if(t.owned_image && t.owned_generation==t.generation)return t.owned_image;
    const auto L=image_layout(c);
    const auto w=static_cast<std::uint64_t>(t.image.width),h=static_cast<std::uint64_t>(t.image.height);
    const bool indexed=!t.image.palette.empty() && t.image.palette.size()<=256 && t.image.indices.size()==t.image.pixels.size();
    const std::uint32_t depth=indexed?8U:t.image.has_alpha?32U:24U;
    const std::uint64_t stride=indexed?((w+3)&~std::uint64_t{3}):t.image.has_alpha?w*4:((w*3+3)&~std::uint64_t{3});
    std::uint64_t image_capacity=t.owned_image?L.size:0;
    ensure_buffer(c,t.owned_image,image_capacity,L.size);
    ensure_buffer(c,t.owned_pixels,t.owned_pixels_size,stride*h);
    ensure_buffer(c,t.owned_palette,t.owned_palette_size,indexed?t.image.palette.size()*4U:0U);
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(stride*h));
    for(std::uint64_t y=0;y<h;++y)for(std::uint64_t x=0;x<w;++x){
        const auto i=static_cast<std::size_t>(y*w+x);const auto px=t.image.pixels[i];
        auto* out=raw.data()+y*stride;
        if(indexed)out[x]=t.image.indices[i];
        else if(depth==24){out[x*3]=static_cast<std::uint8_t>(px);out[x*3+1]=static_cast<std::uint8_t>(px>>8);out[x*3+2]=static_cast<std::uint8_t>(px>>16);}
        else for(unsigned b=0;b<4;++b)out[x*4+b]=static_cast<std::uint8_t>(px>>(8*b));
    }
    c.memory.write(GuestAddress{t.owned_pixels},raw);
    if(indexed){
        std::vector<std::uint8_t> pal(t.image.palette.size()*4);
        for(std::size_t i=0;i<t.image.palette.size();++i){
            const auto e=t.image.palette[i];
            pal[i*4]=static_cast<std::uint8_t>(e>>16);pal[i*4+1]=static_cast<std::uint8_t>(e>>8);pal[i*4+2]=static_cast<std::uint8_t>(e);pal[i*4+3]=0;
        }
        c.memory.write(GuestAddress{t.owned_palette},pal);
    }
    const auto p=t.owned_image;
    c.put32(p,static_cast<std::uint32_t>(w));c.put32(p+4,static_cast<std::uint32_t>(h));
    c.put32(p+8,1);c.put32(p+12,1);c.put32(p+16,depth);c.put32(p+20,indexed?0U:1U);c.put32(p+24,static_cast<std::uint32_t>(stride));
    c.put(p+L.buffer1,t.owned_pixels);c.put(p+L.buffer1+c.unit,0);
    if(indexed){c.put32(p+L.red,0);c.put32(p+L.green,0);c.put32(p+L.blue,0);c.put32(p+L.alpha,0);}
    else{c.put32(p+L.red,0x00ff0000U);c.put32(p+L.green,0x0000ff00U);c.put32(p+L.blue,0x000000ffU);c.put32(p+L.alpha,depth==32?0xff000000U:0U);}
    c.put32(p+L.palette_size,indexed?static_cast<std::uint32_t>(t.image.palette.size()):0U);c.put(p+L.palette,indexed?t.owned_palette:0);
    t.owned_generation=t.generation;
    return p;
}
void release_texture_memory(Ctx& c,Texture& t){
    if(t.owned_pixels){c.h.release(t.owned_pixels);t.owned_pixels=0;}
    if(t.owned_palette){c.h.release(t.owned_palette);t.owned_palette=0;}
    if(t.owned_image){c.h.release(t.owned_image);t.owned_image=0;}
    t.owned_pixels_size=t.owned_palette_size=0;t.owned_generation=0;
}
std::uint32_t init_texture(Texture& t,Image image,std::uint64_t guest_image){
    if(t.initialized)return err_badobject;
    t.image=std::move(image);t.guest_image=guest_image;t.initialized=true;++t.generation;t.touch();
    return ok;
}
std::uint32_t init_texture_bytes(Texture& t,const std::optional<std::vector<std::uint8_t>>& bytes){
    if(t.initialized)return err_badobject;
    if(!bytes)return err_filenotfound;
    auto image=decode_image(*bytes);
    if(!image)return err_badfile;
    return init_texture(t,std::move(*image),0);
}

std::optional<std::uint64_t> light_method(Ctx& c){
    if(c.self->kind!=Kind::Light)return std::nullopt;
    auto& l=static_cast<Light&>(*c.self);
    const auto m=c.method;
    const auto fset=[&](float& field){field=c.f(1);l.touch();return std::uint64_t{ok};};
    const auto fget=[&](float field){c.float_return=field;return std::uint64_t{0};};
    if(m=="SetType"){need(c.u(1)<=4,err_badvalue);l.type=c.u(1);l.touch();return ok;}
    if(m=="GetType")return l.type;
    if(m=="SetColor"){l.color=color_from(c.u(1));l.touch();return ok;}
    if(m=="SetColorRGB"){l.color=Color{c.f(1),c.f(2),c.f(3),1};l.touch();return ok;}
    if(m=="GetColor")return color_to(l.color);
    if(m=="SetRange")return fset(l.range);
    if(m=="SetUmbra")return fset(l.umbra);
    if(m=="SetPenumbra")return fset(l.penumbra);
    if(m=="SetConstantAttenuation")return fset(l.constant);
    if(m=="SetLinearAttenuation")return fset(l.linear);
    if(m=="SetQuadraticAttenuation")return fset(l.quadratic);
    if(m=="GetRange")return fget(l.range);
    if(m=="GetUmbra")return fget(l.umbra);
    if(m=="GetPenumbra")return fget(l.penumbra);
    if(m=="GetConstantAttenuation")return fget(l.constant);
    if(m=="GetLinearAttenuation")return fget(l.linear);
    if(m=="GetQuadraticAttenuation")return fget(l.quadratic);
    if(m=="SetEnableFrame"){l.enable_frame=c.arg(1)?std::shared_ptr<Object>(need_frame(c,c.arg(1))):std::shared_ptr<Object>{};return ok;}
    if(m=="GetEnableFrame"){
        need(c.arg(1)!=0,err_badvalue);
        const auto f=l.enable_frame.lock();
        if(!f){c.put(c.arg(1),0);return ok;}
        return give(c,c.arg(1),f,0);
    }
    return std::nullopt;
}

std::optional<std::uint64_t> material_method(Ctx& c){
    if(c.self->kind!=Kind::Material)return std::nullopt;
    auto& mat=static_cast<Material&>(*c.self);
    const auto m=c.method;
    const auto get3=[&](const Color& col){
        need(c.arg(1)!=0 && c.arg(2)!=0 && c.arg(3)!=0,err_badvalue);
        c.putf(c.arg(1),col.r);c.putf(c.arg(2),col.g);c.putf(c.arg(3),col.b);return std::uint64_t{ok};
    };
    if(m=="SetPower"){mat.power=c.f(1);mat.touch();return ok;}
    if(m=="GetPower"){c.float_return=mat.power;return 0;}
    if(m=="SetSpecular"){mat.specular=Color{c.f(1),c.f(2),c.f(3),1};mat.touch();return ok;}
    if(m=="SetEmissive"){mat.emissive=Color{c.f(1),c.f(2),c.f(3),1};mat.touch();return ok;}
    if(m=="SetAmbient"){mat.ambient=Color{c.f(1),c.f(2),c.f(3),1};mat.has_ambient=true;mat.touch();return ok;}
    if(m=="GetSpecular")return get3(mat.specular);
    if(m=="GetEmissive")return get3(mat.emissive);
    if(m=="GetAmbient")return get3(mat.ambient);
    return std::nullopt;
}

std::optional<std::uint64_t> texture_method(Ctx& c){
    if(c.self->kind!=Kind::Texture)return std::nullopt;
    auto& t=static_cast<Texture&>(*c.self);
    const auto m=c.method;
    const auto root=root_of(c,t);
    if(m=="InitFromFile"){need(c.arg(1)!=0,err_badvalue);const auto name=read_text(c,c.arg(1),260);
        const auto r=init_texture_bytes(t,load_named_file(c,root,name));if(r==ok && t.name.empty())t.name=name;return r;}
    if(m=="InitFromImage"){
        need(c.arg(1)!=0,err_badvalue);
        auto image=read_guest_image(c,c.arg(1));if(!image)return err_badvalue;
        return init_texture(t,std::move(*image),c.arg(1));
    }
    if(m=="InitFromResource"){need(c.arg(1)!=0,err_badvalue);auto bytes=c.h.resource(0,c.arg(1),0);if(bytes)bytes=bitmap_file(std::move(*bytes));return init_texture_bytes(t,bytes);}
    if(m=="InitFromResource2"){
        need(c.arg(2)!=0,err_badvalue);
        auto bytes=c.h.resource(c.arg(1),c.arg(2),c.arg(3)?c.arg(3):2U); // 預設 RT_BITMAP
        if(bytes)bytes=bitmap_file(std::move(*bytes));
        return init_texture_bytes(t,bytes);
    }
    if(m=="SetColors"){t.colors=c.u(1);return ok;}
    if(m=="GetColors")return t.colors;
    if(m=="SetShades"){t.shades=c.u(1);return ok;}
    if(m=="GetShades")return t.shades;
    if(m=="SetDecalSize"){t.decal_width=c.f(1);t.decal_height=c.f(2);return ok;}
    if(m=="GetDecalSize"){need(c.arg(1)!=0 && c.arg(2)!=0,err_badvalue);c.putf(c.arg(1),t.decal_width);c.putf(c.arg(2),t.decal_height);return ok;}
    if(m=="SetDecalOrigin"){t.decal_origin_x=c.i32(1);t.decal_origin_y=c.i32(2);return ok;}
    if(m=="GetDecalOrigin"){need(c.arg(1)!=0 && c.arg(2)!=0,err_badvalue);c.put32(c.arg(1),static_cast<std::uint32_t>(t.decal_origin_x));c.put32(c.arg(2),static_cast<std::uint32_t>(t.decal_origin_y));return ok;}
    if(m=="SetDecalScale"){t.decal_scale=c.u(1)!=0;return ok;}
    if(m=="GetDecalScale")return t.decal_scale?1U:0U;
    if(m=="SetDecalTransparency"){t.decal_transparency=c.u(1)!=0;t.touch();return ok;}
    if(m=="GetDecalTransparency")return t.decal_transparency?1U:0U;
    if(m=="SetDecalTransparentColor"){t.transparent_color=c.u(1);t.touch();return ok;}
    if(m=="GetDecalTransparentColor")return t.transparent_color;
    if(m=="GetImage")return texture_image(c,t);
    if(m=="GenerateMIPMap")return t.initialized?ok:err_badobject;
    if(m=="SetCacheOptions"){t.cache_importance=c.u(1);t.cache_flags=c.u(2);return ok;}
    if(m=="GetCacheOptions"){if(c.arg(1))c.put32(c.arg(1),t.cache_importance);if(c.arg(2))c.put32(c.arg(2),t.cache_flags);return ok;}
    if(m=="SetDownsampleCallback"){t.downsample_callback=c.arg(1);t.downsample_context=c.arg(2);return ok;}
    if(m=="SetValidationCallback"){t.validation_callback=c.arg(1);t.validation_context=c.arg(2);return ok;}
    if(m=="Changed" && !t.surface){
        if(c.version>=3){need(c.u(2)==0 || c.arg(3)!=0,err_badvalue);}
        if(t.guest_image){if(auto image=read_guest_image(c,t.guest_image))t.image=std::move(*image);}
        else if(t.owned_image && t.owned_generation==t.generation){
            // 讀回客體經 GetImage 修改的內容；客體影像已是最新內容，不必重寫（buffer1 保持不變）。
            if(auto image=read_guest_image(c,t.owned_image)){t.image=std::move(*image);++t.generation;t.owned_generation=t.generation;t.touch();return ok;}
        }
        ++t.generation;t.touch();return ok;
    }
    return std::nullopt;
}

std::optional<std::uint64_t> wrap_method(Ctx& c){
    if(c.self->kind!=Kind::Wrap)return std::nullopt;
    auto& w=static_cast<Wrap&>(*c.self);
    const auto m=c.method;
    if(m=="Init"){
        need(c.u(1)<=5,err_badvalue);
        w.type=c.u(1);
        w.frame=c.arg(2)?std::shared_ptr<Object>(need_frame(c,c.arg(2))):std::shared_ptr<Object>{};
        w.origin=vec(c.f(3),c.f(4),c.f(5));w.direction=vec(c.f(6),c.f(7),c.f(8));w.up=vec(c.f(9),c.f(10),c.f(11));
        w.ou=c.f(12);w.ov=c.f(13);w.su=c.f(14);w.sv=c.f(15);
        return ok;
    }
    if(m=="Apply" || m=="ApplyRelative"){
        const bool relative=m=="ApplyRelative";
        const auto target=ref_of(c,c.arg(relative?2U:1U));need(target.object!=nullptr,err_badobject);
        Mat to_wrap=identity();
        if(relative){
            const auto frame=need_frame(c,c.arg(1));
            const auto wf=w.frame.lock();
            to_wrap=multiply(world_transform(*frame),wf?inverse(world_transform(static_cast<Frame&>(*wf))):identity());
        }
        switch(target.object->kind){
        case Kind::MeshBuilder:{
            auto& b=static_cast<MeshBuilder&>(*target.object);keep_parallel(b);
            // 每個頂點取第一個使用它的面頂點法線。
            std::vector<Vec> normals(b.vertices.size());
            for(const auto& f:b.faces)for(std::size_t k=0;k<f.vertices.size() && k<f.normals.size();++k)
                if(f.vertices[k]<normals.size() && f.normals[k]<b.normals.size())normals[f.vertices[k]]=b.normals[f.normals[k]];
            for(std::size_t i=0;i<b.vertices.size();++i)b.uvs[i]=wrap_uv(w,to_wrap,b.vertices[i],normals[i]);
            b.touch();return ok;
        }
        case Kind::Mesh:{
            auto& mesh=static_cast<Mesh&>(*target.object);
            for(auto& g:mesh.groups)for(unsigned i=0;i<g.vertex_count;++i){
                float* v=&g.vertices[static_cast<std::size_t>(i)*9];
                const auto uv=wrap_uv(w,to_wrap,vec(v[0],v[1],v[2]),vec(v[3],v[4],v[5]));v[6]=uv[0];v[7]=uv[1];
            }
            mesh.touch();return ok;
        }
        case Kind::Face:{
            auto& fo=static_cast<FaceObject&>(*target.object);auto& face=face_data(fo);
            const auto owner=face_owner(fo);
            for(std::size_t k=0;k<face.vertices.size();++k){
                const auto v=face.vertices[k];
                const auto uv=wrap_uv(w,to_wrap,face_vertex(fo,v),face_normal_at(fo,face,k));
                if(owner){if(v<owner->uvs.size())owner->uvs[v]=uv;}else if(v<fo.uvs.size())fo.uvs[v]=uv;
            }
            return ok;
        }
        default:return err_badobject;
        }
    }
    return std::nullopt;
}

// ---- 動畫 ----
void sort_keys(Animation& a){std::stable_sort(a.keys.begin(),a.keys.end(),[](const Animation::Key& x,const Animation::Key& y){return x.time<y.time;});}
std::uint32_t add_key(Animation& a,std::uint32_t type,float time,std::initializer_list<float> k){
    Animation::Key key;key.type=type;key.time=time;key.id=a.next_id++;
    std::size_t i=0;for(const auto v:k){if(i<4)key.k[i]=v;++i;}
    a.keys.push_back(key);sort_keys(a);a.touch();
    return key.id;
}
void apply_animation(Animation& a,float time){
    const auto frame=a.frame.lock();
    if(!frame)return;
    auto pose=evaluate(a,time);
    // 兩個旗標都未設定時套用全部關鍵值；設定任一旗標時只由所選部分覆寫框架轉換。
    if(a.options&0x30U){
        if(!(a.options&0x20U))pose.position.reset();                      // D3DRMANIMATION_POSITION
        if(!(a.options&0x10U)){pose.rotation.reset();pose.scale.reset();} // D3DRMANIMATION_SCALEANDROTATION
    }
    apply(*frame,pose);frame->touch();
}
void read_animation_key(const Ctx& c,std::uint64_t p,Animation::Key& key){
    key.type=c.get32(p+4);key.time=c.getf(p+8);key.id=c.get32(p+12);
    for(unsigned i=0;i<4;++i)key.k[i]=c.getf(p+16+i*4);
}
void write_animation_key(const Ctx& c,std::uint64_t p,const Animation::Key& key){
    c.put32(p,32);c.put32(p+4,key.type);c.putf(p+8,key.time);c.put32(p+12,key.id);
    for(unsigned i=0;i<4;++i)c.putf(p+16+i*4,key.type==1?key.k[i]:(i<3?key.k[i]:0.0f));
}
std::optional<std::uint64_t> animation_method(Ctx& c){
    if(c.self->kind!=Kind::Animation)return std::nullopt;
    auto& a=static_cast<Animation&>(*c.self);
    const auto m=c.method;
    if(m=="SetOptions"){
        const auto flags=c.u(1);
        need((flags&~0x3fU)==0,err_badvalue);
        need((flags&3U)!=3U && (flags&0xcU)!=0xcU,err_badvalue);
        a.options=flags;return ok;
    }
    if(m=="GetOptions")return a.options;
    if(m=="AddRotateKey"){need(c.arg(2)!=0,err_badvalue);(void)add_key(a,1,c.f(1),{c.getf(c.arg(2)),c.getf(c.arg(2)+4),c.getf(c.arg(2)+8),c.getf(c.arg(2)+12)});return ok;}
    if(m=="AddPositionKey"){(void)add_key(a,3,c.f(1),{c.f(2),c.f(3),c.f(4)});return ok;}
    if(m=="AddScaleKey"){(void)add_key(a,2,c.f(1),{c.f(2),c.f(3),c.f(4)});return ok;}
    if(m=="DeleteKey"){
        const auto it=std::find_if(a.keys.begin(),a.keys.end(),[&](const Animation::Key& k){return k.time==c.f(1);});
        if(it==a.keys.end())return err_nosuchkey;
        a.keys.erase(it);a.touch();return ok;
    }
    if(m=="DeleteKeyByID"){
        const auto it=std::find_if(a.keys.begin(),a.keys.end(),[&](const Animation::Key& k){return k.id==c.u(1);});
        if(it==a.keys.end())return err_nosuchkey;
        a.keys.erase(it);a.touch();return ok;
    }
    if(m=="AddKey"){
        need(c.arg(1)!=0 && c.get32(c.arg(1))==32,err_badvalue);
        Animation::Key key;read_animation_key(c,c.arg(1),key);
        need(key.type>=1 && key.type<=3,err_badvalue);
        key.id=a.next_id++;a.keys.push_back(key);sort_keys(a);a.touch();
        c.put32(c.arg(1)+12,key.id);
        return ok;
    }
    if(m=="ModifyKey"){
        need(c.arg(1)!=0 && c.get32(c.arg(1))==32,err_badvalue);
        Animation::Key key;read_animation_key(c,c.arg(1),key);
        const auto it=std::find_if(a.keys.begin(),a.keys.end(),[&](const Animation::Key& k){return k.id==key.id;});
        if(it==a.keys.end())return err_nosuchkey;
        if(it->type!=key.type)return err_incompatablekey;
        key.time=it->time; // ModifyKey 只改值，不改時間
        *it=key;a.touch();return ok;
    }
    if(m=="GetKeys"){
        need(c.arg(3)!=0,err_badvalue);
        std::vector<const Animation::Key*> found;
        for(const auto& k:a.keys)if(k.time>=c.f(1) && k.time<=c.f(2))found.push_back(&k);
        if(found.empty()){c.put32(c.arg(3),0);return err_nosuchkey;}
        const auto room=c.get32(c.arg(3));c.put32(c.arg(3),static_cast<std::uint32_t>(found.size()));
        if(!c.arg(4))return ok;
        need(room>=found.size(),err_badvalue);
        for(std::size_t i=0;i<found.size();++i)write_animation_key(c,c.arg(4)+i*32,*found[i]);
        return ok;
    }
    if(m=="SetFrame"){a.frame=c.arg(1)?need_frame(c,c.arg(1)):std::shared_ptr<Frame>{};return ok;}
    if(m=="GetFrame"){
        need(c.arg(1)!=0,err_badvalue);
        const auto f=a.frame.lock();
        if(!f){c.put(c.arg(1),0);return ok;}
        return give(c,c.arg(1),f,2);
    }
    if(m=="SetTime"){apply_animation(a,c.f(1));return ok;}
    return std::nullopt;
}
std::optional<std::uint64_t> animation_set_method(Ctx& c){
    if(c.self->kind!=Kind::AnimationSet)return std::nullopt;
    auto& set=static_cast<AnimationSet&>(*c.self);
    const auto m=c.method;
    if(m=="AddAnimation"){
        const auto a=object_as<Animation>(c,c.arg(1),{Kind::Animation});need(a!=nullptr,err_badobject);
        for(const auto& r:set.animations)if(r.object==a)return ok;
        set.animations.push_back({a,c.version>=2?1U:0U});sync(c,set);return ok;
    }
    if(m=="DeleteAnimation"){
        const auto a=object_as<Animation>(c,c.arg(1),{Kind::Animation});need(a!=nullptr,err_badobject);
        const auto it=std::find_if(set.animations.begin(),set.animations.end(),[&](const Ref& r){return r.object==a;});
        need(it!=set.animations.end(),err_badvalue);
        set.animations.erase(it);sync(c,set);return ok;
    }
    if(m=="SetTime"){for(const auto& r:set.animations)if(r.object)apply_animation(static_cast<Animation&>(*r.object),c.f(1));return ok;}
    if(m=="GetAnimations"){
        need(c.arg(1)!=0,err_badvalue);
        std::vector<Ref> items;for(const auto& r:set.animations)items.push_back({r.object,1});
        c.put(c.arg(1),make_array(c,Kind::AnimationArray,std::move(items),root_of(c,set)));return ok;
    }
    return std::nullopt;
}

std::optional<std::uint64_t> user_visual_method(Ctx& c){
    if(c.self->kind!=Kind::UserVisual)return std::nullopt;
    auto& u=static_cast<UserVisual&>(*c.self);
    if(c.method=="Init"){need(c.arg(1)!=0,err_badvalue);u.callback=c.arg(1);u.context=c.arg(2);return ok;}
    return std::nullopt;
}

std::optional<std::uint64_t> shadow_method(Ctx& c){
    if(c.self->kind!=Kind::Shadow)return std::nullopt;
    auto& s=static_cast<Shadow&>(*c.self);
    const auto m=c.method;
    const auto visual_arg=[&](std::uint64_t p){
        const auto v=ref_of(c,p);need(v.object!=nullptr && visual_kind(v.object->kind),err_badobject);return Ref{v.object,0};
    };
    if(m=="Init"){
        // 全部引數驗證通過後才寫入。
        const auto visual=visual_arg(c.arg(1));
        const auto light=object_as<Light>(c,c.arg(2),{Kind::Light});need(light!=nullptr,err_badobject);
        s.visual=visual;s.light=light;
        s.point=vec(c.f(3),c.f(4),c.f(5));s.normal=vec(c.f(6),c.f(7),c.f(8));
        sync(c,s);return ok;
    }
    if(m=="SetVisual"){s.visual=visual_arg(c.arg(1));sync(c,s);return ok;}
    if(m=="GetVisual"){need(c.arg(1)!=0,err_badvalue);if(!s.visual){c.put(c.arg(1),0);return ok;}return give(c,c.arg(1),s.visual.object,0);}
    if(m=="SetLight"){const auto light=object_as<Light>(c,c.arg(1),{Kind::Light});need(light!=nullptr,err_badobject);s.light=light;sync(c,s);return ok;}
    if(m=="GetLight"){need(c.arg(1)!=0,err_badvalue);if(!s.light){c.put(c.arg(1),0);return ok;}return give(c,c.arg(1),s.light,0);}
    if(m=="SetPlane"){s.point=vec(c.f(1),c.f(2),c.f(3));s.normal=vec(c.f(4),c.f(5),c.f(6));return ok;}
    if(m=="GetPlane"){
        for(unsigned i=1;i<=6;++i)need(c.arg(i)!=0,err_badvalue);
        c.putf(c.arg(1),s.point.x);c.putf(c.arg(2),s.point.y);c.putf(c.arg(3),s.point.z);
        c.putf(c.arg(4),s.normal.x);c.putf(c.arg(5),s.normal.y);c.putf(c.arg(6),s.normal.z);return ok;
    }
    if(m=="SetOptions"){s.options=c.u(1);return ok;}
    if(m=="GetOptions"){need(c.arg(1)!=0,err_badvalue);c.put32(c.arg(1),s.options);return ok;}
    return std::nullopt;
}

std::optional<std::uint64_t> clipped_method(Ctx& c){
    if(c.self->kind!=Kind::ClippedVisual)return std::nullopt;
    auto& v=static_cast<ClippedVisual&>(*c.self);
    const auto m=c.method;
    const auto world_of=[&](const std::shared_ptr<Frame>& f){return f?world_transform(*f):identity();};
    if(m=="Init"){
        const auto r=ref_of(c,c.arg(1));need(r.object!=nullptr && visual_kind(r.object->kind),err_badobject);
        v.visual={r.object,0};sync(c,v);return ok;
    }
    if(m=="AddPlane"){
        need(c.arg(2)!=0 && c.arg(3)!=0,err_badvalue);
        const auto ref=reference_frame(c,c.arg(1));
        auto normal=c.getv(c.arg(3));if(rm_length(normal)<1e-12f)return err_badvalue;
        ClippedVisual::Plane plane;plane.reference=ref;plane.point=c.getv(c.arg(2));plane.normal=rm_unit(normal);plane.id=v.next_id++;
        v.planes.push_back(plane);
        if(c.arg(5))c.put32(c.arg(5),plane.id);
        return ok;
    }
    if(m=="DeletePlane"){
        const auto it=std::find_if(v.planes.begin(),v.planes.end(),[&](const ClippedVisual::Plane& p){return p.id==c.u(1);});
        need(it!=v.planes.end(),err_badvalue);
        v.planes.erase(it);return ok;
    }
    if(m=="SetPlane"){ // SetPlane(id, reference, point, normal, flags)
        const auto it=std::find_if(v.planes.begin(),v.planes.end(),[&](const ClippedVisual::Plane& p){return p.id==c.u(1);});
        need(it!=v.planes.end(),err_badvalue);
        need(c.arg(3)!=0 && c.arg(4)!=0,err_badvalue);
        const auto ref=reference_frame(c,c.arg(2));
        const auto normal=c.getv(c.arg(4));if(rm_length(normal)<1e-12f)return err_badvalue;
        it->reference=ref;it->point=c.getv(c.arg(3));it->normal=rm_unit(normal);
        return ok;
    }
    if(m=="GetPlaneIDs"){
        return write_counted(c,c.arg(1),c.arg(2),v.planes.size(),[&]{for(std::size_t i=0;i<v.planes.size();++i)c.put32(c.arg(2)+i*4,v.planes[i].id);});
    }
    if(m=="GetPlane"){
        const auto it=std::find_if(v.planes.begin(),v.planes.end(),[&](const ClippedVisual::Plane& p){return p.id==c.u(1);});
        need(it!=v.planes.end(),err_badvalue);
        const auto ref=reference_frame(c,c.arg(2));
        const auto from=world_of(it->reference.lock()),to=inverse(world_of(ref));
        if(c.arg(3))c.putv(c.arg(3),transform_point(to,transform_point(from,it->point)));
        if(c.arg(4))c.putv(c.arg(4),rm_unit(transform_direction(to,transform_direction(from,it->normal))));
        return ok;
    }
    return std::nullopt;
}

// ---- 插值器 ----
// 記錄介面：可插值的方法把參數存成關鍵值（以目前索引為鍵，同方法同索引者取代）。
struct RecordSpec {std::string_view method,stored;unsigned floats;bool color,reference;};
constexpr RecordSpec record_specs[]{
    {"SetPosition","SetPosition",3,false,true},{"SetOrientation","SetOrientation",6,false,true},{"SetQuaternion","SetQuaternion",4,false,true},
    {"SetVelocity","SetVelocity",4,false,true},{"SetColor","SetColor",0,true,false},{"SetColorRGB","SetColor",3,false,false},
    {"SetSceneBackground","SetSceneBackground",0,true,false},{"SetSceneBackgroundRGB","SetSceneBackground",3,false,false},
    {"SetSceneFogColor","SetSceneFogColor",0,true,false},{"SetSceneFogParams","SetSceneFogParams",3,false,false},
    {"SetGroupColor","SetGroupColor",0,true,false},{"SetGroupColorRGB","SetGroupColor",3,false,false},{"SetVertices","SetVertices",0,false,false},
    {"SetRange","SetRange",1,false,false},{"SetUmbra","SetUmbra",1,false,false},{"SetPenumbra","SetPenumbra",1,false,false},
    {"SetConstantAttenuation","SetConstantAttenuation",1,false,false},{"SetLinearAttenuation","SetLinearAttenuation",1,false,false},
    {"SetQuadraticAttenuation","SetQuadraticAttenuation",1,false,false},
    {"SetPower","SetPower",1,false,false},{"SetSpecular","SetSpecular",3,false,false},{"SetEmissive","SetEmissive",3,false,false},{"SetAmbient","SetAmbient",3,false,false},
    {"SetDecalSize","SetDecalSize",2,false,false},{"SetDecalOrigin","SetDecalOrigin",2,false,false},{"SetDecalTransparentColor","SetDecalTransparentColor",0,true,false},
    {"SetFront","SetFront",1,false,false},{"SetBack","SetBack",1,false,false},{"SetField","SetField",1,false,false},{"SetPlane","SetPlane",4,false,false},
};
std::vector<float> rgba(std::uint32_t color){const auto c=color_from(color);return {c.r,c.g,c.b,c.a};}
std::uint64_t record_method(Ctx& c){
    auto& in=static_cast<Interpolator&>(*c.self);
    const RecordSpec* spec=nullptr;
    for(const auto& s:record_specs)if(s.method==c.method){spec=&s;break;}
    // 記錄介面只接受可插值的方法；其餘方法不能經插值器呼叫。
    if(!spec)return err_badobject;
    Interpolator::Key key;key.index=in.index;key.method=std::string(spec->stored);
    const bool mesh_group=c.method.starts_with("SetGroup") || c.method=="SetVertices";
    unsigned first=1;
    if(spec->reference || mesh_group){key.integer=c.arg(1);first=2;}
    if(spec->reference && c.arg(1))(void)need_frame(c,c.arg(1));
    if(c.method=="SetQuaternion"){
        need(c.arg(2)!=0,err_badvalue);
        for(unsigned i=0;i<4;++i)key.values.push_back(c.getf(c.arg(2)+i*4));
    }else if(c.method=="SetVertices"){
        const auto count=c.u(3);
        need(c.arg(4)!=0 && count<=65536,err_badvalue);
        key.values={static_cast<float>(c.u(2)),static_cast<float>(count)};
        for(std::uint64_t i=0;i<static_cast<std::uint64_t>(count)*9;++i)key.values.push_back(c.getf(c.arg(4)+i*4));
    }else if(c.method=="SetDecalOrigin"){key.values={static_cast<float>(c.i32(1)),static_cast<float>(c.i32(2))};}
    else if(c.method=="SetVelocity"){key.values={c.f(2),c.f(3),c.f(4),c.u(5)?1.0f:0.0f};}
    else if(spec->color){key.values=rgba(c.u(first));}
    else{
        for(unsigned i=0;i<spec->floats;++i)key.values.push_back(c.f(first+i));
        if(key.method=="SetColor" || key.method=="SetSceneBackground" || key.method=="SetGroupColor")key.values.push_back(1.0f);
    }
    auto& keys=in.keys;
    const auto it=std::find_if(keys.begin(),keys.end(),[&](const Interpolator::Key& k){return k.method==key.method && k.integer==key.integer && k.index==key.index;});
    if(it!=keys.end())*it=std::move(key);
    else keys.push_back(std::move(key));
    std::stable_sort(keys.begin(),keys.end(),[](const Interpolator::Key& a,const Interpolator::Key& b){return a.index<b.index;});
    in.touch();
    return ok;
}
// 在 index 求一組同方法（同整數參數）的關鍵值。
std::vector<float> interpolate_values(const std::vector<const Interpolator::Key*>& keys,float index,std::uint32_t flags,bool is_vertices){
    if(keys.size()==1)return keys.front()->values;
    const bool closed=(flags&2U)!=0,nearest=(flags&0x100U)!=0,spline=(flags&8U)!=0;
    const float first=keys.front()->index,last=keys.back()->index;
    float at=index;
    if(closed && last>first){const float span=last-first;at=first+std::fmod(std::fmod(index-first,span)+span,span);}
    if(at<=first)return keys.front()->values;
    if(at>=last)return keys.back()->values;
    std::size_t hi=1;while(hi<keys.size() && keys[hi]->index<at)++hi;
    const std::size_t lo=hi-1;
    const float span=keys[hi]->index-keys[lo]->index,t=span>0?(at-keys[lo]->index)/span:0;
    const auto& a=keys[lo]->values;const auto& b=keys[hi]->values;
    if(nearest)return t<0.5f?a:b;
    if(a.size()!=b.size())return a;
    std::vector<float> out(a.size());
    const std::vector<float>* p0=&a;const std::vector<float>* p3=&b;
    if(spline){
        if(lo>0 && keys[lo-1]->values.size()==a.size())p0=&keys[lo-1]->values;
        if(hi+1<keys.size() && keys[hi+1]->values.size()==a.size())p3=&keys[hi+1]->values;
    }
    for(std::size_t i=0;i<a.size();++i){
        if(is_vertices && i>=2 && (i-2)%9==8){ // 頂點色
            if(flags&0x40U){
                const auto ca=color_from(std::bit_cast<std::uint32_t>(a[i])),cb=color_from(std::bit_cast<std::uint32_t>(b[i]));
                out[i]=std::bit_cast<float>(rm_color(ca.r+(cb.r-ca.r)*t,ca.g+(cb.g-ca.g)*t,ca.b+(cb.b-ca.b)*t,ca.a+(cb.a-ca.a)*t));
            }else out[i]=a[i];
            continue;
        }
        if(spline){
            const float q0=(*p0)[i],q1=a[i],q2=b[i],q3=(*p3)[i],t2=t*t,t3=t2*t;
            out[i]=0.5f*(2*q1+(-q0+q2)*t+(2*q0-5*q1+4*q2-q3)*t2+(-q0+3*q1-3*q2+q3)*t3);
        }else out[i]=a[i]+(b[i]-a[i])*t;
    }
    if(is_vertices && (flags&0x80U))
        for(std::size_t v=2;v+9<=out.size();v+=9){auto n=vec(out[v+3],out[v+4],out[v+5]);if(rm_length(n)>0){n=rm_unit(n);out[v+3]=n.x;out[v+4]=n.y;out[v+5]=n.z;}}
    return out;
}
std::uint32_t pack(const std::vector<float>& v){return v.size()>=4?rm_color(v[0],v[1],v[2],v[3]):0U;}
// 把插值結果套用到目標物件。
void apply_values(Ctx& c,Object& target,const std::string& method,std::uint64_t integer,const std::vector<float>& v){
    const auto ref=[&]()->std::shared_ptr<Frame>{return integer?frame_at(c,integer):nullptr;};
    switch(target.kind){
    case Kind::Frame:{
        auto& f=static_cast<Frame&>(target);const auto r=ref();
        if(method=="SetPosition" && v.size()>=3)set_position(f,r.get(),vec(v[0],v[1],v[2]));
        else if(method=="SetOrientation" && v.size()>=6)set_orientation(f,r.get(),vec(v[0],v[1],v[2]),vec(v[3],v[4],v[5]));
        else if(method=="SetQuaternion" && v.size()>=4){Quat q;q.s=v[0];q.v=vec(v[1],v[2],v[3]);const float n=std::sqrt(q.s*q.s+rm_dot(q.v,q.v));if(n>0){q.s/=n;q.v=rm_scale(q.v,1/n);}set_quaternion(f,r.get(),q);}
        else if(method=="SetVelocity" && v.size()>=4){f.velocity=vec(v[0],v[1],v[2]);f.velocity_with_rotation=v[3]>=0.5f;f.velocity_reference=r;}
        else if(method=="SetColor")f.color=pack(v);
        else if(method=="SetSceneBackground")f.background=pack(v);
        else if(method=="SetSceneFogColor")f.fog_color=color_from(pack(v));
        else if(method=="SetSceneFogParams" && v.size()>=3){f.fog_start=v[0];f.fog_end=v[1];f.fog_density=v[2];}
        f.touch();break;
    }
    case Kind::Mesh:{
        auto& mesh=static_cast<Mesh&>(target);
        auto* g=group_at(mesh,integer);if(!g)break;
        if(method=="SetGroupColor")g->color=color_from(pack(v));
        else if(method=="SetVertices" && v.size()>=2){
            const auto index=static_cast<std::size_t>(v[0]),count=static_cast<std::size_t>(v[1]);
            if(index+count<=g->vertex_count && v.size()>=2+count*9)std::copy_n(v.begin()+2,count*9,g->vertices.begin()+static_cast<std::ptrdiff_t>(index*9));
        }
        mesh.touch();break;
    }
    case Kind::Light:{
        auto& l=static_cast<Light&>(target);const float x=v.empty()?0:v[0];
        if(method=="SetColor")l.color=color_from(pack(v));
        else if(method=="SetRange")l.range=x;else if(method=="SetUmbra")l.umbra=x;else if(method=="SetPenumbra")l.penumbra=x;
        else if(method=="SetConstantAttenuation")l.constant=x;else if(method=="SetLinearAttenuation")l.linear=x;else if(method=="SetQuadraticAttenuation")l.quadratic=x;
        l.touch();break;
    }
    case Kind::Material:{
        auto& mat=static_cast<Material&>(target);
        if(method=="SetPower" && !v.empty())mat.power=v[0];
        else if(v.size()>=3){
            const Color col{v[0],v[1],v[2],1};
            if(method=="SetSpecular")mat.specular=col;else if(method=="SetEmissive")mat.emissive=col;else if(method=="SetAmbient"){mat.ambient=col;mat.has_ambient=true;}
        }
        mat.touch();break;
    }
    case Kind::Texture:{
        auto& t=static_cast<Texture&>(target);
        if(method=="SetDecalSize" && v.size()>=2){t.decal_width=v[0];t.decal_height=v[1];}
        else if(method=="SetDecalOrigin" && v.size()>=2){t.decal_origin_x=std::lround(v[0]);t.decal_origin_y=std::lround(v[1]);}
        else if(method=="SetDecalTransparentColor")t.transparent_color=pack(v);
        t.touch();break;
    }
    case Kind::Viewport:{
        auto& vp=static_cast<Viewport&>(target);const float x=v.empty()?0:v[0];
        if(method=="SetFront")vp.front=x;else if(method=="SetBack")vp.back=x;else if(method=="SetField")vp.field=x;
        else if(method=="SetPlane" && v.size()>=4){vp.left=v[0];vp.right=v[1];vp.bottom=v[2];vp.top=v[3];vp.plane_set=true;}
        vp.touch();break;
    }
    default:break;
    }
}
void interpolate_into(Ctx& c,const Interpolator& in,Object& target,float index,std::uint32_t flags){
    if(!(flags&(0x0004U|0x0008U|0x0100U)))flags|=0x0004U;
    std::map<std::pair<std::string,std::uint64_t>,std::vector<const Interpolator::Key*>> groups;
    for(const auto& k:in.keys)groups[{k.method,k.integer}].push_back(&k);
    for(const auto& [id,keys]:groups){
        const auto values=interpolate_values(keys,index,flags,id.first=="SetVertices");
        apply_values(c,target,id.first,id.second,values);
    }
}
std::optional<std::uint64_t> interpolator_method(Ctx& c){
    if(c.self->kind!=Kind::Interpolator)return std::nullopt;
    auto& in=static_cast<Interpolator&>(*c.self);
    const auto m=c.method;
    const auto target_arg=[&](std::uint64_t p){
        const auto r=ref_of(c,p);
        need(r.object!=nullptr && r.object->kind==in.target,err_badobject);
        return r.object;
    };
    if(m=="AttachObject"){
        const auto o=target_arg(c.arg(1));
        for(const auto& a:in.attached)if(a.object==o)return ok;
        in.attached.push_back({o,0});sync(c,in);return ok;
    }
    if(m=="DetachObject"){
        const auto o=target_arg(c.arg(1));
        const auto it=std::find_if(in.attached.begin(),in.attached.end(),[&](const Ref& r){return r.object==o;});
        need(it!=in.attached.end(),err_badvalue);
        in.attached.erase(it);sync(c,in);return ok;
    }
    if(m=="GetAttachedObjects"){
        need(c.arg(1)!=0,err_badvalue);
        c.put(c.arg(1),make_array(c,Kind::ObjectArray,in.attached,root_of(c,in)));return ok;
    }
    if(m=="SetIndex"){in.index=c.f(1);return ok;}
    if(m=="GetIndex"){c.float_return=in.index;return 0;}
    if(m=="Interpolate"){
        const auto flags=c.u(3);
        if(c.arg(2)){const auto o=target_arg(c.arg(2));interpolate_into(c,in,*o,c.f(1),flags);sync(c,*o);return ok;}
        const auto attached=in.attached;
        for(const auto& a:attached)if(a.object){interpolate_into(c,in,*a.object,c.f(1),flags);sync(c,*a.object);}
        return ok;
    }
    return std::nullopt;
}
}
}
