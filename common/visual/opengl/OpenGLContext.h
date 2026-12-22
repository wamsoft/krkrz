#pragma once

// GL操作用 (for OGLDrawDevice)
class iTVPGLContext {
public:
    virtual int Release() = 0;
    virtual void *NativeWindow() = 0;
    virtual void GetSurfaceSize(int *width, int *height) = 0;
    virtual void MakeCurrent() = 0;
    virtual void Swap() = 0;
	virtual void SetWaitVSync( bool b ) = 0;

    // nativeWindow 用の GL コンテキストを取得する。
    // separateShared=false (既定): 画面描画デバイス用。ウィンドウの主コンテキストを返す。
    // separateShared=true: オフスクリーン合成 (GLCompositor) 用。画面デバイスと
    //   FBO/GL ステートを競合させないよう専用コンテキストを生成する。現在のコンテキストが
    //   あればそれと共有グループにして (テクスチャ/シェーダ等は共有・FBO/VAO は独立)、
    //   呼び出し側が Release() で破棄する。WINVER (画面 D3D11) では主コンテキストが
    //   そもそも GL 画面と競合しないためこのフラグは無視される。
    static iTVPGLContext *GetContext(void *nativeWindow, bool separateShared = false);
};

// GL の資源 (テクスチャ・シェーダなど) を共有する範囲の番号。カレントのコンテキストが
// 属するものを返す。コンテキストを作り直すと新しい番号になり、前の番号は二度と使わない。
// 資源をプロセスで 1 つだけ持つ側は、番号が変わったら作り直すこと
unsigned int TVPGLGetShareGroup();
unsigned int TVPGLNewShareGroup();              // 新しい番号を取る (カレントは変えない)
void TVPGLSetShareGroup(unsigned int group);    // コンテキストの実装がカレントを変えたときに呼ぶ

// gles初期化用
void InitGLES();
