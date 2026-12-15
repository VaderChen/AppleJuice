#pragma once
// HLSL 著色器函式庫（D3DCompile 的 lib_* 目標）與 D3D11 著色器連結（D3DLoadModule、ID3D11Linker、
// ID3D11FunctionLinkingGraph）。以原始碼層級連結：函式庫容器保存前處理後的 HLSL，連結時依模組實例的
// 命名空間與重新繫結產生單一 HLSL，再經既有 HLSL 編譯後端（vkd3d）產生 DXBC。
#include "hlsl_include.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace x64arm::hlsl_library {
constexpr std::uint32_t tag=0x42494c58; // XLIB：版本、編譯旗標、目標與前處理後原始碼
enum class Space : unsigned {CBuffer=0,Resource=1,Sampler=2,Uav=3};
struct Library; // 解析後的函式庫（不透明）

bool is_library_profile(std::string_view profile);
// D3DCompile 以 lib_* 目標編譯：前處理、解析、以實際著色器階段驗證，輸出含 XLIB 區塊的 DXBC 容器。
GraphicsCompilation compile_library(std::span<const std::uint8_t> source,const std::string& name,const std::string& profile,
    const std::vector<std::pair<std::string,std::string>>& macros,std::uint32_t flags,const HlslIncludeLoader& loader);
// D3DLoadModule：載入 compile_library 產生的容器；格式不符擲出 std::invalid_argument。
std::shared_ptr<const Library> load(std::span<const std::uint8_t> container);

// ID3D11ModuleInstance：來源槽到目的槽的重新繫結。
struct Rebind {Space from{},to{};std::uint32_t src{},dst{},count{1},offset{};};
struct Graph;
struct Instance {
    std::shared_ptr<const Library> library; // ID3D11Module::CreateInstance
    std::shared_ptr<const Graph> graph;     // ID3D11FunctionLinkingGraph::CreateModuleInstance
    std::string name_space;
    std::vector<Rebind> rebinds;
};
// 回傳 HRESULT：S_OK；來源槽沒有任何宣告時 S_FALSE；參數不合法時 E_FAIL。
std::uint32_t bind(Instance&,Space from,Space to,std::uint32_t src,std::uint32_t dst,std::uint32_t count,std::uint32_t offset);
std::uint32_t bind_name(Instance&,Space from,Space to,std::string_view name,std::uint32_t dst,std::uint32_t count,std::uint32_t offset);

// 函式連結圖：節點依建立順序執行；輸入節點必須最先、輸出節點最後，值只能往後傳。
struct SignatureEntry {std::string name,semantic;std::uint32_t type{},type_class{},rows{},columns{},interpolation{},flags{};};
struct GraphParameter {std::string type,canonical,array;std::vector<std::string> modifiers;bool in{},out{};unsigned components{};};
struct GraphNode {
    enum class Kind {Input,Output,Call} kind{};
    std::vector<GraphParameter> parameters; // 輸入／輸出節點：簽章各項；呼叫節點：函式參數
    std::vector<std::string> semantics;      // 輸入／輸出節點
    std::vector<std::uint32_t> interpolation;
    GraphParameter result;bool has_result{}; // 呼叫節點的回傳值
    std::string name_space,function;
    std::shared_ptr<const Library> module;
    std::string signature; // 呼叫節點：與函式庫無關的簽章（struct 展開成員），連結時核對定義
};
struct GraphPass {std::size_t src{},dst{};int src_index{},dst_index{};std::string src_swizzle,dst_swizzle;};
struct Graph {std::vector<GraphNode> nodes;std::vector<GraphPass> passes;bool has_input{},has_output{};};
// 各操作成功時回傳空字串，否則回傳錯誤訊息（呼叫端轉成 E_INVALIDARG 並保留給 GetLastError）。
std::string graph_signature(Graph&,bool output,const std::vector<SignatureEntry>&,std::size_t& node);
std::string graph_call(Graph&,std::string name_space,const std::shared_ptr<const Library>&,const std::string& function,std::size_t& node);
std::string graph_pass(Graph&,const GraphPass&);
std::string graph_validate(const Graph&);
// GenerateHlsl：被呼叫的函式只輸出原型宣告。
std::string generate_hlsl(const Graph&);

struct LinkRequest {
    std::shared_ptr<const Instance> entry;
    std::string entry_name,target;
    std::vector<std::shared_ptr<const Instance>> libraries; // UseLibrary 的順序
    std::vector<std::pair<std::uint32_t,std::uint32_t>> clip_planes; // AddClipPlaneFromCBuffer（槽、16 位元組項目）
};
GraphicsCompilation link(const LinkRequest&);
}
