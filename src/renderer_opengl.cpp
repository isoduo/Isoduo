#include "utf.hpp"
#include "renderer_opengl.hpp"
#ifndef _WIN32
#include "renderer_opengl_egl.hpp"
#include <EGL/eglext.h>
#endif
#include "glcorearb.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <unordered_map>
#include <utility>

namespace isoduo::detail {
namespace {
void require(bool ok, StartupFailureKind kind, const char16_t* message) {
    if (!ok) throw StartupError{{kind, {}, {}, message}};
}
void require(bool ok, RendererFailureKind kind, const char16_t* message) {
    if (!ok) throw FrameError{{kind, 0, message}, {}};
}
auto findSymbol(const char* name) {
#ifdef _WIN32
    PROC p = wglGetProcAddress(name);
    if (!p || p == reinterpret_cast<PROC>(1) || p == reinterpret_cast<PROC>(2)
           || p == reinterpret_cast<PROC>(3) || p == reinterpret_cast<PROC>(-1)) {
        p = GetProcAddress(GetModuleHandleW(L"opengl32.dll"), name);
    }
    return p;
#else
    return eglGetProcAddress(name);
#endif
}
auto symbol(const char* name) {
    auto p = findSymbol(name);
    if (!p)
        throw StartupError{{StartupFailureKind::contextCreation, {}, {}, u"Missing GL symbol: " + utf16FromUtf8(name)}};
    return p;
}

// Context-local checked symbol table; no process-global GL function state.
#define GL_FUNCTIONS(X) \
 X(PFNGLGENQUERIESPROC, glGenQueries) \
 X(PFNGLDELETEQUERIESPROC, glDeleteQueries) \
 X(PFNGLQUERYCOUNTERPROC, glQueryCounter) \
 X(PFNGLGETQUERYOBJECTUI64VPROC, glGetQueryObjectui64v) \
 X(PFNGLGETSTRINGPROC, glGetString) \
 X(PFNGLGETINTEGERVPROC, glGetIntegerv) \
 X(PFNGLGETERRORPROC, glGetError) \
 X(PFNGLVIEWPORTPROC, glViewport) \
 X(PFNGLCLEARCOLORPROC, glClearColor) \
 X(PFNGLCLEARPROC, glClear) \
 X(PFNGLENABLEPROC, glEnable) \
 X(PFNGLDISABLEPROC, glDisable) \
 X(PFNGLSCISSORPROC, glScissor) \
 X(PFNGLBLENDFUNCPROC, glBlendFunc) \
 X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate) \
 X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) \
 X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) \
 X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays) \
 X(PFNGLCREATESHADERPROC, glCreateShader) \
 X(PFNGLSHADERSOURCEPROC, glShaderSource) \
 X(PFNGLCOMPILESHADERPROC, glCompileShader) \
 X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
 X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) \
 X(PFNGLDELETESHADERPROC, glDeleteShader) \
 X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
 X(PFNGLATTACHSHADERPROC, glAttachShader) \
 X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
 X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) \
 X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
 X(PFNGLUSEPROGRAMPROC, glUseProgram) \
 X(PFNGLDELETEPROGRAMPROC, glDeleteProgram) \
 X(PFNGLGENTEXTURESPROC, glGenTextures) \
 X(PFNGLBINDTEXTUREPROC, glBindTexture) \
 X(PFNGLTEXIMAGE2DPROC, glTexImage2D) \
 X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D) \
 X(PFNGLTEXPARAMETERIPROC, glTexParameteri) \
 X(PFNGLDELETETEXTURESPROC, glDeleteTextures) \
 X(PFNGLDRAWARRAYSPROC, glDrawArrays) \
 X(PFNGLREADPIXELSPROC, glReadPixels) \
 X(PFNGLFINISHPROC, glFinish) \
 X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) \
 X(PFNGLUNIFORM1IPROC, glUniform1i) \
 X(PFNGLUNIFORM1FPROC, glUniform1f) \
 X(PFNGLUNIFORM2FPROC, glUniform2f) \
 X(PFNGLUNIFORM4FPROC, glUniform4f) \
 X(PFNGLPIXELSTOREIPROC, glPixelStorei) \
 X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) \
 X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) \
 X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D) \
 X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus) \
 X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)
struct GL {
#define FIELD(type, name) type name{};
    GL_FUNCTIONS(FIELD)
#undef FIELD
    void load() {
#define LOAD(type, name) name = reinterpret_cast<type>(symbol(#name));
        GL_FUNCTIONS(LOAD)
#undef LOAD
    }
};

