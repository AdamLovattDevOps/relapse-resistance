LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)

LOCAL_MODULE := main

SDL_PATH := ../SDL

# jni/SDL2 is a symlink to SDL/include so that <SDL2/SDL.h> resolves the same
# way it does on desktop and Windows
LOCAL_C_INCLUDES := $(LOCAL_PATH)/$(SDL_PATH)/include $(LOCAL_PATH)/..

LOCAL_SRC_FILES := main.cpp

LOCAL_CPPFLAGS := -std=c++17 -O2 -fexceptions

LOCAL_SHARED_LIBRARIES := SDL2

# GLESv3 for the shaders; the rest is SDL's usual Android set
LOCAL_LDLIBS := -lGLESv3 -lGLESv2 -lOpenSLES -llog -landroid

include $(BUILD_SHARED_LIBRARY)
