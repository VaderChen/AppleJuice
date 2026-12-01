/* D3DX 向量、矩陣與四元數的純算術入口：直接在客體內執行，語義與宿主 d3dx_math_handlers.inc 相同。
   先算到區域變數再寫回，輸出可與輸入重疊。回傳 FLOAT 與需要三角函式的入口仍走宿主。 */
#pragma STDC FP_CONTRACT OFF
#define DX_API(type) __declspec(dllexport) type CALL
typedef struct { float m[16]; } DxMatrix;
/* 展開成直線運算（映像以不展開迴圈的選項編譯）；加總順序與宿主相同：由 0 起依序加上四個乘積。 */
#define DX_COLUMN(x,y,z,w,m,j) ((((0.0f+(x)*(m)[j])+(y)*(m)[4+(j)])+(z)*(m)[8+(j)])+(w)*(m)[12+(j)])
DX_API(float*) D3DXVec3Transform(float *out,const float *v,const float *m){
    const float x=v[0],y=v[1],z=v[2],w=1.0f;
    const float r0=DX_COLUMN(x,y,z,w,m,0),r1=DX_COLUMN(x,y,z,w,m,1),r2=DX_COLUMN(x,y,z,w,m,2),r3=DX_COLUMN(x,y,z,w,m,3);
    out[0]=r0;out[1]=r1;out[2]=r2;out[3]=r3;return out;
}
DX_API(float*) D3DXVec3TransformCoord(float *out,const float *v,const float *m){
    const float x=v[0],y=v[1],z=v[2],w=1.0f;
    const float r0=DX_COLUMN(x,y,z,w,m,0),r1=DX_COLUMN(x,y,z,w,m,1),r2=DX_COLUMN(x,y,z,w,m,2),r3=DX_COLUMN(x,y,z,w,m,3);
    out[0]=r0/r3;out[1]=r1/r3;out[2]=r2/r3;return out;
}
DX_API(float*) D3DXVec3TransformNormal(float *out,const float *v,const float *m){
    const float x=v[0],y=v[1],z=v[2],w=0.0f;
    const float r0=DX_COLUMN(x,y,z,w,m,0),r1=DX_COLUMN(x,y,z,w,m,1),r2=DX_COLUMN(x,y,z,w,m,2);
    out[0]=r0;out[1]=r1;out[2]=r2;return out;
}
DX_API(float*) D3DXVec4Transform(float *out,const float *v,const float *m){
    const float x=v[0],y=v[1],z=v[2],w=v[3];
    const float r0=DX_COLUMN(x,y,z,w,m,0),r1=DX_COLUMN(x,y,z,w,m,1),r2=DX_COLUMN(x,y,z,w,m,2),r3=DX_COLUMN(x,y,z,w,m,3);
    out[0]=r0;out[1]=r1;out[2]=r2;out[3]=r3;return out;
}
static inline float *dx_normalize(float *out,const float *v,unsigned count){
    float r[4],sum=0;
    for(unsigned i=0;i<count;++i){r[i]=v[i];sum+=r[i]*r[i];}
    const float length=__builtin_sqrtf(sum);
    if(length!=0)for(unsigned i=0;i<count;++i)r[i]/=length;
    for(unsigned i=0;i<count;++i)out[i]=r[i];
    return out;
}
DX_API(float*) D3DXVec2Normalize(float *out,const float *v){return dx_normalize(out,v,2);}
DX_API(float*) D3DXVec3Normalize(float *out,const float *v){return dx_normalize(out,v,3);}
DX_API(float*) D3DXVec4Normalize(float *out,const float *v){return dx_normalize(out,v,4);}
DX_API(float*) D3DXQuaternionNormalize(float *out,const float *v){return dx_normalize(out,v,4);}
DX_API(float*) D3DXQuaternionInverse(float *out,const float *v){
    float r[4],sum=0;
    for(unsigned i=0;i<4;++i){r[i]=v[i];sum+=r[i]*r[i];}
    for(unsigned i=0;i<4;++i)out[i]=sum!=0?(i<3?-r[i]:r[i])/sum:0;
    return out;
}
DX_API(float*) D3DXQuaternionMultiply(float *out,const float *pa,const float *pb){
    const float a[4]={pa[0],pa[1],pa[2],pa[3]},b[4]={pb[0],pb[1],pb[2],pb[3]};
    const float c[3]={b[1]*a[2]-b[2]*a[1],b[2]*a[0]-b[0]*a[2],b[0]*a[1]-b[1]*a[0]};
    float dot=0;for(unsigned i=0;i<3;++i)dot+=a[i]*b[i];
    out[0]=b[3]*a[0]+a[3]*b[0]+c[0];out[1]=b[3]*a[1]+a[3]*b[1]+c[1];out[2]=b[3]*a[2]+a[3]*b[2]+c[2];out[3]=b[3]*a[3]-dot;
    return out;
}
DX_API(float*) D3DXPlaneFromPointNormal(float *out,const float *p,const float *n){
    const float r[3]={n[0],n[1],n[2]};
    float dot=0;for(unsigned i=0;i<3;++i)dot+=p[i]*r[i];
    out[0]=r[0];out[1]=r[1];out[2]=r[2];out[3]=-dot;return out;
}
static inline void dx_product(DxMatrix *r,const float *a,const float *b){
#define DX_ROW(i) {const float x=a[(i)*4],y=a[(i)*4+1],z=a[(i)*4+2],w=a[(i)*4+3]; \
    r->m[(i)*4]=DX_COLUMN(x,y,z,w,b,0);r->m[(i)*4+1]=DX_COLUMN(x,y,z,w,b,1);r->m[(i)*4+2]=DX_COLUMN(x,y,z,w,b,2);r->m[(i)*4+3]=DX_COLUMN(x,y,z,w,b,3);}
    DX_ROW(0) DX_ROW(1) DX_ROW(2) DX_ROW(3)
#undef DX_ROW
}
DX_API(float*) D3DXMatrixMultiply(float *out,const float *a,const float *b){
    DxMatrix r;dx_product(&r,a,b);for(unsigned i=0;i<16;++i)out[i]=r.m[i];return out;
}
DX_API(float*) D3DXMatrixMultiplyTranspose(float *out,const float *a,const float *b){
    DxMatrix r;dx_product(&r,a,b);for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)out[i*4+j]=r.m[j*4+i];return out;
}
DX_API(float*) D3DXMatrixTranspose(float *out,const float *a){
    DxMatrix r;for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)r.m[i*4+j]=a[j*4+i];
    for(unsigned i=0;i<16;++i)out[i]=r.m[i];return out;
}
static inline void dx_identity(float *out){for(unsigned i=0;i<16;++i)out[i]=(i%5)==0?1.0f:0.0f;}
DX_API(float*) D3DXMatrixScaling(float *out,float x,float y,float z){dx_identity(out);out[0]=x;out[5]=y;out[10]=z;return out;}
DX_API(float*) D3DXMatrixTranslation(float *out,float x,float y,float z){dx_identity(out);out[12]=x;out[13]=y;out[14]=z;return out;}
DX_API(float*) D3DXMatrixRotationQuaternion(float *out,const float *q){
    const float x=q[0],y=q[1],z=q[2],w=q[3];
    const float r[16]={1-2*(y*y+z*z),2*(x*y+z*w),2*(x*z-y*w),0,2*(x*y-z*w),1-2*(x*x+z*z),2*(y*z+x*w),0,
                       2*(x*z+y*w),2*(y*z-x*w),1-2*(x*x+y*y),0,0,0,0,1};
    for(unsigned i=0;i<16;++i)out[i]=r[i];return out;
}
#undef DX_API
