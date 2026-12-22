//---------------------------------------------------------------------------
//!@file エンジン設定 (-userconf) の画面の中身 — 配置・焦点・スクロール・操作
//
// 左に項目の一覧、右に選んだ項目の説明と選択肢、下にボタン。マウス・タッチ・キーボード・
// パッドのどれだけでも最後まで操作できる。窓も PocketJS も知らない (PocketScreen.h)。
//---------------------------------------------------------------------------
#ifndef __USER_CONFIG_SCREEN_H__
#define __USER_CONFIG_SCREEN_H__

#include "PocketScreenParts.h"
#include "UserConfigModel.h"

#include <map>

class tTVPUserConfigScreen : public iTVPPocketScreenLogic
{
public:
	tTVPUserConfigScreen();

	std::string Title() const override;
	void Layout(int width, int height, float scale, bool dark, iTVPPocketTextMeasure& text, tTVPPocketFrame& out) override;
	void OnKey(tTVPPocketKey key) override;
	void OnPointer(int x, int y, bool down) override;
	void OnScroll(int x, int y, int dy) override;
	void OnText(const std::string& utf8) override;
	void OnCloseRequest() override { RequestClose(); }
	bool WantsText() const override;
	bool Done() const override { return done_; }

private:
	enum class Zone { List, Detail, Bottom, Confirm };
	//! 押せるもの 1 つ。clip の外は押せない
	struct Hit { Zone zone; int index; int x, y, w, h; };
	typedef tTVPPocketRect Rect;
	typedef tTVPPocketScroll Scroll;

	const tTVPUserConfigModel model_;
	std::vector<const tTVPUserConfigModel::Item*> items_;   // カテゴリをまたいで並べたもの
	std::map<std::string, std::string> values_;
	std::string error_;
	bool done_ = false;

	Zone zone_ = Zone::List;
	int selected_ = 0;       // 一覧で選んでいる項目
	int detail_ = 0;         // 右側の焦点 (選択肢の番号。最後は «初期値に戻す»)
	int bottom_ = 2;         // 0 = すべて初期値に戻す, 1 = 保存しないで閉じる, 2 = 保存して閉じる
	int confirm_ = 1;        // 0 = 破棄して閉じる, 1 = 戻る
	bool showFocus_ = false; // 最後の操作がキーかパッド (焦点の枠を出す)
	bool reveal_ = true;     // 次の Layout で焦点を見える所へ送る

	Scroll list_, detailScroll_;
	Rect listRect_, detailRect_;
	int page_ = 0, line_ = 0;
	std::vector<Hit> hits_;
	int px_ = -1, py_ = -1;
	bool down_ = false;
	bool pressed_ = false;
	Hit press_{ Zone::List, -1, 0, 0, 0, 0 };

	const tTVPUserConfigModel::Item* Current() const { return items_.empty() ? nullptr : items_[selected_]; }
	int DetailCount() const;   //!< 右側で焦点が当たるものの数
	int ChosenIndex() const;   //!< 今の値の選択肢の番号
	int ChangedCount() const;
	std::string ValueLabel(const tTVPUserConfigModel::Item& it, const std::string& value) const;
	const Hit* HitAt(int x, int y) const;
	void Select(int index);
	void Activate(Zone zone, int index);
	void RequestClose();
	void SaveAndClose();
};

#endif
