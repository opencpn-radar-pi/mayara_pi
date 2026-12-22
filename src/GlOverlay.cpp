/******************************************************************************
 * mayara_pi - draws the chart overlay's strips with OpenGL.
 *****************************************************************************/
#include <wx/wx.h>

#include <cstddef>
#include <cstdlib>
#include <cstring>

#if defined(USE_ANDROID_GLES2)
#include <GLES2/gl2.h>
#elif defined(__WXOSX__)
#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION
#endif
#include <OpenGL/gl.h>
#elif defined(_WIN32)
#include <GL/gl.h>
#else
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#include "GlOverlay.h"

// What the OpenGL 2.0 / ES 2.0 calls below need, for headers that stop at 1.1.
#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER 0x8B31
#endif
#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER 0x8B30
#endif
#ifndef GL_COMPILE_STATUS
#define GL_COMPILE_STATUS 0x8B81
#endif
#ifndef GL_LINK_STATUS
#define GL_LINK_STATUS 0x8B82
#endif
#ifndef GL_CURRENT_PROGRAM
#define GL_CURRENT_PROGRAM 0x8B8D
#endif
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_ARRAY_BUFFER_BINDING
#define GL_ARRAY_BUFFER_BINDING 0x8894
#endif
#ifndef GL_ACTIVE_TEXTURE
#define GL_ACTIVE_TEXTURE 0x84E0
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_BLEND_DST_RGB
#define GL_BLEND_DST_RGB 0x80C8
#endif
#ifndef GL_BLEND_SRC_RGB
#define GL_BLEND_SRC_RGB 0x80C9
#endif
#ifndef GL_BLEND_DST_ALPHA
#define GL_BLEND_DST_ALPHA 0x80CA
#endif
#ifndef GL_BLEND_SRC_ALPHA
#define GL_BLEND_SRC_ALPHA 0x80CB
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_ENABLED
#define GL_VERTEX_ATTRIB_ARRAY_ENABLED 0x8622
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_SIZE
#define GL_VERTEX_ATTRIB_ARRAY_SIZE 0x8623
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_STRIDE
#define GL_VERTEX_ATTRIB_ARRAY_STRIDE 0x8624
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_TYPE
#define GL_VERTEX_ATTRIB_ARRAY_TYPE 0x8625
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_NORMALIZED
#define GL_VERTEX_ATTRIB_ARRAY_NORMALIZED 0x886A
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_POINTER
#define GL_VERTEX_ATTRIB_ARRAY_POINTER 0x8645
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING
#define GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING 0x889F
#endif

