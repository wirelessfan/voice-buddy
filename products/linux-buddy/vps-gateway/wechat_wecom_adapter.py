#!/usr/bin/env python3
"""Enterprise WeChat (WeCom) self-built app adapter for kids voice mail (stdlib only).

Handles:
- Callback URL signature verification (SHA-1)
- Access token fetch & in-memory caching
- Outbound kid -> parent push (transcript text + original voice AMR via media/upload)
- Inbound parent -> kid webhook XML (voice media download + ffmpeg transcode to IMA-ADPCM,
  or text message -> TTS -> IMA-ADPCM), gated by MailboxStore family whitelist.
"""
import hashlib
import hmac
import json
import os
import subprocess
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
import xml.etree.ElementTree as ET

from ai_adapter import ima_adpcm_encode


class WeComError(Exception):
    """Enterprise WeChat API or callback error."""


def verify_wecom_signature(token, timestamp, nonce, msg_signature, encrypt_or_echostr=""):
    """Verify WeCom callback SHA-1 signature."""
    if not token or not msg_signature:
        return False
    parts = [str(token), str(timestamp or ""), str(nonce or "")]
    if encrypt_or_echostr:
        parts.append(str(encrypt_or_echostr))
    parts.sort()
    digest = hashlib.sha1("".join(parts).encode("utf-8")).hexdigest()
    return hmac.compare_digest(digest, str(msg_signature).strip().lower())


def pcm16_to_amr_via_ffmpeg(pcm16_bytes, sample_rate=16000):
    """Transcode mono PCM16 LE to AMR-NB (8 kHz) via ffmpeg for WeCom voice upload."""
    cmd = [
        "ffmpeg", "-hide_banner", "-loglevel", "error",
        "-f", "s16le", "-ar", str(int(sample_rate)), "-ac", "1", "-i", "pipe:0",
        "-ar", "8000", "-ac", "1", "-c:a", "libopencore_amrnb", "-b:a", "12.2k",
        "-f", "amr", "pipe:1",
    ]
    try:
        proc = subprocess.run(cmd, input=pcm16_bytes, capture_output=True, timeout=15)
    except FileNotFoundError:
        raise WeComError("ffmpeg is not installed on VPS")
    except subprocess.TimeoutExpired:
        raise WeComError("ffmpeg pcm->amr transcode timed out")
    if proc.returncode != 0 or not proc.stdout:
        raise WeComError("ffmpeg pcm->amr failed: %s" % proc.stderr.decode("utf-8", "replace")[:160])
    return proc.stdout


def audio_to_pcm16_via_ffmpeg(audio_bytes, target_sample_rate=16000):
    """Transcode WeCom voice bytes (AMR/WAV/MP3) to mono PCM16 LE via ffmpeg."""
    cmd = [
        "ffmpeg", "-hide_banner", "-loglevel", "error",
        "-i", "pipe:0",
        "-f", "s16le", "-ar", str(int(target_sample_rate)), "-ac", "1", "pipe:1",
    ]
    try:
        proc = subprocess.run(cmd, input=audio_bytes, capture_output=True, timeout=15)
    except FileNotFoundError:
        raise WeComError("ffmpeg is not installed on VPS")
    except subprocess.TimeoutExpired:
        raise WeComError("ffmpeg audio->pcm transcode timed out")
    if proc.returncode != 0 or not proc.stdout:
        raise WeComError("ffmpeg audio->pcm failed: %s" % proc.stderr.decode("utf-8", "replace")[:160])
    return proc.stdout


def _build_multipart(field_name, filename, content_type, data):
    boundary = "----VBBoundary" + uuid.uuid4().hex
    parts = [
        ("--" + boundary + "\r\n").encode("ascii"),
        ('Content-Disposition: form-data; name="%s"; filename="%s"\r\n' % (field_name, filename)).encode("utf-8"),
        ("Content-Type: %s\r\n\r\n" % content_type).encode("ascii"),
        data,
        ("\r\n--" + boundary + "--\r\n").encode("ascii"),
    ]
    return b"".join(parts), "multipart/form-data; boundary=" + boundary


