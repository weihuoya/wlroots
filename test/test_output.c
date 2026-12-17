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

int main(void) {
#ifdef NDEBUG
	fprintf(stderr, "NDEBUG must be disabled for tests\n");
	return 1;
#endif

	test_offload_transform_requirements();
	test_offload_transform_height_limit();
	return 0;
}
