// 由 HLSLcc 的結構緩衝載入及實機對照共用。索引先驗證，跨欄位末端時只讀有效的字。
static constexpr char metal_structured_read_source[]=R"msl(
#ifndef X64ARM_STRUCTURED_READ
#define X64ARM_STRUCTURED_READ
#include <metal_stdlib>
using namespace metal;
template<int N,typename T>
inline vec<uint,N> x64arm_structured_read(const device T* data,uint4 view,uint index,uint word){
    vec<uint,N> result(0u);
    if(index>=view.y)return result;
    const uint words=min(uint(sizeof(T)/4),view.z/4u);
    if(word+N<=words){
        for(int k=0;k<N;++k)result[k]=data[index].value[word+k];
    }else{
        for(int k=0;k<N;++k)if(word+k<words)result[k]=data[index].value[word+k];
    }
    return result;
}
#endif
)msl";
