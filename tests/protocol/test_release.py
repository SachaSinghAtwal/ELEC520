"""Exercise the V2 packager with disposable keys and no access to the working roster."""
import importlib.util
from pathlib import Path
from contextlib import redirect_stdout, redirect_stderr
import io
import sys
import tempfile
import unittest
from unittest.mock import patch
from zipfile import ZipFile


class Release(unittest.TestCase):
    def test_private_exports(self):
        root = Path(__file__).resolve().parents[2]
        spec = importlib.util.spec_from_file_location("packager", root / "targets/keys/manage_keys.py")
        pack = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(pack)
        with tempfile.TemporaryDirectory() as tmp, redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            pack.MASTER_FILE = Path(tmp) / "private/master.json"
            pack.BUILD = Path(tmp) / "build"
            with patch.object(sys, "argv", ["packager"]), self.assertRaises(SystemExit):
                pack.main()
            self.assertFalse(pack.MASTER_FILE.exists())
            with patch.object(sys, "argv", ["packager", "--init", "--arduino"]):
                self.assertEqual(pack.main(), 0)
                with self.assertRaises(SystemExit):
                    pack.main()
            original = pack.MASTER_FILE.read_bytes()
            with patch.object(sys, "argv", ["packager"]):
                self.assertEqual(pack.main(), 0)
            self.assertEqual(pack.MASTER_FILE.read_bytes(), original)
            with ZipFile(pack.BUILD / "AetherDashboardApp_Final.zip") as archive:
                self.assertIsNone(archive.testzip())
                files = set(archive.namelist())
                self.assertTrue({"app.yaml", "assets/theme.js", "assets/index.html", "assets/packets.js",
                                 "python/main.py", "keys/bridge_key.txt", "keys/admission_roster.json",
                                 "sketch/sketch.ino"} <= files)
                self.assertFalse(any(path.startswith("data/") or "master_key" in path for path in files))
            for name, meta in pack.DEFAULT_DEVICES.items():
                with self.subTest(name=name), ZipFile(pack.BUILD / (name + ".zip")) as archive:
                    files = archive.namelist()
                    self.assertEqual(len(files), len(set(files)))
                    self.assertIn(f"{name}/{name}.ino", files)
                    self.assertIn(f"{name}/main.cpp", files)
                    self.assertIn(f"{name}/peer_link.cpp", files)
                    self.assertEqual(f"{name}/room_network.cpp" in files, name != "G01")
                    header = archive.read(f"{name}/device_keys.h").decode()
                    self.assertIn(f"kDeviceNodeId = {meta['node_id']};", header)
                    self.assertEqual("kBridgeHostKey" in header, name == "G01")
