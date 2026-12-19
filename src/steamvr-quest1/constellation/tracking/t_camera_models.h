// Quest1-SteamOS: the camera model the vendored constellation tracker (constellation/NOTICE.md) projects with, in
// place of Monado's t_camera_models.h: the Quest's fisheye (wmr_optical.h, Camera) behind two functions the driver
// fills in. Camera axes as OpenCV's (x right, y down, z forward). fx, fy: the focal length in pixels, which the
// tracker uses to turn pixel tolerances into normalised ones.
#pragma once
#include <stdbool.h>

struct t_camera_model_params
{
	float fx, fy;
	const void *ctx;
	//! a point in the camera's frame to pixels; false only behind the lens' field (pixels outside the image are fine)
	bool (*project)(const void *ctx, float x, float y, float z, float *px, float *py);
	//! pixels to the normalised pinhole point (x/z, y/z) of the ray
	bool (*undistort)(const void *ctx, float px, float py, float *nx, float *ny);
};

static inline bool
t_camera_models_project(const struct t_camera_model_params *p, float x, float y, float z, float *out_x, float *out_y)
{
	return p->project(p->ctx, x, y, z, out_x, out_y);
}

static inline bool
t_camera_models_undistort(const struct t_camera_model_params *p, float x, float y, float *out_x, float *out_y)
{
	return p->undistort(p->ctx, x, y, out_x, out_y);
}