// Windows' opengl32.dll exports OpenGL 1.1 and nothing later: the rest comes
// from the driver at run time. Elsewhere the library exports them and the
// headers above declare them, so the calls are plain calls.
#ifdef _WIN32
#ifndef APIENTRY
#define APIENTRY __stdcall
#endif
namespace {
struct GlFunctions {
  GLuint(APIENTRY* CreateShader)(GLenum);
  void(APIENTRY* ShaderSource)(GLuint, GLsizei, const char* const*,
                               const GLint*);
  void(APIENTRY* CompileShader)(GLuint);
  void(APIENTRY* GetShaderiv)(GLuint, GLenum, GLint*);
  void(APIENTRY* GetShaderInfoLog)(GLuint, GLsizei, GLsizei*, char*);
  void(APIENTRY* DeleteShader)(GLuint);
  GLuint(APIENTRY* CreateProgram)();
  void(APIENTRY* AttachShader)(GLuint, GLuint);
  void(APIENTRY* BindAttribLocation)(GLuint, GLuint, const char*);
  void(APIENTRY* LinkProgram)(GLuint);
  void(APIENTRY* GetProgramiv)(GLuint, GLenum, GLint*);
  void(APIENTRY* GetProgramInfoLog)(GLuint, GLsizei, GLsizei*, char*);
  void(APIENTRY* DeleteProgram)(GLuint);
  GLboolean(APIENTRY* IsProgram)(GLuint);
  void(APIENTRY* UseProgram)(GLuint);
  GLint(APIENTRY* GetUniformLocation)(GLuint, const char*);
  void(APIENTRY* Uniform1i)(GLint, GLint);
  void(APIENTRY* Uniform4f)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
  void(APIENTRY* UniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat*);
  void(APIENTRY* VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean,
                                      GLsizei, const void*);
  void(APIENTRY* EnableVertexAttribArray)(GLuint);
  void(APIENTRY* DisableVertexAttribArray)(GLuint);
  void(APIENTRY* GetVertexAttribiv)(GLuint, GLenum, GLint*);
  void(APIENTRY* GetVertexAttribPointerv)(GLuint, GLenum, GLvoid**);
  void(APIENTRY* BlendFuncSeparate)(GLenum, GLenum, GLenum, GLenum);
  void(APIENTRY* BindBuffer)(GLenum, GLuint);
};
GlFunctions g_gl = {};

template <typename F>
bool Load(F* f, const char* name) {
  *f = reinterpret_cast<F>(wglGetProcAddress(name));
  return *f != nullptr;
}

// All of them, or none: a half-loaded set would fail at the first missing one.
bool LoadGlFunctions() {
  static int state = 0;  // 0 untried, 1 loaded, -1 missing
  if (state == 0) {
    bool ok = true;
    ok &= Load(&g_gl.CreateShader, "glCreateShader");
    ok &= Load(&g_gl.ShaderSource, "glShaderSource");
    ok &= Load(&g_gl.CompileShader, "glCompileShader");
    ok &= Load(&g_gl.GetShaderiv, "glGetShaderiv");
    ok &= Load(&g_gl.GetShaderInfoLog, "glGetShaderInfoLog");
    ok &= Load(&g_gl.DeleteShader, "glDeleteShader");
    ok &= Load(&g_gl.CreateProgram, "glCreateProgram");
    ok &= Load(&g_gl.AttachShader, "glAttachShader");
    ok &= Load(&g_gl.BindAttribLocation, "glBindAttribLocation");
    ok &= Load(&g_gl.LinkProgram, "glLinkProgram");
    ok &= Load(&g_gl.GetProgramiv, "glGetProgramiv");
    ok &= Load(&g_gl.GetProgramInfoLog, "glGetProgramInfoLog");
    ok &= Load(&g_gl.DeleteProgram, "glDeleteProgram");
    ok &= Load(&g_gl.IsProgram, "glIsProgram");
    ok &= Load(&g_gl.UseProgram, "glUseProgram");
    ok &= Load(&g_gl.GetUniformLocation, "glGetUniformLocation");
    ok &= Load(&g_gl.Uniform1i, "glUniform1i");
    ok &= Load(&g_gl.Uniform4f, "glUniform4f");
    ok &= Load(&g_gl.UniformMatrix4fv, "glUniformMatrix4fv");
    ok &= Load(&g_gl.VertexAttribPointer, "glVertexAttribPointer");
    ok &= Load(&g_gl.EnableVertexAttribArray, "glEnableVertexAttribArray");
    ok &= Load(&g_gl.DisableVertexAttribArray, "glDisableVertexAttribArray");
    ok &= Load(&g_gl.GetVertexAttribiv, "glGetVertexAttribiv");
    ok &= Load(&g_gl.GetVertexAttribPointerv, "glGetVertexAttribPointerv");
    ok &= Load(&g_gl.BindBuffer, "glBindBuffer");
    ok &= Load(&g_gl.BlendFuncSeparate, "glBlendFuncSeparate");
    state = ok ? 1 : -1;
  }
  return state == 1;
}
}  // namespace

#define glCreateShader g_gl.CreateShader
#define glShaderSource g_gl.ShaderSource
#define glCompileShader g_gl.CompileShader
#define glGetShaderiv g_gl.GetShaderiv
#define glGetShaderInfoLog g_gl.GetShaderInfoLog
#define glDeleteShader g_gl.DeleteShader
#define glCreateProgram g_gl.CreateProgram
#define glAttachShader g_gl.AttachShader
#define glBindAttribLocation g_gl.BindAttribLocation
#define glLinkProgram g_gl.LinkProgram
#define glGetProgramiv g_gl.GetProgramiv
#define glGetProgramInfoLog g_gl.GetProgramInfoLog
#define glDeleteProgram g_gl.DeleteProgram
#define glIsProgram g_gl.IsProgram
#define glUseProgram g_gl.UseProgram
#define glGetUniformLocation g_gl.GetUniformLocation
#define glUniform1i g_gl.Uniform1i
#define glUniform4f g_gl.Uniform4f
#define glUniformMatrix4fv g_gl.UniformMatrix4fv
#define glVertexAttribPointer g_gl.VertexAttribPointer
#define glEnableVertexAttribArray g_gl.EnableVertexAttribArray
#define glDisableVertexAttribArray g_gl.DisableVertexAttribArray
#define glGetVertexAttribiv g_gl.GetVertexAttribiv
#define glGetVertexAttribPointerv g_gl.GetVertexAttribPointerv
#define glBindBuffer g_gl.BindBuffer
#define glBlendFuncSeparate g_gl.BlendFuncSeparate
#else
namespace {
bool LoadGlFunctions() { return true; }
}  // namespace
#endif

