#include "opengl.h"
#include "signal_gl.h"
#include "../direct_frame.h"
#include <gl/GL.h>
#include <dxgi.h>
#include <new>

namespace lt {
namespace {
// Windows' GL.h stops at 1.1. Resolve newer functions on the current WGL
// context once. ReShade 6.9.1 requires 4.3 even for legacy titles.
constexpr GLenum readFbo=0x8CA8, drawFbo=0x8CA9, framebuffer=0x8D40, color0=0x8CE0;
constexpr GLenum texture0=0x84C0, blend=GL_BLEND, scissor=GL_SCISSOR_TEST;
constexpr GLenum srgb=0x8DB9, discard=0x8C89, clip0=0x3000;
constexpr GLenum clipOrigin=0x935C, clipDepth=0x935D, lowerLeft=0x8CA1;
constexpr GLenum complete=0x8CD5, clampEdge=0x812F;

template<typename T> bool load(T &fn, const char *name) {
    auto addr=wglGetProcAddress(name);
    if (uintptr_t(addr)<=3 || uintptr_t(addr)==UINTPTR_MAX) return false;
    fn=reinterpret_cast<T>(addr);
    return true;
}
#define LT_GL_FUNCTIONS(X) \
    X(void,ActiveTexture,GLenum) X(void,BindSampler,GLuint,GLuint) \
    X(void,BindFramebuffer,GLenum,GLuint) X(void,GenFramebuffers,GLsizei,GLuint*) \
    X(void,DeleteFramebuffers,GLsizei,const GLuint*) \
    X(void,FramebufferTexture2D,GLenum,GLenum,GLenum,GLuint,GLint) \
    X(GLenum,CheckFramebufferStatus,GLenum) \
    X(void,BlitFramebuffer,GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLbitfield,GLenum) \
    X(void,TexStorage2D,GLenum,GLsizei,GLenum,GLsizei,GLsizei) \
    X(void,GenVertexArrays,GLsizei,GLuint*) X(void,DeleteVertexArrays,GLsizei,const GLuint*) \
    X(void,BindVertexArray,GLuint) X(GLuint,CreateShader,GLenum) \
    X(void,ShaderSource,GLuint,GLsizei,const char *const*,const GLint*) \
    X(void,CompileShader,GLuint) X(void,GetShaderiv,GLuint,GLenum,GLint*) \
    X(void,DeleteShader,GLuint) X(GLuint,CreateProgram,void) X(void,AttachShader,GLuint,GLuint) \
    X(void,LinkProgram,GLuint) X(void,GetProgramiv,GLuint,GLenum,GLint*) \
    X(void,UseProgram,GLuint) X(void,DeleteProgram,GLuint) \
    X(GLint,GetUniformLocation,GLuint,const char*) X(void,Uniform1i,GLint,GLint) \
    X(void,Uniform4f,GLint,GLfloat,GLfloat,GLfloat,GLfloat) \
    X(void,GetBooleani_v,GLenum,GLuint,GLboolean*) X(GLboolean,IsEnabledi,GLenum,GLuint) \
    X(void,Enablei,GLenum,GLuint) X(void,Disablei,GLenum,GLuint) \
    X(void,ColorMaski,GLuint,GLboolean,GLboolean,GLboolean,GLboolean) \
    X(void,ViewportIndexedfv,GLuint,const GLfloat*) \
    X(void,GetFramebufferAttachmentParameteriv,GLenum,GLenum,GLenum,GLint*)
struct Functions {
#define LT_DECLARE(ret,name,...) ret (APIENTRY *name)(__VA_ARGS__) = nullptr;
    LT_GL_FUNCTIONS(LT_DECLARE)
    LT_DECLARE(void,ClipControl,GLenum,GLenum)
#undef LT_DECLARE
    bool compat=false;
    bool resolve() {
        GLint major=0,minor=0,profile=0;
        glGetIntegerv(0x821B,&major);
        glGetIntegerv(0x821C,&minor);
        glGetIntegerv(0x9126,&profile);
        compat=(profile&2)!=0;
        if (major*10+minor<43) return false;
#define LT_LOAD(ret,name,...) if (!load(name,"gl" #name)) return false;
        LT_GL_FUNCTIONS(LT_LOAD)
        if (major*10+minor>=45 && !load(ClipControl,"glClipControl")) return false;
#undef LT_LOAD
#undef LT_GL_FUNCTIONS
        return true;
    }
};

// Buffer selectors belong to their FBO. Preserve the game's off-screen
// attachments and the color masks and scissor boxes of other draw buffers.
struct State {
    const Functions &gl;
    GLint read=0,draw=0,src=0,dst=0,unit=0,tex=0,sampler=0,vao=0,program=0;
    GLint polygon[2]{},origin=lowerLeft,depth=0;
    GLfloat viewport[4]{};
    GLboolean mask[4]{},blending=0,clipping=0;
    static constexpr GLenum caps[]={srgb,GL_CULL_FACE,GL_DEPTH_TEST,GL_STENCIL_TEST,
        GL_COLOR_LOGIC_OP,discard,0x809E,0x80A0,0x8E51,
        clip0,clip0+1,clip0+2,clip0+3,clip0+4,clip0+5,clip0+6,clip0+7,GL_ALPHA_TEST};
    GLboolean enabled[ARRAYSIZE(caps)]{};
    const size_t count;
    explicit State(const Functions &f) : gl(f),count(ARRAYSIZE(caps)-(gl.compat ? 0u : 1u)) {
        glGetIntegerv(0x8CAA,&read);
        glGetIntegerv(0x8CA6,&draw);
        if (read || draw) gl.BindFramebuffer(framebuffer,0);
        glGetIntegerv(GL_READ_BUFFER,&src);
        glGetIntegerv(GL_DRAW_BUFFER,&dst);
        glGetIntegerv(0x84E0,&unit);
        gl.ActiveTexture(texture0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&tex);
        glGetIntegerv(0x8919,&sampler);
        glGetIntegerv(0x85B5,&vao);
        glGetIntegerv(0x8B8D,&program);
        glGetFloatv(GL_VIEWPORT,viewport);
        glGetIntegerv(GL_POLYGON_MODE,polygon);
        gl.GetBooleani_v(GL_COLOR_WRITEMASK,0,mask);
        clipping=gl.IsEnabledi(scissor,0);
        blending=gl.IsEnabledi(blend,0);
        for (size_t i=0;i<count;++i) {
            enabled[i]=glIsEnabled(caps[i]);
            if (enabled[i]) glDisable(caps[i]);
        }
        if (gl.ClipControl) {
            glGetIntegerv(clipOrigin,&origin);
            glGetIntegerv(clipDepth,&depth);
            if (origin!=lowerLeft) gl.ClipControl(lowerLeft,depth);
        }
        gl.Disablei(scissor,0);
        gl.Disablei(blend,0);
        gl.ColorMaski(0,GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
        gl.BindSampler(0,0);
    }
    void selectBackBuffer() const {
        if (src!=GL_BACK) glReadBuffer(GL_BACK);
        if (dst!=GL_BACK) glDrawBuffer(GL_BACK);
    }
    ~State() {
        // Both prepare() and render() leave the default framebuffer bound.
        // Avoid redundant binds, which also trigger SDK attachment queries.
        if (src!=GL_BACK) glReadBuffer(src);
        if (dst!=GL_BACK) glDrawBuffer(dst);
        if (read) gl.BindFramebuffer(readFbo,read);
        if (draw) gl.BindFramebuffer(drawFbo,draw);
        gl.UseProgram(program);
        gl.BindVertexArray(vao);
        gl.BindSampler(0,sampler);
        glBindTexture(GL_TEXTURE_2D,tex);
        gl.ActiveTexture(unit);
        gl.ViewportIndexedfv(0,viewport);
        if (gl.compat && polygon[0]!=polygon[1]) {
            glPolygonMode(GL_FRONT,polygon[0]);
            glPolygonMode(GL_BACK,polygon[1]);
        } else glPolygonMode(GL_FRONT_AND_BACK,polygon[0]);
        if (origin!=lowerLeft) gl.ClipControl(origin,depth);
        if (blending) gl.Enablei(blend,0);
        if (clipping) gl.Enablei(scissor,0);
        gl.ColorMaski(0,mask[0],mask[1],mask[2],mask[3]);
        for (size_t i=0;i<count;++i) if (enabled[i]) glEnable(caps[i]);
    }
};
}

struct GLSignal::Resources : Functions {
    HGLRC owner=wglGetCurrentContext();
    GLuint vao=0, texture=0, fbo=0, program=0;
    GLint source=-1, frame=-1, screen=-1, area=-1, uv=-1, remote=-1;
    int width=0, height=0;
    ~Resources() {
        if (!owner || owner!=wglGetCurrentContext()) return;
        if (vao) DeleteVertexArrays(1,&vao);
        if (program) DeleteProgram(program);
        if (fbo) DeleteFramebuffers(1,&fbo);
        if (texture) glDeleteTextures(1,&texture);
    }
    bool attach(GLenum stage, const char *shader) {
        const GLuint id=CreateShader(stage);
        if (!id) return false;
        ShaderSource(id,1,&shader,nullptr);
        CompileShader(id);
        GLint ok=0;
        GetShaderiv(id,0x8B81,&ok);
        if (ok) AttachShader(program,id);
        DeleteShader(id);
        return ok!=0;
    }
    bool prepare(int w,int h) {
        program=CreateProgram();
        if (!program || !attach(0x8B31,glVertexShader) || !attach(0x8B30,glFragmentShader)) return false;
        LinkProgram(program);
        GLint ok=0;
        GetProgramiv(program,0x8B82,&ok);
        if (!ok) return false;
        source=GetUniformLocation(program,"frameTex");
        remote=GetUniformLocation(program,"LTRemote");
        frame=GetUniformLocation(program,"LTFrame");
        screen=GetUniformLocation(program,"LTScreen");
        area=GetUniformLocation(program,"LTArea");
        uv=GetUniformLocation(program,"LTSourceUV");
        if (source<0 || remote<0 || frame<0 || screen<0 || area<0 || uv<0) return false;
        GenVertexArrays(1,&vao);
        GenFramebuffers(1,&fbo);
        glGenTextures(1,&texture);
        if (!vao || !texture || !fbo) return false;
        glBindTexture(GL_TEXTURE_2D,texture);
        TexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,w,h);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,clampEdge);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,clampEdge);
        BindFramebuffer(drawFbo,fbo);
        FramebufferTexture2D(drawFbo,color0,GL_TEXTURE_2D,texture,0);
        const auto status=CheckFramebufferStatus(drawFbo);
        BindFramebuffer(drawFbo,0);
        if (status!=complete) return false;
        width=w;
        height=h;
        return true;
    }
    void render(const Frame &f) {
        // Resolve into a private GPU texture. GL_BACK remains untouched
        // until we know the controller is still asking for this exact frame.
        BindFramebuffer(drawFbo,fbo);
        BlitFramebuffer(0,0,width,height,0,0,width,height,GL_COLOR_BUFFER_BIT,GL_NEAREST);
        BindFramebuffer(drawFbo,0);
        glBindTexture(GL_TEXTURE_2D,texture);
        BindVertexArray(vao);
        UseProgram(program);
        Uniform1i(source,0);
        // A running game can move between an RDP session and the console.
        Uniform1i(remote,GetSystemMetrics(SM_REMOTESESSION)!=0);
        Uniform4f(frame,f.width,f.height,f.timeMs,static_cast<float>(f.preset));
        Uniform4f(screen,f.radius,f.glass,f.white,f.curvature);
        Uniform4f(area,f.x,f.y,f.areaW,f.areaH);
        Uniform4f(uv,f.u,f.v,f.uvW,f.uvH);
        const GLfloat vp[]={0.f,0.f,f.width,f.height};
        ViewportIndexedfv(0,vp);
    }
};

