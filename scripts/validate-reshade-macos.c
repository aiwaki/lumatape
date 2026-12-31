// Compare GLSL emitted by the ReShade compiler with the desktop shader.
// The two programs read the same normalized source and render into FP32.
#define main validation_base
#include "validate-shaders-macos.c"
#undef main

enum { W = FX_WIDTH, H = FX_HEIGHT };
typedef float Image[H][W][4];
static Image source, native, effect;
static GLuint settings;

static GLuint loadFX(const char *vert, const char *frag) {
    GLuint v=compile(GL_VERTEX_SHADER,vert), f=compile(GL_FRAGMENT_SHADER,frag), p=glCreateProgram();
    glAttachShader(p,v); glAttachShader(p,f); glLinkProgram(p);
    glDeleteShader(v); glDeleteShader(f);
    GLint ok=0; glGetProgramiv(p,GL_LINK_STATUS,&ok);
    if (!ok) {
        char log[16384];
        glGetProgramInfoLog(p,sizeof(log),NULL,log);
        fprintf(stderr,"%s\n",log);
        fatal("link ReShade shader");
    }
    return p;
}

static void draw(GLuint program, Image output) {
    glUseProgram(program);
    glDrawArrays(GL_TRIANGLES,0,3);
    glReadPixels(0,0,W,H,GL_RGBA,GL_FLOAT,output);
    glOK("render/readback");
}

// Encode physical luminance for the HDR10 highlight staircase.
static float pq(double nits) {
    double y=pow(nits/10000.,2610./16384.);
    return (float)pow((3424./4096.+2413./128.*y)/(1.+2392./128.*y),2523./32.);
}

static void compare(GLuint fx, int mode, int preset, int ms) {
    const Effects presets[]={subtle,classic,softTV,vhsLight,vhsTape};
    Effects e=presets[preset];
    struct { int preset; float time; int pad[2]; } cfg={preset,ms,{0}};
    glBufferData(GL_UNIFORM_BUFFER,sizeof(cfg),&cfg,GL_DYNAMIC_DRAW);
    glUseProgram(fullProgram);
    uniform1(fullProgram,"uSourceWhite",mode==2?203.f/80.f:0);
    uniform4(fullProgram,"uCRT",e.scan,e.mask,e.bloom,e.soft);
    uniform4(fullProgram,"uVHS",e.chroma,e.noise,0,0);
    uniform1(fullProgram,"uVignette",e.vignette);
    uniform1(fullProgram,"uTime",ms/1000.f);
    draw(fullProgram,native);
    draw(fx,effect);
    double maxDelta=0, mean=0;
    int valid=1;
    for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
        if(effect[y][x][3]!=source[y][x][3]) valid=0;
        for(int k=0;k<3;++k) {
            double value=effect[y][x][k];
            if (!isfinite(value)) valid=0;
            // WGL inverts storage on output, while ReShade GL draws back to
            // the same orientation as its source. DXGI rows are not inverted.
            double want=native[mode==2?y:H-y-1][x][k];
            double d=fabs(value-want)/(1+fabs(want));
            if(d>maxDelta) maxDelta=d;
            mean+=d;
        }
    }
    mean/=(W*H*3);
    printf("space=%d preset=%d time=%d max=%g mean=%g\n",mode,preset,ms,maxDelta,mean);
    require(valid && maxDelta<.003 && mean<.00005,"Full and ReShade agree, source alpha preserved");
}

