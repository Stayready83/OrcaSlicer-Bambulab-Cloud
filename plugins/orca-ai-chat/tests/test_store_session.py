import json
import os
import stat
import sys
import threading

import pytest


class FakeKeyring:
    def __init__(self): self.d = {}
    def set_password(self, s, u, p): self.d[(s, u)] = p
    def get_password(self, s, u): return self.d.get((s, u))
    def delete_password(self, s, u): self.d.pop((s, u), None)


def test_key_file_private_and_not_in_settings(plugin, tmp_path):
    st = plugin.SettingsStore(lambda: tmp_path, keyring_mod=False)
    st._keyring = None
    assert st.set_key("sk-test-abcdef") == "file"
    p = tmp_path / plugin.KEY_FILE
    if sys.platform != "win32":
        assert stat.S_IMODE(os.stat(p).st_mode) == 0o600
    st.save({**st.load(), "model": "m"})
    assert "sk-test-abcdef" not in (tmp_path / plugin.SETTINGS_FILE).read_text()
    assert st.get_key() == "sk-test-abcdef"
    assert st.key_status() == {"set": True, "where": "file", "path": str(p)}
    st.delete_key()
    assert st.get_key() is None and not p.exists()


def test_keyring_preferred(plugin, tmp_path):
    kr = FakeKeyring()
    st = plugin.SettingsStore(lambda: tmp_path, keyring_mod=kr)
    assert st.set_key(" sk-kr-123456 ") == "keyring"
    assert st.get_key() == "sk-kr-123456" and not (tmp_path / plugin.KEY_FILE).exists()
    assert st.key_status()["where"] == "keyring"
    st.delete_key()
    assert st.get_key() is None


def test_settings_roundtrip_and_defaults(plugin, tmp_path):
    st = plugin.SettingsStore(lambda: tmp_path, keyring_mod=None)
    st._keyring = None
    s = st.load()
    assert s["provider"] == "anthropic" and all(s["sections"].values())
    s["sections"]["objects"] = False
    st.save(s)
    assert st.load()["sections"]["objects"] is False


def test_sanitize_settings(plugin):
    cur = json.loads(json.dumps(plugin.DEFAULT_SETTINGS))
    s = plugin.sanitize_settings({"provider": "evil", "model": "m" * 500, "sections": {"printer": False, "zzz": True},
                                  "tools_enabled": 0}, cur)
    assert s["provider"] == "anthropic" and len(s["model"]) == 200
    assert s["sections"]["printer"] is False and "zzz" not in s["sections"] and s["tools_enabled"] is False
    with pytest.raises(plugin.ProviderError):
        plugin.sanitize_settings({"base_url": "http://evil.example"}, cur)


# ---- session ------------------------------------------------------------------