static GLuint shader(GL& g, GLenum kind, const char* source) {
    GLuint s = g.glCreateShader(kind); g.glShaderSource(s, 1, &source, nullptr); g.glCompileShader(s);
    GLint ok{}; g.glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096]{};
        g.glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        g.glDeleteShader(s);
        throw StartupError{{StartupFailureKind::shader, {}, {}, utf16FromUtf8(log)}};
    }
    return s;
}
struct Scene {
    GL& g;
    GLuint program{}, vao{}, textures[4]{}, fbo{}, target{};
    int atlasWidth=0, atlasHeight=0;
    explicit Scene(GL& gl) : g(gl) {}
    ~Scene() {
        if (fbo) g.glDeleteFramebuffers(1,&fbo);
        if (target) g.glDeleteTextures(1,&target);
        if (textures[0]) g.glDeleteTextures(4,textures);
        if (vao) g.glDeleteVertexArrays(1,&vao);
        if (program) g.glDeleteProgram(program);
    }
    void init(const std::string& fragmentOverride) {
        const char* vertex = R"(#version 330 core
uniform vec2 screen; uniform vec4 rect;
out vec2 pixel;
void main(){
 vec2 corners[6]=vec2[6](vec2(0,0),vec2(1,0),vec2(0,1),vec2(0,1),vec2(1,0),vec2(1,1));
 pixel=rect.xy+corners[gl_VertexID]*rect.zw;
 gl_Position=vec4(pixel.x/screen.x*2.0-1.0,1.0-pixel.y/screen.y*2.0,0,1);
})";
        const char* fragment = R"(#version 330 core
in vec2 pixel; out vec4 outputColor;
uniform vec4 rect; uniform vec4 tint; uniform float radius; uniform int kind;
uniform vec2 atlasOrigin; uniform sampler2D atlas;
void main(){
 float coverage=1.0;
 if(kind==1){
   float r=min(radius,min(floor(rect.z/2.0),floor(rect.w/2.0)));
   vec2 d=max(vec2(0),vec2(r)-min(pixel-rect.xy,rect.xy+rect.zw-pixel));
   if(d.x>0.0 && d.y>0.0) coverage=floor(clamp(r+0.5-length(d),0.0,1.0)*255.0)/255.0;
 } else if(kind==2) {
   coverage=texelFetch(atlas,ivec2(atlasOrigin+floor(pixel-rect.xy)),0).r;
 }
 outputColor=vec4(tint.rgb,tint.a*coverage);
})";
        GLuint vs=0,fs=0;
        try { vs=shader(g,GL_VERTEX_SHADER,vertex); fs=shader(g,GL_FRAGMENT_SHADER,fragmentOverride.empty() ? fragment : fragmentOverride.c_str());
            program=g.glCreateProgram();g.glAttachShader(program,vs);g.glAttachShader(program,fs);g.glLinkProgram(program);
        } catch (...) {if(vs)g.glDeleteShader(vs);if(fs)g.glDeleteShader(fs);throw;}
        g.glDeleteShader(vs);g.glDeleteShader(fs);
        GLint ok{};g.glGetProgramiv(program,GL_LINK_STATUS,&ok);
        if (!ok) {
            char log[4096]{};
            g.glGetProgramInfoLog(program, sizeof(log), nullptr, log);
            throw StartupError{{StartupFailureKind::shader, {}, {}, utf16FromUtf8(log)}};
        }
        g.glGenVertexArrays(1,&vao);g.glGenTextures(4,textures);
        for(auto texture : textures){g.glBindTexture(GL_TEXTURE_2D,texture);
            g.glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);g.glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);}
        g.glGenTextures(1,&target);g.glGenFramebuffers(1,&fbo);
    }
};

}

