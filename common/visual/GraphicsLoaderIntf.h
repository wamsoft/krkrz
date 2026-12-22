//---------------------------------------------------------------------------
/*
	TVP2 ( T Visual Presenter 2 )  A script authoring tool
	Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

	See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// Graphics Loader ( loads graphic format from storage )
//---------------------------------------------------------------------------

#ifndef GraphicsLoaderIntfH
#define GraphicsLoaderIntfH


#include "drawable.h"

class tTVPBaseBitmap;
namespace TJS {
class iTJSBinaryStream;
};


/*[*/
//---------------------------------------------------------------------------
// Graphic Loading Handler Type
//---------------------------------------------------------------------------
typedef void (*tTVPGraphicSizeCallback)
	(void *callbackdata, tjs_uint w, tjs_uint h);
/*
	callback type to inform the image's size.
	call this once before TVPGraphicScanLineCallback.
*/

typedef void * (*tTVPGraphicScanLineCallback)
	(void *callbackdata, tjs_int y);
/*
	callback type to ask the scanline buffer for the decoded image, per a line.
	returning null can stop the processing.

	passing of y=-1 notifies the scan line image had been written to the buffer that
	was given by previous calling of TVPGraphicScanLineCallback. in this time,
	this callback function must return NULL.
*/

typedef const void * (*tTVPGraphicSaveScanLineCallback)
	(void *callbackdata, tjs_int y);

typedef void (*tTVPMetaInfoPushCallback)
	(void *callbackdata, const ttstr & name, const ttstr & value);
/*
	callback type to push meta-information of the image.
	this can be null.
*/

enum tTVPGraphicLoadMode
{
	glmNormal, // normal, ie. 32bit ARGB graphic
	glmPalettized, // palettized 8bit mode
	glmGrayscale, // grayscale 8bit mode
	glmNormalRGBA // normal, ie. 32bit ABGR(big endian. little endian : RGBA) graphic, GPU native format.
};
/*]*/

typedef void (*tTVPGraphicLoadingHandler)(void* formatdata,
	void *callbackdata,
	tTVPGraphicSizeCallback sizecallback,
	tTVPGraphicScanLineCallback scanlinecallback,
	tTVPMetaInfoPushCallback metainfopushcallback,
	iTJSBinaryStream *src,
	tjs_int32 keyidx,
	tTVPGraphicLoadMode mode);
/*
	format = format specific data given at TVPRegisterGraphicLoadingHandler
	dest = destination callback function
	src = source stream
	keyidx = color key for less than or equal to 8 bit image
	mode = if glmPalettized, the output image must be an 8bit color (for province
	   image. so the color is not important. color index must be preserved).
	   if glmGrayscale, the output image must be an 8bit grayscale image.
	   otherwise the output image must be a 32bit full-color with opacity.

	color key does not overrides image's alpha channel ( if the image has )

	the function may throw an exception if error.
*/

typedef void (*tTVPGraphicHeaderLoadingHandler)(void* formatdata,  iTJSBinaryStream *src, class iTJSDispatch2** dic );
typedef void (*tTVPGraphicSaveHandler)(void* formatdata,  iTJSBinaryStream* dst, const class tTVPBaseBitmap* image,
	const ttstr & mode, class iTJSDispatch2* meta );

/*[*/
typedef bool (*tTVPGraphicAcceptSaveHandler)(void* formatdata, const ttstr & type, class iTJSDispatch2** dic );
/*]*/

//---------------------------------------------------------------------------


//---------------------------------------------------------------------------
// Graphics Format Management
//---------------------------------------------------------------------------
void TVPRegisterGraphicLoadingHandler(const ttstr & name,
	tTVPGraphicLoadingHandler loading,
	tTVPGraphicHeaderLoadingHandler header,
	tTVPGraphicSaveHandler save,
	tTVPGraphicAcceptSaveHandler accept,
	void* formatdata);
void TVPUnregisterGraphicLoadingHandler(const ttstr & name,
	tTVPGraphicLoadingHandler loading,
	tTVPGraphicHeaderLoadingHandler header,
	tTVPGraphicSaveHandler save,
	tTVPGraphicAcceptSaveHandler accept,
	void* formatdata);


