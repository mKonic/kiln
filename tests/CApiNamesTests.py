"""Exercise the public C name check without editing the real headers or baseline."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import runpy
import sys
import tempfile
import unittest
from unittest.mock import patch


TOOL = Path(__file__).resolve().parents[1] / 'tools/capi-names'
HEADER = '''#include <stddef.h>
#define KILN_LIMIT 5
typedef enum kiln_side { KILN_SIDE_LEFT = 1, KILN_SIDE_RIGHT = 2 } kiln_side;
typedef struct kiln_options { size_t size; int x, y; } kiln_options;
typedef struct kiln_fn { void (*call)(void* user); void* user; void (*drop)(void* user); } kiln_fn;
void kiln_draw(const kiln_options* options, kiln_fn done);
'''


class Names(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        root = Path(folder.name)
        include = root / 'include/kiln'
        include.mkdir(parents=True)
        self.api = include / 'api.txt'
        self.header = include / 'kiln.h'
        self.main = runpy.run_path(str(TOOL))['main']
        self.main.__globals__.update(ROOT=root, PUBLISHED=self.api)
        self.header.write_text(HEADER)
        self.run_tool('--accept')

    def run_tool(self, *args):
        with patch.object(sys, 'argv', [str(TOOL), *args]), redirect_stdout(StringIO()):
            self.main()

    def test_incompatible_edits_cannot_be_accepted_by_accident(self):
        original = self.api.read_bytes()
        for old, new in [('#define KILN_LIMIT 5', ''), ('void kiln_draw', 'int kiln_draw'),
                         ('x, y', 'y, x'), ('KILN_SIDE_RIGHT = 2', 'KILN_SIDE_RIGHT = 3'),
                         ('(*call)(void* user)', '(*call)(void* user, int x)'),
                         ('void* user; void', 'void* user; int extra; void'),
                         ('kiln_draw', 'kiln_draw_get_value')]:
            with self.subTest(old=old):
                self.header.write_text(HEADER.replace(old, new))
                with self.assertRaises(SystemExit):
                    self.run_tool('--accept')
                self.assertEqual(self.api.read_bytes(), original)

    def test_new_names_follow_the_rules_even_before_release(self):
        for addition in ['void kiln_get_title(void);', 'void kiln_set_title(int x);',
                         'int kiln_book_page_count(void); int kiln_book_page(int book, int index);',
                         'typedef struct kiln_fn_big { void (*call)(void* user, int a, int b, int c, int d); } kiln_fn_big;']:
            with self.subTest(addition=addition):
                self.header.write_text(HEADER + addition)
                with self.assertRaises(SystemExit):
                    self.run_tool('--accept', '--break')

    def test_fixed_size_values_cannot_grow_even_at_the_end(self):
        self.header.write_text(HEADER.replace('void* user); }', 'void* user); int extra; }'))
        with self.assertRaisesRegex(SystemExit, 'no leading size'):
            self.run_tool('--accept')

    def test_items_of_a_list_cannot_grow_until_the_library_steps_by_their_size(self):
        for use in ['typedef struct kiln_all { const kiln_options* items; size_t count; } kiln_all;',
                    'typedef struct kiln_page { size_t size; const kiln_options* parts; size_t parts_count; } kiln_page;',
                    'void kiln_draw_all(const kiln_options* items, size_t count);']:
            with self.subTest(use=use):
                self.header.write_text(HEADER + use)
                self.run_tool('--accept', '--break')
                self.header.write_text(HEADER.replace('x, y', 'x, y, z') + use)
                with self.assertRaisesRegex(SystemExit, 'passed in lists'):
                    self.run_tool('--accept')
                with patch.dict(self.main.__globals__, STEPPED=('kiln_options',)):
                    self.run_tool('--accept')
                self.header.write_text(HEADER)
                self.run_tool('--accept', '--break')

    def test_parameter_names_are_free_but_additions_need_review(self):
        self.header.write_text(HEADER.replace('kiln_fn done', 'kiln_fn callback'))
        self.run_tool('--check')
        self.header.write_text(HEADER.replace('x, y', 'x, y, z').replace('RIGHT = 2', 'RIGHT = 2, KILN_SIDE_TOP'))
        with self.assertRaises(SystemExit):
            self.run_tool('--check')
        self.run_tool('--accept')
        self.run_tool('--check')


if __name__ == '__main__':
    unittest.main()
