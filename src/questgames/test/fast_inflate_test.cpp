// fast_inflate_test.cpp: hle/libz/fast_inflate.h against zlib itself, side by side: what comes out, how much of each side is used by the end, the
// check value, the codes of errors. tests/test_encore_inflate.py builds it for arm64 with the libraries of a built engine and runs it in qemu.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <zlib.h>

#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

namespace real {  // zlib's own, before the names change
int start(z_stream* s, int bits) { return inflateInit2(s, bits); }
int step(z_stream* s, int flush) { return inflate(s, flush); }
int end(z_stream* s) { return inflateEnd(s); }
int dictionary(z_stream* s, const Bytef* d, uInt n) { return inflateSetDictionary(s, d, n); }
}  // namespace real
#include "hle/libz/fast_inflate.h"

using Bytes = std::vector<unsigned char>;
static std::mt19937 any(1);
#define CHECK(c) ((c) ? (void)0 : (std::printf("line %d\n", __LINE__), std::exit(1)))

static Bytes data(int kind, std::size_t n) {
  Bytes b(n);
  for (std::size_t i = 0; i < n; ++i)
    b[i] = kind == 0 ? any() : kind == 1 ? "the same few words, "[i % 20] : kind == 2 ? (i ? b[i - 1 - any() % std::min<std::size_t>(i, 40)] : 7) : any() % 4 ? b[i / 2] : any();
  return b;
}
static Bytes packed(const Bytes& b, int bits, int level, const Bytes* words) {
  z_stream s{};
  CHECK(deflateInit2(&s, level, Z_DEFLATED, bits, 8, Z_DEFAULT_STRATEGY) == Z_OK);
  if (words) CHECK(deflateSetDictionary(&s, words->data(), words->size()) == Z_OK);
  Bytes out(deflateBound(&s, b.size()) + 64);
  s.next_in = const_cast<Bytef*>(b.data()), s.avail_in = b.size(), s.next_out = out.data(), s.avail_out = out.size();
  CHECK(deflate(&s, Z_FINISH) == Z_STREAM_END);
  out.resize(s.total_out);
  deflateEnd(&s);
  return out;
}
struct Result { int code; Bytes out; uLong in, check; };
// In pieces of any size, as a game reads its files; `quick`: ours. `turn`: a copy takes over in the middle, or the stream starts again
template <class Start, class Step, class End, class Words>
static Result unpack(const Bytes& from, std::size_t room, int bits, const Bytes* words, unsigned pieces, int turn, Start start, Step step, End end, Words give) {
  std::mt19937 size(pieces);
  z_stream one{}, other{}, *s = &one;
  CHECK(start(s, bits) == Z_OK);
  Result r{Z_OK, Bytes(room + 1), 0, 0};
  std::size_t in = 0, out = 0;
  if (words && bits < 0) CHECK(give(s, words->data(), words->size()) == Z_OK);
  for (int still = 0; still < 3;) {
    s->next_in = const_cast<Bytef*>(from.data() + in), s->avail_in = std::min<std::size_t>(pieces ? size() % pieces : ~0u, from.size() - in);
    s->next_out = r.out.data() + out, s->avail_out = std::min<std::size_t>(pieces ? size() % (2 * pieces) : ~0u, r.out.size() - out);
    const uInt a = s->avail_in, b = s->avail_out;
    r.code = step(s, Z_NO_FLUSH);
    in += a - s->avail_in, out += b - s->avail_out;
    if (r.code == Z_NEED_DICT && words) { CHECK(give(s, words->data(), words->size()) == Z_OK); continue; }
    if (r.code != Z_OK && r.code != Z_BUF_ERROR) break;
    still = a == s->avail_in && b == s->avail_out && in == from.size() ? still + 1 : 0;
    if (turn == 1 && out > room / 2) {
      CHECK(inflateCopy(&other, s) == Z_OK && other.adler == s->adler && inflateEnd(s) == Z_OK);
      s = &other, turn = 0;
    }
  }
  CHECK(s->total_out == out);  // (total_in lacks the head of a stream that asks for its dictionary, in both)
  r.out.resize(out), r.in = s->total_in, r.check = s->adler;
  CHECK(end(s) == Z_OK && !s->state);
  return r;
}

