// driver_quest1_hmd.cpp: part of driver_quest1.cpp (included there, not built alone): the SteamVR HMD device.

// --- SteamVR device ----------------------------------------------------------------------------------------

class Quest1Hmd : public ITrackedDeviceServerDriver, public IVRDisplayComponent, public IVRVirtualDisplay
{
public:
	explicit Quest1Hmd(XrBackend &xr) : xr(xr) {}
	virtual ~Quest1Hmd() = default;

	EVRInitError Activate(uint32_t objectId) override
	{
		id = objectId;
		PropertyContainerHandle_t c = VRProperties()->TrackedDeviceToPropertyContainer(id);
		VRProperties()->SetStringProperty(c, Prop_ModelNumber_String, "Quest 1 (SteamOS)");
		VRProperties()->SetStringProperty(c, Prop_ManufacturerName_String, "Oculus");
		VRProperties()->SetStringProperty(c, Prop_TrackingSystemName_String, "quest1");
		VRProperties()->SetStringProperty(c, Prop_DriverVersion_String, "0.2");
		// Without a profile no binding is ever found for the headset in an app whose manifest names none for it, Steam's
		// client the first: SteamVR reported it each time and kept its bindings page open for that, hidden, 240 MB
		VRProperties()->SetStringProperty(c, Prop_InputProfilePath_String, "{quest1}/input/quest1_hmd_profile.json");
		SetRates(c);
		VRProperties()->SetFloatProperty(c, Prop_UserIpdMeters_Float, xr.ipd);
		VRProperties()->SetFloatProperty(c, Prop_UserHeadToEyeDepthMeters_Float, 0.0f);
		VRProperties()->SetUint64Property(c, Prop_CurrentUniverseId_Uint64, 2);
		// No Prop_DriverProvidedChaperoneJson_String / Path_String: when a driver sets either, vrserver marks the
		// chaperone as the driver's and never writes chaperone_info.vrchap (CVRChaperoneServer: "Failed to presiste
		// chaperone data", the commit still reports success): the playspace lived in memory only and was gone at
		// the next SteamVR start (2026-11-08). The default universe 2 (standing = raw, which is floor-anchored,
		// chaperone_frame.h), without which the room setup draws no floor or brush, is written to the chaperone
		// file instead, by steamvr-q1 before vrserver starts (quest1-chaperone-default; Clear playspace keeps the universe).
		// Prop_SupportsInHMDRoomSetup_Bool (11003, not in the public headers): selects the Steam Frame's
		// shipping in-HMD playspace setup (vrcompositor draws it, the dashboard starts it) instead of
		// looking for the legacy "openvr.tool.steamvr_room_setup" app
		VRProperties()->SetBoolProperty(c, (ETrackedDeviceProperty)11003, true);
		// Prop_VRLinkClientHMDSupportsRoomSetupRequests_Bool (11004): the dashboard's room setup
		// buttons (Playspace menu, Floor/Boundary) run ConstructStore.setRoomSetupStep(), which ignores
		// every step except 0/1 ("HMD doesnt support setRoomSetupStep") unless this is true
		VRProperties()->SetBoolProperty(c, (ETrackedDeviceProperty)11004, true);
		// Property 2121 (not in the public headers; SteamVR 2.19.3's vrserver reads it into the settings page's
		// systemInfo.resolution_per_app, vrserver 0x150e90): the render resolution is chosen per application, as on
		// the Steam Frame, and SteamVR's video settings hide their global Auto/Custom resolution control. The range is
		// pinned to 100 % (quest1-frame-settings, recommendedResolutionMultiplierMin/Max = 1.0).
		VRProperties()->SetBoolProperty(c, (ETrackedDeviceProperty)2121, true);
		// SteamVR's display brightness (Video settings, Steam's quick menu): steamvr/analogGain, applied to the
		// panels by Monado (PollSettingsActions; a gain in the display engine, the backlight stays where the panels
		// match). The dashboard's slider shows 100 * gain^(1/2.2) % and starts at 100 * MinUI %: 20 % = a 3 % gain.
		VRProperties()->SetBoolProperty(c, Prop_DisplaySupportsAnalogGain_Bool, true);
		VRProperties()->SetFloatProperty(c, Prop_DisplayMinAnalogGain_Float, 0.03f);
		VRProperties()->SetFloatProperty(c, Prop_DisplayMaxAnalogGain_Float, 1.0f);
		VRProperties()->SetFloatProperty(c, Prop_DisplayMinUIAnalogGain_Float, 0.2f);
		VRProperties()->SetBoolProperty(c, Prop_IsOnDesktop_Bool, false);
		VRProperties()->SetBoolProperty(c, Prop_DisplayDebugMode_Bool, false);
		VRProperties()->SetBoolProperty(c, Prop_DeviceProvidesBatteryStatus_Bool, false);
		Quest1BatteryAttach(Quest1Battery_Head, c); // battery.cpp: level and charging, polled
		Quest1CameraAttach(c, [this] { return GetPose(); }, // camera.cpp: tracking cameras (off unless enabled)
		                   [this](int64_t monoNs, HmdMatrix34_t &raw) { return xr.LocateRawAt(monoNs, raw); });
		Quest1WmrSetHeadPoseAt([this](int64_t monoNs, HmdMatrix34_t &raw) { return xr.LocateRawAt(monoNs, raw); });

		// The proximity sensor, as SteamVR's own HMDs report it (/proximity). Without it SteamVR guessed presence from
		// the head's motion alone: a still head (and a still view) for ~10 s and the dashboard's "user idle" stopped the
		// passthrough (vrcompositor disconnected the camera's depth mesh queues; user, 2026-12-01: it vanished until the
		// head or something in view moved). Monado reads the sensor and keeps /tmp/quest1-unworn while it is uncovered
		// (the sensor alone: /tmp/quest1-panels-off also means "nothing presented for 1 s", which would have kept SteamVR
		// in standby for good once it stopped presenting).
		{
			EVRInputError ie = VRDriverInput()->CreateBooleanComponent(c, "/proximity", &proximity);
			proximitySent = access("/tmp/quest1-unworn", F_OK) != 0;
			if (ie == VRInputError_None)
				VRDriverInput()->UpdateBooleanComponent(proximity, proximitySent != 0, 0);
			else
				proximity = k_ulInvalidInputComponentHandle;
			Log("quest1: proximity component: %d (%s)\n", (int)ie, proximitySent ? "worn" : "not worn");
		}
		OpenHmdPose();
		OpenAheadPage();
		poseThreadRunning = true;
		poseThread = std::thread([this] {
			pthread_setname_np(pthread_self(), "quest1 poses");
			// while vrcompositor presents, poses are published by PublishFramePose only; before
			// that (start-up, virtual display) at 250 Hz. vrlink's pose: at 250 Hz while it reads it.
			// With the panels off and no stream, the layer holds vrcompositor to 2 frames a second, and the gaps
			// between them get ~10 poses a second, as SteamVR had at the 9 frames a second before (2026-12-05: at
			// 250 a second, each an IPC round to Monado, this thread and Monado's IPC thread took 6 % of a core).
			bool idle = false;
			for (unsigned tick = 0; poseThreadRunning; tick++) {
				std::this_thread::sleep_for(std::chrono::milliseconds(4));
				if (tick % 128 == 0)
					ReadDebugMode();
				if (tick % 32 == 0)
					ReadPoseAge();
				if (tick % 128 == 64)
					UpdateIpd();
				if (tick % 32 == 16 && proximity != k_ulInvalidInputComponentHandle) {
					const int worn = access("/tmp/quest1-unworn", F_OK) != 0;
					if (worn != proximitySent) {
						VRDriverInput()->UpdateBooleanComponent(proximity, worn, 0);
						proximitySent = worn;
						Log("quest1: proximity: %s\n", worn ? "worn" : "not worn");
					}
				}
				if (tick % 32 == 8) {
					struct stat st;
					idle = access("/tmp/quest1-panels-off", F_OK) == 0 &&
					       !(stat("/tmp/quest1-streaming", &st) == 0 && time(nullptr) - st.st_mtime < 3);
				}
				WriteHmdPose();
				if (MonotonicSeconds() - xr.lastPresent < 0.2 || (idle && tick % 25 != 0))
					continue;
				XrPosef unused;
				DriverPose_t p;
				xr.LocateAhead(p, &unused);
				Publish(p);
			}
		});
		xr.SetOnPresent([this](uint64_t presentedFrame) { PublishFramePose(presentedFrame + 1); });
		return VRInitError_None;
	}

