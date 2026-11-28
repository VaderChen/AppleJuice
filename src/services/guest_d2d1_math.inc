// 使用 Windows 編譯器的結構值傳遞與回傳 ABI；Win32 的浮點結果由 ST(0) 回傳。
namespace d2d1_math {
struct Point {float x,y;};
struct Matrix {float a,b,c,d,x,y;};
struct Color {float r,g,b,a;};
static_assert(sizeof(Point)==8 && sizeof(Matrix)==24 && sizeof(Color)==16);
extern "C" __declspec(dllimport) double __cdecl sin(double),cos(double),tan(double),pow(double,double);
constexpr float radians_per_degree=0.01745329251994329577f;

EXPORT void __stdcall D2D1SinCos(float angle,float *sine,float *cosine){
    *sine=sin(angle);
    *cosine=cos(angle);
}
EXPORT float __stdcall D2D1Tan(float angle){return tan(angle);}
EXPORT float __stdcall D2D1Vec3Length(float x,float y,float z){
    return __builtin_sqrtf(x*x+y*y+z*z);
}
EXPORT void __stdcall D2D1MakeRotateMatrix(float angle,Point center,Matrix *matrix){
    const float radians=angle*radians_per_degree;
    const float s=sin(radians),c=cos(radians);
    *matrix={c,s,-s,c,center.x*(1.0f-c)+center.y*s,center.y*(1.0f-c)-center.x*s};
}
EXPORT void __stdcall D2D1MakeSkewMatrix(float horizontal,float vertical,Point center,Matrix *matrix){
    const float x=tan(horizontal*radians_per_degree),y=tan(vertical*radians_per_degree);
    *matrix={1,y,x,1,-center.y*x,-center.x*y};
}
static float determinant(const Matrix& m){return m.a*m.d-m.b*m.c;}
EXPORT int __stdcall D2D1IsMatrixInvertible(const Matrix *matrix){return determinant(*matrix)!=0;}
EXPORT int __stdcall D2D1InvertMatrix(Matrix *matrix){
    const Matrix m=*matrix;
    const float det=determinant(m);
    if(det==0)return 0;
    *matrix={m.d/det,-m.b/det,-m.c/det,m.a/det,(m.y*m.c-m.x*m.d)/det,(m.x*m.b-m.y*m.a)/det};
    return 1;
}
EXPORT float __stdcall D2D1ComputeMaximumScaleFactor(const Matrix *m){
    // 二階矩陣的最大奇異值等於這兩個向量長度的平均；加減與平方採 double 避免中間溢位。
    const double sum=double(m->a)+m->d,diff=double(m->a)-m->d;
    const double cross_diff=double(m->b)-m->c,cross_sum=double(m->b)+m->c;
    return static_cast<float>((__builtin_sqrt(sum*sum+cross_diff*cross_diff)+
                               __builtin_sqrt(diff*diff+cross_sum*cross_sum))*0.5);
}
static float convert_channel(float channel,bool linearize){
    if(channel<=0)return 0;
    if(channel>=1)return 1;
    if(linearize)return channel<=0.04045f?channel/12.92f:pow((channel+0.055f)/1.055f,2.4f);
    return channel<=0.0031308f?12.92f*channel:1.055f*pow(channel,1.0f/2.4f)-0.055f;
}
EXPORT Color __stdcall D2D1ConvertColorSpace(unsigned source,unsigned destination,const Color *color){
    if(!source || !destination)return {};
    if(source==destination)return *color;
    if(!((source==1 && destination==2) || (source==2 && destination==1)))return {};
    const bool linearize=destination==2;
    return {convert_channel(color->r,linearize),convert_channel(color->g,linearize),
            convert_channel(color->b,linearize),color->a};
}
}
