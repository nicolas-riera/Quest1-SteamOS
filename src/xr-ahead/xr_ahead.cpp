// xr_ahead.cpp: an OpenXR API layer that gives a game the head as it will be when the game's picture is seen (quest1_head_ahead.h has the why)
//
// SteamVR answers xrLocateViews and xrLocateSpace for the head with the pose of the frame that vrcompositor makes now, whatever time the game asks for. Here the
// answer goes on from there with the head's velocity, which driver_quest1 writes beside each pose. The controllers have theirs in SteamVR already.
// Only where QUEST1_HEAD_AHEAD is set (its manifest; src/encore/encore-run), QUEST1_HEAD_AHEAD_OFF leaves it out.
#include "../steamvr-quest1/quest1_head_ahead.h"
#include "place.h"

#define XR_USE_TIMESPEC
#include <time.h>

#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_platform.h>

#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <mutex>
#include <unordered_map>

namespace {

PFN_xrGetInstanceProcAddr g_next;
PFN_xrDestroyInstance g_destroyInstance;
PFN_xrCreateReferenceSpace g_createReferenceSpace;
PFN_xrDestroySpace g_destroySpace;
PFN_xrLocateSpace g_locateSpace;
PFN_xrLocateViews g_locateViews;
PFN_xrConvertTimeToTimespecTimeKHR g_toTimespec;
XrInstance g_instance;

std::mutex g_lock;
std::unordered_map<XrSpace, XrPosef> g_heads; //!< the spaces that are the head, and where in it

int64_t Mono()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000ll + t.tv_nsec;
}

//! The driver's page, null as long as there is none
q1_ahead_page *Page()
{
	static q1_ahead_page *page;
	static int64_t tried;
	std::lock_guard<std::mutex> l(g_lock);
	const int64_t now = Mono();
	if (page || (tried && now - tried < 1000000000ll))
		return page;
	tried = now;
	const int fd = open(Q1_AHEAD_PATH, O_RDWR | O_CLOEXEC);
	struct stat s;
	if (fd >= 0 && !fstat(fd, &s) && (size_t)s.st_size >= sizeof(q1_ahead_page)) {
		void *m = mmap(nullptr, sizeof(q1_ahead_page), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		page = m == MAP_FAILED ? nullptr : (q1_ahead_page *)m;
	}
	if (fd >= 0)
		close(fd);
	return page;
}

//! One look at the page. False: it was being written
bool Look(q1_ahead_page *page, q1_ahead_page &out)
{
	const uint32_t seq = __atomic_load_n(&page->seq, __ATOMIC_ACQUIRE);
	if (seq & 1)
		return false;
	out = *page;
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	out.seq = seq;
	return __atomic_load_n(&page->seq, __ATOMIC_RELAXED) == seq;
}

//! SteamVR asked by `ask` between two looks that agree, so that its pose is the page's; what the head does from there to `at`
template <class F> XrResult Ask(XrTime at, F ask, Step &step)
{
	step.any = false;
	q1_ahead_page *page = Page();
	if (!page)
		return ask();
	__atomic_store_n(&page->reader_ns, Mono(), __ATOMIC_RELAXED);
	timespec t = {(time_t)(at / 1000000000ll), (long)(at % 1000000000ll)};
	if (g_toTimespec)
		g_toTimespec(g_instance, at, &t);
	XrResult r = XR_SUCCESS;
	for (int i = 0; i < 3; i++) {
		q1_ahead_page a, b;
		const bool before = Look(page, a);
		r = ask();
		if (XR_FAILED(r))
			return r;
		if (before && Look(page, b) && a.seq == b.seq) {
			step.any = q1_ahead_step(&a, t.tv_sec * 1000000000ll + t.tv_nsec, step.dq, step.dp);
			break;
		}
	}
	return r;
}

bool Head(XrSpace space, XrPosef &in)
{
	std::lock_guard<std::mutex> l(g_lock);
	const auto i = g_heads.find(space);
	if (i == g_heads.end())
		return false;
	in = i->second;
	return true;
}

Place From(const XrPosef &p) { return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, {p.position.x, p.position.y, p.position.z}}; }
void To(const Place &p, XrPosef &o)
{
	o.orientation = {p.q[0], p.q[1], p.q[2], p.q[3]};
	o.position = {p.p[0], p.p[1], p.p[2]};
}

XRAPI_ATTR XrResult XRAPI_CALL CreateReferenceSpace(XrSession session, const XrReferenceSpaceCreateInfo *info, XrSpace *space)
{
	const XrResult r = g_createReferenceSpace(session, info, space);
	if (XR_SUCCEEDED(r) && info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW) {
		std::lock_guard<std::mutex> l(g_lock);
		g_heads[*space] = info->poseInReferenceSpace;
	}
	return r;
}

