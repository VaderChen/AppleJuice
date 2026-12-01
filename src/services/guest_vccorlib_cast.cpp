// 使用客體既有的 MSVC RTTI。純 COM 的虛擬表可沒有 C++ 類別資訊。
extern "C" __declspec(dllimport) void *__cdecl __RTDynamicCast(void *, long, const void *, const void *, int);
namespace std { class __non_rtti_object {}; }
class __non_rtti_object {};

extern "C" int cx_projected_cast(void *object, const void *base, const void *target) {
    try {
        return __RTDynamicCast(object, 0, base, target, 0) != nullptr;
    } catch (const std::__non_rtti_object &) {
        return 0;
    } catch (const __non_rtti_object &) {
        return 0;
    }
}
