/* Perspective-correct textured quads, drawn with raw GLES inside a wlroots render pass.
 * Flip 3D renders its cards into an offscreen buffer with this, which the scene graph
 * then shows as one ordinary buffer. Each vertex carries its screen position and the
 * perspective divisor w, so GL interpolates the texture coordinates correctly. */
#define GL_GLEXT_PROTOTYPES 1
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <stdio.h>
#include <string.h>

#include "wayhorn.h"

#define G3_FLIP_Y 1   /* 1 if the target comes out upside down */

static struct {
	struct wlr_renderer *r;
	struct wlr_buffer *buf;
	GLuint prog[2];        /* 0: GL_TEXTURE_2D, 1: GL_TEXTURE_EXTERNAL_OES */
	GLint u_tex[2], u_alpha[2], u_aa[2], u_opaque[2];
	bool tried, es2;                 /* es2: a card from before OpenGL ES 3 (Intel's of the first Core i3, which ran this on Vista) */
	GLuint copy_fbo;                 /* reads the source texture when a mipmapped copy is made */
	GLuint dead[64]; int ndead;      /* mipmapped copies waiting for a current GL context to be deleted */
	float max_aniso;
	struct {
		GLint prog, vp[4], vao, abuf, tex2d, atex, fbo;
		GLboolean blend, scissor, depth, cull;
		GLint src_rgb, dst_rgb, src_a, dst_a;
	} saved;
} G;

/* one source for both languages: the heads below give IN, OUT and the rest their OpenGL ES 3 or ES 2 names */
static const char *VS =
	"IN vec4 pos;\n"
	"IN vec2 uv;\n"
	"OUT vec2 v_uv;\n"
	"void main() { gl_Position = pos; v_uv = uv; }\n";

static const char *FS =
	"precision highp float;\n"
	"VARY vec2 v_uv;\n"
	"uniform SAMP tex;\n"
	"uniform float alpha;\n"
	"uniform float aa;\n"
	"uniform float opaque;\n"
	"void main() {\n"
	"  vec4 c = TEX(tex, v_uv);\n"
	"  if (opaque > 0.5) c.a = 1.0;\n"
	"  float e = 1.0;\n"
	"  if (aa > 0.5) {\n"
	"    vec2 f = max(fwidth(v_uv), vec2(1e-6));\n"
	"    vec2 d = min(v_uv, 1.0 - v_uv) / f;\n"
	"    e = clamp(min(d.x, d.y) + 0.5, 0.0, 1.0);\n"
	"  }\n"
	"  COLOR = c * (alpha * e);\n"
	"}\n";

static GLuint compile(GLenum type, const char *a, const char *b) {
	const char *src[2] = { a, b };
	GLuint s = glCreateShader(type);
	glShaderSource(s, 2, src, NULL);
	glCompileShader(s);
	GLint ok = 0;
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[512];
		glGetShaderInfoLog(s, sizeof log, NULL, log);
		wlr_log(WLR_ERROR, "flip3d shader: %s", log);
		glDeleteShader(s);
		return 0;
	}
	return s;
}

static GLuint build(bool ext) {
#define DEF3 "#define VARY in\n#define TEX texture\n"
#define DEF2 "#define VARY varying\n#define TEX texture2D\n#define COLOR gl_FragColor\n"
	const char *vhead = G.es2 ? "#version 100\n#define IN attribute\n#define OUT varying\n" : "#version 300 es\n#define IN in\n#define OUT out\n";
	const char *fhead = G.es2 ? (ext ?
		"#version 100\n#extension GL_OES_standard_derivatives : enable\n#extension GL_OES_EGL_image_external : require\n#define SAMP samplerExternalOES\n" DEF2 :
		"#version 100\n#extension GL_OES_standard_derivatives : enable\n#define SAMP sampler2D\n" DEF2) : ext ?
		"#version 300 es\n#extension GL_OES_EGL_image_external_essl3 : require\nprecision highp float;\nout vec4 COLOR;\n#define SAMP samplerExternalOES\n" DEF3 :
		"#version 300 es\nprecision highp float;\nout vec4 COLOR;\n#define SAMP sampler2D\n" DEF3;
	GLuint vs = compile(GL_VERTEX_SHADER, vhead, VS), fs = compile(GL_FRAGMENT_SHADER, fhead, FS);
	if (!vs || !fs) return 0;
	GLuint p = glCreateProgram();
	glAttachShader(p, vs);
	glAttachShader(p, fs);
	glBindAttribLocation(p, 0, "pos"); glBindAttribLocation(p, 1, "uv");
	glLinkProgram(p);
	glDeleteShader(vs);
	glDeleteShader(fs);
	GLint ok = 0;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) { glDeleteProgram(p); return 0; }
	return p;
}

