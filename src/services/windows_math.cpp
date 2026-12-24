#include "crt_search_guest.hpp"
#include "crt_random.hpp"
#include "x64arm/windows_services.hpp"
#include "windows_scalar_math.hpp"
#include "windows_math_environment.hpp"
#include "service_callback_task.hpp"
#include "host_complex_math.h"
#include "crt_complex_guest.hpp"
#include "crt_output_format_guest.hpp"
#include "crt_float_bits.h"
#include "crt_control_word.hpp"
#include "crt_x87_exports.hpp"
#include "crt_port_io.hpp"
#include "crt_locale_exports.hpp"
#include "msvcp_float_exports.hpp"
#include "ucrt_float_exports.hpp"
#include "x64arm/x87_fp.hpp"
#include "x64arm/unicode.hpp"
#include "d3dx_sh.hpp"
#include "d3dx_light_basis.h"
#include "d3dx_half.h"
#include "d3dx_math_native.hpp"
#include "windows_locale_data.hpp"
#include <limits>
extern "C" {
#include "softfloat.h"
}
#include <bit>
#include <cerrno>
#include <cfenv>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <queue>
#include <numeric>
#include <stdexcept>
#include <fstream>

// 宿主 libm 的可重入 lgamma（不寫共用 signgam）；嚴格 C++ 模式的 <math.h> 不宣告。
extern "C" double lgamma_r(double,int*);
extern "C" float lgammaf_r(float,int*);

