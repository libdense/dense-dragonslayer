"""Build and verify a deterministic source archive from explicit source roots."""
import hashlib
import json
from pathlib import Path
import stat
import zipfile

root = Path(__file__).resolve().parent.parent
version = (root / "VERSION").read_text().strip()
name = f"dense-dragonslayer-{version}"
out = root.parent / f"{name}.zip"
roots = ["src", "tests", "scripts", "docs", "config", "python", "skills", "third_party", ".github"]
loose = ["VERSION", "LICENSE", "Makefile", "README.md", "AGENTS.md", "CHANGELOG.md", "CONTRIBUTING.md", "SECURITY.md",
         "THIRD_PARTY_NOTICES.md", ".gitignore"]
files = [root / n for n in loose]
files.extend(root / n for n in ["LICENSE", "LICENSE.md", "COPYING"] if (root / n).is_file())
for directory in roots:
    files.extend(p for p in (root / directory).rglob("*") if p.is_file())
manifest = {"version": version, "files": {}}
entries = {}
for p in sorted(files):
    rel = p.relative_to(root)
    if any(part in {"build", "state", "__pycache__", ".git"} or part.startswith("state-") for part in rel.parts):
        continue
    if p.suffix in {".pyc", ".o", ".a", ".so", ".zip"} or (rel.parts[0] == "config" and p.name in ("dragonslayer.json", "models.json")):
        continue
    if p.is_symlink():
        raise RuntimeError(f"source symlink requires explicit review: {rel}")
    data = p.read_bytes()
    mode = 0o755 if p.stat().st_mode & 0o111 else 0o644
    entries[rel.as_posix()] = (data, mode)
    manifest["files"][rel.as_posix()] = {"sha256": hashlib.sha256(data).hexdigest(), "mode": mode}
entries["SOURCE_MANIFEST.json"] = ((json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode(), 0o644)
with zipfile.ZipFile(out, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
    for rel, (data, mode) in sorted(entries.items()):
        info = zipfile.ZipInfo(f"{name}/{rel}", date_time=(1980, 1, 1, 0, 0, 0))
        info.create_system = 3
        info.external_attr = (stat.S_IFREG | mode) << 16
        info.compress_type = zipfile.ZIP_DEFLATED
        archive.writestr(info, data)
with zipfile.ZipFile(out) as archive:
    if archive.testzip() is not None:
        raise RuntimeError("archive CRC verification failed")
    for rel, entry in manifest["files"].items():
        info = archive.getinfo(f"{name}/{rel}")
        if hashlib.sha256(archive.read(info)).hexdigest() != entry["sha256"] or stat.S_IMODE(info.external_attr >> 16) != entry["mode"]:
            raise RuntimeError(f"archive verification failed: {rel}")
print(f"{out} ({out.stat().st_size} bytes, {len(entries)} files)")
print(f"sha256 {hashlib.sha256(out.read_bytes()).hexdigest()}")
