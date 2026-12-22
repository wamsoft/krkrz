# ----------------------------------------------------------------------------
# プラグインへ GPU を渡す口 (common/visual/GpuPluginIntf.h) の試験用プラグイン gputest
#
# GPU モード (KRKRZ_CANVAS_GPU) のビルドでだけ作る。本体の tp_stub (src/core/tp_stub) と
# 本体と同じ SDL3 をリンクする。試験スクリプトは data/startup.tjs:
#   krkrz64.exe src/core/tests/gpuplugin/data
# シェーダー (shaders/) を変えたら次で .inc を作り直す (shaders/ で実行):
#   python <kzgpu>/tools/gpushaderc.py builtin --raw --prefix GpuTest -o ../GpuTestShaders.inc shaders.json
#   python <kzgpu>/tools/gpushaderc.py builtin --raw --target dxil --symbol GpuTestShaderPackDXIL -o ../GpuTestShadersDXIL.inc shaders.json
#   python <kzgpu>/tools/gpushaderc.py builtin --raw --target msl --symbol GpuTestShaderPackMSL -o ../GpuTestShadersMSL.inc shaders.json
# ----------------------------------------------------------------------------
get_filename_component(KRKRZ_CORE_DIR ${CMAKE_CURRENT_LIST_DIR}/../.. ABSOLUTE)

add_library(gputest SHARED
	gputest.cpp
	${KRKRZ_CORE_DIR}/tp_stub/tp_stub.cpp
)
target_include_directories(gputest PRIVATE
	${CMAKE_CURRENT_LIST_DIR}
	${KRKRZ_CORE_DIR}/tp_stub
	${KRKRZ_KZGPU_DIR}/include/kzgpu   # GpuShaderPack.h (kzgpu)
)
target_compile_definitions(gputest PRIVATE __GENERIC__)
if (MSVC)
	target_compile_options(gputest PRIVATE /utf-8)
endif()
target_link_libraries(gputest PRIVATE SDL3::SDL3)
