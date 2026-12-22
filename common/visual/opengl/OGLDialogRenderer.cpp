//---------------------------------------------------------------------------
// OpenGL ES 用 Elements ダイアログ描画アダプタ
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#include "OGLDialogRenderer.h"
#include "OpenGLContext.h"
#include "GLTexture.h"
#include "DebugIntf.h"
#include "tvpgl.h"
#include <vector>
#include <cstring>
#include <utility>
#ifdef KRKRZ_HAS_GLMESH2D
#include "GLMesh2D.h"
#include "elements/ElementsMeshSink.h"
#endif

#ifdef KRKRZ_HAS_GLMESH2D
//---------------------------------------------------------------------------
// 受け口 (tTVPElementsMeshSink) と、そのテクスチャを GLMesh2D で持つ部分
//---------------------------------------------------------------------------
class tTVPGLElementsSink : public iTVPElementsMeshTextures
{
public:
	tTVPGLElementsSink() : Sink(this, true) {}
	void* Create(uint32_t w, uint32_t h) override
	{
		return tTVPGLMesh2DRenderer::Get().CreateTexture(w, h, 0);
	}
	void Update(void* tex, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
	            const uint32_t* pixels, int pitch) override
	{
		tTVPGLMesh2DRenderer::Get().UpdateTexture(tex, x, y, w, h, pixels, pitch, TVP_MESH2D_PIXEL_BGRA);
	}
	void Release(void* tex) override { tTVPGLMesh2DRenderer::Get().ReleaseTexture(tex); }
	tTVPElementsMeshSink Sink;
};
#else
class tTVPGLElementsSink {};
#endif

// overlay テクスチャの転送経路も本画面と同じ基準で選ぶ (GLTexture::UsePBOForUpload)。
// overlay の部分再描画は矩形が小さいので、 ほぼ常に直接転送側になる。
#define TVPDialogTexUsePBO(bytes) GLTexture::UsePBOForUpload(bytes)

// staging の画素は BGRA の並び。 BGRA のテクスチャも読み出し時の入れ替え (swizzle) も
// 無い GL (WebGL2 など) では GLTexture が素の RGBA になるので、 本画面
// (TextureIntf.cpp) と同じく赤と青を入れ替えてから送る
static bool TVPDialogTexNeedsRBSwap() { return !GLTexture::SupportBGRA(); }

static void TVPDialogTexUploadSwapped(GLTexture* tex, int x, int y, int w, int h,
                                      const std::uint32_t* src, int srcPitchPixels)
{
	std::vector<std::uint32_t> tmp(static_cast<std::size_t>(w) * h);
	for (int row = 0; row < h; ++row) {
		TVPRedBlueSwapCopy(reinterpret_cast<tjs_uint32*>(tmp.data() + static_cast<std::size_t>(row) * w),
		                   reinterpret_cast<const tjs_uint32*>(src + static_cast<std::size_t>(row) * srcPitchPixels), w);
	}
	tex->UpdateTextureDirect(x, y, w, h, tmp.data(), w * 4);
}

//---------------------------------------------------------------------------
tTVPOGLDialogRenderer::tTVPOGLDialogRenderer(iTVPGLDialogHost * host)
	: _host(host)
{
}

//---------------------------------------------------------------------------
tTVPOGLDialogRenderer::~tTVPOGLDialogRenderer()
{
	for (auto& kv : _layers) DestroyLayer(kv.second);
	_layers.clear();
	if (_sink) {
		// アトラスのテクスチャは GLMesh2D が描画のときに消す (context が無くても安全)
		_sink.reset();
	}
}

//---------------------------------------------------------------------------
void tTVPOGLDialogRenderer::DestroyLayer(Layer& layer)
{
	if (layer.texture) {
		// GL context が生存しているうちにのみ glDeleteTextures を呼ぶ。
		// host が UnregisterDialogHost を DoneContext より前に呼んでいれば
		// ここで context を MakeCurrent して安全に破棄できる。
		iTVPGLContext * ctx = _host ? _host->DialogHost_GetGLContext() : nullptr;
		if (ctx) {
			ctx->MakeCurrent();
			delete layer.texture;
		} else {
			// context が既に解放されている: glDeleteTextures は UB なので
			// GL handle はリークさせる (process 寿命までで回収される)。
			TVPAddImportantLog(TJS_W("OGLDialogRenderer: GL context is gone; leaking texture handle"));
		}
		layer.texture = nullptr;
	}
#ifdef KRKRZ_HAS_GLMESH2D
	if (layer.fbo) {
		iTVPGLContext * ctx = _host ? _host->DialogHost_GetGLContext() : nullptr;
		if (ctx) {
			ctx->MakeCurrent();
			glDeleteFramebuffers(1, &layer.fbo);
		}
		layer.fbo = 0;
	}
#endif
	layer.staging.clear();
	layer.staging.shrink_to_fit();
	layer.w = 0;
	layer.h = 0;
	layer.dirty = false;
}

