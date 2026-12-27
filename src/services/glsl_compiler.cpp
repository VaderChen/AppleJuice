#include "x64arm/glsl.hpp"
#include "x64arm/gl_spirv.hpp"
#include "x64arm/gl_client_array.hpp"
#include "glsl_binary_codec.hpp"
#if defined(__APPLE__)
#include "x64arm/resource_cache.hpp"
#include <cstdlib>
#include <cstdio>
#endif
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Include/intermediate.h>
#include <glslang/MachineIndependent/localintermediate.h>
#include <glslang/MachineIndependent/iomapper.h>
#include <glslang/MachineIndependent/reflection.h>
#include <SPIRV/GlslangToSpv.h>
#include <spirv_msl.hpp>
#include <GLSL.std.450.h>
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cctype>
#include <optional>
#include <sstream>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <regex>
#include <set>
#include <stdexcept>
#include <utility>
namespace x64arm {
unsigned gl_transform_feedback_request_error(const GlslTransformFeedbackRequest& request){
    if(request.mode!=gl_feedback_separate && request.mode!=gl_feedback_interleaved)return 0x500;
    if(request.mode==gl_feedback_separate && request.names.size()>gl_feedback_buffer_count)return 0x501;
    unsigned separators=0;
    for(const auto& name:request.names){
        const bool next=name=="gl_NextBuffer";
        separators+=next;
        if(separators>=gl_feedback_buffer_count ||
           (request.mode==gl_feedback_separate && (next || gl_feedback_skipped_components(name))))return 0x502;
    }
    return 0;
}
namespace {
constexpr unsigned gl_image_descriptor_set=2;
constexpr unsigned gl_atomic_counter_descriptor_set=3;
constexpr std::string_view gl_atomic_counter_block_prefix="x64arm__gl_atomic_counter";

const TBuiltInResource* glsl_resource_limits(){
    static const auto limits=[]{
        auto resources=*GetDefaultResources();
        resources.maxTextureCoords=glsl_legacy_texture_coordinates;
        resources.maxAtomicCounterBindings=gl_atomic_counter_binding_count;
        resources.maxAtomicCounterBufferSize=gl_atomic_counter_buffer_limit;
        resources.maxVertexAtomicCounterBuffers=resources.maxFragmentAtomicCounterBuffers=
            resources.maxComputeAtomicCounterBuffers=gl_stage_atomic_counter_buffers;
        resources.maxVertexAtomicCounters=resources.maxFragmentAtomicCounters=
            resources.maxComputeAtomicCounters=gl_stage_atomic_counters;
        resources.maxCombinedAtomicCounterBuffers=gl_stage_atomic_counter_buffers*2;
        resources.maxCombinedAtomicCounters=gl_stage_atomic_counters*2;
        return resources;
    }();
    return &limits;
}
std::mutex compiler_mutex;
bool compiler_initialized{};
void initialize(){
    if(compiler_initialized)return;
    compiler_initialized=glslang::InitializeProcess();
    if(!compiler_initialized)throw std::runtime_error("glslang 初始化失敗");
}
EShLanguage language(std::uint32_t stage){
    switch(stage){
    case gl_vertex_shader:return EShLangVertex;
    case gl_fragment_shader:return EShLangFragment;
    case gl_compute_shader:return EShLangCompute;
    case gl_tess_control_shader:return EShLangTessControl;
    case gl_tess_evaluation_shader:return EShLangTessEvaluation;
    default:throw std::invalid_argument("尚未支援此 GLSL shader stage");
    }
}
spv::ExecutionModel execution_model(std::uint32_t stage){
    switch(stage){
    case gl_vertex_shader:return spv::ExecutionModelVertex;
    case gl_fragment_shader:return spv::ExecutionModelFragment;
    case gl_compute_shader:return spv::ExecutionModelGLCompute;
    case gl_tess_control_shader:return spv::ExecutionModelTessellationControl;
    case gl_tess_evaluation_shader:return spv::ExecutionModelTessellationEvaluation;
    default:throw std::invalid_argument("尚未支援此 SPIR-V execution model");
    }
}
using Defaults=std::map<std::string,std::vector<std::uint64_t>>;
class Initializers:public glslang::TIntermTraverser {
public:
    Defaults values;bool unsupported{},storage_blocks{};
    void visitSymbol(glslang::TIntermSymbol* symbol)override{
        storage_blocks|=symbol->getQualifier().storage==glslang::EvqBuffer;
        if(symbol->getQualifier().storage!=glslang::EvqUniform)return;
        const auto& array=symbol->getConstArray();if(array.empty())return;
        auto& out=values[std::string(symbol->getName().c_str())];out.clear();
        // glslang 折疊後的常數不分 float 與 double 都標為 EbtDouble，寬度要看 uniform 宣告的型別。
        const bool wide=symbol->getType().getBasicType()==glslang::EbtDouble;
        for(int n=0;n<array.size();++n){const auto& c=array[n];switch(c.getType()){
        case glslang::EbtFloat:
        case glslang::EbtDouble:out.push_back(wide?std::bit_cast<std::uint64_t>(c.getDConst()):std::bit_cast<std::uint32_t>(static_cast<float>(c.getDConst())));break;
        case glslang::EbtInt:out.push_back(static_cast<std::uint32_t>(c.getIConst()));break;
        case glslang::EbtUint:out.push_back(c.getUConst());break;
        case glslang::EbtBool:out.push_back(c.getBConst()?1U:0U);break;
        default:unsupported=true;out.push_back(0);break;}}
    }
};
class SampleCountUse:public glslang::TIntermTraverser {
public:
    bool active{};
    void visitSymbol(glslang::TIntermSymbol* symbol)override{
        active|=symbol->getName()=="gl_NumSamples";
    }
};
#include "glsl_subroutine_source.inc"

struct LegacyMatrixSymbol {
    std::string_view name;
    GlslMatrixState state;
    GlslMatrixForm form=GlslMatrixForm::direct;
};
constexpr auto legacy_matrix_symbols=[]{
    using State=GlslMatrixState;
    using Form=GlslMatrixForm;
    return std::to_array<LegacyMatrixSymbol>({
        {"ModelViewMatrix",State::modelview},
        {"ProjectionMatrix",State::projection},
        {"ModelViewProjectionMatrix",State::modelview_projection},
        {"TextureMatrix",State::texture},
        {"ModelViewMatrixInverse",State::modelview,Form::inverse},
        {"ProjectionMatrixInverse",State::projection,Form::inverse},
        {"ModelViewProjectionMatrixInverse",State::modelview_projection,Form::inverse},
        {"TextureMatrixInverse",State::texture,Form::inverse},
        {"ModelViewMatrixTranspose",State::modelview,Form::transpose},
        {"ProjectionMatrixTranspose",State::projection,Form::transpose},
        {"ModelViewProjectionMatrixTranspose",State::modelview_projection,Form::transpose},
        {"TextureMatrixTranspose",State::texture,Form::transpose},
        {"ModelViewMatrixInverseTranspose",State::modelview,Form::inverse_transpose},
        {"ProjectionMatrixInverseTranspose",State::projection,Form::inverse_transpose},
        {"ModelViewProjectionMatrixInverseTranspose",State::modelview_projection,Form::inverse_transpose},
        {"TextureMatrixInverseTranspose",State::texture,Form::inverse_transpose},
        {"NormalMatrix",State::normal},
        {"NormalScale",State::normal_scale},
    });
}();

struct LegacyAttribute {
    std::string_view name,type;
    unsigned array;
};
constexpr auto legacy_attribute_symbols=std::to_array<LegacyAttribute>({
    {"gl_Vertex","vec4",0}, {"gl_Normal","vec3",1}, {"gl_Color","vec4",2},
    {"gl_SecondaryColor","vec4",gl_secondary_color_array}, {"gl_FogCoord","float",gl_fog_coord_array},
    {"gl_MultiTexCoord0","vec4",gl_texture_array(0)}, {"gl_MultiTexCoord1","vec4",gl_texture_array(1)},
    {"gl_MultiTexCoord2","vec4",gl_texture_array(2)}, {"gl_MultiTexCoord3","vec4",gl_texture_array(3)},
    {"gl_MultiTexCoord4","vec4",gl_texture_array(4)}, {"gl_MultiTexCoord5","vec4",gl_texture_array(5)},
    {"gl_MultiTexCoord6","vec4",gl_texture_array(6)}, {"gl_MultiTexCoord7","vec4",gl_texture_array(7)}
});
constexpr unsigned legacy_mvp_index=2;
static_assert(legacy_matrix_symbols[legacy_mvp_index].state==GlslMatrixState::modelview_projection);

struct LegacyInterface {
    static constexpr std::array vertex_colors{"gl_FrontColor","gl_BackColor","gl_FrontSecondaryColor","gl_BackSecondaryColor"};
    static constexpr std::array color_fields{"front_color","back_color","front_secondary","back_secondary"};
    std::string prefix{"x64arm_legacy_varying_"};
    std::string matrix_prefix{"x64arm_legacy_matrix_"};
    std::string attribute_prefix{"x64arm_legacy_input_"};
    unsigned colors{},texture_coordinates{},matrices{},attributes{};
    bool fog{},fixed_vertex{},transform{};
};

class LegacyInterfaceUse final:public glslang::TIntermTraverser {
public:
    LegacyInterfaceUse(LegacyInterface& interface,bool vertex):interface_(interface),vertex_(vertex){}
    bool visitAggregate(glslang::TVisit,glslang::TIntermAggregate* node)override{
        if(vertex_ && node->getOp()==glslang::EOpFtransform){
            interface_.transform=true;
            interface_.attributes|=1U<<legacy_attribute_symbols.front().array;
            interface_.matrices|=1U<<legacy_mvp_index;
        }
        return true;
    }
    void visitSymbol(glslang::TIntermSymbol* symbol)override{
        const std::string_view name=symbol->getName().c_str();
        if(vertex_){
            for(const auto& input:legacy_attribute_symbols)
                if(name==input.name)interface_.attributes|=1U<<input.array;
            for(unsigned i=0;i<LegacyInterface::vertex_colors.size();++i)
                if(name==LegacyInterface::vertex_colors[i])interface_.colors|=1U<<i;
        }else{
            if(name=="gl_Color")interface_.colors|=3U;
            if(name=="gl_SecondaryColor")interface_.colors|=12U;
        }
        if(name=="gl_FogFragCoord")interface_.fog=true;
        if(name=="gl_TexCoord" && symbol->getType().isArray()){
            const auto length=static_cast<unsigned>(std::max(1,symbol->getType().getOuterArraySize()));
            interface_.texture_coordinates=std::max(interface_.texture_coordinates,length);
        }
        if(symbol->getQualifier().storage==glslang::EvqUniform && name.starts_with("gl_")){
            for(unsigned i=0;i<legacy_matrix_symbols.size();++i)
                if(name.substr(3)==legacy_matrix_symbols[i].name)interface_.matrices|=1U<<i;
        }
    }
private:
    LegacyInterface& interface_;
    bool vertex_;
};

// GLSL 1.10 的傳統階段介面轉成一般 in/out。公開的變數仍由原始 GLSL 的反射決定。
void gl_declare_legacy_varyings(const LegacyInterface& varyings,const GlslSource& source,
                               std::string& body,std::string& declarations,std::string& aliases){
    const bool vertex=source.stage==gl_vertex_shader;
    const std::string direction=vertex?"out ":"in ";
    const auto& prefix=varyings.prefix;
    for(unsigned i=0;i<LegacyInterface::color_fields.size();++i)if(varyings.colors&(1U<<i)){
        const auto field=prefix+LegacyInterface::color_fields[i];
        declarations+=direction+"vec4 "+field+";\n";
        if(varyings.fixed_vertex)declarations+="flat in vec4 "+field+"_flat;\n";
        if(vertex)aliases+=std::string("#define ")+LegacyInterface::vertex_colors[i]+" "+field+"\n";
    }
    if(!vertex){
        const auto shading=prefix+"flat_colors";
        if(varyings.fixed_vertex && varyings.colors)declarations+="uniform int "+shading+";\n";
        const auto color=[&](unsigned first){
            const auto front=prefix+LegacyInterface::color_fields[first];
            const auto back=prefix+LegacyInterface::color_fields[first+1];
            const auto smooth="(gl_FrontFacing ? "+front+" : "+back+")";
            return varyings.fixed_vertex?"("+shading+" != 0 ? (gl_FrontFacing ? "+front+"_flat : "+
                back+"_flat) : "+smooth+")":smooth;
        };
        if((varyings.colors&3U)==3U)aliases+="#define gl_Color "+color(0)+"\n";
        if((varyings.colors&12U)==12U)aliases+="#define gl_SecondaryColor "+color(2)+"\n";
    }
    if(varyings.fog){
        declarations+=direction+"float "+prefix+"fog;\n";
        aliases+="#define gl_FogFragCoord "+prefix+"fog\n";
    }
    if(varyings.texture_coordinates){
        bool centroid=false;
        const auto tokens=gl_subroutine_tokens(source);
        for(std::size_t i=2;i+1<tokens.tokens.size();++i){
            if(tokens.token(i)!="gl_TexCoord" || tokens.token(i-1)!="vec4" || tokens.token(i-2)!="varying" ||
               tokens.token(i+1)!="[")continue;
            const auto close=tokens.close(i+1,"[","]");
            if(tokens.token(close+1)!=";")continue;
            // 原始版已核對傳統陣列的尺寸。略過重宣告並保留其行號及內插規則。
            centroid=i>=3 && tokens.token(i-3)=="centroid";
            const auto begin=tokens.tokens[i-(centroid?3:2)].begin,end=tokens.tokens[close+1].end;
            for(auto index=begin;index<end;++index)if(body[index]!='\n')body[index]=' ';
        }
        declarations+=(centroid?"centroid ":"")+direction+"vec4 "+prefix+"texcoord["+
            std::to_string(varyings.texture_coordinates)+"];\n";
        aliases+="#define gl_TexCoord "+prefix+"texcoord\n";
    }
}

void gl_declare_legacy_matrices(const LegacyInterface& interface,std::string& declarations,std::string& aliases){
    for(unsigned i=0;i<legacy_matrix_symbols.size();++i)if(interface.matrices&(1U<<i)){
        const auto& symbol=legacy_matrix_symbols[i];
        const auto name=interface.matrix_prefix+std::string(symbol.name);
        const auto* type=symbol.state==GlslMatrixState::normal?"mat3":symbol.state==GlslMatrixState::normal_scale?"float":"mat4";
        declarations+=std::string("uniform ")+type+" "+name;
        if(symbol.state==GlslMatrixState::texture)
            declarations+="["+std::to_string(glsl_legacy_texture_coordinates)+"]";
        declarations+=";\n";
        aliases+="#define gl_"+std::string(symbol.name)+" "+name+"\n";
    }
}

void gl_declare_legacy_attributes(const LegacyInterface& interface,std::string& declarations,std::string& aliases){
    const auto& prefix=interface.attribute_prefix;
    for(const auto& input:legacy_attribute_symbols)if(interface.attributes&(1U<<input.array)){
        const auto name=prefix+std::string(input.name.substr(3));
        declarations+="in "+std::string(input.type)+" "+name+";\n";
        aliases+="#define "+std::string(input.name)+" "+name+"\n";
    }
    if(interface.transform){
        const auto function=prefix+"transform";
        declarations+="vec4 "+function+"(){return gl_ModelViewProjectionMatrix * gl_Vertex;}\n";
        aliases+="#define ftransform "+function+"\n";
    }
}

void gl_reflect_legacy_attributes(GlslResult& result,GlslStage& stage,const LegacyInterface& interface){
    if(stage.stage!=gl_vertex_shader || !interface.attributes)return;
    for(auto& attribute:stage.attributes){
        const auto name=std::string_view(attribute.name);
        if(!name.starts_with(interface.attribute_prefix))continue;
        const auto builtin=name.substr(interface.attribute_prefix.size());
        for(const auto& input:legacy_attribute_symbols){
            if(builtin==input.name.substr(3) && (interface.attributes&(1U<<input.array))){
                attribute.conventional_array=input.array;
                const auto type=attribute.components==1?0x1406U:0x8b50U+attribute.components-2;
                if(std::ranges::find(result.active_attributes,input.name,&GlslActiveVariable::name)==result.active_attributes.end())
                    result.active_attributes.push_back({std::string(input.name),type,1,GlslActiveVariable::vertex});
                if(std::ranges::find(result.program_inputs,input.name,&GlslProgramVariable::name)==result.program_inputs.end())
                    result.program_inputs.push_back({std::string(input.name),type,1,GlslActiveVariable::vertex,1});
                break;
            }
        }
    }
}

// 只含頂點階段的程式把傳統輸出接到固定片段。原始輸出仍供反射與回饋使用。
void glsl_fixed_fragment_outputs(const LegacyInterface& legacy,const std::string& prefix,
                                 std::string& declarations,std::string& assignments){
    const auto clamp=prefix+"clamp_colors";
    if(legacy.colors)declarations+="uniform int "+clamp+";\n";
    for(unsigned i=0;i<LegacyInterface::color_fields.size();++i){
        const auto name=prefix+LegacyInterface::color_fields[i];
        declarations+="out vec4 "+name+";\nflat out vec4 "+name+"_flat;\n";
        auto value=i<2?std::string("vec4(1.0)"):std::string("vec4(0.0,0.0,0.0,1.0)");
        if(legacy.colors&(1U<<i)){
            value=LegacyInterface::vertex_colors[i];
            value=clamp+" != 0 ? clamp("+value+",0.0,1.0) : "+value;
        }
        assignments+=name+" = "+value+";"+name+"_flat = "+name+";";
    }
    declarations+="out float "+prefix+"fog;\n";
    assignments+=prefix+"fog = "+(legacy.fog?"gl_FogFragCoord;":"0.0;");
    const auto coords=prefix+"texcoord";
    declarations+="out vec4 "+coords+"["+std::to_string(glsl_legacy_texture_coordinates)+"];\n";
    for(unsigned i=0;i<glsl_legacy_texture_coordinates;++i){
        const auto subscript="["+std::to_string(i)+"]";
        assignments+=coords+subscript+" = "+(i<legacy.texture_coordinates?"gl_TexCoord"+subscript:"vec4(0.0,0.0,0.0,1.0)")+";";
    }
}

void gl_reflect_legacy_matrices(GlslStage& stage,const LegacyInterface& interface){
    if(!interface.matrices)return;
    for(unsigned index=0;index<stage.uniforms.size();++index){
        auto name=std::string_view(stage.uniforms[index].name);
        if(!name.starts_with(interface.matrix_prefix))continue;
        name.remove_prefix(interface.matrix_prefix.size());
        for(unsigned i=0;i<legacy_matrix_symbols.size();++i)if(interface.matrices&(1U<<i)){
            const auto& symbol=legacy_matrix_symbols[i];
            if(name==symbol.name){
                stage.legacy_matrices.push_back({index,symbol.state,symbol.form});
                break;
            }
        }
    }
}

// 舊版 GLSL（未宣告版本或 1.10～1.30）：轉 SPIR-V 的 Vulkan 規則要求 1.40 以上。版本行改成 1.40，以前置巨集把 attribute／varying、
// texture2D 等舊取樣函式與 gl_FragColor／gl_FragData 換成 1.40 的等價寫法；片段輸出宣告緊接在版本行後（前置文字只能有巨集）。
// 驗證階段仍以原始版本與 OpenGL 規則檢查，所以語義錯誤照常回報。
struct LegacyUpgrade {std::string text,preamble;};
std::optional<LegacyUpgrade> legacy_upgrade(const GlslSource& source,const LegacyInterface* interface=nullptr){
    const auto& text=source.source;std::size_t at=0;
    while(at<text.size()){
        if(std::isspace(static_cast<unsigned char>(text[at])))++at;
        else if(text.compare(at,2,"//")==0){at=text.find('\n',at);if(at==std::string::npos)at=text.size();}
        else if(text.compare(at,2,"/*")==0){const auto end=text.find("*/",at+2);at=end==std::string::npos?text.size():end+2;}
        else break;
    }
    int version=110;std::size_t line_begin=std::string::npos,line_end=std::string::npos;
    if(text.compare(at,8,"#version")==0){
        line_begin=at;line_end=text.find('\n',at);if(line_end==std::string::npos)line_end=text.size();
        std::istringstream line(text.substr(at+8,line_end-at-8));std::string profile;line>>version>>profile;if(profile=="es")return std::nullopt;
    }
    if(version>=140)return std::nullopt;
    const bool vertex=source.stage==0x8b31;
    std::string output=vertex?"":text.find("gl_FragData")!=std::string::npos?"out vec4 x64arm_FragData[8];\n":"out vec4 x64arm_FragColor;\n";
    LegacyUpgrade result;
    std::string body=text,aliases;
    if(interface){
        gl_declare_legacy_varyings(*interface,source,body,output,aliases);
        gl_declare_legacy_matrices(*interface,output,aliases);
        if(vertex)gl_declare_legacy_attributes(*interface,output,aliases);
    }
    if(line_begin==std::string::npos)result.text="#version 140\n"+output+"#line 0\n"+body;
    else result.text=body.substr(0,line_begin)+"#version 140\n"+output+"#line 1"+body.substr(line_end);
    result.preamble=source.preamble+"#define attribute in\n#define varying "+(vertex?"out":"in")+"\n"
        "#define texture1D texture\n#define texture2D texture\n#define texture3D texture\n#define textureCube texture\n"
        "#define texture1DProj textureProj\n#define texture2DProj textureProj\n#define texture3DProj textureProj\n"
        "#define texture1DLod textureLod\n#define texture2DLod textureLod\n#define texture3DLod textureLod\n#define textureCubeLod textureLod\n"
        "#define texture1DProjLod textureProjLod\n#define texture2DProjLod textureProjLod\n#define texture3DProjLod textureProjLod\n"
        "#define shadow1D(s,c) vec4(texture(s,c))\n#define shadow2D(s,c) vec4(texture(s,c))\n#define shadow1DProj(s,c) vec4(textureProj(s,c))\n#define shadow2DProj(s,c) vec4(textureProj(s,c))\n";
    if(!vertex)result.preamble+=text.find("gl_FragData")!=std::string::npos?"#define gl_FragData x64arm_FragData\n":"#define gl_FragColor x64arm_FragColor\n";
    result.preamble+=aliases;
    return result;
}
std::unique_ptr<glslang::TShader> parse(const GlslSource& source,bool spirv,std::string& log,Defaults* defaults=nullptr,
                                      const char* default_block="x64arm_uniforms",bool* storage_blocks=nullptr,
                                      const LegacyInterface* interface=nullptr){
    auto shader=std::make_unique<glslang::TShader>(language(source.stage));
    // glslang 只在 parse 期間讀取來源與前置字串；升級後的文字留在本函式範圍即可。
    const auto upgrade=spirv && source.stage!=gl_compute_shader?legacy_upgrade(source,interface):std::nullopt;
    const auto& body=upgrade?upgrade->text:source.source;const auto& preamble=upgrade?upgrade->preamble:source.preamble;
    const char* text=body.c_str();const auto size=static_cast<int>(body.size());shader->setStringsWithLengths(&text,&size,1);if(!preamble.empty())shader->setPreamble(preamble.c_str());
    if(spirv){
        shader->setEnvInput(glslang::EShSourceGlsl,language(source.stage),glslang::EShClientVulkan,100);
        shader->setEnvInputVulkanRulesRelaxed();
        shader->setEnvClient(glslang::EShClientVulkan,glslang::EShTargetVulkan_1_1);
        shader->setEnvTarget(glslang::EShTargetSpv,glslang::EShTargetSpv_1_3);
        shader->setAutoMapBindings(true);
        shader->setAutoMapLocations(true);
        shader->setGlobalUniformBlockName(default_block);
        shader->setGlobalUniformSet(0);
        shader->setGlobalUniformBinding(0);
        shader->setAtomicCounterBlockName(gl_atomic_counter_block_prefix.data());
        shader->setAtomicCounterBlockSet(gl_atomic_counter_descriptor_set);
    }
    const auto flags=spirv?static_cast<EShMessages>(EShMsgSpvRules|EShMsgVulkanRules):EShMsgDefault;
    const bool ok=shader->parse(glsl_resource_limits(),110,false,flags);if(!ok || !spirv){log+=shader->getInfoLog();log+=shader->getInfoDebugLog();}if(!ok)return {};
    if(defaults){
        Initializers visitor;
        shader->getIntermediate()->getTreeRoot()->traverse(&visitor);
        if(visitor.unsupported)throw std::invalid_argument("Metal 不支援此 uniform 初始化型別");
        defaults->insert(visitor.values.begin(),visitor.values.end());
        if(storage_blocks)*storage_blocks|=visitor.storage_blocks;
    }
    return shader;
}
#include "glsl_subroutine_link.inc"
bool map_interfaces(glslang::TProgram& program) {
    // Vulkan 預設 mapper 會各 stage 獨立編號；OpenGL 的隱式 varying 必須
    // 依名稱跨 stage 對齊，並保留顯式 location、矩陣及陣列佔用的 slots。
    auto* first=program.getIntermediate(EShLangVertex);
    if(!first)first=program.getIntermediate(EShLangTessControl);
    if(!first)first=program.getIntermediate(EShLangTessEvaluation);
    if(!first)first=program.getIntermediate(EShLangFragment);
    if(!first)first=program.getIntermediate(EShLangCompute);
    if(!first)return false;
    glslang::TDefaultGlslIoResolver resolver(*first);glslang::TGlslIoMapper mapper;
    return program.mapIO(&resolver,&mapper);
}
unsigned array_count(const spirv_cross::SPIRType& type){std::uint64_t count=1;for(auto size:type.array){if(!size || count>65536/size)throw std::invalid_argument("GLSL uniform array 超過上限");count*=size;}return static_cast<unsigned>(count);}
class FragmentLayouts:public glslang::TIntermTraverser {
public:
    GlslFragmentBindings explicit_bindings;
    void visitSymbol(glslang::TIntermSymbol* symbol)override{
        const auto& qualifier=symbol->getQualifier();
        if(qualifier.storage==glslang::EvqVaryingOut && qualifier.hasLocation())
            explicit_bindings.emplace(symbol->getAccessName().c_str(),
                GlslFragmentBinding{qualifier.layoutLocation,qualifier.hasIndex()?qualifier.layoutIndex:0U});
    }
};
struct FragmentOutputAssignment {
    spirv_cross::VariableID id;
    GlslFragmentOutput output;
    unsigned channels{},preferred{};
    spirv_cross::SPIRType::BaseType scalar{};
    bool assigned{},legacy{};
};
std::vector<FragmentOutputAssignment> fragment_assignments(spirv_cross::CompilerMSL& compiler,
    const GlslFragmentBindings& declared,const GlslFragmentBindings& requested,bool upgraded){
    using Type=spirv_cross::SPIRType;
    std::array<std::array<unsigned,gl_draw_buffer_count>,2> used{};
    std::array<Type::BaseType,gl_draw_buffer_count> types{};
    std::vector<FragmentOutputAssignment> assignments;
    bool dual_source=false;
    for(const auto& variable:compiler.get_shader_resources(compiler.get_active_interface_variables()).stage_outputs){
        const auto& type=compiler.get_type(variable.type_id);
        const auto component=compiler.get_decoration(variable.id,spv::DecorationComponent);
        if((type.basetype!=Type::Float && type.basetype!=Type::Int && type.basetype!=Type::UInt) ||
           type.width!=32 || type.columns!=1 || component+type.vecsize>4 || type.array.size()>1)
            throw std::invalid_argument("Metal 無法表示片段輸出："+variable.name);
        FragmentOutputAssignment item{variable.id,{variable.name,{},type.array.empty()?0U:array_count(type)},
            ((1U<<type.vecsize)-1U)<<component,compiler.get_decoration(variable.id,spv::DecorationLocation),type.basetype};
        // 舊式 gl_FragColor／gl_FragData 的編譯器別名仍從固定的附件 0 起算。
        item.legacy=upgraded && (variable.name=="x64arm_FragColor" || variable.name=="x64arm_FragData");
        if(item.legacy)item.assigned=true;
        else if(const auto layout=declared.find(variable.name);layout!=declared.end()){
            item.output.binding=layout->second;item.assigned=true;
        }else if(const auto binding=requested.find(variable.name);binding!=requested.end()){
            item.output.binding=binding->second;item.assigned=true;
        }
        dual_source|=item.output.binding.index==1;
        assignments.push_back(std::move(item));
    }
    const auto limit=dual_source?gl_dual_source_draw_buffer_count:gl_draw_buffer_count;
    const auto fits=[&](const FragmentOutputAssignment& item,unsigned location){
        const auto count=std::max(1U,item.output.array_size),index=item.output.binding.index;
        if(index>1 || location>=limit || count>limit-location)return false;
        for(unsigned slot=location;slot<location+count;++slot)
            if((used[index][slot]&item.channels) || (types[slot]!=Type::Unknown && types[slot]!=item.scalar))return false;
        return true;
    };
    const auto place=[&](FragmentOutputAssignment& item,unsigned location){
        const auto count=std::max(1U,item.output.array_size);
        for(unsigned slot=location;slot<location+count;++slot){
            used[item.output.binding.index][slot]|=item.channels;
            types[slot]=item.scalar;
        }
        item.output.binding.location=location;
    };
    for(auto& item:assignments)if(item.assigned){
        const auto location=item.output.binding.location;
        if(!fits(item,location))throw std::invalid_argument("片段輸出衝突或超出附件範圍："+item.output.name);
        place(item,location);
    }
    // 優先配置需要連續位置的陣列，再分配單一附件的輸出。
    std::stable_sort(assignments.begin(),assignments.end(),[](const auto& a,const auto& b){return a.output.array_size>b.output.array_size;});
    for(auto& item:assignments)if(!item.assigned){
        auto location=item.preferred;
        if(item.output.array_size || !fits(item,location)){
            for(location=0;location<limit && !fits(item,location);++location){}
        }
        if(location==limit)throw std::invalid_argument("片段輸出缺少足夠的連續附件："+item.output.name);
        place(item,location);
    }
    return assignments;
}
void decorate_fragment_outputs(spirv_cross::CompilerMSL& compiler,std::span<const FragmentOutputAssignment> assignments){
    const bool indexed=std::any_of(assignments.begin(),assignments.end(),[](const auto& item){return item.output.binding.index!=0;});
    for(const auto& item:assignments){
        compiler.set_decoration(item.id,spv::DecorationLocation,item.output.binding.location);
        if(indexed)compiler.set_decoration(item.id,spv::DecorationIndex,item.output.binding.index);
        else compiler.unset_decoration(item.id,spv::DecorationIndex);
    }
}
// OpenGL 的 binding 是資源使用時的狀態，同一索引可供多個 block 共用。
// Vulkan 描述元與 Metal argument buffer 各自需要唯一的項目，與客體索引分開配置。
void assign_argument_resources(spirv_cross::CompilerMSL& compiler,const spirv_cross::ShaderResources& resources,
                               std::string_view default_block){
    if(std::none_of(resources.uniform_buffers.begin(),resources.uniform_buffers.end(),
                    [&](const auto& block){return block.name!=default_block;}))return;
    unsigned slot=0;
    const auto assign=[&](const auto& list){
        for(const auto& resource:list){
            compiler.set_decoration(resource.id,spv::DecorationDescriptorSet,0);
            compiler.set_decoration(resource.id,spv::DecorationBinding,slot++);
        }
    };
    assign(resources.uniform_buffers);
    assign(resources.sampled_images);
}
void assign_storage_resources(spirv_cross::CompilerMSL& compiler,const spirv_cross::ShaderResources& resources){
    if(resources.storage_buffers.empty())return;
    constexpr unsigned storage_set=1;
    compiler.add_discrete_descriptor_set(storage_set);
    compiler.add_discrete_descriptor_set(gl_atomic_counter_descriptor_set);
    unsigned used=0;
    unsigned counters=0;
    for(const auto& block:resources.storage_buffers){
        const bool atomic=compiler.get_decoration(block.id,spv::DecorationDescriptorSet)==gl_atomic_counter_descriptor_set;
        if(atomic && !counters)compiler.add_header_line("#include <metal_atomic>");
        auto& next=atomic?counters:used;
        const auto limit=atomic?gl_stage_atomic_counter_buffers:gl_stage_storage_blocks;
        const auto set=atomic?gl_atomic_counter_descriptor_set:storage_set;
        const auto count=array_count(compiler.get_type(block.type_id));
        if(count>limit-next)throw std::invalid_argument("GLSL 緩衝區數量超過著色器階段上限");
        compiler.set_decoration(block.id,spv::DecorationDescriptorSet,set);
        compiler.set_decoration(block.id,spv::DecorationBinding,next);
        spirv_cross::MSLResourceBinding binding;
        binding.stage=compiler.get_execution_model();
        binding.desc_set=set;
        binding.binding=next;
        binding.count=count;
        binding.msl_buffer=(atomic?gl_atomic_counter_buffer_argument:gl_storage_buffer_argument)+next;
        compiler.add_msl_resource_binding(binding);
        next+=count;
    }
}
void assign_image_resources(spirv_cross::CompilerMSL& compiler,const spirv_cross::ShaderResources& resources){
    if(resources.storage_images.empty())return;
    compiler.add_discrete_descriptor_set(gl_image_descriptor_set);
    unsigned used=0;
    for(const auto& image:resources.storage_images){
        const auto count=array_count(compiler.get_type(image.type_id));
        if(!count || count>gl_stage_image_units-used)throw std::invalid_argument("GLSL storage image 超出階段上限");
        compiler.set_decoration(image.id,spv::DecorationDescriptorSet,gl_image_descriptor_set);
        compiler.set_decoration(image.id,spv::DecorationBinding,used);
        spirv_cross::MSLResourceBinding binding;
        binding.stage=compiler.get_execution_model();
        binding.desc_set=gl_image_descriptor_set;
        binding.binding=used;
        binding.count=count;
        binding.msl_texture=used;
        compiler.add_msl_resource_binding(binding);
        used+=count;
    }
}

unsigned glsl_image_type(const spirv_cross::CompilerMSL& compiler,const spirv_cross::SPIRType& type){
    unsigned shape;
    switch(type.image.dim){
    case spv::Dim1D:shape=type.image.arrayed?6U:0U;break;
    case spv::Dim2D:shape=type.image.ms?(type.image.arrayed?10U:9U):type.image.arrayed?7U:1U;break;
    case spv::Dim3D:shape=2;break;
    case spv::DimRect:shape=3;break;
    case spv::DimCube:shape=type.image.arrayed?8U:4U;break;
    case spv::DimBuffer:shape=5;break;
    default:throw std::invalid_argument("GLSL storage image 維度無法映射至 Metal");
    }
    const auto scalar=compiler.get_type(type.image.type).basetype;
    using Type=spirv_cross::SPIRType;
    if(scalar!=Type::Float && scalar!=Type::Int && scalar!=Type::UInt)
        throw std::invalid_argument("GLSL storage image 只支援 32 位元元素");
    return 0x904c+shape+(scalar==Type::Int?11U:scalar==Type::UInt?22U:0U);
}
#include "glsl_metal_fp64.inc"
class GlRasterCompiler final:public spirv_cross::CompilerMSL {
    std::map<unsigned,unsigned> image_pointers_;
public:
    template<class... Args>
    explicit GlRasterCompiler(Args&&... args):CompilerMSL(std::forward<Args>(args)...){prepare_fp64();}
    bool fp64_type(const spirv_cross::SPIRType& type)const{return fp64_types_.contains(type.self);}
    const spirv_cross::SPIRType* feedback_output_type(){
        return stage_out_var_id?&get_stage_out_struct_type():nullptr;
    }
    std::string feedback_output_name(){return to_name(stage_out_var_id);}
    const spirv_cross::SPIRType* tessellation_input_type(bool patch){
        if(patch)return patch_stage_in_var_id?&get_patch_stage_in_struct_type():nullptr;
        return stage_in_var_id?&get_stage_in_struct_type():nullptr;
    }
    std::string raster_input_name(){return to_name(stage_in_var_id);}
    void mask_user_raster_output(unsigned id){
        // 將未交給光柵化的原始輸出移出固定介面的位置；SPIRV-Cross 保留程式內的讀寫。
        constexpr unsigned private_offset=32;
        auto& variable=get<spirv_cross::SPIRVariable>(id);
        const auto& type=get_variable_data_type(variable);
        if(!has_decoration(type.self,spv::DecorationBlock)){
            const auto location=get_decoration(id,spv::DecorationLocation)+private_offset;
            set_decoration(id,spv::DecorationLocation,location);
            mask_stage_output_by_location(location,get_decoration(id,spv::DecorationComponent));
            return;
        }
        std::vector<std::pair<unsigned,unsigned>> locations;
        for(unsigned i=0;i<type.member_types.size();++i)
            if(!has_member_decoration(type.self,i,spv::DecorationBuiltIn))
                locations.emplace_back(i,get_declared_member_location(variable,i,false)+private_offset);
        for(const auto& [member,location]:locations){
            set_member_decoration(type.self,member,spv::DecorationLocation,location);
            mask_stage_output_by_location(location,get_member_decoration(type.self,member,spv::DecorationComponent));
        }
    }
    const spirv_cross::SPIRType* tessellation_patch_output_type(){
        return patch_stage_out_var_id?&get_patch_stage_out_struct_type():nullptr;
    }
    std::pair<unsigned,unsigned> feedback_member_origin(unsigned type,unsigned member)const{
        return {get_extended_member_decoration(type,member,spirv_cross::SPIRVCrossDecorationInterfaceOrigID),
            get_extended_member_decoration(type,member,spirv_cross::SPIRVCrossDecorationInterfaceMemberIndex)};
    }
    void localize_undefined_input(unsigned id){
        auto& var=get<spirv_cross::SPIRVariable>(id);
        const auto data_type=get_variable_data_type_id(var);
        const auto pointer=get<spirv_cross::SPIRType>(var.basetype);
        const auto first=ir.increase_bound_by(2);
        auto& local_type=set<spirv_cross::SPIRType>(first,pointer);
        local_type.self=pointer.self;
        local_type.storage=spv::StorageClassPrivate;
        make_constant_null(first+1,data_type);
        var.basetype=first;
        var.storage=spv::StorageClassPrivate;
        var.initializer=first+1;
        global_variables.push_back(id);
        auto& inputs=get_entry_point().interface_variables;
        if(const auto at=std::ranges::find(inputs,id,[](auto value){return static_cast<unsigned>(value);});at!=inputs.end())
            inputs.erase(at);
        unset_decoration(id,spv::DecorationLocation);
        unset_decoration(id,spv::DecorationComponent);
        unset_decoration(id,spv::DecorationPatch);
        if(has_decoration(id,spv::DecorationBuiltIn)){
            unset_decoration(id,spv::DecorationBuiltIn);
            set_name(id,"x64arm_gl_missing_builtin_"+std::to_string(id));
        }
    }
    bool color_clamp{};
    bool raw_tessellation_factors{};
    bool device_buffer_fence{};
    std::set<unsigned> atomic_images;
    std::set<unsigned> writable_atomic_counter_buffers;
    static constexpr const char* fragment_state="x64arm__gl_fragment_output_state";
protected:
#include "glsl_fp64_lowering.inc"
    void cast_to_variable_store(unsigned target,std::string& text,const spirv_cross::SPIRType& type)override{
        if(raw_tessellation_factors){
            const auto* variable=maybe_get_backing_variable(target);
            const auto id=variable?static_cast<unsigned>(variable->self):target;
            if(has_decoration(id,spv::DecorationBuiltIn)){
                const auto builtin=get_decoration(id,spv::DecorationBuiltIn);
                if(builtin==spv::BuiltInTessLevelInner || builtin==spv::BuiltInTessLevelOuter)return;
            }
        }
        CompilerMSL::cast_to_variable_store(target,text,type);
    }
    void emit_instruction(const spirv_cross::Instruction& instruction)override{
        if(emit_fp64_instruction(instruction))return;
        const auto op=static_cast<spv::Op>(instruction.op);
        if(op==spv::OpMemoryBarrier){
            const auto semantics=evaluate_constant_u32(stream(instruction)[1]);
            constexpr unsigned classes=static_cast<unsigned>(spv::MemorySemanticsUniformMemoryMask)|spv::MemorySemanticsSubgroupMemoryMask|
                spv::MemorySemanticsWorkgroupMemoryMask|spv::MemorySemanticsCrossWorkgroupMemoryMask|
                spv::MemorySemanticsAtomicCounterMemoryMask|spv::MemorySemanticsImageMemoryMask|spv::MemorySemanticsOutputMemoryMask;
            const auto memory=semantics&classes;
            // glslang 的 Vulkan relaxed 路徑把計數器放入 storage buffer，兩種屏障都使用裝置記憶體。
            if(memory==spv::MemorySemanticsAtomicCounterMemoryMask || memory==spv::MemorySemanticsUniformMemoryMask){
                if(!device_buffer_fence){
                    add_header_line("#include <metal_atomic>");
                    device_buffer_fence=true;
                    force_recompile_guarantee_forward_progress();
                }
                statement("atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);");
                flush_all_atomic_capable_variables();
                return;
            }
        }
        if(op==spv::OpLoad){
            const auto* operands=stream(instruction);
            const auto* resource=maybe_get_backing_variable(operands[2]);
            if(resource && get_decoration(resource->self,spv::DecorationDescriptorSet)==gl_atomic_counter_descriptor_set){
                const auto& type=get_type(operands[0]);
                if(type.basetype==spirv_cross::SPIRType::UInt && type.width==32 && type.vecsize==1 &&
                   type.columns==1 && type.array.empty()){
                    // Vulkan relaxed 將 atomicCounter 轉為 volatile load。此處保留同一份緩衝區上的原子讀取。
                    emit_op(operands[0],operands[1],"atomic_load_explicit((const volatile device atomic_uint*)&"+
                        to_enclosed_expression(operands[2])+", memory_order_relaxed)",false);
                    flush_all_atomic_capable_variables();
                    return;
                }
            }
        }
        if(op==spv::OpImageTexelPointer){
            const auto* operands=stream(instruction);
            image_pointers_[operands[1]]=operands[2];
            CompilerMSL::emit_instruction(instruction);
            return;
        }
        unsigned pointer_index;
        switch(op){
        case spv::OpAtomicStore:pointer_index=0;break;
        case spv::OpAtomicLoad:case spv::OpAtomicExchange:case spv::OpAtomicCompareExchange:
        case spv::OpAtomicIIncrement:case spv::OpAtomicIDecrement:case spv::OpAtomicIAdd:
        case spv::OpAtomicISub:case spv::OpAtomicSMin:case spv::OpAtomicUMin:
        case spv::OpAtomicSMax:case spv::OpAtomicUMax:case spv::OpAtomicAnd:case spv::OpAtomicOr:case spv::OpAtomicXor:
            pointer_index=2;break;
        default:CompilerMSL::emit_instruction(instruction);return;
        }
        const auto* operands=stream(instruction);
        const auto pointer=operands[pointer_index];
        const auto target=image_pointers_.find(pointer);
        if(target==image_pointers_.end()){
        const auto* resource=maybe_get_backing_variable(pointer);
        if(op!=spv::OpAtomicLoad && resource &&
           get_decoration(resource->self,spv::DecorationDescriptorSet)==gl_atomic_counter_descriptor_set){
            if(get_execution_model()==spv::ExecutionModelVertex)
                throw std::invalid_argument("有光柵化輸出的 Metal 頂點階段需要獨立執行路徑才能更新原子計數器");
            writable_atomic_counter_buffers.insert(resource->self);
        }
            CompilerMSL::emit_instruction(instruction);
            return;
        }
        const auto& type=expression_type(target->second);
        const auto format=type.image.format;
        if(!gl_image_atomic_type(glsl_image_type(*this,type)) || format>=gl_image_formats.size() ||
           !gl_image_atomic_format(gl_image_formats[format]))
            throw std::invalid_argument("Metal 影像原子操作需要受支援維度的 R32I 或 R32UI 紋理");
        auto* resource=maybe_get_backing_variable(target->second);
        while(resource && resource->basevariable && resource->basevariable!=resource->self)
            resource=maybe_get_backing_variable(resource->basevariable);
        if(!resource || resource->storage!=spv::StorageClassUniformConstant ||
           get_decoration(resource->self,spv::DecorationDescriptorSet)!=gl_image_descriptor_set)
            throw std::invalid_argument("找不到 Metal 影像原子操作對應的紋理");
        atomic_images.insert(resource->self);

        // 遞增式原本可整理成逗號運算式，加入座標檢查後需保留為完整區塊。
        if(current_continue_block && !current_continue_block->complex_continue){
            get<spirv_cross::SPIRBlock>(current_continue_block->self).complex_continue=true;
            force_recompile_guarantee_forward_progress();
        }
        // SPIRV-Cross 保留原始影像與座標，以便同一個原生操作也適用於動態影像陣列索引。
        auto& expression=get<spirv_cross::SPIRExpression>(pointer);
        const auto original=expression.expression;
        const auto separator=original.find('@');
        if(separator==std::string::npos)throw std::invalid_argument("Metal 原子紋理缺少原生座標");
        const auto image=original.substr(0,separator);
        const auto coord="x64arm_image_atomic_coord_"+std::to_string(pointer);
        const auto dims=type.image.dim==spv::Dim3D?3U:type.image.dim==spv::Dim2D?2U:1U;
        const bool array=type.image.arrayed;
        constexpr std::array channels{".x",".y",".z"};
        constexpr std::array extents{".get_width()",".get_height()",".get_depth()"};
        std::string predicate;
        for(unsigned i=0;i<dims;++i){
            if(i)predicate+=" && ";
            predicate+=coord+(dims>1 || array?channels[i]:"")+" < "+image+extents[i];
        }
        if(array)predicate+=" && "+coord+channels[dims]+" < "+image+".get_array_size()";
        const auto result=pointer_index?operands[1]:0;
        bool hoisted=false;
        if(result){
            emit_op(operands[0],result,"{}",false);
            hoisted=hoisted_temporaries.insert(result).second;
        }
        begin_scope();
        statement("const auto ",coord," = ",original.substr(separator+1),";");
        statement("if (",predicate,")");
        begin_scope();
        expression.expression=image+"@"+coord;
        CompilerMSL::emit_instruction(instruction);
        get<spirv_cross::SPIRExpression>(pointer).expression=original;
        end_scope();
        end_scope();
        if(hoisted)hoisted_temporaries.erase(result);
    }
    void emit_fixup()override{
        CompilerMSL::emit_fixup();
        if(get_execution_model()!=spv::ExecutionModelFragment)return;
        std::string alpha="1.0f"; // 未寫出主色 alpha 時，規格未定義其值。
        if(entry_point_returns_stage_output()){
            const auto& output=get_stage_out_struct_type();
            for(unsigned i=0;i<output.member_types.size();++i){
                if(is_member_builtin(output,i,nullptr) || !has_member_decoration(output.self,i,spv::DecorationLocation))continue;
                const auto& value=get_type(output.member_types[i]);
                if(value.basetype!=spirv_cross::SPIRType::Float && value.basetype!=spirv_cross::SPIRType::Half)continue;
                const auto location=get_member_decoration(output.self,i,spv::DecorationLocation);
                if(location>=gl_draw_buffer_count)continue;
                // 附件位置決定箝位。alpha test 只使用同一位置的主來源，不讀取雙來源混色的次要輸出。
                const auto member=to_name(stage_out_var_id)+"."+to_member_name(output,i);
                const auto scalar=value.basetype==spirv_cross::SPIRType::Half?"half":"float";
                statement("if (",fragment_state,".color_clamp & ",1U<<location,"u) ",member,
                          " = clamp(",member,", ",scalar,"(0), ",scalar,"(1));");
                color_clamp=true;
                if(!location && !get_member_decoration(output.self,i,spv::DecorationIndex) && value.vecsize==4)
                    alpha="float("+member+".a)";
            }
        }
        // 用獨立變體讓停用 alpha test 的 Metal 管線維持原本的 early-Z 行為。
        statement("#if ",gl_fragment_alpha_test_macro.data());
        statement("x64arm__gl_alpha_test(",alpha,", ",fragment_state,");");
        statement("#endif");
    }
};
#include "glsl_raster_varyings.inc"
void bind_fragment_output_state(std::string& source,std::string_view entry,bool clamp){
    const auto signature=" "+std::string(entry)+"(";
    const auto at=source.find(signature);
    if(at==std::string::npos)throw std::invalid_argument("Metal 片段輸出狀態缺少著色器入口");
    const auto start=at+signature.size();
    std::string argument="constant x64arm__GlFragmentOutputState& "+std::string(GlRasterCompiler::fragment_state)+
        " [[buffer("+std::to_string(gl_fragment_output_state_buffer)+")]]";
    if(source.at(start)!=')')argument+=", ";
    if(!clamp)argument="\n#if "+std::string(gl_fragment_alpha_test_macro)+"\n"+argument+"\n#endif\n";
    source.insert(start,argument);
    constexpr std::string_view metal_namespace="using namespace metal;";
    const auto header=source.find(metal_namespace);
    if(header==std::string::npos)throw std::invalid_argument("Metal 片段輸出狀態缺少標準函式庫");
    const auto state=R"MSL(
struct x64arm__GlFragmentOutputState {
    uint color_clamp, alpha_function;
    float alpha_reference, alpha_scale;
};
)MSL";
    const auto test=R"MSL(
static inline void x64arm__gl_alpha_test(float alpha, constant x64arm__GlFragmentOutputState& state) {
    if (state.alpha_function & 65536u) alpha = 1.0f;
    float reference = state.alpha_reference;
    const float scale = abs(state.alpha_scale);
    if (scale != 0.0f) {
        const float minimum = state.alpha_scale < 0.0f ? -1.0f : 0.0f;
        alpha = round(clamp(alpha, minimum, 1.0f) * scale);
        reference = round(reference * scale);
    }
    bool pass = false;
    switch (state.alpha_function & 65535u) {
    case 0x201u: pass = alpha < reference; break;
    case 0x202u: pass = alpha == reference; break;
    case 0x203u: pass = alpha <= reference; break;
    case 0x204u: pass = alpha > reference; break;
    case 0x205u: pass = alpha != reference; break;
    case 0x206u: pass = alpha >= reference; break;
    case 0x207u: pass = true; break;
    }
    if (!pass) discard_fragment();
}
)MSL";
    source.insert(header+metal_namespace.size(),
        std::string(state)+"#if "+std::string(gl_fragment_alpha_test_macro)+"\n"+test+"#endif\n");
}
void sample_interpolation(spirv_cross::CompilerMSL& compiler,const spirv_cross::SPIRType& type){
    for(unsigned i=0;i<type.member_types.size();++i){
        compiler.unset_member_decoration(type.self,i,spv::DecorationCentroid);
        sample_interpolation(compiler,compiler.get_type(type.member_types[i]));
    }
}
struct GlStageInterfaceLocation {
    unsigned variable,id,member,location;
};