int main(int argc, char **argv) {
    if(argc!=11) fatal("Expected 5 vertex/fragment pairs");
    CGLPixelFormatAttribute attrs[]={kCGLPFAOpenGLProfile,(CGLPixelFormatAttribute)kCGLOGLPVersion_GL4_Core,kCGLPFAAccelerated,0};
    CGLPixelFormatObj format=NULL; GLint count=0;
    if(CGLChoosePixelFormat(attrs,&format,&count)||!format) fatal("CGL format");
    CGLContextObj ctx=NULL;
    if(CGLCreateContext(format,NULL,&ctx)||!ctx) fatal("CGL context");
    CGLDestroyPixelFormat(format); CGLSetCurrentContext(ctx);
    fullProgram=program("internal/render/shaders/crt.frag");
    glUseProgram(fullProgram);
    uniform2(fullProgram,"uOutput",W,H);
    uniform2(fullProgram,"uSourceSize",W,H);
    uniform4(fullProgram,"uArea",0,0,W,H);
    uniform4(fullProgram,"uSourceUV",0,0,1,1);
    uniform1(fullProgram,"uIntensity",1);
    glUniform1ui(glGetUniformLocation(fullProgram,"uSeed"),1);
    glGenFramebuffers(1,&framebuffer); glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
    glGenTextures(1,&outputTexture); glBindTexture(GL_TEXTURE_2D,outputTexture);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,W,H,0,GL_RGBA,GL_FLOAT,NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,outputTexture,0);
    if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) fatal("framebuffer");
    glGenVertexArrays(1,&vao); glBindVertexArray(vao);
    glViewport(0,0,W,H); glDisable(GL_BLEND); glDisable(GL_FRAMEBUFFER_SRGB);
    glGenBuffers(1,&settings); glBindBufferBase(GL_UNIFORM_BUFFER,0,settings);
    glGenTextures(1,&sourceTexture);
    unsigned char *pattern=chart(W,H,(float)W/H,0); upload(pattern,W,H);
    for(int mode=1;mode<=5;++mode) {
        GLuint fx=loadFX(argv[2*mode-1],argv[2*mode]);
        for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
            float *v=source[y][x];
            for(int k=0;k<3;++k) {
                float val=pattern[(y*W+x)*4+k]/255.f;
                if(mode==2) val=(val-.1f)*12;
                if(mode==3) val=pq(((double[]){10,200,500,1000})[x*4/W]);
                v[k]=val;
            }
            v[3]=(x%8)*.125f;
        }
        glBindTexture(GL_TEXTURE_2D,sourceTexture);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,W,H,0,GL_RGBA,GL_FLOAT,source);
        if(mode<=2) {
            for(int i=0;i<5;++i) {
                compare(fx,mode,i,0);
                if(i>=2) compare(fx,mode,i,1500);
            }
        } else if(mode==3) {
            for(int i=0;i<5;++i) {
                int cfg[4]={i,0,0,0};
                glBufferData(GL_UNIFORM_BUFFER,sizeof(cfg),cfg,GL_DYNAMIC_DRAW);
                draw(fx,effect);
                int valid=1;
                for(int y=0;y<H;++y) for(int x=0;x<W;++x) for(int c=0;c<3;c++) {
                    float v=effect[y][x][c];
                    if(!isfinite(v) || v<0 || v>1.001) valid=0;
                }
                double means[4]={0};
                for(int k=0;k<4;k++) for(int y=0;y<H;++y) for(int x=10;x<W/4-10;++x)
                    means[k]+=effect[y][x+k*(W/4)][1]/(H*(W/4.-20));
                require(valid && means[0]<means[1] && means[1]<means[2] && means[2]<means[3] &&
                    means[3]>pq(650) && means[3]<pq(1400),"PQ preserves highlight separation");
            }
        } else {
            draw(fx,effect);
            require(memcmp(effect,source,sizeof(source))==0,"HLG or unknown wide format bypass");
        }
        glDeleteProgram(fx);
    }
    free(pattern); glDeleteProgram(fullProgram);
    glDeleteBuffers(1,&settings); glDeleteVertexArrays(1,&vao);
    glDeleteFramebuffers(1,&framebuffer); glDeleteTextures(1,&sourceTexture); glDeleteTextures(1,&outputTexture);
    CGLSetCurrentContext(NULL); CGLDestroyContext(ctx);
    printf("RESULT: %d checks, %d failures\n",checks,failures);
    return failures?1:0;
}
