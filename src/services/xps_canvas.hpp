#pragma once
// XPS 頁面的軟體 2D 畫布：反鋸齒多邊形填色（非零／奇偶規則）、覆蓋率遮罩、圖層與 source-over 合成。
// 座標為裝置像素（左上原點，像素中心在 +0.5）。色彩為 sRGB 浮點，圖層內以 premultiplied 保存。
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace x64arm::xps {
struct Point {double x{},y{};};
// 列向量慣例：x'=a·x+c·y+e、y'=b·x+d·y+f（XPS Matrix 的 m11,m12,m21,m22,offsetX,offsetY）。
struct Matrix {
    double a{1},b{},c{},d{1},e{},f{};
    Point apply(Point p) const {return {a*p.x+c*p.y+e,b*p.x+d*p.y+f};}
    // 先套用本矩陣，再套用 next。
    Matrix then(const Matrix& n) const {return {a*n.a+b*n.c,a*n.b+b*n.d,c*n.a+d*n.c,c*n.b+d*n.d,e*n.a+f*n.c+n.e,e*n.b+f*n.d+n.f};}
    std::optional<Matrix> inverse() const;
    // 線性部分的最大伸縮倍率（決定曲線展平容許誤差）。
    double scale() const;
};
using Contour=std::vector<Point>;
struct Shape {std::vector<Contour> contours;bool even_odd{};};
// 覆蓋率遮罩：只保存外框矩形 [x0,x1)×[y0,y1) 內的值（0～1）。
struct Coverage {
    int x0{},y0{},x1{},y1{};std::vector<float> alpha;
    bool empty() const {return x0>=x1 || y0>=y1;}
    float at(int x,int y) const {return x<x0 || x>=x1 || y<y0 || y>=y1?0.0f:alpha[static_cast<std::size_t>(y-y0)*static_cast<std::size_t>(x1-x0)+static_cast<std::size_t>(x-x0)];}
};
using Color=std::array<float,4>; // r,g,b,a（未預乘）
using Paint=std::function<Color(double x,double y)>;
class Layer {
public:
    Layer(int width,int height);
    int width() const {return width_;}
    int height() const {return height_;}
    // 依覆蓋率×不透明度把 paint 以 source-over 畫上。
    void fill(const Coverage& coverage,const Paint& paint,float opacity);
    // 把另一個同尺寸圖層以 source-over 合成；mask 提供每個像素的額外 alpha（OpacityMask）。
    void composite(const Layer& source,float opacity,const Coverage* clip,const Paint* mask);
    // 先放到白色紙面再輸出 COLORREF（0x00BBGGRR）。
    std::vector<std::uint32_t> flatten_on_white() const;
    // 直接取像素（premultiplied）；超出範圍為透明。
    std::array<float,4> premultiplied(int x,int y) const;
private:
    int width_{},height_{};std::vector<std::array<float,4>> pixels_;
};
// 把形狀點陣化成覆蓋率（每像素 4 條子掃描線、水平方向精確覆蓋）；限制在 [0,width)×[0,height) 與 clip 內。
Coverage rasterize(const Shape& shape,int width,int height,const Coverage* clip);
// 兩個覆蓋率逐像素相乘（交集）。
Coverage intersect(const Coverage& a,const Coverage& b);
// 整頁覆蓋率（無裁切）。
Coverage full(int width,int height);
// 二次與三次貝茲曲線依容許誤差（裝置像素）展平；點會加到 out（不含起點）。
void flatten_quadratic(Contour& out,Point p0,Point p1,Point p2,double tolerance);
void flatten_cubic(Contour& out,Point p0,Point p1,Point p2,Point p3,double tolerance);
}