namespace x64arm {
namespace {
#define rm_sin std::sin
#define rm_cos std::cos
#define rm_acos std::acos
#include "d3drm_math.h"
#undef rm_sin
#undef rm_cos
#undef rm_acos
// Win32 編譯器 helper 以 XMM0／XMM1 傳參、XMM0 回傳，不能套用 cdecl 的堆疊浮點 ABI。
constexpr std::pair<std::string_view,std::string_view> sse_math_aliases[]{
#define SSE_MATH(name) {"__libm_sse2_" #name,#name},{"__libm_sse2_" #name "f",#name "f"},{"_libm_sse2_" #name "_precise",#name}
    SSE_MATH(acos),SSE_MATH(asin),SSE_MATH(atan),SSE_MATH(cos),SSE_MATH(exp),
    SSE_MATH(log),SSE_MATH(log10),SSE_MATH(pow),SSE_MATH(sin),SSE_MATH(tan),
#undef SSE_MATH
    {"__libm_sse2_atan2","atan2"},{"_libm_sse2_sqrt_precise","sqrt"}
};
using ComplexKind=X64armComplexKind;
struct ComplexOperation {
    std::string_view name;ComplexKind kind;bool single{},real{},binary{};
    constexpr bool arithmetic() const {
        return kind==X64armComplexScale || kind==X64armComplexMultiply || kind==X64armComplexNorm;
    }
};
// 複數的輸入／輸出是 CRT 結構 ABI，不是兩個獨立的浮點參數。
constexpr ComplexOperation complex_operations[]{
#define COMPLEX_REAL(name,kind) {#name,X64armComplex##kind,false,true},{#name "f",X64armComplex##kind,true,true}
#define COMPLEX_UNARY(name,kind) {#name,X64armComplex##kind},{#name "f",X64armComplex##kind,true}
    COMPLEX_REAL(norm,Norm),
    COMPLEX_REAL(cabs,Abs),COMPLEX_REAL(carg,Arg),COMPLEX_REAL(creal,Real),COMPLEX_REAL(cimag,Imag),
    COMPLEX_UNARY(ccos,Cos),COMPLEX_UNARY(csin,Sin),COMPLEX_UNARY(ctan,Tan),
    COMPLEX_UNARY(cacos,Acos),COMPLEX_UNARY(casin,Asin),COMPLEX_UNARY(catan,Atan),
    COMPLEX_UNARY(ccosh,Cosh),COMPLEX_UNARY(csinh,Sinh),COMPLEX_UNARY(ctanh,Tanh),
    COMPLEX_UNARY(cacosh,Acosh),COMPLEX_UNARY(casinh,Asinh),COMPLEX_UNARY(catanh,Atanh),
    COMPLEX_UNARY(cexp,Exp),COMPLEX_UNARY(clog,Log),COMPLEX_UNARY(clog10,Log10),
    COMPLEX_UNARY(csqrt,Sqrt),COMPLEX_UNARY(conj,Conj),COMPLEX_UNARY(cproj,Proj),
    {"_Cmulcc",X64armComplexMultiply,false,false,true},{"_FCmulcc",X64armComplexMultiply,true,false,true},
    {"_Cmulcr",X64armComplexScale,false,false,true},{"_FCmulcr",X64armComplexScale,true,false,true},
    {"cpow",X64armComplexPow,false,false,true},{"cpowf",X64armComplexPow,true,false,true}
#undef COMPLEX_UNARY
#undef COMPLEX_REAL
};
const ComplexOperation* complex_operation(std::string_view name){
    for(const auto& operation:complex_operations)if(name==operation.name)return &operation;
    return nullptr;
}
}
std::span<const WindowsServiceDescriptor> math_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
#define RM_MATH_EXPORT(name,n) {"d3drm.dll",#name,n},
#include "d3drm_math_exports.inc"
#undef RM_MATH_EXPORT
        {"d3dx9_42.dll","D3DXSHDot",3},
        {"d3dx9_42.dll","D3DXSHEvalConeLight",9},
        {"d3dx9_42.dll","D3DXMatrixRotationAxis",3},
        {"d3dx9_42.dll","D3DXQuaternionRotationYawPitchRoll",4},
        {"d3dx9_42.dll","D3DXVec3Unproject",6},
        {"d3dx9_42.dll","D3DXVec4Normalize",2},
        {"d3dx9_42.dll","D3DXMatrixMultiplyTranspose",3},
        {"d3dx9_42.dll","D3DXComputeBoundingBox",5},
        {"d3dx9_42.dll","D3DXFloat32To16Array",3},
        {"d3dx9_43.dll","D3DXSHDot",3},
        {"d3dx9_43.dll","D3DXSHEvalConeLight",9},
        {"d3dx9_43.dll","D3DXMatrixRotationAxis",3},
        {"d3dx9_43.dll","D3DXQuaternionRotationYawPitchRoll",4},
        {"d3dx9_43.dll","D3DXVec3Unproject",6},
        {"d3dx9_43.dll","D3DXVec4Normalize",2},
        {"d3dx9_43.dll","D3DXMatrixMultiplyTranspose",3},
        {"d3dx9_43.dll","D3DXComputeBoundingBox",5},
        {"d3dx9_43.dll","D3DXFloat32To16Array",3},
        {"d3dx9_42.dll","D3DXMatrixOrthoLH",5},
        {"d3dx9_42.dll","D3DXMatrixOrthoRH",5},
        {"d3dx9_43.dll","D3DXMatrixOrthoLH",5},
        {"d3dx9_43.dll","D3DXMatrixOrthoRH",5},
        {"d3dx9_42.dll","D3DXSHAdd",4},
        {"d3dx9_42.dll","D3DXSHScale",4},
        {"d3dx9_42.dll","D3DXSHEvalDirection",3},
        {"d3dx9_42.dll","D3DXSHRotate",4},
        {"d3dx9_43.dll","D3DXSHAdd",4},
        {"d3dx9_43.dll","D3DXSHScale",4},
        {"d3dx9_43.dll","D3DXSHEvalDirection",3},
        {"d3dx9_43.dll","D3DXSHRotate",4},
        {"d3dx9_42.dll","D3DXOptimizeFaces",5},
        {"d3dx9_42.dll","D3DXOptimizeVertices",5},
        {"d3dx9_43.dll","D3DXOptimizeFaces",5},
        {"d3dx9_43.dll","D3DXOptimizeVertices",5},
        {"d3dx9_42.dll","D3DXMatrixScaling",4},
        {"d3dx9_42.dll","D3DXMatrixTranslation",4},
        {"d3dx9_42.dll","D3DXMatrixMultiply",3},
        {"d3dx9_42.dll","D3DXMatrixTranspose",2},
        {"d3dx9_42.dll","D3DXMatrixInverse",3},
        {"d3dx9_42.dll","D3DXMatrixRotationQuaternion",2},
        {"d3dx9_42.dll","D3DXMatrixRotationYawPitchRoll",4},
        {"d3dx9_42.dll","D3DXMatrixRotationX",2},
        {"d3dx9_42.dll","D3DXMatrixRotationY",2},
        {"d3dx9_42.dll","D3DXMatrixRotationZ",2},
        {"d3dx9_42.dll","D3DXMatrixPerspectiveFovLH",5},
        {"d3dx9_42.dll","D3DXMatrixOrthoOffCenterLH",7},
        {"d3dx9_42.dll","D3DXMatrixLookAtLH",4},
        {"d3dx9_42.dll","D3DXMatrixReflect",2},
        {"d3dx9_42.dll","D3DXVec2Normalize",2},
        {"d3dx9_42.dll","D3DXVec3Normalize",2},
        {"d3dx9_42.dll","D3DXVec3Transform",3},
        {"d3dx9_42.dll","D3DXVec3TransformCoord",3},
        {"d3dx9_42.dll","D3DXVec3TransformNormal",3},
        {"d3dx9_42.dll","D3DXVec4Transform",3},
        {"d3dx9_42.dll","D3DXQuaternionMultiply",3},
        {"d3dx9_42.dll","D3DXQuaternionRotationMatrix",2},
        {"d3dx9_42.dll","D3DXQuaternionNormalize",2},
        {"d3dx9_42.dll","D3DXQuaternionInverse",2},
        {"d3dx9_42.dll","D3DXPlaneFromPointNormal",3},
        {"d3dx9_42.dll","D3DXComputeBoundingSphere",5},
        {"d3dx9_42.dll","D3DXFloat16To32Array",3},
        {"d3dx9_43.dll","D3DXMatrixScaling",4},
        {"d3dx9_43.dll","D3DXMatrixTranslation",4},
        {"d3dx9_43.dll","D3DXMatrixMultiply",3},
        {"d3dx9_43.dll","D3DXMatrixTranspose",2},
        {"d3dx9_43.dll","D3DXMatrixInverse",3},
        {"d3dx9_43.dll","D3DXMatrixRotationQuaternion",2},
        {"d3dx9_43.dll","D3DXMatrixRotationYawPitchRoll",4},
        {"d3dx9_43.dll","D3DXMatrixRotationX",2},
        {"d3dx9_43.dll","D3DXMatrixRotationY",2},
        {"d3dx9_43.dll","D3DXMatrixRotationZ",2},
        {"d3dx9_43.dll","D3DXMatrixPerspectiveFovLH",5},
        {"d3dx9_43.dll","D3DXMatrixOrthoOffCenterLH",7},
        {"d3dx9_43.dll","D3DXMatrixLookAtLH",4},
        {"d3dx9_43.dll","D3DXMatrixReflect",2},
        {"d3dx9_43.dll","D3DXVec2Normalize",2},
        {"d3dx9_43.dll","D3DXVec3Normalize",2},
        {"d3dx9_43.dll","D3DXVec3Transform",3},
        {"d3dx9_43.dll","D3DXVec3TransformCoord",3},
        {"d3dx9_43.dll","D3DXVec3TransformNormal",3},
        {"d3dx9_43.dll","D3DXVec4Transform",3},
        {"d3dx9_43.dll","D3DXQuaternionMultiply",3},
        {"d3dx9_43.dll","D3DXQuaternionRotationMatrix",2},
        {"d3dx9_43.dll","D3DXQuaternionNormalize",2},
        {"d3dx9_43.dll","D3DXQuaternionInverse",2},
        {"d3dx9_43.dll","D3DXPlaneFromPointNormal",3},
        {"d3dx9_43.dll","D3DXComputeBoundingSphere",5},
        {"d3dx9_43.dll","D3DXFloat16To32Array",3},
        // d3dx9 數學補充（d3dx_math_extras.inc）。
        {"d3dx9_43.dll","D3DXMatrixPerspectiveFovRH",5},{"d3dx9_43.dll","D3DXMatrixPerspectiveLH",5},{"d3dx9_43.dll","D3DXMatrixPerspectiveRH",5},{"d3dx9_43.dll","D3DXMatrixPerspectiveOffCenterLH",7},{"d3dx9_43.dll","D3DXMatrixPerspectiveOffCenterRH",7},{"d3dx9_43.dll","D3DXMatrixOrthoOffCenterRH",7},{"d3dx9_43.dll","D3DXMatrixLookAtRH",4},{"d3dx9_43.dll","D3DXMatrixShadow",3},{"d3dx9_43.dll","D3DXMatrixDeterminant",1},{"d3dx9_43.dll","D3DXMatrixDecompose",4},{"d3dx9_43.dll","D3DXMatrixTransformation",7},{"d3dx9_43.dll","D3DXMatrixTransformation2D",7},{"d3dx9_43.dll","D3DXMatrixAffineTransformation",5},{"d3dx9_43.dll","D3DXMatrixAffineTransformation2D",5},{"d3dx9_43.dll","D3DXVec2BaryCentric",6},{"d3dx9_43.dll","D3DXVec3BaryCentric",6},{"d3dx9_43.dll","D3DXVec4BaryCentric",6},{"d3dx9_43.dll","D3DXVec2CatmullRom",6},{"d3dx9_43.dll","D3DXVec3CatmullRom",6},{"d3dx9_43.dll","D3DXVec4CatmullRom",6},{"d3dx9_43.dll","D3DXVec2Hermite",6},{"d3dx9_43.dll","D3DXVec3Hermite",6},{"d3dx9_43.dll","D3DXVec4Hermite",6},{"d3dx9_43.dll","D3DXVec2Transform",3},{"d3dx9_43.dll","D3DXVec2TransformCoord",3},{"d3dx9_43.dll","D3DXVec2TransformNormal",3},{"d3dx9_43.dll","D3DXVec2TransformArray",6},{"d3dx9_43.dll","D3DXVec2TransformCoordArray",6},{"d3dx9_43.dll","D3DXVec2TransformNormalArray",6},{"d3dx9_43.dll","D3DXVec3TransformArray",6},{"d3dx9_43.dll","D3DXVec3TransformCoordArray",6},{"d3dx9_43.dll","D3DXVec3TransformNormalArray",6},{"d3dx9_43.dll","D3DXVec4TransformArray",6},{"d3dx9_43.dll","D3DXPlaneTransformArray",6},{"d3dx9_43.dll","D3DXVec3Project",6},{"d3dx9_43.dll","D3DXVec3ProjectArray",9},{"d3dx9_43.dll","D3DXVec3UnprojectArray",9},{"d3dx9_43.dll","D3DXVec4Cross",4},{"d3dx9_43.dll","D3DXQuaternionRotationAxis",3},{"d3dx9_43.dll","D3DXQuaternionToAxisAngle",3},{"d3dx9_43.dll","D3DXQuaternionExp",2},{"d3dx9_43.dll","D3DXQuaternionLn",2},{"d3dx9_43.dll","D3DXQuaternionSlerp",4},{"d3dx9_43.dll","D3DXQuaternionSquad",6},{"d3dx9_43.dll","D3DXQuaternionSquadSetup",7},{"d3dx9_43.dll","D3DXQuaternionBaryCentric",6},{"d3dx9_43.dll","D3DXPlaneFromPoints",4},{"d3dx9_43.dll","D3DXPlaneIntersectLine",4},{"d3dx9_43.dll","D3DXPlaneNormalize",2},{"d3dx9_43.dll","D3DXPlaneTransform",3},{"d3dx9_43.dll","D3DXColorAdjustContrast",3},{"d3dx9_43.dll","D3DXColorAdjustSaturation",3},{"d3dx9_43.dll","D3DXFresnelTerm",2},{"d3dx9_43.dll","D3DXIntersectTri",8},{"d3dx9_43.dll","D3DXBoxBoundProbe",4},{"d3dx9_43.dll","D3DXSphereBoundProbe",4},
        {"d3dx9_43.dll","D3DXSHMultiply2",3}, {"d3dx9_43.dll","D3DXSHMultiply3",3}, {"d3dx9_43.dll","D3DXSHMultiply4",3}, {"d3dx9_43.dll","D3DXSHMultiply5",3}, {"d3dx9_43.dll","D3DXSHMultiply6",3},
        {"d3dx9_43.dll","D3DXSHRotateZ",4},{"d3dx9_43.dll","D3DXSHEvalDirectionalLight",8},{"d3dx9_43.dll","D3DXSHEvalSphericalLight",9},{"d3dx9_43.dll","D3DXCheckVersion",2},{"d3dx9_43.dll","D3DXDebugMute",1},{"d3dx9_43.dll","D3DXCpuOptimizations",1},{"d3dx9_43.dll","D3DXSHEvalHemisphereLight",7,0,0xc},
        {"msvbvm60.dll","_allmul",2,3},{"crt","_allmul",2,3},
        {"msvbvm60.dll","_CIatan",0},{"msvbvm60.dll","_CIcos",0},{"msvbvm60.dll","_CIexp",0},
        {"msvbvm60.dll","_CIlog",0},{"msvbvm60.dll","_CIsin",0},{"msvbvm60.dll","_CIsqrt",0},{"msvbvm60.dll","_CItan",0},
        {"crt", "_ecvt_s", 6,4},{"crt","_fcvt_s",6,4},{"crt","_ecvt",4,1},{"crt","_fcvt",4,1},{"crt","_gcvt",3,1},{"crt","_gcvt_s",4,4},{"crt","div",2},{"crt","ldiv",2},{"crt","lldiv",3,6},{"crt","imaxdiv",3,6},
#define CRT_FORMAT_PROVIDER(tag, module, index) {module,"_gcvt",3,1,0,0,true},{module,"_gcvt_s",4,4,0,0,true},
#include "crt_output_format_providers.inc"
#undef CRT_FORMAT_PROVIDER
        {"crt","_dtest",1},{"crt","_fdtest",1},{"crt","_ldtest",1},
        {"crt","wcstod",2},{"crt","wcstof",2},{"crt","_wtof",1},
        {"crt","_CIacos",0},{"crt","_CIasin",0},{"crt","_CIatan",0},{"crt","_CIatan2",0},
        {"crt","_CIcos",0},{"crt","_CIcosh",0},{"crt","_CIexp",0},{"crt","_CIfmod",0},
        {"crt","_CIlog",0},{"crt","_CIlog10",0},{"crt","_CIpow",0},{"crt","_CIsin",0},
        {"crt","_CIsinh",0},{"crt","_CIsqrt",0},{"crt","_CItan",0},{"crt","_CItanh",0},
        {"crt","_ftol",0},{"crt","_ftol2",0},{"crt","_ftol2_sse",0},
        {"crt","_clear87",0},{"crt","_clearfp",0},{"crt","_status87",0},{"crt","_statusfp",0},{"crt","_statusfp2",2},
        {"crt", "fetestexcept", 1}, {"crt", "feclearexcept", 1}, {"crt","fegetround",0},{"crt","fesetround",1},{"crt","fegetenv",1},{"crt","fesetenv",1},{"crt","feholdexcept",1},{"crt","fegetexceptflag",2},{"crt","fesetexceptflag",2}, {"crt","feraiseexcept",1},{"crt","feupdateenv",1}, {"crt", "_dclass", 1}, {"crt", "_fdclass", 1}, {"crt", "_ldclass", 1}, {"crt", "_fpclass", 1}, {"crt", "_fpclassf", 1}, {"crt", "_dsign", 1}, {"crt", "_fdsign", 1}, {"crt", "_ldsign", 1}, {"crt", "_control87", 2}, {"crt", "_controlfp", 2}, {"crt","_controlfp_s",3},
        {"crt","__fpe_flt_rounds",0},{"crt","_fpreset",0},{"crt","_except1",6,12},
        {"crt","_dpcomp",2,3},{"crt","_fdpcomp",2},{"crt","ilogb",1,1},{"crt","ilogbf",1},
        {"crt", "acos", 1,1}, {"crt", "acosh", 1,1}, {"crt", "asin", 1,1}, {"crt", "asinh", 1,1},
        {"crt", "atan", 1,1}, {"crt", "atanh", 1,1}, {"crt", "cbrt", 1,1}, {"crt", "ceil", 1,1},
        {"crt", "cos", 1,1}, {"crt", "cosh", 1,1}, {"crt", "erf", 1,1}, {"crt", "erfc", 1,1},
        {"crt", "exp", 1,1}, {"crt", "exp2", 1,1}, {"crt", "expm1", 1,1}, {"crt", "fabs", 1,1},
        {"crt", "floor", 1,1}, {"crt", "log", 1,1}, {"crt", "log10", 1,1}, {"crt", "log1p", 1,1},
        {"crt", "log2", 1,1}, {"crt", "logb", 1,1}, {"crt", "nearbyint", 1,1}, {"crt", "rint", 1,1},
        {"crt", "round", 1,1}, {"crt", "sin", 1,1}, {"crt", "sinh", 1,1}, {"crt", "sqrt", 1,1},
        {"crt", "tan", 1,1}, {"crt", "tanh", 1,1}, {"crt", "tgamma", 1,1}, {"crt", "lgamma", 1,1}, {"crt", "lgammaf", 1}, {"crt", "lgammal", 1,1}, {"crt", "trunc", 1,1},
        {"crt", "atan2", 2,3}, {"crt", "copysign", 2,3}, {"crt", "_copysign", 2,3}, {"crt", "fdim", 2,3},
        {"crt", "fmax", 2,3}, {"crt", "fmin", 2,3}, {"crt", "fmod", 2,3}, {"crt", "hypot", 2,3},
        {"crt", "nextafter", 2,3}, {"crt", "pow", 2,3}, {"crt", "remainder", 2,3}, {"crt", "fma", 3,7},
        {"crt", "nan", 1}, {"crt", "nanl", 1}, {"crt", "nanf", 1}, {"crt", "frexp", 2,1}, {"crt", "modf", 2,1}, {"crt", "ldexp", 2,1}, {"crt", "scalbn", 2,1},
        {"crt", "sinf", 1}, {"crt", "cosf", 1}, {"crt", "tanf", 1}, {"crt", "asinf", 1}, {"crt", "acosf", 1}, {"crt", "atanf", 1},
        {"crt", "sinhf", 1}, {"crt", "coshf", 1}, {"crt", "tanhf", 1}, {"crt", "sqrtf", 1}, {"crt", "cbrtf", 1},
        {"crt", "asinhf", 1}, {"crt", "acoshf", 1}, {"crt", "atanhf", 1}, {"crt", "erff", 1}, {"crt", "erfcf", 1},
        {"crt", "expf", 1}, {"crt", "exp2f", 1}, {"crt", "expm1f", 1}, {"crt", "logf", 1}, {"crt", "log2f", 1}, {"crt", "log10f", 1}, {"crt", "log1pf", 1},
        {"crt", "floorf", 1}, {"crt", "ceilf", 1}, {"crt", "roundf", 1}, {"crt", "truncf", 1}, {"crt", "fabsf", 1}, {"crt", "nearbyintf", 1}, {"crt", "rintf", 1},
        {"crt", "atan2f", 2}, {"crt", "powf", 2}, {"crt", "fmodf", 2}, {"crt", "remainderf", 2}, {"crt", "hypotf", 2}, {"crt", "_hypotf", 2},
        {"crt", "copysignf", 2}, {"crt", "fminf", 2}, {"crt", "fmaxf", 2}, {"crt", "nextafterf", 2}, {"crt", "nexttowardf", 2, 2}, {"crt", "logbf", 1}, {"crt", "fdimf", 2},
        {"crt", "fmaf", 3}, {"crt", "frexpf", 2}, {"crt", "modff", 2}, {"crt", "ldexpf", 2}, {"crt", "scalbnf", 2},
        {"crt", "_j0", 1,1}, {"crt", "_j1", 1,1}, {"crt", "_jn", 2,2}, {"crt", "_y0", 1,1}, {"crt", "_y1", 1,1}, {"crt", "_yn", 2,2},
        {"crt", "_finite", 1,1}, {"crt", "_isnan", 1,1}, {"crt","_finitef",1}, {"crt","_isnanf",1},
        {"crt","_chgsign",1,1}, {"crt","_chgsignf",1},
        {"crt", "lrint", 1,1}, {"crt", "lrintf", 1}, {"crt", "lrintl", 1,1}, {"crt", "llrint", 1,1}, {"crt", "llrintf", 1}, {"crt", "llrintl", 1,1}, {"crt", "lround", 1,1}, {"crt", "lroundf", 1}, {"crt", "lroundl", 1,1}, {"crt", "llround", 1,1}, {"crt", "llroundf", 1}, {"crt", "llroundl", 1,1},
        {"d2d1.dll","D2D1MakeRotateMatrix",3,2},{"d2d1.dll","D2D1MakeSkewMatrix",4,4},
        {"d2d1.dll","D2D1InvertMatrix",1},{"d2d1.dll","D2D1IsMatrixInvertible",1},
        {"d2d1.dll","D2D1ComputeMaximumScaleFactor",1},{"d2d1.dll","D2D1Vec3Length",3},
        {"d2d1.dll","D2D1SinCos",3},{"d2d1.dll","D2D1Tan",1},
        {"d2d1.dll","D2D1ConvertColorSpace",4}, // 包含結構回傳位置。
        {"crt", "atof", 1},
        {"crt", "strtod", 2}, {"crt", "strtof", 2},
        {"crt", "strtold", 2}, {"crt", "wcstold", 2}, {"crt", "_strtod_l", 3}, {"crt", "_strtold_l", 3}, {"crt", "_strtof_l", 3}, {"crt", "_atof_l", 2}, {"crt", "_wcstod_l", 3}, {"crt", "_wcstold_l", 3}, {"crt", "_wcstof_l", 3}, {"crt", "_wtof_l", 2}
    };
    static const auto complete=[]{
        std::vector<WindowsServiceDescriptor> result(std::begin(table),std::end(table));
        for(const auto& owner:crt_locale_exports::providers)for(const auto& entry:crt_port_io::entries)
            result.push_back({owner.module,entry.name,entry.arguments,0,0,0,true});
        for(const auto dll:crt_x87::providers)for(const auto& op:crt_x87::entries)
            result.push_back({dll,op.name,op.stack_bytes?1U:0U,op.stack_bytes==8?1U:0U,0,0,!op.stack_bytes});
        for(const auto dll:{"msvcr80.dll","msvcr90.dll","msvcr100.dll","msvcr110.dll",
                            "msvcr120.dll","msvcr120_app.dll","ucrtbase.dll"})
            result.push_back({dll,"__control87_2",4,0,0,0,true});
        for(const auto& entry:ucrt_float::entries){
            result.push_back({"ucrtbase.dll",entry.name,entry.arguments,entry.wide,0,0,true});
            if(!entry.optional.empty())result.push_back({"ucrtbase.dll",entry.optional,entry.arguments,entry.wide,0,0,true});
        }
        for(const auto& [name,scalar_name]:sse_math_aliases)result.push_back({"crt",name,0});
        for(const auto& operation:complex_operations){
            // 16-byte 結果在兩種 ABI 都有第一個隱藏指標；8-byte 結果使用 RAX／EDX:EAX。
            const unsigned inputs=operation.binary?2U:1U,hidden=!operation.single && !operation.real?1U:0U;
            const bool scale=operation.kind==X64armComplexScale;
            const auto complex_mask=((1U<<(scale?1U:inputs))-1U)<<hidden;
            const auto wide=operation.single?complex_mask:(scale?1U<<(hidden+1):0U);
            result.push_back({"crt",operation.name,inputs+hidden,wide,operation.single?0U:complex_mask});
        }
        return result;
    }();
    return complete;
}
namespace {
double scalar(const GuestState& state, unsigned index) {
    std::uint64_t raw = 0;
    for (unsigned i = 0; i < 8; ++i) raw |= std::uint64_t{state.xmm[index][i]} << (i * 8);
    return std::bit_cast<double>(raw);
}
float scalar_float(const GuestState& state, unsigned index) {
    std::uint32_t raw=0;for(unsigned i=0;i<4;++i)raw|=std::uint32_t{state.xmm[index][i]}<<(i*8);
    return std::bit_cast<float>(raw);
}
std::uint64_t scalar_result_bits(double value,bool single){
#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif
    return single?std::bit_cast<std::uint32_t>(static_cast<float>(value)):std::bit_cast<std::uint64_t>(value);
}
void push_x87_result(GuestState& state,extFloat80_t value) {
    const auto top=((state.x87_status>>11)+7U)&7U;
    state.x87[top]={value.signif,value.signExp};
    state.x87_status=static_cast<std::uint16_t>((state.x87_status&~0x3800U)|(top<<11));
    state.x87_tag=static_cast<std::uint16_t>((state.x87_tag&~(3U<<(top*2)))|(x87_tag(state.x87[top])<<(top*2)));
}
void conversion_result(GuestState& state,bool x86,double value,bool single){
#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif
    // 未選取的 float 轉換不能投機執行，否則 double 回傳也可能在提交後新增例外。
    if(x86){
        push_x87_result(state,f64_to_extF80({std::bit_cast<std::uint64_t>(value)}));
    }else{
        const auto raw=scalar_result_bits(value,single);
        for(unsigned i=0;i<(single?4U:8U);++i)state.xmm[0][i]=static_cast<std::uint8_t>(raw>>(8*i));
    }
}
// lgamma 的 Windows CRT 錯誤契約：極點（x ≤ 0 的整數）舉起 divide-by-zero、有限輸入溢位舉起 overflow，errno 皆為 ERANGE。
// 宿主 libm 對極點不一定設定 errno／fenv，在運算函式內補足，讓純量快速路徑（含 worker 常駐入口）與完整服務提交相同結果。
// 使用可重入的 lgamma_r：worker 同時運算時不寫共用的 signgam。
template<class T,T(*Function)(T,int*)>
static T windows_lgamma_value(T input){
#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif
    int sign{};const auto value=Function(input,&sign);
    if(std::isfinite(input) && input<=T{} && std::trunc(input)==input){errno=ERANGE;std::feraiseexcept(FE_DIVBYZERO);}
    else if(std::isfinite(input) && std::isinf(value)){errno=ERANGE;std::feraiseexcept(FE_OVERFLOW);}
    return value;
}
static double windows_lgamma(double input){return windows_lgamma_value<double,::lgamma_r>(input);}
static float windows_lgammaf(float input){return windows_lgamma_value<float,::lgammaf_r>(input);}
using Unary = double(*)(double);
static const std::pair<std::string_view, Unary> math_double_unary[]{
    {"acos",std::acos},{"acosh",std::acosh},{"asin",std::asin},{"asinh",std::asinh},{"atan",std::atan},{"atanh",std::atanh},
    {"cbrt",std::cbrt},{"ceil",std::ceil},{"cos",std::cos},{"cosh",std::cosh},{"erf",std::erf},{"erfc",std::erfc},
    {"exp",std::exp},{"exp2",std::exp2},{"expm1",std::expm1},{"floor",std::floor},
    {"log",std::log},{"log10",std::log10},{"log1p",std::log1p},{"log2",std::log2},{"logb",std::logb},
    {"nearbyint",std::nearbyint},{"rint",std::rint},{"round",std::round},{"sin",std::sin},{"sinh",std::sinh},
    {"sqrt",std::sqrt},{"tan",std::tan},{"tanh",std::tanh},{"tgamma",std::tgamma},{"lgamma",windows_lgamma},{"lgammal",windows_lgamma},{"trunc",std::trunc}
};
// 宿主 libm 的 fmod／remainder 在 y＝0 或 x＝±∞ 時只回 NaN，不舉起 invalid 也不設定 errno；
// Windows CRT 與 x87 FPREM 會舉起 invalid（errno＝EDOM）並回 x86 預設 NaN。共用給數學表與 x87 _CIfmod。
template<class T,class Bits>
T ieee_remainder_domain(T x,T y,T(*function)(T,T),Bits indefinite){
    if(!std::isnan(x) && !std::isnan(y) && (std::isinf(x) || y==T{})){std::feraiseexcept(FE_INVALID);return std::bit_cast<T>(indefinite);}
    return function(x,y);
}
double ieee_fmod(double x,double y){return ieee_remainder_domain<double>(x,y,static_cast<double(*)(double,double)>(std::fmod),UINT64_C(0xfff8000000000000));}
double ieee_remainder(double x,double y){return ieee_remainder_domain<double>(x,y,static_cast<double(*)(double,double)>(std::remainder),UINT64_C(0xfff8000000000000));}
float ieee_fmodf(float x,float y){return ieee_remainder_domain<float>(x,y,static_cast<float(*)(float,float)>(std::fmod),UINT32_C(0xffc00000));}
float ieee_remainderf(float x,float y){return ieee_remainder_domain<float>(x,y,static_cast<float(*)(float,float)>(std::remainder),UINT32_C(0xffc00000));}
using Binary = double(*)(double,double);
static const std::pair<std::string_view, Binary> math_double_binary[]{
    {"atan2",std::atan2},{"fdim",std::fdim},
    {"fmax",std::fmax},{"fmin",std::fmin},{"fmod",ieee_fmod},{"hypot",std::hypot},
    {"nextafter",std::nextafter},{"pow",std::pow},{"remainder",ieee_remainder}
};
using FloatUnary=float(*)(float);
static const std::pair<std::string_view,FloatUnary> math_float_unary[]{
    {"sinf",std::sin},{"cosf",std::cos},{"tanf",std::tan},{"asinf",std::asin},{"acosf",std::acos},{"atanf",std::atan},
    {"sinhf",std::sinh},{"coshf",std::cosh},{"tanhf",std::tanh},{"sqrtf",std::sqrt},{"cbrtf",std::cbrt},
    {"asinhf",std::asinh},{"acoshf",std::acosh},{"atanhf",std::atanh},{"erff",std::erf},{"erfcf",std::erfc},
    {"expf",std::exp},{"exp2f",std::exp2},{"expm1f",std::expm1},{"logf",std::log},{"logbf",std::logb},{"log2f",std::log2},{"log10f",std::log10},{"log1pf",std::log1p},
    {"floorf",std::floor},{"ceilf",std::ceil},{"roundf",std::round},{"truncf",std::trunc},{"nearbyintf",std::nearbyint},{"rintf",std::rint},
    {"lgammaf",windows_lgammaf}};
using FloatBinary=float(*)(float,float);
static const std::pair<std::string_view,FloatBinary> math_float_binary[]{
    {"atan2f",std::atan2},{"powf",std::pow},{"fmodf",ieee_fmodf},{"remainderf",ieee_remainderf},{"hypotf",std::hypot},{"_hypotf",std::hypot},
    {"fminf",std::fmin},{"fmaxf",std::fmax},{"nextafterf",std::nextafter},{"fdimf",std::fdim}};
struct IntegerRounding {
    std::string_view name;
    bool single{},large{},directional{};
};
static constexpr IntegerRounding integer_rounding[]{
    {"lrint",false,false,true},{"lrintf",true,false,true},{"lrintl",false,false,true},
    {"llrint",false,true,true},{"llrintf",true,true,true},{"llrintl",false,true,true},
    {"lround",false,false,false},{"lroundf",true,false,false},{"lroundl",false,false,false},
    {"llround",false,true,false},{"llroundf",true,true,false},{"llroundl",false,true,false}};
const IntegerRounding* integer_rounding_operation(std::string_view name) noexcept {
    for(const auto& operation:integer_rounding)if(operation.name==name)return &operation;
    return nullptr;
}
std::uint64_t round_integer(double input,const IntegerRounding& operation){
#if defined(__clang__)
    // 例外旗標是客體可見結果；不得提前計算未選取的 rint／round 分支。
#pragma STDC FENV_ACCESS ON
#endif
    // Windows long 為 32 位；lrint 使用目前 RC，lround 的半值固定離零。
    // 超界／NaN／Infinity 保留既有 Windows CRT 契約：回傳零並提交 FE_INVALID。
    const auto rounded=operation.directional?std::rint(input):std::round(input);
    const auto limit=operation.large?0x1p63:0x1p31;
    if(!std::isfinite(rounded) || rounded< -limit || rounded>=limit){std::feraiseexcept(FE_INVALID);return 0;}
    if(operation.directional && rounded!=input)std::feraiseexcept(FE_INEXACT);
    // 只做一次已驗證範圍的浮點轉換；避免最佳化器同時計算 32／64 位候選值，
    // 讓合法的 64 位結果因不會採用的 32 位轉換而誤設 FE_INVALID。
    const auto value=static_cast<std::uint64_t>(static_cast<std::int64_t>(rounded));
    return operation.large?value:static_cast<std::uint32_t>(value);
}
using Environment=WindowsMathEnvironment;
unsigned math_exception_flags(unsigned raised){
    return ((raised&FE_INVALID)?1U:0U)|((raised&FE_DIVBYZERO)?4U:0U)|
        ((raised&FE_OVERFLOW)?8U:0U)|((raised&FE_UNDERFLOW)?16U:0U)|((raised&FE_INEXACT)?32U:0U);
}
unsigned math_error(unsigned raised,int host_error){
    return host_error ? (host_error==EDOM?33U:host_error==ERANGE?34U:22U):
        (raised&FE_INVALID)?33U:(raised&(FE_DIVBYZERO|FE_OVERFLOW|FE_UNDERFLOW))?34U:0U;
}
unsigned commit_math_environment(GuestState& state,GuestMemory& memory,std::uint64_t errno_cell,bool x86,const Environment& environment){
    const auto raised=static_cast<unsigned>(Environment::raised());
    const auto fp_flags=math_exception_flags(raised);
    if(x86){state.x87_status=static_cast<std::uint16_t>(state.x87_status|fp_flags);if(fp_flags&~static_cast<unsigned>(state.x87_control)&63U)state.x87_status|=0x8080;}
    else state.mxcsr|=fp_flags;
    const auto error=math_error(raised,environment.error());
    // errno_cell 為 0：只提交浮點狀態（STL 的純算術不修改 errno）。
    if (error && errno_cell) memory.store(GuestAddress{errno_cell},32,static_cast<std::uint32_t>(error));
    return static_cast<unsigned>(raised);
}

}

