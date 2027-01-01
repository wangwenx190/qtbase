# Copyright (C) 2024 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause
qt_internal_add_3rdparty_library(BundledZLIB
    STATIC
    SKIP_AUTOMOC
    SOURCES
        # zlib
        src/adler32.c
        src/compress.c
        src/crc32.c
        src/crc32.h
        src/deflate.c
        src/deflate.h
        src/gzclose.c
        src/gzguts.h
        src/gzlib.c
        src/gzread.c
        src/gzwrite.c
        src/infback.c
        src/inffast.c
        src/inffast.h
        src/inffixed.h
        src/inflate.c
        src/inflate.h
        src/inftrees.c
        src/inftrees.h
        src/trees.c
        src/trees.h
        src/uncompr.c
        src/zconf.h
        src/zlib.h
        src/zutil.c
        src/zutil.h
        # zstd
        zstd/zstd.h
        zstd/zstd_errors.h
        zstd/common/allocations.h
        zstd/common/bits.h
        zstd/common/bitstream.h
        zstd/common/bmi2.h
        zstd/common/compiler.h
        zstd/common/cpu.h
        zstd/common/debug.c
        zstd/common/debug.h
        zstd/common/entropy_common.c
        zstd/common/error_private.c
        zstd/common/error_private.h
        zstd/common/fse.h
        zstd/common/fse_decompress.c
        zstd/common/huf.h
        zstd/common/mem.h
        zstd/common/pool.c
        zstd/common/pool.h
        zstd/common/portability_macros.h
        zstd/common/threading.c
        zstd/common/threading.h
        zstd/common/xxhash.c
        zstd/common/xxhash.h
        zstd/common/zstd_common.c
        zstd/common/zstd_deps.h
        zstd/common/zstd_internal.h
        zstd/common/zstd_trace.h
        zstd/compress/clevels.h
        zstd/compress/fse_compress.c
        zstd/compress/hist.c
        zstd/compress/hist.h
        zstd/compress/huf_compress.c
        zstd/compress/zstdmt_compress.c
        zstd/compress/zstdmt_compress.h
        zstd/compress/zstd_compress.c
        zstd/compress/zstd_compress_internal.h
        zstd/compress/zstd_compress_literals.c
        zstd/compress/zstd_compress_literals.h
        zstd/compress/zstd_compress_sequences.c
        zstd/compress/zstd_compress_sequences.h
        zstd/compress/zstd_compress_superblock.c
        zstd/compress/zstd_compress_superblock.h
        zstd/compress/zstd_cwksp.h
        zstd/compress/zstd_double_fast.c
        zstd/compress/zstd_double_fast.h
        zstd/compress/zstd_fast.c
        zstd/compress/zstd_fast.h
        zstd/compress/zstd_lazy.c
        zstd/compress/zstd_lazy.h
        zstd/compress/zstd_ldm.c
        zstd/compress/zstd_ldm.h
        zstd/compress/zstd_ldm_geartab.h
        zstd/compress/zstd_opt.c
        zstd/compress/zstd_opt.h
        zstd/compress/zstd_preSplit.c
        zstd/compress/zstd_preSplit.h
        zstd/decompress/huf_decompress.c
        zstd/decompress/zstd_ddict.c
        zstd/decompress/zstd_ddict.h
        zstd/decompress/zstd_decompress.c
        zstd/decompress/zstd_decompress_block.c
        zstd/decompress/zstd_decompress_block.h
        zstd/decompress/zstd_decompress_internal.h
        # lzma
        lzma/7zCrc.c
        lzma/7zCrc.h
        lzma/7zCrcOpt.c
        lzma/7zStream.c
        lzma/7zTypes.h
        lzma/7zWindows.h
        lzma/Alloc.c
        lzma/Alloc.h
        lzma/Bra.c
        lzma/Bra.h
        lzma/Bra86.c
        lzma/Compiler.h
        lzma/CpuArch.c
        lzma/CpuArch.h
        lzma/Delta.c
        lzma/Delta.h
        lzma/LzFind.c
        lzma/LzFind.h
        lzma/LzFindMt.c
        lzma/LzFindMt.h
        lzma/LzHash.h
        lzma/Lzma2Dec.c
        lzma/Lzma2Dec.h
        lzma/Lzma2Enc.c
        lzma/Lzma2Enc.h
        lzma/LzmaDec.c
        lzma/LzmaDec.h
        lzma/LzmaEnc.c
        lzma/LzmaEnc.h
        lzma/LzmaLib.c
        lzma/LzmaLib.h
        lzma/Precomp.h
        lzma/RotateDefs.h
        lzma/Sha256.c
        lzma/Sha256.h
        lzma/Sha256Opt.c
        lzma/Threads.c
        lzma/Threads.h
        lzma/Xz.c
        lzma/Xz.h
        lzma/XzCrc64.c
        lzma/XzCrc64.h
        lzma/XzCrc64Opt.c
        lzma/XzDec.c
        lzma/XzEnc.c
        lzma/XzEnc.h
    DEFINES
        QT_BUILD_CORE_LIB
        # zstd
        XXH_NAMESPACE=ZSTD_ # Always hide XXHash symbols
        ZSTD_LEGACY_SUPPORT=0
        "$<$<CONFIG:Debug>:DEBUGLEVEL=1>"
    INCLUDE_DIRECTORIES
        $<TARGET_PROPERTY:Core,INCLUDE_DIRECTORIES>
)
# XZ streams use synchronous QIODevice callbacks; only build the SDK's
# single-threaded XZ/LZMA2 wrappers. Leave the existing LZMA1 build unchanged.
set_source_files_properties(lzma/Lzma2Enc.c lzma/XzDec.c lzma/XzEnc.c
    PROPERTIES COMPILE_DEFINITIONS Z7_ST
)
qt_internal_add_sync_header_dependencies(BundledZLIB Core)
qt_internal_extend_target(BundledZLIB CONDITION MSVC
    DEFINES
        ZSTD_HEAPMODE=0
        _CRT_SECURE_NO_WARNINGS
)
qt_internal_extend_target(BundledZLIB CONDITION NOT ANDROID
    DEFINES ZSTD_MULTITHREAD
)
if(UNIX AND NOT ANDROID AND TARGET Threads::Threads)
    target_link_libraries(BundledZLIB PRIVATE Threads::Threads)
