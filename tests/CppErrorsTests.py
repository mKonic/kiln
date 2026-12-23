"""A mistake in C++ code that uses kiln++ gives one error that says what is wrong."""
from pathlib import Path
import resource
import subprocess
import unittest


INCLUDE = Path(__file__).resolve().parents[1] / 'include'
MEMORY = 4 << 30   # the compiler stops with an error of its own there; one of these takes a tenth of it


def errors(statement):
    code = f'#include <kiln/kiln_m3.hpp>\nusing namespace kpp;\nvoid screen() {{ {statement}; }}\n'
    run = subprocess.run(['clang++', '-std=c++20', '-fsyntax-only', '-w', '-I', str(INCLUDE), '-x', 'c++', '-'], input=code,
                         capture_output=True, text=True, timeout=60, preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_AS, (MEMORY, MEMORY)))
    return [line for line in run.stderr.splitlines() if 'error:' in line or 'LLVM ERROR' in line]


class Callbacks(unittest.TestCase):
    def test_a_function_that_fits(self):
        self.assertEqual(errors('text("a").on_click([] {}); m3::navigation_bar_item(true, [] {}).label([] { m3::text("b"); })'), [])

    def test_a_function_with_other_parameters(self):
        for statement in ('text("a").on_click([](int) {})', 'm3::navigation_bar_item(true, [] {}).label([](auto) {})',
                          'm3::checkbox(true).on_checked_change([] {})'):
            with self.subTest(statement):
                found = errors(statement)
                self.assertEqual(len(found), 1, found)
                self.assertIn('takes other parameters than the callback', found[0])


if __name__ == '__main__':
    unittest.main()
