#!/usr/bin/env python3
"""Stock-mode Lumix videoquality acceptance test.

Read-only by default. The script sends GET requests only. It will not send a
videoquality setsetting unless --apply is supplied. No firmware access and no
write primitives are used.

The camera's cam.cgi endpoint requires the exact User-Agent "LUMIX Sync".
Earlier attempts with "Apache-HttpClient" returned err_critical even though the
endpoint was reachable. The public S5 research confirms this UA requirement and
uses plain GETs without the accctrl/JSON-token flow:

  GET /cam.cgi?mode=getstate
  GET /cam.cgi?mode=getsetting&type=videoquality
  GET /cam.cgi?mode=setsetting&type=videoquality&value=<name>

Success is judged only by reading back the setting, never by the setsetting
result alone: "ok" can be a false success, and "err_reject" can be retried.

The goal is to ask the S5 II RTOS whether it accepts the S5 IIX-only
800 Mbps All-Intra name. The tool restores the original quality on exit when
--apply is used.
"""

from __future__ import annotations

import argparse
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from pathlib import Path

UA = "LUMIX Sync"
RESULT_RE = re.compile(r"<result>\s*([^<]+?)\s*</result>", re.I)
RETRYABLE = {"err_reject", "err_busy", "err_timeout", "err_critical"}


@dataclass
class Response:
    label: str
    url: str
    status: int | None
    body: str
    error: str | None = None

    @property
    def result(self) -> str:
        match = RESULT_RE.search(self.body)
        if match:
            return match.group(1)
        text = self.body.strip()
        if text.startswith("ok"):
            return "ok"
        if text.startswith("err_"):
            return text.split(",", 1)[0]
        if self.error:
            return f"transport_error: {self.error}"
        return "unknown"


def http_get(url: str, timeout: float) -> tuple[int | None, str, str | None]:
    request = urllib.request.Request(
        url, headers={"User-Agent": UA, "Accept": "*/*"}, method="GET"
    )
    try:
        with urllib.request.urlopen(request, timeout=timeout) as handle:
            return handle.status, handle.read().decode("utf-8", "replace"), None
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read().decode("utf-8", "replace"), str(exc)
    except Exception as exc:  # noqa: BLE001 - diagnostic tool
        return None, "", str(exc)


def cam_url(host: str, params: dict[str, str]) -> str:
    return f"http://{host}/cam.cgi?{urllib.parse.urlencode(params)}"


def fetch(label: str, host: str, params: dict[str, str], timeout: float,
          log: list[Response], quiet: bool = False) -> Response:
    url = cam_url(host, params)
    status, body, error = http_get(url, timeout)
    response = Response(label, url, status, body, error)
    log.append(response)
    if not quiet:
        print(f"[{label}] status={status} result={response.result}")
        if error:
            print(f"  transport: {error}")
        if body:
            print("  " + body.strip().replace("\n", "\n  ")[:1200])
    return response


def setting_value(body: str, name: str) -> str | None:
    """Extract the setting value from a camrply getsetting response."""
    try:
        root = ET.fromstring(body)
        node = root.find("settingvalue")
        if node is not None:
            if name in node.attrib:
                return node.attrib[name]
            if node.attrib:
                return next(iter(node.attrib.values()))
            text = (node.text or "").strip()
            if text:
                return text
    except Exception:
        pass
    match = re.search(rf'{re.escape(name)}="([^"]*)"', body)
    if match:
        return match.group(1)
    match = re.search(rf"<{re.escape(name)}>([^<]*)</{re.escape(name)}>", body)
    return match.group(1) if match else None


def read_setting(host: str, name: str, timeout: float,
                 log: list[Response]) -> tuple[Response, str | None]:
    response = fetch(f"getsetting-{name}", host,
                     {"mode": "getsetting", "type": name}, timeout, log)
    return response, setting_value(response.body, name)


def health(host: str, timeout: float, log: list[Response]) -> bool:
    response = fetch("getstate", host, {"mode": "getstate"}, timeout, log)
    return response.result == "ok"


