// 純運算直接在客體內執行。較大角度與隨機狀態共用 CRT 入口。
#define rm_sin(x) ((D3dUnaryMath)d3d_math_imports[0])(x)
#define rm_cos(x) ((D3dUnaryMath)d3d_math_imports[1])(x)
#define rm_acos(x) ((D3dUnaryMath)d3d_math_imports[2])(x)
#include "d3drm_math.h"
#undef rm_sin
#undef rm_cos
#undef rm_acos
#define RM_API(type) __declspec(dllexport) type CALL
RM_API(unsigned) D3DRMCreateColorRGB(float r,float g,float b){return rm_color(r,g,b,1);}
RM_API(unsigned) D3DRMCreateColorRGBA(float r,float g,float b,float a){return rm_color(r,g,b,a);}
#define RM_COMPONENT(name,shift) RM_API(float) D3DRMColorGet##name(unsigned value){return rm_component(value,shift);}
RM_COMPONENT(Alpha,24)
RM_COMPONENT(Red,16)
RM_COMPONENT(Green,8)
RM_COMPONENT(Blue,0)
#undef RM_COMPONENT
#define RM_BINARY(name,fn) RM_API(RmVector*) D3DRMVector##name(RmVector *out,const RmVector *a,const RmVector *b){*out=fn(*a,*b);return out;}
RM_BINARY(Add,rm_add)
RM_BINARY(Subtract,rm_sub)
RM_BINARY(CrossProduct,rm_cross)
RM_BINARY(Reflect,rm_reflect)
#undef RM_BINARY
RM_API(float) D3DRMVectorDotProduct(const RmVector *a,const RmVector *b){return rm_dot(*a,*b);}
RM_API(float) D3DRMVectorModulus(const RmVector *v){return rm_length(*v);}
RM_API(RmVector*) D3DRMVectorScale(RmVector *out,const RmVector *v,float k){*out=rm_scale(*v,k);return out;}
RM_API(RmVector*) D3DRMVectorNormalize(RmVector *v){*v=rm_unit(*v);return v;}
RM_API(RmVector*) D3DRMVectorRandom(RmVector *out){
    typedef int (__attribute__((cdecl)) *Random)(void);
    Random next=(Random)d3d_math_imports[3];
    RmVector v;
    v.x=(float)next();v.y=(float)next();v.z=(float)next();
    *out=rm_unit(v);return out;
}
RM_API(RmVector*) D3DRMVectorRotate(RmVector *out,const RmVector *v,RmVector *axis,float theta){
    *axis=rm_unit(*axis);*out=rm_rotate(*v,*axis,theta);return out;
}
RM_API(RmQuat*) D3DRMQuaternionFromRotation(RmQuat *out,RmVector *axis,float theta){
    *axis=rm_unit(*axis);*out=rm_axis(*axis,theta);return out;
}
RM_API(RmQuat*) D3DRMQuaternionMultiply(RmQuat *out,const RmQuat *a,const RmQuat *b){*out=rm_product(*a,*b);return out;}
RM_API(RmQuat*) D3DRMQuaternionSlerp(RmQuat *out,const RmQuat *a,const RmQuat *b,float t){*out=rm_slerp(*a,*b,t);return out;}
RM_API(void) D3DRMMatrixFromQuaternion(RmMatrix *out,const RmQuat *q){*out=rm_matrix(*q);}
#undef RM_API
