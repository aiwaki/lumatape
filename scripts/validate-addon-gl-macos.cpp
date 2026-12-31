// Build from repository root with:
// xcrun clang++ -std=c++17 -O2 scripts/validate-addon-gl-macos.cpp -framework OpenGL -o /tmp/validate-addon-gl
// Compare the exact in-game shaders to LumaTape's independent window renderer.
// This CGL check tests GL pixels, not Windows presentation or the SDK lifecycle.
#define GL_SILENCE_DEPRECATION
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
#include "../native/addon/signal_gl.h"
#include "../native/direct_frame.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using Image = std::vector<unsigned char>;
static void check(bool ok, const char *why) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", why);
        std::exit(1);
    }
}
static GLuint shader(GLenum kind, const char *source) {
    GLuint id = glCreateShader(kind);
    glShaderSource(id, 1, &source, nullptr);
    glCompileShader(id);
    GLint ok = 0;
    glGetShaderiv(id, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[16384]{};
        glGetShaderInfoLog(id, sizeof log, nullptr, log);
        check(false, log);
    }
    return id;
}
static GLuint program(const char *vs, const char *fs) {
    GLuint vert = shader(GL_VERTEX_SHADER, vs), frag = shader(GL_FRAGMENT_SHADER, fs);
    GLuint id = glCreateProgram();
    glAttachShader(id, vert);
    glAttachShader(id, frag);
    glLinkProgram(id);
    glDeleteShader(vert);
    glDeleteShader(frag);
    GLint ok = 0;
    glGetProgramiv(id, GL_LINK_STATUS, &ok);
    check(ok, "link program");
    return id;
}
static std::string read(const char *path) {
    std::ifstream input(path);
    check(input.good(), path);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}
