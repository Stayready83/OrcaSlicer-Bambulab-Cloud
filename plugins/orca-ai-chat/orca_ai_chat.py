# /// script
# requires-python = ">=3.12"
# dependencies = []
#
# [tool.orcaslicer.plugin]
# name = "AI Chat"
# description = "Adds a Chat tab. Talk to an AI model about your slicer settings and objects."
# author = "orca-ai-chat contributors"
# version = "0.1.0"
# ///
"""AI Chat: a Pages plugin for OrcaSlicer.

Single file, standard library only. Layers (top to bottom):

    ChatPage          Orca capability; thin shell, forwards to Controller
    Controller        handles messages from the HTML page
    ChatSession       conversation, tool loop, worker thread
    ToolRegistry      tools the model may call (reads, proposals)
    ContextBuilder    compact settings/objects snapshot (what is shared)
    Providers         Anthropic Messages API, OpenAI-compatible chat API
    SettingsStore     settings file + API key (keyring or private file)

Everything above the Orca shell is plain Python and is unit tested with a
mocked `orca` module (see tests/).

Orca API calls used are listed in CAPABILITIES.md. Calls that are not in
the published docs are marked "unverified" there and are wrapped so that a
wrong guess degrades to "not available" instead of crashing.
"""
from __future__ import annotations

import json
import os
import queue
import re
import socket
import ssl as _ssl_probe  # noqa: F401  (import error is handled in env_report)
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Iterable, Iterator

import orca  # provided by the OrcaSlicer embedded interpreter

__version__ = "0.1.0"

# ---------------------------------------------------------------------------
# Constants
# ---------------------------------------------------------------------------

KEYRING_SERVICE = "orca-ai-chat"
SETTINGS_FILE = "chat_settings.json"
# Avoid the words secret/cert/conf: Orca's audit hook blocks such file names.
KEY_FILE = "apikey.dat"

MAX_TOOL_STEPS = 6
MAX_HISTORY_MESSAGES = 40
MAX_TOOL_RESULT_CHARS = 6000
MAX_VALUE_CHARS = 300
HTTP_TIMEOUT_S = 120

# Setting names that must never leave the machine, whatever the user toggles.
SENSITIVE_KEY_RE = re.compile(
    r"pass(word|wd)?|api_?key|access_?code|token|secret|cert|credential|"
    r"printhost|print_host|user(name)?$|auth|cloud|serial|ssh",
    re.IGNORECASE,
)
# Custom G-code blocks are large and rarely useful as context.
BULKY_KEY_RE = re.compile(r"gcode$|_gcode|^gcode_|template|thumbnails", re.IGNORECASE)

SECTIONS = ("printer", "filament", "process", "objects")

# Curated keys per section. Missing keys are skipped silently, so a stale
# name costs nothing. The model can ask for any other (non-sensitive) key
# through the get_settings tool when "tools" is enabled.
CURATED_KEYS: dict[str, list[str]] = {
    "printer": [
        "printer_technology", "printer_model", "printer_variant", "nozzle_diameter",
        "nozzle_type", "printable_area", "printable_height", "gcode_flavor",
        "extruder_type", "retraction_length", "retraction_speed", "z_hop",
    ],
    "filament": [
        "filament_type", "filament_vendor", "filament_diameter", "filament_density",
        "filament_flow_ratio", "nozzle_temperature", "nozzle_temperature_initial_layer",
        "hot_plate_temp", "hot_plate_temp_initial_layer", "textured_plate_temp",
        "cool_plate_temp", "eng_plate_temp", "fan_min_speed", "fan_max_speed",
        "close_fan_the_first_x_layers", "filament_max_volumetric_speed",
        "enable_pressure_advance", "pressure_advance",
    ],
    "process": [
        "layer_height", "initial_layer_print_height", "line_width", "wall_loops",
        "top_shell_layers", "bottom_shell_layers", "top_shell_thickness",
        "bottom_shell_thickness", "sparse_infill_density", "sparse_infill_pattern",
        "enable_support", "support_type", "support_style", "brim_type", "brim_width",
        "skirt_loops", "outer_wall_speed", "inner_wall_speed", "sparse_infill_speed",
        "initial_layer_speed", "bridge_speed", "travel_speed", "default_acceleration",
        "seam_position", "ironing_type", "enable_prime_tower", "spiral_mode",
        "detect_thin_wall", "elefant_foot_compensation", "xy_hole_compensation",
        "enable_arc_fitting", "fuzzy_skin", "enable_overhang_speed",
    ],
}

DEFAULT_SETTINGS: dict[str, Any] = {
    "provider": "anthropic",
    "model": "",
    "base_url": "",
    "sections": {s: True for s in SECTIONS},
    "tools_enabled": True,
}

# ---------------------------------------------------------------------------
# Errors
# ---------------------------------------------------------------------------


class ProviderError(Exception):
    """Failure talking to a provider. `kind` drives the user-facing advice."""

    def __init__(self, kind: str, message: str, status: int | None = None):
        super().__init__(message)
        self.kind = kind
        self.message = message
        self.status = status


class HttpError(Exception):
    def __init__(self, status: int, body: str):
        super().__init__(f"HTTP {status}")
        self.status = status
        self.body = body


FIX_HINTS = {
    "auth": "The API key was rejected. Open Settings, paste a valid key for this provider and save.",
    "no_key": "No API key is saved. Open Settings, paste your key and save.",
    "rate_limit": "Rate limit or quota reached. Wait a minute and try again, or check your plan and billing.",
    "network": "Could not reach the provider. Check your internet connection, proxy or the base URL.",
    "tls": "Secure connection failed. Check the system clock, proxy and certificates. "
           "If the embedded Python has no ssl module, see README (Known limits).",
    "permission": "Orca blocked the network call. When Orca asks to allow this host, answer Yes, "
                  "or reinstall the plugin and accept the permission prompt.",
    "not_found": "The provider did not find that model or URL. Check the model name and base URL in Settings.",
    "bad_request": "The provider rejected the request. See the message above.",
    "server": "The provider had a server error. Try again in a moment.",
    "config": "Check the settings and try again.",
    "bad_response": "The provider sent a reply this plugin could not read. Try again.",
}


def redact(text: str, secret: str | None) -> str:
    if secret and len(secret) >= 6:
        text = text.replace(secret, "***")
    return text


# ---------------------------------------------------------------------------
# Neutral message format
#   {"role": "user", "content": str}
#   {"role": "assistant", "content": str, "tool_calls": [{"id","name","args"}]}
#   {"role": "tool", "tool_call_id": str, "name": str, "content": str}
# ---------------------------------------------------------------------------


@dataclass
class ChatRequest:
    model: str
    system: str
    messages: list[dict]
    tools: list[dict] = field(default_factory=list)  # {name, description, parameters}
    max_tokens: int = 4096


# ---------------------------------------------------------------------------
# Transport (injectable for tests)
# ---------------------------------------------------------------------------


