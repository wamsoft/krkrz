demolib — krkrz デモ共通ヘルパ
==============================

各デモ (data dir として起動される 1 フォルダ) から共通で使うヘルパ集。
SSOT はここ (src/core/data/demolib)。umbrella (krkrz_dev) の data/ 直下の
デモや、krkrz_web でステージングされた Web 版デモからも相対パスで参照する。

■ 読み込み方 (各デモの startup.tjs 冒頭に置くブロック)

  // --- demolib 読み込み -----------------------------------------------
  var demolibPath = void;
  {
      // デモの置き場所ごとに demolib の相対位置が違うので順に探す:
      //   ../demolib/                    … core デモ (src/core/data/<demo>)
      //                                    および Web 合成後の core/<demo>
      //   ../core/demolib/               … umbrella デモ (Web 合成後)
      //   ../../src/core/data/demolib/   … umbrella デモ (デスクトップ)
      var cands = ["../demolib/", "../core/demolib/", "../../src/core/data/demolib/"];
      for (var i = 0; i < cands.count; i++) {
          if (Storages.isExistentStorage(cands[i] + "demo_common.tjs")) {
              demolibPath = cands[i];
              break;
          }
      }
  }
  if (demolibPath === void) {
      System.inform("demolib/demo_common.tjs が見つかりません。\n"
                    + "リポジトリ配置のまま実行してください。");
      System.exit(1);
  }
  Scripts.execStorage(demolibPath + "demo_common.tjs");
  // ----------------------------------------------------------------------

■ 提供 API

  demo_common.tjs 冒頭のコメントを参照。概要:
    dm / nf / tryPlugin / hasElements
    DemoWindow (stage / setInfo / enableFps / showPanelJson / showPanelDict /
                onPanelAction / onDemoFrame / onDemoTest)
    DemoPanel  (Elements Dialog が使える環境でのみ定義)

■ 多言語 (I18n)

  demo_common.tjs が同じフォルダの demo_i18n.tjs を自動で読み、global.I18n を
  用意する (読み込みブロックが置く demolibPath を使う)。詳細は demo_i18n.tjs 冒頭。

  - 文字列表は Elements 画面 JSON の "strings" と同じ形:
      I18n.add(%[ "<デモ名>.<キー>" => %[ ja : "…", en : "…" ], ... ]);
    scene.tjs の先頭に書く。demolib 自身の文字列は "common.*"。
  - 描画では I18n.t(id) (書式付きは I18n.t(id, args…) / I18n.t(id, %[name:v]))。
  - シーン見出しは super.DemoScene(I18n.entry("<デモ名>.title")) と表の項目を渡す
    (メニュー等は titleText() で引くので、言語を切り替えると追従する)。
  - パネル辞書は "locale" を書かなければ現在言語の locale が入る。表を
    strings : I18n.panelStrings("<デモ名>.panel.") で渡せば、ウィジェットは
    text_id で同じ表を引ける ("lang" も自動で入る)。
  - 言語の初期値はエンジンの System.uiLanguageCandidates (-language= → OS 言語)。
    DemoShell では F2 で切り替わり、現在シーンは入り直す (onExit → create)。
    自前で描き直すシーンは onLanguageChanged(lang) で true を返す。
  - 言語を増やすときは demo_i18n.tjs の LANG_FALLBACK / LANG_LOCALE に足す。
  - -demotest -language=en で巡回すると、訳の無い id が
    "@demotest:i18n-missing en <id>" で出る。
  - 移行済み: coretest_legacy.tjs (レガシー一括テスト) 以外の全デモ。新しいシーンも表を使って書く。
  - フォント見本・各国語の例文・縦組みの本文など、表示そのものが目的の文字列は訳さない。
  - elements_gallery の定義ソース (pages.tjs) は表示と eval を兼ねるため未訳 (保留)。

