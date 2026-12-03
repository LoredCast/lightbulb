# Contributing

## Kept out of the repo
Firmware files, memory dumps, disassembly listings, original photos or videos (they hold serial numbers), or keys.
`scripts/check_public.sh` catches most of these; CI runs it on every change.

## Build and test

| Part | Commands |
|---|---|
| Lightbulb OS | `scripts/get_freedoom.sh`, then `make -C s5ii_os all` (needs clang, lld, llvm, Python 3) |
| Studio | see [studio/README.md](studio/README.md#build) |
| Python tools | `pip install -r requirements.txt` |

No camera is needed for any of the tests.

## Code that touches a camera
- As of now, all changes are volatile: they clear when the battery is pulled.
- The tools check the old value before overwriting it, and save it.
- Most of them start as a dry run.
- More: [RECOVERY.md](s5ii_os/docs/status/RECOVERY.md).

## Research notes
Claims are marked `[PROVEN]` (measured), `[INFERRED]` (follows from evidence) or `[UNKNOWN]`. Failed tests are welcome: they save others time.
Add a short entry to [research/RESEARCH_LOG.md](research/RESEARCH_LOG.md).

## Making a release
1. Set the new version in `studio/CMakeLists.txt`, `studio/packaging/android/AndroidManifest.xml` (also raise `versionCode`), and `studio/packaging/windows/lightbulb.rc` and `lightbulb.manifest`. Add it to `CHANGELOG.md`.
2. Push a matching tag, such as `v2.1.1`.
3. GitHub builds everything and makes a **draft** release. Check it, then press publish.

One-time setup, so Android updates install over older versions. Add two repository secrets
(Settings → Secrets and variables → Actions):
- `ANDROID_KEYSTORE_B64`: the output of `base64 -w0 ~/.local/share/lightbulb-studio/android-signing.keystore`
- `ANDROID_KEYSTORE_PASS`: its password
