// 內部係數緩衝固定為四個 outer 與兩個 inner float。Metal 固定功能另外讀取 half。
std::string glsl_raw_tessellation_factors(bool triangles){
    if(triangles)return R"msl(
struct X64ARMGLTessLevels {float edgeTessellationFactor[4];float insideTessellationFactor;float padding;};
#define MTLTriangleTessellationFactorsHalf X64ARMGLTessLevels
)msl";
    return R"msl(
struct X64ARMGLTessLevels {float edgeTessellationFactor[4];float insideTessellationFactor[2];};
#define MTLQuadTessellationFactorsHalf X64ARMGLTessLevels
)msl";
}

GlslTessellationLayout glsl_tessellation_layout(glslang::TProgram& program,bool separable){
    const auto* control=program.getIntermediate(EShLangTessControl);
    const auto* evaluation=program.getIntermediate(EShLangTessEvaluation);
    if(!control && !evaluation)return {};
    if(!separable && (!program.getIntermediate(EShLangVertex) || !evaluation))
        throw std::invalid_argument("OpenGL 細分程式需要頂點與細分求值階段");
    GlslTessellationLayout layout;
    layout.active=evaluation!=nullptr;
    if(control){
        const auto points=control->getVertices();
        if(points<=0 || static_cast<unsigned>(points)>gl_patch_vertex_limit)
            throw std::invalid_argument("細分控制階段的輸出控制點數不合法");
        layout.control_points=static_cast<unsigned>(points);
    }
    if(!evaluation){layout.domain=GlTessellationDomain::quads;return layout;}
    switch(evaluation->getInputPrimitive()){
    case glslang::ElgTriangles:layout.domain=GlTessellationDomain::triangles;break;
    case glslang::ElgQuads:layout.domain=GlTessellationDomain::quads;break;
    case glslang::ElgIsolines:layout.domain=GlTessellationDomain::isolines;break;
    default:throw std::invalid_argument("細分求值階段缺少合法的圖元配置");
    }
    switch(evaluation->getVertexSpacing()){
    case glslang::EvsFractionalOdd:layout.spacing=GlTessellationSpacing::fractional_odd;break;
    case glslang::EvsFractionalEven:layout.spacing=GlTessellationSpacing::fractional_even;break;
    default:layout.spacing=GlTessellationSpacing::equal;
    }
    layout.counterclockwise=evaluation->getVertexOrder()!=glslang::EvoCw;
    layout.point_mode=evaluation->getPointMode();
    return layout;
}

std::string glsl_tessellation_range_msl(bool isolines){
    std::string result="struct X64ARMGLTessEdge {uint segments;float level;};\n";
    if(isolines)result+="struct X64ARMGLTessRange {uint end;uint lines;uint segments;float level;};\n";
    else result+="struct X64ARMGLTessRange {uint end;X64ARMGLTessEdge edges[6];};\n";
    return result;
}

void glsl_expanded_tessellation_kernel(std::ostringstream& source,const GlslTessellationLayout& layout){
    const bool isolines=layout.domain==GlTessellationDomain::isolines;
    const bool triangles=layout.domain==GlTessellationDomain::triangles;
    const auto outer_count=isolines?2U:triangles?3U:4U;
    const auto inner_count=triangles?1U:2U;
    source<<glsl_tessellation_range_msl(isolines)
          <<"constant uint x64arm_gl_tess_batch_patches = "<<gl_tess_batch_patches<<"u;\n"
          <<"constant uint x64arm_gl_tess_outer_count = "<<outer_count<<"u;\n"
          <<"constant uint x64arm_gl_tess_spacing = "<<static_cast<unsigned>(layout.spacing)<<"u;\n"
          <<"constant float x64arm_gl_tess_limit = "<<gl_tessellation_generation_limit<<".0f;\n"
          <<R"msl(
static X64ARMGLTessEdge x64arm_gl_tess_partition(float level, uint spacing){
    // 外層係數已驗證。內層負值和 NaN 採下限，將無限大截斷後再作浮點運算。
    const uint bits = as_type<uint>(level);
    const bool odd = spacing == 1u, even = spacing == 2u;
    const float lo = even ? 2.0f : 1.0f, hi = x64arm_gl_tess_limit - float(odd);
    const float clamped = as_type<float>(clamp(bits > 0x7f800000u ? 0u : bits, as_type<uint>(lo), as_type<uint>(hi)));
    uint segments = uint(ceil(clamped));
    if (odd) segments += 1u - (segments & 1u);
    if (even) segments += segments & 1u;
    return {segments, spacing ? clamped : float(segments)};
}

static X64ARMGLTessRange x64arm_gl_tess_range(X64ARMGLTessLevels levels){
    X64ARMGLTessRange range{};
    for (uint i = 0; i < x64arm_gl_tess_outer_count; ++i) {
        const uint bits = as_type<uint>(levels.outer[i]);
        if (bits == 0u || bits > 0x7f800000u) return range;
    }
)msl";
    const bool polygons=!isolines && !layout.point_mode;
    if(isolines){
        // 線數一律用 equal spacing，線內分段才採用求值著色器的配置。
        source<<R"msl(    const uint lines = x64arm_gl_tess_partition(levels.outer[0], 0u).segments;
    const auto edge = x64arm_gl_tess_partition(levels.outer[1], x64arm_gl_tess_spacing);
)msl";
        source<<"    return {lines * "<<(layout.point_mode?"(edge.segments + 1u)":"(2u * edge.segments)")
              <<", lines, edge.segments, edge.level};\n";
    }else{
        source<<"    constexpr uint inner_count = "<<inner_count<<"u;\n"
              <<R"msl(    for (uint i = 0; i < x64arm_gl_tess_outer_count; ++i) {
        range.edges[i] = x64arm_gl_tess_partition(levels.outer[i], x64arm_gl_tess_spacing);
        range.end += range.edges[i].segments;
    }
)msl";
        if(polygons)source<<"    const uint boundary = range.end;\n";
        source<<R"msl(    bool subdivided = range.end > x64arm_gl_tess_outer_count;
    for (uint i = 0; i < inner_count; ++i) {
        range.edges[4u + i] = x64arm_gl_tess_partition(levels.inner[i], x64arm_gl_tess_spacing);
        subdivided |= range.edges[4u + i].segments > 1u;
    }
)msl";
        source<<"    if (!subdivided) {";
        if(polygons)source<<" range.end = 3u * (boundary - 2u);";
        source<<" return range; }\n";
        source<<R"msl(
    // 1 + ε 的斜角分段可將內點放在外緣，各拓撲頂點仍分別輸出。
    for (uint i = 0; i < inner_count; ++i) if (range.edges[4u + i].segments == 1u) {
        range.edges[4u + i] = x64arm_gl_tess_spacing == 1u ? X64ARMGLTessEdge{3u, 1.0f} : X64ARMGLTessEdge{2u, 2.0f};
    }
    const uint n = range.edges[4].segments;
)msl";
        if(triangles)source<<R"msl(    const uint rings = (n - 1u) / 2u;
    range.end += 3u * rings * (n - rings - 1u) + (1u - (n & 1u));
)msl";
        else source<<"    range.end += (n - 1u) * (range.edges[5].segments - 1u);\n";
        // 平面三角網格有 V 個頂點和 B 個邊界頂點時，完整三角形數為 2V - B - 2。
        if(polygons)source<<"    range.end = 3u * (2u * range.end - boundary - 2u);\n";
        source<<"    return range;\n";
    }
    source<<R"msl(}