■ ゲームパッド

  エンジンはパッド入力を VK_PAD* キーイベントとしてのみ通知する
  (VK_UP 等へは変換しない。doc/Gamepad.md)。DemoShell は padKeyToLogical()
  で 十字/左スティック→矢印、A/START→Enter、B→ESC、LB/RB→PgUp/PgDn に
  正規化してからシーンへ渡すので、メニューも各シーンもパッドで操作できる。
  生の VK_PAD* を観測したいシーンは rawPadKeys = true にする (入力可視化が実例)。

  パネル (showPanelJson / showPanelDict) は withPadNav() が画面 JSON に
  "input": {"arrow_focus_nav": true} を足すので、十字でフォーカスを動かし A で押せる
  (マウスの無い機種向け)。パネルを出したまま方向キー / 十字をシーンで使うときは、
  そのパネルの辞書に input : %[ arrow_focus_nav : false ] を書いて外す (a11y が実例)。
  配置は withContentBase() が "base": "content" を足してゲーム画面基準にする
  (縦横比の違う画面でパネルが黒帯へ出ない)。ウィンドウ全面を基準にしたいパネルは
  辞書に base : "window" を書く。

  重要: デモの描画は必ず DemoWindow.stage (とその子レイヤ) に対して行う。
  primary レイヤへの直接 drawText と primary 直下の ltAlpha レイヤは、
  現行エンジンの既知の描画問題 (グリフ崩れ / 合成異常) を踏む
  (2026-07-20 時点、SDL ビルドで確認。修正されるまでの運用規約)。

■ ヘッドレス自動テスト

  krkrz64.exe <demo_dir> -demotest
  で起動すると DemoWindow は 60 フレーム後に "@demotest:ok" を出力して
  終了する。CI や実機確認の自動化に使う。

  ギャラリー (src/core/data = DemoShell) に -demotest を付けると、全シーンを
  40 フレームずつ巡回し、シーンごとに onDemoTest() の出力と
  "@demotest:scene N/M <シーン名>" を出し、最後に "@demotest:ok" で終了する。

  ● 全シーンの表示確認 (-demotestcap)

    krkrz64.exe <ABS>/src/core/data -demotest -demotestcap=<保存先dir>

    巡回中、各シーンの画面 (Elements overlay 込み) を
    <保存先dir>/scene01.png 〜 sceneNN.png に保存する (番号 = シーン順、
    01 はメニュー)。ログには "@demotest:cap <path> <シーン名>" が出るので、
    番号とシーン名の対応はそこで分かる。-demotestcap だけ指定しても
    巡回は始まる (-demotest は省略可)。

    - <dir> は絶対パスで渡す。無ければ自動で作られる
    - 保存は System.captureScreen (REPL 有効ビルドのみ)。MASTER 等で
      使えないときは "@demotest:cap unavailable" を出して撮影を省く
      (巡回させたいときは -demotest も付けておく)
    - 画面は実際に描画されるので、ウィンドウが出せる環境で実行する
      (Linux で端末/エージェントから起動するなら WAYLAND_DISPLAY / DISPLAY を設定)
    - 乱数・アニメーションを使うシーン (画像処理、パーティクル、FPS 表示等)
      は撮るたびに内容が変わる。前回との単純な画素比較では差分が出る
    - 1 シーンにつき 1 枚 (最初のページ) だけ。複数ページあるシーンの
      残りのページは REPL (-replfile) から demoShell.switchTo(n)
      (0 = メニュー) と Agent.keyPress(VK_RIGHT) で送り、
      System.captureScreen(path) で撮る

■ 注意

  - このフォルダを編集したら、依存する全デモ (core / umbrella) の動作を
    確認すること。互換を壊す変更は DEMOLIB_VERSION を上げる。
  - Elements (Dialog) が無いビルド (KRKRZ_USE_ELEMENTS=OFF) でも読み込み自体は
    成功するように保つこと (DemoPanel は条件付き定義)。WINVER でも Dialog は使える。
