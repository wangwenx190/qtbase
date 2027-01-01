// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#ifndef QEGLSELECTION_P_H
#define QEGLSELECTION_P_H

//
//  W A R N I N G
//  -------------
//
// This file is not part of the Qt API. It exists purely as an
// implementation detail. This header file may change from version to
// version without notice, or even be removed.
//
// We mean it.
//

#include <QtCore/qbytearray.h>
#include <QtCore/qcoreapplication.h>

QT_BEGIN_NAMESPACE

enum class QLinuxEglMode { System, Angle, Conflicting };

inline QLinuxEglMode q_linuxEglMode()
{
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID) && !defined(Q_OS_OHOS)
    const bool desktop = QCoreApplication::testAttribute(Qt::AA_UseDesktopOpenGL);
    const bool gles = QCoreApplication::testAttribute(Qt::AA_UseOpenGLES);
    if (desktop && gles) {
        qCritical("Qt::AA_UseDesktopOpenGL and Qt::AA_UseOpenGLES are mutually exclusive. "
                  "OpenGL context creation is disabled.");
        return QLinuxEglMode::Conflicting;
    }
    if (!desktop && (gles || qgetenv("QT_OPENGL") == "angle"))
        return QLinuxEglMode::Angle;
#endif
    return QLinuxEglMode::System;
}

QT_END_NAMESPACE

#endif // QEGLSELECTION_P_H