kernel void x64arm_gl_prepare_tess_levels(device X64ARMGLTessLevels* raw [[buffer(0)]],
    device X64ARMGLTessRange* ranges [[buffer(1)]], constant X64ARMGLTessFactorsArgs& args [[buffer(2)]],
    device uint4* indirect [[buffer(3)]], uint2 group [[thread_position_in_grid]]){
    const uint start = group.x * x64arm_gl_tess_batch_patches;
    const uint blocks = (args.patches + x64arm_gl_tess_batch_patches - 1u) / x64arm_gl_tess_batch_patches;
    const uint first = group.y * args.patches + start;
    const uint count = min(args.patches - start, x64arm_gl_tess_batch_patches);
    uint end = 0;
    for (uint i = 0; i < count; ++i) {
        const uint patch = first + i;
        const auto levels = args.has_control ? raw[patch] : args.defaults;
        if (!args.has_control) raw[patch] = levels;
        auto range = x64arm_gl_tess_range(levels);
        end += range.end;
        range.end = end;
        ranges[patch] = range;
    }
    indirect[group.y * blocks + group.x] = uint4(end, 1u, 0u, 0u);
}
)msl";
}

void glsl_tessellation_factor_kernel(GlslTessellationLayout& layout){
    const bool triangles=layout.domain==GlTessellationDomain::triangles;
    layout.factor_entry="x64arm_gl_prepare_tess_levels";
    const auto outer_count=triangles?3U:4U;
    const auto inner_count=triangles?1U:2U;
    const auto lower=layout.spacing==GlTessellationSpacing::fractional_even?2U:1U;
    const auto upper=gl_tessellation_generation_limit-
        (layout.spacing==GlTessellationSpacing::fractional_odd?1U:0U);
    const auto hardware=triangles?"MTLTriangleTessellationFactorsHalf":"MTLQuadTessellationFactorsHalf";
    std::ostringstream source;
    source<<R"msl(#include <metal_stdlib>
using namespace metal;
struct X64ARMGLTessLevels {float outer[4];float inner[2];};
struct X64ARMGLTessFactorsArgs {uint patches;uint has_control;X64ARMGLTessLevels defaults;};
)msl";
    if(layout.expands_primitives()){
        glsl_expanded_tessellation_kernel(source,layout);
        layout.factor_msl=source.str();
        return;
    }
    source<<"kernel void x64arm_gl_prepare_tess_levels(device X64ARMGLTessLevels* raw [[buffer(0)]],\n"
          <<"device "<<hardware<<"* hardware [[buffer(1)]],\n";
    source<<R"msl(constant X64ARMGLTessFactorsArgs& args [[buffer(2)]], uint patch [[thread_position_in_grid]]){
    if(patch>=args.patches)return;
    const auto levels=args.has_control?raw[patch]:args.defaults;
    if(!args.has_control)raw[patch]=levels;
)msl";
    // 保留著色器看到的原始值。負數、零和 NaN 只在光柵化一側表為整個 patch 丟棄。
    source<<"    "<<hardware<<" out;\n    bool discard=false;\n"
          <<"    for(uint i=0;i<"<<outer_count<<"u;++i){\n"
            "        const uint bits=as_type<uint>(levels.outer[i]);\n"
            "        discard |= bits==0u || bits>0x7f800000u;\n"
            "    }\n"
          <<"    for(uint i=0;i<"<<outer_count<<"u;++i)out.edgeTessellationFactor[i]=discard?half(0.0f):"
          <<"half(clamp(levels.outer[i],"<<lower<<".0f,"<<upper<<".0f));\n";
    for(unsigned i=0;i<inner_count;++i){
        source<<"    out.insideTessellationFactor";
        if(!triangles)source<<"["<<i<<"]";
        source<<"=discard?half(0.0f):half(clamp(levels.inner["<<i<<"],"<<lower<<".0f,"<<upper<<".0f));\n";
    }
    source<<"    hardware[patch]=out;\n}\n";
    layout.factor_msl=source.str();
}