enum class ScalarRounding : std::uint8_t { General, Floor, Ceil, Trunc, Away, Current, Exact };
enum class ScalarSign { None, Absolute, Negate, Copy };
struct ScalarMathOperation {
    std::string_view name;
    Unary double_unary{};
    Binary double_binary{};
    FloatUnary float_unary{};
    FloatBinary float_binary{};
    const IntegerRounding* integer{};
    ScalarRounding rounding{ScalarRounding::General};
    bool xmm_abi{};
    ScalarSign sign{};
    bool single() const noexcept {return float_unary || float_binary || (sign!=ScalarSign::None && name.ends_with('f'));}
};

/* 符號運算直接處理 IEEE 位元，保留 NaN payload 與次正規數，與 MXCSR 的 DAZ／FTZ 無關。 */
static std::uint64_t sign_result_bits(const ScalarMathOperation& op,std::uint64_t first,std::uint64_t second) {
    const auto mask=op.single()?UINT64_C(1)<<31:UINT64_C(1)<<63;
    if(op.sign==ScalarSign::Negate)return first^mask;
    return (first&~mask)|(op.sign==ScalarSign::Copy ? second&mask : 0);
}
const ScalarMathOperation* scalar_math_operation(const WindowsServiceDescriptor& service) {
    // 純量值進、純量值出：不配置、不等候、不回呼，不操作 GUI／IO 或 LastError。
    // 同一登錄表同時供一般 provider 與快速入口使用，不另外辨識程式或呼叫位址。
    static const auto operations=[]{
        std::vector<ScalarMathOperation> result;
        for(const auto& [name,function]:math_double_unary)result.push_back({name,function});
        for(const auto& [name,function]:math_double_binary)result.push_back({name,{},function});
        for(const auto& [name,function]:math_float_unary)result.push_back({name,{},{},function});
        for(const auto& [name,function]:math_float_binary)result.push_back({name,{},{},{},function});
        for(const auto& operation:integer_rounding)result.push_back({operation.name,{},{},{},{},&operation});
        for(auto& operation:result){
            const auto name=operation.name;
            if(name=="floor" || name=="floorf")operation.rounding=ScalarRounding::Floor;
            else if(name=="ceil" || name=="ceilf")operation.rounding=ScalarRounding::Ceil;
            else if(name=="trunc" || name=="truncf")operation.rounding=ScalarRounding::Trunc;
            else if(name=="round" || name=="roundf")operation.rounding=ScalarRounding::Away;
            else if(name=="nearbyint" || name=="nearbyintf")operation.rounding=ScalarRounding::Current;
            else if(name=="rint" || name=="rintf")operation.rounding=ScalarRounding::Exact;
        }
        const std::pair<std::string_view,ScalarSign> signs[]{
            {"fabs",ScalarSign::Absolute},{"fabsf",ScalarSign::Absolute},
            {"_chgsign",ScalarSign::Negate},{"_chgsignf",ScalarSign::Negate},
            {"copysign",ScalarSign::Copy},{"_copysign",ScalarSign::Copy},{"copysignf",ScalarSign::Copy}};
        for(const auto& [name,sign]:signs){
            ScalarMathOperation operation{name};
            operation.sign=sign;
            result.push_back(operation);
        }
        for(const auto& [name,scalar_name]:sse_math_aliases){
            const auto found=std::find_if(result.begin(),result.end(),[&](const auto& item){return item.name==scalar_name;});
            if(found==result.end())throw std::logic_error("SSE2 CRT helper 缺少對應數學運算");
            auto alias=*found;alias.name=name;alias.xmm_abi=true;result.push_back(alias);
        }
        return result;
    }();
    const auto find=[&](const WindowsServiceDescriptor& descriptor)->const ScalarMathOperation*{
        if(descriptor.family!="crt")return nullptr;
        for(const auto& operation:operations)if(operation.name==descriptor.symbol)return &operation;
        return nullptr;
    };
    const auto descriptors=runtime_service_descriptors();
    // 每筆只存 operations 的序號加一（0 代表沒有對應運算），近六萬筆指標要 0.45 MiB。
    static const auto indexed=[&]{
        if(operations.size()>=UINT16_MAX)throw std::length_error("純量數學運算過多");
        std::vector<std::uint16_t> result;result.reserve(descriptors.size());
        for(const auto& descriptor:descriptors){
            const auto* operation=find(descriptor);
            result.push_back(operation?static_cast<std::uint16_t>(operation-operations.data()+1):std::uint16_t{0});
        }
        return result;
    }();
    const auto address=reinterpret_cast<std::uintptr_t>(&service),begin=reinterpret_cast<std::uintptr_t>(descriptors.data());
    if(address>=begin && address-begin<descriptors.size_bytes() && (address-begin)%sizeof(service)==0){
        const auto code=indexed[(address-begin)/sizeof(service)];return code?&operations[code-1U]:nullptr;
    }
    return find(service);
}
bool scalar_math_requested() noexcept {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_SCALAR_MATH");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
bool scalar_math_xmm_abi(const WindowsServiceDescriptor& service) noexcept {
    try{const auto* operation=scalar_math_operation(service);return operation && operation->xmm_abi;}catch(...){return false;}
}
unsigned scalar_math_recipe(const WindowsServiceDescriptor& service) noexcept {
    // 核心 ARM64 配方涵蓋已核准輸入與浮點模式；其餘交回同一入口的純量值服務。
    // 範圍錯誤的原生路徑須具備 resident_scalar_errors 提供的私人格位契約。
    const auto* operation=scalar_math_operation(service);
    if(!operation || operation->xmm_abi)return 0;
    if(operation->name=="expf")return 1;
    if(operation->name=="log2")return 2;
    if(operation->name=="logf")return 3;
    if(operation->name=="sinf")return 4;
    if(operation->name=="cosf")return 5;
    if(operation->name=="lrintf")return 6;
    if(operation->name=="lrint")return 7;
    if(operation->name=="lroundf")return 8;
    if(operation->name=="lround")return 9;
    if(operation->name=="acosf")return 10;
    if(operation->name=="powf")return 11;
    if(operation->name=="hypot")return 12;
    if(operation->name=="cos")return 13;
    if(operation->name=="sin")return 14;
    if(operation->name=="log")return 15;
    if(operation->name=="exp")return 16;
    static const bool atan_recipes=[] {
        const auto* setting=std::getenv("X64ARM_SCALAR_ATAN_RECIPES");
        return !setting || std::string_view(setting)!="0";
    }();
    if(atan_recipes){
        if(operation->name=="atanf")return 17;
        if(operation->name=="atan")return 18;
        if(operation->name=="atan2f")return 19;
        if(operation->name=="atan2")return 20;
    }
    static const bool range_native=[] {
        const auto* setting=std::getenv("X64ARM_SCALAR_RANGE_NATIVE");
        return !setting || std::string_view(setting)!="0";
    }();
    if(range_native && operation->name=="acos")return 21;
    // 固定方向家族共用核心 FRINT 配方，特殊值仍由原服務處理。
    static const bool fixed_round_recipes=[] {
        const auto* setting=std::getenv("X64ARM_SCALAR_FIXED_ROUND_RECIPES");
        return !setting || std::string_view(setting)!="0";
    }();
    if(fixed_round_recipes){
        if(operation->name=="floorf")return 22;
        if(operation->name=="floor")return 23;
        if(operation->name=="ceilf")return 24;
        if(operation->name=="ceil")return 25;
        if(operation->name=="truncf")return 26;
        if(operation->name=="trunc")return 27;
        if(operation->name=="roundf")return 28;
        if(operation->name=="round")return 29;
    }
    // 正規正數與正負零共用核心 FSQRT；特殊值沿原純量服務保留 errno／FP 契約。
    static const bool square_root_recipes=[] {
        const auto* setting=std::getenv("X64ARM_SCALAR_SQRT_RECIPES");
        return !setting || std::string_view(setting)!="0";
    }();
    if(square_root_recipes){
        if(operation->name=="sqrtf")return 30;
        if(operation->name=="sqrt")return 31;
    }
    return 0;
}
namespace {
#if defined(__aarch64__) && defined(__APPLE__)
template<class Float> Float hardware_round_integral(Float input,unsigned mode) {
    Float result;
    // 明確指定捨入方向，不改寫 FPCR，也不讓 FRINTI 使用宿主的 RC。
    // 呼叫前已排除非零次正規與 NaN；這些 FRINT 不產生 inexact。
#define X64ARM_ROUND_INTEGRAL(op) \
    if constexpr(sizeof(Float)==4)asm volatile(op " %s0, %s1":"=w"(result):"w"(input):"memory"); \
    else asm volatile(op " %d0, %d1":"=w"(result):"w"(input):"memory")
    switch(mode){
    case 0: X64ARM_ROUND_INTEGRAL("frintn");break;
    case 1: X64ARM_ROUND_INTEGRAL("frintm");break;
    case 2: X64ARM_ROUND_INTEGRAL("frintp");break;
    case 3: X64ARM_ROUND_INTEGRAL("frintz");break;
    default: X64ARM_ROUND_INTEGRAL("frinta");break;
    }
#undef X64ARM_ROUND_INTEGRAL
    return result;
}
template<class UInt,class Float,unsigned Fraction,unsigned Exponent>
bool direct_round_integral(UInt input,UInt& output,std::uint32_t& mxcsr,ScalarRounding operation) {
    constexpr UInt sign=UInt{1}<<(sizeof(UInt)*8-1),fraction=(UInt{1}<<Fraction)-1;
    constexpr UInt exponent=((UInt{1}<<Exponent)-1)<<Fraction;
    // 特殊值仍走共用 libm 環境，保留宿主 FZ/DN、NaN payload 與例外／errno 契約。
    if((input&exponent)==exponent || (!(input&exponent) && (input&fraction)))return false;
    unsigned mode;
    switch(operation){
    case ScalarRounding::Floor:mode=1;break;
    case ScalarRounding::Ceil:mode=2;break;
    case ScalarRounding::Trunc:mode=3;break;
    case ScalarRounding::Away:mode=4;break;
    default:mode=(mxcsr>>13)&3U;break;
    }
    const auto result=std::bit_cast<UInt>(hardware_round_integral(std::bit_cast<Float>(input),mode));
    // rint 唯一額外效果為精度 sticky；直接提交，不污染宿主 FPSR。
    if(operation==ScalarRounding::Exact && (input&~sign)!=(result&~sign))mxcsr|=32U;
    output=result;
    return true;
}
bool direct_round_integral(std::uint64_t input,std::uint64_t& output,std::uint32_t& mxcsr,const ScalarMathOperation& operation) {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_SCALAR_ROUNDING");return !setting || std::string_view(setting)!="0";}();
    if(!enabled)return false;
    if(operation.single()){
        std::uint32_t result{};
        if(!direct_round_integral<std::uint32_t,float,23,8>(static_cast<std::uint32_t>(input),result,mxcsr,operation.rounding))return false;
        output=result;return true;
    }
    return direct_round_integral<std::uint64_t,double,52,11>(input,output,mxcsr,operation.rounding);
}
bool direct_round_integral(GuestState& state,const ScalarMathOperation& operation) {
    std::uint64_t input{},result{};std::memcpy(&input,state.xmm[0].data(),sizeof(input));
    if(!direct_round_integral(input,result,state.mxcsr,operation))return false;
    std::memcpy(state.xmm[0].data(),&result,operation.single()?4:8);return true;
}
#endif
}
#ifdef X64ARM_HOST_SERVICES_SCALAR_NATIVE
// X64ARM_SCALAR_ERRNO_RESIDENT=0 讓需要 errno 的結果退回完整服務入口，供同成品開關對照。
static bool scalar_errno_resident_requested() noexcept {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_SCALAR_ERRNO_RESIDENT");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
template<bool Worker>
static bool invoke_native_scalar_math_impl(ResidentScalarCall& call,GuestMemory& memory,const ScalarMathOperation& operation,
                                           std::uint64_t errno_cell,const ResidentScalarErrors* errors) noexcept {
#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif
    try{
        // 沿 WindowsCall 的完整 Win64 框架契約；無效時不運算，交回原服務產生同一故障。
        // Win32 只接受 SSE2 helper 的暫存器 ABI：返回位址 4 位元組、沒有堆疊參數與 home 區。
        const bool win32=memory.execution_mode()==ExecutionMode::X86;
        if(win32){if(!operation.xmm_abi || call.stack>UINT64_C(0xfffffffb))return false;}
        else if(operation.xmm_abi || memory.execution_mode()!=ExecutionMode::X64 || call.stack%16!=8 || call.stack>UINT64_MAX-40)return false;
        std::uint64_t target{};
        if(win32){
            if constexpr(Worker){
                const auto stack=memory.native_window(GuestAddress{call.stack},permission(Access::Read));
                if(!stack.data || stack.after<4)return false;
                std::uint32_t value{};std::memcpy(&value,stack.data,4);target=value;
            }else{
                memory.check(GuestAddress{call.stack},4,Access::Read);
                target=memory.load(GuestAddress{call.stack},32);
            }
        }else if constexpr(Worker){
            // worker 僅借用不改映射／頁面快取的視窗；跨頁 home 區及 COW
            // 等未核准存取交回協調者，保留原 WindowsCall 的故障契約。
            const auto stack=memory.native_window(GuestAddress{call.stack},permission(Access::Read));
            const auto home=memory.native_window(GuestAddress{call.stack+8},permission(Access::Write));
            if(!stack.data || stack.after<8 || !home.data || home.after<32)return false;
            std::memcpy(&target,stack.data,8);
        }else{
            memory.check(GuestAddress{call.stack},8,Access::Read);
            memory.check(GuestAddress{call.stack+8},32,Access::Write);
            target=memory.load(GuestAddress{call.stack},64);
        }
        auto mxcsr=call.mxcsr;std::uint64_t result{},integer{};
        const auto width=operation.integer?0U:operation.single()?4U:8U;
        if(operation.sign!=ScalarSign::None){
            call.result=sign_result_bits(operation,call.first,call.second);
            call.width=width;
            call.integer=0;
            call.next=target;
            call.environment.retain();
            return true;
        }
#if defined(__aarch64__) && defined(__APPLE__)
        if(operation.rounding!=ScalarRounding::General && direct_round_integral(call.first,result,mxcsr,operation)){
            call.integer=0;call.result=result;call.width=width;call.mxcsr=mxcsr;call.next=target;
            if(win32)call.stack-=4;
            call.environment.retain();return true;
        }
#endif
        Environment environment(mxcsr,&call.environment);
        const auto input_double=[&](unsigned n){return std::bit_cast<double>(static_cast<std::uint64_t>(x64arm_math_input_float_bits(n?call.second:call.first,64,mxcsr)));};
        const auto input_float=[&](unsigned n){return std::bit_cast<float>(static_cast<std::uint32_t>(x64arm_math_input_float_bits(n?call.second:call.first,32,mxcsr)));};
        double value{};float single_value{};
        if(operation.integer){
            const auto& conversion=*operation.integer;
            integer=round_integer(conversion.single?static_cast<double>(input_float(0)):input_double(0),conversion);
        }else if(operation.double_unary)value=operation.double_unary(input_double(0));
        else if(operation.double_binary)value=operation.double_binary(input_double(0),input_double(1));
        else if(operation.float_unary)single_value=operation.float_unary(input_float(0));
        else single_value=operation.float_binary(input_float(0),input_float(1));
        const auto raised=static_cast<unsigned>(Environment::raised());
        // SSE2 helper 遇未遮罩例外由完整服務拋 STATUS_FLOAT_*；這裡尚未提交任何狀態，直接交回。
        if(operation.xmm_abi && (math_exception_flags(raised)&~(call.mxcsr>>7)&63U))return false;
        mxcsr|=math_exception_flags(raised);
        const auto error=math_error(raised,environment.error());
        // errno 與完整入口相同：先寫 errno 格位，再由核心提交回傳值與返回堆疊。
        // errno 格位與返回堆疊重疊、或關閉開關時，仍交回完整入口保留原寫入順序；
        // 寫入故障由 catch 交回原服務產生同一故障，這裡不改動 call。
        if(error){
            if(!scalar_errno_resident_requested())return false;
            if(errno_cell+4>call.stack && errno_cell<call.stack+40)return false;
            if constexpr(Worker){
                if(!errors->cell || errno_cell!=errors->guest_address)return false;
                const auto error_value=static_cast<std::uint32_t>(error);
                std::memcpy(errors->cell,&error_value,sizeof(error_value));
            }else memory.store(GuestAddress{errno_cell},32,static_cast<std::uint32_t>(error));
        }
        if(!operation.integer)result=scalar_result_bits(operation.single()?static_cast<double>(single_value):value,operation.single());
        call.integer=integer;call.result=result;call.width=width;call.mxcsr=mxcsr;call.next=target;
        // 核心提交時固定以 call.stack+8 作為新 RSP（Win64 返回位址）；Win32 只彈出 4 位元組。
        if(win32)call.stack-=4;
        const auto magnitude=std::bit_cast<std::uint32_t>(single_value)&0x7fffffffU;
        const bool exact_return=operation.integer || !operation.single() || !magnitude ||
            (magnitude>=0x00800000U && magnitude<0x7f800000U);
        if(exact_return && !(raised&0x80U))call.environment.retain_committed_status();
        return true;
    }catch(...){call.environment.retained=0;return false;}
}
bool invoke_native_scalar_math(ResidentScalarCall& call,GuestMemory& memory,const ScalarMathOperation& operation,
                               std::uint64_t errno_cell) noexcept {
    return invoke_native_scalar_math_impl<false>(call,memory,operation,errno_cell,nullptr);
}
bool invoke_native_context_scalar_math(ResidentScalarCall& call,GuestMemory& memory,const ScalarMathOperation& operation,
                                       const ResidentScalarErrors& errors) noexcept {
    return invoke_native_scalar_math_impl<true>(call,memory,operation,errors.guest_address,&errors);
}
#endif
void invoke_scalar_math(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,
                        const ScalarMathOperation& operation,std::uint64_t errno_cell,bool x86,const ResidentHostEnvironment* boundary) {
#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif
    const WindowsCall arg(state,memory,service);
    if(operation.xmm_abi && !x86)throw HostCallFault("SSE2 CRT helper 僅提供 Win32 暫存器 ABI");
    const bool stack_float=x86 && !operation.xmm_abi;
    if(operation.sign!=ScalarSign::None){
        const auto width=operation.single()?4U:8U;
        const auto raw=[&](unsigned index){
            if(stack_float)return arg(index);
            std::uint64_t bits{};
            std::memcpy(&bits,state.xmm[index].data(),width);
            return bits;
        };
        const auto bits=sign_result_bits(operation,raw(0),operation.sign==ScalarSign::Copy?raw(1):0);
        if(stack_float){
            const auto value=operation.single()?f32_to_extF80({static_cast<std::uint32_t>(bits)}):f64_to_extF80({bits});
            push_x87_result(state,value);
        }else std::memcpy(state.xmm[0].data(),&bits,width);
        arg.return_to(state,0);
        return;
    }
#if defined(__aarch64__) && defined(__APPLE__)
    // Win64 純量取整家族共用硬體路徑；Win32 x87 ABI 沿用原來的環境與回傳流程。
    if(!x86 && operation.rounding!=ScalarRounding::General && direct_round_integral(state,operation)){
        arg.return_to(state,0);
#ifdef X64ARM_HOST_SERVICES_RETAINED_FP
        // 此路徑已排除 NaN／次正規；FRINT 非 exact 形式不寫 FPSR，rint 的 PE 直接交 MXCSR。
        if(boundary)boundary->retain();
#endif
        return;
    }
#endif
    Environment environment(stack_float?static_cast<std::uint32_t>((state.x87_control>>10)&3U)<<13:state.mxcsr,boundary);
    // x87 的堆疊 ABI 不受 MXCSR.DAZ 影響；Win64 與 SSE2 helper 共用位元輸入契約。
    const auto input_double=[&](unsigned n){return stack_float?std::bit_cast<double>(arg(n)):
        std::bit_cast<double>(static_cast<std::uint64_t>(x64arm_math_input_float_bits(std::bit_cast<std::uint64_t>(scalar(state,n)),64,state.mxcsr)));};
    const auto input_float=[&](unsigned n){return stack_float?std::bit_cast<float>(static_cast<std::uint32_t>(arg(n))):
        std::bit_cast<float>(static_cast<std::uint32_t>(x64arm_math_input_float_bits(std::bit_cast<std::uint32_t>(scalar_float(state,n)),32,state.mxcsr)));};
    if(operation.integer){
        const auto& conversion=*operation.integer;
        const auto value=round_integer(conversion.single?static_cast<double>(input_float(0)):input_double(0),conversion);
        const auto raised=commit_math_environment(state,memory,errno_cell,x86,environment);
        if(x86 && conversion.large)state.reg(Gpr::Rdx)=static_cast<std::uint32_t>(value>>32);
        arg.return_to(state,value);
#ifdef X64ARM_HOST_SERVICES_COMMITTED_FP_STATUS
        // CRT 沒有把 IDC 當成 DE 提交；含 IDC 的狀態不能借給核心重新摺疊。
        if(boundary && !x86 && !(raised&0x80U))boundary->retain_committed_status();
#else
        (void)raised;
#endif
        return;
    }
    double value{};float single_value{};
    if(operation.double_unary)value=operation.double_unary(input_double(0));
    else if(operation.double_binary)value=operation.double_binary(input_double(0),input_double(1));
    else if(operation.float_unary)single_value=operation.float_unary(input_float(0));
    else single_value=operation.float_binary(input_float(0),input_float(1));
    const auto raised=commit_math_environment(state,memory,errno_cell,stack_float,environment);
    if(operation.xmm_abi){
        const auto unmasked=math_exception_flags(raised)&~(state.mxcsr>>7)&63U;
        if(unmasked){
            const auto code=(unmasked&1)?0xc0000090U:(unmasked&4)?0xc000008eU:
                (unmasked&8)?0xc0000091U:(unmasked&16)?0xc0000093U:0xc000008fU;
            throw CpuFault(code,"SSE2 CRT helper 未遮罩的浮點例外");
        }
    }
    conversion_result(state,stack_float,operation.single()?static_cast<double>(single_value):value,operation.single());
    arg.return_to(state,0);
#ifdef X64ARM_HOST_SERVICES_COMMITTED_FP_STATUS
    // Win64 double 回傳只搬移位元；float 沿用既有 double 中介 ABI，但僅對正規值
    // 與零宣告保留，確保提交後的兩次精度轉換不產生新的例外。特殊值沿用清除流程。
    const auto bits=std::bit_cast<std::uint32_t>(single_value),magnitude=bits&0x7fffffffU;
    const bool exact_return=!operation.single() || !magnitude ||
        (magnitude>=0x00800000U && magnitude<0x7f800000U);
    if(boundary && !x86 && exact_return && !(raised&0x80U))boundary->retain_committed_status();
#else
    (void)raised;
#endif
}
void windows_floating_return(GuestState& state,bool x86,double value,bool single){conversion_result(state,x86,value,single);}
unsigned windows_commit_math_environment(GuestState& state,GuestMemory& memory,std::uint64_t errno_cell,bool x86,const WindowsMathEnvironment& environment){
    return commit_math_environment(state,memory,errno_cell,x86,environment);
}
// Win32 CRT x87 暫存器 ABI（_CI* 以 ST0／ST1 進、ST0 出；_ftol* 以 ST0 進、EAX／EDX 出）。協調者以目前執行緒、
// worker 以呼叫執行緒的 errno 格位共用同一實作。
std::optional<std::uint32_t> WindowsServices::invoke_x87_crt_math(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,std::uint64_t errno_cell) {
#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif
    const WindowsCall arg(state,memory,service);const auto symbol=service.symbol;
    if(!x86_)throw HostCallFault("此 CRT 特殊呼叫慣例僅提供 x86");
    check_x87_pending(state);
    const bool integral=symbol.starts_with("_ftol");
    // 整數轉換完全由 SoftFloat 處理，不讀寫宿主 FPCR／FPSR 或 errno。
    std::optional<Environment> environment;
    if(!integral)environment.emplace(static_cast<std::uint32_t>((state.x87_control>>10)&3U)<<13);
    struct SoftEnvironment {
        uint_fast8_t rounding{softfloat_roundingMode},tininess{softfloat_detectTininess},exceptions{softfloat_exceptionFlags};
        explicit SoftEnvironment(unsigned control){constexpr uint_fast8_t modes[]{softfloat_round_near_even,softfloat_round_min,softfloat_round_max,softfloat_round_minMag};softfloat_roundingMode=modes[(control>>10)&3];softfloat_detectTininess=softfloat_tininess_afterRounding;softfloat_exceptionFlags=0;}
        ~SoftEnvironment(){softfloat_roundingMode=rounding;softfloat_detectTininess=tininess;softfloat_exceptionFlags=exceptions;}
    } soft_environment(state.x87_control);
    const auto top=(state.x87_status>>11)&7U;unsigned raised=0;bool stack_fault=false;
    const auto read=[&](unsigned logical){const auto index=(top+logical)&7U;if(((state.x87_tag>>(index*2))&3U)==3){raised|=1;stack_fault=true;return extFloat80_t{UINT64_C(0xc000000000000000),0xffff};}const auto value=state.x87[index];if(!(value.sign_exponent&0x7fffU) && value.significand)raised|=2;return extFloat80_t{value.significand,value.sign_exponent};};
    const auto first=read(0);const bool binary_input=symbol=="_CIatan2" || symbol=="_CIfmod" || symbol=="_CIpow";
    std::uint64_t integer=0;double value=0;
    if(integral)integer=static_cast<std::uint64_t>(extF80_to_i64_r_minMag(first,true));
    else {
        const auto a=std::bit_cast<double>(extF80_to_f64(first).v);
        if(binary_input){const auto b=std::bit_cast<double>(extF80_to_f64(read(1)).v);value=symbol=="_CIatan2"?std::atan2(b,a):symbol=="_CIfmod"?ieee_fmod(b,a):std::pow(b,a);}
        else {using Function=double(*)(double);static const std::pair<std::string_view,Function> functions[]{
            {"_CIacos",std::acos},{"_CIasin",std::asin},{"_CIatan",std::atan},{"_CIcos",std::cos},{"_CIcosh",std::cosh},{"_CIexp",std::exp},{"_CIlog",std::log},{"_CIlog10",std::log10},{"_CIsin",std::sin},{"_CIsinh",std::sinh},{"_CIsqrt",std::sqrt},{"_CItan",std::tan},{"_CItanh",std::tanh}};
            bool found=false;for(const auto& [name,function]:functions)if(symbol==name){value=function(a);found=true;break;}if(!found)throw HostCallFault("未知的 CRT x87 數學入口");}
    }
    const auto host=integral?0:Environment::raised();const auto soft=softfloat_exceptionFlags;
    if((host&FE_INVALID) || (soft&softfloat_flag_invalid))raised|=1;
    if((host&FE_DIVBYZERO) || (soft&softfloat_flag_infinite))raised|=4;
    if((host&FE_OVERFLOW) || (soft&softfloat_flag_overflow))raised|=8;
    if((host&FE_UNDERFLOW) || (soft&softfloat_flag_underflow))raised|=16;
    if((host&FE_INEXACT) || (soft&softfloat_flag_inexact))raised|=32;
    state.x87_status=static_cast<std::uint16_t>(state.x87_status|raised|(stack_fault?0x40:0));if(stack_fault)state.x87_status&=~0x200U;
    if(!integral){
        const auto error=errno?(errno==EDOM?33:errno==ERANGE?34:22):(raised&1)?33:(raised&28)?34:0;
        if(error)memory.store(GuestAddress{errno_cell},32,static_cast<unsigned>(error));
    }
    if(raised&~static_cast<unsigned>(state.x87_control)&63U){state.x87_status|=0x8080;check_x87_pending(state);}
    if(integral || binary_input){state.x87_tag=static_cast<std::uint16_t>(state.x87_tag|(3U<<(top*2)));state.x87_status=static_cast<std::uint16_t>((state.x87_status&~0x3800U)|(((top+1)&7U)<<11));}
    if(!integral){const auto destination=(state.x87_status>>11)&7U;const auto out=f64_to_extF80({std::bit_cast<std::uint64_t>(value)});state.x87[destination]={out.signif,out.signExp};state.x87_tag=static_cast<std::uint16_t>((state.x87_tag&~(3U<<(destination*2)))|(x87_tag(state.x87[destination])<<(destination*2)));}
    arg.return_to(state,integer,integral);return std::nullopt;
}
namespace {
void invoke_complex_operation(const ComplexOperation& operation, const WindowsCall& arg, GuestState& state,
        GuestMemory& memory, bool x86, std::uint64_t errno_cell) {
#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif
    // 常駐算術在兩種架構都使用 SSE2；Win32 的浮點回傳仍經 ST(0)。
    const bool x87_environment=x86 && !operation.arithmetic();
    if(operation.arithmetic())errno_cell=0;
    const auto execute=[&]<class T>(){
        constexpr bool single=sizeof(T)==4;
        const bool hidden=!single && !operation.real;
        const unsigned first=hidden?1U:0U;
        const auto input=[&](unsigned index)->std::complex<T>{
            if constexpr(single){const auto bits=arg(index);return {std::bit_cast<float>(static_cast<std::uint32_t>(bits)),std::bit_cast<float>(static_cast<std::uint32_t>(bits>>32))};}
            else {const auto pointer=arg(index);memory.check(GuestAddress{pointer},16,Access::Read);
                return {std::bit_cast<double>(memory.load(GuestAddress{pointer},64)),std::bit_cast<double>(memory.load(GuestAddress{pointer+8},64))};}
        };
        // 先取得完整輸入再寫回，保留輸出與輸入重疊及精確記憶體故障契約。
        const auto x=input(first);
        std::complex<T> y{};
        if(operation.kind==X64armComplexScale){
            const auto i=first+1;
            if constexpr(single)y.real(x86?std::bit_cast<float>(static_cast<std::uint32_t>(arg(i))):scalar_float(state,i));
            else y.real(x86?std::bit_cast<double>(arg(i)):scalar(state,i));
        }else if(operation.binary)y=input(first+1);
        const auto output=hidden?arg(0):0;
        if(hidden)memory.check(GuestAddress{output},16,Access::Write);
        Environment environment(x87_environment?static_cast<std::uint32_t>((state.x87_control>>10)&3U)<<13:state.mxcsr);
        const auto result=host_complex(operation.kind,x,y);
        if(operation.real){
            if(x86)conversion_result(state,true,result.real(),single);
            else {
                const auto bits=[&] {if constexpr(single)return std::uint64_t{std::bit_cast<std::uint32_t>(result.real())};else return std::bit_cast<std::uint64_t>(result.real());}();
                for(unsigned n=0;n<sizeof(T);++n)state.xmm[0][n]=static_cast<std::uint8_t>(bits>>(n*8));
            }
            commit_math_environment(state,memory,errno_cell,x87_environment,environment);
            arg.return_to(state,0);
        }else if constexpr(single){
            const auto bits=std::bit_cast<std::uint32_t>(result.real())|(std::uint64_t{std::bit_cast<std::uint32_t>(result.imag())}<<32);
            commit_math_environment(state,memory,errno_cell,x87_environment,environment);
            arg.return_to(state,bits,true);
        }else {
            commit_math_environment(state,memory,errno_cell,x87_environment,environment);
            memory.store(GuestAddress{output},64,std::bit_cast<std::uint64_t>(result.real()));
            memory.store(GuestAddress{output+8},64,std::bit_cast<std::uint64_t>(result.imag()));
            arg.return_to(state,output);
        }
    };
    if(operation.single)execute.template operator()<float>();else execute.template operator()<double>();
}
}
std::optional<std::uint32_t> WindowsServices::invoke_math(GuestState& state, GuestMemory& memory, const WindowsServiceDescriptor& service) {
#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif
    if(service.family=="d2d1.dll" || service.symbol=="__control87_2" || crt_x87::arithmetic(service.symbol) || crt_port_io::matches(service.symbol)){
        const auto base=msvcp_float::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(
            service.symbol=="__control87_2"?"crt_control87_2":std::string(service.symbol))};
        return std::nullopt;
    }
    if(service.family=="ucrtbase.dll")if(const auto* entry=ucrt_float::find(service.symbol)){
        const auto base=msvcp_float::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(entry->routine))};
        return std::nullopt;
    }
    if(const auto* operation=scalar_math_operation(service);operation && (scalar_math_requested() || operation->xmm_abi || operation->sign!=ScalarSign::None)){
        invoke_scalar_math(state,memory,service,*operation,runtime_.errno_cell,x86_);return std::nullopt;
    }
    const WindowsCall arg(state, memory, service); auto symbol = service.symbol;
    // Windows 的 long double 就是 double：strtold／wcstold 與 strtod／wcstod 同語義。
    if(symbol=="strtold")symbol="strtod";else if(symbol=="wcstold")symbol="wcstod";
    // 浮點轉換的 _l 版本共用同一套解析，只把小數點換成指定 locale 的符號。
    char16_t conversion_decimal=u'.';
    if(symbol.ends_with("_l")){
        static constexpr std::pair<std::string_view,std::string_view> localized[]{{"_strtod_l","strtod"},{"_strtold_l","strtod"},{"_strtof_l","strtof"},{"_atof_l","atof"},{"_wcstod_l","wcstod"},{"_wcstold_l","wcstod"},{"_wcstof_l","wcstof"},{"_wtof_l","_wtof"}};
        for(const auto& [name,base]:localized)if(symbol==name){
            const auto handle=arg(service.arguments-1);
            if(handle)if(const auto found=runtime_.crt_locales.find(handle);found!=runtime_.crt_locales.end()){const auto decimal=windows_crt_numeric(found->second.categories[4]).decimal;if(decimal.size()==1)conversion_decimal=decimal[0];}
            symbol=base;break;
        }
    }
    if(const auto* operation=complex_operation(symbol)){
        // ARM 宿主環境無法獨立表示 SSE 的 DAZ、FTZ 與未遮罩例外。
        // 追蹤這些模式時沿用原呼叫框架，讓同一段客體指令負責例外與結果。
        if(operation->arithmetic() && (state.mxcsr&0x9fc0U)!=0x1f80U){
            const auto base=crt_complex::image_address(x86_);
            const auto& image=runtime_.builtin_images.at(base);
            state.rip=GuestAddress{base+image.export_names.at(std::string(symbol))};
            return std::nullopt;
        }
        invoke_complex_operation(*operation,arg,state,memory,x86_,runtime_.errno_cell);
        return std::nullopt;
    }
    if(symbol=="_fpreset"){
        state.mxcsr=0x1f80;
        if(x86_){state.x87_control=0x27f;state.x87_status=0;state.x87_tag=0xffff;
            state.x87_instruction_pointer=state.x87_data_pointer=0;
            state.x87_opcode=state.x87_code_selector=state.x87_data_selector=0;}
        arg.return_to(state,0);return std::nullopt;
    }
    if(symbol=="nexttowardf"){
        // Windows 的 long double 與 double 同為 binary64。
        const float from=x86_?std::bit_cast<float>(static_cast<std::uint32_t>(arg(0))):scalar_float(state,0);
        const double to=x86_?std::bit_cast<double>(arg(1)):scalar(state,1);
        float value=from;
        if(std::isnan(from) || std::isnan(to))value=std::numeric_limits<float>::quiet_NaN();
        else if(static_cast<double>(from)==to)value=static_cast<float>(to);
        else value=std::nextafter(from,to>static_cast<double>(from)?std::numeric_limits<float>::infinity():-std::numeric_limits<float>::infinity());
        conversion_result(state,x86_,value,true);arg.return_to(state,0);return std::nullopt;
    }
    if(symbol=="_dpcomp" || symbol=="_fdpcomp" || symbol=="ilogb" || symbol=="ilogbf"){
        const unsigned width=(symbol=="_fdpcomp" || symbol=="ilogbf")?32U:64U;
        const auto bits=[&](unsigned index){
            if(x86_)return arg(index);
            std::uint64_t value=0;for(unsigned n=0;n<width/8;++n)value|=std::uint64_t{state.xmm[index][n]}<<(n*8);return value;
        };
        if(symbol.starts_with('_'))arg.return_to(state,static_cast<unsigned>(x64arm_ordered_float_bits(bits(0),bits(1),width)));
        else {
            int invalid=0;const auto value=x64arm_ilogb_float_bits(bits(0),width,&invalid);
            if(invalid){
                memory.store(GuestAddress{runtime_.errno_cell},32,33);
                if(x86_){state.x87_status|=1;if(!(state.x87_control&1))state.x87_status|=0x8080;}
                else state.mxcsr|=1;
            }
            arg.return_to(state,static_cast<std::uint32_t>(value));
        }
        return std::nullopt;
    }
    if(symbol=="__fpe_flt_rounds"){
        constexpr std::array<std::uint32_t,4> modes{1,3,2,0};const auto sse=(state.mxcsr>>13)&3U;
        const auto value=x86_ && ((state.x87_control>>10)&3U)!=sse?UINT32_MAX:modes[sse];
        arg.return_to(state,value);return std::nullopt;
    }
