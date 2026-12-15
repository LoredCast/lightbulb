# S5 II stock-mode All-Intra acceptance test plan

Read-only-first control test. The goal is to determine whether the S5 II RTOS accepts
the S5 IIX-only All-Intra mode when the stock-mode Linux control path is used.
No firmware modification is involved.

> **Two control paths are now mapped.** The Wi-Fi mode exposed by this camera
> is Control with Smartphone. Public S5 research shows `cam.cgi` works there
> when the User-Agent is exactly `LUMIX Sync`; the earlier `err_critical`
> results used `Apache-HttpClient`. The USB PTP/MTP path (`04DA:2382`) is also
> mapped: `0x9102`–`0x9104` are session ops, and settings use the unadvertised
> `0x9108`/`0x9402`/`0x9403`/`0x9409` vendor properties.
>
> **Current choice is USB PTP only.** The reviewed dual-track plan is
> [`s5ii_dual_track_plan_rev2.md`](../plans/s5ii_dual_track_plan_rev2.md); its Phase D2
> is the USB variant. Phase D1 (Wi-Fi) is faster but requires lifting the
> USB-only constraint.

> Current camera state: service mode (`04DA:2370`). Switch to **stock mode** and
> connect over Wi-Fi/Ethernet before running this test.

## Preconditions

- Camera in **stock mode**, not service mode. Confirm with:

  ```bash
  lsusb -d 04da:2370
  ```

  If `04DA:2370` is present, the camera is still in service mode. Power-cycle
  normally, without the service-mode button combination, before this test.
  Service mode returns `ok_under_research*` for access control and
  `err_critical` for normal CGI calls.
- Camera in a normal recording mode, not playback and not the menu.
- SD card inserted with free space; use a disposable card if possible.
- Battery or dummy power; monitor camera temperature.
- Disable auto power-off/sleep for the test; the HTTP server disappears when
  the camera sleeps.
- Wi-Fi/Ethernet **Remote Shooting** mode active, not Transfer Image or a
  browse-only mode; note the IP address.
- **Control with Smartphone** is acceptable for the `cam.cgi` path if every
  request uses `User-Agent: LUMIX Sync`. The exact UA matters more than the
  menu label; `Apache-HttpClient` produced `err_critical` in earlier attempts.
  If `getstate` still fails with the correct UA, fall back to USB PC(Tether).
- The stock-mode HTTP server is running.
- Optional check that remote control is enabled:

  ```bash
  python3 - <<'PY'
  import socket
  s = socket.socket(); s.settimeout(3)
  try:
      s.connect(("192.168.0.191", 15740)); print("15740 open")
  except Exception as e:
      print("15740 closed:", e)
  finally:
      s.close()
  PY
  ```

  If port 15740 is closed, the camera is probably in a transfer/browse mode,
  not Remote Shooting.

## Verified passwordless auth flow

The S5 II firmware accepts this two-step sequence:

```text
GET /cam.cgi?mode=accctrl&type=req_acc_g
    &value=<session-uuid>
    &value2=LUMIXTether
-> ok,<key>

GET /cam.cgi?mode=accctrl&type=req_acc_e
    &value=<session-uuid>
    &value2=LUMIXTether
    &value3=<key>
-> ok_under_research,<camera-name>,remote,open
```

- The key is returned by `req_acc_g`; it is not a pre-shared token.
- **Do not send `req_acc_can` after a successful open** — it closes the session.
- The older `req_acc_a` flow returns `err_non_support` on this firmware.
- The script performs `req_acc_g` → `req_acc_e` automatically. `--token` /
  `--token-file` are optional fallbacks only.

## Mode pair

| Role | Mode name | JSON mode ID | Wire `(NetType, NetValue)` | S5 II menu | S5 IIX menu |
|---|---|---|---:|---|---|
| Control | `mov_60p_200mbps_c4k_422_10bit` | `0x01E6` | `(0x0A1, 0x9E)` | yes | yes |
| Target | `mov_60p_800mbps_c4k_422_10bit` | `0x01E4` | `(0x0A1, 0x9A)` | no | yes |

The control mode proves the session, CGI path, and mode-setting path work.
The target mode is the S5 IIX-only 800 Mbps All-Intra mode.

## Test steps

Read-only baseline:

```bash
python3 s5ii_stock_allintra_test.py \
  --host <camera-ip> \
  --session-id "$(uuidgen)" \
  --control mov_60p_200mbps_c4k_422_10bit \
  --target mov_60p_800mbps_c4k_422_10bit
```

