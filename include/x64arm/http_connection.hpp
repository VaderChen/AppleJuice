#pragma once
#include "x64arm/http.hpp"

namespace x64arm {
// 由 WinHttpConnect／InternetConnect 的父控制代碼持有，關閉後不跨連線保留。
struct HttpConnectionCache;
std::shared_ptr<NativeHttp> start_connected_http(HttpInput,std::shared_ptr<HttpConnectionCache>&);
}
