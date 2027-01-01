// Copyright (C) 2016 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
// Qt-Security score:significant reason:default

#include "qxcbeglwindow.h"

#include "qxcbeglintegration.h"
#include "qxcbconnection.h"

#include <QtGui/private/qeglconvenience_p.h>

#ifndef EGL_EXT_platform_base
typedef EGLSurface (EGLAPIENTRYP PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC) (EGLDisplay dpy, EGLConfig config, void *native_window, const EGLint *attrib_list);
#endif

QT_BEGIN_NAMESPACE

QXcbEglWindow::QXcbEglWindow(QWindow *window, QXcbEglIntegration *glIntegration)
    : QXcbWindow(window)
    , m_glIntegration(glIntegration)
    , m_config(nullptr)
    , m_surface(EGL_NO_SURFACE)
{
}

QXcbEglWindow::~QXcbEglWindow()
{
    if (m_surface != EGL_NO_SURFACE)
        m_glIntegration->egl().eglDestroySurface(m_glIntegration->eglDisplay(), m_surface);
}

void QXcbEglWindow::resolveFormat(const QSurfaceFormat &format)
{
    const auto &egl = m_glIntegration->egl();
    const auto requestedFormat = q_linuxEglFormat(format, egl);
    m_config = q_configFromGLFormat(m_glIntegration->eglDisplay(), requestedFormat, false,
                                   EGL_WINDOW_BIT, egl);
    m_format = q_glFormatFromConfig(m_glIntegration->eglDisplay(), m_config, requestedFormat, egl);
}

const xcb_visualtype_t *QXcbEglWindow::createVisual()
{
    QXcbScreen *scr = xcbScreen();
    if (!scr)
        return QXcbWindow::createVisual();

    xcb_visualid_t id = m_glIntegration->getCompatibleVisualId(scr->screen(), m_config);
    return scr->visualForId(id);
}

void QXcbEglWindow::create()
{
    const auto &egl = m_glIntegration->egl();
    const auto display = m_glIntegration->eglDisplay();
    if (m_surface != EGL_NO_SURFACE) {
        egl.eglDestroySurface(display, m_surface);
        m_surface = EGL_NO_SURFACE;
    }
    QXcbWindow::create();
    if (!m_window || !m_config)
        return;

    if (egl.isAngle) {
        // EGL_KHR_platform_x11 takes a pointer to an Xlib Window (XID),
        // unlike EGL_EXT_platform_xcb, which takes a pointer to xcb_window_t.
        quintptr x11Window = m_window;
        m_surface = egl.createAngleWindowSurface(display, m_config, &x11Window, nullptr);
        if (m_surface == EGL_NO_SURFACE)
            qCWarning(lcQpaGl, "Failed to create ANGLE X11 window surface (EGL error 0x%x)",
                      egl.eglGetError());
        return;
    }

    // this is always true without egl_x11
    if (m_glIntegration->usingPlatformDisplay()) {
        auto createPlatformWindowSurface = egl.resolve<PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC>(
                "eglCreatePlatformWindowSurfaceEXT");
        if (createPlatformWindowSurface)
            m_surface = createPlatformWindowSurface(display, m_config, &m_window, nullptr);
        return;
    }

#if QT_CONFIG(egl_x11)
    m_surface = eglCreateWindowSurface(display, m_config, m_window, nullptr);
#endif
}

QT_END_NAMESPACE
