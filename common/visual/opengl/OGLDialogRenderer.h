//---------------------------------------------------------------------------
//!@file OpenGL ES 用 Elements ダイアログ描画アダプタ
//!
//! tTVPOGLDrawDevice / tTVPSDLOGLDrawDevice の両方で共有される、GL 直接描画版
//! の iTVPDialogRenderer 実装。ステージング CPU バッファ → GLTexture (PBO 経由
//! UpdateTexture) → GLTextureDrawer による straight-alpha 合成描画 という流れ。
//!
//! Host DrawDevice は iTVPGLDialogHost を実装し、GL context / TextureDrawer /
//! DestRect の借用 accessor を提供する。
//!
//! GLMesh2D があるビルド (KRKRZ_HAS_GLMESH2D) では命令の経路 (iTVPDialogSinkRenderer)
//! も持つ: layer ごとのテクスチャを FBO の描画先にして、Elements の描画命令を
//! GLMesh2D で描く (GPU モードと同じ受け口 tTVPElementsMeshSink。
//! doc/ElementsVectorRendering.md §4)。
//---------------------------------------------------------------------------
#ifndef OGL_DIALOG_RENDERER_H
#define OGL_DIALOG_RENDERER_H

#include "elements/DialogRenderer.h"
#include "elements/DialogSinkRenderer.h"
#include "OpenGLHeader.h"
#include <cstdint>
#include <vector>
#include <map>
#include <memory>

class iTVPGLContext;
class GLTexture;
class GLTextureDrawer;
class tTVPGLElementsSink;

//! @brief OGLDialogRenderer がホスト DrawDevice から GL リソース / DestRect を
//!        借用するための小さな抽象。tTVPOGLDrawDevice と tTVPSDLOGLDrawDevice
//!        がこれを実装する (多重継承)。
class iTVPGLDialogHost
{
public:
	virtual ~iTVPGLDialogHost() = default;

	//! 現在の GL context。InitContext 前 / DoneContext 後は nullptr を返してよい。
	virtual iTVPGLContext * DialogHost_GetGLContext() = 0;

	//! DrawDevice 所有の textured-quad drawer。MakeCurrent 後にのみ呼ぶ。
	virtual GLTextureDrawer * DialogHost_GetTextureDrawer() = 0;

	//! DestRect (= ゲーム画像が描画される画面領域、surface pixel 座標)。
	//! ダイアログの中央配置とマウス座標変換の基準。未確定なら 0,0,0,0 を返す。
	virtual void DialogHost_GetDestRect(int & x, int & y, int & w, int & h) = 0;
};

//! @brief OGL 直接版 (SDLOGL / OGL DrawDevice 共有) の dialog overlay レンダラ。
//!
//!  - AcquireBuffer() : CPU 連続バッファ (w*h*4, 連続 pitch) を返す。
//!  - ReleaseBuffer() : staging → GLTexture へ PBO 経由でアップロード。
//!  - PresentOverlay(): DestRect 同等の pixel 座標で textured quad を blend 描画。
//!
//! ライフサイクル: host DrawDevice が InitContext 時に登録、DoneContext 時に
//! 解除する。Renderer の destructor は GL context が生存していれば MakeCurrent
//! して GLTexture を破棄、生存していなければ glDeleteTextures を呼ばずに
//! handle をリークさせる (UB 回避)。
class tTVPOGLDialogRenderer : public iTVPDialogRenderer, public iTVPDialogSinkRenderer
{
public:
	explicit tTVPOGLDialogRenderer(iTVPGLDialogHost * host);
	~tTVPOGLDialogRenderer() override;

	void GetSurfaceSize(int & w, int & h) override;
	void GetDestRect(int & x, int & y, int & w, int & h) override;
	std::uint32_t * AcquireBuffer(const void* layer, int w, int h) override;
	void ReleaseBuffer(const void* layer) override;
	void ReleaseBufferRect(const void* layer, int x, int y, int w, int h) override;
	void PresentOverlay(const void* layer, int x, int y, int w, int h) override;
	void ReleaseLayer(const void* layer) override;

	// 命令の経路 (GLMesh2D が無いビルドでは使えない = nullptr を返す)
	cycfi::elements::render_sink* BeginLayerSink(const void* layer, int w, int h, bool& fresh) override;
	void EndLayerSink(const void* layer) override;

private:
	iTVPGLDialogHost * _host;       //!< 借用 (所有しない)

	//! @brief overlay インスタンス (layer) ごとの GLTexture + ステージング。
	struct Layer
	{
		GLTexture * texture = nullptr;  //!< 表示用 (GL handle 所有)
		std::vector<std::uint32_t> staging;
		int w = 0;
		int h = 0;
		bool dirty = false;             //!< staging に書込済みで未アップロード
		GLuint fbo = 0;                 //!< 命令の経路: texture を描画先にする FBO
		                                //!< (中身は GL の向き = 行が下から上。貼るときに上下を返す)
	};
	std::map<const void*, Layer> _layers;
	std::unique_ptr<tTVPGLElementsSink> _sink;   //!< 命令を 2D メッシュに積む (layer で使い回す)
	const void* _sinkLayer = nullptr;             //!< いま命令を積んでいる layer

	//! layer の GLTexture を破棄 (context 生存時のみ glDeleteTextures)。
	void DestroyLayer(Layer& layer);
};

#endif // OGL_DIALOG_RENDERER_H
