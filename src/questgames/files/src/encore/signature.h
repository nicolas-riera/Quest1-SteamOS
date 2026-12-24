// Who signed an APK, checked as Android checks it (APK Signature Scheme v3 or v2, else the JAR signature): the
// certificate is what an update has to share with what is installed. Self-contained (zlib and OpenSSL), so that
// tests/test_encore.py compiles it alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pkcs7.h>
#include <openssl/x509.h>
#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace encore::signature {
namespace detail {
inline void require(bool ok, const char* what) {
  if (!ok) throw std::runtime_error(std::string("APK signature: ") + what);
}

// A cursor over the length-prefixed values of the signing block.
struct Bytes {
  std::string_view s;
  bool empty() const { return s.empty(); }
  std::uint64_t number(int width) {
    require(s.size() >= std::size_t(width), "cut short");
    std::uint64_t v = 0;
    for (int i = 0; i < width; ++i) v |= std::uint64_t(static_cast<unsigned char>(s[i])) << (8 * i);
    s.remove_prefix(width);
    return v;
  }
  std::uint32_t u32() { return std::uint32_t(number(4)); }
  Bytes take(std::uint64_t n) {
    require(n <= s.size(), "cut short");
    const Bytes out{s.substr(0, n)};
    s.remove_prefix(n);
    return out;
  }
  Bytes prefixed() { return take(u32()); }
};

struct Digest {
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx{EVP_MD_CTX_new(), EVP_MD_CTX_free};
  explicit Digest(const EVP_MD* md) { require(ctx && EVP_DigestInit_ex(ctx.get(), md, nullptr) == 1, "no digest"); }
  void add(const void* data, std::size_t n) { require(EVP_DigestUpdate(ctx.get(), data, n) == 1, "digest"); }
  void add(std::string_view s) { add(s.data(), s.size()); }
  std::string end() {
    unsigned char out[EVP_MAX_MD_SIZE];
    unsigned n = 0;
    require(EVP_DigestFinal_ex(ctx.get(), out, &n) == 1, "digest");
    return std::string(reinterpret_cast<char*>(out), n);
  }
};
inline std::string hash(const EVP_MD* md, std::string_view s) {
  Digest d(md);
  d.add(s);
  return d.end();
}
inline std::string hex(std::string_view s) {
  std::string out;
  for (unsigned char c : s) out += "0123456789abcdef"[c >> 4], out += "0123456789abcdef"[c & 15];
  return out;
}

struct File {
  std::ifstream in;
  std::uint64_t size = 0;
  explicit File(const std::filesystem::path& p) : in(p, std::ios::binary), size(std::filesystem::file_size(p)) {
    require(bool(in), "cannot be read");
  }
  std::string read(std::uint64_t at, std::uint64_t n) {
    require(at <= size && n <= size - at, "cut short");
    std::string out(n, 0);
    in.clear();
    in.seekg(std::streamoff(at));
    in.read(out.data(), std::streamsize(n));
    require(std::uint64_t(in.gcount()) == n, "cannot be read");
    return out;
  }
};

struct Layout {
  std::uint64_t block = 0, cd = 0, cd_size = 0, eocd = 0;  // block: where the signing block starts, cd when there is none
  std::map<std::uint32_t, std::string> schemes;            // the block's values by their id
};
inline Layout layout(File& f) {
  Layout l;
  const auto tail_size = std::min<std::uint64_t>(f.size, 65557);
  const auto tail = f.read(f.size - tail_size, tail_size);
  const auto at = tail.rfind(std::string_view("PK\5\6", 4));
  require(at != tail.npos && tail.size() - at >= 22, "not a ZIP archive");
  l.eocd = f.size - tail_size + at;
  Bytes end{std::string_view(tail).substr(at + 12)};
  l.cd_size = end.u32();
  l.cd = end.u32();
  require(l.cd != 0xffffffffu && l.cd <= l.eocd && l.cd_size == l.eocd - l.cd, "not an APK's ZIP");
  l.block = l.cd;
  if (l.cd < 32) return l;
  const auto foot = f.read(l.cd - 24, 24);
  if (std::string_view(foot).substr(8) != "APK Sig Block 42") return l;
  const auto size = Bytes{foot}.number(8);
  require(size >= 24 && size <= l.cd - 8 && size < (64u << 20), "the signing block");
  l.block = l.cd - size - 8;
  const auto block = f.read(l.block, size + 8 - 24);
  Bytes b{block};
  require(b.number(8) == size, "the signing block");
  while (!b.empty()) {
    auto pair = b.take(b.number(8));
    const auto id = pair.u32();
    l.schemes[id] = std::string(pair.s);
  }
  return l;
}

inline const EVP_MD* digest_of(std::uint32_t algorithm) {
  switch (algorithm) {
    case 0x0101: case 0x0103: case 0x0201: case 0x0301: return EVP_sha256();
    case 0x0102: case 0x0104: case 0x0202: return EVP_sha512();
    default: return nullptr;  // fs-verity's kinds: never the only one
  }
}

// The digest of everything but the signing block, by chunks of 1 MiB, as the scheme defines it.
inline std::string contents(File& f, const Layout& l, const EVP_MD* md) {
  constexpr std::uint64_t chunk = 1 << 20;
  std::string digests;
  std::uint32_t count = 0;
  const auto add = [&](std::string_view data) {
    Digest d(md);
    const std::uint32_t n = std::uint32_t(data.size());
    const unsigned char head[5] = {0xa5, static_cast<unsigned char>(n), static_cast<unsigned char>(n >> 8),
                                   static_cast<unsigned char>(n >> 16), static_cast<unsigned char>(n >> 24)};
    d.add(head, 5);
    d.add(data);
    digests += d.end();
    ++count;
  };
  for (const auto [from, to] : {std::pair{std::uint64_t(0), l.block}, std::pair{l.cd, l.eocd}})
    for (auto at = from; at < to; at += chunk) add(f.read(at, std::min(chunk, to - at)));
  auto eocd = f.read(l.eocd, f.size - l.eocd);  // as if the signing block were not there
  for (int i = 0; i < 4; ++i) eocd[16 + i] = char(l.block >> (8 * i));
  for (std::size_t at = 0; at < eocd.size(); at += chunk) add(std::string_view(eocd).substr(at, chunk));
  Digest top(md);
  const unsigned char head[5] = {0x5a, static_cast<unsigned char>(count), static_cast<unsigned char>(count >> 8),
                                 static_cast<unsigned char>(count >> 16), static_cast<unsigned char>(count >> 24)};
  top.add(head, 5);
  top.add(digests);
  return top.end();
}

inline bool verifies(std::uint32_t algorithm, std::string_view key_der, std::string_view data, std::string_view sig) {
  const auto* p = reinterpret_cast<const unsigned char*>(key_der.data());
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(d2i_PUBKEY(nullptr, &p, long(key_der.size())), EVP_PKEY_free);
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  EVP_PKEY_CTX* pk = nullptr;
  if (!key || !ctx || EVP_DigestVerifyInit(ctx.get(), &pk, digest_of(algorithm), nullptr, key.get()) != 1) return false;
  if (algorithm == 0x0101 || algorithm == 0x0102)
    if (EVP_PKEY_CTX_set_rsa_padding(pk, RSA_PKCS1_PSS_PADDING) != 1 || EVP_PKEY_CTX_set_rsa_pss_saltlen(pk, -1) != 1) return false;
  return EVP_DigestVerify(ctx.get(), reinterpret_cast<const unsigned char*>(sig.data()), sig.size(),
                          reinterpret_cast<const unsigned char*>(data.data()), data.size()) == 1;
}

inline std::string public_key(std::string_view certificate) {
  const auto* p = reinterpret_cast<const unsigned char*>(certificate.data());
  std::unique_ptr<X509, decltype(&X509_free)> x(d2i_X509(nullptr, &p, long(certificate.size())), X509_free);
  require(bool(x), "a certificate");
  unsigned char* out = nullptr;
  const int n = i2d_X509_PUBKEY(X509_get_X509_PUBKEY(x.get()), &out);
  require(n > 0, "a certificate");
  std::string s(reinterpret_cast<char*>(out), std::size_t(n));
  OPENSSL_free(out);
  return s;
}

// The certificates of a v2 or v3 block, every one of its signatures and the contents checked. Empty: no signer for Android 10.
inline std::set<std::string> block_signers(File& f, const Layout& l, const std::string& value, bool v3) {
  std::set<std::string> certificates;
  Bytes whole{value};
  auto signers = whole.prefixed();
  while (!signers.empty()) {
    auto signer = signers.prefixed();
    auto signed_data = signer.prefixed();
    std::uint32_t min = 0, max = 0x7fffffff;
    if (v3) min = signer.u32(), max = signer.u32();
    auto signatures = signer.prefixed();
    const auto key = signer.prefixed().s;
    if (min > 29 || max < 29) continue;
    auto data = signed_data;
    auto digests = data.prefixed();
    auto certs = data.prefixed();
    std::map<std::uint32_t, std::string_view> wanted;
    while (!digests.empty()) {
      auto d = digests.prefixed();
      const auto id = d.u32();
      wanted[id] = d.prefixed().s;
    }
    int checked = 0;
    while (!signatures.empty()) {
      auto s = signatures.prefixed();
      const auto id = s.u32();
      const auto bytes = s.prefixed().s;
      if (!digest_of(id)) continue;
      require(verifies(id, key, signed_data.s, bytes), "does not verify");
      require(wanted.contains(id) && wanted[id] == contents(f, l, digest_of(id)), "the file was changed after it was signed");
      ++checked;
    }
    require(checked > 0, "no known algorithm");
    require(!certs.empty(), "no certificate");
    const auto cert = certs.prefixed().s;
    require(public_key(cert) == key, "the certificate is not the signer's");
    certificates.insert(std::string(cert));
  }
  return certificates;
}

struct Entry {
  std::uint64_t offset = 0, compressed = 0, size = 0;
  unsigned method = 0;
};
inline std::map<std::string, Entry> entries(File& f, const Layout& l) {
  require(l.cd_size < (64u << 20), "too many files");
  const auto cd = f.read(l.cd, l.cd_size);
  Bytes b{cd};
  std::map<std::string, Entry> out;
  while (!b.empty()) {
    require(b.u32() == 0x02014b50, "the ZIP directory");
    b.take(6);
    Entry e;
    e.method = unsigned(b.number(2));
    b.take(8);
    e.compressed = b.u32();
    e.size = b.u32();
    const auto name = b.number(2), extra = b.number(2), comment = b.number(2);
    b.take(8);
    e.offset = b.u32();
    const std::string n(b.take(name).s);
    b.take(extra + comment);
    require(out.emplace(n, e).second, "a file is twice in the APK");
  }
  return out;
}
inline void stream(File& f, const Entry& e, const std::function<void(std::string_view)>& sink) {
  Bytes head{std::string_view()};
  const auto local = f.read(e.offset, 30);
  head.s = local;
  require(head.u32() == 0x04034b50, "a ZIP header");
  head.take(22);
  const auto name = head.number(2), extra = head.number(2);
  std::uint64_t at = e.offset + 30 + name + extra, left = e.compressed, made = 0;
  require(e.method == 0 || e.method == 8, "a compression");
  z_stream z{};
  if (e.method == 8) require(inflateInit2(&z, -MAX_WBITS) == Z_OK, "zlib");
  struct End {
    z_stream* z;
    ~End() { if (z) inflateEnd(z); }
  } end{e.method == 8 ? &z : nullptr};
  std::string out(1 << 16, 0);
  int state = Z_OK;
  while (left) {
    const auto in = f.read(at, std::min<std::uint64_t>(left, 1 << 16));
    at += in.size(), left -= in.size();
    if (e.method == 0) {
      made += in.size();
      sink(in);
      continue;
    }
    z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.data()));
    z.avail_in = uInt(in.size());
    do {
      z.next_out = reinterpret_cast<Bytef*>(out.data());
      z.avail_out = uInt(out.size());
      state = inflate(&z, Z_NO_FLUSH);
      require(state == Z_OK || state == Z_STREAM_END || state == Z_BUF_ERROR, "damaged");
      const auto n = out.size() - z.avail_out;
      made += n;
      require(made <= e.size, "damaged");
      sink(std::string_view(out).substr(0, n));
    } while (z.avail_out == 0 && state != Z_STREAM_END);
  }
  require(made == e.size, "damaged");
}
inline std::string content(File& f, const Entry& e) {
  require(e.size < (32u << 20), "a signature file is too large");
  std::string s;
  stream(f, e, [&](std::string_view part) { s += part; });
  return s;
}

