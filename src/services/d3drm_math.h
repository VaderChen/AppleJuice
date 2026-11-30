// Retained Mode 的四元數以純量開頭，矩陣以連續四列儲存。
// 由客體常式及宿主橋接共用；三角函式由呼叫端接上各自的 CRT。
#pragma once
typedef struct {float x,y,z;} RmVector;
typedef struct {float s;RmVector v;} RmQuat;
typedef struct {float m[4][4];} RmMatrix;

static inline unsigned rm_channel(float x){
    if(!(x>0))return 0;
    return x>=1?255:(unsigned)(x*255.0f);
}
static inline unsigned rm_color(float r,float g,float b,float a){
    return (rm_channel(a)<<24)|(rm_channel(r)<<16)|(rm_channel(g)<<8)|rm_channel(b);
}
static inline float rm_component(unsigned color,unsigned shift){return ((color>>shift)&255)/255.0f;}
static inline RmVector rm_add(RmVector a,RmVector b){return (RmVector){a.x+b.x,a.y+b.y,a.z+b.z};}
static inline RmVector rm_sub(RmVector a,RmVector b){return (RmVector){a.x-b.x,a.y-b.y,a.z-b.z};}
static inline RmVector rm_scale(RmVector a,float k){return (RmVector){a.x*k,a.y*k,a.z*k};}
static inline float rm_dot(RmVector a,RmVector b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static inline RmVector rm_cross(RmVector a,RmVector b){
    return (RmVector){a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
static inline float rm_length(RmVector a){return __builtin_sqrtf(rm_dot(a,a));}
static inline RmVector rm_unit(RmVector a){
    float n=rm_length(a);
    return n==0?(RmVector){1,0,0}:rm_scale(a,1.0f/n);
}
static inline RmVector rm_reflect(RmVector ray,RmVector normal){
    return rm_sub(rm_scale(normal,2*rm_dot(ray,normal)),ray);
}
static inline RmQuat rm_axis(RmVector axis,float angle){
    double half=0.5*(double)angle;
    return (RmQuat){(float)rm_cos(half),rm_scale(axis,(float)rm_sin(half))};
}
static inline RmQuat rm_product(RmQuat a,RmQuat b){
    RmVector mixed=rm_add(rm_scale(b.v,a.s),rm_scale(a.v,b.s));
    return (RmQuat){a.s*b.s-rm_dot(a.v,b.v),rm_add(mixed,rm_cross(a.v,b.v))};
}
static inline RmQuat rm_slerp(RmQuat a,RmQuat b,float t){
    float dot=a.s*b.s+rm_dot(a.v,b.v);
    float sign=dot<0?-1.0f:1.0f;
    double cosine=dot*sign,left=1.0-(double)t,right=t;
    if(cosine<0.999){
        double angle=rm_acos(cosine),den=rm_sin(angle);
        left=rm_sin(left*angle)/den;right=rm_sin(right*angle)/den;
    }
    float p=(float)left,q=(float)right*sign;
    return (RmQuat){p*a.s+q*b.s,rm_add(rm_scale(a.v,p),rm_scale(b.v,q))};
}
static inline RmVector rm_rotate(RmVector v,RmVector unit_axis,float angle){
    RmQuat q=rm_axis(unit_axis,angle);
    RmVector t=rm_scale(rm_cross(q.v,v),2);
    return rm_unit(rm_add(v,rm_add(rm_scale(t,q.s),rm_cross(q.v,t))));
}
static inline RmMatrix rm_matrix(RmQuat q){
    float x=q.v.x,y=q.v.y,z=q.v.z,w=q.s;
    RmMatrix result={{{1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w),0},
                      {2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w),0},
                      {2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y),0},
                      {0,0,0,1}}};
    return result;
}