/*[*/
/* For grahpic load and save */
#ifdef __WINVER__
typedef void (*tTVPGraphicLoadingHandlerForPlugin)(void* formatdata,
	void *callbackdata,
	tTVPGraphicSizeCallback sizecallback,
	tTVPGraphicScanLineCallback scanlinecallback,
	tTVPMetaInfoPushCallback metainfopushcallback,
	IStream *src,
	tjs_int32 keyidx,
	tTVPGraphicLoadMode mode);
typedef void (*tTVPGraphicHeaderLoadingHandlerForPlugin)(void* formatdata, IStream* src, class iTJSDispatch2** dic );
typedef void (*tTVPGraphicSaveHandlerForPlugin)(void* formatdata, void* callbackdata, IStream* dst, const ttstr & mode,
	tjs_uint width, tjs_uint height,
	tTVPGraphicSaveScanLineCallback scanlinecallback,
	class iTJSDispatch2* meta );
#endif
/*]*/

#ifdef __WINVER__
TJS_EXP_FUNC_DEF_ENV( __WINVER__, void, TVPRegisterGraphicLoadingHandler, (const ttstr & name,
	tTVPGraphicLoadingHandlerForPlugin loading,
	tTVPGraphicHeaderLoadingHandlerForPlugin header,
	tTVPGraphicSaveHandlerForPlugin save,
	tTVPGraphicAcceptSaveHandler accept,
	void* formatdata));

TJS_EXP_FUNC_DEF_ENV( __WINVER__, void, TVPUnregisterGraphicLoadingHandler, (const ttstr & name,
	tTVPGraphicLoadingHandlerForPlugin loading,
	tTVPGraphicHeaderLoadingHandlerForPlugin header,
	tTVPGraphicSaveHandlerForPlugin save,
	tTVPGraphicAcceptSaveHandler accept,
	void* formatdata));
#endif

//---------------------------------------------------------------------------


//---------------------------------------------------------------------------
// default handlers
//---------------------------------------------------------------------------
extern void TVPLoadBMP(void* formatdata, void *callbackdata, tTVPGraphicSizeCallback sizecallback,
	tTVPGraphicScanLineCallback scanlinecallback, tTVPMetaInfoPushCallback metainfopushcallback,
	iTJSBinaryStream *src, tjs_int keyidx,  tTVPGraphicLoadMode mode);

extern void TVPLoadJPEG(void* formatdata, void *callbackdata, tTVPGraphicSizeCallback sizecallback,
	tTVPGraphicScanLineCallback scanlinecallback, tTVPMetaInfoPushCallback metainfopushcallback,
	iTJSBinaryStream *src, tjs_int keyidx,  tTVPGraphicLoadMode mode);

extern void TVPLoadPNG(void* formatdata, void *callbackdata, tTVPGraphicSizeCallback sizecallback,
	tTVPGraphicScanLineCallback scanlinecallback, tTVPMetaInfoPushCallback metainfopushcallback,
	iTJSBinaryStream *src, tjs_int keyidx,  tTVPGraphicLoadMode mode);

extern void TVPLoadTLG(void* formatdata, void *callbackdata, tTVPGraphicSizeCallback sizecallback,
	tTVPGraphicScanLineCallback scanlinecallback, tTVPMetaInfoPushCallback metainfopushcallback,
	iTJSBinaryStream *src, tjs_int keyidx, tTVPGraphicLoadMode mode);
//---------------------------------------------------------------------------


//---------------------------------------------------------------------------
// Image header handler
// dic = %[
//    "width" => (int)width,
//    "height" => (int)height,
//    "bpp" => (int)bpp, // (option)
//    "palette" => (bool)palette, // (option)
//    "grayscale" => (bool)grayscale, // (option)
//    "comment" => (string)comment, // (option)
//    etc...
// ]
//---------------------------------------------------------------------------
extern void TVPLoadHeaderBMP(void* formatdata, iTJSBinaryStream *src, iTJSDispatch2** dic );
extern void TVPLoadHeaderJPG(void* formatdata, iTJSBinaryStream *src, iTJSDispatch2** dic );
extern void TVPLoadHeaderPNG(void* formatdata, iTJSBinaryStream *src, iTJSDispatch2** dic );
extern void TVPLoadHeaderTLG(void* formatdata, iTJSBinaryStream *src, iTJSDispatch2** dic );
//---------------------------------------------------------------------------


