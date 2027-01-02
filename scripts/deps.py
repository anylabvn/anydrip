"""Fetch pinned release artifacts, with no package manager required."""

from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
from pathlib import Path
from subprocess import run
from zipfile import ZipFile

root = Path(__file__).resolve().parents[1]
dest = root / "out/deps"
dest.mkdir(exist_ok=True, parents=True)
sources = {
    "https://codeload.github.com/chriskohlhoff/asio/zip/refs/tags/asio-1-32-0": "0c0e3c36eef00a0a2b4e2410c174131bc8397422fd19835ff5cb9c170bb55f92",
    "https://codeload.github.com/nodejs/llhttp/zip/refs/tags/release/v9.3.0": "abb0e1fd1e4e572c86f1cdd4485c88664e7533c42c1a8339e0ca8590972b663e",
    "https://www.sqlite.org/2025/sqlite-amalgamation-3500400.zip": "1d3049dd0f830a025a53105fc79fd2ab9431aea99e137809d064d8ee8356b032",
    "https://curl.se/windows/dl-8.24.0_4/curl-8.24.0_4-win64-mingw.zip": "0dde57adcdb805c3eb0a1200d944527c19c16bddc84c5465ce3efdad7b4e4064",
    "https://raw.githubusercontent.com/nlohmann/json/v3.12.0/single_include/nlohmann/json.hpp": "aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63",
    "https://github.com/anylabvn/anydrip/releases/download/deps-openssl-3.5.0-mingw/openssl-3.5.0-mingw.zip": "a0db96f022dcf1cc3a0698256ed9400f307517ba10d8ea1efddc4860e30ef8c4",
}


def fetch(url):
    name = url.split("/")[-1]
    artifact = dest / name
    if not artifact.exists():
        run(["curl", "-fsSL", "--retry", "3", url, "-o", str(artifact)], check=True)
    if sha256(artifact.read_bytes()).hexdigest() != sources[url]:
        raise ValueError("Checksum mismatch: " + name)
    if name != "json.hpp":
        with ZipFile(artifact) as z:
            z.extractall(dest)


with ThreadPoolExecutor(5) as pool:
    list(pool.map(fetch, sources))
