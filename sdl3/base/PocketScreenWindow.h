//---------------------------------------------------------------------------
//!@file ゲームの実行中に開いた本体の小さな画面へ、イベントと描き直しの機会を渡す口 (SDL)
//---------------------------------------------------------------------------
#ifndef __POCKET_SCREEN_WINDOW_H__
#define __POCKET_SCREEN_WINDOW_H__

#include <SDL3/SDL.h>

#ifdef KRKRZ_USERCONF
//! @return true: この画面の窓あてだったので処理した (ゲームへは渡さない)
bool TVPPocketScreenHandleEvent(const SDL_Event& ev);
void TVPPocketScreenIterate();
void TVPClosePocketScreen();
#else
inline bool TVPPocketScreenHandleEvent(const SDL_Event&) { return false; }
inline void TVPPocketScreenIterate() {}
inline void TVPClosePocketScreen() {}
#endif

#endif
