import json, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).parents[1] / "tools"))
from cf_mr_resolver import Resolver

class Response:
    status = 200
    headers = {}
    def __init__(self, value): self.value = value
    def __enter__(self): return self
    def __exit__(self, *args): pass
    def read(self, *args): return json.dumps(self.value).encode()

def opener_factory(responses):
    def opener(request, timeout):
        key = request.full_url.split("/v1/")[-1] if "/v1/" in request.full_url else request.full_url.split("/v2/")[-1].split("?")[0]
        return Response(responses[key])
    return opener

def test_match():
    responses = {
        "mods/42/files/7": {"data": {"downloadUrl": "https://cf/a.jar", "fileName": "a.jar", "fileLength": 123, "hashes": [{"algo": 1, "value": "abc123"}]}},
        "version_file/abc123": {"files": [{"url": "https://cdn.mr/a.jar", "filename": "a.jar", "size": 123, "hashes": {"sha1": "abc123"}}]},
    }
    result = Resolver(api_key="x", opener=opener_factory(responses)).resolve(42, 7)
    assert result.status == "matched" and result.modrinth_url.endswith("a.jar")

def test_size_mismatch():
    responses = {
        "mods/42/files/7": {"data": {"fileLength": 123, "hashes": [{"algo": 1, "value": "abc123"}]}},
        "version_file/abc123": {"files": [{"url": "https://cdn.mr/a.jar", "size": 124, "hashes": {"sha1": "abc123"}}]},
    }
    result = Resolver(api_key="x", opener=opener_factory(responses)).resolve(42, 7)
    assert result.status == "unresolved"

def test_no_key():
    assert Resolver(api_key="", opener=lambda *a, **k: None).resolve(42, 7).status == "unresolved"

if __name__ == "__main__":
    test_match(); test_size_mismatch(); test_no_key(); print("PASS: CF SHA-1 to Modrinth resolver")
