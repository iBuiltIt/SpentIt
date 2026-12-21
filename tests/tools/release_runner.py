"""Exercise release scheduling and reporting against a tiny CTest inventory."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET


RUNNER = Path(__file__).resolve().parents[2] / "tools" / "run_release_tests.py"


class ReleaseRunnerTests(unittest.TestCase):
    def exercise(self, *options, failing=False, skipped=False):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp)
            output = build / "report"
            tests = []
            exhaustive = "--exhaustive" in options
            for label in ("core", "native", "durability"):
                code = 1 if failing and label == "core" else 0
                probe = (f"import os; raise SystemExit({code} if "
                         f"os.environ['ISPENTIT_EXHAUSTIVE'] == '{int(exhaustive)}' else 2)")
                tests.append(f'add_test({label} "{Path(sys.executable).as_posix()}" "-c" "{probe}")')
                tests.append(f'set_tests_properties({label} PROPERTIES LABELS "{label}")')
            if skipped:
                tests.append("set_tests_properties(durability PROPERTIES SKIP_RETURN_CODE 0)")
            (build / "CTestTestfile.cmake").write_text("\n".join(tests), encoding="utf-8")
            result = subprocess.run(
                [sys.executable, str(RUNNER), "--build", tmp, "--output", str(output), *options],
                capture_output=True, text=True,
            )
            self.assertEqual(result.returncode, int(failing or skipped), result.stdout + result.stderr)
            manifest = json.loads((output / "manifest.json").read_text(encoding="utf-8"))
            names = [case.attrib["name"] for case in ET.parse(output / "results.xml").iter("testcase")]
            self.assertCountEqual(names, manifest["planned"])
            self.assertTrue((output / "ctest.log").stat().st_size)
            self.assertEqual(manifest["passed"], not (failing or skipped))
            self.assertEqual(manifest["complete"], not skipped)
            self.assertEqual(manifest["exhaustive"], exhaustive)
            return manifest["results"], [p["jobs"] for p in manifest["phases"]]

    def test_default_and_selection(self):
        self.assertEqual(self.exercise(), (dict.fromkeys(("core", "native", "durability"), "passed"), [4, 6]))
        self.assertEqual(self.exercise("--exclude-native"), ({"core": "passed", "durability": "passed"}, [4, 6]))
        self.assertEqual(self.exercise("--label", "durability"), ({"durability": "passed"}, [6]))
        self.assertEqual(self.exercise("--label", "native"), ({"native": "passed"}, [4]))
        self.assertEqual(self.exercise("--jobs", "2")[1], [2])
        self.assertEqual(self.exercise("--exhaustive")[1], [4, 6])

    def test_first_failure_survives_second_run(self):
        results, _ = self.exercise(failing=True)
        self.assertEqual(results["core"], "failed")
        self.assertEqual(results["durability"], "passed")

    def test_skipped_test_is_incomplete(self):
        self.assertEqual(self.exercise(skipped=True)[0]["durability"], "skipped")


if __name__ == "__main__":
    unittest.main()
