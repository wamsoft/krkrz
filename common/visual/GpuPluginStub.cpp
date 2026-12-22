//---------------------------------------------------------------------------
// プラグインへ GPU (SDL_GPU) を渡す口: GPU モードでも OpenGL ES 版でもないビルド用
// (関数はあり、GPU が無いことを返す。GPU モードの実装は common/visual/gpu/GpuPluginIntf.cpp、
//  OpenGL ES 版は 2D メッシュの描画だけを実装した common/visual/opengl/GpuPluginGL.cpp)
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include "GpuPluginIntf.h"

void * TVPGpuGetDevice() { return nullptr; }
tjs_uint32 TVPGpuGetShaderFormats() { return 0; }
bool TVPGpuGetTextureInfo( const tTJSVariant *, tTVPGpuTextureInfo * ) { return false; }
bool TVPGpuGetCurrentTarget( tTVPGpuTextureInfo * ) { return false; }
void * TVPGpuBeginExternal() { return nullptr; }
void TVPGpuEndExternal() {}
void * TVPGpuCreateMesh2DTexture( tjs_uint, tjs_uint, tjs_uint32 ) { return nullptr; }
bool TVPGpuUpdateMesh2DTexture( void *, tjs_uint, tjs_uint, tjs_uint, tjs_uint, const void *, tjs_int, tjs_uint32 ) { return false; }
void TVPGpuReleaseMesh2DTexture( void * ) {}
bool TVPGpuDrawMesh2D( const tTVPGpuMesh2DBatch * ) { return false; }
const void * TVPGpuGetHostApi() { return nullptr; }
