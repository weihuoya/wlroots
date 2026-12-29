#include <assert.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#ifdef __FreeBSD__
#include <sys/sysctl.h>
#include <sys/user.h>
#endif
#include <wayland-server-core.h>
#include <wlr/types/wlr_alpha_modifier_v1.h>
#include <wlr/types/wlr_color_management_v1.h>
#include <wlr/types/wlr_color_representation_v1.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/transform.h>
#include "types/wlr_scene.h"

#include <wlr/config.h>

#if WLR_HAS_XWAYLAND
#include <wlr/xwayland/xwayland.h>
#endif

static double get_surface_preferred_buffer_scale(struct wlr_surface *surface) {
	double scale = 1;
	struct wlr_surface_output *surface_output;
	wl_list_for_each(surface_output, &surface->current_outputs, link) {
		if (surface_output->output->scale > scale) {
			scale = surface_output->output->scale;
		}
	}
	return scale;
}

#define FULLSCREEN_SCALE_HINT_MAX 4.0

static bool pid_get_parent(pid_t pid, pid_t *parent) {
#if defined(__linux__)
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
	FILE *f = fopen(path, "r");
	if (f == NULL) {
		return false;
	}
	char buf[512];
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';
	/* "<pid> (<comm>) <state> <ppid> ...", comm may contain spaces */
	char *end = strrchr(buf, ')');
	int ppid = 0;
	if (end == NULL || sscanf(end + 1, " %*c %d", &ppid) != 1) {
		return false;
	}
	*parent = (pid_t)ppid;
	return true;
#elif defined(__FreeBSD__)
	int mib[] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)pid };
	struct kinfo_proc proc;
	size_t len = sizeof(proc);
	if (sysctl(mib, 4, &proc, &len, NULL, 0) != 0 || len != sizeof(proc)) {
		return false;
	}
	*parent = proc.ki_ppid;
	return true;
#else
	(void)pid;
	(void)parent;
	return false;
#endif
}

bool scene_surface_pid_descends_from(pid_t pid, pid_t ancestor) {
	for (int depth = 0; depth < 64; depth++) {
		if (pid == ancestor) {
			return true;
		}
		if (pid <= 1 || !pid_get_parent(pid, &pid)) {
			return false;
		}
	}
	return false;
}

static bool scale_hint_factor_valid(double factor) {
	return isfinite(factor) && factor > 0.0 && factor <= FULLSCREEN_SCALE_HINT_MAX;
}

static double fullscreen_scale_hint(struct wlr_surface *surface,
		struct wlr_output *output) {
	double factor = 0.0;
	const char *env = getenv("WLR_FULLSCREEN_SCALE_HINT");
	if (env != NULL) {
		char *end;
		factor = strtod(env, &end);
		if (end != env) {
			while (isspace((unsigned char)*end)) {
				end++;
			}
		}
		if (end == env || *end != '\0') {
			factor = 0.0;
		}
	}
	const char *path = getenv("WLR_FULLSCREEN_SCALE_HINT_FILE");
	FILE *f = path != NULL ? fopen(path, "r") : NULL;
	if (f != NULL) {
		pid_t client = 0;
	#if WLR_HAS_XWAYLAND
		struct wlr_xwayland_surface *xsurface =
			wlr_xwayland_surface_try_from_wlr_surface(surface);
		if (xsurface != NULL) {
			client = xsurface->pid;
		}
	#endif
		if (client <= 0) {
			wl_client_get_credentials(wl_resource_get_client(surface->resource),
				&client, NULL, NULL);
		}
		bool found = false;
		char line[128];
		while (fgets(line, sizeof(line), f) != NULL) {
			double file_factor = 0.0;
			int owner = 0;
			char name[64];
			int n = sscanf(line, "%lf %d %63s", &file_factor, &owner, name);
			if (n < 1 || !scale_hint_factor_valid(file_factor)) {
				continue;
			}
			if (n >= 2 && owner > 0 &&
					!scene_surface_pid_descends_from(client, (pid_t)owner)) {
				continue;
			}
			if (n == 3) {
				if (strcmp(name, output->name) == 0) {
					factor = file_factor;
					break;
				}
			} else if (!found) {
				factor = file_factor;
				found = true;
			}
		}
		fclose(f);
	}
	if (!scale_hint_factor_valid(factor)) {
		return 0.0;
	}
	return factor;
}

