//---------------------------------------------------------------------------
// スクリーンカバーの OpenGL ES 描画 (ScreenCoverGL.h / ScreenCover.h を参照)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include "ScreenCoverGL.h"
#include "ScreenCover.h"
#include "GLShaderUtil.h"
#include "LogIntf.h"

namespace {

const char *kVS = R"(#version 100
attribute vec2 a_pos;
varying vec2 v_uv;
void main() {
    gl_Position = vec4(a_pos, 0.0, 1.0);
    v_uv = a_pos * 0.5 + 0.5;   // 静止画はフレームバッファから写したもの (ボトムアップ)
}
)";

const char *kFS = R"(#version 100
precision mediump float;
uniform vec4 u_color;          // 単色のとき色と不透明度。静止画のときは a だけ使う
uniform int u_useTex;
uniform sampler2D u_tex;
varying vec2 v_uv;
void main() {
    if (u_useTex == 1) gl_FragColor = vec4(texture2D(u_tex, v_uv).rgb, u_color.a);
    else gl_FragColor = u_color;
}
)";

} // namespace

//---------------------------------------------------------------------------
bool tTVPScreenCoverGL::Init()
{
	if (Program) return true;
	if (Failed) return false;
	Program = CompileProgram(kVS, kFS);
	if (!Program) {
		Failed = true;
		TVPLOG_ERROR("ScreenCoverGL: shader compile failed");
		return false;
	}
	LocColor = glGetUniformLocation(Program, "u_color");
	LocUseTex = glGetUniformLocation(Program, "u_useTex");
	LocTex = glGetUniformLocation(Program, "u_tex");
	AttrPos = glGetAttribLocation(Program, "a_pos");
	// フレームバッファ全面 (クリップ空間の -1..1) を覆う三角形 2 つ
	static const GLfloat quad[] = { -1.f, -1.f,  1.f, -1.f,  -1.f, 1.f,  1.f, 1.f };
	glGenBuffers(1, &VBO);
	glBindBuffer(GL_ARRAY_BUFFER, VBO);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	return true;
}
//---------------------------------------------------------------------------
bool tTVPScreenCoverGL::CaptureSnapshot(int width, int height)
{
	if (width <= 0 || height <= 0) return false;
	for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i) {} // 前の処理の残りを捨てる
	if (!SnapTex) glGenTextures(1, &SnapTex);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, SnapTex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 0, 0, width, height, 0);
	glBindTexture(GL_TEXTURE_2D, 0);
	if (glGetError() != GL_NO_ERROR) {
		TVPLOG_ERROR("ScreenCoverGL: snapshot copy failed");
		ReleaseSnapshot();
		return false;
	}
	SnapW = width; SnapH = height;
	return true;
}
//---------------------------------------------------------------------------
void tTVPScreenCoverGL::ReleaseSnapshot()
{
	if (SnapTex) { glDeleteTextures(1, &SnapTex); SnapTex = 0; }
	SnapW = SnapH = 0;
}
//---------------------------------------------------------------------------
void tTVPScreenCoverGL::Render(iTVPWindow *window, int width, int height)
{
	if (!window) return;
	if (SnapTex && !TVPScreenCoverWantsSnapshot(window)) ReleaseSnapshot();

	tTVPScreenCoverPaint paint;
	if (!TVPGetScreenCoverPaint(window, paint)) return;
	if (width <= 0 || height <= 0) return;
	const bool useTex = paint.Snapshot && SnapTex;
	if (paint.Snapshot && !useTex) return; // 静止画が無い (撮り損ねた) ときは何も描かない
	if (!Init()) return;

	GLint oldViewport[4];
	glGetIntegerv(GL_VIEWPORT, oldViewport);
	const GLboolean oldScissor = glIsEnabled(GL_SCISSOR_TEST);
	const GLboolean oldBlend = glIsEnabled(GL_BLEND);

	glViewport(0, 0, width, height);
	if (oldScissor) glDisable(GL_SCISSOR_TEST);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	glUseProgram(Program);
	glUniform4f(LocColor,
		((paint.RGB >> 16) & 0xff) / 255.f,
		((paint.RGB >> 8) & 0xff) / 255.f,
		(paint.RGB & 0xff) / 255.f,
		paint.Alpha / 255.f);
	glUniform1i(LocUseTex, useTex ? 1 : 0);
	if (useTex) {
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, SnapTex);
		glUniform1i(LocTex, 0);
	}
	glBindBuffer(GL_ARRAY_BUFFER, VBO);
	glEnableVertexAttribArray(AttrPos);
	glVertexAttribPointer(AttrPos, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(GLfloat), (void *)0);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDisableVertexAttribArray(AttrPos);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	if (useTex) glBindTexture(GL_TEXTURE_2D, 0);
	glUseProgram(0);

	if (!oldBlend) glDisable(GL_BLEND);
	if (oldScissor) glEnable(GL_SCISSOR_TEST);
	glViewport(oldViewport[0], oldViewport[1], oldViewport[2], oldViewport[3]);
}
//---------------------------------------------------------------------------
void tTVPScreenCoverGL::Release()
{
	ReleaseSnapshot();
	if (VBO) { glDeleteBuffers(1, &VBO); VBO = 0; }
	if (Program) { glDeleteProgram(Program); Program = 0; }
	Failed = false;
}
//---------------------------------------------------------------------------