struct GlTessellationField {
    unsigned location{},component{},builtin{},base{},width{},rows{},columns{};
    std::vector<std::uint32_t> dimensions;
    bool operator==(const GlTessellationField&)const=default;
};
using GlTessellationInterface=std::vector<GlTessellationField>;

GlTessellationInterface glsl_tessellation_fields(const GlRasterCompiler& compiler,const spirv_cross::SPIRType* type){
    GlTessellationInterface fields;
    if(!type)return fields;
    for(unsigned i=0;i<type->member_types.size();++i){
        const auto& field=compiler.get_type(type->member_types[i]);
        const auto member=[&](spv::Decoration decorator,unsigned absent){
            return compiler.has_member_decoration(type->self,i,decorator)?
                compiler.get_member_decoration(type->self,i,decorator):absent;
        };
        fields.push_back({member(spv::DecorationLocation,UINT32_MAX),member(spv::DecorationComponent,0),
            member(spv::DecorationBuiltIn,spv::BuiltInMax),static_cast<unsigned>(field.basetype),
            field.width,field.vecsize,field.columns,{field.array.begin(),field.array.end()}});
    }
    return fields;
}

void glsl_tessellation_add_inputs(GlRasterCompiler& compiler,const GlTessellationInterface& source,bool patch,bool reconcile_padding){
    for(const auto& field:source){
        if(field.location==UINT32_MAX)continue;
        const auto builtin=static_cast<spv::BuiltIn>(field.builtin);
        // 內建控制點欄位由 SPIRV-Cross 自動配置暫定位置，最後依實際緩衝布局重新排列。
        if(reconcile_padding && builtin!=spv::BuiltInMax &&
           (!patch || !compiler.has_active_builtin(builtin,spv::StorageClassInput)))continue;
        spirv_cross::MSLShaderInterfaceVariable input{};
        input.location=field.location;
        input.component=field.component;
        input.builtin=builtin;
        input.rate=patch?spirv_cross::MSL_SHADER_VARIABLE_RATE_PER_PATCH:spirv_cross::MSL_SHADER_VARIABLE_RATE_PER_VERTEX;
        input.vecsize=field.rows;
        if(field.width==16)input.format=spirv_cross::MSL_SHADER_VARIABLE_FORMAT_ANY16;
        compiler.add_msl_shader_input(input);
    }
}

bool glsl_tessellation_field_matches(const GlTessellationField& in,const GlTessellationField& out,bool allow_padding){
    if(in==out)return true;
    using Type=spirv_cross::SPIRType;
    const auto numeric=[](unsigned base){
        return base==Type::Int || base==Type::UInt || base==Type::Float ||
               base==Type::Short || base==Type::UShort || base==Type::Half;
    };
    if(!allow_padding || in.builtin!=out.builtin || in.width!=out.width ||
       in.rows!=out.rows || in.columns!=out.columns || in.dimensions!=out.dimensions)return false;
    if(in.builtin!=spv::BuiltInMax)return in.base==out.base;
    // SPIRV-Cross 以等寬整數為未讀取的使用者輸出保留空間。
    return numeric(in.base) && numeric(out.base) && in.location==out.location && in.component==out.component;
}

bool glsl_tessellation_reconcile_input(const GlRasterCompiler& compiler,const spirv_cross::SPIRType* type,
                                      std::string& msl,const GlTessellationInterface& output,bool allow_padding){
    const auto input=glsl_tessellation_fields(compiler,type);
    if(input.empty() || std::ranges::equal(input,output,[&](const auto& in,const auto& out){
        return glsl_tessellation_field_matches(in,out,allow_padding);
    }))return true;
    if(!allow_padding || input.size()>output.size())return false;
    const auto declaration="struct "+compiler.get_name(type->self)+"\n{\n";
    const auto start=msl.find(declaration);
    if(start==msl.npos)return false;
    const auto begin=start+declaration.size();
    auto cursor=begin;
    const auto end=msl.find("};",cursor);
    if(end==msl.npos)return false;
    std::vector<std::string_view> members;
    for(std::size_t i=0;i<input.size();++i){
        const auto semicolon=msl.find(';',cursor);
        if(semicolon==msl.npos || semicolon>=end)return false;
        const auto next=msl.find('\n',semicolon);
        if(next==msl.npos || next>=end)return false;
        members.push_back(std::string_view(msl).substr(cursor,next+1-cursor));
        cursor=next+1;
    }
    if(cursor!=end)return false;
    // 以生產端的實體欄位順序重排。保留讀取端使用的成員名稱，未讀的內建輸出仍占原來的空間。
    std::vector<bool> used(input.size());
    std::string layout;
    for(unsigned i=0;i<output.size();++i){
        const auto& expected=output[i];
        unsigned member=0;
        while(member<input.size() && (used[member] || !glsl_tessellation_field_matches(input[member],expected,true)))++member;
        if(member<input.size()){
            used[member]=true;
            layout+=members[member];
            continue;
        }
        using Type=spirv_cross::SPIRType;
        if(expected.builtin==spv::BuiltInMax || expected.base!=Type::Float || expected.width!=32 ||
           expected.columns!=1 || expected.rows<1 || expected.rows>4)return false;
        layout+="    float";
        if(expected.rows!=1)layout+=std::to_string(expected.rows);
        layout+=" x64arm_gl_tess_padding_"+std::to_string(i);
        for(auto dim=expected.dimensions.rbegin();dim!=expected.dimensions.rend();++dim){
            if(!*dim)return false;
            layout+="["+std::to_string(*dim)+"]";
        }
        layout+=";\n";
    }
    if(std::ranges::any_of(used,[](bool matched){return !matched;}))return false;
    msl.replace(begin,end-begin,layout);
    return true;
}

