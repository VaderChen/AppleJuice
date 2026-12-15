// d3dcompiler_47.dll 的著色器連結：D3DLoadModule、D3DCreateLinker、D3DCreateFunctionLinkingGraph，以及
// ID3D11Module、ID3D11ModuleInstance、ID3D11Linker、ID3D11LinkingNode、ID3D11FunctionLinkingGraph 與傳回的 ID3DBlob。
// - 每個物件是一個只含 vtable 指標的客體區塊；宿主保存模組（解析後的函式庫）、實例（命名空間與重新繫結）、連結器
//   （UseLibrary 的實例與裁切平面）與函式連結圖。連結器與圖節點持有宿主資料的共用參考，客體釋放實例後仍可連結。
// - D3DLoadModule 只接受本引擎 D3DCompile 以 lib_* 目標產生的容器（XLIB 區塊）；連結以原始碼層級產生 HLSL，
//   經既有 HLSL 後端編譯成 DXBC，語義與限制見 hlsl_library.hpp／.cpp。
// - 錯誤：參數不合法 E_INVALIDARG；函式連結圖操作失敗 E_INVALIDARG 並保留訊息給 GetLastError；連結或
//   CreateModuleInstance 失敗 E_FAIL，訊息寫入錯誤 blob；Bind* 依文件傳回 S_OK／S_FALSE（來源槽沒有宣告）／E_FAIL。
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_runtime.hpp"
#include "hlsl_library.hpp"
#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace x64arm {
namespace {
using Guid=std::array<std::uint8_t,16>;
constexpr Guid make_guid(std::uint32_t a,std::uint16_t b,std::uint16_t c,std::array<std::uint8_t,8> d){
    return {static_cast<std::uint8_t>(a),static_cast<std::uint8_t>(a>>8),static_cast<std::uint8_t>(a>>16),static_cast<std::uint8_t>(a>>24),
        static_cast<std::uint8_t>(b),static_cast<std::uint8_t>(b>>8),static_cast<std::uint8_t>(c),static_cast<std::uint8_t>(c>>8),
        d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7]};
}
constexpr Guid iid_unknown=make_guid(0,0,0,{0xc0,0,0,0,0,0,0,0x46});
constexpr std::array<Guid,6> iids{
    make_guid(0xcac701ee,0x80fc,0x4122,{0x82,0x42,0x10,0xb3,0x9c,0x8c,0xec,0x34}), // ID3D11Module
    make_guid(0x469e07f7,0x045a,0x48d5,{0xaa,0x12,0x68,0xa4,0x78,0xcd,0xf7,0x5d}), // ID3D11ModuleInstance
    make_guid(0x59a6cd0e,0xe10d,0x4c1f,{0x88,0xc0,0x63,0xab,0xa1,0xda,0xf3,0x0e}), // ID3D11Linker
    make_guid(0xd80dd70c,0x8d2f,0x4751,{0x94,0xa1,0x03,0xc7,0x9b,0x35,0x56,0xdb}), // ID3D11LinkingNode
    make_guid(0x54133220,0x1ce8,0x43d3,{0x82,0x36,0x98,0x55,0xc5,0xce,0xec,0xff}), // ID3D11FunctionLinkingGraph
    make_guid(0x8ba5fb08,0x5195,0x40e2,{0xac,0x58,0x0d,0x98,0x9c,0x3a,0x01,0x02}), // ID3D10Blob
};
constexpr std::array<std::string_view,6> families{"internal-d3dlink-module","internal-d3dlink-instance","internal-d3dlink-linker",
    "internal-d3dlink-node","internal-d3dlink-graph","internal-d3dlink-blob"};
constexpr std::uint32_t s_ok=0,e_fail=0x80004005U,e_invalidarg=0x80070057U,e_pointer=0x80004003U,e_nointerface=0x80004002U,e_outofmemory=0x8007000EU;
enum class Kind : unsigned {Module=0,Instance=1,Linker=2,Node=3,Graph=4,Blob=5};
struct Failure {std::uint32_t code;};
void need(bool ok,std::uint32_t code){if(!ok)throw Failure{code};}
struct GraphData {hlsl_library::Graph graph;std::string last_error;};
struct LinkerData {std::vector<std::shared_ptr<const hlsl_library::Instance>> libraries;std::vector<std::pair<std::uint32_t,std::uint32_t>> planes;};
struct Object {
    Kind kind{};std::uint32_t refs{1};
    std::shared_ptr<const hlsl_library::Library> library;
    std::shared_ptr<hlsl_library::Instance> instance;
    std::shared_ptr<LinkerData> linker;
    std::shared_ptr<GraphData> graph;std::size_t node{};
    std::uint64_t data{},size{};
};
}

