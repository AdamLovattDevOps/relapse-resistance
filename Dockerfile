# Reproducible build environment for the native port and the offline tools.
# No SteamOS, distrobox or any machine-specific setup required.
#
#   docker build -t relapse-build .
#   docker run --rm -v "$PWD":/work relapse-build make -C port            # Linux binary
#   docker run --rm -v "$PWD":/work relapse-build make -C port windows   # static .exe
#   docker run --rm -v "$PWD":/work relapse-build tools/build_appimage.sh
#
# The extraction/pack tools run in it too:
#   docker run --rm -v "$PWD":/work relapse-build \
#       python3 tools/unity2_extract.py extracted/Payload/Relapse.app/Data assets
#
# The Windows target expects a mingw build of SDL2 under
# port/vendor/win/SDL2-2.30.9/ (see port/Makefile) - download the
# SDL2-devel-2.30.9-mingw tarball from libsdl.org and unpack it there.
FROM ubuntu:24.04
RUN apt-get update && apt-get install -y --no-install-recommends \
        g++ make pkg-config libsdl2-dev libgl-dev \
        mingw-w64 \
        python3 python3-pip python3-pil \
        curl ca-certificates file squashfs-tools \
    && rm -rf /var/lib/apt/lists/* \
    && pip3 install --no-cache-dir --break-system-packages UnityPy texture2ddecoder
WORKDIR /work