#include "d3drm_math_handlers.inc"
#include "d3dx_math_handlers.inc"
    if(symbol=="_allmul"){
        if(!x86_)throw HostCallFault("_allmul 是 Win32 編譯器 helper ABI");
        // CRT／VB6 共用兩個 QWORD；此 helper 特別由 callee 彈出 16 bytes。
        const WindowsCall helper(state,memory,2,true,3);
        helper.return_to(state,helper(0)*helper(1),true);return std::nullopt;
    }
    if(symbol=="lgamma" || symbol=="lgammaf" || symbol=="lgammal"){
        const bool single=symbol=="lgammaf";
        Environment environment(x86_?static_cast<std::uint32_t>((state.x87_control>>10)&3U)<<13:state.mxcsr);
        // MSVC 的 long double 與 double 同為 64 位；Win32 參數在堆疊、結果在 ST(0)。
        const auto input=single?static_cast<double>(x86_?std::bit_cast<float>(static_cast<std::uint32_t>(arg(0))):scalar_float(state,0)):(x86_?std::bit_cast<double>(arg(0)):scalar(state,0));
        // 極點與溢位的 Windows CRT 錯誤契約由 windows_lgamma／windows_lgammaf 補足（與純量快速路徑共用）。
        const auto value=single?static_cast<double>(windows_lgammaf(static_cast<float>(input))):windows_lgamma(input);
        const auto raised=Environment::raised();
        const unsigned flags=((raised&FE_INVALID)?1U:0U)|((raised&FE_DIVBYZERO)?4U:0U)|((raised&FE_OVERFLOW)?8U:0U)|((raised&FE_UNDERFLOW)?16U:0U)|((raised&FE_INEXACT)?32U:0U);
        if(x86_){state.x87_status=static_cast<std::uint16_t>(state.x87_status|flags);if(flags&~static_cast<unsigned>(state.x87_control)&63U)state.x87_status|=0x8080;}
        else state.mxcsr|=flags;
        if(errno || (raised&(FE_INVALID|FE_DIVBYZERO|FE_OVERFLOW|FE_UNDERFLOW)))memory.store(GuestAddress{runtime_.errno_cell},32,errno==EDOM || (raised&FE_INVALID)?33:34);
        conversion_result(state,x86_,value,single);arg.return_to(state,0);return std::nullopt;
    }
    if(symbol=="div" || symbol=="ldiv" || symbol=="lldiv" || symbol=="imaxdiv"){
        const bool large=symbol=="lldiv" || symbol=="imaxdiv";
        const auto operand=[&](unsigned i)->std::int64_t{
            if(large)return std::bit_cast<std::int64_t>(arg(1+i));
            return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(i)));
        };
        const auto n=operand(0),d=operand(1);
        const bool overflow=d==-1 && n==(large?INT64_MIN:INT32_MIN);
        if(!d || (overflow && (!large || !x86_))){
            begin_exception(state,memory,d?0xc0000095U:0xc0000094U,0,{});
            return std::nullopt;
        }
        // Win32 用雙字除法計算 64 位元商，其最小值除以 -1 可保留原位元。
        const auto quotient=overflow?n:n/d;
        const auto remainder=overflow?0:n%d;
        if(large){
            const auto output=arg(0);
            memory.store(GuestAddress{output},64,static_cast<std::uint64_t>(quotient));
            memory.store(GuestAddress{output+8},64,static_cast<std::uint64_t>(remainder));
            arg.return_to(state,output);
        }else{
            const auto pair=static_cast<std::uint32_t>(quotient)|(std::uint64_t{static_cast<std::uint32_t>(remainder)}<<32);
            arg.return_to(state,pair,true);
        }
        return std::nullopt;
    }
    if(symbol=="_clear87" || symbol=="_clearfp" || symbol=="_status87" || symbol=="_statusfp" || symbol=="_statusfp2"){
        constexpr std::array<std::uint32_t,6> flags{0x10,0x80000,8,4,2,1};
        const auto map=[&](unsigned status){std::uint32_t result=0;for(unsigned n=0;n<6;++n)if(status&(1U<<n))result|=flags[n];return result;};
        auto x87=x86_?map(state.x87_status):0U;const auto sse=map(state.mxcsr);
        if(x86_ && (state.x87_status&0x40))x87|=(state.x87_status&0x200)?0x200U:0x400U;
        if(symbol=="_statusfp2"){if(arg(0))memory.store(GuestAddress{arg(0)},32,x87);if(arg(1))memory.store(GuestAddress{arg(1)},32,sse);arg.return_to(state,0);}
        else {if(symbol.starts_with("_clear")){state.mxcsr&=~63U;if(x86_)state.x87_status&=0x7f00;}else if(x86_)check_x87_pending(state);arg.return_to(state,x87|sse);}return std::nullopt;
    }
    if(symbol.starts_with("_CI") || symbol=="_ftol" || symbol=="_ftol2" || symbol=="_ftol2_sse")return invoke_x87_crt_math(state,memory,service,runtime_.errno_cell);
    if(symbol=="fetestexcept" || symbol=="feclearexcept") {
        constexpr std::array<std::uint32_t,6> bits{0x10,0x80000,8,4,2,1};std::uint32_t result=0;
        const auto requested=static_cast<std::uint32_t>(arg(0));
        for(unsigned n=0;n<bits.size();++n)if(requested&bits[n]) {
            if(symbol=="feclearexcept"){state.mxcsr&=~(1U<<n);if(x86_)state.x87_status=static_cast<std::uint16_t>(state.x87_status&~(1U<<n));}
            else if((state.mxcsr|(x86_?state.x87_status:0U))&(1U<<n))result|=bits[n];
        }
        arg.return_to(state,result);return std::nullopt;
    }
    if(symbol=="_finite" || symbol=="_isnan" || symbol=="_finitef" || symbol=="_isnanf"){
        const auto width=symbol.ends_with('f')?32U:64U;
        std::uint64_t raw{};
        if(x86_)raw=arg(0);
        else std::memcpy(&raw,state.xmm[0].data(),width/8);
        const auto kind=x64arm_classify_float_bits(raw,width);
        arg.return_to(state,symbol.starts_with("_finite")?kind<=0:kind==2);
        return std::nullopt;
    }
    if(symbol=="_dclass" || symbol=="_fdclass" || symbol=="_ldclass" || symbol=="_fpclass" || symbol=="_fpclassf" || symbol=="_dtest" || symbol=="_fdtest" || symbol=="_ldtest") {
        const unsigned width=(symbol=="_fdclass" || symbol=="_fpclassf" || symbol=="_fdtest")?32:64;
        std::uint64_t raw=0;
        if(symbol.ends_with("test"))raw=memory.load(GuestAddress{arg(0)},static_cast<std::uint8_t>(width));
        else if(x86_)raw=memory.load(GuestAddress{state.reg(Gpr::Rsp)+4},static_cast<std::uint8_t>(width));
        else for(unsigned n=0;n<width/8;++n)raw|=std::uint64_t{state.xmm[0][n]}<<(n*8);
        const auto result=static_cast<std::uint32_t>(symbol.starts_with("_fpclass")?
            x64arm_fpclass_float_bits(raw,width):x64arm_classify_float_bits(raw,width));
        arg.return_to(state,result);return std::nullopt;
    }
    if(symbol=="_dsign" || symbol=="_fdsign" || symbol=="_ldsign") {
        const unsigned width=symbol=="_fdsign"?32:64;
        std::uint64_t raw=0;
        if(x86_)raw=memory.load(GuestAddress{state.reg(Gpr::Rsp)+4},static_cast<std::uint8_t>(width));
        else for(unsigned n=0;n<width/8;++n)raw|=std::uint64_t{state.xmm[0][n]}<<(n*8);
        arg.return_to(state,x64arm_sign_float_bits(raw,width));return std::nullopt;
    }
    if(symbol=="_except1"){
        // UCRT 數學錯誤入口 _except1(fpe, op, arg, res, cw, unused)：fpe 位元 1 溢位、2 下溢、4 除零、8 無效、0x10 不精確；
        // cw 是呼叫端進入前的控制字（Win32 為 x87 格式，Win64 為 MXCSR 格式）。全部被遮罩時依 IEEE 預設調整結果並設定
        // 狀態旗標；任一未遮罩則以對應 STATUS_FLOAT_* 拋出軟體例外，續行時採用處理器回寫的結果。最後恢復控制字並回傳 res。
        const auto fpe=static_cast<std::uint32_t>(arg(0))&0x1fU;
        double value=x86_?std::bit_cast<double>(arg(3)):scalar(state,3);
        const auto cw=static_cast<std::uint32_t>(arg(4));
        // 統一成 x87 格式：遮罩位元 0～5、捨入 10～11、精度 8～9、無限控制 12。
        const auto control=x86_?cw&0x1f3fU:(((cw>>7)&0x3fU)|((cw>>3)&0xc00U));
        // fpe 與控制字遮罩位元：溢位 OM=8、下溢 UM=0x10、除零 ZM=4、無效 IM=1、不精確 PM=0x20。
        constexpr std::array<std::pair<std::uint32_t,std::uint32_t>,5> kinds{{{1,8},{2,0x10},{4,4},{8,1},{0x10,0x20}}};
        constexpr std::array<std::uint32_t,5> codes{0xc0000091U,0xc0000093U,0xc000008eU,0xc0000090U,0xc000008fU};
        std::uint32_t raised=0,exception=0;
        for(std::size_t i=0;i<kinds.size();++i){
            if(!(fpe&kinds[i].first))continue;
            if(!(control&kinds[i].second)){if(!exception)exception=codes[i];}else raised|=kinds[i].second;
        }
        if(exception){
            // 讓客體堆疊承接可寫的 _FPIEEE_RECORD，包含續行與非區域展開。
            const auto base=crt_search::image_address(x86_);
            state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at("frameRaiseIeee")};
            return std::nullopt;
        }
        if(fpe&1)value=std::signbit(value)?-std::numeric_limits<double>::infinity():std::numeric_limits<double>::infinity();
        else if(fpe&2)value=std::signbit(value)?-0.0:0.0;
        // 狀態位元與遮罩位元同位置（MXCSR 0～5、x87 狀態字 0～5）；已遮罩不設定 ES。
        state.mxcsr|=raised;if(x86_)state.x87_status=static_cast<std::uint16_t>(state.x87_status|raised);
        const auto rounding=(control>>10)&3U;
        state.mxcsr=(state.mxcsr&~0x7f80U)|((control&0x3fU)<<7)|(rounding<<13);
        if(x86_)state.x87_control=static_cast<std::uint16_t>((state.x87_control&~0x1f3fU)|control);
        conversion_result(state,x86_,value,false);
        arg.return_to(state,0);return std::nullopt;
    }
    // _controlfp 與 <fenv.h> 共用：依抽象控制字（_MCW_*）更新 MXCSR 與 x87 控制字，回傳更新後的抽象控制字（mask＝0 只讀取）。
    const auto apply_control=[&](std::uint32_t requested,std::uint32_t mask,bool clear_status=false){
        using namespace crt_control_word;
        state.mxcsr=update_sse(state.mxcsr,requested,mask,clear_status);
        if(!x86_)return sse_word(state.mxcsr);
        state.x87_control=update_x87(state.x87_control,requested,mask);
        return combined(x87_word(state.x87_control),sse_word(state.mxcsr));
    };
    // 抽象例外狀態（_SW_*）：MXCSR 與 x87 狀態字的旗標位置相同；只處理 FE_ALL_EXCEPT 與 _SW_DENORMAL。
    constexpr std::array<std::uint32_t,6> fenv_exceptions{0x10,0x80000,8,4,2,1};
    const auto fenv_status=[&]{std::uint32_t result=0;const auto flags=state.mxcsr|(x86_?state.x87_status:0U);for(unsigned n=0;n<6;++n)if(flags&(1U<<n))result|=fenv_exceptions[n];return result;};
    const auto fenv_set_status=[&](std::uint32_t mask,std::uint32_t values){
        for(unsigned n=0;n<6;++n)if(mask&fenv_exceptions[n]){
            const bool on=(values&fenv_exceptions[n])!=0;state.mxcsr=on?state.mxcsr|(1U<<n):state.mxcsr&~(1U<<n);
            if(x86_)state.x87_status=static_cast<std::uint16_t>(on?state.x87_status|(1U<<n):state.x87_status&~(1U<<n));
        }
    };
    if(symbol=="fegetround" || symbol=="fesetround" || symbol=="fegetenv" || symbol=="fesetenv" || symbol=="feholdexcept" || symbol=="fegetexceptflag" || symbol=="fesetexceptflag"){
        // fenv_t＝{_Fe_ctl 抽象控制字, _Fe_stat 抽象狀態}；捨入值 FE_* 與 _RC_* 相同，例外值 FE_* 與 _SW_* 相同。
        const auto all=0x8031fU|(x86_?0x70000U:0U)|0x3000000U;std::uint32_t result=0;
        if(symbol=="fegetround")result=apply_control(0,0)&0x300U;
        else if(symbol=="fesetround"){const auto mode=static_cast<std::uint32_t>(arg(0));if(mode&~0x300U)result=1;else (void)apply_control(mode,0x300U);}
        else if(symbol=="fegetexceptflag" || symbol=="fesetexceptflag"){
            const auto excepts=static_cast<std::uint32_t>(arg(1))&0x1fU;
            if(!arg(0))result=1;
            else if(symbol=="fegetexceptflag")memory.store(GuestAddress{arg(0)},32,fenv_status()&excepts);
            else fenv_set_status(excepts,static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32)));
        }else{
            const auto env=arg(0);
            if(!env)result=1;
            else if(symbol=="fesetenv"){(void)apply_control(static_cast<std::uint32_t>(memory.load(GuestAddress{env},32)),all);fenv_set_status(0x8001fU,static_cast<std::uint32_t>(memory.load(GuestAddress{env+4},32)));}
            else{
                memory.store(GuestAddress{env},32,apply_control(0,0));memory.store(GuestAddress{env+4},32,fenv_status()&0x8001fU);
                // feholdexcept：保存環境後清除旗標並遮罩全部例外（不停止）。
                if(symbol=="feholdexcept"){fenv_set_status(0x8001fU,0);(void)apply_control(0x8001fU,0x8001fU);}
            }
        }
        arg.return_to(state,result);return std::nullopt;
    }
    if(symbol=="feraiseexcept" || symbol=="feupdateenv"){
        // feraiseexcept：依實際運算的順序設定旗標（無效、除以零、溢位＋不精確、下溢＋不精確、不精確），與以運算引發相同；
        // 該例外在 MXCSR 未遮罩時與 SIMD 浮點陷阱相同以 STATUS_FLOAT_MULTIPLE_TRAPS 派送，處理常式續行後回傳 0，不再引發其餘例外。
        // feupdateenv：保存目前的例外旗標、安裝 env（與 fesetenv 相同），再引發保存的旗標。
        std::uint32_t excepts=0;
        if(symbol=="feupdateenv"){
            if(!arg(0)){arg.return_to(state,1);return std::nullopt;}
            excepts=fenv_status()&0x1fU;const auto all=0x8031fU|(x86_?0x70000U:0U)|0x3000000U;
            (void)apply_control(static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)},32)),all);fenv_set_status(0x8001fU,static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+4},32)));
        }else{excepts=static_cast<std::uint32_t>(arg(0));if(excepts&~0x1fU){arg.return_to(state,1);return std::nullopt;}}
        for(const auto requested:{0x10U,8U,4U,2U,1U}){
            if(!(excepts&requested))continue;
            const auto raised=requested|((requested==4U || requested==2U)?1U:0U);fenv_set_status(raised,raised);
            bool unmasked=false;
            for(unsigned n=0;n<fenv_exceptions.size();++n)if((raised&fenv_exceptions[n]) && !(state.mxcsr&(1U<<(7+n))))unmasked=true;
            if(!unmasked)continue;
            constexpr std::uint32_t multiple_traps=0xc00002b5U;
            auto caller=state;arg.return_to(caller,0);
            if(emit_debug_event(caller,memory,debugger::Exception{multiple_traps,0,0,caller.rip.value,{},true})!=debugger::handled)
                begin_exception(caller,memory,multiple_traps,0,{});
            state=caller;return std::nullopt;
        }
        arg.return_to(state,0);return std::nullopt;
    }
    if(symbol=="_control87" || symbol=="_controlfp" || symbol=="_controlfp_s") {
        const bool secure=symbol=="_controlfp_s";const unsigned first=secure?1U:0U;
        const auto requested=static_cast<std::uint32_t>(arg(first));
        auto mask=static_cast<std::uint32_t>(arg(first+1));if(symbol!="_control87")mask&=~0x80000U;
        const bool invalid=(!x86_ && (mask&0x70000U)) || (secure && (requested&mask&~0x30f031fU));
        if(secure && arg(0))memory.check(GuestAddress{arg(0)},4,Access::Write);
        if(invalid)mask=0;
        const auto result=apply_control(requested,mask,x86_);
        if(secure && arg(0))memory.store(GuestAddress{arg(0)},32,result);
        if(invalid){
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            if(current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,secure?22U:0U);return std::nullopt;}
            return 0xc0000417U;
        }
        arg.return_to(state,secure?0U:result);return std::nullopt;
    }
    // _ecvt／_fcvt 系列共用：binary64 的 17 位有效十進位表示（多餘要求位數以零補齊），依要求位數四捨五入；
    // fraction 時要求位數為小數點後位數。與 UCRT _fptostr 相同，位數為負不捨入，進位到最高位時小數點右移。
    struct CvtDigits {std::string mantissa;int point{};bool negative{};};
    const auto cvt_digits=[&](double value,int count,bool fraction){
        Environment environment(0x1f80);CvtDigits r;r.negative=std::signbit(value);
        if(std::isnan(value)){r.mantissa=r.negative?"1#IND":"1#QNAN";r.point=1;}
        else if(std::isinf(value)){r.mantissa="1#INF";r.point=1;}
        else if(value==0)r.mantissa="0";
        else {
            std::array<char,64> formatted{};std::snprintf(formatted.data(),formatted.size(),"%.16e",std::fabs(value));
            const std::string scientific(formatted.data());const auto exponent=scientific.find('e');
            if(exponent==scientific.npos)throw HostCallFault("無法產生 CRT 十進位表示");
            r.point=static_cast<int>(std::strtol(scientific.c_str()+exponent+1,nullptr,10))+1;
            for(std::size_t i=0;i<exponent;++i)if(scientific[i]>='0' && scientific[i]<='9')r.mantissa.push_back(scientific[i]);
        }
        const auto requested=static_cast<std::int64_t>(count)+(fraction?r.point:0);
        const auto digits=static_cast<std::size_t>(std::max<std::int64_t>(requested,0));
        if(digits>1048576)throw HostCallFault("CRT 浮點字串精度超過上限");
        const bool carry=requested>=0 && digits<r.mantissa.size() && r.mantissa[digits]>='5';r.mantissa.resize(digits,'0');
        if(carry){auto i=r.mantissa.size();while(i && r.mantissa[i-1]=='9'){r.mantissa[--i]='0';}
            // 進位到最高位：_ecvt 維持要求的有效位數；_fcvt 的小數位數固定，整數部分多一位，所以前面補 1。
            if(i)++r.mantissa[i-1];else {if(fraction)r.mantissa.insert(r.mantissa.begin(),'1');else if(!r.mantissa.empty())r.mantissa[0]='1';++r.point;}}
        return r;
    };
    const auto cvt_invalid=[&](std::uint64_t failure)->std::optional<std::uint32_t>{
        memory.store(GuestAddress{runtime_.errno_cell},32,22);
        if(current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,failure);return std::nullopt;}
        return 0xc0000417U;
    };
    if(symbol=="_ecvt_s" || symbol=="_fcvt_s"){
        const bool fraction=symbol=="_fcvt_s";
        const auto value=x86_?std::bit_cast<double>(arg(2)):scalar(state,2);
        const auto count=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(3)));
        const auto decimal=arg(4),sign=arg(5);
        if(!arg(0) || !arg(1) || !decimal || !sign)return cvt_invalid(22);
        memory.check(GuestAddress{decimal},4,Access::Write);memory.check(GuestAddress{sign},4,Access::Write);
        if(!fraction && static_cast<std::uint64_t>(std::max(count,0))>=arg(1)){memory.store(GuestAddress{arg(0)},8,0);memory.store(GuestAddress{runtime_.errno_cell},32,34);arg.return_to(state,34);return std::nullopt;}
        const auto digits=cvt_digits(value,count,fraction);
        if(digits.mantissa.size()>=arg(1)){memory.store(GuestAddress{arg(0)},8,0);memory.store(GuestAddress{runtime_.errno_cell},32,34);arg.return_to(state,34);return std::nullopt;}
        std::vector<std::uint8_t> output(digits.mantissa.begin(),digits.mantissa.end());output.push_back(0);memory.write(GuestAddress{arg(0)},output);
        memory.store(GuestAddress{decimal},32,static_cast<std::uint32_t>(digits.point));memory.store(GuestAddress{sign},32,digits.negative?1:0);
        arg.return_to(state,0);return std::nullopt;
    }
    if(symbol=="_ecvt" || symbol=="_fcvt"){
        // 結果寫入每執行緒 _CVTBUFSIZE（349）緩衝區；_ecvt 位數上限 347，_fcvt 超出緩衝區回 NULL（ERANGE）。
        constexpr std::size_t buffer_size=349;const bool fraction=symbol=="_fcvt";
        const auto value=x86_?std::bit_cast<double>(arg(0)):scalar(state,0);
        auto count=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(1)));
        const auto decimal=arg(2),sign=arg(3);
        if(!decimal || !sign)return cvt_invalid(0);
        memory.check(GuestAddress{decimal},4,Access::Write);memory.check(GuestAddress{sign},4,Access::Write);
        if(!fraction)count=std::min<std::int32_t>(count,static_cast<std::int32_t>(buffer_size-2));
        auto& buffer=runtime_.cvt_buffers[threads_.current];if(!buffer)buffer=allocate_heap(memory,buffer_size);
        if(!buffer){memory.store(GuestAddress{runtime_.errno_cell},32,12);arg.return_to(state,0);return std::nullopt;}
        const auto digits=cvt_digits(value,count,fraction);
        if(digits.mantissa.size()>=buffer_size){memory.store(GuestAddress{buffer},8,0);memory.store(GuestAddress{runtime_.errno_cell},32,34);arg.return_to(state,0);return std::nullopt;}
        std::vector<std::uint8_t> output(digits.mantissa.begin(),digits.mantissa.end());output.push_back(0);memory.write(GuestAddress{buffer},output);
        memory.store(GuestAddress{decimal},32,static_cast<std::uint32_t>(digits.point));memory.store(GuestAddress{sign},32,digits.negative?1:0);
        arg.return_to(state,buffer);return std::nullopt;
    }
    if(symbol=="_gcvt" || symbol=="_gcvt_s"){
        // _gcvt(value, digits, buffer)／_gcvt_s(buffer, sizeInBytes, value, digits)：與 _ecvt 同一套取位後，四捨五入後的指數 < -1 或 > digits-1 時用
        // 指數格式（小數 digits-1 位、指數三位數），否則用小數格式（小數 digits-小數點位置 位）；去掉尾端的零但保留小數點（1.0 → "1."）。
        // 位數小於 1 視為 1；小數點取目前 CRT locale。
        const bool secure=symbol=="_gcvt_s";
        const auto value=x86_?std::bit_cast<double>(arg(secure?2:0)):scalar(state,secure?2:0);
        const auto requested=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(secure?3:1)));
        const auto buffer=secure?arg(0):arg(2);
        const auto size=secure?arg(1):UINT64_MAX;
        if(!buffer || !size || (secure && requested>=0 && static_cast<std::uint64_t>(requested)>=size))return cvt_invalid(secure?22U:0U);
        const auto count=std::clamp<std::int32_t>(requested,1,347);
        const auto digits=cvt_digits(value,count,false);const auto magnitude=digits.point-1;
        char decimal='.';{const auto symbol_text=windows_crt_numeric(current_crt_locale(state,memory).categories[4]).decimal;if(symbol_text.size()==1)decimal=static_cast<char>(symbol_text[0]);}
        std::string text=digits.negative?"-":"";
        if(magnitude<-1 || magnitude>count-1){
            text.push_back(digits.mantissa.front());if(count>1){text.push_back(decimal);text.append(digits.mantissa.begin()+1,digits.mantissa.end());}
            unsigned minimum=3;
            if(const auto* owner=crt_output_format::provider(service.family))
                if(crt_output_format::load_flag(memory,crt_output_format::flag_cell(runtime_.builtin_images,x86_,*owner)))minimum=2;
            std::string exponent=std::to_string(std::abs(magnitude));
            if(exponent.size()<minimum)exponent.insert(0,minimum-exponent.size(),'0');
            const auto mark=text.find(decimal);if(mark!=text.npos){while(text.back()=='0')text.pop_back();}
            text+=magnitude<0?"e-":"e+";text+=exponent;
        }else{
            if(digits.point<=0){text+="0";text.push_back(decimal);text.append(static_cast<std::size_t>(-digits.point),'0');text+=digits.mantissa;}
            else{const auto whole=std::min<std::size_t>(digits.mantissa.size(),static_cast<std::size_t>(digits.point));text+=digits.mantissa.substr(0,whole);
                if(whole<digits.mantissa.size()){text.push_back(decimal);text+=digits.mantissa.substr(whole);}}
            if(text.find(decimal)!=text.npos)while(text.back()=='0')text.pop_back();
        }
        if(text.size()+1>size){memory.store(GuestAddress{buffer},8,0);memory.store(GuestAddress{runtime_.errno_cell},32,34);arg.return_to(state,34);return std::nullopt;}
        std::vector<std::uint8_t> output(text.begin(),text.end());output.push_back(0);memory.write(GuestAddress{buffer},output);
        arg.return_to(state,secure?0:buffer);return std::nullopt;
    }
    // Win32 cdecl 依描述表讀取 4／8-byte 堆疊參數；Win64 使用 XMM。
    const auto input_double=[&](unsigned i){return i<service.arguments?(x86_?std::bit_cast<double>(arg(i)):scalar(state,i)):0.0;};
    const auto input_float=[&](unsigned i){return x86_?std::bit_cast<float>(static_cast<std::uint32_t>(arg(i))):scalar_float(state,i);};
    const auto x = input_double(0), y = input_double(1);
    if(symbol=="_j0" || symbol=="_j1" || symbol=="_jn" || symbol=="_y0" || symbol=="_y1" || symbol=="_yn"){
        const bool ordered=service.arguments==2,second_kind=symbol[1]=='y';
        const double input=ordered?y:x;
        const auto raw=std::bit_cast<std::uint64_t>(input);
        const auto magnitude=raw&UINT64_C(0x7fffffffffffffff);
        const bool nan=magnitude>UINT64_C(0x7ff0000000000000);
        const bool pole=second_kind && !magnitude;
        const bool domain=nan || (second_kind && (raw>>63) && magnitude);
        if(domain || pole){
            const auto order=ordered?std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(0))):0;
            return nested_continuation(state,memory,"CrtBesselException",
                [this,service,input,order,ordered,pole,nan,raw](GuestState& saved,GuestMemory& mem)
                    ->service_callback::Task<std::optional<std::uint32_t>>{
                const unsigned word=x86_?4:8;
                const auto type=pole?2U:1U;
                const auto handler=runtime_.math_handler;
                const auto first=ordered?static_cast<double>(order):input;
                const auto second=ordered?input:0.0;
                double result=nan?std::bit_cast<double>(raw|UINT64_C(0x8000000000000)):
                    pole && !(order<0 && (order&1))?-HUGE_VAL:HUGE_VAL;
                {
                    Environment env(x86_?static_cast<std::uint32_t>((saved.x87_control>>10)&3)<<13:saved.mxcsr);
                    std::feraiseexcept(pole?FE_DIVBYZERO:FE_INVALID);
                    commit_math_environment(saved,mem,0,x86_,env);
                }
                bool handled=false;
                if(handler){
                    GuestScratch scratch(*this,mem,saved);
                    const auto name=service.symbol;
                    const unsigned record_size=2*word+24;
                    const auto record=scratch.allocate(record_size+name.size()+1);
                    if(record){
                        mem.store(GuestAddress{record},32,type);
                        mem.store(GuestAddress{record+word},static_cast<std::uint8_t>(word*8),record+record_size);
                        mem.store(GuestAddress{record+2*word},64,std::bit_cast<std::uint64_t>(first));
                        mem.store(GuestAddress{record+2*word+8},64,std::bit_cast<std::uint64_t>(second));
                        mem.store(GuestAddress{record+2*word+16},64,std::bit_cast<std::uint64_t>(result));
                        mem.write(GuestAddress{record+record_size},{reinterpret_cast<const std::uint8_t*>(name.data()),name.size()});
                        handled=static_cast<std::uint32_t>(co_await service_callback::call_value(handler,{record}))!=0;
                        if(handled)result=std::bit_cast<double>(mem.load(GuestAddress{record+2*word+16},64));
                    }
                }
                if(!handled){
                    const auto message=std::string(service.symbol)+(pole?": SING error\n":": DOMAIN error\n");
                    (void)write_crt_stream(mem,crt_descriptor_stream(2),{reinterpret_cast<const std::uint8_t*>(message.data()),message.size()});
                    mem.store(GuestAddress{runtime_.errno_cell},32,pole?34:33);
                }
                conversion_result(saved,x86_,result,false);
                WindowsCall(saved,mem,service).return_to(saved,0);
                co_return std::nullopt;
            });
        }
    }
    Environment environment(x86_?static_cast<std::uint32_t>((state.x87_control>>10)&3U)<<13:state.mxcsr);
    double value = 0; std::uint64_t integer = 0; bool floating = true;


    bool handled = false, single = false; float float_value=0;


    // nan(tag)：tag 是字串指標，決定 quiet NaN 的 payload；不讀浮點參數。
    const auto nan_tag=[&]{return arg(0)?read_ansi(memory,arg(0)):std::string{};};
    if(symbol=="nanf"){float_value=std::nanf(nan_tag().c_str());single=handled=true;}
    if(!handled)for(const auto& [name,function]:math_float_unary)if(symbol==name){float_value=function(input_float(0));single=handled=true;break;}
    if(!handled)for(const auto& [name,function]:math_float_binary)if(symbol==name){float_value=function(input_float(0),input_float(1));single=handled=true;break;}
    if(!handled && (symbol=="fmaf" || symbol=="frexpf" || symbol=="modff" || symbol=="ldexpf" || symbol=="scalbnf")){
        const auto f=input_float(0);single=handled=true;
        if(symbol=="fmaf")float_value=std::fma(f,input_float(1),input_float(2));
        else if(symbol=="frexpf"){int exponent=0;float_value=std::frexp(f,&exponent);memory.store(GuestAddress{arg(1)},32,static_cast<std::uint32_t>(exponent));}
        else if(symbol=="modff"){float integral=0;float_value=std::modf(f,&integral);memory.store(GuestAddress{arg(1)},32,std::bit_cast<std::uint32_t>(integral));}
        else float_value=std::ldexp(f,std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(1))));
    }
    for (const auto& [name, function] : math_double_unary) if (symbol == name) { value = function(x); handled = true; break; }
    if (!handled) for (const auto& [name, function] : math_double_binary) if (symbol == name) { value = function(x,y); handled = true; break; }
    if(const auto* conversion=integer_rounding_operation(symbol)){
        integer=round_integer(conversion->single?static_cast<double>(input_float(0)):x,*conversion);
        floating=false;handled=true;
    }
    if (!handled) {
        if (symbol == "fma") value = std::fma(x,y,input_double(2));
        else if (symbol == "nan" || symbol == "nanl") value = std::nan(nan_tag().c_str());
        else if (symbol == "frexp") { int exponent = 0; value = std::frexp(x,&exponent); memory.store(GuestAddress{arg(1)},32,static_cast<std::uint32_t>(exponent)); }
        else if (symbol == "modf") { double integral = 0; value = std::modf(x,&integral); memory.store(GuestAddress{arg(1)},64,std::bit_cast<std::uint64_t>(integral)); }
        else if (symbol == "ldexp" || symbol == "scalbn") value = std::ldexp(x,std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(1))));
        else if (symbol == "_j0") value = ::j0(x);
        else if (symbol == "_j1") value = ::j1(x);
        else if (symbol == "_y0") value = ::y0(x);
        else if (symbol == "_y1") value = ::y1(x);
        else if (symbol == "_jn") value = ::jn(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(0))),y);
        else if (symbol == "_yn") value = ::yn(std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(0))),y);
        else {
            const bool wide=symbol=="wcstod" || symbol=="wcstof" || symbol=="_wtof";
            if(wide && !arg(0)){
                memory.store(GuestAddress{runtime_.errno_cell},32,22);
                conversion_result(state,x86_,0,symbol=="wcstof");
                if(current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,0);return std::nullopt;}
                return 0xc0000417U;
            }
            // C locale 的數值語法為 ASCII；保留每個 UTF-16 單位對應一個位置，非 ASCII 即終止掃描。
            std::string text;
            if(wide){for(const auto c:read_utf16(memory,GuestAddress{arg(0)}))text.push_back(c<128?static_cast<char>(c):'\x7f');}
            else text=read_ansi(memory,arg(0));
            if(conversion_decimal!=u'.' && conversion_decimal<128)for(auto& c:text){if(c=='.')c='\x7f';else if(c==static_cast<char>(conversion_decimal))c='.';}
            char* end = nullptr;
            const bool plain = symbol == "atof" || symbol=="_wtof";
            if (!plain && arg(1)) memory.check(GuestAddress{arg(1)},x86_?4:8,Access::Write);
            if (symbol == "strtof" || symbol=="wcstof") {float_value=std::strtof(text.c_str(),&end);single=true;}
            else value = std::strtod(text.c_str(),&end);
            if (!plain && arg(1)) memory.store(GuestAddress{arg(1)},x86_?32:64,arg(0)+static_cast<std::uint64_t>(end-text.c_str())*(wide?2U:1U));
        }
    }
    commit_math_environment(state,memory,runtime_.errno_cell,x86_,environment);
    if(floating)conversion_result(state,x86_,single?static_cast<double>(float_value):value,single);
    if(x86_ && (symbol.starts_with("llrint") || symbol.starts_with("llround")))state.reg(Gpr::Rdx)=static_cast<std::uint32_t>(integer>>32);
    arg.return_to(state,integer); return std::nullopt;
}
}