namespace {

// GLSL 1.00 (ES) and 1.10 (desktop) alike: no #version line, and a precision
// statement only where the language has one.
const char* const kVertexShader =
    "attribute vec2 aPos;\n"
    "attribute vec2 aUV;\n"
    "uniform mat4 uMVP;\n"
    "varying vec2 vUV;\n"
    "void main() {\n"
    "  vUV = aUV;\n"
    "  gl_Position = uMVP * vec4(aPos, 0.0, 1.0);\n"
    "}\n";

const char* const kTextureShader =
    "#ifdef GL_ES\n"
    "precision mediump float;\n"
    "#endif\n"
    "uniform sampler2D uTex;\n"
    "uniform vec4 uColor;\n"
    "varying vec2 vUV;\n"
    "void main() {\n"
    "  gl_FragColor = texture2D(uTex, vUV) * uColor;\n"
    "}\n";

const char* const kColourShader =
    "#ifdef GL_ES\n"
    "precision mediump float;\n"
    "#endif\n"
    "uniform vec4 uColor;\n"
    "varying vec2 vUV;\n"
    "void main() {\n"
    "  gl_FragColor = uColor;\n"
    "}\n";

const GLuint kPosAttrib = 0;
const GLuint kUvAttrib = 1;

GLuint Compile(GLenum type, const char* source) {
  GLuint sh = glCreateShader(type);
  if (!sh) return 0;
  const char* sources[1] = {source};
  glShaderSource(sh, 1, sources, nullptr);
  glCompileShader(sh);
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512] = {0};
    glGetShaderInfoLog(sh, sizeof(log) - 1, nullptr, log);
    wxLogMessage("mayara_pi: overlay shader did not compile: %s", log);
    glDeleteShader(sh);
    return 0;
  }
  return sh;
}

GLuint Link(const char* fragment_source) {
  GLuint vs = Compile(GL_VERTEX_SHADER, kVertexShader);
  GLuint fs = vs ? Compile(GL_FRAGMENT_SHADER, fragment_source) : 0;
  if (!fs) {
    if (vs) glDeleteShader(vs);
    return 0;
  }
  GLuint prog = glCreateProgram();
  glAttachShader(prog, vs);
  glAttachShader(prog, fs);
  glBindAttribLocation(prog, kPosAttrib, "aPos");
  glBindAttribLocation(prog, kUvAttrib, "aUV");
  glLinkProgram(prog);
  // Flagged for deletion; they go when the program does.
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLint ok = 0;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[512] = {0};
    glGetProgramInfoLog(prog, sizeof(log) - 1, nullptr, log);
    wxLogMessage("mayara_pi: overlay shaders did not link: %s", log);
    glDeleteProgram(prog);
    return 0;
  }
  return prog;
}

// The major version from GL_VERSION ("2.1 Metal - 89.3", "4.6.0 NVIDIA ...",
// "OpenGL ES 3.2 ..."), 0 when there is no current context.
int GlMajorVersion() {
  const char* v = reinterpret_cast<const char*>(glGetString(GL_VERSION));
  if (!v) return 0;
  while (*v && (*v < '0' || *v > '9')) ++v;
  return std::atoi(v);
}

struct Program {
  GLuint id = 0;
  GLint mvp = -1, colour = -1, tex = -1;
  bool mvp_set = false;  // this frame's projection loaded

  bool Build(const char* fragment_source) {
    id = Link(fragment_source);
    if (!id) return false;
    mvp = glGetUniformLocation(id, "uMVP");
    colour = glGetUniformLocation(id, "uColor");
    tex = glGetUniformLocation(id, "uTex");
    return true;
  }
};

}  // namespace

struct GlOverlay::Impl {
  enum Mode { kUntried, kShaders, kFixed, kNone };
  Mode mode = kUntried;
  Program textured, coloured;
  float mvp[16] = {0};

