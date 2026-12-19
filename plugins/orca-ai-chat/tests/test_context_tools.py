import json


def reader(plugin, host):
    return plugin.HostReader(host)


def test_context_all_sections(plugin, host):
    ctx = plugin.ContextBuilder(reader(plugin, host)).build({s: True for s in plugin.SECTIONS})
    assert ctx["process"]["layer_height"] == "0.2"
    assert ctx["printer"]["nozzle_diameter"] == [0.4]
    assert ctx["filament"]["filament_type"] == ["PLA"]
    assert ctx["selected_presets"]["process"] == "0.20mm Standard @Test"
    assert ctx["objects"] == [{"index": 0, "name": "cube.stl", "instances": 2, "parts": 1},
                              {"index": 1, "name": "benchy", "instances": 1, "parts": 3}]
    assert ctx["project_has_unsaved_changes"] is True


def test_sections_can_be_turned_off(plugin, host):
    ctx = plugin.ContextBuilder(reader(plugin, host)).build(
        {"printer": False, "filament": False, "process": True, "objects": False})
    assert "printer" not in ctx and "filament" not in ctx and "objects" not in ctx
    assert ctx["sections_shared"] == ["process"]
    assert "printer" not in ctx.get("selected_presets", {})
    assert "cube.stl" not in json.dumps(ctx)


def test_nothing_shared_when_all_off(plugin, host):
    ctx = plugin.ContextBuilder(reader(plugin, host)).build({s: False for s in plugin.SECTIONS})
    assert set(ctx) == {"app", "sections_shared"} and ctx["sections_shared"] == []


def test_secrets_never_in_context(plugin, host):
    ctx = plugin.ContextBuilder(reader(plugin, host)).build({s: True for s in plugin.SECTIONS})
    blob = json.dumps(ctx)
    assert "SHOULD-NEVER-LEAK" not in blob and "printhost" not in blob and "10.0.0.2" not in blob


def test_missing_api_degrades_with_notes(plugin):
    class Broken:
        def preset_bundle(self): raise RuntimeError("nope")
        def model(self): raise RuntimeError("nope")
    ctx = plugin.ContextBuilder(plugin.HostReader(Broken())).build({s: True for s in plugin.SECTIONS})
    assert any("could not be read" in n for n in ctx["notes"])


def test_long_values_truncated(plugin):
    assert len(plugin._jsonable("x" * 5000)) < 400


def test_blocked_keys(plugin):
    for k in ["printhost_apikey", "printhost_password", "access_code", "cloud_token", "user", "ssh_key"]:
        assert plugin.is_blocked_key(k), k
    for k in ["layer_height", "sparse_infill_density", "nozzle_temperature"]:
        assert not plugin.is_blocked_key(k), k


def tools(plugin, host, sections=None, backend=None, confirm=None):
    return plugin.ToolRegistry(plugin.HostReader(host), sections or {s: True for s in plugin.SECTIONS}, backend, confirm)


def test_get_settings(plugin, host):
    r = tools(plugin, host).dispatch("get_settings", {"keys": ["layer_height", "nope", "printhost_apikey"]})
    d = json.loads(r.text)
    assert d["layer_height"] == "0.2" and d["nope"] == "(not found)"
    assert "SHOULD-NEVER-LEAK" not in r.text and "withheld" in d["printhost_apikey"]
    assert r.event["type"] == "tool"


def test_get_settings_bad_args(plugin, host):
    assert tools(plugin, host).dispatch("get_settings", {"keys": "layer_height"}).text.startswith("Error")
    assert tools(plugin, host).dispatch("get_settings", ["x"]).text.startswith("Error")


def test_list_setting_keys_hides_sensitive_and_bulky(plugin, host):
    d = json.loads(tools(plugin, host).dispatch("list_setting_keys", {"contains": "_"}).text)
    assert "layer_height" in d["keys"]
    assert "printhost_apikey" not in d["keys"] and "machine_start_gcode" not in d["keys"]


def test_list_objects_respects_toggle(plugin, host):
    off = tools(plugin, host, {"objects": False}).dispatch("list_objects", {})
    assert "cube.stl" not in off.text
    on = tools(plugin, host).dispatch("list_objects", {})
    assert "cube.stl" in on.text


def test_unknown_tool(plugin, host):
    assert "unknown tool" in tools(plugin, host).dispatch("rm_rf", {}).text


def test_propose_change_does_not_write(plugin, host):
    r = tools(plugin, host).dispatch("propose_change", {"key": "layer_height", "value": "0.16", "reason": "finer"})
    assert r.event["type"] == "proposal" and r.event["current"] == "0.2" and r.event["can_apply"] is False
    assert "Not applied" in r.text


def test_propose_sensitive_refused(plugin, host):
    assert tools(plugin, host).dispatch("propose_change", {"key": "printhost_apikey", "value": "x", "reason": "r"}).text.startswith("Error")


class Backend:
    can_write = True
    def __init__(self): self.applied = []
    def apply(self, k, v): self.applied.append((k, v)); return "ok"


def test_write_requires_confirmation_accept(plugin, host):
    b, asked = Backend(), []
    r = tools(plugin, host, backend=b, confirm=lambda p: asked.append(p) or True).dispatch(
        "propose_change", {"key": "layer_height", "value": "0.16", "reason": "r"})
    assert asked and b.applied == [("layer_height", "0.16")] and r.event["type"] == "proposal_applied"


def test_write_declined_changes_nothing(plugin, host):
    b = Backend()
    r = tools(plugin, host, backend=b, confirm=lambda p: False).dispatch(
        "propose_change", {"key": "layer_height", "value": "0.16", "reason": "r"})
    assert b.applied == [] and r.event["type"] == "proposal_declined"
