#!/bin/bash
# Sestaví, zabalí a zkontroluje macOS balíček. Používá ho i GitHub Actions
# (release.yml), takže lokální a vydaný .dmg vznikají stejným postupem.
#
#   scripts/build-macos-app.sh [--test]
#
# Výstup: dist/PictureViewer.app a dist/PictureViewer-<verze>-macOS-<arch>.dmg
#
# Potřebuje oficiální Qt (výchozí ~/Qt/6.12.1/macos, jiné místo přes QT_DIR).
# Qt z Homebrew stačí na vývoj, ale na balíček ne: jeho knihovny jsou sestavené
# jen pro verzi macOS a procesor počítače, na kterém jsou nainstalované.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
qt="${QT_DIR:-$HOME/Qt/6.12.1/macos}"
build="$root/build/macos-package"
dist="$root/dist"
app="$dist/PictureViewer.app"

fail() { echo "ERROR: $1" >&2; exit 1; }

testing=OFF
case "${1:-}" in
    '')     ;;
    --test) testing=ON ;;
    *)      fail "Unknown argument: $1" ;;
esac

[ -x "$qt/bin/macdeployqt" ] || fail "Qt not found in $qt (set QT_DIR)."

# Univerzální aplikace, pokud ji použité Qt umožňuje.
archs="$(lipo -archs "$qt/lib/QtCore.framework/QtCore")"
case "$archs" in
    *' '*) suffix=universal ;;
    *)     suffix="$archs" ;;
esac

export CMAKE_BUILD_PARALLEL_LEVEL="${CMAKE_BUILD_PARALLEL_LEVEL:-$(sysctl -n hw.ncpu)}"

echo "== Build ($archs)"
rm -rf "$build"
cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$qt" \
    -DCMAKE_OSX_ARCHITECTURES="${archs// /;}" -DBUILD_TESTING="$testing"
cmake --build "$build"

if [ "$testing" = ON ]; then
    echo "== Test"
    ctest --test-dir "$build" --parallel 2 --output-on-failure
fi

echo "== Package"
mkdir -p "$dist"
rm -rf "$app"
cp -R "$build/PictureViewer.app" "$app"

# Pluginy jen podle seznamu: macdeployqt by přidal i databázové ovladače, které
# hledají cizí knihovny (PostgreSQL, ODBC). Knihovny pro ně si dohledá sám.
plugins=(
    platforms/libqcocoa
    styles/libqmacstyle
    imageformats/libq{gif,icns,ico,jpeg,macheif,macjp2,svg,tga,tiff,wbmp,webp}
    multimedia/lib{ffmpeg,darwin}mediaplugin
    sqldrivers/libqsqlite
    tls/libqsecuretransportbackend
)
for plugin in "${plugins[@]}"; do
    mkdir -p "$app/Contents/PlugIns/${plugin%/*}"
    cp "$qt/plugins/$plugin.dylib" "$app/Contents/PlugIns/${plugin%/*}/"
done
printf '[Paths]\nPlugins = PlugIns\n' > "$app/Contents/Resources/qt.conf"
"$qt/bin/macdeployqt" "$app" -no-plugins
codesign --force --deep --sign - --preserve-metadata=entitlements "$app"

echo "== Verify"
codesign --verify --deep --strict "$app"
plutil -lint "$app/Contents/Info.plist"
min_system="$(plutil -extract LSMinimumSystemVersion raw "$app/Contents/Info.plist")"
bad=0
while IFS= read -r binary; do
    file -b "$binary" | grep -q Mach-O || continue
    name="${binary#"$app/Contents/"}"

    [ "$(lipo -archs "$binary")" = "$archs" ] \
        || { echo "Wrong architectures: $name"; bad=1; }

    # Vše mimo systém musí být uvnitř balíčku.
    while IFS= read -r dep; do
        case "$dep" in
            /System/Library/* | /usr/lib/*) ;;
            @rpath/* | @loader_path/* | @executable_path/../Frameworks/*)
                dep="${dep#@executable_path/../Frameworks/}"
                [ -e "$app/Contents/Frameworks/${dep#@*/}" ] \
                    || { echo "Missing dependency of $name: $dep"; bad=1; } ;;
            *) echo "External dependency of $name: $dep"; bad=1 ;;
        esac
    done < <(otool -L "$binary" | awk '/^\t/ { print $1 }' | sort -u)

    # A nesmí vyžadovat novější systém, než slibuje Info.plist.
    while IFS= read -r minos; do
        [ "$(printf '%s\n%s\n' "$minos" "$min_system" | sort -V | tail -1)" = "$min_system" ] \
            || { echo "$name requires macOS $minos, Info.plist says $min_system"; bad=1; }
    done < <(otool -l "$binary" | awk '$1 == "minos" { print $2 }' | sort -u)
done < <(find "$app/Contents" -type f)
[ "$bad" -eq 0 ] || fail "The bundle is not self-contained."

# release.yml před sestavením vymění avcodec z Qt za vlastní (build-ffmpeg.sh).
grep -q -- --enable-libdav1d "$app/Contents/Frameworks/libavcodec.63.dylib" \
    || echo "WARNING: FFmpeg from Qt has no software AV1 decoder, AV1 needs hardware support." >&2

echo "== Disk image"
version="$(plutil -extract CFBundleShortVersionString raw "$app/Contents/Info.plist")"
dmg="$dist/PictureViewer-$version-macOS-$suffix.dmg"
staging="$build/dmg"
mkdir "$staging"
cp -R "$app" "$staging/"
ln -s /Applications "$staging/Applications"
hdiutil create -volname "PictureViewer $version" -srcfolder "$staging" \
    -ov -format UDZO "$dmg"
rm -rf "$staging"

du -sh "$app" "$dmg"

cat <<EOF

The app is not signed with a Developer ID. After copying it to /Applications,
allow the first launch in System Settings > Privacy & Security > Open Anyway,
or run: xattr -dr com.apple.quarantine /Applications/PictureViewer.app
EOF
