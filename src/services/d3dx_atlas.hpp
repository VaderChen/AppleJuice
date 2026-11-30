#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>
namespace x64arm::d3dx_atlas {
using Progress=std::function<std::uint32_t(float)>;
struct SignalSample {
    std::array<float,2> uv{};
    std::uint32_t face{};
    std::span<float> values{};
};
using SignalEvaluator=std::function<std::uint32_t(SignalSample)>;
enum class Mode { Create, Partition, Pack, VertexSignal, TexelSignal, Texture, ProceduralSignal };
struct Request {
    Mode mode{Mode::Create};
    unsigned charts{},width{},height{},options{},dimension{},components{},stride{};
    float stretch{},gutter{},frequency{},max_uv_distance{};
    std::vector<std::array<float,3>> positions;
    std::vector<std::array<float,2>> texcoords;
    std::vector<std::uint32_t> indices,adjacency,false_edges;
    std::vector<float> imt,signal;
};
struct Result {
    std::vector<std::array<float,2>> uv;
    std::vector<std::uint32_t> indices,partitions,remap,adjacency;
    std::vector<float> imt;
    float stretch{};std::uint32_t charts{};
};
std::uint32_t run(const Request&,const Progress&,Result&,const SignalEvaluator& = {});
}
