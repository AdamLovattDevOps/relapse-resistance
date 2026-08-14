// Shared game assets: sprite atlases (HUD + enemies) and decoded audio, plus
// the sprite batch and audio mixer built on top of them.
#pragma once

#include "mathutil.h"

#include <map>

struct SpriteRect {
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    uint32_t w = 0, h = 0;
};

struct Atlas {
    std::string name;
    Texture texture;
    std::map<std::string, SpriteRect> rects;

    const SpriteRect *find(const std::string &n) const {
        auto it = rects.find(n);
        return it == rects.end() ? nullptr : &it->second;
    }
};

struct Sound {
    std::string name;
    std::vector<int16_t> pcm;
};

struct GamePak {
    std::vector<Atlas> atlases;
    std::vector<Sound> sounds;
    uint32_t rate = 22050;

    Atlas *atlas(const std::string &n) {
        for (auto &a : atlases)
            if (a.name == n) return &a;
        return nullptr;
    }
    const Sound *sound(const std::string &n) const {
        for (auto &s : sounds)
            if (s.name == n) return &s;
        return nullptr;
    }
};

static bool load_gamepak(const char *path, GamePak &out) {
    SDL_RWops *f = SDL_RWFromFile(path, "rb");
    if (!f) { SDL_Log("cannot open %s", path); return false; }
    Sint64 size = SDL_RWsize(f);
    std::vector<uint8_t> data((size_t)size);
    SDL_RWread(f, data.data(), 1, (size_t)size);
    SDL_RWclose(f);

    Cursor c{data.data(), data.data() + data.size()};
    char magic[4];
    c.read_bytes(magic, 4);
    if (std::memcmp(magic, "RRGP", 4) != 0) { SDL_Log("%s: bad magic", path); return false; }
    if (c.read<uint32_t>() != 1) { SDL_Log("%s: bad version", path); return false; }

    uint32_t na = c.read<uint32_t>();
    out.atlases.resize(na);
    for (auto &a : out.atlases) {
        a.name = c.read_name();
        a.texture.name = a.name;
        a.texture.w = c.read<uint32_t>();
        a.texture.h = c.read<uint32_t>();
        a.texture.rgba.resize((size_t)a.texture.w * a.texture.h * 4);
        c.read_bytes(a.texture.rgba.data(), a.texture.rgba.size());
        uint32_t nr = c.read<uint32_t>();
        for (uint32_t i = 0; i < nr; i++) {
            std::string n = c.read_name();
            SpriteRect r;
            r.u0 = c.read<float>();
            r.v0 = c.read<float>();
            r.u1 = c.read<float>();
            r.v1 = c.read<float>();
            r.w = c.read<uint32_t>();
            r.h = c.read<uint32_t>();
            a.rects[n] = r;
        }
    }

    out.rate = c.read<uint32_t>();
    uint32_t ns = c.read<uint32_t>();
    out.sounds.resize(ns);
    for (auto &s : out.sounds) {
        s.name = c.read_name();
        uint32_t n = c.read<uint32_t>();
        s.pcm.resize(n);
        c.read_bytes(s.pcm.data(), (size_t)n * 2);
    }
    return true;
}

// ---------------------------------------------------------------- audio

struct Voice {
    const Sound *sound = nullptr;
    size_t cursor = 0;
    float volume = 1.0f;
    bool loop = false;
    bool active = false;
};

struct Mixer {
    SDL_AudioDeviceID device = 0;
    bool log_plays = false;      // --log-audio: name every sound as it starts
    std::vector<Voice> voices;
    SDL_mutex *lock = nullptr;

    void init(uint32_t rate) {
        voices.resize(16);
        lock = SDL_CreateMutex();
        SDL_AudioSpec want{}, have{};
        want.freq = (int)rate;
        want.format = AUDIO_S16SYS;
        want.channels = 1;
        want.samples = 1024;
        want.callback = &Mixer::callback;
        want.userdata = this;
        device = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (!device) {
            SDL_Log("audio unavailable: %s", SDL_GetError());
            return;
        }
        SDL_Log("audio: driver=%s device=%u %d Hz, %d ch, format 0x%04x, %d samples",
                SDL_GetCurrentAudioDriver(), (unsigned)device, have.freq,
                have.channels, have.format, have.samples);
        SDL_PauseAudioDevice(device, 0);
    }

