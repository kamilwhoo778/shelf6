#!/usr/bin/env python3
"""Write a payload manager catalog for a release ELF and its Git tag."""
import datetime
import hashlib
import json
import re
import sys
from pathlib import Path

tag, filename = sys.argv[1:]
if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag):
    raise SystemExit("expected a release tag such as v1.5.0")
payload = Path(filename)
repo = "https://github.com/kamilwhoo778/shelf6"
catalog = {
    "name": "Shelf 6",
    "payloads": [{
        "id": "shelf6",
        "name": "Shelf 6",
        "filename": "debrid-manager.elf",
        "url": f"{repo}/releases/download/{tag}/debrid-manager.elf",
        "version": tag[1:],
        "last_update": datetime.date.today().isoformat(),
        "checksum": hashlib.sha256(payload.read_bytes()).hexdigest(),
        "description": "Browse and download files from TorBox, Real-Debrid, Premiumize and AllDebrid on PS5.",
        "category": "Tools",
        "author": "kamilwhoo778 and Debrid Manager contributors",
        "source": repo,
    }],
}
print(json.dumps(catalog, indent=2))