inline std::string base64(std::string_view s) {
  std::string out(4 * ((s.size() + 2) / 3) + 1, 0);
  const int n = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()), reinterpret_cast<const unsigned char*>(s.data()), int(s.size()));
  out.resize(std::size_t(n));
  return out;
}
// The sections of a JAR manifest or signature file: "Key: value" lines, a long one going on after a space; an empty line ends one.
inline std::vector<std::map<std::string, std::string>> sections(std::string_view text) {
  std::vector<std::map<std::string, std::string>> out;
  std::map<std::string, std::string> now;
  std::string line;
  const auto close = [&] {
    if (!line.empty()) {
      const auto colon = line.find(": ");
      require(colon != line.npos, "a manifest line");
      require(now.emplace(line.substr(0, colon), line.substr(colon + 2)).second, "a manifest key twice");
      line.clear();
    }
  };
  for (std::size_t at = 0; at < text.size();) {
    auto end = text.find_first_of("\r\n", at);
    if (end == text.npos) end = text.size();
    const auto part = text.substr(at, end - at);
    at = end + (text.substr(end, 2) == "\r\n" ? 2 : 1);
    if (part.starts_with(' ')) {
      line += part.substr(1);
      continue;
    }
    close();
    if (!part.empty()) {
      line = part;
    } else if (!now.empty()) {
      out.push_back(std::move(now));
      now.clear();
    }
  }
  close();
  if (!now.empty()) out.push_back(std::move(now));
  return out;
}
inline const EVP_MD* stated(const std::map<std::string, std::string>& section, const std::string& suffix, std::string& value) {
  for (const auto& [name, md] : {std::pair{"SHA-256", EVP_sha256()}, {"SHA-512", EVP_sha512()}, {"SHA1", EVP_sha1()}, {"SHA-1", EVP_sha1()}})
    if (const auto i = section.find(name + suffix); i != section.end()) return value = i->second, md;
  return nullptr;
}

