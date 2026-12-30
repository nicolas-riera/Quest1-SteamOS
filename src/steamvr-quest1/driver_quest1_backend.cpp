// driver_quest1_backend.cpp: part of driver_quest1.cpp (included there, not built alone): the OpenXR backend's
// setup, poses, the import of vrcompositor's images and their blit into Monado's swapchains.

XrTime XrBackend::Now()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	XrTime t = 0;
	pxrConvertTimespecTimeToTimeKHR(instance, &ts, &t);
	return t;
}

bool XrBackend::Init()
{
	if (const char *f = getenv("QUEST1_VD_FORMAT"))
		backbufferFormat = (VkFormat)atoi(f);
	if (const char *w = getenv("QUEST1_VD_WAITIDLE"))
		waitIdle = atoi(w) != 0;
	if (const char *s = getenv("QUEST1_DISPLAY_SIZE"))
		if (sscanf(s, "%ux%u", &outputWidth, &outputHeight) != 2)
			outputWidth = outputHeight = 0;
	if (const char *ds = getenv("QUEST1_DIRECT_SCANOUT"))
		directScanout = atoi(ds) == 1;
	if (const char *v = getenv("QUEST1_VIRTUAL_DISPLAY"))
		useVirtualDisplay = atoi(v) != 0;
	if (const char *h = getenv("QUEST1_EYE_HEIGHT"))
		headHeight = (float)atof(h);
	if (const char *t = getenv("QUEST1_POSE_TAG"))
		poseTag = atoi(t) != 0;
	if (const char *n = getenv("QUEST1_NECK_MODEL"))
		neckModel = atoi(n) != 0;
	if (const char *ms = getenv("QUEST1_POSE_PREDICT_MS")) {
		predictNs = (uint64_t)(atof(ms) * 1e6);
		predictFixed = true;
	}
	Quest1FrameInit(headHeight);
	if (!LoadLibraries())
		return false;

	const char *exts[] = {XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME, XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME};
	XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
	strcpy(ci.applicationInfo.applicationName, "SteamVR (driver_quest1)");
	strcpy(ci.applicationInfo.engineName, "SteamVR");
	ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
	ci.enabledExtensionCount = 2;
	ci.enabledExtensionNames = exts;
	XR_CHECK(pxrCreateInstance(&ci, &instance));
#define LOAD_XR(name) pxrGetInstanceProcAddr(instance, #name, (PFN_xrVoidFunction *)&p##name);
	XR_FUNCS(LOAD_XR)
	XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
	sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
	XR_CHECK(pxrGetSystem(instance, &sgi, &system));

	XrViewConfigurationView vcv[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
	uint32_t n = 0;
	XR_CHECK(pxrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n,
	                                            vcv));
	eyeWidth = vcv[0].recommendedImageRectWidth;
	eyeHeight = vcv[0].recommendedImageRectHeight;

	if (!InitVulkan() || !InitSession())
		return false;

	// xrLocateViews is only valid once the session has begun: wait for READY here (the frame
	// thread handles the later state changes)
	for (int i = 0; i < 500 && !sessionRunning; i++) {
		XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
		while (!sessionRunning && pxrPollEvent(instance, &ev) == XR_SUCCESS) {
			if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED &&
			    ((XrEventDataSessionStateChanged *)&ev)->state == XR_SESSION_STATE_READY) {
				XrSessionBeginInfo sbi{XR_TYPE_SESSION_BEGIN_INFO};
				sbi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
				XR_CHECK(pxrBeginSession(session, &sbi));
				sessionRunning = true;
			}
			ev = {XR_TYPE_EVENT_DATA_BUFFER};
		}
		if (!sessionRunning)
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	if (!sessionRunning) {
		Log("quest1: the OpenXR session never became READY\n");
		return false;
	}

	// FOV and IPD from the views (fixed for this HMD)
	XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
	vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
	vli.displayTime = Now();
	vli.space = view;
	XrViewState vs{XR_TYPE_VIEW_STATE};
	XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
	XR_CHECK(pxrLocateViews(session, &vli, &vs, 2, &n, views));
	fov[0] = views[0].fov;
	fov[1] = views[1].fov;
	ipd = fabsf(views[1].pose.position.x - views[0].pose.position.x);
	if (ipd < 0.05f || ipd > 0.08f)
		ipd = 0.063f;
	if (float mm = SliderIpdMm(); mm > 55.0f && mm < 75.0f) // the slider is set to the user's IPD
		ipd = mm / 1000.0f;
	Log("quest1: eye %ux%u, ipd %.1f mm, fov L %.1f/%.1f/%.1f/%.1f deg, backbuffer VkFormat %d\n", eyeWidth,
	    eyeHeight, ipd * 1000, fov[0].angleLeft * 57.2958f, fov[0].angleRight * 57.2958f,
	    fov[0].angleUp * 57.2958f, fov[0].angleDown * 57.2958f, (int)backbufferFormat);

	running = true;
	frameThread = std::thread(&XrBackend::FrameThread, this);
	if (!useVirtualDisplay)
		displayThread = std::thread(&XrBackend::DisplayThread, this);
	return true;
}

