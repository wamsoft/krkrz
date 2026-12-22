//---------------------------------------------------------------------------
// Canvas.drawText の文字の画像化 (OpenGL 版 / SDL_GPU 版で共通)
//
// 文字は本体のフォント描画 (Layer.drawText と同じラスタライザ・同じ配置) で 32bit の画像にし、
// 各 Canvas がそれをテクスチャにして drawTexture と同じ規約 (matrix / blendMode) で描く。
// 画像は straight α (RGB = 指定色、A = 覆い率 × 指定色の α)。Texture を Bitmap から作ったときと同じ形。
//---------------------------------------------------------------------------
#ifndef CanvasTextH
#define CanvasTextH

#include "tjsCommHead.h"
#include "tvpfontstruc.h"

#include <memory>

class tTVPBaseBitmap;

struct tTVPCanvasTextImage {
	std::unique_ptr<tTVPBaseBitmap> Bitmap;  //!< 32bpp。文字の無い部分は切り詰め済み
	tjs_int Left = 0;   //!< drawText の (x, y) から画像の左上までのずれ
	tjs_int Top = 0;
	tTVPCanvasTextImage();
	~tTVPCanvasTextImage();
	tTVPCanvasTextImage( tTVPCanvasTextImage&& ) noexcept;
	tTVPCanvasTextImage& operator=( tTVPCanvasTextImage&& ) noexcept;
};

/**
 * text を font で描いた画像を作る
 * @param argb 0xAARRGGBB。α が 0 や文字が空・描くものが無いときは false
 * @return 画像ができたら true
 */
bool TVPRenderCanvasText( const tTVPFont& font, const ttstr& text, tjs_uint32 argb, tTVPCanvasTextImage& out );

/**
 * 同じ (フォント・文字列・色) の画像から作ったテクスチャを使い回す小さなキャッシュ
 * (毎フレーム同じ文字を描くときに作り直さないため)。T は各 Canvas のテクスチャの型
 */
template<class T>
class tTVPCanvasTextCache {
public:
	struct Entry {
		tTVPFont Font;
		ttstr Text;
		tjs_uint32 Color = 0;
		tjs_int Left = 0, Top = 0;
		std::unique_ptr<T> Texture;
	};
	static const size_t Capacity = 64;

	//! 見つかればそれを一番新しい位置へ動かして返す
	Entry* Find( const tTVPFont& font, const ttstr& text, tjs_uint32 color ) {
		for( size_t i = 0; i < Count; i++ ) {
			Entry& e = Entries[i];
			if( e.Color == color && e.Text == text && e.Font == font ) {
				if( i + 1 != Count ) {
					Entry tmp = std::move( e );
					for( size_t j = i; j + 1 < Count; j++ ) Entries[j] = std::move( Entries[j + 1] );
					Entries[Count - 1] = std::move( tmp );
				}
				return &Entries[Count - 1];
			}
		}
		return nullptr;
	}
	//! 足す (一杯なら一番古いものを捨てる)
	Entry* Add( const tTVPFont& font, const ttstr& text, tjs_uint32 color, tjs_int left, tjs_int top, std::unique_ptr<T> tex ) {
		if( Count == Capacity ) {
			for( size_t j = 0; j + 1 < Count; j++ ) Entries[j] = std::move( Entries[j + 1] );
			Count--;
		}
		Entry& e = Entries[Count++];
		e.Font = font; e.Text = text; e.Color = color; e.Left = left; e.Top = top;
		e.Texture = std::move( tex );
		return &e;
	}
	void Clear() {
		for( size_t i = 0; i < Count; i++ ) Entries[i] = Entry();
		Count = 0;
	}

private:
	Entry Entries[Capacity];
	size_t Count = 0;
};

#endif
