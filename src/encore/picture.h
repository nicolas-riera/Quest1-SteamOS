// picture.h: the games' pictures from Meta's store, read into cairo and written for Steam. WebP (what the store sends) and JPEG with
// their own libraries, PNG with cairo: gdk-pixbuf starts a sandboxed program for each picture on this system (glycin).
#pragma once
#include <cairo.h>

#include <string>

//! The picture, no larger than it takes to cover w x h; null when it is none, broken or larger than 4096 a side.
cairo_surface_t *picture_load(const std::string &file, int w, int h);
bool picture_save_jpeg(cairo_surface_t *s, const std::string &file);
