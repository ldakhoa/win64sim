# SPDX-License-Identifier: GPL-3.0-or-later
"""Source and notice checks for the cross-platform workflow artifact."""
import hashlib
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from fixture_source import pack, verify
from stage_guests import stage_guests
from verify import EXPECTED_GUESTS


class Sources(unittest.TestCase):
    def test_round_trip_and_no_overwrite(self):
        with TemporaryDirectory() as temp:
            root = Path(temp) / "fixture source"
            pack(root)
            with self.assertRaises(FileExistsError):
                pack(root)
            verify(root)

    def test_guest_transfer(self):
        with TemporaryDirectory() as temp:
            root = Path(temp)
            guests = root / "build-guests"
            manifest = []
            for name in sorted(EXPECTED_GUESTS):
                path = guests / name
                path.parent.mkdir(parents=True, exist_ok=True)
                data = name.encode()
                path.write_bytes(data)
                manifest.append(f"{hashlib.sha256(data).hexdigest()}  {name}\n")
            (guests / "SHA256SUMS").write_text("".join(manifest))
            (guests / "Bundles" / "local.log").write_text("omit this file")
            (guests / "extra.macho").write_text("omit this file")

            output = root / "transfer"
            stage_guests(guests, output)
            files = {p.relative_to(output).as_posix() for p in output.rglob("*") if p.is_file()}
            self.assertEqual(files, EXPECTED_GUESTS | {"SHA256SUMS", "source/REVISION",
                             "source/NOTICE", "source/LICENSE", "source/fixtures.tar"})
            verify(output / "source")

            (guests / "hello.macho").write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "fixture mismatch"):
                stage_guests(guests, root / "bad")
            self.assertFalse((root / "bad").exists())

    def test_mismatch(self):
        with TemporaryDirectory() as temp:
            root = Path(temp) / "source"
            pack(root)
            for name in ("REVISION", "NOTICE", "LICENSE", "fixtures.tar"):
                with self.subTest(name=name):
                    file = root / name
                    original = file.read_bytes()
                    if name == "fixtures.tar":
                        # Change the contents of a regular file, keeping a valid tar.
                        marker = b"GNU GENERAL PUBLIC LICENSE"
                        self.assertIn(marker, original)
                        file.write_bytes(original.replace(marker, b"X" * len(marker)))
                    else:
                        file.write_bytes(b"mismatched revision or license")
                    with self.assertRaises(ValueError):
                        verify(root)
                    file.write_bytes(original)
            verify(root)


if __name__ == "__main__":
    unittest.main()
