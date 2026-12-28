// What a game unpacks through Android's zlib is unpacked by zlib-ng, which the engine has already for its APK (android/asset_inflater.cpp):
// a third of Pistol Whip's loading thread was zlib's inflate_fast (2026-12-28). To be included after zlib.h: the names of the inflate family then
// mean the functions below. inflateBack's are left to zlib: their streams are never one of these.
//
// The two libraries' streams are the same in memory up to data_type. After it zlib-ng has the check value in 4 bytes, where zlib leaves a gap
// before its 8: it is copied over. fast_inflate.cpp has the other half of the checks below: one file cannot include both libraries.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <zlib.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace venture::fast_inflate {
static_assert(offsetof(z_stream, avail_in) == 8 && offsetof(z_stream, total_in) == 16 && offsetof(z_stream, next_out) == 24 &&
              offsetof(z_stream, avail_out) == 32 && offsetof(z_stream, total_out) == 40 && offsetof(z_stream, msg) == 48 &&
              offsetof(z_stream, state) == 56 && offsetof(z_stream, zalloc) == 64 && offsetof(z_stream, zfree) == 72 &&
              offsetof(z_stream, opaque) == 80 && offsetof(z_stream, data_type) == 88 && offsetof(z_stream, adler) == 96);
static_assert(offsetof(gz_header, time) == 8 && offsetof(gz_header, xflags) == 16 && offsetof(gz_header, os) == 20 &&
              offsetof(gz_header, extra) == 24 && offsetof(gz_header, extra_max) == 36 && offsetof(gz_header, name) == 40 &&
              offsetof(gz_header, comment) == 56 && offsetof(gz_header, hcrc) == 68 && offsetof(gz_header, done) == 72);
int init(void* s);
int init2(void* s, int bits);
int step(void* s, int flush);
int end(void* s);
int reset(void* s);
int reset_keep(void* s);
int reset2(void* s, int bits);
int set_dictionary(void* s, const unsigned char* bytes, unsigned size);
int get_dictionary(void* s, unsigned char* bytes, unsigned* size);
int prime(void* s, int bits, int value);
int sync(void* s);
int sync_point(void* s);
int undermine(void* s, int yes);
int validate(void* s, int yes);
int copy(void* to, void* from);
int get_header(void* s, void* header);
long mark(void* s);
unsigned long codes_used(void* s);
int uncompress(unsigned char* to, std::size_t* room, const unsigned char* from, std::size_t* size);

inline int kept(z_stream* s, int result) {
  std::uint32_t check;
  std::memcpy(&check, reinterpret_cast<const char*>(s) + 92, sizeof check);
  s->adler = check;
  return result;
}
}  // namespace venture::fast_inflate

inline int quick_inflateInit_(z_stream* s, const char*, int) { return venture::fast_inflate::kept(s, venture::fast_inflate::init(s)); }
inline int quick_inflateInit2_(z_stream* s, int bits, const char*, int) { return venture::fast_inflate::kept(s, venture::fast_inflate::init2(s, bits)); }
inline int quick_inflate(z_stream* s, int flush) { return venture::fast_inflate::kept(s, venture::fast_inflate::step(s, flush)); }
inline int quick_inflateEnd(z_stream* s) { return venture::fast_inflate::end(s); }
inline int quick_inflateReset(z_stream* s) { return venture::fast_inflate::kept(s, venture::fast_inflate::reset(s)); }
inline int quick_inflateResetKeep(z_stream* s) { return venture::fast_inflate::kept(s, venture::fast_inflate::reset_keep(s)); }
inline int quick_inflateReset2(z_stream* s, int bits) { return venture::fast_inflate::kept(s, venture::fast_inflate::reset2(s, bits)); }
inline int quick_inflateSetDictionary(z_stream* s, const unsigned char* bytes, unsigned size) { return venture::fast_inflate::kept(s, venture::fast_inflate::set_dictionary(s, bytes, size)); }
inline int quick_inflateGetDictionary(z_stream* s, unsigned char* bytes, unsigned* size) { return venture::fast_inflate::get_dictionary(s, bytes, size); }
inline int quick_inflatePrime(z_stream* s, int bits, int value) { return venture::fast_inflate::prime(s, bits, value); }
inline int quick_inflateSync(z_stream* s) { return venture::fast_inflate::sync(s); }
inline int quick_inflateSyncPoint(z_stream* s) { return venture::fast_inflate::sync_point(s); }
inline int quick_inflateUndermine(z_stream* s, int yes) { return venture::fast_inflate::undermine(s, yes); }
inline int quick_inflateValidate(z_stream* s, int yes) { return venture::fast_inflate::validate(s, yes); }
inline int quick_inflateCopy(z_stream* to, z_stream* from) {
  const int result = venture::fast_inflate::copy(to, from);
  if (result == Z_OK) to->adler = from->adler;
  return result;
}
inline int quick_inflateGetHeader(z_stream* s, gz_header* header) { return venture::fast_inflate::get_header(s, header); }
inline long quick_inflateMark(z_stream* s) { return venture::fast_inflate::mark(s); }
inline unsigned long quick_inflateCodesUsed(z_stream* s) { return venture::fast_inflate::codes_used(s); }
inline int quick_uncompress2(unsigned char* to, uLongf* room, const unsigned char* from, uLong* size) {
  static_assert(sizeof(uLong) == sizeof(std::size_t));
  return venture::fast_inflate::uncompress(to, room, from, size);
}

#define inflateInit_ quick_inflateInit_
#define inflateInit2_ quick_inflateInit2_
#define inflate quick_inflate
#define inflateEnd quick_inflateEnd
#define inflateReset quick_inflateReset
#define inflateResetKeep quick_inflateResetKeep
#define inflateReset2 quick_inflateReset2
#define inflateSetDictionary quick_inflateSetDictionary
#define inflateGetDictionary quick_inflateGetDictionary
#define inflatePrime quick_inflatePrime
#define inflateSync quick_inflateSync
#define inflateSyncPoint quick_inflateSyncPoint
#define inflateUndermine quick_inflateUndermine
#define inflateValidate quick_inflateValidate
#define inflateCopy quick_inflateCopy
#define inflateGetHeader quick_inflateGetHeader
#define inflateMark quick_inflateMark
#define inflateCodesUsed quick_inflateCodesUsed
#define uncompress2 quick_uncompress2