struct GlStageInterfaceRemap {
    std::vector<GlStageInterfaceLocation> locations;
    std::set<unsigned> undefined;
    std::set<unsigned> masked_outputs;
    std::vector<spirv_cross::MSLShaderInterfaceVariable> fragment_padding;
    GlFragmentDistanceLimits fragment_distances;
    struct BuiltinBlock {
        unsigned array_dimensions{};
        std::set<unsigned> missing_members;
    };
    std::map<unsigned,BuiltinBlock> builtin_blocks;
};

std::vector<unsigned> glsl_read_undefined_interpolants(std::span<const unsigned>,std::set<unsigned>);

GlStageInterfaceRemap glsl_fixed_vertex_interface(std::span<const unsigned> words,const LegacyInterface& legacy){
    spirv_cross::Compiler compiler(words.data(),words.size());
    GlStageInterfaceRemap remap;
    for(const auto& input:compiler.get_shader_resources().stage_inputs){
        auto name=std::string_view(input.name);
        std::optional<unsigned> location;
        if(!legacy.prefix.empty() && name.starts_with(legacy.prefix)){
            name.remove_prefix(legacy.prefix.size());
            if(legacy.fog && name=="fog")location=glsl_fixed_fog_location;
            else if(legacy.texture_coordinates && name=="texcoord")location=glsl_fixed_texture_location;
            else for(unsigned i=0;i<LegacyInterface::color_fields.size();++i){
                if(!(legacy.colors&(1U<<i)))continue;
                const auto base=std::string_view(LegacyInterface::color_fields[i]);
                if(name==base)location=i;
                else if(name.starts_with(base) && name.substr(base.size())=="_flat")
                    location=glsl_fixed_flat_color_location+i;
            }
        }
        if(location)remap.locations.push_back({input.id,input.id,UINT32_MAX,*location});
        else remap.undefined.insert(input.id);
    }
    return remap;
}

