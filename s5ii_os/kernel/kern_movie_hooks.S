/*
 * Lumix Lightbulb OS — Original DFS_* Passthrough Stubs for Direct Movie SSD
 * (kernel/kern_movie_hooks.S)
 *
 * Each stub replays the single verified `sub sp, sp, #0x2xx` prologue instruction
 * overwritten at entry of the corresponding RTOS DFS_API.c function, then branches
 * directly to `entry + 4` via x16 (IP0, caller-saved scratch in AAPCS64).
 *
 * Zero FP/NEON, zero LSE, zero stack/register clobbering.
 */

    .section .text.dmov_orig, "ax"
    .balign 16

.macro DMOV_ORIG_STUB name, frame_sz, resume_va
    .global \name
    .type \name, %function
    .balign 16
\name:
    sub sp, sp, #\frame_sz
    ldr x16, 1f
    br  x16
    nop
1:
    .quad \resume_va
    .size \name, . - \name
.endm

#ifdef LB_TARGET_S5IIX
DMOV_ORIG_STUB orig_dfs_open,          0x250, 0x11CF35F94
DMOV_ORIG_STUB orig_dfs_close,         0x230, 0x11CF36114
DMOV_ORIG_STUB orig_dfs_read,          0x260, 0x11CF36244
DMOV_ORIG_STUB orig_dfs_write,         0x260, 0x11CF36404
DMOV_ORIG_STUB orig_dfs_seek,          0x240, 0x11CF365D4
DMOV_ORIG_STUB orig_dfs_getpos,        0x220, 0x11CF36724
DMOV_ORIG_STUB orig_dfs_rename,        0x240, 0x11CF36834
DMOV_ORIG_STUB orig_dfs_delete,        0x240, 0x11CF36994
DMOV_ORIG_STUB orig_dfs_trunc,         0x240, 0x11CF36BE4
DMOV_ORIG_STUB orig_dfs_combine,       0x240, 0x11CF36E74
DMOV_ORIG_STUB orig_dfs_getattr,       0x240, 0x11CF38244
DMOV_ORIG_STUB orig_dfs_setattr,       0x240, 0x11CF38374
DMOV_ORIG_STUB orig_dfs_getfilesize,   0x230, 0x11CF38854
DMOV_ORIG_STUB orig_dfs_avwrite_async7,0x260, 0x11CF38D54
DMOV_ORIG_STUB orig_dfs_avwrite_async, 0x260, 0x11CF38EC4
DMOV_ORIG_STUB orig_dfs_avseek,        0x220, 0x11CF397E4
DMOV_ORIG_STUB orig_dfs_avopen,        0x260, 0x11CF39904
DMOV_ORIG_STUB orig_dfs_avstart,       0x220, 0x11CF39AA4
DMOV_ORIG_STUB orig_dfs_avclose,       0x220, 0x11CF39BB4
DMOV_ORIG_STUB orig_dfs_avinfo,        0x240, 0x11CF3A684
#else
DMOV_ORIG_STUB orig_dfs_open,          0x250, 0x11CF325D4
DMOV_ORIG_STUB orig_dfs_close,         0x230, 0x11CF32754
DMOV_ORIG_STUB orig_dfs_read,          0x260, 0x11CF32884
DMOV_ORIG_STUB orig_dfs_write,         0x260, 0x11CF32A44
DMOV_ORIG_STUB orig_dfs_seek,          0x240, 0x11CF32C14
DMOV_ORIG_STUB orig_dfs_getpos,        0x220, 0x11CF32D64
DMOV_ORIG_STUB orig_dfs_rename,        0x240, 0x11CF32E84
DMOV_ORIG_STUB orig_dfs_delete,        0x240, 0x11CF32FE4
DMOV_ORIG_STUB orig_dfs_trunc,         0x240, 0x11CF33224
DMOV_ORIG_STUB orig_dfs_combine,       0x240, 0x11CF334B4
DMOV_ORIG_STUB orig_dfs_getattr,       0x240, 0x11CF33884
DMOV_ORIG_STUB orig_dfs_setattr,       0x240, 0x11CF339B4
DMOV_ORIG_STUB orig_dfs_getfilesize,   0x230, 0x11CF33E94
DMOV_ORIG_STUB orig_dfs_avwrite_async7,0x260, 0x11CF343A4
DMOV_ORIG_STUB orig_dfs_avwrite_async, 0x260, 0x11CF34514
DMOV_ORIG_STUB orig_dfs_avseek,        0x220, 0x11CF34E64
DMOV_ORIG_STUB orig_dfs_avopen,        0x260, 0x11CF34F94
DMOV_ORIG_STUB orig_dfs_avstart,       0x220, 0x11CF35134
DMOV_ORIG_STUB orig_dfs_avclose,       0x220, 0x11CF35254
DMOV_ORIG_STUB orig_dfs_avinfo,        0x240, 0x11CF35D44
#endif
