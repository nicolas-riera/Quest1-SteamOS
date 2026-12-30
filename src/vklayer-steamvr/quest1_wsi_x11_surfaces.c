// quest1_wsi_x11_surfaces.c: part of quest1_wsi_x11.c (included there, not built alone): X11 surfaces, their
// support, capabilities, formats and present modes.

// --- surfaces -------------------------------------------------------------------------------------

#define SURF_MAGIC 0x51315853u
struct surf {
	uint32_t magic;
	xcb_connection_t *conn;
	xcb_window_t win;
	int shows; // something was presented to it (park)
	struct surf *next;
};
static struct surf *surfaces;

static struct surf *find_surf(VkSurfaceKHR s)
{
	pthread_mutex_lock(&g_lock);
	struct surf *p = surfaces;
	while (p && (VkSurfaceKHR)(uintptr_t)p != s)
		p = p->next;
	pthread_mutex_unlock(&g_lock);
	return p;
}

static VkResult new_surface(xcb_connection_t *conn, xcb_window_t win, VkSurfaceKHR *out)
{
	if (!conn)
		return VK_ERROR_INITIALIZATION_FAILED;
	struct surf *s = calloc(1, sizeof(*s));
	if (!s)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	s->magic = SURF_MAGIC;
	s->conn = conn;
	s->win = win;
	pthread_mutex_lock(&g_lock);
	s->next = surfaces;
	surfaces = s;
	pthread_mutex_unlock(&g_lock);
	*out = (VkSurfaceKHR)(uintptr_t)s;
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_CreateXcbSurfaceKHR(VkInstance inst, const VkXcbSurfaceCreateInfoKHR *ci,
                                                              const VkAllocationCallbacks *a, VkSurfaceKHR *out)
{
	return new_surface(ci->connection, ci->window, out);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_CreateXlibSurfaceKHR(VkInstance inst, const VkXlibSurfaceCreateInfoKHR *ci,
                                                               const VkAllocationCallbacks *a, VkSurfaceKHR *out)
{
	static xcb_connection_t *(*get_xcb)(Display *);
	if (!get_xcb) {
		void *h = dlopen("libX11-xcb.so.1", RTLD_NOW | RTLD_LOCAL);
		get_xcb = h ? (xcb_connection_t * (*)(Display *)) dlsym(h, "XGetXCBConnection") : NULL;
		if (!get_xcb) {
			LOG("no XGetXCBConnection (libX11-xcb.so.1)\n");
			return VK_ERROR_INITIALIZATION_FAILED;
		}
	}
	return new_surface(get_xcb(ci->dpy), (xcb_window_t)ci->window, out);
}

static VKAPI_ATTR void VKAPI_CALL hook_DestroySurfaceKHR(VkInstance inst, VkSurfaceKHR surface,
                                                         const VkAllocationCallbacks *a)
{
	if (!surface)
		return;
	pthread_mutex_lock(&g_lock);
	struct surf **pp = &surfaces;
	while (*pp && (VkSurfaceKHR)(uintptr_t)*pp != surface)
		pp = &(*pp)->next;
	struct surf *s = *pp;
	if (s)
		*pp = s->next;
	pthread_mutex_unlock(&g_lock);
	if (s) {
		free(s);
		return;
	}
	((PFN_vkDestroySurfaceKHR)gipa_down(inst, "vkDestroySurfaceKHR"))(inst, surface, a);
}

static VKAPI_ATTR VkBool32 VKAPI_CALL hook_GetPhysicalDeviceXcbPresentationSupportKHR(VkPhysicalDevice pd, uint32_t qf,
                                                                                     xcb_connection_t *c,
                                                                                     xcb_visualid_t v)
{
	return VK_TRUE;
}

static VKAPI_ATTR VkBool32 VKAPI_CALL hook_GetPhysicalDeviceXlibPresentationSupportKHR(VkPhysicalDevice pd, uint32_t qf,
                                                                                      Display *dpy, VisualID v)
{
	return VK_TRUE;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_GetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice pd, uint32_t qf,
                                                                             VkSurfaceKHR surface, VkBool32 *sup)
{
	if (!find_surf(surface))
		return DOWN(PFN_vkGetPhysicalDeviceSurfaceSupportKHR, "vkGetPhysicalDeviceSurfaceSupportKHR")(pd, qf, surface,
		                                                                                               sup);
	*sup = VK_TRUE;
	return VK_SUCCESS;
}

// window size and depth; 0 on failure (window gone)
static int geometry(struct surf *s, uint32_t *w, uint32_t *h, uint8_t *depth)
{
	xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(s->conn, xcb_get_geometry(s->conn, s->win), NULL);
	if (!g)
		return 0;
	*w = g->width;
	*h = g->height;
	if (depth)
		*depth = g->depth;
	free(g);
	return 1;
}

// Whether a window exists, asked over a connection of our own: the app may have closed its by then. 1 yes, 0 no, -1 not known.
#define WATCH_S 10
static int window_exists(xcb_window_t win)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static xcb_connection_t *conn;
	pthread_mutex_lock(&lock);
	if (!conn)
		conn = xcb_connect(NULL, NULL); // (never NULL; one that failed stays, and says so below)
	pthread_mutex_unlock(&lock);
	xcb_generic_error_t *e = NULL;
	xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(conn, xcb_get_geometry(conn, win), &e);
	const int r = g ? 1 : e && e->error_code == XCB_DRAWABLE ? 0 : -1;
	free(g);
	free(e);
	return r;
}

static void fill_caps(struct surf *s, VkSurfaceCapabilitiesKHR *c)
{
	uint32_t w = 0, h = 0;
	memset(c, 0, sizeof(*c));
	c->minImageCount = 2;
	c->maxImageCount = 6;
	if (geometry(s, &w, &h, NULL)) {
		c->currentExtent = (VkExtent2D){w, h};
		c->minImageExtent = c->maxImageExtent = c->currentExtent;
	} else {
		c->currentExtent = (VkExtent2D){UINT32_MAX, UINT32_MAX};
		c->minImageExtent = (VkExtent2D){1, 1};
		c->maxImageExtent = (VkExtent2D){16384, 16384};
	}
	c->maxImageArrayLayers = 1;
	c->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	c->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	c->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR | VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
	c->supportedUsageFlags = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
	                         VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
	                         VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_GetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice pd,
                                                                                  VkSurfaceKHR surface,
                                                                                  VkSurfaceCapabilitiesKHR *caps)
{
	struct surf *s = find_surf(surface);
	if (!s)
		return DOWN(PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR")(
		    pd, surface, caps);
	fill_caps(s, caps);
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_GetPhysicalDeviceSurfaceCapabilities2KHR(
    VkPhysicalDevice pd, const VkPhysicalDeviceSurfaceInfo2KHR *info, VkSurfaceCapabilities2KHR *caps)
{
	struct surf *s = find_surf(info->surface);
	if (!s)
		return DOWN(PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR, "vkGetPhysicalDeviceSurfaceCapabilities2KHR")(
		    pd, info, caps);
	fill_caps(s, &caps->surfaceCapabilities);
	for (VkBaseOutStructure *p = caps->pNext; p; p = p->pNext) {
		if (p->sType == VK_STRUCTURE_TYPE_SHARED_PRESENT_SURFACE_CAPABILITIES_KHR)
			((VkSharedPresentSurfaceCapabilitiesKHR *)p)->sharedPresentSupportedUsageFlags = 0;
		else if (p->sType == VK_STRUCTURE_TYPE_SURFACE_PROTECTED_CAPABILITIES_KHR)
			((VkSurfaceProtectedCapabilitiesKHR *)p)->supportsProtected = VK_FALSE;
	}
	return VK_SUCCESS;
}

static const VkSurfaceFormatKHR formats[] = {
    {VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
    {VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
};
#define NFORMATS (sizeof(formats) / sizeof(formats[0]))

static VKAPI_ATTR VkResult VKAPI_CALL hook_GetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice pd, VkSurfaceKHR surface,
                                                                             uint32_t *count, VkSurfaceFormatKHR *out)
{
	if (!find_surf(surface))
		return DOWN(PFN_vkGetPhysicalDeviceSurfaceFormatsKHR, "vkGetPhysicalDeviceSurfaceFormatsKHR")(pd, surface,
		                                                                                               count, out);
	if (!out) {
		*count = NFORMATS;
		return VK_SUCCESS;
	}
	uint32_t n = *count < NFORMATS ? *count : NFORMATS;
	memcpy(out, formats, n * sizeof(*out));
	*count = n;
	return n < NFORMATS ? VK_INCOMPLETE : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_GetPhysicalDeviceSurfaceFormats2KHR(VkPhysicalDevice pd,
                                                                              const VkPhysicalDeviceSurfaceInfo2KHR *info,
                                                                              uint32_t *count, VkSurfaceFormat2KHR *out)
{
	if (!find_surf(info->surface))
		return DOWN(PFN_vkGetPhysicalDeviceSurfaceFormats2KHR, "vkGetPhysicalDeviceSurfaceFormats2KHR")(pd, info,
		                                                                                                 count, out);
	if (!out) {
		*count = NFORMATS;
		return VK_SUCCESS;
	}
	uint32_t n = *count < NFORMATS ? *count : NFORMATS;
	for (uint32_t i = 0; i < n; i++)
		out[i].surfaceFormat = formats[i];
	*count = n;
	return n < NFORMATS ? VK_INCOMPLETE : VK_SUCCESS;
}

static const VkPresentModeKHR modes[] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR,
                                         VK_PRESENT_MODE_MAILBOX_KHR};
#define NMODES (sizeof(modes) / sizeof(modes[0]))

static VKAPI_ATTR VkResult VKAPI_CALL hook_GetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice pd,
                                                                                  VkSurfaceKHR surface, uint32_t *count,
                                                                                  VkPresentModeKHR *out)
{
	if (!find_surf(surface))
		return DOWN(PFN_vkGetPhysicalDeviceSurfacePresentModesKHR, "vkGetPhysicalDeviceSurfacePresentModesKHR")(
		    pd, surface, count, out);
	if (!out) {
		*count = NMODES;
		return VK_SUCCESS;
	}
	uint32_t n = *count < NMODES ? *count : NMODES;
	memcpy(out, modes, n * sizeof(*out));
	*count = n;
	return n < NMODES ? VK_INCOMPLETE : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_GetPhysicalDevicePresentRectanglesKHR(VkPhysicalDevice pd,
                                                                                VkSurfaceKHR surface, uint32_t *count,
                                                                                VkRect2D *rects)
{
	struct surf *s = find_surf(surface);
	if (!s)
		return DOWN(PFN_vkGetPhysicalDevicePresentRectanglesKHR, "vkGetPhysicalDevicePresentRectanglesKHR")(
		    pd, surface, count, rects);
	if (!rects) {
		*count = 1;
		return VK_SUCCESS;
	}
	if (*count < 1)
		return VK_INCOMPLETE;
	uint32_t w = 0, h = 0;
	geometry(s, &w, &h, NULL);
	rects[0] = (VkRect2D){{0, 0}, {w, h}};
	*count = 1;
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_GetDeviceGroupSurfacePresentModesKHR(VkDevice device, VkSurfaceKHR surface,
                                                                               VkDeviceGroupPresentModeFlagsKHR *m)
{
	if (!find_surf(surface)) {
		struct dev *d = find_dev(device);
		PFN_vkGetDeviceGroupSurfacePresentModesKHR f =
		    d ? (PFN_vkGetDeviceGroupSurfacePresentModesKHR)d->gdpa(device, "vkGetDeviceGroupSurfacePresentModesKHR")
		      : NULL;
		return f ? f(device, surface, m) : VK_ERROR_SURFACE_LOST_KHR;
	}
	*m = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR;
	return VK_SUCCESS;
}