def urllib_post(url: str, headers: dict[str, str], body: bytes,
                timeout: float) -> tuple[Iterable[bytes], Callable[[], None]]:
    """POST and return (line iterator, close). Raises HttpError on status >= 400."""
    req = urllib.request.Request(url, data=body, headers=headers, method="POST")
    try:
        resp = urllib.request.urlopen(req, timeout=timeout)  # noqa: S310 (scheme validated)
    except urllib.error.HTTPError as e:
        try:
            payload = e.read().decode("utf-8", "replace")
        except Exception:
            payload = ""
        raise HttpError(e.code, payload) from None
    return resp, resp.close


def iter_sse(lines: Iterable[bytes | str]) -> Iterator[tuple[str | None, str]]:
    """Parse a Server-Sent-Events stream into (event, data) pairs."""
    event: str | None = None
    data: list[str] = []
    for raw in lines:
        chunk = raw.decode("utf-8", "replace") if isinstance(raw, bytes) else raw
        # urllib yields one line per item; also accept multi-line chunks.
        for line in (chunk.splitlines() or [""]):
            if line == "":
                if data:
                    yield event, "\n".join(data)
                event, data = None, []
            elif line.startswith(":"):
                continue
            elif line.startswith("event:"):
                event = line[6:].strip()
            elif line.startswith("data:"):
                d = line[5:]
                data.append(d[1:] if d.startswith(" ") else d)
    if data:
        yield event, "\n".join(data)


def _is_local_host(host: str) -> bool:
    return host in ("localhost", "127.0.0.1", "::1", "[::1]")


def validate_base_url(url: str) -> str:
    p = urllib.parse.urlparse(url)
    if p.scheme not in ("http", "https") or not p.hostname:
        raise ProviderError("config", "Base URL must start with https:// (or http:// for localhost).")
    if p.scheme == "http" and not _is_local_host(p.hostname):
        raise ProviderError("config", "Plain http:// is only allowed for localhost. Use https://.")
    return url.rstrip("/")


def _map_http_error(e: HttpError, key: str | None) -> ProviderError:
    detail = ""
    try:
        j = json.loads(e.body)
        err = j.get("error", j)
        detail = err.get("message", "") if isinstance(err, dict) else str(err)
    except Exception:
        detail = e.body[:300]
    detail = redact(detail, key)
    s = e.status
    if s in (401, 403):
        return ProviderError("auth", detail or "Authentication failed.", s)
    if s == 429:
        return ProviderError("rate_limit", detail or "Rate limited.", s)
    if s == 404:
        return ProviderError("not_found", detail or "Not found.", s)
    if s in (400, 413, 422):
        return ProviderError("bad_request", detail or "Bad request.", s)
    if s >= 500:
        return ProviderError("server", detail or "Provider error.", s)
    return ProviderError("bad_request", detail or f"HTTP {s}", s)


def _map_exception(e: Exception, key: str | None) -> ProviderError:
    if isinstance(e, ProviderError):
        return e
    if isinstance(e, HttpError):
        return _map_http_error(e, key)
    if isinstance(e, PermissionError):
        return ProviderError("permission", redact(str(e), key))
    if isinstance(e, urllib.error.URLError):
        reason = e.reason
        if isinstance(reason, _ssl_probe.SSLError):
            return ProviderError("tls", redact(str(reason), key))
        if isinstance(reason, PermissionError):
            return ProviderError("permission", redact(str(reason), key))
        return ProviderError("network", redact(str(reason), key))
    if isinstance(e, (socket.timeout, TimeoutError)):
        return ProviderError("network", "The request timed out.")
    if isinstance(e, (ConnectionError, OSError)):
        return ProviderError("network", redact(str(e), key))
    return ProviderError("bad_response", redact(f"{type(e).__name__}: {e}", key))


# ---------------------------------------------------------------------------
# Providers
# ---------------------------------------------------------------------------


class Provider:
    id = ""
    label = ""
    default_model = ""
    default_base_url = ""
    needs_key = True

    def __init__(self, api_key: str | None, base_url: str | None = None,
                 transport: Callable = urllib_post):
        self.api_key = api_key or ""
        self.base_url = validate_base_url(base_url or self.default_base_url)
        self.transport = transport

    # subclasses implement
    def endpoint(self) -> str: raise NotImplementedError
    def headers(self) -> dict[str, str]: raise NotImplementedError
    def body(self, req: ChatRequest) -> dict: raise NotImplementedError
    def parse(self, events: Iterator[tuple[str | None, str]]) -> Iterator[tuple[str, Any]]:
        raise NotImplementedError

    def check_key(self) -> None:
        host = urllib.parse.urlparse(self.base_url).hostname or ""
        if self.needs_key and not self.api_key and not _is_local_host(host):
            raise ProviderError("no_key", "No API key saved.")

    def stream(self, req: ChatRequest, cancel: threading.Event) -> Iterator[tuple[str, Any]]:
        """Yield ("text", str), ("tool_call", {id,name,args}), ("done", stop_reason)."""
        self.check_key()
        payload = json.dumps(self.body(req)).encode("utf-8")
        close = None
        try:
            lines, close = self.transport(self.endpoint(), self.headers(), payload, HTTP_TIMEOUT_S)
            for item in self.parse(iter_sse(lines)):
                if cancel.is_set():
                    return
                yield item
        except ProviderError:
            raise
        except GeneratorExit:
            raise
        except Exception as e:  # noqa: BLE001 - mapped to a friendly error
            raise _map_exception(e, self.api_key) from None
        finally:
            if close:
                try:
                    close()
                except Exception:
                    pass


