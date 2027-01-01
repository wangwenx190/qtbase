// Copyright (C) 2026 Yuhang Zhao
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "qcocoaeglcontext.h"
#include "qcocoawindow.h"

#include <QtCore/qloggingcategory.h>
#include <QtGui/private/qeglconvenience_p.h>
#include <QtGui/private/qeglpbuffer_p.h>
#include <QtGui/qoffscreensurface.h>

#include <QuartzCore/CAMetalLayer.h>

QT_BEGIN_NAMESPACE

Q_STATIC_LOGGING_CATEGORY(lcCocoaEgl, "qt.qpa.gl", QtWarningMsg)

// EGL_ANGLE_platform_angle and EGL_ANGLE_platform_angle_metal. A generic
// Khronos EGL SDK need not ship ANGLE's separate extension header.
static constexpr EGLenum AnglePlatform = 0x3202;
static constexpr EGLint AnglePlatformType = 0x3203;
static constexpr EGLint AnglePlatformMetal = 0x3489;

static QSurfaceFormat angleFormat(QSurfaceFormat format)
{
    format.setRenderableType(QSurfaceFormat::OpenGLES);
    format.setProfile(QSurfaceFormat::NoProfile);
    return format;
}

QCocoaEGLIntegration::QCocoaEGLIntegration()
{
    const auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
            eglGetProcAddress("eglGetPlatformDisplayEXT"));
    if (!getPlatformDisplay || !q_hasEglExtension(EGL_NO_DISPLAY, "EGL_ANGLE_platform_angle")
        || !q_hasEglExtension(EGL_NO_DISPLAY, "EGL_ANGLE_platform_angle_metal")) {
        qCWarning(lcCocoaEgl, "Qt::AA_UseOpenGLES requires an ANGLE EGL library with Metal support");
        return;
    }

    const EGLint attributes[] = { AnglePlatformType, AnglePlatformMetal, EGL_NONE };
    const EGLDisplay display = getPlatformDisplay(AnglePlatform, nullptr, attributes);
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr)) {
        qCWarning(lcCocoaEgl, "Failed to initialize the ANGLE Metal display (EGL error 0x%x)",
                  eglGetError());
        return;
    }
    m_display = display;
}

QCocoaEGLIntegration::~QCocoaEGLIntegration()
{
    if (isValid())
        eglTerminate(m_display);
}

QPlatformOpenGLContext *QCocoaEGLIntegration::createContext(QOpenGLContext *context) const
{
    if (!isValid())
        return nullptr;

    if (auto *share = context->shareHandle();
        share && share->format().renderableType() != QSurfaceFormat::OpenGLES) {
        qCWarning(lcCocoaEgl, "An ANGLE context cannot share resources with a native OpenGL context");
        return nullptr;
    }
    return new QCocoaEGLContext(m_display, context);
}

QPlatformOffscreenSurface *QCocoaEGLIntegration::createOffscreenSurface(QOffscreenSurface *surface) const
{
    if (!isValid())
        return nullptr;
    return new QEGLPbuffer(m_display, angleFormat(surface->requestedFormat()), surface,
                           QEGLPlatformContext::NoSurfaceless);
}

QCocoaEGLContext::QCocoaEGLContext(EGLDisplay display, QOpenGLContext *context)
    : QEGLPlatformContext(angleFormat(context->format()), context->shareHandle(), display)
{
}

QFunctionPointer QCocoaEGLContext::getProcAddress(const char *name)
{
    // ANGLE exposes core GLES commands as well as extensions here. Do not
    // fall back to symbols from the system OpenGL framework.
    return eglGetProcAddress(name);
}

bool QCocoaEGLContext::makeCurrent(QPlatformSurface *surface)
{
    // An EGL_NO_SURFACE result for a window is an error, not a request for
    // a surfaceless context.
    if (!isValid() || eglSurfaceForPlatformSurface(surface) == EGL_NO_SURFACE)
        return false;
    return QEGLPlatformContext::makeCurrent(surface);
}

EGLSurface QCocoaEGLContext::eglSurfaceForPlatformSurface(QPlatformSurface *surface)
{
    if (surface->surface()->surfaceClass() == QSurface::Offscreen)
        return static_cast<QEGLPbuffer *>(surface)->pbuffer();

    auto *window = static_cast<QCocoaWindow *>(surface);
    if (!window->m_eglSurface)
        window->m_eglSurface = std::make_unique<QCocoaEGLWindowSurface>();
    return window->m_eglSurface->surface(eglDisplay(), eglConfig(), window->contentLayer());
}

QCocoaEGLWindowSurface::~QCocoaEGLWindowSurface()
{
    if (m_surface != EGL_NO_SURFACE)
        eglDestroySurface(m_display, m_surface);
    [m_layer release];
}

EGLSurface QCocoaEGLWindowSurface::surface(EGLDisplay display, EGLConfig config, CALayer *layer)
{
    if (![layer isKindOfClass:CAMetalLayer.class])
        return EGL_NO_SURFACE;
    if (m_layer == layer)
        return m_surface;

    if (m_surface != EGL_NO_SURFACE)
        eglDestroySurface(m_display, m_surface);
    [m_layer release];
    m_layer = nullptr;

    m_display = display;
    m_surface = eglCreateWindowSurface(display, config, reinterpret_cast<EGLNativeWindowType>(layer),
                                       nullptr);
    if (m_surface == EGL_NO_SURFACE) {
        qCWarning(lcCocoaEgl, "Failed to create ANGLE window surface (EGL error 0x%x)", eglGetError());
    } else {
        m_layer = [layer retain];
    }
    return m_surface;
}

QT_END_NAMESPACE
