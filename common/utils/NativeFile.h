/**
 * FILE ポインタを扱う極シンプルな実装
 */


#ifndef __NATIVE_FILE_H__
#define __NATIVE_FILE_H__

#include <stdio.h>

#ifndef __WINVER__
#include "CharacterSet.h"
#endif

class NativeFile {
	FILE* fp_;

public:
	NativeFile() : fp_(NULL) {}

	~NativeFile() {
		Close();
	}

	bool Open( const tjs_char* filename, const tjs_char* mode ) {
		Close();
#if defined(__WINVER__) || defined(_WIN32)
		// Windows の narrow fopen はパスを ANSI コードページとして解釈するため、
		// UTF-8 に変換して渡す下の経路だと非 ASCII を含むパス (日本語の
		// ユーザ名や OneDrive のフォルダ名等) で必ず失敗する。
		// その影響で krkr.console.log が無言で書かれなくなるので、
		// SDL3 ビルドでも Windows なら wide 版を使う。
		fp_ = _wfopen((const wchar_t*)filename, (const wchar_t*)mode);
		return fp_ != NULL;
#else
		fp_ = NULL;
		tjs_string wname(filename);
		tjs_string wmode(mode);
		std::string nname, nmode;
		if( TVPUtf16ToUtf8(nname, wname) && TVPUtf16ToUtf8(nmode, wmode) ) {
			fp_ = fopen( nname.c_str(), nmode.c_str() );
		}
		return fp_ != NULL;
#endif
	}

	tjs_int Seek( tjs_int offset, int base ) {
		return fseek( fp_, offset, base );
	}

	tjs_int Tell() {
		return ftell( fp_ );
	}
	bool IsOpen() const {
		return fp_ != NULL;
	}

	void Close() {
		if( fp_ ) {
			fclose(fp_);
			fp_ = NULL;
		}
	}

	size_t Write( const void* buf, size_t size ) {
		return fwrite( buf, 1, size, fp_ );
	}

	size_t Read( void* buf, size_t size ) {
		return fread( buf, 1, size, fp_ );
	}

	void Flush() {
		fflush(fp_);
	}
};

#endif // __NATIVE_FILE_H__

