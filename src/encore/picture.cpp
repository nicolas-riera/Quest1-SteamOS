// picture.cpp: see picture.h.
#include "picture.h"

#include <turbojpeg.h>
#include <webp/decode.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

static const int Largest = 4096;

//! To the size wanted: what stays in memory is what is shown.
static cairo_surface_t *smaller(cairo_surface_t *s, int w, int h)
{
	if (!s || cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(s);
		return nullptr;
	}
	const int pw = cairo_image_surface_get_width(s), ph = cairo_image_surface_get_height(s);
	if (pw < 1 || ph < 1 || pw > Largest || ph > Largest) {
		cairo_surface_destroy(s);
		return nullptr;
	}
	const double k = std::max(double(w) / pw, double(h) / ph);
	if (k >= 1)
		return s;
	const int nw = std::max(1, int(std::lround(pw * k))), nh = std::max(1, int(std::lround(ph * k)));
	cairo_surface_t *to = cairo_image_surface_create(cairo_image_surface_get_format(s), nw, nh);
	cairo_t *cr = cairo_create(to);
	cairo_scale(cr, double(nw) / pw, double(nh) / ph);
	cairo_set_source_surface(cr, s, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	return to;
}

static cairo_surface_t *webp(const std::vector<unsigned char> &b, int w, int h)
{
	WebPDecoderConfig c;
	if (!WebPInitDecoderConfig(&c) || WebPGetFeatures(b.data(), b.size(), &c.input) != VP8_STATUS_OK ||
	    c.input.has_animation || c.input.width > Largest || c.input.height > Largest)
		return nullptr;
	const double k = std::min(1.0, std::max(double(w) / c.input.width, double(h) / c.input.height));
	const int nw = std::max(1, int(std::lround(c.input.width * k))), nh = std::max(1, int(std::lround(c.input.height * k)));
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, nw, nh);
	// its own scaling: the whole picture is never in memory
	c.options.use_scaling = k < 1;
	c.options.scaled_width = nw, c.options.scaled_height = nh;
	c.output.colorspace = MODE_bgrA; // cairo's order on this CPU, premultiplied as it wants
	c.output.is_external_memory = 1;
	c.output.u.RGBA.rgba = cairo_image_surface_get_data(s);
	c.output.u.RGBA.stride = cairo_image_surface_get_stride(s);
	c.output.u.RGBA.size = size_t(c.output.u.RGBA.stride) * nh;
	const bool ok = WebPDecode(b.data(), b.size(), &c) == VP8_STATUS_OK;
	WebPFreeDecBuffer(&c.output);
	cairo_surface_mark_dirty(s);
	if (ok)
		return s;
	cairo_surface_destroy(s);
	return nullptr;
}

static cairo_surface_t *jpeg(const std::vector<unsigned char> &b, int w, int h)
{
	tjhandle t = tjInitDecompress();
	int pw = 0, ph = 0, sub, space, n = 0;
	cairo_surface_t *s = nullptr;
	if (t && tjDecompressHeader3(t, b.data(), b.size(), &pw, &ph, &sub, &space) == 0 && pw > 0 && ph > 0 && pw <= Largest && ph <= Largest) {
		const tjscalingfactor *f = tjGetScalingFactors(&n);
		int bw = pw, bh = ph;
		for (int i = 0; i < n; i++) { // the smallest of its own sizes that still covers
			const int sw = TJSCALED(pw, f[i]), sh = TJSCALED(ph, f[i]);
			if (sw >= w && sh >= h && sw < bw)
				bw = sw, bh = sh;
		}
		s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, bw, bh);
		if (tjDecompress2(t, b.data(), b.size(), cairo_image_surface_get_data(s), bw, cairo_image_surface_get_stride(s), bh, TJPF_BGRX, 0) &&
		    tjGetErrorCode(t) == TJERR_FATAL)
			cairo_surface_destroy(s), s = nullptr;
		else
			cairo_surface_mark_dirty(s);
	}
	tjDestroy(t);
	return s ? smaller(s, w, h) : nullptr;
}

cairo_surface_t *picture_load(const std::string &file, int w, int h)
{
	std::ifstream f(file, std::ios::binary);
	std::vector<unsigned char> b((std::istreambuf_iterator<char>(f)), {});
	if (b.size() < 16)
		return nullptr;
	if (!memcmp(b.data(), "RIFF", 4))
		return webp(b, w, h);
	if (b[0] == 0xff && b[1] == 0xd8)
		return jpeg(b, w, h);
	if (!memcmp(b.data(), "\x89PNG", 4)) {
		const auto side = [&](int at) { return b.size() > 24 ? unsigned(b[at] << 24 | b[at + 1] << 16 | b[at + 2] << 8 | b[at + 3]) : 0u; };
		if (side(16) < 1 || side(16) > unsigned(Largest) || side(20) < 1 || side(20) > unsigned(Largest))
			return nullptr;
		return smaller(cairo_image_surface_create_from_png(file.c_str()), w, h);
	}
	return nullptr;
}

bool picture_save_jpeg(cairo_surface_t *s, const std::string &file)
{
	cairo_surface_flush(s);
	tjhandle t = tjInitCompress();
	unsigned char *out = nullptr;
	unsigned long size = 0;
	bool ok = t && tjCompress2(t, cairo_image_surface_get_data(s), cairo_image_surface_get_width(s), cairo_image_surface_get_stride(s),
					 cairo_image_surface_get_height(s), TJPF_BGRX, &out, &size, TJSAMP_420, 88, 0) == 0;
	if (ok) { // no room left is a failure: a cut picture would stay Steam's for good
		std::ofstream f(file, std::ios::binary);
		ok = bool(f.write(reinterpret_cast<char *>(out), long(size)).flush());
	}
	tjFree(out);
	tjDestroy(t);
	return ok;
}
