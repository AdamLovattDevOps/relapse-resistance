#!/bin/bash
# Build the iOS .ipa, on Linux, without Xcode.
#
#   tools/build_ios.sh            -> dist/Relapse-Resistance.ipa
#
# Toolchain (see ~/ios-toolchain): stock clang/lld from the dev distrobox
# cross-targeting arm64-apple-ios, an iPhoneOS SDK sysroot for the headers and
# .tbd stubs, SDL2 built statically by ~/ios-toolchain/build-sdl2-ios.sh, and
# ldid for the ad-hoc signature. The .ipa that comes out is *unsigned* in the
# sense that matters: SideStore re-signs it on the device with the free
# developer certificate, so the ad-hoc signature only has to be well-formed.
#
# The renderer is the same GLES 3.0 path the Android build uses (-DRR_GLES);
# iOS keeps OpenGL ES working, deprecated, through iPadOS 18.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TC=${IOS_TOOLCHAIN:-$HOME/ios-toolchain}
SDK=${IOS_SDK:-$TC/sdks/iPhoneOS16.5.sdk}
SDL=${SDL2_SRC:-$HOME/android/SDL2-2.30.9}
TARGET=arm64-apple-ios13.0

BUNDLE_ID=${BUNDLE_ID:-com.mussyg.relapseresistance}
VERSION=1.0

BUILD=$ROOT/dist/ios
APP=$BUILD/Payload/Relapse.app
rm -rf "$BUILD"
mkdir -p "$APP"

# --- the game ---------------------------------------------------------------
# SDL_main.h (pulled in by SDL.h) renames main() to SDL_main() on iOS; the real
# main lives in SDL's uikit entry point inside libSDL2.a.
echo "compiling game"
clang++ --target=$TARGET -isysroot "$SDK" \
    -O2 -std=c++17 -Wall -Wextra -Wno-unused-parameter \
    -DRR_IOS \
    -I"$SDL/include" -I"$ROOT/port/vendor" \
    -c "$ROOT/port/src/main.cpp" -o "$BUILD/main.o"

# Ubuntu's clang has no iOS compiler-rt, so the @available builtins SDL2 uses
# have to be supplied; see the comment in availability.c.
clang --target=$TARGET -isysroot "$SDK" -O2 -c \
    "$TC/compat/availability.c" -o "$BUILD/availability.o"

echo "linking"
clang++ --target=$TARGET -isysroot "$SDK" -fuse-ld=lld \
    -o "$APP/Relapse" "$BUILD/main.o" "$BUILD/availability.o" \
    "$TC/sdl2-ios/libSDL2.a" \
    -lobjc \
    -framework UIKit -framework Foundation -framework CoreGraphics \
    -framework QuartzCore -framework OpenGLES -framework Metal \
    -framework AudioToolbox -framework AVFoundation -framework CoreAudio \
    -framework CoreVideo -framework CoreMotion -framework CoreHaptics \
    -framework GameController -framework CoreBluetooth \
    -framework UniformTypeIdentifiers -framework ImageIO \
    -framework MobileCoreServices -framework Photos

# --- payload ----------------------------------------------------------------
# SDL_RWFromFile resolves relative read-only paths against the bundle on Apple
# platforms (src/file/cocoa/SDL_rwopsbundlesupport.m), exactly as it resolves
# them against the APK on Android - so the shipped default of "data" needs no
# iOS-specific path code.
cp -r "$ROOT/port/data" "$APP/data"
# The container's python3, not ./venv - the venv is the host's interpreter and
# its site-packages are invisible from in here.
python3 "$(dirname "$0")/ios_icons.py" "$ROOT/media/iTunesArtwork.jpg" "$APP"

cat > "$APP/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key>              <string>Relapse</string>
    <key>CFBundleDisplayName</key>       <string>Relapse</string>
    <key>CFBundleIdentifier</key>        <string>$BUNDLE_ID</string>
    <key>CFBundleExecutable</key>        <string>Relapse</string>
    <key>CFBundlePackageType</key>       <string>APPL</string>
    <key>CFBundleVersion</key>           <string>$VERSION</string>
    <key>CFBundleShortVersionString</key><string>$VERSION</string>
    <key>CFBundleSupportedPlatforms</key><array><string>iPhoneOS</string></array>
    <key>MinimumOSVersion</key>          <string>13.0</string>
    <key>UIDeviceFamily</key>            <array><integer>1</integer><integer>2</integer></array>
    <key>UIRequiredDeviceCapabilities</key>
    <array><string>arm64</string><string>opengles-3</string></array>
    <!-- The original renders 480x320: landscape only, both ways up. -->
    <key>UISupportedInterfaceOrientations</key>
    <array>
        <string>UIInterfaceOrientationLandscapeLeft</string>
        <string>UIInterfaceOrientationLandscapeRight</string>
    </array>
    <key>UIStatusBarHidden</key>                        <true/>
    <key>UIViewControllerBasedStatusBarAppearance</key>  <false/>
    <key>UIRequiresFullScreen</key>                      <true/>
    <!-- An empty launch-screen dict is what stops iOS running the app in
         compatibility mode, letterboxed at 1024x768, on a modern panel. It is
         the one piece of this bundle that would otherwise need a compiled
         storyboard, and therefore a Mac. -->
    <key>UILaunchScreen</key>                            <dict/>
    <key>UIApplicationSupportsIndirectInputEvents</key>  <true/>
    <key>GCSupportsControllerUserInteraction</key>       <true/>
    <key>ITSAppUsesNonExemptEncryption</key>             <false/>
    <key>CFBundleIcons</key>
    <dict><key>CFBundlePrimaryIcon</key><dict>
        <key>CFBundleIconFiles</key>
        <array><string>Icon-76</string><string>Icon-120</string>
               <string>Icon-152</string><string>Icon-167</string>
               <string>Icon-180</string></array>
    </dict></dict>
</dict>
</plist>
PLIST

# --- sign and package -------------------------------------------------------
# Ad-hoc: SideStore replaces this with the free developer certificate and its
# own entitlements when it installs.
"$TC/bin/ldid" -S "$APP/Relapse"

mkdir -p "$ROOT/dist"
IPA=$ROOT/dist/Relapse-Resistance.ipa
rm -f "$IPA"
(cd "$BUILD" && zip -qr "$IPA" Payload)
echo "built $IPA"
ls -la "$IPA"