int main() {
  const auto start = [](z_stream* s, int bits) { return inflateInit2(s, bits); };
  const auto step = [](z_stream* s, int f) { return inflate(s, f); };
  const auto end = [](z_stream* s) { return inflateEnd(s); };
  const auto give = [](z_stream* s, const Bytef* d, uInt n) { return inflateSetDictionary(s, d, n); };
  int tried = 0;
  const Bytes words = data(1, 3000);
  for (int kind = 0; kind < 4; ++kind)
    for (std::size_t n : {0, 1, 100, 5000, 70000, 300000})
      for (int bits : {-15, 15, 31, -9, 12})
        for (int level : {1, 6, 9})
          for (unsigned pieces : {0u, 7u, 300u, 40000u}) {
            if (n == 300000 && pieces == 7) continue;
            const Bytes b = data(kind, n);
            const bool dictionary = bits != 31 && n == 5000;
            Bytes p = packed(b, bits, level, dictionary ? &words : nullptr);
            const int open = bits == 31 && pieces == 300 ? 47 : bits;  // 47: zlib's or gzip's, whichever it is
            const auto a = unpack(p, n, open, dictionary ? &words : nullptr, pieces, 0, real::start, real::step, real::end, real::dictionary);
            const auto q = unpack(p, n, open, dictionary ? &words : nullptr, pieces, tried % 3 == 1, start, step, end, give);
            CHECK(a.code == Z_STREAM_END && q.code == Z_STREAM_END && a.out == b && q.out == b && a.in == q.in);
            CHECK(bits < 0 || a.check == q.check);
            // cut short, and with a wrong byte: an end of the same kind, and never more than there is
            if (p.size() > 30) {
              Bytes c(p.begin(), p.end() - 9);
              CHECK(unpack(c, n, open, dictionary ? &words : nullptr, pieces, 0, start, step, end, give).code == Z_BUF_ERROR);
              p[p.size() - 2] ^= 0x10;
              const auto x = unpack(p, n, open, dictionary ? &words : nullptr, pieces, 0, real::start, real::step, real::end, real::dictionary);
              const auto y = unpack(p, n, open, dictionary ? &words : nullptr, pieces, 0, start, step, end, give);
              CHECK(bits < 0 || (x.code == Z_DATA_ERROR && y.code == Z_DATA_ERROR));
            }
            ++tried;
          }
  // started again, whole buffers at once, the header of a gzip
  z_stream s{};
  const Bytes b = data(2, 50000), p = packed(b, 15, 6, nullptr);
  CHECK(inflateInit(&s) == Z_OK && s.adler == 1);
  for (int i = 0; i < 3; ++i) {
    Bytes o(b.size());
    s.next_in = const_cast<Bytef*>(p.data()), s.avail_in = p.size(), s.next_out = o.data(), s.avail_out = o.size();
    CHECK(inflate(&s, Z_FINISH) == Z_STREAM_END && o == b && s.adler == adler32(1, b.data(), b.size()));
    CHECK((i ? inflateReset2(&s, 15) : inflateReset(&s)) == Z_OK && !s.total_out);
  }
  CHECK(inflateEnd(&s) == Z_OK && inflate(&s, 0) == Z_STREAM_ERROR && inflateEnd(&s) == Z_STREAM_ERROR);
  Bytes o(b.size());
  uLong room = o.size(), size = p.size();
  CHECK(uncompress2(o.data(), &room, p.data(), &size) == Z_OK && o == b && room == b.size() && size == p.size());
  std::printf("%d cases, the same as zlib\n", tried);
}
