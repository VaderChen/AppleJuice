#pragma once
#include "x64arm/gl_client_array.hpp"
#include "x64arm/windows_abi.hpp"
#include "x64arm/windows_graphics.hpp"
#include <array>
#include <chrono>
#include <deque>
#include <map>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>
#include <span>
#include <string>
#include <vector>
namespace x64arm {
enum class GlOperation {
    Begin,End,Vertex2f,Vertex2i,Vertex3f,Vertex3fv,Vertex4fv,Normal3f,Normal3fv,Color3f,Color4f,Color4fv,TexCoord2f,TexCoord2fv,TexCoord4fv,
    Clear,ClearColor,ClearDepth,Enable,Disable,CullFace,FrontFace,BlendFunc,AlphaFunc,StencilFunc,StencilMask,StencilOp,ClearStencil,DepthFunc,DepthMask,DepthRange,ShadeModel,Hint,Viewport,Scissor,
    MatrixMode,LoadIdentity,LoadMatrixf,MultMatrixf,PushMatrix,PopMatrix,Translatef,Rotatef,Scalef,Ortho,Frustum,Perspective,
    Lightfv,Materialf,Materialfv,Fogf,Fogi,Fogfv,PushAttrib,PopAttrib,PushClientAttrib,PopClientAttrib,
    TextureCombine,TexEnvi,TexEnvf,TexEnviv,TexEnvfv,GetTexEnviv,GetTexEnvfv,BindTexture,GenTextures,DeleteTextures,TexImage2D,TexSubImage2D,TexParameterf,TexParameteri,PixelStorei,
    NewList,EndList,GenLists,DeleteLists,CallList,DrawArrays,DrawElements,Bitmap,RasterPos2i,RasterPos3f,
    DrawBuffer,ReadBuffer,GetError,GetIntegerv,GetFloatv,GetDoublev,GetBooleanv,IsEnabled,ReadPixels,Flush,Finish,
    Color4dv,Normal3dv,TexCoord4dv,Vertex4dv,
    CreateShader,ShaderSource,CompileShader,GetShaderiv,GetShaderInfoLog,DeleteShader,CreateProgram,AttachShader,DetachShader,BindAttribLocation,LinkProgram,GetProgramiv,GetProgramInfoLog,DeleteProgram,UseProgram,GetUniformLocation,Uniform1fv,Uniform2fv,Uniform3fv,Uniform4fv,Uniform1iv,Uniform2iv,Uniform3iv,Uniform4iv,UniformMatrix4fv,GenBuffers,BindBuffer,BufferData,BufferSubData,DeleteBuffers,BindBufferBase,EnableVertexAttribArray,DisableVertexAttribArray,VertexAttribPointer,VertexAttrib1f,VertexAttrib3f,VertexAttrib4f,VertexAttribDivisor,DrawArraysInstanced,DrawElementsInstanced,GenFramebuffers,BindFramebuffer,DeleteFramebuffers,FramebufferTexture2D,CheckFramebufferStatus,DrawBuffers,ActiveTexture,GenerateMipmap,BlendEquationSeparate,BlendFuncSeparate,PolygonMode,
    GenVertexArrays,BindVertexArray,DeleteVertexArrays,IsVertexArray,IsBuffer,GetBufferParameteriv,GetBufferSubData,CopyBufferSubData,
    GetVertexAttribiv,GetVertexAttribfv,GetVertexAttribPointerv,VertexAttrib2f,GetTexLevelParameteriv,GetTexLevelParameterfv,IsTexture,
    ColorMask,LineWidth,PixelZoom,RenderMode,CopyTexSubImage2D,GetTexParameteriv,GetTexParameterfv,PolygonOffset,PointSize,IndexMask,
    // 立即模式型別變體共用的雙精度入口與 GL 1.1 其餘固定管線狀態；新增值放在最後，不改動既有編號。
    RasterPos4dv,Indexd,EdgeFlag,ClearIndex,IsList,ListBase,CallLists,LightModelfv,GetLightfv,GetMaterialfv,ColorMaterial,
    CopyTexImage2D,PrioritizeTextures,TexParameterfv,
    // 求值器：服務層把 f／d 變體一律換成雙精度；Map1d／Map2d 的控制點以 [u][v][分量] 緊密排列放在 data，GetMapdv 回傳寫入的 double 數。
    Map1d,Map2d,MapGrid1d,MapGrid2d,EvalCoord1d,EvalCoord2d,EvalMesh1,EvalMesh2,EvalPoint1,EvalPoint2,GetMapdv,
    // glTexGen／glGetTexGen：args 為 {coord,pname}，data／output 為 1（GL_TEXTURE_GEN_MODE）或 4（平面）個 double；GetTexGendv 回傳寫入的 double 數。
    TexGendv,GetTexGendv,
    // 選取／回饋模式：SelectBuffer {size}、FeedbackBuffer {size,type}、名稱堆疊操作與 PassThrough {float 位元}。
    // RenderMode 離開 SELECT／FEEDBACK 時在 output 寫入「字數＋內容」（命中紀錄為 uint32，回饋值為 float），回傳值為命中數／值數或溢位時的 -1。
    SelectBuffer,InitNames,LoadName,PushName,PopName,FeedbackBuffer,PassThrough,
    // 使用者剪裁面：args {plane}，ClipPlane 的 data 與 GetClipPlane 的 output 皆為 4 個 double。
    ClipPlane,GetClipPlane,
    // glGetTexImage：args {target,level,format,type}，output 依 GL_PACK_* 版面；回傳寫入的位元組數。
    GetTexImage,
    // 點畫：LineStipple {factor,pattern}；PolygonStipple 的 data 為依 GL_UNPACK_* 排列的 32×32 位元；GetPolygonStipple 的 output 依 GL_PACK_*。
    LineStipple,PolygonStipple,GetPolygonStipple,
    // 像素傳輸：PixelTransfer {pname,double 位元}；PixelMap {map,mapsize,type}，data 為 mapsize 個 type（FLOAT／UNSIGNED_INT／UNSIGNED_SHORT）值；
    // GetPixelMap {map,type}，output 為該表全部項目；DrawPixels {width,height,format,type}，data 依 GL_UNPACK_*；CopyPixels {x,y,width,height,type}。
    PixelTransfer,PixelMap,GetPixelMap,DrawPixels,CopyPixels,
    // 累積緩衝與邏輯運算：Accum {op,value 浮點位元}；ClearAccum {r,g,b,a 浮點位元}；LogicOp {opcode}。
    Accum,ClearAccum,LogicOp,
    // framebuffer 物件（ARB／EXT_framebuffer_object、EXT_framebuffer_blit、EXT_framebuffer_multisample）：
    // GenRenderbuffers {count,create} 的 output 寫入名稱，DeleteRenderbuffers 的 data 為名稱陣列。
    // RenderbufferStorage {reference,samples,format,width,height,selector,storageSamples,mode}；
    // GetRenderbufferParameteriv {reference,pname,selector} 與 GetFramebufferAttachmentParameteriv {target,attachment,pname} 寫入 4 位元組；
    // FramebufferRenderbuffer {target,attachment,renderbuffertarget,renderbuffer}；BlitFramebuffer {srcX0,srcY0,srcX1,srcY1,dstX0,dstY0,dstX1,dstY1,mask,filter}。
    GenRenderbuffers,BindRenderbuffer,DeleteRenderbuffers,IsRenderbuffer,RenderbufferStorage,GetRenderbufferParameteriv,
    FramebufferRenderbuffer,IsFramebuffer,GetFramebufferAttachmentParameteriv,BlitFramebuffer,
    // GetAttribLocation {program}，data 為屬性名稱；IsShader／IsProgram {name}；BlendColor {r,g,b,a 浮點位元}；
    // UniformMatrix2fv／3fv 與 UniformMatrix4fv 相同版面 {location,count,transpose}。
    GetAttribLocation,IsShader,IsProgram,BlendColor,UniformMatrix2fv,UniformMatrix3fv,
    // 泛用屬性的用戶端陣列（VAO 0 未綁定 ARRAY_BUFFER 時的 glVertexAttribPointer）：服務層在每次繪製前讀出客體記憶體，
    // args {index}，data 為從指標起算、涵蓋本次繪製全部元素的位元組。
    VertexAttribClientData,
    // args {name}；output 為字串或 GLuint 陣列，回傳實際長度／數量加一，失敗回傳零。
    GetShaderSource,GetAttachedShaders,
    // GetActive*：args {program,index}；output 先放 {size,type} 再放字串，成功回傳字串長度加一。
    // GetUniform*v：args {program,location}，output 放轉換後的 32 位元值，回傳實際分量數。
    GetActiveUniform,GetActiveAttrib,GetUniformfv,GetUniformiv,GetUniformuiv,
    Uniform1uiv,Uniform2uiv,Uniform3uiv,Uniform4uiv,
    UniformMatrix2x3fv,UniformMatrix2x4fv,UniformMatrix3x2fv,UniformMatrix3x4fv,UniformMatrix4x2fv,UniformMatrix4x3fv,
    ValidateProgram,GetShaderPrecisionFormat,ReleaseShaderCompiler,GetObjectParameteriv,GetObjectParameterfv,GetObjectInfoLog,
    StencilFuncSeparate,StencilMaskSeparate,StencilOpSeparate,StencilFuncSeparateAti,ActiveStencilFaceExt,
    CompressedTexImage,CompressedTexSubImage,GetCompressedTexImage,SampleCoverage,GetVertexAttribdv,WindowPos4dv,
    MapBuffer,MapBufferRange,UnmapBuffer,FlushMappedBufferRange,GetBufferPointerv,WriteMappedBuffer,RetireBufferMappings,
    // data：霧化座標為 1 個 double，次要色彩為 3 個 double。
    FogCoorddv,SecondaryColor3dv,
    // 遮擋查詢名稱、目前查詢及結果。GenQueries 與 GetQuery* 成功時回傳 1，通知服務層寫回客體。
    GenQueries,DeleteQueries,IsQuery,BeginQuery,EndQuery,GetQueryiv,GetQueryObjectiv,GetQueryObjectuiv,
    // args {pname}；data 依參數為 1 或 3 個 float。
    PointParameterfv,
    TexImage3D,TexSubImage3D,CopyTexSubImage3D,
    // args {GL_TEXTUREi}，data 依序為 S、T、R、Q 的 double。
    MultiTexCoord4dv,ClientActiveTexture,
    // 整數目前值 {index, GL_INT／GL_UNSIGNED_INT, x,y,z,w} 保留每個分量的 32 位元。
    VertexAttribI4,VertexAttribIPointer,GetVertexAttribIiv,GetVertexAttribIuiv,
    // args {direct,framebuffer,buffer,drawbuffer,value_type}；data 為對應的 32 位元清除值。
    ClearFramebufferAttachment,
    // 索引狀態的最後一個參數帶入核心或擴充 ABI 的索引越界錯誤。
    ColorMaski,Enablei,Disablei,IsEnabledi,GetDrawBufferStatei,BlendFuncSeparatei,BlendEquationSeparatei,
    BindFragDataLocationIndexed,GetFragDataLocation,GetFragDataIndex,GetProgramResourceLocationIndex,
    TransformFeedbackVaryings,GetTransformFeedbackVarying,
    GenTransformFeedbacks,CreateTransformFeedbacks,DeleteTransformFeedbacks,IsTransformFeedback,BindTransformFeedback,
    BeginTransformFeedback,EndTransformFeedback,PauseTransformFeedback,ResumeTransformFeedback,
    TransformFeedbackBuffer,GetTransformFeedbackState,GetTransformFeedbackDrawCount,
    BeginConditionalRender,EndConditionalRender,ConditionalRenderDiscarded,
    BeginQueryIndexed,EndQueryIndexed,GetQueryIndexediv,QueryCounter,CreateQueries,
    GetQueryObjecti64v,GetQueryObjectui64v,GetInteger64v,
    FenceSync,IsSync,DeleteSync,ClientWaitSync,WaitSync,GetSynciv,
    ValidateInstancedDraw,PrimitiveRestartIndex,PrimitiveRestart,PrimitiveRestartClientState,PrimitiveRestartToken,
    // GetMultisamplefv {pname,index,index_error} 寫回兩個 float；SampleMaski {index,mask} 更新 32 位元遮罩。
    GetMultisamplefv,SampleMaski,
    TextureMultisampleStorage,
    // args {方式,名稱,目標,維度,層級數,內部格式,寬,高,深}。
    TextureStorage,
    // args {方式,名稱,目標,維度,層級,xoffset,yoffset,zoffset,寬,高,深,format/x,type/y,旗標}。
    TextureSubImage,
    // 具名、綁定及指定貼圖單元共用 {方式,名稱或單元,目標,pname,數值型別}。
    SetTextureParameter,QueryTextureParameter,BindTextureUnits,
    // 讀回使用相同參數先取得所需容量，再寫入已驗證的輸出。
    TextureReadback,
    GenSamplers,DeleteSamplers,IsSampler,BindSampler,BindSamplers,
    // args {程式名稱,位置,元素數,列數,欄數,純量型別,旗標}，探查輸入容量時回傳位元組數加一。
    WriteUniform,
    FramebufferParameter,GetFramebufferParameter,InvalidateFramebuffer,
    BufferStorage,ClearBufferStorage,InvalidateBufferStorage,WritePixelBuffer,PrepareNamedBuffer,
    VertexArrayControl,GetVertexArrayState,DescribeVertexClientBindings,VertexAttribL4,VertexAttribPacked,GetVertexAttribLdv,
    BindIndexedBuffers,GetIndexedBufferState,GetUniformIndices,GetActiveUniformsiv,GetActiveUniformName,
    GetUniformBlockIndex,GetActiveUniformBlockName,GetActiveUniformBlockiv,UniformBlockBinding,
    GetSubroutineUniformLocation,GetSubroutineIndex,GetActiveSubroutineUniformiv,GetActiveSubroutineUniformName,
    GetActiveSubroutineName,UniformSubroutinesuiv,GetUniformSubroutineuiv,GetProgramStageiv,
    PatchParameteri,PatchParameterfv,
    // SetViewportState {pname,first,count}，data 為每項 4 個 double；GetViewportState {pname,index} 回傳寫入的 double 數。
    SetViewportState,GetViewportState,
    // ClearTextureImage／InvalidateTextureImage {name,level,x,y,z,width,height,depth,format,type,whole,probe}。
    // CopyImageSubData 保留 15 個 GL 純量參數的原始順序。
    ClearTextureImage,InvalidateTextureImage,CopyImageSubData,GetInternalformat,TextureImage,GetUniformdv,
    DebugOutput,DebugObjectLabel,GetGraphicsResetStatus,ShaderBinary,SpecializeShader,
    GetProgramBinary,ProgramBinary,ProgramParameteri,
    GetProgramInterfaceiv,GetProgramResourceIndex,GetProgramResourceName,GetProgramResourceiv,GetProgramResourceLocation,
    // BindTextureBuffer {selector,name,target,format,buffer,flags,offset,size}。
    BindTextureBuffer,TextureView,DeleteShaderObject,GetShaderObjectHandle,ClipControl,ProvokingVertex,MinSampleShading,ClampColor,TextureBarrier,
    Histogram,Minmax,ResetHistogram,ResetMinmax,GetHistogram,GetMinmax,GetHistogramParameter,GetMinmaxParameter,
    ColorTable,ColorSubTable,CopyColorTable,CopyColorSubTable,SetColorTableParameter,GetColorTableParameter,GetColorTable,
    ConvolutionFilter,CopyConvolutionFilter,SetConvolutionParameter,GetConvolutionParameter,GetConvolutionFilter,ConvolutionExtent,
    TexturePalette,TexturePaletteSubTable,GetTexturePalette,GetTexturePaletteParameter,
    GenProgramPipelines,DeleteProgramPipelines,BindProgramPipeline,IsProgramPipeline,
    UseProgramStages,ActiveShaderProgram,CreateShaderProgram,GetProgramPipeline,GetProgramPipelineLog,ValidateProgramPipeline,
    ShaderStorageBlockBinding,MemoryBarrier,DispatchCompute,DispatchComputeIndirect,GetComputeLimits,
    BindImageTexture,BindImageTextures,GetImageBinding,GetActiveAtomicCounterBufferiv,
    // {索引型別或 DrawArrays 代號, 是否為 patch}。回傳 restart 代號及所需的頂點輸入。
    GetDrawVertexInput,PrepareArrayElement,ApplyArrayElementAttributes
};
inline constexpr auto gl_draw_generic_vertex_input=UINT64_C(1)<<63;
inline constexpr std::array<unsigned,8> gl_hint_targets{
    0x0c50,0x0c51,0x0c52,0x0c53,0x0c54,0x8192,0x84ef,0x8b8b
};
constexpr std::size_t gl_hint_index(unsigned target){
    for(std::size_t i=0;i<gl_hint_targets.size();++i)
        if(gl_hint_targets[i]==target)return i;
    return gl_hint_targets.size();
}
enum GlClipControlFlag : unsigned {gl_clip_upper_origin=1,gl_clip_zero_depth=2};
inline constexpr unsigned gl_clip_origin=0x935c,gl_clip_depth_mode=0x935d;
inline constexpr unsigned gl_clip_lower_left=0x8ca1,gl_clip_upper_left=0x8ca2;
inline constexpr unsigned gl_clip_negative_one_to_one=0x935e,gl_clip_zero_to_one=0x935f;
inline constexpr unsigned gl_quads_follow_provoking_vertex=0x8e4c,gl_provoking_vertex=0x8e4f;
inline constexpr unsigned gl_first_vertex_convention=0x8e4d,gl_last_vertex_convention=0x8e4e;
enum GlUniformWriteFlag : unsigned {gl_uniform_named=1,gl_uniform_transpose=2,gl_uniform_probe=4};
enum GlFramebufferSelector : unsigned {
    gl_framebuffer_bound,gl_framebuffer_named,gl_framebuffer_named_ext,gl_framebuffer_parameter_ext
};
inline constexpr unsigned gl_max_framebuffer_width=0x9315,gl_max_framebuffer_height=0x9316,
    gl_max_framebuffer_layers=0x9317,gl_max_framebuffer_samples=0x9318;
inline constexpr unsigned gl_sample_position=0x8e50,gl_sample_mask=0x8e51,gl_sample_mask_value=0x8e52;
inline constexpr unsigned gl_sample_shading=0x8c36,gl_min_sample_shading_value=0x8c37;
inline constexpr unsigned gl_depth_stencil_format=0x84f9,gl_unsigned_int_24_8=0x84fa,
    gl_float_32_unsigned_int_24_8_rev=0x8dad;
inline constexpr unsigned gl_depth_stencil_pixel_bytes(unsigned type){
    return type==gl_unsigned_int_24_8?4U:type==gl_float_32_unsigned_int_24_8_rev?8U:0U;
}
inline constexpr unsigned gl_depth_stencil_pixel_error(unsigned format,unsigned type){
    const auto packed=gl_depth_stencil_pixel_bytes(type);
    return format==gl_depth_stencil_format?(packed?0U:0x500U):(packed?0x502U:0U);
}
inline constexpr unsigned gl_rgba_float_mode=0x8820,gl_clamp_vertex_color=0x891a,gl_clamp_fragment_color=0x891b,
    gl_clamp_read_color=0x891c,gl_fixed_only=0x891d;
inline constexpr bool gl_clamps_color(unsigned mode,bool fixed_point){
    return mode==1 || (mode==gl_fixed_only && fixed_point);
}
inline constexpr unsigned gl_max_sample_mask_words=0x8e59;
inline constexpr unsigned gl_viewport=0x0ba2,gl_scissor_box=0x0c10,gl_scissor_test=0x0c11,gl_depth_range=0x0b70;
inline constexpr unsigned gl_max_viewports=0x825b,gl_viewport_subpixel_bits=0x825c,gl_viewport_bounds_range=0x825d,
    gl_layer_provoking_vertex=0x825e,gl_viewport_provoking_vertex=0x825f;
inline constexpr unsigned gl_viewport_limit=16;
inline constexpr double gl_viewport_max_size=16384.,gl_viewport_min_origin=-32768.,gl_viewport_max_origin=32767.;
inline constexpr bool gl_indexed_viewport_state(unsigned pname){
    return pname==gl_viewport || pname==gl_scissor_box || pname==gl_scissor_test || pname==gl_depth_range;
}
inline constexpr unsigned gl_texture_2d_ms=0x9100,gl_proxy_2d_ms=0x9101;
inline constexpr unsigned gl_texture_cube=0x8513,gl_proxy_cube=0x851b,gl_cube_positive_x=0x8515;
inline constexpr unsigned gl_texture_buffer=0x8c2a,gl_texture_buffer_limit=1U<<20;
inline constexpr unsigned gl_texture_1d_array=0x8c18,gl_texture_2d_array=0x8c1a,gl_texture_cube_array=0x9009;
inline constexpr unsigned gl_texture_array_layers=2048;
constexpr unsigned gl_texture_array_index(unsigned target){
    switch(target){
    case gl_texture_1d_array:return 0;
    case gl_texture_2d_array:return 1;
    case gl_texture_cube_array:return 2;
    default:return 3;
    }
}
constexpr bool gl_is_texture_array(unsigned target){return gl_texture_array_index(target)<3;}
inline constexpr unsigned gl_cube_face_count=6;
inline constexpr bool gl_is_cube_face(unsigned target){return target-gl_cube_positive_x<gl_cube_face_count;}
inline constexpr unsigned gl_texture_2d_ms_array=0x9102,gl_proxy_2d_ms_array=0x9103;
inline constexpr bool gl_is_multisample_target(unsigned target){return target==gl_texture_2d_ms || target==gl_texture_2d_ms_array;}
inline constexpr bool gl_is_multisample_proxy(unsigned target){return target==gl_proxy_2d_ms || target==gl_proxy_2d_ms_array;}
enum GlMultisampleStorageFlag : unsigned {gl_ms_array=1,gl_ms_immutable=2,gl_ms_named=4,gl_ms_named_target=8};
enum GlRenderbufferSelector : unsigned {gl_rb_bound,gl_rb_named,gl_rb_named_ext};
enum GlRenderbufferSamples : unsigned {gl_rb_samples_standard,gl_rb_samples_coverage,gl_rb_samples_advanced};
inline constexpr unsigned gl_rb_mode_count_nv=0x8e11,gl_rb_modes_nv=0x8e12,gl_rb_color_samples_nv=0x8e10;
inline constexpr unsigned gl_rb_storage_samples_amd=0x91b2,gl_rb_max_color_samples_amd=0x91b3,
    gl_rb_max_storage_samples_amd=0x91b4,gl_rb_max_depth_samples_amd=0x91b5,
    gl_rb_mode_count_amd=0x91b6,gl_rb_modes_amd=0x91b7;
enum GlTextureSelector : unsigned {gl_texture_bound,gl_texture_named,gl_texture_named_ext,gl_texture_unit,gl_named_sampler};
enum GlTextureReadbackFlags : unsigned {gl_texture_read_compressed=1,gl_texture_read_region=2};
inline constexpr unsigned gl_image_clear_base_format(unsigned format){
    switch(format){
    case 0x8d94:return 0x1903;case 0x8d95:return 0x1904;case 0x8d96:return 0x1905;
    case 0x8228:return 0x8227;case 0x8d98:return 0x1907;case 0x8d99:return 0x1908;
    case 0x8d9a:return 0x80e0;case 0x8d9b:return 0x80e1;
    default:return format;
    }
}
inline constexpr unsigned gl_sampler_binding=0x8919;
inline constexpr unsigned gl_sampler_object_limit=4096;
enum GlTextureParameterType : unsigned {gl_texture_float,gl_texture_integer,gl_texture_signed,gl_texture_unsigned};
inline constexpr unsigned gl_texture_unit_count=32;
constexpr bool gl_image_indexed_state(unsigned pname){return (pname>=0x8f3a && pname<=0x8f3e) || pname==0x906e;}
constexpr unsigned gl_sampler_parameter_count(unsigned pname){
    switch(pname){
    case 0x1004:return 4;
    case 0x2800:case 0x2801:case 0x2802:case 0x2803:case 0x8072:case 0x813a:case 0x813b:
    case 0x84fe:case 0x8501:case 0x884c:case 0x884d:return 1;
    default:return 0;
    }
}
constexpr unsigned gl_texture_parameter_count(unsigned pname){
    switch(pname){
    case 0x8e46:return 4;
    case 0x8066:case 0x8067:case 0x813c:case 0x813d:case 0x884b:case 0x8191:
    case 0x912f:case 0x82db:case 0x82dc:case 0x82dd:case 0x82de:case 0x82df:
    case 0x90c7:
    case 0x8e42:case 0x8e43:case 0x8e44:case 0x8e45:return 1;
    default:return gl_sampler_parameter_count(pname);
    }
}
enum GlTextureSubImageFlag : unsigned {gl_subimage_copy=1,gl_subimage_probe=2};
enum GlTextureImageFlag : unsigned {gl_image_copy=1,gl_image_probe=2};
constexpr bool gl_texture_image_proxy(unsigned target){
    return target==0x8063 || target==0x8064 || target==0x8070 || target==gl_proxy_cube;
}
enum GlFramebufferTextureFlag : unsigned {gl_fbo_named=1,gl_fbo_whole_level=2,gl_fbo_ext_named=4,gl_fbo_cube_face=8};
inline constexpr unsigned gl_primitive_restart_nv=0x8558,gl_primitive_restart_index_nv=0x8559;
inline constexpr unsigned gl_primitive_restart=0x8f9d,gl_primitive_restart_index=0x8f9e,gl_primitive_restart_fixed=0x8d69;
inline constexpr unsigned gl_primitive_restart_for_patches_supported=0x8221;
constexpr bool gl_conditional_render_command(GlOperation op){
    switch(op){
    case GlOperation::DrawArrays:case GlOperation::DrawElements:
    case GlOperation::DrawArraysInstanced:case GlOperation::DrawElementsInstanced:
    case GlOperation::DispatchCompute:case GlOperation::DispatchComputeIndirect:
    case GlOperation::Accum:case GlOperation::Bitmap:case GlOperation::BlitFramebuffer:
    case GlOperation::Clear:case GlOperation::ClearFramebufferAttachment:case GlOperation::CopyPixels:
    case GlOperation::DrawPixels:case GlOperation::EvalMesh1:case GlOperation::EvalMesh2:return true;
    default:return false;
    }
}
constexpr std::array<float,16> gl_transpose_matrix(const std::array<float,16>& source){
    std::array<float,16> result{};
    for(unsigned column=0;column<4;++column)
        for(unsigned row=0;row<4;++row)result[column*4+row]=source[row*4+column];
    return result;
}
// OpenGL 2.0 表 2.9 將有號整數的兩個端點線性映射到 [-1, 1]。
constexpr double gl_legacy_normalized_attribute(unsigned type,double value){
    switch(type){
    case 0x1400:return (2*value+1)/255.;
    case 0x1401:return value/255.;
    case 0x1402:return (2*value+1)/65535.;
    case 0x1403:return value/65535.;
    case 0x1404:return (2*value+1)/4294967295.;
    case 0x1405:return value/4294967295.;
    default:return value;
    }
}
constexpr bool gl_vertex_2101010(unsigned type){return type==0x8368 || type==0x8d9f;}
constexpr double gl_packed_vertex_component(std::uint32_t word,unsigned type,unsigned channel,bool normalized){
    const auto width=channel==3?2U:10U,limit=(1U<<width)-1;
    const auto raw=(word>>(channel*10))&limit;
    if(type==0x8368)return normalized?static_cast<double>(raw)/limit:raw;
    const auto sign=1U<<(width-1);
    const auto value=static_cast<int>(raw^sign)-static_cast<int>(sign);
    if(!normalized)return value;
    return value<=-static_cast<int>(sign)?-1.0:static_cast<double>(value)/(sign-1);
}
constexpr std::array<double,4> gl_unpack_vertex_2101010(std::uint32_t word,unsigned type,unsigned count,bool normalized){
    std::array<double,4> result{0,0,0,1};
    for(unsigned i=0;i<count;++i)result[i]=gl_packed_vertex_component(word,type,i,normalized);
    return result;
}
// S3TC 與 BPTC 的壓縮資料是緊密相接的 4×4 區塊，每個體積切片各自編碼。
constexpr std::array<unsigned,12> gl_compressed_formats{
    0x83f0,0x83f1,0x83f2,0x83f3,0x8c4c,0x8c4d,0x8c4e,0x8c4f,0x8e8c,0x8e8d,0x8e8e,0x8e8f};
constexpr unsigned gl_s3tc_index(unsigned format){
    return format>=0x8c4c && format<=0x8c4f?format-0x8c4c:format-0x83f0;
}
constexpr unsigned gl_s3tc_block_bytes(unsigned format){
    const auto index=gl_s3tc_index(format);
    return index<4?(index<2?8U:16U):0U;
}
constexpr bool gl_s3tc_rgb(unsigned format){return gl_s3tc_index(format)==0;}
constexpr bool gl_compressed_srgb(unsigned format){return (format>=0x8c4c && format<=0x8c4f) || format==0x8e8d;}
constexpr bool gl_bptc_format(unsigned format){return format>=0x8e8c && format<=0x8e8f;}
constexpr unsigned gl_compressed_block_bytes(unsigned format){return gl_bptc_format(format)?16U:gl_s3tc_block_bytes(format);}
constexpr std::size_t gl_compressed_row_bytes(unsigned format,unsigned width){
    return ((static_cast<std::size_t>(width)+3)/4)*gl_compressed_block_bytes(format);
}
constexpr std::size_t gl_compressed_plane_bytes(unsigned format,unsigned width,unsigned height){
    return gl_compressed_row_bytes(format,width)*((static_cast<std::size_t>(height)+3)/4);
}
// GL_MAP1_*（0x0D90～0x0D98）與 GL_MAP2_*（0x0DB0～0x0DB8）每個控制點的分量數；其他值為 0。服務層、各後端與 GLU NURBS 共用。
constexpr unsigned gl_map_components(std::uint32_t target){
    if(!((target>=0xd90 && target<=0xd98) || (target>=0xdb0 && target<=0xdb8)))return 0;
    constexpr unsigned counts[]{4,1,3,1,2,3,4,3,4}; // COLOR_4、INDEX、NORMAL、TEXTURE_COORD_1～4、VERTEX_3、VERTEX_4
    return counts[target&0xf];
}
// GL_MAX_EVAL_ORDER：Metal 後端回報的上限，服務層也以此限制讀取的控制點數。
constexpr unsigned gl_max_eval_order=30;
constexpr std::size_t gl_max_shader_source_bytes=16U*1024U*1024U;
constexpr std::size_t gl_max_program_binary_bytes=64U*1024U*1024U;
constexpr unsigned gl_program_binary_format=0x4c474a41U;
constexpr std::uint64_t gl_program_binary_short_buffer=UINT64_MAX;
constexpr unsigned gl_max_shader_objects=4096;
constexpr unsigned gl_max_buffer_objects=65536;
struct OpenGlRendererInfo { std::string vendor,renderer,version;bool accelerated{}; };
inline constexpr unsigned gl_draw_indirect_buffer=0x8f3f,gl_draw_indirect_buffer_binding=0x8f43;
inline constexpr unsigned gl_parameter_buffer=0x80ee,gl_parameter_buffer_binding=0x80ef;
inline constexpr unsigned gl_shader_storage_buffer=0x90d2,gl_shader_storage_buffer_binding=0x90d3;
inline constexpr unsigned gl_atomic_counter_buffer=0x92c0,gl_atomic_counter_buffer_binding=0x92c1;
inline constexpr unsigned gl_feedback_buffer=0x8c8e,gl_feedback_binding=0x8c8f,gl_feedback_start=0x8c84,gl_feedback_size=0x8c85;
inline constexpr unsigned gl_feedback_object=0x8e22,gl_feedback_paused=0x8e23,gl_feedback_active=0x8e24,
    gl_feedback_object_binding=0x8e25,gl_rasterizer_discard=0x8c89;
inline constexpr unsigned gl_dispatch_indirect_buffer=0x90ee,gl_dispatch_indirect_buffer_binding=0x90ef;
inline constexpr unsigned gl_compute_workgroup_count=0x91be,gl_compute_workgroup_size=0x91bf;
inline constexpr unsigned gl_compute_program_workgroup_size=0x8267;
constexpr bool gl_compute_indexed_limit(unsigned pname){return pname==gl_compute_workgroup_count || pname==gl_compute_workgroup_size;}
inline constexpr unsigned gl_client_mapped_buffer_barrier=0x4000;
inline constexpr unsigned gl_all_memory_barriers=0xffef,gl_region_memory_barriers=0x342c;
constexpr bool gl_valid_memory_barriers(unsigned mask,bool region){
    return mask==UINT32_MAX || !(mask&~(region?gl_region_memory_barriers:gl_all_memory_barriers));
}
constexpr bool gl_buffer_target(unsigned target){
    return target==0x8892 || target==0x8893 || target==0x88eb || target==0x88ec || target==0x8a11 ||
        target==0x8f36 || target==0x8f37 || target==gl_texture_buffer ||
        target==gl_draw_indirect_buffer || target==gl_parameter_buffer || target==gl_shader_storage_buffer ||
        target==gl_dispatch_indirect_buffer || target==gl_atomic_counter_buffer || target==gl_feedback_buffer;
}
constexpr unsigned gl_map_read=0x1,gl_map_write=0x2,gl_map_invalidate_range=0x4,gl_map_invalidate_buffer=0x8,
    gl_map_flush_explicit=0x10,gl_map_unsynchronized=0x20,gl_map_persistent=0x40,gl_map_coherent=0x80;
constexpr unsigned gl_dynamic_storage=0x100,gl_client_storage=0x200;
constexpr unsigned gl_buffer_storage_flags=gl_map_read|gl_map_write|gl_map_persistent|gl_map_coherent|gl_dynamic_storage|gl_client_storage;
inline constexpr unsigned gl_vertex_slots=16,gl_max_vertex_stride=2048,gl_max_vertex_relative_offset=2047;
enum GlVertexArrayAction : unsigned {
    gl_vao_element,gl_vao_buffer,gl_vao_buffers,gl_vao_format,gl_vao_binding,gl_vao_divisor,gl_vao_enable,gl_vao_pointer
};
enum GlVertexFormatMode : unsigned {gl_vertex_float,gl_vertex_integer,gl_vertex_long};
struct OpenGlIndexedBufferRequest {
    std::int64_t offset{},size{};
    std::uint32_t name{};
};
constexpr bool gl_buffer_indexed_state(unsigned pname){
    return (pname>=0x8a28 && pname<=0x8a2a) ||
        (pname>=gl_shader_storage_buffer_binding && pname<=gl_shader_storage_buffer_binding+2) ||
        (pname>=gl_atomic_counter_buffer_binding && pname<=gl_atomic_counter_buffer_binding+2) ||
        pname==gl_feedback_binding || pname==gl_feedback_start || pname==gl_feedback_size;
}
struct OpenGlVertexBindingRequest {std::uint64_t offset;std::uint32_t buffer,stride;};
struct OpenGlVertexClientBinding {
    std::uint64_t address{};
    std::uint32_t extent{},stride{},divisor{};
};
struct OpenGlArrayElementAttribute {
    std::uint64_t client_address{};
    std::uint32_t client_size{};
    std::array<std::uint8_t,32> bytes{};
};
using OpenGlArrayElementAttributes=std::array<OpenGlArrayElementAttribute,gl_vertex_slots>;
// 低位元為已啟用泛用槽的遮罩；即使沒有啟用任何槽，成功仍須與讀取錯誤區別。
inline constexpr unsigned gl_array_element_prepared=1U<<gl_vertex_slots;
constexpr bool gl_vertex_indexed_state(unsigned pname){
    return (pname>=0x82d6 && pname<=0x82d8) || pname==0x8f4f;
}
enum GlBufferSelector {gl_buffer_bound,gl_buffer_named,gl_buffer_named_ext};
struct OpenGlBufferMapping {
    std::uint64_t address{};
    std::size_t offset{},length{};
    unsigned flags{};
    explicit operator bool()const{return address!=0;}
    bool blocks_use()const{return address && !(flags&gl_map_persistent);}
};
struct OpenGlBuffer {
    std::vector<std::uint8_t> bytes;
    std::uint32_t name{},usage{0x88e4},access{0x88ba};
    bool created{},immutable{};
    unsigned storage_flags{};
    OpenGlBufferMapping mapping;
    std::shared_ptr<void> coherent_owner;
    std::span<std::uint8_t> coherent_pages;
    std::size_t coherent_size{};
    std::span<std::uint8_t> contents(){
        return coherent_owner?coherent_pages.first(coherent_size):std::span(bytes);
    }
};
// wglShareLists：Shared 表示加入 source 的物件群組；Busy 表示目標已有自己的共用物件；Unsupported 表示後端或裝置不同而無法共用。
enum class OpenGlShareResult {Shared,Busy,Unsupported};
enum class OpenGlSyncResult : std::uint32_t {AlreadySignaled=0x911a,TimeoutExpired,ConditionSatisfied,WaitFailed};
// 宿主工作等待表持有完成旗標。OpenGL 等待取得旗標後，才讀取同一物件的 GPU 結果與完成時間。
struct OpenGlSyncCompletion final : std::atomic<bool> {
    OpenGlSyncResult result{OpenGlSyncResult::WaitFailed};
    std::uint64_t completed_ns{};
};
struct OpenGlClientWait {
    OpenGlSyncResult status{OpenGlSyncResult::WaitFailed};
    std::shared_ptr<const OpenGlSyncCompletion> pending;
};
inline std::uint64_t gl_sync_now_ns(){
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
struct OpenGlDebugState;
class OpenGlResetState;
class NativeOpenGlContext:public NativeGraphics {
public:
    virtual ~NativeOpenGlContext()=default;
    virtual OpenGlShareResult share_objects(NativeOpenGlContext& source){return &source==this?OpenGlShareResult::Shared:OpenGlShareResult::Unsupported;}
    virtual bool programmable()const noexcept{return false;}
    // wglCopyContext：把 source 中依 glPushAttrib 位元選定的狀態群組套到這個 context；不支援時回傳 false。
    virtual bool copy_state(NativeOpenGlContext&,std::uint32_t){return false;}
    virtual std::shared_ptr<OpenGlBuffer> buffer_object(std::uint32_t){return {};}
    virtual std::shared_ptr<OpenGlBuffer> bound_buffer(std::uint32_t){return {};}
    virtual void bind()=0;
    virtual void drawable(void* view,std::uint32_t width,std::uint32_t height)=0;
    virtual bool swap()=0;
    virtual bool swap_interval(std::int32_t interval)=0;
    virtual std::uint64_t execute(GlOperation,std::span<const std::uint64_t> args={},std::span<const std::uint8_t> data={},std::span<std::uint8_t> output={})=0;
    virtual void array(unsigned index,std::int32_t size,std::uint32_t type,std::span<const std::uint8_t> bytes,bool enabled)=0;
    virtual std::string string(std::uint32_t name)=0;
    virtual OpenGlRendererInfo info() const=0;
    virtual std::string statistics() const{return {};}
    virtual std::string capture(const std::filesystem::path& path)=0;
    // 將固定管線的實際 backing 暴露為共用繪圖 view；兩種管線維持同一份色彩與深度。
    virtual GraphicsView graphics_drawable(bool depth){(void)depth;return {};}
    virtual OpenGlDebugState* debug_state()noexcept{return nullptr;}
    virtual void init_debug_state(bool){}
    virtual OpenGlResetState* reset_state()noexcept{return nullptr;}
};
OpenGlClientWait wait_opengl_sync(NativeOpenGlContext&,std::uint64_t name,std::uint32_t flags,std::uint64_t timeout,
                                 std::shared_ptr<class SharedWake>);
std::shared_ptr<NativeOpenGlContext> make_metal_opengl(void* view,std::uint32_t width,std::uint32_t height);
std::shared_ptr<NativeOpenGlContext> make_metal_opengl(void* view,std::uint32_t width,std::uint32_t height,unsigned window_samples);
std::uint32_t metal_opengl_window_sample_mask()noexcept;
// 包裝後端，讓繪製／運算／寫入／複製／清除在專用宿主執行緒依序執行（見 metal_command_thread.inc）。
// on_error：設定時背景工作的例外交給它記錄（在命令執行緒上呼叫），不留到下一次同步時在呼叫端拋出；
// 多個執行緒共用後端時（D3D12），延後的例外否則會在無關的呼叫端出現。
std::shared_ptr<NativeOpenGlContext> make_metal_command_thread(std::shared_ptr<NativeOpenGlContext> inner,
    std::function<void(const std::string&)> on_error={});
// 不建立 Metal 裝置即可確定 make_metal_opengl 會回報的 renderer／vendor 時回傳兩者；否則回空，呼叫端改建裝置。
std::optional<std::pair<std::string,std::string>> metal_opengl_identity();
std::shared_ptr<NativeOpenGlContext> make_native_opengl(void* view,std::uint32_t width,std::uint32_t height);
std::shared_ptr<NativeOpenGlContext> make_native_opengl(void* view,std::uint32_t width,std::uint32_t height,unsigned window_samples);
struct OpenGlArray { std::uint64_t pointer{};std::int32_t size{4},stride{};std::uint32_t type{0x1406};bool enabled{};std::shared_ptr<OpenGlBuffer> buffer;bool operator==(const OpenGlArray&)const=default; };
inline OpenGlArray opengl_array(std::int32_t size,std::uint32_t type){OpenGlArray array;array.size=size;array.type=type;return array;}
inline constexpr unsigned gl_draw_conventional_input_shift=48;
inline constexpr auto gl_draw_conventional_inputs=(UINT64_C(1)<<gl_client_array_count)-1;
static_assert(gl_draw_conventional_input_shift+gl_client_array_count==63);
using OpenGlClientArrays=std::array<OpenGlArray,gl_client_array_count>;
struct OpenGlClientState {
    OpenGlClientArrays arrays{OpenGlArray{},opengl_array(3,0x1406),OpenGlArray{},OpenGlArray{},
        opengl_array(1,0x1401),opengl_array(1,0x1406),opengl_array(1,0x1406),opengl_array(3,0x1406)};
    std::map<std::uint32_t,std::int32_t> pixel_store{{0xcf5,4},{0xd05,4}};
    unsigned active_texture{};
    bool operator==(const OpenGlClientState&)const=default;
};
struct OpenGlDebugMessage {
    unsigned source{},type{},id{},severity{};
    std::string text;
};
struct OpenGlDebugRule {
    unsigned source{},type{},severity{};
    std::optional<unsigned> id;
    bool enabled{};
};
struct OpenGlDebugGroup {
    unsigned source{0x8246},id{};
    std::string text;
    std::shared_ptr<const std::vector<OpenGlDebugRule>> rules;
};
struct OpenGlDebugState {
    bool context_flag{},enabled{},synchronous{};
    std::uint32_t service_error{},native_error{};
    std::uint64_t callback{},parameter{};
    std::vector<OpenGlDebugGroup> groups{OpenGlDebugGroup{}};
    std::deque<OpenGlDebugMessage> log;
};
struct OpenGlContext {
    std::shared_ptr<NativeOpenGlContext> native;
    std::uint64_t dc{},thread{},window{},calls{},draws{},frames{},capture_next_milliseconds{};
    OpenGlClientState client;
    std::vector<std::pair<std::uint32_t,OpenGlClientState>> client_stack;
    std::uint32_t vertex_array{};
    std::uint32_t pixel_format{1};
    unsigned fixed_texture_limit{},uploaded_texture_arrays{};
    // VAO 0 的泛用屬性用戶端陣列鏡像（後端無法讀取客體記憶體）：繪製時依此讀出頂點資料交給 VertexAttribClientData。
    struct GenericClientArray {std::uint64_t pointer{};std::int32_t size{4},stride{};std::uint32_t type{0x1406},divisor{};bool client{},enabled{};};
    std::array<GenericClientArray,16> generic_arrays{};
    std::map<std::uint32_t,OpenGlClientArrays> vertex_array_clients;
    std::uint32_t error{};std::int32_t interval{1};bool beginning{};
    // 解除執行緒繫結後，DC 仍可呈現最後繫結的 drawable。
    bool presents_dc{};
    // glSelectBuffer／glFeedbackBuffer 的客體緩衝與大小（以 32 位元字計）；render_mode 為服務層記錄的 GL_RENDER_MODE，用來在離開時寫回客體。
    std::uint64_t select_buffer{},feedback_buffer{};std::uint32_t select_size{},feedback_size{},feedback_type{},render_mode{0x1c00};bool select_set{},feedback_set{};
    std::map<std::uint32_t,std::uint64_t> strings;
    // glGetStringi(GL_EXTENSIONS,i) 回傳的客體字串，依索引在第一次查詢時配置。
    std::map<std::uint32_t,std::uint64_t> extension_strings;
    // 每個 context 保留 staging 容量；內容每次從客體重新讀入。
    std::vector<std::uint8_t> input_scratch,output_scratch,array_scratch,packed_scratch;
    std::vector<std::uint32_t> index_scratch;
};
// gluNewQuadric 的狀態（預設 GLU_SMOOTH、GLU_FILL、GLU_OUTSIDE、不產生貼圖座標）。
struct GluQuadric {std::uint32_t normals{100000},style{100012},orientation{100020};bool texture{};std::uint64_t callback{};bool operator==(const GluQuadric&)const=default;};
// gluNewTess 的狀態：回呼依 GLU_TESS_BEGIN（100100）起算的 12 個槽位；state 0 休眠、1 多邊形中、2 輪廓中。
struct GluTessVertex {std::array<double,3> coords{};std::uint64_t data{};bool operator==(const GluTessVertex&)const=default;};
struct GluTessellator {
    std::array<std::uint64_t,12> callbacks{};std::uint32_t winding{100130};bool boundary_only{};double tolerance{};std::array<double,3> normal{};
    std::uint32_t state{};std::uint64_t polygon_data{};std::vector<std::vector<GluTessVertex>> contours;
    bool operator==(const GluTessellator&)const=default;
};
// gluNewNurbsRenderer 的狀態（windows_glu_nurbs.cpp）：控制點一律保存為 4 個 float；callbacks[0] 為 GLU_ERROR，其餘依 GLU_NURBS_BEGIN（100164）起算。
struct GluNurbsCurveData {std::vector<float> knots;std::vector<std::array<float,4>> points;std::uint32_t order{},type{};bool operator==(const GluNurbsCurveData&)const=default;};
struct GluNurbsSurfaceData {std::vector<float> sknots,tknots;std::vector<std::array<float,4>> points;std::uint32_t scount{},tcount{},sorder{},torder{},type{};bool operator==(const GluNurbsSurfaceData&)const=default;};
struct GluNurbsTrimPiece {bool pwl{};std::vector<std::array<float,3>> points;GluNurbsCurveData curve;bool operator==(const GluNurbsTrimPiece&)const=default;};
struct GluNurbs {
    std::uint32_t display{100012},sampling{100215},mode{100162};float tolerance{50.F},parametric{0.5F},ustep{100.F},vstep{100.F};bool culling{},auto_load{true},loaded{};
    std::array<float,16> model{},projection{};std::array<std::int32_t,4> viewport{};
    std::array<std::uint64_t,13> callbacks{};std::uint32_t state{};
    std::vector<GluNurbsCurveData> curves;std::vector<GluNurbsSurfaceData> surfaces;std::vector<std::vector<GluNurbsTrimPiece>> trims;
    bool operator==(const GluNurbs&)const=default;
};
struct OpenGlState {
    std::map<std::uint64_t,OpenGlContext> contexts;
    std::map<std::uint64_t,std::uint64_t> current;
    std::map<std::uint64_t,std::uint32_t> pixel_formats;
    // EXT_swap_control 的 interval 是視窗狀態；context.interval 僅記錄已套用的 host 值。
    std::map<std::uint64_t,std::int32_t> swap_intervals;
    std::uint64_t next_context{0x90000000};
    std::uint64_t extensions_string{};
    std::vector<std::string> completed;
    // GLU（windows_glu.cpp）：二次曲面以客體堆積位址為鍵；錯誤與版本字串在第一次查詢時配置於客體記憶體。
    std::map<std::uint64_t,GluQuadric> glu_quadrics;
    std::map<std::uint64_t,std::uint64_t> glu_strings;
    std::map<std::uint64_t,GluTessellator> glu_tessellators;
    std::map<std::uint64_t,GluNurbs> glu_nurbs;
};
std::span<const WindowsServiceDescriptor> opengl_service_descriptors();
}
