"""Unit tests for the scoped API inventory; no upstream checkout required."""

from contextlib import contextmanager, redirect_stdout
import io
from pathlib import Path
import runpy
import sys
import tempfile
import unittest
from unittest.mock import patch


AUDIT = Path(__file__).resolve().parent.parent / "tools" / "api-audit"


@contextmanager
def fixture_root():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / "tools").mkdir()
        # The audit loads the upstream registry even when these tests supply local API dumps.
        (root / "tools/upstreams.toml").write_text("[androidx]\n[media3]\n")
        yield root


class ScopeTests(unittest.TestCase):
    def test_scope_does_not_accept_unrelated_definitions_or_renames(self):
        main = runpy.run_path(str(AUDIT))["main"]
        with fixture_root() as root:
            for directory in ("core/src/local", "foundation/src/unrelated", "androidx/probe/api"):
                (root / directory).mkdir(parents=True)
            (root / "core/src/local/Probe.h").write_text("struct Probe {};\n")
            (root / "foundation/src/unrelated/Other.h").write_text("struct Accidental {}; void UnrelatedHook();\n")
            (root / "androidx/probe/api/current.txt").write_text(
                "  public final class Probe {\n    method public void trigger();\n  }\n"
                "  public final class Accidental {\n  }\n"
            )
            (root / "tools/api-audit.toml").write_text(
                'modules = ["probe"]\n[header_scopes]\nprobe = ["core/src/local"]\n'
                '[renamed]\n"Probe.trigger" = "UnrelatedHook"\n'
            )

            def report(*args):
                output = io.StringIO()
                argv = [str(AUDIT), "--androidx", str(root / "androidx"), *args]
                with patch.dict(main.__globals__, ROOT=str(root)), patch.object(sys, "argv", argv), redirect_stdout(output):
                    main()
                return output.getvalue()

            self.assertIn("0 names without a kiln counterpart", report())
            scoped = report("--scoped")
            self.assertIn("Accidental: Accidental", scoped)
            self.assertIn("Probe.trigger (renamed to UnrelatedHook)", scoped)
            self.assertIn("2 names without a kiln counterpart", scoped)

    def test_nested_rename_does_not_apply_to_another_outer_type(self):
        main = runpy.run_path(str(AUDIT))["main"]
        with fixture_root() as root:
            for directory in ("core/src", "androidx/probe/api"):
                (root / directory).mkdir(parents=True)
            (root / "core/src/Probe.h").write_text("void MakeOne();\nstruct One {};\nstruct Two {};\n")
            (root / "androidx/probe/api/current.txt").write_text(
                "  public final class One {\n  }\n  public final class One.Factory {\n  }\n"
                "  public final class Two {\n  }\n  public final class Two.Factory {\n  }\n"
            )
            (root / "tools/api-audit.toml").write_text(
                'modules = ["probe"]\n[header_scopes]\nprobe = ["core/src"]\n'
                '[renamed]\n"One.Factory" = "MakeOne"\n'
            )
            output = io.StringIO()
            argv = [str(AUDIT), "--scoped", "--androidx", str(root / "androidx")]
            with patch.dict(main.__globals__, ROOT=str(root)), patch.object(sys, "argv", argv), redirect_stdout(output):
                main()
            report = output.getvalue()
            self.assertNotIn("One::Factory", report)
            self.assertIn("Two: Two::Factory", report)
            self.assertIn("1 names without a kiln counterpart", report)

    def test_facade_qualified_rename_stays_in_its_file(self):
        main = runpy.run_path(str(AUDIT))["main"]
        with fixture_root() as root:
            for directory in ("core/src", "androidx/probe/api"):
                (root / directory).mkdir(parents=True)
            (root / "core/src/Probe.h").write_text("int operator_minus;\n")
            (root / "androidx/probe/api/current.txt").write_text(
                "  public final class OneKt {\n    method public static int minus(int a);\n  }\n"
                "  public final class TwoKt {\n    method public static int minus(int a);\n  }\n"
            )
            (root / "tools/api-audit.toml").write_text(
                'modules = ["probe"]\n[header_scopes]\nprobe = ["core/src"]\n'
                '[renamed]\n"One.kt.minus" = "operator_minus"\n'
            )
            output = io.StringIO()
            argv = [str(AUDIT), "--scoped", "--androidx", str(root / "androidx")]
            with patch.dict(main.__globals__, ROOT=str(root)), patch.object(sys, "argv", argv), redirect_stdout(output):
                main()
            report = output.getvalue()
            self.assertNotIn("One.kt: minus", report)
            self.assertIn("Two.kt: minus", report)
            self.assertIn("1 names without a kiln counterpart", report)

    def test_module_qualified_rename_applies_to_its_module_only(self):
        main = runpy.run_path(str(AUDIT))["main"]
        with fixture_root() as root:
            for directory in ("core/src/a", "core/src/b", "androidx/a/api", "androidx/b/api"):
                (root / directory).mkdir(parents=True)
            (root / "core/src/a/A.h").write_text("struct AlignmentH {};\n")
            (root / "core/src/b/B.h").write_text("enum class HorizontalAlignment {};\n")
            for module in ("a", "b"):
                (root / f"androidx/{module}/api/current.txt").write_text("  public static interface Alignment.Horizontal {\n  }\n")
            (root / "tools/api-audit.toml").write_text(
                'modules = ["a", "b"]\n[header_scopes]\na = ["core/src/a"]\nb = ["core/src/b"]\n'
                '[renamed]\n"Alignment.Horizontal" = "AlignmentH"\n"b:Alignment.Horizontal" = "HorizontalAlignment"\n'
            )
            output = io.StringIO()
            argv = [str(AUDIT), "--scoped", "--androidx", str(root / "androidx")]
            with patch.dict(main.__globals__, ROOT=str(root)), patch.object(sys, "argv", argv), redirect_stdout(output):
                main()
            self.assertIn("0 names without a kiln counterpart", output.getvalue())

    def test_scope_selects_directories_globs_and_exact_headers(self):
        audit = runpy.run_path(str(AUDIT))
        root = AUDIT.parent.parent
        included = ["core/src/core.h", "ui/deep/Match.h", "ui/root.h"]
        excluded = ["core/src2/neighbor.h", "ui/deep/Unmatched.h", "ui/root.hpp"]
        headers = {str(root / name): ("", set()) for name in included + excluded}
        actual = audit["module_headers"](headers, ["core/src", "ui/*/Match.h", "ui/root.h"])
        self.assertEqual(set(actual), {str(root / name) for name in included})
        with self.assertRaisesRegex(ValueError, "matches no headers"):
            audit["module_headers"](headers, ["typo"])


if __name__ == "__main__":
    unittest.main()
