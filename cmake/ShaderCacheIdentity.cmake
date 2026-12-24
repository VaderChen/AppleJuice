# 繪製排程與資源配置不會改變著色器。新增轉譯步驟、格式或相依套件時，
# 須列入版本計算，並以測試確認純繪製變更仍可共用快取。
function(x64arm_shader_cache_revision root result)
  file(GLOB shader_cache_patches CONFIGURE_DEPENDS
      "${root}/cmake/Hlslcc*.cmake" "${root}/cmake/Vkd3d*.cmake"
      "${root}/cmake/Spirv*.cmake" "${root}/cmake/Glsl*.cmake")
  list(APPEND shader_cache_patches cmake/Dependencies.cmake cmake/Metal.cmake cmake/ShaderCacheIdentity.cmake)
  set(shader_cache_sources src/services/d3d12_shader.cpp src/services/shader_memory_cache.cpp
      src/services/shader_memory_cache.hpp include/x64arm/windows_graphics.hpp
      src/platform/macos/metal_shader_translation.inc src/platform/macos/metal_programmable_types.inc
      src/platform/macos/metal_buffer_views.inc src/platform/macos/metal_structured_read.inc
      src/platform/macos/metal_texture1d.inc src/platform/macos/metal_buffer_view_prefix.inc
      src/platform/macos/metal_loop_compaction.inc src/platform/macos/metal_geometry.inc
      src/platform/macos/metal_dxil_geometry.inc src/platform/macos/metal_point_geometry.inc
      src/platform/macos/metal_shader_cache.inc ${shader_cache_patches})
  # 轉譯程式引入的本地標頭（spirv_buffer_bounds.hpp 等 SPIR-V pass）同樣決定翻譯結果：從 d3d12_shader.cpp 起依 #include "…" 遞迴列入。
  # 原本只列上面的檔案，只改 pass 標頭時快取版本不變，舊版 pass 的翻譯被後續引擎沿用。
  set(shader_cache_pending src/services/d3d12_shader.cpp)
  while(shader_cache_pending)
    list(POP_FRONT shader_cache_pending shader_cache_file)
    file(STRINGS "${root}/${shader_cache_file}" shader_cache_includes REGEX "^#include \"[^\"]+\"")
    get_filename_component(shader_cache_folder "${shader_cache_file}" DIRECTORY)
    foreach(shader_cache_line IN LISTS shader_cache_includes)
      string(REGEX REPLACE "^#include \"([^\"]+)\".*" "\\1" shader_cache_header "${shader_cache_line}")
      foreach(shader_cache_candidate "${shader_cache_folder}/${shader_cache_header}" "include/${shader_cache_header}" "src/services/${shader_cache_header}")
        if(EXISTS "${root}/${shader_cache_candidate}")
          if(NOT shader_cache_candidate IN_LIST shader_cache_sources)
            list(APPEND shader_cache_sources "${shader_cache_candidate}")
            list(APPEND shader_cache_pending "${shader_cache_candidate}")
          endif()
          break()
        endif()
      endforeach()
    endforeach()
  endwhile()
  set(shader_cache_identity "${CMAKE_CXX_COMPILER_ID};${CMAKE_CXX_COMPILER_VERSION};${CMAKE_BUILD_TYPE};${CMAKE_CXX_FLAGS};${CMAKE_CXX_FLAGS_RELEASE}")
  foreach(shader_cache_source IN LISTS shader_cache_sources)
    if(NOT IS_ABSOLUTE "${shader_cache_source}")
      set(shader_cache_source "${root}/${shader_cache_source}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${shader_cache_source}")
    file(SHA256 "${shader_cache_source}" shader_cache_digest)
    string(APPEND shader_cache_identity "${shader_cache_digest}")
  endforeach()
  string(SHA256 shader_cache_revision "${shader_cache_identity}")
  set(${result} "${shader_cache_revision}" PARENT_SCOPE)
endfunction()
