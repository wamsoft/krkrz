# ブラウザ表示 (リモート画面・音声) の設計メモ

**状態: 検討段階 (未着手)。** 2026-10-27 に実現性を検討した結果をまとめたもの。

デスクトップ版 (Windows / macOS / Linux) の本体は普通にネイティブで動かしたまま、
本体が Web サーバになり、ブラウザで接続するとそこにゲーム画面が出て音が鳴り、
ブラウザ側の操作が本体へ届く、という形態を作れるかの検討。

全部を wasm で動かす外枠 krkrz_web とは別物。こちらはスクリプト・プラグイン・
ファイルアクセスは全部ネイティブ側で動き、ブラウザは **表示・発音・入力の端末** になる。

想定用途:

- LAN 内のタブレット / 別 PC からの遊び・確認 (リモートプレイ)
- ウィンドウを出さない実行 (サーバ上での自動テスト・クラウド配信)
- 開発中の観戦・共有 (本体ウィンドウとブラウザに同時に出すミラー)

関連: [ScreenTransfer.md](ScreenTransfer.md) (画面転送の経路) /
[REPL.md](REPL.md) (`WebServer` クラス・`-replweb`) /
[PlatformPorting.md](PlatformPorting.md) (音声差し替え口 `KRKRZ_AUDIO_PLATFORM_OVERRIDE` など)

---

## 1. 結論

- **作れる。** 必要な土台 (最終画面の読み戻し・ミックス済み音声の出口・入力注入・HTTP サーバ) は本体に揃っている。
- 画面は **「最終画面を読み戻して差分を送る」方式を本線** にする。
  DrawDevice を新設してレイヤ合成結果だけを送る方式は、GL / GPU 系の描画が映らないため、
  GPU 不要の軽量版として後から足す選択肢に留める (§3)。
- 音は **全ミックス結果を 1 本のストリームで送る**。サウンドごとにブラウザで鳴らし直す方式は採らない (§4)。
- SDL3 と別の専用バリアントは当面作らない。画面と音の **受け口 (sink) をインタフェースとして切り出し**、
  ウィンドウを出さない動作は SDL3 の offscreen ドライバ等で実現する (§6)。

---

## 2. 既存の土台

| 要素 | 既にあるもの | 場所 |
|---|---|---|
| 音声のミックス | 全サウンドは miniaudio の `ma_engine` 1 本でミックスされる。SDL3 版はデバイス I/O を持たず、SDL のコールバックから `ReadMiniAudioPcmFrames()` で最終 PCM を吸い上げている。**ここが全合成結果の唯一の出口** | `common/sound/AudioStream.cpp` / `sdl3/sound/audio.cpp` |
| 最終画面の読み戻し | `Agent.captureScreen` のために、各 DrawDevice が present 直前に overlay 込みの実画面を読み戻せる (GL = `glReadPixels`、SDL renderer = `SDL_RenderReadPixels`、D3D11 = `CopyResource` → `Map`、SDL_GPU = `SDL_DownloadFromGPUTexture`) | `common/visual/ScreenCapture.h` と各 DrawDevice |
| レイヤ合成の差分 | `tTVPDrawDevice::NotifyBitmapCompleted` で、変化した矩形ごとに CPU 上の合成結果を受け取れる。DrawDevice は「CPU 側に合成結果の永続シャドウを持ち、変化矩形だけ送る」作り | `common/visual/DrawDevice.h` / `BitmapDrawDevice.*` |
| 入力注入 | Agent の入力注入口 `TVPAgentInject*` (マウス移動・ボタン・ホイール・キー) が SDL3 / WINVER 両方で実装済み | `common/environ/AgentControlIntf.cpp` / `*/environ/AgentInput.cpp` |
| HTTP サーバ | 自前ソケット実装 (accept スレッド + 接続ごとのスレッド、HTTP + SSE)。`WebServer` クラスで TJS から経路を足せる | `common/utils/ReplWebServer.cpp` |
| 画像圧縮 | libjpeg-turbo / libpng / opus が vcpkg 依存に既にある | `vcpkg.json` |

---

