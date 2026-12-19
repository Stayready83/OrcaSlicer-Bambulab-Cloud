import json
import threading
import urllib.error

import pytest

SSE = lambda *evs: [("".join(f"event: {e}\n" if e else "") + "data: " + json.dumps(d) + "\n\n").encode() for e, d in evs]


def fake_transport(lines, seen=None):
    def t(url, headers, body, timeout):
        if seen is not None:
            seen.update(url=url, headers=headers, body=json.loads(body))
        return iter(lines), (lambda: None)
    return t


def raising(exc):
    def t(*a, **k):
        raise exc
    return t


def run(provider, req=None, cancel=None):
    req = req or provider_mod.ChatRequest(model="m", system="s", messages=[{"role": "user", "content": "hi"}])
    return list(provider.stream(req, cancel or threading.Event()))


@pytest.fixture(autouse=True)
def _mod(plugin):
    global provider_mod
    provider_mod = plugin


def test_anthropic_text_and_tool(plugin):
    lines = SSE(
        ("message_start", {"type": "message_start"}),
        ("content_block_start", {"type": "content_block_start", "index": 0, "content_block": {"type": "text"}}),
        ("content_block_delta", {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": "Hel"}}),
        ("content_block_delta", {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": "lo"}}),
        ("content_block_stop", {"type": "content_block_stop", "index": 0}),
        ("content_block_start", {"type": "content_block_start", "index": 1, "content_block": {"type": "tool_use", "id": "tu1", "name": "get_settings"}}),
        ("content_block_delta", {"type": "content_block_delta", "index": 1, "delta": {"type": "input_json_delta", "partial_json": "{\"keys\": [\"lay"}}),
        ("content_block_delta", {"type": "content_block_delta", "index": 1, "delta": {"type": "input_json_delta", "partial_json": "er_height\"]}"}}),
        ("content_block_stop", {"type": "content_block_stop", "index": 1}),
        ("message_delta", {"type": "message_delta", "delta": {"stop_reason": "tool_use"}}),
    )
    seen = {}
    p = plugin.AnthropicProvider("sk-ant-123456", transport=fake_transport(lines, seen))
    out = run(p)
    assert [o for o in out if o[0] == "text"] == [("text", "Hel"), ("text", "lo")]
    assert ("tool_call", {"id": "tu1", "name": "get_settings", "args": {"keys": ["layer_height"]}}) in out
    assert out[-1] == ("done", "tool_use")
    assert seen["url"] == "https://api.anthropic.com/v1/messages"
    assert seen["headers"]["x-api-key"] == "sk-ant-123456"
    assert seen["headers"]["anthropic-version"] == "2023-06-01"
    assert seen["body"]["stream"] is True and seen["body"]["max_tokens"] > 0


def test_anthropic_wire_messages_group_tool_results(plugin):
    msgs = [
        {"role": "user", "content": "q"},
        {"role": "assistant", "content": "ok", "tool_calls": [{"id": "a", "name": "x", "args": {}}, {"id": "b", "name": "y", "args": {"k": 1}}]},
        {"role": "tool", "tool_call_id": "a", "name": "x", "content": "ra"},
        {"role": "tool", "tool_call_id": "b", "name": "y", "content": "rb"},
    ]
    w = plugin.AnthropicProvider.wire_messages(msgs)
    assert len(w) == 3
    assert [b["type"] for b in w[1]["content"]] == ["text", "tool_use", "tool_use"]
    assert [b["tool_use_id"] for b in w[2]["content"]] == ["a", "b"]


def test_anthropic_stream_error_event(plugin):
    lines = SSE(("error", {"type": "error", "error": {"type": "overloaded_error", "message": "busy"}}))
    with pytest.raises(plugin.ProviderError) as e:
        run(plugin.AnthropicProvider("k" * 10, transport=fake_transport(lines)))
    assert e.value.kind == "server"


def test_openai_text_and_tool_calls(plugin):
    lines = [b"data: " + json.dumps(d).encode() + b"\n\n" for d in [
        {"choices": [{"delta": {"content": "Hi"}}]},
        {"choices": [{"delta": {"tool_calls": [{"index": 0, "id": "c1", "function": {"name": "list_objects", "arguments": ""}}]}}]},
        {"choices": [{"delta": {"tool_calls": [{"index": 0, "function": {"arguments": "{}"}}]}}]},
        {"choices": [{"delta": {}, "finish_reason": "tool_calls"}]},
    ]] + [b"data: [DONE]\n\n"]
    seen = {}
    p = plugin.OpenAICompatProvider("sk-xyz-123456", transport=fake_transport(lines, seen))
    out = run(p)
    assert ("text", "Hi") in out
    assert ("tool_call", {"id": "c1", "name": "list_objects", "args": {}}) in out
    assert out[-1] == ("done", "tool_calls")
    assert seen["url"] == "https://api.openai.com/v1/chat/completions"
    assert seen["headers"]["authorization"] == "Bearer sk-xyz-123456"
    assert seen["body"]["messages"][0]["role"] == "system"


def test_openai_wire_tool_roundtrip(plugin):
    msgs = [{"role": "assistant", "content": "", "tool_calls": [{"id": "c", "name": "n", "args": {"a": 1}}]},
            {"role": "tool", "tool_call_id": "c", "name": "n", "content": "r"}]
    w = plugin.OpenAICompatProvider.wire_messages("S", msgs)
    assert w[1]["content"] is None
    assert json.loads(w[1]["tool_calls"][0]["function"]["arguments"]) == {"a": 1}
    assert w[2] == {"role": "tool", "tool_call_id": "c", "content": "r"}


@pytest.mark.parametrize("status,kind", [(401, "auth"), (403, "auth"), (429, "rate_limit"),
                                          (404, "not_found"), (400, "bad_request"), (503, "server")])
def test_http_status_mapping(plugin, status, kind):
    body = json.dumps({"error": {"message": "msg sk-ant-123456 here"}})
    p = plugin.AnthropicProvider("sk-ant-123456", transport=raising(plugin.HttpError(status, body)))
    with pytest.raises(plugin.ProviderError) as e:
        run(p)
    assert e.value.kind == kind
    assert "sk-ant-123456" not in e.value.message  # key is redacted
    assert plugin.FIX_HINTS[kind]


def test_network_and_permission_mapping(plugin):
    p = plugin.AnthropicProvider("k" * 10, transport=raising(urllib.error.URLError("getaddrinfo failed")))
    with pytest.raises(plugin.ProviderError) as e:
        run(p)
    assert e.value.kind == "network"
    p = plugin.AnthropicProvider("k" * 10, transport=raising(PermissionError("denied")))
    with pytest.raises(plugin.ProviderError) as e:
        run(p)
    assert e.value.kind == "permission"


def test_missing_key(plugin):
    with pytest.raises(plugin.ProviderError) as e:
        run(plugin.AnthropicProvider("", transport=fake_transport([])))
    assert e.value.kind == "no_key"


def test_local_openai_endpoint_without_key_allowed(plugin):
    p = plugin.OpenAICompatProvider("", "http://localhost:11434/v1", transport=fake_transport([b"data: [DONE]\n\n"]))
    assert run(p)[-1][0] == "done"


@pytest.mark.parametrize("url", ["http://example.com/v1", "ftp://x", "not a url", "file:///etc/passwd"])
def test_base_url_rejected(plugin, url):
    with pytest.raises(plugin.ProviderError):
        plugin.OpenAICompatProvider("k" * 10, url)


def test_cancel_stops_stream(plugin):
    lines = SSE(("content_block_delta", {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": "x"}}))
    c = threading.Event()
    c.set()
    assert run(plugin.AnthropicProvider("k" * 10, transport=fake_transport(lines)), cancel=c) == []


def test_iter_sse_handles_comments_and_crlf(plugin):
    raw = [b": ping\r\n", b"event: a\r\n", b"data: 1\r\n", b"\r\n", b"data: 2", b""]
    assert list(plugin.iter_sse(raw)) == [("a", "1"), (None, "2")]
