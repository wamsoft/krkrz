//---------------------------------------------------------------------------
//!@file バージョン情報 (-about / System.showVersion) の画面の中身
//
// ライセンスと環境情報を切り替えて読む。窓も PocketJS も知らない (PocketScreen.h)。
//---------------------------------------------------------------------------
#ifndef __ABOUT_SCREEN_H__
#define __ABOUT_SCREEN_H__

#include "PocketScreenParts.h"

//! @brief 画面に出す文字列 (改行は CRLF でも LF でもよい)
struct tTVPAboutText {
	ttstr version;       //!< バージョン行
	ttstr license;       //!< バージョン行 + 本体条項 + 収録一覧 (= System.licenseText)
	ttstr environment;   //!< 環境情報 (重要ログ)
};
tTVPAboutText TVPMakeAboutText();

class tTVPAboutScreen : public iTVPPocketScreenLogic
{
public:
	explicit tTVPAboutScreen(const tTVPAboutText& text);

	std::string Title() const override;
	void Layout(int width, int height, float scale, bool dark, iTVPPocketTextMeasure& text, tTVPPocketFrame& out) override;
	void OnKey(tTVPPocketKey key) override;
	void OnPointer(int x, int y, bool down) override;
	void OnScroll(int x, int y, int dy) override;
	void OnText(const std::string&) override {}
	void OnCloseRequest() override { done_ = true; }
	bool WantsText() const override { return false; }
	bool Done() const override { return done_; }

private:
	enum { TabLicense, TabEnvironment, ButtonCopy, ButtonClose, TargetCount };
	//! 折り返した 1 行。桁をそろえた一覧の行は、桁の位置つきの部分に分ける
	struct Line { std::vector<std::pair<int, std::string>> parts; };

	std::string lang_;
	std::string body_[2];
	ttstr environment_;
	bool done_ = false;

	int tab_ = TabLicense;
	int focus_ = ButtonClose;
	bool showFocus_ = false;
	int message_ = 0;        // 0 = なし, 1 = コピーした, 2 = できなかった

	tTVPPocketScroll scroll_[2];
	std::vector<Line> lines_[2];
	int wrapWidth_[2] = { 0, 0 };
	float wrapScale_ = 0;

	tTVPPocketRect target_[TargetCount];
	int page_ = 0, line_ = 0;
	int px_ = -1, py_ = -1, press_ = -1;
	bool down_ = false;

	int TargetAt(int x, int y) const;
	void Activate(int target);
	void WrapBody(int tab, int width, const tTVPPocketPainter& paint);
};

#endif