GlStageInterfaceRemap glsl_fixed_fragment_interface(std::span<const unsigned> words,std::string_view prefix){
    spirv_cross::Compiler compiler(words.data(),words.size());
    GlStageInterfaceRemap remap;
    for(const auto& output:compiler.get_shader_resources().stage_outputs){
        auto name=std::string_view(output.name);
        std::optional<unsigned> location;
        if(name.starts_with(prefix)){
            name.remove_prefix(prefix.size());
            if(name=="fog")location=glsl_fixed_fog_location;
            else if(name=="texcoord")location=glsl_fixed_texture_location;
            else for(unsigned i=0;i<LegacyInterface::color_fields.size();++i){
                const auto base=std::string_view(LegacyInterface::color_fields[i]);
                if(name==base)location=i;
                else if(name.starts_with(base) && name.substr(base.size())=="_flat")location=glsl_fixed_flat_color_location+i;
            }
        }
        if(location)remap.locations.push_back({output.id,output.id,UINT32_MAX,*location});
        else remap.masked_outputs.insert(output.id);
    }
    return remap;
}

void glsl_remap_stage_interface(GlRasterCompiler& compiler,const GlStageInterfaceRemap* remap){
    if(!remap)return;
    for(const auto id:remap->undefined)compiler.localize_undefined_input(id);
    for(const auto id:remap->masked_outputs)compiler.mask_user_raster_output(id);
    for(const auto& binding:remap->locations){
        if(binding.member==UINT32_MAX)compiler.set_decoration(binding.id,spv::DecorationLocation,binding.location);
        else compiler.set_member_decoration(binding.id,binding.member,spv::DecorationLocation,binding.location);
    }
    for(const auto& input:remap->fragment_padding)compiler.add_msl_shader_input(input);
}