static void init_programs(void) {
	if (G.tried) return;
	G.tried = true; G.es2 = gpu_es2();
	for (int e = 0; e < 2; e++) {
		G.prog[e] = build(e);
		if (!G.prog[e]) continue;
		G.u_tex[e] = glGetUniformLocation(G.prog[e], "tex");
		G.u_alpha[e] = glGetUniformLocation(G.prog[e], "alpha");
		G.u_aa[e] = glGetUniformLocation(G.prog[e], "aa");
		G.u_opaque[e] = glGetUniformLocation(G.prog[e], "opaque");
	}
}

/* Start drawing into `buf`. Returns the pass (to hand to g3_end) or NULL. */
struct wlr_render_pass *g3_begin(struct wlr_renderer *r, struct wlr_buffer *buf) {
	struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(r, buf, NULL);
	if (!pass) return NULL;
	init_programs();
	G.r = r;
	G.buf = buf;
	glGetIntegerv(GL_CURRENT_PROGRAM, &G.saved.prog);
	glGetIntegerv(GL_VIEWPORT, G.saved.vp);
	if (!G.es2) glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &G.saved.vao);
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &G.saved.abuf);
	glGetIntegerv(GL_ACTIVE_TEXTURE, &G.saved.atex);
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &G.saved.tex2d);
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &G.saved.fbo);
	glGetIntegerv(GL_BLEND_SRC_RGB, &G.saved.src_rgb);
	glGetIntegerv(GL_BLEND_DST_RGB, &G.saved.dst_rgb);
	glGetIntegerv(GL_BLEND_SRC_ALPHA, &G.saved.src_a);
	glGetIntegerv(GL_BLEND_DST_ALPHA, &G.saved.dst_a);
	G.saved.blend = glIsEnabled(GL_BLEND);
	G.saved.scissor = glIsEnabled(GL_SCISSOR_TEST);
	G.saved.depth = glIsEnabled(GL_DEPTH_TEST);
	G.saved.cull = glIsEnabled(GL_CULL_FACE);

	for (int i = 0; i < G.ndead; i++) glDeleteTextures(1, &G.dead[i]);
	G.ndead = 0;
	if (!G.max_aniso) {
		G.max_aniso = 1.0f;
		const char *ext = (const char *)glGetString(GL_EXTENSIONS);
		if (ext && strstr(ext, "GL_EXT_texture_filter_anisotropic")) glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &G.max_aniso);
	}
	GLuint fbo = fx_renderer_get_buffer_fbo(r, buf);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glViewport(0, 0, buf->width, buf->height);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	if (!G.es2) glBindVertexArray(0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glClearColor(0, 0, 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);
	glEnable(GL_BLEND);
	glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	return pass;
}

void g3_mip_dirty(struct g3_mip *m) { if (m) m->dirty = true; }

void g3_mip_free(struct g3_mip *m) {
	if (!m) return;
	if (m->tex) {
		if (G.ndead < 64) G.dead[G.ndead++] = m->tex;   /* (more than 64 at once: leaked rather than risking a call without a context) */
	}
	m->tex = 0; m->w = m->h = 0; m->dirty = false;
}

/* Copy `tex` into a texture with a full mipmap chain. Returns the GL texture, or 0 when it cannot be done (an external-OES
 * texture cannot be read through an FBO): the caller then samples the original. */