struct Renderer::Impl {
    Window window;
#ifdef _WIN32
    HDC dc=nullptr;
    HGLRC context=nullptr,bootstrap=nullptr;
#else
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
#endif
    GL gl;
    std::unique_ptr<Scene> scene;
    RendererTestHooks* hooks;
    int frames = 0;
    PFNGLGETGRAPHICSRESETSTATUSPROC resetStatus = nullptr;
    RendererCapabilities caps;
    std::function<void(RenderDiagnostic)> sink;
    std::function<void(std::string_view, std::exception_ptr)> debugError;
    mutable std::exception_ptr pendingDebugError;
    PFNGLDEBUGMESSAGECALLBACKPROC debugCallback = nullptr;
    PFNGLPUSHDEBUGGROUPPROC pushGroup = nullptr;
    PFNGLPOPDEBUGGROUPPROC popGroup = nullptr;
    std::string currentGroup;
    // GL_DEBUG_OUTPUT_SYNCHRONOUS makes this the context owner's callback.
    // Report after the GL calls unwind so the host can stop at its own boundary.
    struct DebugErrorScope {
        Impl& impl;
        ~DebugErrorScope() {
            if (auto error = std::exchange(impl.pendingDebugError, {}))
                impl.debugError("OpenGL debug callback", std::move(error));
        }
    };
    static void APIENTRY receive(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length,
                                 const GLchar* message, const void* user) noexcept {
        auto& self=*static_cast<const Impl*>(user);
        if (!self.sink || self.pendingDebugError) return;
        try {
            if (self.hooks && self.hooks->internalErrorOnce == RendererTestHooks::InternalErrorSite::openGLDebugCallback) {
                self.hooks->internalErrorOnce.reset();
                throw std::runtime_error("Injected OpenGL debug callback failure");
            }
            RenderDiagnostic event; event.backend=u"OpenGL"; event.nativeCode=id;
            event.nativeMessage.assign(message, length > 0 ? static_cast<std::size_t>(length) : 0);
            event.severity=severity==GL_DEBUG_SEVERITY_HIGH ? DiagnosticSeverity::error : severity==GL_DEBUG_SEVERITY_MEDIUM ? DiagnosticSeverity::warning : DiagnosticSeverity::info;
            event.kind=type==GL_DEBUG_TYPE_ERROR ? DiagnosticKind::apiMisuse : type==GL_DEBUG_TYPE_PERFORMANCE ? DiagnosticKind::performance : DiagnosticKind::other;
            event.componentId=self.currentGroup;
            event.backendDetail="OpenGL:"+std::to_string(source)+":"+std::to_string(type)+":"+std::to_string(id);
            self.sink(std::move(event));
        } catch (...) {
            self.pendingDebugError = std::current_exception();
        }
    }
    explicit Impl(Window handle, RendererTestHooks* test, DebugContext debug, std::function<void(RenderDiagnostic)> callback,
                  std::function<void(std::string_view, std::exception_ptr)> onDebugError)
        :window(handle), hooks(test), sink(std::move(callback)), debugError(std::move(onDebugError)) {
        DebugErrorScope report{*this};
        try {
#ifdef NDEBUG
            const bool debugEnabled=debug==DebugContext::on;
#else
            const bool debugEnabled=debug!=DebugContext::off;
#endif
            auto to16=[](const std::string& value) { return utf16FromUtf8(value); };
#ifdef _WIN32
            dc=GetDC(window);
            require(dc != nullptr, StartupFailureKind::contextCreation, u"GetDC failed");
            PIXELFORMATDESCRIPTOR pfd{};pfd.nSize=sizeof(pfd);pfd.nVersion=1;
            pfd.dwFlags=PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER;pfd.iPixelType=PFD_TYPE_RGBA;pfd.cColorBits=32;pfd.cAlphaBits=8;
            int format=GetPixelFormat(dc);
            if (!format) {
                format=ChoosePixelFormat(dc,&pfd);
                require(format && SetPixelFormat(dc,format,&pfd), StartupFailureKind::contextCreation, u"Pixel format failed");
            }
            bootstrap=wglCreateContext(dc);
            require(bootstrap && wglMakeCurrent(dc,bootstrap), StartupFailureKind::contextCreation, u"WGL bootstrap failed");
            using Create=HGLRC(WINAPI*)(HDC,HGLRC,const int*);
            auto getString = reinterpret_cast<PFNGLGETSTRINGPROC>(symbol("glGetString"));
            auto version = reinterpret_cast<const char*>(getString(GL_VERSION));
            auto vendor = reinterpret_cast<const char*>(getString(GL_RENDERER));
            std::string actual = std::string(version ? version : "unknown") + " / " + (vendor ? vendor : "unknown");
            if (hooks && hooks->failContext33) throw StartupError{{StartupFailureKind::contextVersion,u"OpenGL 3.3 core",u"2.1",u"OpenGL 3.3 core is required"}};
            auto create = reinterpret_cast<Create>(findSymbol("wglCreateContextAttribsARB"));
            if (!create)
                throw StartupError{{StartupFailureKind::contextVersion,u"OpenGL 3.3 core",to16(actual),u"OpenGL 3.3 core is required"}};
            using Extensions=const char*(WINAPI*)(HDC);
            auto extproc=wglGetProcAddress("wglGetExtensionsStringARB");
            auto ext=extproc ? reinterpret_cast<Extensions>(extproc)(dc) : nullptr;
            std::string extensions=ext ? ext : "";
            bool robust=!(hooks && hooks->hideRobustness) && extensions.find("WGL_ARB_create_context_robustness")!=std::string::npos;
            int flags=(debugEnabled ? 0x0001 : 0) | (robust ? 0x0004 : 0);
            std::vector<int> attributes={0x2091,3,0x2092,3,0x9126,1,0x2094,flags};
            if (robust) { attributes.push_back(0x8256); attributes.push_back(0x8252); }
            attributes.push_back(0);
            context=create(dc,nullptr,attributes.data());
            if (!context) {
                int major=0, minor=0; if (version) sscanf_s(version,"%d.%d",&major,&minor);
                auto kind=(major<3 || (major==3 && minor<3)) ? StartupFailureKind::contextVersion : StartupFailureKind::contextCreation;
                throw StartupError{{kind,u"OpenGL 3.3 core",to16(actual),u"Unable to create OpenGL 3.3 core context"}};
            }
            require(wglMakeCurrent(nullptr,nullptr) != FALSE, StartupFailureKind::contextCreation, u"WGL detach failed");
            require(wglDeleteContext(bootstrap) != FALSE, StartupFailureKind::contextCreation, u"WGL bootstrap cleanup failed");
            bootstrap=nullptr;
            activateForStartup();
            using SwapInterval = BOOL (WINAPI*)(int);
            if (auto interval = findSymbol("wglSwapIntervalEXT")) reinterpret_cast<SwapInterval>(interval)(1);
#else
            const bool robust = createEglContext(debugEnabled);
#endif
            gl.load();
            GLint major=0,minor=0,profile=0,flagsActual=0;
            gl.glGetIntegerv(GL_MAJOR_VERSION,&major);gl.glGetIntegerv(GL_MINOR_VERSION,&minor);
            gl.glGetIntegerv(GL_CONTEXT_PROFILE_MASK,&profile);gl.glGetIntegerv(GL_CONTEXT_FLAGS,&flagsActual);
            auto string16=[&](GLenum key) { auto p=reinterpret_cast<const char*>(gl.glGetString(key)); return to16(p ? p : ""); };
            caps.version=string16(GL_VERSION); caps.vendor=string16(GL_VENDOR); caps.renderer=string16(GL_RENDERER);
            if (major < 3 || (major == 3 && minor < 3) || !(profile & GL_CONTEXT_CORE_PROFILE_BIT))
                throw StartupError{{StartupFailureKind::contextVersion,u"OpenGL 3.3 core",caps.version,u"OpenGL 3.3 core is required"}};
            caps.debugContext=(flagsActual & GL_CONTEXT_FLAG_DEBUG_BIT)!=0;
            if (debugEnabled && !(hooks && hooks->hideKhrDebug)) {
                using GetStringi=PFNGLGETSTRINGIPROC;
                auto getStringI=reinterpret_cast<GetStringi>(symbol("glGetStringi"));
                GLint count=0; gl.glGetIntegerv(GL_NUM_EXTENSIONS,&count);
                bool supported=major>4 || (major==4 && minor>=3);
                for (GLint i=0;i<count;++i) { auto extname=reinterpret_cast<const char*>(getStringI(GL_EXTENSIONS,static_cast<GLuint>(i))); if (extname && std::string(extname)=="GL_KHR_debug") supported=true; }
                if (supported) {
                    auto callbackProc=reinterpret_cast<PFNGLDEBUGMESSAGECALLBACKPROC>(findSymbol("glDebugMessageCallback"));
                    auto pushProc=reinterpret_cast<PFNGLPUSHDEBUGGROUPPROC>(findSymbol("glPushDebugGroup"));
                    auto popProc=reinterpret_cast<PFNGLPOPDEBUGGROUPPROC>(findSymbol("glPopDebugGroup"));
                    if (callbackProc && pushProc && popProc) {
                        debugCallback=callbackProc;
                        pushGroup=pushProc;
                        popGroup=popProc;
                        gl.glEnable(GL_DEBUG_OUTPUT); gl.glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
                        debugCallback(receive,this); caps.debugMessages=true;
                    }
                }
            }
            if (robust) {
                GLint strategy = 0;
                gl.glGetIntegerv(GL_RESET_NOTIFICATION_STRATEGY, &strategy);
                if (strategy == GL_LOSE_CONTEXT_ON_RESET) {
                    const char* status = major > 4 || (major == 4 && minor >= 5)
                        ? "glGetGraphicsResetStatus" : "glGetGraphicsResetStatusARB";
                    resetStatus = reinterpret_cast<PFNGLGETGRAPHICSRESETSTATUSPROC>(findSymbol(status));
                }
            }
            caps.resetDetection=resetStatus!=nullptr;
            if (hooks && !hooks->startupResourceError.empty())
                throw StartupError{{StartupFailureKind::resource, {}, {}, to16(hooks->startupResourceError)}};
            scene=std::make_unique<Scene>(gl);
            auto fragment = hooks ? hooks->fragmentShaderOverride : std::string{};
            if (hooks && hooks->rebuildAttempts > 0 && std::exchange(hooks->failRebuildOnce, false)) fragment = "invalid shader";
            scene->init(fragment);
            if (gl.glGetError()!=GL_NO_ERROR) throw StartupError{{StartupFailureKind::resource,{}, {},u"OpenGL resource creation failed"}};
        } catch (...) { release(); throw; }
    }
#ifndef _WIN32
    bool createEglContext(bool debug) {
        auto display = window.display();
        if (hooks && hooks->failContext33)
            throw StartupError{{StartupFailureKind::contextVersion,u"OpenGL 3.3 core",u"2.1",u"OpenGL 3.3 core is required"}};
        if (!eglBindAPI(EGL_OPENGL_API))
            throw StartupError{{StartupFailureKind::contextCreation, {}, {}, u"EGL could not bind the OpenGL API"}};
        surface = window.createSurface();
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
            EGL_CONTEXT_OPENGL_DEBUG, debug ? EGL_TRUE : EGL_FALSE, EGL_NONE};
        bool robust = false;
        if (!(hooks && hooks->hideRobustness)) {
            std::vector<EGLint> robustAttributes(std::begin(attributes), std::end(attributes) - 1);
            robustAttributes.insert(robustAttributes.end(), {EGL_CONTEXT_OPENGL_ROBUST_ACCESS, EGL_TRUE,
                EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY, EGL_LOSE_CONTEXT_ON_RESET, EGL_NONE});
            context = eglCreateContext(display, window.config(), EGL_NO_CONTEXT, robustAttributes.data());
            robust = context != EGL_NO_CONTEXT;
        }
        if (!robust) context = eglCreateContext(display, window.config(), EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT) {
            auto code = eglGetError();
            context = eglCreateContext(display, window.config(), EGL_NO_CONTEXT, nullptr);
            std::u16string actual = u"unavailable";
            auto kind = StartupFailureKind::contextCreation;
            if (context != EGL_NO_CONTEXT && makeCurrent()) {
                auto getString = reinterpret_cast<PFNGLGETSTRINGPROC>(symbol("glGetString"));
                const auto* version = reinterpret_cast<const char*>(getString(GL_VERSION));
                int major = 0, minor = 0;
                if (version) {
                    actual = utf16FromUtf8(version);
                    if (std::sscanf(version, "%d.%d", &major, &minor) == 2 && (major < 3 || (major == 3 && minor < 3)))
                        kind = StartupFailureKind::contextVersion;
                }
            }
            throw StartupError{{kind,u"OpenGL 3.3 core",std::move(actual),
                u"EGL could not create an OpenGL 3.3 core context (error " + utf16FromUtf8(std::to_string(code)) + u")"}};
        }
        activateForStartup();
        eglSwapInterval(display, 1);
        return robust;
    }
