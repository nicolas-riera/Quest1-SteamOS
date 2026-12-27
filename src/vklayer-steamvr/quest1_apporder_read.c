// quest1_apporder_read: vrcompositor's side of quest1_apporder.c: which of a game's textures is at which place, and so which picture is finished.
// Part of quest1_modifier.c (included by it, after quest1_appcopy.c: one translation unit with quest1_compat.c).

static struct
{
	pthread_mutex_t lock;
	struct
	{
		uint64_t img;
		VkDeviceMemory mem;
	} tex[256]; //!< the images that it gives to others
	struct q1_sizes view; //!< of a view, its image: the two halves of the handle
	_Atomic unsigned made; //!< how often one of these came or went
	// the render thread's own:
	struct q1_seen seen;
	struct q1_order order;
	struct q1_rings rings;
	unsigned said;
} qov = {PTHREAD_MUTEX_INITIALIZER};

//! vkAllocateMemory: the memory of an image that others are to have
static void qov_note_memory(VkDeviceMemory mem, const VkMemoryAllocateInfo *ai)
{
	const VkMemoryDedicatedAllocateInfo *ded = find_struct(ai->pNext, VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
	const VkExportMemoryAllocateInfo *ex = find_struct(ai->pNext, VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO);
	if (!ded || !ded->image || !ex || !(ex->handleTypes & VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT))
		return;
	pthread_mutex_lock(&qov.lock);
	for (int i = 0; i < 256; i++)
		if (!qov.tex[i].img) {
			qov.tex[i].img = (uint64_t)ded->image;
			qov.tex[i].mem = mem;
			atomic_fetch_add(&qov.made, 1);
			break;
		}
	pthread_mutex_unlock(&qov.lock);
}

//! vkDestroyImage
static void qov_forget_image(VkImage img)
{
	pthread_mutex_lock(&qov.lock);
	for (int i = 0; i < 256; i++)
		if (qov.tex[i].img == (uint64_t)img) {
			qov.tex[i].img = 0;
			atomic_fetch_add(&qov.made, 1);
		}
	pthread_mutex_unlock(&qov.lock);
}

//! With qov.lock held. False: this view was of nothing that others have (those come and go with vrcompositor's frames)
static bool qov_drop(VkImageView view)
{
	uint32_t lo, hi;
	const bool there = q1_sizes_get(&qov.view, (uint64_t)view, &lo, &hi);
	q1_sizes_del(&qov.view, (uint64_t)view);
	return there;
}

//! vkCreateImageView
static void qov_note_view(VkImageView view, VkImage img)
{
	bool ours = false;
	pthread_mutex_lock(&qov.lock);
	for (int i = 0; i < 256 && !ours; i++)
		ours = qov.tex[i].img == (uint64_t)img;
	if (ours)
		q1_sizes_put(&qov.view, (uint64_t)view, (uint32_t)(uint64_t)img, (uint32_t)((uint64_t)img >> 32));
	else
		ours = qov_drop(view); // (a handle used again)
	if (ours)
		atomic_fetch_add(&qov.made, 1);
	pthread_mutex_unlock(&qov.lock);
}

//! vkDestroyImageView
static void qov_forget_view(VkImageView view)
{
	pthread_mutex_lock(&qov.lock);
	if (qov_drop(view))
		atomic_fetch_add(&qov.made, 1);
	pthread_mutex_unlock(&qov.lock);
}

//! Where the game's page has the texture of `view`, -1: not there. A file of the kernel's is looked up once a texture.
static int qov_find(struct device *d, const struct q1_app_page *page, uint32_t pid, VkImageView view)
{
	uint32_t lo, hi;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	pthread_mutex_lock(&qov.lock);
	if (q1_sizes_get(&qov.view, (uint64_t)view, &lo, &hi))
		for (int i = 0; i < 256 && !mem; i++)
			if (qov.tex[i].img == ((uint64_t)hi << 32 | lo))
				mem = qov.tex[i].mem;
	pthread_mutex_unlock(&qov.lock);
	static PFN_vkGetMemoryFdKHR get;
	if (!get)
		get = (PFN_vkGetMemoryFdKHR)d->gdpa(d->handle, "vkGetMemoryFdKHR");
	const VkMemoryGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, mem, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	int fd = -1, at = -1;
	if (!mem || !get || get(d->handle, &gi, &fd) != VK_SUCCESS || fd < 0)
		return -1;
	for (int i = 0; i < Q1_APP_TEXTURES && at < 0; i++)
		if (__atomic_load_n(&page->tex[i].id, __ATOMIC_SEQ_CST) &&
		    syscall(SYS_kcmp, getpid(), (pid_t)pid, 0 /* KCMP_FILE */, (unsigned long)fd, (unsigned long)page->tex[i].fd) == 0)
			at = i;
	close(fd);
	return at;
}

//! A frame with the pictures `number` at the three places, whose textures are `view`: which of them the GPU is done with. False: the textures do
//! not tell (a game with another layer, one that begins), and `done` is as it was.
static bool qov_look(struct device *d, const struct q1_app_page *page, const VkImageView view[3], const uint32_t number[3], uint64_t now,
                     enum q1_done done[3])
{
	const uint32_t pid = page ? __atomic_load_n(&page->pid, __ATOMIC_SEQ_CST) : 0;
	const uint64_t ns = page ? __atomic_load_n(&page->ns, __ATOMIC_SEQ_CST) : 0; // (it may be later than now)
	if (!pid || (now > ns && now - ns > Q1_DONE_STALE_NS))
		return false;
	uint64_t wrote[3];
	int at[3];
	for (int i = 0; i < 3; i++) {
		struct q1_seen_one *p = q1_seen_get(&qov.seen, atomic_load(&qov.made), (uint64_t)view[i], pid);
		if (!p->view || p->at < 0 || __atomic_load_n(&page->tex[p->at].id, __ATOMIC_SEQ_CST) != p->id) {
			if (p->view && p->at < 0 && now - p->tried < 200000000ull)
				return false;
			p->view = (uint64_t)view[i];
			p->pid = pid;
			p->tried = now;
			p->at = view[i] ? qov_find(d, page, pid, view[i]) : -1;
			p->id = p->at < 0 ? 0 : __atomic_load_n(&page->tex[p->at].id, __ATOMIC_SEQ_CST);
			if (qov.said++ < 30)
				LOG("an app's picture at place %d is written into its texture %d (pid %u)\n", i, p->at, pid);
			if (p->at < 0)
				return false;
		}
		wrote[i] = __atomic_load_n(&page->tex[p->at].wrote, __ATOMIC_SEQ_CST);
		at[i] = p->at;
	}
	const bool one = q1_rings_one(&qov.rings, at);
	static int was = -1;
	if (one != was) {
		was = one;
		if (qov.said++ < 60)
			LOG("an app's pictures: %s\n", one ? "one ring of three textures" : "several rings of textures, taken in turn: by the count of its submissions");
	}
	if (!one) {
		qov.order = (struct q1_order){0};
		return false;
	}
	return q1_order_look(&qov.order, number, wrote, __atomic_load_n(&page->done, __ATOMIC_SEQ_CST), done);
}
