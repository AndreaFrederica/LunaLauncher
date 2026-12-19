#!/usr/bin/env python3
"""Resolve a CurseForge file to an equivalent Modrinth download by SHA-1.

This is intentionally standalone. It does not replace a download URL unless the
returned Modrinth file has the same SHA-1 and byte size as the CurseForge file.
"""
from __future__ import annotations
import argparse, json, os, sys, urllib.error, urllib.parse, urllib.request
from dataclasses import dataclass, asdict

@dataclass
class Resolution:
    status: str
    sha1: str = ""
    curseforge_url: str = ""
    modrinth_url: str = ""
    filename: str = ""
    size: int = -1
    project_id: int = 0
    file_id: int = 0
    reason: str = ""

class Resolver:
    def __init__(self, cf_base="https://api.curseforge.com/v1", mr_base="https://api.modrinth.com/v2", api_key=None, timeout=15, opener=None):
        self.cf_base = cf_base.rstrip('/')
        self.mr_base = mr_base.rstrip('/')
        self.api_key = api_key or os.environ.get("CURSEFORGE_API_KEY", "")
        self.timeout = timeout
        self.opener = opener or urllib.request.urlopen

    def _get_json(self, url, headers=None):
        request = urllib.request.Request(url, headers={"User-Agent": "LunaLauncher/12.0", **(headers or {})})
        with self.opener(request, timeout=self.timeout) as response:
            if getattr(response, "status", 200) >= 400:
                raise urllib.error.HTTPError(url, response.status, "HTTP error", response.headers, None)
            return json.load(response)

    def resolve(self, project_id, file_id):
        result = Resolution("unresolved", project_id=int(project_id), file_id=int(file_id))
        if not self.api_key:
            result.reason = "CURSEFORGE_API_KEY is not set"
            return result
        try:
            data = self._get_json(f"{self.cf_base}/mods/{project_id}/files/{file_id}", {"x-api-key": self.api_key}).get("data", {})
        except Exception as exc:
            result.reason = f"CurseForge lookup failed: {exc}"
            return result
        result.curseforge_url = data.get("downloadUrl") or ""
        result.filename = data.get("fileName") or ""
        result.size = int(data.get("fileLength") or 0)
        hashes = data.get("hashes") or []
        sha1 = next((str(item.get("value", "")).lower() for item in hashes if item.get("algo") == 1), "")
        result.sha1 = sha1
        if not sha1:
            result.reason = "CurseForge file has no SHA-1"
            return result
        try:
            mr = self._get_json(f"{self.mr_base}/version_file/{urllib.parse.quote(sha1)}?algorithm=sha1")
        except urllib.error.HTTPError as exc:
            result.reason = f"Modrinth lookup returned HTTP {exc.code}"
            return result
        except Exception as exc:
            result.reason = f"Modrinth lookup failed: {exc}"
            return result
        candidates = mr.get("files") or []
        for candidate in candidates:
            hashes = candidate.get("hashes") or {}
            if str(hashes.get("sha1", "")).lower() != sha1:
                continue
            if result.size > 0 and int(candidate.get("size") or 0) != result.size:
                continue
            result.modrinth_url = candidate.get("url") or ""
            result.filename = candidate.get("filename") or result.filename
            result.status = "matched" if result.modrinth_url else "metadata-only"
            result.reason = "SHA-1 and size matched"
            return result
        result.reason = "Modrinth response contained no same SHA-1 and size"
        return result

def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("--project", type=int, required=True)
    parser.add_argument("--file", type=int, required=True)
    parser.add_argument("--cf-base", default="https://api.curseforge.com/v1")
    parser.add_argument("--mr-base", default="https://api.modrinth.com/v2")
    args = parser.parse_args(argv)
    print(json.dumps(asdict(Resolver(args.cf_base, args.mr_base).resolve(args.project, args.file)), ensure_ascii=False, indent=2))
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