static bool scene_surface_is_fullscreen(struct wlr_scene_surface *surface) {
	struct wlr_xdg_toplevel *toplevel =
		wlr_xdg_toplevel_try_from_wlr_surface(surface->surface);
	if (toplevel != NULL) {
		return toplevel->current.fullscreen;
	}

#if WLR_HAS_XWAYLAND
	struct wlr_xwayland_surface *xsurface =
		wlr_xwayland_surface_try_from_wlr_surface(surface->surface);
	if (xsurface != NULL) {
		return xsurface->fullscreen;
	}
#endif

	return false;
}

static bool scene_surface_update_fullscreen(struct wlr_scene_surface *surface) {
	bool fullscreen = scene_surface_is_fullscreen(surface);
	if (surface->scale_hint_fullscreen == fullscreen) {
		return false;
	}
	surface->scale_hint_fullscreen = fullscreen;
	return true;
}

static bool scene_surface_fills_output(struct wlr_scene_surface *surface,
		struct wlr_output *output) {
	struct wlr_scene_buffer *buffer = surface->buffer;
	int width = 0, height = 0;
	if (buffer->dst_width > 0 && buffer->dst_height > 0) {
		width = buffer->dst_width;
		height = buffer->dst_height;
	} else if (buffer->buffer != NULL) {
		width = buffer->buffer->width;
		height = buffer->buffer->height;
		wlr_output_transform_coords(buffer->transform, &width, &height);
	}
	int out_width, out_height;
	wlr_output_effective_resolution(output, &out_width, &out_height);
	return width > 0 && width == out_width && height == out_height;
}

double scene_surface_scale_with_hint(double scale, double factor) {
	/* round to the protocol's 1/120 steps so float noise can't bump ceil(scale) */
	scale = round(scale * factor * 120.0) / 120.0;
	return fmax(scale, 1.0 / 120.0);
}

static void scene_surface_update_scale(struct wlr_scene_surface *surface) {
	struct wlr_scene_output *primary = surface->buffer->primary_output;
	if (primary == NULL) {
		return;
	}
	double scale = get_surface_preferred_buffer_scale(surface->surface);
	if (scene_surface_is_fullscreen(surface) &&
			scene_surface_fills_output(surface, primary->output)) {
		double factor = fullscreen_scale_hint(surface->surface, primary->output);
		if (factor > 0.0) {
			scale = scene_surface_scale_with_hint(scale, factor);
		}
	}
	wlr_fractional_scale_v1_notify_scale(surface->surface, scale);
	wlr_surface_set_preferred_buffer_scale(surface->surface, ceil(scale));
}

#if WLR_HAS_XWAYLAND
static void handle_scene_surface_xwayland_destroy(struct wl_listener *listener,
		void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, xwayland_destroy);
	wl_list_remove(&surface->xwayland_destroy.link);
	wl_list_remove(&surface->xwayland_fullscreen.link);
	wl_list_init(&surface->xwayland_destroy.link);
	wl_list_init(&surface->xwayland_fullscreen.link);
}

static void handle_scene_surface_xwayland_fullscreen(struct wl_listener *listener,
		void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, xwayland_fullscreen);
	if (scene_surface_update_fullscreen(surface)) {
		scene_surface_update_scale(surface);
	}
}

