#!/bin/bash
# Builds the Mac side. Needs the Xcode command line tools (xcode-select --install). Run from this folder:  ./build.sh
set -e
cd "$(dirname "$0")"
ARCH_FLAGS=""
# 1. command-line server with the built-in test synth only (no audio units): always builds if clang++ works
clang++ -std=c++17 -O2 -pthread core.cpp main_cli.cpp -o aubridge-cli
echo "OK  aubridge-cli (network test server, built-in synth only)"
# 2. the app
APP="AU Bridge.app"; rm -rf "$APP"; mkdir -p "$APP/Contents/MacOS"
clang++ -std=c++17 -O2 -fobjc-arc -pthread $ARCH_FLAGS core.cpp au_backend.mm app_main.mm \
  -framework Cocoa -framework AVFoundation -framework AudioToolbox -framework CoreAudioKit -framework CoreAudio \
  -o "$APP/Contents/MacOS/AU Bridge" 2> build-errors.txt || { echo "FAILED to build the app, see mac/build-errors.txt (aubridge-cli still works)"; cat build-errors.txt | head -40; exit 1; }
mkdir -p "$APP/Contents/Resources"
if [ ! -f AUBridge.icns ] && command -v iconutil >/dev/null; then   # icon: made from icon1024.png with the tools that come with macOS
  rm -rf AUBridge.iconset; mkdir AUBridge.iconset
  for s in 16 32 128 256 512; do sips -z $s $s icon1024.png --out AUBridge.iconset/icon_${s}x${s}.png >/dev/null; d=$((s*2)); sips -z $d $d icon1024.png --out AUBridge.iconset/icon_${s}x${s}@2x.png >/dev/null; done
  iconutil -c icns AUBridge.iconset -o AUBridge.icns; rm -rf AUBridge.iconset
fi
[ -f AUBridge.icns ] && cp AUBridge.icns "$APP/Contents/Resources/"
cp Info.plist "$APP/Contents/Info.plist"
codesign --force --sign - "$APP" 2>/dev/null || true
echo "OK  $APP"
echo "Run:  open \"$APP\"   (first start: allow incoming connections and Local Network access)"
