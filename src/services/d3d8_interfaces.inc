// D3D8 介面（d3d8.dll 的 Direct3DCreate8）：沿用 D3D9 的物件、資源、狀態與 Metal 繪製實作，只換成 D3D8 的 vtable 與 IID。
// 參數與語義和 D3D9 相同的方法直接指向 D3D9 服務入口；不同者（PRESENT_PARAMETERS8、D3DCAPS8、D3DADAPTER_IDENTIFIER8、描述結構、
// 著色器與狀態區塊 handle、SetIndices 的基底頂點、CopyRects 等）由 "D3D8*" 入口轉換後呼叫同一份 D3D9 實作（d3d8_methods.inc）。
// 方法順序與參數數目依 d3d8.h；D3D8 沒有的介面（狀態區塊、著色器、頂點宣告、查詢）只在內部使用，沿用 D3D9 vtable 但不交給應用程式。
constexpr Guid iid_d3d8_factory{0xda,0xe8,0xd9,0x1d,0x77,0x1c,0x40,0x4d,0xb0,0xcf,0x98,0xfe,0xfd,0xff,0x95,0x12}; // {1DD9E8DA-1C77-4D40-B0CF-98FEFDFF9512}
constexpr Guid iid_d3d8_device{0xdf,0xe5,0x85,0x73,0xe8,0x8f,0xd5,0x41,0x86,0xb6,0xd7,0xb4,0x85,0x47,0xb6,0xcf}; // {7385E5DF-8FE8-41D5-86B6-D7B48547B6CF}
constexpr Guid iid_d3d8_resource{0x7b,0xbb,0x36,0x1b,0xb7,0x09,0x0a,0x41,0xb4,0x45,0x7d,0x14,0x30,0xd7,0xb3,0x3f}; // {1B36BB7B-09B7-410A-B445-7D1430D7B33F}
constexpr Guid iid_d3d8_vertex_buffer{0xc7,0xea,0xee,0x8a,0xf9,0x05,0xd4,0x44,0xb5,0x91,0x00,0x0b,0x0d,0xf1,0xcb,0x95}; // {8AEEEAC7-05F9-44D4-B591-000B0DF1CB95}
constexpr Guid iid_d3d8_volume{0xf5,0x49,0x73,0xbd,0xf1,0x14,0xe4,0x42,0x9c,0x79,0x97,0x23,0x80,0xdb,0x40,0xc0}; // {BD7349F5-14F1-42E4-9C79-972380DB40C0}
constexpr Guid iid_d3d8_swap_chain{0x8b,0x08,0x8c,0x92,0xb9,0x76,0x6b,0x4c,0xa5,0x36,0xa5,0x90,0x85,0x38,0x76,0xcd}; // {928C088B-76B9-4C6B-A536-A590853876CD}
constexpr Guid iid_d3d8_surface{0xca,0xeb,0x6e,0xb9,0x26,0xb3,0xa5,0x4e,0x88,0x2f,0x2f,0xf5,0xba,0xe0,0x21,0xdd}; // {B96EEBCA-B326-4EA5-882F-2FF5BAE021DD}
constexpr Guid iid_d3d8_index_buffer{0x9a,0x9c,0x68,0x0e,0x3d,0x05,0xa0,0x44,0x9d,0x92,0xdb,0x0e,0x3d,0x75,0x0f,0x86}; // {0E689C9A-053D-44A0-9D92-DB0E3D750F86}
constexpr Guid iid_d3d8_base_texture{0xfa,0x1c,0x21,0xb4,0xb9,0x51,0x9f,0x4a,0xab,0x78,0xdb,0x99,0xb2,0xbb,0x67,0x8e}; // {B4211CFA-51B9-4A9F-AB78-DB99B2BB678E}
constexpr Guid iid_d3d8_texture{0x75,0xd5,0xcd,0xe4,0x66,0x28,0x01,0x4f,0xb1,0x2e,0x7e,0xec,0xe1,0xec,0x93,0x58}; // {E4CDD575-2866-4F01-B12E-7EECE1EC9358}
constexpr Guid iid_d3d8_cube_texture{0x68,0xb9,0xe5,0x3e,0xca,0x2a,0x34,0x4c,0x8b,0xb5,0x7e,0x0c,0x3d,0x19,0xb7,0x50}; // {3EE5B968-2ACA-4C34-8BB5-7E0C3D19B750}
constexpr Guid iid_d3d8_volume_texture{0xfa,0xaa,0x8a,0x4b,0x0f,0x14,0xba,0x42,0x91,0x31,0x59,0x7e,0xaf,0xaa,0x2e,0xad}; // {4B8AAAFA-140F-42BA-9131-597EAFAA2EAD}
constexpr WindowsServiceDescriptor d3d8_factory_methods[]{
    {"internal-d3d9","Factory.QueryInterface",3},{"internal-d3d9","Factory.AddRef",1},{"internal-d3d9","Factory.Release",1},{"internal-d3d9","Factory.RegisterSoftwareDevice",2},{"internal-d3d9","Factory.GetAdapterCount",1},
    {"internal-d3d9","D3D8Factory.GetAdapterIdentifier",4},{"internal-d3d9","D3D8Factory.GetAdapterModeCount",2},{"internal-d3d9","D3D8Factory.EnumAdapterModes",4},{"internal-d3d9","Factory.GetAdapterDisplayMode",3},{"internal-d3d9","Factory.CheckDeviceType",6},
    {"internal-d3d9","Factory.CheckDeviceFormat",7},{"internal-d3d9","D3D8Factory.CheckDeviceMultiSampleType",6},{"internal-d3d9","Factory.CheckDepthStencilMatch",6},{"internal-d3d9","D3D8Factory.GetDeviceCaps",4},{"internal-d3d9","Factory.GetAdapterMonitor",2},
    {"internal-d3d9","D3D8Factory.CreateDevice",7}
};
constexpr WindowsServiceDescriptor d3d8_device_methods[]{
    {"internal-d3d9","Device.QueryInterface",3},{"internal-d3d9","Device.AddRef",1},{"internal-d3d9","Device.Release",1},{"internal-d3d9","Device.TestCooperativeLevel",1},{"internal-d3d9","Device.GetAvailableTextureMem",1},
    {"internal-d3d9","D3D8Device.ResourceManagerDiscardBytes",2},{"internal-d3d9","Device.GetDirect3D",2},{"internal-d3d9","D3D8Device.GetDeviceCaps",2},{"internal-d3d9","D3D8Device.GetDisplayMode",2},{"internal-d3d9","Device.GetCreationParameters",2},
    {"internal-d3d9","Device.SetCursorProperties",4},{"internal-d3d9","Device.SetCursorPosition",4},{"internal-d3d9","Device.ShowCursor",2},{"internal-d3d9","D3D8Device.CreateAdditionalSwapChain",3},{"internal-d3d9","D3D8Device.Reset",2},
    {"internal-d3d9","Device.Present",5},{"internal-d3d9","D3D8Device.GetBackBuffer",4},{"internal-d3d9","D3D8Device.GetRasterStatus",2},{"internal-d3d9","D3D8Device.SetGammaRamp",3},{"internal-d3d9","D3D8Device.GetGammaRamp",2},
    {"internal-d3d9","D3D8Device.CreateTexture",8},{"internal-d3d9","D3D8Device.CreateVolumeTexture",9},{"internal-d3d9","D3D8Device.CreateCubeTexture",7},{"internal-d3d9","D3D8Device.CreateVertexBuffer",6},{"internal-d3d9","D3D8Device.CreateIndexBuffer",6},
    {"internal-d3d9","D3D8Device.CreateRenderTarget",7},{"internal-d3d9","D3D8Device.CreateDepthStencilSurface",6},{"internal-d3d9","D3D8Device.CreateImageSurface",5},{"internal-d3d9","D3D8Device.CopyRects",6},{"internal-d3d9","Device.UpdateTexture",3},
    {"internal-d3d9","D3D8Device.GetFrontBuffer",2},{"internal-d3d9","D3D8Device.SetRenderTarget",3},{"internal-d3d9","D3D8Device.GetRenderTarget",2},{"internal-d3d9","Device.GetDepthStencilSurface",2},{"internal-d3d9","Device.BeginScene",1},
    {"internal-d3d9","Device.EndScene",1},{"internal-d3d9","Device.Clear",7},{"internal-d3d9","Device.SetTransform",3},{"internal-d3d9","Device.GetTransform",3},{"internal-d3d9","Device.MultiplyTransform",3},
    {"internal-d3d9","Device.SetViewport",2},{"internal-d3d9","Device.GetViewport",2},{"internal-d3d9","Device.SetMaterial",2},{"internal-d3d9","Device.GetMaterial",2},{"internal-d3d9","Device.SetLight",3},
    {"internal-d3d9","Device.GetLight",3},{"internal-d3d9","Device.LightEnable",3},{"internal-d3d9","Device.GetLightEnable",3},{"internal-d3d9","Device.SetClipPlane",3},{"internal-d3d9","Device.GetClipPlane",3},
    {"internal-d3d9","Device.SetRenderState",3},{"internal-d3d9","Device.GetRenderState",3},{"internal-d3d9","Device.BeginStateBlock",1},{"internal-d3d9","D3D8Device.EndStateBlock",2},{"internal-d3d9","D3D8Device.ApplyStateBlock",2},
    {"internal-d3d9","D3D8Device.CaptureStateBlock",2},{"internal-d3d9","D3D8Device.DeleteStateBlock",2},{"internal-d3d9","D3D8Device.CreateStateBlock",3},{"internal-d3d9","Device.SetClipStatus",2},{"internal-d3d9","Device.GetClipStatus",2},
    {"internal-d3d9","Device.GetTexture",3},{"internal-d3d9","Device.SetTexture",3},{"internal-d3d9","Device.GetTextureStageState",4},{"internal-d3d9","Device.SetTextureStageState",4},{"internal-d3d9","Device.ValidateDevice",2},
    {"internal-d3d9","D3D8Device.GetInfo",4},{"internal-d3d9","Device.SetPaletteEntries",3},{"internal-d3d9","Device.GetPaletteEntries",3},{"internal-d3d9","Device.SetCurrentTexturePalette",2},{"internal-d3d9","Device.GetCurrentTexturePalette",2},
    {"internal-d3d9","Device.DrawPrimitive",4},{"internal-d3d9","D3D8Device.DrawIndexedPrimitive",6},{"internal-d3d9","Device.DrawPrimitiveUP",5},{"internal-d3d9","Device.DrawIndexedPrimitiveUP",9},{"internal-d3d9","D3D8Device.ProcessVertices",6},
    {"internal-d3d9","D3D8Device.CreateVertexShader",5},{"internal-d3d9","D3D8Device.SetVertexShader",2},{"internal-d3d9","D3D8Device.GetVertexShader",2},{"internal-d3d9","D3D8Device.DeleteVertexShader",2},{"internal-d3d9","Device.SetVertexShaderConstantF",4},
    {"internal-d3d9","Device.GetVertexShaderConstantF",4},{"internal-d3d9","D3D8Device.GetVertexShaderDeclaration",4},{"internal-d3d9","D3D8Device.GetVertexShaderFunction",4},{"internal-d3d9","D3D8Device.SetStreamSource",4},{"internal-d3d9","D3D8Device.GetStreamSource",4},
    {"internal-d3d9","D3D8Device.SetIndices",3},{"internal-d3d9","D3D8Device.GetIndices",3},{"internal-d3d9","D3D8Device.CreatePixelShader",3},{"internal-d3d9","D3D8Device.SetPixelShader",2},{"internal-d3d9","D3D8Device.GetPixelShader",2},
    {"internal-d3d9","D3D8Device.DeletePixelShader",2},{"internal-d3d9","Device.SetPixelShaderConstantF",4},{"internal-d3d9","Device.GetPixelShaderConstantF",4},{"internal-d3d9","D3D8Device.GetPixelShaderFunction",4},{"internal-d3d9","Device.DrawRectPatch",4},
    {"internal-d3d9","Device.DrawTriPatch",4},{"internal-d3d9","Device.DeletePatch",2}
};
constexpr WindowsServiceDescriptor d3d8_swap_chain_methods[]{
    {"internal-d3d9","SwapChain.QueryInterface",3},{"internal-d3d9","SwapChain.AddRef",1},{"internal-d3d9","SwapChain.Release",1},{"internal-d3d9","D3D8SwapChain.Present",5},{"internal-d3d9","SwapChain.GetBackBuffer",4}
};
constexpr WindowsServiceDescriptor d3d8_surface_methods[]{
    {"internal-d3d9","Surface.QueryInterface",3},{"internal-d3d9","Surface.AddRef",1},{"internal-d3d9","Surface.Release",1},{"internal-d3d9","Surface.GetDevice",2},{"internal-d3d9","Surface.SetPrivateData",5},
    {"internal-d3d9","Surface.GetPrivateData",4},{"internal-d3d9","Surface.FreePrivateData",2},{"internal-d3d9","Surface.GetContainer",3},{"internal-d3d9","D3D8Surface.GetDesc",2},{"internal-d3d9","Surface.LockRect",4},
    {"internal-d3d9","Surface.UnlockRect",1}
};
constexpr WindowsServiceDescriptor d3d8_volume_methods[]{
    {"internal-d3d9","Volume.QueryInterface",3},{"internal-d3d9","Volume.AddRef",1},{"internal-d3d9","Volume.Release",1},{"internal-d3d9","Volume.GetDevice",2},{"internal-d3d9","Volume.SetPrivateData",5},
    {"internal-d3d9","Volume.GetPrivateData",4},{"internal-d3d9","Volume.FreePrivateData",2},{"internal-d3d9","Volume.GetContainer",3},{"internal-d3d9","D3D8Volume.GetDesc",2},{"internal-d3d9","Volume.LockBox",4},
    {"internal-d3d9","Volume.UnlockBox",1}
};
constexpr WindowsServiceDescriptor d3d8_texture_methods[]{
    {"internal-d3d9","Texture.QueryInterface",3},{"internal-d3d9","Texture.AddRef",1},{"internal-d3d9","Texture.Release",1},{"internal-d3d9","Texture.GetDevice",2},{"internal-d3d9","Texture.SetPrivateData",5},
    {"internal-d3d9","Texture.GetPrivateData",4},{"internal-d3d9","Texture.FreePrivateData",2},{"internal-d3d9","Texture.SetPriority",2},{"internal-d3d9","Texture.GetPriority",1},{"internal-d3d9","Texture.PreLoad",1},
    {"internal-d3d9","Texture.GetType",1},{"internal-d3d9","Texture.SetLOD",2},{"internal-d3d9","Texture.GetLOD",1},{"internal-d3d9","Texture.GetLevelCount",1},{"internal-d3d9","D3D8Texture.GetLevelDesc",3},
    {"internal-d3d9","Texture.GetSurfaceLevel",3},{"internal-d3d9","Texture.LockRect",5},{"internal-d3d9","Texture.UnlockRect",2},{"internal-d3d9","Texture.AddDirtyRect",2}
};
constexpr WindowsServiceDescriptor d3d8_cube_texture_methods[]{
    {"internal-d3d9","CubeTexture.QueryInterface",3},{"internal-d3d9","CubeTexture.AddRef",1},{"internal-d3d9","CubeTexture.Release",1},{"internal-d3d9","CubeTexture.GetDevice",2},{"internal-d3d9","CubeTexture.SetPrivateData",5},
    {"internal-d3d9","CubeTexture.GetPrivateData",4},{"internal-d3d9","CubeTexture.FreePrivateData",2},{"internal-d3d9","CubeTexture.SetPriority",2},{"internal-d3d9","CubeTexture.GetPriority",1},{"internal-d3d9","CubeTexture.PreLoad",1},
    {"internal-d3d9","CubeTexture.GetType",1},{"internal-d3d9","CubeTexture.SetLOD",2},{"internal-d3d9","CubeTexture.GetLOD",1},{"internal-d3d9","CubeTexture.GetLevelCount",1},{"internal-d3d9","D3D8CubeTexture.GetLevelDesc",3},
    {"internal-d3d9","CubeTexture.GetCubeMapSurface",4},{"internal-d3d9","CubeTexture.LockRect",6},{"internal-d3d9","CubeTexture.UnlockRect",3},{"internal-d3d9","CubeTexture.AddDirtyRect",3}
};
constexpr WindowsServiceDescriptor d3d8_volume_texture_methods[]{
    {"internal-d3d9","VolumeTexture.QueryInterface",3},{"internal-d3d9","VolumeTexture.AddRef",1},{"internal-d3d9","VolumeTexture.Release",1},{"internal-d3d9","VolumeTexture.GetDevice",2},{"internal-d3d9","VolumeTexture.SetPrivateData",5},
    {"internal-d3d9","VolumeTexture.GetPrivateData",4},{"internal-d3d9","VolumeTexture.FreePrivateData",2},{"internal-d3d9","VolumeTexture.SetPriority",2},{"internal-d3d9","VolumeTexture.GetPriority",1},{"internal-d3d9","VolumeTexture.PreLoad",1},
    {"internal-d3d9","VolumeTexture.GetType",1},{"internal-d3d9","VolumeTexture.SetLOD",2},{"internal-d3d9","VolumeTexture.GetLOD",1},{"internal-d3d9","VolumeTexture.GetLevelCount",1},{"internal-d3d9","D3D8VolumeTexture.GetLevelDesc",3},
    {"internal-d3d9","VolumeTexture.GetVolumeLevel",3},{"internal-d3d9","VolumeTexture.LockBox",5},{"internal-d3d9","VolumeTexture.UnlockBox",2},{"internal-d3d9","VolumeTexture.AddDirtyBox",2}
};
constexpr WindowsServiceDescriptor d3d8_vertex_buffer_methods[]{
    {"internal-d3d9","VertexBuffer.QueryInterface",3},{"internal-d3d9","VertexBuffer.AddRef",1},{"internal-d3d9","VertexBuffer.Release",1},{"internal-d3d9","VertexBuffer.GetDevice",2},{"internal-d3d9","VertexBuffer.SetPrivateData",5},
    {"internal-d3d9","VertexBuffer.GetPrivateData",4},{"internal-d3d9","VertexBuffer.FreePrivateData",2},{"internal-d3d9","VertexBuffer.SetPriority",2},{"internal-d3d9","VertexBuffer.GetPriority",1},{"internal-d3d9","VertexBuffer.PreLoad",1},
    {"internal-d3d9","VertexBuffer.GetType",1},{"internal-d3d9","VertexBuffer.Lock",5},{"internal-d3d9","VertexBuffer.Unlock",1},{"internal-d3d9","VertexBuffer.GetDesc",2}
};
constexpr WindowsServiceDescriptor d3d8_index_buffer_methods[]{
    {"internal-d3d9","IndexBuffer.QueryInterface",3},{"internal-d3d9","IndexBuffer.AddRef",1},{"internal-d3d9","IndexBuffer.Release",1},{"internal-d3d9","IndexBuffer.GetDevice",2},{"internal-d3d9","IndexBuffer.SetPrivateData",5},
    {"internal-d3d9","IndexBuffer.GetPrivateData",4},{"internal-d3d9","IndexBuffer.FreePrivateData",2},{"internal-d3d9","IndexBuffer.SetPriority",2},{"internal-d3d9","IndexBuffer.GetPriority",1},{"internal-d3d9","IndexBuffer.PreLoad",1},
    {"internal-d3d9","IndexBuffer.GetType",1},{"internal-d3d9","IndexBuffer.Lock",5},{"internal-d3d9","IndexBuffer.Unlock",1},{"internal-d3d9","IndexBuffer.GetDesc",2}
};
std::span<const WindowsServiceDescriptor> d3d8_methods(Kind kind){switch(kind){
    case Kind::Factory:return d3d8_factory_methods;
    case Kind::Device:return d3d8_device_methods;
    case Kind::SwapChain:return d3d8_swap_chain_methods;
    case Kind::Surface:return d3d8_surface_methods;
    case Kind::Volume:return d3d8_volume_methods;
    case Kind::Texture:return d3d8_texture_methods;
    case Kind::CubeTexture:return d3d8_cube_texture_methods;
    case Kind::VolumeTexture:return d3d8_volume_texture_methods;
    case Kind::VertexBuffer:return d3d8_vertex_buffer_methods;
    case Kind::IndexBuffer:return d3d8_index_buffer_methods;
    default:return {};}}
