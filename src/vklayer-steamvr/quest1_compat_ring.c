// quest1_compat_ring: vrclient's transfer ring, backed on first touch.
// Part of quest1_compat.c and quest1_android.c (included by them, in their order: one translation unit).

/*
 * vrclient's Vulkan transfer ring (CVulkanVRRenderer, "Initialized Vulkan transfer ring buffer"): 256 MB of
 * host-visible memory in every OpenVR process that uses Vulkan (vrcompositor has its own copy of that
 * renderer). On KGSL that is pinned memory, allocated in full up front, and mostly never touched: 0 MB in the
 * dashboard's vrwebhelper and in overlay apps (q1desktop), ~50 MB in vrcompositor; only Steam's webhelper,
 * which uploads its CPU-drawn pages through it, fills it. A large allocation made from vrclient.so or
 * vrcompositor (the ring is their only one of 64 MB or more) asks the kernel to back it page by page at the
 * first CPU touch (kernel/kgsl-lazy.patch, IOCTL_KGSL_LAZY_NEXT): the ring is written by the CPU before the
 * GPU reads it. Steam's webhelper goes all the way round the ring: the kernel moves pages from behind the write
 * position (runs written over a second ago) to where it writes next, and gives back the runs left alone (below), so
 * the ring stays backed by what its writer uses. Without that kernel patch the ioctls fail and nothing changes.
 */
#define LAZY_MIN_SIZE (64ull << 20)

static bool called_from_vrclient(void)
{
	void *bt[16];
	int n = backtrace(bt, 16);
	for (int i = 1; i < n; i++) {
		Dl_info di;
		if (!dladdr(bt[i], &di) || !di.dli_fname)
			continue;
		const char *base = strrchr(di.dli_fname, '/');
		base = base ? base + 1 : di.dli_fname;
		if (!strcmp(base, "vrclient.so") || !strcmp(base, "vrcompositor"))
			return true;
	}
	return false;
}

/*
 * The ring's memory given back once its writer has left it (IOCTL_KGSL_LAZY_TRIM, kernel/kgsl-lazy.patch). Until
 * 2026-12-12 a ring only ever grew to what its biggest burst had touched: 221 MB stayed in Steam's browser process
 * after a Steam start, 51 MB in vrcompositor after SteamVR's, pinned and never swappable, while the headset froze for
 * want of memory with Steam, SteamVR and a stream running. Once a second this thread asks the kernel for that: a 1 MiB
 * run the CPU has not touched for 2 s loses its CPU mapping, and if nothing touches it in the next 2 s either (a touch
 * maps it back, contents kept), its pages go back to the system and the GPU sees the scratch page there again.
 * (vrcompositor's: lazy_trim_times)
 */
struct lazy_trim_args {
	uint32_t age_ms;
	uint32_t take_ms; /* how old a run must be before a new one takes its pages (0: 1 s) */
	uint64_t freed; /* out: bytes given back */
};

/*
 * vrcompositor's own: ten seconds, both ways. It fills its ring in one burst at SteamVR's start (the skyboxes, the
 * controllers' 16 MB textures), and the GPU copies it only when its queue moves: on a headset's first start
 * (2026-12-26) that queue stood still for 2.6 s in the middle of it. A run given up before its copy is read as zeros:
 * the left controller had holes for as long as SteamVR ran, more or fewer with the distance (one level of its
 * texture). What it costs: 40 to 60 MB for ten seconds instead of four, once a start. Steam's browser goes round its
 * ring all the time and keeps the short times.
 */
#define LAZY_SLOW_MS 5000

//! Asks once. A kernel from before take_ms (2026-12-26) refuses it: then without
static int lazy_trim(int fd, struct lazy_trim_args *t)
{
	const int r = ioctl(fd, _IOWR(0x09, 0x59, struct lazy_trim_args), t);
	if (r == 0 || errno != EINVAL || !t->take_ms)
		return r;
	t->take_ms = 0;
	return ioctl(fd, _IOWR(0x09, 0x59, struct lazy_trim_args), t);
}

static struct lazy_trim_args lazy_trim_times(const char *program)
{
	if (strcmp(program, "vrcompositor") == 0)
		return (struct lazy_trim_args){ .age_ms = LAZY_SLOW_MS, .take_ms = 2 * LAZY_SLOW_MS };
	return (struct lazy_trim_args){ .age_ms = 2000 };
}

static void *lazy_trim_thread(void *arg)
{
	int fd = (int)(intptr_t)arg;
	uint64_t total = 0, logged = 0;
	pthread_setname_np(pthread_self(), "q1-lazytrim");
	for (;;) {
		sleep(1);
		struct lazy_trim_args t = lazy_trim_times(program_invocation_short_name);
		if (lazy_trim(fd, &t) != 0) {
			LOG("lazy ring trim: not in this kernel (%s)\n", strerror(errno));
			return NULL;
		}
		total += t.freed;
		if (total - logged >= (64ull << 20)) { /* a line per 64 MB given back */
			LOG("lazy ring trim: %llu MB given back so far\n", (unsigned long long)(total >> 20));
			logged = total;
		}
	}
	return NULL;
}

static void lazy_trim_start(int fd)
{
	static atomic_bool started;
	if (atomic_exchange(&started, true))
		return;
	/* explicit scheduling: not the real-time policy of the thread that allocated the ring (vrcompositor's) */
	pthread_attr_t a;
	pthread_t th;
	struct sched_param sp = { 0 };
	pthread_attr_init(&a);
	pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&a, SCHED_OTHER);
	pthread_attr_setschedparam(&a, &sp);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&a, 64 << 10);
	if (pthread_create(&th, &a, lazy_trim_thread, (void *)(intptr_t)fd) != 0)
		atomic_store(&started, false);
	pthread_attr_destroy(&a);
}

//! The next GPU memory of exactly this size gets its pages one by one, as the CPU touches them; until then all of it is one shared page. Size 0
//! takes that back. Returns the driver's file, or -1 without that kernel patch.
static int lazy_next(VkDeviceSize size)
{
	static atomic_int kgsl_fd = -2;
	struct { uint64_t size; } a = { size };
	int fd = atomic_load(&kgsl_fd);
	if (fd == -2) {
		int nfd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC), expected = -2;
		if (atomic_compare_exchange_strong(&kgsl_fd, &expected, nfd))
			fd = nfd;
		else {
			if (nfd >= 0)
				close(nfd);
			fd = expected;
		}
	}
	return fd >= 0 && ioctl(fd, _IOW(0x09, 0x58, a), &a) == 0 ? fd : -1;
}

static void lazy_hint(VkDeviceSize size)
{
	const int fd = lazy_next(size);
	if (fd >= 0) {
		struct lazy_trim_args t = lazy_trim_times(program_invocation_short_name); // before the ring is written
		const uint32_t asked = t.take_ms;
		const bool known = lazy_trim(fd, &t) == 0 && t.take_ms == asked;
		LOG("vrclient's %llu MB ring backed on first touch%s\n", (unsigned long long)(size >> 20),
		    known ? "" : " (this kernel takes its pages back after a second)");
		lazy_trim_start(fd);
	}
}
