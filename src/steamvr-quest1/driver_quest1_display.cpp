// driver_quest1_display.cpp: part of driver_quest1.cpp (included there, not built alone): the simulated display's
// receiver, the frame thread that paces vrcompositor, and the backend's shutdown.

// --- simulated display receiver ---------------------------------------------------------------------------

void XrBackend::DisplayThread()
{
	pthread_setname_np(pthread_self(), "quest1 display");
	Realtime("display");
	char path[108];
	if (const char *p = getenv("QUEST1_DISPLAY_SOCKET"))
		snprintf(path, sizeof(path), "%s", p);
	else
		snprintf(path, sizeof(path), "%s/quest1-display.sock",
		         getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR") : "/tmp");
	listenFd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	sockaddr_un a{};
	a.sun_family = AF_UNIX;
	snprintf(a.sun_path, sizeof(a.sun_path), "%s", path);
	unlink(path);
	if (listenFd < 0 || bind(listenFd, (sockaddr *)&a, sizeof(a)) != 0 || listen(listenFd, 1) != 0) {
		Log("quest1: cannot listen on %s: %s\n", path, strerror(errno));
		return;
	}
	Log("quest1: display receiver listening on %s\n", path);

	while (running) {
		int fd = accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC);
		if (fd < 0)
			break; // Shutdown() closed the socket
		{
			std::lock_guard<std::mutex> lock(frameMutex);
			clientFd = fd;
		}
		Log("quest1: vrcompositor display connected\n");
		for (;;) {
			qd_msg m;
			char ctrl[CMSG_SPACE(sizeof(int) * QD_MAX_IMAGES)];
			iovec iov{&m, sizeof(m)};
			msghdr h{};
			h.msg_iov = &iov;
			h.msg_iovlen = 1;
			h.msg_control = ctrl;
			h.msg_controllen = sizeof(ctrl);
			ssize_t n = recvmsg(fd, &h, MSG_CMSG_CLOEXEC);
			if (n != (ssize_t)sizeof(m))
				break;
			std::unique_lock<std::mutex> lock(frameMutex);
			if (m.type == QD_SWAPCHAIN) {
				cmsghdr *c = CMSG_FIRSTHDR(&h);
				int nfd = c && c->cmsg_type == SCM_RIGHTS ? (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int)) : 0;
				for (int &old : displayFds)
					if (old >= 0) {
						close(old);
						old = -1;
					}
				if (m.count > QD_MAX_IMAGES || nfd != (int)m.count) {
					Log("quest1: bad display swapchain message (%u images, %d fds)\n", m.count, nfd);
					continue;
				}
				memcpy(displayFds, CMSG_DATA(c), sizeof(int) * nfd);
				displayDesc = m;
				displayChanged = true;
				presentedIndex = -1;
			} else if (m.type == QD_PRESENT && m.index < QD_MAX_IMAGES) {
				// a newer frame replaces one the frame thread has not taken yet
				if (presentedIndex >= 0) {
					qd_msg r{};
					r.type = QD_RELEASE;
					r.index = presentedIndex;
					send(fd, &r, sizeof(r), MSG_NOSIGNAL);
				}
				presentedIndex = (int)m.index;
				presentedFrame = m.frame;
				presentCount++;
				frameCond.notify_all();
				lock.unlock();
				if (m.flags & QD_PRESENT_POSED)
					continue; // the pose was published at its QD_POSE
				// the pose of the next frame, published before vrcompositor resumes (it waits for this)
				lastPresent = MonotonicSeconds();
				CallOnPresent(m.frame);
				qd_msg ack{};
				ack.type = QD_POSED;
				ack.frame = m.frame;
				FillPosed(ack);
				send(fd, &ack, sizeof(ack), MSG_NOSIGNAL);
			} else if (m.type == QD_POSE) {
				// frame m.frame is submitted (still rendering): publish the next frame's pose now
				lock.unlock();
				lastPresent = MonotonicSeconds();
				CallOnPresent(m.frame);
				qd_msg ack{};
				ack.type = QD_POSED;
				ack.frame = m.frame;
				FillPosed(ack);
				send(fd, &ack, sizeof(ack), MSG_NOSIGNAL);
			}
		}
		std::lock_guard<std::mutex> lock(frameMutex);
		close(fd);
		clientFd = -1;
		presentedIndex = -1;
		Log("quest1: vrcompositor display disconnected\n");
	}
}

