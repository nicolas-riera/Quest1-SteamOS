// fast_inflate.h
// SPDX-License-Identifier: GPL-3.0-or-later
#include <zlib-ng.h>

#include <cstddef>

namespace venture::fast_inflate {
static_assert(offsetof(zng_stream, avail_in) == 8 && offsetof(zng_stream, total_in) == 16 && offsetof(zng_stream, next_out) == 24 &&
              offsetof(zng_stream, avail_out) == 32 && offsetof(zng_stream, total_out) == 40 && offsetof(zng_stream, msg) == 48 &&
              offsetof(zng_stream, state) == 56 && offsetof(zng_stream, zalloc) == 64 && offsetof(zng_stream, zfree) == 72 &&
              offsetof(zng_stream, opaque) == 80 && offsetof(zng_stream, data_type) == 88 && offsetof(zng_stream, adler) == 92);
static_assert(offsetof(zng_gz_header, time) == 8 && offsetof(zng_gz_header, xflags) == 16 && offsetof(zng_gz_header, os) == 20 &&
              offsetof(zng_gz_header, extra) == 24 && offsetof(zng_gz_header, extra_max) == 36 && offsetof(zng_gz_header, name) == 40 &&
              offsetof(zng_gz_header, comment) == 56 && offsetof(zng_gz_header, hcrc) == 68 && offsetof(zng_gz_header, done) == 72);
namespace {
zng_stream* ng(void* s) { return static_cast<zng_stream*>(s); }
}  // namespace
int init(void* s) { return zng_inflateInit(ng(s)); }
int init2(void* s, int bits) { return zng_inflateInit2(ng(s), bits); }
int step(void* s, int flush) { return zng_inflate(ng(s), flush); }
int end(void* s) { return zng_inflateEnd(ng(s)); }
int reset(void* s) { return zng_inflateReset(ng(s)); }
int reset_keep(void* s) { return zng_inflateResetKeep(ng(s)); }
int reset2(void* s, int bits) { return zng_inflateReset2(ng(s), bits); }
int set_dictionary(void* s, const unsigned char* bytes, unsigned size) { return zng_inflateSetDictionary(ng(s), bytes, size); }
int get_dictionary(void* s, unsigned char* bytes, unsigned* size) { return zng_inflateGetDictionary(ng(s), bytes, size); }
int prime(void* s, int bits, int value) { return zng_inflatePrime(ng(s), bits, value); }
int sync(void* s) { return zng_inflateSync(ng(s)); }
int sync_point(void* s) { return zng_inflateSyncPoint(ng(s)); }
int undermine(void* s, int yes) { return zng_inflateUndermine(ng(s), yes); }
int validate(void* s, int yes) { return zng_inflateValidate(ng(s), yes); }
int copy(void* to, void* from) { return zng_inflateCopy(ng(to), ng(from)); }
int get_header(void* s, void* header) { return zng_inflateGetHeader(ng(s), static_cast<zng_gz_header*>(header)); }
long mark(void* s) { return zng_inflateMark(ng(s)); }
unsigned long codes_used(void* s) { return zng_inflateCodesUsed(ng(s)); }
int uncompress(unsigned char* to, std::size_t* room, const unsigned char* from, std::size_t* size) { return zng_uncompress2(to, room, from, size); }
}  // namespace venture::fast_inflate
