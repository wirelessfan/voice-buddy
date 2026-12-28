#!/usr/bin/env python3
"""SQLite-backed long-term memory store for voice-buddy gateway (zero external deps).

Stores per-device child profile (nickname, preferences, rolling summary) and
recent conversation turns so the LLM remembers the child across sessions.
"""
import json
import os
import re
import sqlite3
import threading
import time

DEFAULT_MAX_TURNS = 40
DEFAULT_HISTORY_LIMIT = 6
DEFAULT_SUMMARY_MAX_CHARS = 320

_NAME_PATTERNS = (
    re.compile(r"(?:我叫|我的名字是|你可以叫我)([\u4e00-\u9fffA-Za-z0-9]{1,12})"),
)
_LIKE_PATTERNS = (
    re.compile(r"(?:我喜欢|我最喜欢|我爱吃|我爱玩)([\u4e00-\u9fffA-Za-z0-9]{1,16})"),
)


def extract_profile_hints(text):
    """Extract lightweight, explicit child-stated facts (name, likes) from text."""
    if not text:
        return None, []
    name = None
    for pat in _NAME_PATTERNS:
        m = pat.search(text)
        if m:
            candidate = m.group(1).strip("，。！？,.!? ")
            if candidate:
                name = candidate
                break
    likes = []
    for pat in _LIKE_PATTERNS:
        for m in pat.finditer(text):
            item = m.group(1).strip("，。！？,.!? ")
            if item and item not in likes:
                likes.append(item)
    return name, likes