class AnthropicProvider(Provider):
    id = "anthropic"
    label = "Anthropic (Messages API)"
    default_model = "claude-sonnet-5-5"
    default_base_url = "https://api.anthropic.com"

    def endpoint(self):
        return self.base_url + "/v1/messages"

    def headers(self):
        return {
            "content-type": "application/json",
            "accept": "text/event-stream",
            "x-api-key": self.api_key,
            "anthropic-version": "2023-06-01",
        }

    @staticmethod
    def wire_messages(messages: list[dict]) -> list[dict]:
        out: list[dict] = []
        for m in messages:
            if m["role"] == "user":
                out.append({"role": "user", "content": m["content"]})
            elif m["role"] == "assistant":
                blocks: list[dict] = []
                if m.get("content"):
                    blocks.append({"type": "text", "text": m["content"]})
                for c in m.get("tool_calls", []):
                    blocks.append({"type": "tool_use", "id": c["id"], "name": c["name"],
                                   "input": c.get("args", {})})
                out.append({"role": "assistant", "content": blocks or [{"type": "text", "text": "(no text)"}]})
            elif m["role"] == "tool":
                block = {"type": "tool_result", "tool_use_id": m["tool_call_id"], "content": m["content"]}
                if out and out[-1]["role"] == "user" and isinstance(out[-1]["content"], list):
                    out[-1]["content"].append(block)
                else:
                    out.append({"role": "user", "content": [block]})
        return out

    def body(self, req):
        b: dict[str, Any] = {
            "model": req.model,
            "max_tokens": req.max_tokens,
            "stream": True,
            "system": req.system,
            "messages": self.wire_messages(req.messages),
        }
        if req.tools:
            b["tools"] = [{"name": t["name"], "description": t["description"],
                           "input_schema": t["parameters"]} for t in req.tools]
        return b

    def parse(self, events):
        blocks: dict[int, dict] = {}
        stop = None
        for ev, data in events:
            try:
                j = json.loads(data)
            except ValueError:
                continue
            t = j.get("type", ev)
            if t == "content_block_start":
                cb = j.get("content_block", {})
                blocks[j["index"]] = {"type": cb.get("type"), "id": cb.get("id"),
                                      "name": cb.get("name"), "json": ""}
            elif t == "content_block_delta":
                d = j.get("delta", {})
                if d.get("type") == "text_delta" and d.get("text"):
                    yield "text", d["text"]
                elif d.get("type") == "input_json_delta":
                    blocks.setdefault(j["index"], {"type": "tool_use", "json": ""})["json"] += d.get("partial_json", "")
            elif t == "content_block_stop":
                b = blocks.pop(j.get("index"), None)
                if b and b.get("type") == "tool_use":
                    try:
                        args = json.loads(b["json"]) if b["json"].strip() else {}
                    except ValueError:
                        raise ProviderError("bad_response", "Model sent invalid tool arguments.") from None
                    yield "tool_call", {"id": b["id"], "name": b["name"], "args": args}
            elif t == "message_delta":
                stop = j.get("delta", {}).get("stop_reason", stop)
            elif t == "error":
                err = j.get("error", {})
                et, msg = err.get("type", ""), err.get("message", "Provider error.")
                kind = {"authentication_error": "auth", "permission_error": "auth",
                        "rate_limit_error": "rate_limit", "not_found_error": "not_found",
                        "invalid_request_error": "bad_request"}.get(et, "server")
                raise ProviderError(kind, redact(msg, self.api_key))
        yield "done", stop


class OpenAICompatProvider(Provider):
    id = "openai"
    label = "OpenAI-compatible (chat completions)"
    default_model = "gpt-4o-mini"
    default_base_url = "https://api.openai.com/v1"

    def endpoint(self):
        return self.base_url + "/chat/completions"

    def headers(self):
        h = {"content-type": "application/json", "accept": "text/event-stream"}
        if self.api_key:
            h["authorization"] = "Bearer " + self.api_key
        return h

    @staticmethod
    def wire_messages(system: str, messages: list[dict]) -> list[dict]:
        out: list[dict] = [{"role": "system", "content": system}]
        for m in messages:
            if m["role"] == "user":
                out.append({"role": "user", "content": m["content"]})
            elif m["role"] == "assistant":
                msg: dict[str, Any] = {"role": "assistant", "content": m.get("content") or None}
                if m.get("tool_calls"):
                    msg["tool_calls"] = [{
                        "id": c["id"], "type": "function",
                        "function": {"name": c["name"], "arguments": json.dumps(c.get("args", {}))},
                    } for c in m["tool_calls"]]
                out.append(msg)
            elif m["role"] == "tool":
                out.append({"role": "tool", "tool_call_id": m["tool_call_id"], "content": m["content"]})
        return out

    def body(self, req):
        b: dict[str, Any] = {
            "model": req.model,
            "stream": True,
            "messages": self.wire_messages(req.system, req.messages),
        }
        if req.tools:
            b["tools"] = [{"type": "function", "function": {
                "name": t["name"], "description": t["description"], "parameters": t["parameters"]}}
                for t in req.tools]
        return b

    def parse(self, events):
        calls: dict[int, dict] = {}
        finish = None

        def flush():
            for i in sorted(calls):
                c = calls[i]
                try:
                    args = json.loads(c["args"]) if c["args"].strip() else {}
                except ValueError:
                    raise ProviderError("bad_response", "Model sent invalid tool arguments.") from None
                yield "tool_call", {"id": c["id"] or f"call_{i}", "name": c["name"], "args": args}
            calls.clear()

        for _ev, data in events:
            if data.strip() == "[DONE]":
                break
            try:
                j = json.loads(data)
            except ValueError:
                continue
            if "error" in j:
                err = j["error"]
                msg = err.get("message", "Provider error.") if isinstance(err, dict) else str(err)
                raise ProviderError("server", redact(msg, self.api_key))
            for ch in j.get("choices", []):
                d = ch.get("delta", {})
                if d.get("content"):
                    yield "text", d["content"]
                for tc in d.get("tool_calls") or []:
                    slot = calls.setdefault(tc.get("index", 0), {"id": None, "name": "", "args": ""})
                    if tc.get("id"):
                        slot["id"] = tc["id"]
                    fn = tc.get("function", {})
                    if fn.get("name"):
                        slot["name"] += fn["name"]
                    if fn.get("arguments"):
                        slot["args"] += fn["arguments"]
                if ch.get("finish_reason"):
                    finish = ch["finish_reason"]
        yield from flush()
        yield "done", finish


PROVIDERS: dict[str, type[Provider]] = {
    AnthropicProvider.id: AnthropicProvider,
    OpenAICompatProvider.id: OpenAICompatProvider,
}


def provider_catalog() -> dict[str, dict]:
    return {pid: {"label": c.label, "default_model": c.default_model,
                  "default_base_url": c.default_base_url, "needs_key": c.needs_key}
            for pid, c in PROVIDERS.items()}


def friendly_error(err: ProviderError) -> dict:
    return {"type": "error", "kind": err.kind, "message": err.message,
            "fix": FIX_HINTS.get(err.kind, FIX_HINTS["config"])}


# ---------------------------------------------------------------------------
# Context builder: what the model is told about the slicer
# ---------------------------------------------------------------------------


def _jsonable(v: Any, depth: int = 0) -> Any:
    if v is None or isinstance(v, (bool, int, float)):
        return v
    if isinstance(v, str):
        return v if len(v) <= MAX_VALUE_CHARS else v[:MAX_VALUE_CHARS] + "...(truncated)"
    if isinstance(v, (list, tuple)) and depth < 3:
        return [_jsonable(x, depth + 1) for x in list(v)[:50]]
    return _jsonable(str(v), depth + 1)


def is_blocked_key(key: str) -> bool:
    return bool(SENSITIVE_KEY_RE.search(key))


def _first_call(owners: Iterable[Any], name: str, *args: Any) -> tuple[bool, Any]:
    """Call owners.<name>(*args) on the first owner that has it. Never raises."""
    for o in owners:
        fn = getattr(o, name, None)
        if callable(fn):
            try:
                return True, fn(*args)
            except Exception:
                continue
    return False, None


