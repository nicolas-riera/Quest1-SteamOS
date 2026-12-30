// quest1_wsi_x11_frames.c: part of quest1_wsi_x11.c (included there, not built alone): the swapchain's objects,
// how a frame reaches the window, and the direct frames to q1apps.

// --- swapchains -----------------------------------------------------------------------------------

#define SC_MAGIC 0x51315343u
#define MAX_IMAGES 8
enum { IMG_FREE, IMG_ACQUIRED, IMG_QUEUED, IMG_HELD /* by q1apps (direct frames) */ };

struct img {
	VkImage image;
	VkDeviceMemory mem;
	VkBuffer buf;
	VkDeviceMemory bufmem;
	void *map;
	VkCommandBuffer cmd; // the copy into buf, recorded with buf at the first present for X (img_ready)
	VkFence fence;
	int state;
	int ready; // buf, bufmem, map and cmd made
	// direct frames: the image's layout changes for q1apps (to TRANSFER_SRC) and back (to PRESENT_SRC, at acquire);
	// whether its last present went to q1apps, whether it is still in TRANSFER_SRC
	VkCommandBuffer xcmd, bcmd;
	int wrote_x, in_xfer;
	struct q1_rect dmg; // what changed in its last present, from the app's VkPresentRegionsKHR (quest1_damage.h)
};

struct swapchain {
	uint32_t magic;
	struct dev *d;
	struct surf *s;
	xcb_window_t win; // s->win, for unused_let_go
	VkExtent2D extent;
	uint8_t depth;
	uint32_t n;
	struct img img[MAX_IMAGES];
	VkCommandPool pool;
	int coherent;
	VkDeviceSize bufsize;
	// X side
	xcb_gcontext_t gc;
	xcb_shm_seg_t shmseg;
	void *shmaddr;
	// presentation thread
	pthread_t thread;
	pthread_mutex_t m;
	pthread_cond_t cv;
	uint32_t fifo[MAX_IMAGES];
	uint32_t head, tail;
	uint32_t next_acquire;
	int quit, thread_started;
	int suboptimal, out_of_date;
	int given;   // the app has its images (unused_let_go)
	int watched; // our own connection sees its window, and nothing was presented yet
	int let_go;  // the memory of the images it had not acquired was given back
	struct parked *parked; // its first image lies in this memory, together with those of other windows (park)
	uint64_t frames;
	int x_stale;                     // a frame missed the window: the next one goes whole (quest1_damage.h)
	int dmg_lost;                    // a present failed: its rectangles are lost, the next one counts as whole (under m)
	uint64_t dmg_frames, dmg_pixels; // frames put to X and the pixels copied for them (QUEST1_VKSHIM_DEBUG)
	// direct frames to q1apps (q1frames.h): buffers exportable, the socket, whether q1apps takes the frames now
	int exportable, dsock, direct, reader_started;
	uint32_t memtype, usage, cflags;
	VkDeviceSize memsize;
	VkFormat format;
	pthread_t reader;
	struct timespec next_try;
	struct swapchain *nextsc;
};
static struct swapchain *swapchains;

static struct swapchain *find_sc(VkSwapchainKHR h)
{
	pthread_mutex_lock(&g_lock);
	struct swapchain *p = swapchains;
	while (p && (VkSwapchainKHR)(uintptr_t)p != h)
		p = p->nextsc;
	pthread_mutex_unlock(&g_lock);
	return p;
}

static int mem_type(struct dev *d, uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags *got)
{
	for (uint32_t i = 0; i < d->mp.memoryTypeCount; i++)
		if ((bits & (1u << i)) && (d->mp.memoryTypes[i].propertyFlags & want) == want) {
			if (got)
				*got = d->mp.memoryTypes[i].propertyFlags;
			return (int)i;
		}
	return -1;
}

//! The part of im to copy to the window: what its present said changed, or all of it after a frame the window missed.
static struct q1_rect frame_box(struct swapchain *sc, struct img *im)
{
	struct q1_rect all = {0, 0, sc->extent.width, sc->extent.height};
	return sc->x_stale ? all : im->dmg;
}