XRAPI_ATTR XrResult XRAPI_CALL DestroySpace(XrSpace space)
{
	{
		std::lock_guard<std::mutex> l(g_lock);
		g_heads.erase(space);
	}
	return g_destroySpace(space);
}

XRAPI_ATTR XrResult XRAPI_CALL LocateSpace(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation *location)
{
	XrPosef in;
	const bool head = Head(space, in), from = !head && Head(base, in);
	if ((!head && !from) || (head && Head(base, in)))
		return g_locateSpace(space, base, time, location);
	Step step;
	const XrResult r = Ask(time, [&] { return g_locateSpace(space, base, time, location); }, step);
	constexpr XrSpaceLocationFlags known = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
	if (step.any && location && (location->locationFlags & known) == known)
		To(head ? HeadAhead(From(location->pose), From(in), step) : SeenAhead(From(location->pose), From(in), step), location->pose);
	return r;
}

XRAPI_ATTR XrResult XRAPI_CALL LocateViews(XrSession session, const XrViewLocateInfo *info, XrViewState *state, uint32_t room, uint32_t *count, XrView *views)
{
	XrPosef in;
	if (!info || !room || Head(info->space, in))
		return g_locateViews(session, info, state, room, count, views);
	Step step;
	const XrResult r = Ask(info->displayTime, [&] { return g_locateViews(session, info, state, room, count, views); }, step);
	constexpr XrViewStateFlags known = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
	if (step.any && state && count && *count == 2 && room >= 2 && (state->viewStateFlags & known) == known) {
		Place eye[2] = {From(views[0].pose), From(views[1].pose)};
		EyesAhead(eye, step);
		To(eye[0], views[0].pose), To(eye[1], views[1].pose);
	}
	return r;
}

XRAPI_ATTR XrResult XRAPI_CALL DestroyInstance(XrInstance instance)
{
	{
		std::lock_guard<std::mutex> l(g_lock);
		g_heads.clear();
	}
	return g_destroyInstance(instance);
}

XRAPI_ATTR XrResult XRAPI_CALL GetInstanceProcAddr(XrInstance instance, const char *name, PFN_xrVoidFunction *f)
{
	static const struct
	{
		const char *name;
		PFN_xrVoidFunction f;
	} ours[] = {{"xrGetInstanceProcAddr", (PFN_xrVoidFunction)GetInstanceProcAddr}, {"xrDestroyInstance", (PFN_xrVoidFunction)DestroyInstance},
	            {"xrCreateReferenceSpace", (PFN_xrVoidFunction)CreateReferenceSpace}, {"xrDestroySpace", (PFN_xrVoidFunction)DestroySpace},
	            {"xrLocateSpace", (PFN_xrVoidFunction)LocateSpace}, {"xrLocateViews", (PFN_xrVoidFunction)LocateViews}};
	for (const auto &o : ours)
		if (!strcmp(o.name, name)) {
			*f = o.f;
			return XR_SUCCESS;
		}
	return g_next(instance, name, f);
}

XRAPI_ATTR XrResult XRAPI_CALL CreateInstance(const XrInstanceCreateInfo *info, const XrApiLayerCreateInfo *layer, XrInstance *instance)
{
	XrApiLayerCreateInfo down = *layer;
	g_next = layer->nextInfo->nextGetInstanceProcAddr;
	down.nextInfo = layer->nextInfo->next;
	const XrResult r = layer->nextInfo->nextCreateApiLayerInstance(info, &down, instance);
	if (XR_FAILED(r))
		return r;
	g_instance = *instance;
	auto get = [&](const char *name, auto &f) {
		f = nullptr;
		g_next(*instance, name, (PFN_xrVoidFunction *)&f);
	};
	get("xrDestroyInstance", g_destroyInstance);
	get("xrCreateReferenceSpace", g_createReferenceSpace);
	get("xrDestroySpace", g_destroySpace);
	get("xrLocateSpace", g_locateSpace);
	get("xrLocateViews", g_locateViews);
	get("xrConvertTimeToTimespecTimeKHR", g_toTimespec); // (without the extension: SteamVR's times are CLOCK_MONOTONIC's)
	return r;
}

} // namespace

extern "C" __attribute__((visibility("default"))) XRAPI_ATTR XrResult XRAPI_CALL
xrNegotiateLoaderApiLayerInterface(const XrNegotiateLoaderInfo *loader, const char *, XrNegotiateApiLayerRequest *request)
{
	if (!loader || !request || loader->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
	    request->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST || loader->minInterfaceVersion > XR_CURRENT_LOADER_API_LAYER_VERSION)
		return XR_ERROR_INITIALIZATION_FAILED;
	request->layerInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
	request->layerApiVersion = XR_CURRENT_API_VERSION;
	request->getInstanceProcAddr = GetInstanceProcAddr;
	request->createApiLayerInstance = CreateInstance;
	return XR_SUCCESS;
}