//---------------------------------------------------------------------------
// Image saving handler
//---------------------------------------------------------------------------
extern void TVPSaveAsBMP(void* formatdata, iTJSBinaryStream* dst, const tTVPBaseBitmap* image, const ttstr & mode, iTJSDispatch2* meta );
extern void TVPSaveAsPNG(void* formatdata, iTJSBinaryStream* dst, const tTVPBaseBitmap* image, const ttstr & mode, iTJSDispatch2* meta );
extern void TVPSaveAsJPG(void* formatdata, iTJSBinaryStream* dst, const tTVPBaseBitmap* image, const ttstr & mode, iTJSDispatch2* meta );
extern void TVPSaveAsTLG(void* formatdata, iTJSBinaryStream* dst, const tTVPBaseBitmap* image, const ttstr & mode, iTJSDispatch2* meta );
//---------------------------------------------------------------------------


//---------------------------------------------------------------------------
// is accept
//---------------------------------------------------------------------------
extern bool TVPAcceptSaveAsBMP(void* formatdata, const ttstr & type, iTJSDispatch2** dic );
extern bool TVPAcceptSaveAsPNG(void* formatdata, const ttstr & type, iTJSDispatch2** dic );
extern bool TVPAcceptSaveAsJPG(void* formatdata, const ttstr & type, iTJSDispatch2** dic );
extern bool TVPAcceptSaveAsTLG(void* formatdata, const ttstr & type, iTJSDispatch2** dic );
//---------------------------------------------------------------------------


//---------------------------------------------------------------------------
// JPEG loading handler
//---------------------------------------------------------------------------
enum tTVPJPEGLoadPrecision
{
	jlpLow,
	jlpMedium,
	jlpHigh
};

extern tTVPJPEGLoadPrecision TVPJPEGLoadPrecision;
//---------------------------------------------------------------------------



//---------------------------------------------------------------------------
// Graphics cache management
//---------------------------------------------------------------------------
extern bool TVPAllocGraphicCacheOnHeap;
	// this allocates graphic cache's store memory on heap, rather than
	// shareing bitmap object. ( since sucking win9x cannot have so many bitmap
	// object at once, WinNT/2000 is ok. )
	// this will take more time for memory copying.
extern void TVPSetGraphicCacheLimit(tjs_uint64 limit);
	// set graphic cache size limit by bytes.
	// limit == 0 disables the cache system.
	// limit == -1 sets the limit to TVPGraphicCacheSystemLimit
extern tjs_uint64 TVPGetGraphicCacheLimit();

extern tjs_uint64 TVPGraphicCacheSystemLimit;
	// maximum possible value of Graphic Cache Limit

TJS_EXP_FUNC_DEF(void, TVPClearGraphicCache, ());
	// clear graphic cache (両層 transient とは異なり pinned 含めて全消し)

