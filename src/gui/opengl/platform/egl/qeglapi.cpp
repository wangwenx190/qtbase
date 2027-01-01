// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "qeglapi_p.h"

#include <QtCore/qlibrary.h>
#include <QtCore/qstringlist.h>

QT_BEGIN_NAMESPACE

const QEglApi &QEglApi::system()
{
    static const QEglApi api = {
#define QT_SYSTEM_EGL_FUNCTION(Name) &::Name,
        QT_FOR_EACH_EGL_FUNCTION(QT_SYSTEM_EGL_FUNCTION)
#undef QT_SYSTEM_EGL_FUNCTION
    };
    return api;
}

const QEglApi *q_linuxAngleEglApi()
{
#if QT_CONFIG(library)
    class AngleLibrary
    {
    public:
        AngleLibrary()
        {
            const auto configuredPath = qEnvironmentVariable("QT_OPENGL_DLL");
            const QStringList candidates = configuredPath.isEmpty()
                    ? QStringList{ QStringLiteral("EGL_angle"), QStringLiteral("EGL") }
                    : QStringList{ configuredPath };
            for (const QString &candidate : candidates) {
                library.setFileName(candidate);
                if (!library.load())
                    continue;

                if (resolveFunctions())
                    return;
                library.unload();
            }
        }

        bool resolveFunctions()
        {
#define QT_RESOLVE_EGL_FUNCTION(Name) \
            api.Name = reinterpret_cast<decltype(api.Name)>(library.resolve(#Name)); \
            if (!api.Name) \
                return false;
            QT_FOR_EACH_EGL_FUNCTION(QT_RESOLVE_EGL_FUNCTION)
#undef QT_RESOLVE_EGL_FUNCTION
            const auto extensions = QByteArray(api.eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS));
            if (!extensions.split(' ').contains("EGL_ANGLE_platform_angle"))
                return false;
            api.createAngleWindowSurface = api.resolve<decltype(api.createAngleWindowSurface)>(
                    "eglCreatePlatformWindowSurfaceEXT");
            api.isAngle = api.createAngleWindowSurface != nullptr;
            return api.isAngle;
        }

        QLibrary library;
        QEglApi api;
    };
    static const AngleLibrary angle;
    if (angle.api.isAngle)
        return &angle.api;
#endif
    qWarning("ANGLE EGL not available; set QT_OPENGL_DLL to the ANGLE libEGL.so");
    return nullptr;
}

EGLDisplay q_linuxAngleDisplay(const QEglApi &egl, EGLint nativePlatform, void *nativeDisplay)
{
    // EGL_ANGLE_platform_angle and EGL_ANGLE_platform_angle_vulkan.
    constexpr EGLenum anglePlatform = 0x3202;
    constexpr EGLint angleType = 0x3203;
    constexpr EGLint angleTypeVulkan = 0x3450;
    constexpr EGLint angleNativePlatformType = 0x348F;
    const EGLint attributes[] = {
        angleType, angleTypeVulkan,
        angleNativePlatformType, nativePlatform,
        EGL_NONE
    };
    using GetPlatformDisplay = EGLDisplay (EGLAPIENTRYP)(EGLenum, void *, const EGLint *);
    const auto getDisplay = egl.resolve<GetPlatformDisplay>("eglGetPlatformDisplayEXT");
    return getDisplay ? getDisplay(anglePlatform, nativeDisplay, attributes) : EGL_NO_DISPLAY;
}

QSurfaceFormat q_linuxEglFormat(const QSurfaceFormat &format, const QEglApi &egl)
{
    QSurfaceFormat result = format;
    if (egl.isAngle) {
        result.setRenderableType(QSurfaceFormat::OpenGLES);
        result.setProfile(QSurfaceFormat::NoProfile);
    }
    return result;
}
QT_END_NAMESPACE
