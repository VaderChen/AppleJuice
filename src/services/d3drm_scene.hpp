// Direct3D Retained Mode（d3drm.dll）的宿主場景模型：數學、物件與資料結構，以及不需要客體記憶體的運算
// （框架轉換與運動、網格建立器幾何、法線產生、包裹貼圖座標、動畫插值、挑選、影像解碼、X 檔匯入匯出）。
// COM 介面層在 windows_d3drm.cpp，點陣化在 d3drm_raster.cpp。
// - 座標系為左手、列向量：點 p 經 p×M 轉換，平移在第 4 列；四元數與矩陣運算沿用 d3drm_math.h（與 D3DRM 匯出函式一致）。
// - 物件以 COM 參考計數為準：references() 列出物件目前持有的其他物件，介面層在每次修改後與 held 比對，
//   以差額增減被持有者的計數；計數歸零才執行銷毀回呼並釋放客體區塊。
#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace x64arm::d3drm {
namespace raster {class Gpu;}
#define rm_sin std::sin
#define rm_cos std::cos
#define rm_acos std::acos
#include "d3drm_math.h"
#undef rm_sin
#undef rm_cos
#undef rm_acos

using Vec=RmVector;
using Quat=RmQuat;
using Mat=RmMatrix;

inline Vec vec(float x,float y,float z){Vec v;v.x=x;v.y=y;v.z=z;return v;}
inline Mat identity(){Mat m{};for(int i=0;i<4;++i)m.m[i][i]=1;return m;}
// r=a×b：先套用 a 再套用 b（列向量）。
inline Mat multiply(const Mat& a,const Mat& b){
    Mat r{};
    for(int i=0;i<4;++i)for(int j=0;j<4;++j){float s=0;for(int k=0;k<4;++k)s+=a.m[i][k]*b.m[k][j];r.m[i][j]=s;}
    return r;
}
inline Vec transform_point(const Mat& m,Vec p){
    return vec(p.x*m.m[0][0]+p.y*m.m[1][0]+p.z*m.m[2][0]+m.m[3][0],
               p.x*m.m[0][1]+p.y*m.m[1][1]+p.z*m.m[2][1]+m.m[3][1],
               p.x*m.m[0][2]+p.y*m.m[1][2]+p.z*m.m[2][2]+m.m[3][2]);
}
inline Vec transform_direction(const Mat& m,Vec d){
    return vec(d.x*m.m[0][0]+d.y*m.m[1][0]+d.z*m.m[2][0],d.x*m.m[0][1]+d.y*m.m[1][1]+d.z*m.m[2][1],d.x*m.m[0][2]+d.y*m.m[1][2]+d.z*m.m[2][2]);
}
Mat inverse(const Mat& m);
// 繞單位軸旋轉 theta 的矩陣（D3DRM 框架 AddRotation／SetRotation 的方向）。
Mat rotation(Vec axis,float theta);
Mat translation(float x,float y,float z);
Mat scaling(float x,float y,float z);
Quat quaternion_from_matrix(const Mat& m);

// D3DCOLOR 與浮點色彩。
struct Color {float r{1},g{1},b{1},a{1};};
inline Color color_from(std::uint32_t c){return {rm_component(c,16),rm_component(c,8),rm_component(c,0),rm_component(c,24)};}
inline std::uint32_t color_to(const Color& c){return rm_color(c.r,c.g,c.b,c.a);}

enum class Kind : std::uint8_t {
    Rm,Frame,Mesh,MeshBuilder,Face,Light,Material,Texture,Device,Viewport,Animation,AnimationSet,Wrap,UserVisual,Shadow,
    Interpolator,ProgressiveMesh,ClippedVisual,
    FrameArray,LightArray,VisualArray,DeviceArray,ViewportArray,FaceArray,AnimationArray,ObjectArray,PickedArray,Picked2Array,
};

struct Object;
// 指向另一物件的參考：物件與呼叫端使用的介面版本槽（傳回指標時沿用）。
struct Ref {
    std::shared_ptr<Object> object;
    unsigned slot{};
    explicit operator bool() const noexcept{return static_cast<bool>(object);}
    bool operator==(const Ref& other) const noexcept{return object==other.object;}
};