/*[*/
//---------------------------------------------------------------------------
// ベクタ画像 (SVG など) を画素にする口
//---------------------------------------------------------------------------
// 本体は SVG を描く部品を持たない。SVG を描けるプラグインがここに描き手を登録すると、
// 本体で画像を使う所 (Elements の画像・パッドのアイコン) が SVG を使えるようになる。
//   data / size : ファイルの中身。ext : 拡張子 (小文字、"." 無し。例 "svg")
//   scale       : 本来の大きさに掛ける倍率 (> 0)
//   alloc(ctx, w, h) : 結果の置き場を得る (w * h 個の前乗算 ARGB8888、行の詰め無し)。
//                      w, h は本来の大きさ × scale を切り上げた値。1 回だけ呼ぶ。null なら諦める
//   naturalw / naturalh : 本来の大きさ (px) を返す
// 戻り値: 描けたら true。知らない形式・壊れたデータなら false (alloc を呼ぶ前に返してよい)
// どの関数もメインスレッドから呼ばれる。
// 古い tp_stub にはこの口が無いので、プラグインは #ifdef TVP_HAS_VECTOR_IMAGE_API でガードする
#define TVP_HAS_VECTOR_IMAGE_API 1
typedef tjs_uint32 * (*tTVPVectorImageAlloc)(void *ctx, tjs_int w, tjs_int h);
typedef bool (*tTVPVectorImageRasterizer)(const tjs_uint8 *data, tjs_uint size,
	const tjs_char *ext, tjs_real scale, tTVPVectorImageAlloc alloc, void *ctx,
	tjs_real *naturalw, tjs_real *naturalh);
/*]*/
TJS_EXP_FUNC_DEF(void, TVPRegisterVectorImageRasterizer, (tTVPVectorImageRasterizer func));
	// 描き手を登録する (後から登録したものを先に試す)。プラグインは V2Link で登録し、
	// V2Unlink で必ず TVPUnregisterVectorImageRasterizer を呼ぶこと
TJS_EXP_FUNC_DEF(void, TVPUnregisterVectorImageRasterizer, (tTVPVectorImageRasterizer func));
extern bool TVPHasVectorImageRasterizer();
	// 描き手が 1 つでも登録されているか
extern bool TVPRasterizeVectorImage(const tjs_uint8 *data, tjs_uint size, const tjs_char *ext,
	tjs_real scale, tTVPVectorImageAlloc alloc, void *ctx, tjs_real *naturalw, tjs_real *naturalh);
	// 登録済みの描き手で描く (新しい順に試し、どれも描けなければ false)

extern void TVPClearGraphicCacheEntry(const ttstr& nname);
	// path 単位 evict。同一 Name で (keyidx, mode, dw, dh) が異なる複数
	// エントリは全て削除する。nname は事前に正規化済みであること。

extern void TVPClearTransientGraphicCache();
	// transient 全消し (pinned エントリは残す)。

extern void TVPSetGraphicCacheEntryPinned(const ttstr &nname, bool pinned);
	// 同名の全 entry に対して pinned 状態を変更 (path 単位)。
	// nname は事前に正規化済みであること。pin/unpin の永続管理は
	// TVPPinCache / TVPUnpinCache (StorageIntf.h) 側で行う

// 現在の decode 層キャッシュエントリ列挙用。
// Storages.getImageCacheList / dumpImageCacheList / MemoryOverlay 等の観測系で利用。
struct TVPGraphicCacheEntryInfo {
	ttstr               name;
	tjs_int32           keyidx;
	tTVPGraphicLoadMode mode;
	tjs_uint            dw, dh;
	tjs_uint            width, height;
	tjs_uint            bytes;
	bool                pinned;
};
extern void TVPGetGraphicCacheEntries(std::vector<TVPGraphicCacheEntryInfo> &out);
// 件数のみ取得 (overlay 等の軽い観測用)。
extern void TVPGetGraphicCacheCount(size_t &total, size_t &pinned);
// decode 層キャッシュ一覧を WARNING ログに出力。
// Storages.dumpImageCacheList / REPL .imagecache から共通で呼ばれる実体。
extern void TVPDumpImageCacheList();


extern void TVPTouchImages(const std::vector<ttstr> & storages, tjs_int64 limit,
	tjs_uint64 timeout);

//---------------------------------------------------------------------------





//---------------------------------------------------------------------------
// TVPLoadGraphic
//---------------------------------------------------------------------------
extern void TVPLoadGraphic(tTVPBaseBitmap *dest, const ttstr &name, tjs_int keyidx,
	tjs_uint desw, tjs_uint desh,
	tTVPGraphicLoadMode mode, ttstr *provincename = NULL, iTJSDispatch2 ** metainfo = NULL, bool unpadding=false);
	// throws exception when this function can not handle the file
//---------------------------------------------------------------------------