class WeComAdapter:
    """Enterprise WeChat self-built app client with injectable HTTP/transcoder hooks."""

    API_BASE = "https://qyapi.weixin.qq.com/cgi-bin"

    def __init__(self, corp_id="", corp_secret="", agent_id="", callback_token="",
                 api_base=None, timeout=12.0, http_open=None,
                 pcm_to_amr=None, audio_to_pcm=None):
        self.corp_id = corp_id
        self.corp_secret = corp_secret
        self.agent_id = str(agent_id or "")
        self.callback_token = callback_token
        self.api_base = (api_base or self.API_BASE).rstrip("/")
        self.timeout = float(timeout)
        self._http_open = http_open or urllib.request.urlopen
        self._pcm_to_amr = pcm_to_amr or pcm16_to_amr_via_ffmpeg
        self._audio_to_pcm = audio_to_pcm or audio_to_pcm16_via_ffmpeg
        self._token_lock = threading.Lock()
        self._access_token = ""
        self._token_expires_at = 0.0

    @classmethod
    def from_env(cls):
        return cls(
            corp_id=os.environ.get("VB_WECOM_CORP_ID", "").strip(),
            corp_secret=os.environ.get("VB_WECOM_CORP_SECRET", "").strip(),
            agent_id=os.environ.get("VB_WECOM_AGENT_ID", "").strip(),
            callback_token=os.environ.get("VB_WECOM_CALLBACK_TOKEN", "").strip(),
            api_base=os.environ.get("VB_WECOM_API_BASE", "").strip() or None,
        )

    @property
    def configured(self):
        return bool(self.corp_id and self.corp_secret and self.agent_id)

    def get_access_token(self):
        if not self.corp_id or not self.corp_secret:
            raise WeComError("VB_WECOM_CORP_ID / VB_WECOM_CORP_SECRET not configured")
        now = time.monotonic()
        with self._token_lock:
            if self._access_token and now < self._token_expires_at - 60.0:
                return self._access_token
            qs = urllib.parse.urlencode({"corpid": self.corp_id, "corpsecret": self.corp_secret})
            req = urllib.request.Request(self.api_base + "/gettoken?" + qs, method="GET")
            with self._http_open(req, timeout=self.timeout) as resp:
                data = json.loads(resp.read(65536).decode("utf-8"))
            if data.get("errcode", 0) != 0 or not data.get("access_token"):
                raise WeComError("gettoken failed: %s" % data.get("errmsg", data.get("errcode")))
            self._access_token = data["access_token"]
            self._token_expires_at = now + float(data.get("expires_in", 7200))
            return self._access_token

    def upload_voice_media(self, amr_bytes, filename="kid_mail.amr"):
        token = self.get_access_token()
        body, ctype = _build_multipart("media", filename, "audio/amr", amr_bytes)
        url = "%s/media/upload?access_token=%s&type=voice" % (
            self.api_base, urllib.parse.quote(token, safe="")
        )
        req = urllib.request.Request(url, data=body, method="POST", headers={"Content-Type": ctype})
        with self._http_open(req, timeout=self.timeout) as resp:
            data = json.loads(resp.read(65536).decode("utf-8"))
        if data.get("errcode", 0) != 0 or not data.get("media_id"):
            raise WeComError("media/upload failed: %s" % data.get("errmsg", data.get("errcode")))
        return data["media_id"]

    def download_media(self, media_id):
        token = self.get_access_token()
        url = "%s/media/get?access_token=%s&media_id=%s" % (
            self.api_base,
            urllib.parse.quote(token, safe=""),
            urllib.parse.quote(media_id, safe=""),
        )
        req = urllib.request.Request(url, method="GET")
        with self._http_open(req, timeout=self.timeout) as resp:
            raw = resp.read(2 * 1024 * 1024)
            ctype = (resp.headers.get("Content-Type") or "").lower() if hasattr(resp, "headers") else ""
        if "application/json" in ctype or raw.startswith(b'{"errcode"'):
            info = json.loads(raw.decode("utf-8", "replace"))
            raise WeComError("media/get failed: %s" % info.get("errmsg", info.get("errcode")))
        return raw

    def send_text(self, touser, content):
        token = self.get_access_token()
        url = "%s/message/send?access_token=%s" % (self.api_base, urllib.parse.quote(token, safe=""))
        payload = {
            "touser": touser,
            "msgtype": "text",
            "agentid": int(self.agent_id),
            "text": {"content": content},
        }
        req = urllib.request.Request(
            url,
            data=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
            method="POST",
            headers={"Content-Type": "application/json"},
        )
        with self._http_open(req, timeout=self.timeout) as resp:
            data = json.loads(resp.read(65536).decode("utf-8"))
        if data.get("errcode", 0) != 0:
            raise WeComError("message/send text failed: %s" % data.get("errmsg", data.get("errcode")))
        return data

    def send_voice(self, touser, media_id):
        token = self.get_access_token()
        url = "%s/message/send?access_token=%s" % (self.api_base, urllib.parse.quote(token, safe=""))
        payload = {
            "touser": touser,
            "msgtype": "voice",
            "agentid": int(self.agent_id),
            "voice": {"media_id": media_id},
        }
        req = urllib.request.Request(
            url,
            data=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
            method="POST",
            headers={"Content-Type": "application/json"},
        )
        with self._http_open(req, timeout=self.timeout) as resp:
            data = json.loads(resp.read(65536).decode("utf-8"))
        if data.get("errcode", 0) != 0:
            raise WeComError("message/send voice failed: %s" % data.get("errmsg", data.get("errcode")))
        return data

    def push_kid_mail_to_parent(self, to_users, kid_label, pcm16_bytes, sample_rate=16000,
                                transcript=""):
        """Push a kid's voice mail to parent WeCom users (text summary + native voice)."""
        if not to_users:
            return {"pushed": False, "reason": "no_bound_parents"}
        touser = "|".join(to_users)
        summary = "【%s发来语音留言】%s" % (kid_label or "宝贝", transcript or "（点击下方语音收听原声）")
        self.send_text(touser, summary)
        amr_bytes = self._pcm_to_amr(pcm16_bytes, sample_rate)
        media_id = self.upload_voice_media(amr_bytes)
        self.send_voice(touser, media_id)
        return {"pushed": True, "touser": touser, "media_id": media_id}

    def handle_callback_xml(self, xml_bytes, mailbox_store, tts_adapter=None,
                            notify_device=None, sample_rate=16000):
        """Process an inbound WeCom XML message (plaintext mode) -> save to MailboxStore + notify device."""
        try:
            root = ET.fromstring(xml_bytes)
        except ET.ParseError as exc:
            raise WeComError("invalid callback xml: %s" % exc)

        if root.find("Encrypt") is not None and (root.findtext("Encrypt") or "").strip():
            raise WeComError("encrypted_mode_not_supported")

        if self.corp_id:
            to_user = (root.findtext("ToUserName") or "").strip()
            if to_user != self.corp_id:
                raise WeComError("invalid_corp_id")

        from_user = (root.findtext("FromUserName") or "").strip()
        msg_type = (root.findtext("MsgType") or "").strip().lower()
        target_device = (root.findtext("DeviceId") or "").strip() or None

        member = mailbox_store.resolve_device_for_wecom_user(from_user, device_id=target_device)
        if member is None:
            raise WeComError("unauthorized_sender")

        device_id = member["device_id"]
        sender_name = member["display_name"] or member["member_id"]

        if msg_type == "voice":
            media_id = (root.findtext("MediaId") or "").strip()
            if not media_id:
                raise WeComError("missing MediaId in voice callback")
            raw_audio = self.download_media(media_id)
            pcm16 = self._audio_to_pcm(raw_audio, sample_rate)
            transcript = (root.findtext("Recognition") or "").strip()
        elif msg_type == "text":
            content = (root.findtext("Content") or "").strip()[:200]
            if not content:
                raise WeComError("empty text message")
            transcript = content
            if tts_adapter is None:
                raise WeComError("tts adapter unavailable for text reply")
            pcm16 = b"".join(tts_adapter.synthesize_pcm16_stream(content, sample_rate))
        else:
            return {"ignored": True, "reason": "unsupported_msg_type", "msg_type": msg_type}

        if len(pcm16) < 2:
            raise WeComError("decoded parent audio is empty")
        sample_count = len(pcm16) // 2
        duration_ms = max(1, (sample_count * 1000 + sample_rate - 1) // sample_rate)
        adpcm_bytes, _ = ima_adpcm_encode(pcm16)
        meta = mailbox_store.save_incoming_mail(
            device_id=device_id,
            sender=sender_name,
            adpcm_bytes=adpcm_bytes,
            sample_rate=sample_rate,
            sample_count=sample_count,
            duration_ms=duration_ms,
            transcript=transcript,
        )
        unread = mailbox_store.list_unread(device_id)
        if notify_device is not None:
            notify_device(device_id, {
                "type": "mail_notify",
                "unread_count": len(unread),
                "msg_id": meta["msg_id"],
                "sender": sender_name,
                "transcript": transcript,
            })
        return {"stored": True, "device_id": device_id, "msg": meta, "unread_count": len(unread)}