static void put_frame(struct swapchain *sc, struct img *im, struct q1_rect b)
{
	xcb_connection_t *c = sc->s->conn;
	uint32_t w = sc->extent.width, h = sc->extent.height, stride = w * 4;
	sc->x_stale = 0;
	sc->dmg_frames++;
	sc->dmg_pixels += (uint64_t)b.w * b.h;
	if (b.w && b.h) {
		if (sc->shmaddr) {
			// the rows of the box into the shared memory at their place, then that box of it to the window
			size_t off = (size_t)b.y * stride + (size_t)b.x * 4;
			if (b.x == 0 && b.w == w)
				memcpy((uint8_t *)sc->shmaddr + off, (const uint8_t *)im->map + off, (size_t)stride * b.h);
			else
				for (uint32_t y = 0; y < b.h; y++, off += stride)
					memcpy((uint8_t *)sc->shmaddr + off, (const uint8_t *)im->map + off, (size_t)b.w * 4);
			xcb_shm_put_image(c, sc->s->win, sc->gc, w, h, b.x, b.y, b.w, b.h, b.x, b.y, sc->depth,
			                  XCB_IMAGE_FORMAT_Z_PIXMAP, 0, sc->shmseg, 0);
		} else {
			// whole rows of the box (a narrower one would need its own buffer)
			uint32_t maxreq = xcb_get_maximum_request_length(c) * 4u;
			uint32_t rows = (maxreq - 64) / stride;
			if (rows < 1)
				rows = 1;
			for (uint32_t y = b.y; y < b.y + b.h; y += rows) {
				uint32_t nr = b.y + b.h - y < rows ? b.y + b.h - y : rows;
				xcb_put_image(c, XCB_IMAGE_FORMAT_Z_PIXMAP, sc->s->win, sc->gc, w, nr, 0, y, 0, sc->depth,
				              nr * stride, (const uint8_t *)im->map + (size_t)y * stride);
			}
		}
	}
	// round trip: the server is done with the pixels, and the window size is current
	uint32_t ww, wh;
	if (!geometry(sc->s, &ww, &wh, NULL))
		sc->out_of_date = 1;
	else if (ww != w || wh != h)
		sc->suboptimal = 1;
}

// --- direct frames to q1apps (QUEST1_WSI_DIRECT=1, src/q1desktop/q1frames.h) ---------------------------------------
// Through X a frame cost the CPU five copies of the window (into the shared memory, Xvfb's into the window, Xvfb's out
// of it for q1apps, q1apps' canvas and staging) plus a cache invalidation of the readback: with the panels on and the
// big cores full, Chromium got 20 frames a second of a 60 fps video (2026-12-05). Directly, q1apps gets the swapchain
// images themselves and gives them to SteamVR (or copies them on the GPU) and the CPU copies nothing. Off by default: Steam's webhelper draws windows that
// Steam reads back through X (its VR UI), so only the apps q1apps shows set it (device/holo-flatpak-gpu.sh).
static int direct_wanted(void)
{
	static int v = -1;
	if (v < 0) {
		const char *e = getenv("QUEST1_WSI_DIRECT");
		v = e && atoi(e) > 0;
	}
	return v;
}

//! Back to X: every buffer q1apps held is free again (sc->m held).
static void direct_off_locked(struct swapchain *sc)
{
	sc->direct = 0;
	for (uint32_t i = 0; i < sc->n; i++)
		if (sc->img[i].state == IMG_HELD)
			sc->img[i].state = IMG_FREE;
	pthread_cond_broadcast(&sc->cv);
}