This runs `getstate`, `req_acc_g`, `req_acc_e`, header variants, and
`getinfo&type=capability`. It does **not** send any mode change.

Mode-change test, only after `getstate` returns `ok`:

```bash
python3 s5ii_stock_allintra_test.py \
  --host <camera-ip> \
  --session-id "$(uuidgen)" \
  --apply
```

`--apply` sends, in order:

1. `setsetting&type=videoquality&value=mov_60p_200mbps_c4k_422_10bit`
2. `setsetting&type=videoquality&value=mov_60p_800mbps_c4k_422_10bit`

The script logs redacted requests/responses to `s5ii_stock_allintra_test.log`.
The returned key is redacted from the log.

## Manual auth check

```bash
IP=192.168.0.191
SES=$(uuidgen)

KEY=$(curl -sS -m 5 -A "Apache-HttpClient" \
  "http://$IP/cam.cgi?mode=accctrl&type=req_acc_g&value=$SES&value2=LUMIXTether" \
  | sed -n 's/^ok,//p')

echo "key=$KEY"

curl -sS -m 5 -A "Apache-HttpClient" \
  "http://$IP/cam.cgi?mode=accctrl&type=req_acc_e&value=$SES&value2=LUMIXTether&value3=$KEY"

# Do not send req_acc_can here.
```

A successful `req_acc_e` response looks like:

```text
ok_under_research,S5M2-EB5577,remote,open
```

Then try `getstate` with no headers, `X-Session-Id: <session>`, and
`Authorization: Bearer <key>`.

## Expected outcomes

| Control result | Target result | Interpretation |
|---|---|---|
| `ok` | `ok` | RTOS accepts 800 Mbps All-Intra; the gate is UI/model configuration. |
| `ok` | `err_non_support` / `err_reject` / `err_param` | Session works; the target mode is rejected by the current model/menu/RTOS path. |
| `err_critical` | `err_critical` | Session/auth precondition still not satisfied; fix auth/mode before drawing codec conclusions. |
| transport error | — | Camera slept, Wi-Fi dropped, or HTTP server restarted. |

If the target returns `ok`, the next test is to make Linux present model `0x0160`
and check whether the S5 IIX menu exposes the mode. Do not patch firmware first.

## Troubleshooting

- The camera is in **Wi-Fi Function → Control with Smartphone → Via Network**:
  that is the LUMIX Sync smartphone path, not the PC/Tether path used by
  `cam.cgi`. Switch to **Remote Shooting / PC** if available; otherwise the
  next step is the smartphone JSON token flow (`PsmCmd_JsonGetToken_Request`,
  `Data.AuthToken`, `PsmCmd_JsonSetAuthToken`), not more `cam.cgi` retries.
- `req_acc_e` returns `ok_under_research*` and every CGI call returns
  `err_critical`: the HTTP auth is open, but the camera is not in a usable
  remote-control state. Check, in order:
  1. Mode dial is in a normal recording mode, not playback.
  2. The camera menu is closed; half-press the shutter to return to live view.
  3. Lens attached, SD card inserted, battery sufficient.
  4. `lsusb -d 04da:2370` is empty.
  5. Port 15740 is open. If closed, switch the camera's Wi-Fi function to
     **Remote Shooting** (not Transfer Image or a browse-only mode), reconnect,
     and retry.
  If `ok_under_research*` persists after a normal power-cycle in Remote Shooting,
  the camera may have a persistent service/research flag; a full power cycle
  with the battery removed and, if appropriate, a settings reset may be needed.
- `req_acc_g` → `err_non_support`: the camera is not in the remote-shooting HTTP
  mode, or the API is not ready. Check the mode dial, close the menu, and make
  sure the camera is awake.
- `req_acc_e` → `err_non_support` / `err_param`: the key/session pair is stale.
  Start a fresh run with a new `--session-id`; do not reuse an old key.
- `req_acc_e` → `err_others_requesting`: another client already holds the remote
  session. Close LUMIX Sync/Tether, browser tabs, and any other script; wait for
  the camera's session timeout, or power-cycle/re-enable Wi-Fi remote mode. The
  trailing `remote,open` in the response is the camera's state, not permission
  for this new session. Then retry with a fresh `--session-id`.