struct Object {
    explicit Object(Kind k):kind(k){}
    virtual ~Object()=default;
    Kind kind;
    std::uint64_t block{};          // 客體區塊（各介面槽的 vtable 指標）
    std::uint32_t refs{1};
    bool destroying{};             // 銷毀回呼執行中：計數歸零不再排入銷毀佇列
    std::string name;
    std::uint32_t app_data{};
    std::uint64_t client_data{};
    std::vector<std::pair<std::uint64_t,std::uint64_t>> destroy_callbacks; // {回呼, 內容}
    std::uint64_t age{1};          // MeshBuilder3::GetAge 等的修改世代
    std::vector<std::shared_ptr<Object>> held; // 介面層已為其增加計數的持有關係（多重集合）
    void touch(){++age;}
};

struct Material final:Object {
    Material():Object(Kind::Material){}
    Color ambient{1,1,1,1},diffuse{1,1,1,1},emissive{0,0,0,1},specular{0,0,0,1};
    float power{1};
    bool has_ambient{},has_diffuse{}; // Material2 明確設定後才取代面色
};

// 貼圖影像：一律保存成 32 位元 ARGB，另保留原始調色盤／遮罩以回答 GetImage 類查詢。
struct Image {
    int width{},height{};
    std::vector<std::uint32_t> pixels; // ARGB，自上而下
    bool has_alpha{};
    // 調色盤影像（1／2／4／8 位元）另保存調色盤（ARGB）與每個像素的索引，GetImage 依此傳回 8 位元調色盤影像。
    std::vector<std::uint32_t> palette;
    std::vector<std::uint8_t> indices;
};

inline std::uint64_t next_texture_serial(){static std::atomic<std::uint64_t> next{1};return next.fetch_add(1,std::memory_order_relaxed);}
struct Texture final:Object {
    Texture():Object(Kind::Texture){}
    Image image;
    std::uint64_t guest_image{};    // CreateTexture 傳入的 D3DRMIMAGE（Changed 時重新讀取）
    std::uint64_t surface{};        // CreateTextureFromSurface 的 IDirectDrawSurface
    std::uint32_t shades{16},colors{8},cache_importance{},cache_flags{};
    float decal_width{1},decal_height{1};
    long decal_origin_x{},decal_origin_y{};
    bool decal_scale{true},decal_transparency{};
    std::uint32_t transparent_color{};
    std::uint32_t generation{1};
    std::uint64_t serial{next_texture_serial()}; // GPU 貼圖快取識別；複製時重新取號
    std::uint64_t downsample_callback{},downsample_context{},validation_callback{},validation_context{};
    std::uint64_t owned_image{},owned_pixels{},owned_palette{}; // GetImage 為檔案／表面貼圖配置的客體 D3DRMIMAGE、像素與調色盤
    std::uint64_t owned_pixels_size{},owned_palette_size{};
    std::uint32_t owned_generation{};             // 客體影像內容對應的 generation（相同時不重寫，buffer1 保持穩定）
    bool initialized{};
};

struct Light final:Object {
    Light():Object(Kind::Light){}
    std::uint32_t type{}; // D3DRMLIGHTTYPE
    Color color{1,1,1,1};
    float range{256},umbra{0.4f},penumbra{0.5f},constant{1},linear{0},quadratic{0};
    std::weak_ptr<Object> enable_frame;
};

// 網格建立器的面：頂點索引、法線索引（每個面頂點一個），面色、材質、貼圖。
struct Face {
    std::vector<std::uint32_t> vertices,normals;
    Color color{1,1,1,1};
    std::shared_ptr<Material> material;
    std::shared_ptr<Texture> texture;
    std::weak_ptr<Object> object;   // 以 IDirect3DRMFace 公開時的物件（FaceObject）
    bool texture_topology_u{},texture_topology_v{};
};

struct MeshBuilder final:Object {
    MeshBuilder():Object(Kind::MeshBuilder){}
    std::vector<Vec> vertices,normals;
    std::vector<std::array<float,2>> uvs;     // 每個頂點
    std::vector<std::uint32_t> vertex_colors; // 每個頂點，COLOR_FROMVERTEX 時使用
    std::vector<Face> faces;
    std::uint32_t quality{0x00000089}; // D3DRMRENDER_GOURAUD（GOURAUD＋LIGHT_ON＋FILL_SOLID）
    std::uint32_t color_source{};      // D3DRMCOLOR_FROMFACE
    bool perspective{};
    std::uint32_t enable{3};           // RENDERENABLE|PICKENABLE
    std::weak_ptr<Object> parent;
    std::vector<Ref> submeshes;
};

