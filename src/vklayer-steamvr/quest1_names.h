// quest1_names.h: the extensions a program asks for, each once.
//
// The Vulkan loader of Meta's Android 10 (libvulkan.so, CreateInfoWrapper's SanitizeExtensions) makes room for as many names as the smaller
// of two counts, those asked for and those the driver has, and then writes every name it finds in the driver's list. A program that gives
// one twice, as Vulkan allows, makes it write past the end: a Quest game's engine, which joins its own list with the OpenXR runtime's,
// died at its start of a corrupted heap (2026-12-24), and one that dies later says nothing of the cause.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

//! Puts `name` behind the *n of `names`, unless it is there. False when it was.
static inline bool q1_name_add(const char **names, uint32_t *n, const char *name)
{
	for (uint32_t i = 0; i < *n; i++)
		if (!strcmp(names[i], name))
			return false;
	names[(*n)++] = name;
	return true;
}
