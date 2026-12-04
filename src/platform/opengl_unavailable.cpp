#include "../services/adapter_multisampling.hpp"
#include "../services/adapter_clock.hpp"
#include "x64arm/windows_opengl.hpp"
#include "x64arm/kmt_command_context.hpp"
#include <stdexcept>
namespace x64arm {
KmtCommandContext make_kmt_command_context(std::size_t){return {};}
KmtCommandContext make_kmt_fence_storage(std::size_t){return {};}
std::optional<bool> kmt_queue_event_support(){return std::nullopt;}
std::shared_ptr<void> make_kmt_resident_buffers(std::span<const KmtPageRange>,std::shared_ptr<const void>){return {};}
KmtQueuePacket enqueue_kmt_barrier(std::span<const std::shared_ptr<void>>,bool,std::span<const int>){return {};}
std::optional<KmtFenceLogDetails> kmt_fence_log_details(const std::shared_ptr<void>&){return {};}
bool kmt_fence_log_enabled(const std::shared_ptr<void>&){return false;}
KmtQueuePacket enqueue_kmt_fence_barrier(std::span<const std::shared_ptr<void>>,bool,std::span<const int>,bool,std::span<const KmtFenceLogPoint>){return {};}
void mark_kmt_fence_log(const KmtQueuePacket&,bool) noexcept {}
std::optional<AdapterClockCalibration> adapter_clock_calibration(){return std::nullopt;}
std::optional<std::uint32_t> adapter_multisample_mask(std::uint32_t){return std::nullopt;}
std::shared_ptr<NativeOpenGlContext> make_metal_opengl(void*,std::uint32_t,std::uint32_t){throw std::runtime_error("此平台未提供 Metal 後端");}
std::optional<std::pair<std::string,std::string>> metal_opengl_identity(){return std::nullopt;}
std::shared_ptr<NativeOpenGlContext> make_native_opengl(void*,std::uint32_t,std::uint32_t){throw std::runtime_error("此平台未提供硬體 OpenGL 後端");}
}
