# Offline analysis r2 — corrected pointer values and channel-6 object array

**Date:** 2026-11-29  
**Status:** Astra’s pointer-value corrections are accepted. The raw dumps are authoritative; the earlier README values were wrong.

---

## 1. Corrected pointer-target values

| Address | Earlier README | Actual (raw dump) |
| :--- | :--- | :--- |
| `0x1_16E9E358` | 0, `0x0020F402` | **1, `0x00210202`** |
| `0x1_16E9F9F8` | 3, `0x00200802` | **4, `0x00241402`** |
| `0x1_17B74DC0` | 8, `0x0021FA02` | **8, `0x00220802`** |

Second structure actual values:

```text
+0x00 = 4
+0x04 = 0x00241402
+0x10 = 1
+0x14 = 3997
+0x18 = 5
+0x1C = 0x00040006
+0x20 = 5
+0x30 = 12
+0x34 = 1
+0x38 = 1
+0x3C = 10
```

These corrections do not change the conclusion that the targets are software structures, but the earlier values should not be used for module/object identification.

## 2. Channel-6 object contains a regular array

The 512-byte dump has five pointers at `+0x98..+0xB8`, each exactly 128 bytes apart:

```text
+0x98  0x1_17B74890
+0xA0  0x1_17B74910   (+0x80)
+0xA8  0x1_17B74990   (+0x80)
+0xB0  0x1_17B74A10   (+0x80)
+0xB8  0x1_17B74A90   (+0x80)
```

This strongly suggests an array of software records (buffers, contexts, or configuration records), not a direct image plane. Only 3 of 27 pointer-like values were inspected; the array targets are not yet decoded.

Other regular pointer groups in the object have spacings of `0x20`, `0x30`, and `0x3C`.

## 3. Container surface sampling is too limited

The earlier sample covered 192 bytes of a hypothetical `4016 × 1376 = 5,526,016`-byte surface — about **0.0035%**.

The zero-heavy result is therefore not enough to eliminate the region. It could be an unused buffer, a cleared buffer, metadata, or a surface populated only in another mode. The stride hypothesis remains plausible but unproven.

## 4. PWSAA semantics — firmware trace note

The PWCH config wrapper `0x1_1DAA_BCC0` is called from `s5ii_sen_config` at `0x1_1D4B_7AC0`. In that call path, the address struct at `sp+0x4C` is zeroed before the call:

```text
11d4b7a94: b9004fff  str wzr, [sp, #0x4c]
...
11d4b7ac0: 9417d080  bl 0x11daabcc0
```

So that traced call writes a zeroed address structure, consistent with an init/stop path. The active capture path that supplies nonzero PWSAA values was not in the supplied disassembly. This reinforces Astra’s point: PWSAA/PWSAB semantics are unresolved, and following the captured values as DMA destinations is premature.

## 5. Revised priorities

1. Verify PWSAA/PWSAB semantics from the active PWCH driver path.
2. Decode the five regularly spaced channel-6 objects.
3. True full-frame vs APS-C geometry comparison (verify dimensions).
4. Identify pixel-buffer ownership.
5. Establish completion-event semantics.
6. Compare container contents across capture states.
7. More idle activity counts — low value.

## 6. Files

```
README_OFFLINE_ANALYSIS_R2.md
evidence/
  ch6_object_512.txt
  ch6_ptr_16e9e358.txt
  ch6_ptr_16e9f9f8.txt
  ch6_ptr_17b74dc0.txt
  container_slot0_data_0x0.txt
  container_slot0_data_0x1000.txt
  container_slot0_data_0x100000.txt
MANIFEST.json
SHA256SUMS
```