void glsl_tessellation_patch_reference(GlRasterCompiler& compiler,std::string& msl,bool output){
    const auto* type=output?compiler.tessellation_patch_output_type():compiler.tessellation_input_type(true);
    if(!type)return;
    const auto reference=compiler.get_name(type->self)+"&";
    const std::string_view space=output?"device ":"const device ";
    for(auto at=msl.find(reference);at!=msl.npos;at=msl.find(reference,at+reference.size())){
        if(at && (msl[at-1]=='_' || std::isalnum(static_cast<unsigned char>(msl[at-1]))))continue;
        if(std::string_view(msl).substr(0,at).ends_with("device "))continue;
        msl.insert(at,space);
        at+=space.size();
    }
}

void glsl_dynamic_tessellation_points(std::string& msl,std::string_view entry,unsigned count){
    const auto patch=msl.find("[[ patch(");
    const auto patch_end=msl.find(") ]]",patch);
    const auto declaration=msl.find(std::string(entry)+"(",patch_end);
    if(patch==msl.npos || patch_end==msl.npos || declaration==msl.npos)
        throw std::invalid_argument("Metal 求值階段缺少動態 patch 宣告");
    const auto base=declaration+entry.size()+1;
    const auto body=msl.find("\n{",base);
    if(body==msl.npos)throw std::invalid_argument("Metal 求值階段缺少函式主體");
    const auto literal=std::to_string(count);
    const auto patch_count=", "+literal;
    if(patch_end-patch<patch_count.size() || msl.compare(patch_end-patch_count.size(),patch_count.size(),patch_count)!=0)
        throw std::invalid_argument("Metal 求值階段控制點宣告格式不符");
    for(const auto& [before,after]:{
            std::pair{" * "+literal+"];",std::string_view(" * x64arm_gl_patch_points];")},
            std::pair{"gl_PatchVerticesIn = "+literal+";",std::string_view("gl_PatchVerticesIn = x64arm_gl_patch_points;")}}){
        for(auto at=msl.find(before,body);at!=std::string::npos;at=msl.find(before,at+after.size()))
            msl.replace(at,before.size(),after);
    }
    std::string parameter="constant uint& x64arm_gl_patch_points [[buffer("+std::to_string(gl_tess_params_buffer)+")]]";
    if(msl[base]!=')')parameter+=", ";
    msl.insert(base,parameter);
    msl.replace(patch_end-literal.size(),literal.size(),"0");
}

std::string glsl_expanded_tessellation_coordinates(const GlslTessellationLayout& layout){
    // 以二進位格點表示座標，使倒向共用邊上的 1-x 可以精確重現。
    std::string source=R"msl(
static float x64arm_gl_tess_exact(float x){
    return rint(clamp(x, 0.0f, 1.0f) * 16777216.0f) * 0x1p-24f;
}

static float x64arm_gl_tess_edge(X64ARMGLTessEdge edge, uint index){
    if (!index) return 0.0f;
    if (index == edge.segments) return 1.0f;
    if (2u * index == edge.segments) return 0.5f;
    const bool reverse = 2u * index > edge.segments;
    const uint i = reverse ? edge.segments - index : index;
    float x = float(i) / float(edge.segments);
    if (edge.level != float(edge.segments)) {
        const float step = 1.0f / edge.level;
        const float outside = max(0.0f, (1.0f - float(edge.segments - 2u) * step) * 0.5f);
        x = outside + float(i - 1u) * step;
    }
    const float low = x64arm_gl_tess_exact(x);
    return reverse ? 1.0f - low : low;
}
)msl";
    if(layout.domain==GlTessellationDomain::isolines){
        source+="\nstatic float2 x64arm_gl_tess_coordinates(X64ARMGLTessRange range, uint local, uint reverse){\n";
        if(layout.point_mode){
            source+="    const uint stride = range.segments + 1u;\n    const uint column = local % stride;\n";
        }else{
            source+="    const uint stride = 2u * range.segments;\n"
                    "    const uint endpoint = (local % stride) ^ reverse;\n"
                    "    const uint column = endpoint / 2u + (endpoint & 1u);\n";
        }
        source+=R"msl(    return float2(x64arm_gl_tess_edge({range.segments, range.level}, column),
                  x64arm_gl_tess_edge({range.lines, float(range.lines)}, local / stride));
}
)msl";
    }else if(layout.domain==GlTessellationDomain::triangles){
        source+=R"msl(
static float3 x64arm_gl_tess_barycentric(uint edge, float across, float start, float end){
    if (edge == 0u) return float3(across, start, end);
    if (edge == 1u) return float3(end, across, start);
    return float3(start, end, across);
}

static float3 x64arm_gl_tess_coordinates(X64ARMGLTessRange range, uint local, uint){
    for (uint edge = 0; edge < 3u; ++edge) {
        if (local < range.edges[edge].segments) {
            const float t = x64arm_gl_tess_edge(range.edges[edge], local);
            return x64arm_gl_tess_barycentric(edge, 0.0f, 1.0f - t, t);
        }
        local -= range.edges[edge].segments;
    }
    const auto inner = range.edges[4];
    uint ring = 1u, width = inner.segments - 2u;
    while (width > 1u && local >= 3u * width) {
        local -= 3u * width;
        width -= 2u;
        ++ring;
    }
    if (!width) {
        const float third = x64arm_gl_tess_exact(1.0f / 3.0f);
        return float3(1.0f - 2.0f * third, third, third);
    }
    // 正三角形上兩側垂線的交點距外緣為 (2/3) t，沿邊的投影保留各分割位置。
    const uint edge = local / width, column = local % width;
    const float across = x64arm_gl_tess_exact((2.0f / 3.0f) * x64arm_gl_tess_edge(inner, ring));
    const bool reverse = 2u * column > width;
    const uint i = reverse ? width - column : column;
    const float end = i ? x64arm_gl_tess_exact(x64arm_gl_tess_edge(inner, ring + i) - 0.5f * across) : across;
    const float start = (1.0f - across) - end;
    return x64arm_gl_tess_barycentric(edge, across, reverse ? end : start, reverse ? start : end);
}
)msl";
    }else{
        source+=R"msl(
static float2 x64arm_gl_tess_coordinates(X64ARMGLTessRange range, uint local, uint){
    for (uint edge = 0; edge < 4u; ++edge) {
        if (local < range.edges[edge].segments) {
            const float t = x64arm_gl_tess_edge(range.edges[edge], local);
            if (edge == 0u) return float2(0.0f, 1.0f - t);
            if (edge == 1u) return float2(t, 0.0f);
            if (edge == 2u) return float2(1.0f, t);
            return float2(1.0f - t, 1.0f);
        }
        local -= range.edges[edge].segments;
    }
    // inner[0] 沿著 u=0 的邊分割 v，inner[1] 沿著 v=0 的邊分割 u。
    const auto vertical = range.edges[4], horizontal = range.edges[5];
    const uint columns = horizontal.segments - 1u;
    return float2(x64arm_gl_tess_edge(horizontal, 1u + local % columns),
                  x64arm_gl_tess_edge(vertical, 1u + local / columns));
}
)msl";
    }
    return source;
}

