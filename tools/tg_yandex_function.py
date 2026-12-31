#!/usr/bin/env python3
"""Yandex Cloud Function: a tiny Telegram Bot API relay for Pip.

Pip calls this function's public HTTPS URL (reachable in RU without a VPN); the function calls
api.telegram.org from Yandex Cloud and returns the answer. No dependencies beyond the Python stdlib.

Protocol (from firmware/main/tg.c when the base URL is a functions.yandexcloud.net address):
  GET  <function-url>?op=getUpdates&token=<bot token>&offset=...&limit=5&timeout=0
  GET  <function-url>?op=getFile&token=<bot token>&file_id=...
  GET  <function-url>?op=sendMessage&token=<bot token>&chat_id=...&text=...
  GET  <function-url>?op=file&token=<bot token>&path=photos/file_0.jpg
  GET  <function-url>?op=react&token=<bot token>&chat_id=...&message_id=...&emoji=<urlencoded emoji>
  POST <function-url>?op=sendPhoto&token=<bot token>&chat_id=...   (body: JPEG bytes, raw or base64)

Entry point for Yandex Cloud Functions: handler(event, context).
"""
import base64
import json
import urllib.error
import urllib.parse
import urllib.request

UPSTREAM = "https://api.telegram.org"
UA = "Pip-KeyPet-relay/1.0"
EYES = "\U0001F440"  # 👀


def _json(status, obj):
    return {
        "statusCode": status,
        "headers": {"Content-Type": "application/json"},
        "body": json.dumps(obj, ensure_ascii=False),
        "isBase64Encoded": False,
    }


def _photo_body(event):
    """The JPEG body: Yandex gives raw bytes base64-encoded (isBase64Encoded) or as a plain/UTF-8 string."""
    body = event.get("body")
    if not body:
        return b""
    if event.get("isBase64Encoded"):
        try:
            return base64.b64decode(body)
        except Exception:  # noqa: BLE001
            return b""
    if isinstance(body, bytes):
        return body
    try:
        raw = body.encode("latin-1")
    except Exception:  # noqa: BLE001
        raw = b""
    if raw[:3] == b"\xff\xd8\xff":  # already a raw JPEG
        return raw
    # a string that does not decode as a binary JPEG is base64 text
    try:
        dec = base64.b64decode("".join(body.split()), validate=True)
        if dec:
            return dec
    except Exception:  # noqa: BLE001
        pass
    return raw


def _multipart_photo(chat_id, jpeg):
    boundary = "----PipKeyPetBoundary9f3c1a7b"
    out = [
        ("--%s\r\n" % boundary).encode("ascii"),
        b'Content-Disposition: form-data; name="chat_id"\r\n\r\n',
        str(chat_id).encode("utf-8"),
        b"\r\n",
        ("--%s\r\n" % boundary).encode("ascii"),
        b'Content-Disposition: form-data; name="photo"; filename="photo.jpg"\r\n',
        b"Content-Type: image/jpeg\r\n\r\n",
        jpeg,
        b"\r\n",
        ("--%s--\r\n" % boundary).encode("ascii"),
    ]
    return boundary, b"".join(out)


def handler(event, context):
    qs = event.get("queryStringParameters") or {}
    op = qs.get("op", "")
    token = qs.get("token", "")
    if not token:
        return _json(400, {"ok": False, "description": "relay: no token"})

    method = "GET"
    data = None
    headers = {"User-Agent": UA}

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
    elif op == "react":
        chat = qs.get("chat_id", "")
        chat_id = int(chat) if chat.lstrip("-").isdigit() else chat
        try:
            message_id = int(qs.get("message_id", "0"))
        except (TypeError, ValueError):
            message_id = 0
        emoji = urllib.parse.unquote(qs.get("emoji") or "") or EYES
        payload = {
            "chat_id": chat_id,
            "message_id": message_id,
            "reaction": [{"type": "emoji", "emoji": emoji}],
        }
        url = "%s/bot%s/setMessageReaction" % (UPSTREAM, token)
        data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        headers["Content-Type"] = "application/json"
        method = "POST"
    elif op == "sendPhoto":
        jpeg = _photo_body(event)
        if not jpeg:
            return _json(400, {"ok": False, "description": "relay: empty photo body"})
        boundary, data = _multipart_photo(qs.get("chat_id", ""), jpeg)
        url = "%s/bot%s/sendPhoto" % (UPSTREAM, token)
        headers["Content-Type"] = "multipart/form-data; boundary=%s" % boundary
        method = "POST"
    else:
        return _json(404, {"ok": False, "description": "relay: unknown op"})

    req = urllib.request.Request(url, data=data, method=method, headers=headers)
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