	//! the IPD slider moved: new eye separation for vrcompositor
	void UpdateIpd()
	{
		float mm = SliderIpdMm();
		if (mm < 55.0f || mm > 75.0f || fabsf(mm / 1000.0f - xr.ipd) < 0.0003f)
			return;
		xr.ipd = mm / 1000.0f;
		menuhold_wake_panel(); // (SteamVR's page shows the distance, and stands still beside a game: q1_menuhold.h)
		VRProperties()->SetFloatProperty(VRProperties()->TrackedDeviceToPropertyContainer(id), Prop_UserIpdMeters_Float,
		                                 xr.ipd);
		Log("quest1: IPD slider: %.1f mm\n", mm);
	}
	//! debug: "<submit mode> <prediction ms> <neck model 0/1>" in /tmp/quest1-pose-mode, applied at once
	void ReadDebugMode()
	{
		FILE *f = fopen("/tmp/quest1-pose-mode", "r");
		if (!f)
			return;
		int mode = 0, neck = 1;
		float ms = 30;
		if (fscanf(f, "%d %f %d", &mode, &ms, &neck) >= 1) {
			uint64_t ns = (uint64_t)(ms * 1e6);
			if (mode != xr.submitMode || ns != xr.predictNs || (neck != 0) != xr.neckModel)
				Log("quest1: debug mode: submit %s pose, prediction %.0f ms, neck model %s\n",
				    mode ? "display-time" : "render", ms, neck ? "on" : "off");
			xr.submitMode = mode;
			xr.predictNs = ns;
			xr.predictFixed = true;
			xr.neckModel = neck != 0;
		}
		fclose(f);
	}

