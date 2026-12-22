//---------------------------------------------------------------------------
//!@file エンジン設定 (-userconf) の中身 — 項目の一覧・今の値・検査・.cfu の読み書き
//
// 画面を知らない部分。画面 (UserConfigScreen.cpp) はここから項目を読み、変えた値を
// Save() に渡す。文字列はすべて UTF-8。設計: doc/UserConfig.md
//---------------------------------------------------------------------------
#ifndef __USER_CONFIG_MODEL_H__
#define __USER_CONFIG_MODEL_H__

#include "tjsCommHead.h"

#include <map>
#include <string>
#include <vector>

class tTVPUserConfigModel
{
public:
	struct Choice {
		std::string value;
		std::string desc;
	};
	struct Item {
		std::string name;
		std::string caption;
		std::string description;
		bool isSelect = true;           //!< false なら文字列
		tjs_int length = 0;             //!< 文字列の最大長 (UTF-16 単位。0 = 制限なし)
		std::vector<Choice> values;     //!< 選択肢 (isSelect のとき)
		std::string def;                //!< 既定値
		std::string current;            //!< 読んだ時点の値 (.cf / .cfu / 起動引数を反映)
	};
	struct Category {
		std::string name;
		std::vector<Item> items;
	};
	enum class SaveResult {
		Ok,
		NoPath,         //!< 保存先が決まらない
		InvalidValue,   //!< 選択肢に無い値 (項目名は badName)
		WriteFailed,
	};

	//! @brief 本体とプラグインの説明から `user: true` の項目を集める。
	//!        .cf / .cfu の読み込みとデータ保存場所の確定の後に作ること。
	tTVPUserConfigModel();

	const std::vector<Category>& Categories() const { return categories_; }
	//! @brief 画面の文言の言語 ("ja" / "en" / "chs" / "cht")
	const std::string& Language() const { return language_; }
	//! @brief 保存先 (.cfu のフルパス)。決まらない環境では空
	const std::string& FilePath() const { return file_; }

	//! @brief values (項目名 → 値) を .cfu へ書く。
	//!        書くのは «読んだ時点から変えた項目» と «もともと .cfu にあった項目» だけ。
	//!        扱わない項目の行は残す。1 つでも不正な値があれば何も書かない。
	SaveResult Save(const std::map<std::string, std::string>& values,
	                int* written = nullptr, std::string* badName = nullptr) const;

private:
	std::vector<Category> categories_;
	std::string language_;
	std::string file_;
};

//! @brief 画面の文言の言語 ("ja" / "en" / "chs" / "cht")。項目の説明文と同じ規則で選ぶ
std::string TVPGetUserConfigLanguage();

#endif