  // Saved by Begin(), put back by End().
  GLint program = 0, array_buffer = 0, texture = 0;
  // The two attributes the overlay points at its own vertices, as they were:
  // everything glVertexAttribPointer sets, to be set back.
  struct Attrib {
    GLint on = 0, size = 4, type = GL_FLOAT, normalized = 0, stride = 0,
          buffer = 0;
    GLvoid* pointer = nullptr;
    void Save(GLuint i) {
      glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &on);
      glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &size);
      glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &type);
      glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &normalized);
      glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
      glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
      glGetVertexAttribPointerv(i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
    }
    void Restore(GLuint i) const {
      glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(buffer));
      glVertexAttribPointer(i, size, static_cast<GLenum>(type),
                            normalized ? GL_TRUE : GL_FALSE, stride, pointer);
      if (on)
        glEnableVertexAttribArray(i);
      else
        glDisableVertexAttribArray(i);
    }
  };
  Attrib attrib[2];
  GLboolean blend = GL_FALSE;
  // Shader path only; the fixed path pushes these with glPushAttrib.
  GLint blend_src_rgb = GL_ONE, blend_dst_rgb = GL_ZERO,
        blend_src_alpha = GL_ONE, blend_dst_alpha = GL_ZERO;
  GLfloat line_width = 1.0f;

  // A program built for a mode that is then not used would otherwise stay
  // allocated for the context's life.
  void Drop(Program& p) {
    if (p.id) glDeleteProgram(p.id);
    p = Program();
  }

  void Choose() {
#if defined(USE_ANDROID_GLES2)
    mode = textured.Build(kTextureShader) && coloured.Build(kColourShader)
               ? kShaders
               : kNone;
#else
    const bool can = GlMajorVersion() >= 2 && LoadGlFunctions();
    mode = can && textured.Build(kTextureShader) &&
                   coloured.Build(kColourShader)
               ? kShaders
               : kFixed;
#endif
    // A program is only built once the functions loaded, so ids left over
    // from a half-built pair are safe to delete here.
    if (mode != kShaders) {
      Drop(textured);
      Drop(coloured);
    }
    // Choose() runs once per GL context, so this logs again after OpenGL is
    // switched off and on: the log then shows what the new context got.
    wxLogMessage("mayara_pi: chart overlay draws with %s",
                 mode == kShaders ? "shaders"
                 : mode == kFixed ? "fixed-function OpenGL"
                                  : "nothing (no usable shaders)");
  }

  void Use(Program& p) {
    glUseProgram(p.id);
    if (!p.mvp_set) {
      glUniformMatrix4fv(p.mvp, 1, GL_FALSE, mvp);
      p.mvp_set = true;
    }
  }

  // A strip in one plain colour.
  void Draw(GLenum prim, const OverlayStrip& strip, const Rgba& c) {
    if (strip.empty()) return;
    if (mode == kShaders) {
      Use(coloured);
      glUniform4f(coloured.colour, c.r / 255.0f, c.g / 255.0f, c.b / 255.0f,
                  c.a / 255.0f);
      Attribs(strip, false);
      glDrawArrays(prim, 0, static_cast<GLsizei>(strip.size()));
      return;
    }
#if !defined(USE_ANDROID_GLES2)
    glVertexPointer(2, GL_FLOAT, sizeof(OverlayVertex), &strip[0].x);
    glColor4ub(c.r, c.g, c.b, c.a);
    glDrawArrays(prim, 0, static_cast<GLsizei>(strip.size()));
#endif
  }

  void Attribs(const OverlayStrip& s, bool uv) {
    const GLsizei stride = sizeof(OverlayVertex);
    glEnableVertexAttribArray(kPosAttrib);
    glVertexAttribPointer(kPosAttrib, 2, GL_FLOAT, GL_FALSE, stride,
                          &s[0].x);
    if (uv) {
      glEnableVertexAttribArray(kUvAttrib);
      glVertexAttribPointer(kUvAttrib, 2, GL_FLOAT, GL_FALSE, stride,
                            &s[0].u);
    } else {
      glDisableVertexAttribArray(kUvAttrib);
    }
  }
};

GlOverlay::GlOverlay() : m(new Impl) {}
GlOverlay::~GlOverlay() = default;

bool GlOverlay::UsingShaders() const { return m->mode == Impl::kShaders; }

