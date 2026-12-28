"""Flasher identity, rollback, and login-service lock regressions; no physical device."""
import asyncio
import json
import socket
import tempfile
import unittest
from contextlib import ExitStack
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock, MagicMock, patch

from sensecap import flasher


class FlasherRecovery(unittest.TestCase):
    def test_service_probes_do_not_fill_listener_backlog(self):
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen(1)
            port = listener.getsockname()[1]
            with patch.object(flasher, "LOCK_PORT", port):
                self.assertTrue(all(flasher.service_running() for _ in range(20)))
        with patch.object(flasher, "LOCK_PORT", port):
            self.assertFalse(flasher.service_running())

    def test_build_steps_ignore_the_nested_bootloader_build(self):
        self.assertIsNone(flasher.build_steps("INFO Reading configuration\n"))
        self.assertEqual(flasher.build_steps("[0/2] x\n[900/1062] x\n[122/123] boot\n"), (900, 1062))

    def test_remembered_ip_precedes_mdns_and_uses_actual_name(self):
        client = MagicMock()
        client.connect = AsyncMock()
        client.device_info = AsyncMock(return_value=SimpleNamespace(name="sensecap-new", mac_address="02:00:00:00:00:02"))
        with patch("aioesphomeapi.APIClient", return_value=client), patch("zeroconf.asyncio.AsyncZeroconf") as browse:
            answer = asyncio.run(flasher._find_screen("192.0.2.5", {"sensecap-new": "new"}, "test",
                                                       "old", "new", 2))
        self.assertEqual(answer, ("192.0.2.5", "new", "020000000002"))
        client.connect.assert_awaited_once()
        client.device_info.assert_awaited_once()
        client.force_disconnect.assert_called_once()
        browse.assert_not_called()

    def test_mdns_is_only_an_address_hint(self):
        mdns = MagicMock()
        mdns.async_get_service_info = AsyncMock(return_value=SimpleNamespace(parsed_addresses=lambda _: ["192.0.2.7"]))
        browser_context = MagicMock()
        browser_context.__aenter__ = AsyncMock(return_value=mdns)
        # The new firmware's DNS name points at an ESP still identifying as the old firmware.
        probe = AsyncMock(return_value=("old", "020000000001"))
        with patch("zeroconf.asyncio.AsyncZeroconf", return_value=browser_context), \
                patch("zeroconf.asyncio.AsyncServiceBrowser"), patch.object(flasher, "_identify", probe):
            result = asyncio.run(flasher._find_screen(None, {"sensecap-new": "new"}, "test", None, "new", .15))
        self.assertEqual(result, ("192.0.2.7", "old", "020000000001"))

    def install_case(self, initial, result, upload_failed, usb=None, recovery=None):
        with ExitStack() as stack:
            directory = Path(stack.enter_context(tempfile.TemporaryDirectory()))
            state = directory / "state.json"
            state.write_text(json.dumps({"active": "old", "last_ip": "192.0.2.1", "installed": {"old": "old stamp"},
                                         "brightness": 65, "favorites": ["old"]}), encoding="utf-8")
            stack.enter_context(patch.object(flasher, "STATE", state))
            for name, value in (("pc_address", "192.0.2.11"), ("yaml_path", directory / "new.yaml"),
                                ("stale", False), ("esphome", "esphome"), ("usb_port", usb)):
                stack.enter_context(patch.object(flasher, name, return_value=value))
            discover = stack.enter_context(patch.object(flasher, "find_screen", side_effect=[initial, result]))
            recover = stack.enter_context(patch.object(flasher, "recovery_ip", return_value=recovery))
            uploader = stack.enter_context(patch.object(flasher, "run",
                                  side_effect=RuntimeError("upload failed") if upload_failed else None))
            brightness = stack.enter_context(patch.object(flasher, "set_brightness"))
            service = stack.enter_context(patch.object(flasher, "start_service"))
            log = stack.enter_context(patch.object(flasher, "log_line"))
            target = {"id": "new", "host": "sensecap-new", "name": "New firmware"}
            if upload_failed or result[1] != "new":
                with self.assertRaises(RuntimeError):
                    flasher.install(target, lambda _: None)
            else:
                flasher.install(target, lambda _: None)
            saved = flasher.load_state()
            self.assertEqual(saved["active"], result[1])
            self.assertEqual(saved["last_ip"], result[0] or initial[0] or "192.0.2.1")
            self.assertEqual(saved["brightness"], 65)
            self.assertEqual(saved["favorites"], ["old"])
            self.assertEqual(saved["installed"]["old"], "old stamp")
            success = not upload_failed and result[1] == "new"
            self.assertEqual("new" in saved["installed"], success)
            self.assertEqual(log.called, success)
            self.assertEqual(service.called, result[1] is not None)
            self.assertEqual(brightness.called, success)
            self.assertEqual(uploader.call_args.args[0][-1], initial[0] or usb or recovery)
            self.assertEqual(recover.called, not initial[0] and not usb)
            self.assertEqual(discover.call_args.kwargs["expected"], "new")

    def test_ota_and_usb_reboot_to_authenticated_target(self):
        self.install_case(("192.0.2.1", "old"), ("192.0.2.2", "new"), False)
        self.install_case((None, None), ("192.0.2.2", "new"), False, usb="COM7")

    def test_safe_mode_ota_requires_same_hardware_at_remembered_ip(self):
        saved = {"last_ip": "192.0.2.1", "last_mac": "020000000001"}
        with patch.object(flasher, "local_mac", return_value="020000000001") as neighbor:
            with patch.object(flasher, "load_state", return_value={"last_ip": saved["last_ip"]}):
                self.assertIsNone(flasher.recovery_ip())
                neighbor.assert_not_called()
            with patch.object(flasher, "load_state", return_value=saved):
                self.assertEqual(flasher.recovery_ip(), saved["last_ip"])
                neighbor.return_value = "020000000002"
                self.assertIsNone(flasher.recovery_ip())
                neighbor.return_value = None
                self.assertIsNone(flasher.recovery_ip())
        self.install_case((None, None), ("192.0.2.1", "new"), False, recovery=saved["last_ip"])
        self.install_case((None, None), (None, None), False, recovery=saved["last_ip"])

    def test_failed_upload_recovers_only_verified_identity(self):
        self.install_case(("192.0.2.1", "old"), ("192.0.2.1", "old"), True)
        self.install_case(("192.0.2.1", "old"), (None, None), True)

    def test_completed_upload_without_matching_identity_is_not_recorded(self):
        self.install_case(("192.0.2.1", "old"), ("192.0.2.1", "old"), False)
        self.install_case(("192.0.2.1", "old"), (None, None), False)
