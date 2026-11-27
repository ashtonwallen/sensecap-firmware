"""PC side for the SenseCAP Indicator firmwares."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]          # D:\Projects\SenseCAP
FIRMWARE = ROOT / "firmware"
STATE = ROOT / "flasher" / "state.json"
LOGS = ROOT / "logs"
