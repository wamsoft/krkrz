//---------------------------------------------------------------------------
// 読み上げ (TalkBack): Android の View と Elements の accesskit_host の橋渡し
// (A11yAndroid.h を参照)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"
#include "A11yAndroid.h"

#if defined(__ANDROID__) && defined(KRKRZ_HAS_A11Y)

#include <elements/a11y/accesskit_host.hpp>
#include <SDL3/SDL.h>
#include <jni.h>
#include <mutex>

namespace
{
	// host は メインスレッドが作って壊し、 UI スレッドが使う。 呼び出し中は
	// g_mtx を握り、 壊す側は SetHost(nullptr) で終わるのを待つ。 再帰可:
	// AccessKit がイベントを出すと、 Android はその場 (同じ UI スレッド) で
	// View の node provider を呼び返してくる (= ここへ入り直す)。
	std::recursive_mutex g_mtx;
	cycfi::elements::a11y::accesskit_host* g_host = nullptr;

	// 外枠の Java 側 (TVPA11yAndroidRegister で登録)。 static void requestUpdate()
	// で UI スレッドへ TVPA11yAndroidUpdate を回してもらう。 SDL のスレッドからは
	// アプリのクラスを FindClass できないので、 UI スレッドで受け取って覚える。
	jclass g_bridge = nullptr;
	jmethodID g_request_update = nullptr;

	void RequestUpdate()
	{
		if (!g_bridge || !g_request_update) return;
		JNIEnv* env = (JNIEnv*)SDL_GetAndroidJNIEnv();
		if (!env) return;
		env->CallStaticVoidMethod(g_bridge, g_request_update);
		if (env->ExceptionCheck()) env->ExceptionClear();
	}
}

void TVPA11yAndroidSetHost(cycfi::elements::a11y::accesskit_host* host)
{
	std::lock_guard<std::recursive_mutex> lock(g_mtx);
	g_host = host;
	if (host) host->android_on_update_request(&RequestUpdate);
}

// ---- 外枠の JNI から呼ぶ口 (UI スレッド) ----
#define TVP_A11Y_EXPORT extern "C" __attribute__((visibility("default")))

TVP_A11Y_EXPORT void TVPA11yAndroidRegister(JNIEnv* env, jclass bridge)
{
	if (g_bridge) return;
	jmethodID m = env->GetStaticMethodID(bridge, "requestUpdate", "()V");
	if (!m) { env->ExceptionClear(); return; }
	g_bridge = (jclass)env->NewGlobalRef(bridge);
	g_request_update = m;
}

TVP_A11Y_EXPORT jobject TVPA11yAndroidCreateNodeInfo(JNIEnv* env, jobject host, jint virtualViewId)
{
	std::lock_guard<std::recursive_mutex> lock(g_mtx);
	return g_host ? g_host->android_create_node_info(env, host, virtualViewId) : nullptr;
}

TVP_A11Y_EXPORT jobject TVPA11yAndroidFindFocus(JNIEnv* env, jobject host, jint focusType)
{
	std::lock_guard<std::recursive_mutex> lock(g_mtx);
	return g_host ? g_host->android_find_focus(env, host, focusType) : nullptr;
}

TVP_A11Y_EXPORT jboolean TVPA11yAndroidPerformAction(JNIEnv* env, jobject host,
	jint virtualViewId, jint action, jobject arguments)
{
	std::lock_guard<std::recursive_mutex> lock(g_mtx);
	return g_host && g_host->android_perform_action(env, host, virtualViewId, action, arguments)
		? JNI_TRUE : JNI_FALSE;
}

TVP_A11Y_EXPORT jboolean TVPA11yAndroidOnHover(JNIEnv* env, jobject host, jint action, jfloat x, jfloat y)
{
	std::lock_guard<std::recursive_mutex> lock(g_mtx);
	return g_host && g_host->android_on_hover(env, host, action, x, y) ? JNI_TRUE : JNI_FALSE;
}

TVP_A11Y_EXPORT void TVPA11yAndroidUpdate(JNIEnv* env, jobject host)
{
	std::lock_guard<std::recursive_mutex> lock(g_mtx);
	if (g_host) g_host->android_update(env, host);
}

TVP_A11Y_EXPORT void TVPA11yAndroidSetEnabled(jboolean enabled)
{
	std::lock_guard<std::recursive_mutex> lock(g_mtx);
	if (g_host) g_host->android_set_enabled(enabled == JNI_TRUE);
}

#endif
