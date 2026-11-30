        const bool fill_shader=symbol=="D3DXFillTextureTX" || symbol=="D3DXFillCubeTextureTX" || symbol=="D3DXFillVolumeTextureTX";
        if(fill_shader || symbol=="D3DXFillTexture" || symbol=="D3DXFillCubeTexture" || symbol=="D3DXFillVolumeTexture" || symbol=="D3DXSHProjectCubeMap"){
            texture_handled=true;mesh_handled=true;
            if(symbol=="D3DXSHProjectCubeMap"){
                const unsigned order=u(0);require(order>=2 && order<=6 && arg(2) && arg(3) && arg(4));auto texture=get(arg(1),Kind::CubeTexture);
                ShCubeProjection projection(order,ShCubeProjection::Weighting::TexelSolidAngle);
                for(unsigned face=0;face<6;++face){
                    auto surface=get(texture->subresources.at(face*texture->levels),Kind::Surface);
                    require(!surface->mapped);
                    read_surface(*surface);
                    projection.add_face(face,texture->width,native_format(surface->format),surface->pixels);
                }
                const auto rgb=projection.coefficients();
                for(unsigned c=0;c<3;++c){const auto& coefficients=rgb[c];memory.write(GuestAddress{arg(c+2)},std::span(reinterpret_cast<const std::uint8_t*>(coefficients.data()),order*order*4));
                    if(std::getenv("X64ARM_TRACE_D3DX_SH")){std::fprintf(stderr,"[d3dx9 sh] order=%u channel=%u",order,c);for(unsigned i=0;i<order*order;++i)std::fprintf(stderr," %.9g",double(coefficients[i]));std::fprintf(stderr,"\n");}}
            }else{
                // 平面、立方與體積貼圖共用同一批次回呼狀態機；LPD3DXFILL2D／3D 的參數均為 (VECTOR4*, 座標*, texel 大小*, pData)。
                const bool cube=symbol.starts_with("D3DXFillCubeTexture"),volume=symbol.starts_with("D3DXFillVolumeTexture");const auto part=volume?Kind::Volume:Kind::Surface;auto texture=get(arg(0),cube?Kind::CubeTexture:volume?Kind::VolumeTexture:Kind::Texture);require(arg(1));
                const auto coordinates=[&](unsigned pixel,unsigned width,unsigned height,unsigned depth,unsigned face){
                    const float dx=1.0F/static_cast<float>(width),dy=1.0F/static_cast<float>(height),dz=1.0F/static_cast<float>(depth);
                    const float x=(static_cast<float>(pixel%width)+.5F)*dx,y=(static_cast<float>(pixel/width%height)+.5F)*dy,z=(static_cast<float>(pixel/(width*height))+.5F)*dz;Vector position=cube?d3dx_cube_direction(face,2*x-1,2*y-1):Vector{x,y,volume?z:0,0};Vector size=cube?Vector{2*dx,2*dy,2*dx,0}:Vector{dx,dy,volume?dz:0,0};if(cube)size[face/2]=0;
                    return std::pair{position,size};
                };
                const auto commit=[&](Object& surface,std::span<const std::uint8_t> rgba){
                    const auto depth=std::max(1U,surface.depth);
                    surface.pixels=texture_image::transform(rgba,2,{surface.width,surface.height,depth},
                        {0,0,0,surface.width,surface.height,depth},native_format(surface.format),{surface.width,surface.height,depth},1);
                    write_surface(surface);
                };
                if(fill_shader){
                    auto shader=get(arg(1),Kind::TextureShader);
                    const auto& program=*shader->texture_shader;
                    auto regs=program.registers();
                    auto buffer=get(shader->helper_refs[1],Kind::Blob);
                    const auto constants=buffer->mapped?read(buffer->mapped,buffer->pixels.size()):buffer->pixels;
                    if(regs[2].size()<constants.size()/4)regs[2].resize(constants.size()/4);
                    for(unsigned i=0;i<constants.size()/4;++i)regs[2][i]=real(word(constants,i*4));
                    for(unsigned i=0;i<texture->subresources.size();++i){
                        auto surface=get(texture->subresources[i],part);
                        require(!surface->mapped);
                        const unsigned depth=std::max(1U,surface->depth);
                        const size_t count=size_t(surface->width)*surface->height*depth;
                        require(count<=UINT32_MAX && count<=SIZE_MAX/16,out_of_memory);
                        std::vector<std::uint8_t> rgba(count*16);
                        for(size_t pixel=0;pixel<count;++pixel){
                            const auto [position,size]=coordinates(static_cast<unsigned>(pixel),surface->width,surface->height,depth,i/texture->levels);
                            const auto color=program.texel(regs,position,size);
                            std::memcpy(rgba.data()+pixel*16,color.data(),16);
                        }
                        commit(*surface,rgba);
                    }
                }else{
                    D3DXFillOperation* operation=nullptr;for(auto& [id,item]:bridge.fill_operations){(void)id;if(item.thread==threads_.current && item.stack==state.reg(Gpr::Rsp) && item.service.symbol==service.symbol){operation=&item;break;}}
                    if(!operation){D3DXFillOperation next;next.id=++bridge.next_atlas_operation;next.thread=threads_.current;next.stack=state.reg(Gpr::Rsp);next.service=service;operation=&bridge.fill_operations.emplace(next.id,std::move(next)).first->second;operation->temporary=allocate_heap(memory,128*48);require(operation->temporary,out_of_memory);}
                    auto& work=*operation;auto surface=get(texture->subresources.at(work.subresource),part);require(!surface->mapped);const auto count=surface->width*surface->height*std::max(1U,surface->depth);
                    if(work.pixels.empty())work.pixels.resize(std::size_t(count)*16);
                    if(work.returned){for(unsigned n=0;n<work.batch;++n)memory.read(GuestAddress{work.temporary+n*48},std::span(work.pixels).subspan(std::size_t(work.index+n)*16,16));work.index+=work.batch;work.returned=false;}
                    if(work.index==count){commit(*surface,work.pixels);work.pixels.clear();work.index=0;++work.subresource;}
                    if(work.subresource<texture->subresources.size()){
                        surface=get(texture->subresources.at(work.subresource),part);require(!surface->mapped);const auto width=surface->width,height=surface->height,depth=std::max(1U,surface->depth),face=work.subresource/texture->levels;
                        work.batch=std::min(128U,width*height*depth-work.index);std::vector<GuestCallback> callbacks;callbacks.reserve(work.batch);
                        for(unsigned n=0;n<work.batch;++n){const auto pixel=work.index+n;const auto [position,size]=coordinates(pixel,width,height,depth,face);
                            std::array<float,12> data{};std::copy_n(position.begin(),3,data.begin()+4);std::copy_n(size.begin(),3,data.begin()+8);const auto at=work.temporary+n*48;memory.write(GuestAddress{at},std::span(reinterpret_cast<const std::uint8_t*>(data.data()),48));callbacks.push_back({arg(1),{at,at+16,at+32,arg(2)}});}
                        start_callbacks(state,memory,std::move(callbacks),Continuation::D3DXProgressOperation,work.id);return std::nullopt;
                    }
                }
            }
        }
