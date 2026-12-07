#!/bin/sh
# Build a self-contained Hornet.app and a DMG in dist/.
#
#   sh tools/package_macos.sh
#
# 1. qmake + make (release) in build/
# 2. copy the bundle to dist/ and run macdeployqt: Qt frameworks, the
#    platform / image-format (WebP) / multimedia plugins and SDL2 go inside
#    the app, so it runs on Macs without Homebrew.
# 3. fail if any binary in the bundle still points into /opt/homebrew
# 4. ad-hoc code signature (no Developer ID; first launch needs
#    "Open" from the context menu or System Settings > Privacy & Security)
# 5. dist/Hornet-<version>.dmg with an Applications link
set -eu
cd "$(dirname "$0")/.."
ROOT=$(pwd)
VERSION=$(sed -n 's/^VERSION *= *//p' Hornet.pro)
JOBS=$(sysctl -n hw.ncpu)
# Homebrew Qt by default; release builds pass Qt's official tools instead
# (QMAKE=qmake MACDEPLOYQT=macdeployqt) and SDL2_FRAMEWORK_DIR.
QMAKE=${QMAKE:-qmake6}
MACDEPLOYQT=${MACDEPLOYQT:-macdeployqt6}

# Out-of-source build in build/ (objects, moc and Makefile stay out of the tree).
mkdir -p build
(cd build && "$QMAKE" ../Hornet.pro CONFIG+=release)
# qmake's Info.plist rule never refreshes an existing file: regenerate it so
# the bundle identifier and version from Hornet.pro are used.
rm -f build/Hornet.app/Contents/Info.plist
make -C build -j"$JOBS"

# Every Mach-O file in a bundle (framework binaries are not marked +x).
machos() {
    find "$1/Contents" -type f -print0 | xargs -0 file 2>/dev/null |
        awk -F: '/Mach-O/ && $1 !~ /\(for architecture/ {print $1}' | sort -u
}

DIST="$ROOT/dist"
APP="$DIST/Hornet.app"
mkdir -p "$DIST"
[ -d "$APP" ] && mv "$APP" "$DIST/Hornet.app.previous.$$" && rm -rf "$DIST/Hornet.app.previous.$$"
cp -R build/Hornet.app "$APP"

if [ -n "${SDL2_FRAMEWORK_DIR:-}" ]; then
    mkdir -p "$APP/Contents/Frameworks"
    cp -R "$SDL2_FRAMEWORK_DIR/SDL2.framework" "$APP/Contents/Frameworks/"
    rm -rf "$APP/Contents/Frameworks/SDL2.framework/Headers" "$APP/Contents/Frameworks/SDL2.framework/Versions/A/Headers"
fi
if [ "$QMAKE" = qmake6 ] && [ -d /opt/homebrew/lib ]; then   # Homebrew Qt
    "$MACDEPLOYQT" "$APP" -always-overwrite -verbose=1 -libpath=/opt/homebrew/lib
else
    "$MACDEPLOYQT" "$APP" -always-overwrite -verbose=1
fi

# Plugins macdeployqt copies by default that Hornet never uses (virtual
# keyboard, PDF/SVG images, TLS, network information).  Some need Qt modules
# that are not bundled, so they could only fail to load.
for p in platforminputcontexts iconengines networkinformation tls \
         imageformats/libqpdf.dylib imageformats/libqjp2.dylib imageformats/libqmng.dylib; do
    rm -rf "$APP/Contents/PlugIns/$p"
done