static void scene_surface_listen_xwayland(struct wlr_scene_surface *surface) {
	if (!wl_list_empty(&surface->xwayland_destroy.link)) {
		return;
	}
	struct wlr_xwayland_surface *xsurface =
		wlr_xwayland_surface_try_from_wlr_surface(surface->surface);
	if (xsurface == NULL) {
		return;
	}
	surface->xwayland_destroy.notify = handle_scene_surface_xwayland_destroy;
	wl_signal_add(&xsurface->events.destroy, &surface->xwayland_destroy);
	surface->xwayland_fullscreen.notify = handle_scene_surface_xwayland_fullscreen;
	wl_signal_add(&xsurface->events.set_fullscreen, &surface->xwayland_fullscreen);
}
#endif

// Output used for frame pacing (surface frame callbacks, presentation
// time feedback, etc), may be NULL
static struct wlr_output *get_surface_frame_pacing_output(struct wlr_surface *surface) {
	struct wlr_output *frame_pacing_output = NULL;
	struct wlr_surface_output *surface_output;
	wl_list_for_each(surface_output, &surface->current_outputs, link) {
		if (!surface_output->suspended && (frame_pacing_output == NULL ||
				surface_output->output->refresh > frame_pacing_output->refresh)) {
			frame_pacing_output = surface_output->output;
		}
	}
	return frame_pacing_output;
}

static int get_tf_preference(enum wlr_color_transfer_function tf) {
	switch (tf) {
	case WLR_COLOR_TRANSFER_FUNCTION_GAMMA22:
		return 0;
	case WLR_COLOR_TRANSFER_FUNCTION_ST2084_PQ:
		return 1;
	case WLR_COLOR_TRANSFER_FUNCTION_BT1886:
	case WLR_COLOR_TRANSFER_FUNCTION_SRGB:
	case WLR_COLOR_TRANSFER_FUNCTION_EXT_LINEAR:
		return -1;
	}
	abort(); // unreachable
}

static int get_primaries_preference(enum wlr_color_named_primaries primaries) {
	switch (primaries) {
	case WLR_COLOR_NAMED_PRIMARIES_SRGB:
		return 0;
	case WLR_COLOR_NAMED_PRIMARIES_BT2020:
		return 1;
	}
	abort(); // unreachable
}

static void get_surface_preferred_image_description(struct wlr_surface *surface,
		struct wlr_image_description_v1_data *out) {
	struct wlr_output_image_description preferred = {
		.transfer_function = WLR_COLOR_TRANSFER_FUNCTION_SRGB,
		.primaries = WLR_COLOR_NAMED_PRIMARIES_SRGB,
	};

	struct wlr_surface_output *surface_output;
	wl_list_for_each(surface_output, &surface->current_outputs, link) {
		const struct wlr_output_image_description *img_desc =
			surface_output->output->image_description;
		if (img_desc == NULL) {
			continue;
		}
		if (get_tf_preference(preferred.transfer_function) < get_tf_preference(img_desc->transfer_function)) {
			preferred.transfer_function = img_desc->transfer_function;
		}
		if (get_primaries_preference(preferred.primaries) < get_primaries_preference(img_desc->primaries)) {
			preferred.primaries = img_desc->primaries;
		}
	}

	*out = (struct wlr_image_description_v1_data){
		.tf_named = wlr_color_manager_v1_transfer_function_from_wlr(preferred.transfer_function),
		.primaries_named = wlr_color_manager_v1_primaries_from_wlr(preferred.primaries),
	};
}

