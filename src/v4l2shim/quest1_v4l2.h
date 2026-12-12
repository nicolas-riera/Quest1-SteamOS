// quest1_v4l2: the two halves of libquest1_v4l2.so. quest1_v4l2.c has the hooks (ioctl, mmap, close) and the
// encoder; quest1_vdec.c the decoder, reached through these.
#pragma once
#include <stddef.h>
#include <sys/types.h>

struct q1dec;

struct q1dec *q1dec_find(int fd);  // a decoder fd already tracked
struct q1dec *q1dec_adopt(int fd); // an fd not seen yet: tracked if it is the venus decoder
int q1dec_ioctl(struct q1dec *d, unsigned long req, void *arg);
void *q1dec_mmap(struct q1dec *d, void *addr, size_t len, int prot, int flags, off_t off);
void q1dec_closing(struct q1dec *d); // before close()
void q1vr_fd_closed(int fd);         // after close(): vrlink's gate lets go of what it queued for that socket
void q1dec_forget(struct q1dec *d);  // after close()
int q1dec_close_async(struct q1dec *d, int fd); // 1 if the close was taken over (done in the background)
struct pollfd;
int q1dec_poll(struct q1dec *d, struct pollfd *fd, int timeout_ms); // poll() on a decoder fd alone
int q1dec_client_fd(unsigned i); // the client's own fd of frame buffer i of its low-latency decoder, -1 if none
void q1dec_client_submits(void); // vrlink submitted a frame to vrcompositor (its renderer is up)
unsigned q1dec_client_frame_gen(unsigned i); // decoded frames the client took out of frame buffer i so far
int q1_sys_poll(struct pollfd *fds, unsigned long n, int timeout_ms); // the system's poll, past the hook
struct epoll_event;
void q1dec_epoll_ctl(struct q1dec *d, int epfd, int op, const struct epoll_event *ev); // after the client's
int q1dec_epoll_events(int epfd, struct epoll_event *ev, int n); // what the client's epoll_wait gives it
//! The luma of the frame buffer `index` the client brought (Steam Link VR's), sampled on a grid: its mean in each
//! quarter of the picture's height (the stream's atlas stacks its four views) and its highest sample; and the mean of
//! its chroma (U, V; 128 is grey) on a coarser grid. False if there is no such buffer, or it went away meanwhile.
_Bool q1dec_client_frame_sample(unsigned index, unsigned mean[4], unsigned *peak, unsigned chroma[2]);
//! The low-latency decoder's flow (vrlink's), for the lines that log a gap in the stream (quest1_vrlink.c): when its
//! last packet went into venus and its last frame came out (CLOCK_MONOTONIC ns, 0: none yet), how many of each so far,
//! the time the last frame took from its packet to its frame, and the longest such time since the last call.
struct q1dec_flow
{
	unsigned long long packet_ns, frame_ns, decode_ns, decode_max_ns;
	unsigned packets, frames;
};
void q1dec_client_flow(struct q1dec_flow *f);
//! The stall recorder (quest1_vrlink.c, vrlink only): the low-latency decoder's events, kept in a ring and written out
//! when the stream's picture stops for a second. A packet into venus (its size, the NAL type of its first picture, | 0x40
//! with parameter sets before it; its timestamp), one given back undecoded (before a stream start), a packet buffer
//! venus gave back, a frame out of venus (its timestamp, its flags; | 0x80000000: empty, venus dropped the picture).
void q1rec_packet(unsigned size, unsigned nal, unsigned ts);
void q1rec_skipped(unsigned ts);
void q1rec_packet_back(unsigned index);
void q1rec_frame(unsigned ts, unsigned flags);
