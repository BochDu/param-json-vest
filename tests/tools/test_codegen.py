"""Host CLI tests for TOML parameter generation."""

from pathlib import Path
import os
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
TOML_TOOL = ROOT / "pjv_tool" / "toml"
TOOL = TOML_TOOL / "pjv_codegen.py"
CONFIG = '[schemas.test]\npath = "custom.bin"\ndefault_id = "test-v1"\n'
PARAMS = ROOT / "examples" / "params"
COMMENTS = ("# 中文: 控制测试指示灯，启用时点亮，禁用时熄灭。\n"
            "# English: Controls the test indicator; enabled turns it on and disabled turns it off.\n")
HEADER = "[schemas.test.groups.g.k]\n"
SWITCH = 'type = "bool"\ndefault = false\n'


class CodegenTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="build-codegen-test-", dir=ROOT)
        self.addCleanup(directory.cleanup)
        self.temp = Path(directory.name)
        self.output = self.temp / "test_params"

    def input(self, content, name="test.toml"):
        path = self.temp / name
        path.write_text(content, encoding="utf-8")
        return path

    def run_tool(self, script, *args, cwd=None):
        env = dict(os.environ, PYTHONIOENCODING="utf-8")
        return subprocess.run([sys.executable, "-X", "utf8", str(script), *map(str, args)],
                              cwd=cwd, env=env, capture_output=True, encoding="utf-8")

    def generate(self, *inputs, check=False, output=None):
        args = ["--output", output or self.output]
        if check:
            args.append("--check")
        return self.run_tool(TOOL, *args, *inputs)

    def workflow(self, name, path, *options):
        script = TOML_TOOL / f"pjv-toml-{name}" / "scripts" / f"pjv_toml_{name}.py"
        return self.run_tool(script, *options, "--output", self.output, path, cwd=self.temp)

    def version(self, release, *, schema="settings", name="settings", active=("kept",), retired=""):
        body = (f'[schemas.{schema}]\nname = "{name}"\npath_stem = "settings"\n'
                f'default_id = "{release}"\n')
        for key in sorted(active):
            body += COMMENTS + f"[schemas.{schema}.groups.g.{key}]\n" + SWITCH
        if retired:
            body += f"[schemas.{schema}.retired.g.legacy]\n" + retired
        return self.input(body, f"{release}.toml")

    def test_retired_fields_and_baseline_are_not_generated(self):
        old = self.version("v1", active=("kept", "legacy"))
        new = self.version("v2", retired='since = "2"\nreason = "Removed"\n')
        before = [path.read_bytes() for path in (old, new)]
        generated = self.workflow("generate", new, "--baseline", old)
        self.assertEqual(generated.returncode, 0, generated.stderr)
        sync = self.workflow("check", new, "--baseline", old, "--sync")
        self.assertEqual(sync.returncode, 0, sync.stderr)
        self.assertEqual([path.read_bytes() for path in (old, new)], before)
        for suffix in (".c", ".h"):
            content = self.output.with_suffix(suffix).read_text(encoding="utf-8")
            self.assertIn("pjv_schema_file_settings", content)
            self.assertNotIn("legacy", content.lower())
            self.assertNotIn("Removed", content)
        source = self.output.with_suffix(".c").read_text(encoding="utf-8")
        self.assertIn('.default_id = "v2"', source)
        self.assertNotIn('.default_id = "v1"', source)

    def test_retirement_transitions_are_rejected_by_all_workflows(self):
        v1 = self.version("v1", active=("kept", "legacy"))
        v2 = self.version("v2", retired='since = "2"\nreason = "Removed"\n')
        cases = ((v1, (), "", "removed field g.legacy"),
                 (v2, ("legacy",), "", "cannot reuse retired field g.legacy"),
                 (v2, (), "", "must retain retired field g.legacy"),
                 (v2, (), 'since = "3"\nreason = "Removed"\n', "and its since value"))
        for baseline, extra, retired, error in cases:
            v3 = self.version("v3", active=("kept", *extra), retired=retired)
            for tool in ("check", "generate"):
                with self.subTest(tool=tool, error=error):
                    result = self.workflow(tool, v3, "--baseline", baseline)
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertIn(error, result.stderr)
                    self.assertFalse(self.output.with_suffix(".c").exists())

    def test_baseline_requires_stable_schema_id_and_name(self):
        old = self.version("v1", retired='since = "1"\nreason = "Removed"\n')
        renamed_id = self.version("v2_id", schema="other")
        renamed_file = self.version("v2_name", name="other")
        for path, error in ((renamed_id, "missing current schema with the same ID"),
                            (renamed_file, "name must match baseline schema")):
            with self.subTest(error=error):
                result = self.workflow("check", path, "--baseline", old)
                self.assertEqual(result.returncode, 1)
                self.assertIn(error, result.stderr)

    def test_removed_previous_field_is_rejected(self):
        path = self.input(CONFIG + 'previous = "test_v1"\n' + COMMENTS + HEADER + SWITCH)
        result = self.workflow("check", path)
        self.assertEqual(result.returncode, 1)
        self.assertIn("unknown field(s): previous", result.stderr)

    def test_retired_entry_validation(self):
        cases = ((('kept', 'legacy'), 'since = "2"\nreason = "Removed"\n', "is still active"),
                 (("kept",), 'since = "2"\n', ".reason"),
                 (("kept",), 'since = "2"\nreason = " "\n', "expected nonblank text"),
                 (("kept",), 'since = "2"\nreason = "Removed"\ndefault = true\n', "unknown field(s): default"))
        for active, metadata, error in cases:
            with self.subTest(error=error):
                result = self.workflow("check", self.version("v2", active=active, retired=metadata))
                self.assertEqual(result.returncode, 1)
                self.assertIn(error, result.stderr)

    def test_check_workflow_is_read_only(self):
        path = self.input(CONFIG + COMMENTS + HEADER + SWITCH)
        header = self.output.with_suffix(".h")
        header.write_text("stale", encoding="utf-8")
        valid = self.workflow("check", path)
        self.assertEqual(valid.returncode, 0, valid.stderr)
        stale = self.workflow("check", path, "--sync")
        self.assertEqual(stale.returncode, 1)
        self.assertIn("missing or out of date", stale.stderr)
        self.assertEqual(header.read_text(encoding="utf-8"), "stale")
        self.assertFalse(self.output.with_suffix(".c").exists())

    def test_check_then_generate_preserves_toml(self):
        body = CONFIG + COMMENTS + HEADER + SWITCH
        path = self.input(body)
        valid = self.workflow("check", path)
        self.assertEqual(valid.returncode, 0, valid.stderr)
        self.assertFalse(self.output.with_suffix(".h").exists())
        self.assertFalse(self.output.with_suffix(".c").exists())
        refreshed = self.workflow("generate", path)
        self.assertEqual(refreshed.returncode, 0, refreshed.stderr)
        self.assertTrue(self.output.with_suffix(".h").exists())
        self.assertTrue(self.output.with_suffix(".c").exists())
        synced = self.workflow("check", path, "--sync")
        self.assertEqual(synced.returncode, 0, synced.stderr)
        self.assertEqual(path.read_text(encoding="utf-8"), body)

    def test_generate_workflow_preserves_outputs_on_validation_failures(self):
        body = CONFIG + COMMENTS + HEADER + SWITCH
        path = self.input(body)
        result = self.workflow("generate", path)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(path.read_text(encoding="utf-8"), body)
        files = [self.output.with_suffix(suffix) for suffix in (".h", ".c")]
        before = [file.read_bytes() for file in files]
        for invalid, error in (
            (CONFIG + COMMENTS + HEADER + 'type = "bool"\n', "default: required"),
            (CONFIG + HEADER + SWITCH, "requires '# 中文:' and '# English:'"),
        ):
            with self.subTest(error=error):
                path.write_text(invalid, encoding="utf-8")
                result = self.workflow("generate", path)
                self.assertEqual(result.returncode, 1)
                self.assertIn(error, result.stderr)
                self.assertEqual([file.read_bytes() for file in files], before)
                self.assertEqual(path.read_text(encoding="utf-8"), invalid)

    def test_comments_must_be_nonempty_and_adjacent(self):
        for comments in ("", COMMENTS.splitlines()[0] + "\n# English: \n", COMMENTS + "\n"):
            with self.subTest(comments=comments):
                path = self.input(CONFIG + comments + HEADER + SWITCH)
                result = self.workflow("check", path)
                self.assertEqual(result.returncode, 1)
                line = 4 + comments.count("\n")
                self.assertIn(f"{path}:{line}: {HEADER.strip()}", result.stderr)
                self.assertIn("requires '# 中文:' and '# English:'", result.stderr)

    def test_header_in_multiline_string_does_not_count(self):
        for quote in ('"""', "'''"):
            for separator in ("\n", " # "):
                with self.subTest(quote=quote, separator=separator):
                    body = (CONFIG + '[schemas.test.groups.g]\nk = { type = "bool", default = false }\n'
                            + f'[schemas.test.groups.g.text]\ntype = "string"\ndefault = {quote}\n'
                            + COMMENTS + HEADER.strip() + separator + quote + "\n")
                    result = self.workflow("check", self.input(body))
                    self.assertEqual(result.returncode, 1)
                    self.assertIn(f"{HEADER.strip()} requires an explicit parameter table", result.stderr)
                    self.assertFalse(self.output.with_suffix(".h").exists())

    def test_string_default_uses_bin_utf8_byte_limit(self):
        for tail, expected in (("a", 0), ("é", 1)):
            with self.subTest(tail=tail):
                value = "é" * 32767 + tail
                path = self.input(CONFIG + COMMENTS + HEADER + f'type = "string"\ndefault = "{value}"\n')
                result = self.workflow("check", path)
                self.assertEqual(result.returncode, expected, result.stderr)
                if expected:
                    self.assertIn("BIN strings cannot exceed 65535 UTF-8 bytes", result.stderr)

    def test_bilingual_comments_are_copied_without_other_toml_comments(self):
        comments = COMMENTS.replace("熄灭。", "熄灭。 /* */ ??/")
        path = self.input(CONFIG + "# TOML only\n" + comments + HEADER + SWITCH)
        result = self.workflow("generate", path)
        self.assertEqual(result.returncode, 0, result.stderr)
        for suffix, following in ((".c", "    {"), (".h", "static inline pjv_ref")):
            content = self.output.with_suffix(suffix).read_text(encoding="utf-8")
            self.assertRegex(content, r"中文: .* / \* \* / \? \?/\n +\* English: .*\n +\*/\n"
                             + following.replace("{", r"\{"))
            self.assertNotIn("TOML only", content)
        self.input(CONFIG + comments.replace("Controls", "Operates") + HEADER + SWITCH)
        stale = self.workflow("check", path, "--sync")
        self.assertEqual(stale.returncode, 1)
        self.assertIn("missing or out of date", stale.stderr)

    def test_unsorted_and_split_groups_are_rejected(self):
        for keys in (("g.z", "g.a"), ("g.a", "h.a", "g.z")):
            with self.subTest(keys=keys):
                path = self.input(CONFIG + "\n".join(
                    COMMENTS + f"[schemas.test.groups.{key}]\n" + SWITCH for key in keys))
                result = self.workflow("generate", path)
                self.assertEqual(result.returncode, 1)
                self.assertIn(f"[schemas.test.groups.{keys[-1]}] is out of order", result.stderr)
                self.assertFalse(self.output.with_suffix(".c").exists())
                self.assertFalse(self.output.with_suffix(".h").exists())

    def test_demo_is_current_and_input_order_does_not_matter(self):
        files = [PARAMS / f"{name}.toml" for name in ("factory", "settings")]
        result = self.generate(*reversed(files), check=True, output=PARAMS / "demo_params")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_all_types_sorting_and_absent_default(self):
        path = self.input(CONFIG + '''
[schemas.test.groups.g]
z = { type = "bytes", length = 2, default = [0, 0xff] }
y = { type = "string", default = "é9" }
x = { type = "number", default = 3.0, integer_only = true, minimum = 0, maximum = 4 }
a = { type = "bool", default = false, description = "Test toggle." }
b = { type = "bytes", length = 2 }
c = { type = "number", default = 0 }
d = { type = "string", default = "" }
[schemas.test.groups.other]
a = { type = "bool", default = true }
''')
        result = self.generate(path)
        self.assertEqual(result.returncode, 0, result.stderr)
        source = self.output.with_suffix(".c").read_text(encoding="utf-8")
        header = self.output.with_suffix(".h").read_text(encoding="utf-8")
        for content in (source, header):
            sections = [content.index(comment) for comment in
                        ("/* ===== Schema: test ===== */", "/* Group: g */", "/* Group: other */")]
            self.assertEqual(sections, sorted(sections))
        self.assertIn("/* Test toggle. */", header)
        self.assertIn("#define PJV_PARAM_REF_TEST_G_A (pjv_param_ref_test_g_a())", header)
        self.assertNotIn("#define PJV_PARAM_REF_", source)
        self.assertIn('/* File configuration. */\nconst pjv_file_config', source)
        self.assertIn('.path = "custom.bin",', source)
        self.assertIn(".name = NULL,", source)
        self.assertIn('.type = PJV_BYTES,\n        .bytes_length = 2,', source)
        self.assertIn(".data = (const uint8_t[]){\n                    0x00, 0xff,", source)
        self.assertIn(".length = 2,", source)
        self.assertIn(r'.as.string = "\303\2519"', source)
        self.assertIn(".integer_only = true,", source)
        self.assertIn(".bounds = &(const pjv_bounds){.min = 0.0, .max = 4.0},", source)
        self.assertNotIn("static const pjv_bounds", source)
        self.assertNotIn("static const uint8_t", source)
        self.assertIn(".as.boolean = false", source)
        self.assertIn(".as.number = 0.0", source)
        self.assertIn('.as.string = ""', source)
        positions = [source.index(f'.key = {{.group = "g", .key = "{key}"}}') for key in "abcdxyz"]
        self.assertEqual(positions, sorted(positions))

    def test_requires_default_except_for_bytes(self):
        for kind in ("bool", "number", "string"):
            with self.subTest(kind=kind):
                path = self.input(CONFIG + f'[schemas.test.groups.g]\nk = {{ type = "{kind}" }}\n')
                result = self.generate(path)
                self.assertEqual(result.returncode, 1)
                self.assertIn(f"schemas.test.groups.g.k.default: required for type {kind!r}",
                              result.stderr)
                self.assertFalse(self.output.with_suffix(".h").exists())
                self.assertFalse(self.output.with_suffix(".c").exists())

    def test_rejects_invalid_types_constraints_and_defaults(self):
        cases = {
            'type = "none"': "expected one of bool, number, string, bytes",
            'type = "integer"': "expected one of bool, number, string, bytes",
            'type = "bool", default = 0': "expected a boolean",
            'type = "bool", integer_only = true': "unknown field(s): integer_only",
            'type = "number", default = 0.5, integer_only = true': "expected an integer",
            'type = "number", default = 9007199254740994, integer_only = true': "expected an integer",
            'type = "number", default = inf': "expected a finite number",
            'type = "number", default = 3, minimum = 0, maximum = 2': "outside the allowed range",
            'type = "bytes", length = 2, default = [0]': "expected an array of exactly 2 bytes",
        }
        for fields, message in cases.items():
            with self.subTest(fields=fields):
                path = self.input(CONFIG + f"[schemas.test.groups.g]\nk = {{ {fields} }}\n")
                result = self.generate(path)
                self.assertEqual(result.returncode, 1)
                self.assertIn("schemas.test.groups.g.k", result.stderr)
                self.assertIn(message, result.stderr)
                self.assertFalse(self.output.with_suffix(".c").exists())

    def test_rejects_duplicate_keys_and_schema_names(self):
        body = CONFIG + '[schemas.test.groups.g]\nk = { type = "bool", default = false }\n'
        duplicate = self.input(body + 'k = { type = "bool", default = false }\n')
        result = self.generate(duplicate)
        self.assertEqual(result.returncode, 1)
        self.assertIn("Cannot overwrite", result.stderr)
        result = self.generate(self.input(body), self.input(body, "another.toml"))
        self.assertEqual(result.returncode, 1)
        self.assertIn("duplicate schema 'test'", result.stderr)

    def test_rejects_generated_symbol_collisions(self):
        path = self.input(CONFIG + '''
[schemas.test.groups.a]
b_c = { type = "bool", default = false }
[schemas.test.groups.a_b]
c = { type = "bool", default = false }
''')
        result = self.generate(path)
        self.assertEqual(result.returncode, 1)
        self.assertIn("pjv_param_ref_test_a_b_c", result.stderr)
        self.assertIn("collides with", result.stderr)

    def test_rejects_reference_macro_collisions_after_uppercase(self):
        body = 'k = { type = "bool", default = false }\n'
        first = self.input(CONFIG + "[schemas.test.groups.g]\n" + body)
        second = self.input(CONFIG.replace("[schemas.test]", "[schemas.Test]")
                            + "[schemas.Test.groups.g]\n" + body, "second.toml")
        result = self.generate(first, second)
        self.assertEqual(result.returncode, 1)
        self.assertIn("generated symbol 'PJV_PARAM_REF_TEST_G_K' collides", result.stderr)
        self.assertFalse(self.output.with_suffix(".h").exists())

    def test_validate_does_not_access_outputs(self):
        path = self.input(CONFIG + '[schemas.test.groups.g]\nk = { type = "bool", default = false }\n')
        header = self.output.with_suffix(".h")
        header.write_bytes(b"\xff")
        args = ("--validate", "--output", self.output, path)
        valid = self.run_tool(TOOL, *args)
        self.assertEqual(valid.returncode, 0, valid.stderr)
        path.write_text(CONFIG + '[schemas.test.groups.g]\nk = { type = "bool" }\n', encoding="utf-8")
        invalid = self.run_tool(TOOL, *args)
        self.assertEqual(invalid.returncode, 1)
        self.assertIn("default: required", invalid.stderr)
        self.assertEqual(header.read_bytes(), b"\xff")
        self.assertFalse(self.output.with_suffix(".c").exists())

    def test_explicit_paths_from_another_working_directory(self):
        path = self.input(CONFIG + COMMENTS + HEADER + SWITCH, "application.toml")
        generated = self.run_tool(TOOL, "--output", self.output.name, path.name, cwd=self.temp)
        self.assertEqual(generated.returncode, 0, generated.stderr)
        checked = self.run_tool(TOOL, "--check", "--output", self.output, path, cwd=self.temp)
        self.assertEqual(checked.returncode, 0, checked.stderr)

    def test_requires_explicit_output_and_inputs(self):
        path = self.input(CONFIG + COMMENTS + HEADER + SWITCH)
        for args, missing in (((path,), "--output"), (("--output", self.output), "inputs")):
            with self.subTest(missing=missing):
                result = self.run_tool(TOOL, *args, cwd=self.temp)
                self.assertEqual(result.returncode, 2, result.stderr)
                self.assertIn(f"the following arguments are required: {missing}", result.stderr)
        self.assertFalse(self.output.with_suffix(".h").exists())
        self.assertFalse(self.output.with_suffix(".c").exists())

    def test_check_does_not_change_stale_outputs(self):
        path = self.input(CONFIG + '[schemas.test.groups.g]\nk = { type = "bool", default = false }\n')
        result = self.generate(path)
        self.assertEqual(result.returncode, 0, result.stderr)
        header = self.output.with_suffix(".h")
        header.write_text("stale", encoding="utf-8")
        result = self.generate(path, check=True)
        self.assertEqual(result.returncode, 1)
        self.assertIn("missing or out of date", result.stderr)
        self.assertEqual(header.read_text(encoding="utf-8"), "stale")


if __name__ == "__main__":
    unittest.main()
