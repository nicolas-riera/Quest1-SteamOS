// quest1_vlcfix: what VLC 3's libavcodec 58 (FFmpeg 4.4) needs from it for the v4l2m2m decoders (q1-vlc preloads it
// with libquest1_v4l2.so when it picks the hardware decoder, device/holo-steam-session.sh).
//
// The v4l2m2m decoder carries each packet's timestamp through the driver in the buffer's timestamp, converted with
// the codec context's pkt_timebase (else its time_base), and carries the packet's pts only. VLC gives libavcodec its
// own microsecond timestamps but sets neither base, and its MP4 demuxer gives a video track without a composition
// offset table no pts at all, only a dts: libavcodec's software decoders cope, the v4l2m2m ones gave every frame
// timestamp 0 (the base is 0/1) or the same pts. VLC then dropped every picture as one before the start ("buffer
// deadlock prevented", nothing shown: 2026-12-05, the user found VLC's hardware decoding "very bad").
// So before each packet: the context's pkt_timebase becomes VLC's tick (1/1000000) while it is unset, and a packet
// with no pts takes its dts (no composition offsets: the frames come in decoding order).
//
// No FFmpeg headers: the library is VLC's (libavcodec.so.58, libavutil.so.56, found where VLC loaded them), the
// context is reached through libavutil's options, and only AVPacket's pts and dts are read, the 2nd and 3rd fields
// of the structure in every version since FFmpeg 3.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>

#define EXPORT __attribute__((visibility("default")))
#define NOPTS INT64_MIN

typedef struct
{
	int num, den;
} rational;
struct packet_head
{
	void *buf;
	int64_t pts, dts;
};

static void *lib(const char *name)
{
	void *h = dlopen(name, RTLD_NOW | RTLD_NOLOAD);
	return h ? h : RTLD_NEXT;
}

EXPORT int avcodec_send_packet(void *ctx, const void *pkt)
{
	static int (*real)(void *, const void *);
	static int (*get_q)(void *, const char *, int, rational *);
	static int (*set_q)(void *, const char *, rational, int);
	if (!real) {
		*(void **)&get_q = dlsym(lib("libavutil.so.56"), "av_opt_get_q");
		*(void **)&set_q = dlsym(lib("libavutil.so.56"), "av_opt_set_q");
		*(void **)&real = dlsym(lib("libavcodec.so.58"), "avcodec_send_packet");
		if (!real)
			return -38; // AVERROR(ENOSYS)
	}
	rational tb = {0, 1};
	if (ctx && get_q && set_q && get_q(ctx, "pkt_timebase", 0, &tb) >= 0 && tb.num == 0)
		set_q(ctx, "pkt_timebase", (rational){1, 1000000}, 0);
	struct packet_head *p = (struct packet_head *)pkt; // VLC's own packet, made for this call
	if (p && p->pts == NOPTS)
		p->pts = p->dts;
	return real(ctx, pkt);
}
