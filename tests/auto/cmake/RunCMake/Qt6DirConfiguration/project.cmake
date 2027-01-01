# Qt's bundled libraries should resolve relative to the selected Qt package.
# An obsolete system-library preference must not redirect Qt's zlib wrapper.
set(QT_USE_BUNDLED_BundledZLIB OFF)
find_package(Qt6 REQUIRED COMPONENTS Core)

# Qt exports its bundled zlib package to consumers of static Qt.
get_target_property(core_type Qt6::Core TYPE)
if(core_type STREQUAL "STATIC_LIBRARY")
    list(PREPEND CMAKE_MODULE_PATH "${Qt6_DIR}")
    find_package(WrapZLIB MODULE REQUIRED)
    list(POP_FRONT CMAKE_MODULE_PATH)
    get_target_property(zlib_target WrapZLIB::WrapZLIB INTERFACE_LINK_LIBRARIES)
    if(NOT TARGET Qt6::BundledZLIB OR NOT zlib_target STREQUAL "Qt6::BundledZLIB")
        message(FATAL_ERROR "Qt's zlib wrapper must use the bundled library.")
    endif()
endif()

# Depending on which module features were used when building Qt, look up each of the respective
# packages, those might also look for bundled libraries.
if(HAS_GUI)
    find_package(Qt6 COMPONENTS Gui)
endif()
if(HAS_DBUS)
    find_package(Qt6 COMPONENTS DBus)
endif()
if(HAS_WIDGETS)
    find_package(Qt6 COMPONENTS Widgets)
endif()
if(HAS_OPENGL)
    find_package(Qt6 COMPONENTS OpenGL)
endif()