//! The pose just published for frame ack.frame + 1, for the layer (and Monado's re-projection).
void XrBackend::FillPosed(qd_msg &ack)
{
	XrPosef p;
	int64_t when = 0;
	if (!PoseForFrame(ack.frame + 1, &p, &when))
		return;
	ack.pose_valid = 1;
	ack.pose[0] = p.orientation.x;
	ack.pose[1] = p.orientation.y;
	ack.pose[2] = p.orientation.z;
	ack.pose[3] = p.orientation.w;
	ack.pose_time_ns = when;
}

void XrBackend::ReleaseDisplayImage(int index)
{
	std::lock_guard<std::mutex> lock(frameMutex);
	if (clientFd < 0 || index < 0)
		return;
	qd_msg r{};
	r.type = QD_RELEASE;
	r.index = (uint32_t)index;
	send(clientFd, &r, sizeof(r), MSG_NOSIGNAL);
}

// Frame thread: (re)import the images of a new display swapchain. The fds are taken under frameMutex.
void XrBackend::ImportDisplay()
{
	qd_msg m;
	int fds[QD_MAX_IMAGES];
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		m = displayDesc;
		memcpy(fds, displayFds, sizeof(fds));
		for (int &fd : displayFds)
			fd = -1;
		displayChanged = false;
	}
	pvkDeviceWaitIdle(device);
	for (uint32_t i = 0; i < displayCount; i++) {
		pvkDestroyImage(device, displayImages[i].image, nullptr);
		pvkFreeMemory(device, displayImages[i].memory, nullptr);
		displayImages[i] = {};
	}
	displayCount = 0;

	VkPhysicalDeviceMemoryProperties mp;
	pvkGetPhysicalDeviceMemoryProperties(phys, &mp);
	VkFormat viewFormats[4];
	for (uint32_t i = 0; i < m.view_format_count && i < 4; i++)
		viewFormats[i] = (VkFormat)m.view_formats[i];
	for (uint32_t i = 0; i < m.count; i++) {
		// the same description as the exporting image (quest1_display.c)
		VkImageFormatListCreateInfo fl{VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
		fl.viewFormatCount = m.view_format_count;
		fl.pViewFormats = viewFormats;
		VkExternalMemoryImageCreateInfo emi{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
		emi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
		emi.pNext = m.view_format_count ? &fl : nullptr;
		VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		ici.pNext = &emi;
		ici.flags = m.flags;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = (VkFormat)m.format;
		ici.extent = {m.width, m.height, 1};
		ici.mipLevels = ici.arrayLayers = 1;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = m.usage;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		Backbuffer &bb = displayImages[i];
		VkResult r = pvkCreateImage(device, &ici, nullptr, &bb.image);
		VkMemoryRequirements mr{};
		if (r == VK_SUCCESS)
			pvkGetImageMemoryRequirements(device, bb.image, &mr);
		uint32_t type = 0;
		for (uint32_t t = 0; t < mp.memoryTypeCount; t++)
			if ((mr.memoryTypeBits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
				type = t;
				break;
			}
		VkImportMemoryFdInfoKHR imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR};
		imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
		imp.fd = fds[i];
		VkMemoryDedicatedAllocateInfo ded{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
		ded.pNext = &imp;
		ded.image = bb.image;
		VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		mai.pNext = &ded;
		mai.allocationSize = m.size[i];
		mai.memoryTypeIndex = type;
		if (r == VK_SUCCESS)
			r = pvkAllocateMemory(device, &mai, nullptr, &bb.memory);
		if (r == VK_SUCCESS) {
			fds[i] = -1; // owned by the memory object now
			r = pvkBindImageMemory(device, bb.image, bb.memory, 0);
		}
		if (r != VK_SUCCESS) {
			Log("quest1: importing display image %u failed (%d)\n", i, (int)r);
			for (uint32_t k = i; k < m.count; k++)
				if (fds[k] >= 0)
					close(fds[k]);
			if (bb.memory)
				pvkFreeMemory(device, bb.memory, nullptr);
			if (bb.image)
				pvkDestroyImage(device, bb.image, nullptr);
			bb = {};
			displayCount = i;
			return;
		}
	}
	displayCount = m.count;
	displayWidth = m.width;
	displayHeight = m.height;
	Log("quest1: display swapchain imported: %u images %ux%u format %u\n", m.count, m.width, m.height, m.format);
}

void XrBackend::WaitForPresent()
{
	std::unique_lock<std::mutex> lock(frameMutex);
	uint64_t want = presentCount;
	frameCond.wait_for(lock, std::chrono::milliseconds(50), [&] { return consumedCount >= want || !running; });
}

bool XrBackend::TimeSinceLastVsync(float *seconds, uint64_t *counter)
{
	int64_t v, p;
	uint64_t c;
	// (a Quest game: vrcompositor's vblanks are not the panels')
	if (q1_lock_clock(RateLock(), (int64_t)(MonotonicSeconds() * 1e9), &v, &p, &c) || RealVsync(&v, &p, &c)) {
		*seconds = (float)(MonotonicSeconds() - v * 1e-9);
		*counter = c;
		return true;
	}
	std::lock_guard<std::mutex> lock(frameMutex);
	if (vsyncCount == 0)
		return false;
	*seconds = (float)(MonotonicSeconds() - lastVsync);
	*counter = vsyncCount;
	return true;
}

void XrBackend::FrameThread()
{
	pthread_setname_np(pthread_self(), "quest1 frames");
	Realtime("frame");
	XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
	                                          {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
	XrCompositionLayerProjection proj{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
	proj.space = local;
	proj.viewCount = 2;
	proj.views = pv;
	bool haveLayer = false;
	uint64_t shown = 0, poseMisses = 0, totalMissLogs = 0;
	double statsSince = MonotonicSeconds(), lastThrough = statsSince;

	while (running) {
		XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
		while (pxrPollEvent(instance, &ev) == XR_SUCCESS) {
			if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
				XrSessionState s = ((XrEventDataSessionStateChanged *)&ev)->state;
				if (s == XR_SESSION_STATE_READY) {
					XrSessionBeginInfo sbi{XR_TYPE_SESSION_BEGIN_INFO};
					sbi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
					sessionRunning = XR_SUCCEEDED(pxrBeginSession(session, &sbi));
				} else if (s == XR_SESSION_STATE_STOPPING) {
					pxrEndSession(session);
					sessionRunning = false;
				}
			}
			ev = {XR_TYPE_EVENT_DATA_BUFFER};
		}
		if (!sessionRunning) {
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
			continue;
		}

		XrFrameState fs{XR_TYPE_FRAME_STATE};
		XrResult wr = pxrWaitFrame(session, nullptr, &fs);
		if (XR_FAILED(wr)) {
			// Only a lost instance or session ends the thread; otherwise (the session's state changing between the
			// event poll and this call) the events are polled again (2026-12-12 review: any failure ended the thread
			// for good, the frames stopped until SteamVR restarted).
			if (wr == XR_ERROR_INSTANCE_LOST || wr == XR_ERROR_SESSION_LOST)
				break;
			static int waitFrameFails;
			if (waitFrameFails++ < 5)
				Log("quest1: xrWaitFrame failed: %d\n", (int)wr);
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
			continue;
		}
		double wake = MonotonicSeconds();
		{
			std::lock_guard<std::mutex> lock(frameMutex);
			lastVsync = wake;
			vsyncCount++;
		}
		pxrBeginFrame(session, nullptr);

		// SteamVR paces itself on our "vsyncs"; give its frame most of the period to arrive.
		SharedTextureHandle_t handle = 0;
		int displayIndex = -1;
		uint64_t displayFrame = 0;
		bool importDisplay = false;
		{
			std::unique_lock<std::mutex> lock(frameMutex);
			auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(8);
			frameCond.wait_until(lock, deadline,
			                     [&] { return pending != 0 || presentedIndex >= 0 || displayChanged || !running; });
			handle = pending;
			pending = 0;
			displayIndex = presentedIndex;
			displayFrame = presentedFrame;
			presentedIndex = -1;
			importDisplay = displayChanged;
			// vrcompositor's vkWaitForPresentKHR returns now: its "vsync" is this wake-up, the
			// moment its frames must be ready by
			if (displayIndex >= 0 && clientFd >= 0) {
				qd_msg d{};
				d.type = QD_DISPLAYED;
				d.frame = displayFrame;
				d.vblank_ns = (uint64_t)(wake * 1e9);
				send(clientFd, &d, sizeof(d), MSG_NOSIGNAL);
			}
		}
		if (importDisplay)
			ImportDisplay();
		if (handle || displayIndex >= 0)
			lastThrough = wake;

		Backbuffer *bb = nullptr;
		uint32_t srcW = eyeWidth * 2, srcH = eyeHeight;
		VkImageLayout srcLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		if (displayIndex >= 0 && (uint32_t)displayIndex < displayCount) {
			bb = &displayImages[displayIndex];
			srcW = displayWidth;
			srcH = displayHeight;
			srcLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		} else if (handle) {
			bb = Import(handle);
		}
		bool skipLayer = false;
		if (bb && fs.shouldRender && EnsureSwapchains()) {
			// Each result checked, and the wait in 100 ms steps with `running` checked (2026-12-12 review: an
			// unchecked failed acquire left the index uninitialised for BlitHalves; an infinite wait on an image
			// Monado never released kept Shutdown's join waiting for ever)
			uint32_t idx[2] = {0, 0};
			bool got[2] = {false, false}, ok = true;
			XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
			wi.timeout = 100000000; // ns
			for (int eye = 0; eye < 2; eye++) {
				got[eye] = XR_SUCCEEDED(pxrAcquireSwapchainImage(swapchain[eye], nullptr, &idx[eye]));
				XrResult r = got[eye] ? XR_TIMEOUT_EXPIRED : XR_ERROR_RUNTIME_FAILURE;
				while (got[eye] && r == XR_TIMEOUT_EXPIRED && running)
					r = pxrWaitSwapchainImage(swapchain[eye], &wi);
				ok = ok && r == XR_SUCCESS;
			}
			if (!ok) {
				for (int eye = 0; eye < 2; eye++)
					if (got[eye])
						pxrReleaseSwapchainImage(swapchain[eye], nullptr);
				static int acquireFails;
				if (acquireFails++ < 5)
					Log("quest1: a swapchain image could not be acquired: frame skipped\n");
				skipLayer = true; // an image released unwritten: no layer this frame
			} else {
				BlitHalves(*bb, srcW, srcH, srcLayout, idx);
				if (snapped)
					WriteSnapshot((VkFormat)displayDesc.format);
				if (probed) {
					// brightest row of each probed column
					uint32_t bestRow[4] = {};
					for (int i = 0; i < 4; i++) {
						uint32_t best = 0;
						for (uint32_t y = 0; y < probeWidth; y++) {
							const uint8_t *px = probeMap + ((size_t)i * probeWidth + y) * 4;
							uint32_t v = px[0] + px[1] + px[2];
							if (v > best)
								best = v, bestRow[i] = y;
						}
					}
					Log("quest1: probe frame %llu pitch %+.0f: rows L %u %u R %u %u\n", (unsigned long long)displayFrame,
					    PoseTagPitch(displayFrame) * 57.2958f, bestRow[0], bestRow[1], bestRow[2], bestRow[3]);
				}
				for (int eye = 0; eye < 2; eye++)
					pxrReleaseSwapchainImage(swapchain[eye], nullptr);

				// the pose SteamVR rendered this frame with (published when the previous one was
				// presented); otherwise (virtual display, first frame) this frame's own
				XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
				if (displayIndex < 0 || submitMode == 1 || !PoseForFrame(displayFrame, &head.pose)) {
					pxrLocateSpace(view, local, fs.predictedDisplayTime, &head);
					if (displayIndex >= 0 && submitMode != 1 && poseMisses++ < 3 && totalMissLogs++ < 6)
						Log("quest1: no recorded pose for display frame %llu\n", (unsigned long long)displayFrame);
				}
				for (int eye = 0; eye < 2; eye++) {
					pv[eye].pose = EyeFromHead(head.pose, eye == 0 ? -ipd / 2 : ipd / 2);
					pv[eye].fov = fov[eye];
					pv[eye].subImage.swapchain = swapchain[eye];
					pv[eye].subImage.imageRect = {{0, 0}, {(int32_t)eyeWidth, (int32_t)eyeHeight}};
				}
				haveLayer = true;
				shown++;
			}
		}
		ReleaseDisplayImage(displayIndex); // the blit waited for its fence
		{
			std::lock_guard<std::mutex> lock(frameMutex);
			consumedCount = presentCount;
		}
		frameCond.notify_all();

		// Without a new SteamVR frame, show the previous one again rather than nothing.
		const XrCompositionLayerBaseHeader *layers[] = {(XrCompositionLayerBaseHeader *)&proj};
		XrFrameEndInfo fei{XR_TYPE_FRAME_END_INFO};
		fei.displayTime = fs.predictedDisplayTime;
		fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
		fei.layerCount = haveLayer && fs.shouldRender && !skipLayer ? 1 : 0;
		fei.layers = layers;
		pxrEndFrame(session, &fei);

		double now = MonotonicSeconds();
		// With direct scanout (the default) vrcompositor's frames go to Monado through the compat layer, not through
		// this loop: it only keeps the OpenXR session going. After a second without a frame through it, one frame
		// every 8 refresh periods; the first frame that comes (no direct path) brings it back to every period.
		// 2026-12-05: at 72 Hz, ~12 IPC round trips a frame to Monado (715 context switches a second, 5.8 % of a core
		// here and as much in Monado's IPC thread) for 0 frames through it.
		if (now - lastThrough > 1.0) {
			std::this_thread::sleep_for(std::chrono::nanoseconds(7 * ReadPanelRate().period));
		} else if (access("/tmp/quest1-panels-off", F_OK) == 0) {
			// Panels off (Monado's /tmp/quest1-panels-off: not worn, or standby) and no Steam Link VR stream: the
			// rate the compat layer then holds vrcompositor to (quest1_display_present.c). While a stream runs it
			// keeps the panels' rate, as the layer and Monado do then (vrlink and the PC follow that pace).
			struct stat st;
			const bool streaming = stat("/tmp/quest1-streaming", &st) == 0 &&
			                       time(nullptr) - st.st_mtime < 3; // refreshed every second by the layer
			if (!streaming)
				std::this_thread::sleep_for(std::chrono::nanoseconds(7 * ReadPanelRate().period));
		}
		if (now - statsSince > 5.0) {
			Log("quest1: %.1f SteamVR frames/s shown, %llu without their render pose\n", shown / (now - statsSince),
			    (unsigned long long)poseMisses);
			shown = poseMisses = 0;
			statsSince = now;
		}
	}
}

void XrBackend::Shutdown()
{
	running = false;
	frameCond.notify_all();
	if (session != XR_NULL_HANDLE && sessionRunning)
		pxrRequestExitSession(session);
	if (frameThread.joinable())
		frameThread.join();
	if (listenFd >= 0) {
		shutdown(listenFd, SHUT_RDWR);
		close(listenFd);
		listenFd = -1; // Shutdown may run twice (a failed Init, then Cleanup): never close a reused number
	}
	{
		std::lock_guard<std::mutex> lock(frameMutex);
		if (clientFd >= 0)
			shutdown(clientFd, SHUT_RDWR);
	}
	if (displayThread.joinable())
		displayThread.join();
	for (uint32_t i = 0; i < displayCount; i++) {
		pvkDestroyImage(device, displayImages[i].image, nullptr);
		pvkFreeMemory(device, displayImages[i].memory, nullptr);
	}
	displayCount = 0;
	IVRIPCResourceManagerClient *rm = VRIPCResourceManager();
	for (auto &kv : backbuffers) {
		pvkDestroyImage(device, kv.second.image, nullptr);
		pvkFreeMemory(device, kv.second.memory, nullptr);
		if (rm)
			rm->UnrefResource(kv.first);
	}
	backbuffers.clear();
	if (session != XR_NULL_HANDLE)
		pxrDestroySession(session);
	if (instance != XR_NULL_HANDLE)
		pxrDestroyInstance(instance);
	session = XR_NULL_HANDLE;
	instance = XR_NULL_HANDLE;
}