# Every remaining binary must resolve all its @rpath / @loader_path libraries
# inside the bundle.  macdeployqt misses some second-level @rpath
# dependencies (e.g. libbrotlicommon behind libbrotlidec): copy those from
# Homebrew and repeat until the bundle is closed.
FW="$APP/Contents/Frameworks"
resolve() { # $1 binary, $2 dependency -> path inside the bundle
    case "$2" in
        @rpath/*) echo "$FW/${2#@rpath/}" ;;
        @executable_path/*) echo "$APP/Contents/MacOS/${2#@executable_path/}" ;;
        @loader_path/*) echo "$(dirname "$1")/${2#@loader_path/}" ;;
    esac
}
for round in 1 2 3 4 5; do
    MISSING=""
    for f in $(machos "$APP"); do
        for dep in $(otool -L "$f" 2>/dev/null | awk 'NR>1 && /^[[:space:]]*@/ {print $1}'); do
            target=$(resolve "$f" "$dep")
            [ -e "$target" ] && continue
            lib=$(basename "$dep")
            fwname=$(echo "${dep#@rpath/}" | sed -n 's,^\([^/]*\.framework\)/.*,\1,p')
            if [ -n "$fwname" ] && [ -d "/opt/homebrew/lib/$fwname" ]; then
                # A Qt framework macdeployqt did not deploy (e.g. QtDBus, which
                # Homebrew's QtGui links).
                cp -R "$(cd -P "/opt/homebrew/lib/$fwname" && pwd)" "$FW/$fwname"
                rm -rf "$FW/$fwname/Headers" "$FW/$fwname/Versions/A/Headers"
                bin="$FW/${dep#@rpath/}"
                chmod -R u+w "$FW/$fwname"
                install_name_tool -id "$dep" "$bin"
                for d2 in $(otool -L "$bin" | awk 'NR>1 && /\/opt\/homebrew/ {print $1}'); do
                    case "$d2" in
                        *.framework/*) install_name_tool -change "$d2" "@rpath/$(echo "$d2" | sed 's,.*/\([^/]*\.framework/\),\1,')" "$bin" ;;
                        *) install_name_tool -change "$d2" "@rpath/$(basename "$d2")" "$bin" ;;
                    esac
                done
                MISSING="$MISSING copied:$fwname"
            elif [ -f "/opt/homebrew/lib/$lib" ] && [ "${dep#@rpath/}" = "$lib" ]; then
                cp "/opt/homebrew/lib/$lib" "$FW/$lib"
                chmod u+w "$FW/$lib"
                install_name_tool -id "@rpath/$lib" "$FW/$lib"
                for d2 in $(otool -L "$FW/$lib" | awk 'NR>1 && /\/opt\/homebrew/ {print $1}'); do
                    install_name_tool -change "$d2" "@rpath/$(basename "$d2")" "$FW/$lib"
                done
                MISSING="$MISSING copied:$lib"
            else
                MISSING="$MISSING\n$f -> $dep"
            fi
        done
    done
    case "$MISSING" in *'->'*) printf "error: unresolved libraries:%b\n" "$MISSING" >&2; exit 1 ;; esac
    [ -z "$MISSING" ] && break
    echo "round $round:$MISSING"
done

# Release identity: Qt's Info.plist template has no version keys.
PL="$APP/Contents/Info.plist"
/usr/libexec/PlistBuddy -c "Add :CFBundleShortVersionString string $VERSION" "$PL" 2>/dev/null ||
    /usr/libexec/PlistBuddy -c "Set :CFBundleShortVersionString $VERSION" "$PL"
/usr/libexec/PlistBuddy -c "Add :CFBundleVersion string $VERSION" "$PL" 2>/dev/null ||
    /usr/libexec/PlistBuddy -c "Set :CFBundleVersion $VERSION" "$PL"
/usr/libexec/PlistBuddy -c "Add :CFBundleName string Hornet" "$PL" 2>/dev/null || true
/usr/libexec/PlistBuddy -c "Add :CFBundleDisplayName string Hornet" "$PL" 2>/dev/null || true

# Nothing may still load from Homebrew.
BAD=$(machos "$APP" | while read -r f; do otool -L "$f" | grep -E '^\s+/opt/homebrew|^\s+/usr/local' | sed "s,^,$f: ,"; done)
if [ -n "$BAD" ]; then
    echo "error: bundle still references Homebrew libraries:" >&2
    echo "$BAD" >&2
    exit 1
fi

# Drop rpaths into Homebrew: the bundle must load only its own Qt.
machos "$APP" | while read -r f; do
    otool -l "$f" 2>/dev/null | awk '/LC_RPATH/{r=1} r&&/ path /{print $2; r=0}' |
        grep -E '^/opt/homebrew|^/usr/local' | while read -r rp; do
            install_name_tool -delete_rpath "$rp" "$f" 2>/dev/null || true
        done
