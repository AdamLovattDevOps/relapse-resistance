// Shared foundation: GL entry points, matrix/vector maths, and the primitive
// structs both the level pak and the player pak are built from.
#pragma once

#include <SDL2/SDL.h>
// Android and iOS are the targets we ship on GLES; iOS is spelled with our own
// define because Apple's TARGET_OS_IPHONE needs a header to be included first.
// Do not test SDL_VIDEO_OPENGL_ES2 here: SDL's Windows build defines it too,
// for its optional ANGLE path, and mingw has no GLES headers to satisfy the
// include. On iOS, SDL_opengl.h would pull in the desktop OpenGL/gl.h, which
// does not exist there at all.
#if defined(__ANDROID__) || defined(RR_IOS)
#define RR_GLES 1
#include <SDL2/SDL_opengles2.h>
#else
#include <SDL2/SDL_opengl.h>
#endif

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// ---------------------------------------------------------------- GL loader

#define GL_FUNCS \
    X(void, glGenVertexArrays, (GLsizei, GLuint *)) \
    X(void, glBindVertexArray, (GLuint)) \
    X(void, glGenBuffers, (GLsizei, GLuint *)) \
    X(void, glBindBuffer, (GLenum, GLuint)) \
    X(void, glBufferData, (GLenum, ptrdiff_t, const void *, GLenum)) \
    X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    X(void, glVertexAttribIPointer, (GLuint, GLint, GLenum, GLsizei, const void *)) \
    X(void, glEnableVertexAttribArray, (GLuint)) \
    X(GLuint, glCreateShader, (GLenum)) \
    X(void, glShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) \
    X(void, glCompileShader, (GLuint)) \
    X(void, glGetShaderiv, (GLuint, GLenum, GLint *)) \
    X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *)) \
    X(GLuint, glCreateProgram, (void)) \
    X(void, glAttachShader, (GLuint, GLuint)) \
    X(void, glLinkProgram, (GLuint)) \
    X(void, glGetProgramiv, (GLuint, GLenum, GLint *)) \
    X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *)) \
    X(void, glUseProgram, (GLuint)) \
    X(GLint, glGetUniformLocation, (GLuint, const char *)) \
    X(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    X(void, glUniform4fv, (GLint, GLsizei, const GLfloat *)) \
    X(void, glUniform3fv, (GLint, GLsizei, const GLfloat *)) \
    X(void, glUniform2fv, (GLint, GLsizei, const GLfloat *)) \
    X(void, glUniform1f, (GLint, GLfloat)) \
    X(void, glUniform1i, (GLint, GLint)) \
    X(void, glActiveTexture, (GLenum)) \
    X(void, glGenerateMipmap, (GLenum))

#define X(ret, name, args) typedef ret(APIENTRY *PFN_##name) args; static PFN_##name p_##name;
GL_FUNCS
#undef X
#define glGenVertexArrays p_glGenVertexArrays
#define glBindVertexArray p_glBindVertexArray
#define glGenBuffers p_glGenBuffers
#define glBindBuffer p_glBindBuffer
#define glBufferData p_glBufferData
#define glVertexAttribPointer p_glVertexAttribPointer
#define glVertexAttribIPointer p_glVertexAttribIPointer
#define glEnableVertexAttribArray p_glEnableVertexAttribArray
#define glCreateShader p_glCreateShader
#define glShaderSource p_glShaderSource
#define glCompileShader p_glCompileShader
#define glGetShaderiv p_glGetShaderiv
#define glGetShaderInfoLog p_glGetShaderInfoLog
#define glCreateProgram p_glCreateProgram
#define glAttachShader p_glAttachShader
#define glLinkProgram p_glLinkProgram
#define glGetProgramiv p_glGetProgramiv
#define glGetProgramInfoLog p_glGetProgramInfoLog
#define glUseProgram p_glUseProgram
#define glGetUniformLocation p_glGetUniformLocation
#define glUniformMatrix4fv p_glUniformMatrix4fv
#define glUniform4fv p_glUniform4fv
#define glUniform3fv p_glUniform3fv
#define glUniform2fv p_glUniform2fv
#define glUniform1f p_glUniform1f
#define glUniform1i p_glUniform1i
#define glActiveTexture p_glActiveTexture
#define glGenerateMipmap p_glGenerateMipmap

#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STATIC_DRAW 0x88E4
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE1 0x84C1
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#define GL_STREAM_DRAW 0x88E0
#define GL_UNSIGNED_SHORT_5_6_5 0x8363
#endif

static bool load_gl() {
#define X(ret, name, args) \
    p_##name = (PFN_##name)SDL_GL_GetProcAddress(#name); \
    if (!p_##name) { SDL_Log("missing GL entry point: %s", #name); return false; }
    GL_FUNCS
#undef X
    return true;
}

// ---------------------------------------------------------------- maths

struct Vec3 { float x, y, z; };
// Mathf.SmoothDamp, exactly as Unity implements it: a critically damped spring
// that approaches the target asymptotically rather than ramping to it linearly.
// Both ActorController.Update (player walk speed, smoothTime 0.15, no speed
// cap) and TargetCameraFollower.LateUpdate (camera x/y/z, capped at
// maxCameraVelocity) run through it, so the port needs the same curve to move
// and frame the same way. `vel` is the caller's persistent state.
static inline float smooth_damp(float current, float target, float &vel,
                                float smooth_time, float max_speed, float dt) {
    if (dt <= 0.0f) return current;    // Time.timeScale == 0, i.e. paused
    smooth_time = std::fmax(0.0001f, smooth_time);
    float omega = 2.0f / smooth_time;
    float x = omega * dt;
    float e = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
    float original_to = target;
    float change = current - target;
    float max_change = max_speed * smooth_time;
    change = std::fmax(-max_change, std::fmin(max_change, change));
    target = current - change;
    float temp = (vel + omega * change) * dt;
    vel = (vel - omega * temp) * e;
    float out = target + (change + temp) * e;
    if ((original_to - current > 0.0f) == (out > original_to)) {   // no overshoot
        out = original_to;
        vel = (out - original_to) / dt;
    }
    return out;
}

// Mathf.SmoothStep: Hermite interpolation, used by ElevatorDoorOpener to slide
// the two panels apart over its two-second timer.
static inline float smooth_step(float from, float to, float t) {
    t = std::fmax(0.0f, std::fmin(1.0f, t));
    t = -2.0f * t * t * t + 3.0f * t * t;
    return to * t + from * (1.0f - t);
}

static inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
static inline Vec3 normalize(Vec3 v) {
    float l = std::sqrt(dot(v, v));
    return l > 0.0f ? Vec3{v.x / l, v.y / l, v.z / l} : v;
}

struct Mat4 { float m[16]; };   // column-major, matching the packer

static inline Mat4 mat_identity() {
    Mat4 r{};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

static inline Mat4 mat_mul(const Mat4 &a, const Mat4 &b) {
    Mat4 r{};
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

static inline Mat4 mat_from_quat(const float *q) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    Mat4 r = mat_identity();
    r.m[0] = 1 - 2 * (y * y + z * z); r.m[1] = 2 * (x * y + z * w); r.m[2] = 2 * (x * z - y * w);
    r.m[4] = 2 * (x * y - z * w); r.m[5] = 1 - 2 * (x * x + z * z); r.m[6] = 2 * (y * z + x * w);
    r.m[8] = 2 * (x * z + y * w); r.m[9] = 2 * (y * z - x * w); r.m[10] = 1 - 2 * (x * x + y * y);
    return r;
}

static inline Mat4 mat_trs(Vec3 pos, const float *quat, Vec3 scale) {
    Mat4 r = mat_from_quat(quat);
    for (int c = 0; c < 3; c++) {
        float s = c == 0 ? scale.x : (c == 1 ? scale.y : scale.z);
        for (int row = 0; row < 3; row++) r.m[c * 4 + row] *= s;
    }
    r.m[12] = pos.x; r.m[13] = pos.y; r.m[14] = pos.z;
    return r;
}

static inline Mat4 mat_translate(Vec3 p) {
    Mat4 r = mat_identity();
    r.m[12] = p.x; r.m[13] = p.y; r.m[14] = p.z;
    return r;
}

static inline Mat4 mat_rotate_y(float radians) {
    Mat4 r = mat_identity();
    float c = std::cos(radians), s = std::sin(radians);
    r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c;
    return r;
}

static inline Mat4 mat_perspective(float fovy_deg, float aspect, float znear, float zfar) {
    float f = 1.0f / std::tan(fovy_deg * 3.14159265f / 360.0f);
    Mat4 r{};
    r.m[0] = f / aspect;
    r.m[5] = f;
    r.m[10] = (zfar + znear) / (znear - zfar);
    r.m[11] = -1.0f;
    r.m[14] = (2.0f * zfar * znear) / (znear - zfar);
    return r;
}

static inline Mat4 mat_ortho(float l, float r_, float b, float t) {
    Mat4 r = mat_identity();
    r.m[0] = 2.0f / (r_ - l);
    r.m[5] = 2.0f / (t - b);
    r.m[10] = -1.0f;
    r.m[12] = -(r_ + l) / (r_ - l);
    r.m[13] = -(t + b) / (t - b);
    return r;
}

static inline Mat4 mat_look_at(Vec3 eye, Vec3 at, Vec3 up) {
    Vec3 f = normalize(at - eye), s = normalize(cross(f, up)), u = cross(s, f);
    Mat4 r = mat_identity();
    r.m[0] = s.x; r.m[4] = s.y; r.m[8] = s.z;
    r.m[1] = u.x; r.m[5] = u.y; r.m[9] = u.z;
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
    r.m[12] = -dot(s, eye); r.m[13] = -dot(u, eye); r.m[14] = dot(f, eye);
    return r;
}

// ---------------------------------------------------------------- primitives

struct Vertex { float px, py, pz, nx, ny, nz, u, v; };

struct Texture {
    std::string name;
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> rgba;
    GLuint id = 0;
};

struct Cursor {
    const uint8_t *p, *end;
    template <class T> T read() {
        T v{};
        if (p + sizeof(T) > end) { SDL_Log("pak: truncated read"); return v; }
        std::memcpy(&v, p, sizeof(T));
        p += sizeof(T);
        return v;
    }
    void read_bytes(void *dst, size_t n) {
        if (p + n > end) { SDL_Log("pak: truncated block"); return; }
        std::memcpy(dst, p, n);
        p += n;
    }
    std::string read_name() {
        char buf[64];
        read_bytes(buf, 64);
        buf[63] = 0;
        return std::string(buf);
    }
};

static inline GLuint upload_texture(Texture &t) {
    glGenTextures(1, &t.id);
    glBindTexture(GL_TEXTURE_2D, t.id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)t.w, (GLsizei)t.h, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, t.rgba.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenerateMipmap(GL_TEXTURE_2D);
    return t.id;
}

// Shaders are written once; only the version/precision preamble differs.
#ifdef RR_GLES
#define RR_GLSL_VERSION "#version 300 es\nprecision highp float;\nprecision highp int;\n"
#else
#define RR_GLSL_VERSION "#version 330 core\n"
#endif

static inline GLuint compile_shader(GLenum type, const char *body) {
    const char *parts[2] = {RR_GLSL_VERSION, body};
    GLuint s = glCreateShader(type);
    glShaderSource(s, 2, parts, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        SDL_Log("shader compile failed: %s", log);
        return 0;
    }
    return s;
}

static inline GLuint link_program(const char *vs_src, const char *fs_src) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    if (!vs || !fs) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        SDL_Log("program link failed: %s", log);
        return 0;
    }
    return p;
}
