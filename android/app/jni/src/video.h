// Cutscene playback. The shipped .m4v files are H.264; tools/pack_video.py
// decodes them offline to RGB565 frames plus PCM audio, so playback here is a
// texture upload per frame and one mixer voice.
#pragma once

#include "gamepak.h"

struct Video {
    std::string name;
    uint32_t width = 0, height = 0, fps = 12, frame_count = 0;
    std::vector<uint8_t> frames;   // RGB565, frame_count * width * height * 2
    Sound audio;                   // decoded alongside, same rate as the mixer
};

struct VideoPak {
    std::vector<Video> videos;
    uint32_t rate = 22050;

    const Video *find(const std::string &n) const {
        for (auto &v : videos)
            if (v.name == n) return &v;
        return nullptr;
    }
};

static bool load_videopak(const char *path, VideoPak &out) {
    SDL_RWops *f = SDL_RWFromFile(path, "rb");
    if (!f) { SDL_Log("no video pak at %s (cutscenes disabled)", path); return false; }
    Sint64 size = SDL_RWsize(f);
    std::vector<uint8_t> data((size_t)size);
    SDL_RWread(f, data.data(), 1, (size_t)size);
    SDL_RWclose(f);

    Cursor c{data.data(), data.data() + data.size()};
    char magic[4];
    c.read_bytes(magic, 4);
    if (std::memcmp(magic, "RRVD", 4) != 0) { SDL_Log("%s: bad magic", path); return false; }
    if (c.read<uint32_t>() != 1) { SDL_Log("%s: bad version", path); return false; }
    out.rate = c.read<uint32_t>();
    uint32_t n = c.read<uint32_t>();
    out.videos.resize(n);
    for (auto &v : out.videos) {
        v.name = c.read_name();
        v.width = c.read<uint32_t>();
        v.height = c.read<uint32_t>();
        v.fps = c.read<uint32_t>();
        v.frame_count = c.read<uint32_t>();
        uint32_t bytes = c.read<uint32_t>();
        v.frames.resize(bytes);
        c.read_bytes(v.frames.data(), bytes);
        uint32_t samples = c.read<uint32_t>();
        v.audio.name = v.name;
        v.audio.pcm.resize(samples);
        c.read_bytes(v.audio.pcm.data(), (size_t)samples * 2);
    }
    return true;
}

// A single reusable texture the current frame is uploaded into.
struct VideoPlayer {
    const Video *video = nullptr;
    GLuint texture = 0;
    float time = 0.0f;
    int uploaded_frame = -1;
    int voice = -1;

    bool playing() const { return video != nullptr; }

    void start(const Video *v, Mixer &mixer, float volume) {
        video = v;
        time = 0.0f;
        uploaded_frame = -1;
        if (!v) return;
        if (!texture) {
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        if (!v->audio.pcm.empty()) voice = mixer.play(&v->audio, volume);
    }

    void stop(Mixer &mixer) {
        if (voice >= 0) mixer.stop(voice);
        voice = -1;
        video = nullptr;
    }

    // returns false once the clip has finished
    bool update(float dt) {
        if (!video) return false;
        time += dt;
        int frame = (int)(time * (float)video->fps);
        if (frame >= (int)video->frame_count) return false;
        if (frame != uploaded_frame) {
            uploaded_frame = frame;
            size_t stride = (size_t)video->width * video->height * 2;
            glBindTexture(GL_TEXTURE_2D, texture);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, (GLsizei)video->width,
                         (GLsizei)video->height, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5,
                         video->frames.data() + (size_t)frame * stride);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        }
        return true;
    }

    // draw into the original 480x320 screen space
    void draw(SpriteBatch &sprites, const Mat4 &ortho) {
        if (!video) return;
        SpriteRect r;
        r.u0 = 0.0f; r.u1 = 1.0f;
        r.v0 = 1.0f; r.v1 = 0.0f;   // raw frames are top-down
        sprites.begin(ortho, texture);
        sprites.quad(0.0f, 320.0f, 480.0f, 0.0f, 0.0f, r);
        sprites.flush();
    }
};