//---------------------------------------------------------------------------
void tTVPOGLDialogRenderer::GetSurfaceSize(int & w, int & h)
{
	w = 0; h = 0;
	if (!_host) return;
	iTVPGLContext * ctx = _host->DialogHost_GetGLContext();
	if (!ctx) return;
	ctx->GetSurfaceSize(&w, &h);
}

//---------------------------------------------------------------------------
void tTVPOGLDialogRenderer::GetDestRect(int & x, int & y, int & w, int & h)
{
	x = 0; y = 0; w = 0; h = 0;
	if (!_host) return;
	_host->DialogHost_GetDestRect(x, y, w, h);
	// DestRect 未確定なら surface 全体にフォールバック (旧来動作)
	if (w <= 0 || h <= 0) {
		GetSurfaceSize(w, h);
		x = 0;
		y = 0;
	}
}

//---------------------------------------------------------------------------
std::uint32_t * tTVPOGLDialogRenderer::AcquireBuffer(const void* layer, int w, int h)
{
	if (!_host || !layer || w <= 0 || h <= 0) return nullptr;

	Layer& L = _layers[layer];

	if (L.w != w || L.h != h || L.fbo) {
		// サイズ変更 / 命令の経路から戻った: 旧テクスチャを破棄して再確保する
		DestroyLayer(L);
	}
	if (L.staging.empty()) {
		L.staging.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0u);
		L.w = w;
		L.h = h;
	}
	L.dirty = false; // 呼出側がこれから書き込む
	return L.staging.data();
}

//---------------------------------------------------------------------------
void tTVPOGLDialogRenderer::ReleaseBuffer(const void* layer)
{
	auto it = _layers.find(layer);
	if (!_host || it == _layers.end() || it->second.staging.empty()) return;
	Layer& L = it->second;
	iTVPGLContext * ctx = _host->DialogHost_GetGLContext();
	if (!ctx) {
		// context 未確立: アップロードは PresentOverlay 時に試みる (現状は no-op)
		L.dirty = true;
		return;
	}
	ctx->MakeCurrent();

	if (!L.texture) {
		L.texture = new GLTexture(static_cast<GLuint>(L.w), static_cast<GLuint>(L.h));
	}
	if (!L.texture) {
		TVPAddImportantLog(TJS_W("OGLDialogRenderer: GLTexture allocation failed"));
		return;
	}

	// staging → GLTexture へアップロード。pitch は常に w*4 で連続。
	const std::uint32_t * src = L.staging.data();
	const int w = L.w;
	const int h = L.h;
	if (TVPDialogTexNeedsRBSwap()) {
		TVPDialogTexUploadSwapped(L.texture, 0, 0, w, h, src, w);
	} else if (TVPDialogTexUsePBO((std::size_t)w * h * 4)) {
		L.texture->UpdateTexture(0, 0, w, h, [src, w, h](char * dest, int pitch) {
			const int row_bytes = w * 4;
			if (pitch == row_bytes) {
				std::memcpy(dest, src, static_cast<std::size_t>(row_bytes) * h);
			} else {
				const char * sp = reinterpret_cast<const char *>(src);
				for (int y = 0; y < h; ++y) {
					std::memcpy(dest + y * pitch, sp + y * row_bytes, row_bytes);
				}
			}
		});
	} else {
		L.texture->UpdateTextureDirect(0, 0, w, h, src, w * 4);
	}
	L.dirty = false;
}

