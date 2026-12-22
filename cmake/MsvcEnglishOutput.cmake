#---------------------------------------------------------------------------
# MSVC の /showIncludes を英語に固定する (ninja のヘッダ依存の記録漏れ対策)
#
# ninja は cl の /showIncludes の行を、configure 時に測った接頭辞
# (rules.ninja の msvc_deps_prefix。例 "Note: including file:") で見分ける。
# cl の表示言語は VSLANG (無ければ OS / VS の表示言語) で決まるので、configure した
# 環境とビルドする環境で言語が違うと接頭辞が一致せず、ヘッダ依存が 1 つも
# 記録されない (ヘッダを変えても依存する cpp が再コンパイルされない)。
#
# そこで次の 2 段で、どの経路でビルドしても英語に揃える:
#   1. project() より前に include する … 環境変数 VSLANG=1033 を立てる。
#      configure 中のコンパイラ検出 (接頭辞の測定) が英語になる
#   2. project() の後で krkrz_msvc_english_output() を呼ぶ … コンパイラを
#      `cmake -E env VSLANG=1033` 経由で起動する (CMAKE_<LANG>_COMPILER_LAUNCHER)。
#      cmake --build / make / ninja 直叩き / IDE のどれでも、ビルド時の出力が英語になる
#
# 接頭辞は build ディレクトリに焼かれて再 configure でも測り直さないので、以前に
# 日本語で測った build ディレクトリには警告を出す (直し方は doc/WindowsBuildDeps.md)。
#---------------------------------------------------------------------------
if(CMAKE_HOST_WIN32)
	set(ENV{VSLANG} 1033)
endif()

function(krkrz_msvc_english_output)
	if(NOT MSVC OR NOT CMAKE_GENERATOR MATCHES "Ninja")
		return()
	endif()
	foreach(lang C CXX)
		# 既に launcher が決まっている (上位の CMakeLists / 利用者の指定) ときは触らない
		if(NOT DEFINED CMAKE_${lang}_COMPILER_LAUNCHER)
			set(CMAKE_${lang}_COMPILER_LAUNCHER "${CMAKE_COMMAND};-E;env;VSLANG=1033" PARENT_SCOPE)
		endif()
		if(CMAKE_${lang}_CL_SHOWINCLUDES_PREFIX AND
		   NOT CMAKE_${lang}_CL_SHOWINCLUDES_PREFIX MATCHES "^Note: ")
			message(WARNING
				"${lang} の /showIncludes の接頭辞が英語ではありません (\"${CMAKE_${lang}_CL_SHOWINCLUDES_PREFIX}\")。"
				"以前に日本語の環境で configure した build ディレクトリで、このままではヘッダの依存が記録されません。"
				"${CMAKE_BINARY_DIR}/CMakeFiles/*-msvc* を消して configure し直してください (doc/WindowsBuildDeps.md)")
		endif()
	endforeach()
endfunction()
