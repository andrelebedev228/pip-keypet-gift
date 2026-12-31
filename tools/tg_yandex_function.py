#!/usr/bin/env python3
"""Yandex Cloud Function: a tiny Telegram Bot API relay for Pip.

Pip calls this function's public HTTPS URL (reachable in RU without a VPN); the function calls
api.telegram.org from Yandex Cloud and returns the answer. No dependencies beyond the Python stdlib.

Protocol (from firmware/main/tg.c when the base URL is a functions.yandexcloud.net address):
  GET <function-url>?op=getUpdates&token=<bot token>&offset=...&limit=5&timeout=0
  GET <function-url>?op=getFile&token=<bot token>&file_id=...
  GET <function-url>?op=sendMessage&token=<bot token>&chat_id=...&text=...
  GET <function-url>?op=file&token=<bot token>&path=photos/file_0.jpg

Entry point for Yandex Cloud Functions: handler(event, context).
"""
import base64
import json
import urllib.error
import urllib.parse
import urllib.request

UPSTREAM = "https://api.telegram.org"


def _json(status, obj):
    return {
        "statusCode": status,
        "headers": {"Content-Type": "application/json"},
        "body": json.dumps(obj, ensure_ascii=False),
        "isBase64Encoded": False,
    }


def handler(event, context):
    qs = event.get("queryStringParameters") or {}
    op = qs.get("op", "")
    token = qs.get("token", "")
    if not token:
        return _json(400, {"ok": False, "description": "relay: no token"})
    if op == "getUpdates":
        params = {
            "offset": qs.get("offset", "0"),
            "limit": qs.get("limit", "5"),
            "timeout": qs.get("timeout", "0"),
        }
        url = "%s/bot%s/getUpdates?%s" % (UPSTREAM, token, urllib.parse.urlencode(params))
    elif op == "getFile":
        url = "%s/bot%s/getFile?%s" % (
            UPSTREAM,
            token,
            urllib.parse.urlencode({"file_id": qs.get("file_id", "")}),
        )
    elif op == "sendMessage":
        params = {"chat_id": qs.get("chat_id", ""), "text": qs.get("text", "")}
        url = "%s/bot%s/sendMessage?%s" % (UPSTREAM, token, urllib.parse.urlencode(params))
    elif op == "file":
        path = qs.get("path", "")
        if not path or ".." in path or path.startswith("/"):
            return _json(400, {"ok": False, "description": "relay: bad path"})
        url = "%s/file/bot%s/%s" % (UPSTREAM, token, urllib.parse.quote(path))
    else:
        return _json(404, {"ok": False, "description": "relay: unknown op"})

    req = urllib.request.Request(url, method="GET", headers={"User-Agent": "Pip-KeyPet-relay/1.0"})
    try:
        with urllib.request.urlopen(req, timeout=25) as resp:
            data = resp.read()
            ctype = resp.headers.get("Content-Type", "application/json")
            status = resp.status
    except urllib.error.HTTPError as e:
        data = e.read()
        ctype = e.headers.get("Content-Type", "application/json")
        status = e.code
    except Exception as e:  # noqa: BLE001 - report the network error the way Bot API would
        return _json(502, {"ok": False, "description": "relay: %s" % str(e).replace('"', "'")})

    ctype_l = ctype.lower()
    texty = ("json" in ctype_l) or ("text" in ctype_l) or ("xml" in ctype_l)
    if texty:
        return {
            "statusCode": status,
            "headers": {"Content-Type": ctype},
            "body": data.decode("utf-8", "replace"),
            "isBase64Encoded": False,
        }
    return {
        "statusCode": status,
        "headers": {"Content-Type": ctype},
        "body": base64.b64encode(data).decode("ascii"),
        "isBase64Encoded": True,
    }
