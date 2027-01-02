// Copyright (C) 2026 Yuhang Zhao
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only

#include <QtCore/QRegularExpression>
#include <QtGui/QGuiApplication>
#include <QtGui/QOffscreenSurface>
#include <QtGui/QOpenGLContext>
#include <QtGui/QOpenGLFunctions>
#include <QtGui/QWindow>
#include <QtGui/private/qeglconvenience_p.h>
#include <QtTest/QTest>

#include <array>

class tst_QCocoaAngle : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void offscreenAndSharing();
    void window();

private:
    static void verifyFrame(QOpenGLContext &context, float red, float green);
};

void tst_QCocoaAngle::initTestCase()
{
    if (QGuiApplication::platformName() != QStringLiteral("cocoa"))
        QSKIP("This test requires the Cocoa platform plugin");
    if (!q_hasEglExtension(EGL_NO_DISPLAY, "EGL_ANGLE_platform_angle_metal"))
        QSKIP("This test requires an EGL library with the ANGLE Metal backend");
}

void tst_QCocoaAngle::init()
{
#if QT_CONFIG(regularexpression)
    QTest::failOnWarning(
            QRegularExpression(QStringLiteral("^(QEGLPlatformContext|Failed to create ANGLE)")));
#endif
}

void tst_QCocoaAngle::verifyFrame(QOpenGLContext &context, float red, float green)
{
    auto *gl = context.functions();
    const QByteArray renderer(reinterpret_cast<const char *>(gl->glGetString(GL_RENDERER)));
    QVERIFY2(renderer.contains("ANGLE") && renderer.contains("Metal"), renderer.constData());

    // Draw a triangle and sample both its interior and the cleared background.
    // This exercises GLES shader compilation and drawing as well as dispatch.
    auto compileShader = [&](GLenum type, const char *source) {
        const GLuint shader = gl->glCreateShader(type);
        gl->glShaderSource(shader, 1, &source, nullptr);
        gl->glCompileShader(shader);
        return shader;
    };
    const GLuint vertexShader = compileShader(GL_VERTEX_SHADER,
            "attribute vec2 pos; void main() { gl_Position = vec4(pos, 0.0, 1.0); }");
    const GLuint fragmentShader = compileShader(GL_FRAGMENT_SHADER,
            "precision mediump float; uniform vec4 color; void main() { gl_FragColor = color; }");
    const GLuint program = gl->glCreateProgram();
    gl->glAttachShader(program, vertexShader);
    gl->glAttachShader(program, fragmentShader);
    gl->glBindAttribLocation(program, 0, "pos");
    gl->glLinkProgram(program);
    gl->glDeleteShader(vertexShader);
    gl->glDeleteShader(fragmentShader);
    GLint linked = 0;
    gl->glGetProgramiv(program, GL_LINK_STATUS, &linked);
    QVERIFY(linked);

    constexpr std::array<GLfloat, 6> vertices = {-1, -1, 1, -1, 0, 1};
    GLuint buffer = 0;
    gl->glGenBuffers(1, &buffer);
    gl->glBindBuffer(GL_ARRAY_BUFFER, buffer);
    gl->glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices.data(), GL_STATIC_DRAW);
    gl->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    gl->glEnableVertexAttribArray(0);
    gl->glUseProgram(program);
    gl->glUniform4f(gl->glGetUniformLocation(program, "color"), red, green, 0, 1);

    // ANGLE updates the backing size when it acquires a drawable to clear.
    gl->glClearColor(0, 0, 1, 1);
    gl->glClear(GL_COLOR_BUFFER_BIT);
    EGLint width = 0;
    EGLint height = 0;
    const EGLDisplay display = eglGetCurrentDisplay();
    const EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
    QVERIFY(eglQuerySurface(display, surface, EGL_WIDTH, &width));
    QVERIFY(eglQuerySurface(display, surface, EGL_HEIGHT, &height));
    gl->glViewport(0, 0, width, height);
    gl->glDrawArrays(GL_TRIANGLES, 0, 3);

    std::array<GLubyte, 4> pixel{};
    gl->glReadPixels(width / 2, height / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
    const std::array<GLubyte, 4> expected = {GLubyte(red * 255), GLubyte(green * 255), 0, 255};
    QVERIFY(pixel == expected);
    if (width > 1 && height > 1) {
        gl->glReadPixels(0, height - 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
        const std::array<GLubyte, 4> background = {0, 0, 255, 255};
        QVERIFY(pixel == background);
    }

    gl->glDisableVertexAttribArray(0);
    gl->glDeleteBuffers(1, &buffer);
    gl->glUseProgram(0);
    gl->glDeleteProgram(program);
    QCOMPARE(gl->glGetError(), GLenum(GL_NO_ERROR));
}

void tst_QCocoaAngle::offscreenAndSharing()
{
    QOpenGLContext context;
    QVERIFY(context.create());
    QVERIFY(context.isOpenGLES());
    QOffscreenSurface surface;
    surface.setFormat(context.format());
    surface.create();
    QVERIFY(surface.isValid());
    QVERIFY(context.makeCurrent(&surface));
    const EGLContext boundContext = eglGetCurrentContext();
    const EGLSurface boundSurface = eglGetCurrentSurface(EGL_DRAW);
    QVERIFY(boundContext != EGL_NO_CONTEXT);
    QVERIFY(boundSurface != EGL_NO_SURFACE);
    verifyFrame(context, 1, 0);

    GLuint texture = 0;
    context.functions()->glGenTextures(1, &texture);
    context.functions()->glBindTexture(GL_TEXTURE_2D, texture);

    QOpenGLContext sharing;
    sharing.setFormat(context.format());
    sharing.setShareContext(&context);
    QVERIFY(sharing.create());
    QVERIFY(QOpenGLContext::areSharing(&context, &sharing));
    // Creating another context must restore the one currently bound.
    QCOMPARE(QOpenGLContext::currentContext(), &context);
    QCOMPARE(eglGetCurrentContext(), boundContext);
    QCOMPARE(eglGetCurrentSurface(EGL_DRAW), boundSurface);
    QCOMPARE(context.functions()->glIsTexture(texture), GLboolean(GL_TRUE));
    context.doneCurrent();

    QVERIFY(sharing.makeCurrent(&surface));
    QCOMPARE(sharing.functions()->glIsTexture(texture), GLboolean(GL_TRUE));
    sharing.functions()->glDeleteTextures(1, &texture);
    sharing.doneCurrent();
}

void tst_QCocoaAngle::window()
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
        const EGLDisplay display = eglGetCurrentDisplay();
        const EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
        QVERIFY(surface != EGL_NO_SURFACE);
        EGLint width = 0;
        EGLint height = 0;
        QVERIFY(eglQuerySurface(display, surface, EGL_WIDTH, &width));
        QVERIFY(eglQuerySurface(display, surface, EGL_HEIGHT, &height));
        QCOMPARE(width, qRound(window.width() * window.devicePixelRatio()));
        QCOMPARE(height, qRound(window.height() * window.devicePixelRatio()));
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

int main(int argc, char **argv)
{
    QCoreApplication::setAttribute(Qt::AA_UseOpenGLES);
    QGuiApplication app(argc, argv);
    tst_QCocoaAngle test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_qcocoaangle.moc"