endif()

# Like upstream zstd's CMake build, use x86-64 assembly only where the
# assembler and linker can mark the stack non-executable.
set(zstd_use_asm OFF)
if(NOT MSVC AND TEST_architecture_arch STREQUAL "x86_64")
    include(CheckCCompilerFlag)
    include(CheckLinkerFlag)
    check_c_compiler_flag("-Wa,--noexecstack" QT_ZSTD_ASM_NOEXECSTACK)
    check_linker_flag(C "LINKER:-z,noexecstack" QT_ZSTD_LINK_NOEXECSTACK)
    if(QT_ZSTD_ASM_NOEXECSTACK AND QT_ZSTD_LINK_NOEXECSTACK)
        if(NOT CMAKE_ASM_COMPILER_LOADED)
            enable_language(ASM)
        endif()
        set(zstd_use_asm ON)
    endif()
endif()
if(zstd_use_asm)
    set_source_files_properties(zstd/decompress/huf_decompress_amd64.S PROPERTIES
        COMPILE_OPTIONS "-Wa,--noexecstack"
    )
    qt_internal_extend_target(BundledZLIB
        SOURCES zstd/decompress/huf_decompress_amd64.S
    )
else()
    qt_internal_extend_target(BundledZLIB DEFINES ZSTD_DISABLE_ASM)
endif()

qt_disable_warnings(BundledZLIB)
qt_set_symbol_visibility_hidden(BundledZLIB)
qt_internal_add_3rdparty_header_module(ZlibPrivate
    EXTERNAL_HEADERS
        # zlib
        src/zlib.h
        src/zconf.h
        # zstd
        zstd/zstd.h
        zstd/zstd_errors.h
        # lzma
        lzma/LzmaLib.h
)
if(WIN32 AND MSVC AND TEST_architecture_arch STREQUAL "x86_64")
    enable_language(ASM_MASM)
    set(lzma_asm_sources lzma/LzFindOpt.asm lzma/LzmaDecOpt.asm)
    set_source_files_properties(${lzma_asm_sources} PROPERTIES
        LANGUAGE ASM_MASM
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/lzma/7zAsm.asm"
    )
    add_library(BundledZLIB_lzma_asm OBJECT ${lzma_asm_sources})
    target_include_directories(BundledZLIB_lzma_asm PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/lzma"
    )
    qt_internal_extend_target(BundledZLIB
        SOURCES $<TARGET_OBJECTS:BundledZLIB_lzma_asm>
    )
    set_property(SOURCE lzma/LzmaDec.c APPEND PROPERTY COMPILE_DEFINITIONS Z7_LZMA_DEC_OPT)
else()
    # Use the C implementation of GetMatchesSpecN_2 when MASM is unavailable.
    qt_internal_extend_target(BundledZLIB
        SOURCES lzma/LzFindOpt.c
    )
endif()
