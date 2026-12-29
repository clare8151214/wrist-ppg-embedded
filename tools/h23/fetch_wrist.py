"""Cache the public PhysioNet WRIST 1.0.0 files after verifying the release checksums."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from hashlib import sha256
import argparse
import re
import subprocess

URL = "https://physionet.org/files/wrist/1.0.0/"


def fetch(root):
    root.mkdir(parents=True, exist_ok=True)

    def get(name, expected=None):
        path = root / name
        if path.is_file() and (expected is None or sha256(path.read_bytes()).hexdigest() == expected):
            return
        part = path.with_suffix(path.suffix+".part")
        subprocess.run(["curl", "-fsSL", "--retry", "3", "--max-time", "140",
                        URL+name, "-o", str(part)], check=True)
        if expected and sha256(part.read_bytes()).hexdigest() != expected:
            raise ValueError("Failed digest "+name)
        part.replace(path)
        print("Verified", name, flush=True)

    get("SHA256SUMS.txt")
    files = {}
    for line in (root/"SHA256SUMS.txt").read_text().splitlines():
        checksum, filename = line.split()
        if re.fullmatch(r"s\d+_[a-z_]+\.(?:dat|atr|hea)|RECORDS|ANNOTATORS", filename):
            files[filename] = checksum
    if len(files) != 59:
        raise ValueError("Unexpected WRIST file list")
    with ThreadPoolExecutor(3) as pool:
        list(pool.map(lambda n: get(n,files[n]),sorted(files)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    fetch(parser.parse_args().folder)
