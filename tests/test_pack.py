import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

from build_pack import REQUIRED, EXPECTED_VARIABLES, build_pack, validate_sources


class InstantUIPackTests(unittest.TestCase):
    def test_source_files_validate(self):
        validate_sources()

    def test_pack_contains_only_required_files(self):
        output = build_pack()
        import zipfile
        with zipfile.ZipFile(output, "r") as archive:
            self.assertEqual(set(archive.namelist()), set(REQUIRED))
            self.assertIsNone(archive.testzip())

    def test_every_transition_and_loading_animation_is_zero(self):
        import json
        variables = json.loads((ROOT / "ui" / "_global_variables.json").read_text(encoding="utf-8"))
        self.assertEqual(set(variables), EXPECTED_VARIABLES)
        self.assertTrue(all(value == 0 for value in variables.values()))


if __name__ == "__main__":
    unittest.main()
