#!/bin/bash
# Build the Linux AppImage. SDL2 is bundled; the GL stack deliberately is not,
# since graphics drivers must come from the host.
set -e
cd "$(dirname "$(readlink -f "$0")")/.." || exit 1
DIST=dist
APPDIR=$DIST/AppDir

[ -x port/relapse ] || { echo "build port/relapse first"; exit 1; }
[ -x $DIST/appimagetool ] || {
    mkdir -p $DIST
    curl -sL -o $DIST/appimagetool \
        https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage
    chmod +x $DIST/appimagetool
}

rm -rf $APPDIR
mkdir -p $APPDIR/usr/bin $APPDIR/usr/lib \
         $APPDIR/usr/share/applications $APPDIR/usr/share/icons/hicolor/256x256/apps
cp port/relapse $APPDIR/usr/bin/
cp -r port/data $APPDIR/usr/bin/data
for lib in $(ldd port/relapse | awk '/libSDL2/ {print $3}'); do
    cp -L "$lib" $APPDIR/usr/lib/
done

# the bundle's Icon.png is a CgBI (iOS-optimised) PNG that standard decoders
# reject, so the icon comes from iTunesArtwork instead
./venv/bin/python - <<'PY'
from PIL import Image
im = Image.open("media/iTunesArtwork.jpg").convert("RGB").resize((256, 256), Image.LANCZOS)
im.save("dist/AppDir/usr/share/icons/hicolor/256x256/apps/relapse-resistance.png")
im.save("dist/AppDir/relapse-resistance.png")
PY

cat > $APPDIR/relapse-resistance.desktop <<'DESK'
[Desktop Entry]
Type=Application
Name=Relapse: Resistance
Comment=Native port of the 2009 Eminem iPhone game
Exec=relapse-resistance
Icon=relapse-resistance
Categories=Game;
Terminal=false
DESK
cp $APPDIR/relapse-resistance.desktop $APPDIR/usr/share/applications/

cat > $APPDIR/AppRun <<'RUN'
#!/bin/bash
HERE="$(dirname "$(readlink -f "$0")")"
export LD_LIBRARY_PATH="$HERE/usr/lib:${LD_LIBRARY_PATH}"
cd "$HERE/usr/bin" || exit 1
exec "$HERE/usr/bin/relapse" --data "$HERE/usr/bin/data" "$@"
RUN
chmod +x $APPDIR/AppRun

ARCH=x86_64 $DIST/appimagetool $APPDIR $DIST/Relapse-Resistance-x86_64.AppImage
ls -la $DIST/*.AppImage
