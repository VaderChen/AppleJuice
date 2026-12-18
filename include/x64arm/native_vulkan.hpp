#pragma once
#include <cstdint>
#include <memory>

namespace x64arm {
struct VulkanWindow {void* view{};std::uint32_t width{},height{};};
// 持有視窗呈現層的生命週期；Vulkan surface 必須先銷毀，再釋放這個擁有者。
class NativeVulkanSurface {
public:
    virtual ~NativeVulkanSurface()=default;
    virtual void* layer()const=0;
    virtual void resize(std::uint32_t,std::uint32_t)=0;
};
std::shared_ptr<NativeVulkanSurface> make_native_vulkan_surface(const VulkanWindow&);
// MoltenVK 交給 Metal 的著色器來源中，NoContraction 輔助函式以 optnone 產生（不能內嵌，每個乘加都是函式呼叫）。
// 載入宿主 Vulkan 後呼叫一次：之後編譯的來源改用內嵌、關閉融合的等價版本。X64ARM_VULKAN_PRECISE_INLINE=0 關閉。
void install_native_vulkan_shader_helpers();
}
