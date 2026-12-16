// The two room view states of vrcompositor read and set through SteamVR's client interfaces, for roomview_sync.h's rule.
// One thread, beside q1-ptprovider's frames.
#pragma once

#include <openvr.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <unistd.h>

#include "roomview_sync.h"

namespace roomview
{
//! IVRPaths_002's C table (as vrlinkpaths.c) and IVRMailbox_001 (as vrmailbox.cpp): neither is in the public SDK
struct PathRead
{
	uint64_t path;
	void *buf;
	uint32_t bufSize, tag, required;
	int err;
	char *pathStr;
};
struct PathsTable
{
	int (*ReadPathBatch)(uint64_t root, PathRead *batch, uint32_t n);
	int (*WritePathBatch)(uint64_t root, void *batch, uint32_t n);
	int (*StringToHandle)(uint64_t *handle, const char *path);
	int (*HandleToString)(uint64_t handle, char *buf, uint32_t size, uint32_t *used);
};
class Mailbox
{
public:
	virtual int RegisterMailbox(const char *name, uint64_t *handle) = 0;
	virtual int UndoRegisterMailbox(uint64_t handle) = 0;
	virtual int SendMessage(uint64_t handle, const char *address, const char *message) = 0;
	virtual int ReadMessage(uint64_t handle, char *buffer, uint32_t size, uint32_t *bytes) = 0;
};

class SteamVr
{
	static constexpr uint64_t kRoot = 0x600000000ull; //!< the root vrcompositor reads vrlink's paths from
	static constexpr uint32_t kTagInt32 = 2, kTagBool = 4;
	PathsTable *m_paths = nullptr;
	Mailbox *m_mail = nullptr;
	uint64_t m_chromaPid = 0, m_remoteShowing = 0, m_box = 0;
	bool m_scene = false;
	uint32_t m_lastPid = 0;

	template <typename T> T Read(uint64_t path, uint32_t tag)
	{
		uint8_t buf[16] = {};
		PathRead r = {path, buf, sizeof(buf), 0, 0, 0, nullptr};
		m_paths->ReadPathBatch(kRoot, &r, 1);
		return r.err == 0 && r.tag == tag ? *(T *)buf : T{};
	}

public:
	bool Init()
	{
		vr::EVRInitError e = vr::VRInitError_None;
		m_mail = (Mailbox *)vr::VR_GetGenericInterface("IVRMailbox_001", &e);
		if (!m_mail || e != vr::VRInitError_None || m_mail->RegisterMailbox("q1_roomview", &m_box) != 0)
			return false;
		m_paths = (PathsTable *)vr::VR_GetGenericInterface("FnTable:IVRPaths_002", &e);
		if (e != vr::VRInitError_None)
			m_paths = nullptr;
		if (m_paths) {
			m_paths->StringToHandle(&m_chromaPid, "/vrlink/steamvr/chromakey_passthrough_client_pid");
			m_paths->StringToHandle(&m_remoteShowing, "/vrlink/steamvr/remote_scene_app_showing");
		}
		return vr::VRCompositor() && vr::VRApplications() && vr::VRSettings() && vr::VRSystem();
	}

	State Get()
	{
		State s;
		vr::VREvent_t ev;
		while (vr::VRSystem()->PollNextEvent(&ev, sizeof(ev))) // sent for the scene apps' state only
			if (ev.eventType == vr::VREvent_RoomViewShown || ev.eventType == vr::VREvent_RoomViewHidden)
				m_scene = ev.eventType == vr::VREvent_RoomViewShown;
		const uint32_t pid = vr::VRApplications()->GetCurrentSceneProcessId();
		if (pid != m_lastPid) { // off at each app's start
			m_lastPid = pid;
			m_scene = false;
		}
		s.app = pid != 0;
		if (!s.app)
			return s.grid = GridState(), s;
		s.shown = vr::VRCompositor()->GetCurrentGridAlpha() <= 0;
		// a stream that can show the room through the PC's key: without an app on the PC, its grid counts as ours
		if (s.shown && m_paths && Read<int32_t>(m_chromaPid, kTagInt32) == (int32_t)pid)
			s.shown = Read<bool>(m_remoteShowing, kTagBool);
		s.scene = m_scene;
		s.grid = GridState();
		return s;
	}

	bool GridState()
	{
		vr::EVRSettingsError e = vr::VRSettingsError_None;
		return vr::VRSettings()->GetBool("camera", "enableConstructRoomView", &e) && e == vr::VRSettingsError_None;
	}

	//! vrcompositor reads the grid's setting only at its start, so both go through its system layer's mailbox
	void Send(const Order &o)
	{
		char msg[128];
		snprintf(msg, sizeof(msg), "{\"type\":\"set_camera_roomview_enabled%s\",\"enabled\":%s}",
		         o.what == Order::SetScene ? "_forsceneapps" : "", o.on ? "true" : "false");
		const int r = m_mail->SendMessage(m_box, "vrcompositor_systemlayer", msg);
		printf("ptprovider: room view: the %s's set %s%s\n", o.what == Order::SetScene ? "app" : "grid", o.on ? "on" : "off",
		       r ? " (not sent)" : "");
		fflush(stdout);
	}
};
} // namespace roomview