static void handle_scene_buffer_outputs_update(
		struct wl_listener *listener, void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, outputs_update);
	struct wlr_scene_outputs_update_event *event = data;
	struct wlr_scene *scene = scene_node_get_root(&surface->buffer->node);

	// If the surface is no longer visible on any output in the scene, keep the
	// last sent preferred configuration to avoid unnecessary redraws
	bool suspend = event->size == 0;

	// To avoid sending redundant leave/enter events when a surface is hidden and then shown
	// without moving to a different output the following policy is implemented:
	//
	// 1. When a surface transitions from being visible on >0 outputs to being visible on 0 outputs
	//    don't send any leave events.
	//
	// 2. When a surface transitions from being visible on 0 outputs to being visible on >0 outputs
	//    send leave events for all entered outputs on which the surface is no longer visible as
	//    well as enter events for any outputs not already entered.
	struct wlr_surface_output *entered_output, *tmp;
	wl_list_for_each_safe(entered_output, tmp, &surface->surface->current_outputs, link) {
		bool active = false;
		for (size_t i = 0; i < event->size; i++) {
			if (entered_output->output == event->active[i]->output) {
				active = true;
				break;
			}
		}

		struct wlr_scene_output *scene_output;
		wl_list_for_each(scene_output, &scene->outputs, link) {
			if (scene_output->output == entered_output->output) {
				entered_output->suspended = suspend;
				if (!suspend && !active) {
					wlr_surface_send_leave(surface->surface, entered_output->output);
				}
				break;
			}
		}
	}

	// No reason to update the preferred configuration if we aren't sending leave/enter events.
	if (suspend) {
		return;
	}

	for (size_t i = 0; i < event->size; i++) {
		// This function internally checks if an enter event was already sent for the output
		// to avoid sending redundant events.
		wlr_surface_send_enter(surface->surface, event->active[i]->output);
	}

	scene_surface_update_scale(surface);

	if (scene->color_manager_v1 != NULL) {
		struct wlr_image_description_v1_data img_desc = {0};
		get_surface_preferred_image_description(surface->surface, &img_desc);
		wlr_color_manager_v1_set_surface_preferred_image_description(scene->color_manager_v1,
			surface->surface, &img_desc);
	}
}

static void handle_scene_buffer_output_sample(
		struct wl_listener *listener, void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, output_sample);
	const struct wlr_scene_output_sample_event *event = data;
	struct wlr_output *output = event->output->output;

	bool fullscreen_changed = scene_surface_update_fullscreen(surface);
	if (fullscreen_changed || surface->scale_hint_fullscreen) {
		scene_surface_update_scale(surface);
	}

	struct wlr_linux_drm_syncobj_surface_v1_state *syncobj_surface_state =
	wlr_linux_drm_syncobj_v1_get_surface_state(surface->surface);
	if (syncobj_surface_state != NULL && event->release_timeline != NULL) {
		wlr_linux_drm_syncobj_v1_state_add_release_point(syncobj_surface_state,
			event->release_timeline, event->release_point, output->event_loop);
	}

	if (get_surface_frame_pacing_output(surface->surface) != output) {
		return;
	}

	if (event->direct_scanout) {
		wlr_presentation_surface_scanned_out_on_output(surface->surface, output);
	} else {
		wlr_presentation_surface_textured_on_output(surface->surface, output);
	}
}

static void handle_scene_buffer_frame_done(
		struct wl_listener *listener, void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, frame_done);
	struct wlr_scene_frame_done_event *event = data;
	if (get_surface_frame_pacing_output(surface->surface) != event->output->output) {
		return;
	}

	wlr_surface_send_frame_done(surface->surface, &event->when);
}

void wlr_scene_surface_send_frame_done(struct wlr_scene_surface *scene_surface,
		const struct timespec *when) {
	if (!pixman_region32_empty(&scene_surface->buffer->node.visible)) {
		wlr_surface_send_frame_done(scene_surface->surface, when);
	}
}

static void scene_surface_handle_surface_destroy(
		struct wl_listener *listener, void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, surface_destroy);

	wlr_scene_node_destroy(&surface->buffer->node);
}

// This is used for wlr_scene where it unconditionally locks buffers preventing
// reuse of the existing texture for shm clients. With the usage pattern of
// wlr_scene surface handling, we can mark its locked buffer as safe
// for mutation.
static void client_buffer_mark_next_can_damage(struct wlr_client_buffer *buffer) {
	buffer->n_ignore_locks++;
}