#endif
    bool makeCurrent() {
#ifdef _WIN32
        return context && wglMakeCurrent(dc, context);
#else
        return context != EGL_NO_CONTEXT && eglMakeCurrent(window.display(), surface, surface, context);
#endif
    }
    void activateForStartup() {
        require(makeCurrent(), StartupFailureKind::contextCreation, u"OpenGL context activation failed");
    }
    void activate() {
        require(makeCurrent(), RendererFailureKind::resourceFailed, u"OpenGL context activation failed");
    }
    void present() {
#ifdef _WIN32
        if (!SwapBuffers(dc)) throw FrameError{{RendererFailureKind::presentFailed,GetLastError(),u"SwapBuffers failed"},{}};
#else
        if (!eglSwapBuffers(window.display(), surface)) {
            const auto code = eglGetError();
            const auto kind = code == EGL_CONTEXT_LOST ? RendererFailureKind::deviceReset : RendererFailureKind::presentFailed;
            throw FrameError{{kind,static_cast<std::uint32_t>(code),u"EGL window presentation failed"},{}};
        }
#endif
    }
    void release() {
        if (makeCurrent()) {
            if (debugCallback) debugCallback(nullptr,nullptr);
            scene.reset();
        } else if (scene) {
            // With a lost context its objects are already inaccessible. Avoid GL calls
            // against a different host's current context.
            scene->program = scene->vao = scene->fbo = scene->target = 0;
            std::fill(std::begin(scene->textures), std::end(scene->textures), 0);
            scene.reset();
        }
#ifdef _WIN32
        if ((context && wglGetCurrentContext()==context) || (bootstrap && wglGetCurrentContext()==bootstrap))
            wglMakeCurrent(nullptr,nullptr);
        if(context)wglDeleteContext(context);
        if(bootstrap)wglDeleteContext(bootstrap);
        if(dc)ReleaseDC(window,dc);
#else
        auto display = window.display();
        if (context != EGL_NO_CONTEXT && eglGetCurrentContext()==context)
            eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display,context);
        if (surface != EGL_NO_SURFACE) eglDestroySurface(display,surface);