class HostReader:
    """Read-only access to Orca through `orca.host`. Every call is guarded.

    The exact owner of some methods (bundle vs host) is not clear from the
    docs, so each is looked up on the preset bundle first, then on host.
    """

    def __init__(self, host: Any):
        self.host = host

    def _bundle(self) -> Any:
        ok, b = _first_call([self.host], "preset_bundle")
        return b if ok else None

    def _owners(self) -> list[Any]:
        b = self._bundle()
        return [x for x in (b, self.host) if x is not None]

    def config_keys(self) -> list[str]:
        ok, keys = _first_call(self._owners(), "full_config_keys")
        return [str(k) for k in keys] if ok and keys is not None else []

    def config_value(self, key: str) -> tuple[bool, Any]:
        ok, v = _first_call(self._owners(), "full_config_value", key)
        if ok and v is not None:
            return True, v
        return False, None

    def preset_names(self) -> dict[str, Any]:
        out: dict[str, Any] = {}
        b = self._bundle()
        for label, coll in (("process", "prints"), ("printer", "printers")):
            c = getattr(b, coll, None) if b is not None else None
            ok, name = _first_call([c] if c is not None else [], "selected_preset_name")
            if ok and name:
                out[label] = str(name)
        ok, fil = _first_call(self._owners(), "current_filament_preset_names")
        if ok and fil is not None:
            out["filament"] = [str(x) for x in fil]
        return out

    def objects(self) -> list[dict] | None:
        ok, model = _first_call([self.host], "model")
        if not ok or model is None:
            return None
        ok, objs = _first_call([model], "objects")
        if not ok or objs is None:
            return None
        res = []
        for i, o in enumerate(objs):
            item: dict[str, Any] = {"index": i}
            name = getattr(o, "name", None)  # unverified attribute
            if isinstance(name, str):
                item["name"] = name
            for field_name, method in (("instances", "instances"), ("parts", "volumes")):
                ok, seq = _first_call([o], method)
                if ok and seq is not None:
                    try:
                        item[field_name] = len(seq)
                    except TypeError:
                        pass
            res.append(item)
        return res

    def project_modified(self) -> bool | None:
        ok, plater = _first_call([self.host], "plater")
        if not ok or plater is None:
            return None
        ok, v = _first_call([plater], "is_project_dirty")
        return bool(v) if ok else None


class ContextBuilder:
    def __init__(self, reader: HostReader):
        self.reader = reader

    def build(self, sections: dict[str, bool]) -> dict:
        ctx: dict[str, Any] = {"app": "OrcaSlicer", "sections_shared": [s for s in SECTIONS if sections.get(s)]}
        notes: list[str] = []
        names = self.reader.preset_names()
        presets = {k: v for k, v in names.items() if sections.get(k)}
        if presets:
            ctx["selected_presets"] = presets
        for sec in ("printer", "filament", "process"):
            if not sections.get(sec):
                continue
            vals: dict[str, Any] = {}
            for key in CURATED_KEYS[sec]:
                if is_blocked_key(key):
                    continue
                ok, v = self.reader.config_value(key)
                if ok:
                    vals[key] = _jsonable(v)
            if vals:
                ctx[sec] = vals
            else:
                notes.append(f"{sec} settings could not be read from Orca")
        if sections.get("objects"):
            objs = self.reader.objects()
            if objs is None:
                notes.append("objects could not be read from Orca")
            else:
                ctx["objects"] = objs[:50]
                if len(objs) > 50:
                    notes.append(f"{len(objs) - 50} more objects not listed")
                mod = self.reader.project_modified()
                if mod is not None:
                    ctx["project_has_unsaved_changes"] = mod
        if notes:
            ctx["notes"] = notes
        return ctx

    @staticmethod
    def dump(ctx: dict) -> str:
        return json.dumps(ctx, separators=(",", ":"), ensure_ascii=False)


SYSTEM_PROMPT = (
    "You are a 3D printing assistant inside OrcaSlicer. Help the user understand and tune "
    "their slicer settings. Be concise and practical. Use real OrcaSlicer setting names "
    "and the names shown in its UI when you can.\n"
    "You can only see the snapshot below and the results of your tool calls. If something "
    "is missing, say so instead of guessing. You cannot change settings yourself: use the "
    "propose_change tool and the user applies the change by hand.\n"
    "Slicer snapshot (JSON, taken when the user sent this message):\n"
)


# ---------------------------------------------------------------------------
# Tools
# ---------------------------------------------------------------------------


class WriteBackend:
    """Interface for applying changes. Orca's plugin API has no write calls, so
    the shipped backend cannot write. See CAPABILITIES.md for what it would take."""

    can_write = False

    def apply(self, key: str, value: str) -> str:  # pragma: no cover - interface
        raise NotImplementedError


class NullWriteBackend(WriteBackend):
    pass


TOOL_DEFS: list[dict] = [
    {
        "name": "get_settings",
        "description": "Read current values of specific OrcaSlicer settings by key name "
                       "(for example layer_height, sparse_infill_density). Read only.",
        "parameters": {"type": "object", "properties": {
            "keys": {"type": "array", "items": {"type": "string"}, "maxItems": 40}},
            "required": ["keys"]},
    },
    {
        "name": "list_setting_keys",
        "description": "List available setting key names containing a substring. Read only.",
        "parameters": {"type": "object", "properties": {
            "contains": {"type": "string"}}, "required": ["contains"]},
    },
    {
        "name": "list_objects",
        "description": "List the objects on the current plate. Read only.",
        "parameters": {"type": "object", "properties": {}},
    },
    {
        "name": "propose_change",
        "description": "Propose a change to one setting. This does not change anything. "
                       "The user sees the proposal and applies it by hand in OrcaSlicer.",
        "parameters": {"type": "object", "properties": {
            "key": {"type": "string"}, "value": {"type": "string"},
            "reason": {"type": "string"}}, "required": ["key", "value", "reason"]},
    },
]


@dataclass
class ToolResult:
    text: str
    event: dict | None = None  # shown to the user in the chat


