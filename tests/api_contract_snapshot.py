# SPDX-License-Identifier: MPL-2.0
"""Record an isolated API/MCP contract with --record, or compare to it."""
import argparse
import hashlib
import json
from pathlib import Path
import tempfile

from api_sidecar_smoke import Sidecar


def capture(exe):
    with tempfile.TemporaryDirectory(prefix="luna-api-contract-") as temp:
        profile = Path(temp)
        for name in ("PrismLauncher", "PolyMC", "multimc"):
            (profile / f"{name}_nomigrate.txt").touch()
        client = Sidecar(exe.resolve(), profile)
        try:
            catalog = client.call("launcher/catalog")["operations"]
            if catalog != client.ok("api.describe"):
                raise AssertionError("launcher/catalog disagrees with api.describe")
            tools = client.call("tools/list")["tools"]
            for items in (catalog, tools):
                if not items or len({item["name"] for item in items}) != len(catalog) or len(items) != len(catalog):
                    raise AssertionError("Empty, duplicate or missing registrations")
            return {"operations": catalog, "tools": sorted(tools, key=lambda item: item["name"])}
        finally:
            client.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("--record", action="store_true")
    args = parser.parse_args()
    result = capture(args.exe)
    data = json.dumps(result, sort_keys=True, ensure_ascii=False, indent=2).encode()
    if args.record:
        with args.snapshot.open("xb") as output:
            output.write(data)
    else:
        before = json.loads(args.snapshot.read_bytes())
        if result != before:
            for group, items in result.items():
                expected = {item["name"]: item for item in before[group]}
                actual = {item["name"]: item for item in items}
                for name in sorted(expected.keys() | actual.keys()):
                    if expected.get(name) != actual.get(name):
                        print(group, name, expected.get(name), actual.get(name))
            raise AssertionError("API contract changed")
    print(len(result["operations"]), len(result["tools"]), hashlib.sha256(data).hexdigest())


if __name__ == "__main__":
    main()
