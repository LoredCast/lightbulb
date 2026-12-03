/*
 * Native x86_64 host verification harness for the S5 II Freedoom engine.
 * Loads ../freedoom1.wad into memory, runs doomgeneric with our exact
 * w_file_s5ii.c + doomgeneric_s5ii.c blitter + s5ii_palette.h, and saves
 * PPM previews of TITLEPIC, wipe, and DEMO1 live 3D E1M1 gameplay!
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "doomgeneric.h"
#include "s5ii_runtime.h"
#include "s5ii_palette.h"
#include "s5ii_sound.h"

uint8_t *g_s5ii_wad_base = NULL;
size_t   g_s5ii_wad_size = 0;

static uint32_t g_sim_ms = 0;

uint32_t host_get_ticks_ms(void)
{
    return g_sim_ms;
}

void host_sleep_ms(uint32_t ms)
{
    g_sim_ms += (ms > 0) ? ms : 1;
}

static void save_ppm(const char *path, const uint8_t *fb720x480)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", S5II_PORT2_WIN_W, S5II_PORT2_WIN_H);
    for (int i = 0; i < S5II_PORT2_WIN_W * S5II_PORT2_WIN_H; i++) {
        uint8_t idx = fb720x480[i];
        fwrite(s5ii_camera_clut_rgb[idx], 1, 3, f);
    }
    fclose(f);
    printf("[host_test] wrote %s\n", path);
}

void host_on_frame(const uint8_t *fb720x480, uint32_t frame_idx, uint32_t tic_idx)
{
    (void)tic_idx;
    if (frame_idx == 2)
        save_ppm("build/host_frame_002_title.ppm", fb720x480);
    else if (frame_idx == 205)
        save_ppm("build/host_frame_205_wipe.ppm", fb720x480);
    else if (frame_idx == 260)
        save_ppm("build/host_frame_260_demo1.ppm", fb720x480);
    else if (frame_idx == 340)
        save_ppm("build/host_frame_340_demo1b.ppm", fb720x480);
}

int main(int argc, char **argv)
{
    const char *wad_path = (argc > 1) ? argv[1] : "../freedoom1.wad";
    FILE *f = fopen(wad_path, "rb");
    if (!f) {
        fprintf(stderr, "Cannot open %s\n", wad_path);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    g_s5ii_wad_base = (uint8_t *)malloc((size_t)sz);
    if (!g_s5ii_wad_base || fread(g_s5ii_wad_base, 1, (size_t)sz, f) != (size_t)sz) {
        fprintf(stderr, "Failed reading WAD\n");
        return 1;
    }
    fclose(f);
    g_s5ii_wad_size = (size_t)sz;
    printf("[host_test] loaded %s (%zu bytes)\n", wad_path, g_s5ii_wad_size);

    char *dg_argv[] = { "doom", "-iwad", (char *)wad_path, "-nogui", NULL };
    doomgeneric_Create(4, dg_argv);

    static int16_t pcm_buf[1372 * 2];
    for (int i = 0; i < 360; i++) {
        g_sim_ms += 29; /* ~35 Hz ticrate */
        doomgeneric_Tick();
        s5ii_sound_mix_s16_stereo(pcm_buf, 1372, 48000);
    }

    s5ii_sound_stats_t sst;
    s5ii_sound_get_stats(&sst);
    printf("[host_test] audio: starts=%u active=%u mixed_frames=%u peak_abs=%u\n",
           sst.starts, sst.active_voices, sst.mixed_frames, sst.peak_abs);
    if (sst.starts == 0 || sst.peak_abs < 1000) {
        fprintf(stderr, "[host_test] FAIL: expected non-zero SFX mix during DEMO1!\n");
        return 1;
    }

    printf("[host_test] PASS: completed 360 ticks + audio mix cleanly!\n");
    return 0;
}
