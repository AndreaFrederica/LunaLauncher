# SPDX-License-Identifier: GPL-3.0-only
"""Import a native MMC zip, probe real JVMs, edit a component and restart Luna."""
import argparse
import json
from pathlib import Path
import tempfile
import zipfile

from api_sidecar_smoke import Sidecar


def legacy_meta(root):
    # Offline Prism v1 mirror with no net.minecraft.java catalog and no pack extension.
    meta = root / "meta/net.minecraft"
    meta.mkdir(parents=True)
    package = {"uid": "net.minecraft", "name": "Minecraft"}
    (meta.parent / "index.json").write_text(json.dumps({"formatVersion": 1, "packages": [package]}))
    versions = []
    cases = [("1.12.2", {}, [8]), ("1.17.1", {"compatibleJavaMajors": [16, 17]}, [16, 17]),
             ("1.20.1", {"javaVersion": {"majorVersion": 17, "component": "java-runtime-gamma"}}, [17])]
    for version, fields, _ in cases:
        record = {"version": version, "type": "release", "releaseTime": "2023-06-12T00:00:00Z", "requires": []}
        versions.append(record)
        (meta / f"{version}.json").write_text(json.dumps({"formatVersion": 1, **package, **record, **fields,
                                                       "mainClass": "net.minecraft.client.main.Main"}))
        folder = root / "instances" / version
        folder.mkdir(parents=True)
        (folder / "instance.cfg").write_text(f"[General]\nInstanceType=OneSix\nname={version}\n")
        (folder / "mmc-pack.json").write_text(json.dumps({"formatVersion": 1, "components": [
            {"uid": "net.minecraft", "version": version, "important": True}]}))
    (meta / "index.json").write_text(json.dumps({"formatVersion": 1, **package, "versions": versions}))
    return cases


def main(args):
    rules = {"recommended": 25, "compatible": [21, 25], "futureKey": True}
    component = {"uid": "net.minecraft", "version": "1.12.2", "important": True}
    with tempfile.TemporaryDirectory(prefix="luna-mmc-java-") as tmp:
        root = Path(tmp)
        legacy = legacy_meta(root)
        (root / "lunalauncher.cfg").write_text("[General]\nLanguage=en_US\nLocalServiceCache=false\n", encoding="utf-8")
        archive = root / "JavaPack.zip"
        with zipfile.ZipFile(archive, "w") as pack:
            pack.writestr("instance.cfg", "[General]\nInstanceType=OneSix\nname=JavaPack\n")
            pack.writestr("mmc-pack.json", json.dumps({"formatVersion": 1, "components": [component], "java": rules}))
            pack.writestr("patches/net.minecraft.json", json.dumps({
                **component, "formatVersion": 1, "name": "Minecraft", "compatibleJavaMajors": [8],
                "compatibleJavaName": "jre-legacy", "mainClass": "net.minecraft.client.main.Main"}))
            pack.writestr("minecraft/config/marker.txt", "fixture")
        for first in (True, False):
            api = Sidecar(args.exe.resolve(), root)
            try:
                api.call("initialize")
                for version, _, expected in legacy:
                    result = api.ok("java.diagnose", instance=version, scope="instance", path=str(args.java[0].resolve()))
                    assert result["compatibleMajors"] == expected and "recommendedMajor" not in result, result
                    print("legacy", version, result["compatibleMajors"])
                if first:
                    api.ok("instance-store.add", id="fixture", name="fixture", path=str(root / "packs"),
                           format="prism", enabled=True, writable=True)
                    imported = api.ok("instance.import", source=str(archive), name="JavaPack", targetStoreId="fixture",
                                      copyTemplateDir=False, downloadGameFiles=False)
                    manifest = Path(imported["root"]) / "mmc-pack.json"
                    instance = imported["reference"]
                paths = {}
                for path in args.java:
                    probe = api.ok("java.diagnose", instance=instance, scope="instance", path=str(path.resolve()))
                    assert probe["usable"] and probe.get("recommendedMajor") == 25, probe
                    paths[probe["major"]] = str(path.resolve())
                    assert probe["compatibleMajors"] == [25, 21], probe
                    assert probe["compatible"] == (probe["major"] in (21, 25) and probe["memoryCompatible"]), probe
                    print("import" if first else "restart", probe["major"], probe["compatible"])
                if first:
                    if args.repair:
                        api.ok("java.select", instance=instance, scope="instance", path=paths[17])
                        repaired = api.ok("java.repair", instance=instance, scope="instance")
                        assert repaired["changed"] and repaired["major"] == 25, repaired
                        print("repair", repaired["major"])
                    api.ok("instance.component.add-empty", instance=instance, component="example.test", name="Test")
                    api.ok("instance.components.reload", instance=instance)
                saved = json.loads(manifest.read_text(encoding="utf-8"))
                assert saved["java"] == rules and any(c["uid"] == "example.test" for c in saved["components"]), saved
            finally:
                api.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True, type=Path)
    parser.add_argument("--java", required=True, nargs="+", type=Path)
    parser.add_argument("--repair", action="store_true", help="Requires Java 17 in --java and locally discoverable Java 25")
    main(parser.parse_args())
