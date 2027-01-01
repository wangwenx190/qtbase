# SPDX-License-Identifier: BSD-3-Clause
qt_internal_add_3rdparty_library(BundledLcms2
    QMAKE_LIB_NAME lcms2
    STATIC
    SKIP_AUTOMOC
    INSTALL
    SOURCES
        cmsalpha.c cmscnvrt.c cmserr.c cmsgamma.c cmsgmt.c cmsintrp.c
        cmsio0.c cmsio1.c cmslut.c cmsmtrx.c cmsnamed.c cmsopt.c
        cmspack.c cmspcs.c cmsplugin.c cmssamp.c cmssm.c cmstypes.c
        cmsvirt.c cmswtpnt.c cmsxform.c
        lcms2.h lcms2_plugin.h lcms2_internal.h
    DEFINES
        CMS_NO_HALF_SUPPORT=1
    PUBLIC_INCLUDE_DIRECTORIES
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)
if(WIN32)
    target_compile_definitions(BundledLcms2 PRIVATE HAVE_GMTIME_S=1)
elseif(UNIX)
    target_compile_definitions(BundledLcms2 PRIVATE HAVE_GMTIME_R=1)
    target_link_libraries(BundledLcms2 PRIVATE m)
endif()
if(NOT QT_FEATURE_thread)
    target_compile_definitions(BundledLcms2 PRIVATE HasTHREADS=0)
endif()
qt_disable_warnings(BundledLcms2)
qt_set_symbol_visibility_hidden(BundledLcms2)
