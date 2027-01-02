// Copyright (C) 2026 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only

#include <QtGui/qcolor.h>
#include <QtGui/qcolorspace.h>
#include <QtGui/qwindow.h>
#include <QtGui/private/qmetallayer_p.h>
#include <qpa/qplatformwindow_p.h>
#include <AppKit/NSColor.h>
#include <AppKit/NSColorSpace.h>
#include <AppKit/NSView.h>
#include <AppKit/NSWindow.h>
#include <ScreenCaptureKit/ScreenCaptureKit.h>
#include <QtGui/private/qcoregraphics_p.h>

QT_USE_NAMESPACE

static QNativeInterface::Private::QCocoaWindow *cocoaWindow(QWindow &window)
{
    return window.nativeInterface<QNativeInterface::Private::QCocoaWindow>();
}

static NSWindow *startupWindow(QWindow &window)
{
    auto *platform = cocoaWindow(window);
    return platform ? platform->view().window : nil;
}

QColor nativeStartupBackground(QWindow &window)
{
    auto *platform = cocoaWindow(window);
    auto *layer = platform ? platform->contentLayer() : nil;
    if (!layer.backgroundColor)
        return {};
    auto *color = [[NSColor colorWithCGColor:layer.backgroundColor]
            colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    if (!color)
        return {};
    return QColor::fromRgbF(color.redComponent, color.greenComponent, color.blueComponent,
                            color.alphaComponent);
}

bool nativeStartupHasMetalDevice(QWindow &window)
{
    auto *platform = cocoaWindow(window);
    auto *layer = platform ? qt_objc_cast<CAMetalLayer *>(platform->contentLayer()) : nil;
    return layer.device != nil;
}

QColor nativeStartupPresentedColor(QWindow &window)
{
    if (@available(macOS 14.4, *)) {
        const auto number = startupWindow(window).windowNumber;
        if (number <= 0)
            return {};

        struct Capture {
            QImage image;
            dispatch_semaphore_t done = dispatch_semaphore_create(0);
            ~Capture() { dispatch_release(done); }
        };
        auto result = std::make_shared<Capture>();
        [SCShareableContent getCurrentProcessShareableContentWithCompletionHandler:
            ^(SCShareableContent *content, NSError *) {
                for (SCWindow *candidate in content.windows) {
                    if (candidate.windowID != number)
                        continue;
                    auto *filter = [[[SCContentFilter alloc]
                            initWithDesktopIndependentWindow:candidate] autorelease];
                    auto *config = [[[SCStreamConfiguration alloc] init] autorelease];
                    config.ignoreShadowsSingleWindow = YES;
                    config.width = qRound(candidate.frame.size.width);
                    config.height = qRound(candidate.frame.size.height);
                    [SCScreenshotManager captureImageWithFilter:filter configuration:config
                        completionHandler:^(CGImageRef image, NSError *) {
                            if (image)
                                result->image = qt_mac_toQImage(image);
                            dispatch_semaphore_signal(result->done);
                        }];
                    return;
                }
                dispatch_semaphore_signal(result->done);
            }];
        if (!dispatch_semaphore_wait(result->done, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC))
            && !result->image.isNull()) {
            auto &image = result->image;
            if (image.colorSpace().isValid())
                image.convertToColorSpace(QColorSpace::SRgb);
            return image.pixelColor(image.width() / 2, image.height() / 2);
        }
    }
    return {};
}

quintptr nativeStartupWindowId(QWindow &window)
{
    return reinterpret_cast<quintptr>(startupWindow(window));
}
