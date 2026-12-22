//---------------------------------------------------------------------------
// スクリーンカバーの OpenGL ES 描画 (OGLDrawDevice / SDLOGLDrawDevice が持つ)
//
// GL のオブジェクトは作ったコンテキストに属するので、DrawDevice ごとに持ち、
// コンテキストを捨てる前 (DoneContext) に Release する。
//---------------------------------------------------------------------------
#ifndef ScreenCoverGLH
#define ScreenCoverGLH

#include "OpenGLHeader.h"

class iTVPWindow;

class tTVPScreenCoverGL
{
	GLuint Program = 0;
	GLuint VBO = 0;
	GLint LocColor = -1;
	GLint LocUseTex = -1;
	GLint LocTex = -1;
	GLint AttrPos = -1;
	bool Failed = false;

	GLuint SnapTex = 0;    //!< 静止画 (フレームバッファから写したもの。ボトムアップ)
	int SnapW = 0, SnapH = 0;

	bool Init();

public:
	~tTVPScreenCoverGL() = default; // GL オブジェクトは Release で消す (コンテキストが要る)

	//! window のスクリーンカバーを、今のフレームバッファ全面 (width x height) に重ねる。
	//! 覆いが無ければ何もしない。静止画が要らなくなっていれば解放する
	void Render(iTVPWindow *window, int width, int height);

	//! 今バインドされているフレームバッファ (width x height) を静止画として写す
	bool CaptureSnapshot(int width, int height);

	//! 静止画だけを捨てる
	void ReleaseSnapshot();

	//! GL オブジェクトを消す (コンテキストが current の状態で呼ぶ)
	void Release();
};

#endif
