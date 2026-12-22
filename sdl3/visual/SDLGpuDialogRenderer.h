//---------------------------------------------------------------------------
//!@file GPU モード (GPUDrawDevice) の Elements ダイアログ描画アダプタ
//---------------------------------------------------------------------------
// 画素の経路 (tTVPSDLDialogRenderer: CPU で描いた画素を SDL_Texture へ転送) に加えて、
// 命令の経路 (iTVPDialogSinkRenderer) を持つ。命令の経路では、overlay (layer) ごとの
// GPU テクスチャを描画先にして、Elements の描画命令を kzgpu の 2D メッシュで描く。
// 画面へ貼るのは同じテクスチャを SDL_Texture に包んだもので、貼る順番 (z 順・画面
// カバーとの前後) は画素の経路と同じ。設計は doc/ElementsVectorRendering.md §4。
//---------------------------------------------------------------------------
#ifndef SDL_GPU_DIALOG_RENDERER_H
#define SDL_GPU_DIALOG_RENDERER_H

#include "SDLDialogRenderer.h"
#include "elements/DialogSinkRenderer.h"
#include <map>
#include <memory>

namespace TVPGpu { class Texture; }
class tTVPGpuElementsSink;

class tTVPSDLGpuDialogRenderer : public tTVPSDLDialogRenderer, public iTVPDialogSinkRenderer
{
public:
	explicit tTVPSDLGpuDialogRenderer(tTVPSDLDrawDevice * device);
	~tTVPSDLGpuDialogRenderer() override;

	// 画素の経路 (同じ layer の命令の経路の描画先は捨てる)
	uint32_t * AcquireBuffer(const void* layer, int w, int h) override;
	void PresentOverlay(const void* layer, int x, int y, int w, int h) override;
	void ReleaseLayer(const void* layer) override;

	// 命令の経路
	cycfi::elements::render_sink* BeginLayerSink(const void* layer, int w, int h, bool& fresh) override;
	void EndLayerSink(const void* layer) override;

private:
	tTVPSDLDrawDevice * _device;   //!< 借用
	struct GpuLayer
	{
		std::unique_ptr<TVPGpu::Texture> target;   //!< 描画先 (前回の中身を残す)
		SDL_Texture * wrap = nullptr;               //!< SDL_Renderer から貼るための包み
		int w = 0, h = 0;
	};
	std::map<const void*, GpuLayer> _gpu;
	std::unique_ptr<tTVPGpuElementsSink> _sink;   //!< 命令を 2D メッシュに積む (layer で使い回す)
	void DestroyGpuLayer(GpuLayer& L);
};

#endif