def sse_text(text):
    return [("event: content_block_delta\ndata: " + json.dumps(
        {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": text}}) + "\n\n").encode()]


def sse_tool(id_, name, args):
    ev = lambda t, d: ("event: %s\ndata: %s\n\n" % (t, json.dumps(d))).encode()
    return [ev("content_block_start", {"type": "content_block_start", "index": 0, "content_block": {"type": "tool_use", "id": id_, "name": name}}),
            ev("content_block_delta", {"type": "content_block_delta", "index": 0, "delta": {"type": "input_json_delta", "partial_json": json.dumps(args)}}),
            ev("content_block_stop", {"type": "content_block_stop", "index": 0}),
            ev("message_delta", {"type": "message_delta", "delta": {"stop_reason": "tool_use"}})]


def make_controller(plugin, host, tmp_path, responses, bodies=None):
    it = iter(responses)

    def transport(url, headers, body, timeout):
        if bodies is not None:
            bodies.append(json.loads(body))
        r = next(it)
        if isinstance(r, Exception):
            raise r
        return iter(r), (lambda: None)

    st = plugin.SettingsStore(lambda: tmp_path, keyring_mod=None)
    st._keyring = None
    st.set_key("sk-ant-session-key")
    return plugin.Controller(st, plugin.HostReader(host), transport)


def test_full_turn_with_tool_roundtrip(plugin, host, tmp_path):
    bodies = []
    c = make_controller(plugin, host, tmp_path, [sse_tool("t1", "get_settings", {"keys": ["layer_height"]}),
                                                 sse_text("Layer height is 0.2")], bodies)
    out = c.handle({"type": "send", "text": "what is my layer height?"}, run_async=False)
    evs = out[0]["events"]
    types = [e["type"] for e in evs]
    assert types == ["tool", "delta", "done"]
    assert len(bodies) == 2
    # snapshot is in the system prompt, key is not anywhere in the body
    assert "layer_height" in bodies[0]["system"]
    assert all("sk-ant-session-key" not in json.dumps(b) for b in bodies)
    # second request carries the tool result
    last = bodies[1]["messages"][-1]
    assert last["content"][0]["type"] == "tool_result" and "0.2" in last["content"][0]["content"]
    assert c.session.busy is False
    assert [d["type"] for d in c.session.display] == ["user", "tool", "assistant"]


def test_disabled_sections_not_sent(plugin, host, tmp_path):
    bodies = []
    c = make_controller(plugin, host, tmp_path, [sse_text("ok")], bodies)
    c.handle({"type": "save_settings", "settings": {"sections": {"objects": False, "printer": False, "filament": False}}})
    c.handle({"type": "send", "text": "hi"}, run_async=False)
    sysmsg = bodies[0]["system"]
    assert "cube.stl" not in sysmsg and "nozzle_diameter" not in sysmsg and "layer_height" in sysmsg


def test_tools_toggle_off_sends_no_tools(plugin, host, tmp_path):
    bodies = []
    c = make_controller(plugin, host, tmp_path, [sse_text("ok")], bodies)
    c.handle({"type": "save_settings", "settings": {"tools_enabled": False}})
    c.handle({"type": "send", "text": "hi"}, run_async=False)
    assert "tools" not in bodies[0]


def test_error_surfaces_with_fix(plugin, host, tmp_path):
    c = make_controller(plugin, host, tmp_path, [plugin.HttpError(401, '{"error":{"message":"invalid x-api-key"}}')])
    evs = c.handle({"type": "send", "text": "hi"}, run_async=False)[0]["events"]
    err = next(e for e in evs if e["type"] == "error")
    assert err["kind"] == "auth" and "Settings" in err["fix"]
    assert c.session.busy is False


def test_no_key_error(plugin, host, tmp_path):
    c = make_controller(plugin, host, tmp_path, [])
    c.handle({"type": "delete_key"})
    evs = c.handle({"type": "send", "text": "hi"}, run_async=False)[0]["events"]
    assert next(e for e in evs if e["type"] == "error")["kind"] == "no_key"


def test_tool_loop_is_bounded(plugin, host, tmp_path):
    c = make_controller(plugin, host, tmp_path, [sse_tool("t", "list_objects", {})] * 10)
    evs = c.handle({"type": "send", "text": "loop"}, run_async=False)[0]["events"]
    assert any(e["type"] == "info" and "too many" in e["message"] for e in evs)


def test_async_send_and_poll(plugin, host, tmp_path):
    c = make_controller(plugin, host, tmp_path, [sse_text("hello")])
    c.handle({"type": "send", "text": "hi"})
    c.session._thread.join(5)
    evs = c.handle({"type": "poll"})[0]["events"]
    assert [e["type"] for e in evs][-1] == "done"


def test_clear_resets(plugin, host, tmp_path):
    c = make_controller(plugin, host, tmp_path, [sse_text("hello")])
    c.handle({"type": "send", "text": "hi"}, run_async=False)
    st = c.handle({"type": "clear"})[0]
    assert st["type"] == "state" and st["display"] == [] and c.session.history == []


def test_state_never_contains_key(plugin, host, tmp_path):
    c = make_controller(plugin, host, tmp_path, [])
    assert "sk-ant-session-key" not in json.dumps(c.handle({"type": "ready"}))


def test_preview_lists_exactly_what_is_sent(plugin, host, tmp_path):
    c = make_controller(plugin, host, tmp_path, [])
    p = c.handle({"type": "preview_context"})[0]
    assert p["type"] == "preview" and "layer_height" in p["context"]["process"]
    assert p["destination"] == "https://api.anthropic.com" and "propose_change" in p["tools"]
    assert "sk-ant-session-key" not in json.dumps(p)


def test_write_confirmation_flow_in_session(plugin, host, tmp_path):
    class B(plugin.WriteBackend):
        can_write = True
        applied = []
        def apply(self, k, v): self.applied.append((k, v)); return "ok"
    b = B()
    it = iter([sse_tool("p1", "propose_change", {"key": "layer_height", "value": "0.1", "reason": "r"}), sse_text("done")])
    st = plugin.SettingsStore(lambda: tmp_path, keyring_mod=None); st._keyring = None; st.set_key("sk-ant-session-key")
    c = plugin.Controller(st, plugin.HostReader(host), lambda *a: (iter(next(it)), lambda: None), backend=b)
    c.handle({"type": "send", "text": "go"})
    for _ in range(100):
        evs = c.session.drain()
        conf = [e for e in evs if e["type"] == "confirm"]
        if conf:
            break
        threading.Event().wait(0.02)
    assert conf and b.applied == []          # nothing applied before the user answers
    c.handle({"type": "confirm", "id": conf[0]["id"], "accept": False})
    c.session._thread.join(5)
    assert b.applied == []                    # declined -> still nothing