std::string glsl_tessellation_polygon_indices(bool triangles){
    std::string source=R"msl(
// 合併外邊與內邊的分段。相同分數先移動外邊，讓相鄰三角形共用所有邊。
static uint3 x64arm_gl_tess_strip(uint outer, uint inner, uint triangle){
    uint begin = triangle > inner ? triangle - inner : 0u, end = min(triangle, outer);
    while (begin < end) {
        const uint candidate = begin + (end - begin + 1u) / 2u;
        const uint rank = candidate + (inner ? (candidate * inner - 1u) / outer : 0u);
        if (rank <= triangle) begin = candidate;
        else end = candidate - 1u;
    }
    const uint a = begin, b = triangle - a;
    const bool advance_outer = a < outer && (b == inner || (a + 1u) * inner <= (b + 1u) * outer);
    // x 為外邊索引，y 與 z 用內邊索引加上 outer + 1 來區分來源。
    return advance_outer ? uint3(a, a + 1u, outer + 1u + b) :
        uint3(a, outer + 2u + b, outer + 1u + b);
}

static uint x64arm_gl_tess_ring_point(uint edge, uint first, uint end, uint index){
    return edge + index == end ? first : edge + index;
}
)msl";
    if(triangles)source+=R"msl(
static uint3 x64arm_gl_tess_polygon(X64ARMGLTessRange range, uint triangle){
    const uint boundary = range.edges[0].segments + range.edges[1].segments + range.edges[2].segments;
    uint n = range.edges[4].segments;
    if (n == 1u) return uint3(0u, 1u, 2u);
    uint first = 0u, end = boundary;
    for (;;) {
        const uint inner = n - 2u;
        const uint next = end + 3u * inner;
        uint outer_edge = first;
        for (uint edge = 0u; edge < 3u; ++edge) {
            const uint outer = first ? n : range.edges[edge].segments;
            if (triangle < outer + inner) {
                const uint3 strip = x64arm_gl_tess_strip(outer, inner, triangle);
                uint3 points;
                for (uint i = 0u; i < 3u; ++i) {
                    const uint j = strip[i];
                    points[i] = j <= outer ? x64arm_gl_tess_ring_point(outer_edge, first, end, j) :
                        x64arm_gl_tess_ring_point(end + edge * inner, end, next, j - outer - 1u);
                }
                return points;
            }
            triangle -= outer + inner;
            outer_edge += outer;
        }
        if (inner == 1u) return uint3(end, end + 1u, end + 2u);
        first = end;
        end = next;
        n = inner;
    }
}
)msl";
    else source+=R"msl(
static uint x64arm_gl_tess_grid_edge(uint edge, uint columns, uint rows, uint index){
    if (edge == 0u) return (rows - 1u - index) * columns;
    if (edge == 1u) return index;
    if (edge == 2u) return index * columns + columns - 1u;
    return rows * columns - 1u - index;
}

static uint3 x64arm_gl_tess_polygon(X64ARMGLTessRange range, uint triangle){
    const uint boundary = range.edges[0].segments + range.edges[1].segments +
        range.edges[2].segments + range.edges[3].segments;
    const uint rows = range.edges[4].segments - 1u, columns = range.edges[5].segments - 1u;
    if (!rows || !columns) return triangle ? uint3(0u, 2u, 3u) : uint3(0u, 1u, 2u);
    uint outer_edge = 0u;
    for (uint edge = 0u; edge < 4u; ++edge) {
        const uint outer = range.edges[edge].segments;
        const uint inner = (edge & 1u ? columns : rows) - 1u;
        if (triangle < outer + inner) {
            const uint3 strip = x64arm_gl_tess_strip(outer, inner, triangle);
            uint3 points;
            for (uint i = 0u; i < 3u; ++i) {
                const uint j = strip[i];
                points[i] = j <= outer ? x64arm_gl_tess_ring_point(outer_edge, 0u, boundary, j) :
                    boundary + x64arm_gl_tess_grid_edge(edge, columns, rows, j - outer - 1u);
            }
            return points;
        }
        triangle -= outer + inner;
        outer_edge += outer;
    }
    const uint cell = triangle / 2u;
    const uint lower = boundary + cell / (columns - 1u) * columns + cell % (columns - 1u);
    const uint upper = lower + columns;
    return triangle & 1u ? uint3(lower, upper + 1u, upper) : uint3(lower, lower + 1u, upper + 1u);
}
)msl";
    return source;
}