std::string coverage_msl(std::span<const unsigned> words,spirv_cross::CompilerMSL::Options options,
    const spirv_cross::CompilerGLSL::Options& common,const GlslStage& stage,
    const spirv_cross::ShaderResources& resources,std::span<const FragmentOutputAssignment> assignments,
    const GlWideVaryingGroups& wide_varyings,bool& coverage_input,std::string_view default_block,
    const GlStageInterfaceRemap* remap,bool sample_rate=false){
    // 讓固定版本的 SPIRV-Cross 產生 sample_mask 輸出及與客體 shader 遮罩的 AND。
    // 只替換這次生成新增的常數。OpenGL 的 gl_SampleMaskIn 也必須排除已被固定覆蓋遮罩剔除的樣本。
    auto marker=0x8ae24b7cU;
    const auto hex=[](unsigned value){
        std::ostringstream text;text<<"0x"<<std::hex<<value;return text.str();
    };
    auto literal=hex(marker);
    while(stage.msl.find(literal)!=std::string::npos)literal=hex(++marker);
    GlRasterCompiler compiler(words.data(),words.size());
    glsl_remap_stage_interface(compiler,remap);
    options.additional_fixed_sample_mask=marker;
    options.force_sample_rate_shading=sample_rate;
    if(sample_rate){
        // Metal 即使逐樣本執行，未標記的 varying 仍取像素中心。保留 flat 與
        // no-perspective 語義，讓其他輸入跟著目前的樣本位置內插。
        for(const auto& input:resources.stage_inputs){
            if(compiler.has_decoration(input.id,spv::DecorationFlat))continue;
            compiler.unset_decoration(input.id,spv::DecorationCentroid);
            compiler.set_decoration(input.id,spv::DecorationSample);
            sample_interpolation(compiler,compiler.get_type(input.base_type_id));
        }
    }
    compiler.set_msl_options(options);
    compiler.set_common_options(common);
    decorate_fragment_outputs(compiler,assignments);
    assign_argument_resources(compiler,resources,default_block);
    assign_storage_resources(compiler,resources);
    assign_image_resources(compiler,resources);
    auto source=compiler.compile();
    glsl_raster_varyings(source,compiler,wide_varyings,stage.entry,false,
        remap?remap->fragment_distances:GlFragmentDistanceLimits{});
    if(compiler.color_clamp!=stage.color_clamp || compiler.needs_buffer_size_buffer()!=stage.storage_lengths)return {};
    for(std::size_t i=0;i<resources.sampled_images.size();++i){
        const auto id=resources.sampled_images[i].id;
        if(compiler.get_automatic_msl_resource_binding(id)!=stage.samplers[i].texture ||
           compiler.get_automatic_msl_resource_binding_secondary(id)!=stage.samplers[i].sampler)
            return {};
    }
    for(const auto& block:resources.uniform_buffers){
        const auto argument=compiler.get_automatic_msl_resource_binding(block.id);
        if(block.name==default_block){
            if(argument!=stage.buffer_index)return {};
        }else{
            const auto binding=std::find_if(stage.uniform_blocks.begin(),stage.uniform_blocks.end(),
                [&](const auto& entry){return entry.name==block.name;});
            if(binding==stage.uniform_blocks.end() || binding->argument!=argument)return {};
        }
    }
    const auto signature=" "+stage.entry+"(";
    const auto entry=source.find(signature);
    if(entry==std::string::npos || source.find(signature,entry+signature.size())!=std::string::npos)return {};
    auto argument=std::string("x64arm_sample_coverage");
    while(source.find(argument)!=std::string::npos)argument.push_back('_');
    const auto first_arg=entry+signature.size();
    std::string parameter="constant uint2& "+argument+" [[buffer("+std::to_string(gl_sample_coverage_buffer)+")]]";
    if(source.at(first_arg)!=')')parameter+=", ";
    source.insert(first_arg,parameter);
    bool assigned=false,used_input=false;
    for(auto at=source.find(literal);at!=std::string::npos;at=source.find(literal,at)){
        const std::string_view prefix(source.data(),at);
        if((prefix.ends_with(" = ") || prefix.ends_with(" &= ")) && source.at(at+literal.size())==';'){
            source.replace(at,literal.size(),argument+".x");
            assigned=true;
        }else if(prefix.ends_with(" & ")){
            source.replace(at,literal.size(),argument+".y");
            used_input=true;
        }else return {};
        at+=argument.size()+2;
    }
    coverage_input=assigned && used_input;
    return assigned?source:std::string{};
}
std::pair<std::size_t,std::size_t> msl_input_name_range(const std::string& source,std::size_t attribute){
    auto end=attribute;
    while(end && std::isspace(static_cast<unsigned char>(source[end-1])))--end;
    auto begin=end;
    while(begin && (source[begin-1]=='_' || std::isalnum(static_cast<unsigned char>(source[begin-1]))))--begin;
    if(begin==end)throw std::invalid_argument("Metal 片段輸入缺少參數名稱");
    return {begin,end-begin};
}
// 保留 SPIRV-Cross 片段函式本體的名稱，由入口先依 GL 光柵原點轉換 Y。
bool point_coord_msl(std::string& source,std::string_view entry_point){
    const auto attribute=source.find("[[point_coord]]");
    if(attribute==std::string::npos)return false;
    const auto signature=" "+std::string(entry_point)+"(";
    const auto entry=source.find(signature);
    const auto body=entry==std::string::npos?std::string::npos:source.find('{',entry);
    if(entry==std::string::npos || body==std::string::npos || attribute<=entry || attribute>=body)
        throw std::invalid_argument("Metal 點精靈的片段入口格式不符");
    const auto [name_begin,name_length]=msl_input_name_range(source,attribute);
    const auto name=source.substr(name_begin,name_length);
    std::string prefix="x64arm_point_coord_";
    while(source.find(prefix)!=std::string::npos)prefix.push_back('_');
    const auto input=prefix+"input",flip=prefix+"flip";
    source.insert(body+1,"\n    float2 "+name+" = float2("+input+".x, "+flip+
        " != 0u ? 1.0f - "+input+".y : "+input+".y);\n");
    source.replace(name_begin,name_length,input);
    source.insert(entry+signature.size(),"constant uint& "+flip+" [[buffer("+std::to_string(gl_point_coord_buffer)+")]], ");
    return true;
}
void sample_builtins_msl(std::string& source,std::string_view entry_point,bool sample_position){
    const auto signature=" "+std::string(entry_point)+"(";
    const auto entry=source.find(signature);
    const auto body=entry==std::string::npos?std::string::npos:source.find('{',entry);
    const auto attr=source.find("[[sample_id]]");
    if(body==std::string::npos || attr<=entry || attr>=body)
        throw std::invalid_argument("Metal 片段取樣索引入口格式不符");
    const auto [begin,length]=msl_input_name_range(source,attr);
    const auto original=source.substr(begin,length);
    std::string prefix="x64arm_sample_builtin_";
    while(source.find(prefix)!=std::string::npos)prefix.push_back('_');
    const auto native=prefix+"index",flags=prefix+"flags",position=prefix+"position";
    if(sample_position){
        const auto expression="get_sample_position("+original+")";
        const auto assignment=" = "+expression+";";
        const auto at=source.find(assignment,body);
        if(at==std::string::npos)throw std::invalid_argument("Metal 片段取樣位置入口格式不符");
        source.replace(at+3,expression.size(),position);
    }
    const auto enabled="("+flags+" & 1u) != 0u";
    std::string prologue="\n    const uint "+original+" = "+enabled+" ? "+native+" : 0u;\n";
    if(sample_position){
        prologue+="    float2 "+position+" = "+enabled+" ? get_sample_position("+native+") : float2(0.5f);\n";
        prologue+="    if (("+flags+" & 2u) != 0u) "+position+".y = 1.0f - "+position+".y;\n";
    }
    source.insert(body+1,prologue);
    source.replace(begin,length,native);
    source.insert(entry+signature.size(),"constant uint& "+flags+" [[buffer("+std::to_string(gl_sample_builtin_buffer)+")]], ");
}
unsigned collect_varying_slots(const GlRasterCompiler& compiler,const spirv_cross::SPIRType& type,
    std::string_view name,unsigned location,unsigned component,bool explicit_location,std::vector<GlslVarying>& slots){
    using Type=spirv_cross::SPIRType;
    const auto elements=array_count(type);
    unsigned next=location;
    for(unsigned element=0;element<elements;++element){
        const auto prefix=type.array.empty()?std::string(name):std::string(name)+"["+std::to_string(element)+"]";
        if(type.basetype==Type::Struct){
            const auto first=next;
            for(unsigned i=0;i<type.member_types.size();++i){
                if(compiler.has_member_decoration(type.self,i,spv::DecorationBuiltIn))continue;
                const auto member=compiler.get_member_name(type.self,i);
                const bool decorated=compiler.has_member_decoration(type.self,i,spv::DecorationLocation);
                const auto base=decorated?compiler.get_member_decoration(type.self,i,spv::DecorationLocation):next;
                const auto member_component=compiler.get_member_decoration(type.self,i,spv::DecorationComponent);
                const auto at=decorated && element?base+(first-location):base;
                next=std::max(next,collect_varying_slots(compiler,compiler.get_type(type.member_types[i]),
                    prefix+"."+member,at,member_component,explicit_location || decorated,slots));
            }
            continue;
        }
        const auto stride=type.width==64 && type.vecsize>2?2U:1U;
        for(unsigned column=0;column<type.columns;++column){
            auto key=type.columns==1?prefix:prefix+"["+std::to_string(column)+"]";
            const auto scalar=compiler.fp64_type(type)?Type::Double:type.basetype;
            slots.push_back({std::move(key),next,component,static_cast<unsigned>(scalar),type.width,
                type.vecsize,explicit_location});
            next+=stride;
        }
    }
    return next;
}
#include "glsl_feedback_capture.inc"
#include "glsl_tessellation.inc"
std::vector<unsigned> glsl_translation_words(const glslang::TIntermediate& intermediate){
    std::vector<unsigned> words;
    glslang::SpvOptions options;
    options.disableOptimizer=true;
    glslang::GlslangToSpv(intermediate,words,&options);
    return words;
}

