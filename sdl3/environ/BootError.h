//---------------------------------------------------------------------------
/*
	TVP2 ( T Visual Presenter 2 )  A script authoring tool
	Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

	See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
//!@file 起動時の致命的な失敗の報告
//---------------------------------------------------------------------------
#ifndef __BOOT_ERROR_H__
#define __BOOT_ERROR_H__

#include <string>

//---------------------------------------------------------------------------
// SDL の初期化・ウィンドウ生成・renderer 初期化に失敗したときに、 利用者へ
// 見える形で知らせるための口。
//
// この段階ではゲーム画面もログの出力先も当てにできない。 とくに
//   ・ウィンドウが作れない状況では、 ゲーム画面上の Elements ダイアログは
//     もちろん、 SDL のビデオサブシステムに頼る表示も当てにならない
//   ・利用者はランチャー (Steam など) から起動していて、 コンソール出力も
//     ログファイルも見ない
// ので、 **Windows では Win32 の MessageBoxW を直に呼ぶ**。
//
// 問い合わせを受けたときに何が起きたか分かるよう、 短いエラーコードを必ず
// 添える。 利用者には「このコードを添えて連絡してください」と出す。
//
//   E-SDLINIT-01  SDL_Init に失敗した
//   E-WINDOW-01   SDL_CreateWindow に失敗した
//   E-RENDER-01   使える renderer が一つも無かった
//
// 画面に出す文言 (表題 / 定型文 / 回避策の案内) はメッセージ資材
// (common/msg/text/messages.csv の TVPBoot*) から、 起動時の言語で引く。
// SDL_Init の失敗はメッセージ資材を読む前に起きるので、 呼出元 (main.cpp) は
// 報告の前にその場で資材を読む (main.cpp の TVPLoadMessagesForBootFailure)。
// 資材が読めていないときは、 日本語と英語を並べた組み込みの文で出す。
// 何が起きたかの 1 行 (what) と診断情報 (detail) は、 問い合わせで照合
// しやすいよう言語によらず英語のまま。
//---------------------------------------------------------------------------

//! 回避策の案内の種類 (メッセージ TVPBootHint* に対応)
enum class tTVPBootHint {
	None,
	SDLInit,	//!< SDL_Init の失敗
	Window,		//!< ウィンドウ生成の失敗
	Renderer,	//!< renderer 初期化の失敗
};

//! @brief  起動失敗を表示し、 ログにも残す (呼出元へ戻る)
//! @param  code    問い合わせ用の短い識別子 ("E-SDLINIT-01" など)
//! @param  what    何に失敗したか (英語 1 行)
//! @param  detail  追加情報 (SDL_GetError やドライバ一覧など。 改行可)
//! @param  hint    回避策の案内の種類
void TVPReportBootFailure(const char *code, const char *what,
	const std::string &detail, tTVPBootHint hint = tTVPBootHint::None);

//! @brief  起動失敗を表示して、 そのままプロセスを終了する (戻らない)
[[noreturn]] void TVPAbortBoot(const char *code, const char *what,
	const std::string &detail, tTVPBootHint hint = tTVPBootHint::None);

//! @brief  SDL のビデオドライバ状況 (診断用)
std::string TVPDescribeVideoDrivers();

//! @brief  D3D/GL をフックすることが知られている常駐モジュールの検出
//!         (Windows のみ。 それ以外は "(n/a)")
std::string TVPGetLoadedOverlayModules();

//---------------------------------------------------------------------------
// -boottest=<stage> : 起動時の失敗を人工的に起こして、 エラー表示の出かたを
// 確かめるための仕掛け。 通常の環境ではまず失敗しないので、 これが無いと
// 「実際に起きたときに何が出るのか」を確認できない。
//
//   sdlinit   … SDL_Init を失敗したことにする
//   window    … SDL_CreateWindow を失敗したことにする
//   windowgl  … SDL_WINDOW_OPENGL 付きの生成だけ失敗したことにする
//               (GL 無しで作り直す経路の確認用。 窓は出て起動は続く)
//   renderer  … 使える renderer が無かったことにする
//
// 判定は SDL_Init より前にできる必要があるので、 -loglevel と同じく argv を
// 直接見る。 **.cf からは読めない** が、 Steam の「起動オプション」や
// ショートカットの引数には書けるので、 利用者の環境でも試してもらえる。
//---------------------------------------------------------------------------
void TVPParseBootTestArg(int argc, char **argv);
bool TVPIsBootTestStage(const char *stage);

#endif
