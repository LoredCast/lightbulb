#!/usr/bin/env python3
"""Probe the S5 II smartphone JSON GetToken endpoint.

Read-only: sends one JSON POST (and optionally one GetState POST) to /cam.cgi.
No firmware access, no memory writes, no recording changes.

The request shape is recovered from psm:
  {"Command":"GetToken","AppInfo":"...","Uuid":"...","FriendlyName":"..."}

The response token, if any, is redacted in the log by default.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import urllib.error
import urllib.request
import uuid
from pathlib import Path

UA = "Apache-HttpClient"
TOKEN_RE = re.compile(r'("?(?:AuthToken|authToken|Token)"?\s*:\s*")([^"]+)(")')


def post_json(host: str, payload: dict, timeout: float) -> tuple[int | None, str, str | None]:
    url = f"http://{host}/cam.cgi"
    body = json.dumps(payload, separators=(",", ":")).encode()
    request = urllib.request.Request(
        url, data=body, method="POST",
        headers={"User-Agent": UA, "Content-Type": "application/json", "Accept": "*/*"},
    )
    try:
        with urllib.request.urlopen(request, timeout=timeout) as handle:
            return handle.status, handle.read().decode("utf-8", "replace"), None
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read().decode("utf-8", "replace"), str(exc)
    except Exception as exc:  # noqa: BLE001 - diagnostic tool
        return None, "", str(exc)


def redact(text: str) -> str:
    return TOKEN_RE.sub(r"\1<redacted>\3", text)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", required=True)
    parser.add_argument("--appinfo", default="ImageApp",
                        help="AppInfo string (try ImageApp or LumixLink2.0)")
    parser.add_argument("--uuid", default=str(uuid.uuid4()))
    parser.add_argument("--friendly-name", default="OpenCode")
    parser.add_argument("--timeout", type=float, default=10.0)
    parser.add_argument("--getstate", action="store_true",
                        help="after a token, also try a JSON GetState request")
    parser.add_argument("--log", default="s5ii_json_gettoken.log")
    args = parser.parse_args()
    args.host = args.host.removeprefix("http://").removeprefix("https://").rstrip("/")

    print(f"host={args.host} appinfo={args.appinfo} uuid={args.uuid}")
    token_request = {
        "Command": "GetToken",
        "AppInfo": args.appinfo,
        "Uuid": args.uuid,
        "FriendlyName": args.friendly_name,
    }
    status, body, error = post_json(args.host, token_request, args.timeout)
    print(f"[GetToken] status={status}")
    if error:
        print(f"  transport: {error}")
    if body:
        print("  " + redact(body).strip().replace("\n", "\n  ")[:1600])

    token = ""
    try:
        parsed = json.loads(body)
        token = (parsed.get("Data", {}).get("AuthToken")
                 or parsed.get("AuthToken") or parsed.get("Token") or "")
    except Exception:
        pass

    if args.getstate and token:
        state_request = {"Command": "GetState", "Data": {"AuthToken": token}}
        status2, body2, error2 = post_json(args.host, state_request, args.timeout)
        print(f"[GetState] status={status2}")
        if error2:
            print(f"  transport: {error2}")
        if body2:
            print("  " + redact(body2).strip().replace("\n", "\n  ")[:1600])
        body = body + "\n\n" + body2

    out = Path(args.log)
    out.write_text(
        f"host: {args.host}\nappinfo: {args.appinfo}\nuuid: {args.uuid}\n"
        f"token_present: {bool(token)}\n\n{redact(body)}\n",
        encoding="utf-8",
    )
    print(f"wrote {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