void glsl_expanded_tessellation_vertex(std::string& msl,std::string_view entry,const GlslTessellationLayout& layout){
    constexpr std::string_view attribute_end=") ]] ";
    const bool triangles=layout.domain==GlTessellationDomain::triangles;
    const bool isolines=layout.domain==GlTessellationDomain::isolines;
    const bool polygons=!isolines && !layout.point_mode;
    const auto patch=msl.find(triangles?"[[ patch(triangle, ":"[[ patch(quad, ");
    const auto patch_end=msl.find(attribute_end,patch);
    const auto declaration=msl.find(std::string(entry)+"(",patch_end);
    if(patch==msl.npos || patch_end==msl.npos || declaration==msl.npos)
        throw std::invalid_argument("Metal 細分求值階段缺少 patch 入口");
    const auto parameters_start=declaration+entry.size()+1;
    const auto parameters_end=msl.find(")\n{",parameters_start);
    if(parameters_end==msl.npos)throw std::invalid_argument("Metal 細分求值階段缺少函式主體");

    auto parameters=msl.substr(parameters_start,parameters_end-parameters_start);
    const auto take_builtin=[&](const std::regex& pattern){
        std::smatch found;
        if(!std::regex_search(parameters,found,pattern))return std::string{};
        const auto name=found[1].str();
        const auto start=static_cast<std::size_t>(found.position()),length=static_cast<std::size_t>(found.length());
        if(start>=2 && parameters.compare(start-2,2,", ")==0)parameters.erase(start-2,length+2);
        else parameters.erase(start,length+(parameters.compare(start+length,2,", ")==0?2:0));
        return name;
    };
    static const std::regex coordinate(R"(float[23] (gl_TessCoord\w*) \[\[position_in_patch\]\])");
    static const std::regex primitive(R"(uint (gl_PrimitiveID) \[\[patch_id\]\])");
    const auto coord=take_builtin(coordinate);
    const auto patch_id=take_builtin(primitive);
    std::ostringstream body;
    // 各批使用單調不減的頂點結束位置。搜尋會跳過被剔除且沒有分配頂點的 patch。
    body<<R"msl(
    uint first = 0u, last = x64arm_gl_tess_batch[1];
    while (first < last) {
        const uint mid = first + (last - first) / 2u;
        if (x64arm_gl_tess_vertex < x64arm_gl_tess_ranges[mid].end) last = mid;
        else first = mid + 1u;
    }
)msl";
    if(!patch_id.empty())body<<"    uint "<<patch_id<<" = x64arm_gl_tess_batch[0] + first;\n";
    if(!coord.empty()){
        body<<R"msl(    const auto range = x64arm_gl_tess_ranges[first];
    const uint local = x64arm_gl_tess_vertex - (first ? x64arm_gl_tess_ranges[first-1u].end : 0u);
)msl";
        if(polygons){
            body<<"    const uint corner = local % 3u;\n";
            const auto index=layout.counterclockwise?"corner":"(3u - corner) % 3u";
            body<<"    const uint point = x64arm_gl_tess_polygon(range, local / 3u)["<<index<<"];\n";
        }
        body<<"    auto "<<coord<<" = x64arm_gl_tess_coordinates(range, "<<(polygons?"point":"local")
            <<", x64arm_gl_tess_batch[2]);\n";
    }
    const auto generated="uint x64arm_gl_tess_vertex [[vertex_id]], const device X64ARMGLTessRange* x64arm_gl_tess_ranges [[buffer("+
        std::to_string(gl_tess_ranges_buffer)+")]], constant uint* x64arm_gl_tess_batch [[buffer("+
        std::to_string(gl_tess_batch_buffer)+")]]";
    msl.insert(parameters_end+3,body.str());
    msl.replace(parameters_start,parameters_end-parameters_start,generated+(parameters.empty()?"":", "+parameters));
    auto helpers=glsl_tessellation_range_msl(isolines);
    if(!coord.empty()){
        helpers+=glsl_expanded_tessellation_coordinates(layout);
        if(polygons)helpers+=glsl_tessellation_polygon_indices(triangles);
    }
    msl.replace(patch,patch_end+attribute_end.size()-patch,helpers);
}

struct GlTessellationBuild {
    GlslTessellationLayout& layout;
    GlTessellationInterface vertices,controls,patches;
    bool has_vertices{},has_controls{};
};

