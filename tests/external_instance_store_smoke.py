# SPDX-License-Identifier: GPL-3.0-only
"""Acceptance test against an installed launcher copied outside the build tree."""
import argparse
import json
import os
from unittest.mock import patch
import tempfile
import time
import unittest
from contextlib import closing
from pathlib import Path

from api_sidecar_smoke import Sidecar


class ExternalInstanceStoreSmoke(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="luna-external-store-")
        cls.root = Path(cls.tmp.name)
        cls.prism_a = cls.root / "Prism A"
        cls.prism_b = cls.root / "Prism B"
        cls.vanilla = cls.root / "HMCL-PCL"
        for path in (cls.prism_a, cls.prism_b, cls.vanilla):
            path.mkdir(parents=True)

        # PCL/HMCL-compatible shared-layout fixture.
        version = cls.vanilla / "versions" / "1.20.1"
        version.mkdir(parents=True)
        (version / "1.20.1.json").write_text(
            json.dumps({"id": "1.20.1", "type": "release"}), encoding="utf-8"
        )
        # A vanilla import must have either a client download URL or the
        # locally installed client artifact that HMCL/PCL would normally keep
        # beside the version metadata.
        (version / "1.20.1.jar").write_bytes(b"client")
        (cls.vanilla / "PCL.ini").write_text("fixture", encoding="utf-8")
        (cls.vanilla / "mods").mkdir()
        (cls.vanilla / "mods" / "common.jar").write_bytes(b"mod")
        (cls.vanilla / "config").mkdir()
        (cls.vanilla / "config" / "example.cfg").write_text("a=1\n", encoding="utf-8")

        cls.client = cls.root / "sync-client"
        cls.server = cls.root / "sync-server"
        (cls.client / "mods").mkdir(parents=True)
        (cls.server / "mods").mkdir(parents=True)
        (cls.client / "config").mkdir()
        (cls.server / "config").mkdir()
        (cls.client / "config" / "common.cfg").write_text("a=1\nb=1\n", encoding="utf-8")
        (cls.server / "config" / "common.cfg").write_text("a=1\nb=1\n", encoding="utf-8")

        # Register real models before exercising transfer; avoid watcher timing.
        for name in ("Transfer Me", "Move Me"):
            source = cls.prism_a / name
            source.mkdir()
            (source / "instance.cfg").write_text(f"[General]\nInstanceType=OneSix\nname={name}\n", encoding="utf-8")
            (source / "mmc-pack.json").write_text('{"formatVersion":1,"components":[]}', encoding="utf-8")

        cls.sidecar = Sidecar(ARGS.exe, cls.root / "launcher-data")
        for sid, name, path, fmt, default in (
            ("prism-a", "Prism A", cls.prism_a, "prism", True),
            ("prism-b", "Prism B", cls.prism_b, "prism", False),
            ("hmcl-pcl", "HMCL/PCL", cls.vanilla, "vanilla-compatible", False),
        ):
            cls.sidecar.ok("instance-store.add", id=sid, name=name, path=str(path), format=fmt,
                           enabled=True, writable=True, defaultForNewInstances=default)

    @classmethod
    def tearDownClass(cls):
        try:
            cls.sidecar.close()
        finally:
            cls.tmp.cleanup()

    def test_store_registration_and_vanilla_scan(self):
        s = self.sidecar
        s.ok("instance-store.add", id="prism-a", name="Prism A", path=str(self.prism_a),
             format="prism", enabled=True, writable=True, defaultForNewInstances=True)
        s.ok("instance-store.add", id="prism-b", name="Prism B", path=str(self.prism_b),
             format="prism", enabled=True, writable=True)
        s.ok("instance-store.add", id="hmcl-pcl", name="HMCL/PCL", path=str(self.vanilla),
             format="vanilla-compatible", enabled=True, writable=True)
        stores = s.ok("instance-store.list")["stores"]
        self.assertTrue({"prism-a", "prism-b", "hmcl-pcl"}.issubset({x["id"] for x in stores}))
        instances = s.ok("vanilla-instance.list", storeId="hmcl-pcl")["instances"]
        self.assertEqual(len(instances), 1)
        self.assertEqual(instances[0]["dialect"], "pcl")
        self.assertFalse(instances[0]["isolated"])

    def test_vanilla_listing_is_lazy_and_tracks_directory_changes(self):
        base = self.root / "lazy-vanilla"
        profile = base / "profile"
        profile.mkdir(parents=True)
        store = base / "store"
        shared = store / ".minecraft"
        version = shared / "versions" / "1.20.1"
        (version / "PCL").mkdir(parents=True)
        (version / "1.20.1.json").write_text(json.dumps({
            "id": "1.20.1", "type": "release", "mainClass": "net.minecraft.client.main.Main", "libraries": []
        }), encoding="utf-8")
        (profile / "instance-stores.json").write_text(json.dumps({
            "formatVersion": 1, "InstanceStores": [{"id": "lazy", "name": "lazy", "path": str(store),
                "format": "vanilla-compatible", "origin": "user", "enabled": True, "writable": True}]
        }), encoding="utf-8")
        sidecar = version / "luna.settings.json"
        pcl = version / "PCL" / "Setup.ini"
        hmcl = version / "hmclversion.cfg"
        with patch.dict(os.environ, {key: str(base) for key in ("TEMP", "TMP", "TMPDIR")}):
            with closing(Sidecar(ARGS.exe, profile)) as s:
                item, = s.ok("instance.list")
                self.assertTrue(item["isolated"])
                pcl.write_text("VersionArgumentIndieV2:False", encoding="utf-8")
                self.assertEqual(Path(s.ok("instance.list")[0]["gameRoot"]), shared)
                hmcl.write_text('{"gameDirType":1}', encoding="utf-8")
                self.assertEqual(Path(s.ok("instance.list")[0]["gameRoot"]), version)
                self.assertFalse(list(base.glob("luna-vanilla-*")))
                s.ok("instance.info", instance=item["id"])
                self.assertEqual(len(list(base.glob("luna-vanilla-*/mmc-pack.json"))), 1)
            settings = json.loads(sidecar.read_text(encoding="utf-8"))["settings"]
            self.assertEqual(settings["InstanceType"], "Vanilla")
            self.assertTrue(settings["uuid"])
            modified = sidecar.stat().st_mtime_ns
            with closing(Sidecar(ARGS.exe, profile)) as restarted:
                self.assertEqual(restarted.ok("instance.list")[0]["id"], item["id"])
                self.assertFalse(list(base.glob("luna-vanilla-*")))
            self.assertEqual(sidecar.stat().st_mtime_ns, modified)
            self.assertFalse(list(store.rglob("mmc-pack.json")))

    def test_prism_data_root_watch_and_readonly(self):
        base = self.root / "root-watch"
        profile = base / "Luna"
        def snapshot():
            return {f: f.read_bytes() for f in base.glob("Prism*/**/*") if f.is_file()}

        with closing(Sidecar(ARGS.exe, profile)) as s:
            for key in ("A", "B"):
                launcher = base / ("Prism" + key)
                root = launcher / "instances"
                instance = root / key
                instance.mkdir(parents=True)
                cfg = instance / "instance.cfg"
                cfg.write_text(f"[General]\nInstanceType=OneSix\nname={key}\niconKey=same-key\n", encoding="utf-8")
                (instance / "mmc-pack.json").write_text('{"formatVersion":1,"components":[]}', encoding="utf-8")
                groups = root / "instgroups.json"
                groups.write_text('{"formatVersion":1,"groups":{}}', encoding="utf-8")
                before = snapshot()
                s.ok("instance-store.add", id=key, name=key, path=str(launcher), format="prism", enabled=True, writable=False)
                self.assertEqual(Path(s.ok("instance.info", instance=key)["root"]).resolve(), instance.resolve())
                for op, params in (("instance.set-notes", {"notes": "denied"}), ("instance.launch", {})):
                    result = s.execute(op, instance=key, **params)
                    self.assertFalse(result["ok"], result)
                    self.assertIn("instance_read_only", str(result))
                self.assertEqual(before, snapshot())
            cfg.with_suffix(".new").write_text("[General]\nInstanceType=OneSix\nname=New B\n", encoding="utf-8")
            cfg.with_suffix(".new").replace(cfg)
            groups.write_text('{"formatVersion":1,"groups":{"External":{"instances":["B"]}}}', encoding="utf-8")
            before = snapshot()
            deadline = time.monotonic() + 8
            while time.monotonic() < deadline:
                info = s.ok("instance.info", instance="B")
                if info["name"] == "New B" and info["group"] == "External":
                    break
                time.sleep(.1)
            else:
                self.fail(str(info))
        self.assertEqual(before, snapshot())

    def test_external_prism_group_isolation_and_restart(self):
        # Keep the class sidecar and its data-location switches out of this restart.
        base = self.root / "group-isolation"
        profile = base / "data"
        roots = {"main": profile / "instances", "alpha": base / "Prism Alpha",
                 "beta": base / "Prism Beta", "readonly": base / "Prism Read Only"}
        folder = "Same Folder"
        groups = {key: f"Original {key}" for key in roots}
        readonly_uuid = "0b91ccd4c71c41d4a40565a68790c7c9"
        for key, root in roots.items():
            instance = root / folder
            instance.mkdir(parents=True)
            # A read-only store need not mint a UUID; give it an existing one.
            identity = f"uuid={readonly_uuid}\n" if key == "readonly" else ""
            (instance / "instance.cfg").write_text(
                f"[General]\nInstanceType=OneSix\nname={folder}\n{identity}", encoding="utf-8")
            (instance / "mmc-pack.json").write_text('{"formatVersion":1,"components":[]}', encoding="utf-8")
            (root / "instgroups.json").write_text(json.dumps({
                "formatVersion": "1", "groups": {groups[key]: {"hidden": False, "instances": [folder]}}
            }), encoding="utf-8")
        readonly_file = roots["readonly"] / "instgroups.json"
        original_bytes = readonly_file.read_bytes()

        def check_models(s):
            # Neither the directory nor the display name identifies the store.
            rows = [row for row in s.ok("instance.list") if row["name"] == folder]
            self.assertEqual(len(rows), len(roots), rows)
            self.assertEqual(len({row["id"] for row in rows}), len(roots))
            self.assertEqual(len({row["uuid"] for row in rows}), len(roots))
            by_path = {}
            for row in rows:
                self.assertRegex(row["uuid"], r"^[0-9a-f]{32}$")
                self.assertEqual(row["reference"], "uuid:" + row["uuid"])
                info = s.ok("instance.info", instance=row["reference"])
                self.assertEqual(info["id"], row["id"])
                self.assertEqual(info["uuid"], row["uuid"])
                path = Path(info["root"]).resolve()
                self.assertEqual(path.name, folder)
                by_path[path.parent] = info
                self.assertEqual(row["group"], info["group"])
            self.assertEqual(set(by_path), {root.resolve() for root in roots.values()})
            result = {key: by_path[root.resolve()]["reference"] for key, root in roots.items()}
            self.assertEqual(result["readonly"], "uuid:" + readonly_uuid)
            for key, root in roots.items():
                self.assertEqual(by_path[root.resolve()]["group"], groups[key], key)
            return result

        def check_files():
            # prismAliases may legitimately change in the main file, but group
            # membership must use local folder names, never global alias IDs.
            for key, root in roots.items():
                data = json.loads((root / "instgroups.json").read_text(encoding="utf-8"))
                members = {name: entry["instances"] for name, entry in data["groups"].items()}
                self.assertEqual(members, {groups[key]: [folder]}, key)
            self.assertEqual(readonly_file.read_bytes(), original_bytes)

        with closing(Sidecar(ARGS.exe, profile)) as s:
            for key in ("alpha", "beta", "readonly"):
                s.ok("instance-store.add", id=key, name=key, path=str(roots[key]),
                     format="prism", enabled=True, writable=key != "readonly")
            refs = check_models(s)
            for key in ("alpha", "beta"):
                groups[key] = f"Updated {key}"
                changed = s.ok("instance.group", instance=refs[key], group=groups[key])
                self.assertEqual(changed["reference"], refs[key])
                self.assertEqual(changed["group"], groups[key])
                self.assertEqual(check_models(s), refs)
                check_files()
            denied = s.execute("instance.group", instance=refs["readonly"], group="Forbidden")
            self.assertFalse(denied["ok"], denied)
            self.assertEqual(check_models(s), refs)
            check_files()

        check_files()
        with closing(Sidecar(ARGS.exe, profile)) as restarted:
            self.assertEqual(check_models(restarted), refs)
            denied = restarted.execute("instance.group", instance=refs["readonly"], group="-")
            self.assertFalse(denied["ok"], denied)
            self.assertEqual(check_models(restarted), refs)
        check_files()

    def test_import_and_mmc_export_block(self):
        s = self.sidecar
        imported = s.ok("instance.convert.import", source=str(self.vanilla), targetStoreId="prism-a",
                        name="Imported HMCL", copyGameContent=True)
        destination = Path(imported["destination"] if "destination" in imported else imported.get("target", ""))
        if not destination.is_absolute():
            destination = self.prism_a / "Imported HMCL"
        self.assertTrue((destination / "instance.cfg").is_file())
        self.assertTrue((destination / "mmc-pack.json").is_file())
        self.assertTrue((destination / "minecraft" / "mods" / "common.jar").is_file()
                        or (destination / ".minecraft" / "mods" / "common.jar").is_file()
                        or (destination / "mods" / "common.jar").is_file())

        blocked = s.execute("instance.convert.export", source=str(destination),
                            target=str(self.root / "blocked-export"), versionId="1.20.1")
        self.assertFalse(blocked["ok"])

    def test_loader_install_and_sync(self):
        s = self.sidecar
        loader_target = self.root / "loader-vanilla"
        base = loader_target / "versions" / "1.20.1"
        base.mkdir(parents=True)
        (base / "1.20.1.json").write_text(json.dumps({"id": "1.20.1", "type": "release"}), encoding="utf-8")
        installed = s.ok("vanilla.loader.install", target=str(loader_target), versionId="1.20.1",
                         loaderId="net.fabricmc.fabric-loader", loaderVersion="0.16.5")
        self.assertTrue(installed["succeeded"])
        self.assertTrue(list((loader_target / "versions").glob("1.20.1-*/*.json")))

        profile = {
            "id": "external-sync", "name": "External sync",
            "client": {"instanceId": "client"}, "server": {"instanceId": "server"},
            "mods": {"common": [], "clientOnly": [], "serverOnly": []},
            "configs": {"common": ["config/common.cfg"], "clientOnly": [], "serverOnly": []},
            "sync": {"mode": "bidirectional", "conflictPolicy": "ask",
                      "baseHashes": {}, "baseContents": {}},
        }
        s.ok("sync.profile.save", profile=profile)
        plan = s.ok("sync.profile.plan", id="external-sync", clientRoot=str(self.client), serverRoot=str(self.server))
        self.assertTrue(plan["valid"])
        self.assertEqual(plan["changes"], [])
        (self.client / "config" / "common.cfg").write_text("a=2\nb=1\n", encoding="utf-8")
        conflict = s.ok("sync.profile.plan", profile=profile, clientRoot=str(self.client), serverRoot=str(self.server))
        self.assertFalse(conflict["valid"])
        self.assertIn("config/common.cfg", conflict["conflicts"])

    def test_modern_forge_profile_is_detected_and_materialized(self):
        forge_root = self.root / "HMCL Forge"
        profile = forge_root / "versions" / "1.18.2"
        profile.mkdir(parents=True)
        (profile / "mods").mkdir()
        (profile / "1.18.2.json").write_text(json.dumps({
            "id": "1.18.2",
            "jar": "1.18.2",
            "mainClass": "cpw.mods.bootstraplauncher.BootstrapLauncher",
            "arguments": {"game": ["--launchTarget", "forgeclient", "--fml.forgeVersion", "40.2.9", "--fml.mcVersion", "1.18.2"], "jvm": []},
            "libraries": [{"name": "net.minecraftforge:fmlloader:1.18.2-40.2.9"}],
        }), encoding="utf-8")
        s = self.sidecar
        s.ok("instance-store.add", id="forge", name="HMCL Forge", path=str(forge_root),
             format="vanilla-compatible", enabled=True, writable=True)
        found = s.ok("vanilla-instance.list", storeId="forge")["instances"]
        self.assertEqual(len(found), 1)
        self.assertEqual(found[0]["minecraftVersion"], "1.18.2")
        self.assertEqual(found[0]["loaderType"], "forge")
        self.assertEqual(found[0]["loaderVersion"], "40.2.9")

    def test_store_transfer_and_data_location(self):
        s = self.sidecar
        source = self.prism_a / "Transfer Me"
        original = s.ok("instance.info", instance="Transfer Me")["reference"]
        s.ok("instance.group", instance=original, group="Copy group")
        copied = s.ok("instance.store-transfer", instance=original, targetStoreId="prism-b", mode="copy")
        self.assertRegex(copied["reference"], r"^uuid:[a-f0-9]{32}$")
        self.assertNotEqual(original, copied["reference"])
        for owner in (original, copied["reference"]):
            self.assertEqual(s.ok("instance.info", instance=owner)["group"], "Copy group")
        self.assertEqual(Path(s.ok("instance.info", instance=original)["root"]), source)
        self.assertEqual(Path(s.ok("instance.info", instance=copied["reference"])["root"]), Path(copied["destination"]))
        self.assertTrue((Path(copied["destination"]) / "instance.cfg").is_file())
        move_source = self.prism_a / "Move Me"
        ref = s.ok("instance.info", instance="Move Me")["reference"]
        s.ok("instance.group", instance=ref, group="Move group")
        moved = s.ok("instance.store-transfer", instance=ref, targetStoreId="prism-b", mode="move")
        self.assertEqual(moved["reference"], ref)
        self.assertEqual(s.ok("instance.info", instance=ref)["group"], "Move group")
        self.assertNotIn("Move group", json.loads((self.prism_a / "instgroups.json").read_text())["groups"])
        self.assertEqual(Path(s.ok("instance.info", instance=ref)["root"]), Path(moved["destination"]))
        self.assertTrue(Path(moved["destination"]).is_dir())
        self.assertFalse(move_source.exists())

        location = s.ok("startup.data-location")
        self.assertFalse(location["portable"])
        self.assertTrue(location["portablePath"].endswith("/UserData") or location["portablePath"].endswith("\\UserData"))
        self.assertFalse(any(store["origin"] == "portable-derived" for store in location["instanceStores"]))
        compatible_store = next(store for store in location["instanceStores"] if store["id"] == "hmcl-pcl")
        self.assertEqual(compatible_store["instances"][0]["dialect"], "pcl")

        icons = Path(location["current"]) / "icons"
        icons.mkdir(exist_ok=True)
        fixture = icons / "copy-data-fixture.txt"
        fixture.write_text("data location copy fixture", encoding="utf-8")
        copied_file = Path(location["portablePath"]) / "icons" / fixture.name
        switched = s.ok("startup.set-data-location", portable=True)
        self.assertTrue(switched["restartRequired"])
        self.assertFalse(switched["copied"])
        self.assertFalse(copied_file.exists())
        copy_switch = s.ok("startup.set-data-location", portable=True, copyData=True)
        self.assertTrue(copy_switch["copied"])
        self.assertEqual(fixture.read_bytes(), copied_file.read_bytes())
        switched_back = s.ok("startup.set-data-location", portable=False)
        self.assertTrue(switched_back["restartRequired"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, required=True)
    ARGS = parser.parse_args()
    ARGS.exe = ARGS.exe.resolve()
    unittest.main(argv=[__file__], verbosity=2)
