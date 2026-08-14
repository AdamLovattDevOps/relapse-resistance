# Maximum device coverage: 64- and 32-bit ARM for phones and handhelds,
# plus x86_64/x86 for Chromebooks and emulators.
APP_ABI := arm64-v8a armeabi-v7a x86_64 x86

APP_STL := c++_static

# GLES 3.0 needs API 18; 21 is the practical floor for modern devices
APP_PLATFORM := android-21
