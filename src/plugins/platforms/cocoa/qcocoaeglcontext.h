// Copyright (C) 2026 Yuhang Zhao
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#ifndef QCOCOAEGLCONTEXT_H
#define QCOCOAEGLCONTEXT_H

#include <QtGui/private/qeglplatformcontext_p.h>

Q_FORWARD_DECLARE_OBJC_CLASS(CALayer);

QT_BEGIN_NAMESPACE

class QCocoaEGLContext final : public QEGLPlatformContext
{
public:
    QCocoaEGLContext(EGLDisplay display, QOpenGLContext *context);

    QFunctionPointer getProcAddress(const char *name) override;
    bool makeCurrent(QPlatformSurface *surface) override;

protected:
    EGLSurface eglSurfaceForPlatformSurface(QPlatformSurface *surface) override;
};

class QCocoaEGLWindowSurface
{
public:
    ~QCocoaEGLWindowSurface();
    EGLSurface surface(EGLDisplay display, EGLConfig config, CALayer *layer);

private:
    EGLDisplay m_display = EGL_NO_DISPLAY;
    EGLSurface m_surface = EGL_NO_SURFACE;
    CALayer *m_layer = nullptr;
};

class QCocoaEGLIntegration
{
public:
    QCocoaEGLIntegration();
    ~QCocoaEGLIntegration();

    bool isValid() const { return m_display != EGL_NO_DISPLAY; }
    QPlatformOpenGLContext *createContext(QOpenGLContext *context) const;
    QPlatformOffscreenSurface *createOffscreenSurface(QOffscreenSurface *surface) const;

private:
    EGLDisplay m_display = EGL_NO_DISPLAY;
};

QT_END_NAMESPACE

#endif // QCOCOAEGLCONTEXT_H
