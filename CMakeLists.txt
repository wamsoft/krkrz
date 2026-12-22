cmake_minimum_required(VERSION 3.20)

# UTF-8 source
add_compile_options("$<$<AND:$<C_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:C,CXX>>:/utf-8>")
add_compile_options("$<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:CXX>>:/Zc:__cplusplus>")
# ignore warnings
add_compile_options("$<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:C,CXX>>:/wd4819>")
add_compile_definitions("$<$<AND:$<CXX_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:C,CXX>>:_CRT_SECURE_NO_WARNINGS>")
# force output PDB
add_link_options("$<$<AND:$<C_COMPILER_ID:MSVC>,$<COMPILE_LANGUAGE:C,CXX>>:/DEBUG>")


set(PROJECT_NAME krkrz)
set(PROJECT_VERSION 2.7.0)

# ----------------------------------------------------
# vcpkg マニフェスト統合
#
# トップの vcpkg.json を BASE として、サブモジュール側 (movie-player や
# libplugin など) の vcpkg.json をマージしたものを ${CMAKE_BINARY_DIR}/vcpkg.json
# に書き出し、VCPKG_MANIFEST_DIR を build dir に向ける。トップの vcpkg.json
# 自体は触らない (commit 済みファイルのまま)。
#
# 追加で取り込みたいフォルダがあれば -DKRKRZ_VCPKG_EXTRA_MANIFESTS="dir1;dir2"
# で指定する。各フォルダ直下の vcpkg.json が拾われる。
# ----------------------------------------------------
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/MergeVcpkgManifest.cmake)
# MSVC の /showIncludes を英語に固定 (project() より前に include する。詳細はファイル先頭)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/MsvcEnglishOutput.cmake)

set(KRKRZ_VCPKG_EXTRA_MANIFESTS "" CACHE STRING
    "Additional directories whose vcpkg.json should be merged into the build manifest")

# movie-player (VideoOverlay 実装) を組み込むか。OFF にすると external/movie-player
# を一切参照せず (manifest マージ対象からも外れる)、TVPCreateMoviePlayer は
# generic/app/movie_null.cpp のスタブになる。wasm など動画非対応環境向け。
# pre-project のマージ判定で使うためここで定義する。
option(KRKRZ_USE_MOVIE "build video overlay support via external/movie-player" ON)

# glyphware (統一フォントエンジン: FreeType + HarfBuzz + SheenBidi) を組み込むか。
option(KRKRZ_USE_GLYPHWARE "build the glyphware font engine (external/glyphware)" ON)

set(_KRKRZ_VCPKG_SUBDIRS "")
if(KRKRZ_USE_MOVIE)
    list(APPEND _KRKRZ_VCPKG_SUBDIRS "${CMAKE_CURRENT_SOURCE_DIR}/external/movie-player")
endif()
# glyphware は harfbuzz を必要とするが、umbrella (krkrz_dev) では
# cmake/CommonExternals.cmake が harfbuzz を FetchContent で一括提供し、各
# プラグインと ABI を揃える。そのため harfbuzz ターゲットが既にある場合は
# vcpkg マニフェストに glyphware/vcpkg.json を足さない (= 全体で harfbuzz を
# vcpkg 導入しない)。src/core / glyphware 単体ビルド時のみ vcpkg から取り込む。
if(KRKRZ_USE_GLYPHWARE AND NOT TARGET harfbuzz)
    list(APPEND _KRKRZ_VCPKG_SUBDIRS "${CMAKE_CURRENT_SOURCE_DIR}/external/glyphware")
endif()
if(KRKRZ_VCPKG_EXTRA_MANIFESTS)
    list(APPEND _KRKRZ_VCPKG_SUBDIRS ${KRKRZ_VCPKG_EXTRA_MANIFESTS})
endif()

# TVP_PLUGINS × TVP_PLUGIN_FOLDERS を pre-project でも解決して、各プラグイン
# 直下の vcpkg.json を統合対象に含める。本体側 foreach(PLUGIN ${TVP_PLUGINS})
# と同じ検索順 (フォルダリストの先頭で一致したものを採用)。
# TVP_PLUGINS / TVP_PLUGIN_FOLDERS は -D もしくは初期 CACHE で渡しておく
# 必要がある (project() 後に win32/custom.cmake 等で設定したものは
# pre-project マージには間に合わない)。
foreach(_plugin IN LISTS TVP_PLUGINS)
    foreach(_folder IN LISTS TVP_PLUGIN_FOLDERS)
        if(EXISTS "${_folder}/${_plugin}")
            list(APPEND _KRKRZ_VCPKG_SUBDIRS "${_folder}/${_plugin}")
            break()
        endif()
    endforeach()
endforeach()

krkrz_merge_vcpkg_manifest(
    BASE    "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json"
    OUTPUT  "${CMAKE_BINARY_DIR}/vcpkg.json"
    SUBDIRS ${_KRKRZ_VCPKG_SUBDIRS}
    # movie-player の glew/glfw3 はサンプル用で krkrz のビルドには不要
    EXCLUDE
        "movie-player:glew"
        "movie-player:glfw3"
)
set(VCPKG_MANIFEST_DIR "${CMAKE_BINARY_DIR}" CACHE PATH
    "vcpkg manifest directory (merged manifest written by krkrz_merge_vcpkg_manifest)" FORCE)

project(${PROJECT_NAME} VERSION ${PROJECT_VERSION})
krkrz_msvc_english_output()