static void scene_buffer_unmark_client_buffer(struct wlr_scene_buffer *scene_buffer) {
	if (!scene_buffer->buffer) {
		return;
	}

	struct wlr_client_buffer *buffer = wlr_client_buffer_get(scene_buffer->buffer);
	if (!buffer) {
		return;
	}

	// If the buffer was a single-pixel buffer where we cached its color
	// then it won't have been marked as damage-allowed.
	if (buffer->n_ignore_locks > 0) {
		buffer->n_ignore_locks--;
	}
}

static int min(int a, int b) {
	return a < b ? a : b;
}

static void surface_reconfigure(struct wlr_scene_surface *scene_surface) {
#if WLR_HAS_XWAYLAND
	scene_surface_listen_xwayland(scene_surface);
#endif

	struct wlr_scene_buffer *scene_buffer = scene_surface->buffer;
	struct wlr_surface *surface = scene_surface->surface;
	struct wlr_surface_state *state = &surface->current;

	struct wlr_fbox src_box;
	wlr_surface_get_buffer_source_box(surface, &src_box);

	pixman_region32_t opaque;
	pixman_region32_init(&opaque);
	pixman_region32_copy(&opaque, &surface->opaque_region);

	int width = state->width;
	int height = state->height;

	if (!wlr_box_empty(&scene_surface->clip)) {
		struct wlr_box *clip = &scene_surface->clip;

		int buffer_width = state->buffer_width;
		int buffer_height = state->buffer_height;
		width = min(clip->width, width - clip->x);
		height = min(clip->height, height - clip->y);

		wlr_fbox_transform(&src_box, &src_box, state->transform,
			buffer_width, buffer_height);
		wlr_output_transform_coords(state->transform, &buffer_width, &buffer_height);

		src_box.x += (double)(clip->x * src_box.width) / state->width;
		src_box.y += (double)(clip->y * src_box.height) / state->height;
		src_box.width *= (double)width / state->width;
		src_box.height *= (double)height / state->height;

		wlr_fbox_transform(&src_box, &src_box, wlr_output_transform_invert(state->transform),
			buffer_width, buffer_height);

		pixman_region32_translate(&opaque, -clip->x, -clip->y);
		pixman_region32_intersect_rect(&opaque, &opaque, 0, 0, width, height);
	}

	if (width <= 0 || height <= 0) {
		wlr_scene_buffer_set_buffer(scene_buffer, NULL);
		pixman_region32_fini(&opaque);
		return;
	}

	float opacity = 1.0;
	const struct wlr_alpha_modifier_surface_v1_state *alpha_modifier_state =
		wlr_alpha_modifier_v1_get_surface_state(surface);
	if (alpha_modifier_state != NULL) {
		opacity = (float)alpha_modifier_state->multiplier;
	}

	enum wlr_color_transfer_function tf = WLR_COLOR_TRANSFER_FUNCTION_SRGB;
	enum wlr_color_named_primaries primaries = WLR_COLOR_NAMED_PRIMARIES_SRGB;
	const struct wlr_image_description_v1_data *img_desc =
		wlr_surface_get_image_description_v1_data(surface);
	if (img_desc != NULL) {
		tf = wlr_color_manager_v1_transfer_function_to_wlr(img_desc->tf_named);
		primaries = wlr_color_manager_v1_primaries_to_wlr(img_desc->primaries_named);
	}

	enum wlr_color_encoding color_encoding = WLR_COLOR_ENCODING_NONE;
	enum wlr_color_range color_range = WLR_COLOR_RANGE_NONE;
	const struct wlr_color_representation_v1_surface_state *color_repr =
		wlr_color_representation_v1_get_surface_state(surface);
	if (color_repr != NULL) {
		if (color_repr->coefficients != 0) {
			color_encoding = wlr_color_representation_v1_color_encoding_to_wlr(color_repr->coefficients);
		}
		if (color_repr->range != 0) {
			color_range = wlr_color_representation_v1_color_range_to_wlr(color_repr->range);
		}
	}

	/* going fullscreen resizes the surface without changing its outputs */
	bool resized = scene_buffer->dst_width != width || scene_buffer->dst_height != height;

	wlr_scene_buffer_set_opaque_region(scene_buffer, &opaque);
	wlr_scene_buffer_set_source_box(scene_buffer, &src_box);
	wlr_scene_buffer_set_dest_size(scene_buffer, width, height);
	wlr_scene_buffer_set_transform(scene_buffer, state->transform);
	wlr_scene_buffer_set_opacity(scene_buffer, opacity);
	wlr_scene_buffer_set_transfer_function(scene_buffer, tf);
	wlr_scene_buffer_set_primaries(scene_buffer, primaries);
	wlr_scene_buffer_set_color_encoding(scene_buffer, color_encoding);
	wlr_scene_buffer_set_color_range(scene_buffer, color_range);

	scene_buffer_unmark_client_buffer(scene_buffer);

	if (surface->buffer) {
		// If we've cached the buffer's single-pixel buffer color
		// then any in-place updates to the texture wouldn't be
		// reflected in rendering. So only allow in-place texture
		// updates if it's not a single pixel buffer.
		bool is_single_pixel_buffer = false;
		if (&surface->buffer->base == scene_buffer->buffer) {
			// surface->buffer->source may already be NULL if the client destroyed
			// the source buffer. Use cached state from the last buffer set.
			is_single_pixel_buffer = scene_buffer->is_single_pixel_buffer;
		} else if (surface->buffer->source != NULL) {
			struct wlr_single_pixel_buffer_v1 *spb =
				wlr_single_pixel_buffer_v1_try_from_buffer(surface->buffer->source);
			is_single_pixel_buffer = spb != NULL;
		}
		if (!is_single_pixel_buffer) {
			client_buffer_mark_next_can_damage(surface->buffer);
		}

		struct wlr_linux_drm_syncobj_surface_v1_state *syncobj_surface_state =
			wlr_linux_drm_syncobj_v1_get_surface_state(surface);

		struct wlr_scene_buffer_set_buffer_options options = {
			.damage = &surface->buffer_damage,
		};
		if (syncobj_surface_state != NULL) {
			options.wait_timeline = syncobj_surface_state->acquire_timeline;
			options.wait_point = syncobj_surface_state->acquire_point;
		}
		wlr_scene_buffer_set_buffer_with_options(scene_buffer,
			&surface->buffer->base, &options);
	} else {
		wlr_scene_buffer_set_buffer(scene_buffer, NULL);
	}

	pixman_region32_fini(&opaque);

	if (resized || scene_surface_update_fullscreen(scene_surface)) {
		scene_surface_update_scale(scene_surface);
	}
}

