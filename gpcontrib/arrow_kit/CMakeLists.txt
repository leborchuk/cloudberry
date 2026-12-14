cmake_minimum_required(VERSION 3.11.0)
project(arrow_kit C CXX)

find_package(PkgConfig REQUIRED)
pkg_check_modules(ARROW REQUIRED arrow)

add_library(arrow_kit STATIC
  common/dl_err.c
  format/arrow_decode.c
  format/arrow_memory_pool.cpp
  format/vec_kernel.cc
)
set_target_properties(arrow_kit PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  CXX_STANDARD ${CMAKE_CXX_STANDARD}
  CXX_STANDARD_REQUIRED ON
)
target_include_directories(arrow_kit PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CBDB_INCLUDE_DIR}
  ${ARROW_INCLUDE_DIRS}
)
target_link_directories(arrow_kit PUBLIC ${ARROW_LIBRARY_DIRS})
target_link_libraries(arrow_kit PUBLIC ${ARROW_LIBRARIES})

if(USE_VELOX)
  if(NOT VELOX_ROOT OR NOT VELOX_BUILD_ROOT)
    message(FATAL_ERROR "USE_VELOX requires VELOX_ROOT and VELOX_BUILD_ROOT")
  endif()
  find_library(VELOX_LIBRARY velox PATHS "${VELOX_BUILD_ROOT}/lib" REQUIRED NO_DEFAULT_PATH)
  target_sources(arrow_kit PRIVATE format/vec_velox.cc)
  set_source_files_properties(format/vec_velox.cc PROPERTIES COMPILE_OPTIONS "-std=gnu++20")
  target_compile_definitions(arrow_kit PRIVATE USE_VELOX)
  target_include_directories(arrow_kit SYSTEM PRIVATE
    "${VELOX_ROOT}"
    "${VELOX_BUILD_ROOT}/_deps/folly-src"
    "${VELOX_BUILD_ROOT}/_deps/folly-build"
    "${VELOX_BUILD_ROOT}/_deps/fmt-src/include"
    "${VELOX_BUILD_ROOT}/_deps/glog-src/src"
    "${VELOX_BUILD_ROOT}/_deps/glog-build"
    "${VELOX_BUILD_ROOT}/_deps/gflags-src/src"
    "${VELOX_BUILD_ROOT}/_deps/gflags-build/include"
    "${VELOX_BUILD_ROOT}/_deps/re2-src"
    "${VELOX_BUILD_ROOT}/_deps/absl-src"
    "${VELOX_BUILD_ROOT}/_deps/simdjson-src/include"
    "${VELOX_BUILD_ROOT}/_deps/fastfloat-src/include"
    "${VELOX_BUILD_ROOT}/_deps/xsimd-src/include"
    ${VELOX_EXTRA_INCLUDE_DIRS}
  )
  target_link_libraries(arrow_kit PUBLIC ${VELOX_LIBRARY})
  target_link_options(arrow_kit PUBLIC "-Wl,-rpath,${VELOX_BUILD_ROOT}/lib")
endif()
