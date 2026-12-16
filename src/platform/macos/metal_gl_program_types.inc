struct GlShader {
    GlslSource source;
    std::shared_ptr<const std::vector<std::uint32_t>> spirv;
    GlSpirvUniforms spirv_uniforms;
    std::string log;
    bool source_set{},compiled{},deleted{};
    GlObjectLabel label;
};
struct GlStageBlockBinding {unsigned argument{},block{},data_size{};};
struct GlStageStorageBinding {unsigned argument{},block{},data_size{};bool writable{};};
struct GlFragmentFunction {
    id<MTLFunction> shader;
    id<MTLArgumentEncoder> arguments;
};
struct GlProgramStage {
    GlslStage reflection;
    std::uint64_t generation{};
    id<MTLFunction> function,flipped,coverage,sample,layered,layered_points;
    id<MTLComputePipelineState> compute;
    id<MTLArgumentEncoder> arguments,flipped_arguments,coverage_arguments,sample_arguments,layered_arguments,layered_point_arguments;
    std::array<GlFragmentFunction,3> alpha_test;
    std::vector<std::uint8_t> uniforms;
    std::vector<std::vector<int>> units;
    std::vector<std::vector<int>> image_units;
    std::vector<GlStageBlockBinding> blocks;
    std::vector<GlStageStorageBinding> storage;
};
struct GlSubroutineSelection {
    std::uint64_t generation{};
    std::vector<std::uint32_t> values;
};
enum class GlUniformKind {value,sampler,image};
struct GlUniformTarget {unsigned stage{},index{},element{},remaining{};GlUniformKind kind{};};
struct GlUniformLocation {unsigned type{},components{},columns{},remaining{};bool array{};std::vector<GlUniformTarget> targets;};
struct GlProgramLinkInputs {
    std::vector<GlslSource> sources;
    std::map<std::string,unsigned> attributes;
    GlslFragmentBindings fragments;
    GlslTransformFeedbackRequest feedback;
    std::array<GlSpirvUniforms,gl_shader_stage_count> uniforms;
    bool spirv{},separable{};
};
struct GlVertexCapturePipeline {
    id<MTLComputePipelineState> state;
    unsigned stride{};
};
struct GlFeedbackNative {
    id<MTLFunction> capture;
    id<MTLArgumentEncoder> arguments;
    std::array<id<MTLComputePipelineState>,gl_feedback_buffer_count> pack;
    std::map<std::string,GlVertexCapturePipeline> variants;
};
struct GlTessellationEvaluation {
    id<MTLFunction> function;
    id<MTLComputePipelineState> state;
    id<MTLArgumentEncoder> arguments;
    unsigned stride{};
};
struct GlTessellationNative {
    std::map<std::string,GlVertexCapturePipeline> variants;
    id<MTLComputePipelineState> control,factors;
    std::array<GlTessellationEvaluation,2> evaluation;
    unsigned control_stride{},patch_stride{};
};
struct GlTessellationScratch final:GraphicsObject {
    std::array<std::shared_ptr<MetalPooledBuffer>,6> buffers;
    std::array<std::shared_ptr<GpuMemoryReservation>,6> leases;
    unsigned count{};
};
struct GlTessellatedPatches {
    id<MTLBuffer> control_points,patch_constants,raw_factors,hardware_factors;
    unsigned input_count{},output_count{},patches{},instances{};
    unsigned control_stride{},patch_stride{},factor_stride{};
    bool default_levels{};
    std::shared_ptr<GlTessellationScratch> scratch;
    id<MTLBuffer> expanded_ranges,expanded_arguments;
    unsigned range_stride{};
    unsigned primitive_mode{};
};
struct GlFeedbackTargets {
    std::array<std::shared_ptr<GraphicsResource>,gl_feedback_buffer_count> resources;
    std::array<unsigned,gl_feedback_buffer_count> origins{};
    std::uint64_t vertices{};
};
struct GlTessellationReplay {
    std::shared_ptr<MetalPooledBuffer> output;
    std::shared_ptr<GpuMemoryReservation> lease;
    unsigned stride{};
};
struct GlProgramExecutable {
    std::map<std::string,unsigned> linked_attributes;
    std::map<std::string,int> locations;
    std::map<unsigned,std::size_t> uniform_location_slots;
    std::vector<GlUniformLocation> uniforms;
    std::vector<GlslActiveVariable> active_uniforms,active_attributes;
    std::vector<GlslUniformBlock> uniform_blocks;
    std::vector<GlslUniformBlock> storage_blocks;
    std::vector<GlslUniformBlock> atomic_counter_buffers;
    std::vector<GlslBufferVariable> buffer_variables;
    std::vector<GlslProgramVariable> program_inputs,program_outputs;
    GlslTransformFeedbackLayout feedback;
    GlslTessellationLayout tessellation;
    GlFeedbackNative feedback_native;
    GlTessellationNative tessellation_native;
    std::vector<std::int32_t> resource_uniform_locations;
    std::vector<GlProgramStage> stages;
    std::shared_ptr<GlProgramStage> raster_fragment;
    // 共用 context 快取使用全程序唯一的 link 世代，刪除／重連後不可命中舊管線。
    std::uint64_t pipeline_generation{};
    // 啟用狀態另由各 context 核對；這裡只快取程式連結與 sampler 的驗證結果。
    std::optional<std::string_view> validation_error;
    std::vector<std::uint8_t> binary;
    bool dual_source{},spirv{},linked_separable{};
};
struct GlProgram:GlProgramExecutable {
    std::map<unsigned,std::shared_ptr<GlShader>> attached;
    std::map<std::string,unsigned> attribute_bindings;
    GlslFragmentBindings fragment_bindings;
    GlslTransformFeedbackRequest feedback_request;
    std::string log;
    unsigned current_contexts{};
    bool linked{},validated{},deleted{},retrievable{},separable{};
    GlObjectLabel label;
};
struct GlPipelineProgram {
    unsigned name{};
    std::shared_ptr<GlProgram> program;
};
struct GlTessellationAdapter {
    GlslTessellationLayout layout;
    GlTessellationNative native;
    std::array<GlProgramStage,3> stages;
    std::array<std::uint64_t,3> generations{};
};
struct GlProgramPipeline {
    std::array<GlPipelineProgram,gl_shader_stage_count> stages;
    GlPipelineProgram active;
    std::array<std::uint64_t,2> adapter_generations{};
    GlProgramStage fragment_adapter;
    std::unique_ptr<GlTessellationAdapter> tessellation_adapter;
    GlObjectLabel label;
    std::string log;
    bool created{},validated{};
};
struct GlBoundStage {
    GlProgram* program{};
    GlProgramStage* stage{};
    unsigned index{};
    GlProgramStage* adapter{};
    GlProgramStage* executable()const{return adapter?adapter:stage;}
    bool has_default_uniforms()const{return !adapter || !adapter->reflection.initial_uniforms.empty();}
};
struct GlBuffer:OpenGlBuffer {
    std::shared_ptr<GraphicsResource> resource;
    std::uint64_t content_generation{};
    bool storage_gpu_written{},storage_mapping_dirty{};
    GlObjectLabel label;
};
struct GlIndexedBuffer {
    std::shared_ptr<GlBuffer> buffer;
    std::uint64_t offset{},size{}; // size 為零時，以目前的整個資料存放區為範圍。
};
struct GlTransformFeedback {
    std::array<GlIndexedBuffer,gl_feedback_buffer_count> buffers;
    std::uint64_t generation{},vertices{},last_vertices{};
    unsigned mode{};
    bool created{},active{},paused{},completed{};
    bool running()const{return active && !paused;}
};
struct GlStageUniformBuffer {
    id<MTLBuffer> buffer{nil};
    std::shared_ptr<GraphicsResource> resource;
    NSUInteger offset{};
};
struct GlStageStorageBuffer {
    std::shared_ptr<GlBuffer> buffer;
    std::shared_ptr<GraphicsResource> resource;
    NSUInteger offset{};
    unsigned argument{},length{};
    bool writable{};
};
struct GlImageBinding {
    unsigned name{},level{},layer{},access{0x88b8},format{0x8229};
    bool layered{};
};
struct GlStageImage {
    id<MTLTexture> native{nil};
    std::shared_ptr<GpuMemoryReservation> lease;
    std::shared_ptr<GlBuffer> buffer;
    std::shared_ptr<GraphicsResource> resource;
    unsigned argument{},name{},access{};
};
struct GlStageBuffers {
    std::array<GlStageUniformBuffer,gl_stage_uniform_blocks> uniforms;
    std::vector<GlStageStorageBuffer> storage;
    std::vector<GlStageImage> images;
};
struct GlVertexCaptureInputs {
    MTLVertexDescriptor* layout;
    std::span<const id<MTLBuffer>> buffers;
    std::span<const NSUInteger> offsets;
    std::span<const std::shared_ptr<GraphicsResource>> resources;
    std::span<const std::shared_ptr<GpuMemoryReservation>> leases;
    const std::string& key;
};
// 屬性記錄格式與索引；binding 記錄資料來源與取樣頻率，可由多個屬性共用。
struct GlVertexAttribute {
    unsigned size{4},type{0x1406},binding{},relative{},legacy_stride{};
    std::uint64_t legacy_pointer{};
    bool enabled{},normalized{},integer{},wide{},legacy_normalization{};
    unsigned components()const{return size==0x80e1?4U:size;}
};
struct GlVertexBinding {
    std::shared_ptr<GlBuffer> buffer,client_data;
    std::uint64_t offset{};
    unsigned stride{16},divisor{};
    bool client{};
    const std::shared_ptr<GlBuffer>& source()const{return client?client_data:buffer;}
    std::uint64_t source_offset()const{return client?0:offset;}
};
struct GlCurrentVertexAttribute {
    std::array<std::uint32_t,4> words{0,0,0,std::bit_cast<std::uint32_t>(1.F)};
    unsigned type{0x1406};
    std::array<double,4> doubles{0,0,0,1};
    double value(unsigned index)const{
        const auto word=words[index];
        switch(type){
        case 0x1404:return std::bit_cast<std::int32_t>(word);
        case 0x1405:return word;
        case 0x140a:return doubles[index];
        default:return std::bit_cast<float>(word);
        }
    }
};
struct GlVertexArray {
    std::array<GlVertexAttribute,gl_vertex_slots> attributes;
    std::array<GlVertexBinding,gl_vertex_slots> bindings;
    std::shared_ptr<GlBuffer> elements;
    bool created{};
    GlObjectLabel label;
    GlVertexArray(){for(unsigned i=0;i<attributes.size();++i)attributes[i].binding=i;}
};
// renderbuffer：format 為 glRenderbufferStorage 的內部格式（初始 GL_RGBA）；samples 為實際配置的樣本數（0 表示單一樣本）。
// bound 表示名稱已實體化。GenRenderbuffers 只保留名稱，繫結、CreateRenderbuffers 或 EXT 直接存取可建立物件。
struct GlRenderbuffer {Texture texture;unsigned format{0x1908},width{},height{},samples{};bool bound{};GlObjectLabel label;};
inline constexpr std::array gl_renderbuffer_sample_counts{2U,4U,8U};
// 附件：貼圖附件每次使用時依名稱重新取得 textures_ 的最新內容；renderbuffer 附件保留物件本身，刪除名稱後仍可使用到解除附加。
struct GlAttachment {
    unsigned name{},level{};
    Texture texture;
    std::shared_ptr<GlRenderbuffer> renderbuffer;
    unsigned texture_target{},layer{};
    bool layered{};
    unsigned native_level{},layer_count{1};
    id<MTLTexture> slice_view{nil};
};
struct GlFramebuffer {
    std::map<unsigned,GlAttachment> attachments;
    std::vector<unsigned> draw_buffers{0x8ce0};
    unsigned read_buffer{0x8ce0};
    bool bound{};
    // 對應 GL_FRAMEBUFFER_DEFAULT_WIDTH 至 GL_FRAMEBUFFER_DEFAULT_FIXED_SAMPLE_LOCATIONS。
    std::array<unsigned,5> defaults{};
    unsigned width{},height{},layers{},samples{1};
    GlObjectLabel label;
};
struct GlProgrammable {
    GlPatchState patch;
    // shader、program 與 buffer 屬 wglShareLists 的共用物件；framebuffer 與 VAO 是容器物件，各 context 獨立。
    GlSharedNames<std::shared_ptr<GlShader>> shaders;
    GlSharedNames<std::shared_ptr<GlProgram>> programs;
    GlSharedNames<std::shared_ptr<GlBuffer>> buffers;
    // renderbuffer 與貼圖相同屬共用物件；名稱已配置但尚未綁定時值為空指標。
    GlSharedNames<std::shared_ptr<GlRenderbuffer>> renderbuffers;
    GlSharedNames<std::shared_ptr<GlSampler>> samplers;
    std::map<unsigned,std::shared_ptr<GlFramebuffer>> framebuffers;
    std::map<unsigned,unsigned> buffer_bindings;
    std::array<GlIndexedBuffer,gl_uniform_binding_count> uniform_bindings;
    std::array<GlIndexedBuffer,gl_storage_binding_count> storage_bindings;
    std::array<GlIndexedBuffer,gl_atomic_counter_binding_count> atomic_counter_bindings;
    std::map<unsigned,GlTransformFeedback> feedbacks{{0,{.created=true}}};
    unsigned feedback_name{},next_feedback{1};
    GlTransformFeedback& feedback(){return feedbacks.at(feedback_name);}
    const GlTransformFeedback& feedback()const{return feedbacks.at(feedback_name);}
    std::array<GlImageBinding,gl_image_unit_count> image_bindings;
    std::map<unsigned,GlVertexArray> vertex_arrays{{0,{}}};
    // CURRENT_VERTEX_ATTRIB 是 context 狀態，不隨 VAO 綁定切換。
    std::array<GlCurrentVertexAttribute,16> attribute_values{};
    unsigned next_vertex_array{1},vertex_array{};
    GlVertexArray& vao(){return vertex_arrays.at(vertex_array);}
    std::array<unsigned,gl_texture_unit_count> texture_units{};
    // 綁定屬 context 狀態，保留共用物件直到本 context 解除綁定。
    std::array<std::shared_ptr<GlSampler>,gl_texture_unit_count> sampler_units{};
    std::shared_ptr<GlProgram> current;
    std::array<GlSubroutineSelection,gl_shader_stage_count> subroutine_selection;
    std::map<unsigned,GlProgramPipeline> pipelines;
    unsigned next_pipeline{1},pipeline{};
    GlSharedCounter next_object{1},next_buffer{1},next_renderbuffer{1},next_sampler{1};
    unsigned next_framebuffer{1},program{},active_texture{},draw_framebuffer{},read_framebuffer{},renderbuffer{};
    unsigned polygon_mode{0x1b02};
    std::uint64_t compiles{},links{},compile_ns{},link_ns{};
    std::uint64_t buffer_uploads{},buffer_upload_bytes{},direct_vertex_bindings{},direct_index_draws{},converted_vertices{};
    std::uint64_t uniform_buffer_bindings{},uniform_buffer_fallbacks{};
};
// renderbuffer 內部格式對應的 Metal 格式、每像素位元組，以及 GL_RENDERBUFFER_{RED,GREEN,BLUE,ALPHA,DEPTH,STENCIL}_SIZE 回報的位元數。
// RGB 類格式以 RGBA 儲存但回報 0 個 alpha 位元；深度一律以 32 位元浮點保存。
struct GlRenderbufferFormat {MTLPixelFormat format;unsigned bytes;std::array<unsigned,6> bits;};
struct GlIntegerColor {
    unsigned internal;
    MTLPixelFormat format;
    unsigned components,storage_components,component_bytes;
    bool signed_values;
    unsigned bytes()const{return component_bytes?storage_components*component_bytes:4;}
    unsigned bits(unsigned channel)const{
        if(channel>=components)return 0;
        return component_bytes?component_bytes*8:channel==3?2:10;
    }
};
inline constexpr GlIntegerColor gl_integer_colors[]{
    {0x8231,MTLPixelFormatR8Sint,1,1,1,true},{0x8232,MTLPixelFormatR8Uint,1,1,1,false},
    {0x8237,MTLPixelFormatRG8Sint,2,2,1,true},{0x8238,MTLPixelFormatRG8Uint,2,2,1,false},
    {0x8d8f,MTLPixelFormatRGBA8Sint,3,4,1,true},{0x8d7d,MTLPixelFormatRGBA8Uint,3,4,1,false},
    {0x8d8e,MTLPixelFormatRGBA8Sint,4,4,1,true},{0x8d7c,MTLPixelFormatRGBA8Uint,4,4,1,false},
    {0x8233,MTLPixelFormatR16Sint,1,1,2,true},{0x8234,MTLPixelFormatR16Uint,1,1,2,false},
    {0x8239,MTLPixelFormatRG16Sint,2,2,2,true},{0x823a,MTLPixelFormatRG16Uint,2,2,2,false},
    {0x8d89,MTLPixelFormatRGBA16Sint,3,4,2,true},{0x8d77,MTLPixelFormatRGBA16Uint,3,4,2,false},
    {0x8d88,MTLPixelFormatRGBA16Sint,4,4,2,true},{0x8d76,MTLPixelFormatRGBA16Uint,4,4,2,false},
    {0x8235,MTLPixelFormatR32Sint,1,1,4,true},{0x8236,MTLPixelFormatR32Uint,1,1,4,false},
    {0x823b,MTLPixelFormatRG32Sint,2,2,4,true},{0x823c,MTLPixelFormatRG32Uint,2,2,4,false},
    {0x8d83,MTLPixelFormatRGBA32Sint,3,4,4,true},{0x8d71,MTLPixelFormatRGBA32Uint,3,4,4,false},
    {0x8d82,MTLPixelFormatRGBA32Sint,4,4,4,true},{0x8d70,MTLPixelFormatRGBA32Uint,4,4,4,false},
    {0x906f,MTLPixelFormatRGB10A2Uint,4,4,0,false},
};
inline const GlIntegerColor* gl_integer_color(MTLPixelFormat format){
    for(const auto& item:gl_integer_colors)if(item.format==format && item.components==item.storage_components)return &item;
    return nullptr;
}
inline bool gl_snorm_color(MTLPixelFormat format){
    return format==MTLPixelFormatR8Snorm || format==MTLPixelFormatRG8Snorm || format==MTLPixelFormatRGBA8Snorm ||
        format==MTLPixelFormatR16Snorm || format==MTLPixelFormatRG16Snorm || format==MTLPixelFormatRGBA16Snorm;
}
inline bool gl_float_color(MTLPixelFormat format){
    switch(format){
    case MTLPixelFormatR16Float:case MTLPixelFormatRG16Float:case MTLPixelFormatRGBA16Float:
    case MTLPixelFormatR32Float:case MTLPixelFormatRG32Float:case MTLPixelFormatRGBA32Float:
    case MTLPixelFormatRG11B10Float:return true;
    default:return false;
    }
}
inline const GlIntegerColor* gl_integer_renderbuffer(unsigned internal){
    for(const auto& item:gl_integer_colors)if(item.internal==internal)return &item;
    return nullptr;
}
inline std::optional<GlRenderbufferFormat> gl_renderbuffer_format(unsigned internal){
    if(const auto* item=gl_integer_renderbuffer(internal)){
        return GlRenderbufferFormat{item->format,item->bytes(),{item->bits(0),item->bits(1),item->bits(2),item->bits(3),0,0}};
    }
    switch(internal){
    case 0x1908:case 0x8058:case 0x8056:case 0x8057:return GlRenderbufferFormat{MTLPixelFormatRGBA8Unorm,4,{8,8,8,8,0,0}};
    case 0x1907:case 0x8051:case 0x8d62:case 0x804f:case 0x8050:return GlRenderbufferFormat{MTLPixelFormatRGBA8Unorm,4,{8,8,8,0,0,0}};
    case 0x8059:case 0x805b:return GlRenderbufferFormat{MTLPixelFormatRGBA16Unorm,8,{16,16,16,16,0,0}};
    case 0x8229:return GlRenderbufferFormat{MTLPixelFormatR8Unorm,1,{8,0,0,0,0,0}};
    case 0x822b:return GlRenderbufferFormat{MTLPixelFormatRG8Unorm,2,{8,8,0,0,0,0}};
    case 0x822a:return GlRenderbufferFormat{MTLPixelFormatR16Unorm,2,{16,0,0,0,0,0}};
    case 0x822c:return GlRenderbufferFormat{MTLPixelFormatRG16Unorm,4,{16,16,0,0,0,0}};
    case 0x822d:return GlRenderbufferFormat{MTLPixelFormatR16Float,2,{16,0,0,0,0,0}};
    case 0x822f:return GlRenderbufferFormat{MTLPixelFormatRG16Float,4,{16,16,0,0,0,0}};
    case 0x881a:return GlRenderbufferFormat{MTLPixelFormatRGBA16Float,8,{16,16,16,16,0,0}};
    case 0x881b:return GlRenderbufferFormat{MTLPixelFormatRGBA16Float,8,{16,16,16,0,0,0}};
    case 0x822e:return GlRenderbufferFormat{MTLPixelFormatR32Float,4,{32,0,0,0,0,0}};
    case 0x8230:return GlRenderbufferFormat{MTLPixelFormatRG32Float,8,{32,32,0,0,0,0}};
    case 0x8814:return GlRenderbufferFormat{MTLPixelFormatRGBA32Float,16,{32,32,32,32,0,0}};
    case 0x8815:return GlRenderbufferFormat{MTLPixelFormatRGBA32Float,16,{32,32,32,0,0,0}};
    case 0x8c3a:return GlRenderbufferFormat{MTLPixelFormatRG11B10Float,4,{11,11,10,0,0,0}};
    case 0x1902:case 0x81a5:case 0x81a6:case 0x81a7:case 0x8cac:return GlRenderbufferFormat{MTLPixelFormatDepth32Float,4,{0,0,0,0,32,0}};
    case 0x84f9:case 0x88f0:case 0x8cad:return GlRenderbufferFormat{MTLPixelFormatDepth32Float_Stencil8,8,{0,0,0,0,32,8}};
    case 0x8d46:case 0x8d47:case 0x8d48:case 0x8d49:return GlRenderbufferFormat{MTLPixelFormatStencil8,1,{0,0,0,0,0,8}};
    default:return std::nullopt;}
}
inline std::optional<GlRenderbufferFormat> gl_multisample_format(unsigned internal){
    if(internal==0x8c41 || internal==0x8c43)
        return GlRenderbufferFormat{MTLPixelFormatRGBA8Unorm_sRGB,4,{8,8,8,internal==0x8c43?8U:0U,0,0}};
    return gl_renderbuffer_format(internal);
}
// 繪製目標格式的各通道位元數（GL_FRAMEBUFFER_ATTACHMENT_*_SIZE 與 GetTexLevelParameter 共用）：紅、綠、藍、alpha、深度、模板。
inline std::array<unsigned,6> gl_pixel_format_bits(MTLPixelFormat format){
    switch(format){
    case MTLPixelFormatR8Snorm:return {8,0,0,0,0,0};
    case MTLPixelFormatRG8Snorm:return {8,8,0,0,0,0};
    case MTLPixelFormatRGBA8Snorm:return {8,8,8,8,0,0};
    case MTLPixelFormatR16Snorm:return {16,0,0,0,0,0};
    case MTLPixelFormatRG16Snorm:return {16,16,0,0,0,0};
    case MTLPixelFormatRGBA16Snorm:return {16,16,16,16,0,0};
    case MTLPixelFormatRGB10A2Unorm:return {10,10,10,2,0,0};
    case MTLPixelFormatRGBA8Unorm_sRGB:case MTLPixelFormatBGRA8Unorm_sRGB:return {8,8,8,8,0,0};
    case MTLPixelFormatR8Unorm:return {8,0,0,0,0,0};case MTLPixelFormatRG8Unorm:return {8,8,0,0,0,0};case MTLPixelFormatRGBA8Unorm:case MTLPixelFormatBGRA8Unorm:return {8,8,8,8,0,0};
    case MTLPixelFormatR16Unorm:case MTLPixelFormatR16Float:return {16,0,0,0,0,0};case MTLPixelFormatRG16Unorm:case MTLPixelFormatRG16Float:return {16,16,0,0,0,0};
    case MTLPixelFormatRGBA16Unorm:case MTLPixelFormatRGBA16Float:return {16,16,16,16,0,0};case MTLPixelFormatR32Float:return {32,0,0,0,0,0};case MTLPixelFormatRG32Float:return {32,32,0,0,0,0};
    case MTLPixelFormatRGBA32Float:return {32,32,32,32,0,0};case MTLPixelFormatRG11B10Float:return {11,11,10,0,0,0};
    case MTLPixelFormatDepth32Float:return {0,0,0,0,32,0};case MTLPixelFormatDepth32Float_Stencil8:return {0,0,0,0,32,8};case MTLPixelFormatStencil8:return {0,0,0,0,0,8};
    default:return {};}
}
