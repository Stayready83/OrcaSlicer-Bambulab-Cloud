"""Loads orca_ai_chat.py against a mocked `orca` module. No real Orca involved."""
import importlib.util
import sys
import types
from pathlib import Path

import pytest

PLUGIN = Path(__file__).resolve().parent.parent / "orca_ai_chat.py"


class FakePreset:
    def __init__(self, values):
        self.values = values


class FakeCollection:
    def __init__(self, name):
        self.name = name

    def selected_preset_name(self):
        return self.name


class FakeBundle:
    def __init__(self, config):
        self.config = config
        self.prints = FakeCollection("0.20mm Standard @Test")
        self.printers = FakeCollection("Test Printer 0.4 nozzle")
        self.filaments = FakeCollection("Test PLA")

    def full_config_keys(self):
        return list(self.config)

    def full_config_value(self, key):
        return self.config.get(key)

    def current_filament_preset_names(self):
        return ["Test PLA"]


class FakeObj:
    def __init__(self, name, n_inst=1, n_vol=1):
        self.name = name
        self._i, self._v = n_inst, n_vol

    def instances(self):
        return [object()] * self._i

    def volumes(self):
        return [object()] * self._v


class FakeHost:
    def __init__(self, config=None, objects=None, dirty=False, storage=None):
        self._bundle = FakeBundle(config or {})
        self._objects = objects if objects is not None else []
        self._dirty = dirty
        self.plugin = types.SimpleNamespace(storage=lambda: storage)

    def preset_bundle(self):
        return self._bundle

    def model(self):
        return types.SimpleNamespace(objects=lambda: self._objects)

    def plater(self):
        return types.SimpleNamespace(is_project_dirty=lambda: self._dirty)


SAMPLE_CONFIG = {
    "layer_height": "0.2", "sparse_infill_density": "15%", "wall_loops": 3,
    "nozzle_diameter": [0.4], "filament_type": ["PLA"], "nozzle_temperature": [220],
    "printhost_apikey": "SHOULD-NEVER-LEAK", "printhost_password": "pw", "print_host": "10.0.0.2",
    "machine_start_gcode": "G28\n" * 200, "enable_support": 0,
}


def make_fake_orca():
    m = types.ModuleType("orca")
    m.calls = {"permissions": [], "capabilities": []}
    m.plugin = lambda cls: cls
    m.base = type("base", (), {})
    m.pages = types.SimpleNamespace(PagesPluginCapabilityBase=type(
        "PagesPluginCapabilityBase", (), {"post_message": lambda self, d: self.__dict__.setdefault("sent", []).append(d)}))
    m.request_permissions = lambda **kw: m.calls["permissions"].append(kw)
    m.register_capability = lambda c: m.calls["capabilities"].append(c)
    m.host = FakeHost()
    return m


@pytest.fixture
def plugin(monkeypatch):
    fake = make_fake_orca()
    monkeypatch.setitem(sys.modules, "orca", fake)
    spec = importlib.util.spec_from_file_location("orca_ai_chat_under_test", PLUGIN)
    mod = importlib.util.module_from_spec(spec)
    monkeypatch.setitem(sys.modules, spec.name, mod)
    spec.loader.exec_module(mod)
    mod._fake_orca = fake
    return mod


@pytest.fixture
def host(tmp_path):
    return FakeHost(SAMPLE_CONFIG, [FakeObj("cube.stl", 2, 1), FakeObj("benchy", 1, 3)], dirty=True, storage=tmp_path)