## 3. 画面

### 3.1 方式の比較

| 方式 | 中身 | 長所 | 短所 | 判断 |
|---|---|---|---|---|
| **A. 最終画面を送る** | present 直前に読み戻した画面をタイルに切り、前フレームと比べて変化したタイルだけ圧縮して送る | 描画系に依存しない。GL Canvas・GLES 系プラグイン・Elements overlay・overlay 動画も含めて全部映る | 毎フレームの読み戻しと比較・圧縮の CPU コスト (720p なら問題ない見込み、要計測) | **本線** |
| B. レイヤ差分 DrawDevice | `tTVPDrawDevice` 派生の DrawDevice を作り、`NotifyBitmapCompleted` の矩形をそのまま送る | GPU が不要。差分が正確で軽い。多数インスタンスを並べるサーバ用途向き | GL Canvas / GPU 系プラグイン / Elements overlay / overlay 動画など、GPU 上で描くものが映らない | 軽量版として後から |
| C. 描画コマンド転送 | GL コマンドを送ってブラウザの WebGL で再生する | 帯域が小さい場合がある | 遅延・状態同期・シェーダ互換・テクスチャ転送の扱いが重く、割に合わない | 採らない |

### 3.2 方式 A の流れ

1. DrawDevice の present 直前 (`Show()`) に、キャプチャ要求の有無にかかわらず
   **フレーム受け口 (sink) が登録されていれば** 読み戻す。キャプチャ用の読み戻し処理を共通化して流用する。
2. 64×64 程度のタイル単位で前フレームと比較し、変化したタイルだけを圧縮する。
   方式 B 相当の変化矩形情報が取れる経路ではそれを比較範囲の絞り込みに使う。
3. 圧縮したタイルをフレーム番号・本体時刻付きで送る。

読み戻しは GPU の同期待ちを生むので、GL なら PBO、D3D11 ならステージングテクスチャを
2〜3 枚回して 1 フレーム遅れで読む形にする (§8 で計測)。

### 3.3 圧縮

段階的に進める。

1. **タイル単位の静止画圧縮**: 手持ちの libjpeg-turbo / libpng を使い、ブラウザ側は
   `createImageBitmap` で復号して canvas に描く。画面が止まっている時間が長く、
   文字の鮮明さが大事な作品 (ADV 等) にはこれで足りる。文字の多い領域は可逆 (PNG) を優先する。
2. **映像コーデックへの切り替え**: 動画再生や Canvas のアニメーションで変化面積が大きいフレームが
   続くときだけ、H.264 等の映像ストリームに切り替える。符号化は
   Media Foundation (Windows) / VideoToolbox (macOS) / openh264 等 (Linux)、
   復号はブラウザの WebCodecs `VideoDecoder`。静止に戻ったら可逆タイルで画質を回復させる。

### 3.4 複数ウィンドウ

`Window` が複数ある作品では、ウィンドウごとに別ストリームにして、ブラウザ側は
主ウィンドウを全面に、ほかは重ねて出す (位置・大きさも送る)。最初の段階は主ウィンドウのみでよい。

---

## 4. 音

### 4.1 全ミックスをストリームで送る

`WaveSoundBuffer` を 1 本ずつブラウザの WebAudio で鳴らし直す方式は採らない。
フィルタ・PhaseVocoder・ループ管理 (`WaveLoopManager`)・3D 定位・音量カーブを
ブラウザ側で全部作り直すことになり、ネイティブとの一致も保てない。

代わりに `ma_engine` のミックス済み PCM をそのまま送る。

- **取り出し位置**: `ReadMiniAudioPcmFrames()` を呼ぶ箇所。
  - ミラー動作: SDL のコールバックで読んだ PCM を、ローカル出力と同時にリングバッファへ複写する (tap)。
  - ウィンドウを出さない動作: SDL の音声デバイスを開かず、自前のスレッドが実時間 48kHz の刻みで
    `ReadMiniAudioPcmFrames()` を呼ぶ (仮想デバイス)。
  - WINVER 版も `AudioStream.cpp` の miniaudio を通るが、出力デバイスは SDL ではなく miniaudio 自身が持つ構成と見られる (要確認)。その場合も同様に、tap を足すか、デバイス無し構成 + 自前の刻みにする。
