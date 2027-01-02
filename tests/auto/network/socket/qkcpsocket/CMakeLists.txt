# Copyright (C) 2026 The Qt Company Ltd.
# SPDX-License-Identifier: BSD-3-Clause

if(NOT QT_BUILD_STANDALONE_TESTS AND NOT QT_BUILDING_QT)
    cmake_minimum_required(VERSION 3.16)
    project(tst_qkcpsocket LANGUAGES C CXX)
    find_package(Qt6BuildInternals REQUIRED COMPONENTS STANDALONE_TEST)
endif()

set(kcp_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../src/3rdparty/kcp")
qt_internal_add_test(tst_qkcpsocket
    SOURCES
        tst_qkcpsocket.cpp
        "${kcp_dir}/ikcp.c"
    INCLUDE_DIRECTORIES
        "${kcp_dir}"
    LIBRARIES
        Qt::Network
    BUNDLE_ANDROID_OPENSSL_LIBS
)

if(QT_FEATURE_dtls)
    set(cert_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../ssl/qdtls/certs")
    qt_internal_add_resource(tst_qkcpsocket "kcp_test_certs"
        PREFIX "/certs"
        BASE "${cert_dir}"
        FILES
            "${cert_dir}/bogus-ca.crt"
            "${cert_dir}/bogus-server.crt"
            "${cert_dir}/bogus-server.key"
    )
endif()