static void handle_scene_surface_surface_commit(
		struct wl_listener *listener, void *data) {
	struct wlr_scene_surface *surface =
		wl_container_of(listener, surface, surface_commit);
	struct wlr_scene_buffer *scene_buffer = surface->buffer;

	surface_reconfigure(surface);

	// If the surface has requested a frame done event, honour that. The
	// frame_callback_list will be populated in this case. We should only
	// schedule the frame however if the node is enabled and there is an
	// output intersecting, otherwise the frame done events would never reach
	// the surface anyway.
	int lx, ly;
	bool enabled = wlr_scene_node_coords(&scene_buffer->node, &lx, &ly);
	struct wlr_output *output = get_surface_frame_pacing_output(surface->surface);
	if (!wl_list_empty(&surface->surface->current.frame_callback_list) && output && enabled) {
		wlr_output_schedule_frame(output);
	}
}

static bool scene_buffer_point_accepts_input(struct wlr_scene_buffer *scene_buffer,
		double *sx, double *sy) {
	struct wlr_scene_surface *scene_surface =
		wlr_scene_surface_try_from_buffer(scene_buffer);

	*sx += scene_surface->clip.x;
	*sy += scene_surface->clip.y;

	struct wlr_surface *surface = scene_surface->surface;
#if WLR_HAS_XWAYLAND
	struct wlr_xwayland_surface *xsurface =
		wlr_xwayland_surface_try_from_wlr_surface(surface);
	if (xsurface != NULL) {
		return wlr_xwayland_surface_point_accepts_input(
			xsurface, *sx, *sy);
	}
#endif

	return wlr_surface_point_accepts_input(surface, *sx, *sy);
}

