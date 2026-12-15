#pragma once
// XPS FixedPage 的軟體繪製（ECMA-388／XPS 1.0 的固定頁面標記）。
// 支援：Canvas（RenderTransform、Clip、Opacity、OpacityMask、Resources）、Path（縮寫幾何語法與 PathGeometry／PathFigure／
// PolyLine／PolyBezier／PolyQuadraticBezier／ArcSegment、FillRule、Fill、Stroke 與線寬、虛線、線端、接合、斜接上限）、
// Glyphs（內嵌與混淆字型 .odttf、Indices 叢集對應與位移、UnicodeString、BidiLevel、IsSideways、StyleSimulations）、
// 筆刷（SolidColor、LinearGradient、RadialGradient、ImageBrush（PNG／JPEG／TIFF，依影像 DPI）、VisualBrush；
// Viewbox／Viewport／TileMode、Transform、Opacity）、資源字典（含遠端字典）與 {StaticResource}、mc:AlternateContent。
// 限制：ICC 色彩設定檔不套用（ContextColor 依通道數近似成灰階／RGB／CMYK）；JPEG XR（.wdp）無法解碼時不繪製；
// FixedPage.NavigateUri 等互動屬性忽略。
#include "xps_package.hpp"
#include "x64arm/windows_gui.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace x64arm::xps {
// 一個 FixedPage 部分與它的頁面大小（1/96 英吋）。
struct PageReference {std::string part;double width{},height{};unsigned document{};}; // document：第幾份文件（從 1 起算）
// 依 FixedDocumentSequence → FixedDocument → PageContent 的順序列出頁面；失敗時丟出 PackageError。
std::vector<PageReference> page_list(const Package& package);
struct RenderCache; // 字型與影像快取（同一份套件的頁面共用）
std::shared_ptr<RenderCache> make_render_cache();
// 以 dpi 繪製一頁（白底）；GuiBitmap 的 pixels 為 COLORREF。失敗時丟出 PackageError。
// size：設定時寫入頁面實體大小（1/96 英吋）；頁面過大時點陣解析度會低於 dpi，實體大小不變。
GuiBitmap render_page(const Package& package,const PageReference& page,double dpi,RenderCache& cache,std::array<double,2>* size=nullptr);
}
