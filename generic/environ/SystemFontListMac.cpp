//---------------------------------------------------------------------------
// macOS の OS フォントの一覧 (SystemFontList.cpp から使う)
//
// CoreText のヘッダは tjs のヘッダと名前がぶつかりうるので、 ここだけ分けて素の型で渡す。
//---------------------------------------------------------------------------
#include "SystemFontListMac.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

//---------------------------------------------------------------------------
// .ttc の各書体の PostScript 名を書体番号の順に返す。 .ttc でなければ空。
// CoreText は書体番号を教えないので、 PostScript 名で突き合わせる
std::vector<std::string> TVPReadTtcPostScriptNames(const char *path)
{
	std::vector<std::string> names;
	struct tFile {
		FILE *f;
		~tFile() { if(f) std::fclose(f); }
		bool Read(uint32_t pos, void *buf, size_t n) {
			return std::fseek(f, (long)pos, SEEK_SET) == 0 && std::fread(buf, 1, n, f) == n;
		}
	} file = { std::fopen(path, "rb") };
	if(!file.f) return names;
	auto u16 = [](const uint8_t *p) { return (uint32_t)(p[0] << 8 | p[1]); };
	auto u32 = [](const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; };

	uint8_t head[12];
	if(!file.Read(0, head, 12) || std::memcmp(head, "ttcf", 4) != 0) return names;
	uint32_t count = u32(head + 8);
	if(count == 0 || count > 256) return names;
	std::vector<uint8_t> offsets(count * 4);
	if(!file.Read(12, offsets.data(), offsets.size())) return names;

	names.resize(count);
	for(uint32_t i = 0; i < count; i++) {
		uint32_t base = u32(&offsets[i * 4]);
		uint8_t dir[12];
		if(!file.Read(base, dir, 12)) continue;
		std::vector<uint8_t> tables(u16(dir + 4) * 16);
		if(tables.empty() || !file.Read(base + 12, tables.data(), tables.size())) continue;
		for(size_t t = 0; t < tables.size(); t += 16) {
			if(std::memcmp(&tables[t], "name", 4) != 0) continue;
			uint32_t pos = u32(&tables[t + 8]), len = u32(&tables[t + 12]);
			if(len < 6 || len > 4 * 1024 * 1024) break;
			std::vector<uint8_t> tab(len);
			if(!file.Read(pos, tab.data(), len)) break;
			uint32_t records = u16(&tab[2]), strings = u16(&tab[4]);
			for(uint32_t r = 0; r < records && 6 + (r + 1) * 12 <= len; r++) {
				const uint8_t *rec = &tab[6 + r * 12];
				if(u16(rec + 6) != 6) continue;	// 6 = PostScript 名
				uint32_t slen = u16(rec + 8), soff = strings + u16(rec + 10);
				if(soff + slen > len) continue;
				bool wide = u16(rec) != 1;	// Macintosh 以外は UTF-16BE。 PostScript 名は ASCII だけ
				std::string s;
				for(uint32_t k = wide ? 1 : 0; k < slen; k += wide ? 2 : 1) s += (char)tab[soff + k];
				if(!s.empty()) { names[i] = s; break; }
			}
			break;
		}
	}
	return names;
}

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if defined(__APPLE__) && TARGET_OS_OSX
#include <CoreFoundation/CoreFoundation.h>
#include <CoreText/CoreText.h>
#include <cmath>
#include <climits>
#include <map>

namespace {

template<class T> struct tRef {	// CF の参照を持つ
	T v;
	explicit tRef(T p) : v(p) {}
	~tRef() { if(v) CFRelease(v); }
	tRef(const tRef &) = delete;
	tRef &operator=(const tRef &) = delete;
};

std::string ToUtf8(CFTypeRef ref)
{
	if(!ref || CFGetTypeID(ref) != CFStringGetTypeID()) return std::string();
	CFStringRef s = (CFStringRef)ref;
	std::vector<char> buf(CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1);
	return CFStringGetCString(s, buf.data(), (CFIndex)buf.size(), kCFStringEncodingUTF8) ? std::string(buf.data()) : std::string();
}

// 標準の書体 (太さ・幅が普通で斜めでない) からの遠さ
double Distance(CTFontDescriptorRef d)
{
	tRef<CFTypeRef> t(CTFontDescriptorCopyAttribute(d, kCTFontTraitsAttribute));
	if(!t.v || CFGetTypeID(t.v) != CFDictionaryGetTypeID()) return 10;
	auto get = [&](CFStringRef key) {
		double x = 0;
		CFTypeRef n = CFDictionaryGetValue((CFDictionaryRef)t.v, key);
		if(n && CFGetTypeID(n) == CFNumberGetTypeID()) CFNumberGetValue((CFNumberRef)n, kCFNumberDoubleType, &x);
		return std::fabs(x);
	};
	return get(kCTFontWeightTrait) + get(kCTFontWidthTrait) * 2 + get(kCTFontSlantTrait) * 4;
}

struct tBest { double distance; std::string localized, path, postscript; };

} // namespace

void TVPEnumerateMacSystemFonts(std::vector<tTVPMacFontEntry> &out)
{
	tRef<CTFontCollectionRef> col(CTFontCollectionCreateFromAvailableFonts(nullptr));
	if(!col.v) return;
	tRef<CFArrayRef> list(CTFontCollectionCreateMatchingFontDescriptors(col.v));
	if(!list.v) return;

	// family ごとに標準の書体を 1 つ選ぶ
	std::map<std::string, tBest> families;
	for(CFIndex i = 0, n = CFArrayGetCount(list.v); i < n; i++) {
		CTFontDescriptorRef d = (CTFontDescriptorRef)CFArrayGetValueAtIndex(list.v, i);
		tRef<CFTypeRef> fam(CTFontDescriptorCopyAttribute(d, kCTFontFamilyNameAttribute));
		std::string name = ToUtf8(fam.v);
		if(name.empty() || name[0] == '.') continue;	// . で始まるのは OS の内部用
		double distance = Distance(d);
		auto it = families.find(name);
		if(it != families.end() && it->second.distance <= distance) continue;

		tRef<CFTypeRef> url(CTFontDescriptorCopyAttribute(d, kCTFontURLAttribute));
		UInt8 path[PATH_MAX];
		if(!url.v || CFGetTypeID(url.v) != CFURLGetTypeID() ||
			!CFURLGetFileSystemRepresentation((CFURLRef)url.v, true, path, sizeof(path))) continue;
		tRef<CFTypeRef> ps(CTFontDescriptorCopyAttribute(d, kCTFontNameAttribute));
		tRef<CFTypeRef> loc(CTFontDescriptorCopyLocalizedAttribute(d, kCTFontFamilyNameAttribute, nullptr));
		families[name] = tBest{ distance, ToUtf8(loc.v), (const char *)path, ToUtf8(ps.v) };
	}

	std::map<std::string, std::vector<std::string>> ttc;
	for(const auto &kv : families) {
		const tBest &b = kv.second;
		auto it = ttc.find(b.path);
		if(it == ttc.end()) it = ttc.emplace(b.path, TVPReadTtcPostScriptNames(b.path.c_str())).first;
		int index = 0;
		if(!it->second.empty()) {
			index = -1;
			for(size_t i = 0; i < it->second.size(); i++)
				if(it->second[i] == b.postscript) { index = (int)i; break; }
			if(index < 0) continue;	// 番号が分からないまま登録すると別の書体が開く
		}
		out.push_back({ kv.first, b.path, index });
		if(!b.localized.empty() && b.localized != kv.first) out.push_back({ b.localized, b.path, index });
	}
}
#endif
