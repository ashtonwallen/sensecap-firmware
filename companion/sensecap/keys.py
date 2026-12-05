"""API keys for companions that need one. Read from the environment first (the Keyring's withkeys.ps1 sets them),
then from the Keyring's exported .env (KEYRING_ENV, default D:/Projects/Apps/Keyring/.env), which is what a
companion started by the service at login sees. Never log or send a key's value."""
import os
from pathlib import Path

KEYRING_ENV = Path(os.environ.get("KEYRING_ENV", "D:/Projects/Apps/Keyring/.env"))
_file: dict[str, str] | None = None


def _load() -> dict[str, str]:
    global _file
    if _file is None:
        _file = {}
        try:
            for ln in KEYRING_ENV.read_text(encoding="utf-8").splitlines():
                ln = ln.strip()
                if ln and not ln.startswith("#") and "=" in ln:
                    k, v = ln.split("=", 1)
                    _file[k.strip()] = v.strip().strip('"').strip("'")
        except OSError:
            pass
    return _file


def key(name: str) -> str | None:
    """The key's value, or None when it isn't set anywhere."""
    return os.environ.get(name) or _load().get(name) or None
