set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR riscv64)

set(VISIONXR_TOOLCHAIN_ROOT "/home/echo-rwn/toolchains/riscv64-linux-gnu-gcc-15/usr"
    CACHE PATH "Shared RISC-V GCC 15 toolchain usr root")
set(VISIONXR_MUSL_TOOLCHAIN "/home/echo-rwn/DX/My-Project/RM-Guided-Dart/My-RM-Guided-Dart-SW/Image/SDK/host-tools/gcc/riscv64-linux-musl-x86_64"
    CACHE PATH "Original SDK musl toolchain root")
set(VISIONXR_CXX_COMPAT "${CMAKE_CURRENT_LIST_DIR}/compat/gcc10_bit_cast.hpp")

set(CMAKE_C_COMPILER "${VISIONXR_TOOLCHAIN_ROOT}/bin/riscv64-linux-gnu-gcc-15")
set(CMAKE_CXX_COMPILER "${VISIONXR_TOOLCHAIN_ROOT}/bin/riscv64-linux-gnu-g++-15")

set(CMAKE_SYSROOT "${VISIONXR_MUSL_TOOLCHAIN}/sysroot")

set(VISIONXR_MUSL_CXX_INC "${VISIONXR_MUSL_TOOLCHAIN}/riscv64-unknown-linux-musl/include/c++/10.2.0")
set(CMAKE_C_FLAGS_INIT
    "-B${VISIONXR_TOOLCHAIN_ROOT}/bin/ -march=rv64gc -mabi=lp64d -Os -ffunction-sections -fdata-sections -fno-pie -std=gnu11 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -fno-stack-protector")
set(CMAKE_CXX_FLAGS_INIT
    "-B${VISIONXR_TOOLCHAIN_ROOT}/bin/ -march=rv64gc -mabi=lp64d -Os -ffunction-sections -fdata-sections -fno-pie -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -fno-stack-protector -nostdinc++ -isystem ${VISIONXR_MUSL_CXX_INC} -isystem ${VISIONXR_MUSL_CXX_INC}/riscv64-unknown-linux-musl -isystem ${VISIONXR_MUSL_CXX_INC}/riscv64-unknown-linux-musl/lib64 -isystem ${VISIONXR_MUSL_CXX_INC}/backward -include ${VISIONXR_CXX_COMPAT}")

set(CMAKE_EXE_LINKER_FLAGS_INIT
    "-B${VISIONXR_TOOLCHAIN_ROOT}/bin/ -no-pie -Wl,-dynamic-linker=/lib/ld-musl-riscv64v0p7_xthead.so.1 -L${CMAKE_SYSROOT}/usr/lib64v0p7_xthead/lp64d")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
