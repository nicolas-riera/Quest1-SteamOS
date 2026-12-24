#!/usr/bin/env python3
"""Writes quest1_exports.inc: every function that a program linked with -lvulkan may need from libvulkan.so.1.

    python3 gen_exports.py VK_XML [> quest1_exports.inc]      e.g. /root/Vulkan-Headers/registry/vk.xml

The rule is Khronos' loader's: the functions of every core version, and those of the window system extensions: KHR extensions that
need VK_KHR_surface, VK_KHR_swapchain or VK_KHR_display, for no platform or for Linux's (X11, Wayland), and the headless surface.
To run again when Vulkan has a new version (tests/test_vkshim_exports.py says so).

A line: Q1X(what the first parameter belongs to: I an instance, D a device; what a missing one answers: R a VkResult, V nothing,
Z zero; return type; name; parameters; arguments; first argument). Grouped by the version or extension that brings
them: older headers leave out what they do not know.
"""
import re
import sys
import xml.etree.ElementTree as ET

INSTANCE = {"VkInstance", "VkPhysicalDevice"}
DEVICE = {"VkDevice", "VkQueue", "VkCommandBuffer"}
PLATFORMS = {None, "xlib", "xcb", "wayland"}
WSI = {"VK_KHR_surface", "VK_KHR_swapchain", "VK_KHR_display"}
# the shim has its own: they have no instance yet, or do more than pass on
BY_HAND = {"vkCreateInstance", "vkDestroyInstance", "vkGetInstanceProcAddr", "vkGetDeviceProcAddr", "vkCreateDevice",
           "vkDestroyDevice"}
# the window systems' types without their headers, the same for the calling convention
OPAQUE = [(r"\bxcb_connection_t\b", "void"), (r"\bxcb_(window|visualid)_t\b", "uint32_t"), (r"\bDisplay\b", "void"),
          (r"\bVisualID\b", "unsigned long"), (r"\bstruct wl_display\b", "void"),
          (r"\bVk(Xcb|Xlib|Wayland)SurfaceCreateInfoKHR\b", "void")]


def for_vulkan(e):
    return "vulkan" in (e.get("api") or "vulkan").split(",")


def text(e):
    """The C text of a <param> or <proto>, without comments."""
    return re.sub(r"\s+", " ", "".join([e.text or ""] + [("" if c.tag == "comment" else c.text or "") + (c.tail or "") for c in e])).strip()


def commands(root):
    out, alias = {}, {}
    for c in root.findall("commands/command"):
        if c.get("alias"):
            alias[c.get("name")] = c.get("alias")
        elif for_vulkan(c):
            proto = c.find("proto")
            params = [p for p in c.findall("param") if for_vulkan(p)]
            out[proto.find("name").text] = (proto.find("type").text, [(p.find("type").text, p.find("name").text, text(p)) for p in params])
    for a, b in alias.items():
        if b in out:
            out[a] = out[b]
    return out


def groups(root):
    """[(the macro that says the headers have it, [names])], each function once."""
    seen, out = set(), []

    def add(macro, node):
        names = []
        for r in node.findall("require"):
            if for_vulkan(r):
                names += [c.get("name") for c in r.findall("command") if c.get("name") not in seen and not seen.add(c.get("name"))]
        if names:
            out.append((macro, names))

    for f in root.findall("feature"):
        if for_vulkan(f) or "vulkanbase" in (f.get("api") or ""):
            # Vulkan 1.1 and later come in parts (VK_BASE_VERSION_1_2, VK_GRAPHICS_VERSION_1_2...): the headers have one macro
            n = re.search(r"VERSION_(\d+_\d+)$", f.get("name"))
            add("VK_VERSION_" + n.group(1), f)
    for e in root.findall("extensions/extension"):
        name = e.get("name")
        if "vulkan" not in e.get("supported", "").split(",") or e.get("platform") not in PLATFORMS:
            continue
        needs = set(re.findall(r"\w+", e.get("depends", "")))
        if name in WSI or name == "VK_EXT_headless_surface" or (name.startswith("VK_KHR_") and needs & WSI):
            add(name if e.get("platform") is None else "VK_KHR_surface", e)
    return out


def generate(xml):
    root = ET.parse(xml).getroot()
    cmds = commands(root)
    header = [t for t in root.findall("types/type") if (t.findtext("name") or "") == "VK_HEADER_VERSION"][0]
    lines = ["// Made by gen_exports.py from Khronos' registry (vk.xml, header version %s): not to be edited."
             % "".join(header.itertext()).split()[-1]]
    merged = {}
    for macro, names in groups(root):
        merged.setdefault(macro, []).extend(names)
    for macro, names in merged.items():
        body = []
        for n in names:
            ret, params = cmds[n]
            if n in BY_HAND or params[0][0] not in INSTANCE | DEVICE:
                continue
            level = "I" if params[0][0] in INSTANCE else "D"
            kind = {"VkResult": "R", "void": "V"}.get(ret, "Z")
            decl = ", ".join(p[2] for p in params)
            for a, b in OPAQUE:
                decl = re.sub(a, b, decl)
            body.append("Q1X(%s, %s, %s, %s, (%s), (%s), %s)" % (level, kind, ret, n, decl, ", ".join(p[1] for p in params), params[0][1]))
        if body:
            lines += ["#ifdef " + macro] + body + ["#endif"]
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    sys.stdout.write(generate(sys.argv[1]))