// IDirect3DRMFace：尚未加入網格建立器時自行保存面資料；加入後指向擁有者與索引。
struct FaceObject final:Object {
    FaceObject():Object(Kind::Face){}
    Face face;                      // 未加入時的資料
    std::vector<Vec> vertices,normals;
    std::vector<std::array<float,2>> uvs;
    std::weak_ptr<MeshBuilder> owner;
    std::size_t index{};
};

struct Group {
    std::vector<std::uint32_t> indices; // 每個面 vertex_per_face 個（0 表示每個面前有一個計數）
    std::vector<std::uint32_t> face_sizes;
    std::vector<float> vertices;        // D3DRMVERTEX：位置 3、法線 3、tu、tv、顏色（以位元複製）
    unsigned vertex_count{},face_count{},vertex_per_face{};
    Color color{1,1,1,1};
    std::uint32_t quality{0x00000089},mapping{};
    std::shared_ptr<Material> material;
    std::shared_ptr<Texture> texture;
};
struct Mesh final:Object {
    Mesh():Object(Kind::Mesh){}
    std::vector<Group> groups;
};

struct Wrap final:Object {
    Wrap():Object(Kind::Wrap){}
    std::uint32_t type{};
    std::weak_ptr<Object> frame;
    Vec origin{},direction{vec(0,0,1)},up{vec(0,1,0)};
    float ou{},ov{},su{1},sv{1};
};

struct Frame final:Object {
    Frame():Object(Kind::Frame){}
    std::weak_ptr<Frame> parent;
    std::vector<std::shared_ptr<Frame>> children;
    std::vector<Ref> visuals;
    std::vector<std::shared_ptr<Light>> lights;
    Mat transform=identity();
    Vec velocity{};bool velocity_with_rotation{};std::weak_ptr<Frame> velocity_reference;
    Vec rotation_axis{vec(0,0,1)};float rotation_rate{};std::weak_ptr<Frame> rotation_reference;
    struct Move {std::uint64_t callback{},context{};std::uint32_t flags{};unsigned version{};};
    std::vector<Move> move_callbacks;
    std::uint32_t background{0xff000000U};
    std::shared_ptr<Texture> background_image;
    std::shared_ptr<Object> background_depth;  // IDirectDrawSurface 以外的不支援
    std::uint64_t background_depth_surface{};
    bool fog_enable{};std::uint32_t fog_mode{},fog_method{1};Color fog_color{0,0,0,1};float fog_start{},fog_end{1},fog_density{1};
    std::uint32_t color{0xffffffffU};
    std::uint32_t material_mode{};     // FROMMESH
    std::shared_ptr<Texture> texture;
    std::shared_ptr<Material> material;
    std::uint32_t sort_mode{},zbuffer_mode{};
    std::uint32_t traversal{3};        // RENDERENABLE|PICKENABLE
    std::uint32_t scene_flags{};       // Frame3::SetSceneFogMethod 等
    bool box_enable{};Vec box_min{},box_max{};
    Vec axis_dir{vec(0,0,1)},axis_up{vec(0,1,0)};bool inherit_axes{true};
    float scene_fog_start{},scene_fog_end{};
    std::uint32_t render_mode{};       // Frame3::SetSceneBackground 等以外的 D3DRMRENDERMODE_*
    std::uint32_t quality_override{};bool quality_override_set{};
    std::vector<std::uint8_t> material_override; // D3DRMMATERIALOVERRIDE 原始內容（不含材質貼圖指標）
    bool topology_u{},topology_v{};
};

struct Animation final:Object {
    Animation():Object(Kind::Animation){}
    struct Key {std::uint32_t type{},id{};float time{};float k[4]{};};
    std::vector<Key> keys; // 依時間排序
    std::uint32_t options{0x00000002|0x00000004}; // 預設 CLOSED|LINEARPOSITION
    std::weak_ptr<Frame> frame;
    std::uint32_t next_id{1};
};
struct AnimationSet final:Object {
    AnimationSet():Object(Kind::AnimationSet){}
    std::vector<Ref> animations;
};

struct UserVisual final:Object {
    UserVisual():Object(Kind::UserVisual){}
    std::uint64_t callback{},context{};
};

struct Shadow final:Object {
    Shadow():Object(Kind::Shadow){}
    Ref visual;std::shared_ptr<Light> light;
    Vec point{},normal{vec(0,1,0)};
    std::uint32_t color{0xff000000U};std::uint32_t options{};
};