class MemoryStore:
    """Thread-safe SQLite long-term memory store keyed by device_id."""

    def __init__(self, db_path):
        self.db_path = db_path
        self._lock = threading.Lock()
        parent = os.path.dirname(os.path.abspath(db_path)) if db_path != ":memory:" else ""
        if parent and not os.path.exists(parent):
            os.makedirs(parent, exist_ok=True)
        self._conn = sqlite3.connect(db_path, check_same_thread=False)
        self._conn.row_factory = sqlite3.Row
        self._init_schema()

    def _init_schema(self):
        with self._lock:
            cur = self._conn.cursor()
            if self.db_path != ":memory:":
                cur.execute("PRAGMA journal_mode=WAL")
            cur.execute(
                """
                CREATE TABLE IF NOT EXISTS device_profiles (
                    device_id TEXT PRIMARY KEY,
                    child_name TEXT NOT NULL DEFAULT '',
                    preferences_json TEXT NOT NULL DEFAULT '[]',
                    summary TEXT NOT NULL DEFAULT '',
                    updated_at INTEGER NOT NULL DEFAULT 0
                )
                """
            )
            cur.execute(
                """
                CREATE TABLE IF NOT EXISTS conversation_turns (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    device_id TEXT NOT NULL,
                    session_id TEXT NOT NULL DEFAULT '',
                    role TEXT NOT NULL,
                    content TEXT NOT NULL,
                    created_at INTEGER NOT NULL
                )
                """
            )
            cur.execute(
                "CREATE INDEX IF NOT EXISTS idx_turns_device_id "
                "ON conversation_turns(device_id, id DESC)"
            )
            self._conn.commit()

    def close(self):
        with self._lock:
            self._conn.close()

    def get_profile(self, device_id):
        with self._lock:
            row = self._conn.execute(
                "SELECT device_id, child_name, preferences_json, summary, updated_at "
                "FROM device_profiles WHERE device_id = ?",
                (device_id,),
            ).fetchone()
        if row is None:
            return {
                "device_id": device_id,
                "child_name": "",
                "preferences": [],
                "summary": "",
                "updated_at": 0,
            }
        try:
            prefs = json.loads(row["preferences_json"])
            if not isinstance(prefs, list):
                prefs = []
        except ValueError:
            prefs = []
        return {
            "device_id": row["device_id"],
            "child_name": row["child_name"],
            "preferences": prefs,
            "summary": row["summary"],
            "updated_at": row["updated_at"],
        }

    def update_profile(self, device_id, child_name=None, preferences=None, summary=None):
        now = int(time.time())
        with self._lock:
            row = self._conn.execute(
                "SELECT child_name, preferences_json, summary FROM device_profiles WHERE device_id = ?",
                (device_id,),
            ).fetchone()
            cur_name = row["child_name"] if row else ""
            try:
                cur_prefs = json.loads(row["preferences_json"]) if row else []
                if not isinstance(cur_prefs, list):
                    cur_prefs = []
            except ValueError:
                cur_prefs = []
            cur_summary = row["summary"] if row else ""

            new_name = cur_name if child_name is None else str(child_name).strip()[:32]
            if preferences is None:
                new_prefs = cur_prefs
            elif not isinstance(preferences, list):
                raise ValueError("preferences must be a list")
            else:
                merged = []
                for p in preferences:
                    s = str(p).strip()[:32]
                    if s and s not in merged:
                        merged.append(s)
                new_prefs = merged[:20]
            new_summary = (
                cur_summary
                if summary is None
                else str(summary).strip()[:DEFAULT_SUMMARY_MAX_CHARS]
            )
            self._conn.execute(
                """
                INSERT INTO device_profiles(device_id, child_name, preferences_json, summary, updated_at)
                VALUES(?, ?, ?, ?, ?)
                ON CONFLICT(device_id) DO UPDATE SET
                    child_name = excluded.child_name,
                    preferences_json = excluded.preferences_json,
                    summary = excluded.summary,
                    updated_at = excluded.updated_at
                """,
                (device_id, new_name, json.dumps(new_prefs, ensure_ascii=False), new_summary, now),
            )
            self._conn.commit()
        return self.get_profile(device_id)

    def record_turn(self, device_id, session_id, user_text, assistant_text,
                    max_turns=DEFAULT_MAX_TURNS):
        """Record one user+assistant turn, extract profile hints, and trim old history."""
        now = int(time.time())
        user_text = str(user_text or "").strip()
        assistant_text = str(assistant_text or "").strip()

        hint_name, hint_likes = extract_profile_hints(user_text)
        if hint_name or hint_likes:
            prof = self.get_profile(device_id)
            prefs = list(prof["preferences"])
            for item in hint_likes:
                if item not in prefs:
                    prefs.append(item)
            self.update_profile(
                device_id,
                child_name=hint_name if hint_name else prof["child_name"],
                preferences=prefs,
            )

        with self._lock:
            if user_text:
                self._conn.execute(
                    "INSERT INTO conversation_turns(device_id, session_id, role, content, created_at) "
                    "VALUES(?, ?, 'user', ?, ?)",
                    (device_id, session_id or "", user_text[:512], now),
                )
            if assistant_text:
                self._conn.execute(
                    "INSERT INTO conversation_turns(device_id, session_id, role, content, created_at) "
                    "VALUES(?, ?, 'assistant', ?, ?)",
                    (device_id, session_id or "", assistant_text[:512], now),
                )
            max_rows = max(4, int(max_turns) * 2)
            rows = self._conn.execute(
                "SELECT id, role, content FROM conversation_turns "
                "WHERE device_id = ? ORDER BY id DESC LIMIT -1 OFFSET ?",
                (device_id, max_rows),
            ).fetchall()
            if rows:
                drop_ids = [r["id"] for r in rows]
                snippets = [r["content"][:40] for r in reversed(rows) if r["role"] == "user"]
                if snippets:
                    prof_row = self._conn.execute(
                        "SELECT summary FROM device_profiles WHERE device_id = ?",
                        (device_id,),
                    ).fetchone()
                    old_sum = prof_row["summary"] if prof_row else ""
                    addition = "；".join(snippets[-3:])
                    combined = (old_sum + "；" + addition).strip("；") if old_sum else addition
                    if len(combined) > DEFAULT_SUMMARY_MAX_CHARS:
                        combined = combined[-DEFAULT_SUMMARY_MAX_CHARS:]
                    self._conn.execute(
                        """
                        INSERT INTO device_profiles(device_id, child_name, preferences_json, summary, updated_at)
                        VALUES(?, '', '[]', ?, ?)
                        ON CONFLICT(device_id) DO UPDATE SET
                            summary = excluded.summary,
                            updated_at = excluded.updated_at
                        """,
                        (device_id, combined, now),
                    )
                placeholders = ",".join("?" for _ in drop_ids)
                self._conn.execute(
                    "DELETE FROM conversation_turns WHERE id IN (%s)" % placeholders,
                    drop_ids,
                )
            self._conn.commit()

    def recent_turns(self, device_id, limit_pairs=DEFAULT_HISTORY_LIMIT):
        max_rows = max(0, int(limit_pairs) * 2)
        if max_rows == 0:
            return []
        with self._lock:
            rows = self._conn.execute(
                "SELECT role, content, session_id, created_at FROM conversation_turns "
                "WHERE device_id = ? ORDER BY id DESC LIMIT ?",
                (device_id, max_rows),
            ).fetchall()
        return [
            {
                "role": r["role"],
                "content": r["content"],
                "session_id": r["session_id"],
                "created_at": r["created_at"],
            }
            for r in reversed(rows)
        ]

    def build_context_messages(self, device_id, current_user_text, base_system_prompt,
                               history_limit=DEFAULT_HISTORY_LIMIT):
        """Construct OpenAI-compatible messages enriched with profile + recent turns."""
        profile = self.get_profile(device_id)
        notes = []
        if profile["child_name"]:
            notes.append("小朋友的名字叫%s" % profile["child_name"])
        if profile["preferences"]:
            notes.append("小朋友喜欢：%s" % "、".join(profile["preferences"][:8]))
        if profile["summary"]:
            notes.append("历史记忆摘要：%s" % profile["summary"])
        sys_prompt = base_system_prompt
        if notes:
            sys_prompt = base_system_prompt + "\n已知长期记忆：" + "；".join(notes) + "。"

        messages = [{"role": "system", "content": sys_prompt}]
        for turn in self.recent_turns(device_id, limit_pairs=history_limit):
            if turn["role"] in ("user", "assistant"):
                messages.append({"role": turn["role"], "content": turn["content"]})
        messages.append({"role": "user", "content": current_user_text})
        return messages

    def get_memory(self, device_id, limit_pairs=DEFAULT_HISTORY_LIMIT):
        return {
            "profile": self.get_profile(device_id),
            "recent_turns": self.recent_turns(device_id, limit_pairs=limit_pairs),
        }

    def clear_memory(self, device_id):
        with self._lock:
            self._conn.execute("DELETE FROM conversation_turns WHERE device_id = ?", (device_id,))
            self._conn.execute("DELETE FROM device_profiles WHERE device_id = ?", (device_id,))
            self._conn.commit()
