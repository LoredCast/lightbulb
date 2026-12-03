/*
 * Zero-copy in-memory WAD backend for Lumix Lantern OS Doom module.
 * Replaces w_file_stdc.c and serves the broker-loaded WAD from LANTERN_WAD_BASE.
 */

#include <string.h>
#include "w_file.h"
#include "z_zone.h"
#include "lantern_internal.h"

typedef struct {
    wad_file_t wad;
} mem_wad_file_t;

extern wad_file_class_t stdc_wad_file;

static wad_file_t *W_Mem_OpenFile(char *path)
{
    (void)path;
    if (g_lantern_wad_base == NULL || g_lantern_wad_size == 0)
        return NULL;

    mem_wad_file_t *result = Z_Malloc(sizeof(mem_wad_file_t), PU_STATIC, 0);
    result->wad.file_class = &stdc_wad_file;
    result->wad.mapped     = g_lantern_wad_base;
    result->wad.length     = (unsigned int)g_lantern_wad_size;
    return &result->wad;
}

static void W_Mem_CloseFile(wad_file_t *wad)
{
    Z_Free(wad);
}

static size_t W_Mem_Read(wad_file_t *wad, unsigned int offset,
                         void *buffer, size_t buffer_len)
{
    if (offset >= wad->length)
        return 0;
    size_t avail = wad->length - offset;
    if (buffer_len > avail)
        buffer_len = avail;
    memcpy(buffer, wad->mapped + offset, buffer_len);
    return buffer_len;
}

wad_file_class_t stdc_wad_file = {
    W_Mem_OpenFile,
    W_Mem_CloseFile,
    W_Mem_Read,
};