struct D3dLinkState {
    std::map<std::uint64_t,Object> objects;
    std::map<std::string,std::uint64_t,std::less<>> vtables;
};

std::span<const WindowsServiceDescriptor> d3dlink_service_descriptors(){
    static constexpr WindowsServiceDescriptor rows[]{
        {"d3dcompiler_47.dll","D3DLoadModule",3},{"d3dcompiler_47.dll","D3DCreateLinker",1},{"d3dcompiler_47.dll","D3DCreateFunctionLinkingGraph",2},
        {"internal-d3dlink-module","QueryInterface",3},{"internal-d3dlink-module","AddRef",1},{"internal-d3dlink-module","Release",1},
        {"internal-d3dlink-module","CreateInstance",3},
        {"internal-d3dlink-instance","QueryInterface",3},{"internal-d3dlink-instance","AddRef",1},{"internal-d3dlink-instance","Release",1},
        {"internal-d3dlink-instance","BindConstantBuffer",4},{"internal-d3dlink-instance","BindConstantBufferByName",4},
        {"internal-d3dlink-instance","BindResource",4},{"internal-d3dlink-instance","BindResourceByName",4},
        {"internal-d3dlink-instance","BindSampler",4},{"internal-d3dlink-instance","BindSamplerByName",4},
        {"internal-d3dlink-instance","BindUnorderedAccessView",4},{"internal-d3dlink-instance","BindUnorderedAccessViewByName",4},
        {"internal-d3dlink-instance","BindResourceAsUnorderedAccessView",4},{"internal-d3dlink-instance","BindResourceAsUnorderedAccessViewByName",4},
        {"internal-d3dlink-linker","QueryInterface",3},{"internal-d3dlink-linker","AddRef",1},{"internal-d3dlink-linker","Release",1},
        {"internal-d3dlink-linker","Link",7},{"internal-d3dlink-linker","UseLibrary",2},{"internal-d3dlink-linker","AddClipPlaneFromCBuffer",3},
        {"internal-d3dlink-node","QueryInterface",3},{"internal-d3dlink-node","AddRef",1},{"internal-d3dlink-node","Release",1},
        {"internal-d3dlink-graph","QueryInterface",3},{"internal-d3dlink-graph","AddRef",1},{"internal-d3dlink-graph","Release",1},
        {"internal-d3dlink-graph","CreateModuleInstance",3},{"internal-d3dlink-graph","SetInputSignature",4},
        {"internal-d3dlink-graph","SetOutputSignature",4},{"internal-d3dlink-graph","CallFunction",5},
        {"internal-d3dlink-graph","PassValue",5},{"internal-d3dlink-graph","PassValueWithSwizzle",7},
        {"internal-d3dlink-graph","GetLastError",2},{"internal-d3dlink-graph","GenerateHlsl",3},
        {"internal-d3dlink-blob","QueryInterface",3},{"internal-d3dlink-blob","AddRef",1},{"internal-d3dlink-blob","Release",1},
        {"internal-d3dlink-blob","GetBufferPointer",1},{"internal-d3dlink-blob","GetBufferSize",1},
    };
    return rows;
}