#endif
    }
    ~Impl(){release();}
    void execute(const DrawList& list,int width,int height,bool offscreen) {
        auto& g=gl; auto& sc=*scene;
        if(offscreen){
            g.glBindTexture(GL_TEXTURE_2D,sc.target);
            g.glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
            g.glBindFramebuffer(GL_FRAMEBUFFER,sc.fbo);
            g.glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,sc.target,0);
            require(g.glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
                RendererFailureKind::resourceFailed, u"Framebuffer incomplete");
        } else g.glBindFramebuffer(GL_FRAMEBUFFER,0);
        g.glViewport(0,0,width,height);g.glDisable(GL_FRAMEBUFFER_SRGB);g.glDisable(GL_DITHER);
        g.glEnable(GL_BLEND);g.glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
        g.glUseProgram(sc.program);g.glBindVertexArray(sc.vao);g.glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        auto uniform=[&](const char* name){return g.glGetUniformLocation(sc.program,name);};
        g.glUniform2f(uniform("screen"),float(width),float(height));
        g.glUniform1i(uniform("atlas"),0);
        // Resolve the complete frame before uploading. An eviction invalidates borrowed
        // pages, so retry once from the new generation; a frame larger than the atlas
        // is consumed one glyph at a time instead.
        std::vector<ResolvedGlyph> resolved(list.commands.size());
        bool segmented=false;
        for(int attempt=0;attempt<2;++attempt){
            bool reset=false;
            for(std::size_t i=0;i<list.commands.size();++i){
                const auto& command=list.commands[i];
                resolved[i]=command.resolve?command.resolve():ResolvedGlyph{command.rect,command.coverage};
                if(resolved[i].reset){reset=true;break;}
            }
            if(!reset)break;
            if(attempt==1)segmented=true;
        }
        std::unordered_map<const AtlasPage*,unsigned> pages;
        if(!segmented){
            for(const auto& glyph:resolved)if(glyph.region.page && !pages.contains(glyph.region.page)){
                if(pages.size()==4){segmented=true;break;}
                unsigned slot=static_cast<unsigned>(pages.size());pages.emplace(glyph.region.page,slot);
                const auto& page=*glyph.region.page;g.glBindTexture(GL_TEXTURE_2D,sc.textures[slot]);
                g.glTexImage2D(GL_TEXTURE_2D,0,GL_R8,page.width,page.height,0,GL_RED,GL_UNSIGNED_BYTE,page.pixels.data());
            }
        }
        if(!segmented){sc.atlasWidth=0;sc.atlasHeight=0;}
        for(std::size_t index=0;index<list.commands.size();++index){
            const auto& command=list.commands[index];
            if(command.type==DrawCommand::Type::beginGroup) {
                currentGroup=command.owner;
#ifndef NDEBUG
                if(pushGroup) pushGroup(GL_DEBUG_SOURCE_APPLICATION,0,static_cast<GLsizei>(currentGroup.size()),currentGroup.c_str());
#endif
                continue;
            }
            if(command.type==DrawCommand::Type::endGroup) {
#ifndef NDEBUG
                if(popGroup) popGroup();
#endif
                currentGroup.clear(); continue;
            }
            if(command.type==DrawCommand::Type::clear){
                g.glDisable(GL_SCISSOR_TEST);g.glClearColor(command.color.r/255.f,command.color.g/255.f,command.color.b/255.f,command.color.a/255.f);g.glClear(GL_COLOR_BUFFER_BIT);continue;
            }
            if(command.type==DrawCommand::Type::clip){
                auto clip=intersect(command.rect,{0,0,width,height});g.glEnable(GL_SCISSOR_TEST);
                g.glScissor(clip.x,height-clip.y-clip.h,clip.w,clip.h);continue;
            }
            if(command.type!=DrawCommand::Type::fill && command.type!=DrawCommand::Type::rounded && command.type!=DrawCommand::Type::glyph)continue;
            auto glyph=segmented?(command.resolve?command.resolve():ResolvedGlyph{command.rect,command.coverage}):resolved[index];
            if(command.type==DrawCommand::Type::glyph && !glyph.region.page)continue;
            auto rect=glyph.rect;if(rect.w<=0 || rect.h<=0)continue;
            int kind=command.type==DrawCommand::Type::rounded?1:command.type==DrawCommand::Type::glyph?2:0;
            if(kind==2){const auto& page=*glyph.region.page;
                if(!segmented)g.glBindTexture(GL_TEXTURE_2D,sc.textures[pages.at(&page)]);
                else {g.glBindTexture(GL_TEXTURE_2D,sc.textures[0]);
                // Each borrowed region is uploaded and drawn before the next
                // resolution can evict its CPU page.
                if(sc.atlasWidth!=page.width || sc.atlasHeight!=page.height){
                    g.glTexImage2D(GL_TEXTURE_2D,0,GL_R8,page.width,page.height,0,GL_RED,GL_UNSIGNED_BYTE,nullptr);
                    sc.atlasWidth=page.width;sc.atlasHeight=page.height;
                }
                auto r=glyph.region.rect;g.glPixelStorei(GL_UNPACK_ROW_LENGTH,page.width);
                g.glTexSubImage2D(GL_TEXTURE_2D,0,r.x,r.y,r.w,r.h,GL_RED,GL_UNSIGNED_BYTE,page.pixels.data()+static_cast<std::size_t>(r.y)*page.width+r.x);
                g.glPixelStorei(GL_UNPACK_ROW_LENGTH,0);}
                g.glUniform2f(uniform("atlasOrigin"),float(glyph.region.rect.x),float(glyph.region.rect.y));}
            g.glUniform4f(uniform("rect"),float(rect.x),float(rect.y),float(rect.w),float(rect.h));
            g.glUniform4f(uniform("tint"),command.color.r/255.f,command.color.g/255.f,command.color.b/255.f,command.color.a/255.f);
            g.glUniform1f(uniform("radius"),float(command.radius));g.glUniform1i(uniform("kind"),kind);
            g.glDrawArrays(GL_TRIANGLES,0,6);
        }
        if (hooks && hooks->misuseOnce) { hooks->misuseOnce=false; g.glEnable(0xffffffffu); (void)g.glGetError(); }
        // After a device reset the error query keeps answering GL_CONTEXT_LOST, so draining
        // "until GL_NO_ERROR" never ends; stop at a lost context and bound the drain anyway.
        constexpr GLenum contextLost=0x0507;  // GL_CONTEXT_LOST
        const bool simulateLost=hooks && hooks->contextLostAtFrame && hooks->contextLostAtFrame<=frames+1;
        GLenum error=GL_NO_ERROR, first=GL_NO_ERROR;
        std::vector<unsigned> errors;
        for (int i=0; i<64 && (error=simulateLost ? contextLost : g.glGetError())!=GL_NO_ERROR; ++i) {
            if (first==GL_NO_ERROR) first=error;
            errors.push_back(error);
            if (error==contextLost) break;
        }
        ++frames;
        if (simulateLost) hooks->contextLostAtFrame=0;
        if (hooks && hooks->resetAtFrame==frames) { hooks->resetAtFrame=0; throw FrameError{{RendererFailureKind::deviceReset,0x8253,u"Graphics reset"}}; }
        if (resetStatus) { auto reset=resetStatus(); if (reset!=GL_NO_ERROR) throw FrameError{{RendererFailureKind::deviceReset,reset,u"Graphics reset"}}; }
        if (error==contextLost) throw FrameError{{RendererFailureKind::deviceReset,contextLost,u"Graphics reset"},std::move(errors)};
        if (hooks && hooks->errorAtFrame==frames) { first=hooks->injectedError; errors.push_back(first); hooks->errorAtFrame=0; }
        if (first!=GL_NO_ERROR) throw FrameError{{RendererFailureKind::frameError,first,u"OpenGL frame failed"},std::move(errors)};
    }
};
Renderer::Renderer(Window window, RendererTestHooks* hooks, DebugContext debug, std::function<void(RenderDiagnostic)> sink,
                   std::function<void(std::string_view, std::exception_ptr)> debugError)
    :impl_(std::make_unique<Impl>(window, hooks, debug, std::move(sink), std::move(debugError))){}