	//! Monado writes "<sequence> <ms>" to /run/monado/quest1-pose-age every 2 s, and at once when it is over 5 ms
	//! (quest1_pose_age.h): how much later than the time their pose was predicted for the new frames reached the panels,
	//! on average. Half of it goes into the prediction, all of it when it is that much: the frames slipped by a period
	//! (the frames' path through vrcompositor, the layer and Monado's commit is longer than the 30 ms first assumed:
	//! ~53 ms at 72 fps, 2026-11-07; the warp had to make up the rest, seen as distortion when the head turns).
	//! LocateAhead glides there: a step here would be a step of the head's place.
	void ReadPoseAge()
	{
		if (xr.predictFixed)
			return;
		FILE *f = fopen("/run/monado/quest1-pose-age", "r");
		if (!f)
			return;
		unsigned long seq = 0;
		float ms = 0;
		int n = fscanf(f, "%lu %f", &seq, &ms);
		fclose(f);
		if (n != 2 || seq == poseAgeSeq)
			return;
		poseAgeSeq = seq;
		double next = q1_pose_predict_to((double)xr.predictNs / 1e6, ms);
		xr.predictToNs = (uint64_t)(next * 1e6);
		if (fabs(next - poseAgeLogged) >= 3) {
			Log("pose prediction %.1f ms (frames reached the panels %.1f ms after their pose's time)\n", next,
			    ms);
			poseAgeLogged = next;
		}
	}
	unsigned long poseAgeSeq = 0;
	double poseAgeLogged = 0;