    static void callback(void *user, Uint8 *stream, int len) {
        Mixer *m = (Mixer *)user;
        int16_t *out = (int16_t *)stream;
        int samples = len / 2;
        std::memset(stream, 0, (size_t)len);
        SDL_LockMutex(m->lock);
        for (auto &v : m->voices) {
            if (!v.active || !v.sound) continue;
            for (int i = 0; i < samples; i++) {
                if (v.cursor >= v.sound->pcm.size()) {
                    if (!v.loop) { v.active = false; break; }
                    v.cursor = 0;
                }
                int mixed = out[i] + (int)(v.sound->pcm[v.cursor++] * v.volume);
                out[i] = (int16_t)(mixed > 32767 ? 32767 : (mixed < -32768 ? -32768 : mixed));
            }
        }
        SDL_UnlockMutex(m->lock);
    }

    int play(const Sound *s, float volume = 1.0f, bool loop = false) {
        if (s && log_plays)
            SDL_Log("SFX %s%s vol=%.2f", s->name.c_str(), loop ? " (loop)" : "", volume);
        if (!s || !device) return -1;
        SDL_LockMutex(lock);
        int slot = -1;
        for (size_t i = 0; i < voices.size(); i++)
            if (!voices[i].active) { slot = (int)i; break; }
        if (slot >= 0) voices[slot] = {s, 0, volume, loop, true};
        else SDL_Log("no free voice for %s", s->name.c_str());
        SDL_UnlockMutex(lock);
        return slot;
    }

    void stop(int slot) {
        if (slot < 0 || (size_t)slot >= voices.size()) return;
        SDL_LockMutex(lock);
        voices[slot].active = false;
        SDL_UnlockMutex(lock);
    }
};

// ---------------------------------------------------------------- sprites

static const char *SPRITE_VS = R"(#version 330 core
layout(location=0) in vec3 a_pos;
layout(location=1) in vec2 a_uv;
layout(location=2) in vec4 a_color;
uniform mat4 u_viewproj;
out vec2 v_uv;
out vec4 v_color;
void main() {
    v_uv = a_uv;
    v_color = a_color;
    gl_Position = u_viewproj * vec4(a_pos, 1.0);
}
)";

static const char *SPRITE_FS = R"(#version 330 core
in vec2 v_uv;
in vec4 v_color;
uniform sampler2D u_tex;
out vec4 frag;
void main() {
    vec4 c = texture(u_tex, v_uv) * v_color;
    if (c.a < 0.02) discard;
    frag = c;
}
)";

struct SpriteVertex { float x, y, z, u, v, r, g, b, a; };

struct SpriteBatch {
    GLuint vao = 0, vbo = 0, program = 0;
    GLint u_viewproj = -1, u_tex = -1;
    std::vector<SpriteVertex> verts;
    GLuint current_texture = 0;

    void init() {
        program = link_program(SPRITE_VS, SPRITE_FS);
        u_viewproj = glGetUniformLocation(program, "u_viewproj");
        u_tex = glGetUniformLocation(program, "u_tex");
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SpriteVertex), (void *)0);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(SpriteVertex), (void *)12);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(SpriteVertex), (void *)20);
        for (int i = 0; i < 3; i++) glEnableVertexAttribArray(i);
        glBindVertexArray(0);
    }

    void begin(const Mat4 &viewproj, GLuint texture) {
        flush();
        glDisable(GL_CULL_FACE);
        current_texture = texture;
        glUseProgram(program);
        glUniformMatrix4fv(u_viewproj, 1, GL_FALSE, viewproj.m);
        glUniform1i(u_tex, 0);
    }

    // x0,y0 = lower-left in the target space; flip_x mirrors the sprite
    void quad(float x0, float y0, float x1, float y1, float z, const SpriteRect &r,
              bool flip_x = false, float cr = 1, float cg = 1, float cb = 1, float ca = 1) {
        float u0 = flip_x ? r.u1 : r.u0, u1 = flip_x ? r.u0 : r.u1;
        SpriteVertex a{x0, y0, z, u0, r.v0, cr, cg, cb, ca};
        SpriteVertex b{x1, y0, z, u1, r.v0, cr, cg, cb, ca};
        SpriteVertex c{x1, y1, z, u1, r.v1, cr, cg, cb, ca};
        SpriteVertex d{x0, y1, z, u0, r.v1, cr, cg, cb, ca};
        verts.push_back(a); verts.push_back(b); verts.push_back(c);
        verts.push_back(a); verts.push_back(c); verts.push_back(d);
    }

    void flush() {
        if (verts.empty()) return;
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, current_texture);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER,
                     (ptrdiff_t)(verts.size() * sizeof(SpriteVertex)),
                     verts.data(), GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, (GLsizei)verts.size());
        verts.clear();
        glEnable(GL_CULL_FACE);
    }
};