Renderer::Renderer()=default;
Renderer::~Renderer()=default;
RenderDiagnostic frameDiagnostic(unsigned code) {
    RenderDiagnostic diagnostic; diagnostic.backend=u"OpenGL"; diagnostic.severity=DiagnosticSeverity::error;
    diagnostic.kind=DiagnosticKind::other; diagnostic.nativeCode=code; diagnostic.nativeMessage="OpenGL frame error";
    return diagnostic;
}
void Renderer::restoreAtlas(const std::vector<const AtlasPage*>& pages) {
    Impl::DebugErrorScope report{*impl_};
    impl_->activateForStartup();
    auto& gl=impl_->gl;
    for (std::size_t i=0; i<pages.size() && i<4; ++i) {
        const auto& page=*pages[i]; gl.glBindTexture(GL_TEXTURE_2D,impl_->scene->textures[i]);
        gl.glTexImage2D(GL_TEXTURE_2D,0,GL_R8,page.width,page.height,0,GL_RED,GL_UNSIGNED_BYTE,page.pixels.data());
    }
    require(gl.glGetError() == GL_NO_ERROR, StartupFailureKind::resource, u"Atlas upload failed");
}
double Renderer::draw(const DrawList& list,int width,int height,bool measure,bool offscreen,double* submissionMs,std::chrono::steady_clock::time_point* presented){
    RendererTestHooks::injectInternalError(impl_->hooks, RendererTestHooks::InternalErrorSite::rendererDraw);
    Impl::DebugErrorScope report{*impl_};
    auto start=std::chrono::steady_clock::now();
    impl_->activate();
    auto& gl=impl_->gl;
    GLuint queries[2]{};
    if (measure) {
        // Bracket execution with timestamps. Some software drivers report a
        // zero start for their first GL_TIME_ELAPSED query.
        gl.glGenQueries(2, queries);
        gl.glQueryCounter(queries[0], GL_TIMESTAMP);
    }
    impl_->execute(list,width,height,offscreen);
    if (measure) gl.glQueryCounter(queries[1], GL_TIMESTAMP);
    if(submissionMs) *submissionMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    if(!offscreen) impl_->present();
    if(presented) *presented=std::chrono::steady_clock::now();
    if (!measure) return 0;
    GLuint64 begin=0, end=0;
    gl.glGetQueryObjectui64v(queries[0], GL_QUERY_RESULT, &begin);
    gl.glGetQueryObjectui64v(queries[1], GL_QUERY_RESULT, &end);
    gl.glDeleteQueries(2, queries);
    return (double(end) - double(begin)) / 1000000.0;
}
RendererCapabilities Renderer::capabilities() const { return impl_->caps; }
std::string Renderer::name() const {
    return utf8FromUtf16(impl_->caps.renderer) + " / " + utf8FromUtf16(impl_->caps.version);
}
Image Renderer::readBack(const DrawList& list,int width,int height){
    Impl::DebugErrorScope report{*impl_};
    impl_->activate();
    impl_->execute(list,width,height,true);auto& gl=impl_->gl;gl.glFinish();
    Image result{width,height,std::vector<unsigned char>(static_cast<std::size_t>(width)*height*4)};
    std::vector<unsigned char> raw(result.pixels.size());gl.glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,raw.data());
    const auto stride=static_cast<std::size_t>(width)*4;
    for(int y=0;y<height;++y)std::copy_n(raw.data()+static_cast<std::size_t>(height-1-y)*stride,stride,result.pixels.data()+static_cast<std::size_t>(y)*stride);
    return result;
}

