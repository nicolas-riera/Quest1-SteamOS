// json.h: the lines encore-cli and encore-setup write, one JSON object each. A reader only, for what they contain.
#pragma once
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

struct Json {
	enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
	bool boolean = false;
	double number = 0;
	std::string text;
	std::vector<Json> items;
	std::map<std::string, Json> fields;

	const Json &operator[](const std::string &key) const
	{
		static const Json none;
		auto i = fields.find(key);
		return i == fields.end() ? none : i->second;
	}
	bool has(const std::string &key) const { return fields.count(key) != 0; }
	explicit operator bool() const { return kind == Bool ? boolean : kind != Null; }

	//! The value of a whole line; Null when it is not JSON (a program's own message among the lines).
	static Json parse(const std::string &s)
	{
		Reader r{s};
		Json v;
		if (!r.value(v, 0) || (r.space(), r.at != s.size()))
			return Json();
		return v;
	}

private:
	struct Reader {
		const std::string &s;
		size_t at = 0;

		void space()
		{
			while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '\n' || s[at] == '\r'))
				at++;
		}
		bool take(char c)
		{
			space();
			return at < s.size() && s[at] == c && ++at;
		}
		bool word(const char *w)
		{
			std::string t(w);
			return s.compare(at, t.size(), t) == 0 && (at += t.size());
		}
		bool hex(unsigned &out)
		{
			if (at + 4 > s.size())
				return false;
			out = 0;
			for (int i = 0; i < 4; i++) {
				char c = s[at++];
				int d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
				if (d < 0)
					return false;
				out = out * 16 + d;
			}
			return true;
		}
		static void utf8(std::string &o, unsigned c)
		{
			if (c < 0x80)
				o += char(c);
			else if (c < 0x800)
				o += char(0xc0 | c >> 6), o += char(0x80 | (c & 63));
			else if (c < 0x10000)
				o += char(0xe0 | c >> 12), o += char(0x80 | (c >> 6 & 63)), o += char(0x80 | (c & 63));
			else
				o += char(0xf0 | c >> 18), o += char(0x80 | (c >> 12 & 63)), o += char(0x80 | (c >> 6 & 63)),
				    o += char(0x80 | (c & 63));
		}
		bool string(std::string &o)
		{
			if (!take('"'))
				return false;
			while (at < s.size()) {
				char c = s[at++];
				if (c == '"')
					return true;
				if (c != '\\') {
					o += c;
					continue;
				}
				if (at >= s.size())
					return false;
				c = s[at++];
				unsigned u, low;
				switch (c) {
				case 'n': o += '\n'; break;
				case 't': o += '\t'; break;
				case 'r': o += '\r'; break;
				case 'b': case 'f': break;
				case 'u':
					if (!hex(u))
						return false;
					if (u >= 0xd800 && u < 0xdc00 && word("\\u") && hex(low) && low >= 0xdc00 && low < 0xe000)
						u = 0x10000 + ((u - 0xd800) << 10) + (low - 0xdc00);
					utf8(o, u >= 0xd800 && u < 0xe000 ? 0xfffd : u);
					break;
				default: o += c;
				}
			}
			return false;
		}
		bool value(Json &v, int depth)
		{
			space();
			if (at >= s.size() || depth > 32)
				return false;
			char c = s[at];
			if (c == '"')
				return v.kind = String, string(v.text);
			if (c == '{') {
				v.kind = Object;
				at++;
				if (take('}'))
					return true;
				do {
					std::string key;
					space();
					if (!string(key) || !take(':') || !value(v.fields[key], depth + 1))
						return false;
				} while (take(','));
				return take('}');
			}
			if (c == '[') {
				v.kind = Array;
				at++;
				if (take(']'))
					return true;
				do {
					v.items.emplace_back();
					if (!value(v.items.back(), depth + 1))
						return false;
				} while (take(','));
				return take(']');
			}
			if (word("true"))
				return v.kind = Bool, v.boolean = true;
			if (word("false"))
				return v.kind = Bool, true;
			if (word("null"))
				return true;
			char *end;
			v.number = strtod(s.c_str() + at, &end);
			v.kind = Number;
			size_t n = end - (s.c_str() + at);
			at += n;
			return n != 0;
		}
	};
};