- **形式**: LAN なら s16 ステレオの生 PCM (48kHz で約 1.5Mbps)。インターネット越しなら opus (20ms 単位)。
  チャンネル数はブラウザ向けにステレオへダウンミックスする (ネイティブ側はエンドポイント追従で 5.1 等になりうる)。
- **ブラウザ側**: AudioWorklet + ジッタバッファ。バッファ残量を見て、ごく小さく間引き / 補間して
  送り手と受け手のクロック差を吸収する。
- **遅延の目標**: 60〜120ms。
- **音と映像の同期**: 音声の塊と画面フレームの両方に本体時刻を付け、ブラウザ側で音声の再生位置を基準に画面を出す。
- リップシンク用の `getSoundLevel` 等は本体側で完結しているので影響しない。

### 4.2 ブラウザの制約

- 自動再生の規制で、利用者の操作があるまで `AudioContext` を開始できない。
  接続直後に「クリックで開始」の画面を出す。

---

## 5. 入力と付随情報

### 5.1 ブラウザ → 本体

WebSocket で送り、`TVPAgentInject*` へ流す。

| 入力 | 扱い |
|---|---|
| マウス / ホイール | ブラウザの canvas 座標 → 本体の内部 (inner) 座標へ変換して注入 |
| キー | `KeyboardEvent.code` → VK コード (`tvpinputdefs.h`) の対応表で変換。修飾キーは shift フラグへ |
| 文字入力 / IME | `compositionend` の確定文字列を `OnKeyPress` 相当の文字入力として渡す。変換中の表示はブラウザ側 |
| タッチ | タッチイベントを `OnTouchDown` / `Move` / `Up` へ。ピンチ・回転は後回し |
| ゲームパッド | ブラウザの Gamepad API → `tTVPPadManager` (後の段階) |

ローカルのマウスと混ざらないように、ブラウザ操作中は `Agent.ignoreRealMouse` 相当で実マウスを捨てる選択肢を持つ。

### 5.2 本体 → ブラウザ

| 情報 | 出どころ | ブラウザ側 |
|---|---|---|
| マウスカーソルの形 | `SetMouseCursor` | CSS の `cursor` |
| IME の候補位置 | `SetAttentionPoint` | 入力用の不可視要素をその位置へ移す |
| ヒント文字列 | `SetHintText` | ツールチップ |
| 画面サイズ・ウィンドウ構成 | inner サイズ / `Window` の増減 | canvas の大きさ・縦横比 |
| 終了 | 本体の終了 | 切断表示 |

---

## 6. 動作モード

| モード | 内容 | 必要なもの |
|---|---|---|
| **ミラー** | 通常のウィンドウを出したまま、ブラウザにも映す。音もローカルとブラウザの両方 | フレーム sink と音声 tap のみ。最小の改造で始められる |
| **ヘッドレス** | ウィンドウを出さず、ブラウザだけで動く | 描画: SDL3 の offscreen ドライバ (EGL) で GL を生かす。WINVER なら非表示ウィンドウ + D3D11 (WARP も可)。音声: デバイス無し + 自前の刻み (§4.1)。vsync が無くなるので描画周期はタイマーで作る |
| 専用バリアント | SDL を一切使わず API だけで動く | Application・イベントループ・フォームを全部自前で書くことになり大がかり |

**専用バリアントは当面作らない。** ヘッドレスで必要なことはほぼ満たせるため。
その代わり、画面と音の受け口を次のようなインタフェースとして切り出し、本体の描画系・音声系からは
これだけを呼ぶようにしておく。SDL 依存を本当に外したくなった時点で、
`KRKRZ_APP_PLATFORM_OVERRIDE` で機種専用 Application を差し込む形 ([PlatformPorting.md](PlatformPorting.md)) で作る。

