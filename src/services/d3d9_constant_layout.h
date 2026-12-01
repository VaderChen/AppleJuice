#pragma once
/* COM 指標槽固定保留 8 bytes，兩種客體 ABI 共用常數資料。 */
#define D9_CONSTANT_FLAGS 8
#define D9_CONSTANT_HOST 16
/* 多執行緒裝置（旗標位元 2）的客體端寫入鎖與寫入序號：寫入者之間以鎖互斥，寫入前後各遞增序號；宿主讀取以序號核對取得一致的快照。
   位於宿主入口表（12 個 × 8 bytes，到 112）之後、常數資料（128）之前。 */
#define D9_CONSTANT_LOCK 112
#define D9_CONSTANT_SEQUENCE 116
/* 六組常數（階段×3＋種類）各一個位元組的「上次宿主取用後寫過」旗標：寫入者在資料寫完後設 1，宿主繪製時先清 0 再讀資料；
   旗標為 0 的組別沿用上次繪製的內容，不必每次繪製重讀比對 8 KiB。位於序號（116～119）之後、常數資料之前。 */
#define D9_CONSTANT_DIRTY 120
#define D9_CONSTANT_DATA 128
#define D9_CONSTANT_BYTES 8320
/* render／sampler 狀態的客體端鏡像：宿主每次經完整路徑寫入狀態後更新鏡像值並設有效位元組；客體的 SetRenderState／SetSamplerState
   先比對鏡像，相同值直接回 D3D_OK，不進服務。重設裝置與套用狀態區塊時宿主把有效位元組全部清 0；錄製狀態區塊（旗標位元 0）時客體一律回宿主。
   依序為宿主入口（SetRenderState、SetSamplerState 各 8 bytes）、render 值（256×4）與有效位元組（256）、sampler 值（20 槽×32×4）與有效位元組（640）。 */
#define D9_MIRROR_HOST (D9_CONSTANT_DATA+D9_CONSTANT_BYTES)
#define D9_MIRROR_RENDER (D9_MIRROR_HOST+16)
#define D9_MIRROR_RENDER_VALID (D9_MIRROR_RENDER+1024)
#define D9_MIRROR_SAMPLER (D9_MIRROR_RENDER_VALID+256)
#define D9_MIRROR_SAMPLER_VALID (D9_MIRROR_SAMPLER+2560)
#define D9_CONSTANT_DEVICE_BYTES (D9_MIRROR_SAMPLER_VALID+640)
static inline unsigned d9_constant_limit(unsigned stage,unsigned kind){return kind?16U:stage?224U:256U;}
static inline unsigned d9_constant_stride(unsigned kind){return kind==2?4U:16U;}
static inline unsigned d9_constant_offset(unsigned stage,unsigned kind){
    return stage?(kind==0?4416U:kind==1?8000U:8256U):(kind==0?0U:kind==1?4096U:4352U);
}
