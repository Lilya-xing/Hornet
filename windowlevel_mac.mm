#include "windowlevel_mac.h"
#include <QGuiApplication>
#include <QWidget>
#import <AppKit/AppKit.h>

void applyMacWindowLevel(QWidget *widget, bool enabled)
{
    if (!widget || QGuiApplication::platformName() != QStringLiteral("cocoa"))
        return;
    NSView *view = reinterpret_cast<NSView *>(widget->winId());
    NSWindow *window = view ? [view window] : nil;
    if (!window) return;
    // Qt::Tool is an NSPanel on macOS. Panels default to disappearing when
    // their application deactivates, even when their level is floating.
    // A desktop companion must remain visible when another app is clicked.
    [window setHidesOnDeactivate:NO];
    // The window is a transparent canvas; a system shadow would outline the
    // sprite with a dark rim.
    [window setHasShadow:NO];
    NSWindowCollectionBehavior behavior = [window collectionBehavior];
    if (enabled) {
        behavior &= ~(NSWindowCollectionBehaviorMoveToActiveSpace |
                      NSWindowCollectionBehaviorFullScreenPrimary);
        behavior |= NSWindowCollectionBehaviorCanJoinAllSpaces |
                    NSWindowCollectionBehaviorFullScreenAuxiliary;
        [window setCollectionBehavior:behavior];
        [window setLevel:NSFloatingWindowLevel];
    } else {
        behavior &= ~(NSWindowCollectionBehaviorCanJoinAllSpaces |
                      NSWindowCollectionBehaviorFullScreenAuxiliary);
        [window setCollectionBehavior:behavior];
        [window setLevel:NSNormalWindowLevel];
    }
}
