// Direct3D Retained Mode 的 CPU 點陣化：輸入裁切空間頂點（已完成光照與霧化係數），
// 在裁切空間對 w 近平面、遠平面與使用者平面做多邊形裁切，再以透視校正的重心座標填色，含深度緩衝、
// 貼圖取樣（最近點／雙線性、重複包裹、透明色鍵與 alpha）、混色、霧、線框與點模式。
// 目標緩衝為 32 位元 ARGB（自上而下），深度緩衝為 [0,1] 浮點數。
// Target::gpu 設定時，裁切與背面剔除仍由這裡的同一份程式執行，逐像素填色（深度、貼圖、色鍵、霧、混色）改由
// 共用的 Metal 固定管線（make_metal_opengl）完成；color 只在 Gpu::read 時才讀回（見 d3drm_raster_gpu.cpp）。
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace x64arm::d3drm::raster {
struct Vertex {
    float x{},y{},z{},w{1};      // 裁切空間
    float r{1},g{1},b{1},a{1};   // 漫射（含光照）
    float sr{},sg{},sb{};        // 鏡面（貼圖後相加）
    float u{},v{};
    float fog{1};                // 1＝無霧，0＝完全霧色
};
// 裁切空間平面：a*x+b*y+c*z+d*w >= 0 的一側保留。
struct Plane {float a{},b{},c{},d{};};
struct Texture {
    const std::uint32_t* pixels{};int width{},height{};
    bool bilinear{};
    bool color_key{};std::uint32_t key{}; // 與 RGB 相同的像素視為透明
    bool alpha{};                          // 使用貼圖 alpha 混色
    std::uint64_t serial{};std::uint32_t generation{}; // GPU 貼圖快取的識別（d3drm 貼圖物件序號與內容版本）
};
enum class Fill : std::uint8_t {Points,Wireframe,Solid};
enum class Cull : std::uint8_t {None,Clockwise,CounterClockwise};
struct State {
    Fill fill{Fill::Solid};
    Cull cull{Cull::CounterClockwise};
    bool depth_test{true},depth_write{true};
    bool blend{};                // 頂點 alpha 混色
    bool flat{};                 // 平面著色：整個三角形用第一個頂點的顏色
    const Texture* texture{};
    bool fog{};std::uint32_t fog_color{};
    // GPU 路徑的霧化參數（與 CPU 頂點霧化係數相同的公式，依相機空間 z 逐像素計算）：0 線性、1 指數、2 指數平方。
    std::uint32_t fog_mode{};float fog_start{},fog_end{1},fog_density{1};
    std::vector<Plane> planes;   // 額外的使用者裁切平面（裁切空間）
};
class Gpu;
struct Target {
    std::uint32_t* color{};float* depth{};
    Gpu* gpu{};                  // 非空時由 GPU 填色
    // 相機空間（z 朝前為正）→裁切空間與其反矩陣（列向量慣例、列優先），GPU 由裁切座標還原相機空間 z 做霧化。
    std::array<float,16> eye_to_clip{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1},clip_to_eye{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    int width{},height{};        // 緩衝大小（像素），列距等於寬度
    int x0{},y0{},x1{},y1{};     // 視埠範圍 [x0,x1)×[y0,y1)
};
// 視埠座標轉換：螢幕 x＝x0＋(x/w＋1)/2×寬，y＝y0＋(1－y/w)/2×高。
void clear(const Target& target,bool color,std::uint32_t value,bool depth);
// 繪製三角形清單；回傳實際點陣化的三角形數（裁切後）。
std::uint32_t draw(const Target& target,const State& state,std::span<const Vertex> vertices,std::span<const std::uint32_t> indices);
// 把 ARGB 影像縮放貼到視埠（場景背景圖）。
void blit_scaled(const Target& target,const std::uint32_t* pixels,int width,int height);
// 已裁切（裁切空間）、已套用平面著色的多邊形由 CPU 點陣化；GPU 失敗時用來補畫尚未送出的批次。
void draw_polygon_cpu(const Target& target,const State& state,std::span<const Vertex> polygon);

// GPU 填色後端：一個裝置一個離屏 Metal 固定管線 context，連續相同狀態的繪製合併成一次提交。
class Gpu {
public:
    // 無法建立（沒有 Metal 裝置或 X64ARM_D3DRM_GPU=0）時回傳空指標，呼叫端改用 CPU。
    static std::unique_ptr<Gpu> create(int width,int height);
    ~Gpu();
    Gpu(const Gpu&)=delete;Gpu& operator=(const Gpu&)=delete;
    bool usable()const noexcept;
    void clear(const Target& target,bool color,std::uint32_t value,bool depth);
    // 已裁切、剔除的多邊形（裁切空間，平面著色時顏色已統一）；fill 決定三角扇、邊線或點。
    void polygon(const Target& target,const State& state,std::span<const Vertex> polygon);
    void blit(const Target& target,const std::uint32_t* pixels,int width,int height);
    // 送出所有繪製並把整個色彩緩衝讀回 color（width×height，ARGB 自上而下）；沒有繪製時不讀回。
    // with_depth 時一併讀回深度（呼叫端之後改用 CPU 繪製，需要 GPU 上的遮擋資訊）。
    // GPU 已失敗時把失敗當下保存的色彩與深度寫入 color／depth（若有）、由 CPU 補畫尚未送出的批次，並回傳 false。
    bool read(std::uint32_t* color,float* depth,int width,int height,bool with_depth=false);
    // GPU 失敗後第一次改由 CPU 繪製前呼叫：把保存的色彩與深度寫入 target 的緩衝，再由 CPU 補畫尚未送出的批次。
    void recover(const Target& target);
    struct Impl;
private:
    explicit Gpu(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};
}
