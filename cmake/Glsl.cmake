# 固定 Khronos 來源，離線建置 GLSL → SPIR-V → MSL；不依賴宿主 Vulkan SDK。
set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_PCH OFF CACHE BOOL "" FORCE)
set(ENABLE_SPIRV ON CACHE BOOL "" FORCE)
FetchContent_Declare(glslang
  URL "${PROJECT_SOURCE_DIR}/third_party/glslang-e1b562a.tar.gz"
  URL_HASH SHA256=907174a24713c6202c146f164bf81783f1fbc79c8cb821a30f18f159eb980312
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(glslang)
include("${PROJECT_SOURCE_DIR}/cmake/GlslangDrawParameters.cmake")
set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_CPP OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_REFLECT OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_UTIL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(spirv_cross
  URL "${PROJECT_SOURCE_DIR}/third_party/spirv-cross-7affe74.tar.gz"
  URL_HASH SHA256=3d54721c7db5cf955c6b5f01be2702ea1154c86d5ef322685a3738788a093b3e
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(spirv_cross)
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossVertexVaryings.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossCompositeVaryings.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossWorkgroupZeroInit.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossPatchAccess.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossCullDistance.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossTessellationLink.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossConstantDescriptors.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossSubgroupTemporaries.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossObjectShaders.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossAtomic64.cmake")
include("${PROJECT_SOURCE_DIR}/cmake/SpirvCrossSparseFeedback.cmake")