- `getstate` still returns `err_critical` after a successful `req_acc_e`:
  try no headers, `X-Session-Id`, and `Authorization: Bearer <key>`. Also check
  the camera is not in playback/menu and the SD card is present.
- The camera drops off the network after `req_acc_e`: do not send
  `req_acc_can`; wait for the HTTP server to settle or reconnect Wi-Fi, then
  retry `getstate`.
- `req_acc_a` is legacy for this firmware; it returns `err_non_support`. Do not
  use it for the main flow.

## USB tether fallback

The S5 II does not expose the PC/Tether remote-shooting mode over Wi-Fi; that
mode is USB-only. If the Wi-Fi smartphone API is not the right control path:

1. Set the camera's USB mode to **PC(Tether)** / **Tether**.
2. Connect USB and check what appears:

   ```bash
   lsusb -d 04da:
   ip -brief addr
   ip route
   ```

3. If a new network interface appears (for example `usb0` or `enx...`), find the
   camera's IP and check:

   ```bash
   nc -vz <camera-ip> 15740
   nc -vz <camera-ip> 80
   ```

   If 15740 is open, the public PTP/IP OpenSession sequence can be used. If 80
   is open, the `cam.cgi` path may be available over USB networking.

4. If only a PTP/MTP device appears (`04DA:2382`), the standard PTP device info
   previously exposed only `BatteryLevel` (`0x5001`). The LUMIX Tether video
   controls are vendor-specific and would need the SDK/protocol trace.

Do not assume the Wi-Fi `cam.cgi` API applies to the USB tether mode.

## USB PTP vendor channel

The PTP/MTP device exposes only one standard property (`0x5001 BatteryLevel`)
and three advertised Panasonic vendor opcodes. Their meaning is now known from
libgphoto2's Panasonic driver, which explicitly supports `04da:2382`:

| Opcode | Meaning |
|---|---|
| `0x9102` | Panasonic `OpenSession`, one argument `0x00010001` |
| `0x9103` | Panasonic `CloseSession` |
| `0x9104` | Panasonic `GetSyncList` / ext device id |

`0x9102` is **not** a settings read context; it opens the Panasonic PTP
session. Actual camera settings use unadvertised vendor operations:

| Opcode | Meaning | Data phase |
|---|---|---|
| `0x9108` | `GetDevicePropDesc` / list property | descriptor |
| `0x9402` | `GetDevicePropValue` | `u32 propcode, u32 size, value` |
| `0x9403` | `SetDevicePropValue` | `u32 propcode, u16 size, value` |
| `0x9408` | movie-config get/set | `0x06000010` |
| `0x9409` | movie-config sub-property set | `u32 propcode, u32 type=2, u16 value` |

The relevant movie properties are:

| Property | Meaning |
|---|---|
| `0x06000010` | `MovConfig` (uses `0x9408`) |
| `0x06000011` | `C_Movie_Mode` (uses `0x9409`) |
| `0x06000012` | `HDMI_Mode` (uses `0x9409`) |
| `0x06000013` | `Quality_Mode` (uses `0x9409`) |
| `0x06000014` | `Rec_Mode` (uses `0x9409`) |
| `0x20000A2` | `ImageFormat` (uses `0x9402`/`0x9403`) |

Live S5 II result: `0x06000013` is the quality property, and its values are
**`psm` mode IDs**, not `NetValue`. `0x9409` framing is verified with a no-op
write. In MP4, writing `0x01E6` returns `0x201D InvalidParameter` because the
enum is MP4-only.

After switching to MOV and selecting the 200 Mbps C4K 60p mode:

- current = `0x01E6` `mov_60p_200mbps_c4k_422_10bit`
- the enum has 31 entries, from 100 Mbps to 200 Mbps
- **no 400/600/800 Mbps entry is present**
- writing `0x01E4` `mov_60p_800mbps_c4k_422_10bit` returns `0x201D
  InvalidParameter`; readback stays `0x01E6`

The 400 Mbps 30p follow-up also failed:

- `mov_30p_400mbps_4k_10bit` (`0x00E5`) -> `0x201D`
- `mov_30p_400mbps_c4k_10bit` (`0x017A`) -> `0x201D`

This is a model gate in the RTOS. The stock USB property path
cannot select 400 or 800 Mbps. The 200 Mbps C4K 60p mode is **Long GOP**, not
All-Intra, and it is APS-C. The 800 Mbps target is also a 60p C4K mode, so
unlocking it would not yield full-frame All-Intra.