// 插值器：記錄目標種類方法的關鍵值，Interpolate 時依索引插值後套用到目標物件。
struct Interpolator final:Object {
    Interpolator(Kind target_kind):Object(Kind::Interpolator),target(target_kind){}
    Kind target;
    float index{};
    struct Key {float index{};std::string method;std::vector<float> values;std::uint64_t integer{};}; // integer：參考框架介面指標或網格群組
    std::vector<Key> keys;
    std::vector<Ref> attached; // AttachObject 的目標物件（持有參考）
};

struct ProgressiveMesh final:Object {
    ProgressiveMesh():Object(Kind::ProgressiveMesh){}
    std::shared_ptr<MeshBuilder> base;        // 完整細節的幾何
    std::vector<std::pair<std::uint32_t,std::uint32_t>> collapses; // 依序合併（移除頂點, 目標頂點）
    float detail{1};std::uint32_t min_detail{},vertex_target{},face_target{};
    std::uint32_t quality{0x00000089};
    std::uint32_t status_flags{0x01};
};

struct ClippedVisual final:Object {
    ClippedVisual():Object(Kind::ClippedVisual){}
    Ref visual;
    struct Plane {std::weak_ptr<Frame> reference;Vec point{},normal{};std::uint32_t id{};};
    std::vector<Plane> planes;std::uint32_t next_id{1};
};

// 裝置：點陣化的顏色與深度緩衝；呈現目標為 DirectDraw 裁剪器的視窗、DirectDraw 表面或只在記憶體中。
struct Device final:Object {
    Device():Object(Kind::Device){}
    enum class Target : std::uint8_t {Memory,Clipper,Surface} target{Target::Memory};
    std::uint32_t width{},height{};
    std::uint64_t clipper{},surface{},ddraw{},window{};
    std::uint32_t buffer_count{1},shades{32},quality{0x00000088},texture_quality{0},render_mode{0},color_model{2};
    bool dither{true};
    std::uint32_t triangles{};
    std::vector<std::uint32_t> color; // ARGB，自上而下
    std::vector<float> depth;
    // GPU 填色（Metal）；為空時用 CPU 點陣化。有 GPU 時 color 只在呈現前讀回。
    std::shared_ptr<raster::Gpu> gpu;
    std::vector<std::weak_ptr<Object>> viewports;
    struct Update {std::uint64_t callback{},context{};};
    std::vector<Update> updates;
    std::map<std::uint32_t,std::uint32_t> state_change_render,state_change_light; // SetStateChangeOptions 的旗標
    std::map<std::uint32_t,std::uint32_t> render_states,light_states;              // RenderStateChange／LightStateChange 的值
    std::uint64_t d3d{},d3d_device{};unsigned d3d_version{};   // InitFromD3D／D3D2 的直接模式物件（已 AddRef）
    bool initialized{};
    std::uint64_t bits{};std::uint64_t bits_size{}; // 呈現用的客體 DIB 緩衝
    std::vector<std::array<std::int32_t,4>> dirty;  // Update 回呼收到的已繪製區域
};
// 視埠：投影參數、相機框架與挑選。
struct Viewport final:Object {
    Viewport():Object(Kind::Viewport){}
    std::shared_ptr<Device> device; // 視埠持有裝置；裝置以弱參考列出視埠
    std::shared_ptr<Frame> camera;
    std::int32_t x{},y{};std::uint32_t width{},height{};
    float front{1},back{100},field{0.5f};
    bool uniform_scaling{true};
    std::uint32_t projection{}; // D3DRMPROJECT_PERSPECTIVE
    bool plane_set{};float left{},right{},bottom{},top{};
    bool initialized{};
    bool clear_pending{};
};

struct Picked {Ref visual;std::vector<Ref> frames;std::uint32_t face{};std::int32_t group{-1};Vec position{};float tu{},tv{};Vec normal{};std::uint32_t color{};};
struct Array final:Object {
    explicit Array(Kind k):Object(k){}
    std::vector<Ref> items;
    std::vector<Picked> picks;
};

// ---- 運算 ----
// 物件目前持有的其他物件（多重集合，與 Object::held 比對）。
void references(const Object& object,std::vector<std::shared_ptr<Object>>& out);