done
LEFT=$(machos "$APP" | while read -r f; do otool -l "$f"; done 2>/dev/null |
       awk '/LC_RPATH/{r=1} r&&/ path /{print $2; r=0}' | grep -E '^/opt/homebrew|^/usr/local' || true)
if [ -n "$LEFT" ]; then echo "error: Homebrew rpaths remain: $LEFT" >&2; exit 1; fi

# Finder / quarantine extended attributes are not allowed inside a signed bundle.
xattr -cr "$APP"
sign() {
    codesign --force --deep --sign - "$APP"
    codesign --verify --deep --strict "$APP"
}
sign

# Launch test: the packaged app must start and keep running.  It runs
# headless, so Qt's offscreen platform plugin is put into the bundle for the
# test only (rpaths fixed and signed like the rest), then removed again.
OFF="$APP/Contents/PlugIns/platforms/libqoffscreen.dylib"
cp "$(cd -P "$("$QMAKE" -query QT_INSTALL_PLUGINS)/platforms" && pwd)/libqoffscreen.dylib" "$OFF"
chmod u+w "$OFF"
otool -l "$OFF" | awk '/LC_RPATH/{r=1} r&&/ path /{print $2; r=0}' | while read -r rp; do
    install_name_tool -delete_rpath "$rp" "$OFF" 2>/dev/null || true
done
for d in $(otool -L "$OFF" | awk 'NR>1 && /\/opt\/homebrew/ {print $1}'); do
    case "$d" in
        *.framework/*) install_name_tool -change "$d" "@rpath/$(echo "$d" | sed 's,.*/\([^/]*\.framework/\),\1,')" "$OFF" ;;
        *) install_name_tool -change "$d" "@rpath/$(basename "$d")" "$OFF" ;;
    esac
done
codesign --force --sign - "$OFF"
LOG="$DIST/launch-test.log"
QT_QPA_PLATFORM=offscreen QT_DEBUG_PLUGINS=1 DYLD_PRINT_LIBRARIES=1 "$APP/Contents/MacOS/Hornet" >"$LOG" 2>&1 &
PID=$!
sleep 6
ALIVE=0
kill -0 "$PID" 2>/dev/null && ALIVE=1
QUIT=1
if [ "$ALIVE" = 1 ]; then
    kill "$PID"                       # must quit on SIGTERM (shutdown, kill)
    for i in 1 2 3 4 5 6 7 8 9 10; do kill -0 "$PID" 2>/dev/null || break; sleep 0.5; done
    if kill -0 "$PID" 2>/dev/null; then QUIT=0; kill -9 "$PID"; fi
    wait "$PID" 2>/dev/null || true
fi
rm -f "$OFF"
sign
if [ "$ALIVE" != 1 ]; then
    echo "error: packaged app exited during startup:" >&2
    grep -v "^dyld\[[0-9]*\]: <\|move loaded" "$LOG" | tail -8 >&2
    exit 1
fi
if [ "$QUIT" != 1 ]; then echo "error: packaged app ignored SIGTERM" >&2; exit 1; fi
if grep -q "/opt/homebrew\|/usr/local" "$LOG"; then
    echo "error: packaged app loaded libraries from outside the bundle:" >&2
    grep "/opt/homebrew\|/usr/local" "$LOG" | head -5 >&2
    exit 1
fi
grep -q "PlugIns/imageformats/libqwebp.dylib" "$LOG" || {
    echo "error: the WebP image plugin was not loaded" >&2
    ls "$APP/Contents/PlugIns/imageformats" >&2 || true
    grep -i "webp\|imageformats\|qt.core.plugin\|warning\|error" "$LOG" | grep -v "^dyld\[" | tail -20 >&2 || true
    exit 1
}
rm -f "$LOG"
echo "launch test passed (WebP plugin loaded, nothing from Homebrew)"

STAGE="$DIST/dmg-stage"
rm -rf "$STAGE"
mkdir -p "$STAGE"
cp -R "$APP" "$STAGE/"
ln -s /Applications "$STAGE/Applications"
DMG="$DIST/Hornet-$VERSION.dmg"
rm -f "$DMG"
hdiutil create -volname "Hornet $VERSION" -srcfolder "$STAGE" -ov -format UDZO "$DMG" >/dev/null
rm -rf "$STAGE"
echo "built $APP"
echo "built $DMG"