GlslStageInterfaceIR glsl_stage_interface_ir(std::vector<unsigned> words,std::string_view default_block,
                                       const glslang::TIntermediate& original){
    class ExplicitVaryings final:public glslang::TIntermTraverser {
    public:
        std::set<std::string> inputs,outputs;
        void visitSymbol(glslang::TIntermSymbol* symbol)override{
            const auto& qualifier=symbol->getQualifier();
            if(qualifier.storage!=glslang::EvqVaryingIn && qualifier.storage!=glslang::EvqVaryingOut)return;
            auto& declarations=qualifier.storage==glslang::EvqVaryingIn?inputs:outputs;
            const auto& type=symbol->getType();
            if(type.getBasicType()==glslang::EbtBlock){
                const std::string block(type.getTypeName().c_str());
                if(qualifier.hasLocation())declarations.insert(block);
                for(const auto& member:*type.getStruct())if(member.type->getQualifier().hasLocation())
                    declarations.insert(block+"."+member.type->getFieldName().c_str());
            }else if(qualifier.hasLocation())declarations.insert(symbol->getAccessName().c_str());
        }
    } declarations;
    original.getTreeRoot()->traverse(&declarations);
    return {std::move(words),std::string(default_block),
        {declarations.inputs.begin(),declarations.inputs.end()},{declarations.outputs.begin(),declarations.outputs.end()}};
}

struct GlStageInterfaceVarying {
    unsigned variable,id,member;
    bool patch,scalar_or_vector;
    std::vector<GlslVarying> slots;
};

std::vector<GlStageInterfaceVarying> glsl_stage_interface_varyings(const GlslStage& stage,
                                                                 const GlRasterCompiler& compiler,bool input){
    const auto& ir=stage.interface_ir;
    const auto resources=compiler.get_shader_resources();
    const auto& explicit_locations=input?ir.explicit_inputs:ir.explicit_outputs;
    const auto explicitly_located=[&](const std::string& name){
        return std::ranges::find(explicit_locations,name)!=explicit_locations.end();
    };
    std::vector<GlStageInterfaceVarying> varyings;
    const bool vertex_array=stage.stage==gl_tess_control_shader ||
        (input && stage.stage==gl_tess_evaluation_shader);
    for(const auto& resource:input?resources.stage_inputs:resources.stage_outputs){
        if(compiler.has_decoration(resource.id,spv::DecorationBuiltIn) || resource.name.starts_with("gl_"))continue;
        auto type=compiler.get_type(resource.type_id);
        const bool block=type.basetype==spirv_cross::SPIRType::Struct && compiler.has_decoration(resource.base_type_id,spv::DecorationBlock);
        const auto name=block?compiler.get_name(resource.base_type_id):resource.name;
        if(name.starts_with("gl_"))continue;
        const bool patch=compiler.has_decoration(resource.id,spv::DecorationPatch);
        if(!patch && vertex_array){
            if(type.array.empty())throw std::invalid_argument("細分階段每頂點介面缺少外層陣列");
            type.array.pop_back();
        }
        const auto add=[&](const auto& field,unsigned id,unsigned member,const std::string& label,unsigned location,
                           unsigned component,bool explicit_location){
            using Type=spirv_cross::SPIRType;
            const bool scalar_or_vector=!block && field.array.empty() && field.columns==1 && field.width==32 &&
                (field.basetype==Type::Float || field.basetype==Type::Int || field.basetype==Type::UInt);
            auto& varying=varyings.emplace_back(GlStageInterfaceVarying{resource.id,id,member,patch,scalar_or_vector,{}});
            collect_varying_slots(compiler,field,label,location,component,explicit_location,varying.slots);
        };
        const auto member_located=[&](unsigned i){return compiler.has_member_decoration(resource.base_type_id,i,spv::DecorationLocation);};
        bool individual=false;
        if(block)for(unsigned i=0;i<type.member_types.size();++i)individual|=member_located(i);
        if(individual){
            if(!type.array.empty())throw std::invalid_argument("介面區塊陣列的個別欄位位置無法映射");
            for(unsigned i=0;i<type.member_types.size();++i){
                if(compiler.has_member_decoration(resource.base_type_id,i,spv::DecorationBuiltIn))continue;
                if(!member_located(i))throw std::invalid_argument("介面區塊缺少欄位位置");
                const auto member=name+"."+compiler.get_member_name(resource.base_type_id,i);
                add(compiler.get_type(type.member_types[i]),resource.base_type_id,i,member,
                    compiler.get_member_decoration(resource.base_type_id,i,spv::DecorationLocation),
                    compiler.get_member_decoration(resource.base_type_id,i,spv::DecorationComponent),
                    explicitly_located(name) || explicitly_located(member));
            }
            continue;
        }
        add(type,resource.id,UINT32_MAX,name,compiler.get_decoration(resource.id,spv::DecorationLocation),
            compiler.get_decoration(resource.id,spv::DecorationComponent),explicitly_located(name));
    }
    return varyings;
}

