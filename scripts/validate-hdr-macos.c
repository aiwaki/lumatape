// FP16 -> actual production shaders -> FP16. No SDR window or PNG is involved.
// Row 0 is the DXGI top row on both input and output.
#define main baseline_main
#include "validate-shaders-macos.c"
#undef main

enum { W = 96, H = 64 };
static float source[H][W][4], result[H][W][4];

static void draw(GLuint p, Effects e, float white, int inset) {
    glUseProgram(p);
    uniform1(p,"uSourceWhite",white);
    uniform2(p,"uOutput",W,H);
    uniform2(p,"uSourceSize",W,H);
    uniform4(p,"uSourceUV",0,0,1,1);
    uniform4(p,"uArea",inset,0,W-2*inset,H);
    uniform4(p,"uCRT",e.scan,e.mask,e.bloom,e.soft);
    uniform4(p,"uVHS",e.chroma,e.noise,e.jitter,e.tracking);
    uniform4(p,"uScreen",e.radius,e.glass,0,0);
    uniform1(p,"uVignette",e.vignette);
    uniform1(p,"uIntensity",e.intensity);
    uniform1(p,"uCurvature",e.curve);
    glUniform1i(glGetUniformLocation(p,"uFreeze"),1);
    glUniform1i(glGetUniformLocation(p,"uSource"),0);
    glDrawArrays(GL_TRIANGLES,0,3);
    glReadPixels(0,0,W,H,GL_RGBA,GL_FLOAT,result);
    glOK("FP16 render/readback");
}

static int matches(float tolerance) {
    for(int y=0;y<H;y++) for(int x=0;x<W;x++) for(int c=0;c<4;c++)
        if (!isfinite(result[y][x][c]) || fabsf(source[y][x][c]-result[y][x][c])>tolerance) return 0;
    return 1;
}

int main(int argc,char **argv) {
    if(argc!=2) fatal("usage: validate-hdr identity.frag");
    CGLPixelFormatAttribute attrs[]={kCGLPFAOpenGLProfile,(CGLPixelFormatAttribute)kCGLOGLPVersion_GL4_Core,kCGLPFAAccelerated,0};
    CGLPixelFormatObj format=NULL;GLint count=0;
    if(CGLChoosePixelFormat(attrs,&format,&count)||!format) fatal("CGL format");
    CGLContextObj context=NULL;
    if(CGLCreateContext(format,NULL,&context)||!context) fatal("CGL context");
    CGLDestroyPixelFormat(format); CGLSetCurrentContext(context);
    printf("Driver %s / %s\n",glGetString(GL_RENDERER),glGetString(GL_VERSION));
    GLuint full=program("internal/render/shaders/crt.frag"), identity=program(argv[1]);
    glGenFramebuffers(1,&framebuffer);glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
    glGenTextures(1,&outputTexture);glBindTexture(GL_TEXTURE_2D,outputTexture);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA16F,W,H,0,GL_RGBA,GL_FLOAT,NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,outputTexture,0);
    if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) fatal("FP16 framebuffer incomplete");
    glGenVertexArrays(1,&vao);glBindVertexArray(vao);
    glViewport(0,0,W,H);glDisable(GL_BLEND);glDisable(GL_FRAMEBUFFER_SRGB);
    // Upper half: signed, wide-gamut colors. Lower half: 20/200/500/1000 nits.
    const float values[]={.25f,2.5f,6.25f,12.5f};
    for(int y=0;y<H;y++) for(int x=0;x<W;x++) {
        float* v=source[y][x];
        v[0]=v[1]=v[2]=values[x*4/W];
        if(y<H/2) {v[0]=-.125f;v[1]=.5f;}
        v[3]=1;
    }
    glGenTextures(1,&sourceTexture);glBindTexture(GL_TEXTURE_2D,sourceTexture);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA16F,W,H,0,GL_RGBA,GL_FLOAT,source);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    for(int k=0;k<3;k++) {
        const float white=(float[]){1.f,2.5f,4.f}[k];
        Effects bypass=vhsTape; bypass.intensity=0; bypass.curve=1; bypass.radius=.08f;
        draw(full,bypass,white,0);
        require(matches(0),"FP16 bypass exact, signed colors, highlight steps, origin");
        draw(identity,bypass,white,0);
        require(matches(0),"custom FP16 bypass exact");
        draw(identity,(Effects){.intensity=1},white,0);
        require(matches(.016f),"custom identity round trip in extended sRGB");
        draw(full,(Effects){.intensity=1},white,0);
        require(matches(.001f),"neutral Full preserves linear scRGB including negative primaries");
        const Effects presets[]={subtle,classic,softTV,vhsLight,vhsTape};
        const char* names[]={"Subtle CRT","CRT Classic","Soft TV","VHS Light","VHS Tape"};
        for(int i=0;i<5;i++) {
            draw(full,presets[i],white,0);
            int valid=1;
            for(int y=0;y<H;y++) for(int x=0;x<W;x++){
                float* v=result[y][x];
                if(v[3]!=1 || !isfinite(v[0]) || !isfinite(v[1]) || !isfinite(v[2])) valid=0;
            }
            float mid=result[48][36][1], high=result[48][60][1], peak=result[48][84][1];
            printf("%s white %.2f scRGB green %.4f / %.4f / %.4f\n",names[i],white,mid,high,peak);
            require(valid && high>mid && peak>high && peak>white,"preset retains distinct HDR highlights and opaque alpha");
        }
        draw(full,(Effects){.intensity=1,.radius=.15f,.curve=.8f},white,8);
        require(result[0][8][2]==0 && result[32][0][2]==0 && result[32][0][3]==1 && result[48][68][2]>white,
            "HDR mask and curved corners opaque with bright center");
    }
    glDeleteProgram(full);glDeleteProgram(identity);glDeleteTextures(1,&sourceTexture);glDeleteTextures(1,&outputTexture);
    glDeleteFramebuffers(1,&framebuffer);glDeleteVertexArrays(1,&vao);
    CGLSetCurrentContext(NULL);CGLDestroyContext(context);
    printf("RESULT: %d checks, %d failures\n",checks,failures);
    return failures?1:0;
}
