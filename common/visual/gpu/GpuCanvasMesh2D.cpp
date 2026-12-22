//---------------------------------------------------------------------------
// 2D メッシュの描画 (TVPGpuDrawMesh2D) の描画先: いちばん内側で描画中の Canvas
//
// 描く処理そのものは kzgpu の Mesh2DRenderer (プラグイン向け関数表 kzgpu_host_api の
// drawMesh2D)。ここでは Canvas の描画先・行列・矩形クリップ・ステンシルクリップを
// kzgpu の DrawTarget に詰める。関数表への登録は GpuPluginIntf.cpp。
// 宣言は common/visual/GpuPluginIntf.h、設計は doc/CanvasGPU.md «2D メッシュの描画»。
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include "GpuCanvasIntf.h"
#include "Matrix32Intf.h"
#include "RectItf.h"
#include <algorithm>
#include <cstring>

using namespace TVPGpu;

bool tTJSNI_GpuCanvas::BuildMesh2DTarget( DrawTarget& tg )
{
	if( !CurrentTarget ) return false;
	tg.target = CurrentTarget;
	tg.width = (uint32_t)CanvasWidth;
	tg.height = (uint32_t)CanvasHeight;
	// Canvas の行列 (メッシュの行列はこの右に掛かる)
	if( Matrix32Instance ) memcpy( tg.matrix, Matrix32Instance->GetMatrixArray16(), sizeof(float) * 16 );
	// 矩形クリップ (描画先の範囲に収める。ApplyScissor と同じ)
	if( EnableClipRect && ClipRectInstance ) {
		tTVPRect r = ClipRectInstance->Get();
		r.left = std::max( 0, r.left ); r.top = std::max( 0, r.top );
		r.right = std::min( (tjs_int)CurrentTarget->Width(), r.right );
		r.bottom = std::min( (tjs_int)CurrentTarget->Height(), r.bottom );
		tg.clip = true;
		tg.clipRect = { r.left, r.top, std::max( 0, r.get_width() ), std::max( 0, r.get_height() ) };
	}
	// マスク用のステンシル。Canvas のステンシルクリップ中ならマスクを使わない描画もその判定 (参照値 1) に従う
	tg.depthStencil = StencilFor( CurrentTarget );
	tg.stencilClipActive = StencilActive();
	tg.stencilClipRef = 1;
	// ステンシル付きのパスから戻すときは Canvas の描画先を開き直す (ステンシルクリップ中ならそのステンシルを付け直す)
	tg.restorePass = [this] { BindPass( CurrentTarget ); };
	return true;
}