//---------------------------------------------------------------------------
void tTVPOGLDialogRenderer::ReleaseBufferRect(const void* layer, int x, int y, int w, int h)
{
	auto it = _layers.find(layer);
	if (!_host || it == _layers.end() || it->second.staging.empty()) return;
	Layer& L = it->second;
	// staging 範囲へクランプ (呼出側の外側丸めで 1px はみ出ることがある)
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > L.w) w = L.w - x;
	if (y + h > L.h) h = L.h - y;
	if (w <= 0 || h <= 0) return;
	iTVPGLContext * ctx = _host->DialogHost_GetGLContext();
	if (!ctx) {
		L.dirty = true;   // context 未確立: 次の全面アップロード機会に任せる
		return;
	}
	if (!L.texture) {
		// テクスチャ未生成 (初回) は全面アップロードで作る
		ReleaseBuffer(layer);
		return;
	}
	ctx->MakeCurrent();

	// staging の部分矩形 → GLTexture へ (どちらの経路も部分矩形対応)
	const std::uint32_t * src = L.staging.data();
	const int lw = L.w;
	if (TVPDialogTexNeedsRBSwap()) {
		TVPDialogTexUploadSwapped(L.texture, x, y, w, h,
			src + static_cast<std::size_t>(y) * lw + x, lw);
	} else if (TVPDialogTexUsePBO((std::size_t)w * h * 4)) {
		L.texture->UpdateTexture(x, y, w, h, [src, lw, x, y, w, h](char * dest, int pitch) {
			const int row_bytes = w * 4;
			const char * sp = reinterpret_cast<const char *>(
				src + static_cast<std::size_t>(y) * lw + x);
			for (int row = 0; row < h; ++row) {
				std::memcpy(dest + static_cast<std::size_t>(row) * pitch,
				            sp + static_cast<std::size_t>(row) * lw * 4, row_bytes);
			}
		});
	} else {
		// staging は全面を保持したままなので、 先頭を (x, y) へずらして
		// pitch = L.w*4 のまま渡す (GL_UNPACK_ROW_LENGTH で読み飛ばす)
		L.texture->UpdateTextureDirect(x, y, w, h,
			src + static_cast<std::size_t>(y) * lw + x, lw * 4);
	}
	L.dirty = false;
}

//---------------------------------------------------------------------------
void tTVPOGLDialogRenderer::PresentOverlay(const void* layer, int x, int y, int w, int h)
{
	if (!_host || w <= 0 || h <= 0) return;
	auto it = _layers.find(layer);
	if (it == _layers.end() || !it->second.texture) return;
	GLTexture * texture = it->second.texture;
	iTVPGLContext * ctx = _host->DialogHost_GetGLContext();
	GLTextureDrawer * drawer = _host->DialogHost_GetTextureDrawer();
	if (!ctx || !drawer) return;
	const bool bottomUp = it->second.fbo != 0;   // 命令の経路で FBO に描いた絵

	int sw = 0, sh = 0;
	ctx->GetSurfaceSize(&sw, &sh);
	if (sw <= 0 || sh <= 0) return;

	// pixel rect (x, y, w, h) → NDC quad に変換 (Y は画面下→上が +)
	// SDLOGLDrawDevice::InitPosition と同じ式に揃えてある。
	const float w2 = sw * 0.5f;
	const float h2 = sh * 0.5f;
	const float left   = (static_cast<float>(x)         - w2) / w2;
	const float right  = (static_cast<float>(x + w)     - w2) / w2;
	float top          = (static_cast<float>(y)         - h2) / h2;
	float bottom       = (static_cast<float>(y + h)     - h2) / h2;
	if (bottomUp) std::swap(top, bottom);   // 行が下から上の絵は上下を返して貼る

	float position[8];
	position[0] = left;  position[1] = -bottom; // left top  (NDC で top = -bottom)
	position[2] = left;  position[3] = -top;    // left bottom
	position[4] = right; position[5] = -bottom; // right top
	position[6] = right; position[7] = -top;    // right bottom

	// **premultiplied-alpha 合成**で描画する。 Elements の canvas は
	// ARGB8888 (= alpha-premultiplied、 メモリ上 BGRA byte order) で出力する
	// (GLTexture の BGRA_EXT / swizzle 経路、 どちらも無ければ転送時の入れ替えで
	// krkrz 本体と同じ色順になる)。 straight-alpha で合成すると
	// アルファが二重に掛かり、 文字のアンチエイリアスや半透明の下地が
	// 薄く出る (白い文字が authored の 4 割ほどの濃さになる)。
	drawer->DrawTexture(texture, sw, sh, position,
	                    it->second.w, it->second.h, /*blend=*/true,
	                    /*premultiplied=*/true);
}

//---------------------------------------------------------------------------
void tTVPOGLDialogRenderer::ReleaseLayer(const void* layer)
{
	auto it = _layers.find(layer);
	if (it == _layers.end()) return;
	DestroyLayer(it->second);
	_layers.erase(it);
}