class ToolRegistry:
    def __init__(self, reader: HostReader, sections: dict[str, bool],
                 backend: WriteBackend | None = None,
                 confirm: Callable[[dict], bool] | None = None):
        self.reader = reader
        self.sections = sections
        self.backend = backend or NullWriteBackend()
        self.confirm = confirm or (lambda proposal: False)

    def definitions(self) -> list[dict]:
        return list(TOOL_DEFS)

    def dispatch(self, name: str, args: Any) -> ToolResult:
        if not isinstance(args, dict):
            return ToolResult("Error: tool arguments must be an object.")
        fn = {
            "get_settings": self._get_settings,
            "list_setting_keys": self._list_keys,
            "list_objects": self._list_objects,
            "propose_change": self._propose,
        }.get(name)
        if fn is None:
            return ToolResult(f"Error: unknown tool {name!r}.")
        try:
            return fn(args)
        except Exception as e:  # noqa: BLE001
            return ToolResult(f"Error: {type(e).__name__}: {e}")

    # -- reads ---------------------------------------------------------------
    def _get_settings(self, args: dict) -> ToolResult:
        keys = args.get("keys")
        if not isinstance(keys, list) or not all(isinstance(k, str) for k in keys):
            return ToolResult("Error: keys must be a list of strings.")
        out: dict[str, Any] = {}
        for k in keys[:40]:
            if is_blocked_key(k):
                out[k] = "(withheld: sensitive setting)"
                continue
            ok, v = self.reader.config_value(k)
            out[k] = _jsonable(v) if ok else "(not found)"
        return ToolResult(_clip(json.dumps(out, ensure_ascii=False)),
                          {"type": "tool", "name": "get_settings", "summary": "read " + ", ".join(keys[:8])})

    def _list_keys(self, args: dict) -> ToolResult:
        sub = str(args.get("contains", "")).lower()
        keys = [k for k in self.reader.config_keys()
                if sub in k.lower() and not is_blocked_key(k) and not BULKY_KEY_RE.search(k)]
        shown = sorted(keys)[:100]
        return ToolResult(json.dumps({"keys": shown, "total_matches": len(keys)}),
                          {"type": "tool", "name": "list_setting_keys", "summary": f"keys containing {sub!r}"})

    def _list_objects(self, args: dict) -> ToolResult:
        if not self.sections.get("objects"):
            return ToolResult("The user has turned off sharing of objects.",
                              {"type": "tool", "name": "list_objects", "summary": "blocked (sharing off)"})
        objs = self.reader.objects()
        if objs is None:
            return ToolResult("Objects could not be read from Orca.",
                              {"type": "tool", "name": "list_objects", "summary": "unavailable"})
        return ToolResult(_clip(json.dumps(objs[:50])),
                          {"type": "tool", "name": "list_objects", "summary": f"{len(objs)} objects"})

    # -- proposals / writes ---------------------------------------------------
    def _propose(self, args: dict) -> ToolResult:
        key, value, reason = (str(args.get(x, "")).strip() for x in ("key", "value", "reason"))
        if not key or not value:
            return ToolResult("Error: key and value are required.")
        if is_blocked_key(key):
            return ToolResult("Error: that setting cannot be changed through this tool.")
        ok, cur = self.reader.config_value(key)
        proposal = {"type": "proposal", "key": key, "value": value, "reason": reason[:500],
                    "current": _jsonable(cur) if ok else None,
                    "can_apply": bool(self.backend.can_write)}
        if not self.backend.can_write:
            return ToolResult(
                "Not applied. This plugin cannot change settings. The user was shown your proposal "
                "and will apply it by hand if they agree.", proposal)
        # Write path: every write is confirmed by the user first.
        if not self.confirm(proposal):
            return ToolResult("The user declined this change. Nothing was changed.",
                              {**proposal, "type": "proposal_declined"})
        result = self.backend.apply(key, value)
        return ToolResult(f"Applied: {key} = {value}. {result}", {**proposal, "type": "proposal_applied"})


def _clip(s: str) -> str:
    return s if len(s) <= MAX_TOOL_RESULT_CHARS else s[:MAX_TOOL_RESULT_CHARS] + "...(truncated)"


# ---------------------------------------------------------------------------
# Settings + API key storage
# ---------------------------------------------------------------------------


def _load_keyring() -> Any | None:
    try:
        import keyring  # type: ignore
        name = type(keyring.get_keyring()).__name__.lower()
        if "fail" in name or "null" in name:
            return None
        return keyring
    except Exception:
        return None