	void Publish(const DriverPose_t &p)
	{
		std::lock_guard<std::mutex> lock(poseMutex);
		lastPose = p;
		VRServerDriverHost()->TrackedDevicePoseUpdated(id, p, sizeof(p));
		WriteAhead(p.poseIsValid);
		if (hmdPose) {
			timespec ts;
			clock_gettime(CLOCK_MONOTONIC, &ts);
			__atomic_store_n(&hmdPose->publish_ns, (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec, __ATOMIC_RELEASE);
		}
	}

	//! How the head goes on from the pose just given, for the headset's own games (quest1_head_ahead.h)
	void WriteAhead(bool valid)
	{
		if (!aheadPage)
			return;
		timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		const int64_t now = (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec;
		const bool asked = now - __atomic_load_n(&aheadPage->reader_ns, __ATOMIC_RELAXED) < 1000000000ll;
		if (!asked && !aheadPage->valid)
			return;
		const uint32_t seq = __atomic_load_n(&aheadPage->seq, __ATOMIC_RELAXED) & ~1u;
		__atomic_store_n(&aheadPage->seq, seq | 1, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_RELEASE);
		aheadPage->valid = asked && valid && xr.aheadValid;
		aheadPage->when_ns = xr.lastWhenNs;
		memcpy(aheadPage->vel, xr.aheadVel, sizeof(aheadPage->vel));
		memcpy(aheadPage->ang, xr.aheadAng, sizeof(aheadPage->ang));
		__atomic_store_n(&aheadPage->seq, seq + 2, __ATOMIC_RELEASE);
	}
	void OpenAheadPage()
	{
		const int fd = open(Q1_AHEAD_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
		void *m = fd >= 0 && ftruncate(fd, sizeof(q1_ahead_page)) == 0 ? mmap(nullptr, sizeof(q1_ahead_page), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)
		                                                               : MAP_FAILED;
		if (fd >= 0)
			close(fd);
		aheadPage = m == MAP_FAILED ? nullptr : (q1_ahead_page *)m;
	}
	q1_ahead_page *aheadPage = nullptr;

	//! vrlink's pose (quest1_hmd_pose.h)
	void OpenHmdPose()
	{
		int fd = open(Q1_HMD_POSE_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
		void *m = fd >= 0 && ftruncate(fd, sizeof(q1_hmd_pose)) == 0
		              ? mmap(nullptr, sizeof(q1_hmd_pose), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)
		              : MAP_FAILED;
		if (fd >= 0)
			close(fd);
		hmdPose = m == MAP_FAILED ? nullptr : (q1_hmd_pose *)m;
		if (!hmdPose)
			Log("quest1: %s: %s (Steam Link VR gets the frames' poses)\n", Q1_HMD_POSE_PATH, strerror(errno));
	}
	void WriteHmdPose()
	{
		if (!hmdPose)
			return;
		timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		int64_t now = (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec;
		if (!q1_hmd_pose_wanted(hmdPose, now))
			return; // vrlink does not run, and no controllers are drawn
		q1_hmd_pose p{};
		bool ok = xr.LocateNow(p);
		uint32_t seq = __atomic_load_n(&hmdPose->seq, __ATOMIC_RELAXED);
		__atomic_store_n(&hmdPose->seq, seq | 1, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_RELEASE);
		hmdPose->valid = ok;
		if (ok) {
			hmdPose->time_ns = p.time_ns;
			memcpy(hmdPose->q, p.q, sizeof(p.q));
			memcpy(hmdPose->pos, p.pos, sizeof(p.pos));
			memcpy(hmdPose->vel, p.vel, sizeof(p.vel));
			memcpy(hmdPose->ang, p.ang, sizeof(p.ang));
		}
		__atomic_store_n(&hmdPose->seq, (seq | 1) + 1, __ATOMIC_RELEASE);
	}
	q1_hmd_pose *hmdPose = nullptr;
	bool VrlinkRuns() const
	{
		timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		return hmdPose && (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec - __atomic_load_n(&hmdPose->reader_ns, __ATOMIC_RELAXED) < 3000000000ll;
	}

	//! The pose display frame `frame` will be rendered with.
	void PublishFramePose(uint64_t frame)
	{
		XrPosef xrPose;
		DriverPose_t p;
		if (xr.LocateAhead(p, &xrPose)) {
			if (xr.poseTag) {
				float half = XrBackend::PoseTagPitch(frame) / 2; // a pitch
				xrPose.orientation = {sinf(half), 0, 0, cosf(half)};
				p.qRotation = {cosf(half), sinf(half), 0, 0};
			}
			xr.RecordFramePose(frame, xrPose);
		}
		Publish(p);
	}

	void Deactivate() override
	{
		Quest1BatteryAttach(Quest1Battery_Head, k_ulInvalidPropertyContainer);
		Quest1CameraDetach();
		Quest1WmrSetHeadPoseAt(nullptr);
		xr.SetOnPresent(nullptr);
		poseThreadRunning = false;
		if (poseThread.joinable())
			poseThread.join();
		id = k_unTrackedDeviceIndexInvalid;
	}

	void EnterStandby() override {}

	void *GetComponent(const char *name) override
	{
		if (!strcmp(name, IVRDisplayComponent_Version))
			return static_cast<IVRDisplayComponent *>(this);
		if (!strcmp(name, IVRVirtualDisplay_Version) && xr.useVirtualDisplay)
			return static_cast<IVRVirtualDisplay *>(this);
		if (!strcmp(name, IVRCameraComponent_Version))
			return Quest1CameraComponent();
		return nullptr;
	}

	void DebugRequest(const char *, char *response, uint32_t size) override
	{
		if (size)
			response[0] = 0;
	}

	DriverPose_t GetPose() override
	{
		std::lock_guard<std::mutex> lock(poseMutex);
		return lastPose;
	}

	// IVRDisplayComponent: the (simulated) direct-mode display; Monado applies the lens distortion
	void GetWindowBounds(int32_t *x, int32_t *y, uint32_t *w, uint32_t *h) override
	{
		*x = *y = 0;
		*w = xr.OutputWidth();
		*h = xr.OutputHeight();
	}
	bool IsDisplayOnDesktop() override { return false; }
	bool IsDisplayRealDisplay() override { return !xr.useVirtualDisplay; }
	void GetRecommendedRenderTargetSize(uint32_t *w, uint32_t *h) override
	{
		*w = xr.eyeWidth;
		*h = xr.eyeHeight;
	}
	void GetEyeOutputViewport(EVREye eye, uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h) override
	{
		// direct scanout: the panels show the framebuffer turned by 180°, the left eye sees its right half
		*x = (eye == Eye_Left) != xr.directScanout ? 0 : xr.OutputWidth() / 2;
		*y = 0;
		*w = xr.OutputWidth() / 2;
		*h = xr.OutputHeight();
	}
	void GetProjectionRaw(EVREye eye, float *left, float *right, float *top, float *bottom) override
	{
		// vrcompositor's display output puts "top" at the bottom of the eye viewport: with
		// top = -tan(up), the horizon was measured ~130 rows (0.23 tan) too low on the 47° up /
		// 53° down Quest optics, which warps the world as the head turns. So top gets the lower
		// tangent (negative) and bottom the upper one, as in OpenXR.
		const XrFovf f = VFov(xr.fov[eye == Eye_Left ? 0 : 1]);
		*left = tanf(f.angleLeft);
		*right = tanf(f.angleRight);
		if (xr.directScanout && !(DirectFlip() & 4)) { // OpenVR's convention: y down
			*top = -tanf(f.angleUp);
			*bottom = -tanf(f.angleDown);
			return;
		}
		*top = tanf(f.angleDown);
		*bottom = tanf(f.angleUp);
	}
	//! debug: QUEST1_DIRECT_FLIP bits 1 = output v, 2 = texture v, 4 = old projection, 8 = output and
	//! texture u, to sort out orientations on the device. 3 orients the image (vrcompositor's
	//! distortion v runs bottom-up on both sides); 16 mirrors the lens model's vertical asymmetry
	//! (lens centre height, 47 deg up / 53 deg down) without turning the image. 19 is the best so far
	//! (user, 2026-11-01: distortion and chromatic aberration better than 3).
	static XrFovf VFov(XrFovf f)
	{
		if (DirectFlip() & 16) {
			float up = f.angleUp;
			f.angleUp = -f.angleDown;
			f.angleDown = -up;
		}
		return f;
	}
	static int DirectFlip()
	{
		static int f = getenv("QUEST1_DIRECT_FLIP") ? atoi(getenv("QUEST1_DIRECT_FLIP")) : 19;
		return f;
	}
	DistortionCoordinates_t ComputeDistortion(EVREye eye, float u, float v) override
	{
		DistortionCoordinates_t d;
		// /etc/quest1-warp-lens "1": Monado's warp does the lens distortion and the chromatic aberration with
		// the re-projection in one pass (like Meta's TimeWarp), vrcompositor hands over the undistorted eyes
		static const bool monadoLens = [] {
			FILE *f = fopen("/etc/quest1-warp-lens", "r");
			int c = f ? fgetc(f) : 0; // "2": the layer hands Monado the eye renders and drops the distortion pass
			bool on = c == '1' || c == '2';
			if (f)
				fclose(f);
			return on;
		}();
		if (!xr.directScanout || monadoLens) {
			d.rfRed[0] = d.rfGreen[0] = d.rfBlue[0] = u;
			d.rfRed[1] = d.rfGreen[1] = d.rfBlue[1] = v;
			return d;
		}
		// Meta's Quest 1 lens model, in quest1_lens_model.h (shared with its unit test)
		const int e = eye == Eye_Left ? 0 : 1;
		float shift[2];
		q1_decenter_shift_m(e, shift);
		const XrFovf f = VFov(xr.fov[e]);
		const q1lens::Tangents t = {tanf(f.angleLeft), tanf(f.angleRight), tanf(f.angleUp), tanf(f.angleDown)};
		float out[3][2];
		q1lens::Distort(e, DirectFlip(), shift, t, u, v, out);
		d.rfRed[0] = out[0][0], d.rfRed[1] = out[0][1];
		d.rfGreen[0] = out[1][0], d.rfGreen[1] = out[1][1];
		d.rfBlue[0] = out[2][0], d.rfBlue[1] = out[2][1];
		return d;
	}
	//! The viewport point whose channel lands on (u, v) of the eye texture: ComputeDistortion inverted. It was the
	//! identity, wrong whenever vrcompositor does the lens distortion (direct scanout without Monado's lens):
	//! vrcompositor's distort_geom_* shaders place geometry with the inverse, and apps that ask for it got points
	//! off by up to the lens's whole radial scale (2.3x at the edge). The lens model has no closed-form inverse, so
	//! Newton's method on ComputeDistortion itself (finite-difference Jacobian), from (u, v): it then follows every
	//! QUEST1_DIRECT_FLIP orientation and the calibration's decentring with no second copy of the model. Off the
	//! headset (2026-12-15, the model with a decentring, flips 19 and 3, both eyes, each channel, a 41x41 grid of the
	//! viewport): every forward image inside the texture comes back within 3e-5 of its viewport point; corners whose
	//! image lies far outside the texture (1.4-1.9) find none and return false, as OpenVR allows. Checked by
	//! test_lens_model.cpp (any C++11 compiler, no SDK).
	bool ComputeInverseDistortion(HmdVector2_t *result, EVREye eye, uint32_t channel, float u, float v) override
	{
		if (channel > 2)
			return false;
		auto at = [&](float x, float y, float out[2]) {
			const DistortionCoordinates_t d = ComputeDistortion(eye, x, y);
			const float *c = channel == 0 ? d.rfRed : channel == 1 ? d.rfGreen : d.rfBlue;
			out[0] = c[0];
			out[1] = c[1];
		};
		return q1lens::Invert(at, u, v, result->v);
	}

	// IVRVirtualDisplay
	void Present(const PresentInfo_t *info, uint32_t size) override
	{
		if (size >= sizeof(SharedTextureHandle_t) && info->backbufferTextureHandle)
			xr.Present(info->backbufferTextureHandle);
	}
	void WaitForPresent() override { xr.WaitForPresent(); }
	//! The rates the panels take and the one they run at. Steam Link VR (vrlink) sends the list to the PC, which activates no
	//! headset until it has a rate in it ("No available client display frequencies"). With several, SteamVR shows its refresh
	//! rate setting, and vrcompositor changes the rate while it runs (Prop_DisplaySupportsRuntimeFramerateChange_Bool); the
	//! layer passes it on to Monado.
	void SetRates(PropertyContainerHandle_t c)
	{
		rate = ReadPanelRate();
		VRProperties()->SetFloatProperty(c, Prop_DisplayFrequency_Float, rate.Hz(rate.hz));
		OfferRates(c);
		if (rate.Count() > 1) {
			VRProperties()->SetBoolProperty(c, Prop_DisplaySupportsMultipleFramerates_Bool, true);
			VRProperties()->SetBoolProperty(c, Prop_DisplaySupportsRuntimeFramerateChange_Bool, true);
			// 2099, Prop_Hmd_BlankOnFramerateChange_Bool (not in the public headers; its name is in vrcompositor's own table, between
			// DisplayMinUIAnalogGain and IpdUIRangeMin). Unless a driver says no, vrcompositor (2.19.3, 0x63f38) fades to black and back for
			// every change of a tenth of a Hz of the rate it presents at, whether the panels change or not: at a Quest game's start and end too. Ours
			// go from 60 to 90 without a blank, and to 104 with one of their own (2026-12-25)
			VRProperties()->SetBoolProperty(c, (ETrackedDeviceProperty)2099, false);
		}
		SetPhotonTime(c);
	}

	void OfferRates(PropertyContainerHandle_t c)
	{
		float hz[Q1D_RATES];
		std::string names;
		uint32_t up[Q1D_RATES];
		const uint32_t n = q1d_rates_up(rate.rates, up);
		for (uint32_t i = 0; i < n; i++) {
			hz[i] = rate.Hz(up[i]);
			names += " " + std::to_string(up[i]);
		}
		Log("quest1: display frequency %.3f Hz, offered:%s\n", rate.Hz(rate.hz), names.c_str());
		VRProperties()->SetProperty(c, Prop_DisplayAvailableFrameRates_Float_Array, hz, n * sizeof(float), k_unFloatPropertyTag);
	}

	//! Monado wakes the frame thread ~15 ms before the vsync that latches the frame, which is shown half a period later: 22 ms
	//! at 72 Hz, a share of the period
	void SetPhotonTime(PropertyContainerHandle_t c)
	{
		const int64_t period = locked ? q1d_real_period_ns(Q1_LOCK_HZ) : rate.period;
		VRProperties()->SetFloatProperty(c, Prop_SecondsFromVsyncToPhotons_Float, 0.022f * period / q1d_real_period_ns(Q1D_HZ_BASE));
	}

	//! A Quest game runs: SteamVR at 72 for it, the panels at the rate chosen (quest1_rate_lock.h). encore-run leaves the game's key in a file;
	//! its rate is written before the game's first frame, some 10 s later. SteamVR's own setting is not touched
	void FollowGame(PropertyContainerHandle_t c, bool streams)
	{
		q1_rate_lock *l = RateLock();
		if (!l)
			return;
		const std::string dir = "/run/user/" + std::to_string(getuid());
		const bool runs = !streams && q1game::Runs((dir + "/encore-game").c_str());
		EVRSettingsError err = VRSettingsError_None;
		uint32_t panel = 0;
		if (streams)
			gameRan = 0;  // the stream's own rate, at once
		if (q1_lock_holds(runs, (int64_t)(MonotonicSeconds() * 1e9), &gameRan)) {
			panel = rate.Meant(VRSettings()->GetFloat("steamvr", "preferredRefreshRate", &err));
			panel = err == VRSettingsError_None && panel ? panel : Q1D_HZ_BASE;
		}
		if (runs) {
			const std::string key = q1game::Key((dir + "/encore-game-key").c_str());
			if (!key.empty()) {
				const float has = VRSettings()->GetFloat(key.c_str(), "preferredRefreshRate", &err);
				const float want = rate.Hz(q1_lock_game_hz(panel, err == VRSettingsError_None ? has : 0));
				if (q1_lock_game_hz(panel, err == VRSettingsError_None ? has : 0) && !(err == VRSettingsError_None && fabsf(has - want) < 0.09f)) {
					VRSettings()->SetFloat(key.c_str(), "preferredRefreshRate", want, &err);
					Log("quest1: a Quest game: %.2f Hz for it, the panels at %u\n", want, panel);
				}
			}
		}
		q1_lock_say(l, panel, (int64_t)(MonotonicSeconds() * 1e9));
		int64_t v, p;
		uint64_t n;
		const bool on = q1_lock_clock(l, (int64_t)(MonotonicSeconds() * 1e9), &v, &p, &n);
		if (on != locked) {
			locked = on;
			SetPhotonTime(c);
		}
	}

	//! SteamVR's refresh rate setting, held to the panels' rates. A rate by its name (90, as Steam's quick menu writes it) is
	//! made the panels' own (89.77): vrcompositor takes one within 0.1 Hz of the list only. What nobody chose is put back (rate_choice.h).
	//! Steam Link VR has a setting of its own (vrlink.client), which its first stream writes and no page of the headset shows:
	//! it follows SteamVR's, so that a stream does not take the panels to another rate than the one chosen. Not while one runs:
	//! the PC makes its pictures for the rate it was told at the start.
	void FollowRate(bool streams)
	{
		EVRSettingsError err = VRSettingsError_None;
		float hz = VRSettings()->GetFloat("steamvr", "preferredRefreshRate", &err);
		if (err != VRSettingsError_None)
			return;
		const uint32_t meant = rate.Meant(hz), was = choice.chosen;
		const uint32_t is = choice.Read(meant, rate.Takes(was), access("/tmp/quest1-unworn", F_OK) != 0, MonotonicSeconds(), Q1D_HZ_BASE);
		if (is != meant)
			Log("quest1: refresh rate: SteamVR's setting says %.2f Hz, which nobody chose or the panels do not take: %u\n", hz, is);
		else if (is != was)
			Log("quest1: refresh rate: %u Hz chosen\n", is);
		const float exact = rate.Hz(is);
		if (fabsf(hz - exact) > 0.09f) {
			VRSettings()->SetFloat("steamvr", "preferredRefreshRate", exact, &err);
			hz = exact;
		}
		if (streams)
			return;
		if (fabsf(VRSettings()->GetFloat("vrlink.client", "preferredRefreshRate", &err) - hz) > 0.09f)
			VRSettings()->SetFloat("vrlink.client", "preferredRefreshRate", hz, &err);
	}

	//! Twice a second: the panels run at another rate now, or a rate did not hold and Monado went back to 72. SteamVR then goes
	//! back too, by its own setting (FollowRate), and offers that rate no more until it starts again.
	void PollRate()
	{
		if (id == k_unTrackedDeviceIndexInvalid)
			return;
		const PanelRate was = rate;
		const PropertyContainerHandle_t c = VRProperties()->TrackedDeviceToPropertyContainer(id);
		rate = ReadPanelRate();
		// (a rate that comes back, with a Monado started anew, is offered at SteamVR's next start: the layer has the modes
		// it started with)
		uint32_t n = 0, now[Q1D_RATES] = {};
		for (uint32_t i = 0; i < was.Count(); i++)
			if (was.rates[i] == Q1D_HZ_BASE || rate.Takes(was.rates[i]))
				now[n++] = was.rates[i];
		memcpy(rate.rates, now, sizeof(now));
		if (rate.hz != was.hz) {
			SetPhotonTime(c);
			Log("quest1: the panels run at %.3f Hz\n", rate.Hz(rate.hz));
		}
		if (was.Count() > 1) {
			struct stat st;
			// (vrlink reads the head's pose before its first picture is shown: the PC has said its rate by then)
			const bool streams = (stat("/tmp/quest1-streaming", &st) == 0 && time(nullptr) - st.st_mtime < 3) || VrlinkRuns();
			FollowRate(streams);
			FollowGame(c, streams);
		}
		if (n < was.Count())
			OfferRates(c);
	}

	bool GetTimeSinceLastVsync(float *seconds, uint64_t *counter) override
	{
		return xr.TimeSinceLastVsync(seconds, counter);
	}

private:
	XrBackend &xr;
	uint32_t id = k_unTrackedDeviceIndexInvalid;
	bool locked = false; //!< vrcompositor has a Quest game's vblanks
	int64_t gameRan = 0; //!< when a Quest game last ran (q1_lock_holds)
	PanelRate rate; //!< as last read (`rates`: still offered)
	q1rate::Choice choice;
	VRInputComponentHandle_t proximity = k_ulInvalidInputComponentHandle; //!< /proximity (worn)
	int proximitySent = -1;
	std::mutex poseMutex;
	DriverPose_t lastPose{};
	std::thread poseThread;
	std::atomic<bool> poseThreadRunning{false};
};