GlslStage translate(const std::vector<unsigned>& words,std::uint32_t stage,const Defaults& defaults,
                    const GlslFragmentBindings& declared,const GlslFragmentBindings& requested,bool upgraded,
                    std::string_view default_block,std::span<const GlslProgramVariable> varying_declarations,
                    GlslTransformFeedbackLayout& feedback,GlTessellationBuild* tessellation,
                    const GlStageInterfaceRemap* remap=nullptr){
    bool image_atomics=false;
    for(std::size_t at=5;at<words.size();at+=words[at]>>16)
        image_atomics|=(words[at]&0xffffU)==spv::OpImageTexelPointer;
    GlRasterCompiler compiler(words);auto opts=compiler.get_msl_options();opts.platform=spirv_cross::CompilerMSL::Options::macOS;opts.argument_buffers=true;opts.argument_buffers_tier=spirv_cross::CompilerMSL::Options::ArgumentBuffersTier::Tier2;opts.force_active_argument_buffer_resources=true;opts.pad_fragment_output_components=true;opts.texture_buffer_native=true;opts.texture_1D_as_2D=true;opts.buffer_size_buffer_index=gl_storage_length_argument;
    glsl_remap_stage_interface(compiler,remap);
    if(image_atomics)opts.set_msl_version(3,1);
    else opts.set_msl_version(2,3);
    const auto resources=compiler.get_shader_resources();
    const bool tess_vertex=tessellation && stage==gl_vertex_shader;
    const bool tess_evaluation=tessellation && stage==gl_tess_evaluation_shader;
    const bool tess_feedback=tess_evaluation && tessellation->layout.feedback;
    auto feedback_semantics=tess_feedback?gl_feedback_semantics(compiler,resources):std::map<unsigned,GlFeedbackSemantic>{};
    const bool tess_control=tessellation && stage==gl_tess_control_shader;
    const bool raster_vertex=stage==gl_vertex_shader || tess_evaluation;
    const auto reconcile_tessellation=[&](GlRasterCompiler& target,std::string& source){
        glsl_tessellation_patch_reference(target,source,tess_control);
        const bool vertex_input=tess_control || !tessellation->layout.control_points;
        const auto& expected=vertex_input?tessellation->vertices:tessellation->controls;
        const bool has_predecessor=vertex_input?tessellation->has_vertices:tessellation->has_controls;
        if(has_predecessor && !glsl_tessellation_reconcile_input(target,target.tessellation_input_type(false),source,expected,bool(remap))){
            const auto dump=[](const GlTessellationInterface& fields){
                std::ostringstream values;
                for(const auto& field:fields)values<<" ("<<field.location<<","<<field.builtin<<","<<field.base<<","<<field.width<<","<<field.rows<<")";
                return values.str();
            };
            throw std::invalid_argument("Metal 細分階段的控制點緩衝布局不一致，階段="+std::to_string(stage)+
                "，輸出"+dump(expected)+"，輸入"+dump(glsl_tessellation_fields(target,target.tessellation_input_type(false))));
        }
        if(tess_evaluation && tessellation->has_controls &&
           !glsl_tessellation_reconcile_input(target,target.tessellation_input_type(true),source,tessellation->patches,bool(remap)))
            throw std::invalid_argument("Metal 細分階段的 patch 常數布局不一致");
    };
    const auto configure_tessellation=[&](GlRasterCompiler& target){
        if(!tess_control && !tess_evaluation)return;
        if(remap)target.update_active_builtins();
        const bool triangles=tessellation->layout.domain==GlTessellationDomain::triangles;
        if(tess_control){
            target.set_execution_mode(triangles?spv::ExecutionModeTriangles:spv::ExecutionModeQuads);
            glsl_tessellation_add_inputs(target,tessellation->vertices,false,bool(remap));
        }else{
            const auto points=tessellation->layout.control_points;
            target.set_execution_mode(spv::ExecutionModeOutputVertices,points?points:gl_patch_vertex_limit);
            if(tessellation->layout.domain==GlTessellationDomain::isolines){
                target.unset_execution_mode(spv::ExecutionModeIsolines);
                target.set_execution_mode(spv::ExecutionModeQuads);
            }
            glsl_tessellation_add_inputs(target,points?tessellation->controls:tessellation->vertices,false,bool(remap));
            glsl_tessellation_add_inputs(target,tessellation->patches,true,bool(remap));
        }
        target.raw_tessellation_factors=true;
        target.add_header_line(glsl_raw_tessellation_factors(triangles));
    };
    if(tess_vertex){
        std::array<bool,31> occupied{};
        occupied[0]=occupied[gl_feedback_capture_argument]=occupied[gl_storage_length_argument]=true;
        unsigned ordinary_buffers=0,atomic_buffers=0;
        for(const auto& block:resources.storage_buffers){
            if(compiler.get_decoration(block.id,spv::DecorationDescriptorSet)==gl_atomic_counter_descriptor_set)++atomic_buffers;
            else ordinary_buffers+=array_count(compiler.get_type(block.type_id));
        }
        std::fill_n(occupied.begin()+gl_storage_buffer_argument,std::min(ordinary_buffers,gl_stage_storage_blocks),true);
        std::fill_n(occupied.begin()+gl_atomic_counter_buffer_argument,std::min(atomic_buffers,gl_stage_atomic_counter_buffers),true);
        for(const auto& attribute:resources.stage_inputs){
            const auto location=compiler.get_decoration(attribute.id,spv::DecorationLocation);
            if(location>=16 || compiler.get_type(attribute.type_id).columns!=1)
                throw std::invalid_argument("細分頂點輸入無法配置 Metal stage-in");
            occupied[15+location]=true;
        }
        const auto slot=std::ranges::find(occupied,false);
        if(slot==occupied.end())throw std::invalid_argument("細分頂點缺少 Metal 索引緩衝槽位");
        opts.vertex_for_tessellation=opts.capture_output_to_buffer=true;
        opts.vertex_index_type=spirv_cross::CompilerMSL::Options::IndexType::UInt32;
        opts.shader_output_buffer_index=gl_feedback_capture_argument;
        opts.shader_index_buffer_index=static_cast<unsigned>(slot-occupied.begin());
        tessellation->layout.vertex_index_buffer=opts.shader_index_buffer_index;
    }else if(tess_control || tess_evaluation){
        opts.multi_patch_workgroup=tess_control;
        opts.raw_buffer_tese_input=tess_evaluation;
        if(tess_evaluation)opts.enable_point_size_builtin=tessellation->layout.point_mode;
        opts.indirect_params_buffer_index=gl_tess_params_buffer;
        opts.shader_input_buffer_index=gl_tess_input_buffer;
        opts.shader_output_buffer_index=gl_tess_output_buffer;
        opts.shader_patch_output_buffer_index=gl_tess_patch_output_buffer;
        opts.shader_patch_input_buffer_index=gl_tess_patch_input_buffer;
        opts.shader_tess_factor_buffer_index=gl_tess_raw_factor_buffer;
        configure_tessellation(compiler);
    }
    compiler.set_msl_options(opts);
    auto common=compiler.get_common_options();
    GlslStage out;out.stage=stage;
    if(stage==gl_compute_shader){
        for(unsigned i=0;i<out.workgroup_size.size();++i)
            out.workgroup_size[i]=compiler.get_execution_mode_argument(spv::ExecutionModeLocalSize,i);
        if(!gl_valid_compute_local_size(out.workgroup_size))
            throw std::invalid_argument("GLSL compute 工作群組大小超過限制");
    }
    const auto& varyings=raster_vertex?resources.stage_outputs:resources.stage_inputs;
    GlWideVaryingGroups wide_varyings;
    for(const auto& varying:varyings){
        if(remap && remap->masked_outputs.contains(varying.id))continue;
        const auto& type=compiler.get_type(varying.type_id);
        const auto block=compiler.get_name(varying.base_type_id);
        const auto name=type.basetype==spirv_cross::SPIRType::Struct && !block.empty()?block:varying.name;
        if(compiler.has_decoration(varying.id,spv::DecorationBuiltIn) || name.starts_with("gl_"))continue;
        const auto declaration=std::ranges::find_if(varying_declarations,[&](const auto& item){
            return item.name==name || (item.name.ends_with("[0]") && std::string_view(item.name).substr(0,item.name.size()-3)==name);
        });
        const bool explicit_location=declaration!=varying_declarations.end() && declaration->location>=0;
        const auto first=out.varyings.size();
        collect_varying_slots(compiler,type,name,compiler.get_decoration(varying.id,spv::DecorationLocation),
            compiler.get_decoration(varying.id,spv::DecorationComponent),explicit_location,out.varyings);
        const auto added=std::span<const GlslVarying>(out.varyings).subspan(first);
        if(std::ranges::any_of(added,[](const auto& slot){return slot.width==64;})){
            auto& group=wide_varyings[varying.id];
            group.assign(added.begin(),added.end());
            std::ranges::sort(group,{},[](const auto& slot){return std::pair{slot.location,slot.component};});
        }
    }
    // SPIRV-Cross 會改寫 Metal 保留字，GL 的位置查詢與初值仍使用原始成員名稱。
    std::vector<std::string> uniform_names;
    for(const auto& block:resources.uniform_buffers){
        if(block.name!=default_block)continue;
        const auto& type=compiler.get_type(block.base_type_id);
        uniform_names.reserve(type.member_types.size());
        for(unsigned index=0;index<type.member_types.size();++index)
            uniform_names.push_back(compiler.get_member_name(type.self,index));
        break;
    }
    if(raster_vertex && !tess_vertex){
        compiler.update_active_builtins();
        out.viewport_index=compiler.has_active_builtin(spv::BuiltInViewportIndex,spv::StorageClassOutput);
    }
    std::vector<FragmentOutputAssignment> assignments;
    bool sample_position=false;
    if(stage==0x8b30){
        compiler.update_active_builtins();
        sample_position=compiler.has_active_builtin(spv::BuiltInSamplePosition,spv::StorageClassInput);
        out.sample_builtins=sample_position || compiler.has_active_builtin(spv::BuiltInSampleId,spv::StorageClassInput);
        out.flat_inputs=std::any_of(resources.stage_inputs.begin(),resources.stage_inputs.end(),[&](const auto& input){
            if(compiler.has_decoration(input.id,spv::DecorationFlat))return true;
            const auto& type=compiler.get_type(input.base_type_id);
            for(unsigned i=0;i<type.member_types.size();++i)
                if(compiler.has_member_decoration(type.self,i,spv::DecorationFlat))return true;
            return false;
        });
        assignments=fragment_assignments(compiler,declared,requested,upgraded);
        decorate_fragment_outputs(compiler,assignments);
        for(const auto& item:assignments)if(!item.legacy)out.fragment_outputs.push_back(item.output);
    }
    if(!resources.atomic_counters.empty())throw std::invalid_argument("GLSL 原子計數器未轉換為裝置緩衝區");
    assign_argument_resources(compiler,resources,default_block);
    assign_storage_resources(compiler,resources);
    assign_image_resources(compiler,resources);
    out.msl=compiler.compile();
    if(tess_vertex){
        gl_feedback_local_interfaces(out.msl,compiler,resources);
        tessellation->vertices=glsl_tessellation_fields(compiler,compiler.feedback_output_type());
        tessellation->has_vertices=true;
    }else if(tess_control || tess_evaluation){
        reconcile_tessellation(compiler,out.msl);
        if(tess_control){
            tessellation->controls=glsl_tessellation_fields(compiler,compiler.feedback_output_type());
            tessellation->patches=glsl_tessellation_fields(compiler,compiler.tessellation_patch_output_type());
            tessellation->has_controls=true;
        }
    }
    out.device_buffer_fence=compiler.device_buffer_fence;
    out.storage_lengths=compiler.needs_buffer_size_buffer();
    for(const auto& image:resources.storage_images){
        const auto slot=compiler.get_automatic_msl_resource_binding(image.id);
        if(slot==UINT32_MAX)continue;
        const auto& type=compiler.get_type(image.type_id);
        if(type.image.format>=gl_image_formats.size())
            throw std::invalid_argument("GLSL storage image 格式無法映射至 Metal");
        const unsigned access=compiler.atomic_images.contains(image.id)?gl_image_atomic_access:
            (compiler.has_decoration(image.id,spv::DecorationNonReadable)?0U:gl_image_read) |
            (compiler.has_decoration(image.id,spv::DecorationNonWritable)?0U:gl_image_write);
        out.images.push_back({image.name,slot,array_count(type),glsl_image_type(compiler,type),
            gl_image_formats[type.image.format],access});
    }
    for(const auto& block:resources.storage_buffers){
        const auto argument=compiler.get_automatic_msl_resource_binding(block.id);
        if(argument==UINT32_MAX)continue; // 未進入端點的宣告不需要宿主資源。
        if(compiler.get_decoration(block.id,spv::DecorationDescriptorSet)==gl_atomic_counter_descriptor_set){
            std::string_view name=block.name;
            if(!name.starts_with(gl_atomic_counter_block_prefix) ||
               name.size()<=gl_atomic_counter_block_prefix.size() || name[gl_atomic_counter_block_prefix.size()]!='_')
                throw std::invalid_argument("GLSL 原子計數器區塊缺少 GL 繫結索引");
            name.remove_prefix(gl_atomic_counter_block_prefix.size()+1);
            unsigned binding=0;
            const auto [end,status]=std::from_chars(name.data(),name.data()+name.size(),binding);
            if(status!=std::errc{} || end!=name.data()+name.size() || binding>=gl_atomic_counter_binding_count ||
               argument<gl_atomic_counter_buffer_argument ||
               argument>=gl_atomic_counter_buffer_argument+gl_stage_atomic_counter_buffers)
                throw std::invalid_argument("GLSL 原子計數器區塊超出可用繫結範圍");
            out.atomic_counter_buffers.push_back({argument,binding,compiler.writable_atomic_counter_buffers.contains(block.id)});
            continue;
        }
        const auto count=array_count(compiler.get_type(block.type_id));
        const auto& type=compiler.get_type(block.base_type_id);
        const auto size=compiler.get_declared_struct_size_runtime_array(type,1);
        if(argument<gl_storage_buffer_argument || argument+count>gl_storage_buffer_argument+gl_stage_storage_blocks ||
           size>gl_storage_block_limit)throw std::invalid_argument("Metal shader storage block 超出配置限制");
        const bool writable=!compiler.get_buffer_block_flags(block.id).get(spv::DecorationNonWritable);
        out.storage_blocks.push_back({block.name,argument,count,static_cast<unsigned>(size),writable});
    }
    out.entry=compiler.get_cleansed_entry_point_name("main",execution_model(stage));
    const auto finish_tessellation=[&](std::string& source,GlRasterCompiler& target,std::map<unsigned,GlFeedbackSemantic> semantics){
        if(!tess_evaluation)return;
        if(!tessellation->layout.control_points)glsl_dynamic_tessellation_points(source,out.entry,gl_patch_vertex_limit);
        if(tessellation->layout.expands_primitives())glsl_expanded_tessellation_vertex(source,out.entry,tessellation->layout);
        if(tess_feedback)glsl_tess_feedback_capture(source,out.entry,target,resources,std::move(semantics),feedback);
    };
    if(raster_vertex && !tess_vertex){
        GlRasterCompiler flipped(words);
        glsl_remap_stage_interface(flipped,remap);
        configure_tessellation(flipped);
        flipped.set_msl_options(opts);
        common.vertex.flip_vert_y=true;
        flipped.set_common_options(common);
        assign_argument_resources(flipped,resources,default_block);
        assign_storage_resources(flipped,resources);
        assign_image_resources(flipped,resources);
        auto flipped_semantics=tess_feedback?gl_feedback_semantics(flipped,resources):std::map<unsigned,GlFeedbackSemantic>{};
        out.flipped_msl=flipped.compile();
        if(tess_evaluation)reconcile_tessellation(flipped,out.flipped_msl);
        for(const auto& block:resources.uniform_buffers)
            if(flipped.get_automatic_msl_resource_binding(block.id)!=compiler.get_automatic_msl_resource_binding(block.id))
                throw std::invalid_argument("Metal 頂點翻轉版本的 uniform 綁定不一致");
        finish_tessellation(out.flipped_msl,flipped,std::move(flipped_semantics));
        glsl_raster_varyings(out.flipped_msl,flipped,wide_varyings,out.entry,true);
    }
    finish_tessellation(out.msl,compiler,std::move(feedback_semantics));
    if((raster_vertex && !tess_vertex) || stage==gl_fragment_shader)
        glsl_raster_varyings(out.msl,compiler,wide_varyings,out.entry,raster_vertex,
            remap?remap->fragment_distances:GlFragmentDistanceLimits{});
    out.color_clamp=compiler.color_clamp;
    if(!tess_control && !tess_evaluation)for(const auto& attr:resources.stage_inputs){
        const auto& type=compiler.get_type(attr.type_id);
        using Scalar=spirv_cross::SPIRType;
        const auto scalar=type.basetype==Scalar::Int?0x1404U:type.basetype==Scalar::UInt?0x1405U:0x1406U;
        out.attributes.push_back({attr.name,compiler.get_decoration(attr.id,spv::DecorationLocation),type.vecsize,type.columns,scalar});
    }
    for(const auto& sampler:resources.sampled_images){
        const auto& type=compiler.get_type(sampler.type_id);
        unsigned gl_type=type.image.dim==spv::Dim3D?0x8b5fU:0x8b5eU;
        if(type.image.dim==spv::Dim1D)gl_type=0x8b5d;
        if(type.image.arrayed && !type.image.ms){
            if(type.image.depth || compiler.get_type(type.image.type).basetype!=spirv_cross::SPIRType::Float)
                throw std::invalid_argument("目前 GLSL 陣列貼圖支援浮點取樣");
            if(type.image.dim==spv::Dim1D)gl_type=0x8dc0;
            else if(type.image.dim==spv::Dim2D)gl_type=0x8dc1;
        }
        if(type.image.dim==spv::DimBuffer){
            using Scalar=spirv_cross::SPIRType;
            const auto scalar=compiler.get_type(type.image.type).basetype;
            gl_type=scalar==Scalar::Int?0x8dd0U:scalar==Scalar::UInt?0x8dd8U:0x8dc2U;
        }
        if(type.image.dim==spv::DimCube){
            if(type.image.depth ||
               compiler.get_type(type.image.type).basetype!=spirv_cross::SPIRType::Float)
                throw std::invalid_argument("目前 GLSL 立方體貼圖支援浮點 samplerCube");
            gl_type=type.image.arrayed?0x900cU:0x8b60U;
        }
        if(type.image.ms){
            using Scalar=spirv_cross::SPIRType;
            const auto scalar=compiler.get_type(type.image.type).basetype;
            gl_type=(type.image.arrayed?0x910bU:0x9108U)+(scalar==Scalar::Int?1U:scalar==Scalar::UInt?2U:0U);
        }
        out.samplers.push_back({sampler.name,compiler.get_automatic_msl_resource_binding(sampler.id),
            compiler.get_automatic_msl_resource_binding_secondary(sampler.id),array_count(type),gl_type});
    }
    unsigned uniform_block_count=0;
    for(const auto& block:resources.uniform_buffers){
        const auto& type=compiler.get_type(block.base_type_id);
        const auto argument=compiler.get_automatic_msl_resource_binding(block.id);
        if(block.name!=default_block){
            const auto count=array_count(compiler.get_type(block.type_id));
            const auto size=compiler.get_declared_struct_size(type);
            if(count>gl_stage_uniform_blocks-uniform_block_count || size>gl_uniform_block_limit)
                throw std::invalid_argument("GLSL uniform block 超出實作上限");
            if(argument==UINT32_MAX)throw std::invalid_argument("Metal uniform block 缺少 argument 綁定");
            out.uniform_blocks.push_back({block.name,argument,count,static_cast<unsigned>(size)});
            uniform_block_count+=count;
            continue;
        }
        out.buffer_index=argument;
        out.initial_uniforms.resize(compiler.get_declared_struct_size(type));
        if(uniform_names.size()!=type.member_types.size())
            throw std::invalid_argument("Metal 改寫後的 uniform 成員與原始介面不符");
        for(unsigned index=0;index<type.member_types.size();++index){const auto& member=compiler.get_type(type.member_types[index]);GlslUniform u;u.name=std::move(uniform_names[index]);u.offset=compiler.type_struct_member_offset(type,index);u.components=member.vecsize;u.columns=member.columns;u.count=array_count(member);
            using Type=spirv_cross::SPIRType;u.type=compiler.fp64_type(member)?0x140a:member.basetype==Type::Float?0x1406:member.basetype==Type::Int?0x1404:member.basetype==Type::UInt?0x1405:member.basetype==Type::Boolean?0x8b56:0;
            const auto width=gl_uniform_scalar_size(u.type);
            if(!u.type || member.width!=width*8)throw std::invalid_argument("目前 GLSL uniform 型別尚未提供 Metal layout");
            if(!member.array.empty())u.array_stride=compiler.type_struct_member_array_stride(type,index);if(u.columns>1)u.matrix_stride=compiler.type_struct_member_matrix_stride(type,index);
            if(const auto found=defaults.find(u.name);found!=defaults.end()){
                const auto& initial=found->second;for(unsigned a=0;a<u.count;++a)for(unsigned c=0;c<u.columns;++c)for(unsigned r=0;r<u.components;++r){const auto source=(a*u.columns+c)*u.components+r;const auto at=u.offset+a*u.array_stride+c*u.matrix_stride+r*width;
                    if(source>=initial.size() || at+width>out.initial_uniforms.size())throw std::invalid_argument("GLSL uniform 初始化 layout 不一致");std::memcpy(out.initial_uniforms.data()+at,&initial[source],width);}}
            out.uniforms.push_back(std::move(u));
        }
    }
    if(stage==0x8b30){
        try{out.coverage_msl=coverage_msl(words,opts,common,out,resources,assignments,wide_varyings,out.coverage_input,default_block,remap);}
        catch(const spirv_cross::CompilerError&){out.coverage_input=false;}
        try{
            bool sample_coverage_input=false;
            out.sample_msl=coverage_msl(words,opts,common,out,resources,assignments,wide_varyings,sample_coverage_input,default_block,remap,true);
            if(!out.sample_msl.empty() && sample_coverage_input!=out.coverage_input)
                throw std::invalid_argument("Metal 各取樣率的片段覆蓋遮罩輸入不一致");
        }
        catch(const spirv_cross::CompilerError&){out.sample_msl.clear();}
        out.point_coord_input=point_coord_msl(out.msl,out.entry);
        for(auto* variant:{&out.coverage_msl,&out.sample_msl}){
            if(!variant->empty() && point_coord_msl(*variant,out.entry)!=out.point_coord_input)
                throw std::invalid_argument("Metal 多重取樣與一般片段的點精靈輸入不一致");
        }
        if(out.sample_builtins)for(auto* source:{&out.msl,&out.coverage_msl,&out.sample_msl})
            if(!source->empty())sample_builtins_msl(*source,out.entry,sample_position);
        // 最後插入條件參數。深度專用或空片段的其他變體可能原本沒有參數。
        for(auto* source:{&out.msl,&out.coverage_msl,&out.sample_msl})
            if(!source->empty())bind_fragment_output_state(*source,out.entry,out.color_clamp);
    }
    if(stage==gl_vertex_shader && !tess_vertex)try{
        glsl_feedback_capture(words,compiler,out,opts,resources,default_block,feedback);
    }catch(const std::bad_alloc&){throw;}
     catch(const std::exception& failure){feedback.capture_log=failure.what();}
    return out;
}
#include "glsl_uniform_blocks.inc"
#include "glsl_storage_blocks.inc"
#include "glsl_transform_feedback.inc"
}
static GlslResult validate_glsl_uncached(const GlslSource& source){
    std::lock_guard lock(compiler_mutex);
    GlslResult result;
    try{
        initialize();
        const auto lowered=gl_subroutine_lower(std::span(&source,1),false,result.log);
        result.success=bool(parse(lowered.sources.empty()?source:lowered.sources.front(),false,result.log));
    }catch(const std::exception& e){result.log+=e.what();}
    return result;
}
static GlslResult link_glsl_uncached(std::span<const GlslSource> sources,const GlslFragmentBindings& bindings,
                                    const GlslTransformFeedbackRequest& feedback,bool separable){std::lock_guard lock(compiler_mutex);GlslResult result;try{
    initialize();std::vector<std::unique_ptr<glslang::TShader>> original,shaders;glslang::TProgram validation,program;std::map<std::uint32_t,Defaults> defaults;
    auto subroutines=gl_subroutine_lower(sources,true,result.log);
    if(!subroutines.sources.empty())sources=subroutines.sources;
    const auto compute=std::ranges::count(sources,gl_compute_shader,&GlslSource::stage);
    if(compute && static_cast<std::size_t>(compute)!=sources.size()){
        result.log="運算著色器與繪圖著色器必須連結至個別的程式";
        return result;
    }
    bool storage_blocks=false;
    for(const auto& source:sources){
        auto shader=parse(source,false,result.log,&defaults[source.stage],"x64arm_uniforms",&storage_blocks);
        if(!shader)return result;
        validation.addShader(shader.get());
        original.push_back(std::move(shader));
    }
    if(!validation.link(EShMsgDefault)){result.log+=validation.getInfoLog();return result;}
    result.tessellation=glsl_tessellation_layout(validation,separable);
    const bool tessellated=result.tessellation.active || result.tessellation.control_points;
    const bool fixed_fragment=!separable && !tessellated && validation.getIntermediate(EShLangVertex) &&
        !validation.getIntermediate(EShLangFragment);
    const auto raster_stage=tessellated?gl_tess_evaluation_shader:gl_vertex_shader;
    const auto raster_language=language(raster_stage);
    result.feedback=glsl_feedback_layout(validation.getIntermediate(raster_language),feedback);
    const bool capture_vertex=std::ranges::any_of(result.feedback.varyings,[](const auto& varying){return varying.type!=0;});
    result.tessellation.feedback=capture_vertex && result.tessellation.active;
    FragmentLayouts layouts;
    SampleCountUse sample_count;
    if(auto* fragment=validation.getIntermediate(EShLangFragment);fragment && fragment->getTreeRoot()){
        fragment->getTreeRoot()->traverse(&layouts);
        fragment->getTreeRoot()->traverse(&sample_count);
    }
    const bool upgraded=std::any_of(sources.begin(),sources.end(),[](const auto& source){
        return source.stage==0x8b30 && legacy_upgrade(source).has_value();
    });
    LegacyInterface legacy_interface;
    legacy_interface.fixed_vertex=!separable && validation.getIntermediate(EShLangFragment) &&
        !validation.getIntermediate(EShLangVertex) && !validation.getIntermediate(EShLangTessEvaluation);
    for(const auto stage:{gl_vertex_shader,gl_fragment_shader}){
        auto* intermediate=validation.getIntermediate(language(stage));
        if(intermediate && intermediate->getVersion()<140 && intermediate->getProfile()!=EEsProfile && intermediate->getTreeRoot()){
            LegacyInterfaceUse used(legacy_interface,stage==gl_vertex_shader);
            intermediate->getTreeRoot()->traverse(&used);
        }
    }
    const auto avoid_legacy_collision=[&](std::string& prefix){
        while(std::ranges::any_of(sources,[&](const auto& source){
            return source.source.find(prefix)!=std::string::npos || source.preamble.find(prefix)!=std::string::npos;
        }))prefix+="_";
    };
    if(legacy_interface.colors || legacy_interface.fog || legacy_interface.texture_coordinates)
        avoid_legacy_collision(legacy_interface.prefix);
    if(legacy_interface.matrices)avoid_legacy_collision(legacy_interface.matrix_prefix);
    if(legacy_interface.attributes)avoid_legacy_collision(legacy_interface.attribute_prefix);
    // OpenGL 查詢使用原始程式的活躍變數，排除 Metal 改寫過程注入的欄位與介面。
    const int block_reflection=glsl_reflection_options|(storage_blocks?EShReflectionStrictArraySuffix:0);
    if(!validation.buildReflection(block_reflection|EShReflectionUnwrapIOBlocks|EShReflectionIntermediateIO)){
        result.log+="無法建立 GLSL 程式反射";return result;
    }
    const auto add_active=[](auto& variables,const glslang::TObjectReflection& item,bool uniform){
        if(item.glDefineType<=0 || item.size<=0)return;
        GlslActiveVariable variable{item.name,static_cast<std::uint32_t>(item.glDefineType),static_cast<std::uint32_t>(item.size),
            glsl_stage_flags(item.stages),uniform?item.index:-1};
        const auto& qualifier=item.getType()->getQualifier();
        if(uniform && item.index<0 && qualifier.hasLocation())variable.location=qualifier.layoutLocation;
        variables.push_back(std::move(variable));
    };
    std::map<std::string,unsigned,std::less<>> image_bindings;
    std::array<int,gl_atomic_counter_binding_count> counter_buffers;
    counter_buffers.fill(-1);
    std::array<std::set<std::string,std::less<>>,gl_shader_stage_count> active_selectors;
    for(int index=0;index<validation.getNumLiveUniformVariables();++index){
        const auto& uniform=validation.getUniform(index);
        auto selector=std::string_view(uniform.name);
        if(selector.ends_with("[0]"))selector.remove_suffix(3);
        bool internal=false;
        for(unsigned stage=0;stage<subroutines.stages.size();++stage){
            const auto& prefix=subroutines.stages[stage].reflected.selector_prefix;
            if(prefix.empty() || !selector.starts_with(prefix))continue;
            active_selectors[stage].emplace(selector);
            internal=true;
            break;
        }
        if(internal)continue;
        if(uniform.name!="gl_NumSamples")add_active(result.active_uniforms,uniform,true);
        if(gl_image_uniform(uniform.glDefineType) && uniform.getBinding()>=0){
            auto name=uniform.name;
            if(name.ends_with("[0]"))name.resize(name.size()-3);
            image_bindings.emplace(std::move(name),static_cast<unsigned>(uniform.getBinding()));
        }
        if(uniform.glDefineType==gl_unsigned_int_atomic_counter && uniform.size>0){
            auto& active=result.active_uniforms.back();
            const auto& type=*uniform.getType();
            const auto offset=type.getQualifier().layoutOffset;
            const auto binding=static_cast<unsigned>(std::max(0,uniform.getBinding()));
            const auto stride=type.isArray()?static_cast<unsigned>(std::max(4,uniform.arrayStride)):0U;
            const auto extent=static_cast<std::uint64_t>(active.count-1)*stride+4;
            if(binding>=gl_atomic_counter_binding_count || offset<0 || offset%4 ||
               static_cast<unsigned>(offset)>=gl_atomic_counter_buffer_limit ||
               extent>gl_atomic_counter_buffer_limit-static_cast<unsigned>(offset))
                throw std::invalid_argument("GLSL 原子計數器位移超出緩衝區限制");
            auto& at=counter_buffers[binding];
            if(at<0){
                at=static_cast<int>(result.atomic_counter_buffers.size());
                result.atomic_counter_buffers.push_back({{},0,binding,0,{}});
            }
            auto& block=result.atomic_counter_buffers[at];
            block.data_size=std::max(block.data_size,static_cast<unsigned>(offset)+static_cast<unsigned>(extent));
            block.stages|=active.stages;
            block.uniforms.push_back(static_cast<unsigned>(result.active_uniforms.size()-1));
            active.block=-1;
            active.offset=offset;
            active.array_stride=static_cast<int>(stride);
            active.matrix_stride=0;
            active.location=-1;
            active.atomic_counter_buffer=at;
        }
    }
    for(unsigned stage=0;stage<subroutines.stages.size();++stage)
        gl_subroutine_reflect(subroutines.stages[stage],active_selectors[stage]);
    if(validation.getIntermediate(EShLangVertex))for(int index=0;index<validation.getNumLiveAttributes();++index)
        add_active(result.active_attributes,validation.getPipeInput(index),false);
    const auto add_interface=[](auto& variables,const glslang::TObjectReflection& item){
        if(item.glDefineType<=0 || item.size<=0)return;
        const auto& type=*item.getType();
        const auto& qualifier=type.getQualifier();
        GlslProgramVariable variable{item.name,static_cast<unsigned>(item.glDefineType),
            static_cast<unsigned>(item.size),glsl_stage_flags(item.stages),
            static_cast<unsigned>(std::max(1,type.getMatrixCols()))};
        if(!variable.name.starts_with("gl_")){
            if(qualifier.hasLocation())variable.location=qualifier.layoutLocation;
            variable.component=qualifier.hasComponent()?qualifier.layoutComponent:0;
        }
        variables.push_back(std::move(variable));
    };
    for(int index=0;index<validation.getNumPipeInputs();++index)
        add_interface(result.program_inputs,validation.getPipeInput(index));
    for(int index=0;index<validation.getNumPipeOutputs();++index)
        add_interface(result.program_outputs,validation.getPipeOutput(index));
    std::string default_block="x64arm_uniforms";
    while(std::any_of(sources.begin(),sources.end(),[&](const auto& source){return source.source.find(default_block)!=std::string::npos;}))
        default_block+="_";
    std::vector<GlslSource> prepared(sources.begin(),sources.end());
    std::string num_samples;
    if(sample_count.active){
        num_samples="x64arm_framebuffer_samples";
        while(std::any_of(sources.begin(),sources.end(),[&](const auto& source){
            return source.source.find(num_samples)!=std::string::npos || source.preamble.find(num_samples)!=std::string::npos;
        }))num_samples+="_";
        // GLSL 的 gl_NumSamples 是 draw 的內建 uniform，Vulkan GLSL 未宣告此名稱。
        for(auto& source:prepared)if(source.stage==0x8b30)
            source.preamble+="#define gl_NumSamples "+num_samples+"\nuniform int "+num_samples+";\n";
    }
    for(const auto& source:prepared){
        auto shader=parse(source,true,result.log,nullptr,default_block.c_str(),nullptr,&legacy_interface);
        if(!shader)return result;
        program.addShader(shader.get());shaders.push_back(std::move(shader));
    }
    if(!program.link(static_cast<EShMessages>(EShMsgSpvRules|EShMsgVulkanRules)) || !map_interfaces(program)){result.log+=program.getInfoLog();return result;}
    // 以 SPIR-V 的 active builtin 反射決定狀態 adapter，避免依原始碼字串猜測使用情況。
    unsigned clip_count=0;bool point_size=false,declares_point_size=true;
    constexpr std::array draw_builtins{spv::BuiltInDrawIndex,spv::BuiltInBaseVertex,spv::BuiltInBaseInstance};
    constexpr std::array<std::string_view,3> draw_names{"gl_DrawID","gl_BaseVertex","gl_BaseInstance"};
    std::array<bool,draw_builtins.size()> active_draw_builtins{};
    if(auto* intermediate=program.getIntermediate(raster_language)){
        std::vector<unsigned> words;glslang::GlslangToSpv(*intermediate,words);spirv_cross::Compiler reflection(words);reflection.update_active_builtins();
        const auto builtins=reflection.get_shader_resources().builtin_outputs;
        if(reflection.has_active_builtin(spv::BuiltInClipDistance,spv::StorageClassOutput))for(const auto& resource:builtins)
            if(resource.builtin==spv::BuiltInClipDistance)clip_count=array_count(reflection.get_type(resource.value_type_id));
        if(std::ranges::find(builtins,spv::BuiltInPosition,&spirv_cross::BuiltInResource::builtin)!=builtins.end())
            declares_point_size=std::ranges::find(builtins,spv::BuiltInPointSize,&spirv_cross::BuiltInResource::builtin)!=builtins.end();
        point_size=reflection.has_active_builtin(spv::BuiltInPointSize,spv::StorageClassOutput);
        if(!tessellated)for(std::size_t i=0;i<draw_builtins.size();++i)
            active_draw_builtins[i]=reflection.has_active_builtin(draw_builtins[i],spv::StorageClassInput);
        // glslang 展開 gl_PerVertex 時會一併列出未寫入的成員，使用改寫前的活躍遮罩過濾。
        constexpr std::pair<std::string_view,spv::BuiltIn> members[]{
            {"gl_Position",spv::BuiltInPosition},{"gl_PointSize",spv::BuiltInPointSize},
            {"gl_ClipDistance[0]",spv::BuiltInClipDistance},{"gl_CullDistance[0]",spv::BuiltInCullDistance}};
        std::erase_if(result.program_outputs,[&](const auto& output){
            const auto stage_flag=result.tessellation.active?GlslActiveVariable::tess_evaluation:GlslActiveVariable::vertex;
            if(!(output.stages&stage_flag))return false;
            const auto dot=output.name.rfind('.');
            const auto name=std::string_view(output.name).substr(dot==std::string::npos?0:dot+1);
            const auto member=std::find_if(std::begin(members),std::end(members),[&](const auto& item){return name==item.first;});
            return member!=std::end(members) && !reflection.has_active_builtin(member->second,spv::StorageClassOutput);
        });
    }
    if(tessellated && program.getIntermediate(EShLangVertex)){
        std::vector<unsigned> words;
        glslang::GlslangToSpv(*program.getIntermediate(EShLangVertex),words);
        spirv_cross::Compiler reflection(words);
        reflection.update_active_builtins();
        for(std::size_t i=0;i<draw_builtins.size();++i)
            active_draw_builtins[i]=reflection.has_active_builtin(draw_builtins[i],spv::StorageClassInput);
    }
    std::vector<std::unique_ptr<glslang::TShader>> adjusted_shaders;std::unique_ptr<glslang::TProgram> adjusted;std::vector<GlslSource> adjusted_sources;
    std::string prefix="x64arm_native_";while(std::any_of(sources.begin(),sources.end(),[&](const auto& source){return source.source.find(prefix)!=std::string::npos;}))prefix+="x";
    const auto fixed_fragment_prefix=prefix+"fixed_fragment_";
    std::string fixed_fragment_outputs,fixed_fragment_assignments;
    if(fixed_fragment)glsl_fixed_fragment_outputs(legacy_interface,fixed_fragment_prefix,fixed_fragment_outputs,fixed_fragment_assignments);
    std::string feedback_outputs,feedback_assignments;
    if(result.tessellation.feedback){
        result.feedback.tessellation_raw_prefix=prefix+"feedback_";
        glsl_tess_feedback_raw_outputs(result.feedback,clip_count,feedback_outputs,feedback_assignments);
    }
    std::array<std::string,draw_builtins.size()> draw_parameters;
    std::string draw_preamble;
    // Metal 的繪製內建值與 GLSL 在轉換索引及實例基址時語義不同，統一由每筆原始繪製參數提供。
    for(std::size_t i=0;i<draw_names.size();++i){
        if(!active_draw_builtins[i])continue;
        const std::string name(draw_names[i]);
        auto& parameter=draw_parameters[i];
        parameter=prefix+name.substr(3);
        draw_preamble+="#define "+name+" "+parameter+"\n#define "+name+"ARB "+parameter+"\nuniform int "+parameter+";\n";
    }
    std::vector<unsigned> raw_vertex_words;
    if(separable && !tessellated && std::ranges::all_of(prepared,[](const auto& source){return source.stage==gl_vertex_shader;})){
        if(draw_preamble.empty())raw_vertex_words=glsl_translation_words(*program.getIntermediate(EShLangVertex));
        else{
            // 單獨連結的 VS 可能在細分前執行，保留未套用光柵裁切與點大小的版本。
            std::vector<std::unique_ptr<glslang::TShader>> raw_shaders;
            glslang::TProgram raw;
            for(auto source:prepared){
                source.preamble+=draw_preamble;
                auto shader=parse(source,true,result.log,nullptr,default_block.c_str(),nullptr,&legacy_interface);
                if(!shader)return result;
                raw.addShader(shader.get());
                raw_shaders.push_back(std::move(shader));
            }
            if(!raw.link(static_cast<EShMessages>(EShMsgSpvRules|EShMsgVulkanRules)) || !map_interfaces(raw)){
                result.log+=raw.getInfoLog();return result;
            }
            raw_vertex_words=glsl_translation_words(*raw.getIntermediate(EShLangVertex));
        }
    }
    if(program.getIntermediate(raster_language) || !draw_preamble.empty()){
        adjusted=std::make_unique<glslang::TProgram>();adjusted_sources=prepared;bool wrapper=false;
        for(auto& source:adjusted_sources){
            if(source.stage==gl_vertex_shader)source.preamble+=draw_preamble;
            if(source.stage==raster_stage){source.preamble+="#define main "+prefix+"main\n";
            if(!wrapper){source.source+="\n#undef main\n";if(clip_count)source.source+="uniform uint "+prefix+"clip_mask;\n";if(point_size)source.source+="uniform int "+prefix+"point_size;\n";
                if(declares_point_size)source.source+="uniform float "+prefix+"point_size_value;\n";
                source.source+="uniform uint "+prefix+"clip_control;\n";
                source.source+=fixed_fragment_outputs+feedback_outputs+"void "+prefix+"main();\nvoid main(){"+prefix+"main();"+
                    fixed_fragment_assignments+feedback_assignments;
                // Metal 使用 [0,w] 深度。裁切模式是每次繪製的狀態，也適用於連結完成的程式。
                const auto clip_control=prefix+"clip_control";
                const bool conditional_vertex_adjustment=!tessellated && capture_vertex;
                if(conditional_vertex_adjustment)source.source+="if(("+clip_control+" & "+std::to_string(gl_feedback_raw_vertex)+"u)==0u){";
                source.source+="if(("+clip_control+" & 1u)!=0u)gl_Position.y=-gl_Position.y;"
                               "if(("+clip_control+" & 2u)==0u)gl_Position.z=(gl_Position.z+gl_Position.w)*0.5;";
                for(unsigned i=0;i<clip_count;++i)source.source+="if(("+prefix+"clip_mask & "+std::to_string(1U<<i)+"u)==0u)gl_ClipDistance["+std::to_string(i)+"]=1.;";
                // 未寫入 PointSize 的 shader 也須使用 context 的點大小；程式點大小啟用時才採 shader 輸出。
                if(declares_point_size){
                    if(point_size)source.source+="if("+prefix+"point_size==0)";
                    source.source+="gl_PointSize="+prefix+"point_size_value;gl_PointSize=clamp(floor(gl_PointSize+0.5),1.,64.);";
                }
                if(conditional_vertex_adjustment)source.source+="}";
                source.source+="}\n";wrapper=true;}
        }
            auto shader=parse(source,true,result.log,nullptr,default_block.c_str(),nullptr,&legacy_interface);
            if(!shader)return result;
            adjusted->addShader(shader.get());adjusted_shaders.push_back(std::move(shader));
        }
        if(!adjusted->link(static_cast<EShMessages>(EShMsgSpvRules|EShMsgVulkanRules)) || !map_interfaces(*adjusted)){result.log+=adjusted->getInfoLog();return result;}
    }
    GlTessellationBuild tessellation{result.tessellation,{},{},{}};
    if(result.tessellation.active)glsl_tessellation_factor_kernel(result.tessellation);
    for(const auto stage:{gl_vertex_shader,gl_tess_control_shader,gl_tess_evaluation_shader,gl_fragment_shader,gl_compute_shader})
    if(auto* intermediate=(adjusted?adjusted.get():&program)->getIntermediate(language(stage))){
        const auto& declarations=stage==raster_stage?result.program_outputs:result.program_inputs;
        auto words=glsl_translation_words(*intermediate);
        const bool fixed_vertex=stage==gl_fragment_shader && legacy_interface.fixed_vertex;
        const bool fixed_fragment_bridge=stage==gl_vertex_shader && fixed_fragment;
        const auto remap=fixed_vertex?glsl_fixed_vertex_interface(words,legacy_interface):
            fixed_fragment_bridge?glsl_fixed_fragment_interface(words,fixed_fragment_prefix):GlStageInterfaceRemap{};
        if(!remap.undefined.empty())words=glsl_read_undefined_interpolants(words,remap.undefined);
        auto translated=translate(words,stage,defaults[stage],layouts.explicit_bindings,bindings,upgraded,
                                  default_block,declarations,result.feedback,tessellated?&tessellation:nullptr,
                                  fixed_vertex || fixed_fragment_bridge?&remap:nullptr);
        translated.fixed_vertex=fixed_vertex;
        translated.fixed_fragment=fixed_fragment_bridge;
        if(fixed_fragment_bridge && legacy_interface.colors)translated.fixed_vertex_clamp=fixed_fragment_prefix+"clamp_colors";
        if(fixed_vertex && legacy_interface.colors)translated.fixed_flat_colors=legacy_interface.prefix+"flat_colors";
        const bool raster_fragment=stage==gl_fragment_shader && !fixed_vertex && !translated.varyings.empty();
        if((separable && stage!=gl_compute_shader) || raster_fragment){
            if(stage==gl_vertex_shader && !raw_vertex_words.empty())words=std::move(raw_vertex_words);
            translated.interface_ir=glsl_stage_interface_ir(std::move(words),default_block,*validation.getIntermediate(language(stage)));
            translated.interface_ir.legacy_fragment_outputs=stage==gl_fragment_shader && upgraded;
            if(raster_fragment && (legacy_interface.colors || legacy_interface.fog || legacy_interface.texture_coordinates))
                translated.interface_ir.raster_legacy_prefix=legacy_interface.prefix;
        }
        translated.subroutines=std::move(subroutines.stages[gl_shader_stage_index(stage)].reflected);
        for(auto& image:translated.images)if(const auto it=image_bindings.find(image.name);it!=image_bindings.end())
            image.first_unit=it->second;
        if(stage==raster_stage){
            if(clip_count)translated.clip_mask=prefix+"clip_mask";
            if(point_size)translated.point_size_enabled=prefix+"point_size";
            if(declares_point_size)translated.point_size_value=prefix+"point_size_value";
            translated.clip_control=prefix+"clip_control";
        }
        if(stage==gl_vertex_shader)translated.draw_parameters=std::move(draw_parameters);
        if(stage==gl_fragment_shader)translated.num_samples=num_samples;
        gl_reflect_legacy_attributes(result,translated,legacy_interface);
        gl_reflect_legacy_matrices(translated,legacy_interface);
        result.stages.push_back(std::move(translated));
    }
    if((validation.getNumUniformBlocks() || validation.getNumBufferBlocks()) &&
       !program.buildReflection(block_reflection))throw std::invalid_argument("無法建立 SPIR-V block 反射");
    glsl_uniform_block_reflection(result,validation,program);
    glsl_storage_block_reflection(result,validation,program);
    if(tessellated)glsl_tessellation_reflect_uniform_stages(result,validation,block_reflection);
    result.success=!result.stages.empty();
}catch(const std::exception& e){result.log+=e.what();result.stages.clear();}return result;}
#if defined(__APPLE__)
namespace {
#include "glsl_resource_cache.inc"
}
#endif
GlslResult validate_glsl(const GlslSource& source){
#if defined(__APPLE__)
    return cached_shader_resource(std::span(&source,1),false,{},{},false,[&]{return validate_glsl_uncached(source);});
#else
    return validate_glsl_uncached(source);
#endif
}
GlslResult link_glsl(std::span<const GlslSource> sources,const GlslFragmentBindings& fragment_bindings,
                     const GlslTransformFeedbackRequest& feedback,bool separable){
#if defined(__APPLE__)
    return cached_shader_resource(sources,true,fragment_bindings,feedback,separable,
        [&]{return link_glsl_uncached(sources,fragment_bindings,feedback,separable);});
#else
    return link_glsl_uncached(sources,fragment_bindings,feedback,separable);
#endif
}