GpuComparison compareDrawList(Renderer& renderer, const DrawList& list, int width, int height, int fault) {
    auto reference = renderCpu(list, width, height);
    std::vector<Rect> regions;
    std::vector<GpuRegion> observed;
    std::string owner;
    bool popup = false;
    unsigned roles = 0;
    const Rect viewport{0, 0, width, height};
    Rect clip = viewport;
    for (std::size_t i = 0; i < list.commands.size(); ++i) {
        const auto& command = list.commands[i];
        if (command.type == DrawCommand::Type::clip) {
            clip = intersect(command.rect, viewport);
            continue;
        }
        if (command.type == DrawCommand::Type::beginGroup) {
            owner = command.owner;
            popup = command.popup;
            continue;
        }
        if (command.type == DrawCommand::Type::endGroup) {
            owner.clear();
            popup = false;
            continue;
        }
        if (command.role == PaintRole::content) continue;
        const auto bounds = intersect(command.resolve ? command.resolve().rect : command.rect, clip);
        if (bounds.w <= 0 || bounds.h <= 0) continue;
        const auto role = static_cast<unsigned>(command.role);
        const bool ink = commandInk(list, i, i + 1, clip, width, height);
        regions.push_back(bounds);
        observed.push_back({bounds, owner, role, popup, ink, false});
        if (ink) roles |= role;
    }

    DrawList altered;
    if (fault) {
        altered = list;
        for (auto& command : altered.commands) {
            const auto role = static_cast<unsigned>(command.role);
            if (fault == 1 && (role & static_cast<unsigned>(PaintRole::caret))) ++command.rect.x;
            if (fault == 2 && (role & static_cast<unsigned>(PaintRole::focusIndicator))) command.color.a = 0;
        }
    }
    auto actual = renderer.readBack(fault ? altered : list, width, height);
    auto result = compareImages(reference, actual, regions);
    unsigned failedRoles = 0;
    for (std::size_t i = 0; i < observed.size(); ++i) {
        auto& region = observed[i];
        region.passed = region.ink && i < result.regionPass.size() && result.regionPass[i];
        if (!region.passed) failedRoles |= region.role;
    }
    const bool passed = !failedRoles && result.regionsOk &&
        result.differentPixels * 200 <= static_cast<std::size_t>(width) * height;
    return {std::move(reference), std::move(actual), std::move(result), roles, failedRoles, std::move(observed), passed};
}
}
