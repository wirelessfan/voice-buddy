#!/usr/bin/env python3
"""SQLite-backed voice mailbox and family whitelist for voice-buddy gateway v2.

Supports the kids voice-mail scenario (will/kids_voice_mail_wechat.md) and aligns
with CIRCLE_MAILBOX_PROTOCOL.md conventions (zero third-party deps, IMA-ADPCM
payload storage on disk, automatic expiry cleanup).
"""
import os
import sqlite3
import threading
import time
import uuid

DEFAULT_MIN_DURATION_MS = 800
DEFAULT_MAX_DURATION_MS = 60000
DEFAULT_TTL_DAYS = 14
DEFAULT_RATE_LIMIT_PER_MIN = 12


class MailboxError(Exception):
    """Domain error with stable error code for HTTP/WS responses."""

    def __init__(self, code, detail=""):
        super().__init__(detail or code)
        self.code = code
        self.detail = detail or code


class MailboxStore:
    """Thread-safe SQLite store for family voice mail and whitelist bindings."""

    def __init__(self, db_path, audio_dir=None,
                 min_duration_ms=DEFAULT_MIN_DURATION_MS,
                 max_duration_ms=DEFAULT_MAX_DURATION_MS,
                 ttl_days=DEFAULT_TTL_DAYS,
                 rate_limit_per_min=DEFAULT_RATE_LIMIT_PER_MIN):
        self.db_path = db_path
        self.min_duration_ms = int(min_duration_ms)
        self.max_duration_ms = int(max_duration_ms)
        self.ttl_seconds = max(60, int(ttl_days) * 86400)
        self.rate_limit_per_min = int(rate_limit_per_min)
        self._lock = threading.Lock()
        self._rate_buckets = {}
        self._last_cleanup_ts = 0

        if audio_dir:
            self.audio_dir = audio_dir
        elif db_path != ":memory:":
            self.audio_dir = os.path.join(os.path.dirname(os.path.abspath(db_path)), "mailbox_audio")
        else:
            self.audio_dir = ""

        if db_path != ":memory:":
            parent = os.path.dirname(os.path.abspath(db_path))
            if parent and not os.path.exists(parent):
                os.makedirs(parent, exist_ok=True)
        if self.audio_dir and not os.path.exists(self.audio_dir):
            os.makedirs(self.audio_dir, exist_ok=True)

        self._conn = sqlite3.connect(db_path, check_same_thread=False)
        self._conn.row_factory = sqlite3.Row
        self._init_schema()
        self._maybe_cleanup_expired(force=True)

    def _init_schema(self):
        with self._lock:
            cur = self._conn.cursor()
            if self.db_path != ":memory:":
                cur.execute("PRAGMA journal_mode=WAL")
            cur.execute(
                """
                CREATE TABLE IF NOT EXISTS family_members (
                    device_id TEXT NOT NULL,
                    member_id TEXT NOT NULL,
                    role TEXT NOT NULL DEFAULT 'parent',
                    display_name TEXT NOT NULL DEFAULT '',
                    wecom_userid TEXT NOT NULL DEFAULT '',
                    allowed INTEGER NOT NULL DEFAULT 1,
                    created_at INTEGER NOT NULL,
                    PRIMARY KEY (device_id, member_id)
                )
                """
            )
            cur.execute(
                "CREATE INDEX IF NOT EXISTS idx_family_wecom "
                "ON family_members(wecom_userid)"
            )
            cur.execute(
                """
                CREATE TABLE IF NOT EXISTS mail_messages (
                    msg_id TEXT PRIMARY KEY,
                    device_id TEXT NOT NULL,
                    direction TEXT NOT NULL,
                    sender TEXT NOT NULL,
                    receiver TEXT NOT NULL,
                    channel TEXT NOT NULL DEFAULT 'mail',
                    kind TEXT NOT NULL DEFAULT 'voice_note',
                    audio_path TEXT NOT NULL DEFAULT '',
                    audio_blob BLOB,
                    sample_rate INTEGER NOT NULL DEFAULT 16000,
                    sample_count INTEGER NOT NULL DEFAULT 0,
                    duration_ms INTEGER NOT NULL DEFAULT 0,
                    transcript TEXT NOT NULL DEFAULT '',
                    is_read INTEGER NOT NULL DEFAULT 0,
                    deliver_after INTEGER NOT NULL DEFAULT 0,
                    expires_at INTEGER NOT NULL,
                    created_at INTEGER NOT NULL
                )
                """
            )
            cur.execute(
                "CREATE INDEX IF NOT EXISTS idx_mail_device_unread "
                "ON mail_messages(device_id, direction, is_read, created_at)"
            )
            self._conn.commit()

    def close(self):
        with self._lock:
            self._conn.close()

    def bind_family_member(self, device_id, member_id, role="parent",
                           display_name="", wecom_userid="", allowed=True):
        now = int(time.time())
        with self._lock:
            self._conn.execute(
                """
                INSERT INTO family_members(
                    device_id, member_id, role, display_name, wecom_userid, allowed, created_at
                )
                VALUES(?, ?, ?, ?, ?, ?, ?)
                ON CONFLICT(device_id, member_id) DO UPDATE SET
                    role = excluded.role,
                    display_name = excluded.display_name,
                    wecom_userid = excluded.wecom_userid,
                    allowed = excluded.allowed
                """,
                (device_id, member_id, role, display_name or member_id,
                 wecom_userid, 1 if allowed else 0, now),
            )
            self._conn.commit()
        return self.list_family_members(device_id)

    def list_family_members(self, device_id):
        with self._lock:
            rows = self._conn.execute(
                "SELECT device_id, member_id, role, display_name, wecom_userid, allowed, created_at "
                "FROM family_members WHERE device_id = ? ORDER BY created_at ASC",
                (device_id,),
            ).fetchall()
        return [dict(r) for r in rows]

    def resolve_target_wecom_users(self, device_id, target="family"):
        """Return allowed WeCom userids for a target ('mom', 'dad', 'family', or member_id)."""
        members = [m for m in self.list_family_members(device_id) if m["allowed"] and m["wecom_userid"]]
        if not target or target == "family":
            return [m["wecom_userid"] for m in members]
        matched = [
            m["wecom_userid"] for m in members
            if m["member_id"].lower() == target.lower()
            or m["display_name"].lower() == target.lower()
            or m["role"].lower() == target.lower()
        ]
        return matched or [m["wecom_userid"] for m in members]

    def resolve_device_for_wecom_user(self, wecom_userid, device_id=None):
        """Return authorized member row for an inbound WeCom user, or None."""
        if not wecom_userid:
            return None
        with self._lock:
            if device_id:
                row = self._conn.execute(
                    "SELECT * FROM family_members WHERE device_id = ? AND wecom_userid = ? AND allowed = 1",
                    (device_id, wecom_userid),
                ).fetchone()
            else:
                row = self._conn.execute(
                    "SELECT * FROM family_members WHERE wecom_userid = ? AND allowed = 1 "
                    "ORDER BY created_at ASC LIMIT 1",
                    (wecom_userid,),
                ).fetchone()
        return dict(row) if row is not None else None

    def _check_duration_and_rate(self, device_id, duration_ms, enforce_rate=True):
        if duration_ms < self.min_duration_ms:
            raise MailboxError(
                "mail_too_short",
                "duration %d ms is shorter than minimum %d ms" % (duration_ms, self.min_duration_ms),
            )
        if duration_ms > self.max_duration_ms:
            raise MailboxError(
                "mail_too_long",
                "duration %d ms exceeds maximum %d ms" % (duration_ms, self.max_duration_ms),
            )
        if enforce_rate and self.rate_limit_per_min > 0:
            now = time.monotonic()
            with self._lock:
                bucket = [t for t in self._rate_buckets.get(device_id, []) if now - t < 60.0]
                if len(bucket) >= self.rate_limit_per_min:
                    self._rate_buckets[device_id] = bucket
                    raise MailboxError("mail_rate_limited", "too many voice mails in 1 minute")
                bucket.append(now)
                self._rate_buckets[device_id] = bucket

    def _store_audio(self, msg_id, adpcm_bytes):
        if self.audio_dir:
            path = os.path.join(self.audio_dir, msg_id + ".adpcm")
            with open(path, "wb") as fh:
                fh.write(adpcm_bytes)
            return path, None
        return "", sqlite3.Binary(adpcm_bytes)

    def save_outgoing_mail(self, device_id, target, adpcm_bytes, sample_rate,
                           sample_count, duration_ms, transcript="", kind="voice_note"):
        """Save a kid -> parent voice mail (direction='outbound')."""
        self._maybe_cleanup_expired()
        if not adpcm_bytes:
            raise MailboxError("empty_audio", "audio payload is empty")
        self._check_duration_and_rate(device_id, int(duration_ms), enforce_rate=True)
        return self._insert_message(
            device_id=device_id,
            direction="outbound",
            sender=device_id,
            receiver=target or "family",
            kind=kind,
            adpcm_bytes=adpcm_bytes,
            sample_rate=sample_rate,
            sample_count=sample_count,
            duration_ms=duration_ms,
            transcript=transcript,
            is_read=1,
        )

    def save_incoming_mail(self, device_id, sender, adpcm_bytes, sample_rate,
                           sample_count, duration_ms, transcript="", kind="voice_note",
                           deliver_after=0):
        """Save a parent -> kid voice mail (direction='inbound', unread)."""
        self._maybe_cleanup_expired()
        if not adpcm_bytes:
            raise MailboxError("empty_audio", "audio payload is empty")
        if int(duration_ms) > self.max_duration_ms:
            raise MailboxError("mail_too_long", "audio exceeds max mail duration")
        return self._insert_message(
            device_id=device_id,
            direction="inbound",
            sender=sender,
            receiver=device_id,
            kind=kind,
            adpcm_bytes=adpcm_bytes,
            sample_rate=sample_rate,
            sample_count=sample_count,
            duration_ms=duration_ms,
            transcript=transcript,
            is_read=0,
            deliver_after=int(deliver_after or 0),
        )

    def _insert_message(self, device_id, direction, sender, receiver, kind,
                        adpcm_bytes, sample_rate, sample_count, duration_ms,
                        transcript, is_read, deliver_after=0):
        now = int(time.time())
        msg_id = "m_%d_%s" % (now, uuid.uuid4().hex[:8])
        audio_path, audio_blob = self._store_audio(msg_id, adpcm_bytes)
        expires_at = now + self.ttl_seconds
        with self._lock:
            self._conn.execute(
                """
                INSERT INTO mail_messages(
                    msg_id, device_id, direction, sender, receiver, channel, kind,
                    audio_path, audio_blob, sample_rate, sample_count, duration_ms,
                    transcript, is_read, deliver_after, expires_at, created_at
                )
                VALUES(?, ?, ?, ?, ?, 'mail', ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                (msg_id, device_id, direction, sender, receiver, kind,
                 audio_path, audio_blob, int(sample_rate), int(sample_count),
                 int(duration_ms), str(transcript or "")[:384], int(is_read),
                 int(deliver_after), expires_at, now),
            )
            self._conn.commit()
        return self.get_message_meta(msg_id)

    def get_message_meta(self, msg_id):
        with self._lock:
            row = self._conn.execute(
                "SELECT msg_id, device_id, direction, sender, receiver, channel, kind, "
                "sample_rate, sample_count, duration_ms, transcript, is_read, "
                "deliver_after, expires_at, created_at "
                "FROM mail_messages WHERE msg_id = ?",
                (msg_id,),
            ).fetchone()
        return dict(row) if row is not None else None

    def list_unread(self, device_id, now=None):
        if now is None:
            self._maybe_cleanup_expired()
        ts = int(time.time()) if now is None else int(now)
        with self._lock:
            rows = self._conn.execute(
                "SELECT msg_id, device_id, direction, sender, receiver, channel, kind, "
                "sample_rate, sample_count, duration_ms, transcript, is_read, "
                "deliver_after, expires_at, created_at "
                "FROM mail_messages "
                "WHERE device_id = ? AND direction = 'inbound' AND is_read = 0 "
                "AND deliver_after <= ? AND expires_at > ? "
                "ORDER BY created_at ASC",
                (device_id, ts, ts),
            ).fetchall()
        return [dict(r) for r in rows]

    def get_next_unread(self, device_id, now=None):
        items = self.list_unread(device_id, now=now)
        return items[0] if items else None

    def read_audio(self, msg_id):
        with self._lock:
            row = self._conn.execute(
                "SELECT device_id, audio_path, audio_blob, sample_rate, sample_count, duration_ms "
                "FROM mail_messages WHERE msg_id = ?",
                (msg_id,),
            ).fetchone()
        if row is None:
            return None
        if row["audio_path"] and os.path.exists(row["audio_path"]):
            with open(row["audio_path"], "rb") as fh:
                data = fh.read()
        elif row["audio_blob"] is not None:
            data = bytes(row["audio_blob"])
        else:
            return None
        return {
            "device_id": row["device_id"],
            "adpcm": data,
            "sample_rate": row["sample_rate"],
            "sample_count": row["sample_count"],
            "duration_ms": row["duration_ms"],
        }

    def mark_read(self, msg_id):
        with self._lock:
            cur = self._conn.execute(
                "UPDATE mail_messages SET is_read = 1 WHERE msg_id = ?",
                (msg_id,),
            )
            self._conn.commit()
            return cur.rowcount > 0

    def _maybe_cleanup_expired(self, interval_s=3600, force=False):
        now = int(time.time())
        if not force and (now - self._last_cleanup_ts) < interval_s:
            return 0
        self._last_cleanup_ts = now
        try:
            return self.cleanup_expired(now=now)
        except Exception:
            return 0

    def cleanup_expired(self, now=None):
        """Remove expired mail records and delete their audio files from disk."""
        ts = int(time.time()) if now is None else int(now)
        with self._lock:
            rows = self._conn.execute(
                "SELECT msg_id, audio_path FROM mail_messages WHERE expires_at <= ?",
                (ts,),
            ).fetchall()
            for r in rows:
                path = r["audio_path"]
                if path and os.path.exists(path):
                    try:
                        os.remove(path)
                    except OSError:
                        pass
            self._conn.execute("DELETE FROM mail_messages WHERE expires_at <= ?", (ts,))
            self._conn.commit()
        return len(rows)