namespace {
bool glsl_stage_resources_match(const GlslStage& original,GlslStage& variant){
    if(variant.images.size()==original.images.size())for(std::size_t i=0;i<variant.images.size();++i)
        variant.images[i].first_unit=original.images[i].first_unit;
    const bool uniforms_match=std::ranges::all_of(variant.uniforms,[&](const auto& uniform){
        return std::ranges::find(original.uniforms,uniform)!=original.uniforms.end();
    });
    return (variant.initial_uniforms.empty() || variant.buffer_index==original.buffer_index) &&
        uniforms_match && variant.initial_uniforms.size()<=original.initial_uniforms.size() &&
        variant.uniform_blocks==original.uniform_blocks && variant.storage_blocks==original.storage_blocks &&
        variant.atomic_counter_buffers==original.atomic_counter_buffers && variant.samplers==original.samplers &&
        variant.images==original.images && variant.storage_lengths==original.storage_lengths;
}

std::vector<unsigned> glsl_read_undefined_builtin_members(std::span<const unsigned> words,
    const std::map<unsigned,GlStageInterfaceRemap::BuiltinBlock>& missing){
    struct BlockPointer {const std::set<unsigned>* members;unsigned dimensions;};
    std::map<unsigned,BlockPointer> blocks;
    for(const auto& [variable,block]:missing)blocks.emplace(variable,BlockPointer{&block.missing_members,block.array_dimensions});
    std::map<unsigned,unsigned> literals,pointees,undefined,zeros;
    std::vector<unsigned> result(words.begin(),words.begin()+5);
    result.reserve(words.size());
    std::size_t functions=0;
    unsigned bound=words[3];
    const auto zero=[&](unsigned type){
        const auto [entry,added]=zeros.try_emplace(type,bound);
        if(added)++bound;
        return entry->second;
    };

    // gl_PerVertex 的外層陣列索引可變。只有成員索引是常數，後續較深的欄位索引仍從同一成員衍生。
    // 移除指向缺失成員的存取鏈，讓 SPIRV-Cross 的 active builtin 反射看不到不存在的控制點欄位。
    for(std::size_t at=5;at<words.size();){
        const auto start=at;
        const auto count=words[at]>>16;
        const auto opcode=words[at]&0xffffU;
        const auto* args=words.data()+at+1;
        at+=count;
        if(opcode==spv::OpConstant && count==4)literals.emplace(args[1],args[2]);
        else if(opcode==spv::OpConstantNull)literals.emplace(args[1],0);
        else if(opcode==spv::OpTypePointer)pointees.emplace(args[0],args[2]);
        else if(opcode==spv::OpFunction && !functions)functions=result.size();
        else if(opcode==spv::OpCopyObject && count==4){
            if(const auto source=undefined.find(args[2]);source!=undefined.end()){
                undefined.emplace(args[1],source->second);
                continue;
            }
            if(const auto source=blocks.find(args[2]);source!=blocks.end())blocks.emplace(args[1],source->second);
        }else if((opcode==spv::OpAccessChain || opcode==spv::OpInBoundsAccessChain ||
                   opcode==spv::OpPtrAccessChain || opcode==spv::OpInBoundsPtrAccessChain) && count>=4){
            if(undefined.contains(args[2])){
                undefined.emplace(args[1],pointees.at(args[0]));
                continue;
            }
            if(const auto root=blocks.find(args[2]);root!=blocks.end()){
                const auto [members,dimensions]=root->second;
                const auto first=opcode==spv::OpPtrAccessChain || opcode==spv::OpInBoundsPtrAccessChain?4U:3U;
                if(count<=first)throw std::invalid_argument("SPIR-V 內建輸入的存取鏈不完整");
                const auto indices=count-1-first;
                if(indices<=dimensions)blocks.emplace(args[1],BlockPointer{members,dimensions-indices});
                else if(members->contains(literals.at(args[first+dimensions]))){
                    undefined.emplace(args[1],pointees.at(args[0]));
                    continue;
                }
            }
        }else if(opcode==spv::OpLoad && count>=4 && undefined.contains(args[2])){
            const std::array copy{(4U<<16)|spv::OpCopyObject,args[0],args[1],zero(args[0])};
            result.insert(result.end(),copy.begin(),copy.end());
            continue;
        }else if(opcode==spv::OpCopyMemory && count==3){
            if(const auto source=undefined.find(args[1]);source!=undefined.end()){
                const std::array store{(3U<<16)|spv::OpStore,args[0],zero(source->second)};
                result.insert(result.end(),store.begin(),store.end());
                continue;
            }
        }
        result.insert(result.end(),words.begin()+start,words.begin()+at);
    }
    if(!zeros.empty()){
        std::vector<unsigned> constants;
        constants.reserve(3*zeros.size());
        for(const auto& [type,id]:zeros)constants.insert(constants.end(),{(3U<<16)|spv::OpConstantNull,type,id});
        result.insert(result.begin()+functions,constants.begin(),constants.end());
        result[3]=bound;
    }
    return result;
}

std::vector<unsigned> glsl_read_undefined_interpolants(std::span<const unsigned> words,std::set<unsigned> pointers){
    // 對未配對的輸入插值時，照常讀取零值。越過 Metal 插值指令可避免為它建立實體 stage-in。
    std::vector<unsigned> result(words.begin(),words.begin()+5);
    constexpr char glsl_extension[]="GLSL.std.450";
    unsigned glsl_library=0;
    for(std::size_t at=5;at<words.size();){
        const auto count=words[at]>>16;
        const auto opcode=words[at]&0xffffU;
        const auto* operands=words.data()+at+1;
        if(opcode==spv::OpExtInstImport && count==6 && std::memcmp(operands+1,glsl_extension,sizeof(glsl_extension))==0)
            glsl_library=operands[0];
        if(count>=4 && (opcode==spv::OpAccessChain || opcode==spv::OpInBoundsAccessChain || opcode==spv::OpCopyObject ||
            opcode==spv::OpPtrAccessChain || opcode==spv::OpInBoundsPtrAccessChain) && pointers.contains(operands[2]))
            pointers.insert(operands[1]);
        if(opcode==spv::OpExtInst && count>=6 && glsl_library && operands[2]==glsl_library &&
           (operands[3]==GLSLstd450InterpolateAtCentroid || operands[3]==GLSLstd450InterpolateAtSample ||
            operands[3]==GLSLstd450InterpolateAtOffset) && pointers.contains(operands[4])){
            const std::array load{(4U<<16)|spv::OpLoad,operands[0],operands[1],operands[4]};
            result.insert(result.end(),load.begin(),load.end());
        }else result.insert(result.end(),words.begin()+at,words.begin()+at+count);
        at+=count;
    }
    return result;
}
}