// q1apps' DONE messages: its copy of that buffer is finished, the image can be acquired again
static void *direct_reader(void *arg)
{
	struct swapchain *sc = arg;
	wsi_thread_alloc_init();
	for (;;) {
		struct q1f_msg m;
		ssize_t n = recv(sc->dsock, &m, sizeof(m), 0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n != (ssize_t)sizeof(m))
			break;
		if (m.type != Q1F_DONE || m.index >= sc->n)
			continue;
		pthread_mutex_lock(&sc->m);
		if (sc->img[m.index].state == IMG_HELD) {
			sc->img[m.index].state = IMG_FREE;
			pthread_cond_broadcast(&sc->cv);
		}
		pthread_mutex_unlock(&sc->m);
	}
	pthread_mutex_lock(&sc->m);
	if (sc->direct && !sc->quit) // (not when the swapchain itself goes)
		LOG("window 0x%x: q1apps gone, back to X\n", sc->s->win);
	direct_off_locked(sc);
	pthread_mutex_unlock(&sc->m);
	return NULL;
}

//! Offer the buffers to q1apps (present thread, at most every 2 s while it is not listening).
static void direct_try(struct swapchain *sc)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	if (now.tv_sec < sc->next_try.tv_sec || (now.tv_sec == sc->next_try.tv_sec && now.tv_nsec < sc->next_try.tv_nsec))
		return;
	sc->next_try = now;
	sc->next_try.tv_sec += 2;
	if (sc->reader_started) { // the last connection's reader has ended (direct is off)
		pthread_join(sc->reader, NULL);
		sc->reader_started = 0;
	}
	if (sc->dsock >= 0) {
		close(sc->dsock);
		sc->dsock = -1;
	}
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return;
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	memcpy(a.sun_path + 1, Q1F_SOCKET, sizeof(Q1F_SOCKET) - 1);
	if (connect(fd, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + sizeof(Q1F_SOCKET) - 1) < 0) {
		close(fd);
		return;
	}
	int fds[Q1F_MAX_BUFFERS], nfd = 0;
	struct dev *d = sc->d;
	for (uint32_t i = 0; i < sc->n && i < Q1F_MAX_BUFFERS; i++) {
		VkMemoryGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, sc->img[i].mem,
		                           VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		if (d->GetMemoryFdKHR(d->device, &gi, &fds[nfd]) != VK_SUCCESS)
			break;
		nfd++;
	}
	struct q1f_hello h = {Q1F_HELLO,   Q1F_VERSION,       sc->s->win,  sc->extent.width, sc->extent.height,
	                      (uint32_t)sc->format, (uint32_t)nfd, sc->memtype, sc->usage, sc->cflags, sc->memsize};
	char cbuf[CMSG_SPACE(sizeof(int) * Q1F_MAX_BUFFERS)];
	struct iovec iov = {&h, sizeof(h)};
	struct msghdr mh = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = cbuf, .msg_controllen = CMSG_SPACE(sizeof(int) * nfd)};
	struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
	cm->cmsg_level = SOL_SOCKET;
	cm->cmsg_type = SCM_RIGHTS;
	cm->cmsg_len = CMSG_LEN(sizeof(int) * nfd);
	memcpy(CMSG_DATA(cm), fds, sizeof(int) * nfd);
	ssize_t sent = nfd == (int)sc->n ? sendmsg(fd, &mh, MSG_NOSIGNAL) : -1;
	for (int i = 0; i < nfd; i++)
		close(fds[i]);
	struct q1f_msg m = {0, 0};
	struct timeval tv = {0, 500000}; // q1apps answers from its main loop
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	if (sent != (ssize_t)sizeof(h) || recv(fd, &m, sizeof(m), 0) != (ssize_t)sizeof(m) || m.type != Q1F_ACCEPT ||
	    !m.index) {
		if (m.type == Q1F_ACCEPT && !m.index)
			sc->next_try.tv_sec += 1 << 20; // refused: this window is not one of q1apps' apps
		close(fd);
		return;
	}
	tv.tv_usec = 0;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	sc->dsock = fd;
	pthread_mutex_lock(&sc->m);
	sc->direct = 1;
	pthread_mutex_unlock(&sc->m);
	if (pthread_create(&sc->reader, NULL, direct_reader, sc) == 0)
		sc->reader_started = 1;
	else {
		pthread_mutex_lock(&sc->m);
		direct_off_locked(sc);
		pthread_mutex_unlock(&sc->m);
	}
	LOG("window 0x%x: frames go to q1apps directly (%u buffers)\n", sc->s->win, sc->n);
}
