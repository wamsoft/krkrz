//---------------------------------------------------------------------------
// kzgpu (SDL_GPU 共通部) を吉里吉里Z につなぐ
//
// kzgpu はエンジン固有の機構を直接呼ばず、ホストのフック (GpuHost.h) を通す。
// ここで吉里吉里Z のログ・例外・ストレージ・起動オプションを登録する。
//   -gpudriver=<name>                       SDL_GPU のドライバ (vulkan / direct3d12 / metal ...)
//   -gpushaderpack=<storage>[;<storage>...] ユーザーのシェーダーパック。無ければ
//                                           canvas_shaders.kzgs (データ → exe の隣)
//   -gpushadercollect=<フォルダ>             パックに無いシェーダーのソースを書き出す
//---------------------------------------------------------------------------
#include "tjsCommHead.h"

#include "GpuHost.h"
#include "StorageIntf.h"
#include "UtilStreams.h"
#include "SysInitIntf.h"
#include "MsgIntf.h"
#include "DebugIntf.h"
#include "LogIntf.h"
#include "CharacterSet.h"

#include <string>
#include <vector>

using namespace TVPGpu;

namespace {

ttstr ToTTStr( const std::string& s )
{
	tjs_string w;
	TVPUtf8ToUtf16( w, s );
	return ttstr( w );
}

std::string ToUtf8( const ttstr& s )
{
	std::string out;
	TVPUtf16ToUtf8( out, s.AsStdString() );
	return out;
}

void HostLog( LogLevel level, const std::string& message )
{
	switch( level ) {
	case LogLevel::Debug: TVPLOG_DEBUG( "{}", message.c_str() ); break;
	case LogLevel::Info:  TVPLOG_INFO( "{}", message.c_str() ); break;
	case LogLevel::Warn:  TVPLOG_WARNING( "{}", message.c_str() ); break;
	case LogLevel::Error: TVPLOG_ERROR( "{}", message.c_str() ); break;
	}
}

void HostFatal( const std::string& message )
{
	TVPThrowExceptionMessage( ToTTStr( message ).c_str() );
}

bool HostReadFile( const std::string& path, std::vector<uint8_t>& out )
{
	ttstr name = ToTTStr( path );
	try {
		ttstr placed = TVPGetPlacedPath( name );
		tTVPStreamHolder st( placed.IsEmpty() ? name : placed, TJS_BS_READ );
		tjs_uint64 size = st->GetSize();
		out.resize( (size_t)size );
		if( size && st->Read( out.data(), (tjs_uint)size ) != size ) {
			TVPAddLog( ttstr( TJS_W("GPU shader pack: read error: ") ) + name );
			return false;
		}
		return true;
	} catch( ... ) {
		return false;
	}
}

bool HostWriteFile( const std::string& path, const void* data, size_t size )
{
	try {
		tTVPStreamHolder st( ToTTStr( path ), TJS_BS_WRITE );
		if( size ) st->Write( data, (tjs_uint)size );
		return true;
	} catch( ... ) {
		return false;
	}
}

std::vector<std::string> HostUserShaderPacks()
{
	std::vector<std::string> names;
	tTJSVariant val;
	if( TVPGetCommandLine( TJS_W("-gpushaderpack"), &val ) ) {
		ttstr s( val );
		const tjs_char* p = s.c_str();
		ttstr cur;
		for( ; *p; p++ ) {
			if( *p == TJS_W(';') ) { if( !cur.IsEmpty() ) names.push_back( ToUtf8( cur ) ); cur.Clear(); }
			else cur += *p;
		}
		if( !cur.IsEmpty() ) names.push_back( ToUtf8( cur ) );
	} else {
		static const ttstr def( TJS_W("canvas_shaders.kzgs") );
		if( TVPIsExistentStorage( def ) ) names.push_back( ToUtf8( def ) );
		else {
			ttstr besideExe = TVPGetAppPath() + def;
			if( TVPIsExistentStorage( besideExe ) ) names.push_back( ToUtf8( besideExe ) );
		}
	}
	return names;
}

std::string HostShaderCollectDir()
{
	tTJSVariant val;
	if( !TVPGetCommandLine( TJS_W("-gpushadercollect"), &val ) ) return std::string();
	ttstr dir( val );
	if( dir.IsEmpty() ) return std::string();
	if( dir.GetLastChar() != TJS_W('/') && dir.GetLastChar() != TJS_W('\\') ) dir += TJS_W("/");
	dir = TVPNormalizeStorageName( dir );
	TVPCreateFolders( TVPGetLocallyAccessibleName( dir ) );
	return ToUtf8( dir );
}

void HostConfigureDevice( DeviceCreateParams& params )
{
	tTJSVariant val;
	if( TVPGetCommandLine( TJS_W("-gpudriver"), &val ) ) params.driver = ToUtf8( ttstr( val ) );
}

void SetupGpuHost()
{
	HostHooks h;
	h.log = HostLog;
	h.fatal = HostFatal;
	h.readFile = HostReadFile;
	h.writeFile = HostWriteFile;
	h.userShaderPacks = HostUserShaderPacks;
	h.shaderCollectDir = HostShaderCollectDir;
	h.configureDevice = HostConfigureDevice;
	SetHostHooks( h );
}

// 起動の準備段階で登録する。この時点ではまだ起動オプションを読めないので、
// オプションを見るフックはどれも呼ばれたときに読む (デバイスは DrawDevice / Canvas の生成時に作られる)
tTVPAtStart AtStart( TVP_ATSTART_PRI_PREPARE, SetupGpuHost );

} // namespace
