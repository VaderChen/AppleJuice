                    // IDirect3DDevice9::ProcessVertices(SrcStartIndex, DestIndex, VertexCount, pDestBuffer, pVertexDecl, Flags)：以固定管線處理串流 0 的
                    // FVF 頂點：頂點混合、世界／檢視／投影轉換與視埠映射成 XYZRHW，光照（LIGHTING）與頂點霧（霧化係數寫入 specular 的 alpha），
                    // 結果依目的緩衝的 FVF（或由 FVF 建立的 pVertexDecl）交錯寫入。D3DPV_DONOTCOPYDATA 時只寫入計算出的欄位；否則未受處理影響的
                    // 欄位（點大小、未光照的顏色、貼圖座標）從來源複製。D3D8 的 ProcessVertices 轉換後同樣走這裡（pVertexDecl 為 NULL）。
                    // 已知限制：頂點著色器與非 FVF 的頂點宣告回 D3DERR_INVALIDCALL；不產生裁切旗標，不套用貼圖座標產生與貼圖轉換。
                    const auto first=u(1),destination_index=u(2),vertex_count=u(3),process_flags=u(6);
                    auto destination=get(arg(4),Kind::VertexBuffer);require(destination->parent==object.root && !destination->mapped && vertex_count);
                    // Flags：D3DPV_DONOTCOPYDATA 可與 D3DLOCK_NOSYSLOCK／NOOVERWRITE／DISCARD／NO_DIRTY_UPDATE 組合（與緩衝 Lock 相同，後兩者限動態緩衝）。
                    require(!(process_flags&~0xb801U) && (!(process_flags&0x3000U) || (destination->usage&0x200U)));
                    std::uint32_t output_fvf=destination->fvf;
                    if(arg(5)){auto output_declaration=get(arg(5),Kind::VertexDeclaration);require(output_declaration->parent==object.root);output_fvf=output_declaration->fvf;}
                    const auto source_fvf=object.fvf;require(!object.shaders[0] && source_fvf && output_fvf);
                    // FVF 版面：位置（XYZ、XYZRHW、XYZB1～5）、法線、點大小、漫射、鏡面，以及各組貼圖座標（D3DFVF_TEXCOORDSIZEn：2、3、4 或 1 個浮點數）。
                    struct FvfLayout {unsigned position_format{},betas{},normal{},point_size{},diffuse{},specular{},size{},textures{};std::array<unsigned,8> texture_offsets{},texture_bytes{};};
                    const auto layout_of=[](std::uint32_t fvf)->std::optional<FvfLayout>{
                        FvfLayout layout;layout.position_format=fvf&0x400eU;
                        if(layout.position_format==2)layout.normal=12;
                        else if(layout.position_format==4)layout.normal=16;
                        else if(layout.position_format>=6 && layout.position_format<=14){layout.betas=(layout.position_format-4)/2;layout.normal=12+layout.betas*4;}
                        else return std::nullopt;
                        layout.point_size=layout.normal+((fvf&0x10)?12U:0U);layout.diffuse=layout.point_size+((fvf&0x20)?4U:0U);
                        layout.specular=layout.diffuse+((fvf&0x40)?4U:0U);layout.size=layout.specular+((fvf&0x80)?4U:0U);
                        layout.textures=(fvf>>8)&15U;if(layout.textures>8)return std::nullopt;
                        for(unsigned i=0;i<layout.textures;++i){const auto code=(fvf>>(16+2*i))&3U;layout.texture_offsets[i]=layout.size;layout.texture_bytes[i]=(code==0?2U:code==1?3U:code==2?4U:1U)*4U;layout.size+=layout.texture_bytes[i];}
                        return layout;};
                    const auto source_layout=layout_of(source_fvf),output_layout=layout_of(output_fvf);
                    require(source_layout && output_layout && output_layout->position_format==4 && !(output_fvf&0x10U)); // 輸出一律為已轉換頂點（XYZRHW 不可帶法線）
                    const auto& in=*source_layout;const auto& out=*output_layout;
                    auto buffer=get(object.vertex_buffer,Kind::VertexBuffer);const auto stride=object.stream_stride;require(!buffer->mapped && stride>=in.size);
                    const auto source_at=object.stream_offset+std::uint64_t{first}*stride,extent=std::uint64_t{vertex_count-1}*stride+in.size;
                    require(source_at<=buffer->pixels.size() && extent<=buffer->pixels.size()-source_at);
                    const std::vector<std::uint8_t> bytes(buffer->pixels.begin()+static_cast<std::ptrdiff_t>(source_at),buffer->pixels.begin()+static_cast<std::ptrdiff_t>(source_at+extent));
                    const auto output_at=std::uint64_t{destination_index}*out.size,output_extent=std::uint64_t{vertex_count}*out.size;
                    require(output_at<=destination->pixels.size() && output_extent<=destination->pixels.size()-output_at);
                    // 頂點混合與繪製路徑相同（d3d9_vertex_blend.inc）：混合矩陣為世界矩陣，之後只再乘檢視與投影。
                    const bool rhw=in.position_format==4;const unsigned betas=in.betas;
                    const bool vertex_blending=!rhw && object.render.at(151)!=0,blend_indexed=vertex_blending && object.render.at(167)!=0;const unsigned blend_weights=object.render.at(151)==256?0:object.render.at(151);
                    const bool fvf_indices=(source_fvf&0x9000)!=0;require(!vertex_blending || (blend_weights<=3 && betas>=blend_weights+(blend_indexed?1U:0U) && (!blend_indexed || fvf_indices)));
                    const auto& v=object.viewport;const auto& view=object.transforms.at(2);const auto& projection=object.transforms.at(3);
                    const auto world=vertex_blending?identity():object.transforms.at(256);
                    const bool lighting=!rhw && object.render.at(137)!=0,copy=!(process_flags&1U);
                    // 頂點霧：FOGENABLE 且 FOGTABLEMODE 為 NONE 時依 FOGVERTEXMODE（EXP、EXP2、LINEAR）計算；RANGEFOGENABLE 改用視點距離。
                    const auto fog_mode=!rhw && object.render.at(28) && !object.render.at(35)?object.render.at(140):0U;
                    const bool range_fog=object.render.contains(48) && object.render.at(48)!=0;
                    const auto pack=[](const Vector& c){const auto channel=[&](unsigned i){return static_cast<std::uint32_t>(std::lround(std::clamp(c[i],0.F,1.F)*255.F));};return (channel(3)<<24)|(channel(0)<<16)|(channel(1)<<8)|channel(2);};
                    auto& target=destination->pixels;const auto put32=[&](std::size_t at,std::uint32_t value){std::memcpy(target.data()+at,&value,4);};
                    for(std::uint32_t i=0;i<vertex_count;++i){
                        const std::size_t at=std::size_t{i}*stride,written=static_cast<std::size_t>(output_at)+std::size_t{i}*out.size;
                        Vector position{real(word(bytes,at)),real(word(bytes,at+4)),real(word(bytes,at+8)),1};
                        Vector normal{};if(source_fvf&0x10)for(unsigned c=0;c<3;++c)normal[c]=real(word(bytes,at+in.normal+c*4));
#include "d3d9_vertex_blend.inc"
                        Vector diffuse=(source_fvf&0x40)?color(word(bytes,at+in.diffuse)):Vector{1,1,1,1},specular=(source_fvf&0x80)?color(word(bytes,at+in.specular)):Vector{};
                        if(lighting){const auto lit=lit_colors(object,position,normal,diffuse,specular,(source_fvf&0x40)!=0,(source_fvf&0x80)!=0,vertex_blending);diffuse=lit.first;specular=lit.second;}
                        float x=position[0],y=position[1],z=position[2],reciprocal=rhw?real(word(bytes,at+12)):1.F,fog=1.F;
                        if(!rhw){
                            const auto eye=transform(transform(position,world),view);const auto clip=transform(eye,projection);reciprocal=clip[3]!=0?1/clip[3]:0.F;
                            x=static_cast<float>(v[0])+(1+clip[0]*reciprocal)*static_cast<float>(v[2])*.5F;
                            y=static_cast<float>(v[1])+(1-clip[1]*reciprocal)*static_cast<float>(v[3])*.5F;
                            z=real(v[4])+clip[2]*reciprocal*(real(v[5])-real(v[4]));
                            if(fog_mode){
                                const auto distance=range_fog?std::sqrt(eye[0]*eye[0]+eye[1]*eye[1]+eye[2]*eye[2]):std::fabs(eye[2]);
                                const auto density=real(object.render.at(38)),start=real(object.render.at(36)),end=real(object.render.at(37));
                                fog=fog_mode==1?std::exp(-distance*density):fog_mode==2?std::exp(-(distance*density)*(distance*density)):end!=start?(end-distance)/(end-start):1.F;
                                fog=std::clamp(fog,0.F,1.F);specular[3]=fog;
                            }
                        }
                        put32(written,bits(x));put32(written+4,bits(y));put32(written+8,bits(z));put32(written+12,bits(reciprocal));
                        if(copy && (output_fvf&0x20) && (source_fvf&0x20))std::memcpy(target.data()+written+out.point_size,bytes.data()+at+in.point_size,4);
                        if((output_fvf&0x40) && (lighting || copy))put32(written+out.diffuse,pack(diffuse));
                        if(output_fvf&0x80){
                            if(lighting || copy)put32(written+out.specular,pack(specular));
                            else if(fog_mode)target[written+out.specular+3]=static_cast<std::uint8_t>(std::lround(fog*255.F)); // 只寫入計算出的霧化係數
                        }
                        if(copy)for(unsigned k=0;k<std::min(in.textures,out.textures);++k)
                            std::memcpy(target.data()+written+out.texture_offsets[k],bytes.data()+at+in.texture_offsets[k],std::min(in.texture_bytes[k],out.texture_bytes[k]));
                    }
                    // 與 Unlock 相同的緩衝契約：常駐鎖定緩衝同步新內容，下一次繪製依上傳範圍改建 GPU 緩衝。
                    if(destination->lock_shadow)memory.write(GuestAddress{destination->lock_shadow+output_at},std::span<const std::uint8_t>(target).subspan(static_cast<std::size_t>(output_at),static_cast<std::size_t>(output_extent)));
                    if(destination->shadow_buffer){
                        ++destination->content_generation;destination->upload_begin=std::min(destination->upload_begin,static_cast<std::uint32_t>(output_at));
                        destination->upload_end=std::max(destination->upload_end,static_cast<std::uint32_t>(output_at+output_extent));destination->upload_rename=true;
                    }