def set_quality(host: str, name: str, timeout: float, log: list[Response],
                retries: int, delay: float, before: str | None) -> tuple[bool, str]:
    """Send one quality name, retrying only on known transient results.

    Returns (readback_matches, message). The caller decides whether to continue.
    """
    last_result = "not_sent"
    for attempt in range(1, retries + 1):
        response = fetch(f"setsetting-{name}-{attempt}", host, {
            "mode": "setsetting",
            "type": "videoquality",
            "value": name,
        }, timeout, log)
        last_result = response.result
        time.sleep(0.8)
        _, now = read_setting(host, "videoquality", timeout, log)
        if now == name:
            return True, f"attempt {attempt}: {last_result}, readback={now}"
        if last_result not in RETRYABLE and last_result != "ok":
            # A hard parameter error will not become valid by retrying.
            return False, f"attempt {attempt}: {last_result}, readback={now}"
        if attempt < retries:
            print(f"  retry {attempt}/{retries}: {last_result}, readback={now}")
            time.sleep(delay)

    _, final = read_setting(host, "videoquality", timeout, log)
    if final == before:
        return False, f"{retries} attempts, last={last_result}, readback unchanged ({final})"
    return False, f"{retries} attempts, last={last_result}, readback={final}"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", required=True,
                        help="camera IP/host on the Wi-Fi network")
    parser.add_argument("--control", default="mov_60p_200mbps_c4k_422_10bit",
                        help="known-good control quality name")
    parser.add_argument("--target", default="mov_60p_800mbps_c4k_422_10bit",
                        help="candidate S5 IIX-only quality name")
    parser.add_argument("--apply", action="store_true",
                        help="send the videoquality setsetting requests")
    parser.add_argument("--no-restore", action="store_true",
                        help="do not restore the original quality after --apply")
    parser.add_argument("--retries", type=int, default=8,
                        help="setattempts per quality name (default 8)")
    parser.add_argument("--delay", type=float, default=1.5,
                        help="delay between retries in seconds (default 1.5)")
    parser.add_argument("--timeout", type=float, default=10.0)
    parser.add_argument("--log", default="s5ii_stock_allintra_test.log")
    args = parser.parse_args()
    args.host = args.host.removeprefix("http://").removeprefix("https://").rstrip("/")

    log: list[Response] = []
    print(f"host={args.host} ua={UA!r}")
    print(f"control={args.control}")
    print(f"target={args.target}")
    print(f"apply={args.apply}")

    if not health(args.host, args.timeout, log):
        print("\nCamera is not answering getstate with UA 'LUMIX Sync'.")
        print("Do not draw mode conclusions from this. Reconnect the camera,")
        print("make sure it is awake, then retry once.")
        write_log(args, log, None, None, None, None, False)
        return 2

    _, videoformat = read_setting(args.host, "videoformat", args.timeout, log)
    _, original = read_setting(args.host, "videoquality", args.timeout, log)
    _, ntsc_pal = read_setting(args.host, "ntsc_pal", args.timeout, log)
    print(f"\nvideoformat={videoformat!r} videoquality={original!r} ntsc_pal={ntsc_pal!r}")
    if videoformat and videoformat != "mov":
        print("WARNING: videoformat is not 'mov'; MOV quality names are unlikely to apply.")

    control_ok = target_ok = False
    control_msg = target_msg = None

    if not args.apply:
        print("\n[setsetting] skipped; pass --apply to send mode changes")
    else:
        print("\n[control]")
        control_ok, control_msg = set_quality(
            args.host, args.control, args.timeout, log,
            args.retries, args.delay, original)
        print(f"  {control_msg}")

        if not control_ok:
            print("\nControl mode did not apply; skipping the target. "
                  "Fix the camera state/container first.")
        else:
            print("\n[target]")
            target_ok, target_msg = set_quality(
                args.host, args.target, args.timeout, log,
                args.retries, args.delay, original)
            print(f"  {target_msg}")

        if not args.no_restore and original:
            print("\n[restore]")
            restored, restore_msg = set_quality(
                args.host, original, args.timeout, log,
                args.retries, args.delay, original)
            print(f"  {restore_msg}")

        # A final readback makes the outcome explicit even if a set failed.
        _, final_quality = read_setting(args.host, "videoquality", args.timeout, log)
        _, final_format = read_setting(args.host, "videoformat", args.timeout, log)
        print(f"\nfinal videoquality={final_quality!r} videoformat={final_format!r}")

    print("\nSummary:")
    for response in log:
        print(f"  {response.label:36s} {response.result}")
    print(f"\ncontrol_applied={control_ok} target_applied={target_ok}")

    write_log(args, log, videoformat, original, control_ok, target_ok, target_ok)
    return 0 if (control_ok or not args.apply) else 1


def write_log(args: argparse.Namespace, log: list[Response],
              videoformat: str | None, original: str | None,
              control_ok: bool | None, target_ok: bool | None,
              target_applied: bool) -> None:
    out = Path(args.log)
    with out.open("w", encoding="utf-8") as handle:
        handle.write(f"host: {args.host}\n")
        handle.write(f"user_agent: {UA}\n")
        handle.write(f"control: {args.control}\n")
        handle.write(f"target: {args.target}\n")
        handle.write(f"apply: {args.apply}\n")
        handle.write(f"videoformat_before: {videoformat}\n")
        handle.write(f"videoquality_before: {original}\n")
        handle.write(f"control_applied: {control_ok}\n")
        handle.write(f"target_applied: {target_ok}\n")
        handle.write(f"target_applied_final: {target_applied}\n\n")
        for response in log:
            handle.write(f"=== {response.label} ===\n")
            handle.write(f"url: {response.url}\n")
            handle.write(f"status: {response.status}\n")
            handle.write(f"result: {response.result}\n")
            if response.error:
                handle.write(f"error: {response.error}\n")
            handle.write(response.body)
            handle.write("\n\n")


if __name__ == "__main__":
    sys.exit(main())
