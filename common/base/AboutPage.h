//---------------------------------------------------------------------------
//!@file バージョン情報 (-about / System.showVersion)
//
// 本体の窓に出す (AboutScreen.h)。KRKRZ_USERCONF が無いビルドと、窓を出せないときは
// 簡易版で代える: WINVER は Win32 のダイアログ (win32/environ/VersionFormUnit.cpp)、
// ほかは標準エラー出力 (-about) かログ (System.showVersion)。
//---------------------------------------------------------------------------
#ifndef __ABOUT_PAGE_H__
#define __ABOUT_PAGE_H__

#ifdef __WINVER__

//! @brief バージョン情報の画面を出し、閉じるまで待つ (WINVER の入口は VersionFormUnit.cpp)。
//! @return false: 画面を出せなかった
bool TVPShowAboutScreen();

#else

//! @brief `-about` が指定されていればバージョン情報を表示し、閉じられるまで待つ。
//! @return true: 表示した (呼び出し側はゲームを起動せずに終了する) / false: 指定なし
bool TVPCheckAboutPage();

//! @brief バージョン情報を表示する (System.showVersion)。開いたらすぐ戻る
//!        (表示はゲームと並行して動く。もう開いていれば前に出すだけ)。
void TVPShowAboutPage();

#endif

#endif