std::optional<std::uint32_t> WindowsServices::invoke_d3dlink(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const std::string_view family=service.family,name=service.symbol;
    const auto done=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    if(!d3dlink_)d3dlink_=std::make_shared<D3dLinkState>();
    auto& s=*d3dlink_;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto put=[&](std::uint64_t p,std::uint64_t v){memory.store(GuestAddress{p},bits,v);};
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto text=[&](std::uint64_t p,std::size_t limit){return read_ansi(memory,p,limit);};
    const auto vtable=[&](Kind kind)->std::uint64_t{
        const auto f=families[static_cast<unsigned>(kind)];
        if(const auto found=s.vtables.find(f);found!=s.vtables.end())return found->second;
        std::vector<std::string_view> methods;for(const auto& row:d3dlink_service_descriptors())if(row.family==f)methods.push_back(row.symbol);
        const auto table=runtime_allocate(memory,std::vector<std::uint8_t>(methods.size()*unit,0));need(table!=0,e_outofmemory);
        for(std::size_t i=0;i<methods.size();++i)memory.store(GuestAddress{table+i*unit},bits,resolve(f,methods[i]).value);
        s.vtables.emplace(std::string(f),table);
        return table;
    };
    const auto create=[&](Object object)->std::uint64_t{
        need(s.objects.size()<65536,e_outofmemory);
        const auto table=vtable(object.kind);
        const auto block=allocate_heap(memory,unit);need(block!=0,e_outofmemory);
        put(block,table);s.objects.emplace(block,std::move(object));
        return block;
    };
    const auto blob=[&](std::span<const std::uint8_t> bytes)->std::uint64_t{
        const auto data=allocate_heap(memory,std::max<std::uint64_t>(bytes.size(),1));need(data!=0,e_outofmemory);
        if(!bytes.empty())memory.write(GuestAddress{data},bytes);
        Object o;o.kind=Kind::Blob;o.data=data;o.size=bytes.size();
        try{return create(std::move(o));}catch(...){(void)free_heap(memory,data,state);throw;}
    };
    const auto text_blob=[&](const std::string& message)->std::uint64_t{
        std::vector<std::uint8_t> bytes(message.begin(),message.end());bytes.push_back(0);return blob(bytes);
    };
    const auto find=[&](std::uint64_t p,Kind kind)->Object*{
        const auto found=s.objects.find(p);
        return found!=s.objects.end() && found->second.kind==kind?&found->second:nullptr;
    };
    try{
        if(family=="d3dcompiler_47.dll"){
            if(name=="D3DLoadModule"){
                const auto data=arg(0),size=arg(1),out=arg(2);
                need(out!=0,e_invalidarg);put(out,0);
                need(data!=0 && size!=0 && size<=64ULL*1024*1024,e_invalidarg);
                std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));memory.read(GuestAddress{data},bytes);
                std::shared_ptr<const hlsl_library::Library> library;
                try{library=hlsl_library::load(bytes);}catch(const std::invalid_argument&){return done(e_fail);}
                Object o;o.kind=Kind::Module;o.library=std::move(library);
                put(out,create(std::move(o)));return done(s_ok);
            }
            if(name=="D3DCreateLinker"){
                need(arg(0)!=0,e_invalidarg);put(arg(0),0);
                Object o;o.kind=Kind::Linker;o.linker=std::make_shared<LinkerData>();
                put(arg(0),create(std::move(o)));return done(s_ok);
            }
            // D3DCreateFunctionLinkingGraph：uFlags 保留。
            need(arg(1)!=0,e_invalidarg);put(arg(1),0);
            Object o;o.kind=Kind::Graph;o.graph=std::make_shared<GraphData>();
            put(arg(1),create(std::move(o)));return done(s_ok);
        }
        Kind kind{};
        for(unsigned i=0;i<families.size();++i)if(families[i]==family)kind=static_cast<Kind>(i);
        const auto self=arg(0);
        auto* object=find(self,kind);
        if(name=="AddRef"){if(!object)return done(0);return done(++object->refs);}
        if(name=="Release"){
            if(!object)return done(0);
            if(--object->refs)return done(object->refs);
            if(object->kind==Kind::Blob && object->data)(void)free_heap(memory,object->data,state);
            s.objects.erase(self);(void)free_heap(memory,self,state);
            return done(0);
        }
        if(name=="QueryInterface"){
            need(arg(2)!=0,e_pointer);put(arg(2),0);
            need(object!=nullptr && arg(1)!=0,e_invalidarg);
            Guid iid{};memory.read(GuestAddress{arg(1)},iid);
            if(iid!=iid_unknown && iid!=iids[static_cast<unsigned>(kind)])return done(e_nointerface);
            ++object->refs;put(arg(2),self);return done(s_ok);
        }
        if(kind==Kind::Blob){
            if(!object)return done(0);
            return done(name=="GetBufferPointer"?object->data:object->size);
        }
        need(object!=nullptr,e_invalidarg);
        if(kind==Kind::Module){ // CreateInstance(namespace, out)
            need(arg(2)!=0,e_invalidarg);put(arg(2),0);
            auto instance=std::make_shared<hlsl_library::Instance>();
            instance->library=object->library;
            if(arg(1))instance->name_space=text(arg(1),4096);
            Object o;o.kind=Kind::Instance;o.instance=std::move(instance);
            put(arg(2),create(std::move(o)));return done(s_ok);
        }
        if(kind==Kind::Instance){
            using hlsl_library::Space;
            struct Row {std::string_view method;Space from,to;bool by_name;};
            static constexpr std::array<Row,10> table{{
                {"BindConstantBuffer",Space::CBuffer,Space::CBuffer,false},{"BindConstantBufferByName",Space::CBuffer,Space::CBuffer,true},
                {"BindResource",Space::Resource,Space::Resource,false},{"BindResourceByName",Space::Resource,Space::Resource,true},
                {"BindSampler",Space::Sampler,Space::Sampler,false},{"BindSamplerByName",Space::Sampler,Space::Sampler,true},
                {"BindUnorderedAccessView",Space::Uav,Space::Uav,false},{"BindUnorderedAccessViewByName",Space::Uav,Space::Uav,true},
                {"BindResourceAsUnorderedAccessView",Space::Resource,Space::Uav,false},{"BindResourceAsUnorderedAccessViewByName",Space::Resource,Space::Uav,true}}};
            for(const auto& row:table){
                if(row.method!=name)continue;
                const bool cbuffer=row.from==Space::CBuffer;
                const auto count=cbuffer?1U:u32(3),offset=cbuffer?u32(3):0U;
                if(row.by_name){
                    need(arg(1)!=0,e_invalidarg);
                    return done(hlsl_library::bind_name(*object->instance,row.from,row.to,text(arg(1),4096),u32(2),count,offset));
                }
                return done(hlsl_library::bind(*object->instance,row.from,row.to,u32(1),u32(2),count,offset));
            }
            throw HostCallFault("ID3D11ModuleInstance 方法不明");
        }
        if(kind==Kind::Linker){
            auto& linker=*object->linker;
            if(name=="UseLibrary"){
                const auto* library=find(arg(1),Kind::Instance);
                need(library!=nullptr && library->instance->library!=nullptr,e_invalidarg);
                if(std::find(linker.libraries.begin(),linker.libraries.end(),library->instance)==linker.libraries.end()){
                    need(linker.libraries.size()<1024,e_outofmemory);linker.libraries.push_back(library->instance);
                }
                return done(s_ok);
            }
            if(name=="AddClipPlaneFromCBuffer"){
                need(u32(1)<14 && u32(2)<4096 && linker.planes.size()<6,e_invalidarg);
                linker.planes.emplace_back(u32(1),u32(2));return done(s_ok);
            }
            // Link(entry, entry_name, target, flags, shader, errors)：flags 保留。
            const auto shader=arg(5),errors=arg(6);
            if(shader)put(shader,0);
            if(errors)put(errors,0);
            const auto* entry=find(arg(1),Kind::Instance);
            need(entry!=nullptr && arg(2)!=0 && arg(3)!=0 && shader!=0,e_invalidarg);
            hlsl_library::LinkRequest request;
            request.entry=entry->instance;request.entry_name=text(arg(2),4096);request.target=text(arg(3),64);
            request.libraries=linker.libraries;request.clip_planes=linker.planes;
            GraphicsCompilation compiled;
            if(request.target.starts_with("lib_") || request.target.starts_with("fx_"))compiled.messages="linker: 連結目標必須是著色器階段（例如 vs_5_0）\n";
            else compiled=hlsl_library::link(request);
            if(errors && !compiled.messages.empty())put(errors,text_blob(compiled.messages));
            if(compiled.bytecode.empty())return done(e_fail);
            put(shader,blob(compiled.bytecode));return done(s_ok);
        }
        if(kind==Kind::Graph){
            auto& data=*object->graph;
            const auto failed=[&](const std::string& message){data.last_error=message;return done(e_invalidarg);};
            const auto node_of=[&](std::uint64_t p)->std::optional<std::size_t>{
                const auto* n=find(p,Kind::Node);
                if(!n || n->graph!=object->graph)return std::nullopt;
                return n->node;
            };
            const auto new_node=[&](std::size_t index){Object o;o.kind=Kind::Node;o.graph=object->graph;o.node=index;return create(std::move(o));};
            if(name=="SetInputSignature" || name=="SetOutputSignature"){
                const auto desc=arg(1);const auto count=u32(2);const auto out=arg(3);
                need(out!=0,e_invalidarg);put(out,0);
                need(count<=64 && (desc!=0 || !count),e_invalidarg);
                const auto stride=x86_?48U:56U;
                std::vector<hlsl_library::SignatureEntry> entries;
                for(std::uint32_t i=0;i<count;++i){
                    const auto at=desc+static_cast<std::uint64_t>(i)*stride;
                    hlsl_library::SignatureEntry e;
                    const auto name_pointer=memory.load(GuestAddress{at},bits),semantic=memory.load(GuestAddress{at+unit},bits);
                    if(name_pointer)e.name=text(name_pointer,256);
                    if(!semantic)return failed("簽章第 "+std::to_string(i)+" 項缺少語意名稱");
                    e.semantic=text(semantic,256);
                    const auto field=[&](unsigned k){return static_cast<std::uint32_t>(memory.load(GuestAddress{at+2ULL*unit+4ULL*k},32));};
                    e.type=field(0);e.type_class=field(1);e.rows=field(2);e.columns=field(3);e.interpolation=field(4);e.flags=field(5);
                    entries.push_back(std::move(e));
                }
                std::size_t index=0;
                if(const auto error=hlsl_library::graph_signature(data.graph,name=="SetOutputSignature",entries,index);!error.empty())return failed(error);
                put(out,new_node(index));return done(s_ok);
            }
            if(name=="CallFunction"){
                const auto out=arg(4);need(out!=0,e_invalidarg);put(out,0);
                const auto* module=find(arg(2),Kind::Module);
                if(!module)return failed("CallFunction 需要 D3DLoadModule 建立的模組");
                if(!arg(3))return failed("CallFunction 缺少函式名稱");
                std::size_t index=0;
                if(const auto error=hlsl_library::graph_call(data.graph,arg(1)?text(arg(1),4096):std::string(),module->library,text(arg(3),4096),index);!error.empty())return failed(error);
                put(out,new_node(index));return done(s_ok);
            }
            if(name=="PassValue" || name=="PassValueWithSwizzle"){
                const bool swizzle=name=="PassValueWithSwizzle";
                const auto src=node_of(arg(1)),dst=node_of(arg(swizzle?4:3));
                if(!src || !dst)return failed("節點不屬於此函式連結圖");
                hlsl_library::GraphPass pass;pass.src=*src;pass.dst=*dst;
                pass.src_index=static_cast<std::int32_t>(u32(2));pass.dst_index=static_cast<std::int32_t>(u32(swizzle?5:4));
                if(swizzle){
                    if(arg(3))pass.src_swizzle=text(arg(3),16);
                    if(arg(6))pass.dst_swizzle=text(arg(6),16);
                }
                if(const auto error=hlsl_library::graph_pass(data.graph,pass);!error.empty())return failed(error);
                return done(s_ok);
            }
            if(name=="CreateModuleInstance"){
                const auto out=arg(1),errors=arg(2);
                need(out!=0,e_invalidarg);put(out,0);if(errors)put(errors,0);
                if(const auto error=hlsl_library::graph_validate(data.graph);!error.empty()){
                    data.last_error=error;
                    if(errors)put(errors,text_blob(error+"\n"));
                    return done(e_fail);
                }
                auto instance=std::make_shared<hlsl_library::Instance>();
                instance->graph=std::make_shared<const hlsl_library::Graph>(data.graph);
                Object o;o.kind=Kind::Instance;o.instance=std::move(instance);
                put(out,create(std::move(o)));return done(s_ok);
            }
            if(name=="GetLastError"){
                need(arg(1)!=0,e_invalidarg);put(arg(1),0);
                if(!data.last_error.empty())put(arg(1),text_blob(data.last_error+"\n"));
                return done(s_ok);
            }
            if(name=="GenerateHlsl"){ // uFlags 保留
                need(arg(2)!=0,e_invalidarg);put(arg(2),0);
                put(arg(2),text_blob(hlsl_library::generate_hlsl(data.graph)));return done(s_ok);
            }
            throw HostCallFault("ID3D11FunctionLinkingGraph 方法不明");
        }
        throw HostCallFault("著色器連結方法不明");
    }catch(const Failure& f){return done(f.code);}
    catch(const std::invalid_argument&){return done(e_invalidarg);}
}
}
