// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only

#include <QtGui/qguiapplication.h>
#include <QtGui/qopenglcontext.h>
#include <QtGui/private/qguiapplication_p.h>
#include <qpa/qplatformintegration.h>
#include <QtTest/qtest.h>

class tst_QOpenGLAttributes : public QObject
{
    Q_OBJECT

private slots:
    void conflictingAttributes_data();
    void conflictingAttributes();
};

void tst_QOpenGLAttributes::conflictingAttributes_data()
{
    QTest::addColumn<QByteArray>("platform");
#ifdef Q_OS_WIN
    QTest::newRow("windows") << QByteArray("windows");
#elif defined(Q_OS_MACOS)
    QTest::newRow("cocoa") << QByteArray("cocoa");
#else
    bool hasDisplay = false;
#  ifdef TEST_XCB
    if (!qEnvironmentVariableIsEmpty("DISPLAY")) {
        QTest::newRow("xcb") << QByteArray("xcb");
        hasDisplay = true;
    }
#  endif
#  ifdef TEST_WAYLAND
    if (!qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
        QTest::newRow("wayland") << QByteArray("wayland");
        hasDisplay = true;
    }
#  endif
    if (!hasDisplay)
        QSKIP("No X11 or Wayland display configured for this test");
#endif
}

void tst_QOpenGLAttributes::conflictingAttributes()
{
    QFETCH(QByteArray, platform);
    QCoreApplication::setAttribute(Qt::AA_UseDesktopOpenGL);
    QCoreApplication::setAttribute(Qt::AA_UseOpenGLES);
    QTest::ignoreMessage(QtCriticalMsg,
                         "Qt::AA_UseDesktopOpenGL and Qt::AA_UseOpenGLES are mutually exclusive. "
                         "OpenGL context creation is disabled.");
    char name[] = "tst_qopenglattributes";
    char platformOption[] = "-platform";
    int argc = 3;
    char *argv[] = {name, platformOption, platform.data(), nullptr};
    QGuiApplication app(argc, argv);
    auto *integration = QGuiApplicationPrivate::platformIntegration();
    QVERIFY(!integration->hasCapability(QPlatformIntegration::OpenGL));
    QVERIFY(!QOpenGLContext::supportsThreadedOpenGL());
    QOpenGLContext context;
    QVERIFY(!context.create());
    QVERIFY(!context.isValid());
}

QTEST_APPLESS_MAIN(tst_QOpenGLAttributes)

#include "tst_qopenglattributes.moc"