//---------------------------------------------------------------------------
// BMP loading interface
//---------------------------------------------------------------------------

#ifndef BI_RGB // avoid re-define error on Win32
	#define BI_RGB			0
	#define BI_RLE8			1
	#define BI_RLE4			2
	#define BI_BITFIELDS	3
#endif

// BMP のヘッダはファイル上の並びそのもの (14 / 40 バイト) なので、どのコンパイラでも詰める。
// Windows 以外で詰めないと BITMAPFILEHEADER が 16 バイトになり、保存した BMP の bfOffBits が 56 になって
// 読み手が画素を 2 バイトずれた位置から読む (色が回転して見える)。
#pragma pack(push, 1)
struct TVP_WIN_BITMAPFILEHEADER
{
	tjs_uint16	bfType;
	tjs_uint32	bfSize;
	tjs_uint16	bfReserved1;
	tjs_uint16	bfReserved2;
	tjs_uint32	bfOffBits;
};
struct TVP_WIN_BITMAPINFOHEADER
{
	tjs_uint32	biSize;
	tjs_int		biWidth;
	tjs_int		biHeight;
	tjs_uint16	biPlanes;
	tjs_uint16	biBitCount;
	tjs_uint32	biCompression;
	tjs_uint32	biSizeImage;
	tjs_int		biXPelsPerMeter;
	tjs_int		biYPelsPerMeter;
	tjs_uint32	biClrUsed;
	tjs_uint32	biClrImportant;
};
#pragma pack(pop)
static_assert(sizeof(TVP_WIN_BITMAPFILEHEADER) == 14, "BITMAPFILEHEADER must be 14 bytes");
static_assert(sizeof(TVP_WIN_BITMAPINFOHEADER) == 40, "BITMAPINFOHEADER must be 40 bytes");

enum tTVPBMPAlphaType
{
	// this specifies alpha channel treatment if the bitmap is 32bpp.
	// note that TVP currently does not support new (V4 or V5) bitmap header
	batNone, // plugin does not return alpha channel.
	batMulAlpha, // returns alpha channel, d = d * alpha + s * (1-alpha)
	batAddAlpha // returns alpha channel, d = d * alpha + s
};



extern void TVPInternalLoadBMP(void *callbackdata,
	tTVPGraphicSizeCallback sizecallback,
	tTVPGraphicScanLineCallback scanlinecallback,
	TVP_WIN_BITMAPINFOHEADER &bi,
	const tjs_uint8 *palsrc,
	iTJSBinaryStream * src,
	tjs_int keyidx,
	tTVPBMPAlphaType alphatype,
	tTVPGraphicLoadMode mode);

extern const void* tTVPBitmapScanLineCallbackForSave(void *callbackdata, tjs_int y);

struct tTVPGraphicHandlerType
{
	bool IsPlugin;
	ttstr Extension;
	union {
		tTVPGraphicLoadingHandler LoadHandler;
#ifdef __WINVER__
		tTVPGraphicLoadingHandlerForPlugin LoadHandlerPlugin;
#endif
	};
	union {
		tTVPGraphicHeaderLoadingHandler HeaderHandler;
#ifdef __WINVER__
		tTVPGraphicHeaderLoadingHandlerForPlugin HeaderHandlerPlugin;
#endif
	};
	union {
		tTVPGraphicSaveHandler SaveHandler;
#ifdef __WINVER__
		tTVPGraphicSaveHandlerForPlugin SaveHandlerPlugin;
#endif
	};
	tTVPGraphicAcceptSaveHandler AcceptHandler;
	void * FormatData;