bool XrBackend::InitVulkan()
{
	XrGraphicsRequirementsVulkan2KHR reqs{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
	XR_CHECK(pxrGetVulkanGraphicsRequirements2KHR(instance, system, &reqs));

	VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.pApplicationName = "driver_quest1";
	app.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	ici.pApplicationInfo = &app;
	XrVulkanInstanceCreateInfoKHR xici{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
	xici.systemId = system;
	xici.pfnGetInstanceProcAddr = pvkGetInstanceProcAddr;
	xici.vulkanCreateInfo = &ici;
	VkResult vr;
	XR_CHECK(pxrCreateVulkanInstanceKHR(instance, &xici, &vkInstance, &vr));
	VK_CHECK(vr);

	XrVulkanGraphicsDeviceGetInfoKHR gdi{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
	gdi.systemId = system;
	gdi.vulkanInstance = vkInstance;
	XR_CHECK(pxrGetVulkanGraphicsDevice2KHR(instance, &gdi, &phys));

#define LOAD_VK(name) p##name = (PFN_##name)pvkGetInstanceProcAddr(vkInstance, #name);
	VK_FUNCS(LOAD_VK)

	uint32_t nfam = 0;
	pvkGetPhysicalDeviceQueueFamilyProperties(phys, &nfam, nullptr);
	std::vector<VkQueueFamilyProperties> fams(nfam);
	pvkGetPhysicalDeviceQueueFamilyProperties(phys, &nfam, fams.data());
	queueFamily = UINT32_MAX;
	for (uint32_t i = 0; i < nfam && queueFamily == UINT32_MAX; i++)
		if (fams[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
			queueFamily = i;
	if (queueFamily == UINT32_MAX)
		return false;

	// import of vrcompositor's backbuffers (OPAQUE_FD memory)
	const char *devExts[] = {
	    VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
	    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
	    VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
	    VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
	};
	float prio = 1.0f;
	VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	qci.queueFamilyIndex = queueFamily;
	qci.queueCount = 1;
	qci.pQueuePriorities = &prio;
	VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	dci.queueCreateInfoCount = 1;
	dci.pQueueCreateInfos = &qci;
	dci.enabledExtensionCount = sizeof(devExts) / sizeof(devExts[0]);
	dci.ppEnabledExtensionNames = devExts;
	XrVulkanDeviceCreateInfoKHR xdci{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
	xdci.systemId = system;
	xdci.pfnGetInstanceProcAddr = pvkGetInstanceProcAddr;
	xdci.vulkanPhysicalDevice = phys;
	xdci.vulkanCreateInfo = &dci;
	XR_CHECK(pxrCreateVulkanDeviceKHR(instance, &xdci, &device, &vr));
	VK_CHECK(vr);
	pvkGetDeviceQueue(device, queueFamily, 0, &queue);

	VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	pci.queueFamilyIndex = queueFamily;
	VK_CHECK(pvkCreateCommandPool(device, &pci, nullptr, &pool));
	VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	cai.commandPool = pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VK_CHECK(pvkAllocateCommandBuffers(device, &cai, &cmd));
	VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	VK_CHECK(pvkCreateFence(device, &fci, nullptr, &fence));
	return true;
}

bool XrBackend::InitSession()
{
	XrGraphicsBindingVulkan2KHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
	binding.instance = vkInstance;
	binding.physicalDevice = phys;
	binding.device = device;
	binding.queueFamilyIndex = queueFamily;
	XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
	sci.next = &binding;
	sci.systemId = system;
	XR_CHECK(pxrCreateSession(instance, &sci, &session));
	XrReferenceSpaceCreateInfo rsci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
	rsci.poseInReferenceSpace.orientation.w = 1;
	// The room must stay where Meta's saved map puts it (q1anchord, q1trackd), from one SteamVR session to the next.
	// Monado gives each OpenXR session its own LOCAL space, made at the head's pose (position and yaw) when the session
	// starts (b_space_overseer.c create_local_space, per_app_local_spaces of its static-role builders), so each SteamVR
	// start with tracking running moved the whole room onto the head: 11 cm and 13 degrees after a restart on
	// 2026-12-02, the headset lying still. (When tracking was not valid yet, at a boot, LOCAL fell back to the root
	// 1.6 m up, which is why the room seemed to come back sometimes.) STAGE is that root (Meta's map frame through
	// q1trackd), and 1.6 m up it is that same fallback frame, Monado's shared LOCAL (T_stage_local), every time.
	rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
	rsci.poseInReferenceSpace.position.y = 1.6f;
	if (XR_FAILED(pxrCreateReferenceSpace(session, &rsci, &local))) {
		rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
		rsci.poseInReferenceSpace.position.y = 0;
		XR_CHECK(pxrCreateReferenceSpace(session, &rsci, &local));
		Log("quest1: no STAGE space: the room follows the head at each SteamVR start (LOCAL)\n");
	}
	rsci.poseInReferenceSpace.position.y = 0;
	rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
	XR_CHECK(pxrCreateReferenceSpace(session, &rsci, &view));
	return true;
}

bool XrBackend::CreateSwapchains()
{
	int64_t formats[64];
	uint32_t n = 0;
	XR_CHECK(pxrEnumerateSwapchainFormats(session, 64, &n, formats));
	// a blit converts formats, but keep the sRGB-ness of the backbuffer so values are not re-encoded
	bool srgb = backbufferFormat == VK_FORMAT_R8G8B8A8_SRGB || backbufferFormat == VK_FORMAT_B8G8R8A8_SRGB;
	int64_t want = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM, format = formats[0];
	for (uint32_t i = 0; i < n; i++)
		if (formats[i] == want)
			format = want;

	for (int eye = 0; eye < 2; eye++) {
		XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
		ci.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
		                XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
		ci.format = format;
		ci.sampleCount = 1;
		ci.width = eyeWidth;
		ci.height = eyeHeight;
		ci.faceCount = ci.arraySize = ci.mipCount = 1;
		XR_CHECK(pxrCreateSwapchain(session, &ci, &swapchain[eye]));
		uint32_t count = 0;
		XR_CHECK(pxrEnumerateSwapchainImages(swapchain[eye], 0, &count, nullptr));
		images[eye].assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
		XR_CHECK(pxrEnumerateSwapchainImages(swapchain[eye], count, &count,
		                                     (XrSwapchainImageBaseHeader *)images[eye].data()));
	}
	Log("quest1: swapchains %ux%u format %d\n", eyeWidth, eyeHeight, (int)format);
	return true;
}

bool XrBackend::LocateAhead(DriverPose_t &pose, XrPosef *xrPose)
{
	pose = {};
	pose.qWorldFromDriverRotation.w = pose.qDriverFromHeadRotation.w = 1;
	Quest1FrameApply(pose); // raw space: floor and anchor (chaperone_frame.h)
	pose.qRotation.w = 1;
	pose.deviceIsConnected = true;
	pose.result = TrackingResult_Running_OK;

	timespec mono;
	clock_gettime(CLOCK_MONOTONIC, &mono);
	const int64_t monoNs = (int64_t)mono.tv_sec * 1000000000ll + mono.tv_nsec;
	uint64_t ahead = predictNs;
	if (!predictFixed) {
		ahead = (uint64_t)(q1_pose_predict_glide(ahead / 1e6, predictToNs / 1e6, (monoNs - lastAheadNs) / 1e6) * 1e6);
		predictNs = ahead;
	}
	lastAheadNs = monoNs;
	int64_t vsync = 0, period = 0, lockAt, lockPeriod;
	uint64_t count;
	if (predictFixed || !q1_lock_clock(RateLock(), monoNs, &lockAt, &lockPeriod, &count) || !RealVsync(&vsync, &period, &count))
		vsync = 0;
	lastWhenNs = q1_pose_at_vsync(monoNs, (int64_t)ahead, vsync, period, lastWhenNs);
	XrTime when = Now() + (XrTime)(lastWhenNs - monoNs);
	XrSpaceVelocity vel{XR_TYPE_SPACE_VELOCITY};
	XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION, &vel};
	aheadValid = false;
	if (XR_FAILED(pxrLocateSpace(view, local, when, &loc)) ||
	    !(loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
		pose.result = TrackingResult_Running_OutOfRange;
		return false;
	}
	HoldPosition(loc);
	ApplyNeckModel(loc);
	*xrPose = loc.pose;
	Quest1FrameUpdate(loc.pose, (loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0);
	Quest1FrameApply(pose);
	pose.qRotation = {loc.pose.orientation.w, loc.pose.orientation.x, loc.pose.orientation.y,
	                  loc.pose.orientation.z};
	pose.vecPosition[0] = loc.pose.position.x;
	pose.vecPosition[1] = loc.pose.position.y;
	pose.vecPosition[2] = loc.pose.position.z;
	// no velocities: SteamVR must not extrapolate, the pose is already predicted. The headset's own games get them on their own way
	// (quest1_head_ahead.h), as their pictures are seen later than vrcompositor's frame
	if (vel.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT) {
		const float back[4] = {-loc.pose.orientation.x, -loc.pose.orientation.y, -loc.pose.orientation.z, loc.pose.orientation.w};
		const bool moves = (vel.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT) && (loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT);
		const float v[3] = {moves ? vel.linearVelocity.x : 0, moves ? vel.linearVelocity.y : 0, moves ? vel.linearVelocity.z : 0};
		const float w[3] = {vel.angularVelocity.x, vel.angularVelocity.y, vel.angularVelocity.z};
		q1_ahead_turn(back, v, aheadVel);
		q1_ahead_turn(back, w, aheadAng);
		aheadValid = true;
	}
	pose.poseIsValid = true;
	pose.willDriftInYaw = true; // 3DoF IMU, no magnetometer
	return true;
}

//! Tracking lost (Meta's 6DoF status falls to 0, Monado clears POSITION_TRACKED and its position goes to the origin, which
//! put the head on the floor): keep the last tracked position, the head turning about it with the neck model, as Meta's
//! OS does. A head never tracked since SteamVR started (3DoF, cameras off) is unchanged.
bool XrBackend::LocateNow(q1_hmd_pose &out)
{
	timespec mono;
	clock_gettime(CLOCK_MONOTONIC, &mono);
	XrTime t = 0;
	pxrConvertTimespecTimeToTimeKHR(instance, &mono, &t);
	XrSpaceVelocity vel{XR_TYPE_SPACE_VELOCITY};
	XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
	loc.next = &vel;
	if (XR_FAILED(pxrLocateSpace(view, local, t, &loc)) ||
	    !(loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) ||
	    !(vel.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT))
		return false;
	bool tracked = (loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0;
	HoldPosition(loc);
	ApplyNeckModel(loc);
	const XrQuaternionf &q = loc.pose.orientation;
	const XrVector3f &w = vel.angularVelocity;
	XrVector3f v = {};
	if (tracked && (vel.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT)) {
		v = vel.linearVelocity;
	} else if (neckModel && !tracked) {
		// the eyes turn about the neck (ApplyNeckModel): their velocity is w x (q n)
		const XrVector3f n = {0, 0.075f, -0.0805f};
		XrVector3f c = {2 * (q.y * n.z - q.z * n.y), 2 * (q.z * n.x - q.x * n.z), 2 * (q.x * n.y - q.y * n.x)};
		XrVector3f r = {n.x + q.w * c.x + (q.y * c.z - q.z * c.y), n.y + q.w * c.y + (q.z * c.x - q.x * c.z),
		                n.z + q.w * c.z + (q.x * c.y - q.y * c.x)};
		v = {w.y * r.z - w.z * r.y, w.z * r.x - w.x * r.z, w.x * r.y - w.y * r.x};
	}
	out.time_ns = (int64_t)mono.tv_sec * 1000000000ll + mono.tv_nsec;
	out.valid = 1;
	out.q[0] = q.w, out.q[1] = q.x, out.q[2] = q.y, out.q[3] = q.z;
	out.pos[0] = loc.pose.position.x, out.pos[1] = loc.pose.position.y, out.pos[2] = loc.pose.position.z;
	out.vel[0] = v.x, out.vel[1] = v.y, out.vel[2] = v.z;
	// in the head's frame: q^-1 w q
	XrVector3f c2 = {2 * (-q.y * w.z + q.z * w.y), 2 * (-q.z * w.x + q.x * w.z), 2 * (-q.x * w.y + q.y * w.x)};
	out.ang[0] = w.x + q.w * c2.x + (-q.y * c2.z + q.z * c2.y);
	out.ang[1] = w.y + q.w * c2.y + (-q.z * c2.x + q.x * c2.z);
	out.ang[2] = w.z + q.w * c2.z + (-q.x * c2.y + q.y * c2.x);
	return true;
}

void XrBackend::HoldPosition(XrSpaceLocation &loc)
{
	std::lock_guard<std::mutex> l(holdMutex);
	if (loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) {
		lastTrackedPos = loc.pose.position;
		haveTrackedPos = true;
	} else if (haveTrackedPos) {
		loc.pose.position = lastTrackedPos;
	}
}

void XrBackend::ApplyNeckModel(XrSpaceLocation &loc)
{
	// no neck model when Monado tracks the head's position (Meta's 6DoF): it would move the eyes twice
	if (neckModel && !(loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT)) {
		// Oculus SDK defaults: eyes 7.5 cm above and 8.05 cm in front of the neck pivot.
		// Level head = no offset, so headHeight stays the eye height.
		const XrVector3f n = {0, 0.075f, -0.0805f};
		const XrQuaternionf &q = loc.pose.orientation;
		XrVector3f t = {2 * (q.y * n.z - q.z * n.y), 2 * (q.z * n.x - q.x * n.z), 2 * (q.x * n.y - q.y * n.x)};
		XrVector3f r = {n.x + q.w * t.x + (q.y * t.z - q.z * t.y), n.y + q.w * t.y + (q.z * t.x - q.x * t.z),
		                n.z + q.w * t.z + (q.x * t.y - q.y * t.x)};
		loc.pose.position.x += r.x - n.x;
		loc.pose.position.y += r.y - n.y;
		loc.pose.position.z += r.z - n.z;
	}
}

bool XrBackend::LocateRawAt(int64_t monoNs, HmdMatrix34_t &raw)
{
	if (!session || !pxrConvertTimespecTimeToTimeKHR)
		return false;
	timespec ts = {(time_t)(monoNs / 1000000000ll), (long)(monoNs % 1000000000ll)};
	XrTime when = 0;
	if (XR_FAILED(pxrConvertTimespecTimeToTimeKHR(instance, &ts, &when)))
		return false;
	XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
	if (XR_FAILED(pxrLocateSpace(view, local, when, &loc)) || !(loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
		return false;
	HoldPosition(loc);
	ApplyNeckModel(loc);
	DriverPose_t p = {};
	Quest1FrameApply(p);
	// raw = worldFromDriver * head: rotation qw * q, translation qw * position + tw
	const HmdQuaternion_t &w = p.qWorldFromDriverRotation;
	const XrQuaternionf &h = loc.pose.orientation;
	const double qw = w.w * h.w - w.x * h.x - w.y * h.y - w.z * h.z, qx = w.w * h.x + w.x * h.w + w.y * h.z - w.z * h.y,
	             qy = w.w * h.y - w.x * h.z + w.y * h.w + w.z * h.x, qz = w.w * h.z + w.x * h.y - w.y * h.x + w.z * h.w;
	auto rotate = [](const HmdQuaternion_t &q, const double v[3], double o[3]) {
		const double tx = 2 * (q.y * v[2] - q.z * v[1]), ty = 2 * (q.z * v[0] - q.x * v[2]), tz = 2 * (q.x * v[1] - q.y * v[0]);
		o[0] = v[0] + q.w * tx + (q.y * tz - q.z * ty);
		o[1] = v[1] + q.w * ty + (q.z * tx - q.x * tz);
		o[2] = v[2] + q.w * tz + (q.x * ty - q.y * tx);
	};
	const double pos[3] = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
	double t[3];
	rotate(w, pos, t);
	const double m[3][3] = {{1 - 2 * (qy * qy + qz * qz), 2 * (qx * qy - qz * qw), 2 * (qx * qz + qy * qw)},
	                        {2 * (qx * qy + qz * qw), 1 - 2 * (qx * qx + qz * qz), 2 * (qy * qz - qx * qw)},
	                        {2 * (qx * qz - qy * qw), 2 * (qy * qz + qx * qw), 1 - 2 * (qx * qx + qy * qy)}};
	for (int r = 0; r < 3; r++) {
		for (int c = 0; c < 3; c++)
			raw.m[r][c] = (float)m[r][c];
		raw.m[r][3] = (float)(t[r] + p.vecWorldFromDriverTranslation[r]);
	}
	return true;
}

// The resource API gives an fd but no description: recreate the image as vrcompositor most
// likely did (display-sized color render target, optimal tiling, dedicated allocation).
Backbuffer *XrBackend::Import(SharedTextureHandle_t handle)
{
	auto it = backbuffers.find(handle);
	if (it != backbuffers.end())
		return &it->second;

	IVRIPCResourceManagerClient *rm = VRIPCResourceManager();
	uint64_t ipc = 0;
	int fd = -1;
	if (!rm || !rm->RefResource(handle, &ipc) || !rm->ReceiveSharedFd(ipc, &fd) || fd < 0) {
		Log("quest1: cannot get the fd of backbuffer %llu\n", (unsigned long long)handle);
		return nullptr;
	}

	Backbuffer bb;
	VkExternalMemoryImageCreateInfo emi{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
	emi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
	VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	ici.pNext = &emi;
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = backbufferFormat;
	ici.extent = {eyeWidth * 2, eyeHeight, 1};
	ici.mipLevels = ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
	            VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (pvkCreateImage(device, &ici, nullptr, &bb.image) != VK_SUCCESS) {
		close(fd);
		return nullptr;
	}
	VkMemoryRequirements mr;
	pvkGetImageMemoryRequirements(device, bb.image, &mr);
	VkPhysicalDeviceMemoryProperties mp;
	pvkGetPhysicalDeviceMemoryProperties(phys, &mp);
	uint32_t type = UINT32_MAX;
	for (uint32_t m = 0; m < mp.memoryTypeCount && type == UINT32_MAX; m++)
		if ((mr.memoryTypeBits & (1u << m)) && (mp.memoryTypes[m].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
			type = m;

	VkImportMemoryFdInfoKHR imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR};
	imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
	imp.fd = fd; // owned by the driver once the import succeeds
	VkMemoryDedicatedAllocateInfo ded{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
	ded.pNext = &imp;
	ded.image = bb.image;
	VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	mai.pNext = &ded;
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = type;
	VkResult r = pvkAllocateMemory(device, &mai, nullptr, &bb.memory);
	if (r != VK_SUCCESS || pvkBindImageMemory(device, bb.image, bb.memory, 0) != VK_SUCCESS) {
		Log("quest1: importing backbuffer %llu failed (%d, size %llu)\n", (unsigned long long)handle, (int)r,
		    (unsigned long long)mr.size);
		if (r != VK_SUCCESS)
			close(fd);
		else
			pvkFreeMemory(device, bb.memory, nullptr); // imported (it owns the fd), but the bind failed
		pvkDestroyImage(device, bb.image, nullptr);
		return nullptr;
	}
	Log("quest1: imported backbuffer %llu (%ux%u, %llu bytes)\n", (unsigned long long)handle, eyeWidth * 2,
	    eyeHeight, (unsigned long long)mr.size);
	return &(backbuffers[handle] = bb);
}

bool XrBackend::BlitHalves(const Backbuffer &bb, uint32_t srcWidth, uint32_t srcHeight, VkImageLayout srcLayout,
                           const uint32_t index[2])
{
	if (waitIdle)
		pvkDeviceWaitIdle(device);
	VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	VK_CHECK(pvkResetCommandBuffer(cmd, 0));
	VK_CHECK(pvkBeginCommandBuffer(cmd, &bi));

	VkImageMemoryBarrier bar[3];
	for (auto &b : bar) {
		b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
		b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	}
	// source: written by vrcompositor (another process, external queue family). A display image
	// arrives in TRANSFER_SRC_OPTIMAL; for the virtual-display backbuffer the layout is unknown.
	bar[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	bar[0].oldLayout = srcLayout;
	bar[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	bar[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
	bar[0].dstQueueFamilyIndex = queueFamily;
	bar[0].image = bb.image;
	for (int eye = 0; eye < 2; eye++) {
		bar[1 + eye].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		bar[1 + eye].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		bar[1 + eye].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		bar[1 + eye].image = images[eye][index[eye]].image;
	}
	pvkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
	                      nullptr, 3, bar);

	bool scaled = srcWidth != eyeWidth * 2 || srcHeight != eyeHeight;
	for (int eye = 0; eye < 2; eye++) {
		VkImageBlit blit{};
		blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		blit.srcOffsets[0] = {(int32_t)(eye * srcWidth / 2), 0, 0};
		blit.srcOffsets[1] = {(int32_t)((eye + 1) * srcWidth / 2), (int32_t)srcHeight, 1};
		blit.dstOffsets[1] = {(int32_t)eyeWidth, (int32_t)eyeHeight, 1};
		pvkCmdBlitImage(cmd, bb.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images[eye][index[eye]].image,
		                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, scaled ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
	}
	probed = false;
	if (poseTag && srcLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && CreateProbe(srcHeight)) {
		// in each eye, the columns at horizontal tangents -0.6 and +0.6
		VkBufferImageCopy rc[4] = {};
		for (int i = 0; i < 4; i++) {
			int eye = i / 2;
			float l = tanf(-fov[eye].angleLeft), r = tanf(fov[eye].angleRight);
			float tx = i % 2 ? 0.6f : -0.6f;
			rc[i].bufferOffset = (VkDeviceSize)i * srcHeight * 4;
			rc[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
			rc[i].imageOffset = {(int32_t)(srcWidth / 2 * (eye + (tx + l) / (l + r))), 0, 0};
			rc[i].imageExtent = {1, srcHeight, 1};
		}
		pvkCmdCopyImageToBuffer(cmd, bb.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, probeBuf, 4, rc);
		VkMemoryBarrier hb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
		hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
		pvkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, nullptr,
		                      0, nullptr);
		probed = true;
	}
	snapped = false;
	if (srcLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && access("/tmp/quest1-snap", F_OK) == 0) {
		if (snapW != srcWidth || snapH != srcHeight) {
			snapMap = nullptr;
			if (CreateHostBuffer((VkDeviceSize)srcWidth * srcHeight * 4, &snapBuf, &snapMem, &snapMap))
				snapW = srcWidth, snapH = srcHeight;
		}
		if (snapMap) {
			VkBufferImageCopy rc{};
			rc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
			rc.imageExtent = {srcWidth, srcHeight, 1};
			pvkCmdCopyImageToBuffer(cmd, bb.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, snapBuf, 1, &rc);
			VkMemoryBarrier hb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
			hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
			pvkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0,
			                      nullptr, 0, nullptr);
			snapped = true;
		}
	}

	// backbuffer back to vrcompositor, swapchain images to the OpenXR runtime
	bar[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	bar[0].dstAccessMask = 0;
	bar[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	bar[0].newLayout = srcLayout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_GENERAL : srcLayout;
	bar[0].srcQueueFamilyIndex = queueFamily;
	bar[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
	for (int eye = 0; eye < 2; eye++) {
		bar[1 + eye].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		bar[1 + eye].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
		bar[1 + eye].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		bar[1 + eye].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	}
	pvkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
	                      nullptr, 3, bar);
	VK_CHECK(pvkEndCommandBuffer(cmd));
	VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cmd;
	VK_CHECK(pvkQueueSubmit(queue, 1, &si, fence));
	// the Adreno blob returns VK_TIMEOUT at once for UINT64_MAX (overflow): wait in finite steps, while the driver runs
	// (2026-12-12 review: a GPU that never finished kept Shutdown's join of this thread waiting for ever)
	VkResult r;
	while ((r = pvkWaitForFences(device, 1, &fence, VK_TRUE, 100000000ull)) == VK_TIMEOUT && running)
		;
	if (r != VK_SUCCESS)
		return false; // (the fence stays as it is: still in flight)
	pvkResetFences(device, 1, &fence);
	return true;
}

bool XrBackend::CreateHostBuffer(VkDeviceSize size, VkBuffer *buf, VkDeviceMemory *mem, uint8_t **map)
{
	VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	bci.size = size;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if (pvkCreateBuffer(device, &bci, nullptr, buf) != VK_SUCCESS)
		return false;
	VkMemoryRequirements mr{};
	pvkGetBufferMemoryRequirements(device, *buf, &mr);
	VkPhysicalDeviceMemoryProperties mp{};
	pvkGetPhysicalDeviceMemoryProperties(phys, &mp);
	const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	uint32_t type = UINT32_MAX;
	for (uint32_t t = 0; t < mp.memoryTypeCount && type == UINT32_MAX; t++)
		if ((mr.memoryTypeBits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & want) == want)
			type = t;
	VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = type;
	void *p = nullptr;
	if (type == UINT32_MAX || pvkAllocateMemory(device, &mai, nullptr, mem) != VK_SUCCESS ||
	    pvkBindBufferMemory(device, *buf, *mem, 0) != VK_SUCCESS ||
	    pvkMapMemory(device, *mem, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) {
		Log("quest1: cannot create a host-visible buffer of %llu bytes\n", (unsigned long long)size);
		return false;
	}
	*map = (uint8_t *)p;
	return true;
}

//! The snapshot as a binary PPM (RGB), then the trigger file is removed.
void XrBackend::WriteSnapshot(VkFormat format)
{
	bool bgr = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
	FILE *f = fopen("/tmp/quest1-snap.ppm.tmp", "wb");
	if (f) {
		fprintf(f, "P6\n%u %u\n255\n", snapW, snapH);
		std::vector<uint8_t> row(snapW * 3);
		for (uint32_t y = 0; y < snapH; y++) {
			const uint8_t *s = snapMap + (size_t)y * snapW * 4;
			for (uint32_t x = 0; x < snapW; x++) {
				row[x * 3 + 0] = s[x * 4 + (bgr ? 2 : 0)];
				row[x * 3 + 1] = s[x * 4 + 1];
				row[x * 3 + 2] = s[x * 4 + (bgr ? 0 : 2)];
			}
			fwrite(row.data(), 1, row.size(), f);
		}
		fclose(f);
		rename("/tmp/quest1-snap.ppm.tmp", "/tmp/quest1-snap.ppm");
	}
	unlink("/tmp/quest1-snap");
	Log("quest1: snapshot %ux%u written to /tmp/quest1-snap.ppm\n", snapW, snapH);
}

bool XrBackend::CreateProbe(uint32_t width)
{
	if (probeMap)
		return width == probeWidth;
	VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	bci.size = (VkDeviceSize)width * 4 * 4;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if (pvkCreateBuffer(device, &bci, nullptr, &probeBuf) != VK_SUCCESS)
		return false;
	VkMemoryRequirements mr{};
	pvkGetBufferMemoryRequirements(device, probeBuf, &mr);
	VkPhysicalDeviceMemoryProperties mp{};
	pvkGetPhysicalDeviceMemoryProperties(phys, &mp);
	const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	uint32_t type = UINT32_MAX;
	for (uint32_t t = 0; t < mp.memoryTypeCount && type == UINT32_MAX; t++)
		if ((mr.memoryTypeBits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & want) == want)
			type = t;
	VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = type;
	void *map = nullptr;
	if (type == UINT32_MAX || pvkAllocateMemory(device, &mai, nullptr, &probeMem) != VK_SUCCESS ||
	    pvkBindBufferMemory(device, probeBuf, probeMem, 0) != VK_SUCCESS ||
	    pvkMapMemory(device, probeMem, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS) {
		Log("quest1: cannot create the pose probe buffer\n");
		poseTag = false;
		return false;
	}
	probeMap = (uint8_t *)map;
	probeWidth = width;
	return true;
}

void XrBackend::Present(SharedTextureHandle_t backbuffer)
{
	std::lock_guard<std::mutex> lock(frameMutex);
	pending = backbuffer;
	presentCount++;
	frameCond.notify_all();
}

void XrBackend::RecordFramePose(uint64_t frame, const XrPosef &pose)
{
	std::lock_guard<std::mutex> lock(poseRingMutex);
	poseRing[frame % 64] = {frame, pose, lastWhenNs};
	if (q1_ctrl_poses *t = Quest1SharedPoses()) { // for the layer (quest1_ctrl_pose.h)
		q1_frame_pose p{};
		p.frame = frame;
		p.at_ns = lastWhenNs;
		const XrQuaternionf &q = pose.orientation;
		p.q[0] = q.w, p.q[1] = q.x, p.q[2] = q.y, p.q[3] = q.z;
		p.pos[0] = pose.position.x, p.pos[1] = pose.position.y, p.pos[2] = pose.position.z;
		q1_frame_put(t, &p);
	}
}

bool XrBackend::PoseForFrame(uint64_t frame, XrPosef *pose, int64_t *whenNs)
{
	std::lock_guard<std::mutex> lock(poseRingMutex);
	const PoseSample &slot = poseRing[frame % 64];
	if (frame == 0 || slot.frame != frame)
		return false;
	*pose = slot.pose;
	if (whenNs)
		*whenNs = slot.whenNs;
	return true;
}
