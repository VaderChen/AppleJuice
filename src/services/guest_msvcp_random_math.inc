// 舊 TR1 與 VC11／VC12 的亂數分布以六項 Lanczos 近似式計算 log Γ。
// float 版本全程以單精度運算。兩種精度都沿用客體 CRT 的 log 與錯誤狀態。
CELL random_logs[2]{};
template<class T> static T distribution_log_gamma(T x){
    constexpr double weights[]{76.18009172947146,-86.50532032941677,24.01409824083091,
                               -1.23173972450155,0.001208650973866179,-0.000005395239384953};
    const auto log_value=reinterpret_cast<T (__cdecl *)(T)>(random_logs[sizeof(T)==sizeof(double)]);
    T weighted=T(1.000000000190015);
    T denominator=x;
    for(const auto weight:weights){
        denominator+=T(1);
        weighted+=T(weight)/denominator;
    }
    const T shifted=x+T(5.5);
    const T exponent=(x+T(0.5))*log_value(shifted)-shifted;
    return exponent+log_value(T(2.5066282746310005)*weighted/x);
}
EXPORT float random_lgammaf(float x){return distribution_log_gamma(x);}
EXPORT double random_lgamma(double x){return distribution_log_gamma(x);}
