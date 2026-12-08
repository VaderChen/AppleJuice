#include "x64arm/windows_services.hpp"
#include "x64arm/windows_opengl.hpp"
#include "x64arm/gl_pixel_statistics.hpp"
#include "x64arm/gl_color_table.hpp"
#include "x64arm/gl_texture_palette.hpp"
#include "x64arm/gl_convolution.hpp"
#include "x64arm/windows_opengl_reset.hpp"
#include "x64arm/glsl.hpp"
#include "x64arm/gl_tessellation.hpp"
#include "x64arm/gl_spirv.hpp"
#include "x64arm/gl_draw_indices.hpp"
#include "windows_wgl_context.hpp"
#include "windows_wgl_formats.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <unordered_map>
namespace x64arm {
namespace {
struct UniformWriteFormat {
    unsigned type{},rows{},columns{};
    bool named{},scalar{};
};
struct Command {
    std::string_view name;GlOperation operation;unsigned arguments,float_mask,double_mask,integer64_mask{};
    UniformWriteFormat uniform{};
};
constexpr Command uniform_writer(std::string_view name,unsigned type,unsigned rows,unsigned columns,bool named,bool scalar){
    const unsigned first=named?2U:1U;
    const unsigned arguments=first+(scalar?rows:columns==1?2U:3U);
    const unsigned scalar_mask=scalar?((1U<<rows)-1U)<<first:0U;
    return {name,GlOperation::WriteUniform,arguments,type==0x1406?scalar_mask:0U,
        type==0x140a?scalar_mask:0U,0,{type,rows,columns,named,scalar}};
}
#define GL_UNIFORM_VECTOR(rows,suffix,type) \
    uniform_writer("glUniform" #rows #suffix,type,rows,1,false,true), \
    uniform_writer("glUniform" #rows #suffix "v",type,rows,1,false,false), \
    uniform_writer("glProgramUniform" #rows #suffix,type,rows,1,true,true), \
    uniform_writer("glProgramUniform" #rows #suffix "v",type,rows,1,true,false), \
    uniform_writer("glProgramUniform" #rows #suffix "EXT",type,rows,1,true,true), \
    uniform_writer("glProgramUniform" #rows #suffix "vEXT",type,rows,1,true,false)
#define GL_UNIFORM_MATRIX(shape,columns,rows,suffix,type) \
    uniform_writer("glUniformMatrix" #shape #suffix "v",type,rows,columns,false,false), \
    uniform_writer("glProgramUniformMatrix" #shape #suffix "v",type,rows,columns,true,false), \
    uniform_writer("glProgramUniformMatrix" #shape #suffix "vEXT",type,rows,columns,true,false)
#define GL_UNIFORM_MATRICES(suffix,type) \
    GL_UNIFORM_MATRIX(2,2,2,suffix,type), GL_UNIFORM_MATRIX(2x3,2,3,suffix,type), GL_UNIFORM_MATRIX(2x4,2,4,suffix,type), \
    GL_UNIFORM_MATRIX(3,3,3,suffix,type), GL_UNIFORM_MATRIX(3x2,3,2,suffix,type), GL_UNIFORM_MATRIX(3x4,3,4,suffix,type), \
    GL_UNIFORM_MATRIX(4,4,4,suffix,type), GL_UNIFORM_MATRIX(4x2,4,2,suffix,type), GL_UNIFORM_MATRIX(4x3,4,3,suffix,type)
constexpr Command commands[]{
    {"glGenVertexArrays",GlOperation::GenVertexArrays,2,0,0},
    {"glCreateVertexArrays",GlOperation::GenVertexArrays,2,0,0},
    {"glBindVertexBuffer",GlOperation::VertexArrayControl,4,0,0},
    {"glBindVertexBuffers",GlOperation::VertexArrayControl,5,0,0},
    {"glVertexAttribFormat",GlOperation::VertexArrayControl,5,0,0},
    {"glVertexAttribIFormat",GlOperation::VertexArrayControl,4,0,0},
    {"glVertexAttribLFormat",GlOperation::VertexArrayControl,4,0,0},
    {"glVertexAttribBinding",GlOperation::VertexArrayControl,2,0,0},
    {"glVertexBindingDivisor",GlOperation::VertexArrayControl,2,0,0},
    {"glVertexArrayElementBuffer",GlOperation::VertexArrayControl,2,0,0},
    {"glVertexArrayVertexBuffer",GlOperation::VertexArrayControl,5,0,0},
    {"glVertexArrayVertexBuffers",GlOperation::VertexArrayControl,6,0,0},
    {"glVertexArrayAttribFormat",GlOperation::VertexArrayControl,6,0,0},
    {"glVertexArrayAttribIFormat",GlOperation::VertexArrayControl,5,0,0},
    {"glVertexArrayAttribLFormat",GlOperation::VertexArrayControl,5,0,0},
    {"glVertexArrayAttribBinding",GlOperation::VertexArrayControl,3,0,0},
    {"glVertexArrayBindingDivisor",GlOperation::VertexArrayControl,3,0,0},
    {"glEnableVertexArrayAttrib",GlOperation::VertexArrayControl,2,0,0},
    {"glDisableVertexArrayAttrib",GlOperation::VertexArrayControl,2,0,0},
    {"glGetVertexArrayiv",GlOperation::GetVertexArrayState,3,0,0},
    {"glGetVertexArrayIndexediv",GlOperation::GetVertexArrayState,4,0,0},
    {"glGetVertexArrayIndexed64iv",GlOperation::GetVertexArrayState,4,0,0},
    {"glGetInteger64i_v",GlOperation::GetDrawBufferStatei,3,0,0},
    {"glVertexAttribLPointer",GlOperation::VertexArrayControl,5,0,0},
    {"glGetVertexAttribLdv",GlOperation::GetVertexAttribLdv,3,0,0},
    {"glVertexArrayBindVertexBufferEXT",GlOperation::VertexArrayControl,5,0,0},
    {"glVertexArrayVertexAttribBindingEXT",GlOperation::VertexArrayControl,3,0,0},
    {"glVertexArrayVertexBindingDivisorEXT",GlOperation::VertexArrayControl,3,0,0},
    {"glVertexArrayVertexAttribDivisorEXT",GlOperation::VertexArrayControl,3,0,0},
    {"glVertexArrayVertexAttribFormatEXT",GlOperation::VertexArrayControl,6,0,0},
    {"glVertexArrayVertexAttribIFormatEXT",GlOperation::VertexArrayControl,5,0,0},
    {"glVertexArrayVertexAttribLFormatEXT",GlOperation::VertexArrayControl,5,0,0},
    {"glVertexArrayVertexAttribOffsetEXT",GlOperation::VertexArrayControl,8,0,0},
    {"glVertexArrayVertexAttribIOffsetEXT",GlOperation::VertexArrayControl,7,0,0},
    {"glVertexArrayVertexAttribLOffsetEXT",GlOperation::VertexArrayControl,7,0,0},
    {"glEnableVertexArrayAttribEXT",GlOperation::VertexArrayControl,2,0,0},
    {"glDisableVertexArrayAttribEXT",GlOperation::VertexArrayControl,2,0,0},
    {"glGetVertexArrayIntegeri_vEXT",GlOperation::GetVertexArrayState,4,0,0},
    {"glGetVertexArrayPointeri_vEXT",GlOperation::GetVertexArrayState,4,0,0},
    {"glVertexAttribL1d",GlOperation::VertexAttribL4,2,0,0x2},
    {"glVertexAttribL1dv",GlOperation::VertexAttribL4,2,0,0},
    {"glVertexAttribP1ui",GlOperation::VertexAttribPacked,4,0,0},
    {"glVertexAttribP1uiv",GlOperation::VertexAttribPacked,4,0,0},
    {"glVertexAttribL2d",GlOperation::VertexAttribL4,3,0,0x6},
    {"glVertexAttribL2dv",GlOperation::VertexAttribL4,2,0,0},
    {"glVertexAttribP2ui",GlOperation::VertexAttribPacked,4,0,0},
    {"glVertexAttribP2uiv",GlOperation::VertexAttribPacked,4,0,0},
    {"glVertexAttribL3d",GlOperation::VertexAttribL4,4,0,0xe},
    {"glVertexAttribL3dv",GlOperation::VertexAttribL4,2,0,0},
    {"glVertexAttribP3ui",GlOperation::VertexAttribPacked,4,0,0},
    {"glVertexAttribP3uiv",GlOperation::VertexAttribPacked,4,0,0},
    {"glVertexAttribL4d",GlOperation::VertexAttribL4,5,0,0x1e},
    {"glVertexAttribL4dv",GlOperation::VertexAttribL4,2,0,0},
    {"glVertexAttribP4ui",GlOperation::VertexAttribPacked,4,0,0},
    {"glVertexAttribP4uiv",GlOperation::VertexAttribPacked,4,0,0},
    {"glBindVertexArray",GlOperation::BindVertexArray,1,0,0},
    {"glDeleteVertexArrays",GlOperation::DeleteVertexArrays,2,0,0},
    {"glIsVertexArray",GlOperation::IsVertexArray,1,0,0},
    {"glIsBuffer",GlOperation::IsBuffer,1,0,0},
    {"glGetBufferParameteriv",GlOperation::GetBufferParameteriv,3,0,0},
    {"glCreateBuffers",GlOperation::GenBuffers,2,0,0},
    {"glNamedBufferData",GlOperation::BufferData,4,0,0},
    {"glNamedBufferSubData",GlOperation::BufferSubData,4,0,0},
    {"glBufferStorage",GlOperation::BufferStorage,4,0,0},
    {"glNamedBufferStorage",GlOperation::BufferStorage,4,0,0},
    {"glGetNamedBufferParameteriv",GlOperation::GetBufferParameteriv,3,0,0},
    {"glGetNamedBufferParameteri64v",GlOperation::GetBufferParameteriv,3,0,0},
    {"glGetNamedBufferSubData",GlOperation::GetBufferSubData,4,0,0},
    {"glCopyNamedBufferSubData",GlOperation::CopyBufferSubData,5,0,0},
    {"glMapNamedBuffer",GlOperation::MapBuffer,2,0,0},
    {"glMapNamedBufferRange",GlOperation::MapBufferRange,4,0,0},
    {"glUnmapNamedBuffer",GlOperation::UnmapBuffer,1,0,0},
    {"glFlushMappedNamedBufferRange",GlOperation::FlushMappedBufferRange,3,0,0},
    {"glGetNamedBufferPointerv",GlOperation::GetBufferPointerv,3,0,0},
    {"glClearBufferData",GlOperation::ClearBufferStorage,5,0,0},
    {"glClearBufferSubData",GlOperation::ClearBufferStorage,7,0,0},
    {"glClearNamedBufferData",GlOperation::ClearBufferStorage,5,0,0},
    {"glClearNamedBufferSubData",GlOperation::ClearBufferStorage,7,0,0},
    {"glInvalidateBufferData",GlOperation::InvalidateBufferStorage,1,0,0},
    {"glInvalidateBufferSubData",GlOperation::InvalidateBufferStorage,3,0,0},
    {"glNamedBufferDataEXT",GlOperation::BufferData,4,0,0},
    {"glNamedBufferSubDataEXT",GlOperation::BufferSubData,4,0,0},
    {"glNamedBufferStorageEXT",GlOperation::BufferStorage,4,0,0},
    {"glGetNamedBufferParameterivEXT",GlOperation::GetBufferParameteriv,3,0,0},
    {"glGetNamedBufferSubDataEXT",GlOperation::GetBufferSubData,4,0,0},
    {"glMapNamedBufferEXT",GlOperation::MapBuffer,2,0,0},
    {"glMapNamedBufferRangeEXT",GlOperation::MapBufferRange,4,0,0},
    {"glUnmapNamedBufferEXT",GlOperation::UnmapBuffer,1,0,0},
    {"glFlushMappedNamedBufferRangeEXT",GlOperation::FlushMappedBufferRange,3,0,0},
    {"glGetNamedBufferPointervEXT",GlOperation::GetBufferPointerv,3,0,0},
    {"glClearNamedBufferDataEXT",GlOperation::ClearBufferStorage,5,0,0},
    {"glClearNamedBufferSubDataEXT",GlOperation::ClearBufferStorage,7,0,0},
    {"glNamedCopyBufferSubDataEXT",GlOperation::CopyBufferSubData,5,0,0},
    {"glGetBufferParameteri64v",GlOperation::GetBufferParameteriv,3,0,0},
    {"glGetBufferSubData",GlOperation::GetBufferSubData,4,0,0},
    {"glCopyBufferSubData",GlOperation::CopyBufferSubData,5,0,0},
    {"glMapBuffer",GlOperation::MapBuffer,2,0,0},
    {"glMapBufferRange",GlOperation::MapBufferRange,4,0,0},
    {"glFlushMappedBufferRange",GlOperation::FlushMappedBufferRange,3,0,0},
    {"glUnmapBuffer",GlOperation::UnmapBuffer,1,0,0},
    {"glGetBufferPointerv",GlOperation::GetBufferPointerv,3,0,0},
    {"glGetVertexAttribiv",GlOperation::GetVertexAttribiv,3,0,0},
    {"glGetVertexAttribfv",GlOperation::GetVertexAttribfv,3,0,0},
    {"glGetVertexAttribdv",GlOperation::GetVertexAttribdv,3,0,0},
    {"glGetVertexAttribPointerv",GlOperation::GetVertexAttribPointerv,3,0,0},
    {"glGetVertexAttribIiv",GlOperation::GetVertexAttribIiv,3,0,0},
    {"glGetVertexAttribIuiv",GlOperation::GetVertexAttribIuiv,3,0,0},
    {"glCullFace",GlOperation::CullFace,1,0,0},
    {"glFrontFace",GlOperation::FrontFace,1,0,0},
    {"glPolygonMode",GlOperation::PolygonMode,2,0,0},
    {"glPolygonOffset",GlOperation::PolygonOffset,2,3,0},
    {"glCreateShader",GlOperation::CreateShader,1,0,0},
    {"glShaderSource",GlOperation::ShaderSource,4,0,0},
    {"glShaderBinary",GlOperation::ShaderBinary,5,0,0},
    {"glSpecializeShader",GlOperation::SpecializeShader,5,0,0},
    {"glCompileShader",GlOperation::CompileShader,1,0,0},
    {"glGetShaderiv",GlOperation::GetShaderiv,3,0,0},
    {"glGetShaderInfoLog",GlOperation::GetShaderInfoLog,4,0,0},
    {"glGetShaderSource",GlOperation::GetShaderSource,4,0,0},
    {"glDeleteShader",GlOperation::DeleteShader,1,0,0},
    {"glCreateProgram",GlOperation::CreateProgram,0,0,0},
    {"glAttachShader",GlOperation::AttachShader,2,0,0},
    {"glDetachShader",GlOperation::DetachShader,2,0,0},
    {"glBindAttribLocation",GlOperation::BindAttribLocation,3,0,0},
    {"glBindFragDataLocation",GlOperation::BindFragDataLocationIndexed,3,0,0},
    {"glBindFragDataLocationIndexed",GlOperation::BindFragDataLocationIndexed,4,0,0},
    {"glGetFragDataLocation",GlOperation::GetFragDataLocation,2,0,0},
    {"glGetFragDataIndex",GlOperation::GetFragDataIndex,2,0,0},
    {"glTransformFeedbackVaryings",GlOperation::TransformFeedbackVaryings,4,0,0},
    {"glGetTransformFeedbackVarying",GlOperation::GetTransformFeedbackVarying,7,0,0},
    {"glGenTransformFeedbacks",GlOperation::GenTransformFeedbacks,2,0,0},
    {"glCreateTransformFeedbacks",GlOperation::CreateTransformFeedbacks,2,0,0},
    {"glDeleteTransformFeedbacks",GlOperation::DeleteTransformFeedbacks,2,0,0},
    {"glIsTransformFeedback",GlOperation::IsTransformFeedback,1,0,0},
    {"glBindTransformFeedback",GlOperation::BindTransformFeedback,2,0,0},
    {"glBeginTransformFeedback",GlOperation::BeginTransformFeedback,1,0,0},
    {"glEndTransformFeedback",GlOperation::EndTransformFeedback,0,0,0},
    {"glPauseTransformFeedback",GlOperation::PauseTransformFeedback,0,0,0},
    {"glResumeTransformFeedback",GlOperation::ResumeTransformFeedback,0,0,0},
    {"glTransformFeedbackBufferBase",GlOperation::TransformFeedbackBuffer,3,0,0},
    {"glTransformFeedbackBufferRange",GlOperation::TransformFeedbackBuffer,5,0,0},
    {"glGetTransformFeedbackiv",GlOperation::GetTransformFeedbackState,3,0,0},
    {"glGetTransformFeedbacki_v",GlOperation::GetTransformFeedbackState,4,0,0},
    {"glGetTransformFeedbacki64_v",GlOperation::GetTransformFeedbackState,4,0,0},
    {"glDrawTransformFeedback",GlOperation::GetTransformFeedbackDrawCount,2,0,0},
    {"glDrawTransformFeedbackStream",GlOperation::GetTransformFeedbackDrawCount,3,0,0},
    {"glDrawTransformFeedbackInstanced",GlOperation::GetTransformFeedbackDrawCount,3,0,0},
    {"glDrawTransformFeedbackStreamInstanced",GlOperation::GetTransformFeedbackDrawCount,4,0,0},
    {"glGetProgramResourceLocationIndex",GlOperation::GetProgramResourceLocationIndex,3,0,0},
    {"glGetProgramInterfaceiv",GlOperation::GetProgramInterfaceiv,4,0,0},
    {"glGetProgramResourceIndex",GlOperation::GetProgramResourceIndex,3,0,0},
    {"glGetProgramResourceName",GlOperation::GetProgramResourceName,6,0,0},
    {"glGetProgramResourceiv",GlOperation::GetProgramResourceiv,8,0,0},
    {"glGetProgramResourceLocation",GlOperation::GetProgramResourceLocation,3,0,0},
    {"glLinkProgram",GlOperation::LinkProgram,1,0,0},
    {"glGetProgramBinary",GlOperation::GetProgramBinary,5,0,0},
    {"glProgramBinary",GlOperation::ProgramBinary,4,0,0},
    {"glProgramParameteri",GlOperation::ProgramParameteri,3,0,0},
    {"glGenProgramPipelines",GlOperation::GenProgramPipelines,2,0,0},
    {"glCreateProgramPipelines",GlOperation::GenProgramPipelines,2,0,0},
    {"glDeleteProgramPipelines",GlOperation::DeleteProgramPipelines,2,0,0},
    {"glBindProgramPipeline",GlOperation::BindProgramPipeline,1,0,0},
    {"glIsProgramPipeline",GlOperation::IsProgramPipeline,1,0,0},
    {"glUseProgramStages",GlOperation::UseProgramStages,3,0,0},
    {"glActiveShaderProgram",GlOperation::ActiveShaderProgram,2,0,0},
    {"glCreateShaderProgramv",GlOperation::CreateShaderProgram,3,0,0},
    {"glGetProgramPipelineiv",GlOperation::GetProgramPipeline,3,0,0},
    {"glGetProgramPipelineInfoLog",GlOperation::GetProgramPipelineLog,4,0,0},
    {"glValidateProgramPipeline",GlOperation::ValidateProgramPipeline,1,0,0},
    {"glShaderStorageBlockBinding",GlOperation::ShaderStorageBlockBinding,3,0,0},
    {"glMemoryBarrier",GlOperation::MemoryBarrier,1,0,0},
    {"glMemoryBarrierByRegion",GlOperation::MemoryBarrier,1,0,0},
    {"glDispatchCompute",GlOperation::DispatchCompute,3,0,0},
    {"glDispatchComputeIndirect",GlOperation::DispatchComputeIndirect,1,0,0},
    {"glGetProgramiv",GlOperation::GetProgramiv,3,0,0},
    {"glGetSubroutineUniformLocation",GlOperation::GetSubroutineUniformLocation,3,0,0},
    {"glGetSubroutineIndex",GlOperation::GetSubroutineIndex,3,0,0},
    {"glGetActiveSubroutineUniformiv",GlOperation::GetActiveSubroutineUniformiv,5,0,0},
    {"glGetActiveSubroutineUniformName",GlOperation::GetActiveSubroutineUniformName,6,0,0},
    {"glGetActiveSubroutineName",GlOperation::GetActiveSubroutineName,6,0,0},
    {"glUniformSubroutinesuiv",GlOperation::UniformSubroutinesuiv,3,0,0},
    {"glGetUniformSubroutineuiv",GlOperation::GetUniformSubroutineuiv,3,0,0},
    {"glGetProgramStageiv",GlOperation::GetProgramStageiv,4,0,0},
    {"glGetProgramInfoLog",GlOperation::GetProgramInfoLog,4,0,0},
    {"glValidateProgram",GlOperation::ValidateProgram,1,0,0},
    {"glGetShaderPrecisionFormat",GlOperation::GetShaderPrecisionFormat,4,0,0},
    {"glReleaseShaderCompiler",GlOperation::ReleaseShaderCompiler,0,0,0},
    {"glGetObjectParameterivARB",GlOperation::GetObjectParameteriv,3,0,0},
    {"glGetObjectParameterfvARB",GlOperation::GetObjectParameterfv,3,0,0},
    {"glGetInfoLogARB",GlOperation::GetObjectInfoLog,4,0,0},
    {"glDeleteObjectARB",GlOperation::DeleteShaderObject,1,0,0},
    {"glGetHandleARB",GlOperation::GetShaderObjectHandle,1,0,0},
    {"glClipControl",GlOperation::ClipControl,2,0,0},
    {"glProvokingVertex",GlOperation::ProvokingVertex,1,0,0},
    {"glPatchParameteri",GlOperation::PatchParameteri,2,0,0},
    {"glPatchParameterfv",GlOperation::PatchParameterfv,2,0,0},
    {"glGetAttachedShaders",GlOperation::GetAttachedShaders,4,0,0},
    {"glGetActiveUniform",GlOperation::GetActiveUniform,7,0,0},
    {"glGetActiveAttrib",GlOperation::GetActiveAttrib,7,0,0},
    {"glDeleteProgram",GlOperation::DeleteProgram,1,0,0},
    {"glUseProgram",GlOperation::UseProgram,1,0,0},
    {"glGetUniformLocation",GlOperation::GetUniformLocation,2,0,0},
    {"glGetUniformfv",GlOperation::GetUniformfv,3,0,0},
    {"glGetUniformiv",GlOperation::GetUniformiv,3,0,0},
    {"glGetUniformuiv",GlOperation::GetUniformuiv,3,0,0},
    {"glGetUniformdv",GlOperation::GetUniformdv,3,0,0},
    {"glDebugMessageControl",GlOperation::DebugOutput,6,0,0},
    {"glDebugMessageInsert",GlOperation::DebugOutput,6,0,0},
    {"glDebugMessageCallback",GlOperation::DebugOutput,2,0,0},
    {"glGetDebugMessageLog",GlOperation::DebugOutput,8,0,0},
    {"glPushDebugGroup",GlOperation::DebugOutput,4,0,0},
    {"glPopDebugGroup",GlOperation::DebugOutput,0,0,0},
    {"glObjectLabel",GlOperation::DebugOutput,4,0,0},
    {"glGetObjectLabel",GlOperation::DebugOutput,5,0,0},
    {"glObjectPtrLabel",GlOperation::DebugOutput,3,0,0},
    {"glGetObjectPtrLabel",GlOperation::DebugOutput,4,0,0},
    {"glLabelObjectEXT",GlOperation::DebugOutput,4,0,0},
    {"glGetObjectLabelEXT",GlOperation::DebugOutput,5,0,0},
    {"glGetPointerv",GlOperation::DebugOutput,2,0,0},
    {"glGetGraphicsResetStatus",GlOperation::GetGraphicsResetStatus,0,0,0},
    {"glGetnUniformfv",GlOperation::GetUniformfv,4,0,0},
    {"glGetnUniformiv",GlOperation::GetUniformiv,4,0,0},
    {"glGetnUniformuiv",GlOperation::GetUniformuiv,4,0,0},
    {"glGetnUniformdv",GlOperation::GetUniformdv,4,0,0},
    {"glGenBuffers",GlOperation::GenBuffers,2,0,0},
    {"glBindBuffer",GlOperation::BindBuffer,2,0,0},
    {"glBufferData",GlOperation::BufferData,4,0,0},
    {"glBufferSubData",GlOperation::BufferSubData,4,0,0},
    {"glDeleteBuffers",GlOperation::DeleteBuffers,2,0,0},
    {"glBindBufferRange",GlOperation::BindIndexedBuffers,5,0,0},
    {"glBindBuffersBase",GlOperation::BindIndexedBuffers,4,0,0},
    {"glBindBuffersRange",GlOperation::BindIndexedBuffers,6,0,0},
    {"glGetUniformIndices",GlOperation::GetUniformIndices,4,0,0},
    {"glGetActiveUniformsiv",GlOperation::GetActiveUniformsiv,5,0,0},
    {"glGetActiveAtomicCounterBufferiv",GlOperation::GetActiveAtomicCounterBufferiv,4,0,0},
    {"glGetActiveUniformName",GlOperation::GetActiveUniformName,5,0,0},
    {"glGetUniformBlockIndex",GlOperation::GetUniformBlockIndex,2,0,0},
    {"glGetActiveUniformBlockName",GlOperation::GetActiveUniformBlockName,5,0,0},
    {"glGetActiveUniformBlockiv",GlOperation::GetActiveUniformBlockiv,4,0,0},
    {"glUniformBlockBinding",GlOperation::UniformBlockBinding,3,0,0},
    {"glBindBufferBase",GlOperation::BindBufferBase,3,0,0},
    {"glEnableVertexAttribArray",GlOperation::EnableVertexAttribArray,1,0,0},
    {"glDisableVertexAttribArray",GlOperation::DisableVertexAttribArray,1,0,0},
    {"glVertexAttribPointer",GlOperation::VertexAttribPointer,6,0,0},
    {"glVertexAttribIPointer",GlOperation::VertexAttribIPointer,5,0,0},
    {"glVertexAttribDivisor",GlOperation::VertexAttribDivisor,2,0,0},
    {"glDrawArraysInstanced",GlOperation::DrawArraysInstanced,4,0,0},
    {"glDrawElementsInstanced",GlOperation::DrawElementsInstanced,5,0,0},
    {"glDrawArraysIndirect",GlOperation::DrawArraysInstanced,2,0,0},
    {"glDrawElementsIndirect",GlOperation::DrawElementsInstanced,3,0,0},
    {"glMultiDrawArraysIndirect",GlOperation::DrawArraysInstanced,4,0,0},
    {"glMultiDrawElementsIndirect",GlOperation::DrawElementsInstanced,5,0,0},
    {"glMultiDrawArraysIndirectCount",GlOperation::DrawArraysInstanced,5,0,0},
    {"glMultiDrawElementsIndirectCount",GlOperation::DrawElementsInstanced,6,0,0},
    {"glDrawElementsBaseVertex",GlOperation::DrawElements,5,0,0},
    {"glDrawRangeElementsBaseVertex",GlOperation::DrawElements,7,0,0},
    {"glDrawElementsInstancedBaseVertex",GlOperation::DrawElementsInstanced,6,0,0},
    {"glMultiDrawElementsBaseVertex",GlOperation::DrawElements,6,0,0},
    {"glDrawArraysInstancedBaseInstance",GlOperation::DrawArraysInstanced,5,0,0},
    {"glDrawElementsInstancedBaseInstance",GlOperation::DrawElementsInstanced,6,0,0},
    {"glDrawElementsInstancedBaseVertexBaseInstance",GlOperation::DrawElementsInstanced,7,0,0},
    {"glPrimitiveRestartIndex",GlOperation::PrimitiveRestartIndex,1,0,0},
    {"glPrimitiveRestartNV",GlOperation::PrimitiveRestart,0,0,0},
    {"glGenFramebuffers",GlOperation::GenFramebuffers,2,0,0},
    {"glCreateFramebuffers",GlOperation::GenFramebuffers,2,0,0},
    {"glBindFramebuffer",GlOperation::BindFramebuffer,2,0,0},
    {"glDeleteFramebuffers",GlOperation::DeleteFramebuffers,2,0,0},
    {"glFramebufferTexture2D",GlOperation::FramebufferTexture2D,5,0,0},
    {"glCheckFramebufferStatus",GlOperation::CheckFramebufferStatus,1,0,0},
    {"glCheckNamedFramebufferStatus",GlOperation::CheckFramebufferStatus,2,0,0},
    {"glDrawBuffers",GlOperation::DrawBuffers,2,0,0},
    {"glActiveTexture",GlOperation::ActiveTexture,1,0,0},
    {"glClientActiveTexture",GlOperation::ClientActiveTexture,1,0,0},
    {"glGenerateMipmap",GlOperation::GenerateMipmap,1,0,0},
    {"glGenerateTextureMipmap",GlOperation::GenerateMipmap,1,0,0},
    {"glGenerateTextureMipmapEXT",GlOperation::GenerateMipmap,2,0,0},
    {"glBlendEquationSeparate",GlOperation::BlendEquationSeparate,2,0,0},
    {"glBlendFuncSeparate",GlOperation::BlendFuncSeparate,4,0,0},
    {"glBlendEquationi",GlOperation::BlendEquationSeparatei,2,0,0},
    {"glBlendEquationSeparatei",GlOperation::BlendEquationSeparatei,3,0,0},
    {"glBlendFunci",GlOperation::BlendFuncSeparatei,3,0,0},
    {"glBlendFuncSeparatei",GlOperation::BlendFuncSeparatei,5,0,0},
    GL_UNIFORM_VECTOR(1,f,0x1406), GL_UNIFORM_VECTOR(2,f,0x1406), GL_UNIFORM_VECTOR(3,f,0x1406), GL_UNIFORM_VECTOR(4,f,0x1406),
    GL_UNIFORM_VECTOR(1,d,0x140a), GL_UNIFORM_VECTOR(2,d,0x140a), GL_UNIFORM_VECTOR(3,d,0x140a), GL_UNIFORM_VECTOR(4,d,0x140a),
    GL_UNIFORM_VECTOR(1,i,0x1404), GL_UNIFORM_VECTOR(2,i,0x1404), GL_UNIFORM_VECTOR(3,i,0x1404), GL_UNIFORM_VECTOR(4,i,0x1404),
    GL_UNIFORM_VECTOR(1,ui,0x1405), GL_UNIFORM_VECTOR(2,ui,0x1405), GL_UNIFORM_VECTOR(3,ui,0x1405), GL_UNIFORM_VECTOR(4,ui,0x1405),
    GL_UNIFORM_MATRICES(f,0x1406),
    GL_UNIFORM_MATRICES(d,0x140a),
    {"glGetAttribLocation",GlOperation::GetAttribLocation,2,0,0},
    {"glIsShader",GlOperation::IsShader,1,0,0},
    {"glIsProgram",GlOperation::IsProgram,1,0,0},
    {"glBlendColor",GlOperation::BlendColor,4,15,0},
    {"glBlendEquation",GlOperation::BlendEquationSeparate,1,0,0},
    // GL 4.1／ARB_ES2_compatibility 的單精度版本：服務層轉成雙精度後共用既有操作。
    {"glClearDepthf",GlOperation::ClearDepth,1,1,0},
    {"glDepthRangef",GlOperation::DepthRange,2,3,0},
    // framebuffer 物件：renderbuffer、附件查詢、blit 與多重取樣儲存。
    {"glGenRenderbuffers",GlOperation::GenRenderbuffers,2,0,0},
    {"glCreateRenderbuffers",GlOperation::GenRenderbuffers,2,0,0},
    {"glBindRenderbuffer",GlOperation::BindRenderbuffer,2,0,0},
    {"glDeleteRenderbuffers",GlOperation::DeleteRenderbuffers,2,0,0},
    {"glIsRenderbuffer",GlOperation::IsRenderbuffer,1,0,0},
    {"glRenderbufferStorage",GlOperation::RenderbufferStorage,4,0,0},
    {"glRenderbufferStorageMultisample",GlOperation::RenderbufferStorage,5,0,0},
    {"glNamedRenderbufferStorage",GlOperation::RenderbufferStorage,4,0,0},
    {"glNamedRenderbufferStorageEXT",GlOperation::RenderbufferStorage,4,0,0},
    {"glNamedRenderbufferStorageMultisample",GlOperation::RenderbufferStorage,5,0,0},
    {"glNamedRenderbufferStorageMultisampleEXT",GlOperation::RenderbufferStorage,5,0,0},
    {"glRenderbufferStorageMultisampleCoverageNV",GlOperation::RenderbufferStorage,6,0,0},
    {"glNamedRenderbufferStorageMultisampleCoverageEXT",GlOperation::RenderbufferStorage,6,0,0},
    {"glRenderbufferStorageMultisampleAdvancedAMD",GlOperation::RenderbufferStorage,6,0,0},
    {"glNamedRenderbufferStorageMultisampleAdvancedAMD",GlOperation::RenderbufferStorage,6,0,0},
    {"glGetRenderbufferParameteriv",GlOperation::GetRenderbufferParameteriv,3,0,0},
    {"glGetNamedRenderbufferParameteriv",GlOperation::GetRenderbufferParameteriv,3,0,0},
    {"glGetNamedRenderbufferParameterivEXT",GlOperation::GetRenderbufferParameteriv,3,0,0},
    {"glFramebufferRenderbuffer",GlOperation::FramebufferRenderbuffer,4,0,0},
    {"glFramebufferTexture1D",GlOperation::FramebufferTexture2D,5,0,0},
    {"glFramebufferTexture3D",GlOperation::FramebufferTexture2D,6,0,0},
    {"glFramebufferTextureLayer",GlOperation::FramebufferTexture2D,5,0,0},
    {"glFramebufferTexture",GlOperation::FramebufferTexture2D,4,0,0},
    {"glFramebufferTextureFaceARB",GlOperation::FramebufferTexture2D,5,0,0},
    {"glNamedFramebufferTextureFaceEXT",GlOperation::FramebufferTexture2D,5,0,0},
    {"glNamedFramebufferTexture",GlOperation::FramebufferTexture2D,4,0,0},
    {"glNamedFramebufferTextureLayer",GlOperation::FramebufferTexture2D,5,0,0},
    {"glIsFramebuffer",GlOperation::IsFramebuffer,1,0,0},
    {"glGetFramebufferAttachmentParameteriv",GlOperation::GetFramebufferAttachmentParameteriv,4,0,0},
    {"glGetNamedFramebufferAttachmentParameteriv",GlOperation::GetFramebufferAttachmentParameteriv,4,0,0},
    {"glBlitFramebuffer",GlOperation::BlitFramebuffer,10,0,0},
    {"glBlitNamedFramebuffer",GlOperation::BlitFramebuffer,12,0,0},
    {"glNamedFramebufferRenderbuffer",GlOperation::FramebufferRenderbuffer,4,0,0},
    {"glNamedFramebufferRenderbufferEXT",GlOperation::FramebufferRenderbuffer,4,0,0},
    {"glNamedFramebufferDrawBuffer",GlOperation::DrawBuffer,2,0,0},
    {"glNamedFramebufferDrawBuffers",GlOperation::DrawBuffers,3,0,0},
    {"glNamedFramebufferReadBuffer",GlOperation::ReadBuffer,2,0,0},
    {"glFramebufferDrawBufferEXT",GlOperation::DrawBuffer,2,0,0},
    {"glFramebufferDrawBuffersEXT",GlOperation::DrawBuffers,3,0,0},
    {"glFramebufferReadBufferEXT",GlOperation::ReadBuffer,2,0,0},
    {"glFramebufferParameteri",GlOperation::FramebufferParameter,3,0,0},
    {"glNamedFramebufferParameteri",GlOperation::FramebufferParameter,3,0,0},
    {"glNamedFramebufferParameteriEXT",GlOperation::FramebufferParameter,3,0,0},
    {"glGetFramebufferParameteriv",GlOperation::GetFramebufferParameter,3,0,0},
    {"glGetNamedFramebufferParameteriv",GlOperation::GetFramebufferParameter,3,0,0},
    {"glGetNamedFramebufferParameterivEXT",GlOperation::GetFramebufferParameter,3,0,0},
    {"glInvalidateFramebuffer",GlOperation::InvalidateFramebuffer,3,0,0},
    {"glInvalidateSubFramebuffer",GlOperation::InvalidateFramebuffer,7,0,0},
    {"glInvalidateNamedFramebufferData",GlOperation::InvalidateFramebuffer,3,0,0},
    {"glInvalidateNamedFramebufferSubData",GlOperation::InvalidateFramebuffer,7,0,0},
    {"glDiscardFramebuffer",GlOperation::InvalidateFramebuffer,3,0,0},
    {"glDiscardFramebufferEXT",GlOperation::InvalidateFramebuffer,3,0,0},

    {"glBegin",GlOperation::Begin,1,0,0},
    {"glEnd",GlOperation::End,0,0,0},
    {"glVertex2f",GlOperation::Vertex2f,2,3,0},
    {"glVertex2i",GlOperation::Vertex2i,2,0,0},
    {"glVertex3f",GlOperation::Vertex3f,3,7,0},
    {"glVertex3fv",GlOperation::Vertex3fv,1,0,0},
    {"glVertex4fv",GlOperation::Vertex4fv,1,0,0},
    {"glNormal3f",GlOperation::Normal3f,3,7,0},
    {"glNormal3fv",GlOperation::Normal3fv,1,0,0},
    {"glGetTexLevelParameteriv",GlOperation::GetTexLevelParameteriv,4,0,0},
    {"glGetInternalformativ",GlOperation::GetInternalformat,5,0,0},
    {"glGetInternalformati64v",GlOperation::GetInternalformat,5,0,0},
    {"glGetInternalformatSampleivNV",GlOperation::GetInternalformat,6,0,0},
    {"glGetTexLevelParameterfv",GlOperation::GetTexLevelParameterfv,4,0,0},
    {"glGetTextureLevelParameteriv",GlOperation::GetTexLevelParameteriv,4,0,0},
    {"glGetTextureLevelParameterfv",GlOperation::GetTexLevelParameterfv,4,0,0},
    {"glGetTextureLevelParameterivEXT",GlOperation::GetTexLevelParameteriv,5,0,0},
    {"glGetTextureLevelParameterfvEXT",GlOperation::GetTexLevelParameterfv,5,0,0},
    {"glColor3f",GlOperation::Color3f,3,7,0},
    {"glColor4f",GlOperation::Color4f,4,15,0},
    {"glColor4fv",GlOperation::Color4fv,1,0,0},
    {"glTexCoord2f",GlOperation::TexCoord2f,2,3,0},
    {"glTexCoord2fv",GlOperation::TexCoord2fv,1,0,0},
    {"glClear",GlOperation::Clear,1,0,0},
    {"glClearBufferiv",GlOperation::ClearFramebufferAttachment,3,0,0},
    {"glClearBufferuiv",GlOperation::ClearFramebufferAttachment,3,0,0},
    {"glClearBufferfv",GlOperation::ClearFramebufferAttachment,3,0,0},
    {"glClearBufferfi",GlOperation::ClearFramebufferAttachment,4,4,0},
    {"glClearNamedFramebufferiv",GlOperation::ClearFramebufferAttachment,4,0,0},
    {"glClearNamedFramebufferuiv",GlOperation::ClearFramebufferAttachment,4,0,0},
    {"glClearNamedFramebufferfv",GlOperation::ClearFramebufferAttachment,4,0,0},
    {"glClearNamedFramebufferfi",GlOperation::ClearFramebufferAttachment,5,8,0},
    {"glClearColor",GlOperation::ClearColor,4,15,0},
    {"glClearDepth",GlOperation::ClearDepth,1,0,1},
    {"glEnable",GlOperation::Enable,1,0,0},
    {"glDisable",GlOperation::Disable,1,0,0},
    {"glBlendFunc",GlOperation::BlendFunc,2,0,0},
    {"glAlphaFunc",GlOperation::AlphaFunc,2,2,0},
    {"glStencilFunc",GlOperation::StencilFunc,3,0,0},
    {"glStencilMask",GlOperation::StencilMask,1,0,0},
    {"glStencilOp",GlOperation::StencilOp,3,0,0},
    {"glStencilFuncSeparate",GlOperation::StencilFuncSeparate,4,0,0},
    {"glStencilMaskSeparate",GlOperation::StencilMaskSeparate,2,0,0},
    {"glStencilOpSeparate",GlOperation::StencilOpSeparate,4,0,0},
    {"glStencilFuncSeparateATI",GlOperation::StencilFuncSeparateAti,4,0,0},
    {"glStencilOpSeparateATI",GlOperation::StencilOpSeparate,4,0,0},
    {"glActiveStencilFaceEXT",GlOperation::ActiveStencilFaceExt,1,0,0},
    {"glSampleCoverage",GlOperation::SampleCoverage,2,1,0},
    {"glMinSampleShading",GlOperation::MinSampleShading,1,1,0},
    {"glClampColor",GlOperation::ClampColor,2,0,0},
    {"glTextureBarrier",GlOperation::TextureBarrier,0,0,0},
    {"glGetMultisamplefv",GlOperation::GetMultisamplefv,3,0,0},
    {"glSampleMaski",GlOperation::SampleMaski,2,0,0},
    {"glTexImage2DMultisample",GlOperation::TextureMultisampleStorage,6,0,0},
    {"glTexImage3DMultisample",GlOperation::TextureMultisampleStorage,7,0,0},
    {"glTexStorage2DMultisample",GlOperation::TextureMultisampleStorage,6,0,0},
    {"glTexStorage3DMultisample",GlOperation::TextureMultisampleStorage,7,0,0},
    {"glTextureStorage2DMultisample",GlOperation::TextureMultisampleStorage,6,0,0},
    {"glTextureStorage3DMultisample",GlOperation::TextureMultisampleStorage,7,0,0},
    {"glTextureStorage2DMultisampleEXT",GlOperation::TextureMultisampleStorage,7,0,0},
    {"glTextureStorage3DMultisampleEXT",GlOperation::TextureMultisampleStorage,8,0,0},
    {"glTextureImage2DMultisampleNV",GlOperation::TextureMultisampleStorage,7,0,0},
    {"glTextureImage3DMultisampleNV",GlOperation::TextureMultisampleStorage,8,0,0},
    {"glTexStorage1D",GlOperation::TextureStorage,4,0,0},
    {"glTexStorage2D",GlOperation::TextureStorage,5,0,0},
    {"glTexStorage3D",GlOperation::TextureStorage,6,0,0},
    {"glTextureStorage1D",GlOperation::TextureStorage,4,0,0},
    {"glTextureStorage2D",GlOperation::TextureStorage,5,0,0},
    {"glTextureStorage3D",GlOperation::TextureStorage,6,0,0},
    {"glTextureStorage1DEXT",GlOperation::TextureStorage,5,0,0},
    {"glTextureStorage2DEXT",GlOperation::TextureStorage,6,0,0},
    {"glTextureStorage3DEXT",GlOperation::TextureStorage,7,0,0},
    {"glTextureView",GlOperation::TextureView,8,0,0},
    {"glClearStencil",GlOperation::ClearStencil,1,0,0},
    {"glDepthFunc",GlOperation::DepthFunc,1,0,0},
    {"glDepthMask",GlOperation::DepthMask,1,0,0},
    {"glDepthRange",GlOperation::DepthRange,2,0,3},
    {"glColorMask",GlOperation::ColorMask,4,0,0},
    {"glColorMaski",GlOperation::ColorMaski,5,0,0},
    {"glEnablei",GlOperation::Enablei,2,0,0},
    {"glDisablei",GlOperation::Disablei,2,0,0},
    {"glIsEnabledi",GlOperation::IsEnabledi,2,0,0},
    {"glGetBooleani_v",GlOperation::GetDrawBufferStatei,3,0,0},
    {"glGetIntegeri_v",GlOperation::GetDrawBufferStatei,3,0,0},
    {"glLineWidth",GlOperation::LineWidth,1,1,0},
    {"glPointSize",GlOperation::PointSize,1,1,0},
    {"glPointParameterf",GlOperation::PointParameterfv,2,2,0},{"glPointParameterfv",GlOperation::PointParameterfv,2,0,0},
    {"glPointParameteri",GlOperation::PointParameterfv,2,0,0},{"glPointParameteriv",GlOperation::PointParameterfv,2,0,0},
    {"glGenQueries",GlOperation::GenQueries,2,0,0},{"glDeleteQueries",GlOperation::DeleteQueries,2,0,0},
    {"glIsQuery",GlOperation::IsQuery,1,0,0},{"glBeginQuery",GlOperation::BeginQuery,2,0,0},
    {"glEndQuery",GlOperation::EndQuery,1,0,0},{"glGetQueryiv",GlOperation::GetQueryiv,3,0,0},
    {"glGetQueryObjectiv",GlOperation::GetQueryObjectiv,3,0,0},{"glGetQueryObjectuiv",GlOperation::GetQueryObjectuiv,3,0,0},
    {"glBeginConditionalRender",GlOperation::BeginConditionalRender,2,0,0},
    {"glBeginConditionalRenderNVX",GlOperation::BeginConditionalRender,1,0,0},
    {"glEndConditionalRender",GlOperation::EndConditionalRender,0,0,0},
    {"glBeginQueryIndexed",GlOperation::BeginQueryIndexed,3,0,0},
    {"glEndQueryIndexed",GlOperation::EndQueryIndexed,2,0,0},
    {"glGetQueryIndexediv",GlOperation::GetQueryIndexediv,4,0,0},
    {"glGetQueryObjecti64v",GlOperation::GetQueryObjecti64v,3,0,0},
    {"glGetQueryObjectui64v",GlOperation::GetQueryObjectui64v,3,0,0},
    {"glQueryCounter",GlOperation::QueryCounter,2,0,0},
    {"glCreateQueries",GlOperation::CreateQueries,3,0,0},
    {"glGetInteger64v",GlOperation::GetInteger64v,2,0,0},
    {"glFenceSync",GlOperation::FenceSync,2,0,0},
    {"glIsSync",GlOperation::IsSync,1,0,0},
    {"glDeleteSync",GlOperation::DeleteSync,1,0,0},
    {"glClientWaitSync",GlOperation::ClientWaitSync,3,0,0,4},
    {"glWaitSync",GlOperation::WaitSync,3,0,0,4},
    {"glGetSynciv",GlOperation::GetSynciv,5,0,0},
    {"glIndexMask",GlOperation::IndexMask,1,0,0},
    {"glPixelZoom",GlOperation::PixelZoom,2,3,0},
    {"glCopyPixels",GlOperation::CopyPixels,5,0,0},
    {"glAccum",GlOperation::Accum,2,2,0},
    {"glClearAccum",GlOperation::ClearAccum,4,15,0},
    {"glLogicOp",GlOperation::LogicOp,1,0,0},
    {"glRenderMode",GlOperation::RenderMode,1,0,0},
    {"glShadeModel",GlOperation::ShadeModel,1,0,0},
    {"glHint",GlOperation::Hint,2,0,0},
    {"glViewport",GlOperation::Viewport,4,0,0},
    {"glScissor",GlOperation::Scissor,4,0,0},
    {"glViewportArrayv",GlOperation::SetViewportState,3,0,0},
    {"glViewportIndexedf",GlOperation::SetViewportState,5,0x1e,0},
    {"glViewportIndexedfv",GlOperation::SetViewportState,2,0,0},
    {"glScissorArrayv",GlOperation::SetViewportState,3,0,0},
    {"glScissorIndexed",GlOperation::SetViewportState,5,0,0},
    {"glScissorIndexedv",GlOperation::SetViewportState,2,0,0},
    {"glDepthRangeArrayv",GlOperation::SetViewportState,3,0,0},
    {"glDepthRangeIndexed",GlOperation::SetViewportState,3,0,6},
    {"glDepthRangeArrayfvNV",GlOperation::SetViewportState,3,0,0},
    {"glDepthRangeIndexedfNV",GlOperation::SetViewportState,3,6,0},
    {"glGetFloati_v",GlOperation::GetDrawBufferStatei,3,0,0},
    {"glGetDoublei_v",GlOperation::GetDrawBufferStatei,3,0,0},
    {"glMatrixMode",GlOperation::MatrixMode,1,0,0},
    {"glLoadIdentity",GlOperation::LoadIdentity,0,0,0},
    {"glLoadMatrixf",GlOperation::LoadMatrixf,1,0,0},
    {"glMultMatrixf",GlOperation::MultMatrixf,1,0,0},
    {"glLoadTransposeMatrixf",GlOperation::LoadMatrixf,1,0,0},
    {"glLoadTransposeMatrixd",GlOperation::LoadMatrixf,1,0,0},
    {"glMultTransposeMatrixf",GlOperation::MultMatrixf,1,0,0},
    {"glMultTransposeMatrixd",GlOperation::MultMatrixf,1,0,0},
    {"glPushMatrix",GlOperation::PushMatrix,0,0,0},
    {"glPopMatrix",GlOperation::PopMatrix,0,0,0},
    {"glTranslatef",GlOperation::Translatef,3,7,0},
    {"glRotatef",GlOperation::Rotatef,4,15,0},
    {"glScalef",GlOperation::Scalef,3,7,0},
    {"glOrtho",GlOperation::Ortho,6,0,63},
    {"glFrustum",GlOperation::Frustum,6,0,63},
    {"gluPerspective",GlOperation::Perspective,4,0,15},
    {"glLightfv",GlOperation::Lightfv,3,0,0},
    {"glMaterialf",GlOperation::Materialf,3,4,0},
    {"glMaterialfv",GlOperation::Materialfv,3,0,0},
    {"glFogf",GlOperation::Fogf,2,2,0},
    {"glFogi",GlOperation::Fogi,2,0,0},
    {"glFogfv",GlOperation::Fogfv,2,0,0},
    {"glPushAttrib",GlOperation::PushAttrib,1,0,0},
    {"glPopAttrib",GlOperation::PopAttrib,0,0,0},
    {"glPushClientAttrib",GlOperation::PushClientAttrib,1,0,0},
    {"glPopClientAttrib",GlOperation::PopClientAttrib,0,0,0},
    {"glBindTexture",GlOperation::BindTexture,2,0,0},
    {"glIsTexture",GlOperation::IsTexture,1,0,0},
    {"glGenTextures",GlOperation::GenTextures,2,0,0},
    {"glCreateTextures",GlOperation::GenTextures,3,0,0},
    {"glDeleteTextures",GlOperation::DeleteTextures,2,0,0},
    {"glTexImage2D",GlOperation::TexImage2D,9,0,0},
    {"glTexImage3D",GlOperation::TexImage3D,10,0,0},
    {"glTextureImage1DEXT",GlOperation::TextureImage,9,0,0},
    {"glTextureImage2DEXT",GlOperation::TextureImage,10,0,0},
    {"glTextureImage3DEXT",GlOperation::TextureImage,11,0,0},
    {"glMultiTexImage1DEXT",GlOperation::TextureImage,9,0,0},
    {"glMultiTexImage2DEXT",GlOperation::TextureImage,10,0,0},
    {"glMultiTexImage3DEXT",GlOperation::TextureImage,11,0,0},
    {"glCopyTextureImage1DEXT",GlOperation::TextureImage,8,0,0},
    {"glCopyTextureImage2DEXT",GlOperation::TextureImage,9,0,0},
    {"glCopyMultiTexImage1DEXT",GlOperation::TextureImage,8,0,0},
    {"glCopyMultiTexImage2DEXT",GlOperation::TextureImage,9,0,0},
    {"glTexSubImage3D",GlOperation::TexSubImage3D,11,0,0},
    {"glCopyTexSubImage3D",GlOperation::CopyTexSubImage3D,9,0,0},
    {"glTexSubImage2D",GlOperation::TexSubImage2D,9,0,0},
    {"glTextureSubImage1D",GlOperation::TextureSubImage,7,0,0},
    {"glTextureSubImage2D",GlOperation::TextureSubImage,9,0,0},
    {"glTextureSubImage3D",GlOperation::TextureSubImage,11,0,0},
    {"glTextureSubImage1DEXT",GlOperation::TextureSubImage,8,0,0},
    {"glTextureSubImage2DEXT",GlOperation::TextureSubImage,10,0,0},
    {"glTextureSubImage3DEXT",GlOperation::TextureSubImage,12,0,0},
    {"glMultiTexSubImage1DEXT",GlOperation::TextureSubImage,8,0,0},
    {"glMultiTexSubImage2DEXT",GlOperation::TextureSubImage,10,0,0},
    {"glMultiTexSubImage3DEXT",GlOperation::TextureSubImage,12,0,0},
    {"glClearTexImage",GlOperation::ClearTextureImage,5,0,0},
    {"glClearTexSubImage",GlOperation::ClearTextureImage,11,0,0},
    {"glInvalidateTexImage",GlOperation::InvalidateTextureImage,2,0,0},
    {"glInvalidateTexSubImage",GlOperation::InvalidateTextureImage,8,0,0},
    {"glCopyImageSubData",GlOperation::CopyImageSubData,15,0,0},
    {"glCopyTextureSubImage1D",GlOperation::TextureSubImage,6,0,0},
    {"glCopyTextureSubImage2D",GlOperation::TextureSubImage,8,0,0},
    {"glCopyTextureSubImage3D",GlOperation::TextureSubImage,9,0,0},
    {"glCopyTextureSubImage1DEXT",GlOperation::TextureSubImage,7,0,0},
    {"glCopyTextureSubImage2DEXT",GlOperation::TextureSubImage,9,0,0},
    {"glCopyTextureSubImage3DEXT",GlOperation::TextureSubImage,10,0,0},
    {"glCopyMultiTexSubImage1DEXT",GlOperation::TextureSubImage,7,0,0},
    {"glCopyMultiTexSubImage2DEXT",GlOperation::TextureSubImage,9,0,0},
    {"glCopyMultiTexSubImage3DEXT",GlOperation::TextureSubImage,10,0,0},
    {"glCompressedTexImage1D",GlOperation::CompressedTexImage,7,0,0},
    {"glCompressedTexImage2D",GlOperation::CompressedTexImage,8,0,0},
    {"glCompressedTexImage3D",GlOperation::CompressedTexImage,9,0,0},
    {"glCompressedTextureImage1DEXT",GlOperation::CompressedTexImage,8,0,0},
    {"glCompressedTextureImage2DEXT",GlOperation::CompressedTexImage,9,0,0},
    {"glCompressedTextureImage3DEXT",GlOperation::CompressedTexImage,10,0,0},
    {"glCompressedMultiTexImage1DEXT",GlOperation::CompressedTexImage,8,0,0},
    {"glCompressedMultiTexImage2DEXT",GlOperation::CompressedTexImage,9,0,0},
    {"glCompressedMultiTexImage3DEXT",GlOperation::CompressedTexImage,10,0,0},
    {"glCompressedMultiTexSubImage1DEXT",GlOperation::CompressedTexSubImage,8,0,0},
    {"glCompressedMultiTexSubImage2DEXT",GlOperation::CompressedTexSubImage,10,0,0},
    {"glCompressedMultiTexSubImage3DEXT",GlOperation::CompressedTexSubImage,12,0,0},
    {"glCompressedTexSubImage1D",GlOperation::CompressedTexSubImage,7,0,0},
    {"glCompressedTexSubImage2D",GlOperation::CompressedTexSubImage,9,0,0},
    {"glCompressedTexSubImage3D",GlOperation::CompressedTexSubImage,11,0,0},
    {"glCompressedTextureSubImage1D",GlOperation::CompressedTexSubImage,7,0,0},
    {"glCompressedTextureSubImage2D",GlOperation::CompressedTexSubImage,9,0,0},
    {"glCompressedTextureSubImage3D",GlOperation::CompressedTexSubImage,11,0,0},
    {"glCompressedTextureSubImage1DEXT",GlOperation::CompressedTexSubImage,8,0,0},
    {"glCompressedTextureSubImage2DEXT",GlOperation::CompressedTexSubImage,10,0,0},
    {"glCompressedTextureSubImage3DEXT",GlOperation::CompressedTexSubImage,12,0,0},
    {"glGetCompressedTexImage",GlOperation::GetCompressedTexImage,3,0,0},
    {"glGetTextureImage",GlOperation::TextureReadback,6,0,0},
    {"glGetTextureSubImage",GlOperation::TextureReadback,12,0,0},
    {"glGetCompressedTextureImage",GlOperation::TextureReadback,4,0,0},
    {"glGetCompressedTextureSubImage",GlOperation::TextureReadback,10,0,0},
    {"glGetTextureImageEXT",GlOperation::TextureReadback,6,0,0},
    {"glGetCompressedTextureImageEXT",GlOperation::TextureReadback,4,0,0},
    {"glGetMultiTexImageEXT",GlOperation::TextureReadback,6,0,0},
    {"glGetCompressedMultiTexImageEXT",GlOperation::TextureReadback,4,0,0},
    {"glGetnTexImage",GlOperation::TextureReadback,6,0,0},
    {"glGetnCompressedTexImage",GlOperation::TextureReadback,4,0,0},
    {"glTexBuffer",GlOperation::BindTextureBuffer,3,0,0},
    {"glTexBufferRange",GlOperation::BindTextureBuffer,5,0,0},
    {"glTextureBuffer",GlOperation::BindTextureBuffer,3,0,0},
    {"glTextureBufferRange",GlOperation::BindTextureBuffer,5,0,0},
    {"glTextureBufferEXT",GlOperation::BindTextureBuffer,4,0,0},
    {"glTextureBufferRangeEXT",GlOperation::BindTextureBuffer,6,0,0},
    {"glMultiTexBufferEXT",GlOperation::BindTextureBuffer,4,0,0},
    {"glCopyTexSubImage2D",GlOperation::CopyTexSubImage2D,8,0,0},
    {"glGetTexParameteriv",GlOperation::GetTexParameteriv,3,0,0},
    {"glGetTexParameterfv",GlOperation::GetTexParameterfv,3,0,0},
    {"glGetTextureParameteriv",GlOperation::GetTexParameteriv,3,0,0},
    {"glGetTextureParameterfv",GlOperation::GetTexParameterfv,3,0,0},
    {"glGetTextureParameterivEXT",GlOperation::GetTexParameteriv,4,0,0},
    {"glGetTextureParameterfvEXT",GlOperation::GetTexParameterfv,4,0,0},
    {"glTexParameterf",GlOperation::TexParameterf,3,4,0},
    {"glTexParameteri",GlOperation::TexParameteri,3,0,0},
    {"glTexParameterIiv",GlOperation::SetTextureParameter,3,0,0},
    {"glTexParameterIuiv",GlOperation::SetTextureParameter,3,0,0},
    {"glGetTexParameterIiv",GlOperation::QueryTextureParameter,3,0,0},
    {"glGetTexParameterIuiv",GlOperation::QueryTextureParameter,3,0,0},
    {"glTextureParameterf",GlOperation::SetTextureParameter,3,4,0},
    {"glTextureParameterfv",GlOperation::SetTextureParameter,3,0,0},
    {"glTextureParameteri",GlOperation::SetTextureParameter,3,0,0},
    {"glTextureParameteriv",GlOperation::SetTextureParameter,3,0,0},
    {"glTextureParameterIiv",GlOperation::SetTextureParameter,3,0,0},
    {"glTextureParameterIuiv",GlOperation::SetTextureParameter,3,0,0},
    {"glTextureParameterfEXT",GlOperation::SetTextureParameter,4,8,0},
    {"glTextureParameterfvEXT",GlOperation::SetTextureParameter,4,0,0},
    {"glTextureParameteriEXT",GlOperation::SetTextureParameter,4,0,0},
    {"glTextureParameterivEXT",GlOperation::SetTextureParameter,4,0,0},
    {"glTextureParameterIivEXT",GlOperation::SetTextureParameter,4,0,0},
    {"glTextureParameterIuivEXT",GlOperation::SetTextureParameter,4,0,0},
    {"glGetTextureParameterIiv",GlOperation::QueryTextureParameter,3,0,0},
    {"glGetTextureParameterIuiv",GlOperation::QueryTextureParameter,3,0,0},
    {"glGetTextureParameterIivEXT",GlOperation::QueryTextureParameter,4,0,0},
    {"glGetTextureParameterIuivEXT",GlOperation::QueryTextureParameter,4,0,0},
    {"glMultiTexParameterfEXT",GlOperation::SetTextureParameter,4,8,0},
    {"glMultiTexParameterfvEXT",GlOperation::SetTextureParameter,4,0,0},
    {"glMultiTexParameteriEXT",GlOperation::SetTextureParameter,4,0,0},
    {"glMultiTexParameterivEXT",GlOperation::SetTextureParameter,4,0,0},
    {"glMultiTexParameterIivEXT",GlOperation::SetTextureParameter,4,0,0},
    {"glMultiTexParameterIuivEXT",GlOperation::SetTextureParameter,4,0,0},
    {"glGetMultiTexParameterfvEXT",GlOperation::QueryTextureParameter,4,0,0},
    {"glGetMultiTexParameterivEXT",GlOperation::QueryTextureParameter,4,0,0},
    {"glGetMultiTexParameterIivEXT",GlOperation::QueryTextureParameter,4,0,0},
    {"glGetMultiTexParameterIuivEXT",GlOperation::QueryTextureParameter,4,0,0},
    {"glBindTextureUnit",GlOperation::BindTextureUnits,2,0,0},
    {"glBindTextures",GlOperation::BindTextureUnits,3,0,0},
    {"glBindImageTexture",GlOperation::BindImageTexture,7,0,0},
    {"glBindImageTextureEXT",GlOperation::BindImageTexture,7,0,0},
    {"glBindImageTextures",GlOperation::BindImageTextures,3,0,0},
    {"glBindMultiTextureEXT",GlOperation::BindTextureUnits,3,0,0},
    {"glGenSamplers",GlOperation::GenSamplers,2,0,0},
    {"glCreateSamplers",GlOperation::GenSamplers,2,0,0},
    {"glDeleteSamplers",GlOperation::DeleteSamplers,2,0,0},
    {"glBindSampler",GlOperation::BindSampler,2,0,0},
    {"glBindSamplers",GlOperation::BindSamplers,3,0,0},
    {"glIsSampler",GlOperation::IsSampler,1,0,0},
    {"glSamplerParameterf",GlOperation::SetTextureParameter,3,4,0},
    {"glSamplerParameterfv",GlOperation::SetTextureParameter,3,0,0},
    {"glSamplerParameteri",GlOperation::SetTextureParameter,3,0,0},
    {"glSamplerParameteriv",GlOperation::SetTextureParameter,3,0,0},
    {"glSamplerParameterIiv",GlOperation::SetTextureParameter,3,0,0},
    {"glSamplerParameterIuiv",GlOperation::SetTextureParameter,3,0,0},
    {"glGetSamplerParameterfv",GlOperation::QueryTextureParameter,3,0,0},
    {"glGetSamplerParameteriv",GlOperation::QueryTextureParameter,3,0,0},
    {"glGetSamplerParameterIiv",GlOperation::QueryTextureParameter,3,0,0},
    {"glGetSamplerParameterIuiv",GlOperation::QueryTextureParameter,3,0,0},
    {"glTexEnvi",GlOperation::TexEnvi,3,0,0},
    {"glTexEnvf",GlOperation::TexEnvf,3,4,0},
    {"glTexEnviv",GlOperation::TexEnviv,3,0,0},
    {"glTexEnvfv",GlOperation::TexEnvfv,3,0,0},
    {"glGetTexEnviv",GlOperation::GetTexEnviv,3,0,0},
    {"glGetTexEnvfv",GlOperation::GetTexEnvfv,3,0,0},
    {"glPixelStorei",GlOperation::PixelStorei,2,0,0},
    {"glNewList",GlOperation::NewList,2,0,0},
    {"glEndList",GlOperation::EndList,0,0,0},
    {"glGenLists",GlOperation::GenLists,1,0,0},
    {"glDeleteLists",GlOperation::DeleteLists,2,0,0},
    {"glCallList",GlOperation::CallList,1,0,0},
    {"glDrawArrays",GlOperation::DrawArrays,3,0,0},
    {"glDrawElements",GlOperation::DrawElements,4,0,0},
    {"glDrawRangeElements",GlOperation::DrawElements,6,0,0},
    {"glMultiDrawArrays",GlOperation::DrawArrays,4,0,0},
    {"glMultiDrawElements",GlOperation::DrawElements,5,0,0},
    {"glBitmap",GlOperation::Bitmap,7,60,0},
    {"glDrawBuffer",GlOperation::DrawBuffer,1,0,0},
    {"glReadBuffer",GlOperation::ReadBuffer,1,0,0},
    {"glGetError",GlOperation::GetError,0,0,0},
    {"glGetIntegerv",GlOperation::GetIntegerv,2,0,0},
    {"glGetFloatv",GlOperation::GetFloatv,2,0,0},
    {"glGetDoublev",GlOperation::GetDoublev,2,0,0},
    {"glGetBooleanv",GlOperation::GetBooleanv,2,0,0},
    {"glIsEnabled",GlOperation::IsEnabled,1,0,0},
    {"glReadPixels",GlOperation::ReadPixels,7,0,0},
    {"glReadnPixels",GlOperation::ReadPixels,8,0,0},
    {"glHistogram",GlOperation::Histogram,4,0,0},
    {"glMinmax",GlOperation::Minmax,3,0,0},
    {"glResetHistogram",GlOperation::ResetHistogram,1,0,0},
    {"glResetMinmax",GlOperation::ResetMinmax,1,0,0},
    {"glGetHistogram",GlOperation::GetHistogram,5,0,0},
    {"glGetMinmax",GlOperation::GetMinmax,5,0,0},
    {"glGetnHistogram",GlOperation::GetHistogram,6,0,0},
    {"glGetnMinmax",GlOperation::GetMinmax,6,0,0},
    {"glGetHistogramParameterfv",GlOperation::GetHistogramParameter,3,0,0},
    {"glGetHistogramParameteriv",GlOperation::GetHistogramParameter,3,0,0},
    {"glGetHistogramParameterxvOES",GlOperation::GetHistogramParameter,3,0,0},
    {"glGetMinmaxParameterfv",GlOperation::GetMinmaxParameter,3,0,0},
    {"glGetMinmaxParameteriv",GlOperation::GetMinmaxParameter,3,0,0},
    {"glColorTable",GlOperation::ColorTable,6,0,0},
    {"glColorSubTable",GlOperation::ColorSubTable,6,0,0},
    {"glCopyColorTable",GlOperation::CopyColorTable,5,0,0},
    {"glCopyColorSubTable",GlOperation::CopyColorSubTable,5,0,0},
    {"glColorTableParameterfv",GlOperation::SetColorTableParameter,3,0,0},
    {"glColorTableParameteriv",GlOperation::SetColorTableParameter,3,0,0},
    {"glGetColorTableParameterfv",GlOperation::GetColorTableParameter,3,0,0},
    {"glGetColorTableParameteriv",GlOperation::GetColorTableParameter,3,0,0},
    {"glGetColorTable",GlOperation::GetColorTable,4,0,0},
    {"glGetnColorTable",GlOperation::GetColorTable,5,0,0},
    {"glColorTableEXT",GlOperation::TexturePalette,6,0,0},
    {"glGetColorTableEXT",GlOperation::GetTexturePalette,4,0,0},
    {"glGetColorTableParameterivEXT",GlOperation::GetTexturePaletteParameter,3,0,0},
    {"glGetColorTableParameterfvEXT",GlOperation::GetTexturePaletteParameter,3,0,0},
    {"glConvolutionFilter1D",GlOperation::ConvolutionFilter,6,0,0},
    {"glConvolutionFilter2D",GlOperation::ConvolutionFilter,7,0,0},
    {"glSeparableFilter2D",GlOperation::ConvolutionFilter,8,0,0},
    {"glCopyConvolutionFilter1D",GlOperation::CopyConvolutionFilter,5,0,0},
    {"glCopyConvolutionFilter2D",GlOperation::CopyConvolutionFilter,6,0,0},
    {"glConvolutionParameterf",GlOperation::SetConvolutionParameter,3,4,0},
    {"glConvolutionParameterfv",GlOperation::SetConvolutionParameter,3,0,0},
    {"glConvolutionParameteri",GlOperation::SetConvolutionParameter,3,0,0},
    {"glConvolutionParameteriv",GlOperation::SetConvolutionParameter,3,0,0},
    {"glConvolutionParameterxOES",GlOperation::SetConvolutionParameter,3,0,0},
    {"glConvolutionParameterxvOES",GlOperation::SetConvolutionParameter,3,0,0},
    {"glGetConvolutionParameterfv",GlOperation::GetConvolutionParameter,3,0,0},
    {"glGetConvolutionParameteriv",GlOperation::GetConvolutionParameter,3,0,0},
    {"glGetConvolutionParameterxvOES",GlOperation::GetConvolutionParameter,3,0,0},
    {"glGetConvolutionFilter",GlOperation::GetConvolutionFilter,4,0,0},
    {"glGetnConvolutionFilter",GlOperation::GetConvolutionFilter,5,0,0},
    {"glGetSeparableFilter",GlOperation::GetConvolutionFilter,6,0,0},
    {"glGetnSeparableFilter",GlOperation::GetConvolutionFilter,8,0,0},
    {"glGetnMapdv",GlOperation::GetMapdv,4,0,0},
    {"glGetnMapfv",GlOperation::GetMapdv,4,0,0},
    {"glGetnMapiv",GlOperation::GetMapdv,4,0,0},
    {"glGetnPixelMapfv",GlOperation::GetPixelMap,3,0,0},
    {"glGetnPixelMapuiv",GlOperation::GetPixelMap,3,0,0},
    {"glGetnPixelMapusv",GlOperation::GetPixelMap,3,0,0},
    {"glGetnPolygonStipple",GlOperation::GetPolygonStipple,2,0,0},
    {"glFlush",GlOperation::Flush,0,0,0},
    {"glFinish",GlOperation::Finish,0,0,0},
    {"glTranslated",GlOperation::Translatef,3,0,7},
    {"glRotated",GlOperation::Rotatef,4,0,15},
    {"glScaled",GlOperation::Scalef,3,0,7},
    {"glLoadMatrixd",GlOperation::LoadMatrixf,1,0,0},
    {"glMultMatrixd",GlOperation::MultMatrixf,1,0,0},
    {"glLightf",GlOperation::Lightfv,3,4,0},
    {"glLighti",GlOperation::Lightfv,3,0,0},
    {"glLightiv",GlOperation::Lightfv,3,0,0},
    {"glMateriali",GlOperation::Materialfv,3,0,0},
    {"glMaterialiv",GlOperation::Materialfv,3,0,0},
    {"glFogiv",GlOperation::Fogfv,2,0,0},
    {"glLightModelf",GlOperation::LightModelfv,2,2,0},
    {"glLightModeli",GlOperation::LightModelfv,2,0,0},
    {"glLightModelfv",GlOperation::LightModelfv,2,0,0},
    {"glLightModeliv",GlOperation::LightModelfv,2,0,0},
    {"glGetLightfv",GlOperation::GetLightfv,3,0,0},
    {"glGetLightiv",GlOperation::GetLightfv,3,0,0},
    {"glGetMaterialfv",GlOperation::GetMaterialfv,3,0,0},
    {"glGetMaterialiv",GlOperation::GetMaterialfv,3,0,0},
    {"glColorMaterial",GlOperation::ColorMaterial,2,0,0},
    {"glTexParameterfv",GlOperation::TexParameterf,3,0,0},
    {"glTexParameteriv",GlOperation::TexParameteri,3,0,0},
    {"glPixelStoref",GlOperation::PixelStorei,2,2,0},
    {"glClearIndex",GlOperation::ClearIndex,1,1,0},
    {"glIsList",GlOperation::IsList,1,0,0},
    {"glListBase",GlOperation::ListBase,1,0,0},
    {"glCallLists",GlOperation::CallLists,3,0,0},
    {"glCopyTexImage2D",GlOperation::CopyTexImage2D,8,0,0},
    {"glPrioritizeTextures",GlOperation::PrioritizeTextures,3,0,0},
    {"glAreTexturesResident",GlOperation::IsTexture,3,0,0},
};
#undef GL_UNIFORM_VECTOR
#undef GL_UNIFORM_MATRIX
#undef GL_UNIFORM_MATRICES

// 擴充入口的別名：語義與核心入口相同（EXT_framebuffer_object 另接受 EXT_framebuffer_blit 的讀寫目標），服務層一律換成核心名稱處理。
#define GL_ARB_UNIFORM_ALIASES(components) \
    {"glUniform" #components "fARB","glUniform" #components "f"}, \
    {"glUniform" #components "fvARB","glUniform" #components "fv"}, \
    {"glUniform" #components "iARB","glUniform" #components "i"}, \
    {"glUniform" #components "ivARB","glUniform" #components "iv"}
constexpr std::pair<std::string_view,std::string_view> command_aliases[]{
    {"glCreateShaderObjectARB","glCreateShader"},{"glCreateProgramObjectARB","glCreateProgram"},
    {"glAttachObjectARB","glAttachShader"},{"glDetachObjectARB","glDetachShader"},
    {"glShaderSourceARB","glShaderSource"},{"glCompileShaderARB","glCompileShader"},
    {"glLinkProgramARB","glLinkProgram"},{"glUseProgramObjectARB","glUseProgram"},
    {"glValidateProgramARB","glValidateProgram"},{"glGetUniformLocationARB","glGetUniformLocation"},
    GL_ARB_UNIFORM_ALIASES(1),GL_ARB_UNIFORM_ALIASES(2),GL_ARB_UNIFORM_ALIASES(3),GL_ARB_UNIFORM_ALIASES(4),
    {"glUniformMatrix2fvARB","glUniformMatrix2fv"},{"glUniformMatrix3fvARB","glUniformMatrix3fv"},
    {"glUniformMatrix4fvARB","glUniformMatrix4fv"},
    {"glBindAttribLocationARB","glBindAttribLocation"},{"glGetAttribLocationARB","glGetAttribLocation"},
    {"glBindFragDataLocationEXT","glBindFragDataLocation"},{"glGetFragDataLocationEXT","glGetFragDataLocation"},
    {"glBindFragDataLocationIndexedEXT","glBindFragDataLocationIndexed"},{"glGetFragDataIndexEXT","glGetFragDataIndex"},
    {"glGetProgramResourceLocationIndexEXT","glGetProgramResourceLocationIndex"},
    {"glGetShaderSourceARB","glGetShaderSource"},{"glGetAttachedObjectsARB","glGetAttachedShaders"},
    {"glGetActiveUniformARB","glGetActiveUniform"},{"glGetActiveAttribARB","glGetActiveAttrib"},
    {"glGetUniformfvARB","glGetUniformfv"},{"glGetUniformivARB","glGetUniformiv"},
    {"glGenRenderbuffersEXT","glGenRenderbuffers"},{"glBindRenderbufferEXT","glBindRenderbuffer"},{"glDeleteRenderbuffersEXT","glDeleteRenderbuffers"},
    {"glIsRenderbufferEXT","glIsRenderbuffer"},{"glRenderbufferStorageEXT","glRenderbufferStorage"},{"glGetRenderbufferParameterivEXT","glGetRenderbufferParameteriv"},
    {"glGenFramebuffersEXT","glGenFramebuffers"},{"glBindFramebufferEXT","glBindFramebuffer"},{"glDeleteFramebuffersEXT","glDeleteFramebuffers"},
    {"glIsFramebufferEXT","glIsFramebuffer"},{"glCheckFramebufferStatusEXT","glCheckFramebufferStatus"},{"glFramebufferTexture1DEXT","glFramebufferTexture1D"},
    {"glFramebufferTexture2DEXT","glFramebufferTexture2D"},{"glFramebufferTexture3DEXT","glFramebufferTexture3D"},{"glFramebufferRenderbufferEXT","glFramebufferRenderbuffer"},
    {"glFramebufferTextureARB","glFramebufferTexture"},{"glFramebufferTextureEXT","glFramebufferTexture"},
    {"glFramebufferTextureLayerARB","glFramebufferTextureLayer"},{"glFramebufferTextureLayerEXT","glFramebufferTextureLayer"},
    {"glFramebufferTextureFaceEXT","glFramebufferTextureFaceARB"},
    {"glNamedFramebufferTextureEXT","glNamedFramebufferTexture"},{"glNamedFramebufferTextureLayerEXT","glNamedFramebufferTextureLayer"},
    {"glCheckNamedFramebufferStatusEXT","glCheckNamedFramebufferStatus"},
    {"glGetNamedFramebufferAttachmentParameterivEXT","glGetNamedFramebufferAttachmentParameteriv"},
    {"glGetFramebufferAttachmentParameterivEXT","glGetFramebufferAttachmentParameteriv"},{"glGenerateMipmapEXT","glGenerateMipmap"},
    {"glBlitFramebufferEXT","glBlitFramebuffer"},{"glRenderbufferStorageMultisampleEXT","glRenderbufferStorageMultisample"},
    {"glBlendColorEXT","glBlendColor"},{"glBlendEquationEXT","glBlendEquation"},{"glBlendFuncSeparateEXT","glBlendFuncSeparate"},{"glBlendEquationSeparateEXT","glBlendEquationSeparate"},
    {"glColorMaskIndexedEXT","glColorMaski"},{"glEnableIndexedEXT","glEnablei"},
    {"glDisableIndexedEXT","glDisablei"},{"glIsEnabledIndexedEXT","glIsEnabledi"},
    {"glGetBooleanIndexedvEXT","glGetBooleani_v"},{"glGetIntegerIndexedvEXT","glGetIntegeri_v"},
    {"glTransformFeedbackVaryingsEXT","glTransformFeedbackVaryings"},
    {"glGetTransformFeedbackVaryingEXT","glGetTransformFeedbackVarying"},
    {"glBeginTransformFeedbackEXT","glBeginTransformFeedback"},{"glEndTransformFeedbackEXT","glEndTransformFeedback"},
    {"glBindBufferRangeEXT","glBindBufferRange"},{"glBindBufferBaseEXT","glBindBufferBase"},
    {"glViewportArrayvNV","glViewportArrayv"},{"glViewportIndexedfNV","glViewportIndexedf"},
    {"glViewportIndexedfvNV","glViewportIndexedfv"},{"glScissorArrayvNV","glScissorArrayv"},
    {"glScissorIndexedNV","glScissorIndexed"},{"glScissorIndexedvNV","glScissorIndexedv"},
    {"glGetFloati_vNV","glGetFloati_v"},{"glEnableiNV","glEnablei"},{"glDisableiNV","glDisablei"},{"glIsEnablediNV","glIsEnabledi"},
    {"glClearTexImageEXT","glClearTexImage"},{"glClearTexSubImageEXT","glClearTexSubImage"},
    {"glCopyImageSubDataEXT","glCopyImageSubData"},{"glCopyImageSubDataOES","glCopyImageSubData"},
    {"glCopyImageSubDataNV","glCopyImageSubData"},
    {"glBlendFunciARB","glBlendFunci"},{"glBlendFuncSeparateiARB","glBlendFuncSeparatei"},
    {"glBlendEquationiARB","glBlendEquationi"},{"glBlendEquationSeparateiARB","glBlendEquationSeparatei"},
    {"glBlendFuncIndexedAMD","glBlendFunci"},{"glBlendFuncSeparateIndexedAMD","glBlendFuncSeparatei"},
    {"glBlendEquationIndexedAMD","glBlendEquationi"},{"glBlendEquationSeparateIndexedAMD","glBlendEquationSeparatei"},
    {"glGenVertexArraysAPPLE","glGenVertexArrays"},
    {"glDeleteVertexArraysAPPLE","glDeleteVertexArrays"},
    {"glBindVertexArrayAPPLE","glBindVertexArray"},
    {"glIsVertexArrayAPPLE","glIsVertexArray"},
    {"glGenVertexArraysOES","glGenVertexArrays"},
    {"glDeleteVertexArraysOES","glDeleteVertexArrays"},
    {"glBindVertexArrayOES","glBindVertexArray"},
    {"glIsVertexArrayOES","glIsVertexArray"},
    {"glVertexAttribLPointerEXT","glVertexAttribLPointer"},
    {"glGetVertexAttribLdvEXT","glGetVertexAttribLdv"},
    {"glVertexAttribL1dEXT","glVertexAttribL1d"},
    {"glVertexAttribL1dvEXT","glVertexAttribL1dv"},
    {"glVertexAttribL2dEXT","glVertexAttribL2d"},
    {"glVertexAttribL2dvEXT","glVertexAttribL2dv"},
    {"glVertexAttribL3dEXT","glVertexAttribL3d"},
    {"glVertexAttribL3dvEXT","glVertexAttribL3dv"},
    {"glVertexAttribL4dEXT","glVertexAttribL4d"},
    {"glVertexAttribL4dvEXT","glVertexAttribL4dv"},
    {"glVertexAttribDivisorARB","glVertexAttribDivisor"},{"glDrawArraysInstancedARB","glDrawArraysInstanced"},{"glDrawElementsInstancedARB","glDrawElementsInstanced"},
    {"glVertexAttribPointerARB","glVertexAttribPointer"},{"glGetVertexAttribPointervARB","glGetVertexAttribPointerv"},
    {"glVertexAttribIPointerEXT","glVertexAttribIPointer"},
    {"glGetVertexAttribIivEXT","glGetVertexAttribIiv"},{"glGetVertexAttribIuivEXT","glGetVertexAttribIuiv"},
    {"glEnableVertexAttribArrayARB","glEnableVertexAttribArray"},{"glDisableVertexAttribArrayARB","glDisableVertexAttribArray"},
    {"glGetVertexAttribivARB","glGetVertexAttribiv"},{"glGetVertexAttribfvARB","glGetVertexAttribfv"},{"glGetVertexAttribdvARB","glGetVertexAttribdv"},
    {"glCompressedTexImage1DARB","glCompressedTexImage1D"},{"glCompressedTexImage2DARB","glCompressedTexImage2D"},{"glCompressedTexImage3DARB","glCompressedTexImage3D"},
    {"glCompressedTexSubImage1DARB","glCompressedTexSubImage1D"},{"glCompressedTexSubImage2DARB","glCompressedTexSubImage2D"},{"glCompressedTexSubImage3DARB","glCompressedTexSubImage3D"},
    {"glCompressedTexImage3DOES","glCompressedTexImage3D"},{"glCompressedTexSubImage3DOES","glCompressedTexSubImage3D"},
    {"glGetCompressedTexImageARB","glGetCompressedTexImage"},
    {"glTexBufferARB","glTexBuffer"},{"glTexBufferEXT","glTexBuffer"},{"glTexBufferOES","glTexBuffer"},
    {"glTexBufferRangeEXT","glTexBufferRange"},{"glTexBufferRangeOES","glTexBufferRange"},
    {"glGetnTexImageARB","glGetnTexImage"},{"glGetnCompressedTexImageARB","glGetnCompressedTexImage"},
    {"glReadnPixelsARB","glReadnPixels"},{"glReadnPixelsKHR","glReadnPixels"},{"glReadnPixelsEXT","glReadnPixels"},
    {"glHistogramEXT","glHistogram"},{"glMinmaxEXT","glMinmax"},
    {"glResetHistogramEXT","glResetHistogram"},{"glResetMinmaxEXT","glResetMinmax"},
    {"glGetHistogramEXT","glGetHistogram"},{"glGetMinmaxEXT","glGetMinmax"},
    {"glGetnHistogramARB","glGetnHistogram"},{"glGetnMinmaxARB","glGetnMinmax"},
    {"glGetHistogramParameterfvEXT","glGetHistogramParameterfv"},{"glGetHistogramParameterivEXT","glGetHistogramParameteriv"},
    {"glGetMinmaxParameterfvEXT","glGetMinmaxParameterfv"},{"glGetMinmaxParameterivEXT","glGetMinmaxParameteriv"},
    {"glColorTableSGI","glColorTable"},{"glCopyColorTableSGI","glCopyColorTable"},
    {"glColorTableParameterfvSGI","glColorTableParameterfv"},{"glColorTableParameterivSGI","glColorTableParameteriv"},
    {"glGetColorTableParameterfvSGI","glGetColorTableParameterfv"},{"glGetColorTableParameterivSGI","glGetColorTableParameteriv"},
    {"glGetColorTableSGI","glGetColorTable"},{"glGetnColorTableARB","glGetnColorTable"},
    {"glColorSubTableEXT","glColorSubTable"},{"glCopyColorSubTableEXT","glCopyColorSubTable"},
    {"glConvolutionFilter1DEXT","glConvolutionFilter1D"},{"glConvolutionFilter2DEXT","glConvolutionFilter2D"},
    {"glSeparableFilter2DEXT","glSeparableFilter2D"},
    {"glCopyConvolutionFilter1DEXT","glCopyConvolutionFilter1D"},{"glCopyConvolutionFilter2DEXT","glCopyConvolutionFilter2D"},
    {"glConvolutionParameterfEXT","glConvolutionParameterf"},{"glConvolutionParameterfvEXT","glConvolutionParameterfv"},
    {"glConvolutionParameteriEXT","glConvolutionParameteri"},{"glConvolutionParameterivEXT","glConvolutionParameteriv"},
    {"glGetConvolutionParameterfvEXT","glGetConvolutionParameterfv"},{"glGetConvolutionParameterivEXT","glGetConvolutionParameteriv"},
    {"glGetConvolutionFilterEXT","glGetConvolutionFilter"},{"glGetnConvolutionFilterARB","glGetnConvolutionFilter"},
    {"glGetSeparableFilterEXT","glGetSeparableFilter"},{"glGetnSeparableFilterARB","glGetnSeparableFilter"},
    {"glGetnMapdvARB","glGetnMapdv"},{"glGetnMapfvARB","glGetnMapfv"},{"glGetnMapivARB","glGetnMapiv"},
    {"glGetnPixelMapfvARB","glGetnPixelMapfv"},{"glGetnPixelMapuivARB","glGetnPixelMapuiv"},{"glGetnPixelMapusvARB","glGetnPixelMapusv"},
    {"glGetnPolygonStippleARB","glGetnPolygonStipple"},
    {"glGetnUniformfvARB","glGetnUniformfv"},{"glGetnUniformivARB","glGetnUniformiv"},
    {"glGetnUniformuivARB","glGetnUniformuiv"},{"glGetnUniformdvARB","glGetnUniformdv"},
    {"glGetnUniformfvKHR","glGetnUniformfv"},{"glGetnUniformivKHR","glGetnUniformiv"},{"glGetnUniformuivKHR","glGetnUniformuiv"},
    {"glGetnUniformfvEXT","glGetnUniformfv"},{"glGetnUniformivEXT","glGetnUniformiv"},
    {"glGetGraphicsResetStatusARB","glGetGraphicsResetStatus"},
    {"glGetGraphicsResetStatusKHR","glGetGraphicsResetStatus"},{"glGetGraphicsResetStatusEXT","glGetGraphicsResetStatus"},
    {"glSpecializeShaderARB","glSpecializeShader"},
    {"glGetProgramBinaryOES","glGetProgramBinary"},{"glProgramBinaryOES","glProgramBinary"},
    {"glProgramParameteriEXT","glProgramParameteri"},
    {"glGenProgramPipelinesEXT","glGenProgramPipelines"},{"glDeleteProgramPipelinesEXT","glDeleteProgramPipelines"},
    {"glBindProgramPipelineEXT","glBindProgramPipeline"},{"glIsProgramPipelineEXT","glIsProgramPipeline"},
    {"glUseProgramStagesEXT","glUseProgramStages"},{"glActiveShaderProgramEXT","glActiveShaderProgram"},
    {"glCreateShaderProgramvEXT","glCreateShaderProgramv"},{"glGetProgramPipelineivEXT","glGetProgramPipelineiv"},
    {"glGetProgramPipelineInfoLogEXT","glGetProgramPipelineInfoLog"},{"glValidateProgramPipelineEXT","glValidateProgramPipeline"},
    // Qt 的 Windows 動態解析器也會使用 glMemoryBarrierFunc。
    {"glMemoryBarrierEXT","glMemoryBarrier"},{"glMemoryBarrierFunc","glMemoryBarrier"},
    {"glDebugMessageControlARB","glDebugMessageControl"},{"glDebugMessageInsertARB","glDebugMessageInsert"},
    {"glDebugMessageCallbackARB","glDebugMessageCallback"},{"glGetDebugMessageLogARB","glGetDebugMessageLog"},
    {"glDebugMessageControlKHR","glDebugMessageControl"},{"glDebugMessageInsertKHR","glDebugMessageInsert"},
    {"glDebugMessageCallbackKHR","glDebugMessageCallback"},{"glGetDebugMessageLogKHR","glGetDebugMessageLog"},
    {"glPushDebugGroupKHR","glPushDebugGroup"},{"glPopDebugGroupKHR","glPopDebugGroup"},
    {"glObjectLabelKHR","glObjectLabel"},{"glGetObjectLabelKHR","glGetObjectLabel"},
    {"glObjectPtrLabelKHR","glObjectPtrLabel"},{"glGetObjectPtrLabelKHR","glGetObjectPtrLabel"},{"glGetPointervKHR","glGetPointerv"},
    {"glSampleCoverageARB","glSampleCoverage"},
    {"glMinSampleShadingARB","glMinSampleShading"},
    {"glClampColorARB","glClampColor"},
    {"glTextureBarrierNV","glTextureBarrier"},
    {"glGetMultisamplefvNV","glGetMultisamplefv"},{"glSampleMaskIndexedNV","glSampleMaski"},
    {"glDrawRangeElementsEXT","glDrawRangeElements"},{"glMultiDrawArraysEXT","glMultiDrawArrays"},{"glMultiDrawElementsEXT","glMultiDrawElements"},
    {"glDrawElementsBaseVertexEXT","glDrawElementsBaseVertex"},{"glDrawElementsBaseVertexOES","glDrawElementsBaseVertex"},
    {"glDrawRangeElementsBaseVertexEXT","glDrawRangeElementsBaseVertex"},{"glDrawRangeElementsBaseVertexOES","glDrawRangeElementsBaseVertex"},
    {"glDrawElementsInstancedBaseVertexEXT","glDrawElementsInstancedBaseVertex"},{"glDrawElementsInstancedBaseVertexOES","glDrawElementsInstancedBaseVertex"},
    {"glMultiDrawElementsBaseVertexEXT","glMultiDrawElementsBaseVertex"},
    {"glDrawArraysInstancedBaseInstanceEXT","glDrawArraysInstancedBaseInstance"},
    {"glDrawElementsInstancedBaseInstanceEXT","glDrawElementsInstancedBaseInstance"},
    {"glDrawElementsInstancedBaseVertexBaseInstanceEXT","glDrawElementsInstancedBaseVertexBaseInstance"},
    {"glMultiDrawArraysIndirectAMD","glMultiDrawArraysIndirect"},{"glMultiDrawElementsIndirectAMD","glMultiDrawElementsIndirect"},
    {"glMultiDrawArraysIndirectEXT","glMultiDrawArraysIndirect"},{"glMultiDrawElementsIndirectEXT","glMultiDrawElementsIndirect"},
    {"glMultiDrawArraysIndirectCountARB","glMultiDrawArraysIndirectCount"},{"glMultiDrawElementsIndirectCountARB","glMultiDrawElementsIndirectCount"},
    {"glPrimitiveRestartIndexNV","glPrimitiveRestartIndex"},
    {"glLoadTransposeMatrixfARB","glLoadTransposeMatrixf"},{"glLoadTransposeMatrixdARB","glLoadTransposeMatrixd"},
    {"glMultTransposeMatrixfARB","glMultTransposeMatrixf"},{"glMultTransposeMatrixdARB","glMultTransposeMatrixd"},
    {"glGenBuffersARB","glGenBuffers"},{"glBindBufferARB","glBindBuffer"},{"glDeleteBuffersARB","glDeleteBuffers"},
    {"glIsBufferARB","glIsBuffer"},{"glBufferDataARB","glBufferData"},{"glBufferSubDataARB","glBufferSubData"},
    {"glGetBufferSubDataARB","glGetBufferSubData"},{"glGetBufferParameterivARB","glGetBufferParameteriv"},
    {"glMapBufferARB","glMapBuffer"},{"glUnmapBufferARB","glUnmapBuffer"},{"glGetBufferPointervARB","glGetBufferPointerv"},
    {"glMapBufferRangeEXT","glMapBufferRange"},{"glFlushMappedBufferRangeEXT","glFlushMappedBufferRange"},
    {"glGenQueriesARB","glGenQueries"},{"glDeleteQueriesARB","glDeleteQueries"},{"glIsQueryARB","glIsQuery"},
    {"glBeginQueryARB","glBeginQuery"},{"glEndQueryARB","glEndQuery"},{"glGetQueryivARB","glGetQueryiv"},
    {"glGetQueryObjectivARB","glGetQueryObjectiv"},{"glGetQueryObjectuivARB","glGetQueryObjectuiv"},
    {"glGetQueryObjecti64vEXT","glGetQueryObjecti64v"},{"glGetQueryObjectui64vEXT","glGetQueryObjectui64v"},
    {"glBeginConditionalRenderNV","glBeginConditionalRender"},{"glEndConditionalRenderNV","glEndConditionalRender"},
    {"glEndConditionalRenderNVX","glEndConditionalRender"},
    {"glPointParameterfARB","glPointParameterf"},{"glPointParameterfvARB","glPointParameterfv"},
    {"glPointParameterfEXT","glPointParameterf"},{"glPointParameterfvEXT","glPointParameterfv"},
    {"glPointParameterfSGIS","glPointParameterf"},{"glPointParameterfvSGIS","glPointParameterfv"},
    {"glPointParameteriNV","glPointParameteri"},{"glPointParameterivNV","glPointParameteriv"},
    {"glTexImage3DEXT","glTexImage3D"},{"glTexSubImage3DEXT","glTexSubImage3D"},{"glCopyTexSubImage3DEXT","glCopyTexSubImage3D"},
    {"glTexImage3DOES","glTexImage3D"},{"glTexSubImage3DOES","glTexSubImage3D"},
    {"glTexStorage1DEXT","glTexStorage1D"},{"glTexStorage2DEXT","glTexStorage2D"},{"glTexStorage3DEXT","glTexStorage3D"},
    {"glTextureViewEXT","glTextureView"},{"glTextureViewOES","glTextureView"},
    {"glClipControlEXT","glClipControl"},
    {"glProvokingVertexEXT","glProvokingVertex"},
    {"glTexParameterIivEXT","glTexParameterIiv"},
    {"glTexParameterIuivEXT","glTexParameterIuiv"},
    {"glGetTexParameterIivEXT","glGetTexParameterIiv"},
    {"glGetTexParameterIuivEXT","glGetTexParameterIuiv"},
    {"glSamplerParameterIivEXT","glSamplerParameterIiv"},{"glSamplerParameterIivOES","glSamplerParameterIiv"},
    {"glSamplerParameterIuivEXT","glSamplerParameterIuiv"},{"glSamplerParameterIuivOES","glSamplerParameterIuiv"},
    {"glGetSamplerParameterIivEXT","glGetSamplerParameterIiv"},{"glGetSamplerParameterIivOES","glGetSamplerParameterIiv"},
    {"glGetSamplerParameterIuivEXT","glGetSamplerParameterIuiv"},{"glGetSamplerParameterIuivOES","glGetSamplerParameterIuiv"},
    {"glActiveTextureARB","glActiveTexture"},{"glClientActiveTextureARB","glClientActiveTexture"},
};
#undef GL_ARB_UNIFORM_ALIASES
std::string_view canonical_command(std::string_view name){
    for(const auto& [alias,core]:command_aliases)if(alias==name)return core;
    if(name=="glFogCoordPointerEXT" || name=="glSecondaryColorPointerEXT")return name.substr(0,name.size()-3);
    return name;
}
const Command* find_command(std::string_view name){
    static const auto index=[](){std::unordered_map<std::string_view,const Command*> result;result.reserve(std::size(commands));for(const auto& command:commands)result.emplace(command.name,&command);return result;}();
    const auto it=index.find(canonical_command(name));return it==index.end()?nullptr:it->second;
}
constexpr std::uint32_t invalid_enum=0x500,invalid_value=0x501,invalid_operation=0x502,out_of_memory=0x505;
constexpr unsigned wgl_incompatible_device_contexts=0x2054;
unsigned gl_reset_strategy(NativeOpenGlContext& native){
    const auto* reset=native.reset_state();
    return reset?reset->strategy():gl_no_reset_notification;
}
constexpr std::size_t transfer_limit=256U*1024U*1024U;
void error(OpenGlContext& c,std::uint32_t e){
    if(!c.error)c.error=e;
    if(auto* debug=c.native->debug_state();debug && debug->enabled && !debug->service_error)debug->service_error=e;
}
constexpr unsigned gl_debug_wildcard=0x1100,gl_debug_output=0x92e0,gl_debug_synchronous=0x8242;
constexpr unsigned gl_debug_message_limit=1024,gl_debug_log_limit=64,gl_debug_group_limit=64,gl_debug_label_limit=256;
bool gl_debug_message_enabled(const OpenGlDebugState& state,const OpenGlDebugMessage& message){
    if(!state.enabled)return false;
    const auto match=[](unsigned value,unsigned filter){return filter==gl_debug_wildcard || filter==value;};
    if(const auto& rules=state.groups.back().rules)for(auto i=rules->rbegin();i!=rules->rend();++i){
        if(match(message.source,i->source) && match(message.type,i->type) &&
           match(message.severity,i->severity) && (!i->id || *i->id==message.id))return i->enabled;
    }
    return message.severity!=0x9148; // LOW 預設停用。
}
std::string gl_debug_error_text(unsigned status,std::string_view command){
    std::string_view name="GL_ERROR";
    switch(status){
    case 0x500:name="GL_INVALID_ENUM";break;
    case 0x501:name="GL_INVALID_VALUE";break;
    case 0x502:name="GL_INVALID_OPERATION";break;
    case 0x503:name="GL_STACK_OVERFLOW";break;
    case 0x504:name="GL_STACK_UNDERFLOW";break;
    case 0x505:name="GL_OUT_OF_MEMORY";break;
    case 0x506:name="GL_INVALID_FRAMEBUFFER_OPERATION";break;
    }
    auto text=std::string(name)+" in ";
    text.append(command.substr(0,63-text.size()));
    return text;
}
std::string context_diagnostics(std::uint64_t handle,const OpenGlContext& c){
    const auto info=c.native->info();std::ostringstream stream;
    stream<<"opengl_context=0x"<<std::hex<<handle<<std::dec<<" accelerated="<<info.accelerated<<" renderer="<<info.renderer<<" vendor="<<info.vendor<<" version="<<info.version<<" calls="<<c.calls<<" draws="<<c.draws<<" frames="<<c.frames<<'\n';
    stream<<c.native->statistics();
    if(const auto* directory=std::getenv("X64ARM_GL_CAPTURE_DIR");directory&&*directory&&!c.beginning&&c.draws){try{stream<<c.native->capture(std::filesystem::path(directory)/("context-"+std::to_string(handle)+"-frame-"+std::to_string(c.frames)+".png"));}catch(const std::exception& e){stream<<"opengl_capture_error="<<e.what()<<'\n';}}
    return stream.str();
}
std::uint32_t type_size(std::uint32_t type){switch(type){case 0x1400:case 0x1401:return 1;case 0x1402:case 0x1403:case 0x140b:return 2;case 0x1404:case 0x1405:case 0x1406:return 4;case 0x140a:return 8;default:return 0;}}
// GL 純量型別的原始位元轉成數值；整數色彩與法向量另依 gl_normalized 正規化（無號 c/(2^b-1)，有號 max(c/(2^(b-1)-1),-1)）。
double gl_component(std::uint32_t type,std::uint64_t raw){
    switch(type){case 0x1400:return std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(raw));case 0x1401:return static_cast<std::uint8_t>(raw);
    case 0x1402:return std::bit_cast<std::int16_t>(static_cast<std::uint16_t>(raw));case 0x1403:return static_cast<std::uint16_t>(raw);
    case 0x1404:return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(raw));case 0x1405:return static_cast<std::uint32_t>(raw);
    case 0x1406:return std::bit_cast<float>(static_cast<std::uint32_t>(raw));case 0x140a:return std::bit_cast<double>(raw);default:return 0;}
}
double gl_normalized(std::uint32_t type,double value){
    switch(type){case 0x1400:return std::max(-1.0,value/127.);case 0x1401:return value/255.;case 0x1402:return std::max(-1.0,value/32767.);
    case 0x1403:return value/65535.;case 0x1404:return std::max(-1.0,value/2147483647.);case 0x1405:return value/4294967295.;default:return value;}
}
constexpr std::int32_t gl_bgra_array_size=0x80e1;
unsigned gl_fixed_array_element_bytes(const OpenGlArray& array){
    if(gl_vertex_2101010(array.type))return sizeof(std::uint32_t);
    return type_size(array.type)*(array.size==gl_bgra_array_size?4U:static_cast<unsigned>(array.size));
}
unsigned gl_fixed_array_components(unsigned index,std::int32_t size){
    if(size!=gl_bgra_array_size)return static_cast<unsigned>(size);
    return index==gl_secondary_color_array?3U:4U;
}
bool gl_fixed_array_normalized(unsigned index){
    return index==1 || index==2 || index==gl_secondary_color_array;
}
std::array<double,4> gl_fixed_array_values(unsigned index,const OpenGlArray& array,std::span<const std::uint8_t> bytes){
    const bool packed=gl_vertex_2101010(array.type),bgra=array.size==gl_bgra_array_size;
    const auto count=gl_fixed_array_components(index,array.size),unit=type_size(array.type);
    std::array<double,4> values{0,0,0,1};
    if(packed){
        std::uint32_t word;
        std::memcpy(&word,bytes.data(),sizeof(word));
        values=gl_unpack_vertex_2101010(word,array.type,count,gl_fixed_array_normalized(index));
    }else for(unsigned j=0;j<count;++j){
        std::uint64_t raw=0;
        for(unsigned k=0;k<unit;++k)raw|=std::uint64_t{bytes[j*unit+k]}<<(8*k);
        const auto value=gl_component(array.type,raw);
        values[j]=index==gl_secondary_color_array?gl_legacy_normalized_attribute(array.type,value):
                  gl_fixed_array_normalized(index)?gl_normalized(array.type,value):value;
    }
    if(bgra)std::swap(values[0],values[2]);
    return values;
}
// 以整數回傳的色彩把 [-1,1] 線性對應到整數全範圍，其他值四捨五入。
std::int32_t gl_integer(double value,bool color){
    const auto scaled=std::round(color?value*2147483647.:value);return static_cast<std::int32_t>(std::clamp(scaled,-2147483648.,2147483647.));
}
// 各固定管線參數的分量數；0 表示不是該命令的有效 pname。
unsigned light_values(std::uint32_t p){return p==0x1204?3:p>=0x1205&&p<=0x1209?1:p>=0x1200&&p<=0x1203?4:0;}
unsigned material_values(std::uint32_t p){return p==0x1601?1:p==0x1603?3:p==0x1200||p==0x1201||p==0x1202||p==0x1600||p==0x1602?4:0;}
unsigned fog_values(std::uint32_t p){return p==0xb66?4:((p>=0xb61&&p<=0xb65) || p==0x8450)?1:0;}
unsigned light_model_values(std::uint32_t p){return p==0xb53?4:p==0xb51||p==0xb52||p==0x81f8?1:0;}
bool color_parameter(std::uint32_t p){return (p>=0x1200&&p<=0x1202) || p==0x1600 || p==0x1602 || p==0xb66 || p==0xb53 || p==0x1004;}
// 立即模式屬性的型別變體（glVertex2s、glColor3bv、glTexCoord4d、glRasterPos3iv、glRectsv…）：
// 名稱解析成屬性、分量數、型別與是否以指標傳入，統一換成雙精度向量交給後端；已有專用 float 操作的名稱不在此表。
enum class GlAttribute:std::uint8_t{Vertex,Color,Normal,TexCoord,RasterPos,WindowPos,Index,EdgeFlag,Rect,Generic,FogCoord,SecondaryColor,MultiTexCoord,GenericInteger};
constexpr unsigned gl_attribute_prefix(GlAttribute attribute){
    return attribute==GlAttribute::Generic || attribute==GlAttribute::GenericInteger || attribute==GlAttribute::MultiTexCoord?1U:0U;
}
struct GlVariant{GlAttribute attribute;unsigned count;std::uint32_t type;bool vector;bool normalized{};bool packed{};};
const std::map<std::string,GlVariant,std::less<>>& variants(){
    static const auto table=[]{
        std::map<std::string,GlVariant,std::less<>> result;
        struct Suffix{std::string_view name;std::uint32_t type;};
        constexpr Suffix all[]{{"b",0x1400},{"ub",0x1401},{"s",0x1402},{"us",0x1403},{"i",0x1404},{"ui",0x1405},{"f",0x1406},{"d",0x140a}};
        struct Family{std::string_view name;GlAttribute attribute;std::string_view counts;std::string_view types;};
        // types 以空白分隔可用的型別尾碼；counts 為空表示名稱不含分量數。
        constexpr Family families[]{{"glVertex",GlAttribute::Vertex,"234","s i f d"},{"glColor",GlAttribute::Color,"34","b ub s us i ui f d"},
            {"glNormal",GlAttribute::Normal,"3","b s i f d"},{"glTexCoord",GlAttribute::TexCoord,"1234","s i f d"},{"glRasterPos",GlAttribute::RasterPos,"234","s i f d"},
            {"glMultiTexCoord",GlAttribute::MultiTexCoord,"1234","s i f d"},
            {"glWindowPos",GlAttribute::WindowPos,"234","s i f d"},
            {"glFogCoord",GlAttribute::FogCoord,"","f d"},{"glSecondaryColor",GlAttribute::SecondaryColor,"3","b ub s us i ui f d"},
            {"glIndex",GlAttribute::Index,"","s i f d ub"},{"glRect",GlAttribute::Rect,"","s i f d"}};
        const auto add=[&](std::string name,GlVariant variant){if(!find_command(name))result.emplace(std::move(name),variant);};
        for(const auto& family:families)for(const auto& suffix:all){
            bool listed=false;for(std::size_t at=0;at<family.types.size();){const auto end=std::min(family.types.find(' ',at),family.types.size());if(family.types.substr(at,end-at)==suffix.name)listed=true;at=end+1;}
            if(!listed)continue;
            const std::string counts=family.counts.empty()?std::string(1,'\0'):std::string(family.counts);
            for(const char count:counts)for(const bool vector:{false,true}){
                std::string name(family.name);if(count)name+=count;name+=suffix.name;if(vector)name+='v';
                const unsigned components=family.attribute==GlAttribute::Rect?4U:count?static_cast<unsigned>(count-'0'):1U;
                const GlVariant variant{family.attribute,components,suffix.type,vector};
                if(family.attribute==GlAttribute::WindowPos){
                    if(components<4){add(name,variant);add(name+"ARB",variant);}
                    add(name+"MESA",variant);
                }else{
                    if(family.attribute==GlAttribute::MultiTexCoord)add(name+"ARB",variant);
                    if(family.attribute==GlAttribute::FogCoord || family.attribute==GlAttribute::SecondaryColor)
                        add(name+"EXT",variant);
                    add(std::move(name),variant);
                }
            }
        }
        add("glEdgeFlag",{GlAttribute::EdgeFlag,1,0x1401,false});add("glEdgeFlagv",{GlAttribute::EdgeFlag,1,0x1401,true});
        for(const auto& family:families)switch(family.attribute){
        case GlAttribute::Vertex:case GlAttribute::Color:case GlAttribute::Normal:
        case GlAttribute::TexCoord:case GlAttribute::MultiTexCoord:case GlAttribute::SecondaryColor:
            for(const char count:family.counts)for(const bool vector:{false,true}){
                std::string name(family.name);name+='P';name+=count;name+=vector?"uiv":"ui";
                add(std::move(name),{family.attribute,static_cast<unsigned>(count-'0'),0,vector,false,true});
            }
            break;
        default:break;
        }
        const auto add_generic=[&](unsigned count,const Suffix& suffix,bool vector,bool normalized){
            auto name="glVertexAttrib"+std::to_string(count);
            if(normalized)name+='N';
            name+=suffix.name;
            if(vector)name+='v';
            const GlVariant variant{GlAttribute::Generic,count,suffix.type,vector,normalized};
            result.emplace(name,variant);
            result.emplace(name+"ARB",variant);
        };
        const auto add_integer=[&](unsigned count,const Suffix& suffix,bool vector){
            auto name="glVertexAttribI"+std::to_string(count);
            name+=suffix.name;
            if(vector)name+='v';
            const GlVariant variant{GlAttribute::GenericInteger,count,suffix.type,vector};
            result.emplace(name,variant);
            result.emplace(name+"EXT",variant);
        };
        for(const auto& suffix:all){
            if(suffix.type==0x1402 || suffix.type==0x1406 || suffix.type==0x140a){
                for(unsigned count=1;count<=4;++count){
                    add_generic(count,suffix,false,false);
                    add_generic(count,suffix,true,false);
                }
            }else{
                add_generic(4,suffix,true,false);
            }
            if(suffix.type<=0x1405)add_generic(4,suffix,true,true);
            if(suffix.type==0x1401)add_generic(4,suffix,false,true);
            if(suffix.type==0x1404 || suffix.type==0x1405){
                for(unsigned count=1;count<=4;++count){
                    add_integer(count,suffix,false);
                    add_integer(count,suffix,true);
                }
            }else if(suffix.type<=0x1403)add_integer(4,suffix,true);
        }
        return result;
    }();
    return table;
}
const GlVariant* find_variant(std::string_view name){const auto& table=variants();const auto it=table.find(name);return it==table.end()?nullptr:&it->second;}
std::vector<std::uint8_t> read_bytes(GuestMemory& memory,std::uint64_t address,std::uint64_t length){
    if(length>transfer_limit)throw HostCallFault("OpenGL 資料超過傳輸上限");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));if(length)memory.read(GuestAddress{address},bytes);return bytes;
}
void read_reusable(GuestMemory& memory,std::uint64_t address,std::uint64_t length,std::vector<std::uint8_t>& bytes){
    if(length>transfer_limit)throw HostCallFault("OpenGL 資料超過傳輸上限");
    bytes.resize(static_cast<std::size_t>(length));if(length)memory.read(GuestAddress{address},bytes);
}
unsigned query_size(std::uint32_t p){
    if(gl_hint_index(p)<gl_hint_targets.size())return 1;
    if(const auto count=gl_patch_level_components(p))return count;
    if(p==gl_patch_vertices || p==gl_max_patch_vertices || p==gl_max_tess_gen_level)return 1;
    if(p==gl_primitive_restart || p==gl_primitive_restart_index || p==gl_primitive_restart_fixed ||
       p==gl_primitive_restart_nv || p==gl_primitive_restart_index_nv || p==gl_primitive_restart_for_patches_supported)return 1;
    if(p==0x8e28 || p==0x9111 || p==gl_clip_origin || p==gl_clip_depth_mode ||
       p==gl_quads_follow_provoking_vertex || p==gl_provoking_vertex)return 1;
    if(p==0x88fc || (p>=0x8825 && p<0x8825+gl_draw_buffer_count))return 1;
    if(p>=0x4000 && p<=0x4007)return 1;
    if(p==0xd80 || gl_map_components(p))return 1;
    if(p==0xdd0 || p==0xdd3)return 2; // MAP1_GRID_DOMAIN、MAP2_GRID_SEGMENTS
    if(p==0xdd1)return 1;if(p==0xdd2)return 4; // MAP1_GRID_SEGMENTS、MAP2_GRID_DOMAIN
    if(p>=0xc60 && p<=0xc63)return 1; // GL_TEXTURE_GEN_S～Q
    if(p==0xb26)return 1; // GL_LINE_STIPPLE_REPEAT
    if((p>=0xd10 && p<=0xd1f) || (p>=0xcb0 && p<=0xcb9))return 1; // GL_MAP_COLOR～GL_DEPTH_BIAS 與 GL_PIXEL_MAP_*_SIZE
    if(p==0xd70 || p==0xdf1 || p==0xdf2 || p==0xdf4)return 1; // NAME_STACK_DEPTH、FEEDBACK_BUFFER_SIZE／TYPE、SELECTION_BUFFER_SIZE
    switch(p){case 0xba6:case 0xba7:case 0xba8:case 0x84e3:case 0x84e4:case 0x84e5:
    case gl_color_matrix:case gl_transpose_color_matrix:return 16;
    case 0xb00:case 0xb03:case 0xb04:case 0xb06:case 0xb07:case 0xba2:case 0xc10:case 0xc22:case 0xc23:case 0xb53:case 0xb66:case 0xb80:case 0x8005:
    case 0x8459:case 0x845f:return 4;
    case 0xb02:case 0x8129:return 3;
    case 0xb12:case 0xb22:case 0xb40:case 0xb70:case 0xd3a:case 0x846d:case 0x846e:case gl_viewport_bounds_range:return 2;
    default:break;}
    // 只對已知 scalar query 提供儲存空間，避免驅動寫出未知長度。
    switch(p){
    case 0x8450:case 0x8453:case 0x8458:
    case 0x8126:case 0x8127:case 0x8128:case 0x8861:case 0x8863:case 0x8ca0:
    case 0xd16:case 0xd17:case 0x8038:case 0x2a00:case 0x8037:case 0x2a01:case 0x2a02:
    case 0xb01:case 0xb05:case 0xb08:case 0xb09:case 0x81f8:case 0xb10:case 0xb11:case 0xb13:case 0xb20:case 0xb21:case 0xb23:case 0xb24:case 0xb25:case 0xb30:case 0xb31:case 0xb32:
    case 0xb41:case 0xb42:case 0xb43:case 0xb44:case 0xb45:case 0xb46:case 0xb50:case 0xb51:case 0xb52:case 0xb54:case 0xb55:case 0xb56:case 0xb57:
    case 0xb60:case 0xb61:case 0xb62:case 0xb63:case 0xb64:case 0xb65:case 0xb71:case 0xb72:case 0xb73:case 0xb74:case 0xb90:case 0xb91:case 0xb92:case 0xb93:case 0xb94:case 0xb95:case 0xb96:case 0xb97:case 0xb98:
    case 0x8800:case 0x8801:case 0x8802:case 0x8803:case 0x8910:case 0x8911:case 0x8ca3:case 0x8ca4:case 0x8ca5:
    case 0x80e8:case 0x80e9:case 0x86a2:case 0x88ed:case 0x88ef:
    case gl_texture_buffer:case 0x8c2b:case 0x8c2c:case 0x919f:
    case gl_draw_indirect_buffer_binding:case gl_parameter_buffer_binding:
    case gl_shader_storage_buffer_binding:case 0x90d6:case 0x90d7:case 0x90d8:case 0x90d9:
    case 0x90da:case 0x90db:case 0x90dc:case 0x90dd:case 0x90de:case 0x90df:case 0x8f39:
    case 0x8f38:case 0x906d:case 0x90ca:case 0x90cb:case 0x90cc:case 0x90cd:case 0x90ce:case 0x90cf:
    case gl_dispatch_indirect_buffer_binding:case 0x90eb:case 0x91bb:case 0x91bc:case 0x91bd:
    case 0x8262:case 0x8263:case 0x8264:case 0x8265:case 0x8266:
    case gl_atomic_counter_buffer_binding:
    case gl_feedback_binding:case gl_feedback_paused:case gl_feedback_active:case gl_feedback_object_binding:case gl_rasterizer_discard:
    case 0x8c80:case 0x8c8a:case 0x8c8b:case 0x8e70:case 0x8e71:
    case 0x92cc:case 0x92cd:case 0x92ce:case 0x92cf:case 0x92d0:case 0x92d1:
    case 0x92d2:case 0x92d3:case 0x92d4:case 0x92d5:case 0x92d6:case 0x92d7:case 0x92d8:case 0x92dc:
    case 0x8de7:case 0x8de8:
    case 0x809d:case 0x809e:case 0x809f:case 0x80a0:case 0x80aa:case 0x80ab:case gl_sample_mask:case gl_max_sample_mask_words:
    case gl_sample_shading:case gl_min_sample_shading_value:case gl_histogram:case gl_minmax:
    case gl_color_table:case gl_color_table+1:case gl_color_table+2:case gl_shared_texture_palette:
    case gl_color_matrix_depth:case gl_max_color_matrix_depth:
    case gl_post_matrix_scale:case gl_post_matrix_scale+1:case gl_post_matrix_scale+2:case gl_post_matrix_scale+3:
    case gl_post_matrix_bias:case gl_post_matrix_bias+1:case gl_post_matrix_bias+2:case gl_post_matrix_bias+3:
    case gl_convolution_1d:case gl_convolution_2d:case gl_separable_2d:
    case gl_post_convolution_scale:case gl_post_convolution_scale+1:case gl_post_convolution_scale+2:case gl_post_convolution_scale+3:
    case gl_post_convolution_bias:case gl_post_convolution_bias+1:case gl_post_convolution_bias+2:case gl_post_convolution_bias+3:
    case gl_rgba_float_mode:case gl_clamp_vertex_color:case gl_clamp_fragment_color:case gl_clamp_read_color:
    case 0x88ff:case 0x9104:case 0x9105:case 0x910e:case 0x910f:case 0x9110:
    case 0xba0:case 0xba1:case 0xba3:case 0xba4:case 0xba5:case 0xbc0:case 0xbc1:case 0xbc2:case 0xbd0:case 0xbe0:case 0xbe1:case 0xbe2:case 0xbf0:case 0xbf1:case 0xbf2:
    case 0xc00:case 0xc01:case 0xc02:case 0xc11:case 0xc20:case 0xc21:case 0xc30:case 0xc31:case 0xc32:case 0xc33:case 0xc40:
    case 0xcf0:case 0xcf1:case 0xcf2:case 0xcf3:case 0xcf4:case 0xcf5:case 0xd00:case 0xd01:case 0xd02:case 0xd03:case 0xd04:case 0xd05:
    case 0x806a:case 0x806b:case 0x806c:case 0x806d:case 0x806e:case 0x806f:case 0x8073:case 0x8514:case 0x851c:
    case 0x8c1c:case 0x8c1d:case 0x900a:
    case 0xd30:case 0xd31:case 0xd32:case 0xd33:case 0xd34:case 0xd35:case 0xd36:case 0xd37:case 0xd38:case 0xd39:case 0xd3b:case 0xd50:case 0xd51:case 0xd52:case 0xd53:case 0xd54:case 0xd55:case 0xd56:case 0xd57:case 0xd58:case 0xd59:case 0xd5a:case 0xd5b:
    case 0x8a2b:case 0x8a2c:case 0x8a2d:case 0x8a2e:case 0x8a2f:case 0x8a30:case 0x8a31:case 0x8a32:case 0x8a33:case 0x8a34:
    case 0x8b49:case 0x8b4a:case 0x8ddf:
    case 0x82d9:case 0x82da:case 0x82e5:case 0x85b5:case 0x8f36:case 0x8f37:case 0x8a28:case 0x8642:case 0x8643:
    case 0x8df8:case 0x8df9:case 0x8dfa:case 0x826e:case 0x87fe:case 0x87ff:case gl_num_spir_v_extensions:
    case gl_max_framebuffer_width:case gl_max_framebuffer_height:case gl_max_framebuffer_layers:case gl_max_framebuffer_samples:
    case gl_max_viewports:case gl_viewport_subpixel_bits:case gl_layer_provoking_vertex:case gl_viewport_provoking_vertex:
    case gl_rb_mode_count_nv:case gl_rb_mode_count_amd:case gl_rb_max_color_samples_amd:
    case gl_rb_max_storage_samples_amd:case gl_rb_max_depth_samples_amd:
    case gl_sampler_binding:case 0x84ff:case 0x8b4d:case 0x8871:case 0x8872:case 0x8b4c:case 0x8869:case 0x8cdf:case 0x8824:case 0x8b8d:case 0x825a:case 0x8894:case 0x8895:case 0x84e0:case 0x84e1:case 0x84e2:case 0x821b:case 0x821c:case 0x821d:
    // framebuffer 物件與混色常數的查詢：MAX_SAMPLES、MAX_RENDERBUFFER_SIZE、RENDERBUFFER／DRAW／READ_FRAMEBUFFER_BINDING、SAMPLE_BUFFERS、SAMPLES、BLEND_EQUATION_RGB／ALPHA、BLEND_DST／SRC_RGB／ALPHA。
    case 0x8d57:case 0x84e8:case 0x8ca7:case 0x8ca6:case 0x8caa:case 0x80a9:case 0x80a8:case 0x8009:case 0x883d:case 0x80c8:case 0x80c9:case 0x80ca:case 0x80cb:
    case 0xde0:case 0xde1:case 0x8068:case 0x8069:case 0x8074:case 0x8075:case 0x8076:case 0x8078:case 0x8086:case 0x8087:case 0x8088:case 0x808a:case 0x808b:case 0x808c:case 0x808d:case 0x808e:case 0x808f:case 0x8090:case 0x8091:case 0x8092:case 0x8093:return 1;
    default:return 0;}
}
unsigned packed_pixel_word_size(std::uint32_t type){
    switch(type){
    case 0x8032:case 0x8362:return 1;
    case 0x8033:case 0x8034:case 0x8363:case 0x8364:case 0x8365:case 0x8366:return 2;
    case 0x8035:case 0x8036:case 0x8367:case 0x8368:case 0x8c3b:return 4;
    default:return 0;
    }
}
unsigned pixel_pack_alignment(std::uint32_t type){
    if(gl_depth_stencil_pixel_bytes(type))return 4;
    return std::max({1U,type_size(type),packed_pixel_word_size(type)});
}
std::optional<std::size_t> pixel_bytes(const OpenGlClientState& client,std::int32_t width,std::int32_t height,std::uint32_t format,std::uint32_t type,bool pack,std::optional<std::int32_t> depth={},std::size_t limit=transfer_limit){
    if(gl_depth_stencil_pixel_error(format,type))return std::nullopt;
    if(width<0 || height<0 || (depth && *depth<0))return std::nullopt;if(!width || !height || (depth && !*depth))return 0;
    unsigned channels=0;switch(format){
    case 0x1900:case 0x1901:case 0x1902:case 0x1903:case 0x1904:case 0x1905:case 0x1906:case 0x1909:
    case 0x8d94:case 0x8d95:case 0x8d96:case 0x8d97:channels=1;break;
    case 0x190a:case 0x8227:case 0x8228:case gl_depth_stencil_format:channels=2;break;
    case 0x1907:case 0x80e0:case 0x8d98:case 0x8d9a:channels=3;break;
    case 0x1908:case 0x8000:case 0x80e1:case 0x8d99:case 0x8d9b:channels=4;break;
    default:return std::nullopt;}
    const auto base=pack?0xd00U:0xcf0U;const auto value=[&](unsigned index){const auto it=client.pixel_store.find(base+index);return it==client.pixel_store.end()?0:it->second;};
    const auto alignment=value(5);if(alignment!=1&&alignment!=2&&alignment!=4&&alignment!=8)return std::nullopt;
    const auto row=static_cast<std::uint64_t>(value(2)?value(2):width),skip_rows=static_cast<std::uint64_t>(value(3)),skip_pixels=static_cast<std::uint64_t>(value(4));
    const auto unit=type_size(type);std::uint64_t bits=0;
    if(format==gl_depth_stencil_format)bits=gl_depth_stencil_pixel_bytes(type)*8U;
    else if(type==0x1a00){if(channels!=1)return std::nullopt;bits=1;}
    else if(unit)bits=unit*channels*8U;
    else{
        const auto packed=packed_pixel_word_size(type);
        if(!packed || (packed==1 && channels!=3) || (type==0x8c3b && format!=0x1907))return std::nullopt;
        bits=packed*8U;
    }
    const auto align=static_cast<std::uint64_t>(alignment);const auto stride=((row*bits+7)/8+align-1)/align*align;
    auto last_row=skip_rows+static_cast<std::uint64_t>(height)-1;
    if(depth){
        const auto parameter=[&](unsigned pname){const auto it=client.pixel_store.find(pname);return it==client.pixel_store.end()?0U:static_cast<unsigned>(it->second);};
        const auto image_height=parameter(pack?0x806c:0x806e);
        const auto images=static_cast<std::uint64_t>(parameter(pack?0x806b:0x806d))+static_cast<unsigned>(*depth)-1;
        last_row+=images*(image_height?image_height:static_cast<unsigned>(height));
    }
    const auto last_bytes=((skip_pixels+static_cast<std::uint64_t>(width))*bits+7)/8;
    if(last_bytes>limit || last_row>(limit-last_bytes)/stride){
        // 有界版本先比較客體容量。連 size_t 都容納不了的需求必然超過 GLsizei。
        if(limit==SIZE_MAX)return SIZE_MAX;
        return std::nullopt;
    }
    return static_cast<std::size_t>(last_row*stride+last_bytes);
}
}
std::span<const WindowsServiceDescriptor> opengl_service_descriptors(){
    static const auto table=[](){std::vector<WindowsServiceDescriptor> result;
        for(const auto& c:commands)result.push_back({c.name.starts_with("glu")?"glu32.dll":"opengl32.dll",c.name,c.arguments,c.double_mask|c.integer64_mask});
        for(const auto& [alias,core]:command_aliases){const auto* c=find_command(core);result.push_back({"opengl32.dll",alias,c->arguments,c->double_mask|c->integer64_mask});}
        for(const auto& [name,variant]:variants()){
            const unsigned first=gl_attribute_prefix(variant.attribute);
            const unsigned arguments=first+(variant.packed?2U:variant.vector?(variant.attribute==GlAttribute::Rect?2U:1U):variant.count);
            const auto wide=!variant.vector && variant.type==0x140a?(1U<<arguments)-(1U<<first):0U;
            result.push_back({"opengl32.dll",name,arguments,wide});
        }
        const WindowsServiceDescriptor extra[]{
            {"opengl32.dll","wglCreateContext",1},{"opengl32.dll","wglDeleteContext",1},{"opengl32.dll","wglShareLists",2},{"opengl32.dll","wglMakeCurrent",2},
            {"opengl32.dll","wglGetCurrentContext",0},{"opengl32.dll","wglGetCurrentDC",0},{"opengl32.dll","wglGetProcAddress",1},
            {"opengl32.dll","wglCreateLayerContext",2},{"opengl32.dll","wglDescribeLayerPlane",5},{"opengl32.dll","wglSetLayerPaletteEntries",5},{"opengl32.dll","wglGetLayerPaletteEntries",5},
            {"opengl32.dll","wglRealizeLayerPalette",3},{"opengl32.dll","wglCopyContext",3},{"opengl32.dll","wglGetDefaultProcAddress",1},
            {"opengl32.dll","wglUseFontBitmapsA",4,0,0,0xe},{"opengl32.dll","wglUseFontBitmapsW",4,0,0,0xe},{"opengl32.dll","wglUseFontOutlinesA",8,0,0,0x7e},{"opengl32.dll","wglUseFontOutlinesW",8,0,0,0x7e},
            {"opengl32.dll","wglSwapIntervalEXT",1},{"opengl32.dll","wglGetSwapIntervalEXT",0},{"opengl32.dll","wglSwapLayerBuffers",2},
            {"opengl32.dll","wglGetExtensionsStringARB",1},{"opengl32.dll","wglChoosePixelFormatARB",6},
            {"opengl32.dll","wglGetPixelFormatAttribivARB",6},{"opengl32.dll","wglGetPixelFormatAttribfvARB",6},{"opengl32.dll","wglCreateContextAttribsARB",3},
            {"opengl32.dll","wglGetExtensionsStringEXT",0},{"opengl32.dll","wglChoosePixelFormatEXT",6},
            {"opengl32.dll","wglGetPixelFormatAttribivEXT",6},{"opengl32.dll","wglGetPixelFormatAttribfvEXT",6},
            // 求值器：x86 的雙精度參數佔兩格（wide 遮罩）。
            {"opengl32.dll","glMap1d",6,0x6},{"opengl32.dll","glMap1f",6},{"opengl32.dll","glMap2d",10,0x66},{"opengl32.dll","glMap2f",10},
            {"opengl32.dll","glMapGrid1d",3,0x6},{"opengl32.dll","glMapGrid1f",3},{"opengl32.dll","glMapGrid2d",6,0x36},{"opengl32.dll","glMapGrid2f",6},
            {"opengl32.dll","glEvalCoord1d",1,0x1},{"opengl32.dll","glEvalCoord1f",1},{"opengl32.dll","glEvalCoord1dv",1},{"opengl32.dll","glEvalCoord1fv",1},
            {"opengl32.dll","glEvalCoord2d",2,0x3},{"opengl32.dll","glEvalCoord2f",2},{"opengl32.dll","glEvalCoord2dv",1},{"opengl32.dll","glEvalCoord2fv",1},
            {"opengl32.dll","glEvalMesh1",3},{"opengl32.dll","glEvalMesh2",5},{"opengl32.dll","glEvalPoint1",1},{"opengl32.dll","glEvalPoint2",2},
            {"opengl32.dll","glGetMapdv",3},{"opengl32.dll","glGetMapfv",3},{"opengl32.dll","glGetMapiv",3},
            // 1D 貼圖：以高度 1 交給 TexImage2D／TexSubImage2D／CopyTexImage2D／CopyTexSubImage2D 後端操作。
            // 貼圖座標產生：x86 的 glTexGend 第三個參數為 8 位元組。
            {"opengl32.dll","glTexGend",3,0x4},{"opengl32.dll","glTexGenf",3},{"opengl32.dll","glTexGeni",3},{"opengl32.dll","glTexGendv",3},{"opengl32.dll","glTexGenfv",3},{"opengl32.dll","glTexGeniv",3},
            {"opengl32.dll","glGetTexGendv",3},{"opengl32.dll","glGetTexGenfv",3},{"opengl32.dll","glGetTexGeniv",3},
            // 選取與回饋模式。
            {"opengl32.dll","glSelectBuffer",2},{"opengl32.dll","glFeedbackBuffer",3},{"opengl32.dll","glInitNames",0},{"opengl32.dll","glLoadName",1},
            {"opengl32.dll","glPushName",1},{"opengl32.dll","glPopName",0},{"opengl32.dll","glPassThrough",1},
            // 交錯陣列、邊旗標與色彩索引陣列。
            {"opengl32.dll","glInterleavedArrays",3},{"opengl32.dll","glEdgeFlagPointer",2},{"opengl32.dll","glIndexPointer",3},
            {"opengl32.dll","glFogCoordPointer",3},{"opengl32.dll","glFogCoordPointerEXT",3},
            {"opengl32.dll","glSecondaryColorPointer",4},{"opengl32.dll","glSecondaryColorPointerEXT",4},
            {"opengl32.dll","glClipPlane",2},{"opengl32.dll","glGetClipPlane",2},{"opengl32.dll","glGetTexImage",5},
            {"opengl32.dll","glLineStipple",2,0,0,0x3},{"opengl32.dll","glPolygonStipple",1},{"opengl32.dll","glGetPolygonStipple",1},
            {"opengl32.dll","glPixelTransferf",2},{"opengl32.dll","glPixelTransferi",2},{"opengl32.dll","glPixelMapfv",3},{"opengl32.dll","glPixelMapuiv",3},{"opengl32.dll","glPixelMapusv",3},
            {"opengl32.dll","glGetPixelMapfv",2},{"opengl32.dll","glGetPixelMapuiv",2},{"opengl32.dll","glGetPixelMapusv",2},{"opengl32.dll","glDrawPixels",5},{"opengl32.dll","glDebugEntry",2},
            {"opengl32.dll","glTexImage1D",8},{"opengl32.dll","glTexSubImage1D",7},{"opengl32.dll","glCopyTexImage1D",7},{"opengl32.dll","glCopyTexSubImage1D",6},
            {"opengl32.dll","glGetStringi",2},{"opengl32.dll","glGetString",1},{"opengl32.dll","glVertexPointer",4},{"opengl32.dll","glColorPointer",4},{"opengl32.dll","glNormalPointer",3},{"opengl32.dll","glTexCoordPointer",4},
            {"opengl32.dll","glEnableClientState",1},{"opengl32.dll","glDisableClientState",1},{"opengl32.dll","glArrayElement",1},
            {"gdi32.dll","ChoosePixelFormat",2},{"gdi32.dll","DescribePixelFormat",4},{"gdi32.dll","SetPixelFormat",3},{"gdi32.dll","GdiSetPixelFormat",3},{"gdi32.dll","GetPixelFormat",1},{"gdi32.dll","SwapBuffers",1},
            {"win32u.dll","NtGdiDescribePixelFormat",4,0,0,0x6},{"win32u.dll","NtGdiSetPixelFormat",2,0,0,0x2},{"win32u.dll","NtGdiSwapBuffers",1}};
        result.insert(result.end(),std::begin(extra),std::end(extra));return result;}();return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_opengl(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(service.symbol.starts_with("wglUseFont"))return invoke_wgl_fonts(state,memory,service); // windows_wgl_fonts.cpp
    const WindowsCall arg(state,memory,service);auto symbol=canonical_command(service.symbol);
    if(service.family=="win32u.dll" && symbol.starts_with("NtGdi"))symbol.remove_prefix(5);
    const auto d=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};const auto n=[&](unsigned i){return std::bit_cast<std::int32_t>(d(i));};
    OpenGlContext* debug_context=nullptr;
    OpenGlDebugState* debug_state=nullptr;
    OpenGlResetState* reset_state=nullptr;
    std::vector<OpenGlDebugMessage> debug_callbacks;
    const auto emit_debug=[&](OpenGlDebugMessage message){
        auto& debug=*debug_state;
        if(!gl_debug_message_enabled(debug,message))return;
        if(debug.callback)debug_callbacks.push_back(std::move(message));
        else if(debug.log.size()<gl_debug_log_limit)debug.log.push_back(std::move(message));
    };
    const auto finish=[&](std::uint64_t value)->std::optional<std::uint32_t>{
        if(debug_state && debug_state->enabled){
            const auto service_error=std::exchange(debug_state->service_error,0U);
            const auto native_error=std::exchange(debug_state->native_error,0U);
            for(const auto status:{service_error,native_error})
                if(status)emit_debug({0x8246,0x824c,status,0x9146,gl_debug_error_text(status,symbol)});
        }
        if(!debug_callbacks.empty()){
            // GL 所擁有的字串只在回呼內有效。較長的應用程式訊息只由無回傳值的除錯入口發送。
            std::uint64_t total=0;
            for(const auto& message:debug_callbacks)if(message.text.size()>=64)total+=message.text.size()+1;
            const auto heap=total?allocate_heap(memory,total):0;
            if(total && !heap){
                error(*debug_context,out_of_memory);
                debug_state->service_error=0;
            }else{
                auto address=heap;
                try{
                    std::vector<GuestCallback> callbacks;
                    callbacks.reserve(debug_callbacks.size());
                    for(const auto& message:debug_callbacks){
                        GuestCallback call{debug_state->callback,{message.source,message.type,message.id,
                            message.severity,message.text.size(),0,debug_state->parameter}};
                        const auto bytes=std::span(reinterpret_cast<const std::uint8_t*>(message.text.c_str()),message.text.size()+1);
                        if(bytes.size()>64){
                            call.arguments[5]=address;
                            memory.write(GuestAddress{address},bytes);
                            address+=bytes.size();
                        }else{
                            call.argument_bytes.assign(bytes.begin(),bytes.end());
                            call.argument_bytes_index=5;
                        }
                        callbacks.push_back(std::move(call));
                    }
                    start_callbacks(state,memory,std::move(callbacks),heap?Continuation::ReturnZeroFreeHeap:Continuation::Return,heap?heap:value);
                    return {};
                }catch(...){if(heap)(void)free_heap(memory,heap,state);throw;}
            }
        }
        arg.return_to(state,value);
        return {};
    };
    const auto dc_window=[&](std::uint64_t dc)->std::uint64_t{const auto h=dc>=0x10000000?dc-0x10000000:0;return gui_.windows.contains(h)?h:0;};
    const auto current_handle=[&](){const auto it=opengl_.current.find(threads_.current);return it==opengl_.current.end()?UINT64_C(0):it->second;};
    const auto window_formats=[](){
        const auto* mode=std::getenv("X64ARM_GL_BACKEND");
        const std::string_view backend=mode?mode:"auto";
        if(backend=="legacy")return WglWindowFormats{0,false};
        const auto mask=metal_opengl_window_sample_mask();
        return WglWindowFormats{mask,mask!=0 || backend=="metal"};
    };
    const auto window_interval=[&](std::uint64_t window){const auto it=opengl_.swap_intervals.find(window);return it==opengl_.swap_intervals.end()?1:it->second;};
    const auto reject_lost_command=[&](){
        reset_state->reject();
        debug_state=nullptr;
        if(symbol=="glGetSynciv" && d(1)==0x9114 && n(2)>0 && arg(4)){
            if(arg(3))memory.check(GuestAddress{arg(3)},4,Access::Write);
            memory.store(GuestAddress{arg(4)},32,0x9119); // SIGNALED
            if(arg(3))memory.store(GuestAddress{arg(3)},32,1);
        }
        if(symbol.starts_with("glGetQueryObject") && d(1)==0x8867 && arg(2))
            memory.store(GuestAddress{arg(2)},symbol.ends_with("64v")?64:32,1);
        return finish(symbol=="glClientWaitSync"?static_cast<unsigned>(OpenGlSyncResult::WaitFailed):0);
    };
    try{
#include "windows_wgl_formats.inc"
    // 視窗 DC 的像素格式由索引選定；GDI 的第三個參數保留給中繼檔記錄。
    if(symbol=="ChoosePixelFormat" || symbol=="DescribePixelFormat" || symbol=="SetPixelFormat" || symbol=="GdiSetPixelFormat" || symbol=="GetPixelFormat"){
        if(!dc_window(arg(0))){last_error_=6;return finish(0);}
        if(symbol=="GetPixelFormat")return finish(opengl_.pixel_formats.contains(arg(0))?opengl_.pixel_formats.at(arg(0)):0);
        const auto formats=window_formats();
        if(symbol=="DescribePixelFormat"){
            if(!arg(3))return finish(formats.count);
            if(!formats.contains(d(1))){last_error_=2000;return finish(0);}
            const auto descriptor=wgl_pixel_format(formats);
            const auto count=std::min<std::size_t>(d(2),descriptor.size());
            if(count)try{
                memory.check(GuestAddress{arg(3)},count,Access::Write);
                memory.write(GuestAddress{arg(3)},std::span(descriptor).first(count));
            }catch(const MemoryFault&){last_error_=998;return finish(0);}
            return finish(formats.count);
        }
        if(symbol=="ChoosePixelFormat"){
            const auto bytes=read_bytes(memory,arg(1),40);const auto flags_value=std::uint32_t(bytes[4])|(std::uint32_t(bytes[5])<<8)|(std::uint32_t(bytes[6])<<16)|(std::uint32_t(bytes[7])<<24);
            if(bytes[0]!=40 || bytes[1] || bytes[2]!=1 || bytes[3] || bytes[8]!=0 || (flags_value&0x18U) || !(flags_value&0x20U)){last_error_=2000;return finish(0);}return finish(1);
        }
        if(!formats.contains(d(1))){last_error_=2000;return finish(0);}
        if(opengl_.pixel_formats.contains(arg(0))){last_error_=2000;return finish(0);}
        opengl_.pixel_formats[arg(0)]=d(1);opengl_.swap_intervals[dc_window(arg(0))]=1;return finish(1);
    }
    if(symbol=="wglGetCurrentContext")return finish(current_handle());
    if(symbol=="wglGetCurrentDC"){const auto h=current_handle();return finish(h?opengl_.contexts.at(h).dc:0);}
    if(symbol=="wglGetProcAddress"){
        if(!current_handle())return finish(0);const auto requested=read_ansi(memory,arg(0),256);
        if(requested=="wglSwapIntervalEXT" || requested=="wglGetSwapIntervalEXT" ||
           requested=="wglGetExtensionsStringARB" || requested=="wglGetExtensionsStringEXT" ||
           requested=="wglChoosePixelFormatARB" || requested=="wglChoosePixelFormatEXT" ||
           requested=="wglGetPixelFormatAttribivARB" || requested=="wglGetPixelFormatAttribivEXT" ||
           requested=="wglGetPixelFormatAttribfvARB" || requested=="wglGetPixelFormatAttribfvEXT" ||
           requested=="wglCreateContextAttribsARB")return finish(resolve("opengl32.dll",requested).value);
        const auto core=canonical_command(requested);
        if(core=="glSampleCoverage" || core=="glDrawRangeElements" || core=="glMultiDrawArrays" || core=="glMultiDrawElements" ||
           core=="glFogCoordPointer" || core=="glSecondaryColorPointer" ||
           core=="glTexImage3D" || core=="glTexSubImage3D" || core=="glCopyTexSubImage3D" ||
           core=="glActiveTexture" || core=="glClientActiveTexture")
            return finish(resolve("opengl32.dll",requested).value);
        const auto* variant=find_variant(requested);
        const auto* command=find_command(core);
        if(command && (core=="glReadnPixels" || command->operation==GlOperation::GetMapdv ||
                       command->operation==GlOperation::GetPixelMap || command->operation==GlOperation::GetPolygonStipple))
            return finish(resolve("opengl32.dll",requested).value);
        if(command && command->operation==GlOperation::PointParameterfv){
            if(requested.ends_with("NV") && !opengl_.contexts.at(current_handle()).native->programmable())return finish(0);
            return finish(resolve("opengl32.dll",requested).value);
        }
        const bool window_position=variant && variant->attribute==GlAttribute::WindowPos;
        if(variant && (variant->packed || variant->attribute==GlAttribute::FogCoord || variant->attribute==GlAttribute::SecondaryColor ||
                       variant->attribute==GlAttribute::MultiTexCoord))
            return finish(resolve("opengl32.dll",requested).value);
        if((window_position && !requested.ends_with("MESA")) ||
            (command && (core.starts_with("glLoadTransposeMatrix") || core.starts_with("glMultTransposeMatrix") ||
                (command->operation>=GlOperation::GenQueries && command->operation<=GlOperation::GetQueryObjectuiv))))
            return finish(resolve("opengl32.dll",requested).value);
        if(command && (command->operation==GlOperation::ClampColor || command->operation==GlOperation::TextureBarrier) &&
           !opengl_.contexts.at(current_handle()).native->programmable()){
            const auto extensions=" "+opengl_.contexts.at(current_handle()).native->string(0x1f03)+" ";
            const auto token=command->operation==GlOperation::ClampColor?" GL_ARB_color_buffer_float ":" GL_NV_texture_barrier ";
            return finish(extensions.find(token)==std::string::npos?0:
                resolve("opengl32.dll",requested).value);
        }
        if(command && command->operation>=GlOperation::Histogram && command->operation<=GlOperation::GetMinmaxParameter &&
           !opengl_.contexts.at(current_handle()).native->programmable()){
            const auto extensions=" "+opengl_.contexts.at(current_handle()).native->string(0x1f03)+" ";
            const bool ext_query=requested.ends_with("EXT") &&
                (command->operation==GlOperation::GetHistogram || command->operation==GlOperation::GetMinmax);
            const bool supported=!ext_query && extensions.find(" GL_ARB_imaging ")!=std::string::npos;
            return finish(supported?resolve("opengl32.dll",requested).value:0);
        }
        if(command && ((command->operation>=GlOperation::TexturePalette && command->operation<=GlOperation::GetTexturePaletteParameter) ||
              requested=="glColorSubTableEXT") &&
           !opengl_.contexts.at(current_handle()).native->programmable()){
            const auto extensions=" "+opengl_.contexts.at(current_handle()).native->string(0x1f03)+" ";
            const bool palette=extensions.find(" GL_EXT_paletted_texture ")!=std::string::npos ||
                extensions.find(" GL_EXT_shared_texture_palette ")!=std::string::npos;
            const bool imaging=requested=="glColorSubTableEXT" &&
                extensions.find(" GL_ARB_imaging ")!=std::string::npos;
            return finish(palette || imaging?resolve("opengl32.dll",requested).value:0);
        }
        if(command && command->operation>=GlOperation::ColorTable && command->operation<=GlOperation::GetConvolutionFilter &&
           !opengl_.contexts.at(current_handle()).native->programmable()){
            const auto extensions=" "+opengl_.contexts.at(current_handle()).native->string(0x1f03)+" ";
            const bool supported=extensions.find(" GL_ARB_imaging ")!=std::string::npos;
            return finish(supported?resolve("opengl32.dll",requested).value:0);
        }
        if(opengl_.contexts.at(current_handle()).native->programmable() && (command || requested=="glGetStringi" ||
            (variant && (variant->attribute==GlAttribute::Generic || variant->attribute==GlAttribute::GenericInteger || window_position))))
            return finish(resolve("opengl32.dll",requested).value);
        // 未提供的 extension 必須回 NULL；不能讓客體誤以為完整 host GL ABI 可直接呼叫。
        return finish(0);
    }
#include "windows_wgl_layers.inc"
    if(symbol=="wglCreateContext" || symbol=="wglCreateContextAttribsARB" || symbol=="wglCreateLayerContext"){
        // wglCreateLayerContext(hdc, iLayerPlane)：只有主平面 0 存在，其他平面為 ERROR_INVALID_PARAMETER。
        if(symbol=="wglCreateLayerContext" && n(1)!=0){last_error_=dc_window(arg(0))?87:6;return finish(0);}
        const bool attributed=symbol=="wglCreateContextAttribsARB";
        const auto h=dc_window(arg(0));
        if(!h){last_error_=attributed?1425:wgl_invalid_pixel_format;return finish(0);}
        const auto selected=opengl_.pixel_formats.find(arg(0));
        const auto formats=window_formats();
        if(selected==opengl_.pixel_formats.end() || !formats.contains(selected->second)){
            last_error_=wgl_invalid_pixel_format;return finish(0);
        }
        WglContextRequest request;
        const OpenGlContext* shared_context=nullptr;
        if(attributed){
            if(const auto attributes=arg(2)){
                if(attributes>UINT64_MAX-wgl_context_list_limit*8){last_error_=998;return finish(0);}
                try{
                    const auto status=wgl_read_context_request(request,[&](unsigned word){
                        return static_cast<std::uint32_t>(memory.load(GuestAddress{attributes+std::uint64_t{word}*4},32));
                    });
                    if(status){last_error_=status;return finish(0);}
                }catch(const MemoryFault&){last_error_=998;return finish(0);}
            }
            if(const auto status=wgl_context_request_error(request)){last_error_=status;return finish(0);}
            if(request.flags&wgl_context_robust_access){last_error_=wgl_invalid_pixel_format;return finish(0);}
            // WGL_ARB_create_context：hShareContext 不是有效 context 或無法共用時為 ERROR_INVALID_OPERATION。
            if(arg(1)){
                const auto shared=opengl_.contexts.find(arg(1));
                if(shared==opengl_.contexts.end()){last_error_=4317;return finish(0);}
                shared_context=&shared->second;
                if(gl_reset_strategy(*shared_context->native)!=request.reset_strategy){last_error_=wgl_incompatible_device_contexts;return finish(0);}
            }
        }
        if(!runtime_.network.external_io)throw HostCallFault("GPU context 不支援 deterministic compare");
        const auto no_resources=attributed?1450U:8U;
        if(opengl_.contexts.size()>=64){last_error_=no_resources;return finish(0);}
        const auto& w=gui_.windows.at(h);
        OpenGlContext context;
        context.pixel_format=selected->second;
        try{
            // WGL 建立 context 不會繫結 drawable。第一次 wglMakeCurrent 才取得視窗的原生 view。
            context.native=make_native_opengl(nullptr,
                std::max(1U,w.width),std::max(1U,w.height),formats.samples[context.pixel_format-1]);
            if(attributed){
                const auto supported=wgl_reported_version(context.native->info().version);
                if(const auto status=wgl_context_version_error(request,supported)){last_error_=status;return finish(0);}
            }
            const bool debug=(request.flags&wgl_context_debug)!=0;
            context.native->init_debug_state(debug);
            if(debug && !context.native->debug_state()){last_error_=wgl_invalid_pixel_format;return finish(0);}
            if(request.reset_strategy==gl_lose_context_on_reset){
                auto* reset=context.native->reset_state();
                if(!reset){last_error_=wgl_invalid_pixel_format;return finish(0);}
                reset->enable();
            }
            if(shared_context && context.native->share_objects(*shared_context->native)!=OpenGlShareResult::Shared){
                last_error_=4317;return finish(0);
            }
        }
        catch(const std::bad_alloc&){last_error_=no_resources;return finish(0);}
        catch(const std::exception& ex){
            if(opengl_.completed.size()<64)
                opengl_.completed.push_back(std::string("opengl_context_create_error=")+ex.what()+'\n');
            last_error_=wgl_invalid_pixel_format;return finish(0);
        }
        context.client.arrays[1].size=3;const auto handle=opengl_.next_context++;opengl_.contexts.emplace(handle,std::move(context));return finish(handle);
    }
    if(symbol=="wglShareLists"){
        // 第二個 context 加入第一個 context 的物件群組；第二個 context 不可已有自己的共用物件。
        const auto source=opengl_.contexts.find(arg(0)),target=opengl_.contexts.find(arg(1));
        if(source==opengl_.contexts.end() || target==opengl_.contexts.end()){last_error_=6;return finish(0);}
        if(source->second.pixel_format!=target->second.pixel_format ||
           gl_reset_strategy(*source->second.native)!=gl_reset_strategy(*target->second.native)){
            last_error_=wgl_incompatible_device_contexts;return finish(0);
        }
        switch(target->second.native->share_objects(*source->second.native)){
        case OpenGlShareResult::Shared:return finish(1);
        case OpenGlShareResult::Busy:last_error_=170;return finish(0);
        case OpenGlShareResult::Unsupported:break;
        }
        last_error_=50;return finish(0);
    }
    const auto release_buffer_mapping=[&](const OpenGlBufferMapping& mapping){
        if(!(mapping.flags&gl_map_coherent))free_heap(memory,mapping.address,state);
        else{
            constexpr auto mask=GuestMemory::guest_page_size-1;
            const auto base=mapping.address&~static_cast<std::uint64_t>(mask);
            const auto length=(mapping.address-base+mapping.length+mask)&~static_cast<std::uint64_t>(mask);
            memory.discard(GuestAddress{base},static_cast<std::size_t>(length));
        }
    };
    if(symbol=="wglDeleteContext"){
        const auto it=opengl_.contexts.find(arg(0));if(it==opengl_.contexts.end()){last_error_=6;return finish(0);}
        if(it->second.thread && it->second.thread!=threads_.current){last_error_=170;return finish(0);}
        if(it->second.native->programmable()){
            try{
                const auto count=it->second.native->execute(GlOperation::RetireBufferMappings);
                if(count){
                    std::vector<OpenGlBufferMapping> mappings(static_cast<std::size_t>(count));
                    const auto retired=it->second.native->execute(GlOperation::RetireBufferMappings,{},{},
                        std::span(reinterpret_cast<std::uint8_t*>(mappings.data()),mappings.size()*sizeof(mappings[0])));
                    for(std::size_t i=0;i<retired;++i)release_buffer_mapping(mappings[i]);
                }
            }catch(const std::bad_alloc&){last_error_=8;return finish(0);}
        }
        if(it->second.thread)opengl_.current.erase(it->second.thread);
        if(opengl_.completed.size()<64)opengl_.completed.push_back(context_diagnostics(it->first,it->second));opengl_.contexts.erase(it);return finish(1);
    }
    if(symbol=="wglMakeCurrent"){
        const auto previous=current_handle();
        if(previous){auto& old=opengl_.contexts.at(previous);old.native->execute(GlOperation::Flush);old.thread=0;opengl_.current.erase(threads_.current);}
        if(!arg(1))return finish(1);
        const auto it=opengl_.contexts.find(arg(1));const auto window=dc_window(arg(0));
        if(it==opengl_.contexts.end() || !window || !opengl_.pixel_formats.contains(arg(0))){last_error_=6;return finish(0);}
        auto& c=it->second;if(c.thread && c.thread!=threads_.current){last_error_=170;return finish(0);}
        if(c.pixel_format!=opengl_.pixel_formats.at(arg(0))){last_error_=wgl_incompatible_device_contexts;return finish(0);}
        const auto& w=gui_.windows.at(window);
        const auto width=std::max(1U,w.width),height=std::max(1U,w.height);
        try{c.native->drawable(native_gui_?native_gui_->graphics_view(window):nullptr,width,height);}
        catch(const std::bad_alloc&){last_error_=8;return finish(0);}
        c.native->bind();const auto interval=window_interval(window);
        if(c.interval!=interval && !c.native->swap_interval(interval)){last_error_=31;return finish(0);}
        if(!c.dc){
            const std::array<std::uint64_t,4> rectangle{0,0,width,height};
            c.native->execute(GlOperation::Viewport,rectangle);
            c.native->execute(GlOperation::Scissor,rectangle);
        }
        for(auto& [handle,context]:opengl_.contexts)if(context.dc==arg(0))context.presents_dc=false;
        c.presents_dc=true;
        c.interval=interval;c.dc=arg(0);c.window=window;c.thread=threads_.current;opengl_.current[threads_.current]=arg(1);return finish(1);
    }
    const auto current=current_handle();
    const bool swap=symbol=="SwapBuffers" || symbol=="wglSwapLayerBuffers";
    auto h=current;
    if(swap && (!current || opengl_.contexts.at(current).dc!=arg(0))){
        const auto target=std::find_if(opengl_.contexts.begin(),opengl_.contexts.end(),[&](const auto& item){
            return item.second.presents_dc && item.second.dc==arg(0);
        });
        h=target==opengl_.contexts.end()?0:target->first;
    }
    if(!h){if(symbol=="wglSwapIntervalEXT" || symbol=="wglGetSwapIntervalEXT")last_error_=1425;else if(symbol=="SwapBuffers" || symbol.starts_with("wgl"))last_error_=6;return finish(0);}
    auto& c=opengl_.contexts.at(h);++c.calls;
    const auto upload=[&](unsigned index,std::int32_t size,std::uint32_t type,std::span<const std::uint8_t> bytes,bool enabled){try{c.native->array(index,size,type,bytes,enabled);return true;}catch(const std::bad_alloc&){error(c,out_of_memory);return false;}};
    if(swap){
        if(arg(0)!=c.dc || !gui_.windows.contains(c.window)){last_error_=6;return finish(0);}
        reset_state=c.native->reset_state();
        const OpenGlResetState::GuestCall reset_scope(reset_state);
        if(reset_state && reset_state->lost()){last_error_=31;return finish(0);}
        // 目前公開的 pixel format 只有雙緩衝主平面，PFD 的 overlay／underlay 數皆為零。
        // 空集合不交換；指定不存在的平面失敗，不能將主平面交換當作所有平面已完成。
        if(symbol=="wglSwapLayerBuffers"){
            if(d(1)&~1U){last_error_=87;return finish(0);}
            if(!d(1))return finish(1);
        }
        if(c.beginning){error(c,invalid_operation);last_error_=87;return finish(0);}
        const auto present=[&](){
            const auto& window=gui_.windows.at(c.window);
            try{c.native->drawable(native_gui_?native_gui_->graphics_view(c.window):nullptr,std::max(1U,window.width),std::max(1U,window.height));}
            catch(const std::bad_alloc&){last_error_=8;return false;}
            const auto interval=window_interval(c.window);
            if(c.interval!=interval && !c.native->swap_interval(interval)){last_error_=31;return false;}
            c.interval=interval;
            if(!c.native->swap())return false;
            ++c.frames;
            if(const auto* directory=std::getenv("X64ARM_GL_CAPTURE_DIR");directory&&*directory){
                const auto now=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
                if(c.frames==1 || c.frames==32 || c.frames==256 || now>=c.capture_next_milliseconds){
                    c.capture_next_milliseconds=now+4000;
                    try{(void)c.native->capture(std::filesystem::path(directory)/("context-"+std::to_string(h)+"-frame-"+std::to_string(c.frames)+".png"));}
                    catch(const std::exception&){}
                }
            }
            return true;
        };
        const bool presented=present();
        if(current && current!=h)opengl_.contexts.at(current).native->bind();
        return finish(presented);
    }
    if(symbol=="wglSwapIntervalEXT" || symbol=="wglGetSwapIntervalEXT"){
        if(!dc_window(c.dc) || !gui_.windows.contains(c.window)){last_error_=1425;return finish(0);}
        if(symbol=="wglGetSwapIntervalEXT")return finish(static_cast<std::uint32_t>(window_interval(c.window)));
        if(n(0)<0){last_error_=13;return finish(0);}
        // 此後端支援 0/1；EXT 規格允許將更大的正值 clamp 到實作上限。
        const auto interval=std::min(n(0),1);
        if(!c.native->swap_interval(interval)){last_error_=31;return finish(0);}
        opengl_.swap_intervals[c.window]=interval;c.interval=interval;return finish(1);
    }
    debug_context=&c;
    debug_state=c.native->debug_state();
    reset_state=c.native->reset_state();
    if(symbol=="glGetGraphicsResetStatus"){
        if(c.beginning && !(reset_state && reset_state->lost())){error(c,invalid_operation);return finish(0);}
        return finish(reset_state?static_cast<unsigned>(reset_state->take_status()):0);
    }
    if(reset_state && reset_state->lost()){
        debug_state=nullptr;
        if(symbol=="glGetError")return finish(c.error?std::exchange(c.error,0U):reset_state->take_error());
        return reject_lost_command();
    }
    const OpenGlResetState::GuestCall reset_scope(reset_state);
    if(symbol=="glGetError"){
        if(c.beginning){error(c,invalid_operation);return finish(0);}if(c.error){const auto e=c.error;c.error=0;return finish(e);}return finish(c.native->execute(GlOperation::GetError));
    }
    const auto* found=find_command(symbol);const auto* variant=find_variant(symbol);
    const auto operation_in=[&](std::initializer_list<GlOperation> list){if(!found)return false;for(const auto value:list)if(found->operation==value)return true;return false;};
    // glBegin／glEnd 之間只允許目前頂點屬性、索引、邊旗標、材質、清單呼叫與 glEnd。
    const bool immediate=(variant && variant->attribute!=GlAttribute::Rect && variant->attribute!=GlAttribute::RasterPos &&
        variant->attribute!=GlAttribute::WindowPos) || symbol=="glArrayElement" ||
        symbol.starts_with("glEvalCoord") || symbol.starts_with("glEvalPoint") ||
        operation_in({GlOperation::VertexAttribL4,GlOperation::VertexAttribPacked,GlOperation::Vertex2f,GlOperation::Vertex2i,GlOperation::Vertex3f,GlOperation::Vertex3fv,GlOperation::Vertex4fv,GlOperation::Normal3f,GlOperation::Normal3fv,
            GlOperation::Color3f,GlOperation::Color4f,GlOperation::Color4fv,GlOperation::TexCoord2f,GlOperation::TexCoord2fv,GlOperation::Materialf,GlOperation::Materialfv,
            GlOperation::CallList,GlOperation::CallLists,GlOperation::End,GlOperation::PrimitiveRestart});
    if(c.beginning && !immediate){
        error(c,invalid_operation);
        return finish(operation_in({GlOperation::GetProgramResourceIndex,GlOperation::GetProgramResourceLocation,
            GlOperation::GetProgramResourceLocationIndex})?UINT32_MAX:0);
    }
#include "windows_opengl_debug.inc"
#include "windows_opengl_spirv.inc"
#include "windows_opengl_program_binary.inc"
#include "windows_opengl_program_interface.inc"
    if(operation_in({GlOperation::GetInternalformat})){
        const bool sample_query=symbol=="glGetInternalformatSampleivNV";
        const auto offset=sample_query?1U:0U;
        const std::array<std::uint64_t,5> query{d(0),d(1),d(2+offset),d(3+offset),sample_query?d(2):0U};
        std::array<std::uint64_t,8> result{};
        const auto bytes=std::span(reinterpret_cast<std::uint8_t*>(result.data()),sizeof(result));
        const auto count=c.native->execute(GlOperation::GetInternalformat,std::span(query).first(4+offset),{},bytes);
        if(count && symbol=="glGetInternalformati64v")
            memory.write(GuestAddress{arg(4)},bytes.first(count*sizeof(result[0])));
        else if(count){
            std::array<std::int32_t,8> narrow{};
            for(std::size_t i=0;i<count;++i)
                narrow[i]=static_cast<std::int32_t>(std::min<std::uint64_t>(result[i],INT32_MAX));
            memory.write(GuestAddress{arg(4+offset)},std::span(reinterpret_cast<const std::uint8_t*>(narrow.data()),count*sizeof(narrow[0])));
        }
        return finish(0);
    }
    // 條件結果已決定時，略過繪製或運算及其客體資源存取。
    if(((found && gl_conditional_render_command(found->operation)) || symbol=="glArrayElement" ||
        (variant && variant->attribute==GlAttribute::Rect)) && c.native->programmable() &&
       c.native->execute(GlOperation::ConditionalRenderDiscarded))return finish(0);
    const bool win32_gl=memory.execution_mode()==ExecutionMode::X86;
    const auto gl_size=[&](unsigned index)->std::int64_t{
        return win32_gl?static_cast<std::int64_t>(n(index)):std::bit_cast<std::int64_t>(arg(index));
    };
    const auto buffer_selector=[&]{
        return symbol.find("Named")==std::string_view::npos?gl_buffer_bound:
            symbol.ends_with("EXT")?gl_buffer_named_ext:gl_buffer_named;
    };
    const auto get_buffer=[&](unsigned selector,unsigned reference){
        if(selector==gl_buffer_bound){
            if(!gl_buffer_target(reference)){error(c,invalid_enum);return std::shared_ptr<OpenGlBuffer>{};}
            const auto buffer=c.native->bound_buffer(reference);
            if(!buffer)error(c,invalid_operation);
            return buffer;
        }
        auto buffer=c.native->buffer_object(reference);
        if(reference && selector==gl_buffer_named_ext && (!buffer || !buffer->created)){
            if(c.native->execute(GlOperation::PrepareNamedBuffer,std::array<std::uint64_t,1>{reference}))
                buffer=c.native->buffer_object(reference);
        }
        if(!buffer || !buffer->created){error(c,invalid_operation);return std::shared_ptr<OpenGlBuffer>{};}
        return buffer;
    };
    const auto publish_buffer_read=[&](const std::shared_ptr<OpenGlBuffer>& buffer,std::size_t offset,std::size_t count){
        if(!buffer)return;
        const auto& mapping=buffer->mapping;
        if((mapping.flags&(gl_map_read|gl_map_persistent|gl_map_coherent))!=(gl_map_read|gl_map_persistent))return;
        const auto start=std::max(offset,mapping.offset),end=std::min(offset+count,mapping.offset+mapping.length);
        if(end>start)memory.write(GuestAddress{mapping.address+start-mapping.offset},buffer->contents().subspan(start,end-start));
    };
#include "windows_opengl_buffer_mapping.inc"
#include "windows_opengl_buffer_data.inc"
#include "windows_opengl_uniform_blocks.inc"
#include "windows_opengl_subroutines.inc"
    if(operation_in({GlOperation::PatchParameteri,GlOperation::PatchParameterfv})){
        if(!c.native->programmable()){error(c,invalid_operation);return finish(0);}
        const auto op=found->operation;
        const std::array<std::uint64_t,2> values{d(0),d(1)};
        if(op==GlOperation::PatchParameteri)c.native->execute(op,values);
        else{
            const auto count=gl_patch_level_components(d(0));
            if(!count){error(c,invalid_enum);return finish(0);}
            std::array<std::uint8_t,4*sizeof(float)> bytes{};
            auto data=std::span(bytes).first(count*sizeof(float));
            memory.read(GuestAddress{arg(1)},data);
            c.native->execute(op,values,data);
        }
        return finish(0);
    }
#include "windows_opengl_transform_feedback.inc"
#include "windows_opengl_storage_buffers.inc"
    if(operation_in({GlOperation::DispatchCompute,GlOperation::DispatchComputeIndirect})){
        if(c.beginning || !c.native->programmable()){error(c,invalid_operation);return finish(0);}
        const bool indirect=found->operation==GlOperation::DispatchComputeIndirect;
        const std::array<std::uint64_t,3> values{indirect?std::bit_cast<std::uint64_t>(gl_size(0)):d(0),
            indirect?0U:d(1),indirect?0U:d(2)};
        try{c.native->execute(found->operation,values);}
        catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    // 固定管線後端只公開客體服務確實支援的擴充。
    const auto extensions=[&]{return c.native->programmable()?c.native->string(0x1f03):
        std::string{"GL_ARB_multitexture GL_ARB_occlusion_query GL_ARB_point_parameters GL_ARB_point_sprite "
                    "GL_EXT_fog_coord GL_EXT_point_parameters GL_EXT_secondary_color GL_SGIS_point_parameters"};};
    if(symbol=="glGetStringi"){
        if(d(0)==gl_spir_v_extensions && c.native->programmable()){error(c,invalid_value);return finish(0);}
        if(d(0)!=0x1f03){error(c,invalid_enum);return finish(0);}
        if(const auto it=c.extension_strings.find(d(1));it!=c.extension_strings.end())return finish(it->second);
        std::istringstream list(extensions());std::string name;for(std::uint32_t i=0;list>>name;++i)if(i==d(1)){
            std::vector<std::uint8_t> bytes(name.begin(),name.end());bytes.push_back(0);const auto address=runtime_allocate(memory,bytes);c.extension_strings[d(1)]=address;return finish(address);}
        error(c,invalid_value);return finish(0);
    }
    if(symbol=="glGetString"){
        if(d(0)!=0x1f00 && d(0)!=0x1f01 && d(0)!=0x1f02 && d(0)!=0x1f03 && d(0)!=0x8b8c){error(c,invalid_enum);return finish(0);}
        if(!c.strings.contains(d(0))){const auto value=d(0)==0x1f03?extensions():c.native->string(d(0));std::vector<std::uint8_t> bytes(value.begin(),value.end());bytes.push_back(0);c.strings[d(0)]=runtime_allocate(memory,bytes);}
        return finish(c.strings.at(d(0)));
    }
    const auto fixed_texture_limit=[&]{
        if(!c.fixed_texture_limit){
            std::array<std::uint8_t,4> value{};
            c.native->execute(GlOperation::GetIntegerv,std::array<std::uint64_t,1>{0x84e2},{},value);
            std::uint32_t count=0;std::memcpy(&count,value.data(),sizeof(count));
            c.fixed_texture_limit=std::clamp(count,1U,gl_fixed_texture_units);
        }
        return c.fixed_texture_limit;
    };
    if(symbol=="glClientActiveTexture"){
        if(d(0)<gl_texture0 || d(0)-gl_texture0>=fixed_texture_limit())error(c,invalid_enum);
        else c.client.active_texture=d(0)-gl_texture0;
        return finish(0);
    }
    const auto client_array=[&](unsigned index){return index==3?gl_texture_array(c.client.active_texture):index;};
    struct ArrayQueries {std::uint32_t enabled,pointer,binding;std::array<std::uint32_t,3> fields;};
    constexpr std::array<ArrayQueries,gl_extra_texture_array> array_queries{{
        {0x8074,0x808e,0x8896,{0x807a,0x807b,0x807c}},{0x8075,0x808f,0x8897,{0,0x807e,0x807f}},
        {0x8076,0x8090,0x8898,{0x8081,0x8082,0x8083}},{0x8078,0x8092,0x889a,{0x8088,0x8089,0x808a}},
        {0x8079,0x8093,0x889b,{0,0,0x808c}},{0x8077,0x8091,0x8899,{0,0x8085,0x8086}},
        {0x8457,0x8456,0x889d,{0,0x8454,0x8455}},{0x845e,0x845d,0x889c,{0x845a,0x845b,0x845c}}
    }};
    const auto array_index=[&](std::uint32_t name){
        const auto it=std::ranges::find(array_queries,name,&ArrayQueries::enabled);
        return it==array_queries.end()?-1:static_cast<int>(client_array(static_cast<unsigned>(it-array_queries.begin())));
    };
    if(symbol=="glGetPointerv" && (d(0)==0x0df0 || d(0)==0x0df3)){
        // GL_FEEDBACK_BUFFER_POINTER／GL_SELECTION_BUFFER_POINTER 回報 glFeedbackBuffer／glSelectBuffer 收到的客體位址。
        memory.store(GuestAddress{arg(1)},memory.execution_mode()==ExecutionMode::X86?32:64,d(0)==0x0df0?c.feedback_buffer:c.select_buffer);return finish(0);
    }
    if(symbol=="glGetPointerv"){
        const auto it=std::ranges::find(array_queries,d(0),&ArrayQueries::pointer);
        if(it==array_queries.end())error(c,invalid_enum);
        else memory.store(GuestAddress{arg(1)},memory.execution_mode()==ExecutionMode::X86?32:64,
                          c.client.arrays[client_array(static_cast<unsigned>(it-array_queries.begin()))].pointer);
        return finish(0);
    }
    if(symbol=="glIsEnabled"){const auto i=array_index(d(0));if(i>=0)return finish(c.client.arrays[static_cast<std::size_t>(i)].enabled?1:0);}
    if(symbol=="glGetIntegerv" || symbol=="glGetFloatv" || symbol=="glGetDoublev" || symbol=="glGetBooleanv"){
        std::optional<std::uint32_t> answer;const auto pname=d(0);const auto enabled=array_index(pname);
        if(pname==0x84e1)answer=gl_texture0+c.client.active_texture;
        if(pname==0x84e2 || pname==0x8871)answer=fixed_texture_limit();
        if(enabled>=0)answer=c.client.arrays[static_cast<std::size_t>(enabled)].enabled?1U:0U;
        for(unsigned i=0;i<array_queries.size() && !answer;++i){
            const auto& query=array_queries[i];const auto& a=c.client.arrays[client_array(i)];
            if(pname==query.binding)answer=a.buffer?a.buffer->name:0;
            if(pname && pname==query.fields[0])answer=static_cast<std::uint32_t>(a.size);
            if(pname && pname==query.fields[1])answer=a.type;
            if(pname && pname==query.fields[2])answer=static_cast<std::uint32_t>(a.stride);
        }
        if(answer){const auto value=*answer;if(symbol=="glGetBooleanv")memory.store(GuestAddress{arg(1)},8,value?1:0);
            else if(symbol=="glGetFloatv")memory.store(GuestAddress{arg(1)},32,std::bit_cast<std::uint32_t>(static_cast<float>(value)));
            else if(symbol=="glGetDoublev")memory.store(GuestAddress{arg(1)},64,std::bit_cast<std::uint64_t>(static_cast<double>(value)));
            else memory.store(GuestAddress{arg(1)},32,value);return finish(0);}
    }
    if(symbol=="glEnableClientState" || symbol=="glDisableClientState"){
        if(d(0)==gl_primitive_restart_nv && c.native->programmable()){
            c.native->execute(GlOperation::PrimitiveRestartClientState,std::array<std::uint64_t,1>{symbol=="glEnableClientState"});
            return finish(0);
        }
        const auto i=array_index(d(0));if(i<0)error(c,invalid_enum);else c.client.arrays[static_cast<std::size_t>(i)].enabled=symbol=="glEnableClientState";return finish(0);
    }
    if(symbol=="glVertexPointer" || symbol=="glNormalPointer" || symbol=="glColorPointer" || symbol=="glTexCoordPointer"){
        const unsigned i=symbol=="glVertexPointer"?0U:symbol=="glNormalPointer"?1U:symbol=="glColorPointer"?2U:3U;
        const auto size=i==1?3:n(0),stride=n(i==1?1:2);const auto type=d(i==1?0:1);
        const bool packed=gl_vertex_2101010(type),bgra=i==2 && size==gl_bgra_array_size;
        const bool valid_type=packed || (i==0?(type==0x1402 || type==0x1404 || type==0x1406 || type==0x140a):i==1?(type==0x1400 || type==0x1402 || type==0x1404 || type==0x1406 || type==0x140a):i==2?type_size(type)!=0:(type==0x1402 || type==0x1404 || type==0x1406 || type==0x140a));
        if(!valid_type){error(c,invalid_enum);return finish(0);}
        if(stride<0 || (!bgra && (size<(i==0?2:i==2?3:1) || size>4))){error(c,invalid_value);return finish(0);}
        if((packed && i!=1 && size!=4 && !bgra) || (bgra && !packed && type!=0x1401)){
            error(c,invalid_operation);return finish(0);
        }
        auto buffer=c.native->bound_buffer(0x8892);const auto pointer=arg(i==1?2:3);
        if(c.vertex_array && !buffer && pointer){error(c,invalid_operation);return finish(0);}
        auto& a=c.client.arrays[client_array(i)];a.pointer=pointer;a.size=size;a.stride=stride;a.type=type;a.buffer=std::move(buffer);return finish(0);
    }
#include "windows_opengl_arrays.inc"
    const auto array_read=[&](const OpenGlArray& array,std::uint64_t offset,std::span<std::uint8_t> bytes){
        if(array.pointer>UINT64_MAX-offset){error(c,invalid_operation);return false;}offset+=array.pointer;
        if(array.buffer){if(array.buffer->mapping.blocks_use() || offset>array.buffer->contents().size() || bytes.size()>array.buffer->contents().size()-offset){error(c,invalid_operation);return false;}
            if(!bytes.empty())std::memcpy(bytes.data(),array.buffer->contents().data()+offset,bytes.size());}
        else if(!bytes.empty())memory.read(GuestAddress{offset},bytes);return true;
    };
    const auto array_element=[&](std::uint32_t index,const OpenGlArrayElementAttributes* generic=nullptr,bool generic_position=false){
        // ArrayElement 在 display list 編譯時擷取當時的 guest 陣列內容。
        constexpr auto sequence=[]{
            std::array<unsigned,gl_client_array_count> indices{2,1,3,4,5,gl_fog_coord_array,gl_secondary_color_array};
            for(unsigned unit=1;unit<gl_fixed_texture_units;++unit)indices[6+unit]=gl_texture_array(unit);
            return indices;
        }();
        for(const unsigned i:sequence){
            if(i==0 && generic){
                c.native->execute(GlOperation::ApplyArrayElementAttributes,{},
                    {reinterpret_cast<const std::uint8_t*>(generic->data()),sizeof(*generic)});
                if(generic_position)return;
            }
            const auto& a=c.client.arrays[i];if(!a.enabled)continue;
            const auto extent=gl_fixed_array_element_bytes(a),stride=a.stride?static_cast<std::uint32_t>(a.stride):extent;
            const auto offset=static_cast<std::uint64_t>(index)*stride;
            std::array<std::uint8_t,32> bytes{};
            if(!array_read(a,offset,std::span(bytes).first(extent)))return;
            const auto values=gl_fixed_array_values(i,a,std::span(bytes).first(extent));
            // 邊旗標陣列送 EdgeFlag，色彩索引陣列送 Indexd（不正規化）。
            if(i==4){c.native->execute(GlOperation::EdgeFlag,std::array<std::uint64_t,1>{values[0]!=0?1U:0U});continue;}
            if(i==5){c.native->execute(GlOperation::Indexd,std::array<std::uint64_t,1>{std::bit_cast<std::uint64_t>(values[0])});continue;}
            const auto input=std::as_bytes(std::span(values));
            const auto vector=std::span(reinterpret_cast<const std::uint8_t*>(input.data()),input.size());
            if(i>=gl_extra_texture_array){
                c.native->execute(GlOperation::MultiTexCoord4dv,std::array<std::uint64_t,1>{gl_texture0+gl_array_texture_unit(i)},vector);continue;
            }
            constexpr std::array<GlOperation,gl_extra_texture_array> operations{
                GlOperation::Vertex4dv,GlOperation::Normal3dv,GlOperation::Color4dv,GlOperation::TexCoord4dv,
                GlOperation::EdgeFlag,GlOperation::Indexd,GlOperation::FogCoorddv,GlOperation::SecondaryColor3dv};
            const auto op=operations[i];
            c.native->execute(op,{},vector);
        }
    };
    if(symbol=="glArrayElement"){
        const auto restart=c.native->programmable()?c.native->execute(GlOperation::PrimitiveRestartToken,std::array<std::uint64_t,1>{0}):0;
        if(gl_is_restart(d(0),restart)){c.native->execute(GlOperation::PrimitiveRestart);return finish(0);}
        if(n(0)<0){error(c,invalid_value);return finish(0);}
        OpenGlArrayElementAttributes generic{};
        unsigned enabled=0;
        if(c.native->programmable()){
            const auto prepared=c.native->execute(GlOperation::PrepareArrayElement,std::array<std::uint64_t,1>{d(0)},
                {},{reinterpret_cast<std::uint8_t*>(generic.data()),sizeof(generic)});
            if(!(prepared&gl_array_element_prepared))return finish(0);
            enabled=static_cast<unsigned>(prepared)&(gl_array_element_prepared-1);
        }
        const bool generic_position=(enabled&1U)!=0;
        const auto conventional=std::span(c.client.arrays).subspan(generic_position?1U:0U);
        if(std::ranges::any_of(conventional,[](const auto& a){return a.enabled && a.buffer && a.buffer->mapping.blocks_use();})){
            error(c,invalid_operation);return finish(0);
        }
        try{
            for(auto& sample:generic)
                if(sample.client_size)memory.read(GuestAddress{sample.client_address},std::span(sample.bytes).first(sample.client_size));
        }catch(const MemoryFault&){error(c,invalid_value);return finish(0);}
        array_element(d(0),enabled?&generic:nullptr,generic_position);
        return finish(0);
    }
#include "windows_opengl_draw.inc"
    // x64 前四個浮點引數在 XMM；x86 的雙精度引數佔兩格，由 WindowsCall 依 wide 遮罩讀取。
    const auto floating_argument=[&](unsigned i,bool wide)->std::uint64_t{
        if(memory.execution_mode()==ExecutionMode::X86 || i>=4)return arg(i);
        std::uint64_t value=0;for(unsigned k=0;k<(wide?8U:4U);++k)value|=std::uint64_t(state.xmm[i][k])<<(k*8);return value;};
#include "windows_opengl_vertex_array.inc"
    const auto send_vector=[&](GlOperation operation,const std::array<double,4>& vector){c.native->execute(operation,{},std::span(reinterpret_cast<const std::uint8_t*>(vector.data()),sizeof(vector)));};
    const auto has_pixel_unpack=[&]{return c.native->bound_buffer(0x88ec)!=nullptr;};
    const auto copy_pixel_input=[&](std::uint64_t pointer,std::size_t length,std::vector<std::uint8_t>& destination){
        destination.clear();
        const auto pixel_unpack=c.native->bound_buffer(0x88ec);
        if(!pixel_unpack){if(pointer && length)read_reusable(memory,pointer,length,destination);return true;}
        if(pixel_unpack->mapping.blocks_use() || pointer>pixel_unpack->contents().size() || length>pixel_unpack->contents().size()-pointer){error(c,invalid_operation);return false;}
        const auto first=pixel_unpack->contents().begin()+static_cast<std::ptrdiff_t>(pointer);
        destination.assign(first,first+static_cast<std::ptrdiff_t>(length));
        return true;
    };
    const auto write_pixel_pack=[&](std::uint64_t offset,std::span<const std::uint8_t> bytes){
        const std::array<std::uint64_t,3> write{0x88eb,offset,bytes.size()};
        const auto buffer=c.native->bound_buffer(0x88eb);
        if(c.native->execute(GlOperation::WritePixelBuffer,write,bytes))publish_buffer_read(buffer,offset,bytes.size());
    };
    const auto check_pixel_output=[&](std::uint64_t address,std::size_t length,unsigned alignment){
        const auto pack=c.native->bound_buffer(0x88eb);
        if(pack && (address%alignment || pack->mapping.blocks_use() || address>pack->contents().size() ||
                    length>pack->contents().size()-address)){
            error(c,invalid_operation);return false;
        }
        if(!pack && length){
            if(!address)return false;
            memory.check(GuestAddress{address},length,Access::Write);
        }
        return true;
    };
    const auto read_pixel_output=[&](std::uint64_t address,std::span<std::uint8_t> bytes){
        if(bytes.empty())return;
        const auto pack=c.native->bound_buffer(0x88eb);
        if(pack)std::copy_n(pack->contents().begin()+static_cast<std::ptrdiff_t>(address),bytes.size(),bytes.begin());
        else memory.read(GuestAddress{address},bytes);
    };
    const auto store_pixel_output=[&](std::uint64_t address,std::span<const std::uint8_t> bytes){
        if(bytes.empty())return;
        if(c.native->bound_buffer(0x88eb))write_pixel_pack(address,bytes);
        else memory.write(GuestAddress{address},bytes);
    };
    const auto copy_pixel_output=[&](GlOperation op,std::span<const std::uint64_t> values,std::uint64_t address,
                                     std::size_t length,unsigned alignment,bool preserve){
        if(!check_pixel_output(address,length,alignment))return;
        auto& bytes=c.output_scratch;
        bytes.resize(length);
        if(preserve)read_pixel_output(address,bytes);
        const auto written=c.native->execute(op,values,{},bytes);
        if(!length || written!=length)return;
        store_pixel_output(address,bytes);
    };
#include "windows_opengl_evaluators.inc"
#include "windows_opengl_texture1d.inc"
#include "windows_opengl_texgen.inc"
#include "windows_opengl_select.inc"
#include "windows_opengl_pixels.inc"
#include "windows_opengl_pixel_statistics.inc"
#include "windows_opengl_texture_palette.inc"
#include "windows_opengl_color_table.inc"
#include "windows_opengl_convolution.inc"
#include "windows_opengl_program_pipeline.inc"
    if(operation_in({GlOperation::ReadPixels})){
        const bool bounded=symbol=="glReadnPixels";
        if(n(2)<0 || n(3)<0 || (bounded && n(6)<0)){error(c,invalid_value);return finish(0);}
        auto width=n(2),height=n(3);
        if(d(4)!=0x1900 && gl_convolution_color_format(d(4))){
            const std::array<std::uint64_t,3> request{2,d(2),d(3)};
            const auto size=c.native->execute(GlOperation::ConvolutionExtent,request);
            width=static_cast<std::int32_t>(size>>32);
            height=static_cast<std::int32_t>(size);
        }
        if(const auto invalid=gl_depth_stencil_pixel_error(d(4),d(5))){error(c,invalid);return finish(0);}
        const auto length=pixel_bytes(c.client,width,height,d(4),d(5),true,{},bounded?SIZE_MAX:transfer_limit);
        if(!length){error(c,invalid_enum);return finish(0);}
        if(bounded && *length>d(6)){error(c,invalid_operation);return finish(0);}
        if(*length>transfer_limit){error(c,out_of_memory);return finish(0);}
        const std::array<std::uint64_t,6> values{d(0),d(1),d(2),d(3),d(4),d(5)};
        try{copy_pixel_output(GlOperation::ReadPixels,values,arg(bounded?7U:6U),*length,pixel_pack_alignment(d(5)),true);}
        catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    if(operation_in({GlOperation::GetUniformfv,GlOperation::GetUniformiv,GlOperation::GetUniformuiv,GlOperation::GetUniformdv})){
        const bool bounded=symbol.starts_with("glGetn");
        if(bounded && n(2)<0){error(c,invalid_value);return finish(0);}
        const auto width=found->operation==GlOperation::GetUniformdv?sizeof(double):sizeof(std::uint32_t);
        std::array<std::uint8_t,16*sizeof(double)> bytes{};
        const std::array<std::uint64_t,2> values{d(0),d(1)};
        const auto count=c.native->execute(found->operation,values,{},bytes);
        const auto size=count*width;
        if(bounded && size>d(2)){error(c,invalid_operation);return finish(0);}
        if(size)memory.write(GuestAddress{arg(bounded?3U:2U)},std::span(bytes).first(size));
        return finish(0);
    }
    if(operation_in({GlOperation::BindTextureBuffer})){
        if(!c.native->programmable()){error(c,invalid_operation);return finish(0);}
        const bool named=symbol.starts_with("glTextureBuffer"),multi=symbol=="glMultiTexBufferEXT";
        const bool explicit_target=(named && symbol.ends_with("EXT")) || multi;
        const bool ranged=symbol.find("Range")!=std::string_view::npos;
        const bool legacy=explicit_target || service.symbol=="glTexBufferEXT" || service.symbol=="glTexBufferARB";
        const auto format=explicit_target?2U:1U;
        const auto signed_pointer=[&](unsigned i){
            return memory.execution_mode()==ExecutionMode::X86?std::bit_cast<std::uint64_t>(static_cast<std::int64_t>(n(i))):arg(i);
        };
        const std::array<std::uint64_t,8> values{multi?gl_texture_unit:named?(explicit_target?gl_texture_named_ext:gl_texture_named):gl_texture_bound,
            named || multi?d(0):0U,explicit_target?d(1):named?0U:d(0),d(format),d(format+1),(ranged?1U:0U)|(legacy?2U:0U),
            ranged?signed_pointer(format+2):0U,ranged?signed_pointer(format+3):0U};
        c.native->execute(found->operation,values);
        return finish(0);
    }
    if(operation_in({GlOperation::TextureReadback}) || (c.native->programmable() &&
       (symbol=="glGetTexImage" || operation_in({GlOperation::GetCompressedTexImage})))){
        if(!c.native->programmable()){error(c,invalid_operation);return finish(0);}
        const bool compressed=symbol.find("Compressed")!=std::string_view::npos;
        const bool region=symbol.find("SubImage")!=std::string_view::npos;
        const bool ext=symbol.ends_with("EXT"),multi=symbol.find("MultiTex")!=std::string_view::npos;
        const bool named=symbol.find("Texture")!=std::string_view::npos;
        const auto selector=multi?gl_texture_unit:named?(ext?gl_texture_named_ext:gl_texture_named):gl_texture_bound;
        const unsigned level=ext?2U:1U,format=region?8U:level+1;
        const unsigned pointer=found?found->arguments-1U:4U;
        const bool sized=selector==gl_texture_named || symbol.starts_with("glGetn");
        if(sized && n(pointer-1)<0){error(c,invalid_value);return finish(0);}
        const auto address=arg(pointer);
        if(sized && n(pointer-1)<0){error(c,invalid_value);return finish(0);}
        const auto pack=c.native->bound_buffer(0x88eb);
        const auto flags=(compressed?gl_texture_read_compressed:0U)|(region?gl_texture_read_region:0U);
        const std::array<std::uint64_t,15> values{selector,selector?d(0):0U,ext?d(1):named?0U:d(0),d(level),flags,
            region?d(2):0U,region?d(3):0U,region?d(4):0U,region?d(5):0U,region?d(6):0U,region?d(7):0U,
            compressed?0U:d(format),compressed?0U:d(format+1),pack?address:0U,transfer_limit};
        try{
            const auto size=c.native->execute(GlOperation::TextureReadback,values);
            if(!size)return finish(0);
            if(sized && size>d(pointer-1)){error(c,invalid_operation);return finish(0);}
            // 壓縮區塊緊密排列。一般像素須保留 GL_PACK_* 跳過的客體位元組。
            copy_pixel_output(GlOperation::TextureReadback,values,address,static_cast<std::size_t>(size),
                              compressed?1U:pixel_pack_alignment(d(format+1)),!compressed);
        }catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
#include "windows_opengl_image_transfer.inc"
    if(operation_in({GlOperation::TextureImage})){
        if(!c.native->programmable()){error(c,invalid_operation);return finish(0);}
        const bool copy=symbol.starts_with("glCopy"),multi=symbol.find("MultiTex")!=std::string_view::npos;
        const unsigned dimensions=symbol.find("1D")!=std::string_view::npos?1U:symbol.find("2D")!=std::string_view::npos?2U:3U;
        const unsigned size=copy?6U:4U,border=size+dimensions;
        std::array<std::uint64_t,13> values{multi?gl_texture_unit:gl_texture_named_ext,d(0),d(1),dimensions,
            d(2),d(3),d(size),dimensions>=2?d(size+1):1U,dimensions==3?d(size+2):1U,
            d(border),d(copy?4U:border+1),d(copy?5U:border+2),copy?gl_image_copy:0U};
        try{
            auto& bytes=c.input_scratch;
            bytes.clear();
            values[12]|=gl_image_probe;
            if(!c.native->execute(GlOperation::TextureImage,values))return finish(0);
            values[12]&=~std::uint64_t{gl_image_probe};
            if(!copy){
                if(!gl_texture_image_proxy(d(1)) && (arg(border+3) || has_pixel_unpack())){
                    const auto depth=dimensions==3?std::optional{n(size+2)}:std::nullopt;
                    const auto count=pixel_bytes(c.client,n(size),dimensions>=2?n(size+1):1,d(border+1),d(border+2),false,depth);
                    if(!count){error(c,invalid_value);return finish(0);}
                    if(!copy_pixel_input(arg(border+3),*count,bytes))return finish(0);
                }
            }
            c.native->execute(GlOperation::TextureImage,values,bytes);
        }catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    if(found && found->operation==GlOperation::TextureSubImage){
        const bool ext=symbol.ends_with("EXT"),copy=symbol.starts_with("glCopy");
        const bool multi=symbol.find("MultiTex")!=std::string_view::npos;
        const unsigned dimensions=symbol.find("1D")!=std::string_view::npos?1U:symbol.find("2D")!=std::string_view::npos?2U:3U;
        const unsigned level=ext?2U:1U,extent=level+1+dimensions;
        const unsigned size=extent+(copy?2U:0U),format=extent+dimensions;
        const std::array<std::uint64_t,14> values{multi?gl_texture_unit:ext?gl_texture_named_ext:gl_texture_named,d(0),ext?d(1):0U,
            dimensions,d(level),d(level+1),dimensions>=2?d(level+2):0U,dimensions==3?d(level+3):0U,
            d(size),dimensions>=2?d(size+1):1U,dimensions==3 && !copy?d(size+2):1U,
            d(copy?extent:format),d(copy?extent+1:format+1),copy?gl_subimage_copy:0U};
        try{
            auto& bytes=c.input_scratch;
            bytes.clear();
            if(!copy){
                auto probe=values;
                probe[13]|=gl_subimage_probe;
                if(!c.native->execute(found->operation,probe))return finish(0);
                if(arg(format+2) || has_pixel_unpack()){
                    const auto depth=dimensions==3?std::optional{n(size+2)}:std::nullopt;
                    const auto count=pixel_bytes(c.client,n(size),dimensions>=2?n(size+1):1,d(format),d(format+1),false,depth);
                    if(!count){error(c,invalid_value);return finish(0);}
                    if(!copy_pixel_input(arg(format+2),*count,bytes))return finish(0);
                }
            }
            c.native->execute(found->operation,values,bytes);
        }catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    if(operation_in({GlOperation::CompressedTexImage,GlOperation::CompressedTexSubImage,GlOperation::GetCompressedTexImage})){
        try{
            if(found->operation==GlOperation::GetCompressedTexImage){
                const std::array<std::uint64_t,2> values{d(0),d(1)};
                const auto size=c.native->execute(found->operation,values);
                if(!size)return finish(0);
                if(size>transfer_limit){error(c,invalid_value);return finish(0);}
                const auto pack=c.native->bound_buffer(0x88eb);
                if(pack && (pack->mapping.blocks_use() || arg(2)>pack->contents().size() || size>pack->contents().size()-arg(2))){error(c,invalid_operation);return finish(0);}
                if(!pack){if(!arg(2))return finish(0);memory.check(GuestAddress{arg(2)},size,Access::Write);}
                auto& bytes=c.output_scratch;
                bytes.resize(static_cast<std::size_t>(size));
                if(c.native->execute(found->operation,values,{},bytes)!=size)return finish(0);
                if(pack)write_pixel_pack(arg(2),bytes);
                else memory.write(GuestAddress{arg(2)},bytes);
                return finish(0);
            }
            const bool sub=found->operation==GlOperation::CompressedTexSubImage;
            const bool named=symbol.starts_with("glCompressedTexture"),multi=symbol.starts_with("glCompressedMultiTex");
            const bool ext=(named || multi) && symbol.ends_with("EXT");
            const unsigned dimensions=symbol.find("1D")!=std::string_view::npos?1U:symbol.find("2D")!=std::string_view::npos?2U:3U;
            const unsigned size_index=found->arguments-2;
            const unsigned level=ext?2U:1U,extent=sub?level+1+dimensions:level+2;
            const auto format=sub?d(size_index-1):d(level+1);
            const auto width=d(extent),height=dimensions>=2?d(extent+1):1U,depth=dimensions==3?d(extent+2):1U;
            const auto size=d(size_index);
            if(size>transfer_limit){error(c,invalid_value);return finish(0);}
            const auto target=ext?d(1):named?0U:d(0);
            if(service.symbol.ends_with("OES") && (target!=0x806f || (!sub && d(size_index-1)))){
                error(c,target!=0x806f?invalid_enum:invalid_value);return finish(0);
            }
            const bool proxy=!sub && gl_texture_image_proxy(target);
            const auto unpack=c.native->bound_buffer(0x88ec);
            const auto pointer=arg(size_index+1);
            const std::array<std::uint64_t,15> values{target,d(level),format,width,height,depth,sub?0U:d(size_index-1),
                sub?d(level+1):0U,sub && dimensions>=2?d(level+2):0U,sub && dimensions==3?d(level+3):0U,
                size,dimensions,unpack || pointer?1U:0U,multi?gl_texture_unit:named?(ext?gl_texture_named_ext:gl_texture_named):gl_texture_bound,
                named || multi?d(0):0U};
            // 先驗證尺寸、格式與區塊範圍，遇到不合法的參數或 proxy 不讀取客體位址。
            if(c.native->programmable()){
                auto probe=values;
                probe[12]|=2;
                if(!c.native->execute(found->operation,probe))return finish(0);
            }
            std::span<const std::uint8_t> data;
            if(!proxy && unpack){
                if(unpack->mapping.blocks_use() || pointer>unpack->contents().size() || size>unpack->contents().size()-pointer){error(c,invalid_operation);return finish(0);}
                data=std::span<const std::uint8_t>(unpack->contents()).subspan(static_cast<std::size_t>(pointer),size);
            }else if(!proxy && pointer && size){
                auto& bytes=c.input_scratch;
                read_reusable(memory,pointer,size,bytes);
                data=bytes;
            }
            c.native->execute(found->operation,values,data);
        }catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    if(operation_in({GlOperation::GetIntegerv,GlOperation::GetFloatv,GlOperation::GetDoublev,GlOperation::GetBooleanv,GlOperation::GetInteger64v}) &&
       (d(0)==0x86a3 || d(0)==gl_rb_modes_nv || d(0)==gl_rb_modes_amd)){
        const auto pname=d(0);
        const unsigned components=pname==gl_rb_modes_nv?2U:pname==gl_rb_modes_amd?3U:1U;
        const std::array<std::uint64_t,1> count_query{pname-1U},formats_query{pname};
        std::uint32_t count=0;
        c.native->execute(GlOperation::GetIntegerv,count_query,{},std::span(reinterpret_cast<std::uint8_t*>(&count),4));
        if(!count)return finish(0);
        if(count>transfer_limit/(8*components)){error(c,out_of_memory);return finish(0);}
        const unsigned unit=found->operation==GlOperation::GetBooleanv?1U:
            found->operation==GlOperation::GetDoublev || found->operation==GlOperation::GetInteger64v?8U:4U;
        auto& out=c.output_scratch;
        out.resize(static_cast<std::size_t>(count)*components*unit);
        const auto result=c.native->execute(found->operation,formats_query,{},out);
        if(result || pname==0x86a3)memory.write(GuestAddress{arg(1)},out);
        return finish(0);
    }
    if(symbol=="glGetTexImage"){
        // 先查層級尺寸；GL_PACK_* 的留白保留客體原有內容。
        const bool volume=d(0)==0x806f;
        if(!volume && d(0)!=0xde0 && d(0)!=0xde1 && !gl_is_cube_face(d(0))){error(c,invalid_enum);return finish(0);}if(n(1)<0){error(c,invalid_value);return finish(0);}
        const auto level_size=[&](std::uint32_t pname){std::array<std::uint8_t,4> value{};const std::array<std::uint64_t,4> query{d(0),d(1),pname,0};c.native->execute(GlOperation::GetTexLevelParameteriv,query,{},value);std::int32_t result;std::memcpy(&result,value.data(),4);return result;};
        const auto width=level_size(0x1000),height=level_size(0x1001);if(width<=0 || height<=0)return finish(0);
        const auto depth=volume?std::optional{level_size(0x8071)}:std::nullopt;
        if(depth && *depth<=0)return finish(0);
        const auto bytes=pixel_bytes(c.client,width,height,d(2),d(3),true,depth);if(!bytes){error(c,invalid_enum);return finish(0);}
        auto& out=c.output_scratch;out.resize(*bytes);
        if(const auto pixel_pack=c.native->bound_buffer(0x88eb)){
            if(pixel_pack->mapping.blocks_use() || arg(4)>pixel_pack->contents().size() || *bytes>pixel_pack->contents().size()-arg(4)){error(c,invalid_operation);return finish(0);}
            std::copy_n(pixel_pack->contents().begin()+static_cast<std::ptrdiff_t>(arg(4)),*bytes,out.begin());
        }else if(arg(4) && *bytes)memory.read(GuestAddress{arg(4)},out);
        const std::array<std::uint64_t,4> values{d(0),d(1),d(2),d(3)};std::uint64_t written=0;
        try{written=c.native->execute(GlOperation::GetTexImage,values,{},out);}catch(const std::bad_alloc&){error(c,out_of_memory);return finish(0);}
        if(written){
            const auto pixels=std::span<const std::uint8_t>(out).first(static_cast<std::size_t>(std::min<std::uint64_t>(written,out.size())));
            if(c.native->bound_buffer(0x88eb))write_pixel_pack(arg(4),pixels);
            else if(arg(4))memory.write(GuestAddress{arg(4)},pixels);
        }
        return finish(0);
    }
    if(symbol=="glLineStipple" || symbol=="glPolygonStipple" || symbol=="glGetPolygonStipple" || symbol=="glGetnPolygonStipple"){
        // glLineStipple(factor, pattern)；glPolygonStipple／glGetPolygonStipple(mask)：32×32 位元圖，依 GL_UNPACK_*／GL_PACK_* 版面讀寫。
        try{
            if(symbol=="glLineStipple"){const std::array<std::uint64_t,2> values{d(0),d(1)&0xffffU};c.native->execute(GlOperation::LineStipple,values,{},{});return finish(0);}
            const bool get=symbol!="glPolygonStipple",bounded=symbol=="glGetnPolygonStipple";
            if(bounded && n(0)<0){error(c,invalid_value);return finish(0);}
            const auto bytes=pixel_bytes(c.client,32,32,0x1900,0x1a00,get,{},bounded?SIZE_MAX:transfer_limit);
            if(!bytes){error(c,invalid_value);return finish(0);}
            if(bounded && *bytes>d(0)){error(c,invalid_operation);return finish(0);}
            if(*bytes>transfer_limit){error(c,out_of_memory);return finish(0);}
            if(!get){auto& input=c.input_scratch;read_reusable(memory,arg(0),*bytes,input);c.native->execute(GlOperation::PolygonStipple,{},input,{});return finish(0);}
            copy_pixel_output(GlOperation::GetPolygonStipple,{},arg(bounded?1U:0U),*bytes,1,true);
        }catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    if(symbol=="glClipPlane" || symbol=="glGetClipPlane"){
        // (plane, equation)：方程式為 4 個 double；平面編號與眼座標轉換由後端處理。
        if(d(0)<0x3000 || d(0)>=0x3008){error(c,invalid_enum);return finish(0);}
        const std::array<std::uint64_t,1> values{d(0)};
        try{
            if(symbol=="glClipPlane"){auto& input=c.input_scratch;read_reusable(memory,arg(1),32,input);c.native->execute(GlOperation::ClipPlane,values,input,{});}
            else {std::array<std::uint8_t,32> equation{};if(c.native->execute(GlOperation::GetClipPlane,values,{},equation)==4)memory.write(GuestAddress{arg(1)},equation);}
        }catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    if(variant){
        const unsigned first=gl_attribute_prefix(variant->attribute);
        if((variant->attribute==GlAttribute::Generic || variant->attribute==GlAttribute::GenericInteger) && d(0)>=16){error(c,invalid_value);return finish(0);}
        const auto unit=type_size(variant->type);const bool floating=variant->type==0x1406 || variant->type==0x140a;std::array<double,4> raw{};
        if(variant->packed){
            const auto type=d(first);
            if(!gl_vertex_2101010(type) || (first && (d(0)<gl_texture0 || d(0)-gl_texture0>=gl_fixed_texture_units))){
                error(c,invalid_enum);return finish(0);
            }
            const auto word=variant->vector?static_cast<std::uint32_t>(memory.load(GuestAddress{arg(first+1)},32)):d(first+1);
            const auto attribute=variant->attribute;
            const bool normalized=attribute==GlAttribute::Color || attribute==GlAttribute::SecondaryColor || attribute==GlAttribute::Normal;
            raw=gl_unpack_vertex_2101010(word,type,variant->count,normalized);
        }else for(unsigned i=0;i<variant->count;++i){
            if(variant->vector){const auto pointer=variant->attribute==GlAttribute::Rect?arg(i/2)+(i%2)*unit:arg(first)+static_cast<std::uint64_t>(i)*unit;raw[i]=gl_component(variant->type,memory.load(GuestAddress{pointer},static_cast<std::uint8_t>(unit*8)));}
            else raw[i]=gl_component(variant->type,floating?floating_argument(first+i,variant->type==0x140a):arg(first+i));
        }
        const auto count=variant->count;
        switch(variant->attribute){
        case GlAttribute::Generic:{
            std::array<std::uint64_t,5> values{d(0),0,0,0,std::bit_cast<std::uint32_t>(1.f)};
            for(unsigned i=0;i<count;++i){
                const auto value=variant->normalized?gl_legacy_normalized_attribute(variant->type,raw[i]):raw[i];
                values[i+1]=std::bit_cast<std::uint32_t>(static_cast<float>(value));
            }
            c.native->execute(GlOperation::VertexAttrib4f,values);
            break;
        }
        case GlAttribute::GenericInteger:{
            std::array<std::uint64_t,6> values{d(0),(variant->type&1U)?0x1405U:0x1404U,0,0,0,1};
            for(unsigned i=0;i<count;++i)values[i+2]=static_cast<std::uint32_t>(static_cast<std::int64_t>(raw[i]));
            c.native->execute(GlOperation::VertexAttribI4,values);
            break;
        }
        case GlAttribute::Vertex:send_vector(GlOperation::Vertex4dv,{raw[0],raw[1],count>2?raw[2]:0.,count>3?raw[3]:1.});break;
        case GlAttribute::RasterPos:send_vector(GlOperation::RasterPos4dv,{raw[0],raw[1],count>2?raw[2]:0.,count>3?raw[3]:1.});break;
        case GlAttribute::WindowPos:{
            if(count<4)raw[3]=1.;
            const std::array<std::uint64_t,1> mode{symbol.ends_with("MESA")?1U:0U};
            c.native->execute(GlOperation::WindowPos4dv,mode,std::span(reinterpret_cast<const std::uint8_t*>(raw.data()),sizeof(raw)));
            break;
        }
        case GlAttribute::TexCoord:send_vector(GlOperation::TexCoord4dv,{raw[0],count>1?raw[1]:0.,count>2?raw[2]:0.,count>3?raw[3]:1.});break;
        case GlAttribute::MultiTexCoord:
            if(count<4)raw[3]=1.;
            c.native->execute(GlOperation::MultiTexCoord4dv,std::array<std::uint64_t,1>{d(0)},
                              std::span(reinterpret_cast<const std::uint8_t*>(raw.data()),sizeof(raw)));
            break;
        case GlAttribute::Color:{std::array<double,4> color{0,0,0,1};for(unsigned i=0;i<count;++i)color[i]=gl_normalized(variant->type,raw[i]);send_vector(GlOperation::Color4dv,color);break;}
        case GlAttribute::Normal:send_vector(GlOperation::Normal3dv,{gl_normalized(variant->type,raw[0]),gl_normalized(variant->type,raw[1]),gl_normalized(variant->type,raw[2]),0.});break;
        case GlAttribute::FogCoord:send_vector(GlOperation::FogCoorddv,{raw[0],0.,0.,0.});break;
        case GlAttribute::SecondaryColor:{
            for(unsigned i=0;i<3;++i)raw[i]=gl_legacy_normalized_attribute(variant->type,raw[i]);
            send_vector(GlOperation::SecondaryColor3dv,raw);break;}
        case GlAttribute::Index:c.native->execute(GlOperation::Indexd,std::array<std::uint64_t,1>{std::bit_cast<std::uint64_t>(raw[0])});break;
        case GlAttribute::EdgeFlag:c.native->execute(GlOperation::EdgeFlag,std::array<std::uint64_t,1>{raw[0]!=0?1U:0U});break;
        case GlAttribute::Rect:
            // glRect 等同以四個角點的 glBegin(GL_POLYGON)／glEnd。
            c.native->execute(GlOperation::Begin,std::array<std::uint64_t,1>{9});
            for(const auto& corner:std::array<std::array<double,2>,4>{{{raw[0],raw[1]},{raw[2],raw[1]},{raw[2],raw[3]},{raw[0],raw[3]}}})send_vector(GlOperation::Vertex4dv,{corner[0],corner[1],0.,1.});
            c.native->execute(GlOperation::End);++c.draws;break;
        }
        return finish(0);
    }
    if(!found)throw HostCallFault("未知 OpenGL 服務");
    // 雙精度變換與矩陣依 GL 規則轉成單精度，沿用 float 版本的操作。
    if(symbol=="glTranslated" || symbol=="glRotated" || symbol=="glScaled"){
        std::array<std::uint64_t,4> floats{};for(unsigned i=0;i<service.arguments;++i)floats[i]=std::bit_cast<std::uint32_t>(static_cast<float>(std::bit_cast<double>(floating_argument(i,true))));
        c.native->execute(found->operation,std::span(floats).first(service.arguments));return finish(0);
    }
    const bool transpose=symbol.starts_with("glLoadTransposeMatrix") || symbol.starts_with("glMultTransposeMatrix");
    if(transpose || symbol=="glLoadMatrixd" || symbol=="glMultMatrixd"){
        std::array<float,16> matrix{};
        if(symbol.ends_with('d')){
            std::array<double,16> source{};
            memory.read(GuestAddress{arg(0)},std::span(reinterpret_cast<std::uint8_t*>(source.data()),sizeof(source)));
            for(unsigned i=0;i<source.size();++i)matrix[i]=static_cast<float>(source[i]);
        }else memory.read(GuestAddress{arg(0)},std::span(reinterpret_cast<std::uint8_t*>(matrix.data()),sizeof(matrix)));
        if(transpose)matrix=gl_transpose_matrix(matrix);
        c.native->execute(found->operation,{},std::span(reinterpret_cast<const std::uint8_t*>(matrix.data()),sizeof(matrix)));return finish(0);
    }
    if(operation_in({GlOperation::BindImageTexture,GlOperation::BindImageTextures})){
        if(c.beginning || !c.native->programmable()){error(c,invalid_operation);return finish(0);}
        try{
            if(found->operation==GlOperation::BindImageTexture){
                const std::array<std::uint64_t,7> values{d(0),d(1),d(2),d(3)&0xffU,d(4),d(5),d(6)};
                c.native->execute(found->operation,values);
            }else{
                if(n(1)<0){error(c,invalid_value);return finish(0);}
                if(d(0)>gl_image_unit_count || d(1)>gl_image_unit_count-d(0)){error(c,invalid_operation);return finish(0);}
                const std::array<std::uint64_t,2> values{d(0),d(1)};
                if(arg(2) && d(1)){
                    auto& input=c.input_scratch;
                    read_reusable(memory,arg(2),static_cast<std::size_t>(d(1))*sizeof(std::uint32_t),input);
                    c.native->execute(found->operation,values,input);
                }else c.native->execute(found->operation,values);
            }
        }catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    if(found && found->operation==GlOperation::BindTextureUnits){
        try{
            if(symbol=="glBindMultiTextureEXT"){
                const std::array<std::uint64_t,4> values{1,d(0),d(1),d(2)};
                c.native->execute(found->operation,values);
            }else if(symbol=="glBindTextureUnit"){
                if(d(0)>=gl_texture_unit_count){error(c,invalid_value);return finish(0);}
                const std::uint32_t name=d(1);
                const std::array<std::uint64_t,3> values{0,d(0),1};
                c.native->execute(found->operation,values,{reinterpret_cast<const std::uint8_t*>(&name),sizeof(name)});
            }else{
                if(n(1)<0){error(c,invalid_value);return finish(0);}
                if(d(0)>gl_texture_unit_count || d(1)>gl_texture_unit_count-d(0)){error(c,invalid_operation);return finish(0);}
                const std::array<std::uint64_t,3> values{0,d(0),d(1)};
                if(arg(2) && d(1)){
                    auto& input=c.input_scratch;
                    read_reusable(memory,arg(2),static_cast<std::size_t>(d(1))*4,input);
                    c.native->execute(found->operation,values,input);
                }else c.native->execute(found->operation,values);
            }
        }catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    if(operation_in({GlOperation::GenSamplers,GlOperation::DeleteSamplers,GlOperation::IsSampler,
                     GlOperation::BindSampler,GlOperation::BindSamplers})){
        if(!c.native->programmable()){error(c,invalid_operation);return finish(0);}
        const auto op=found->operation;
        const std::array<std::uint64_t,2> values{d(0),op==GlOperation::IsSampler?0U:d(1)};
        try{
            if(op==GlOperation::IsSampler || op==GlOperation::BindSampler)return finish(c.native->execute(op,values));
            const bool batch_bind=op==GlOperation::BindSamplers;
            const auto count=batch_bind?d(1):d(0);
            if(count>INT32_MAX){error(c,invalid_value);return finish(0);}
            if(batch_bind && (d(0)>gl_texture_unit_count || count>gl_texture_unit_count-d(0))){error(c,invalid_operation);return finish(0);}
            if(op==GlOperation::GenSamplers && count>gl_sampler_object_limit){error(c,out_of_memory);return finish(0);}
            const auto length=std::uint64_t{count}*sizeof(std::uint32_t);
            if(length>transfer_limit){error(c,invalid_value);return finish(0);}
            if(!count)return finish(0);
            const auto address=arg(batch_bind?2U:1U);
            if(op==GlOperation::GenSamplers){
                memory.check(GuestAddress{address},length,Access::Write);
                auto& output=c.output_scratch;
                output.resize(static_cast<std::size_t>(length));
                if(c.native->execute(op,values,{},output)==count)memory.write(GuestAddress{address},output);
            }else if(batch_bind && !address)c.native->execute(op,values);
            else{
                auto& input=c.input_scratch;
                read_reusable(memory,address,length,input);
                c.native->execute(op,values,input);
            }
        }catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    const bool legacy_tex_parameter=operation_in({GlOperation::TexParameterf,GlOperation::TexParameteri,
        GlOperation::TexParameterfv,GlOperation::GetTexParameterfv,GlOperation::GetTexParameteriv});
    if(operation_in({GlOperation::SetTextureParameter,GlOperation::QueryTextureParameter}) ||
       (legacy_tex_parameter && c.native->programmable())){
        const bool query=symbol.starts_with("glGet"),multi=symbol.find("MultiTexParameter")!=std::string_view::npos;
        const bool sampler=symbol.find("SamplerParameter")!=std::string_view::npos;
        const bool named=symbol.find("TextureParameter")!=std::string_view::npos,ext=symbol.ends_with("EXT");
        if(sampler && !c.native->programmable()){error(c,invalid_operation);return finish(0);}
        const auto selector=sampler?gl_named_sampler:multi?gl_texture_unit:named?(ext?gl_texture_named_ext:gl_texture_named):gl_texture_bound;
        const auto pname_index=multi || (named && ext)?2U:1U;
        const auto pname=d(pname_index);
        const auto count=sampler?gl_sampler_parameter_count(pname):gl_texture_parameter_count(pname);
        auto suffix=symbol;
        if(ext)suffix.remove_suffix(3);
        const bool vector=suffix.ends_with('v');
        const auto type=suffix.ends_with("Iuiv")?gl_texture_unsigned:suffix.ends_with("Iiv")?gl_texture_signed:
            suffix.ends_with('f') || suffix.ends_with("fv")?gl_texture_float:gl_texture_integer;
        if(!count || (!vector && count!=1)){error(c,invalid_enum);return finish(0);}
        const std::array<std::uint64_t,5> values{selector,selector?d(0):0U,
            multi || (named && ext)?d(1):named?0U:d(0),pname,type};
        std::array<std::uint32_t,4> parameters{};
        const auto bytes=std::span(reinterpret_cast<std::uint8_t*>(parameters.data()),count*4U);
        const auto index=pname_index+1;
        if(query){
            if(c.native->execute(GlOperation::QueryTextureParameter,values,{},bytes))
                memory.write(GuestAddress{arg(index)},bytes);
        }else{
            if(sampler && vector && !c.native->execute(GlOperation::IsSampler,std::array<std::uint64_t,1>{d(0)})){
                error(c,invalid_operation);
                return finish(0);
            }
            if(vector)memory.read(GuestAddress{arg(index)},bytes);
            else parameters[0]=type==gl_texture_float?static_cast<std::uint32_t>(floating_argument(index,false)):d(index);
            c.native->execute(GlOperation::SetTextureParameter,values,bytes);
        }
        return finish(0);
    }
    // Light／Material／Fog／LightModel 與舊後端的 TexParameter：將客體的參數轉成宿主 GL 操作。
    // 整數色彩參數依有號正規化，其他整數直接轉換。
    const bool parameter_family=symbol=="glLightf" || symbol=="glLighti" || symbol=="glLightiv" || symbol=="glMateriali" || symbol=="glMaterialiv" || symbol=="glFogiv" ||
        symbol.starts_with("glLightModel") || symbol=="glTexParameterfv" || symbol=="glTexParameteriv";
    if(parameter_family){
        const bool leading=symbol.starts_with("glLight") && !symbol.starts_with("glLightModel");const bool texture=symbol.starts_with("glTexParameter");
        const unsigned name_index=leading || texture || symbol.starts_with("glMaterial")?1U:0U;const auto pname=d(name_index);
        const bool vector=symbol.ends_with('v');const bool integer=symbol.ends_with("i") || symbol.ends_with("iv");
        unsigned count=symbol.starts_with("glLightModel")?light_model_values(pname):symbol.starts_with("glFog")?fog_values(pname):symbol.starts_with("glMaterial")?material_values(pname):texture?(pname==0x1004?4U:1U):light_values(pname);
        if(!count || (!vector && count!=1) || (symbol=="glMateriali" && pname!=0x1601)){error(c,invalid_enum);return finish(0);}
        std::array<float,4> parameters{};const auto source=arg(name_index+1);
        for(unsigned i=0;i<count;++i){
            double value=0;
            if(vector){const auto raw=memory.load(GuestAddress{source+i*4ULL},32);value=integer?gl_component(0x1404,raw):gl_component(0x1406,raw);}
            else value=integer?gl_component(0x1404,arg(name_index+1)):gl_component(0x1406,floating_argument(name_index+1,false));
            parameters[i]=static_cast<float>(integer && color_parameter(pname)?gl_normalized(0x1404,value):value);
        }
        const auto data=std::span(reinterpret_cast<const std::uint8_t*>(parameters.data()),count*4U);
        if(texture && pname!=0x1004){
            // 純量貼圖參數交給既有的 f／i 操作；整數優先權由後端正規化。
            const auto value=integer?static_cast<std::uint64_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{source},32))):std::uint64_t{std::bit_cast<std::uint32_t>(parameters[0])};
            c.native->execute(found->operation,std::array<std::uint64_t,3>{d(0),pname,value});return finish(0);
        }
        if(texture){c.native->execute(GlOperation::TexParameterfv,std::array<std::uint64_t,2>{d(0),pname},data);return finish(0);}
        if(name_index)c.native->execute(found->operation,std::array<std::uint64_t,2>{d(0),pname},data);else c.native->execute(found->operation,std::array<std::uint64_t,1>{pname},data);
        return finish(0);
    }
    if(symbol=="glGetLightfv" || symbol=="glGetLightiv" || symbol=="glGetMaterialfv" || symbol=="glGetMaterialiv"){
        // 先驗證光源／面與 pname，後端不會失敗；整數版本的色彩依線性對應，其他值四捨五入。
        const bool light=symbol.starts_with("glGetLight");const auto pname=d(1);const auto count=light?light_values(pname):(pname==0x1602?0U:material_values(pname));
        if(!count || (light?(d(0)<0x4000 || d(0)>0x4007):(d(0)!=0x404 && d(0)!=0x405))){error(c,invalid_enum);return finish(0);}
        memory.check(GuestAddress{arg(2)},count*4U,Access::Write);std::array<float,4> result{};
        c.native->execute(found->operation,std::array<std::uint64_t,2>{d(0),pname},{},std::span(reinterpret_cast<std::uint8_t*>(result.data()),sizeof(result)));
        for(unsigned i=0;i<count;++i){const auto at=GuestAddress{arg(2)+i*4ULL};
            if(symbol.ends_with("fv"))memory.store(at,32,std::bit_cast<std::uint32_t>(result[i]));else memory.store(at,32,static_cast<std::uint32_t>(gl_integer(result[i],color_parameter(pname))));}
        return finish(0);
    }
    if(symbol=="glAreTexturesResident"){
        // 貼圖都在 GPU 記憶體中：全部常駐時依規格回 TRUE 且不寫 residences；名稱 0 或不存在為 INVALID_VALUE。
        if(n(0)<0){error(c,invalid_value);return finish(0);}const auto names=read_bytes(memory,arg(1),static_cast<std::uint64_t>(d(0))*4);
        for(std::size_t i=0;i<names.size();i+=4){std::uint32_t name;std::memcpy(&name,names.data()+i,4);if(!name || !c.native->execute(GlOperation::IsTexture,std::array<std::uint64_t,1>{name})){error(c,invalid_value);return finish(0);}}
        return finish(1);
    }
    if(symbol=="glBlitNamedFramebuffer"){
        if(!c.native->programmable()){error(c,invalid_operation);return finish(0);}
        std::array<std::uint64_t,12> values{};
        for(unsigned i=0;i<10;++i)values[i]=d(i+2);
        values[10]=d(0);
        values[11]=d(1);
        c.native->execute(GlOperation::BlitFramebuffer,values);
        return finish(0);
    }
    const bool framebuffer_parameters=operation_in({GlOperation::FramebufferParameter,GlOperation::GetFramebufferParameter});
    const bool framebuffer_invalidate=operation_in({GlOperation::InvalidateFramebuffer});
    const bool framebuffer_selection=operation_in({GlOperation::DrawBuffer,GlOperation::DrawBuffers,GlOperation::ReadBuffer});
    const bool framebuffer_renderbuffer=operation_in({GlOperation::FramebufferRenderbuffer});
    if(framebuffer_parameters || framebuffer_invalidate || framebuffer_selection || framebuffer_renderbuffer){
        const bool ext=symbol.ends_with("EXT");
        const bool named=symbol.find("Named")!=std::string_view::npos || (framebuffer_selection && ext);
        if(c.native->programmable()){
            const auto operation=found->operation;
            const unsigned selector=named?(ext?(framebuffer_parameters?gl_framebuffer_parameter_ext:gl_framebuffer_named_ext):
                gl_framebuffer_named):gl_framebuffer_bound;
            const unsigned base=(!named && framebuffer_selection)?0U:1U;
            const auto reference=base?d(0):0U;
            try{
                if(framebuffer_parameters){
                    const std::array<std::uint64_t,4> values{selector,reference,d(1),
                        operation==GlOperation::FramebufferParameter?d(2):0U};
                    if(operation==GlOperation::FramebufferParameter)c.native->execute(operation,values);
                    else{
                        std::array<std::uint8_t,4> value{};
                        if(c.native->execute(operation,values,{},value))memory.write(GuestAddress{arg(2)},value);
                    }
                }else if(framebuffer_renderbuffer){
                    const std::array<std::uint64_t,5> values{selector,reference,d(1),d(2),d(3)};
                    c.native->execute(operation,values);
                }else if(framebuffer_invalidate || operation==GlOperation::DrawBuffers){
                    const auto count=d(base);
                    if(count>INT32_MAX || (!framebuffer_invalidate && count>gl_draw_buffer_count) ||
                       std::uint64_t{count}*sizeof(std::uint32_t)>transfer_limit){error(c,invalid_value);return finish(0);}
                    const bool sub=framebuffer_invalidate && service.arguments==7;
                    const bool discard=framebuffer_invalidate && symbol.starts_with("glDiscard");
                    if(sub && (n(5)<0 || n(6)<0)){error(c,invalid_value);return finish(0);}
                    auto& input=c.input_scratch;
                    input.clear();
                    if(count)read_reusable(memory,arg(base+1),std::uint64_t{count}*sizeof(std::uint32_t),input);
                    if(framebuffer_invalidate){
                        const std::array<std::uint64_t,7> values{selector,reference,sub?1U:discard?2U:0U,
                            sub?d(3):0U,sub?d(4):0U,sub?d(5):0U,sub?d(6):0U};
                        c.native->execute(operation,values,input);
                    }else c.native->execute(operation,std::array<std::uint64_t,3>{selector,reference,count},input);
                }else c.native->execute(operation,std::array<std::uint64_t,3>{selector,reference,d(base)});
            }catch(const std::bad_alloc&){error(c,out_of_memory);}
            return finish(0);
        }
        if(named || framebuffer_parameters || framebuffer_invalidate){error(c,invalid_operation);return finish(0);}
    }
    if(operation_in({GlOperation::WriteUniform})){
        if(!c.native->programmable()){error(c,invalid_operation);return finish(0);}
        const auto& format=found->uniform;
        const unsigned location=format.named?1U:0U,first=location+1;
        const bool matrix=format.columns>1;
        const unsigned count=format.scalar?1U:d(first);
        if(count>INT32_MAX){error(c,invalid_value);return finish(0);}
        const unsigned flags=(format.named?gl_uniform_named:0U)|
            (matrix && (d(first+1)&0xffU)?gl_uniform_transpose:0U);
        const std::array<std::uint64_t,7> values{format.named?d(0):0U,d(location),count,
            format.rows,format.columns,format.type,flags};
        try{
            if(format.scalar){
                const auto width=gl_uniform_scalar_size(format.type);
                const bool floating=format.type==0x1406 || format.type==0x140a;
                std::array<std::uint8_t,4*sizeof(std::uint64_t)> bytes{};
                for(unsigned i=0;i<format.rows;++i){
                    const std::uint64_t word=floating?floating_argument(first+i,width==8):d(first+i);
                    std::memcpy(bytes.data()+i*width,&word,width);
                }
                c.native->execute(GlOperation::WriteUniform,values,std::span(bytes).first(format.rows*width));
            }else{
                auto probe=values;
                probe[6]|=gl_uniform_probe;
                const auto required=c.native->execute(GlOperation::WriteUniform,probe);
                if(!required)return finish(0);
                const auto length=required-1;
                if(length>transfer_limit){error(c,invalid_value);return finish(0);}
                auto& bytes=c.input_scratch;
                bytes.clear();
                if(length)read_reusable(memory,arg(first+(matrix?2U:1U)),length,bytes);
                c.native->execute(GlOperation::WriteUniform,values,bytes);
            }
        }catch(const std::bad_alloc&){error(c,out_of_memory);}
        return finish(0);
    }
    std::array<std::uint64_t,10> values{};for(unsigned i=0;i<service.arguments;++i)values[i]=(found->float_mask|found->double_mask)&(1U<<i)?floating_argument(i,(found->double_mask&(1U<<i))!=0):arg(i);
    // 單精度 glClearDepthf／glDepthRangef 轉成既有操作的雙精度位元；glBlendEquation 兩個方程式相同；
    // glFramebufferTextureLayer 以 textarget 0 表示依貼圖型別附加圖層。
    if(symbol=="glClearDepthf" || symbol=="glDepthRangef")for(unsigned i=0;i<service.arguments;++i)values[i]=std::bit_cast<std::uint64_t>(static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(values[i]))));
    if(symbol=="glBlendEquation")values[1]=values[0];
    if(symbol=="glBlendEquationi")values[2]=values[1];
    if(symbol=="glBlendFunci"){values[3]=values[1];values[4]=values[2];}
    if(symbol=="glBindFragDataLocation")values[2]=0;
    const auto& imported=service.symbol;
    const auto operation=found->operation;
#include "windows_opengl_viewports.inc"
    if(operation==GlOperation::TextureStorage){
        const bool named=symbol.starts_with("glTexture"),ext=symbol.ends_with("EXT");
        const unsigned dimensions=symbol.find("1D")!=std::string_view::npos?1U:symbol.find("2D")!=std::string_view::npos?2U:3U;
        const unsigned first=ext?2U:1U;
        values={named?(ext?gl_texture_named_ext:gl_texture_named):gl_texture_bound,
            named?d(0):0U,ext?d(1):named?0U:d(0),dimensions,
            d(first),d(first+1),d(first+2),dimensions>1?d(first+3):1U,dimensions==3?d(first+4):1U};
    }
    if(operation==GlOperation::GenerateMipmap && symbol.starts_with("glGenerateTexture")){
        const bool ext=symbol.ends_with("EXT");
        values[0]=ext?d(1):0U;values[1]=ext?gl_texture_named_ext:gl_texture_named;values[2]=d(0);
    }
    if(operation==GlOperation::PrimitiveRestartIndex)values[1]=imported.ends_with("NV");
    if(operation==GlOperation::ClientWaitSync){
        const auto timeout=arg(2);
        const auto start=gl_sync_now_ns();
        const auto deadline=start+std::min(timeout,UINT64_MAX-start);
        try{
            if(!c.native->programmable())error(c,invalid_operation);
            const auto result=wait_opengl_sync(*c.native,arg(0),d(1),timeout,mapping_wake());
            if(!result.pending)return finish(static_cast<std::uint32_t>(result.status));
            const auto now=gl_sync_now_ns();
            const auto remaining=deadline>now?deadline-now:0;
            const auto ticks=remaining/100+(remaining%100!=0);
            ThreadWait wait;
            wait.kind=ThreadWaitKind::OpenGlSync;
            wait.handles.push_back(deadline); // GPU 完成時間和逾時使用同一個宿主單調時鐘。
            wait.deadline=deadline==UINT64_MAX?UINT64_MAX:runtime_.clock_ticks+std::min(ticks,UINT64_MAX-runtime_.clock_ticks);
            auto resumed=state;
            arg.return_to(resumed,static_cast<std::uint32_t>(OpenGlSyncResult::TimeoutExpired));
            host_task_waits_.insert_or_assign(threads_.current,result.pending);
            auto& thread=threads_.items.at(threads_.current);
            state=std::move(resumed);
            thread.wait=std::move(wait);
            thread.status=ThreadStatus::Waiting;
        }catch(const std::bad_alloc&){
            error(c,out_of_memory);
            return finish(static_cast<std::uint32_t>(OpenGlSyncResult::WaitFailed));
        }
        schedule(state,memory);
        return std::nullopt;
    }
    if(operation==GlOperation::GetSynciv){
        std::array<std::uint8_t,4> words{};
        if(!c.native->execute(operation,values,{},words))return finish(0);
        const auto count=n(2)>0?1U:0U;
        if(count)memory.check(GuestAddress{arg(4)},4,Access::Write);
        if(arg(3))memory.check(GuestAddress{arg(3)},4,Access::Write);
        if(count)memory.write(GuestAddress{arg(4)},words);
        if(arg(3))memory.store(GuestAddress{arg(3)},32,count);
        return finish(0);
    }
    if(operation==GlOperation::BeginConditionalRender){
        if(symbol=="glBeginConditionalRenderNVX"){values[1]=0x8e13;values[2]=2;}
        else values[2]=imported.ends_with("NV")?1:0;
    }
    if(operation==GlOperation::GenVertexArrays)values[1]=symbol=="glCreateVertexArrays";
    if(operation==GlOperation::GenQueries || operation==GlOperation::DeleteQueries)values[1]=imported.ends_with("ARB");
    if(operation==GlOperation::BlendEquationSeparatei || operation==GlOperation::BlendFuncSeparatei)
        values[operation==GlOperation::BlendEquationSeparatei?3:5]=(imported.ends_with("ARB") || imported.ends_with("AMD"))?invalid_enum:invalid_value;
    if(operation==GlOperation::Enablei || operation==GlOperation::Disablei || operation==GlOperation::IsEnabledi || operation==GlOperation::ColorMaski)
        values[operation==GlOperation::ColorMaski?5:2]=imported.ends_with("EXT")?invalid_operation:invalid_value;
    if(operation==GlOperation::GetDrawBufferStatei){
        // EXT 的布林狀態與 ARB 的混色參數各有不同的索引錯誤。
        const bool wide=symbol=="glGetInteger64i_v";
        const bool single=symbol=="glGetFloati_v",real64=symbol=="glGetDoublei_v";
        const auto write_real=[&](std::span<const double> numeric){
            if(real64)memory.write(GuestAddress{arg(2)}, {reinterpret_cast<const std::uint8_t*>(numeric.data()),numeric.size_bytes()});
            else{
                std::array<float,4> decimals{};
                for(unsigned i=0;i<numeric.size();++i)decimals[i]=static_cast<float>(numeric[i]);
                memory.write(GuestAddress{arg(2)}, {reinterpret_cast<const std::uint8_t*>(decimals.data()),numeric.size()*sizeof(decimals[0])});
            }
        };
        const bool compute_limit=gl_compute_indexed_limit(d(0));
        const bool image_state=gl_image_indexed_state(d(0));
        if(gl_indexed_viewport_state(d(0)) || compute_limit || image_state){
            if(c.beginning){error(c,invalid_operation);return finish(0);}
            if((compute_limit || image_state) && !c.native->programmable()){error(c,invalid_enum);return finish(0);}
            const std::array<std::uint64_t,2> query{d(0),d(1)};
            std::array<double,4> numeric{};
            const auto op=compute_limit?GlOperation::GetComputeLimits:image_state?GlOperation::GetImageBinding:GlOperation::GetViewportState;
            const auto count=c.native->execute(op,query,{},
                {reinterpret_cast<std::uint8_t*>(numeric.data()),sizeof(numeric)});
            if(!count)return finish(0);
            if(single || real64)write_real(std::span(numeric).first(count));
            else for(unsigned i=0;i<count;++i){
                const bool flag=symbol=="glGetBooleani_v";
                const auto width=static_cast<std::uint8_t>(flag?8:wide?64:32);
                const auto value=flag?numeric[i]!=0.:static_cast<std::int64_t>(std::round(numeric[i]));
                memory.store(GuestAddress{arg(2)+i*(width/8U)},width,static_cast<std::uint64_t>(value));
            }
            return finish(0);
        }
        if(gl_buffer_indexed_state(d(0))){
            const std::array<std::uint64_t,2> query{d(0),d(1)};
            std::array<std::uint8_t,8> bytes{};
            const auto width=wide || single || real64?8U:4U;
            if(c.native->execute(GlOperation::GetIndexedBufferState,query,{},std::span(bytes).first(width))){
                if(single || real64){
                    std::int64_t data=0;std::memcpy(&data,bytes.data(),sizeof(data));
                    write_real(std::array{static_cast<double>(data)});
                }else if(symbol=="glGetBooleani_v"){
                    memory.store(GuestAddress{arg(2)},8,std::ranges::any_of(bytes,[](auto value){return value!=0;}));
                }else memory.write(GuestAddress{arg(2)},std::span(bytes).first(width));
            }
            return finish(0);
        }
        if(gl_vertex_indexed_state(d(0))){
            const auto width=wide || single || real64?8U:4U;
            const std::array<std::uint64_t,5> query{0,0,d(1),d(0),width};
            std::array<std::uint8_t,8> bytes{};
            if(c.native->execute(GlOperation::GetVertexArrayState,query,{},std::span(bytes).first(width))){
                if(single || real64){
                    std::int64_t data=0;std::memcpy(&data,bytes.data(),sizeof(data));
                    write_real(std::array{static_cast<double>(data)});
                }else if(symbol=="glGetBooleani_v"){
                    memory.store(GuestAddress{arg(2)},8,std::ranges::any_of(bytes,[](auto value){return value!=0;}));
                }else memory.write(GuestAddress{arg(2)},std::span(bytes).first(width));
            }
            return finish(0);
        }
        values[2]=invalid_value;
        if(imported.ends_with("EXT") && d(0)!=gl_sample_mask_value)
            values[2]=(d(0)==0xbe2 || d(0)==0xc23)?invalid_operation:invalid_enum;
        std::array<std::uint32_t,4> raw{};
        const auto count=c.native->execute(operation,values,{},std::span(reinterpret_cast<std::uint8_t*>(raw.data()),sizeof(raw)));
        if(count && (single || real64)){
            std::array<double,4> numeric{};
            for(unsigned i=0;i<count;++i)numeric[i]=std::bit_cast<std::int32_t>(raw[i]);
            write_real(std::span(numeric).first(count));
        }else if(count && symbol=="glGetBooleani_v"){
            std::array<std::uint8_t,4> flags{};
            for(unsigned i=0;i<count;++i)flags[i]=raw[i]!=0;
            memory.write(GuestAddress{arg(2)},std::span(flags).first(count));
        }else if(count && wide){
            std::array<std::int64_t,4> values64{};
            for(unsigned i=0;i<count;++i)values64[i]=std::bit_cast<std::int32_t>(raw[i]);
            memory.write(GuestAddress{arg(2)},std::span(reinterpret_cast<const std::uint8_t*>(values64.data()),count*sizeof(values64[0])));
        }else if(count){
            memory.write(GuestAddress{arg(2)},std::span(reinterpret_cast<const std::uint8_t*>(raw.data()),count*sizeof(raw[0])));
        }
        return finish(0);
    }
    if(operation==GlOperation::GetMultisamplefv){
        values[2]=imported.ends_with("NV")?invalid_operation:invalid_value;
        std::array<float,2> position;
        auto bytes=std::span(reinterpret_cast<std::uint8_t*>(position.data()),sizeof(position));
        if(c.native->execute(operation,values,{},bytes))memory.write(GuestAddress{arg(2)},bytes);
        return finish(0);
    }
    if(operation==GlOperation::TextureMultisampleStorage){
        const bool named=symbol.starts_with("glTexture"),explicit_target=symbol.ends_with("EXT") || symbol.ends_with("NV");
        const bool array=symbol.find("3D")!=std::string_view::npos,immutable=symbol.find("Storage")!=std::string_view::npos;
        const unsigned first=explicit_target?2U:1U;
        const unsigned flags=(named?gl_ms_named:0U)|(explicit_target?gl_ms_named_target:0U)|
            (array?gl_ms_array:0U)|(immutable?gl_ms_immutable:0U);
        const std::array<std::uint64_t,9> command{flags,named?d(0):0U,explicit_target?d(1):named?0U:d(0),
            d(first),d(first+1),d(first+2),d(first+3),array?d(first+4):1U,d(first+(array?5:4))&255U};
        c.native->execute(operation,command);
        return finish(0);
    }
    if(operation==GlOperation::RenderbufferStorage || operation==GlOperation::GetRenderbufferParameteriv){
        const auto selector=symbol.find("Named")!=std::string_view::npos?
            (symbol.ends_with("EXT")?gl_rb_named_ext:gl_rb_named):gl_rb_bound;
        if(operation==GlOperation::GetRenderbufferParameteriv)values[2]=selector;
        else{
            const unsigned format=service.arguments-3U;
            const auto mode=service.arguments<6?gl_rb_samples_standard:
                symbol.ends_with("AMD")?gl_rb_samples_advanced:gl_rb_samples_coverage;
            values={d(0),format>1?d(1):0U,d(format),d(format+1),d(format+2),selector,
                    format==3?d(2):0U,mode};
        }
    }
    if(operation==GlOperation::FramebufferTexture2D){
        const bool named=symbol.starts_with("glNamed"),whole=symbol.ends_with("FramebufferTexture");
        const bool face=symbol=="glFramebufferTextureFaceARB" || symbol=="glNamedFramebufferTextureFaceEXT";
        if(face){
            values[5]=0;values[4]=d(3);values[3]=d(2);values[2]=d(4);
        }else if(whole || symbol.ends_with("Layer")){
            values[5]=whole?0U:d(4);values[4]=d(3);values[3]=d(2);values[2]=0;
        }
        values[6]=(named?gl_fbo_named:0U)|(whole?gl_fbo_whole_level:0U)|
            (named && imported.ends_with("EXT")?gl_fbo_ext_named:0U)|(face?gl_fbo_cube_face:0U);
    }
    if(symbol=="glCheckNamedFramebufferStatus"){
        values[0]=d(1);values[1]=d(0);values[2]=imported.ends_with("EXT")?2U:1U;
    }
    if(symbol=="glGetNamedFramebufferAttachmentParameteriv")values[4]=imported.ends_with("EXT")?2U:1U;
    if(operation==GlOperation::GenFramebuffers)values[1]=symbol=="glCreateFramebuffers";
    if(operation==GlOperation::GenRenderbuffers)values[1]=symbol=="glCreateRenderbuffers";
    auto& input=c.input_scratch;auto& output=c.output_scratch;input.clear();output.clear();std::uint64_t output_address=0;
    const auto set_input=[&](std::uint64_t pointer,std::size_t length){read_reusable(memory,pointer,length,input);};
    if(found->operation==GlOperation::ClearFramebufferAttachment){
        if(!c.native->programmable()){error(c,invalid_operation);return finish(0);}
        const bool direct=symbol.starts_with("glClearNamedFramebuffer");
        const unsigned buffer=d(direct),slot=d(direct+1);
        const unsigned type=symbol.ends_with("fi")?0x84f9:symbol.ends_with("fv")?0x1406:symbol.ends_with("uiv")?0x1405:0x1404;
        const bool color=buffer==0x1800 && type!=0x84f9;
        if(!color && !((buffer==0x1801 && type==0x1406) || (buffer==0x1802 && type==0x1404) ||
                       (buffer==0x84f9 && type==0x84f9))){error(c,invalid_enum);return finish(0);}
        if(slot>=(color?gl_draw_buffer_count:1U)){error(c,invalid_value);return finish(0);}
        const std::array<std::uint64_t,5> command{direct,direct?d(0):0U,buffer,slot,type};
        if(type==0x84f9){
            const std::array<std::uint32_t,2> clear{static_cast<std::uint32_t>(values[direct+2]),d(direct+3)};
            c.native->execute(found->operation,command,{reinterpret_cast<const std::uint8_t*>(clear.data()),sizeof(clear)});
        }else{
            set_input(arg(direct+2),color?16:4);
            c.native->execute(found->operation,command,input);
        }
        return finish(0);
    }
    const auto set_output=[&](std::uint64_t pointer,std::size_t length){memory.check(GuestAddress{pointer},length,Access::Write);output.resize(length);output_address=pointer;};
    const bool get_source=found->operation==GlOperation::GetShaderSource;
    const bool get_attached=found->operation==GlOperation::GetAttachedShaders;
    const bool get_log=found->operation==GlOperation::GetShaderInfoLog || found->operation==GlOperation::GetProgramInfoLog ||
                       found->operation==GlOperation::GetObjectInfoLog;
    const bool get_object_parameter=found->operation==GlOperation::GetObjectParameteriv || found->operation==GlOperation::GetObjectParameterfv;
    const bool get_active=found->operation==GlOperation::GetActiveUniform || found->operation==GlOperation::GetActiveAttrib;
    constexpr auto active_header=2*sizeof(std::uint32_t);
    if(operation==GlOperation::GetTexLevelParameteriv || operation==GlOperation::GetTexLevelParameterfv){
        const bool named=symbol.starts_with("glGetTexture"),ext=symbol.ends_with("EXT");
        const auto first=ext?2U:1U;
        if(named)values={ext?d(1):0U,d(first),d(first+1),0,
            ext?gl_texture_named_ext:gl_texture_named,d(0)};
        set_output(arg(first+2),4);memory.read(GuestAddress{arg(first+2)},output);
    }
    else if(symbol=="glShaderSource"){
        if(n(1)<0 || d(1)>4096){error(c,invalid_value);return finish(0);}const auto width=memory.execution_mode()==ExecutionMode::X86?4U:8U;
        for(unsigned i=0;i<d(1);++i){const auto pointer=memory.load(GuestAddress{arg(2)+static_cast<std::uint64_t>(i)*width},static_cast<std::uint8_t>(width*8));const auto length=arg(3)?std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)+i*4},32))):-1;
            if(length<0){const auto source=read_ansi(memory,pointer,gl_max_shader_source_bytes);input.insert(input.end(),source.begin(),source.end());}else{auto source=read_bytes(memory,pointer,static_cast<std::uint32_t>(length));input.insert(input.end(),source.begin(),source.end());}if(input.size()>gl_max_shader_source_bytes){error(c,out_of_memory);return finish(0);}}
    }else if(get_source || get_attached || get_log){
        if(n(1)<0){error(c,invalid_value);return finish(0);}
        const auto capacity=static_cast<std::size_t>(d(1));
        if(get_log && capacity>transfer_limit){error(c,invalid_value);return finish(0);}
        const auto bytes=get_attached?std::min<std::size_t>(capacity,gl_max_shader_objects)*sizeof(std::uint32_t):
                         get_source?std::min(capacity,gl_max_shader_source_bytes+1):capacity;
        try{output.resize(bytes);}catch(const std::bad_alloc&){error(c,out_of_memory);return finish(0);}
    }else if(get_active){
        if(n(2)<0){error(c,invalid_value);return finish(0);}
        const auto capacity=std::min<std::size_t>(d(2),gl_max_shader_source_bytes+1);
        try{output.resize(active_header+capacity);}catch(const std::bad_alloc&){error(c,out_of_memory);return finish(0);}
    }else if(symbol=="glGetShaderPrecisionFormat"){
        output.resize(3*sizeof(std::int32_t));
    }else if(symbol=="glGetUniformLocation" || symbol=="glGetAttribLocation" || symbol=="glBindAttribLocation"){
        const auto name=read_ansi(memory,arg(symbol=="glBindAttribLocation"?2:1),4096);input.assign(name.begin(),name.end());
    }else if(operation==GlOperation::BindFragDataLocationIndexed || operation==GlOperation::GetFragDataLocation ||
             operation==GlOperation::GetFragDataIndex){
        const auto name=read_ansi(memory,arg(service.arguments-1),4096);input.assign(name.begin(),name.end());
    }else if(symbol=="glGetProgramiv")set_output(arg(2),d(1)==gl_compute_program_workgroup_size?12U:4U);
    else if(get_object_parameter || symbol=="glGetShaderiv" || symbol=="glGetBufferParameteriv" || operation==GlOperation::GetRenderbufferParameteriv)set_output(arg(2),4);
    else if(symbol=="glGetBufferParameteri64v")set_output(arg(2),8);
    else if(operation==GlOperation::GetFramebufferAttachmentParameteriv)set_output(arg(3),4);
    else if(symbol=="glGetVertexAttribiv" || symbol=="glGetVertexAttribfv" || symbol=="glGetVertexAttribdv" ||
            symbol=="glGetVertexAttribIiv" || symbol=="glGetVertexAttribIuiv")
        set_output(arg(2),(d(1)==0x8626?4U:1U)*(symbol=="glGetVertexAttribdv"?sizeof(double):sizeof(float)));
    else if(symbol=="glGetVertexAttribPointerv")set_output(arg(2),memory.execution_mode()==ExecutionMode::X86?4:8);
    else if(symbol=="glGetBufferSubData"){
        if(arg(2)>transfer_limit){error(c,invalid_value);return finish(0);}if(arg(2))set_output(arg(3),static_cast<std::size_t>(arg(2)));
    }
    else if(found->operation==GlOperation::PointParameterfv){
        const auto pname=d(0);
        const bool vector=symbol.ends_with('v'),integer=symbol=="glPointParameteri" || symbol=="glPointParameteriv";
        if(!((pname>=0x8126 && pname<=0x8128) || (pname==0x8129 && vector) || pname==0x8863 || pname==0x8ca0)){
            error(c,invalid_enum);return finish(0);
        }
        const unsigned count=pname==0x8129?3U:1U;
        if(vector)set_input(arg(1),count*4U);
        else{
            const auto word=static_cast<std::uint32_t>(values[1]);input.resize(4);
            std::memcpy(input.data(),&word,4);
        }
        if(integer)for(unsigned i=0;i<count;++i){
            std::int32_t value;std::memcpy(&value,input.data()+i*4,4);
            const auto converted=static_cast<float>(value);std::memcpy(input.data()+i*4,&converted,4);
        }
    }else if(symbol=="glGetQueryiv" || symbol=="glGetQueryObjectiv" || symbol=="glGetQueryObjectuiv"){
        set_output(arg(2),4);
    }else if(operation==GlOperation::GetQueryIndexediv){
        set_output(arg(3),4);
    }else if(operation==GlOperation::GetQueryObjecti64v || operation==GlOperation::GetQueryObjectui64v){
        set_output(arg(2),8);
    }else if(operation==GlOperation::CreateQueries){
        if(n(1)<0 || d(1)>transfer_limit/4){error(c,invalid_value);return finish(0);}
        set_output(arg(2),d(1)*4);
    }else if(operation==GlOperation::GenVertexArrays || symbol=="glDeleteVertexArrays" || symbol=="glGenBuffers" || operation==GlOperation::GenFramebuffers || symbol=="glDeleteBuffers" || symbol=="glDeleteFramebuffers" || symbol=="glDrawBuffers" ||
        operation==GlOperation::GenRenderbuffers || symbol=="glDeleteRenderbuffers" || symbol=="glGenQueries" || symbol=="glDeleteQueries"){
        if(n(0)<0 || d(0)>transfer_limit/4){error(c,invalid_value);return finish(0);}if(operation==GlOperation::GenFramebuffers || operation==GlOperation::GenVertexArrays || operation==GlOperation::GenRenderbuffers || symbol.starts_with("glGen"))set_output(arg(1),d(0)*4);else set_input(arg(1),d(0)*4);
    }else if(symbol=="glBufferData" || symbol=="glBufferSubData"){
        if(symbol=="glBufferSubData"){
            const auto bound=c.native->bound_buffer(d(0));
            if(bound && bound->mapping){error(c,invalid_operation);return finish(0);}
        }
        const auto size=arg(symbol=="glBufferData"?1:2);if(size>transfer_limit){error(c,invalid_value);return finish(0);}if(symbol=="glBufferSubData" || arg(2))set_input(arg(symbol=="glBufferData"?2:3),static_cast<std::size_t>(size));
    }else if(symbol=="glBegin"){
        if(d(0)>9){error(c,invalid_enum);return finish(0);}c.beginning=true;++c.draws;
    }else if(symbol=="glEnd"){
        if(!c.beginning){error(c,invalid_operation);return finish(0);}c.beginning=false;
    }else if(symbol=="glVertex3fv" || symbol=="glNormal3fv")set_input(arg(0),12);
    else if(symbol=="glVertex4fv" || symbol=="glColor4fv")set_input(arg(0),16);
    else if(symbol=="glTexCoord2fv")set_input(arg(0),8);
    else if(symbol=="glLoadMatrixf" || symbol=="glMultMatrixf")set_input(arg(0),64);
    else if(symbol=="glMaterialfv" || symbol=="glLightfv" || symbol=="glFogfv"){
        const auto pname=d(symbol=="glFogfv"?0:1);const unsigned count=symbol=="glFogfv"?fog_values(pname):symbol=="glMaterialfv"?material_values(pname):light_values(pname);
        if(!count){error(c,invalid_enum);return finish(0);}set_input(arg(symbol=="glFogfv"?1:2),count*4);
    }else if(symbol=="glCreateTextures"){
        if(n(1)<0 || d(1)>transfer_limit/4){error(c,invalid_value);return finish(0);}
        set_output(arg(2),d(1)*4);
        values[0]=d(1);values[1]=d(0);values[2]=1;
    }else if(symbol=="glGenTextures" || symbol=="glDeleteTextures"){
        if(n(0)<0 || d(0)>transfer_limit/4){error(c,invalid_value);return finish(0);}if(symbol=="glGenTextures")set_output(arg(1),d(0)*4);else set_input(arg(1),d(0)*4);
    }else if(symbol=="glGetIntegerv" || symbol=="glGetFloatv" || symbol=="glGetDoublev" || symbol=="glGetBooleanv" || operation==GlOperation::GetInteger64v){
        const auto size=query_size(d(0));if(!size){error(c,invalid_enum);return finish(0);}const auto unit=symbol=="glGetBooleanv"?1U:symbol=="glGetDoublev" || operation==GlOperation::GetInteger64v?8U:4U;set_output(arg(1),size*unit);
    }else if(symbol=="glTexEnviv" || symbol=="glTexEnvfv" || symbol=="glGetTexEnviv" || symbol=="glGetTexEnvfv"){
        if(!((d(0)==0x2300 && (d(1)==0x2200 || d(1)==0x2201)) || (d(0)==0x8861 && d(1)==0x8862))){error(c,invalid_enum);return finish(0);}
        const auto bytes=d(1)==0x2201?16U:4U;if(symbol.starts_with("glGet"))set_output(arg(2),bytes);else set_input(arg(2),bytes);
    }else if(operation==GlOperation::GetTexParameteriv || operation==GlOperation::GetTexParameterfv){
        const bool named=symbol.starts_with("glGetTexture"),ext=symbol.ends_with("EXT");
        const auto first=ext?2U:1U;
        unsigned count=1;switch(d(first)){
        case 0x1004:count=4;break;
        case 0x2800:case 0x2801:case 0x2802:case 0x2803:case 0x8072:case 0x8066:case 0x8067:
        case 0x813a:case 0x813b:case 0x813c:case 0x813d:case 0x84fe:case 0x884b:case 0x884c:case 0x884d:case 0x8191:case 0x8501:
        case 0x912f:case 0x82db:case 0x82dc:case 0x82dd:case 0x82de:case 0x82df:break;
        default:error(c,invalid_enum);return finish(0);}
        if(named)values={ext?d(1):0U,d(first),0,ext?gl_texture_named_ext:gl_texture_named,d(0)};
        set_output(arg(first+1),count*4);
        if(named)memory.read(GuestAddress{arg(first+1)},output);
    }else if(symbol=="glTexImage3D" || symbol=="glTexSubImage3D"){
        const bool sub=symbol=="glTexSubImage3D",proxy=!sub && d(0)==0x8070;
        const unsigned wi=sub?5:3,fi=sub?8:7;
        if(d(0)!=0x806f && !proxy && !(sub && (d(0)==gl_texture_2d_array || d(0)==gl_texture_cube_array))){
            error(c,invalid_enum);return finish(0);
        }
        if(n(1)<0 || n(wi)<0 || n(wi+1)<0 || n(wi+2)<0 || (!sub && (n(6)<0 || n(6)>1))){error(c,invalid_value);return finish(0);}
        if(!proxy && (arg(fi+2) || has_pixel_unpack())){
            const auto bytes=pixel_bytes(c.client,n(wi),n(wi+1),d(fi),d(fi+1),false,n(wi+2));
            if(!bytes){error(c,invalid_value);return finish(0);}
            if(!copy_pixel_input(arg(fi+2),*bytes,input))return finish(0);
        }
    }else if(symbol=="glTexImage2D" || symbol=="glTexSubImage2D"){
        const bool sub=symbol=="glTexSubImage2D",proxy=!sub && (d(0)==0x8064 || d(0)==gl_proxy_cube);const unsigned wi=sub?4:3,hi=sub?5:4;
        if(n(wi)<0 || n(hi)<0 || (!proxy && (n(wi)>16384 || n(hi)>16384))){error(c,invalid_value);return finish(0);}
        if(!proxy && (arg(8) || has_pixel_unpack())){const auto bytes=pixel_bytes(c.client,n(wi),n(hi),d(6),d(7),false);if(!bytes){error(c,invalid_enum);return finish(0);}if(!copy_pixel_input(arg(8),*bytes,input))return finish(0);}
    }else if(symbol=="glBitmap"){
        if(n(0)<0 || n(1)<0){error(c,invalid_value);return finish(0);}if(arg(6) || has_pixel_unpack()){const auto bytes=pixel_bytes(c.client,n(0),n(1),0x1900,0x1a00,false);if(!bytes){error(c,invalid_value);return finish(0);}if(!copy_pixel_input(arg(6),*bytes,input))return finish(0);}
    }else if(symbol=="glPixelStorei" || symbol=="glPixelStoref"){
        const auto pname=d(0);if(!((pname>=0xcf0&&pname<=0xcf5)||(pname>=0xd00&&pname<=0xd05)||(pname>=0x806b&&pname<=0x806e))){error(c,invalid_enum);return finish(0);}
        const auto index=pname&15;
        if(symbol=="glPixelStoref"){const auto value=std::bit_cast<float>(static_cast<std::uint32_t>(values[1]));values[1]=static_cast<std::uint32_t>(index<=1?(value!=0?1:0):gl_integer(value,false));}
        const auto param=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(values[1]));
        if(param<0 || (index==5 && param!=1&&param!=2&&param!=4&&param!=8)){error(c,invalid_value);return finish(0);}c.client.pixel_store[pname]=(index<=1)?(param?1:0):param;
    }else if(symbol=="glCallLists"){
        if(n(0)<0){error(c,invalid_value);return finish(0);}const auto type=d(1);const unsigned unit=type>=0x1407&&type<=0x1409?type-0x1405:type_size(type);
        if(!unit || type==0x140a || type==0x140b){error(c,invalid_enum);return finish(0);}
        const auto bytes=read_bytes(memory,arg(2),static_cast<std::uint64_t>(d(0))*unit);input.resize(static_cast<std::size_t>(d(0))*4);
        for(std::size_t i=0;i<d(0);++i){std::uint64_t raw=0;std::uint32_t offset=0;
            // GL_2_BYTES～GL_4_BYTES 依高位元組在前組合；其他型別依數值轉成無號位移。
            if(type>=0x1407){for(unsigned k=0;k<unit;++k)offset=(offset<<8)|bytes[i*unit+k];}
            else {for(unsigned k=0;k<unit;++k)raw|=std::uint64_t(bytes[i*unit+k])<<(8*k);offset=static_cast<std::uint32_t>(static_cast<std::int64_t>(gl_component(type,raw)));}
            std::memcpy(input.data()+i*4,&offset,4);}
    }else if(symbol=="glPrioritizeTextures"){
        if(n(0)<0){error(c,invalid_value);return finish(0);}const auto names=read_bytes(memory,arg(1),static_cast<std::uint64_t>(d(0))*4),priorities=read_bytes(memory,arg(2),static_cast<std::uint64_t>(d(0))*4);
        input.resize(names.size()*2);for(std::size_t i=0;i<d(0);++i){std::memcpy(input.data()+i*8,names.data()+i*4,4);std::memcpy(input.data()+i*8+4,priorities.data()+i*4,4);}
    }else if(symbol=="glPushClientAttrib"){
        if((d(0)&~3U) && d(0)!=UINT32_MAX){error(c,invalid_value);return finish(0);}if(c.client_stack.size()>=16){error(c,0x503);return finish(0);}c.client_stack.emplace_back(d(0),c.client);
    }else if(symbol=="glPopClientAttrib"){
        if(c.client_stack.empty()){error(c,0x504);return finish(0);}const auto saved=c.client_stack.back();c.client_stack.pop_back();if(saved.first&1)c.client.pixel_store=saved.second.pixel_store;if(saved.first&2){c.client.arrays=saved.second.arrays;c.client.active_texture=saved.second.active_texture;}
    }
    if(std::getenv("X64ARM_GL_TRACE") && (found->operation==GlOperation::TexImage2D || found->operation==GlOperation::TexParameteri)){
        std::fprintf(stderr,"[gl-texture] %.*s",static_cast<int>(symbol.size()),symbol.data());
        for(auto value:values)std::fprintf(stderr," %llx",static_cast<unsigned long long>(value));std::fprintf(stderr,"\n");
    }
    std::array<bool,gl_client_array_count> deleted_client_buffers{};
    std::vector<OpenGlBufferMapping> retired_mappings;
    if(symbol=="glBufferData"){
        const auto buffer=c.native->bound_buffer(d(0));
        if(buffer && buffer->mapping)retired_mappings.push_back(buffer->mapping);
    }
    if(symbol=="glDeleteBuffers")for(std::size_t i=0;i<input.size();i+=4){std::uint32_t name;std::memcpy(&name,input.data()+i,4);const auto buffer=c.native->buffer_object(name);
        if(buffer){
            if(buffer->mapping)retired_mappings.push_back(buffer->mapping);
            for(unsigned j=0;j<deleted_client_buffers.size();++j)if(c.client.arrays[j].buffer==buffer)deleted_client_buffers[j]=true;
        }}
    const bool integer_pointer=found->operation==GlOperation::VertexAttribIPointer;
    const bool attribute_pointer=integer_pointer || found->operation==GlOperation::VertexAttribPointer;
    const bool client_pointer=attribute_pointer && !c.native->bound_buffer(0x8892);
    std::uint64_t result=0;try{result=c.native->execute(found->operation,values,input,output);}catch(const std::bad_alloc&){
        if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-allocation-failed] operation=%u\n",static_cast<unsigned>(found->operation));
        error(c,out_of_memory);return finish(0);}
    if(result && !retired_mappings.empty()){
        const auto address=[](const OpenGlBufferMapping& mapping){return mapping.address;};
        std::ranges::sort(retired_mappings,{},address);
        const auto duplicates=std::ranges::unique(retired_mappings,{},address);
        for(auto it=retired_mappings.begin();it!=duplicates.begin();++it)release_buffer_mapping(*it);
    }

    if(get_source || get_attached || get_log){
        if(!result)return finish(0);
        const auto count=static_cast<std::size_t>(result-1);
        const auto written=get_attached?count*sizeof(std::uint32_t):output.empty()?0:count+1;
        if(written)memory.check(GuestAddress{arg(3)},written,Access::Write);
        if(arg(2))memory.check(GuestAddress{arg(2)},sizeof(std::uint32_t),Access::Write);
        if(written)memory.write(GuestAddress{arg(3)},std::span(output).first(written));
        if(arg(2))memory.store(GuestAddress{arg(2)},32,count);
        return finish(0);
    }
    if(get_active){
        if(!result)return finish(0);
        const auto length=static_cast<std::size_t>(result-1);
        const auto written=output.size()==active_header?0:length+1;
        memory.check(GuestAddress{arg(4)},sizeof(std::uint32_t),Access::Write);
        memory.check(GuestAddress{arg(5)},sizeof(std::uint32_t),Access::Write);
        if(arg(3))memory.check(GuestAddress{arg(3)},sizeof(std::uint32_t),Access::Write);
        if(written)memory.check(GuestAddress{arg(6)},written,Access::Write);
        std::array<std::uint32_t,2> info{};std::memcpy(info.data(),output.data(),active_header);
        memory.store(GuestAddress{arg(4)},32,info[0]);memory.store(GuestAddress{arg(5)},32,info[1]);
        if(arg(3))memory.store(GuestAddress{arg(3)},32,length);
        if(written)memory.write(GuestAddress{arg(6)},std::span(output).subspan(active_header,written));
        return finish(0);
    }
    if(get_object_parameter || symbol=="glGetProgramiv" || symbol=="glGetShaderiv"){
        if(result)memory.write(GuestAddress{output_address},output);
        return finish(0);
    }
    if(symbol=="glGetShaderPrecisionFormat"){
        if(!result)return finish(0);
        constexpr auto range_size=2*sizeof(std::int32_t);
        memory.check(GuestAddress{arg(2)},range_size,Access::Write);
        memory.check(GuestAddress{arg(3)},sizeof(std::int32_t),Access::Write);
        memory.write(GuestAddress{arg(2)},std::span(output).first(range_size));
        memory.write(GuestAddress{arg(3)},std::span(output).subspan(range_size));
        return finish(0);
    }
    // VAO 0 泛用屬性的用戶端陣列鏡像，只在後端接受後更新。
    if(!c.vertex_array && result && d(0)<16 && (attribute_pointer || symbol=="glEnableVertexAttribArray" || symbol=="glDisableVertexAttribArray" || symbol=="glVertexAttribDivisor")){
        auto& g=c.generic_arrays[d(0)];
        if(attribute_pointer){const unsigned stride=integer_pointer?3U:4U;g.client=client_pointer;g.pointer=arg(stride+1);g.size=n(1);g.type=d(2);g.stride=n(stride);}
        else if(symbol=="glVertexAttribDivisor")g.divisor=d(1);else g.enabled=symbol=="glEnableVertexAttribArray";
    }
    if(symbol=="glDeleteBuffers" && result)for(unsigned i=0;i<deleted_client_buffers.size();++i)if(deleted_client_buffers[i])c.client.arrays[i].buffer.reset();
    if(symbol=="glBindVertexArray" && result){
        c.vertex_array_clients[c.vertex_array]=c.client.arrays;c.vertex_array=d(0);
        auto [it,added]=c.vertex_array_clients.try_emplace(c.vertex_array);if(added)it->second=OpenGlClientState{}.arrays;c.client.arrays=it->second;
    }
    if(symbol=="glDeleteVertexArrays" && result){for(std::size_t i=0;i<input.size();i+=4){std::uint32_t name;std::memcpy(&name,input.data()+i,4);if(!name)continue;
        if(c.vertex_array==name){c.vertex_array=0;auto [it,added]=c.vertex_array_clients.try_emplace(0);if(added)it->second=OpenGlClientState{}.arrays;c.client.arrays=it->second;}c.vertex_array_clients.erase(name);}}
    if(!result && (operation==GlOperation::GenVertexArrays || symbol=="glCreateTextures" || found->operation==GlOperation::GetBufferParameteriv || symbol=="glGetBufferSubData" || symbol=="glGetVertexAttribiv" || symbol=="glGetVertexAttribfv" || symbol=="glGetVertexAttribdv" || symbol=="glGetVertexAttribPointerv" ||
        symbol=="glGetVertexAttribIiv" || symbol=="glGetVertexAttribIuiv" ||
        operation==GlOperation::GetRenderbufferParameteriv || operation==GlOperation::GetFramebufferAttachmentParameteriv || symbol=="glGenQueries" ||
        symbol=="glGetQueryiv" || symbol=="glGetQueryObjectiv" || symbol=="glGetQueryObjectuiv" ||
        operation==GlOperation::CreateQueries || operation==GlOperation::GetQueryIndexediv ||
        operation==GlOperation::GetQueryObjecti64v || operation==GlOperation::GetQueryObjectui64v ||
        operation==GlOperation::GetInteger64v))output.clear();
    if(!output.empty())memory.write(GuestAddress{output_address},output);
    return finish(result);
    }catch(const OpenGlResetSignal&){
        if(!debug_context){last_error_=31;return finish(0);}
        return reject_lost_command();
    }
}
std::string WindowsServices::opengl_diagnostics()const{
    std::ostringstream stream;
    for(const auto& entry:opengl_.completed)stream<<entry;
    for(const auto& [handle,c]:opengl_.contexts)stream<<context_diagnostics(handle,c);
    return stream.str();
}
}
