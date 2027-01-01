# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

#####################################################################
## tst_qopengl Test:
#####################################################################

if(NOT QT_BUILD_STANDALONE_TESTS AND NOT QT_BUILDING_QT)
    cmake_minimum_required(VERSION 3.16)
    project(tst_qopengl LANGUAGES CXX)
    find_package(Qt6BuildInternals REQUIRED COMPONENTS STANDALONE_TEST)
endif()

qt_internal_add_test(tst_qopengl
    SOURCES
        tst_qopengl.cpp
    LIBRARIES
        Qt::CorePrivate
        Qt::Gui
        Qt::GuiPrivate
        Qt::OpenGL
)

## Scopes:
#####################################################################

qt_internal_extend_target(tst_qopengl CONDITION LINUX AND QT_FEATURE_xcb AND QT_FEATURE_xcb_glx_plugin
    DEFINES
        USE_GLX
)

if(WIN32 OR MACOS OR (LINUX AND (QT_FEATURE_xcb OR QT_FEATURE_wayland_client)))
    qt_internal_add_test(tst_qopenglattributes
        SOURCES
            tst_qopenglattributes.cpp
        LIBRARIES
            Qt::GuiPrivate
    )
    qt_internal_extend_target(tst_qopenglattributes CONDITION LINUX AND QT_FEATURE_xcb
        DEFINES TEST_XCB
    )
    qt_internal_extend_target(tst_qopenglattributes CONDITION LINUX AND QT_FEATURE_wayland_client
        DEFINES TEST_WAYLAND
    )
endif()

if(LINUX AND QT_FEATURE_egl AND (QT_FEATURE_xcb_egl_plugin OR QT_FEATURE_wayland_egl))
    qt_internal_add_test(tst_qlinuxangle
        SOURCES
            tst_qlinuxangle.cpp
        LIBRARIES
            Qt::OpenGL
    )
endif()

if(MACOS AND QT_FEATURE_opengl AND QT_FEATURE_egl)
    qt_find_package(EGL MODULE)
    if(TARGET EGL::EGL)
        qt_internal_add_test(tst_qcocoaangle
            SOURCES
                tst_qcocoaangle.cpp
            DEFINES
                QT_EGL_NO_X11
            LIBRARIES
                Qt::GuiPrivate
                EGL::EGL
        )
    endif()
endif()
