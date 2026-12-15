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