All-Intra on the standard S5 II is a model-gated S5 IIX feature. The
feature map places the S5 IIX All-I rows at 200 Mbps ≤30p full-frame and
400 Mbps 50–60p APS-C. Without the model gate, the stock enum stays Long GOP;
with it, the 400 Mbps 60p APS-C row is the relevant target, not 800 Mbps 60p.
ProRes and USB-SSD recording are S5 IIX-only.

## Proven camera-family CGI path

Public S5 research (`williamwu1234/S5-reverse-engineering-core`) shows the
stock `cam.cgi` path is not gated by the `accctrl`/JSON token flow. The missing
piece in the earlier attempts was the **User-Agent**: it must be exactly
`LUMIX Sync`, otherwise most commands return `err_critical`.

Read-only probe:

```bash
curl -sS -A "LUMIX Sync" "http://192.168.0.191/cam.cgi?mode=getstate"
curl -sS -A "LUMIX Sync" "http://192.168.0.191/cam.cgi?mode=getsetting&type=videoquality"
```

The S5 project's tested setter is:

```text
/cam.cgi?mode=setsetting&type=videoquality&value=<name>
```

with a readback of `getsetting&type=videoquality` as the only trusted success
criterion (`ok` can be a false success, and `err_reject` can be retried). The
S5 II target name is `mov_60p_800mbps_c4k_422_10bit`; it is absent from
`MC8223_allmenu.xml` but present in `MC8223X_allmenu.xml` and in
`psm_mode_table.tsv` with `(net_type=0x0A1, net_value=0x9A)`. The S5 II
`MC8223_allmenu.xml` does contain the 200 Mbps `(0x0A1, 0x9E)` control entry.

This path is optional and still untested on this S5 II; it is the lowest-risk
way to ask the RTOS the actual acceptance question.

## Ready-to-run tools

**Current choice: USB PTP only.** Camera in **PC(Tether)**, `04DA:2382`.

Read-only probe:

```bash
lsusb -d 04da:2382
python3 s5ii_ptp_props.py
```

This opens the standard PTP session (`0x1002`), reads the `0x06000013`
descriptor via `0x9108`, and closes the session. Use the short form:

```bash
python3 s5ii_ptp_props.py --quality
```

It prints the current mode ID and maps every enum entry to a name from
`psm_mode_table.tsv`. Raw descriptors are saved under `s5ii_ptp_props_raw/`.

After switching the camera to **MOV**, the gated setter is:

```bash
python3 s5ii_ptp_props.py --set-quality 0x01e6 --apply   # 200 Mbps control
python3 s5ii_ptp_props.py --set-quality 0x01e4 --apply   # 800 Mbps target
```

The setter writes only `0x9409`/`0x06000013`, reads back the value, and restores
the original quality unless `--no-restore` is given. Do not use `0x06000015` to
switch containers; its writes return OK but do not change the value.

Wi-Fi alternative (not the current choice):

```bash
python3 s5ii_stock_allintra_test.py --host 192.168.0.191
python3 s5ii_stock_allintra_test.py --host 192.168.0.191 --apply
```

## Smartphone JSON token path (fallback)

If the simple `LUMIX Sync` GETs still fail, the camera may be using the newer
JSON app API rather than `cam.cgi`. The `GetToken` request shape recovered from
`psm` is flat:

```json
{"Command":"GetToken","AppInfo":"ImageApp","Uuid":"<uuid>","FriendlyName":"OpenCode"}
```

The prepared probe sends only this request (and optionally one `GetState`):

```bash
python3 s5ii_json_gettoken.py --host 192.168.0.191 --appinfo ImageApp
```

If it returns an `AuthToken`, the next step is to use that token with the JSON
`GetState` / `SetSetting` commands. If it returns an error, try
`--appinfo LumixLink2.0`; if the camera drops, reconnect and retry once.

## Recording check

After a successful target `setsetting`, record a short clip using the camera's
record button or the stock UI. Confirm the file is written and inspect the
reported codec/bitrate. The test script intentionally does not send a record
command, because `mode=camcmd&value=recmode` toggles state and should be tested
separately.

## Safety

- No firmware writes, no service-mode memory writes, and no model spoofing in
  this test.
- Use a disposable SD card and a powered camera; stop on temperature or write
  errors.
- Keep the request/response log; the exact error tag is the result.