GLSignal::GLSignal() noexcept=default;
GLSignal::~GLSignal()=default;
bool GLSignal::current(HWND window) const noexcept {
    return resources && resources->owner==wglGetCurrentContext() &&
           WindowFromDC(wglGetCurrentDC())==window;
}
HRESULT GLSignal::draw(HWND window,unsigned flags,float seconds,
                       bool (*active)(void *),void *user) noexcept {
    RECT client{};
    if (!wglGetCurrentContext() || WindowFromDC(wglGetCurrentDC())!=window ||
        !GetClientRect(window,&client) || client.right<=0 || client.bottom<=0) return S_FALSE;
    const int w=client.right,h=client.bottom;
    // A secondary context can briefly present the same window. Rebuilding
    // here would orphan the other context's objects and recompile every swap.
    if (resources && !current(window)) return S_FALSE;
    if (!resources || w!=resources->width || h!=resources->height) {
        auto fresh=std::unique_ptr<Resources>(new(std::nothrow) Resources);
        if (!fresh || !fresh->resolve()) return DXGI_ERROR_UNSUPPORTED;
        {
            // Both queries describe the bound draw FBO. Inspect the window,
            // even when a game leaves its own offscreen FBO bound at swap.
            State saved(*fresh);
            GLint dual=0,stereo=0,limit=0;
            glGetIntegerv(GL_DOUBLEBUFFER,&dual);
            glGetIntegerv(GL_STEREO,&stereo);
            glGetIntegerv(GL_MAX_TEXTURE_SIZE,&limit);
            if (!dual || stereo || w>limit || h>limit) return DXGI_ERROR_UNSUPPORTED;
            GLint bits=0;
            fresh->GetFramebufferAttachmentParameteriv(drawFbo,GL_BACK_LEFT,0x8212,&bits);
            if (bits!=8) return DXGI_ERROR_UNSUPPORTED;
            if (!fresh->prepare(w,h)) return E_FAIL;
        }
        resources=std::move(fresh);
    }
    State saved(*resources);
    saved.selectBackBuffer();
    resources->render(makeFrame(w,h,flags,seconds));
    if (!active(user)) return S_FALSE;
    glDrawArrays(GL_TRIANGLES,0,3);
    return S_OK;
}
} // namespace lt