Mat world_transform(const Frame& frame);
// 以 reference 框架座標表示的 frame 轉換（reference 為空表示場景根框架座標）。
Mat relative_transform(const Frame& frame,const Frame* reference);
std::shared_ptr<Frame> scene_root(const std::shared_ptr<Frame>& frame);
void add_transform(Frame& frame,std::uint32_t combine,const Mat& m);
void set_position(Frame& frame,const Frame* reference,Vec p);
void set_orientation(Frame& frame,const Frame* reference,Vec dir,Vec up);
void set_quaternion(Frame& frame,const Frame* reference,Quat q);
bool look_at(Frame& frame,const Frame& target,const Frame* reference,std::uint32_t constraint);
// 依速度與自轉移動 delta 個時間單位（不含回呼）。
void move(Frame& frame,float delta);

// 網格建立器：AddFaces 的資料格式、法線產生、方塊、縮放平移。
struct Box {Vec min{},max{};bool empty{true};};
Box bounds(const MeshBuilder& builder);
Box bounds(const Mesh& mesh);
void generate_normals(MeshBuilder& builder,float crease,std::uint32_t flags);
// 讀取 AddFaces 的面資料（DWORD 陣列：計數後接頂點索引，或頂點／法線索引對），以 0 結束。
bool add_faces(MeshBuilder& builder,std::span<const std::uint32_t> data,std::size_t base_vertex,std::size_t base_normal,bool has_normals,std::vector<std::size_t>* created);
void append(MeshBuilder& into,const MeshBuilder& from,const Mat* transform,bool copy_submeshes);
void append_mesh(MeshBuilder& into,const Mesh& from,const Mat* transform);
std::shared_ptr<Mesh> build_mesh(const MeshBuilder& builder);
void optimize(MeshBuilder& builder);

// 包裹貼圖：Apply 計算每個頂點的 (u,v)。
std::array<float,2> wrap_uv(const Wrap& wrap,const Mat& to_wrap_space,Vec position,Vec normal);

// 動畫：在時間 t 求位置、旋轉、縮放。
struct Pose {std::optional<Vec> position,scale;std::optional<Quat> rotation;};
Pose evaluate(const Animation& animation,float time);
void apply(Frame& frame,const Pose& pose);

// 影像：BMP（核心與資訊檔頭；1／4／8／16／24／32 位元；BI_RGB、RLE8、RLE4、BITFIELDS；調色盤影像保留調色盤）與 PPM（P3／P6）。
std::optional<Image> decode_image(std::span<const std::uint8_t> bytes);

// 挑選：射線與網格三角形相交。
struct Hit {std::uint32_t face{};std::int32_t group{-1};float distance{};Vec position{};float u{},v{};Vec normal{};std::uint32_t color{};};
std::vector<Hit> intersect(const MeshBuilder& builder,Vec origin,Vec dir,bool first_only);
std::vector<Hit> intersect(const Mesh& mesh,Vec origin,Vec dir,bool first_only);

// 漸進網格：依頂點目標數求面。
std::shared_ptr<MeshBuilder> progressive_level(const ProgressiveMesh& mesh,std::uint32_t vertices);
void build_collapses(ProgressiveMesh& mesh);

// X 檔：載入成框架／網格建立器／動畫組，或把網格建立器與框架寫成文字 X 檔。
struct XMaterial {Color face{1,1,1,1};float power{};Color specular{0,0,0,1},emissive{0,0,0,1};std::string texture;};
struct XMesh {
    std::string name;
    std::vector<Vec> vertices,normals;
    std::vector<std::vector<std::uint32_t>> faces,face_normals;
    std::vector<std::array<float,2>> uvs;
    std::vector<std::uint32_t> vertex_colors;bool has_vertex_colors{};
    std::vector<std::uint32_t> face_materials;
    std::vector<XMaterial> materials;
};
struct XFrame {
    std::string name;Mat transform=identity();
    std::vector<XMesh> meshes;std::vector<XFrame> frames;
};
struct XAnimation {std::string name,frame;std::vector<Animation::Key> keys;std::uint32_t options{};};
struct XScene {std::vector<XFrame> frames;std::vector<XMesh> meshes;std::vector<std::vector<XAnimation>> animation_sets;std::vector<std::string> animation_set_names;std::vector<std::string> errors;};
std::optional<XScene> parse_x(std::span<const std::uint8_t> bytes,std::string& error);
std::string write_x(const MeshBuilder& builder,const std::string& name,std::uint32_t options,
                    const std::function<std::string(const Texture&)>& texture_name);
}
