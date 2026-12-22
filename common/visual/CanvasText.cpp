//---------------------------------------------------------------------------
// Canvas.drawText の文字の画像化 (OpenGL 版 / SDL_GPU 版で共通)。CanvasText.h を参照
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include "CanvasText.h"
#include "LayerBitmapIntf.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

tTVPCanvasTextImage::tTVPCanvasTextImage() = default;
tTVPCanvasTextImage::~tTVPCanvasTextImage() = default;
tTVPCanvasTextImage::tTVPCanvasTextImage( tTVPCanvasTextImage&& ) noexcept = default;
tTVPCanvasTextImage& tTVPCanvasTextImage::operator=( tTVPCanvasTextImage&& ) noexcept = default;

//---------------------------------------------------------------------------
bool TVPRenderCanvasText( const tTVPFont& font, const ttstr& text, tjs_uint32 argb, tTVPCanvasTextImage& out )
{
	out = tTVPCanvasTextImage();
	const tjs_int opa = (tjs_int)( argb >> 24 );
	if( opa == 0 || text.IsEmpty() ) return false;
	const tjs_uint32 rgb = argb & 0xffffff;

	// 大きさを測る (Layer.drawText と同じく、(x, y) が文字の送り幅 × 高さの枠の左上)
	tTVPBaseBitmap measure( 1, 1, 32 );
	measure.SetFont( font );
	const tjs_int tw = measure.GetTextWidth( text );
	const tjs_int th = measure.GetTextHeight( text );
	if( tw <= 0 && th <= 0 ) return false;

	// 字形は枠からはみ出すことがある (斜体・左右のベアリング・回転) ので余白を取って描き、
	// あとで文字の無い部分を切り詰める
	const tjs_int fh = std::abs( (tjs_int)font.Height );
	tjs_int pad = std::max( th, fh ) + 2;
	if( font.Angle != 0 ) pad += tw;
	const tjs_int w = tw + pad * 2, h = th + pad * 2;

	tTVPBaseBitmap bmp( (tjs_uint)w, (tjs_uint)h, 32 );
	bmp.SetFont( font );
	// 色は指定色・α 0 で埋めておく (straight α の縁を線形補間しても色が濁らないように)
	bmp.Fill( tTVPRect( 0, 0, w, h ), rgb );
	bmp.DrawText( tTVPRect( 0, 0, w, h ), pad, pad, text, rgb, bmAlphaOnAlpha, opa, false, true );

	// 文字のある範囲 (α > 0)
	tjs_int l = w, t = h, r = -1, b = -1;
	for( tjs_int y = 0; y < h; y++ ) {
		const tjs_uint32* line = (const tjs_uint32*)bmp.GetScanLine( (tjs_uint)y );
		for( tjs_int x = 0; x < w; x++ ) {
			if( line[x] >> 24 ) {
				if( x < l ) l = x;
				if( x > r ) r = x;
				if( y < t ) t = y;
				b = y;
			}
		}
	}
	if( r < 0 ) return false;

	const tjs_int cw = r - l + 1, ch = b - t + 1;
	out.Bitmap.reset( new tTVPBaseBitmap( (tjs_uint)cw, (tjs_uint)ch, 32 ) );
	for( tjs_int y = 0; y < ch; y++ ) {
		const tjs_uint32* src = (const tjs_uint32*)bmp.GetScanLine( (tjs_uint)( t + y ) ) + l;
		tjs_uint32* dst = (tjs_uint32*)out.Bitmap->GetScanLineForWrite( (tjs_uint)y );
		memcpy( dst, src, sizeof(tjs_uint32) * cw );
	}
	out.Left = l - pad;
	out.Top = t - pad;
	return true;
}
//---------------------------------------------------------------------------
