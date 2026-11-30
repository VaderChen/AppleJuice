# 固定 Microsoft UVAtlas 版本，沿用共用 DirectXMath／Headers；不啟用 OpenMP。
FetchContent_Declare(uvatlas
  URL "${PROJECT_SOURCE_DIR}/third_party/uvatlas-3a7eaed.tar.gz"
  URL_HASH SHA256=ce1fd047e7c2fe6a1eab703a5dd5b4803feb9d28b8a9b29a08a2848c19e5bc01
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE SOURCE_SUBDIR x64arm-do-not-add)
FetchContent_MakeAvailable(uvatlas)
# libc++ 不允許在 Edge／Vertex／Face 完整定義前實例化 vector 索引；僅延後方法定義。
set(X64ARM_UVATLAS_TYPES "${uvatlas_SOURCE_DIR}/UVAtlas/geodesics/datatypes.h")
file(READ "${X64ARM_UVATLAS_TYPES}" X64ARM_UVATLAS_TYPES_TEXT)
if(NOT X64ARM_UVATLAS_TYPES_TEXT MATCHES "x64arm: complete geodesic types")
  string(REPLACE "\r\n" "\n" X64ARM_UVATLAS_TYPES_TEXT "${X64ARM_UVATLAS_TYPES_TEXT}")
  set(X64ARM_UVATLAS_LATE_DEFINITIONS "\n// x64arm: complete geodesic types\nnamespace GeodesicDist {\n")
  foreach(method SetEdgeIdx SetPseuSrcVertexIdx SetMarkFromEdgeVertexIdx SetFaceIdxPropagatedFrom)
    string(REGEX MATCH "void ${method}\\([^)]*\\)[ \n]*\\{[^}]*\\}" body "${X64ARM_UVATLAS_TYPES_TEXT}")
    if(NOT body)
      message(FATAL_ERROR "UVAtlas 完整型別修補找不到 ${method}")
    endif()
    string(REGEX REPLACE "[ \n]*\\{[^}]*\\}" ";" declaration "${body}")
    string(REPLACE "${body}" "${declaration}" X64ARM_UVATLAS_TYPES_TEXT "${X64ARM_UVATLAS_TYPES_TEXT}")
    string(REPLACE "void ${method}" "inline void EdgeWindow::${method}" definition "${body}")
    string(APPEND X64ARM_UVATLAS_LATE_DEFINITIONS "${definition}\n")
  endforeach()
  string(APPEND X64ARM_UVATLAS_TYPES_TEXT "${X64ARM_UVATLAS_LATE_DEFINITIONS}}\n")
  file(WRITE "${X64ARM_UVATLAS_TYPES}" "${X64ARM_UVATLAS_TYPES_TEXT}")
endif()
# UVAtlasPartitionInt 遇到圖塊數上限時，將演算法算出的數量與伸展率傳回 D3DX 呼叫端。
set(X64ARM_UVATLAS_WRAPPER "${uvatlas_SOURCE_DIR}/UVAtlas/isochart/UVAtlas.cpp")
file(READ "${X64ARM_UVATLAS_WRAPPER}" wrapper)
if(NOT wrapper MATCHES "x64arm: partition chart limit")
  set(anchor "            falseEdgeAdjacency,\n            options);\n        if (FAILED(hr))\n            return hr;")
  string(FIND "${wrapper}" "${anchor}" location)
  if(location LESS 0)
    message(FATAL_ERROR "UVAtlas 找不到圖塊數上限的錯誤回傳位置")
  endif()
  string(REPLACE "            return hr;" [=[        {
            // x64arm: partition chart limit
            if (maxChartNumber && numCharts > maxChartNumber)
            {
                if (numChartsOut) *numChartsOut = numCharts;
                if (maxStretchOut) *maxStretchOut = maxChartingStretch;
            }
            return hr;
        }]=] replacement "${anchor}")
  string(REPLACE "${anchor}" "${replacement}" wrapper "${wrapper}")
  file(WRITE "${X64ARM_UVATLAS_WRAPPER}" "${wrapper}")
endif()
# IMT 取樣依每點的分量數定址，使用有向雙倍面積求梯度，最後輸出面積加權的平均。
function(x64arm_fix_uvatlas_signal path)
  file(READ "${path}" source)
  set(before
    "double dTotalIMT[3]\;"
    "pfSignalBase.get() + pCurrFace->dwVertIdx[jj],"
    "double((*pfIMTArray)[ii]) / d3dArea"
    ") / f2D\;")
  set(after
    "double dTotalIMT[3]{}\;"
    "pfSignalBase.get() + pCurrFace->dwVertIdx[jj] * dwSignalDimension,"
    "dTotalIMT[ii] / d3dArea"
    ") / (2 * f2D)\;")
  # CMake 的清單以分號分隔，逐項比對時保留 C++ 原有的分號。
  foreach(index RANGE 0 3)
    list(GET before ${index} original)
    list(GET after ${index} fixed)
    string(FIND "${source}" "${original}" at)
    if(at GREATER_EQUAL 0)
      string(REPLACE "${original}" "${fixed}" source "${source}")
      set(changed TRUE)
    else()
      string(FIND "${source}" "${fixed}" at)
      if(at LESS 0)
        message(FATAL_ERROR "UVAtlas IMT 找不到預期的取樣或積分算式")
      endif()
    endif()
  endforeach()
  if(changed)
    file(WRITE "${path}" "${source}")
  endif()
endfunction()
x64arm_fix_uvatlas_signal("${uvatlas_SOURCE_DIR}/UVAtlas/isochart/imtcomputation.cpp")
file(GLOB X64ARM_UVATLAS_SOURCES "${uvatlas_SOURCE_DIR}/UVAtlas/geodesics/*.cpp" "${uvatlas_SOURCE_DIR}/UVAtlas/isochart/*.cpp")
add_library(x64arm_uvatlas STATIC ${X64ARM_UVATLAS_SOURCES} "${PROJECT_SOURCE_DIR}/src/services/d3dx_atlas.cpp")
target_include_directories(x64arm_uvatlas SYSTEM PRIVATE "${uvatlas_SOURCE_DIR}/UVAtlas/inc")
target_include_directories(x64arm_uvatlas SYSTEM PRIVATE "${uvatlas_SOURCE_DIR}/UVAtlas" "${uvatlas_SOURCE_DIR}/UVAtlas/geodesics" "${uvatlas_SOURCE_DIR}/UVAtlas/isochart")
target_link_libraries(x64arm_uvatlas PRIVATE x64arm_directxtex)
target_compile_features(x64arm_uvatlas PRIVATE cxx_std_20)
