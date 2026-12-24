cmake_minimum_required(VERSION 3.16)
project(vision_xr LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(LIBXR_SYSTEM linux CACHE STRING "LibXR system backend")
set(LIBXR_DRIVER linux CACHE STRING "LibXR host driver backend")
set(LIBXR_SINGLE_CORE ON CACHE BOOL "LibXR single-core build")
set(LIBXR_PRINT_INTEGER_ENABLE_64BIT ON CACHE BOOL "" FORCE)

set(VISIONXR_SDK_ROOT "${CMAKE_CURRENT_LIST_DIR}/../Image/SDK/LicheeRV-Nano-Build"
    CACHE PATH "LicheeRV Nano SDK root")
set(VISIONXR_MW_DIR "${VISIONXR_SDK_ROOT}/middleware/v2" CACHE PATH "CVI middleware root")
set(VISIONXR_KERNEL_INC
    "${VISIONXR_SDK_ROOT}/linux_5.10/build/sg2002_licheervnano_sd/riscv/usr/include"
    CACHE PATH "Kernel uapi headers")

# Official LibXR's Linux driver CMake requires a libudev pkg-config entry even
# though VisionXR does not build the UART driver that uses libudev. Provide a
# local empty shim instead of modifying the vendored official LibXR source.
set(ENV{PKG_CONFIG_PATH} "${CMAKE_CURRENT_LIST_DIR}/cmake/pkgconfig:$ENV{PKG_CONFIG_PATH}")

add_subdirectory(libxr)
target_sources(xr PRIVATE
  libxr/driver/linux/linux_timebase.cpp
  cmake/compat/gcc15_musl_compat.c)
target_include_directories(xr PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/libxr/driver/linux"
  "${VISIONXR_MW_DIR}/include"
  "${VISIONXR_MW_DIR}/include/isp/cv181x"
  "${VISIONXR_MW_DIR}/sample/common"
  "${VISIONXR_MW_DIR}/3rdparty/inih"
  "${VISIONXR_KERNEL_INC}")
target_compile_definitions(xr PRIVATE
  ARCH_SG200X
  __SOC_MARS__
  SENSOR0_TYPE=OV_OV5647_MIPI_2M_30FPS_10BIT
  SENSOR1_TYPE=OV_OV5647_MIPI_2M_30FPS_10BIT)

set(VISIONXR_CVI_LIBS
  "${VISIONXR_MW_DIR}/lib/libsample.a"
  "${VISIONXR_MW_DIR}/lib/libsys.a"
  "${VISIONXR_MW_DIR}/lib/libvpu.a"
  "${VISIONXR_MW_DIR}/lib/libvenc.a"
  "${VISIONXR_MW_DIR}/lib/libcvi_bin.a"
  "${VISIONXR_MW_DIR}/lib/libcvi_bin_isp.a"
  "${VISIONXR_MW_DIR}/lib/libisp.a"
  "${VISIONXR_MW_DIR}/lib/libisp_algo.a"
  "${VISIONXR_MW_DIR}/lib/libae.a"
  "${VISIONXR_MW_DIR}/lib/libaf.a"
  "${VISIONXR_MW_DIR}/lib/libawb.a"
  "${VISIONXR_MW_DIR}/lib/libsns_full.a"
  "${VISIONXR_MW_DIR}/lib/3rd/libini.a")
target_link_libraries(xr PUBLIC
  "-Wl,--start-group" ${VISIONXR_CVI_LIBS} "-Wl,--end-group"
  "${VISIONXR_MUSL_TOOLCHAIN}/riscv64-unknown-linux-musl/lib64v0p7_xthead/lp64d/libatomic.a"
  pthread dl m)

include(${CMAKE_CURRENT_SOURCE_DIR}/Modules/CMakeLists.txt)

add_executable(vision_xr_app User/app_main.cpp)
target_link_libraries(vision_xr_app PRIVATE xr)
target_link_options(vision_xr_app PRIVATE -nostdlib++)
target_link_libraries(vision_xr_app PRIVATE
  "-Wl,--no-as-needed"
  "${VISIONXR_MUSL_TOOLCHAIN}/riscv64-unknown-linux-musl/lib64v0p7_xthead/lp64d/libstdc++.so"
  "-Wl,--as-needed")
target_compile_options(vision_xr_app PRIVATE -Wall -Wextra -Wpedantic)
