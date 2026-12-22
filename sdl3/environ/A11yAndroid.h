//---------------------------------------------------------------------------
// 読み上げ (TalkBack): Android の View と Elements の accesskit_host の橋渡し
//
// Android のアクセシビリティは UI スレッドで View に問い合わせる。 外枠
// (krkrz_android) の SDLSurface サブクラスが getAccessibilityNodeProvider() /
// onHoverEvent() を override し、 JNI からここの extern "C" 関数を呼ぶ。
// Java のクラス名は外枠のものなので、 JNIEXPORT の関数は外枠側に置き、
// ここは JNI 型を受ける素の関数だけを出す。
// doc/specification/accessibility.md
//---------------------------------------------------------------------------
#ifndef A11yAndroidH
#define A11yAndroidH

#if defined(__ANDROID__) && defined(KRKRZ_HAS_A11Y)

namespace cycfi::elements::a11y { class accesskit_host; }

// ElementsDialogManager が OS への口を開いた / 閉じたときに呼ぶ (メインスレッド)。
// 閉じるときは host を壊す前に nullptr を渡す (UI スレッドの呼び出しが終わるのを待つ)。
void TVPA11yAndroidSetHost(cycfi::elements::a11y::accesskit_host* host);

#endif
#endif
