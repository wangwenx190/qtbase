# Copyright (C) 2022 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

if(NOT TARGET Qt6::BundledZLIB)
    find_package(Qt6BundledZLIB CONFIG QUIET
        PATHS
            ${QT_BUILD_CMAKE_PREFIX_PATH}
            "${CMAKE_CURRENT_LIST_DIR}/.."
            ${_qt_cmake_dir}
            ${_qt_additional_packages_prefix_paths}
        NO_DEFAULT_PATH
    )
endif()

set(WrapZLIB_FOUND OFF)
if(TARGET Qt6::BundledZLIB)
    if(NOT TARGET WrapZLIB::WrapZLIB)
        add_library(WrapZLIB::WrapZLIB INTERFACE IMPORTED)
        target_link_libraries(WrapZLIB::WrapZLIB INTERFACE Qt6::BundledZLIB)
        set_property(TARGET WrapZLIB::WrapZLIB PROPERTY INTERFACE_QT_3RD_PARTY_PACKAGE_TYPE bundled)
    endif()
    set(WrapZLIB_FOUND ON)
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(WrapZLIB REQUIRED_VARS WrapZLIB_FOUND)
