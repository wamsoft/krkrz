
#ifndef __FONT_SYSTEM_H__
#define __FONT_SYSTEM_H__

#include "tjsCommHead.h"
#include "tvpfontstruc.h"
#include "tjsHashSearch.h"
#include <string>
#include <unordered_map>
#include <utility>

class tTVPWStringHash {
public:
	static tjs_uint32 Make(const tjs_string &val)
	{
		const tjs_char* ptr = val.c_str();
		if(*ptr == 0) return 0;
		tjs_uint32 v = 0;
		while(*ptr)
		{
			v += *ptr;
			v += (v << 10);
			v ^= (v >> 6);
			ptr++;
		}
		v += (v << 3);
		v ^= (v >> 11);
		v += (v << 15);
		if(!v) v = (tjs_uint32)-1;
		return v;
	}
};

class FontSystem {
	bool FontNamesInit;
	tTJSHashTable<tjs_string, tjs_int, tTVPWStringHash> TVPFontNames;

	tTVPFont DefaultFont;
	bool DefaultLOGFONTCreated;

	void InitFontNames();
	//---------------------------------------------------------------------------
	void AddFont( const tjs_string& name );

	void ConstructDefaultFont();
	void RefreshDefaultFontIfUnresolved();

	// フォント名が指す実体。 .ttc には複数の書体が入るので、 ストレージ名だけでは
	// 決まらず書体番号も要る。 faceIndex は 0 起点、 -1 = 指定なし (先頭の書体として扱う)
	struct LazyFontSource {
		tjs_string storage;
		tjs_int faceIndex = -1;
	};

	// data/fonts.json 由来の遅延ロード対象: フォント名(family/alias) -> ストレージ名。
	// 起動時にメタデータを読んでここへ登録するだけ(FreeType パースはしない)。
	// 実ファイルは EnsureLazyFontLoaded() で初回使用時に AddExtraFont される。
	std::unordered_map<tjs_string, LazyFontSource> LazyFontFiles;
	// fonts.json 宣言の可変軸: フォント名 -> (正規化済み axes spec, named instance 名)。
	// "axes" 直書きと "instance" (fvar named instance 名) の両対応。両方あれば
	// axes が instance を上書きする (適用は GlyphwareHost の chain 構築時)。
	std::unordered_map<tjs_string, std::pair<tjs_string, tjs_string>> LazyFontVariations;
	// 上と同じ name->storage だが EnsureLazyFontLoaded で erase されない永続版。
	// glyphware など FreeType 遅延ロードとは別経路の name 解決に使う
	// (GetLazyFontStorage)。FreeType が先に消費しても名前→ストレージは引ける。
	std::unordered_map<tjs_string, LazyFontSource> LazyFontStorageAll;
	bool FontMetadataLoaded = false;
	void LoadFontMetadata();

public:
	FontSystem();
	tjs_string GetBeingFont(tjs_string fonts);
	const tTVPFont& GetDefaultFont() const {
		return DefaultFont;
	}
	bool FontExists( const tjs_string &name );
	// FontExists に加えて fonts.json 宣言名 / 実行時登録名 / OS フォント (遅延登録) も
	// 使えるとみなす。既定書体の候補選び用 (ファイルは開かない)
	bool FontAvailable( const tjs_string &name );
	// 既定フォントを決める。TVPFontSystem 代入直後に呼ぶ (fonts.json と OS フォントの
	// 遅延登録を済ませてから選ぶため、コンストラクタでは決めない)
	void InitDefaultFont();
	// メタデータ(data/fonts.json)登録名なら初回だけ実ファイルを遅延ロードする。
	// ロードして登録できたら true。既ロード/対象外は false。
	bool EnsureLazyFontLoaded( const tjs_string &name );
	// Font.addFont でストレージ内のフォントを追加する
	// faces が期待通り動作するのは FreeType のみ、GDI では読み込まれたフェイス名は現在正しく取得出来ない
	void AddExtraFont( const tjs_string& storage, std::vector<ttstr>* faces );

	// data/fonts.json 宣言名(family/alias) からストレージ名を引く。glyphware など
	// フォント名でフォントファイルを解決したい利用側向け。見つかれば true。
	// faceIndex には .ttc 内の書体番号が入る (指定なしの登録は 0)。
	bool GetLazyFontStorage( const tjs_string& name, tjs_string& storage,
	                         tjs_int* faceIndex = nullptr ) const;

	// fonts.json 宣言名の可変軸宣言 (axes / instance) を引く。宣言が無ければ false。
	bool GetLazyFontVariations( const tjs_string& name, tjs_string& axesSpec,
	                            tjs_string& instanceName ) const;
	// 既知のフォントの (storage, 書体番号) を列挙する (fonts.json 宣言 + 実行時登録。
	// 重複あり)。フォントサービスの検索がレジストリへ流し込むのに使う
	void EnumerateLazyFontStorages( std::vector<std::pair<tjs_string, tjs_int>>& out ) const;
	// 宣言のみの遅延フォント登録 (fonts.json 1 エントリ相当。ファイルは開かず、
	// 初回使用時に EnsureLazyFontLoaded でロードされる)。 faceIndex は .ttc 内の
	// 書体番号 (-1 = 指定なし)
	void RegisterLazyFont( const tjs_string& name, const tjs_string& storage,
	                       tjs_int faceIndex = -1 );
	// fonts.json 未読なら読む (Font.queryFonts 等、描画前にメタデータが要る経路用)
	void EnsureFontMetadataLoaded() { LoadFontMetadata(); }
	// ロード済みフォントの実 face 名→storage を記録する (遅延ロードは仕掛けず
	// LazyFontStorageAll のみ。generic/SDL のシステム・同梱フォント登録経路が
	// glyphware 等の名前解決に載せるために使う。AddExtraFont の記録と同等)
	void RecordLoadedFontStorage( const tjs_string& name, const tjs_string& storage,
	                              tjs_int faceIndex ) {
		LazyFontStorageAll[ name ] = { storage, faceIndex };
	}

	const tjs_char* GetDefaultFontName() const;
	void SetDefaultFontName( const tjs_char* name );

	void GetFontList(std::vector<ttstr> & list, tjs_uint32 flags, const struct tTVPFont & font );
};

// プロセス唯一の FontSystem (実体は LayerBitmapImpl.cpp)。
extern FontSystem* TVPFontSystem;

#endif // __FONT_SYSTEM_H__