```cpp
// 案。名前・形は未定
struct iTVPFrameSink {
    // present 直前の最終画面 (ARGB8888)。dirty は分かる経路だけ渡す (無ければ全面)
    virtual void OnFrame(int windowId, const void* pixels, int w, int h, int pitch,
                         const tTVPRect* dirty, int dirtyCount, tjs_uint64 timeUs) = 0;
};
struct iTVPAudioSink {
    // ミックス済み PCM (float32 インターリーブ)
    virtual void OnAudio(const float* frames, int frameCount, int channels, int rate,
                         tjs_uint64 timeUs) = 0;
};
```

SDL3 の offscreen ドライバで GL コンテキストが作れるかは **未確認**。最初に試す。

---

## 7. 通信

- 既存の `ReplWebServer` に **WebSocket へのアップグレード** を足す (ハンドシェイクの SHA-1 / Base64 とフレーム処理で 300 行程度の見込み)。
  `/remote` で画面・音声・入力をバイナリのメッセージとして流す。HTML / JS は `serveStatic` と同じ仕組みで配る。
- WebRTC はインターネット越しの低遅延が必要になってからでよい。
- **接続の扱い**: 操作できるのは 1 接続だけ、ほかは観戦 (受信のみ)。
- **公開範囲**: 既定は 127.0.0.1 のみ。LAN に開くとき (`0.0.0.0`) はトークンを必須にする。

### 7.1 secure context の制約 (重要)

AudioWorklet・WebCodecs・Gamepad API は **secure context (https か localhost) でしか使えない**。
`http://192.168.x.x` で LAN の別機から開くと、音と映像コーデックが使えない。
どちらかの手当てが必要:

- 本体側で TLS を張る (自己署名証明書。mbedTLS 等を足す)
- 非 secure context 用の代替経路を持つ (音は `AudioBufferSourceNode` を時刻指定で並べる、画面は静止画タイルのみ)

---

## 8. 課題とリスク

| 課題 | 内容 |
|---|---|
| 読み戻しのコスト | GPU 同期待ち。PBO / ステージングを回して 1 フレーム遅れで読む。`System.renderStats` と同じ流儀で計測口を足す |
| OS ネイティブのダイアログ | ファイル選択・メッセージボックスなどは本体側の画面に出てブラウザから操作できない。Elements 版の代替が必要 |
| 全画面・ウィンドウ操作の API | ヘッドレスでは全画面化・ウィンドウサイズ変更・位置指定を無視するか、仮の値を返す |
| 独自ウィンドウを持つプラグイン | 本体の描画に乗らない別ウィンドウを出すものは映らない |
| 遅延 | 画面圧縮 + 転送 + 復号で、ローカル比 1〜3 フレーム程度の遅延は避けられない。アクション性の高い作品には不向き |
| セキュリティ | 入力注入口を外部に開くことになる。既定 localhost + トークン + 観戦は受信のみ |

---

## 9. 段階案

| 段階 | 内容 | 規模の目安 |
|---|---|---|
| 1 | ミラー + WebSocket + 変化時に全画面 JPEG + マウス・キー入力 | 1〜2k 行 (MVP) |
| 2 | タイル差分 + 可逆圧縮、生 PCM の音声ストリーム、カーソル形状・IME | |
| 3 | ヘッドレス (offscreen ドライバの確認、音声の刻みの自前化、描画周期のタイマー化) | |
| 4 | 映像コーデックへの切り替え、opus、TLS、ゲームパッド、複数ウィンドウ | |
| 別枠 | レイヤ差分専用 DrawDevice (方式 B、GPU 不要の軽量版) | |

---

## 10. 既存機能との関係

- **krkrz_web**: 本体ごと wasm で動かす。配布向け。こちらはネイティブ実行のまま表示だけをブラウザへ出す。
- **`WebServer` / `-replweb` / krkrz-webui**: ツール UI (REPL・監視式・パネル) 用。同じサーバに同居でき、
  ブラウザ表示の画面の隣に REPL や監視式のパネルを並べる構成も取れる。
- **Agent (`captureScreen` / 入力注入)**: 読み戻しと入力注入の実装を共有する。
  エージェントが画面ストリームを受けて操作する用途にもそのまま使える。
