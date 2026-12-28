/* test_camera.c: a wall is not ground for the camera's look straight down (host/camera.c, hook_ray), on a
 * made-up ray function. Ours, MIT. */
#include "camera.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#include <stdio.h>

#define RAY  0x08ACE9FCu
#define DOWN 0x08ED9828u
#define HIT  0x09000000u

static int checks, failures;
static void expect(const char *what, int ok) {
    checks++;
    if (!ok) { failures++; printf("FAIL %s\n", what); }
}

static uint32_t found;
static void ray(void) { psp_cpu.r[2] = found; }

/* what the game gets back for a ray along `along` that met a surface with this upward part */
static uint32_t ask(uint32_t along, uint32_t hit, float up) {
    if (hit) psp_write_f32(hit + 16, up);
    found = hit;
    psp_cpu.r[6] = along;
    psp_hook_find(RAY)(ray);
    return psp_cpu.r[2];
}

int main(void) {
    psp_mem_init();
    camera_init(1.0f);
    expect("the ray function is hooked", psp_hook_find(RAY) != NULL);
    if (!psp_hook_find(RAY)) return 1;
    expect("level ground", ask(DOWN, HIT, 1.0f) == HIT);
    expect("a ramp", ask(DOWN, HIT, 0.95f) == HIT);
    expect("the steepest slope seen", ask(DOWN, HIT, 0.52f) == HIT);
    expect("the least steep wall seen", ask(DOWN, HIT, 0.064f) == 0);
    expect("a wall that leans back is not ground", ask(DOWN, HIT, 0.01f) == 0);
    expect("an overhang is not ground", ask(DOWN, HIT, -0.3f) == 0);
    expect("nothing below stays nothing", ask(DOWN, 0, 0.0f) == 0);
    expect("every other ray still meets walls", ask(0x09100000u, HIT, 0.01f) == HIT);
    printf("test_camera: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
