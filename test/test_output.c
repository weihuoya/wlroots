#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <wlr/types/wlr_output.h>
#include "types/wlr_output.h"

static void test_offload_transform_requirements(void) {
	struct wlr_output output = {
		.width = 1920,
		.height = 1080,
		.transform = WL_OUTPUT_TRANSFORM_90,
		.offload_transform_enabled = true,
	};

	assert(!output_offload_transform(&output));

	output.offload_transform_supported = true;
	assert(output_offload_transform(&output));

	output.offload_transform_enabled = false;
	assert(!output_offload_transform(&output));
	output.offload_transform_enabled = true;

	output.offload_transform_failed = true;
	assert(!output_offload_transform(&output));
	output.offload_transform_failed = false;

	output.attach_render_locks = 1;
	assert(!output_offload_transform(&output));
	output.attach_render_locks = 0;

	output.transform = WL_OUTPUT_TRANSFORM_NORMAL;
	assert(!output_offload_transform(&output));

	output.transform = WL_OUTPUT_TRANSFORM_FLIPPED_90;
	assert(!output_offload_transform(&output));
}

static void test_offload_transform_height_limit(void) {
	struct wlr_output output = {
		.width = 1920,
		.height = 1080,
		.transform = WL_OUTPUT_TRANSFORM_90,
		.offload_transform_enabled = true,
		.offload_transform_supported = true,
		.offload_transform_max_height = 1080,
	};

	assert(!output_offload_transform(&output));
	assert(!output_rotate_plane_fits(&output, WL_OUTPUT_TRANSFORM_90, 1920));
	assert(output_rotate_plane_fits(&output, WL_OUTPUT_TRANSFORM_90, 1080));
	assert(output_rotate_plane_fits(&output, WL_OUTPUT_TRANSFORM_180, 1920));

	output.offload_transform_max_height = 0;
	assert(output_offload_transform(&output));
}

static void test_offload_transform_pending_state(void) {
	struct wlr_output output = {
		.width = 1920,
		.height = 1080,
		.transform = WL_OUTPUT_TRANSFORM_90,
		.offload_transform_enabled = true,
		.offload_transform_supported = true,
	};

	struct wlr_output_state state = {
		.committed = WLR_OUTPUT_STATE_TRANSFORM,
		.transform = WL_OUTPUT_TRANSFORM_NORMAL,
	};
	assert(!output_state_offload_transform(&output, &state));
	assert(output_state_offload_transform(&output, NULL));

	int width, height;
	output_pending_resolution(&output, &state, &width, &height);
	assert(width == 1920 && height == 1080);
	output_pending_buffer_size(&output, &state, &width, &height);
	assert(width == 1920 && height == 1080);

	output.transform = WL_OUTPUT_TRANSFORM_NORMAL;
	state.transform = WL_OUTPUT_TRANSFORM_90;
	assert(output_state_offload_transform(&output, &state));
	assert(!output_offload_transform(&output));
	output_pending_resolution(&output, &state, &width, &height);
	assert(width == 1920 && height == 1080);
	output_pending_buffer_size(&output, &state, &width, &height);
	assert(width == 1080 && height == 1920);
	output_state_apply_offload_transform(&output, &state);
	assert(state.buffer_transform == WL_OUTPUT_TRANSFORM_90);
	assert(state.buffer_dst_box.x == 0 && state.buffer_dst_box.y == 0);
	assert(state.buffer_dst_box.width == 1920 &&
		state.buffer_dst_box.height == 1080);

	output.offload_transform_max_height = 1080;
	state.committed = WLR_OUTPUT_STATE_MODE | WLR_OUTPUT_STATE_TRANSFORM;
	state.mode_type = WLR_OUTPUT_STATE_MODE_CUSTOM;
	state.custom_mode.width = 800;
	state.custom_mode.height = 600;
	state.transform = WL_OUTPUT_TRANSFORM_90;
	assert(output_state_offload_transform(&output, &state));

	state.custom_mode.width = 1200;
	assert(!output_state_offload_transform(&output, &state));
	output_pending_buffer_size(&output, &state, &width, &height);
	assert(width == 1200 && height == 600);
	output_state_apply_offload_transform(&output, &state);
	assert(state.buffer_transform == WL_OUTPUT_TRANSFORM_NORMAL);
	assert(state.buffer_dst_box.width == 0 && state.buffer_dst_box.height == 0);
}

static void test_hardware_cursor_buffer_transform(void) {
	struct wlr_output output = {
		.transform = WL_OUTPUT_TRANSFORM_90,
		.offload_transform_enabled = true,
		.offload_transform_supported = true,
	};
	struct wlr_output_cursor cursor = {
		.output = &output,
	};

	assert(output_cursor_hardware_buffer_transform(&cursor) ==
		WL_OUTPUT_TRANSFORM_90);

	output.offload_transform_supported = false;
	assert(output_cursor_hardware_buffer_transform(&cursor) ==
		WL_OUTPUT_TRANSFORM_90);
}

static void test_effective_resolution(void) {
	struct wlr_output output = {
		.width = 2560,
		.height = 1440,
		.scale = 4.0f / 3.0f,
	};

	int width, height;
	wlr_output_effective_resolution(&output, &width, &height);
	assert(width == 1920 && height == 1080);
}

int main(void) {
#ifdef NDEBUG
	fprintf(stderr, "NDEBUG must be disabled for tests\n");
	return 1;
#endif

	test_offload_transform_requirements();
	test_offload_transform_height_limit();
	test_offload_transform_pending_state();
	test_hardware_cursor_buffer_transform();
	test_effective_resolution();
	return 0;
}
