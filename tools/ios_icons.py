#!/usr/bin/env python3
"""Write the app-bundle icon set from the original iTunesArtwork.

    ios_icons.py media/iTunesArtwork.jpg dist/ios/Payload/Relapse.app

No asset catalog: the sizes go in the bundle root as Icon-<px>.png and are
listed in Info.plist under CFBundleIconFiles, which is the pre-catalog scheme
iOS still honours - and the only one that can be produced without actool.
"""
import sys
from PIL import Image

SIZES = [76, 120, 152, 167, 180]


def main(src, app_dir):
    art = Image.open(src).convert("RGB")
    for px in SIZES:
        art.resize((px, px), Image.LANCZOS).save(f"{app_dir}/Icon-{px}.png")
    print(f"icons: {', '.join(str(s) for s in SIZES)}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