static void surface_addon_destroy(struct wlr_addon *addon) {
	struct wlr_scene_surface *surface = wl_container_of(addon, surface, addon);

	scene_buffer_unmark_client_buffer(surface->buffer);

	wlr_addon_finish(&surface->addon);

	wl_list_remove(&surface->outputs_update.link);
	wl_list_remove(&surface->output_sample.link);
	wl_list_remove(&surface->frame_done.link);
	wl_list_remove(&surface->surface_destroy.link);
	wl_list_remove(&surface->surface_commit.link);
	wl_list_remove(&surface->xwayland_destroy.link);
	wl_list_remove(&surface->xwayland_fullscreen.link);

	free(surface);
}

static const struct wlr_addon_interface surface_addon_impl = {
	.name = "wlr_scene_surface",
	.destroy = surface_addon_destroy,
};

struct wlr_scene_surface *wlr_scene_surface_try_from_buffer(
		struct wlr_scene_buffer *scene_buffer) {
	struct wlr_addon *addon = wlr_addon_find(&scene_buffer->node.addons,
		scene_buffer, &surface_addon_impl);
	if (!addon) {
		return NULL;
	}

	struct wlr_scene_surface *surface = wl_container_of(addon, surface, addon);
	return surface;
}

struct wlr_scene_surface *wlr_scene_surface_create(struct wlr_scene_tree *parent,
		struct wlr_surface *wlr_surface) {
	struct wlr_scene_surface *surface = calloc(1, sizeof(*surface));
	if (surface == NULL) {
		return NULL;
	}

	struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_create(parent, NULL);
	if (!scene_buffer) {
		free(surface);
		return NULL;
	}

	surface->buffer = scene_buffer;
	surface->surface = wlr_surface;
	scene_buffer->point_accepts_input = scene_buffer_point_accepts_input;

	surface->outputs_update.notify = handle_scene_buffer_outputs_update;
	wl_signal_add(&scene_buffer->events.outputs_update, &surface->outputs_update);

	surface->output_sample.notify = handle_scene_buffer_output_sample;
	wl_signal_add(&scene_buffer->events.output_sample, &surface->output_sample);

	surface->frame_done.notify = handle_scene_buffer_frame_done;
	wl_signal_add(&scene_buffer->events.frame_done, &surface->frame_done);

	surface->surface_destroy.notify = scene_surface_handle_surface_destroy;
	wl_signal_add(&wlr_surface->events.destroy, &surface->surface_destroy);

	surface->surface_commit.notify = handle_scene_surface_surface_commit;
	wl_signal_add(&wlr_surface->events.commit, &surface->surface_commit);

	wl_list_init(&surface->xwayland_destroy.link);
	wl_list_init(&surface->xwayland_fullscreen.link);

	wlr_addon_init(&surface->addon, &scene_buffer->node.addons,
		scene_buffer, &surface_addon_impl);

	surface_reconfigure(surface);

	return surface;
}

void scene_surface_set_clip(struct wlr_scene_surface *surface, struct wlr_box *clip) {
	if (wlr_box_equal(clip, &surface->clip)) {
		return;
	}

	if (clip) {
		surface->clip = *clip;
	} else {
		surface->clip = (struct wlr_box){0};
	}

	surface_reconfigure(surface);
}
