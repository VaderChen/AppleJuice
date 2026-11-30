#include "d3dx_atlas.hpp"
#include <UVAtlas.h>
#include <cmath>
#include <cstring>
#include <limits>
namespace x64arm::d3dx_atlas {
std::uint32_t run(const Request& in,const Progress& callback,Result& out,const SignalEvaluator& evaluate){
    std::vector<DirectX::XMFLOAT3> positions;positions.reserve(in.positions.size());
    for(const auto& p:in.positions)positions.emplace_back(p[0],p[1],p[2]);
    std::vector<DirectX::XMFLOAT2> texcoords;texcoords.reserve(in.texcoords.size());
    for(const auto& p:in.texcoords)texcoords.emplace_back(p[0],p[1]);
    const auto progress=[&](float value)->HRESULT{return static_cast<HRESULT>(callback(value));};
    HRESULT hr=E_INVALIDARG;const auto faces=in.indices.size()/3;
    if(in.mode==Mode::Create || in.mode==Mode::Partition || in.mode==Mode::Pack){
        std::vector<DirectX::UVAtlasVertex> vertices;
        std::vector<std::uint8_t> indices;
        if(in.mode==Mode::Pack){
            if(texcoords.size()!=positions.size() || in.adjacency.size()!=in.indices.size())return static_cast<std::uint32_t>(E_INVALIDARG);
            vertices.reserve(positions.size());
            for(std::size_t i=0;i<positions.size();++i)vertices.push_back({positions[i],texcoords[i]});
            indices.resize(in.indices.size()*sizeof(std::uint32_t));
            if(!indices.empty())std::memcpy(indices.data(),in.indices.data(),indices.size());
            hr=DirectX::UVAtlasPack(vertices,indices,DXGI_FORMAT_R32_UINT,in.width,in.height,in.gutter,
                                    in.adjacency,progress,in.frequency);
        }else{
            std::size_t charts=0;
            const auto* edges=in.false_edges.empty()?nullptr:in.false_edges.data();
            const auto* imt=in.imt.empty()?nullptr:in.imt.data();
            const auto options=static_cast<DirectX::UVATLAS>(in.options);
            if(in.mode==Mode::Partition){
                hr=DirectX::UVAtlasPartition(positions.data(),positions.size(),in.indices.data(),DXGI_FORMAT_R32_UINT,
                    faces,in.charts,in.stretch,in.adjacency.data(),edges,imt,progress,in.frequency,options,
                    vertices,indices,&out.partitions,&out.remap,out.adjacency,&out.stretch,&charts);
            }else{
                hr=DirectX::UVAtlasCreate(positions.data(),positions.size(),in.indices.data(),DXGI_FORMAT_R32_UINT,
                    faces,in.charts,in.stretch,in.width,in.height,in.gutter,in.adjacency.data(),edges,imt,
                    progress,in.frequency,options,vertices,indices,&out.partitions,&out.remap,&out.stretch,&charts);
            }
            if(charts>UINT32_MAX)return 0x8007000eU;
            out.charts=static_cast<std::uint32_t>(charts);
            if(FAILED(hr) && in.charts && charts>in.charts)return 0x8876086cU; // D3DERR_INVALIDCALL
            if(SUCCEEDED(hr) && !indices.empty()){
                out.indices.resize(indices.size()/sizeof(std::uint32_t));
                std::memcpy(out.indices.data(),indices.data(),indices.size());
            }
        }
        if(SUCCEEDED(hr)){
            out.uv.reserve(vertices.size());
            for(const auto& vertex:vertices)out.uv.push_back({vertex.uv.x,vertex.uv.y});
        }
    }else{
        out.imt.resize(faces*3);
        if(in.mode==Mode::VertexSignal)hr=DirectX::UVAtlasComputeIMTFromPerVertexSignal(positions.data(),positions.size(),in.indices.data(),DXGI_FORMAT_R32_UINT,faces,in.signal.data(),in.dimension,in.stride,progress,out.imt.data());
        else if(in.mode==Mode::TexelSignal)hr=DirectX::UVAtlasComputeIMTFromPerTexelSignal(positions.data(),texcoords.data(),positions.size(),in.indices.data(),DXGI_FORMAT_R32_UINT,faces,in.signal.data(),in.width,in.height,in.dimension,in.components,static_cast<DirectX::UVATLAS_IMT>(in.options),progress,out.imt.data());
        else if(in.mode==Mode::ProceduralSignal){
            if(!evaluate || texcoords.size()!=positions.size())return static_cast<std::uint32_t>(E_INVALIDARG);
            const auto sample=[&](const DirectX::XMFLOAT2* uv,std::size_t face,std::size_t dimension,void*,float* values){
                std::array<float,2> coord{uv->x,uv->y};
                for(unsigned axis=0;axis<2;++axis)
                    if(in.options&(1U<<axis))coord[axis]-=std::floor(coord[axis]);
                return static_cast<HRESULT>(evaluate({coord,static_cast<std::uint32_t>(face),{values,dimension}}));
            };
            hr=DirectX::UVAtlasComputeIMTFromSignal(positions.data(),texcoords.data(),positions.size(),in.indices.data(),
                DXGI_FORMAT_R32_UINT,faces,in.dimension,in.max_uv_distance,sample,nullptr,progress,out.imt.data());
        }
        else if(in.mode==Mode::Texture)hr=DirectX::UVAtlasComputeIMTFromTexture(positions.data(),texcoords.data(),positions.size(),in.indices.data(),DXGI_FORMAT_R32_UINT,faces,in.signal.data(),in.width,in.height,static_cast<DirectX::UVATLAS_IMT>(in.options),progress,out.imt.data());
    }
    return static_cast<std::uint32_t>(hr);
}
}
