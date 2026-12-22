//---------------------------------------------------------------------------
// 2D メッシュの描画 (TVPGpuDrawMesh2D) の OpenGL ES 版
//
// GPU モードの kzgpu Mesh2DRenderer (SDL_GPU) と同じ «テクスチャ付き 2D メッシュ + 合成モード +
// ステンシルのマスク» の列 (tTVPGpuMesh2DBatch) を、いま描画中の GL Canvas の描画先へ描く。
// 合成モード・ステンシル・色フィルタ・後処理・切り抜きの意味は GPU 版と同じ
// (シェーダーも kzgpu の mesh2d / mesh2d_mask と同じ中身)。
// これでメッシュを出す描画部 (モーション系・Live2D・PocketJS など) は GPU モードと
// OpenGL ES の両方の本体で同じ DLL のまま描ける。
//
// テクスチャは GL のコンテキストが無いとき (描画中でないとき) にも作り・書き換えられるよう、
// 実体の作成と転送は描画のときまで遅らせる (それまでは画素を手元に持つ)。
//---------------------------------------------------------------------------
#ifndef GLMesh2DH
#define GLMesh2DH

#include "GpuPluginIntf.h"
#include "OpenGLHeader.h"
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

//! 描画先 (GL Canvas が詰める)
struct tTVPGLMesh2DTarget {
	uint32_t width = 0, height = 0;   //!< 論理の大きさ (正射影の基準。Canvas の CanvasWidth / Height)
	float matrix[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };   //!< Canvas の行列 (列ごと)
	bool clip = false;                //!< 矩形クリップ
	int32_t clipLeft = 0, clipTop = 0, clipRight = 0, clipBottom = 0;   //!< 描画先の座標 (左上原点)
	bool hasStencil = false;          //!< 描画先にステンシルがある
	bool stencilClipActive = false;   //!< Canvas のステンシルクリップ中 (参照値 1 と同じところだけ)
	std::function<void()> restore;    //!< 描き終えたら Canvas の GL の状態へ戻す
};

class tTVPGLMesh2DRenderer {
public:
	static tTVPGLMesh2DRenderer& Get();

	void* CreateTexture( uint32_t width, uint32_t height, uint32_t flags );
	bool UpdateTexture( void* texture, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
		const void* pixels, int32_t pitch, uint32_t pixelFormat );
	void ReleaseTexture( void* texture );

	//! batch を描く (GL のコンテキストが有効な描画中に呼ぶ)
	bool Draw( const tTVPGLMesh2DTarget& target, const tTVPGpuMesh2DBatch& batch );

private:
	struct Program {
		GLuint program = 0;
		GLint aPos = -1, aTexCoord = -1, aColor = -1;
		GLint uModel = -1, uSize = -1, uTex = -1;
		GLint uOpacity = -1, uFilterColor = -1, uModes = -1, uScreenColor = -1;   // mesh2d
		GLint uAlphaMulAdd = -1, uThreshold = -1;                                   // mesh2d_mask
	};
	//! 頂点 / インデックスを送るバッファ。AppendStream なら大きめに取って追記していき、
	//! 1 周したら中身ごと取り直す (GPU がまだ読んでいる範囲を上書きすることは無い)。
	//! そうでなければ毎回ちょうどの大きさで取り直す
	struct Stream { GLuint buffer = 0; size_t size = 0, pos = 0; };
	//! GL の実体。コンテキスト (共有グループ) ごとに持つ: 描画デバイスの切り替えで
	//! コンテキストが作り直されると、前の番号の実体は使えない
	struct Resources {
		Program Programs[2];   // 0 = mesh2d, 1 = mesh2d_mask
		GLuint White = 0;
		Stream Vertices, Indices;
		bool AppendStream = false;
		GLuint Index16Buffer = 0;   // 32bit のインデックスで描けない項目用
		bool Ready = false;
		std::vector<GLuint> PendingDelete;   // 描画中でないときに手放されたテクスチャ
	};
	std::map<unsigned int, Resources> ByGroup;   // TVPGLGetShareGroup() の番号ごと
	Resources* R = nullptr;                      // 描画中のもの
	bool WarnedNoStencil = false;
	std::vector<uint16_t> Index16;

	bool EnsureResources();
	bool BuildProgram( Program& p, const char* vs, const char* fs, bool mask );
	void FlushPendingDelete();
	size_t Append( Stream& s, GLenum target, size_t bytes, size_t minSize, const std::function<void(uint8_t*)>& fill );
	std::vector<uint8_t> AppendBuf;
};

#endif