bool GlOverlay::Begin(int width, int height) {
  if (width <= 0 || height <= 0) return false;
  // OpenCPN makes a new context when OpenGL is switched off and on again, and
  // programs do not survive it: build them again in the new one.
  if (m->mode == Impl::kShaders && !glIsProgram(m->textured.id)) {
    m->textured = Program();
    m->coloured = Program();
    m->mode = Impl::kUntried;
  }
  if (m->mode == Impl::kUntried) m->Choose();
  if (m->mode == Impl::kNone) return false;

  m->blend = glIsEnabled(GL_BLEND);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &m->texture);
  if (m->mode == Impl::kShaders) {
    glGetIntegerv(GL_BLEND_SRC_RGB, &m->blend_src_rgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &m->blend_dst_rgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &m->blend_src_alpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &m->blend_dst_alpha);
    glGetFloatv(GL_LINE_WIDTH, &m->line_width);
  }
#if !defined(USE_ANDROID_GLES2)
  else {
    // OpenGL 1.x: OpenCPN's own matrices already map canvas pixels.
    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
    glPushAttrib(GL_CURRENT_BIT | GL_ENABLE_BIT | GL_LINE_BIT |
                 GL_COLOR_BUFFER_BIT);
    glEnableClientState(GL_VERTEX_ARRAY);
    // Colours come from glColor, not from an array left enabled by the host.
    glDisableClientState(GL_COLOR_ARRAY);
  }
#endif
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  if (m->mode == Impl::kShaders) {
    // Canvas pixels, y down, to clip space -- what piDC loads for plugins on
    // Android, where nothing else is there to inherit.
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    const float mvp[16] = {2.0f / w, 0, 0, 0, 0, -2.0f / h, 0, 0,
                           0,        0, 1, 0, -1, 1,         0, 1};
    std::memcpy(m->mvp, mvp, sizeof(mvp));
    m->textured.mvp_set = false;
    m->coloured.mvp_set = false;
    glGetIntegerv(GL_CURRENT_PROGRAM, &m->program);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &m->array_buffer);
    m->attrib[0].Save(kPosAttrib);
    m->attrib[1].Save(kUvAttrib);
    // Vertices come from client memory, which a bound buffer would hijack.
    glBindBuffer(GL_ARRAY_BUFFER, 0);
  }
  return true;
}

void GlOverlay::End() {
  if (m->mode == Impl::kShaders) {
    m->attrib[0].Restore(kPosAttrib);
    m->attrib[1].Restore(kUvAttrib);
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(m->array_buffer));
    glUseProgram(static_cast<GLuint>(m->program));
    glBlendFuncSeparate(static_cast<GLenum>(m->blend_src_rgb),
                        static_cast<GLenum>(m->blend_dst_rgb),
                        static_cast<GLenum>(m->blend_src_alpha),
                        static_cast<GLenum>(m->blend_dst_alpha));
    glLineWidth(m->line_width);
  }
#if !defined(USE_ANDROID_GLES2)
  else if (m->mode == Impl::kFixed) {
    glPopAttrib();
    glPopClientAttrib();
  }
#endif
  glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(m->texture));
  if (!m->blend) glDisable(GL_BLEND);
}

void GlOverlay::TexturedStrip(unsigned int texture, const OverlayStrip& strip,
                              float r, float g, float b, float a) {
  if (strip.empty()) return;
  glBindTexture(GL_TEXTURE_2D, texture);
  if (m->mode == Impl::kShaders) {
    m->Use(m->textured);
    // Sample from whichever unit is active; it is not ours to change.
    GLint unit = GL_TEXTURE0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
    glUniform1i(m->textured.tex, unit - GL_TEXTURE0);
    glUniform4f(m->textured.colour, r, g, b, a);
    m->Attribs(strip, true);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, static_cast<GLsizei>(strip.size()));
    return;
  }
#if !defined(USE_ANDROID_GLES2)
  glEnable(GL_TEXTURE_2D);
  glEnableClientState(GL_TEXTURE_COORD_ARRAY);
  glVertexPointer(2, GL_FLOAT, sizeof(OverlayVertex), &strip[0].x);
  glTexCoordPointer(2, GL_FLOAT, sizeof(OverlayVertex), &strip[0].u);
  glColor4f(r, g, b, a);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, static_cast<GLsizei>(strip.size()));
  glDisableClientState(GL_TEXTURE_COORD_ARRAY);
  glDisable(GL_TEXTURE_2D);
#endif
}

void GlOverlay::FillStrip(const OverlayStrip& strip, const Rgba& colour) {
  m->Draw(GL_TRIANGLE_STRIP, strip, colour);
}

void GlOverlay::LineStrip(const OverlayStrip& strip, const Rgba& colour) {
  glLineWidth(1.0f);
  m->Draw(GL_LINE_STRIP, strip, colour);
}