	tTVPGraphicHandlerType(const ttstr &ext,
		tTVPGraphicLoadingHandler loading,
		tTVPGraphicHeaderLoadingHandler header,
		tTVPGraphicSaveHandler save,
		tTVPGraphicAcceptSaveHandler accept,
		void * data) : IsPlugin(false)
	{
		Extension = ext;
		LoadHandler = loading;
		HeaderHandler = header;
		SaveHandler = save;
		AcceptHandler = accept;
		FormatData = data;
	}

#ifdef __WINVER__
	tTVPGraphicHandlerType(const ttstr &ext,
		tTVPGraphicLoadingHandlerForPlugin loading,
		tTVPGraphicHeaderLoadingHandlerForPlugin header,
		tTVPGraphicSaveHandlerForPlugin save,
		tTVPGraphicAcceptSaveHandler accept,
		void * data) : IsPlugin(true)
	{
		Extension = ext;
		LoadHandlerPlugin = loading;
		HeaderHandlerPlugin = header;
		SaveHandlerPlugin = save;
		AcceptHandler = accept;
		FormatData = data;
	}
#endif

	tTVPGraphicHandlerType(const tTVPGraphicHandlerType & ref)
	{
		IsPlugin = ref.IsPlugin;
		if( IsPlugin )
		{
#ifdef __WINVER__
			LoadHandlerPlugin = ref.LoadHandlerPlugin;
			HeaderHandlerPlugin = ref.HeaderHandlerPlugin;
			SaveHandlerPlugin = ref.SaveHandlerPlugin;
#endif
		}
		else
		{
			LoadHandler = ref.LoadHandler;
			HeaderHandler = ref.HeaderHandler;
			SaveHandler = ref.SaveHandler;
		}
		AcceptHandler = ref.AcceptHandler;
		Extension = ref.Extension;
		FormatData = ref.FormatData;
	}

	bool operator == (const tTVPGraphicHandlerType & ref) const
	{
		return FormatData == ref.FormatData &&
			IsPlugin == ref.IsPlugin &&
			LoadHandler == ref.LoadHandler &&
			HeaderHandler == ref.HeaderHandler &&
			SaveHandler == ref.SaveHandler &&
			AcceptHandler == ref.AcceptHandler &&
			Extension == ref.Extension;
	}
	void Load( void* formatdata, void *callbackdata, tTVPGraphicSizeCallback sizecallback, tTVPGraphicScanLineCallback scanlinecallback,
		tTVPMetaInfoPushCallback metainfopushcallback, iTJSBinaryStream *src, tjs_int32 keyidx, tTVPGraphicLoadMode mode);
	void Save( const ttstr & storagename, const ttstr & mode, const tTVPBaseBitmap* image, iTJSDispatch2* meta );
	void Header( iTJSBinaryStream *src, iTJSDispatch2** dic );
	bool AcceptSave( const ttstr & type, iTJSDispatch2** dic )
	{
		if( AcceptHandler == NULL ) return false;
		return AcceptHandler( FormatData, type, dic );
	}
};
struct tTVPGraphicMetaInfoPair
{
	ttstr Name;
	ttstr Value;
	tTVPGraphicMetaInfoPair(const ttstr &name, const ttstr &value) :
		Name(name), Value(value) {;}
};

extern iTJSDispatch2 * TVPMetaInfoPairsToDictionary( std::vector<tTVPGraphicMetaInfoPair> *vec );
extern void TVPPushGraphicCache( const ttstr& nname, tTVPBaseBitmap* bmp,
	std::vector<tTVPGraphicMetaInfoPair>* meta );
extern tTVPGraphicHandlerType* TVPGetGraphicLoadHandler( const ttstr& ext );
extern bool TVPCheckImageCache( const ttstr& nname, tTVPBaseBitmap* dest,
	tTVPGraphicLoadMode mode, tjs_uint dw, tjs_uint dh, tjs_int32 keyidx,
	iTJSDispatch2** metainfo );
extern bool TVPHasImageCache( const ttstr& nname, tTVPGraphicLoadMode mode,
	tjs_uint dw, tjs_uint dh, tjs_int32 keyidx );
extern void TVPLoadImageHeader( const ttstr & storagename, iTJSDispatch2** dic );
extern void TVPSaveImage( const ttstr & storagename, const ttstr & mode, const tTVPBaseBitmap* image, iTJSDispatch2* meta );
extern bool TVPGetSaveOption( const ttstr & type, iTJSDispatch2** dic );
//---------------------------------------------------------------------------



#endif

