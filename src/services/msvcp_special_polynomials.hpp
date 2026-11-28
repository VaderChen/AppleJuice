#pragma once

// 客體常駐入口和宿主回退共用的多項式遞迴，全程使用 double。
namespace x64arm::special_math {
inline double legendre(unsigned n,double x){
    if(__builtin_isnan(x))return x;
    if(__builtin_fabs(x)>1)return __builtin_nan("");
    if(x==1)return 1;
    if(x==-1)return n&1U?-1:1;
    double previous=1,current=x;
    if(!n)return previous;
    for(unsigned k=1;k<n;++k){const double next=((2.0*k+1)*x*current-k*previous)/(k+1);previous=current;current=next;}
    return current;
}
// C++ 定義不含 Condon-Shortley 相位。
inline double assoc_legendre(unsigned l,unsigned m,double x){
    if(__builtin_isnan(x))return x;
    if(__builtin_fabs(x)>1)return __builtin_nan("");
    if(m>l)return 0;
    double value=1;
    if(m){const double root=__builtin_sqrt((1-x)*(1+x));double factor=1;for(unsigned i=0;i<m;++i){value*=factor*root;factor+=2;}}
    if(l==m)return value;
    double next=x*(2.0*m+1)*value;
    for(unsigned k=m+1;k<l;++k){const double later=((2.0*k+1)*x*next-(double(k)+m)*value)/(k-m+1);value=next;next=later;}
    return next;
}
inline double hermite(unsigned n,double x){
    if(__builtin_isnan(x))return x;
    double previous=1,current=2*x;
    if(!n)return previous;
    for(unsigned k=1;k<n;++k){const double next=2*x*current-2.0*k*previous;previous=current;current=next;}
    return current;
}
inline double assoc_laguerre(unsigned n,unsigned m,double x){
    if(__builtin_isnan(x))return x;
    if(x<0)return __builtin_nan("");
    double previous=1;
    if(!n)return previous;
    double current=1.0+m-x;
    for(unsigned k=1;k<n;++k){const double next=((2.0*k+m+1-x)*current-(k+static_cast<double>(m))*previous)/(k+1);previous=current;current=next;}
    return current;
}
inline double laguerre(unsigned n,double x){return assoc_laguerre(n,0,x);}
}
