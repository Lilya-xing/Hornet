QT       += core gui multimedia

greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

CONFIG += c++17

# The Windows resource script is only valid for Windows builds.
win32:RC_FILE = icon.rc

# Finder and Dock use the bundle icon even before the application starts.
macx:ICON = icon.icns

# Release identity (Info.plist: CFBundleIdentifier, CFBundleShortVersionString).
VERSION = 1.0.0
QMAKE_TARGET_BUNDLE_PREFIX = com.hornetprotector

macx {
    OBJECTIVE_SOURCES += windowlevel_mac.mm
    HEADERS += windowlevel_mac.h
    DEFINES += HORNET_HAS_SDL2
    INCLUDEPATH += /opt/homebrew/include
    LIBS += -L/opt/homebrew/lib -lSDL2
    # Window frames Hornet can climb (CGWindowListCopyWindowInfo).
    LIBS += -framework CoreGraphics -framework CoreFoundation
    # Newer Apple clang no longer predeclares __yield used by QtCore's
    # qyieldcpu.h on arm64; force-include arm_acle.h (see the header).
    QMAKE_CXXFLAGS += -include $$PWD/qt_arm_yield_fix.h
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
    attackstate.cpp \
    backstate.cpp \
    dashstate.cpp \
    defencestate.cpp \
    duckstate.cpp \
    gameaudio.cpp \
    colorgrade.cpp \
    heromotion.cpp \
    idlestate.cpp \
    inputsettings.cpp \
    jumpstate.cpp \
    lwalkstate.cpp \
    lwallstate.cpp \
    wallstate.cpp \
    main.cpp \
    motionconfig.cpp \
    platformworld.cpp \
    rwalkstate.cpp \
    rwallstate.cpp \
    state.cpp \
    statemachine.cpp \
    trayicon.cpp \
    widget.cpp

HEADERS += \
    attackstate.h \
    backstate.h \
    dashstate.h \
    defencestate.h \
    duckstate.h \
    gameaudio.h \
    colorgrade.h \
    heromotion.h \
    idlestate.h \
    inputsettings.h \
    jumpstate.h \
    lwalkstate.h \
    lwallstate.h \
    wallstate.h \
    motionconfig.h \
    phasedtimeline.h \
    platformworld.h \
    rwalkstate.h \
    rwallstate.h \
    state.h \
    statemachine.h \
    trayicon.h \
    widget.h

FORMS += \
    widget.ui

# Default rules for deployment.
qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target

RESOURCES += \
    res.qrc

win32:DISTFILES += icon.rc
