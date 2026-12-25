"""Build a portable Windows folder and ZIP without bundling any local state."""

from pathlib import Path
import hashlib, json, shutil, subprocess, sys, zipfile

root = Path(__file__).resolve().parents[1]
build = root / (sys.argv[1] if len(sys.argv) > 1 else "out/build")
dest = (Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else root / "dist") / "AnyDrip"
files = {}


def include(source, name):
    files[name] = Path(source)


def asset(url, path):
    if not path.exists():
        subprocess.run(["curl.exe", "-fsSL", url, "-o", str(path)], check=True)
    return path


node = Path(shutil.which("node.exe"))
version = subprocess.check_output([node, "-p", "process.version"], text=True).strip()
if int(version.split(".")[0][1:]) < 24:
    raise RuntimeError("Use Node.js 24+ for node:sqlite")
include(node, "node.exe")
include(build / "anydrip.exe", "gateway.exe")
include(build / "launcher.exe", "AnyDrip.exe")
include(build / "libcurl-x64.dll", "libcurl-x64.dll")
include(
    asset(
        "https://raw.githubusercontent.com/nodejs/node/" + version + "/LICENSE",
        build / f"node-{version}-LICENSE",
    ),
    "licenses/node.txt",
)
include(
    asset(
        "https://raw.githubusercontent.com/nlohmann/json/v3.12.0/LICENSE.MIT",
        build / "json-LICENSE",
    ),
    "licenses/json.txt",
)
deps = root / "out/deps"
for src, name in [
    ("asio-asio-1-32-0/asio/LICENSE_1_0.txt", "asio"),
    ("curl-8.24.0_4-win64-mingw/COPYING.txt", "curl"),
    ("llhttp-release-v9.3.0/LICENSE", "llhttp"),
    ("llhttp-release-v9.3.0/LICENSE-MIT", "llhttp-mit"),
]:
    include(deps / src, "licenses/" + name + ".txt")
for folder in ("apps/supervisor", "apps/console", "config"):
    for f in (root / folder).rglob("*"):
        if f.is_file() and f.suffix in {
            ".mjs",
            ".js",
            ".json",
            ".css",
            ".html",
            ".svg",
            ".png",
            ".woff2",
            ".txt",
        }:
            include(f, f.relative_to(root).as_posix().replace("apps/", "app/", 1))
spec = json.loads((root / "config/release.json").read_text())
archive = "9router-" + spec["version"] + ".tgz"
subprocess.run(
    [
        node,
        "--input-type=module",
        "-e",
        "import {pinned,install} from './apps/supervisor/releases.mjs';"
        "import {defaults} from './apps/supervisor/settings.mjs';"
        "await install(process.argv[1],pinned,{downloadMs:defaults['system.downloadTimeoutSec']*1000,"
        "unpackMs:defaults['system.unpackTimeoutSec']*1000})",
        str(build / "embedded"),
    ],
    cwd=root,
    check=True,
)
include(build / "embedded" / archive, "embedded/" + archive)
include(
    build / "embedded" / spec["version"] / "package/LICENSE", "licenses/9router.txt"
)
if (root / "docs/architecture.md").exists():
    include(root / "docs/architecture.md", "docs/architecture.md")
if (root / "README.md").exists():
    include(root / "README.md", "README.md")
output = dest.parent / "AnyDrip-Windows-x64.zip"
dest.mkdir(parents=True, exist_ok=True)
with zipfile.ZipFile(
    output, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=3
) as z:
    for name, src in files.items():
        target = dest / name
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.exists() or target.read_bytes() != src.read_bytes():
            shutil.copy2(src, target)
        z.write(target, "AnyDrip/" + name)
print(output, hashlib.sha256(output.read_bytes()).hexdigest())
