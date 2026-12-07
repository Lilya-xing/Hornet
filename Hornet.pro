QT       += core gui multimedia

greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

CONFIG += c++17

# Sources live in src/ (the state machine and its states in src/states/);
# game-derived sprites, sounds and data in assets/ (see assets/res.qrc).
INCLUDEPATH += $$PWD/src $$PWD/src/states

win32 {
    # Explorer / taskbar icon (qmake writes the resource script).
    RC_ICONS = assets/icon.ico
    QMAKE_TARGET_DESCRIPTION = Hornet
    # Window climbing: EnumWindows + DWM frame bounds.
    LIBS += -luser32 -ldwmapi
    # Sources are UTF-8 (Chinese menu text).
    msvc: QMAKE_CXXFLAGS += /utf-8
    # Gamepad support: point SDL2_DIR at the SDL2 development package for
    # Visual C++ (include/ and lib/x64/), e.g. SDL2-devel-2.x-VC.zip.
    SDL2_DIR = $$(SDL2_DIR)
    !isEmpty(SDL2_DIR) {
        DEFINES += HORNET_HAS_SDL2
        INCLUDEPATH += $$SDL2_DIR/include
        LIBS += -L$$SDL2_DIR/lib/x64 -lSDL2
    }
}

# Finder and Dock use the bundle icon even before the application starts.
macx:ICON = assets/icon.icns

# Release identity (Info.plist: CFBundleIdentifier, CFBundleShortVersionString).
VERSION = 1.0.0
QMAKE_TARGET_BUNDLE_PREFIX = com.hornetprotector

macx {
    OBJECTIVE_SOURCES += src/windowlevel_mac.mm
    HEADERS += src/windowlevel_mac.h
    DEFINES += HORNET_HAS_SDL2
    # SDL2: the official SDL2.framework when SDL2_FRAMEWORK_DIR names the
    # folder that holds it (release builds), otherwise Homebrew's dylib.
    SDL2_FRAMEWORK_DIR = $$(SDL2_FRAMEWORK_DIR)
    isEmpty(SDL2_FRAMEWORK_DIR) {
        INCLUDEPATH += /opt/homebrew/include
        LIBS += -L/opt/homebrew/lib -lSDL2
    } else {
        QMAKE_CXXFLAGS += -F$$SDL2_FRAMEWORK_DIR
        LIBS += -F$$SDL2_FRAMEWORK_DIR -framework SDL2
    }
    QMAKE_RPATHDIR += @executable_path/../Frameworks
    # Release builds with Qt's official (universal) libraries: one app for
    # Apple Silicon and Intel, running back to Qt's minimum macOS.
    HORNET_UNIVERSAL = $$(HORNET_UNIVERSAL)
    !isEmpty(HORNET_UNIVERSAL): QMAKE_APPLE_DEVICE_ARCHS = x86_64 arm64
    # Window frames Hornet can climb (CGWindowListCopyWindowInfo).
    LIBS += -framework CoreGraphics -framework CoreFoundation
    # Newer Apple clang no longer predeclares __yield used by QtCore's
    # qyieldcpu.h on arm64; force-include arm_acle.h (see the header).
    QMAKE_CXXFLAGS += -include $$PWD/src/qt_arm_yield_fix.h
    # Homebrew Qt warns about SDKs newer than it was tested with.
    CONFIG += sdk_no_version_check
    # The macOS 26+ SDK no longer ships AGL.framework, but Qt's mkspec still
    # links it for OpenGL.  Only OpenGL.framework is needed.
    QMAKE_LIBS_OPENGL = -framework OpenGL
    QMAKE_INCDIR_OPENGL =
    QMAKE_LIBS_OPENGL_ES2 =
    # Homebrew's QtGui.prl also lists AGL.  Qt is linked as dynamic
    # frameworks, so the .prl dependency lists are not needed: skip them and
    # name the system frameworks they contributed, without AGL.
    CONFIG -= link_prl
    LIBS += -framework AppKit -framework ImageIO -framework Metal -framework IOKit \
            -framework DiskArbitration -framework UniformTypeIdentifiers -framework OpenGL
}

# You can make your code fail to compile if it uses deprecated APIs.
# In order to do so, uncomment the following line.
#DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x060000    # disables all the APIs deprecated before Qt 6.0.0

SOURCES += \
    src/states/attackstate.cpp \
    src/states/backstate.cpp \
    src/states/dashstate.cpp \
    src/states/defencestate.cpp \
    src/states/duckstate.cpp \
    src/gameaudio.cpp \
    src/colorgrade.cpp \
    src/heromotion.cpp \
    src/states/idlestate.cpp \
    src/inputsettings.cpp \
    src/states/jumpstate.cpp \
    src/states/lwalkstate.cpp \
    src/states/lwallstate.cpp \
    src/states/wallstate.cpp \
    src/main.cpp \
    src/motionconfig.cpp \
    src/platformworld.cpp \
    src/states/rwalkstate.cpp \
    src/states/rwallstate.cpp \
    src/states/state.cpp \
    src/states/statemachine.cpp \
    src/trayicon.cpp \
    src/widget.cpp

HEADERS += \
    src/states/attackstate.h \
    src/states/backstate.h \
    src/states/dashstate.h \
    src/states/defencestate.h \
    src/states/duckstate.h \
    src/gameaudio.h \
    src/colorgrade.h \
    src/heromotion.h \
    src/states/idlestate.h \
    src/inputsettings.h \
    src/states/jumpstate.h \
    src/states/lwalkstate.h \
    src/states/lwallstate.h \
    src/states/wallstate.h \
    src/motionconfig.h \
    src/phasedtimeline.h \
    src/platformworld.h \
    src/states/rwalkstate.h \
    src/states/rwallstate.h \
    src/states/state.h \
    src/states/statemachine.h \
    src/trayicon.h \
    src/widget.h

FORMS += \
    src/widget.ui

# Default rules for deployment.
qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target

RESOURCES += \
    assets/res.qrc
