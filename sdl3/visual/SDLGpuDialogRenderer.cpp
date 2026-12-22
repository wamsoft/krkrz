//---------------------------------------------------------------------------
//!@file GPU モード (GPUDrawDevice) の Elements ダイアログ描画アダプタ
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#include "SDLGpuDialogRenderer.h"
#include "SDLDrawDevice.h"
#include "GpuDevice.h"
#include "GpuDeviceSDL.h"
#include "GpuMesh2D.h"
#include "elements/ElementsMeshSink.h"
#include "DebugIntf.h"
#include "LogIntf.h"
#include <elements/support/render_sink.hpp>
#include <cstddef>

static_assert(sizeof(tTVPGpuMesh2DItem) == sizeof(kzgpu_mesh2d_item), "tTVPGpuMesh2DItem");
static_assert(offsetof(tTVPGpuMesh2DItem, clip) == offsetof(kzgpu_mesh2d_item, clip), "tTVPGpuMesh2DItem");
static_assert(sizeof(tTVPGpuMesh2DBatch) == sizeof(kzgpu_mesh2d_batch), "tTVPGpuMesh2DBatch");

//---------------------------------------------------------------------------
// 受け口 (tTVPElementsMeshSink) と、そのテクスチャを kzgpu の Mesh2DRenderer で持つ部分
//---------------------------------------------------------------------------
class tTVPGpuElementsSink : public iTVPElementsMeshTextures
{
public:
	explicit tTVPGpuElementsSink(TVPGpu::Device* dev) : Dev(dev), Mesh(dev), Sink(this) {}
	void* Create(uint32_t w, uint32_t h) override { return Mesh.CreateTexture(w, h, 0); }
	void Update(void* tex, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
	            const uint32_t* pixels, int pitch) override
	{
		Mesh.UpdateTexture(tex, x, y, w, h, pixels, pitch, KZGPU_MESH2D_PIXEL_BGRA);
	}
	void Release(void* tex) override { Mesh.ReleaseTexture(tex); }

	cycfi::elements::render_sink* BeginLayer(TVPGpu::Texture* target, int w, int h)
	{
		Target = target; W = w; H = h;
		Sink.BeginLayer(w, h);
		return &Sink;
	}
	void EndLayer()
	{
		Sink.Finish();
		if (!Target || (!Sink.HasItems() && !Sink.ClearAll())) { Target = nullptr; return; }
		Dev->BeginPass(Target, nullptr);
		Dev->SetViewport({ 0, 0, W, H });
		Dev->SetScissor(nullptr);
		if (Sink.ClearAll()) {
			const float zero[4] = { 0, 0, 0, 0 };
			Dev->ClearColor(zero);
		}
		if (Sink.HasItems()) {
			TVPGpu::DrawTarget tg;
			tg.target = Target;
			tg.width = (uint32_t)W;
			tg.height = (uint32_t)H;
			tTVPGpuMesh2DBatch b;
			Sink.GetBatch(b);
			Mesh.Draw(tg, *reinterpret_cast<const kzgpu_mesh2d_batch*>(&b));
		}
		Dev->EndPass();
		Dev->Submit();
		Target = nullptr;
	}

private:
	TVPGpu::Device* Dev;
	TVPGpu::Mesh2DRenderer Mesh;   // Sink より先に作り、後に壊す (Sink の後始末がテクスチャを手放す)
	tTVPElementsMeshSink Sink;
	TVPGpu::Texture* Target = nullptr;
	int W = 0, H = 0;
};


//---------------------------------------------------------------------------
tTVPSDLGpuDialogRenderer::tTVPSDLGpuDialogRenderer(tTVPSDLDrawDevice * device)
	: tTVPSDLDialogRenderer(device), _device(device)
{
}

tTVPSDLGpuDialogRenderer::~tTVPSDLGpuDialogRenderer()
{
	for (auto& kv : _gpu) DestroyGpuLayer(kv.second);
	_gpu.clear();
	_sink.reset();
}