static GLuint texture(int w, int h, const unsigned char *data) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
    return t;
}
static void setupReference(GLuint p, const lt::Frame &f) {
    static const float presets[][7] = {
        { .12f, .04f,  .06f, .08f, .10f, 0, 0 },
        { .62f, .42f,  .18f, .10f, .24f, 0, 0 },
        { .16f, .025f, .44f, .76f, .18f, .12f, .01f },
        { .14f, .02f,  .10f, .20f, .14f, .50f, .24f },
        { .10f, .015f, .08f, .28f, .16f, .92f, .62f }
    };
    const auto &v = presets[f.preset];
    glUniform1i(glGetUniformLocation(p, "uSource"), 0);
    glUniform2f(glGetUniformLocation(p, "uSourceSize"), f.width, f.height);
    glUniform2f(glGetUniformLocation(p, "uOutput"), f.width, f.height);
    glUniform4f(glGetUniformLocation(p, "uArea"), f.x, f.y, f.areaW, f.areaH);
    glUniform4f(glGetUniformLocation(p, "uSourceUV"), f.u, f.v, f.uvW, f.uvH);
    glUniform4f(glGetUniformLocation(p, "uScreen"), f.radius / std::min(f.areaW, f.areaH), f.glass, 0, 0);
    glUniform4fv(glGetUniformLocation(p, "uCRT"), 1, v);
    glUniform4f(glGetUniformLocation(p, "uVHS"), v[5], v[6], 0, 0);
    glUniform1f(glGetUniformLocation(p, "uVignette"), v[4]);
    glUniform1f(glGetUniformLocation(p, "uCurvature"), f.curvature);
    glUniform1f(glGetUniformLocation(p, "uTime"), f.timeMs / 1000.f);
    glUniform1ui(glGetUniformLocation(p, "uSeed"), 1);
    glUniform1f(glGetUniformLocation(p, "uIntensity"), 1);
}
static void setupAddon(GLuint p, const lt::Frame &f) {
    glUniform1i(glGetUniformLocation(p, "frameTex"), 0);
    glUniform4f(glGetUniformLocation(p, "LTFrame"), f.width, f.height, f.timeMs, float(f.preset));
    glUniform4f(glGetUniformLocation(p, "LTScreen"), f.radius, f.glass, f.white, f.curvature);
    glUniform4f(glGetUniformLocation(p, "LTArea"), f.x, f.y, f.areaW, f.areaH);
    glUniform4f(glGetUniformLocation(p, "LTSourceUV"), f.u, f.v, f.uvW, f.uvH);
}
static void compare(GLuint ref, GLuint addon, int w, int h) {
    Image raw(w*h*4), inverted(raw.size()), expected(raw.size()), actual(raw.size());
    for (int y=0; y<h; ++y) {
        for (int x=0; x<w; ++x) {
            unsigned char *pixel = &raw[4*(y*w+x)];
            pixel[0] = (x/8 * 83 + y/3 * 7) & 255;
            pixel[1] = (y/8 * 29 + x/7 * 11) & 255;
            pixel[2] = y<h/3 ? 230 : 31;
            pixel[3] = 123;
        }
        std::copy_n(&raw[y*w*4], w*4, &inverted[(h-1-y)*w*4]);
    }
    GLuint dst = texture(w, h, inverted.data());
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dst, 0);
    check(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE, "output framebuffer");
    GLuint copied = texture(w, h, nullptr);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
    GLuint src = texture(w, h, raw.data());
    glViewport(0, 0, w, h);
    auto render = [&](GLuint prog, GLuint tex, const lt::Frame &f, Image &result) {
        glUseProgram(prog);
        if (prog == ref) setupReference(prog, f);
        else setupAddon(prog, f);
        glBindTexture(GL_TEXTURE_2D, tex);
        glClearColor(1, 0, 1, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, result.data());
        check(glGetError()==GL_NO_ERROR, "render/readback");
    };
    int cases = 0, worst = 0;
    double maxMean = 0;
    for (unsigned flags=0; flags<=lt::commandMask; ++flags) {
        if (!lt::validFlags(flags)) continue;
        const auto f = lt::makeFrame(w, h, flags, 1.271f);
        render(ref, src, f, expected);
        render(addon, copied, f, actual);
        check(actual[((h/2)*w+w/2)*4+3]==123, "original center alpha");
        if (flags & (lt::convexCRT|lt::roundedCRT) || f.x || f.y)
            check(actual[0]==0 && actual[1]==0 && actual[2]==0 && actual[3]==255, "opaque black corner");
        double sum = 0;
        int peak = 0;
        for (size_t i=0; i<actual.size(); ++i) {
            if (i%4 == 3) continue;
            const int d = std::abs(int(expected[i]) - actual[i]);
            sum += d;
            peak = std::max(peak, d);
        }
        const double mean = sum / (3.0*w*h);
        if (mean>0.08 || peak>3)
            std::fprintf(stderr, "%dx%d flags %u mean %.6f peak %d\n", w, h, flags, mean, peak);
        check(mean<=0.08 && peak<=3, "RGB differs from window renderer");
        worst = std::max(worst, peak);
        maxMean = std::max(maxMean, mean);
        ++cases;
    }
    check(cases==90, "missing flag combinations");
    std::printf("PASS %dx%d %d cases, max mean absolute error %.6f/255, peak %d/255\n", w,h,cases,maxMean,worst);
    // Remote Desktop should see identical pixels on a stationary image.
    // The local animation must return as soon as the session changes.
    const GLint remote = glGetUniformLocation(addon, "LTRemote");
    check(remote >= 0, "missing session switch");
    Image next(actual.size());
    for (unsigned flags : {4u, 5u, 5u|lt::convexCRT, 5u|lt::roundedCRT|lt::dar43}) {
        const auto first = lt::makeFrame(w,h,flags,0.12f);
        const auto later = lt::makeFrame(w,h,flags,0.24f);
        glUseProgram(addon);
        glUniform1i(remote, 1);
        render(addon, copied, first, actual);
        render(addon, copied, later, next);
        check(actual == next, "remote noise changes on a stationary frame");
        glUniform1i(remote, 0);
        render(addon, copied, first, expected);
        render(addon, copied, later, next);
        check(expected != next, "return to animated grain");
        for (size_t i=3; i<actual.size(); i+=4)
            check(actual[i]==expected[i], "session changes alpha");
    }
    // Texture content, unlike noise, must change immediately.
    glUniform1i(remote, 1);
    const auto frame = lt::makeFrame(w,h,5u|lt::convexCRT,0.12f);
    render(addon, copied, frame, actual);
    render(addon, src, frame, next);
    check(actual != next, "remote input stuck");
    glUniform1i(remote, 0);
    std::printf("PASS remote grain, alpha, live input and local resume\n");
    glDeleteTextures(1, &src);
    glDeleteTextures(1, &copied);
    glDeleteTextures(1, &dst);
}
int main() {
    CGLPixelFormatAttribute attributes[] = { kCGLPFAOpenGLProfile,
        CGLPixelFormatAttribute(kCGLOGLPVersion_GL4_Core), kCGLPFAAccelerated, CGLPixelFormatAttribute(0) };
    CGLPixelFormatObj format = nullptr;
    CGLContextObj ctx = nullptr;
    GLint count = 0;
    check(!CGLChoosePixelFormat(attributes, &format, &count) && format, "CGL format");
    check(!CGLCreateContext(format, nullptr, &ctx), "CGL context");
    CGLDestroyPixelFormat(format);
    check(!CGLSetCurrentContext(ctx), "CGL bind");
    std::printf("GL %s, %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));
    GLuint ref = program(read("internal/render/shaders/fullscreen.vert").c_str(),
                         read("internal/render/shaders/crt.frag").c_str());
    GLuint addon = program(lt::glVertexShader, lt::glFragmentShader);
    GLuint vao, fbo;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    compare(ref, addon, 321, 201);
    compare(ref, addon, 203, 267);
    compare(ref, addon, 960, 540);
    glDeleteFramebuffers(1, &fbo);
    glDeleteVertexArrays(1, &vao);
    glDeleteProgram(ref);
    glDeleteProgram(addon);
    CGLSetCurrentContext(nullptr);
    CGLDestroyContext(ctx);
}