static GlslStage glsl_fragment_interface_variant(const GlslStage& fragment,const GlStageInterfaceRemap& remap,
                                                 GlslTransformFeedbackLayout& feedback){
    const auto& ir=fragment.interface_ir;
    const auto rewritten=remap.undefined.empty()?std::vector<unsigned>{}:
        glsl_read_undefined_interpolants(ir.words,remap.undefined);
    GlslFragmentBindings output_bindings;
    for(const auto& output:fragment.fragment_outputs)output_bindings.emplace(output.name,output.binding);
    auto variant=translate(rewritten.empty()?ir.words:rewritten,gl_fragment_shader,{},output_bindings,{},
        ir.legacy_fragment_outputs,ir.default_block,{},feedback,nullptr,&remap);
    if(!glsl_stage_resources_match(fragment,variant) || variant.fragment_outputs!=fragment.fragment_outputs ||
       variant.color_clamp!=fragment.color_clamp || variant.point_coord_input!=fragment.point_coord_input ||
       variant.sample_builtins!=fragment.sample_builtins || variant.coverage_input!=fragment.coverage_input ||
       (!fragment.coverage_msl.empty() && variant.coverage_msl.empty()) ||
       (!fragment.sample_msl.empty() && variant.sample_msl.empty()))
        throw std::invalid_argument("片段介面改變原程式的輸出或資源配置");
    return variant;
}

