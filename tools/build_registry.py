"""Builds registry/models.json, the model registry shipped with the app, from registry/sources.json.

Run when the app is released, online; the app itself never goes online for it. For each model in the sources:

  - which model it is: general.basename, size_label and finetune from the header of one of its GGUF files, read from
    the file's first megabytes (the model is not downloaded);
  - the makers' sampling: the header's general.sampling.*, then the original repository's generation_config.json over
    it, then what the sources copied from the model card (checked by hand) over both.

    python3 -I tools/build_registry.py            # rewrite registry/models.json
    python3 -I tools/build_registry.py --check    # print it, write nothing

Standard library only. The core decides which entry fits a model (src/registry.c); this only gathers.
"""
from __future__ import annotations

import argparse
import json
import os
import ssl
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gguf_header  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
SOURCES, TARGET = ROOT / "registry" / "sources.json", ROOT / "registry" / "models.json"
HUB = "https://huggingface.co"
AGENT = {"User-Agent": "helper-core-registry-builder"}
SETTINGS = ("temperature", "top_p", "top_k", "min_p", "presence_penalty")

# Certificates are always checked. Python from python.org on macOS comes with none of its own: then the system's.
TLS = ssl.create_default_context()
if not TLS.get_ca_certs() and os.path.exists("/etc/ssl/cert.pem"):
    TLS.load_verify_locations("/etc/ssl/cert.pem")


def fetch(url: str, *, size: int | None = None, tries: int = 3) -> bytes | None:
    """The body at url (its first `size` bytes when given), or None when it does not exist."""
    headers = dict(AGENT, **({"Range": f"bytes=0-{size - 1}"} if size else {}))
    for attempt in range(tries):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=120, context=TLS) as response:
                return response.read(size) if size else response.read()
        except urllib.error.HTTPError as err:
            if err.code in (401, 403, 404):
                return None
            if attempt == tries - 1:
                raise
        except (urllib.error.URLError, TimeoutError):
            if attempt == tries - 1:
                raise
        time.sleep(2 * (attempt + 1))
    return None


def fetch_json(url: str):
    body = fetch(url)
    try:
        return json.loads(body) if body else None
    except ValueError:
        return None


def pick_file(files: list[str]) -> str | None:
    """A GGUF of the model itself (not a vision projector), preferring a common quantization."""
    ggufs = [f for f in files if f.endswith(".gguf") and "mmproj" not in f.lower()]
    for quant in ("Q4_K_M", "Q4_0", "Q8_0"):
        for f in ggufs:
            if quant in f and "-of-" not in f:
                return f
    return next((f for f in ggufs if "-of-0" not in f or "-00001-of-" in f), None)


def header(repo: str, file: str) -> dict:
    url = f"{HUB}/{repo}/resolve/main/{urllib.parse.quote(file)}"
    for size in (4 << 20, 16 << 20, 64 << 20):
        data = fetch(url, size=size)
        if data is None:
            raise SystemExit(f"{repo}: cannot read {file}")
        try:
            return gguf_header.metadata(data)
        except gguf_header.Truncated:
            continue
    raise SystemExit(f"{repo}: the header of {file} is longer than 64 MB")


def settings_of(source: dict, names: dict) -> dict:
    """The sampling settings in `source`, read under `names` (setting -> key there); numbers only."""
    found = {}
    for setting, key in names.items():
        value = source.get(key)
        if isinstance(value, (int, float)) and not isinstance(value, bool):
            found[setting] = int(value) if setting == "top_k" else round(float(value), 4)
    return found


def build(spec: dict) -> dict | None:
    repo = spec["gguf"]
    info = fetch_json(f"{HUB}/api/models/{repo}?expand[]=siblings&expand[]=cardData")
    if not info:
        raise SystemExit(f"{repo}: not found on Hugging Face")
    file = pick_file([s["rfilename"] for s in info.get("siblings", [])])
    if file is None:
        raise SystemExit(f"{repo}: no GGUF files")
    meta = header(repo, file)
    identity = {k: meta[f"general.{k}"] for k in ("basename", "size_label", "finetune")
                if isinstance(meta.get(f"general.{k}"), str) and meta[f"general.{k}"]}
    if "basename" not in identity:
        print(f"[registry] {repo}: its header names no model (general.basename); left out", file=sys.stderr)
        return None
    sources = [f"{HUB}/{repo}"]
    sampling = settings_of(meta, {s: f"general.sampling.{'temp' if s == 'temperature' else s}" for s in SETTINGS})
    base = (info.get("cardData") or {}).get("base_model")
    base = base[0] if isinstance(base, list) and base else base
    if isinstance(base, str) and base:
        config = fetch_json(f"{HUB}/{base}/resolve/main/generation_config.json") or {}
        found = settings_of(config, {s: s for s in SETTINGS})
        if found:
            sampling.update(found)
            sources.append(f"{HUB}/{base}/blob/main/generation_config.json")
    entry = {"identity": identity}
    card = spec.get("card") or {}
    sampling.update(card.get("sampling", {}))
    if card:
        sources.append(f"{card['url']} (model card, checked {card['checked']}: {card.get('note', '')})")
    if sampling:
        entry["sampling"] = sampling
    if card.get("sampling_thinking"):
        entry["sampling_thinking"] = dict(card["sampling_thinking"])
    if "sampling" not in entry and "sampling_thinking" not in entry:
        print(f"[registry] {repo}: no sampling in its header, generation_config.json or sources; left out",
              file=sys.stderr)
        return None
    entry["sources"] = sources
    return entry


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="print, don't write")
    args = parser.parse_args(argv)
    models, seen = [], set()
    for spec in json.loads(SOURCES.read_text("utf-8"))["models"]:
        print(f"[registry] {spec['gguf']}", file=sys.stderr, flush=True)
        entry = build(spec)
        if entry is None:
            continue
        key = json.dumps(entry["identity"], sort_keys=True).lower()
        if key in seen:
            print(f"[registry] {spec['gguf']}: {entry['identity']} is listed already; left out", file=sys.stderr)
            continue
        seen.add(key)
        models.append(entry)
    registry = {"v": 1,
                "_about": "The app's model registry: the makers' recommended sampling for known models, for computers "
                          "that cannot reach Hugging Face. Built by tools/build_registry.py from registry/sources.json; "
                          "edit those, not this.",
                "built": time.strftime("%Y-%m-%d"), "models": models}
    text = json.dumps(registry, indent=1, ensure_ascii=False) + "\n"
    if args.check:
        print(text)
    else:
        TARGET.write_text(text, "utf-8")
        print(f"[registry] wrote {TARGET} ({len(models)} models)", file=sys.stderr)


if __name__ == "__main__":
    main()
