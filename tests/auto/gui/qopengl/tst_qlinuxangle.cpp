// Copyright (C) 2026 Yuhang Zhao
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only

#include <QtCore/QRegularExpression>
#include <QtGui/QGuiApplication>
#include <QtGui/QOffscreenSurface>
#include <QtGui/QOpenGLContext>
#include <QtGui/QOpenGLFunctions>
#include <QtGui/QWindow>
#include <QtOpenGL/QOpenGLFramebufferObject>
#include <QtTest/QTest>

#include <array>

class tst_QLinuxAngle : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void window();
    void offscreenAndSharing();

private:
    static void verifyFrame(QOpenGLContext &context, float red, float green);
};

void tst_QLinuxAngle::initTestCase()
{
    if (!QCoreApplication::testAttribute(Qt::AA_UseOpenGLES) && qgetenv("QT_OPENGL") != "angle")
        QSKIP("Set QT_OPENGL=angle or QT_OPENGL_DLL to test with a Linux ANGLE build");
    const QString platform = QGuiApplication::platformName();
    if (platform != QStringLiteral("xcb") && !platform.startsWith(QStringLiteral("wayland")))
        QSKIP("This test requires the XCB or Wayland platform plugin");
}

void tst_QLinuxAngle::init()
{
#if QT_CONFIG(regularexpression)
    QTest::failOnWarning(QRegularExpression(QStringLiteral(
            "^(QEGLPlatformContext|QWaylandGLContext|eglSwapBuffers failed|Failed to create ANGLE)")));
#endif
}

void tst_QLinuxAngle::verifyFrame(QOpenGLContext &context, float red, float green)
{
    QOpenGLFunctions *gl = context.functions();
    const QByteArray renderer(reinterpret_cast<const char *>(gl->glGetString(GL_RENDERER)));
    QVERIFY2(renderer.contains("ANGLE") && renderer.contains("Vulkan"), renderer.constData());

    gl->glClearColor(red, green, 0, 1);
    gl->glClear(GL_COLOR_BUFFER_BIT);
    std::array<GLubyte, 4> pixel{};
    gl->glReadPixels(4, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
    QCOMPARE(gl->glGetError(), GLenum(GL_NO_ERROR));
    const std::array<GLubyte, 4> expected = {GLubyte(red * 255), GLubyte(green * 255), 0, 255};
    QVERIFY(pixel == expected);
}

void tst_QLinuxAngle::window()
{
    QOpenGLContext context;
    QVERIFY(context.create());
    QVERIFY(context.isOpenGLES());

    QWindow window;
    window.setSurfaceType(QSurface::OpenGLSurface);
    window.setFormat(context.format());
    window.resize(160, 120);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    const auto renderAndSwap = [&](float red, float green) {
        QVERIFY(context.makeCurrent(&window));
        verifyFrame(context, red, green);
        context.swapBuffers(&window);
        context.doneCurrent();
    };

    renderAndSwap(0, 1);
    window.resize(231, 173);
    QCoreApplication::processEvents();
    renderAndSwap(1, 0);

    window.destroy();
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    renderAndSwap(0, 1);
}

void tst_QLinuxAngle::offscreenAndSharing()
{
    QOpenGLContext context;
    QVERIFY(context.create());
    QVERIFY(context.isOpenGLES());

    QOffscreenSurface surface;
    surface.setFormat(context.format());
    surface.create();
    QVERIFY(surface.isValid());
    QVERIFY(context.makeCurrent(&surface));

    // The EGL pbuffer can be surfaceless; render into an explicit framebuffer.
    {
        QOpenGLFramebufferObject fbo(16, 16);
        QVERIFY(fbo.bind());
        verifyFrame(context, 1, 0);
    }

    GLuint texture = 0;
    auto *gl = context.functions();
    gl->glGenTextures(1, &texture);
    gl->glBindTexture(GL_TEXTURE_2D, texture);

    QOpenGLContext sharing;
    sharing.setFormat(context.format());
    sharing.setShareContext(&context);
    QVERIFY(sharing.create());
    QVERIFY(QOpenGLContext::areSharing(&context, &sharing));
    QCOMPARE(QOpenGLContext::currentContext(), &context);
    QVERIFY(gl->glIsTexture(texture));

    QVERIFY(sharing.makeCurrent(&surface));
    QVERIFY(sharing.functions()->glIsTexture(texture));
    sharing.functions()->glDeleteTextures(1, &texture);
    sharing.doneCurrent();
}

int main(int argc, char **argv)
{
    if (qgetenv("QT_OPENGL") != "angle" && !qEnvironmentVariableIsEmpty("QT_OPENGL_DLL"))
        QCoreApplication::setAttribute(Qt::AA_UseOpenGLES);
    QGuiApplication app(argc, argv);
    tst_QLinuxAngle test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_qlinuxangle.moc"
