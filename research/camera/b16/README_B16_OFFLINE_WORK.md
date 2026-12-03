# B16 offline work — R2Y transport, caller chain, and Gate 0 candidate

**Date:** 2026-12-01  
**Body:** Panasonic DC-S5M2 (`MC8223`), FW 3.7  
**Scope:** host-only analysis of the 261 MB RTOS dump and extracted rootfs.
**Camera access:** none. No writes of any kind.

## Result

This package completes the requested offline work without claiming a video NR or
sharpness bypass:

1. **R2Y transport corrected.** The R2Y parameter base is `0x16300000`
   (MMIO), so it must be read with op `0x48`. The control table is a heap VA,
   `0x1_17D1A518`, read with op `0x75`.
2. **Caller chain resolved.** The R2Y caller loads a nested configuration object
   from `[[0x1_1D496B28] + pipe*0x2d0 + 0x28]`. For pipe 0 that object is
   `0x1_17862EA8`; its `+0xb8..0xbb` bytes are zero in the dump.
3. **Control semantics identified.** Those four bytes are **2-bit fields** in
   the control byte, not gains or strength values. The caller's optional
   extended parameter block is null. Zero is not evidence of a bypass.
4. **No setter found for the four bytes.** The nested object is per-mode, and
   no direct writer was identified in the dumped `program`/`app` spans.
5. **CNR/DGE skip strings found, but no safe skip control mapped.** Direct
   pointer and ADRP+ADD xrefs to the CNR strings are absent in the dumped spans.
6. **IPU edge labels remain unmapped.** `ucGainEdge` and related strings are
   labels, not runtime field addresses. No direct writer was identified.
7. **Gate 0 candidate identified.** `ptpip` opens `/dev/exmem` with `O_RDWR`
   and maps a request-supplied physical address and length with `pvc_mmap`.
   `pvc_exmem_cache_flush_dcache` issues ioctl `0x7003`. This is a candidate,
   **not Gate 0 proof**: request opcode, validation, permissions, and a safe
   Normal-Mode read-only probe are still required.
8. **Read-only tools delivered and validated.** The differential and MMIO
   snapshot tools pass **12/12** host-only tests, including the op `0x48` /
   op `0x75` transport split and automatic nested-pointer resolution.

## Important limits

- No video NR or sharpening patch was built or applied.
- No claim is made that NR, sharpening, TDNR, LTM, CNR, or DGE is disabled.
- No Normal-Mode execution path is proven.
- No RAW clip, Bayer frame, or new recording mode is claimed.
- The static dump is a patched Service Mode image; dynamic behavior requires a
  live differential measurement.

## Files

- `notes/B15_OFFLINE_TRACE.md` — R2Y caller, nested object, CNR/IPU evidence.
- `notes/GATE0_NORMAL_MODE_AUDIT.md` — `/dev/exmem` candidate, rootfs policy,
  warm-switch failure, and ranked validation sequence.
- `notes/B15_LIVE_MEASUREMENT_TOOLS.md` — exact capture/diff usage and safety.
- `evidence/` — disassembly, pointer values, and CNR skip strings.
- `tools/` — read-only differential, MMIO snapshot, and host-only tests.
- `scripts/verify_b16.py` — dump and evidence verifier.

## Verification

`python3 scripts/verify_b16.py` performs **37 checks** against the dump and
package. All checks pass. No mock result is presented as camera evidence.
