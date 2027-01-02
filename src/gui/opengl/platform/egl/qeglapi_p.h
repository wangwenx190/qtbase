// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#ifndef QEGLAPI_P_H
#define QEGLAPI_P_H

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

#include <QtGui/private/qt_egl_p.h>
#include <QtGui/private/qeglselection_p.h>
#include <QtGui/qsurfaceformat.h>
#include <QtGui/qtguiglobal.h>

QT_BEGIN_NAMESPACE

// A display, its contexts and its surfaces must all use the same EGL provider.
#define QT_FOR_EACH_EGL_FUNCTION(F) \
    F(eglBindAPI) \
    F(eglChooseConfig) \
    F(eglCreateContext) \
    F(eglCreatePbufferSurface) \
    F(eglDestroyContext) \
    F(eglDestroySurface) \
    F(eglGetConfigAttrib) \
    F(eglGetConfigs) \
    F(eglGetCurrentContext) \
    F(eglGetCurrentDisplay) \
    F(eglGetCurrentSurface) \
    F(eglGetError) \
    F(eglGetProcAddress) \
    F(eglInitialize) \
    F(eglMakeCurrent) \
    F(eglQueryAPI) \
    F(eglQueryContext) \
    F(eglQueryString) \
    F(eglSwapBuffers) \
    F(eglSwapInterval) \
    F(eglTerminate)

struct Q_GUI_EXPORT QEglApi
{
    static const QEglApi &system();

#define QT_DECLARE_EGL_FUNCTION(Name) decltype(&::Name) Name = nullptr;
    QT_FOR_EACH_EGL_FUNCTION(QT_DECLARE_EGL_FUNCTION)
#undef QT_DECLARE_EGL_FUNCTION

    // The platform entry point accepts both X11 and Wayland native windows.
    EGLSurface (EGLAPIENTRYP createAngleWindowSurface)(EGLDisplay, EGLConfig, void *,
                                                       const EGLint *) = nullptr;

    template <typename T>
    T resolve(const char *name) const
    {
        return reinterpret_cast<T>(eglGetProcAddress(name));
    }

    bool isAngle = false;
};

Q_GUI_EXPORT const QEglApi *q_linuxAngleEglApi();
Q_GUI_EXPORT EGLDisplay q_linuxAngleDisplay(const QEglApi &egl, EGLint nativePlatform,
                                           void *nativeDisplay);
Q_GUI_EXPORT QSurfaceFormat q_linuxEglFormat(const QSurfaceFormat &format, const QEglApi &egl);

QT_END_NAMESPACE

#endif // QEGLAPI_P_H