GlStageInterfaceRemap glsl_stage_interface_remap(const GlslStage& producer,const GlslStage& consumer){
    GlRasterCompiler output_compiler(producer.interface_ir.words),input_compiler(consumer.interface_ir.words);
    const auto outputs=glsl_stage_interface_varyings(producer,output_compiler,false);
    const auto inputs=glsl_stage_interface_varyings(consumer,input_compiler,true);
    GlStageInterfaceRemap remap;
    std::map<unsigned,unsigned> block_producers;
    for(const auto& input:inputs){
        if(input.slots.empty())continue;
        const auto found=std::ranges::find_if(outputs,[&](const auto& output){
            const auto matches=[&](const GlslVarying& out,const GlslVarying& in){
                if(in.explicit_location!=out.explicit_location || in.component!=out.component ||
                   in.scalar_type!=out.scalar_type || in.width!=out.width)return false;
                if(in.components!=out.components && !(in.explicit_location && input.scalar_or_vector &&
                   output.scalar_or_vector && out.components>in.components))return false;
                return in.explicit_location?out.location==in.location:out.name==in.name;
            };
            return output.patch==input.patch && output.slots.size()==input.slots.size() &&
                std::ranges::equal(output.slots,input.slots,matches);
        });
        if(found==outputs.end()){
            remap.undefined.insert(input.variable);
            continue;
        }
        if(input.member!=UINT32_MAX){
            const auto [owner,added]=block_producers.try_emplace(input.variable,found->variable);
            if(!added && owner->second!=found->variable){
                remap.undefined.insert(input.variable);
                continue;
            }
        }
        const auto location=input.slots.front().location;
        const auto mapped=found->slots.front().location;
        if(consumer.stage==gl_fragment_shader && input.slots.front().components<found->slots.front().components){
            spirv_cross::MSLShaderInterfaceVariable binding{};
            binding.location=mapped;
            binding.component=found->slots.front().component;
            binding.vecsize=found->slots.front().components;
            remap.fragment_padding.push_back(binding);
        }
        for(std::size_t i=1;i<input.slots.size();++i)if(input.slots[i].location-location!=found->slots[i].location-mapped)
            remap.undefined.insert(input.variable);
        if(location!=mapped)remap.locations.push_back({input.variable,input.id,input.member,mapped});
    }
    std::erase_if(remap.locations,[&](const auto& location){return remap.undefined.contains(location.variable);});

    output_compiler.update_active_builtins();
    input_compiler.update_active_builtins();
    const auto builtin_outputs=output_compiler.get_shader_resources().builtin_outputs;
    const auto builtin_inputs=input_compiler.get_shader_resources().builtin_inputs;
    for(const auto& input:builtin_inputs){
        const auto builtin=input.builtin;
        const bool distance=builtin==spv::BuiltInClipDistance || builtin==spv::BuiltInCullDistance;
        const bool fragment=consumer.stage==gl_fragment_shader;
        const bool per_vertex=distance || (!fragment && (builtin==spv::BuiltInPosition || builtin==spv::BuiltInPointSize));
        if(!per_vertex || !input_compiler.has_active_builtin(builtin,spv::StorageClassInput))continue;
        const auto found=std::ranges::find(builtin_outputs,builtin,&spirv_cross::BuiltInResource::builtin);
        const auto* output_type=found!=builtin_outputs.end() && output_compiler.has_active_builtin(builtin,spv::StorageClassOutput)
            ?&output_compiler.get_type(found->value_type_id):nullptr;
        const auto& input_type=input_compiler.get_type(input.value_type_id);
        if(fragment){
            const auto provided=output_type?array_count(*output_type):0U;
            if(provided<array_count(input_type)){
                auto& limit=builtin==spv::BuiltInClipDistance?remap.fragment_distances.clip:remap.fragment_distances.cull;
                limit=provided;
            }
            continue;
        }
        if(output_type && input_type.basetype==output_type->basetype && input_type.width==output_type->width &&
           input_type.vecsize==output_type->vecsize && input_type.columns==output_type->columns &&
           std::ranges::equal(input_type.array,output_type->array))continue;
        // 保留 gl_in 內仍有對應輸出的欄位，只替換未配對的成員。
        const auto id=input.resource.id;
        const auto& block=input_compiler.get_type(input.resource.base_type_id);
        if(block.basetype!=spirv_cross::SPIRType::Struct){
            remap.undefined.insert(id);
            continue;
        }
        for(unsigned member=0;member<block.member_types.size();++member){
            if(input_compiler.has_member_decoration(block.self,member,spv::DecorationBuiltIn) &&
               input_compiler.get_member_decoration(block.self,member,spv::DecorationBuiltIn)==builtin){
                auto& unresolved=remap.builtin_blocks[id];
                unresolved.array_dimensions=input_compiler.get_type(input.resource.type_id).array.size();
                unresolved.missing_members.insert(member);
                break;
            }
        }
    }
    return remap;
}

void glsl_tessellation_reflect_uniform_stages(GlslResult& result,glslang::TProgram& program,int options){
    // glslang 的合併反射會把先前已見的 uniform 標記到後續階段；逐階段反射才能區分 TCS／TES。
    std::map<std::string,unsigned,std::less<>> values,blocks,buffer_variables;
    for(const auto stage:gl_shader_stages){
        const auto language_stage=language(stage);
        const auto* intermediate=program.getIntermediate(language_stage);
        if(!intermediate)continue;
        glslang::TReflection reflection(static_cast<EShReflectionOptions>(options),language_stage,language_stage);
        if(!reflection.addStage(language_stage,*intermediate))
            throw std::invalid_argument("無法建立 GLSL 細分階段的 uniform 反射");
        const auto flag=1U<<gl_shader_stage_index(stage);
        for(int i=0;i<reflection.getNumUniforms();++i)values[reflection.getUniform(i).name]|=flag;
        for(int i=0;i<reflection.getNumUniformBlocks();++i)blocks[reflection.getUniformBlock(i).name]|=flag;
        for(int i=0;i<reflection.getNumBufferVariables();++i)buffer_variables[reflection.getBufferVariable(i).name]|=flag;
    }
    const auto set=[&](auto& field,const auto& flags){
        if(const auto found=flags.find(field.name);found!=flags.end())field.stages=found->second;
    };
    for(auto& item:result.active_uniforms)set(item,values);
    for(auto& item:result.uniform_blocks)set(item,blocks);
    for(auto& item:result.buffer_variables)set(item.member,buffer_variables);
    for(auto& block:result.storage_blocks){
        block.stages=0;
        for(const auto member:block.uniforms)block.stages|=result.buffer_variables[member].member.stages;
    }
    for(auto& block:result.atomic_counter_buffers){
        block.stages=0;
        for(const auto member:block.uniforms)block.stages|=result.active_uniforms[member].stages;
    }
}
