import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest


GENERATOR = Path(__file__).resolve().parents[1] / "tools" / "pjv_defaults.py"
DEFAULT_ID = re.compile(r'\.name = PJV_FILE_([A-Za-z][A-Za-z0-9_]*), \.default_id = "(sha256:[0-9a-f]{64})"')


class DefaultsGeneratorTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="pjv-defaults-")
        self.addCleanup(temporary.cleanup)
        self.schema = Path(temporary.name) / "schema.json"
        self.header = Path(temporary.name) / "board-defaults.h"

    def run_generator(self, source):
        self.schema.write_text(source, encoding="utf-8")
        return subprocess.run(
            [sys.executable, str(GENERATOR), str(self.schema), str(self.header)],
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=10,
        )

    def generate(self, data, *, sort_keys=False):
        completed = self.run_generator(json.dumps(data, sort_keys=sort_keys))
        self.assertEqual(completed.returncode, 0, completed.stderr)
        return self.header.read_text(encoding="ascii")

    def test_order_does_not_change_output(self):
        data = {
            "board": {"ui": {"name": {"default": "null", "type": "string"}},
                      "io": {"z": {"type": "bool", "default": False}, "a": {"type": "number"}}},
            "aux": {},
        }
        header = self.generate(data)
        self.assertEqual(header, self.generate(data, sort_keys=True))
        self.assertIn("#ifndef PJV_GENERATED_BOARD_DEFAULTS_H", header)
        self.assertIn('"null"', header)
        self.assertEqual(set(dict(DEFAULT_ID.findall(header))), {"board", "aux"})

    def test_default_ids_track_defaults_of_each_file(self):
        size = {"type": "number", "default": -0.0}
        data = {"board": {"io": {"size": size}}, "aux": {}}
        original = dict(DEFAULT_ID.findall(self.generate(data)))
        self.assertEqual(set(original), {"board", "aux"})

        size.update(range=[-1, 1], api_name="SIZE", integer_only=True)
        self.assertEqual(dict(DEFAULT_ID.findall(self.generate(data))), original)

        size["default"] = 0.0
        changed = dict(DEFAULT_ID.findall(self.generate(data)))
        self.assertNotEqual(changed["board"], original["board"])
        self.assertEqual(changed["aux"], original["aux"])
        del size["default"]
        absent = dict(DEFAULT_ID.findall(self.generate(data)))
        self.assertNotEqual(absent["board"], changed["board"])
        self.assertNotEqual(absent["board"], original["board"])
        self.assertEqual(absent["aux"], original["aux"])
        data["board"]["io"]["enabled"] = {"type": "bool"}
        added = dict(DEFAULT_ID.findall(self.generate(data)))
        self.assertNotEqual(added["board"], absent["board"])
        self.assertEqual(added["aux"], original["aux"])

    def test_numeric_default_range(self):
        entry = {"type": "number", "range": [-0.5, 0.5]}
        data = {"board": {"io": {"x": entry}}}
        self.generate(data)
        for value in (-0.5, 0.5):
            with self.subTest(value=value):
                entry["default"] = value
                previous = self.generate(data)
        for value in (-1.0, 1.0):
            with self.subTest(value=value):
                entry["default"] = value
                completed = self.run_generator(json.dumps(data))
                self.assertEqual(completed.returncode, 1, completed.stderr)
                self.assertIn("default is outside its range", completed.stderr)
                self.assertEqual(self.header.read_text(encoding="ascii"), previous)

    def test_invalid_schema_preserves_existing_header(self):
        cases = (
            ("malformed JSON", "{", "Expecting property name"),
            ("duplicate object key", '{"board":{},"board":{}}', "duplicate name"),
            ("invalid file name", '{"bad-id":{}}', "invalid C symbol"),
            ("unknown field", '{"board":{"io":{"x":{"type":"bool","extra":true}}}}', "invalid parameter"),
            ("null type", '{"board":{"io":{"x":{"type":"null"}}}}', "invalid type"),
            ("null default", '{"board":{"io":{"x":{"type":"string","default":null}}}}', "null is not supported"),
            ("wrong boolean default", '{"board":{"io":{"x":{"type":"bool","default":1}}}}', "does not match"),
            ("NUL in string", r'{"board":{"io":{"x":{"type":"string","default":"\u0000"}}}}', "embedded NUL"),
            ("nonfinite number", '{"board":{"io":{"x":{"type":"number","default":1e999}}}}', "finite C double"),
            ("inexact integer", '{"board":{"io":{"x":{"type":"number","default":9007199254740993}}}}',
             "finite C double"),
            ("reversed bounds", '{"board":{"io":{"x":{"type":"number","range":[2,1]}}}}', "range min exceeds max"),
            ("nonnumeric bounds", '{"board":{"io":{"x":{"type":"bool","range":[0,1]}}}}', "range requires a numeric"),
            ("nonboolean constraint", '{"board":{"io":{"x":{"type":"number","integer_only":1}}}}',
             "integer_only must be a boolean"),
            ("nonnumeric constraint", '{"board":{"io":{"x":{"type":"bool","integer_only":true}}}}',
             "can only be enabled for numbers"),
            ("fractional default", '{"board":{"io":{"x":{"type":"number","integer_only":true,"default":0.5}}}}',
             "default must be an integer"),
            ("out-of-range default",
             '{"board":{"io":{"x":{"type":"number","integer_only":true,"range":[0,1],"default":2}}}}',
             "default is outside its range"),
            ("invalid API name", '{"board":{"io":{"x":{"type":"bool","api_name":"x"}}}}', "invalid api_name"),
            ("duplicate API name",
             '{"board":{"io":{"x":{"type":"bool","api_name":"X"}}},'
             '"aux":{"io":{"y":{"type":"bool","api_name":"X"}}}}', "duplicate api_name"),
        )
        previous = "existing header\n"
        self.header.write_text(previous, encoding="ascii")
        for name, source, diagnostic in cases:
            with self.subTest(name=name):
                completed = self.run_generator(source)
                self.assertEqual(completed.returncode, 1, completed.stderr)
                self.assertIn(diagnostic, completed.stderr)
                self.assertEqual(self.header.read_text(encoding="ascii"), previous)


if __name__ == "__main__":
    unittest.main()