GlslResult link_glsl_fragment_pipeline(const GlslStage& producer,const GlslStage& fragment){
    GlslResult result;
    try{
        if((producer.stage!=gl_vertex_shader && producer.stage!=gl_tess_evaluation_shader) ||
           fragment.stage!=gl_fragment_shader || producer.interface_ir.words.empty() ||
           fragment.interface_ir.words.empty())
            throw std::invalid_argument("分立片段管線缺少可重用的著色器介面");
        const auto remap=glsl_stage_interface_remap(producer,fragment);
        if(!remap.locations.empty() || !remap.undefined.empty() || !remap.fragment_padding.empty() ||
           remap.fragment_distances.constrained())
            result.stages.push_back(glsl_fragment_interface_variant(fragment,remap,result.feedback));
        result.success=true;
    }catch(const std::bad_alloc&){throw;}
    catch(const std::exception& failure){result.log=failure.what();}
    return result;
}

GlslResult link_glsl_raster_fragment(const GlslStage& fragment){
    GlslResult result;
    try{
        if(fragment.stage!=gl_fragment_shader)throw std::invalid_argument("像素片段缺少片段著色器");
        if(!fragment.fixed_vertex && !fragment.varyings.empty()){
            const auto& ir=fragment.interface_ir;
            if(ir.words.empty())throw std::invalid_argument("像素片段缺少可重用的片段介面");
            LegacyInterface legacy;
            legacy.prefix=ir.raster_legacy_prefix;
            legacy.colors=15;
            legacy.fog=true;
            legacy.texture_coordinates=glsl_legacy_texture_coordinates;
            // 像素命令的片段屬性來自像素群組與光柵位置。自訂圖元插值沒有已定義的來源。
            const auto remap=glsl_fixed_vertex_interface(ir.words,legacy);
            result.stages.push_back(glsl_fragment_interface_variant(fragment,remap,result.feedback));
        }
        result.success=true;
    }catch(const std::bad_alloc&){throw;}
    catch(const std::exception& failure){result.log=failure.what();}
    return result;
}

GlslResult link_glsl_tessellation_pipeline(const GlslStage& vertex,const GlslStage* control,const GlslStage& evaluation,
                                          GlslTessellationLayout layout,const GlslTransformFeedbackLayout& feedback){
    GlslResult result;
    try{
        if(vertex.stage!=gl_vertex_shader || evaluation.stage!=gl_tess_evaluation_shader ||
           (control && control->stage!=gl_tess_control_shader) || !layout.active ||
           (control!=nullptr)!=(layout.control_points!=0))
            throw std::invalid_argument("分立細分管線的階段組合不合法");
        const std::array stages{&vertex,control,&evaluation};
        for(const auto* stage:stages)if(stage && stage->interface_ir.words.empty())
            throw std::invalid_argument("分立細分管線缺少可重用的著色器中介碼");
        result.feedback=feedback;
        GlTessellationBuild build{layout,{},{},{}};
        glsl_tessellation_factor_kernel(layout);
        const GlslStage* producer=nullptr;
        for(const auto* stage:stages){
            if(!stage)continue;
            const auto remap=producer?glsl_stage_interface_remap(*producer,*stage):GlStageInterfaceRemap{};
            const auto& ir=stage->interface_ir;
            const auto rewritten=remap.builtin_blocks.empty()?std::vector<unsigned>{}:
                glsl_read_undefined_builtin_members(ir.words,remap.builtin_blocks);
            auto variant=translate(rewritten.empty()?ir.words:rewritten,stage->stage,{},{},{},false,
                ir.default_block,{},result.feedback,&build,producer?&remap:nullptr);
            for(auto& attribute:variant.attributes){
                const auto original=std::ranges::find(stage->attributes,attribute.name,&GlslAttribute::name);
                if(original!=stage->attributes.end())attribute.conventional_array=original->conventional_array;
            }
            if(variant.attributes!=stage->attributes || !glsl_stage_resources_match(*stage,variant))
                throw std::invalid_argument("分立細分管線改變原程式的資源配置");
            result.stages.push_back(std::move(variant));
            producer=stage;
        }
        result.tessellation=std::move(layout);
        result.success=true;
    }catch(const std::bad_alloc&){throw;}
    catch(const std::exception& failure){result.log=failure.what();result.stages.clear();}
    return result;
}
#include "glsl_spirv.inc"
void release_glsl_compiler(){
    // 編譯工作也持有同一把鎖。連結後的反射、Metal 函式及程式物件不持有 glslang 資源。
    const std::lock_guard lock(compiler_mutex);
    if(!compiler_initialized)return;
    glslang::FinalizeProcess();
    compiler_initialized=false;
}
}