// The JAR signature (v1): each .SF signed by the key beside it, the .SF holding the manifest's digest, the manifest every
// file's. `v2`: whether the .SF says that the APK had a newer signature, which somebody has then taken out.
inline std::set<std::string> jar_signers(File& f, const Layout& l) {
  const auto all = entries(f, l);
  const auto manifest_entry = all.find("META-INF/MANIFEST.MF");
  require(manifest_entry != all.end(), "the APK is not signed");
  const auto manifest = content(f, manifest_entry->second);
  std::set<std::string> certificates;
  for (const auto& [name, entry] : all) {
    if (!name.starts_with("META-INF/") || !name.ends_with(".SF") || name.find('/', 9) != name.npos) continue;
    const auto base = name.substr(0, name.size() - 3);
    auto block = all.find(base + ".RSA");
    if (block == all.end()) block = all.find(base + ".EC");
    if (block == all.end()) block = all.find(base + ".DSA");
    require(block != all.end(), "the APK is not signed");
    const auto sf = content(f, entry), der = content(f, block->second);
    const auto* p = reinterpret_cast<const unsigned char*>(der.data());
    std::unique_ptr<PKCS7, decltype(&PKCS7_free)> p7(d2i_PKCS7(nullptr, &p, long(der.size())), PKCS7_free);
    std::unique_ptr<BIO, decltype(&BIO_free)> in(BIO_new_mem_buf(sf.data(), int(sf.size())), BIO_free);
    require(p7 && in && PKCS7_type_is_signed(p7.get()) &&
                PKCS7_verify(p7.get(), nullptr, nullptr, in.get(), nullptr, PKCS7_BINARY | PKCS7_NOVERIFY) == 1,
            "does not verify");
    std::unique_ptr<STACK_OF(X509), void (*)(STACK_OF(X509)*)> who(PKCS7_get0_signers(p7.get(), nullptr, 0),
                                                                   [](STACK_OF(X509) * s) { sk_X509_free(s); });
    require(who && sk_X509_num(who.get()) > 0, "no certificate");
    for (int i = 0; i < sk_X509_num(who.get()); ++i) {
      unsigned char* out = nullptr;
      const int n = i2d_X509(sk_X509_value(who.get(), i), &out);
      require(n > 0, "a certificate");
      certificates.insert(std::string(reinterpret_cast<char*>(out), std::size_t(n)));
      OPENSSL_free(out);
    }
    const auto parts = sections(sf);
    require(!parts.empty(), "an empty signature file");
    require(!parts[0].contains("X-Android-APK-Signed"), "its newer signature was taken out");
    std::string value;
    const auto* md = stated(parts[0], "-Digest-Manifest", value);
    require(md && base64(hash(md, manifest)) == value, "the list of its files was changed");
  }
  require(!certificates.empty(), "the APK is not signed");
  std::map<std::string, std::map<std::string, std::string>> listed;
  for (auto& s : sections(manifest))
    if (const auto i = s.find("Name"); i != s.end()) {
      const auto name = i->second;
      require(listed.emplace(name, std::move(s)).second, "a file is listed twice");
    }
  for (const auto& [name, entry] : all) {
    if (name.starts_with("META-INF/") || name.ends_with('/')) continue;
    const auto i = listed.find(name);
    require(i != listed.end(), "a file is not signed");
    std::string value;
    const auto* md = stated(i->second, "-Digest", value);
    require(md != nullptr, "a file is not signed");
    Digest d(md);
    stream(f, entry, [&](std::string_view part) { d.add(part); });
    require(base64(d.end()) == value, "the file was changed after it was signed");
  }
  return certificates;
}
}  // namespace detail

// The SHA-256 of the certificate(s) that signed `apk`, in hex; throws when the APK is not signed or was changed since.
inline std::string certificate(const std::filesystem::path& apk) {
  using namespace detail;
  File f(apk);
  const auto l = layout(f);
  std::set<std::string> signers;
  if (const auto v3 = l.schemes.find(0xf05368c0); v3 != l.schemes.end()) signers = block_signers(f, l, v3->second, true);
  if (const auto v2 = l.schemes.find(0x7109871a); signers.empty() && v2 != l.schemes.end())
    signers = block_signers(f, l, v2->second, false);
  if (signers.empty()) signers = jar_signers(f, l);
  std::string out;
  for (const auto& c : signers) out += hex(hash(EVP_sha256(), c));
  return out;
}
}  // namespace encore::signature
