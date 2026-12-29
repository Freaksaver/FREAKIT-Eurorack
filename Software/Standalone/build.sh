#!/bin/sh
set -eu
cd "$(dirname "$0")/../GUI"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 -DFREAKIT_EURO_STANDARD=ON -DCMAKE_C_COMPILER=clang "$@"
cmake --build build --target lxr_bridge lxr_sequencer
firmware=$(sed -n 's/^LXR_FIRMWARE_DIR:PATH=//p' build/CMakeCache.txt)
info=../Standalone/Info.plist
name=$(plutil -extract CFBundleName raw "$info")
destination="$PWD/build/$name.app"
staging=$(mktemp -d "${TMPDIR:-/tmp}/lxr-editor.XXXXXX")
trap 'rm -rf "$staging"' EXIT
APP="$staging/$name.app"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp Resources/LXRStandalone.icns "$APP/Contents/Resources/"
cp "$info" "$APP/Contents/Info.plist"
notices="$APP/Contents/Resources/Licenses"
mkdir -p "$notices"
cp ../Standalone/NOTICES.txt "$firmware/LICENSE" "$notices/"
cp "$firmware/NOTICE.md" "$notices/"
cp ../../Releases/Eurorack/templates/FREAKIT.txt "$notices/"
cp ../Standalone/Credits.rtf "$APP/Contents/Resources/"
set --
if grep -q '^FREAKIT_EURO_STANDARD:BOOL=ON$' build/CMakeCache.txt; then
    set -- -D FREAKIT_EURO_STANDARD -Xcc -DFREAKIT_EURO_STANDARD=1
fi
xcrun swiftc "$@" -parse-as-library -O -target "$(uname -m)-apple-macosx14.0" -module-cache-path "$PWD/build/swift-cache" -Xcc "-I$firmware/Core/Inc" -import-objc-header StandaloneBridge.h StockKit.swift StockCatalog.swift StockEditor.swift KitFile.swift VirtualSD.swift PerformanceScenes.swift PerformUI.swift VstUI.swift MidiInput.swift MidiConfig.swift MidiConfigPanel.swift Editor.swift EditorControls.swift EditorUI.swift PresetManager.swift KitManager.swift SampleLibrary.swift SequencerUI.swift build/liblxr_bridge.a build/liblxr_sequencer.a -Xlinker -dead_strip -lc++ -framework SwiftUI -framework AVFoundation -framework AppKit -framework CoreMIDI -o "$APP/Contents/MacOS/LXRPerformanceScenes"
# Sign off the workspace volume, where Finder metadata can invalidate a bundle.
codesign --force --sign - "$APP"
codesign --verify --strict "$APP"
if [ -e "$destination" ]; then
    mv "$destination" "$staging/Previous.app"
fi
if ! ditto --norsrc --noextattr "$APP" "$destination"; then
    if [ -e "$destination" ]; then mv "$destination" "$staging/Incomplete.app"; fi
    if [ -e "$staging/Previous.app" ]; then mv "$staging/Previous.app" "$destination"; fi
    exit 1
fi
