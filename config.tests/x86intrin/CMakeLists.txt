# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

cmake_minimum_required(VERSION 3.16)
project(x86intrin LANGUAGES CXX)
add_executable(x86intrin main.cpp)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU|IntelLLVM|QCC")
    # clang-cl appends /clang: arguments after ordinary options. Keep this
    # compile-only probe's CPU selection after any project-wide /clang:-march.
    set(cpu_flag "-march=cannonlake")
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        string(PREPEND cpu_flag "/clang:")
    endif()
    target_compile_options(x86intrin PUBLIC
        "${cpu_flag}" "-mrdrnd" "-mrdseed" "-maes" "-msha" "-w")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(x86intrin PUBLIC "-arch:AVX512" "-W0")
endif()