// IDirect3DSurface8／IDirect3DVolume8 直接繼承 IUnknown（不是 IDirect3DResource8）。
bool d3d8_supports(Kind kind,const Guid& requested){
    if(requested==unknown)return true;
    const bool texture_base=requested==iid_d3d8_base_texture || requested==iid_d3d8_resource;
    switch(kind){
    case Kind::Factory:return requested==iid_d3d8_factory;
    case Kind::Device:return requested==iid_d3d8_device;
    case Kind::SwapChain:return requested==iid_d3d8_swap_chain;
    case Kind::Surface:return requested==iid_d3d8_surface;
    case Kind::Volume:return requested==iid_d3d8_volume;
    case Kind::Texture:return texture_base || requested==iid_d3d8_texture;
    case Kind::CubeTexture:return texture_base || requested==iid_d3d8_cube_texture;
    case Kind::VolumeTexture:return texture_base || requested==iid_d3d8_volume_texture;
    case Kind::VertexBuffer:return requested==iid_d3d8_resource || requested==iid_d3d8_vertex_buffer;
    case Kind::IndexBuffer:return requested==iid_d3d8_resource || requested==iid_d3d8_index_buffer;
    default:return false;
    }
}
// D3D8 的 D3DTSS_ADDRESSU～MAXANISOTROPY 與 ADDRESSW 在 D3D9 移到取樣器狀態：回傳對應的 D3DSAMP_*（0 表示不是取樣器類狀態）。
constexpr unsigned d3d8_sampler_state(unsigned type){
    switch(type){case 13:return 1;case 14:return 2;case 25:return 3;case 15:return 4;case 16:return 5;case 17:return 6;case 18:return 7;case 19:return 8;case 20:return 9;case 21:return 10;default:return 0;}
}
// D3D8 的 SetTextureStageState 不檢查值，D3D9 取樣器只收合法範圍：定址不合法時用 WRAP，放大／縮小過濾的 NONE 換成 POINT、
// FLATCUBIC／GAUSSIANCUBIC 換成 LINEAR，mip 過濾上限 LINEAR，非有限的 LOD 偏移視為 0，非等向上限夾在 1～16。
std::uint32_t d3d8_sampler_value(unsigned key,std::uint32_t input){
    switch(key){
    case 1:case 2:case 3:return input>=1 && input<=5?input:1U;
    case 5:case 6:return input==0?1U:input<=3?input:2U;
    case 7:return input<=2?input:2U;
    case 8:return std::isfinite(real(input))?input:0U;
    case 10:return std::clamp<std::uint32_t>(input,1,16);
    default:return input;
    }
}
// D3D8 專屬的 render state：LINEPATTERN、ZVISIBLE、EDGEANTIALIAS、ZBIAS、SOFTWAREVERTEXPROCESSING、PATCHSEGMENTS。
constexpr bool d3d8_render_state(unsigned key){return key==10 || key==30 || key==40 || key==47 || key==153 || key==164;}
// D3DVSDE_* 輸入暫存器對應的 D3DDECLUSAGE 與用途索引（POSITION、BLENDWEIGHT、BLENDINDICES、NORMAL、PSIZE、DIFFUSE＝COLOR0、
// SPECULAR＝COLOR1、TEXCOORD0～7、POSITION2＝POSITION1、NORMAL2＝NORMAL1）；一對一，可程式化著色器另以同一語意插入 dcl。
constexpr std::array<std::uint8_t,2> d3d8_register_usage(unsigned reg){
    if(reg>=7 && reg<=14)return {5,static_cast<std::uint8_t>(reg-7)};
    switch(reg){case 0:return {0,0};case 1:return {1,0};case 2:return {2,0};case 3:return {3,0};case 4:return {4,0};case 5:return {10,0};case 6:return {10,1};case 15:return {0,1};default:return {3,1};}
}
// D3D8 著色器與狀態區塊是 DWORD handle：handle 持有內部 D3D9 物件的一個綁定（不持有裝置引用，與 D3D8 相同；裝置銷毀時一併放開）。
// 頂點著色器 handle 一律為奇數，與 D3DFVF（位元 0 保留為 0）區分。
struct D3D8VertexShader {
    std::uint64_t declaration{},shader{};
    std::vector<std::uint32_t> declaration_tokens,function_tokens;
    std::vector<std::pair<unsigned,std::vector<std::uint8_t>>> constants; // D3DVSD_CONST：設定著色器時載入的常數（起始暫存器、資料）
};
struct D3D8PixelShader {std::uint64_t shader{};std::vector<std::uint32_t> function_tokens;};
struct D3D8Device {
    std::map<std::uint32_t,D3D8VertexShader> vertex_shaders;
    std::map<std::uint32_t,D3D8PixelShader> pixel_shaders;
    std::map<std::uint32_t,std::uint64_t> state_blocks;
    std::uint32_t next_vertex{0x10001},next_pixel{1},next_block{1};
    // SetIndices 的 BaseVertexIndex 屬於裝置狀態，存在 Object::legacy8_base_vertex（錄製副本與狀態區塊各自保存）。
};
// D3D8 方法在合成的客體呼叫框架上執行 D3D9 方法（d3d8_methods.inc 的 call9）：巢狀呼叫期間指向外層呼叫的私有資料回呼清單，
// 巢狀呼叫的回呼併入外層收尾，不在合成框架上啟動。
thread_local std::vector<GuestCallback>* d3d9_nested_sink=nullptr;
