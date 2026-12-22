//---------------------------------------------------------------------------
//!@file 本体の小さな画面 (エンジン設定など) を PocketJS で描く部分
//
// 画面の中身 (iTVPPocketScreenLogic) は «箱と文字の並び» と入力の処理だけを持ち、窓も PocketJS も
// 知らない。tTVPPocketScreen がそれを画素 (RGBA) にし、TVPRunPocketScreenWindow (プラットフォーム
// ごと) が窓に出して入力を届ける。文字は本体のフォント機構 (glyphware)、描画は CPU だけ。
// 座標はすべて物理 px。設計: doc/UserConfig.md
//---------------------------------------------------------------------------
#ifndef __POCKET_SCREEN_H__
#define __POCKET_SCREEN_H__

#include "tjsCommHead.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

//---------------------------------------------------------------------------
//! @brief 画面に置くもの 1 つ (箱か文字。両方でもよい)
struct tTVPPocketItem {
	int x = 0, y = 0, w = 0, h = 0;
	std::string bg;                 //!< 塗り ("#rrggbb"。空 = 塗らない)
	int radius = 0;
	std::string border; int borderWidth = 0;
	std::string text; std::string color;
	int size = 1;                   //!< 文字の大きさ (TVP_POCKET_TEXT_*)
	bool bold = false;
};
enum { TVP_POCKET_TEXT_SMALL = 0, TVP_POCKET_TEXT_NORMAL = 1, TVP_POCKET_TEXT_LARGE = 2 };   // 12 / 14 / 16 px (100% のとき)

//! @brief 中身を切り取る箱。中の座標はこの箱の左上から
struct tTVPPocketGroup {
	int x = 0, y = 0, w = 0, h = 0;
	std::vector<tTVPPocketItem> items;
};
struct tTVPPocketFrame {
	std::string bg;
	std::vector<tTVPPocketGroup> groups;
};

//---------------------------------------------------------------------------
//! @brief 文字の寸法 (物理 px。表示倍率を掛けた後)
class iTVPPocketTextMeasure {
public:
	virtual int Width(const std::string& utf8, int size, bool bold) = 0;
	//! @brief 幅 maxWidth で折り返した行 (改行も分ける。禁則つき)
	virtual std::vector<std::string> Wrap(const std::string& utf8, int size, bool bold, int maxWidth) = 0;
	//! @brief 1 行の高さ
	virtual int LineHeight(int size) = 0;
protected:
	~iTVPPocketTextMeasure() = default;
};

enum class tTVPPocketKey {
	Up, Down, Left, Right, Ok, Back, Next, Prev, PageUp, PageDown, Home, End, Erase
};

//---------------------------------------------------------------------------
//! @brief 画面の中身
class iTVPPocketScreenLogic {
public:
	virtual ~iTVPPocketScreenLogic() = default;
	virtual std::string Title() const = 0;
	//! @brief 今の状態を並べる。scale は表示倍率 (1.0 = 100%)
	virtual void Layout(int width, int height, float scale, bool dark, iTVPPocketTextMeasure& text, tTVPPocketFrame& out) = 0;
	//! @brief 入力。座標は直前の Layout のもの
	virtual void OnKey(tTVPPocketKey key) = 0;
	virtual void OnPointer(int x, int y, bool down) = 0;   //!< 押していなくても、動くたびに呼ぶ
	virtual void OnScroll(int x, int y, int dy) = 0;       //!< dy が正で下へ (物理 px)
	virtual void OnText(const std::string& utf8) = 0;
	virtual void OnCloseRequest() = 0;                     //!< 窓の閉じるボタンなど
	virtual bool WantsText() const = 0;                    //!< 文字の入力欄に焦点がある
	virtual bool Done() const = 0;
};

//---------------------------------------------------------------------------
//! @brief 画面の中身を画素にする
class tTVPPocketScreen {
public:
	enum { MaxWidth = 3840, MaxHeight = 2160 };

	//! @brief フォントや PocketJS を用意できなければ std::runtime_error を投げる
	explicit tTVPPocketScreen(iTVPPocketScreenLogic& logic);
	~tTVPPocketScreen();

	//! @brief 大きさ (物理 px。MaxWidth x MaxHeight まで) と表示倍率
	void Resize(int width, int height, float scale, bool dark);
	//! @brief 今の状態で描き直す。画素が変わったら true
	bool Update();

	int Width() const;
	int Height() const;
	//! @brief RGBA8888 の画素 (左上が画面の左上)。Update のあとに読む
	const uint8_t* Pixels() const;
	size_t Stride() const;
	iTVPPocketScreenLogic& Logic();

	tTVPPocketScreen(const tTVPPocketScreen&) = delete;
	tTVPPocketScreen& operator=(const tTVPPocketScreen&) = delete;
private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

//---------------------------------------------------------------------------
//! @brief 画面を開き、閉じるまで回す。
//!        起動オプション -userconfsnapshot があれば窓を出さずに操作列を流して画像を書く (確認用)。
//! @return false: 窓やフォントを用意できず、画面を出せなかった
bool TVPRunPocketScreen(iTVPPocketScreenLogic& logic);

//! @brief ゲームの実行中に画面を開く。もう開いていれば前に出すだけ (logic は捨てる)。
//!        SDL 版はすぐ戻り、ゲームと並行して動く。WINVER は閉じるまで戻らない
//! @return false: 画面を出せなかった
bool TVPOpenPocketScreen(std::unique_ptr<iTVPPocketScreenLogic> logic);

//! @brief 窓に出して回す (プラットフォームごとの実装)。窓を作れなければ false
bool TVPRunPocketScreenWindow(tTVPPocketScreen& screen);

#endif