void tTVPSDLGpuDialogRenderer::DestroyGpuLayer(GpuLayer& L)
{
	if (L.wrap) SDL_DestroyTexture(L.wrap);
	L.wrap = nullptr;
	L.target.reset();
	L.w = L.h = 0;
}

uint32_t * tTVPSDLGpuDialogRenderer::AcquireBuffer(const void* layer, int w, int h)
{
	auto it = _gpu.find(layer);
	if (it != _gpu.end()) { DestroyGpuLayer(it->second); _gpu.erase(it); }
	return tTVPSDLDialogRenderer::AcquireBuffer(layer, w, h);
}

void tTVPSDLGpuDialogRenderer::PresentOverlay(const void* layer, int x, int y, int w, int h)
{
	auto it = _gpu.find(layer);
	if (it == _gpu.end()) {
		tTVPSDLDialogRenderer::PresentOverlay(layer, x, y, w, h);
		return;
	}
	SDL_Renderer * renderer = _device ? _device->GetSDLRenderer() : nullptr;
	if (!renderer || !it->second.wrap) return;
	SDL_FRect dst{ (float)x, (float)y, (float)w, (float)h };
	SDL_RenderTexture(renderer, it->second.wrap, nullptr, &dst);
}

void tTVPSDLGpuDialogRenderer::ReleaseLayer(const void* layer)
{
	auto it = _gpu.find(layer);
	if (it != _gpu.end()) { DestroyGpuLayer(it->second); _gpu.erase(it); }
	tTVPSDLDialogRenderer::ReleaseLayer(layer);
}

cycfi::elements::render_sink* tTVPSDLGpuDialogRenderer::BeginLayerSink(const void* layer, int w, int h, bool& fresh)
{
	fresh = false;
	TVPGpu::Device* dev = TVPGpu::Device::GetIfCreated();
	SDL_Renderer * renderer = _device ? _device->GetSDLRenderer() : nullptr;
	if (!dev || !renderer || !layer || w <= 0 || h <= 0) return nullptr;

	GpuLayer& L = _gpu[layer];
	if (L.target && (L.w != w || L.h != h)) DestroyGpuLayer(L);
	if (!L.target) {
		// 画素の経路の分は捨てる
		tTVPSDLDialogRenderer::ReleaseLayer(layer);
		TVPGpu::TextureDesc d;
		d.width = (uint32_t)w; d.height = (uint32_t)h;
		d.format = TVPGpu::TextureFormat::BGRA8;
		d.renderTarget = true;
		L.target = dev->CreateTexture(d);
		if (!L.target) { _gpu.erase(layer); return nullptr; }
		SDL_PropertiesID p = SDL_CreateProperties();
		SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, TVPGpu::GetSDLPixelFormat(L.target.get()));
		SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
		SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, w);
		SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, h);
		SDL_SetPointerProperty(p, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, L.target->NativeHandle());
		L.wrap = SDL_CreateTextureWithProperties(renderer, p);
		SDL_DestroyProperties(p);
		if (!L.wrap) {
			TVPLOG_ERROR("ElementsDialog: cannot wrap the GPU overlay texture: {}", SDL_GetError());
			DestroyGpuLayer(L);
			_gpu.erase(layer);
			return nullptr;
		}
		// Elements の絵は前乗算 ARGB
		SDL_SetTextureBlendMode(L.wrap, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
		L.w = w; L.h = h;
		fresh = true;
	}
	if (!_sink) {
		_sink = std::make_unique<tTVPGpuElementsSink>(dev);
		TVPAddLog(TJS_W("Elements: drawing dialogs on the GPU (-elementsgpu=no to disable)"));
	}
	return _sink->BeginLayer(L.target.get(), w, h);
}

void tTVPSDLGpuDialogRenderer::EndLayerSink(const void* layer)
{
	(void)layer;
	if (_sink) _sink->EndLayer();
}