# Linux (gcc): 例外の巻き戻し処理 (libgcc の unwinder) を共有の libgcc_s.so.1 に一本化する。
# 基準環境の gcc (sniper SDK の gcc-14) は libstdc++ / libgcc を既定で静的リンクするので、
# exe と各プラグインがそれぞれ unwinder の複製を持つ。 プラグインの中で投げられた例外
# (本体の TVPThrowExceptionMessage がプラグインのフレームを越えて戻る場合も含む) では、
# exe の unwinder がプラグインの personality を呼び、 それがプラグイン側の複製の
# _Unwind_SetGR で exe 側のコンテキストを触って abort していた。
# libgcc_s.so.1 はどの glibc 環境 (Steam ランタイム含む) にもあり、 libstdc++ は静的のまま
# なので GLIBCXX への依存は増えない。 プラグインにも同じ指定が要る (tp_stub/krkrz.cmake)。
# この gcc は -shared-libgcc を無視する (libgcc を常に静的に使う specs) ので、
# libgcc_s.so.1 を直接リンクして _Unwind_* をそちらから解決させる (libgcc.a の複製は
# 未解決のものが無くなるので取り込まれない)。
if (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
	add_link_options("SHELL:-Wl,--push-state,--no-as-needed -l:libgcc_s.so.1 -Wl,--pop-state")
endif()

option(MASTER "build master version" OFF)

option(KRKRZ_USE_SJIS "use sjis" OFF)
option(KRKRZ_USE_OPENGL "use opengl" ON)
# Canvas 系クラス (Canvas / Texture / Offscreen / ShaderProgram / VertexBuffer /
# VertexBinder) を SDL_GPU で実装する。OpenGL 版とは排他、SDL ビルドのみ。
# シェーダーは事前変換 (kzgpu の tools/gpushaderc.py)。設計は doc/CanvasGPU.md。
option(KRKRZ_CANVAS_GPU "Canvas classes on SDL_GPU (exclusive with KRKRZ_USE_OPENGL)" OFF)
if (KRKRZ_CANVAS_GPU AND KRKRZ_USE_OPENGL)
	message(FATAL_ERROR "KRKRZ_CANVAS_GPU and KRKRZ_USE_OPENGL cannot be enabled together")
endif()
# SDL_GPU 共通部 kzgpu (デバイス抽象・シェーダーパック・組み込みシェーダー・gpushaderc.py・
# 2D メッシュ・プラグイン向けの純 C 関数表)。吉里吉里Z の GPU モードから切り出したもので、
# ほかの SDL_GPU 系エンジンと共有する。GPU モードのときだけ要る。
# 既定は submodule external/kzgpu (wamsoft/kzgpu)。手元の checkout を使うなら KRKRZ_KZGPU_DIR で指す。
set(KRKRZ_KZGPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/kzgpu" CACHE PATH "kzgpu (SDL_GPU common library) source folder")
if (KRKRZ_CANVAS_GPU AND NOT EXISTS "${KRKRZ_KZGPU_DIR}/include/kzgpu/GpuDevice.h")
	message(FATAL_ERROR "KRKRZ_CANVAS_GPU needs kzgpu: not found at ${KRKRZ_KZGPU_DIR} (run \"git submodule update --init external/kzgpu\" or set KRKRZ_KZGPU_DIR)")
endif()
# wasm: リソースを wasm 本体へ埋め込む (ON) か、外部 (MEMFS /resource へ preload
# し file://./resource/ で読む, OFF) か。OFF だと wasm がリソース非依存になり
# 共有バイナリ化できる。案件別 charset は preload する config.cf で切替 (krkrz_web 側)。
option(KRKRZ_EMSCRIPTEN_EMBED_RESOURCE "embed resource into wasm (OFF=external MEMFS /resource via preload)" OFF)
set(KRKRZ_VARIANT "SDL" CACHE STRING "Build variant: SDL (default), WIN (Windows native), LIB (static library)")
option(KRKRZ_BUILD_TESTS "build SIMD parity tests" ON)

# Elements (汎用ダイアログ機構) を組み込むかどうか。
# OFF にすると external/elements を add_subdirectory せず (cycfi::elements と
# elements_modal が要らなくなる)、 common/visual/elements/* と各描画デバイスの
# DialogRenderer が build から外れる。 KRKRZ_HAS_ELEMENTS マクロが立たないので、
# ダイアログの overlay / 入力転送 / `ElementsDialog` クラスは #ifdef で外れる。
# 設定画面 (-userconf) は Elements を使わないので影響しない (KRKRZ_USERCONF)。
option(KRKRZ_USE_ELEMENTS "embed Elements dialog UI (cycfi::elements + elements_modal)" ON)

# picojson の INT64 サポートを exe 全体で統一する。
# picojson はヘッダオンリーで value のメソッドが inline (COMDAT) 統合されるため、
# TU ごとに PICOJSON_USE_INT64 の有無が混在すると ODR 違反になる。 INT64 の有無で
# 型 enum の値が 1 ずれる (object=5↔6 等) ので、 リンカがどちらの実装を採用するか
# (= リンク順) 次第で get<>()/to_str() が type mismatch assert
# (throw runtime_error) を起こす。 従来は tjsDebuggerCore.h / DAPServer.h /
# FontSystem.cpp だけが TU ローカルに define しており、 家庭用機リンクで実際に発火した。
# ディレクトリスコープで定義して elements_modal (add_subdirectory) 含む全 TU に適用する。
add_compile_definitions(PICOJSON_USE_INT64)

# デスクトップ判定 (Win/Mac/Linux)
# Android/iOS/Emscripten はデスクトップ機能を無効化
# WIN32 が真でもデスクトップではない機種向けに、 外枠が先に KRKRZ_DESKTOP を
# 決めておけばそれに従う
if(DEFINED KRKRZ_DESKTOP)
	# 外枠指定のまま
elseif(ANDROID OR EMSCRIPTEN OR CMAKE_SYSTEM_NAME MATCHES "^(iOS|tvOS|visionOS|watchOS)$")
	# iOS なども UNIX が真になるので、 デスクトップの判定より先に除く
	set(KRKRZ_DESKTOP OFF)
elseif(WIN32 OR UNIX)
	set(KRKRZ_DESKTOP ON)
else()
	set(KRKRZ_DESKTOP OFF)
endif()

# デスクトップ判定はソース側でも使う ( 設定ファイル .cf/.cfu の探索規約を
# WINVER と揃えるかどうかの分岐。 generic/base/SysInitImpl.cpp )
if(KRKRZ_DESKTOP)
	add_compile_definitions(KRKRZ_DESKTOP=1)
endif()

# エンジン設定 (-userconf) とバージョン情報 (-about) の画面を本体の窓に出す
# (PocketJS。external/kzpocket。doc/UserConfig.md)。glyphware が要る。
# デスクトップで既定 ON。量産 (MASTER) ビルドでも入れる (エンドユーザーが使う機能のため)。
# PocketJS の C SDK は kzpocket が用意する (bun と cargo があれば作り、無ければ作成済みを取る。KZPOCKET_SDK_SOURCE)。
# OFF か、submodule が無いときは、-userconf は無し、-about は簡易版 (WINVER = Win32 のダイアログ、SDL = 標準エラー出力)。
option(KRKRZ_USERCONF "show the -userconf / -about screens (PocketJS via kzpocket)" ${KRKRZ_DESKTOP})

# REPL はデスクトップでのみデフォルト有効
option(KRKRZ_REPL "enable interactive TJS REPL (requires icline)" ${KRKRZ_DESKTOP})
# 端末制御 (raw mode / termios / Win32 console API) を持たない環境向けに
# icline を切り、fgets ベースの簡易行入力に切り替えるオプション。
# 端末制御を持たない一部プラットフォームで有効にする想定。デフォルト ON (= icline を使う)。
option(KRKRZ_REPL_LINE_EDIT "use icline (line editing/history/color) for REPL" ON)
# ブラウザ REPL ビューワー (-replweb=<port> で HTTP+SSE サーバを立て、
# ブラウザから 上=ログ / 下=入力 で操作。端末非依存で選択/コピペ/スクロール可)。
# console REPL (KRKRZ_REPL) とは独立に有効化できる。端末 (標準入出力) を持たない
# 一部プラットフォームでは console REPL 無しで これ だけを有効にして使う。
option(KRKRZ_REPL_WEB "enable browser REPL viewer (HTTP+SSE, -replweb=<port>)" ${KRKRZ_REPL})
# 既定バインドアドレスを 0.0.0.0 (全インタフェース) にする。本体にローカル
# ブラウザが無く開発PCから LAN 越しに繋ぐ、端末を持たない一部プラットフォーム向け。
# OFF なら既定 127.0.0.1 (ローカル専用、デスクトップの安全側)。
option(KRKRZ_REPL_WEB_BIND_ANY "default -replweb bind address to 0.0.0.0 (for platforms without a local browser)" OFF)
# ファイル監視コマンドチャネル (-replfile=<dir>) と、その応答口を使う file-based
# modal (confirm / inputString / ファイル選択 を REPL 経由で応答)。ローカル
# ファイルシステムを使うデスクトップのエージェント駆動向け機能で、console REPL /
# web REPL とは独立。web REPL の modal はブラウザ側 + web I/F 側の別実装が必要で
# あり (未実装)、この file-based 実装とは無関係。既定は console REPL に追従。
option(KRKRZ_REPL_FILE "enable file command channel + file-based modal (-replfile, desktop agent driving)" ${KRKRZ_REPL})

# MASTER (量産) ビルドでは REPL / REPLWEB / file channel を完全無効化する。
# 端末 REPL もブラウザ REPL ビューワーも file channel も成果物に一切含めない。
if (MASTER)
	set(KRKRZ_REPL      OFF)
	set(KRKRZ_REPL_WEB  OFF)
	set(KRKRZ_REPL_FILE OFF)
endif()

# REPL コア = メインスレッド実行キュー / 画面キャプチャ / エントリポイント
# (TVPCreateREPL 等) と共有基盤。console REPL・web REPL・file channel の
# いずれか一つでも有効なら必要。console(icline/stdin) / web(HTTP+SSE) /
# file(-replfile) はそれぞれ独立に有効化でき、コア基盤はこの派生フラグで
# 一括制御する。file-based modal は KRKRZ_REPL_FILE 側 (コアには含めない)。
if (KRKRZ_REPL OR KRKRZ_REPL_WEB OR KRKRZ_REPL_FILE)
	set(KRKRZ_REPL_CORE ON)
else()
	set(KRKRZ_REPL_CORE OFF)
endif()

# LogCore はデスクトップでのみ有効 (リングバッファ、ファイル出力、TJS handler 等)
# モバイルでは SDL3 のネイティブログ出力を直接使用 (Android→logcat, iOS→os_log)
option(KRKRZ_USE_LOGCORE "enable LogCore (desktop logging features)" ${KRKRZ_DESKTOP})

# コンパイル時 TVPLOG_LEVEL の上書き。空文字列なら build type に応じて自動
# (MASTER=WARNING / それ以外=DEBUG。既定は common/utils/LogIntf.h)。
# 値: VERBOSE / DEBUG / INFO / WARNING / ERROR / CRITICAL / OFF (大文字)
set(KRKRZ_LOG_LEVEL "" CACHE STRING "Compile-time log level override (VERBOSE/DEBUG/INFO/WARNING/ERROR/CRITICAL/OFF; empty = auto by build type)")
if(NOT KRKRZ_LOG_LEVEL STREQUAL "")
	set(_kz_log_level_map_VERBOSE  0)
	set(_kz_log_level_map_DEBUG    1)
	set(_kz_log_level_map_INFO     2)
	set(_kz_log_level_map_WARNING  3)
	set(_kz_log_level_map_ERROR    4)
	set(_kz_log_level_map_CRITICAL 5)
	set(_kz_log_level_map_OFF      6)
	if(DEFINED _kz_log_level_map_${KRKRZ_LOG_LEVEL})
		set(_kz_log_level_value ${_kz_log_level_map_${KRKRZ_LOG_LEVEL}})
		message(STATUS "KRKRZ_LOG_LEVEL=${KRKRZ_LOG_LEVEL} -> -DTVPLOG_LEVEL=${_kz_log_level_value}")
		add_compile_definitions(TVPLOG_LEVEL=${_kz_log_level_value})
	else()
		message(WARNING "KRKRZ_LOG_LEVEL '${KRKRZ_LOG_LEVEL}' is not recognized; ignoring")
	endif()
endif()

# VSCode Debug Adapter Protocol サーバ。デフォルト ON。OFF にすると DAP 関連の
# ソケット/JSON 処理が #ifdef で全部抜ける (組み込み等で不要な場合)。
option(KRKRZ_ENABLE_DAP "enable VSCode Debug Adapter Protocol server" ON)

# 動画プレイヤーをストリーム経由で開く (XP3 アーカイブ対応)。
# OFF にするとファイルパス直接指定で開く。
option(KRKRZ_MOVIE_STREAM "use stream-based movie player (XP3 archive support)" ON)
if(NOT KRKRZ_USE_MOVIE)
	# movie-player 非搭載時はストリーム再生経路も無効化する
	# (VideoOvlImpl の IMovieReadStream アダプタが movie-player のヘッダに依存)
	set(KRKRZ_MOVIE_STREAM OFF)
endif()

# DrawThreadPool (TVPBeginThreadTask 系) の利用統計を atomic カウンタで採取。
# memoverlay やログから「分散経路の利用率」「メイン spin 時間」等を観察できる。
# 家庭用機などで他コアが使われずメインだけ詰まる現象の調査用。
# OFF (デフォルト): カウンタ操作が完全に消えるので実 build に影響なし。
option(KRKRZ_DRAW_STATS "collect DrawThreadPool usage stats (atomic counters)" OFF)

# SDL3 内部の malloc/calloc/realloc/free を SDL_SetMemoryFunctions で
# 本体側に redirect し GlobalAllocStats の Sdl collector に集計する機能。
# OFF (デフォルト): SDL3 はデフォルトのアロケータをそのまま使う (SDL_SetMemoryFunctions
# は呼ばれない)。家庭用機等で SDL_SetMemoryFunctions による hook が問題を起こすため、
# 動作検証中はデフォルト OFF。観測したいプラットフォームでのみ ON にする。
option(KRKRZ_SDLMEMORY_STAT "hook SDL3 allocator via SDL_SetMemoryFunctions for GlobalAllocStats" OFF)

# GlobalAllocStats[Krkrz] の細粒度 breakdown (tag 別集計 / size histogram /
# AllocTagScope による event dispatch 計装) と TJS 言語側 Dictionary/Array
# instance tracking を有効化する。OFF にすると以下が完全に消える:
#   - TVPAllocTagScope ctor/dtor (inline 空クラス、thread-local 参照しない)
#   - operator new override 内の per-tag / size_hist 更新
#   - tTJSCustomObject ctor/dtor の counter inc/dec
#   - tTJSDictionaryObject/tTJSArrayObject の register/unregister (mutex+hashset)
#   - TVPDumpTJSObjectStats と Krkrz Dump の tag/size_hist 行
# 基本カウンタ (alloc_count / live_bytes) と per-allocator stats (File/
# Bitmap/Sound) は影響なし、常に有効。
# OFF (デフォルト): 量産ビルド向け、観測経路が完全に消える。
# 開発・調査時のみ ON にしてリーク種別を可視化。
option(KRKRZ_ENABLE_MEMSTAT_DETAIL "Enable per-tag / size_hist / TJSObjectStats diagnostics in Krkrz memory tracking" OFF)

# ----------------------------------------------------------------------------
# 統計機能の個別 gate (default ON、MASTER=ON 時は強制 OFF)
#
# 共通方針: TJS 層 (System.dumpHeap 等) と REPL コマンド (.mem / .memdump /
# .memoverlay 等) は OFF でもビルドされる。呼ばれた先の観測 API が空値 /
# "(disabled)" を返すだけで、機能としては何も起きない。
# ----------------------------------------------------------------------------

# GlobalAllocStats core: operator new override + TJS_malloc redirect + Krkrz
# pool (TLSF) + 基本カウンタ (alloc_count / live_bytes / peak_bytes)。
# OFF にすると operator new override / TJS_malloc redirect / 全観測 API が
# stub 化し、全 alloc は素 std::malloc 直行 (header なし / pool なし)。
option(KRKRZ_ENABLE_ALLOC_STATS "Enable global new/malloc tracking + Krkrz pool" ON)

# Per-allocator stats: File/Bitmap/Sound allocator が持つ
# tTVPMemoryAllocatorStatsCollector (size bin + tag 別) 集計。
# OFF にすると recordAlloc/recordFree が no-op、snapshot が空 Stats、
# used() が SIZE_MAX を返す ("不明" マーカー)。
option(KRKRZ_ENABLE_ALLOCATOR_STATS "Enable per-allocator (File/Bitmap/Sound) stats collector" ON)

# MemoryOverlay: 画面右上のリアルタイム折れ線グラフ (sampler thread + GL render)。
# OFF にすると Initialize/Finalize/SetEnabled/GetSnapshot が no-op、sampler
# thread が起動せず、GL 側の overlay 描画も呼ばれない。
option(KRKRZ_ENABLE_MEMORY_OVERLAY "Enable on-screen memory overlay (sampler thread + GL render)" ON)

# MemoryStatPeriodicDump: -memstatinterval=N で起動する周期 dump thread +
# -memstatonexit / -cachelistonexit による終了時ダンプ。
# OFF にすると Initialize が空となり cmdline 解析と thread 起動が抜ける。
option(KRKRZ_ENABLE_PERIODIC_DUMP "Enable -memstatinterval / -memstatonexit / -cachelistonexit" ON)

# MASTER ビルド時は統計機能をすべて強制 OFF (量産バイナリでは観測 overhead /
# code を排除)。MEMSTAT_DETAIL も同様に強制 OFF。
if (MASTER)
    set(KRKRZ_ENABLE_ALLOC_STATS      OFF CACHE BOOL "Forced OFF by MASTER" FORCE)
    set(KRKRZ_ENABLE_ALLOCATOR_STATS  OFF CACHE BOOL "Forced OFF by MASTER" FORCE)
    set(KRKRZ_ENABLE_MEMORY_OVERLAY   OFF CACHE BOOL "Forced OFF by MASTER" FORCE)
    set(KRKRZ_ENABLE_PERIODIC_DUMP    OFF CACHE BOOL "Forced OFF by MASTER" FORCE)
    set(KRKRZ_ENABLE_MEMSTAT_DETAIL   OFF CACHE BOOL "Forced OFF by MASTER" FORCE)
    set(KRKRZ_DRAW_STATS              OFF CACHE BOOL "Forced OFF by MASTER" FORCE)
    set(KRKRZ_SDLMEMORY_STAT          OFF CACHE BOOL "Forced OFF by MASTER" FORCE)
    message(STATUS "MASTER build: all stat features forced OFF")
endif()

# ----------------------------------------------------
# 埋め込みリソースの取捨選択 (resource/ → exe / bundle / objcopy)
#
# エンジン同梱の resource/ にはテキスト用フォントが 3 本入っており、Windows の
# .rsrc だけで 6MB 強を占める (notosansjp-regular.otf 4.3MB /
# notoemoji-regular.ttf 1.9MB / roboto-regular.ttf 0.16MB)。案件が自前の
# フォントを data/ 配下から registerFontDir() 等で供給する構成では、この 2 本の
# 大物は完全な死荷重になる。**既定は OFF** (2.4.0 以降。埋め込むのは Roboto と
# Elements のアイコンフォントだけ)。日本語 / 絵文字は data/ の fonts.json で
# 供給する (同梱デモは data/fonts/ に置いてある)。システムフォントの無い環境
# (Linux / ブラウザ / Android / CS 機) で埋め込みに頼る場合は ON にする。
#
#   KRKRZ_EMBED_BUNDLED_FONTS=ON   → notosansjp / notoemoji も埋め込む
#   KRKRZ_RESOURCE_EXCLUDE="a;b"   → 任意のファイル名を追加で除外
#
# roboto-regular.ttf と elements_basic.ttf は Elements の既定テーマ
# (label_font / heading_font / アイコン) が参照するので、OFF でも残す。
# 除外すると当然そのフォントは resource:// から引けなくなる。日本語を
# 描画する構成では案件側でフォントを供給すること。
# ----------------------------------------------------
option(KRKRZ_EMBED_BUNDLED_FONTS
       "embed the bundled CJK / emoji fonts (notosansjp, notoemoji) into the binary" OFF)
set(KRKRZ_RESOURCE_EXCLUDE "" CACHE STRING
    "resource/ file names to exclude from embedding (';' separated)")

# RESOURCE_FILES (file(GLOB) の結果) から除外対象を落とす。
# variant ごとの分岐 (SDL / WIN) の両方から呼ぶので、分岐より前で定義する。
function(krkrz_filter_resource_files _var)
	set(_excl ${KRKRZ_RESOURCE_EXCLUDE})
	if(NOT KRKRZ_EMBED_BUNDLED_FONTS)
		list(APPEND _excl "notosansjp-regular.otf" "notoemoji-regular.ttf")
	endif()
	if(NOT _excl)
		return()
	endif()
	set(_kept "")
	foreach(_f IN LISTS ${_var})
		get_filename_component(_n "${_f}" NAME)
		string(TOLOWER "${_n}" _nlower)
		set(_drop FALSE)
		foreach(_e IN LISTS _excl)
			string(TOLOWER "${_e}" _elower)
			if(_nlower STREQUAL _elower)
				set(_drop TRUE)
			endif()
		endforeach()
		if(_drop)
			message(STATUS "resource: exclude ${_n} (not embedded)")
		else()
			list(APPEND _kept "${_f}")
		endif()
	endforeach()
	set(${_var} "${_kept}" PARENT_SCOPE)
endfunction()

# 描画分散判定 (GetAdaptiveThreadNum 等) の pixel 数閾値乗数。
# 各 callsite ごとの factor に対して "pixelNum >= factor * SCALE" で threading 化判定。
# 値を下げるほど小さい画像でも threading 化される。Switch (Tegra) 実機で 500 / 200 / 100
# を比較計測した結果 100 が sweet spot だったため 100 をデフォルト採用 (2026-05-08)。
# - 500: 1T 99% (= ほぼ分散経路に乗らない) → 旧仕様、PC では妥当だが他コアが活用されない
# - 200: 1T ~46%、Main -130ms/s、FPS +30%。Spin +30ms/s で sync コストはまだ余裕
# - 100: 1T ~30%、site:244 (Fill) もほぼ NT へ、Spin 増えず。これ以上下げても頭打ち
# PC 等で旧挙動を確認したい場合は -DKRKRZ_THREAD_PIXEL_SCALE=500 で復元可能。
set(KRKRZ_THREAD_PIXEL_SCALE "100" CACHE STRING "Pixel-count multiplier for adaptive thread dispatch (lower = more aggressive threading)")

if(KRKRZ_ENABLE_DAP)
	set(KRKRZ_DEFINES_DAP KRKRZ_ENABLE_DAP)
	if(WIN32)
		set(KRKRZ_LIB_DAP ws2_32)
	endif()
endif()

# LogCore 有効時: ソース追加 (マクロ定義は KRKRZ_DEFINES 初期化後に追加)
if(KRKRZ_USE_LOGCORE)
	list(APPEND KRKRZ_SRC_ADD common/utils/LogCore.cpp)
endif()

if(WIN32 AND (CMAKE_SIZEOF_VOID_P EQUAL 8))
set(WIN64 1)
endif()

# 32-bit ビルドは /LARGEADDRESSAWARE を必ず付ける。
# 既定 (2GB) のままだと、プール先取り + 大型資材 (E-mote psb 等) の読み込みで
# アドレス空間が枯渇し、OOM 経由の即死に直結する (旧 krkrZ.exe は LAA 付きで、
# 同一データでも 64-bit OS 上では 4GB 使えていた)。
if(WIN32 AND NOT WIN64 AND MSVC)
	add_link_options(/LARGEADDRESSAWARE)
endif()

if(WIN32)
if(WIN64)
set(EXENAME ${PROJECT_NAME}64)
set(LIBNAME lib${PROJECT_NAME})
set(PLUGIN_DIR "plugin64")
else()
set(EXENAME ${PROJECT_NAME})
set(LIBNAME lib${PROJECT_NAME}32)
set(PLUGIN_DIR "plugin")
endif()
else()
set(EXENAME ${PROJECT_NAME})
set(LIBNAME lib${PROJECT_NAME})
set(PLUGIN_DIR "plugin")
endif()

# 出力実行ファイル名の差し替え口。
#   既定 (空) は従来通り krkrz.exe / krkrz64.exe。出荷パッケージャが決め打ちの
#   土台 exe 名を要求する場合 (吉里吉里系のパッケージツールは tvpwin32.exe /
#   tvpwin64.exe を土台にして暗号化フィルタ等を被せる作りのものがある) に
#   -DKRKRZ_EXE_NAME=tvpwin64 のように与える。
#   CMake ターゲット名 (${EXENAME}) は krkrz のまま据え置き、OUTPUT_NAME と
#   VERSIONINFO の OriginalFilename だけを差し替える。ターゲット名を変えると
#   umbrella の `make run` など既存の参照が全部ずれるため。
set(KRKRZ_EXE_NAME "" CACHE STRING
    "output executable base name (empty = krkrz / krkrz64)")
if(KRKRZ_EXE_NAME)
set(EXE_OUTPUT_NAME ${KRKRZ_EXE_NAME})
else()
set(EXE_OUTPUT_NAME ${EXENAME})
endif()

if(APPLE)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
set(KRKRZ_APPLE_BUNDLE_RUNTIME_DIR "${EXE_OUTPUT_NAME}.app")
else()
set(KRKRZ_APPLE_BUNDLE_RUNTIME_DIR "${EXE_OUTPUT_NAME}.app/Contents/MacOS")
endif()
set(KRKRZ_PLUGIN_INSTALL_DIR "${KRKRZ_APPLE_BUNDLE_RUNTIME_DIR}")
else()
set(KRKRZ_PLUGIN_INSTALL_DIR "${PLUGIN_DIR}")
endif()

if (WIN32)
set(CMAKE_RC_FLAGS "")
endif()

set(KRKRZ_DEFINES
TJS_JP_LOCALIZED
TVP_ENABLE_EXECUTE_AT_EXCEPTION
TVP_LOG_TO_COMMANDLINE_CONSOLE
UNICODE
_UNICODE
# ファイル検索時はケース無視
TVP_AUTOPATH_IGNORECASE
# ローカルパス参照のcaseを強制参照
#TVP_LOCALFILE_FORCE_CASESENSITIVE
__CODEGUARD__
KRKRZ_VARIANT=${KRKRZ_VARIANT}
)

# ----------------------------------------------------
# バージョン情報の単一供給元
#
#   PROJECT_VERSION (先頭で定義) + KRKRZ_VERSION_BUILD を元に
#     - ${CMAKE_BINARY_DIR}/krkrz_version.h   … C++ 側 (generic の版情報取得)
#     - ${CMAKE_BINARY_DIR}/krkrz_version.rc  … Windows の VERSIONINFO
#   を生成する。 これ以前は WINVER が rc 手書きの 2.0.0.0、 SDL が
#   generic/base/PluginImpl.cpp 手書きの 1.0.0.1 と食い違っていた。
#
#   4 桁目 (build) は既定 0。 CI 等で振りたい場合のみ -DKRKRZ_VERSION_BUILD=N。
# ----------------------------------------------------
set(KRKRZ_VERSION_BUILD "0" CACHE STRING "4th version component (build number)")

if (KRKRZ_VARIANT STREQUAL "WIN")
	set(KRKRZ_PLATFORM_LABEL "Win32")
elseif (KRKRZ_VARIANT STREQUAL "LIB")
	set(KRKRZ_PLATFORM_LABEL "Library")
else()
	set(KRKRZ_PLATFORM_LABEL "SDL3")
endif()
set(KRKRZ_PRODUCT_NAME
    "TVP(KIRIKIRI) Z Core Wamsoft Edition / Scripting Platform for ${KRKRZ_PLATFORM_LABEL}")

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/krkrz_version.h.in
    ${CMAKE_BINARY_DIR}/krkrz_version.h
    @ONLY)

if (WIN32)
	configure_file(
	    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/krkrz_version.rc.in
	    ${CMAKE_BINARY_DIR}/krkrz_version.rc
	    @ONLY)
	set(KRKRZ_VERSION_RC ${CMAKE_BINARY_DIR}/krkrz_version.rc)
else()
	set(KRKRZ_VERSION_RC "")
endif()

message(STATUS "krkrz version: ${PROJECT_VERSION}.${KRKRZ_VERSION_BUILD} (${KRKRZ_PRODUCT_NAME})")

if(NOT WIN32)
list(APPEND KRKRZ_DEFINES
TVP_NO_NORMALIZE_PATH
)
endif()

if (MASTER)
list(APPEND KRKRZ_DEFINES
MASTER
)
endif()

if (KRKRZ_REPL_CORE)
list(APPEND KRKRZ_DEFINES KRKRZ_USE_REPL)
# console REPL の icline 行編集を使うのは KRKRZ_REPL(console) 有効時のみ。
# web 専用ビルド (KRKRZ_REPL=OFF) や LINE_EDIT=OFF では fgets shim に切替。
if (NOT (KRKRZ_REPL AND KRKRZ_REPL_LINE_EDIT))
list(APPEND KRKRZ_DEFINES KRKRZ_REPL_NO_ICLINE)
endif()
endif()

# file 監視コマンドチャネル + file-based modal (confirm/inputString/選択の応答口)。
# ローカルファイルシステムを使うデスクトップ限定機能。web-only ビルドでは未定義に
# なり、modal 呼び出し元 (System/Storages) は native/既定へフォールバックする。
if (KRKRZ_REPL_FILE)
list(APPEND KRKRZ_DEFINES KRKRZ_USE_REPL_FILECHANNEL)
endif()

if (KRKRZ_USE_LOGCORE)
list(APPEND KRKRZ_DEFINES TVP_USE_LOGCORE)
endif()

if (KRKRZ_DRAW_STATS)
list(APPEND KRKRZ_DEFINES KRKRZ_DRAW_STATS)
endif()

if (KRKRZ_SDLMEMORY_STAT)
list(APPEND KRKRZ_DEFINES KRKRZ_SDLMEMORY_STAT)
endif()

if (KRKRZ_ENABLE_MEMSTAT_DETAIL)
list(APPEND KRKRZ_DEFINES KRKRZ_ENABLE_MEMSTAT_DETAIL)
endif()

if (KRKRZ_ENABLE_ALLOC_STATS)
list(APPEND KRKRZ_DEFINES KRKRZ_ENABLE_ALLOC_STATS)
endif()

if (KRKRZ_ENABLE_ALLOCATOR_STATS)
list(APPEND KRKRZ_DEFINES KRKRZ_ENABLE_ALLOCATOR_STATS)
endif()

if (KRKRZ_ENABLE_MEMORY_OVERLAY)
list(APPEND KRKRZ_DEFINES KRKRZ_ENABLE_MEMORY_OVERLAY)
endif()

if (KRKRZ_ENABLE_PERIODIC_DUMP)
list(APPEND KRKRZ_DEFINES KRKRZ_ENABLE_PERIODIC_DUMP)
endif()

# pixel 閾値乗数。500 (デフォルト値) のときも明示で渡しておく
# (header の #ifndef フォールバックと一致するので副作用なし)。
list(APPEND KRKRZ_DEFINES KRKRZ_THREAD_PIXEL_SCALE=${KRKRZ_THREAD_PIXEL_SCALE})

if (KRKRZ_USE_SJIS)
list(APPEND KRKRZ_DEFINES
# 標準をSJISにするかどうか
TVP_TEXT_READ_ANSI_MBCS
)
endif()

if (KRKRZ_MOVIE_STREAM)
list(APPEND KRKRZ_DEFINES
KRKRZ_MOVIE_STREAM
)
endif()

if (WIN32)
list(APPEND KRKRZ_DEFINES
TJS_TEXT_OUT_CRLF
)
endif()

include(sources.cmake)

if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/win32/custom.cmake")
message(STATUS "add custom system")
include(${CMAKE_CURRENT_SOURCE_DIR}/win32/custom.cmake)
endif()

# ----------------------------------------------------
# plugins
#
# TVP_PLUGIN_FOLDERS  プラグイン参照先フォルダのリスト
# TVP_PLUGINS         同時作成するプラグインのリスト
# TVP_PLUGINS_STATIC  同時作成するプラグインのうち吉里吉里本体に含めるプラグインのリスト
#
# STATIC 対象プラグインは TVP_STATIC_PLUGIN 定義時に krkr_plugin_XXX 関数をエクスポートする必要あり
# ----------------------------------------------------

# StaticPlugins.cpp 生成用の変数を初期化
set(STATIC_PLUGIN_EXTERNS "")
set(STATIC_PLUGIN_ATSTARTS "")
set(KRKRZ_DYNAMIC_PLUGINS "")

foreach(PLUGIN ${TVP_PLUGINS})
    if(${PLUGIN} IN_LIST TVP_PLUGINS_STATIC)
        set(TVP_STATIC_PLUGIN ON)
    else()
        set(TVP_STATIC_PLUGIN OFF)
    endif()

    # TVP_PLUGIN_FOLDERS から該当プラグインのフォルダを検索。
    # ⚠ フォルダがあるだけでは駄目で **CMakeLists.txt を持つもの** を採る。
    #   同名のフォルダが複数のツリーにあり、片方が中身の無い置き場 (SVN switch 用の
    #   _makefile だけ等) のことがあるため。
    set(PLUGIN_SOURCE_DIR "")
    foreach(FOLDER ${TVP_PLUGIN_FOLDERS})
        if(EXISTS "${FOLDER}/${PLUGIN}/CMakeLists.txt")
            set(PLUGIN_SOURCE_DIR "${FOLDER}/${PLUGIN}")
            break()
        endif()
    endforeach()

    if(NOT PLUGIN_SOURCE_DIR)
        message(FATAL_ERROR "Plugin '${PLUGIN}' not found in any of: ${PLUGIN_FOLDERS}")
    endif()

    # プラグインが同梱する第三者ライセンス文の収録リスト。 実際にビルドする
    # プラグインぶんだけ集め、 配布物では本体と分けて licenses/plugins/ へ出す
    # (実行時一覧へは各プラグインの LicensesGen.cpp が自分で登録する)。
    if(EXISTS "${PLUGIN_SOURCE_DIR}/licenses/manifest.json")
        list(APPEND KRKRZ_PLUGIN_LICENSE_MANIFESTS "${PLUGIN_SOURCE_DIR}/licenses/manifest.json")
    endif()

    # krkrz_plugin() (tp_stub/krkrz.cmake) は生成ターゲットを GLOBAL プロパティ
    # KRKRZ_PLUGIN_TARGETS へ追記する。add_subdirectory 前後の差分を取ることで、
    # フォルダ名と異なるターゲット名 (gles → krkrgles) や 1 フォルダ複数プラグイン
    # (motion → krkrmotion + krkremote) を実ターゲット名で扱える。
    get_property(_PLUGIN_TARGETS_BEFORE GLOBAL PROPERTY KRKRZ_PLUGIN_TARGETS)
    add_subdirectory(${PLUGIN_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/plugins/${PLUGIN})
    get_property(PLUGIN_TARGETS GLOBAL PROPERTY KRKRZ_PLUGIN_TARGETS)
    if(_PLUGIN_TARGETS_BEFORE)
        list(REMOVE_ITEM PLUGIN_TARGETS ${_PLUGIN_TARGETS_BEFORE})
    endif()
    if(NOT PLUGIN_TARGETS)
        # krkrz_plugin() を使わない従来型 CMakeLists はフォルダ名=ターゲット名前提
        set(PLUGIN_TARGETS ${PLUGIN})
    endif()

    # そのプラグインが「この構成では自分を作らない」と判断して return したケース
    # (例: packinoneWin32 は KRKRZ_VARIANT=WIN のときだけターゲットを作る)。
    # ターゲットが無いまま install() へ渡すと configure が落ちるので、ここで外す。
    set(_PLUGIN_TARGETS_EXISTING "")
    foreach(PLUGIN_TARGET ${PLUGIN_TARGETS})
        if(TARGET ${PLUGIN_TARGET})
            list(APPEND _PLUGIN_TARGETS_EXISTING ${PLUGIN_TARGET})
        endif()
    endforeach()
    if(NOT _PLUGIN_TARGETS_EXISTING)
        message(STATUS "skipped plugin: ${PLUGIN} (この構成ではターゲットが作られなかった)")
    endif()
    set(PLUGIN_TARGETS ${_PLUGIN_TARGETS_EXISTING})

    foreach(PLUGIN_TARGET ${PLUGIN_TARGETS})
    if(TVP_STATIC_PLUGIN)
        message(STATUS "static  plugin: ${PLUGIN} (target: ${PLUGIN_TARGET})")
        list(APPEND KRKRZ_LIB_ADD ${PLUGIN_TARGET})
        # StaticPlugins.cpp 用のデータを生成
        string(APPEND STATIC_PLUGIN_EXTERNS "extern \"C\" void krkrz_plugin_${PLUGIN_TARGET}();\n")
        string(APPEND STATIC_PLUGIN_ATSTARTS "static tTVPAtStart AtStart_${PLUGIN_TARGET}(TVP_ATSTART_PRI_PREPARE, [](){ krkrz_plugin_${PLUGIN_TARGET}(); });\n")
    else()
        message(STATUS "dynamic plugin: ${PLUGIN} (target: ${PLUGIN_TARGET})")
		list(APPEND KRKRZ_DYNAMIC_PLUGINS ${PLUGIN_TARGET})
		if(NOT APPLE)
        install(TARGETS ${PLUGIN_TARGET}
			LIBRARY DESTINATION ${KRKRZ_PLUGIN_INSTALL_DIR}
			RUNTIME DESTINATION ${KRKRZ_PLUGIN_INSTALL_DIR}
        )
		endif()
    endif()
    endforeach()
endforeach()

if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND KRKRZ_DYNAMIC_PLUGINS)
message(WARNING "iOS restricts runtime loading of bundled dynamic libraries; prefer TVP_PLUGINS_STATIC for app plugins")
endif()

# Static Pluginが存在する場合のみ StaticPlugins.cpp を生成してソースに追加
if(STATIC_PLUGIN_EXTERNS)
	set(STATIC_PLUGINS_CPP_CONTENT "#include \"tjsCommHead.h\"\n#include \"SysInitIntf.h\"\n${STATIC_PLUGIN_EXTERNS}${STATIC_PLUGIN_ATSTARTS}")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/StaticPlugins.cpp" "${STATIC_PLUGINS_CPP_CONTENT}")
    list(APPEND KRKRZ_SRC_ADD "${CMAKE_CURRENT_BINARY_DIR}/StaticPlugins.cpp")
	message(STATUS "Generated StaticPlugins.cpp with static plugins")
	# 共通バインド部
	list(APPEND KRKRZ_INC ${TPSTUB_DIR})
	list(APPEND KRKRZ_SRC_ADD ${TPSTUB_DIR}/tp_stub.cpp)
endif()

# ----------------------------------------------------
# libraries
# ----------------------------------------------------

if (NOT TARGET ZLIB::ZLIB)
	find_package(ZLIB REQUIRED)
endif()
if (NOT TARGET freetype)
	find_package(freetype CONFIG REQUIRED)
endif()
# glyphware (統一フォントエンジン)。tests は本体ビルドでは無効化。harfbuzz は
# umbrella では CommonExternals が提供 (TARGET harfbuzz)、単体ビルドでは
# glyphware/vcpkg.json のマニフェストマージ経由 (上の NOT TARGET harfbuzz 参照)。
# glyphware 側 CMakeLists も if(NOT TARGET harfbuzz) で find_package をガードする。
set(KRKRZ_LIB_GLYPHWARE "")
if (KRKRZ_USE_GLYPHWARE)
	if (NOT TARGET glyphware)
		set(GLYPHWARE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
		# 配布物に glyphware/SheenBidi の lib/include を混入させない
		set(GLYPHWARE_INSTALL OFF CACHE BOOL "" FORCE)
		add_subdirectory(external/glyphware)
	endif()
	set(KRKRZ_LIB_GLYPHWARE glyphware)
	add_compile_definitions(KRKRZ_USE_GLYPHWARE)
endif()
# libogg + libvorbis は krkrz/external/sound-codecs/ で FetchContent して
# 自前ビルドする。これにより _ogg_malloc/_ogg_calloc/_ogg_realloc/_ogg_free を
# SoundAllocator (sound_malloc 等) に差し替えられる。
# 既に親 CMakeLists で Ogg::ogg 等が定義されている場合 (LIB build や別途取込み)
# は重複構築しない。
if (NOT TARGET Ogg::ogg OR NOT TARGET Vorbis::vorbis)
	add_subdirectory(external/sound-codecs)
endif()
find_package(PNG MODULE)
find_package(Opus)
find_package(oniguruma CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(libjpeg-turbo CONFIG)

# libjpeg-turbo::turbojpeg が見つからない場合
if (NOT libjpeg-turbo_FOUND)
	message("libjpeg-turbo not found, trying to find libjpeg")
	find_package(JPEG QUIET)
else()
	message("libjpeg-turbo found")
	set(JPEG_INCLUDE_DIR ${libjpeg-turbo_INCLUDE_DIRS})
	set(JPEG_LIBRARIES $<IF:$<TARGET_EXISTS:libjpeg-turbo::turbojpeg>,libjpeg-turbo::turbojpeg,libjpeg-turbo::turbojpeg-static>)
	set(JPEG_TURBO_FOUND TRUE)
	list(APPEND KRKRZ_DEFINES TVP_USE_TURBO_JPEG_API)
endif()

# opusfile は撤去 (OpusCodecDecoder.cpp が libopus 直叩きに移行)。
# decoder state は krkrz 側で sound_malloc 経由で確保するので、外部依存は
# libopus のみで十分。

find_path(PICOJSON_INCLUDE_DIRS "picojson/picojson.h")
# ----------------------------------------------------
# ログ整形は tvpfmt (common/utils/LogCore.cpp の自前実装) が担当するため
# fmtlib / <format> への依存は持たない。機能追加が必要なら LogIntf.h /
# LogCore.cpp の vformat 側に限定して行う。
# ----------------------------------------------------

# ----------------------------------------------------
# icline (portable readline replacement, isocline fork)
# 上流リポジトリが消失したため external/icline に v1.2.0 を同梱している
# (出所は external/icline/README.krkrz.md)。src/icline.c が全ソースを
# include する単一翻訳単位なので、それだけを静的ライブラリにする。
# ----------------------------------------------------
if (KRKRZ_REPL AND KRKRZ_REPL_LINE_EDIT AND NOT TARGET icline)
	set(icline_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/icline)
	add_library(icline STATIC ${icline_SOURCE_DIR}/src/icline.c)
	set_property(TARGET icline PROPERTY POSITION_INDEPENDENT_CODE ON)
	set_property(TARGET icline PROPERTY C_STANDARD 99)
	target_include_directories(icline PUBLIC ${icline_SOURCE_DIR}/include)
	if (MSVC)
		target_compile_options(icline PRIVATE /wd4996 /wd4244 /wd4267 /wd4101 /wd4018)
	else()
		target_compile_options(icline PRIVATE -Wno-unused-function -Wno-unused-variable)
	endif()
	list(APPEND KRKRZ_INC ${icline_SOURCE_DIR}/include)
	set(KRKRZ_LIB_REPL icline)
endif()

# ----------------------------------------------------
# ブラウザ REPL ビューワー (HTTP+SSE。-replweb=<port>)
# 依存追加なし (TCP ソケット + 埋め込み HTML)。Windows は Winsock をリンク。
# ----------------------------------------------------
if (KRKRZ_REPL_WEB)
	list(APPEND KRKRZ_DEFINES KRKRZ_REPL_WEB)
	if (KRKRZ_REPL_WEB_BIND_ANY)
		list(APPEND KRKRZ_DEFINES KRKRZ_REPL_WEB_BIND_ANY)
	endif()
	if (WIN32)
		list(APPEND KRKRZ_LIB_REPL ws2_32)
	endif()
endif()

# ----------------------------------------------------
# Elements (汎用ダイアログ機構, ThorVG ベース)
#
# WIN / SDL 両 variant で組み込む (LIB は window / renderer が無いため対象外)。
# host UI backend は variant で選ぶ (WIN→win32 / SDL→sdl)。 build 設定・overlay
# 経路 (overlay_session) は host 非依存。 各 variant の target には
# ${KRKRZ_LIB_ELEMENTS} をリンクし、 KRKRZ_HAS_ELEMENTS で consumer 側 (#ifdef) を
# 有効化する。 KRKRZ_USE_ELEMENTS=OFF で完全に除外。
set(KRKRZ_LIB_ELEMENTS "")
# ----------------------------------------------------
# SDL3 は elements より先に用意する。
#   external/elements は SDL3::SDL3 が無いと単体ビルド用に release-3.4.0 を FetchContent する。
#   FetchContent は先に宣言した版が勝つので、ここで先に宣言しないと 3.4.0 になる。
#   3.4.0 は Wayland で pointer の無い seat にカーソルを設定して落ちる
#   (GNOME のスクリーンセーバー中に起動すると Wayland_ShowCursor で segfault。上流 79b40ad で修正)。
#   版は家庭用機向けのビルドが使う SDL と揃える (FETCHCONTENT_SOURCE_DIR_SDL3 での差し替えも従来どおり効く)。
set(KRKRZ_SDL3_GIT_TAG "release-3.4.18" CACHE STRING "SDL3 version (git tag) fetched for the SDL variant")
if (KRKRZ_VARIANT STREQUAL "SDL" AND NOT TARGET SDL3::SDL3)
	include(FetchContent)
	FetchContent_Declare(
		SDL3
		GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
		GIT_TAG ${KRKRZ_SDL3_GIT_TAG}
	)
	set(SDL_SHARED ON CACHE BOOL "Build SDL shared library")
	set(SDL_STATIC OFF CACHE BOOL "Build SDL static library")
	FetchContent_MakeAvailable(SDL3)
endif()

if (KRKRZ_USE_ELEMENTS AND NOT KRKRZ_VARIANT STREQUAL "LIB")
	if (NOT TARGET cycfi::elements)
		# host UI backend を variant で選ぶ。
		#   SDL variant → "sdl"  (krkrz-SDL は SDL3 ベース)
		#   WIN variant → "win32" (WINVER は Win32 window + D3D11。SDL3 を引き込まない
		#                 ため cycfi の native Win32 host を使う。overlay ダイアログは
		#                 embedded モード = host 非経由の ce::view(extent) で描く)。
		if (KRKRZ_VARIANT STREQUAL "WIN")
			set(ELEMENTS_HOST_UI_LIBRARY "win32" CACHE STRING "Elements host UI library" FORCE)
		else()
			set(ELEMENTS_HOST_UI_LIBRARY "sdl" CACHE STRING "Elements host UI library" FORCE)
		endif()
		# サンプル/テストはビルド対象外
		set(ELEMENTS_BUILD_EXAMPLES OFF CACHE BOOL "Build Elements examples" FORCE)
		# Elements に ThorVG を入れるか (既定 OFF = 入れない)。Elements は図形と画像を
		# elements の CPU ラスタ、文字を glyphware で描き、SVG は描けるプラグイン
		# (layerExVector) が登録したときだけ。ON では起動オプション
		# -elementsraster=thorvg / -elementstext=thorvg で ThorVG でも描ける
		# (doc/ElementsVectorRendering.md §6)
		option(KRKRZ_ELEMENTS_THORVG "Build ThorVG into Elements as a fallback renderer (-elementsraster=thorvg / -elementstext=thorvg)" OFF)
		if (NOT KRKRZ_ELEMENTS_THORVG)
			set(ELEMENTS_USE_THORVG OFF CACHE BOOL "Use ThorVG for Elements rendering" FORCE)
			# フォントは本体の glyphware のキーで登録する (バイトを elements に渡さない)
			set(ELEMENTS_HOST_FONT_KEYS ON CACHE BOOL "register_font passes host keys" FORCE)
		else()
			set(ELEMENTS_USE_THORVG ON CACHE BOOL "Use ThorVG for Elements rendering" FORCE)
			set(ELEMENTS_HOST_FONT_KEYS OFF CACHE BOOL "register_font passes host keys" FORCE)
		endif()
		# ThorVG は krkrz に静的リンクする
		set(TVG_BUILD_SHARED OFF CACHE BOOL "Build ThorVG as static" FORCE)
		set(TVG_STATIC_MODULES ON CACHE BOOL "Use static modules in ThorVG" FORCE)
		# 多言語テキストレンダリング: FreeType + HarfBuzz ローダを使う (TTF reader と
		# 相互排他)。Elements 側のデフォルトと同じだが、cache を旧値で持ち越して
		# しまうケースがあるため明示 force-set する。
		set(TVG_LOADER_TTF OFF CACHE BOOL "Disable built-in TTF loader" FORCE)
		if(KRKRZ_USE_GLYPHWARE)
			# glyphware ホストブリッジ経由 (thorvg 内の FreeType+HarfBuzz を使わない。
			# ブリッジ実装 = common/visual/elements/GlyphwareTvgBridge.cpp)
			set(TVG_LOADER_FT OFF CACHE BOOL "Disable in-tree FT+HarfBuzz text loader" FORCE)
			set(TVG_LOADER_GW ON  CACHE BOOL "Enable host-bridge (glyphware) text loader" FORCE)
		else()
			set(TVG_LOADER_FT ON  CACHE BOOL "Enable FT+HarfBuzz multilingual text loader" FORCE)
			set(TVG_LOADER_GW OFF CACHE BOOL "Disable host-bridge text loader" FORCE)
		endif()
		# Elements / ThorVG が直接ファイル I/O することを禁止する。 krkrz では
		# 全てのリソース読み込み (フォント / 画像 / Dialog JSON) を Storages 経由に
		# 統一する (XP3 / Switch サンドボックス対応)。 OFF で default resource_loader が
		# null になり、 common/visual/elements/StoragesResourceLoader.cpp が TVPReadStream
		# へ橋渡しする。
		set(ELEMENTS_FILE_IO_SUPPORT OFF CACHE BOOL "Allow elements to read resources from disk" FORCE)
		# 読み上げ (スクリーンリーダー): ダイアログを OS のアクセシビリティ API へ
		# 出す (AccessKit の prebuilt を elements が FetchContent で取る)。 Windows /
		# macOS / Linux / iOS / Android で既定 ON (AccessKit に Web 版は無いので
		# wasm は OFF)。 外枠は設定で OFF にできる (krkrz_ios の "a11y"、
		# krkrz_android の "a11y" プラグイン)。 doc/specification/accessibility.md
		set(_krkrz_a11y_default OFF)
		if (NOT EMSCRIPTEN AND (ANDROID OR IOS
		    OR CMAKE_SYSTEM_NAME MATCHES "^(Windows|Darwin|Linux)$"))
			set(_krkrz_a11y_default ON)
		endif()
		option(KRKRZ_USE_A11Y "Expose Elements dialogs to OS screen readers (AccessKit)" ${_krkrz_a11y_default})
		if (KRKRZ_USE_A11Y)
			set(ELEMENTS_A11Y_ACCESSKIT ON CACHE BOOL "" FORCE)
		endif()
		add_subdirectory(external/elements)

		# ThorVG は自前で global operator new/delete を override するが、 krkrz も
		# GlobalAllocStats で override するため LNK2005 で衝突する。 ThorVG 側の
		# ガードを有効化し ThorVG 内部の new も krkrz の統計プールへ通す。
		# Elements が ThorVG を使わない (KRKRZ_ELEMENTS_THORVG=OFF) ときも、
		# layerExVector が先に thorvg ターゲットを作っていて、 静的リンクする
		# 機種 (Web など) では exe に入るので、 同じく付ける必要がある。
		if (TARGET thorvg)
			target_compile_definitions(thorvg PRIVATE THORVG_NO_GLOBAL_NEW_OVERRIDE=1)
		endif()

		# HarfBuzz の hb.hh は pragma で警告を error 化し、 新しめの clang (emsdk 等)
		# で FetchContent ビルドが止まる。 ガードマクロで抑止。
		if (EMSCRIPTEN AND TARGET harfbuzz)
			target_compile_definitions(harfbuzz PRIVATE HB_NO_PRAGMA_GCC_DIAGNOSTIC_ERROR)
		endif()
	endif()

	# 各 variant の target にリンクする Elements ライブラリ群。 elements_modal は
	# cycfi::elements を PUBLIC 依存 (→ thorvg も推移) するので elements_modal を
	# リンクすれば cycfi / thorvg の include・defines も伝播する。 cycfi も明示。
	if (TARGET cycfi::elements)
		list(APPEND KRKRZ_LIB_ELEMENTS cycfi::elements)
	endif()
	if (TARGET elements_modal)
		list(APPEND KRKRZ_LIB_ELEMENTS elements_modal::elements_modal)
	endif()
	# 読み上げ (KRKRZ_USE_A11Y)。 consumer 側は #ifdef KRKRZ_HAS_A11Y でガードする。
	if (KRKRZ_USE_A11Y AND TARGET elements_a11y_accesskit)
		list(APPEND KRKRZ_LIB_ELEMENTS elements_a11y_accesskit)
		list(APPEND KRKRZ_DEFINES KRKRZ_HAS_A11Y)
	endif()

	# Elements 機構が組み込まれていることを示すマクロ。 DrawDevice / Window / TJS の
	# 共通コードは #ifdef KRKRZ_HAS_ELEMENTS でガードする。
	list(APPEND KRKRZ_DEFINES KRKRZ_HAS_ELEMENTS)

	# ThorVG の Lottie ローダは JerryScript (式評価) と RapidJSON を道連れにする。
	# OFF のときはそれらのソースが 1 本もコンパイルされないので、 内蔵ライセンス
	# 一覧にも載せない (licenses/manifest.json の "when" と対応)。
	if (TVG_LOADER_LOTTIE AND KRKRZ_ELEMENTS_THORVG)
		list(APPEND KRKRZ_DEFINES TVP_LICENSE_WITH_LOTTIE)
	endif()
	if (KRKRZ_ELEMENTS_THORVG)
		# ThorVG を exe に入れる構成だけ内蔵ライセンス一覧に載せる
		list(APPEND KRKRZ_DEFINES TVP_LICENSE_WITH_THORVG)
	endif()
	# GlyphwareTvgBridge.cpp (プラグインの ThorVG へ渡す glyphware のブリッジ) は
	# ThorVG 無しでも要る。ブリッジの型のヘッダー (thorvg_gw_bridge.h) だけ見えるようにする
	set(KRKRZ_INC_TVG_BRIDGE ${CMAKE_CURRENT_SOURCE_DIR}/external/elements/external/thorvg/inc)
endif()

if (KRKRZ_VARIANT STREQUAL "LIB")

# ----------------------------------------------------
# krkrz generic library
# ----------------------------------------------------

message("krkrz generic library")

add_library( ${LIBNAME} EXCLUDE_FROM_ALL STATIC
	${KRKRZ_SRC} 
	${KRKRZ_SRC_OPENGL} 
	${KRKRZ_SRC_GENERIC} 
	${KRKRZ_SRC_PLATFORM}
	${KRKRZ_SRC_ADD}
)

set_target_properties(${LIBNAME} PROPERTIES 
    PUBLIC_HEADER "${KRKRZ_PUBLIC_HEADER}"
#   DEBUG_POSTFIX "_d"
)

target_include_directories( ${LIBNAME} PUBLIC
	${KRKRZ_INC}
	${KRKRZ_INC_GENERIC}
	${KRKRZ_INC_PLATFORM}
)

target_include_directories( ${LIBNAME} PRIVATE 
	${JPEG_INCLUDE_DIR}
	${PICOJSON_INCLUDE_DIRS}
	${CMAKE_BINARY_DIR}          # 生成 krkrz_version.h
)

target_compile_definitions( ${LIBNAME} PUBLIC
	${KRKRZ_DEFINES}
	__GENERIC__
	TVP_DONT_AUTOLOAD_PROVINCE
	TVP_DONT_AUTOLOAD_MASK
	${KRKRZ_DEFINES_PLATFORM}
	${KRKRZ_DEFINES_OPENGL}
	${KRKRZ_DEFINES_DAP}
)

target_link_libraries( ${LIBNAME} PUBLIC
	freetype
	${KRKRZ_LIB_GLYPHWARE}
	${JPEG_LIBRARIES}
	Ogg::ogg
	Vorbis::vorbis
	Vorbis::vorbisenc
	Vorbis::vorbisfile
	ZLIB::ZLIB
	oniguruma::onig
	PNG::PNG
	glm::glm
	$<IF:$<TARGET_EXISTS:Opus::opus>,Opus::opus,>
	${KRKRZ_LIB_REPL}
	${KRKRZ_LIB_ADD}
	${KRKRZ_LIB_DAP}
)

elseif(KRKRZ_VARIANT STREQUAL "SDL") # !LIB

# ----------------------------------------------------
# krkrz SDL version
# ----------------------------------------------------

# ----------------------------------------------------
# SDL3

if (NOT TARGET SDL3::SDL3)
	include(FetchContent)
	FetchContent_Declare(
		SDL3
		GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
		GIT_TAG ${KRKRZ_SDL3_GIT_TAG}
	)

	set(SDL_SHARED ON CACHE BOOL "Build SDL shared library")
	set(SDL_STATIC OFF CACHE BOOL "Build SDL static library")

	FetchContent_MakeAvailable(SDL3)

endif()

# ----------------------------------------------------
# movieplayer

if(KRKRZ_USE_MOVIE AND NOT TARGET movieplayer)
option(MOVIEPLAYER_EXTERNAL_MINIAUDIO "use external miniaudio" ON)
add_subdirectory(external/movie-player)
endif()

# Elements の build / link / KRKRZ_HAS_ELEMENTS は variant chain の前 (icline の直後)
# で WIN / SDL 共通に処理済み (KRKRZ_LIB_ELEMENTS / KRKRZ_DEFINES)。 SDL target は
# 下の target_link_libraries で ${KRKRZ_LIB_ELEMENTS} をリンクする。

# ----------------------------------------------------
# resource

# リソースデータ一式
# 既定はエンジン同梱の resource/ だが、タイトルごとのリソースフォルダ
# (Android の asset に相当するもの) を埋め込みたい場合がある。
# -DKRKRZ_RESOURCE_DIR=<タイトルのリソースフォルダ> で差し替え可能にしておく
# (config.cf/messages.json/SysInitScript.tjs/フォント一式がタイトル版に入れ替わる)。
set(KRKRZ_RESOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/resource" CACHE PATH
    "リソースフォルダ (既定=エンジン同梱。タイトルのリソースフォルダで上書き可)")
set(RESOURCE_DIR ${KRKRZ_RESOURCE_DIR})
file(GLOB RESOURCE_FILES "${RESOURCE_DIR}/*")
krkrz_filter_resource_files(RESOURCE_FILES)

if (WIN32)

# `.rc` ファイルを生成
set(RC_FILE ${CMAKE_BINARY_DIR}/resources.rc)
file(WRITE ${RC_FILE} "")

foreach(RESOURCE ${RESOURCE_FILES})
    get_filename_component(NAME ${RESOURCE} NAME)
    file(APPEND ${RC_FILE} "${NAME} BINARY \"${RESOURCE}\"\n")
endforeach()

# アプリアイコン。 案件側から -DKRKRZ_WIN_ICON=<.ico の絶対パス> で渡す。
# 生成 .rc はこれまで BINARY リソースしか吐いておらず、 exe にアイコン
# リソースが 1 つも無かった。 そのため後段でアイコンを差し替える類のツール
# (IconReset 等) も「リソースが見つからない」で失敗する。 ここで埋めておけば
# ビルド直後から案件のアイコンが付く。 名前を MAINICON にしてあるのは既存の
# 差し替えツールがその名前を前提にしているため (後から差し替えも効く)。
# 指定が無いときは WINVER と同じ吉里吉里の既定アイコン (tvpwin32.ico) を入れる。
set(KRKRZ_APP_ICON "${KRKRZ_WIN_ICON}")
if (NOT KRKRZ_APP_ICON)
    set(KRKRZ_APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/win32/vcproj/tvpwin32.ico")
endif()
if (EXISTS "${KRKRZ_APP_ICON}")
    file(APPEND ${RC_FILE} "MAINICON ICON \"${KRKRZ_APP_ICON}\"\n")
    list(APPEND RESOURCE_FILES "${KRKRZ_APP_ICON}")   # 下の OBJECT_DEPENDS へ
    message(STATUS "krkrz: app icon = ${KRKRZ_APP_ICON}")
else()
    message(WARNING "krkrz: KRKRZ_WIN_ICON not found: ${KRKRZ_APP_ICON}")
endif()

# .rc は参照先バイナリの「内容」を含めて .res へ埋め込むが、ビルドツールは
# .rc 自身のタイムスタンプしか見ない。resource/*.json 更新時に .res が再生成
# されず、旧 messages.json 埋め込み exe が MsgLoad 側 (採番数増) と食い違い
# 起動時 picojson OOB で落ちる事故が起きたため、内容依存を明示する。
set_source_files_properties(${RC_FILE} PROPERTIES OBJECT_DEPENDS "${RESOURCE_FILES}")

elseif(APPLE)

# iOS または macOS の場合、リソースをアプリバンドルに追加
foreach(RESOURCE ${RESOURCE_FILES})
	set_source_files_properties(${RESOURCE} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
endforeach()

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
	# miniaudio は iOS では AVAudioSession を使うため Objective-C++ でのコンパイルが必須
	# (miniaudio.h 冒頭の注意書き)。 MINIAUDIO_IMPLEMENTATION を持つのは AudioStream.cpp
	enable_language(OBJCXX)
	set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/common/sound/AudioStream.cpp
		PROPERTIES LANGUAGE OBJCXX)
else()
	# macOS: sdl3/environ/macwindow.mm (Cocoa 補助)
	enable_language(OBJCXX)
endif()

elseif(ANDROID)

# install でファイルをアプリに一式コピーする
# LINUX誤認防止で先に定義

elseif(EMSCRIPTEN AND NOT KRKRZ_EMSCRIPTEN_EMBED_RESOURCE)

# wasm: リソースは wasm へ埋め込まない (既定)。krkrz_web 側が preload バンドルで
# MEMFS /resource に upfront 配置し、エンジンは file://./resource/ から同期読みする
# (sdl3/environ/app.cpp の __EMSCRIPTEN__ 分岐)。バイナリがリソース非依存になり
# 案件横断で共有できる。よって resources ライブラリは作らない。
set(RESOURCE_LIB "")

elseif(EMSCRIPTEN)

# wasm には objcopy が使えないため、build 時にリソースを C 配列ソースへ変換して
# 埋め込む (cmake/Bin2C.cmake)。resource_table を消費する側は UNIX と同じ
# generic/app/objres.cpp をそのまま使う (シンボル名も objcopy 版と揃える)。
# end シンボルは作れないので、configure 時に file(SIZE) で得たサイズを
# 「start + サイズ」の定数式としてレジストリに焼き込む。

set(RESOURCE_OBJ_DIR ${CMAKE_BINARY_DIR}/resource_obj)
file(MAKE_DIRECTORY ${RESOURCE_OBJ_DIR})

set(REGISTRY_SOURCE_CONTENT "/* Auto-generated resource registry source */
#include <stddef.h>

/* Resource data arrays generated by cmake/Bin2C.cmake */
")
set(REGISTRY_ENTRIES "")
set(REGISTRY_COUNT 0)

foreach(RESOURCE ${RESOURCE_FILES})
    get_filename_component(NAME ${RESOURCE} NAME)
    string(REGEX REPLACE "[^a-zA-Z0-9]" "_" SYMBOL_NAME "${NAME}")
    set(C_FILE ${RESOURCE_OBJ_DIR}/${SYMBOL_NAME}.c)

    add_custom_command(
        OUTPUT ${C_FILE}
        COMMAND ${CMAKE_COMMAND}
            -DINPUT=${RESOURCE}
            -DOUTPUT=${C_FILE}
            -DSYMBOL=_binary_${SYMBOL_NAME}_start
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/Bin2C.cmake
        DEPENDS ${RESOURCE} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/Bin2C.cmake
        COMMENT "Embedding resource ${NAME} as C array"
    )
    list(APPEND RESOURCE_OBJECTS ${C_FILE})

    file(SIZE ${RESOURCE} RESOURCE_SIZE)
    set(REGISTRY_SOURCE_CONTENT "${REGISTRY_SOURCE_CONTENT}
extern const char _binary_${SYMBOL_NAME}_start[];
")
    set(REGISTRY_ENTRIES "${REGISTRY_ENTRIES}    { \"${NAME}\", _binary_${SYMBOL_NAME}_start, _binary_${SYMBOL_NAME}_start + ${RESOURCE_SIZE} },\n")
    math(EXPR REGISTRY_COUNT "${REGISTRY_COUNT} + 1")
endforeach()

# リソースレジストリソースファイルを出力
set(RESOURCE_REGISTRY_C ${RESOURCE_OBJ_DIR}/resource_registry.c)
set(REGISTRY_SOURCE_CONTENT "${REGISTRY_SOURCE_CONTENT}
/* Resource entry structure */
typedef struct {
    const char* name;
    const char* start;
    const char* end;
} ResourceEntry;

/* Resource table */
const ResourceEntry resource_table[] = {
${REGISTRY_ENTRIES}};

const size_t resource_count = ${REGISTRY_COUNT};

")
file(WRITE "${RESOURCE_REGISTRY_C}" "${REGISTRY_SOURCE_CONTENT}")
message(STATUS "Generated resource registry (emscripten): ${RESOURCE_REGISTRY_C}")

set(RESOURCE_LIB resources)

# リソースを含むライブラリを作成
add_library(${RESOURCE_LIB} STATIC ${RESOURCE_OBJECTS} ${RESOURCE_REGISTRY_C})
set_property(TARGET ${RESOURCE_LIB} PROPERTY LINKER_LANGUAGE C)

elseif(UNIX)

# objcopy でバイナリを埋め込む
# objcopy のコマンドを探す
find_program(OBJCOPY objcopy)

# リソースオブジェクト出力ディレクトリ
set(RESOURCE_OBJ_DIR ${CMAKE_BINARY_DIR}/resource_obj)
file(MAKE_DIRECTORY ${RESOURCE_OBJ_DIR})

# リソースレジストリソースファイルの内容を生成
set(REGISTRY_SOURCE_CONTENT "/* Auto-generated resource registry source */
#include <stddef.h>
#include <string.h>

/* External symbols generated by objcopy */
")
set(REGISTRY_ENTRIES "")
set(REGISTRY_COUNT 0)
# objcopy の BFD target を CPU アーキに合わせて選択する
# (-I binary で取り込んだ生データを ELF オブジェクトに変換する際の出力フォーマット)
# CACHE にしてしまうと configure をまたいでアーキの異なる値が焼き付いたまま残り
# (-O elf64-x86-64 なのに -B aarch64 のような食い違いが出る) ため、毎 configure で
# KRKRZ_TARGET_ARM / CMAKE_SIZEOF_VOID_P を見て再計算する。明示的に上書きしたい場合は
# -DOBJFORMAT=... / -DOBJARCH=... を指定する。
if (KRKRZ_TARGET_ARM)
    if (CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(OBJFORMAT_DEFAULT elf64-littleaarch64)
        set(OBJARCH_DEFAULT aarch64)
    else()
        set(OBJFORMAT_DEFAULT elf32-littlearm)
        set(OBJARCH_DEFAULT arm)
    endif()
else()
    if (CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(OBJFORMAT_DEFAULT elf64-x86-64)
        set(OBJARCH_DEFAULT i386:x86-64)
    else()
        set(OBJFORMAT_DEFAULT elf32-i386)
        set(OBJARCH_DEFAULT i386)
    endif()
endif()
if (NOT DEFINED OBJFORMAT)
    set(OBJFORMAT ${OBJFORMAT_DEFAULT})
endif()
if (NOT DEFINED OBJARCH)
    set(OBJARCH ${OBJARCH_DEFAULT})
endif()
message(STATUS "Resource objcopy: -O ${OBJFORMAT} -B ${OBJARCH}")

# 各バイナリをオブジェクトファイルに変換 & レジストリエントリ生成
foreach(RESOURCE ${RESOURCE_FILES})
    get_filename_component(NAME ${RESOURCE} NAME)
    set(OBJ_FILE ${RESOURCE_OBJ_DIR}/${NAME}.o)
    
    # ファイル名をシンボル名に変換（特殊文字を_に置換）
    string(REGEX REPLACE "[^a-zA-Z0-9]" "_" SYMBOL_NAME "${NAME}")
    string(REGEX REPLACE "[^a-zA-Z0-9]" "_" ORIG_NAME "${RESOURCE}")

    add_custom_command(
        OUTPUT ${OBJ_FILE}
        COMMAND ${OBJCOPY} -I binary -O ${OBJFORMAT} -B ${OBJARCH}
            --redefine-sym _binary_${ORIG_NAME}_start=_binary_${SYMBOL_NAME}_start
            --redefine-sym _binary_${ORIG_NAME}_end=_binary_${SYMBOL_NAME}_end
            --redefine-sym _binary_${ORIG_NAME}_size=_binary_${SYMBOL_NAME}_size
            ${RESOURCE} ${OBJ_FILE}
        DEPENDS ${RESOURCE}
        WORKING_DIRECTORY ${RESOURCE_DIR}
        COMMENT "Converting ${NAME} to object file"
    )

    list(APPEND RESOURCE_OBJECTS ${OBJ_FILE})

    # レジストリエントリを追加
    set(REGISTRY_SOURCE_CONTENT "${REGISTRY_SOURCE_CONTENT}
extern const char _binary_${SYMBOL_NAME}_start[];
extern const char _binary_${SYMBOL_NAME}_end[];
")
    set(REGISTRY_ENTRIES "${REGISTRY_ENTRIES}    { \"${NAME}\", _binary_${SYMBOL_NAME}_start, _binary_${SYMBOL_NAME}_end },\n")
    math(EXPR REGISTRY_COUNT "${REGISTRY_COUNT} + 1")
endforeach()

# リソースレジストリソースファイルを出力
set(RESOURCE_REGISTRY_C ${RESOURCE_OBJ_DIR}/resource_registry.c)
set(REGISTRY_SOURCE_CONTENT "${REGISTRY_SOURCE_CONTENT}
/* Resource entry structure */
typedef struct {
    const char* name;
    const char* start;
    const char* end;
} ResourceEntry;

/* Resource table */
const ResourceEntry resource_table[] = {
${REGISTRY_ENTRIES}};

const size_t resource_count = ${REGISTRY_COUNT};

")
file(WRITE "${RESOURCE_REGISTRY_C}" "${REGISTRY_SOURCE_CONTENT}")
message(STATUS "Generated resource registry: ${RESOURCE_REGISTRY_C}")

set(RESOURCE_LIB resources)

# リソースを含むライブラリを作成
add_library(${RESOURCE_LIB} STATIC ${RESOURCE_OBJECTS} ${RESOURCE_REGISTRY_C})
set_property(TARGET ${RESOURCE_LIB} PROPERTY LINKER_LANGUAGE C)

endif()

# ----------------------------------------------------
# executable

if(ANDROID)

# SDL applications need to be built as a shared library
function(add_executable TARGET)
	add_library(${TARGET} SHARED ${ARGN})
endfunction()

endif()

if(APPLE)

add_executable(${EXENAME} MACOSX_BUNDLE
	${KRKRZ_SRC} 
	${KRKRZ_SRC_OPENGL} 
	${KRKRZ_SRC_GENERIC} 
	${KRKRZ_SRC_SDL3}
	${KRKRZ_SRC_PLATFORM}
	${KRKRZ_SRC_ADD}
	${RESOURCE_FILES}
)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
	# Info.plist の版 (iOS は外枠がアプリの版を入れる)
	set_target_properties(${EXENAME} PROPERTIES
		MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
		MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
		MACOSX_BUNDLE_LONG_VERSION_STRING "${PROJECT_VERSION}")
endif()

else()

if (WIN32)
	# Windows では GUI サブシステム化し、起動時に親シェルのコンソールに attach する
	# (TVPAttachWindowsConsole())。CONSOLE サブシステムのままだと Git Bash / mintty
	# 経由で起動した場合に std ハンドルが winpty のパイプとなり、icline が要求する
	# 本物の Win32 console ハンドルを得られず REPL のエコー等が壊れるため。
	set(KRKRZ_SDL_EXE_TYPE WIN32)
else()
	set(KRKRZ_SDL_EXE_TYPE "")
endif()

add_executable(${EXENAME} ${KRKRZ_SDL_EXE_TYPE}
	${KRKRZ_SRC}
	${KRKRZ_SRC_OPENGL}
	${KRKRZ_SRC_GENERIC}
	${KRKRZ_SRC_SDL3}
	${KRKRZ_SRC_PLATFORM}
	${KRKRZ_SRC_ADD}
	${RC_FILE}
	${KRKRZ_VERSION_RC}
)

endif()

target_include_directories(${EXENAME} PRIVATE
	${KRKRZ_INC}
	${KRKRZ_INC_TVG_BRIDGE}
	${KRKRZ_INC_GENERIC}
	${KRKRZ_INC_SDL3}
	${KRKRZ_INC_PLATFORM}
	${JPEG_INCLUDE_DIR}
	${PICOJSON_INCLUDE_DIRS}
	${CMAKE_BINARY_DIR}          # 生成 krkrz_version.h
)

target_compile_definitions(${EXENAME} PRIVATE
	${KRKRZ_DEFINES}
	__GENERIC__
	TVP_DONT_AUTOLOAD_PROVINCE
	TVP_DONT_AUTOLOAD_MASK
	${KRKRZ_DEFINES_PLATFORM}
	${KRKRZ_DEFINES_OPENGL}
	${KRKRZ_DEFINES_DAP}
)

target_link_libraries( ${EXENAME} PRIVATE
	freetype
	${KRKRZ_LIB_GLYPHWARE}
	${JPEG_LIBRARIES}
	Ogg::ogg
	Vorbis::vorbis
	Vorbis::vorbisenc
	Vorbis::vorbisfile
	ZLIB::ZLIB
	oniguruma::onig
	PNG::PNG
	glm::glm
	$<IF:$<TARGET_EXISTS:Opus::opus>,Opus::opus,>
	$<IF:$<TARGET_EXISTS:movieplayer>,movieplayer,>
	${KRKRZ_LIB_REPL}
	${KRKRZ_LIB_SDL3}
	${KRKRZ_LIB_ELEMENTS}
	${KRKRZ_LIB_ADD}
	${KRKRZ_LIB_PLATFORM}
	${KRKRZ_LIB_DAP}
	${RESOURCE_LIB}
	$<$<AND:$<PLATFORM_ID:Windows>,$<BOOL:${KRKRZ_DESKTOP}>>:shell32>   # TVPExecuteProgram: ShellExecuteW (App Paths 解決)。 デスクトップのみ
	$<$<PLATFORM_ID:Linux>:${CMAKE_DL_LIBS}>   # dlopen (プラグイン、fontconfig)
)

# 外枠 (iOS など) がターゲット定義ディレクトリ内で処理したいこと
# (POST_BUILD コマンドなど add_custom_command(TARGET) は同一ディレクトリ限定) 用のフック。
# 外枠側で function(krkrz_platform_target_hook TARGET) を定義しておくと呼ばれる。
if(COMMAND krkrz_platform_target_hook)
	krkrz_platform_target_hook(${EXENAME})
endif()

# OS のフォントの一覧 (generic/environ/SystemFontListMac.cpp)
if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
	target_link_libraries(${EXENAME} PRIVATE "-framework CoreText" "-framework CoreFoundation")
endif()

# macOS の OpenGL ES は ANGLE (Metal バックエンド) で提供する。 macOS には
# OpenGL ES が無いため、 SDL3 は GLES コンテキスト要求時に EGL 経由で
# libGLESv2 / libEGL を実行時に dlopen する。 vcpkg の angle (overlay triplet で
# dylib 化) を Contents/Frameworks に同梱し、 パスは main.cpp が SDL のヒント
# (SDL_HINT_OPENGL_LIBRARY / SDL_HINT_EGL_LIBRARY) で渡す。
if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS" AND KRKRZ_USE_OPENGL)
	find_package(unofficial-angle CONFIG REQUIRED)
	set(_krkrz_angle_libs unofficial::angle::libEGL unofficial::angle::libGLESv2)
	if(TARGET unofficial::angle::libANGLE)
		get_target_property(_krkrz_angle_type unofficial::angle::libANGLE TYPE)
		if(_krkrz_angle_type STREQUAL "SHARED_LIBRARY")
			list(APPEND _krkrz_angle_libs unofficial::angle::libANGLE)
		endif()
	endif()
	set(_krkrz_fw_dir "$<TARGET_BUNDLE_CONTENT_DIR:${EXENAME}>/Frameworks")
	add_custom_command(TARGET ${EXENAME} POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E make_directory "${_krkrz_fw_dir}")
	foreach(_lib ${_krkrz_angle_libs})
		add_custom_command(TARGET ${EXENAME} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${_lib}>" "${_krkrz_fw_dir}/")
	endforeach()
	# libEGL → libGLESv2 の依存 (@rpath/...) を解決させる
	set_property(TARGET ${EXENAME} APPEND PROPERTY BUILD_RPATH "@executable_path/../Frameworks")
	set_property(TARGET ${EXENAME} APPEND PROPERTY INSTALL_RPATH "@executable_path/../Frameworks")
	# main.cpp がヒントに渡すファイル名 / 同梱するので ANGLE をライセンス一覧に載せる
	target_compile_definitions(${EXENAME} PRIVATE
		TVP_LICENSE_WITH_ANGLE
		KRKRZ_ANGLE_GLES_LIB="$<TARGET_FILE_NAME:unofficial::angle::libGLESv2>"
		KRKRZ_ANGLE_EGL_LIB="$<TARGET_FILE_NAME:unofficial::angle::libEGL>")
endif()

if(APPLE)
foreach(PLUGIN ${KRKRZ_DYNAMIC_PLUGINS})
	add_dependencies(${EXENAME} ${PLUGIN})
	add_custom_command(TARGET ${EXENAME} POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			$<TARGET_FILE:${PLUGIN}>
			"$<TARGET_FILE_DIR:${EXENAME}>/"
	)
endforeach()
endif()

# ----------------------------------------------------
# install

if (ANDROID)

elseif(SDL_SHARED)

	# KRKRZ_LIB_SDL3 はリンク用と「ランタイムライブラリの配布」用に共用しているが、
	# cycfi::elements / elements_modal などの静的ライブラリ (.lib/.a) は exe に
	# 静的リンクされるので配布・install 対象にしない。 SHARED (DLL/.so) のみ拾う。
	set(KRKRZ_LIB_SDL3_RUNTIME)
	foreach(LIB ${KRKRZ_LIB_SDL3})
		set(_lib_target ${LIB})
		get_target_property(_aliased ${_lib_target} ALIASED_TARGET)
		if(_aliased)
			set(_lib_target ${_aliased})
		endif()
		get_target_property(_lib_type ${_lib_target} TYPE)
		if(_lib_type STREQUAL "SHARED_LIBRARY")
			list(APPEND KRKRZ_LIB_SDL3_RUNTIME ${LIB})
		endif()
	endforeach()

	# 実行ディレクトリの場所にコピー
	foreach(LIB ${KRKRZ_LIB_SDL3_RUNTIME})
		add_custom_command(TARGET ${EXENAME} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different
				$<TARGET_FILE:${LIB}>
				$<TARGET_FILE_DIR:${EXENAME}>
		)
	endforeach()

	install(TARGETS ${EXENAME}
		RUNTIME DESTINATION .
		LIBRARY DESTINATION .
		BUNDLE DESTINATION .
	)

	if (NOT APPLE)
		# SDL3 の DLL も一緒にインストール
		foreach(LIB ${KRKRZ_LIB_SDL3_RUNTIME})
			install(FILES $<TARGET_FILE:${LIB}> DESTINATION .)
			if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
				# exe が NEEDED で引く soname (libSDL3.so.0) のリンクも置く
				install(FILES $<TARGET_SONAME_FILE:${LIB}> DESTINATION .)
			endif()
		endforeach()
	endif()

	if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
		# 同梱 SDL3 を exe と同じフォルダから確実に読ませる。
		# Steam 起動時は LD_LIBRARY_PATH の先頭に Steam ランタイムと /usr/lib が
		# 入るため、RUNPATH (LD_LIBRARY_PATH の後に探される) では SteamOS 側の
		# libSDL3 が勝ってしまう。LD_LIBRARY_PATH より先に探される DT_RPATH にする。
		set_target_properties(${EXENAME} PROPERTIES INSTALL_RPATH "\$ORIGIN")
		target_link_options(${EXENAME} PRIVATE "LINKER:--disable-new-dtags")
	endif()
	if (APPLE)
		# SDL3 は上の POST_BUILD で exe と同じ Contents/MacOS に置かれる。
		# build ツリーの exe は _deps/sdl3-build を指す絶対 RPATH で動くが、install 後は
		# それが消えて libSDL3.0.dylib を見つけられず起動しない。exe のフォルダを足す
		# (既存の @executable_path/../Frameworks は ANGLE 用)
		set_property(TARGET ${EXENAME} APPEND PROPERTY INSTALL_RPATH "@executable_path")
	endif()

else()

	install(TARGETS ${EXENAME}
			RUNTIME DESTINATION .
			BUNDLE DESTINATION .
	)

endif()

elseif(KRKRZ_VARIANT STREQUAL "WIN") # !SDL

# ----------------------------------------------------
# krkrz original win32 version
# ----------------------------------------------------

if (WIN32)
message("krkrz original based win32 executable")
else()
message(FATAL_ERROR "Unsupported platform")
endif()

# Track V-A: krmovie は exe へ直接統合 (win32/movie/*.cpp を KRKRZ_SRC_WIN32 に畳み込み、
# tp_stub 境界を撤去)。動画デコーダの movie-player (webm/VP8-9) だけ static lib として
# 取り込み PRIVATE リンクする (pl_mpeg はヘッダオンリで KRKRZ_INC_WIN32 に追加済み)。
if(NOT TARGET movieplayer)
	add_subdirectory(external/movie-player)
endif()

# WIN バリアントは d3dcompiler へ直接リンクする (BasicDrawDevice / VideoPresenterD3D /
# D3D11OverlayWindow)。 配布物が d3dcompiler_47.dll に依存するのはこの構成だけなので、
# 内蔵ライセンス一覧にもここでだけ載せる (licenses/manifest.json の "when" と対応)。
list(APPEND KRKRZ_DEFINES TVP_LICENSE_WITH_D3DCOMPILER)

# krkrz executable

# for LogImp.cpp
find_package(plog CONFIG)

# リソース埋め込み (WINVER)。既存の win32/vcproj/tvpwin32.rc は IDR_* の
# SysInitScript / messages / license / optiondesc を埋め込むが、Elements dialog 用の
# フォント (resource/*.otf,*.ttf) 等は含まない。SDL ブランチと同様に resource/ 配下を
# "BINARY" 型リソースとして生成 rc で埋め込み、TVPRegisterElementsFontsFromWinResources
# が EnumResourceNamesW("BINARY") で列挙して register_font_buffer で登録できるようにする。
# (RESOURCE_DIR / RESOURCE_FILES は SDL ブランチ内ローカルなのでここで再定義する。)
set(KRKRZ_RESOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/resource" CACHE PATH
    "リソースフォルダ (既定=エンジン同梱。タイトルのリソースフォルダで上書き可)")
set(RESOURCE_DIR ${KRKRZ_RESOURCE_DIR})
file(GLOB RESOURCE_FILES "${RESOURCE_DIR}/*")
krkrz_filter_resource_files(RESOURCE_FILES)
set(RC_FILE ${CMAKE_BINARY_DIR}/resources.rc)
file(WRITE ${RC_FILE} "")
foreach(RESOURCE ${RESOURCE_FILES})
    get_filename_component(NAME ${RESOURCE} NAME)
    file(APPEND ${RC_FILE} "${NAME} BINARY \"${RESOURCE}\"\n")
endforeach()
# resource 内容変更で .res を再生成させる (SDL ブランチ側と同趣旨)
set_source_files_properties(${RC_FILE} PROPERTIES OBJECT_DEPENDS "${RESOURCE_FILES}")

add_executable( ${EXENAME} WIN32
	${KRKRZ_SRC}
	${KRKRZ_SRC_OPENGL}
	${KRKRZ_SRC_WIN32}
	${KRKRZ_SRC_WIN32_SSE}
	${KRKRZ_SRC_WIN32_OPENGL}
	${KRKRZ_SRC_ADD}
	${RC_FILE}
	${KRKRZ_VERSION_RC}
)

target_include_directories( ${EXENAME} PRIVATE 
	${KRKRZ_INC}
	${KRKRZ_INC_TVG_BRIDGE}
	${KRKRZ_INC_WIN32} 
	${JPEG_INCLUDE_DIR}
	${PICOJSON_INCLUDE_DIRS}
	${CMAKE_BINARY_DIR}          # 生成 krkrz_version.h
)

target_compile_definitions( ${EXENAME} PRIVATE
	${KRKRZ_DEFINES}
	NO_STRICT
	__WINVER__
	TJS_DEBUG_DUMP_STRING
	TVP_REPORT_HW_EXCEPTION
	${KRKRZ_DEFINES_PLATFORM}
	${KRKRZ_DEFINES_OPENGL}
	${KRKRZ_DEFINES_DAP}
)

target_link_libraries( ${EXENAME} PRIVATE
	freetype
	${KRKRZ_LIB_GLYPHWARE}
	${JPEG_LIBRARIES}
	Ogg::ogg
	Opus::opus
	Vorbis::vorbis
	Vorbis::vorbisenc
	Vorbis::vorbisfile
	ZLIB::ZLIB
	oniguruma::onig
	PNG::PNG
	glm::glm
 	plog::plog
	d3d11
	dxgi
	d3dcompiler
	shlwapi
	shell32   # TVPExecuteProgram: ShellExecute (App Paths 解決)
	movieplayer
	${KRKRZ_LIB_REPL}
	${KRKRZ_LIB_ELEMENTS}
	${KRKRZ_LIB_ADD}
	${KRKRZ_LIB_DAP}
)

install(TARGETS ${EXENAME}
	DESTINATION .
)

endif() # KRKRZ_VARIANT

# ビルドしたプラグインを、install と同じ並び (exe の隣の ${PLUGIN_DIR}/) に出す。
# ビルドツリーの exe からそのまま読めるようにするため (以前は plugins/<名前>/<構成>/ に
# 出るだけで、exe の隣に手で置いた古いコピーが読まれ続けることがあった)。
# 本体はデータフォルダ → exe のフォルダ → ${PLUGIN_DIR}/ の順に探すので、exe の隣に
# 同名の DLL を残すとそちらが先に読まれる点に注意。macOS はバンドルへ POST_BUILD で
# 写しているので対象外。exe の無い LIB variant も対象外 (どの variant も exe はここまでに作る)。
if(TARGET ${EXENAME} AND NOT APPLE AND NOT ANDROID AND NOT EMSCRIPTEN)
foreach(PLUGIN ${KRKRZ_DYNAMIC_PLUGINS})
	set_target_properties(${PLUGIN} PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:${EXENAME}>/${PLUGIN_DIR}"
		LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:${EXENAME}>/${PLUGIN_DIR}"
	)
endforeach()
endif()

# 出力名の差し替え (KRKRZ_EXE_NAME)。LIB variant には exe ターゲットが無いので
# TARGET ガードを噛ませる。install(TARGETS) は generate 時の OUTPUT_NAME を
# 見るので、ここで後から設定しても配布物側にも効く。
if(KRKRZ_EXE_NAME AND TARGET ${EXENAME})
	set_target_properties(${EXENAME} PROPERTIES OUTPUT_NAME ${KRKRZ_EXE_NAME})
	message(STATUS "executable output name: ${KRKRZ_EXE_NAME} (target ${EXENAME})")
endif()

# ----------------------------------------------------
# エンジン設定 (-userconf) とバージョン情報 (-about) の画面
#   kzpocket (PocketJS) をリンクし、画面のデータ (userconf_ui/data/userconf.pkb) を exe に埋め込む。
# ----------------------------------------------------
if(KRKRZ_USERCONF AND TARGET ${EXENAME} AND TARGET glyphware)
	if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/kzpocket/CMakeLists.txt")
		set(_ucn_problem "external/kzpocket is missing (git submodule update --init)")
	endif()
	if(_ucn_problem)
		message(WARNING "krkrz: the -userconf screen is disabled: ${_ucn_problem}")
	else()
		if(NOT TARGET kzpocket)
			set(KZPOCKET_BUILD_SDL OFF CACHE BOOL "" FORCE)
			add_subdirectory(external/kzpocket EXCLUDE_FROM_ALL)
		endif()
		set(_ucn_pkb "${CMAKE_CURRENT_SOURCE_DIR}/common/base/userconf_ui/data/userconf.pkb")
		set(_ucn_c "${CMAKE_CURRENT_BINARY_DIR}/krkrz_userconf_pkb.c")
		file(SIZE "${_ucn_pkb}" _ucn_size)
		set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ucn_pkb}")
		file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/krkrz_userconf_pkb_size.c"
			CONTENT "extern const unsigned int krkrz_userconf_pkb_size;\nconst unsigned int krkrz_userconf_pkb_size = ${_ucn_size};\n")
		add_custom_command(OUTPUT "${_ucn_c}"
			COMMAND ${CMAKE_COMMAND} -DINPUT=${_ucn_pkb} -DOUTPUT=${_ucn_c} -DSYMBOL=krkrz_userconf_pkb
				-P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/Bin2C.cmake
			DEPENDS "${_ucn_pkb}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Bin2C.cmake" VERBATIM)
		target_sources(${EXENAME} PRIVATE "${_ucn_c}" "${CMAKE_CURRENT_BINARY_DIR}/krkrz_userconf_pkb_size.c")
		target_link_libraries(${EXENAME} PRIVATE kzpocket)
		target_compile_definitions(${EXENAME} PRIVATE KRKRZ_USERCONF TVP_LICENSE_WITH_POCKETJS)
		message(STATUS "krkrz: -userconf / -about screens (PocketJS)")
	endif()
endif()

# ----------------------------------------------------
# ライセンス文の配布同梱
#   - LICENSE → license.txt (配布物ルート)
#   - licenses/manifest.json の全エントリ → licenses/<slug>.txt
#     (本体内蔵テーブルと同じ収録内容をテキストとしても同梱する。
#      仕組みは doc/LicenseSystem.md 参照)
# ----------------------------------------------------
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE DESTINATION . RENAME license.txt)

# manifest 1 本ぶんのライセンス文を配布物へ書き出す。
#   _manifest  収録リスト (licenses/manifest.json)
#   _dest      DESTINATION (本体 = licenses / プラグイン = licenses/plugins)
#   _seen_var  既出 slug を溜める変数名。 同じ資材を複数の manifest が
#              挙げている場合 (ThorVG / minizip-ng 等) の重複同梱を防ぐ
function(krkrz_install_license_manifest _manifest _dest _seen_var)
	get_filename_component(_base "${_manifest}" DIRECTORY)
	file(READ "${_manifest}" _json)
	string(JSON _count LENGTH ${_json} entries)
	if(_count EQUAL 0)
		return()
	endif()
	# "when" 付き = 構成依存の同梱物 (例: Lottie ローダ有効時のみ入る JerryScript /
	# RapidJSON)。 対応マクロが実際に定義される構成でだけ書き出す。 生成物側
	# (BuiltinLicenses.cpp / LicensesGen.cpp) の #if defined(...) と同じ判定。
	# 本体は KRKRZ_DEFINES、 プラグインは自分で GLOBAL プロパティへ足す。
	get_property(_active GLOBAL PROPERTY KRKRZ_LICENSE_ACTIVE_MACROS)
	list(APPEND _active ${KRKRZ_DEFINES})
	set(_seen ${${_seen_var}})
	math(EXPR _last "${_count} - 1")
	foreach(_i RANGE ${_last})
		string(JSON _name GET ${_json} entries ${_i} name)
		string(JSON _file GET ${_json} entries ${_i} file)
		string(JSON _when ERROR_VARIABLE _when_err GET ${_json} entries ${_i} when)
		if(_when_err STREQUAL "NOTFOUND" AND NOT "${_when}" IN_LIST _active)
			continue()
		endif()
		string(TOLOWER "${_name}" _slug)
		string(REGEX REPLACE "[^a-z0-9.+_]+" "-" _slug "${_slug}")
		string(REGEX REPLACE "^-+" "" _slug "${_slug}")
		string(REGEX REPLACE "-+$" "" _slug "${_slug}")
		if("${_slug}" IN_LIST _seen)
			continue()
		endif()
		get_filename_component(_abs "${_base}/${_file}" ABSOLUTE)
		if(EXISTS "${_abs}")
			install(FILES "${_abs}" DESTINATION ${_dest} RENAME "${_slug}.txt")
			list(APPEND _seen "${_slug}")
		else()
			message(WARNING "license text not found: ${_name} (${_abs})")
		endif()
	endforeach()
	set(${_seen_var} "${_seen}" PARENT_SCOPE)
endfunction()

# 本体分 → licenses/
set(_KRKRZ_LIC_SEEN "")
krkrz_install_license_manifest(
	"${CMAKE_CURRENT_SOURCE_DIR}/licenses/manifest.json" licenses _KRKRZ_LIC_SEEN)

# プラグイン分 → licenses/plugins/ (プラグインごとには分けず一括)。
# 本体と同じ資材でも各プラグインの収録として別に出す (本体無しでプラグインだけ
# 配る構成でも成立させるため)。
set(_KRKRZ_LIC_SEEN_PLUGIN "")
foreach(_LIC_MANIFEST ${KRKRZ_PLUGIN_LICENSE_MANIFESTS})
	krkrz_install_license_manifest(
		"${_LIC_MANIFEST}" licenses/plugins _KRKRZ_LIC_SEEN_PLUGIN)
endforeach()

# ----------------------------------------------------
# tests (Phase 3: SIMD パリティテスト)
# ----------------------------------------------------
if (KRKRZ_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    enable_testing()
    add_subdirectory(tests)
endif()

# プラグインへ GPU を渡す口の試験用プラグイン (GPU モードのデスクトップビルドだけ。tests/gpuplugin)。
# 配布物に要らない DLL なので既定では作らない: -DKRKRZ_BUILD_GPU_PLUGIN_TEST=ON
option(KRKRZ_BUILD_GPU_PLUGIN_TEST "build the test plugin for the GPU plugin interface (tests/gpuplugin)" OFF)
if (KRKRZ_BUILD_GPU_PLUGIN_TEST AND KRKRZ_CANVAS_GPU AND TARGET ${EXENAME} AND NOT ANDROID AND NOT EMSCRIPTEN
    AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/gpuplugin/CMakeLists.txt")
    add_subdirectory(tests/gpuplugin)
    # macOS は本体のプラグインと同じくバンドルの Contents/MacOS (exe と同じフォルダ) に置く
    if (APPLE)
        set(_gputest_dir "$<TARGET_FILE_DIR:${EXENAME}>")
    else()
        set(_gputest_dir "$<TARGET_FILE_DIR:${EXENAME}>/${PLUGIN_DIR}")
    endif()
    set_target_properties(gputest PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${_gputest_dir}"
        LIBRARY_OUTPUT_DIRECTORY "${_gputest_dir}"
    )
endif()
