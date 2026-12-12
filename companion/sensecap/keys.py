"""API keys for companions that need one.

Read from the environment first (the Keyring's `withkeys` sets them), then from companion/keys.env, a gitignored
file holding only the keys listed in NEEDED, which is what a companion started by the service at login sees.
Fill or refresh that file from the Keyring (Bitwarden) with:
    withkeys uv run python -m sensecap.keys --export
Never log or send a key's value."""
import argparse
import os
from pathlib import Path

NEEDED = ["PURPLEAIR_API_KEY", "AIRNOW_API_KEY", "GFW_API_TOKEN", "MAPILLARY_ACCESS_TOKEN"]
KEYS_FILE = Path(os.environ.get("SENSECAP_KEYS", Path(__file__).resolve().parents[1] / "keys.env"))
_file: dict[str, str] | None = None


def parse(text: str) -> dict[str, str]:
    out = {}
    for ln in text.splitlines():
        ln = ln.strip()
        if not ln or ln.startswith("#") or "=" not in ln:
            continue
        k, v = ln.split("=", 1)
        v = v.strip()
        if v[:1] in ("'", '"') and v.count(v[0]) >= 2:
            v = v[1:v.index(v[0], 1)]        # quoted: keep what's inside
        else:
            v = v.split(" #", 1)[0].strip()  # unquoted: drop an inline comment
        out[k.strip()] = v
    return out


def _load() -> dict[str, str]:
    global _file
    if _file is None:
        try:
            _file = parse(KEYS_FILE.read_text(encoding="utf-8"))
        except OSError:
            _file = {}
    return _file


def key(name: str) -> str | None:
    """The key's value, or None when it isn't set anywhere."""
    return os.environ.get(name) or _load().get(name) or None


def export() -> None:
    """Write the NEEDED keys present in the environment to KEYS_FILE (run under `withkeys`)."""
    have = {n: os.environ[n] for n in NEEDED if os.environ.get(n)}
    KEYS_FILE.write_text("".join(f"{n}={v}\n" for n, v in have.items()), encoding="utf-8")
    missing = [n for n in NEEDED if n not in have]
    print(f"wrote {len(have)} keys to {KEYS_FILE}" + (f"; missing: {', '.join(missing)}" if missing else ""))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--export", action="store_true", help="write the needed keys from the environment to keys.env")
    if ap.parse_args().export:
        export()
