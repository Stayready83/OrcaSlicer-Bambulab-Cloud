import re


def test_registers_capability_and_permissions(plugin):
    inst = plugin.AIChatPlugin()
    inst.register_capabilities()
    o = plugin._fake_orca
    assert o.calls["capabilities"] == [plugin.ChatPage]
    perm = o.calls["permissions"][0]
    assert perm["threading"] is True and "https://api.anthropic.com/v1/messages" in perm["network_http"]


def test_page_basics(plugin):
    page = plugin.ChatPage()
    assert page.get_name() == "Chat"
    html = page.get_ui()
    assert "orca.postMessage" in html and "orca.onMessage" in html and "--orca-bg" in html
    assert 'type="password"' in html and "Stop" in html
    # no external resources (works offline, nothing leaks)
    assert not re.search(r'(src|href)=["\']https?://', html)


def test_on_message_posts_replies(plugin, host, tmp_path, monkeypatch):
    plugin._fake_orca.host = host
    monkeypatch.setattr(plugin, "_CONTROLLER", None)
    monkeypatch.setattr(plugin.orca, "host", host, raising=False)
    page = plugin.ChatPage()
    page.on_message({"type": "ready"})
    assert page.sent[0]["type"] == "state" and "providers" in page.sent[0]
    page.on_message("garbage")  # must not raise


def test_metadata_block_present():
    from conftest import PLUGIN
    head = PLUGIN.read_text().split("\n", 12)
    assert head[0] == "# /// script" and any("[tool.orcaslicer.plugin]" in l for l in head)