static GLuint mip_build(struct wlr_texture *tex, struct fx_texture_attribs *at, struct g3_mip *m) {
	if (at->target != GL_TEXTURE_2D || tex->width <= 0 || tex->height <= 0) return 0;
	int w = tex->width, h = tex->height;
	if (!m->tex || m->w != w || m->h != h) {
		g3_mip_free(m);
		int levels = 1; for (int d = w > h ? w : h; d > 1; d >>= 1) levels++;
		glGenTextures(1, &m->tex);
		glBindTexture(GL_TEXTURE_2D, m->tex);
		if (G.es2) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		else glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, w, h);
		m->w = w; m->h = h;
	}
	if (!G.copy_fbo) glGenFramebuffers(1, &G.copy_fbo);
	const GLenum rd = G.es2 ? GL_FRAMEBUFFER : GL_READ_FRAMEBUFFER;       /* ES 2 has one binding for both */
	GLint saved_read = 0; glGetIntegerv(G.es2 ? GL_FRAMEBUFFER_BINDING : GL_READ_FRAMEBUFFER_BINDING, &saved_read);
	glBindFramebuffer(rd, G.copy_fbo);
	glFramebufferTexture2D(rd, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, at->tex, 0);
	bool ok = glCheckFramebufferStatus(rd) == GL_FRAMEBUFFER_COMPLETE;
	if (ok) {
		glBindTexture(GL_TEXTURE_2D, m->tex);
		glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
		glGenerateMipmap(GL_TEXTURE_2D);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		if (G.max_aniso > 1.0f) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, G.max_aniso > 8.0f ? 8.0f : G.max_aniso);
	}
	glFramebufferTexture2D(rd, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
	glBindFramebuffer(rd, saved_read);
	if (!ok) return 0;
	m->dirty = false;
	return m->tex;
}

/* One textured quad. Corners are TL, TR, BL, BR as screen pixels (relative to the buffer)
 * with their perspective divisor pw (1 = no foreshortening). */
void g3_quad(struct wlr_texture *tex, struct g3_mip *mip, const double sx[4], const double sy[4], const double pw[4],
		float alpha, bool aa) {
	if (!tex) return;
	struct fx_texture_attribs at;
	fx_texture_get_attribs(tex, &at);
	int e = at.target == GL_TEXTURE_EXTERNAL_OES ? 1 : 0;
	if (!G.prog[e]) return;
	static const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
	float v[4][6];
	for (int i = 0; i < 4; i++) {
		float nx = (float)(sx[i] / G.buf->width * 2.0 - 1.0);
		float ny = (float)(sy[i] / G.buf->height * 2.0 - 1.0);
		if (!G3_FLIP_Y) ny = -ny;
		float w = (float)pw[i];
		v[i][0] = nx * w; v[i][1] = ny * w; v[i][2] = 0; v[i][3] = w;
		v[i][4] = uv[i][0]; v[i][5] = uv[i][1];
	}
	glUseProgram(G.prog[e]);
	glActiveTexture(GL_TEXTURE0);
	GLuint mt = 0;
	if (mip && !e) mt = (mip->dirty || !mip->tex) ? mip_build(tex, &at, mip) : mip->tex;
	if (mt) glBindTexture(GL_TEXTURE_2D, mt);     /* the mipmapped copy carries its own filter settings */
	else {
		glBindTexture(at.target, at.tex);
		glTexParameteri(at.target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(at.target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(at.target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(at.target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	}
	glUniform1i(G.u_tex[e], 0);
	glUniform1f(G.u_alpha[e], alpha);
	glUniform1f(G.u_aa[e], aa ? 1.0f : 0.0f);
	glUniform1f(G.u_opaque[e], at.has_alpha ? 0.0f : 1.0f);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof v[0], &v[0][0]);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof v[0], &v[0][4]);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDisableVertexAttribArray(0);
	glDisableVertexAttribArray(1);
	glBindTexture(at.target, 0);
}

void g3_end(struct wlr_render_pass *pass) {
	glBindFramebuffer(GL_FRAMEBUFFER, G.saved.fbo);
	glUseProgram(G.saved.prog);
	glViewport(G.saved.vp[0], G.saved.vp[1], G.saved.vp[2], G.saved.vp[3]);
	if (!G.es2) glBindVertexArray(G.saved.vao);
	glBindBuffer(GL_ARRAY_BUFFER, G.saved.abuf);
	glActiveTexture(G.saved.atex);
	glBindTexture(GL_TEXTURE_2D, G.saved.tex2d);
	glBlendFuncSeparate(G.saved.src_rgb, G.saved.dst_rgb, G.saved.src_a, G.saved.dst_a);
	if (!G.saved.blend) glDisable(GL_BLEND);
	if (G.saved.scissor) glEnable(GL_SCISSOR_TEST);
	if (G.saved.depth) glEnable(GL_DEPTH_TEST);
	if (G.saved.cull) glEnable(GL_CULL_FACE);
	wlr_render_pass_submit(pass);
}