//---------------------------------------------------------------------------
// 命令の経路
//---------------------------------------------------------------------------
cycfi::elements::render_sink* tTVPOGLDialogRenderer::BeginLayerSink(const void* layer, int w, int h, bool& fresh)
{
	fresh = false;
#ifdef KRKRZ_HAS_GLMESH2D
	if (!_host || !layer || w <= 0 || h <= 0) return nullptr;
	iTVPGLContext * ctx = _host->DialogHost_GetGLContext();
	if (!ctx) return nullptr;
	ctx->MakeCurrent();

	Layer& L = _layers[layer];
	if (L.w != w || L.h != h || !L.fbo) {
		// 大きさが変わった / 画素の経路から切り替えた: 描画先を作り直す
		DestroyLayer(L);
		L.texture = new GLTexture(static_cast<GLuint>(w), static_cast<GLuint>(h));
		if (!GLTexture::SupportBGRAFormat() && GLTexture::SupportBGRA()) {
			// GLTexture は BGRA の画素を送る前提で、 読み出し時に赤と青を入れ替える
			// (swizzle) 設定を付けている。 ここへは GPU が RGBA のまま描くので外す
			glBindTexture(GL_TEXTURE_2D, L.texture->id());
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_RED);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_BLUE);
			glBindTexture(GL_TEXTURE_2D, 0);
		}
		GLint prev = 0;
		glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
		glGenFramebuffers(1, &L.fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, L.fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, L.texture->id(), 0);
		const GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
		glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
		if (st != GL_FRAMEBUFFER_COMPLETE) {
			TVPAddImportantLog(TJS_W("OGLDialogRenderer: cannot render into the overlay texture; drawing dialogs on the CPU"));
			DestroyLayer(L);
			_layers.erase(layer);
			return nullptr;
		}
		L.w = w; L.h = h;
		fresh = true;
	}
	if (!_sink) {
		_sink = std::make_unique<tTVPGLElementsSink>();
		TVPAddLog(TJS_W("Elements: drawing dialogs with OpenGL ES (-elementsgpu=no to disable)"));
	}
	_sinkLayer = layer;
	_sink->Sink.BeginLayer(w, h);
	return &_sink->Sink;
#else
	(void)layer; (void)w; (void)h;
	return nullptr;
#endif
}

void tTVPOGLDialogRenderer::EndLayerSink(const void* layer)
{
#ifdef KRKRZ_HAS_GLMESH2D
	if (!_sink || layer != _sinkLayer) return;
	_sinkLayer = nullptr;
	tTVPElementsMeshSink& S = _sink->Sink;
	S.Finish();
	auto it = _layers.find(layer);
	if (it == _layers.end() || !it->second.fbo) return;
	const auto* clearRect = S.ClearRect();
	if (!S.HasItems() && !S.ClearAll() && !clearRect) return;
	iTVPGLContext * ctx = _host ? _host->DialogHost_GetGLContext() : nullptr;
	if (!ctx) return;
	ctx->MakeCurrent();
	const Layer& L = it->second;

	// 呼ぶ側 (DrawDevice) の GL の状態を覚えておいて戻す
	GLint prevFbo = 0, prevViewport[4] = {}, prevScissorBox[4] = {};
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
	glGetIntegerv(GL_VIEWPORT, prevViewport);
	glGetIntegerv(GL_SCISSOR_BOX, prevScissorBox);
	const GLboolean prevScissor = glIsEnabled(GL_SCISSOR_TEST);
	const GLboolean prevBlend = glIsEnabled(GL_BLEND);
	GLint prevProgram = 0;
	glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
	GLfloat prevClear[4] = {};
	glGetFloatv(GL_COLOR_CLEAR_VALUE, prevClear);

	glBindFramebuffer(GL_FRAMEBUFFER, L.fbo);
	glViewport(0, 0, L.w, L.h);
	if (S.ClearAll()) {
		glDisable(GL_SCISSOR_TEST);
		glClearColor(0, 0, 0, 0);
		glClear(GL_COLOR_BUFFER_BIT);
	} else if (clearRect) {
		glEnable(GL_SCISSOR_TEST);
		glScissor(clearRect->x0, L.h - clearRect->y1,
		          clearRect->x1 - clearRect->x0, clearRect->y1 - clearRect->y0);
		glClearColor(0, 0, 0, 0);
		glClear(GL_COLOR_BUFFER_BIT);
	}
	if (S.HasItems()) {
		tTVPGLMesh2DTarget tg;
		tg.width = (uint32_t)L.w;
		tg.height = (uint32_t)L.h;
		tTVPGpuMesh2DBatch b;
		S.GetBatch(b);
		tTVPGLMesh2DRenderer::Get().Draw(tg, b);
	}

	glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prevFbo);
	glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
	glScissor(prevScissorBox[0], prevScissorBox[1], prevScissorBox[2], prevScissorBox[3]);
	if (prevScissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
	if (prevBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
	glUseProgram((GLuint)prevProgram);
	glClearColor(prevClear[0], prevClear[1], prevClear[2], prevClear[3]);
#else
	(void)layer;
#endif
}
