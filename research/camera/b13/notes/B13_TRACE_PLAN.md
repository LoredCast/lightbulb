# B13 trace plan for ASTRA

## Goal
Explain why quality `0x0158` (descriptor `0x3B1`, profile `0x42`, master
`f8/f9=3/2`) is rejected and replaced by `0x01EF` (FHD ProRes 422) before the
encoder.

## T1 — quality validation / fallback
Find the function that reads the selected quality, validates the descriptor
profile/master flags, and writes or leaves the fallback `0x01EF`. Start from:
- descriptor `0x3B1 +0x38` (`0x42`);
- master `0x0158` `f8/f9` (`3/2`);
- mode row `0x1DC3D1A0 +0x3C` (`9`);
- any store of the constant `0x01EF` near the recorder start path.

## T2 — control clone
Clone `0x0158` to a ProRes 422 shape:
- descriptor `0x3B1` profile `0x42 -> 0x4D`;
- master `f8/f9` `3/2 -> 1/1`;
- mode row `f3c` `9 -> 7`.
If this records, the profile/codec gate is the rejection point. If it still
falls back, the `0x0158` quality→mode mapping is broken.

## T3 — profile -> plug-in format
Prove `0x42 -> format 8/9` and `0x4C/0x4D -> format 0/1` at the encoder init:
`VCL_INIT_PARAM+0x4` -> `Prores+0x1D0` -> config `+0x0`; CFA at
`Prores+0x1D8` -> config `+0x18`.

## T4 — body capability diff
Compare the S5 II and S5 II X ProRes plug-in capability flags at
`0x1F5254F0`, `0x1F5226D0`, `0x1F527B80`, `0x1F593A60`. A IIX-only RAW flag
would explain the fallback without any table error.

## T5 — stop condition
Do not apply more blind table patches. The T1e crash shows an inconsistent
quality/profile state can destabilize the recorder finalization path.