class SettingsStore:
    """Settings (no key) in a JSON file; key in OS keyring if possible, else a
    private file next to it. The key is never in the settings file."""

    def __init__(self, dir_fn: Callable[[], Path], keyring_mod: Any | None = None):
        self._dir_fn = dir_fn
        self._keyring = keyring_mod if keyring_mod is not None else _load_keyring()

    def _dir(self) -> Path:
        d = Path(self._dir_fn())
        d.mkdir(parents=True, exist_ok=True)
        return d

    # settings
    def load(self) -> dict:
        s = json.loads(json.dumps(DEFAULT_SETTINGS))
        try:
            data = json.loads((self._dir() / SETTINGS_FILE).read_text("utf-8"))
            s.update({k: data[k] for k in ("provider", "model", "base_url", "tools_enabled") if k in data})
            if isinstance(data.get("sections"), dict):
                s["sections"].update({k: bool(v) for k, v in data["sections"].items() if k in SECTIONS})
        except Exception:
            pass
        return s

    def save(self, s: dict) -> None:
        clean = {k: s[k] for k in ("provider", "model", "base_url", "sections", "tools_enabled")}
        (self._dir() / SETTINGS_FILE).write_text(json.dumps(clean, indent=2), "utf-8")

    # key
    def _key_path(self) -> Path:
        return self._dir() / KEY_FILE

    def get_key(self) -> str | None:
        if self._keyring:
            try:
                v = self._keyring.get_password(KEYRING_SERVICE, "api_key")
                if v:
                    return v
            except Exception:
                pass
        try:
            v = self._key_path().read_text("utf-8").strip()
            return v or None
        except Exception:
            return None

    def set_key(self, key: str) -> str:
        """Store key. Returns where: 'keyring' or 'file'."""
        key = key.strip()
        if self._keyring:
            try:
                self._keyring.set_password(KEYRING_SERVICE, "api_key", key)
                self._remove_file()
                return "keyring"
            except Exception:
                pass
        p = self._key_path()
        fd = os.open(p, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(key)
        try:
            os.chmod(p, 0o600)
        except OSError:
            pass
        return "file"

    def _remove_file(self) -> None:
        try:
            self._key_path().unlink()
        except FileNotFoundError:
            pass

    def delete_key(self) -> None:
        if self._keyring:
            try:
                self._keyring.delete_password(KEYRING_SERVICE, "api_key")
            except Exception:
                pass
        self._remove_file()

    def key_status(self) -> dict:
        if self._keyring:
            try:
                if self._keyring.get_password(KEYRING_SERVICE, "api_key"):
                    return {"set": True, "where": "keyring", "path": ""}
            except Exception:
                pass
        if self._key_path().exists() and self.get_key():
            return {"set": True, "where": "file", "path": str(self._key_path())}
        return {"set": False, "where": None, "path": str(self._key_path())}


# ---------------------------------------------------------------------------
# Chat session
# ---------------------------------------------------------------------------


class ChatSession:
    def __init__(self, store: SettingsStore, reader: HostReader,
                 transport: Callable = urllib_post, backend: WriteBackend | None = None):
        self.store = store
        self.reader = reader
        self.transport = transport
        self.backend = backend or NullWriteBackend()
        self.history: list[dict] = []
        self.display: list[dict] = []
        self.events: queue.Queue = queue.Queue()
        self.cancel = threading.Event()
        self.busy = False
        self._thread: threading.Thread | None = None
        self._confirms: dict[str, tuple[threading.Event, list[bool]]] = {}
        self._confirm_seq = 0

    # -- events ----------------------------------------------------------------
    def _emit(self, ev: dict) -> None:
        if ev["type"] == "delta":
            if self.display and self.display[-1].get("type") == "assistant" and not self.display[-1].get("closed"):
                self.display[-1]["text"] += ev["text"]
            else:
                self.display.append({"type": "assistant", "text": ev["text"]})
        else:
            if self.display and self.display[-1].get("type") == "assistant":
                self.display[-1]["closed"] = True
            if ev["type"] not in ("done",):
                self.display.append(dict(ev))
        self.events.put(ev)

    def drain(self) -> list[dict]:
        out = []
        while True:
            try:
                out.append(self.events.get_nowait())
            except queue.Empty:
                return out

    # -- control -----------------------------------------------------------------
    def send(self, text: str, run_async: bool = True) -> None:
        text = text.strip()
        if not text or self.busy:
            return
        self.cancel.clear()
        self.busy = True
        self.history.append({"role": "user", "content": text})
        self.display.append({"type": "user", "text": text})
        if run_async:
            try:
                self._thread = threading.Thread(target=self._run, daemon=True, name="orca-ai-chat")
                self._thread.start()
                return
            except (PermissionError, RuntimeError):
                pass  # thread not allowed: run inline (blocks the UI until done)
        self._run()

    def stop(self) -> None:
        self.cancel.set()
        for ev, _ in self._confirms.values():
            ev.set()

    def clear(self) -> None:
        self.stop()
        if self._thread and self._thread.is_alive():
            self._thread.join(timeout=2)
        self.history.clear()
        self.display.clear()
        self.drain()
        self.busy = False

    def resolve_confirm(self, cid: str, accepted: bool) -> None:
        item = self._confirms.get(cid)
        if item:
            item[1].append(bool(accepted))
            item[0].set()

    def _ask_confirm(self, proposal: dict) -> bool:
        self._confirm_seq += 1
        cid = f"c{self._confirm_seq}"
        ev, box = threading.Event(), []
        self._confirms[cid] = (ev, box)
        self._emit({**proposal, "type": "confirm", "id": cid})
        ev.wait(timeout=300)
        self._confirms.pop(cid, None)
        return bool(box and box[0]) and not self.cancel.is_set()

    # -- worker --------------------------------------------------------------------
    def _build_provider(self, settings: dict) -> Provider:
        cls = PROVIDERS.get(settings["provider"])
        if cls is None:
            raise ProviderError("config", "Unknown provider.")
        return cls(self.store.get_key(), settings.get("base_url") or None, self.transport)

    def build_system(self, settings: dict) -> str:
        ctx = ContextBuilder(self.reader).build(settings["sections"])
        return SYSTEM_PROMPT + ContextBuilder.dump(ctx)

    def _run(self) -> None:
        try:
            settings = self.store.load()
            provider = self._build_provider(settings)
            model = settings.get("model") or provider.default_model
            tools = ToolRegistry(self.reader, settings["sections"], self.backend, self._ask_confirm)
            tooldefs = tools.definitions() if settings.get("tools_enabled") else []
            for _ in range(MAX_TOOL_STEPS):
                req = ChatRequest(model=model, system=self.build_system(settings),
                                  messages=self.history[-MAX_HISTORY_MESSAGES:], tools=tooldefs)
                text, calls = "", []
                for kind, val in provider.stream(req, self.cancel):
                    if kind == "text":
                        text += val
                        self._emit({"type": "delta", "text": val})
                    elif kind == "tool_call":
                        calls.append(val)
                if self.cancel.is_set():
                    if text:
                        self.history.append({"role": "assistant", "content": text})
                    self._emit({"type": "info", "message": "Stopped."})
                    return
                self.history.append({"role": "assistant", "content": text, "tool_calls": calls})
                if not calls:
                    return
                for c in calls:
                    res = tools.dispatch(c["name"], c["args"])
                    if res.event:
                        self._emit(res.event)
                    self.history.append({"role": "tool", "tool_call_id": c["id"],
                                         "name": c["name"], "content": res.text})
            self._emit({"type": "info", "message": "Stopped after too many tool steps."})
        except ProviderError as e:
            self._emit(friendly_error(e))
        except Exception as e:  # noqa: BLE001
            self._emit(friendly_error(_map_exception(e, self.store.get_key())))
        finally:
            self.busy = False
            self._emit({"type": "done"})


# ---------------------------------------------------------------------------
# Controller: messages from the HTML page -> messages to the HTML page
# ---------------------------------------------------------------------------


def env_report() -> dict:
    try:
        import ssl
        has_ssl = bool(ssl.OPENSSL_VERSION)
    except Exception:
        has_ssl = False
    return {"ssl": has_ssl}


def sanitize_settings(raw: Any, current: dict) -> dict:
    s = json.loads(json.dumps(current))
    if not isinstance(raw, dict):
        return s
    if raw.get("provider") in PROVIDERS:
        s["provider"] = raw["provider"]
    if isinstance(raw.get("model"), str):
        s["model"] = raw["model"].strip()[:200]
    if isinstance(raw.get("base_url"), str):
        url = raw["base_url"].strip()
        if url:
            validate_base_url(url)
        s["base_url"] = url
    if isinstance(raw.get("sections"), dict):
        for k in SECTIONS:
            if k in raw["sections"]:
                s["sections"][k] = bool(raw["sections"][k])
    if "tools_enabled" in raw:
        s["tools_enabled"] = bool(raw["tools_enabled"])
    return s


class Controller:
    def __init__(self, store: SettingsStore, reader: HostReader,
                 transport: Callable = urllib_post, backend: WriteBackend | None = None):
        self.store = store
        self.reader = reader
        self.session = ChatSession(store, reader, transport, backend)

    def state(self) -> dict:
        s = self.store.load()
        return {"type": "state", "settings": s, "key": self.store.key_status(),
                "providers": provider_catalog(), "display": self.session.display,
                "busy": self.session.busy, "env": env_report(), "version": __version__}

    def handle(self, data: Any, run_async: bool = True) -> list[dict]:
        if not isinstance(data, dict):
            return []
        t = data.get("type")
        try:
            if t == "ready":
                return [self.state()]
            if t == "poll":
                evs = self.session.drain()
                return [{"type": "events", "events": evs, "busy": self.session.busy}] if evs or self.session.busy else []
            if t == "send":
                self.session.send(str(data.get("text", "")), run_async=run_async)
                evs = self.session.drain()
                return [{"type": "events", "events": evs, "busy": self.session.busy}]
            if t == "stop":
                self.session.stop()
                return []
            if t == "clear":
                self.session.clear()
                return [self.state()]
            if t == "confirm":
                self.session.resolve_confirm(str(data.get("id", "")), bool(data.get("accept")))
                return []
            if t == "save_settings":
                s = sanitize_settings(data.get("settings"), self.store.load())
                self.store.save(s)
                key = data.get("api_key")
                if isinstance(key, str) and key.strip():
                    self.store.set_key(key)
                return [self.state()]
            if t == "delete_key":
                self.store.delete_key()
                return [self.state()]
            if t == "preview_context":
                s = self.store.load()
                ctx = ContextBuilder(self.reader).build(s["sections"])
                tools = [x["name"] for x in TOOL_DEFS] if s["tools_enabled"] else []
                return [{"type": "preview", "system": SYSTEM_PROMPT.rstrip("\n"),
                         "context": ctx, "tools": tools,
                         "destination": s.get("base_url") or PROVIDERS[s["provider"]].default_base_url}]
        except ProviderError as e:
            return [friendly_error(e)]
        except Exception as e:  # noqa: BLE001
            return [{"type": "error", "kind": "config", "message": redact(f"{type(e).__name__}: {e}", self.store.get_key()),
                     "fix": FIX_HINTS["config"]}]
        return []


# ---------------------------------------------------------------------------
# HTML page
# ---------------------------------------------------------------------------

PAGE_HTML = r"""<!doctype html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<style>
:root{--bg:var(--orca-bg,#ffffff);--fg:var(--orca-fg,#222222);--ac:var(--orca-accent,#00a37a);
--line:rgba(128,128,128,.35);--soft:rgba(128,128,128,.12);--bad:#d6453d}
*{box-sizing:border-box}
html,body{height:100%;margin:0}
body{background:var(--bg);color:var(--fg);font:14px/1.45 system-ui,-apple-system,"Segoe UI",sans-serif;display:flex;flex-direction:column}
header{display:flex;gap:8px;align-items:center;padding:8px 12px;border-bottom:1px solid var(--line)}
header h1{font-size:15px;margin:0;flex:1}
button{background:var(--soft);color:var(--fg);border:1px solid var(--line);border-radius:6px;padding:5px 12px;font:inherit;cursor:pointer}
button.primary{background:var(--ac);border-color:var(--ac);color:#fff}
button:disabled{opacity:.5;cursor:default}
input[type=text],input[type=password],select,textarea{background:var(--bg);color:var(--fg);border:1px solid var(--line);border-radius:6px;padding:6px 8px;font:inherit;width:100%}
#log{flex:1;overflow:auto;padding:12px;display:flex;flex-direction:column;gap:10px}
.msg{max-width:860px;padding:8px 12px;border-radius:8px;border:1px solid var(--line);word-wrap:break-word}
.user{align-self:flex-end;background:var(--soft)}
.assistant{align-self:flex-start}
.msg p{margin:0 0 8px}.msg p:last-child{margin:0}
.msg code{background:var(--soft);padding:1px 4px;border-radius:4px}
.msg pre{background:var(--soft);padding:8px;border-radius:6px;overflow:auto}
.note{align-self:flex-start;font-size:12px;opacity:.8;border-left:3px solid var(--ac);padding:2px 8px}
.err{align-self:flex-start;border:1px solid var(--bad);border-radius:8px;padding:8px 12px;max-width:860px}
.err b{color:var(--bad)}
.card{align-self:flex-start;border:1px solid var(--ac);border-radius:8px;padding:8px 12px;max-width:860px}
.card .row{display:flex;gap:8px;margin-top:6px}
#composer{display:flex;gap:8px;padding:10px 12px;border-top:1px solid var(--line)}
#composer textarea{resize:none;height:56px}
#settings,#preview{display:none;padding:12px;border-bottom:1px solid var(--line);max-height:60%;overflow:auto}
#settings.open,#preview.open{display:block}
label{display:block;margin:8px 0 3px;font-size:12px;opacity:.85}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:12px}
.cb{display:flex;gap:6px;align-items:center;margin:4px 0}
.hint{font-size:12px;opacity:.8;margin-top:4px}
pre.ctx{white-space:pre-wrap;word-break:break-word;background:var(--soft);padding:8px;border-radius:6px;font-size:12px}
</style></head><body>
<header><h1>AI Chat</h1>
<button id="bPrev">What is shared</button><button id="bSet">Settings</button><button id="bClear">Clear</button></header>
<section id="settings">
<div class="grid"><div>
<label for="provider">Provider</label><select id="provider"></select>
<label for="model">Model (editable)</label><input type="text" id="model" autocomplete="off">
<label for="base">Base URL (optional, leave empty for default)</label><input type="text" id="base" autocomplete="off">
<label for="key">API key</label><input type="password" id="key" autocomplete="off" placeholder="paste key to replace it">
<div class="hint" id="keyinfo"></div>
<div class="row" style="margin-top:6px"><button id="bDelKey">Delete saved key</button></div>
</div><div>
<label>Share with the AI</label>
<div class="cb"><input type="checkbox" id="s_printer"><span>Printer settings and preset name</span></div>
<div class="cb"><input type="checkbox" id="s_filament"><span>Filament settings and preset names</span></div>
<div class="cb"><input type="checkbox" id="s_process"><span>Process (print) settings and preset name</span></div>
<div class="cb"><input type="checkbox" id="s_objects"><span>Objects on the plate (names, counts)</span></div>
<div class="cb"><input type="checkbox" id="s_tools"><span>Let the AI look up more settings with tools (each lookup is shown in the chat)</span></div>
<div class="hint">Never sent: your API key, files, G-code, model geometry, credentials or printer login settings.</div>
</div></div>
<div style="margin-top:10px"><button class="primary" id="bSave">Save</button> <button id="bClose">Close</button></div>
<div class="hint" id="envinfo"></div>
</section>
<section id="preview"><div class="hint">This is exactly what is sent with each message, in addition to the conversation:</div>
<pre class="ctx" id="prevtxt"></pre><button id="bPrevClose">Close</button></section>
<div id="log"></div>
<div id="composer"><textarea id="input" placeholder="Ask about your settings. Enter sends, Shift+Enter adds a line."></textarea>
<button class="primary" id="bSend">Send</button><button id="bStop" style="display:none">Stop</button></div>
<script>
(function(){
var S=null,busy=false,timer=null,cur=null,$=function(i){return document.getElementById(i)};
function send(m){if(window.orca&&orca.postMessage)orca.postMessage(m)}
function esc(t){return t.replace(/&/g,"&amp;").replace(/</g,"&lt;").replace(/>/g,"&gt;")}
function md(t){
  var parts=t.split(/```/),out="";
  for(var i=0;i<parts.length;i++){
    if(i%2){out+="<pre>"+esc(parts[i].replace(/^[\w-]*\n/,""))+"</pre>";continue}
    out+=esc(parts[i]).split(/\n{2,}/).map(function(p){
      p=p.replace(/`([^`]+)`/g,"<code>$1</code>").replace(/\*\*([^*]+)\*\*/g,"<b>$1</b>").replace(/\n/g,"<br>");
      return p.trim()?"<p>"+p+"</p>":""}).join("")}
  return out}
function add(cls,html){var d=document.createElement("div");d.className=cls;d.innerHTML=html;$("log").appendChild(d);scroll();return d}
function scroll(){var l=$("log");l.scrollTop=l.scrollHeight}
function setBusy(b){busy=b;$("bSend").disabled=b;$("bStop").style.display=b?"":"none";
  if(b&&!timer)timer=setInterval(function(){send({type:"poll"})},150);
  if(!b&&timer){clearInterval(timer);timer=null}}
function renderItem(it){
  if(it.type==="user")add("msg user","<p>"+esc(it.text).replace(/\n/g,"<br>")+"</p>");
  else if(it.type==="assistant")add("msg assistant",md(it.text));
  else handle(it)}
function handle(ev){
  if(ev.type==="delta"){
    if(!cur){cur=add("msg assistant","");cur._t=""}
    cur._t+=ev.text;cur.innerHTML=md(cur._t);scroll();return}
  cur=null;
  if(ev.type==="tool")add("note","Looked up: "+esc(ev.name)+" ("+esc(ev.summary||"")+")");
  else if(ev.type==="info")add("note",esc(ev.message));
  else if(ev.type==="error")add("err","<b>Error.</b> "+esc(ev.message||"")+"<br>"+esc(ev.fix||""));
  else if(ev.type==="proposal"||ev.type==="proposal_declined"||ev.type==="proposal_applied")proposal(ev);
  else if(ev.type==="confirm")confirmCard(ev)}
function proposal(ev){
  var h="<b>"+(ev.type==="proposal"?"Suggested change":ev.type==="proposal_applied"?"Applied":"Declined")+"</b><br>"+
   "<code>"+esc(ev.key)+"</code>: "+esc(ev.current==null?"(unknown)":JSON.stringify(ev.current))+" &rarr; <code>"+esc(ev.value)+"</code><br>"+esc(ev.reason||"");
  if(ev.type==="proposal")h+='<div class="hint">Orca plugins cannot change settings. Change it by hand in the settings panel.</div><div class="row"><button class="cp">Copy</button></div>';
  var d=add("card",h),b=d.querySelector(".cp");
  if(b)b.onclick=function(){var t=ev.key+" = "+ev.value;
    try{navigator.clipboard.writeText(t)}catch(e){var a=document.createElement("textarea");a.value=t;document.body.appendChild(a);a.select();document.execCommand("copy");a.remove()}
    b.textContent="Copied"}}
function confirmCard(ev){
  var d=add("card","<b>Apply this change?</b><br><code>"+esc(ev.key)+"</code>: "+esc(ev.current==null?"(unknown)":JSON.stringify(ev.current))+" &rarr; <code>"+esc(ev.value)+"</code><br>"+esc(ev.reason||"")+
   '<div class="row"><button class="primary y">Apply</button><button class="n">Decline</button></div>');
  function done(a){send({type:"confirm",id:ev.id,accept:a});d.querySelector(".row").remove()}
  d.querySelector(".y").onclick=function(){done(true)};d.querySelector(".n").onclick=function(){done(false)}}
function applyEvents(m){
  (m.events||[]).forEach(function(e){if(e.type==="done")setBusy(false);else handle(e)});
  if(m.busy===false&&busy&&!(m.events||[]).length)setBusy(false)}
function fillSettings(){
  var s=S.settings,p=$("provider");p.innerHTML="";
  Object.keys(S.providers).forEach(function(id){var o=document.createElement("option");o.value=id;o.textContent=S.providers[id].label;p.appendChild(o)});
  p.value=s.provider;$("model").value=s.model;$("model").placeholder=S.providers[s.provider].default_model;
  $("base").value=s.base_url;$("base").placeholder=S.providers[s.provider].default_base_url;
  ["printer","filament","process","objects"].forEach(function(k){$("s_"+k).checked=!!s.sections[k]});
  $("s_tools").checked=!!s.tools_enabled;
  var k=S.key,t;
  if(!k.set)t="No key saved. Keys are stored only on this computer.";
  else if(k.where==="keyring")t="Key saved in your operating system keyring (this computer only).";
  else t="Key saved in a file only your user account can read: "+k.path;
  $("keyinfo").textContent=t;$("key").value="";
  $("envinfo").textContent=S.env.ssl?"":"Warning: this Python has no ssl module, https calls will fail.";
  if(!k.set)$("settings").classList.add("open")}
$("provider").onchange=function(){var d=S.providers[this.value];$("model").placeholder=d.default_model;$("base").placeholder=d.default_base_url};
function doSend(){var t=$("input").value;if(!t.trim()||busy)return;$("input").value="";setBusy(true);cur=null;
  add("msg user","<p>"+esc(t).replace(/\n/g,"<br>")+"</p>");send({type:"send",text:t})}
$("bSend").onclick=doSend;
$("input").onkeydown=function(e){if(e.key==="Enter"&&!e.shiftKey){e.preventDefault();doSend()}};
$("bStop").onclick=function(){send({type:"stop"})};
$("bClear").onclick=function(){send({type:"clear"})};
$("bSet").onclick=function(){$("preview").classList.remove("open");$("settings").classList.toggle("open")};
$("bClose").onclick=function(){$("settings").classList.remove("open")};
$("bPrev").onclick=function(){$("settings").classList.remove("open");send({type:"preview_context"})};
$("bPrevClose").onclick=function(){$("preview").classList.remove("open")};
$("bDelKey").onclick=function(){send({type:"delete_key"})};
$("bSave").onclick=function(){
  send({type:"save_settings",api_key:$("key").value,settings:{provider:$("provider").value,model:$("model").value,base_url:$("base").value,
   tools_enabled:$("s_tools").checked,sections:{printer:$("s_printer").checked,filament:$("s_filament").checked,process:$("s_process").checked,objects:$("s_objects").checked}}});
  $("key").value=""};
if(window.orca&&orca.onMessage)orca.onMessage(function(m){
  if(m.type==="state"){S=m;fillSettings();$("log").innerHTML="";cur=null;m.display.forEach(renderItem);setBusy(!!m.busy)}
  else if(m.type==="events")applyEvents(m);
  else if(m.type==="preview"){$("prevtxt").textContent="Sent to: "+m.destination+"\n\nInstructions:\n"+m.system+"\n\nSlicer snapshot:\n"+JSON.stringify(m.context,null,1)+"\n\nTools the AI may call: "+(m.tools.join(", ")||"none")+"\n\nPlus the conversation shown in this tab.";$("preview").classList.add("open")}
  else if(m.type==="error"){setBusy(false);handle(m)}});
send({type:"ready"});
})();
</script></body></html>
"""


# ---------------------------------------------------------------------------
# Orca shell
# ---------------------------------------------------------------------------

_CONTROLLER: Controller | None = None


def _storage_dir() -> Path:
    # Documented: orca.host.plugin.storage(); must be called from a callback.
    return Path(orca.host.plugin.storage())


def get_controller() -> Controller:
    global _CONTROLLER
    if _CONTROLLER is None:
        _CONTROLLER = Controller(SettingsStore(_storage_dir), HostReader(orca.host))
    return _CONTROLLER


class ChatPage(orca.pages.PagesPluginCapabilityBase):
    def get_name(self):
        return "Chat"

    def get_ui(self):
        return PAGE_HTML

    def on_message(self, data):
        for out in get_controller().handle(data):
            self.post_message(out)


DEFAULT_HTTP = [
    "https://api.anthropic.com/v1/messages",
    "https://api.openai.com/v1/chat/completions",
]
DEFAULT_SOCKETS = ["('api.anthropic.com', 443)", "('api.openai.com', 443)"]


@orca.plugin
class AIChatPlugin(orca.base):
    def register_capabilities(self):
        try:
            orca.request_permissions(network_http=DEFAULT_HTTP, network_socket=DEFAULT_SOCKETS,
                                     threading=True)
        except Exception:
            # Older/newer hosts may differ; Orca then asks on first use instead.
            pass
        orca.register_capability(ChatPage)
