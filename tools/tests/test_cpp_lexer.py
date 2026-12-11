import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import cpp_lexer


class BlankSpanTests(unittest.TestCase):
    def test_single_line_default_and_custom_fill(self):
        self.assertEqual(cpp_lexer.blank_span("hello"), "     ")
        self.assertEqual(cpp_lexer.blank_span("hello", fill="_"), "_____")

    def test_multiline_preserves_lf_and_custom_fill(self):
        self.assertEqual(cpp_lexer.blank_span("ab\ncde\nf"), "  \n   \n ")
        self.assertEqual(cpp_lexer.blank_span("ab\ncde\nf", fill="_"), "__\n___\n_")

    def test_crlf_preserve_eol_flag(self):
        span = "ab\r\ncde\r\n"
        self.assertEqual(cpp_lexer.blank_span(span, preserve_eol=False), "   \n    \n")
        self.assertEqual(cpp_lexer.blank_span(span, preserve_eol=True), "  \r\n   \r\n")
        self.assertEqual(cpp_lexer.blank_span(span, fill="_", preserve_eol=True), "__\r\n___\r\n")
        self.assertEqual(cpp_lexer.blank_span("x", fill="\\", preserve_eol=True), "\\")
        self.assertEqual(cpp_lexer.blank_span("x\n", fill="\\", preserve_eol=True), "\\\n")
        self.assertEqual(cpp_lexer.blank_span(span, fill="\\", preserve_eol=True), "\\\\\r\n\\\\\\\r\n")


class TokenBeforeTests(unittest.TestCase):
    def test_no_preceding_token_chars(self):
        self.assertEqual(cpp_lexer.token_before(' "hi"', 1, 0), (None, None, 1))
        self.assertEqual(cpp_lexer.token_before('u8"hi"', 2, 2), (None, None, 2))

    def test_prefixes_and_identifiers(self):
        self.assertEqual(cpp_lexer.token_before('u8R"(x)"', 3, 0), (0, "u8R", 3))
        self.assertEqual(cpp_lexer.token_before('fooR"(x)"', 4, 0), (0, "fooR", 4))
        self.assertEqual(cpp_lexer.token_before('foo.R"(x)"', 5, 0), (4, "R", 5))
        self.assertEqual(cpp_lexer.token_before("L'a'", 1, 0), (0, "L", 1))

    def test_digit_separators_and_numeric_suffixes(self):
        self.assertEqual(cpp_lexer.token_before("1'000'000", 1, 0), (0, "1'000'000", 9))
        self.assertEqual(cpp_lexer.token_before("0x1'2", 3, 0), (0, "0x1'2", 5))
        self.assertEqual(cpp_lexer.token_before(".5'6", 2, 0), (0, ".5'6", 4))
        self.assertEqual(cpp_lexer.token_before('123u"x"', 4, 0), (0, "123u", 4))
        self.assertEqual(cpp_lexer.token_before('1.R"(a)"', 3, 0), (0, "1.R", 3))


class ConsumeQuoteTests(unittest.TestCase):
    def test_raw_strings_with_prefixes_and_delimiters(self):
        for prefix in ("R", "u8R", "uR", "UR", "LR"):
            text = f'{prefix}"del(a"b)del" + 1'
            quote_pos = len(prefix)
            self.assertEqual(cpp_lexer.consume_quote(text, quote_pos, 0), (0, len(prefix) + 13, True))

    def test_unclosed_raw_string_falls_back_to_string(self):
        text = 'u8R"a(b)c" tail'
        self.assertEqual(cpp_lexer.consume_quote(text, 3, 0), (3, 10, True))

    def test_strings_chars_and_escapes(self):
        text = r'u8"a\"b\\c" + ' + "L'\\'' + 'z'"
        self.assertEqual(cpp_lexer.consume_quote(text, 2, 0), (0, 11, True))
        char_pos = text.index("'")
        self.assertEqual(cpp_lexer.consume_quote(text, char_pos, 11), (char_pos - 1, char_pos + 4, True))

    def test_digit_separators_and_unclosed_quotes(self):
        self.assertEqual(cpp_lexer.consume_quote("int n = 1'000'000;", 9, 0), (9, 17, False))
        self.assertEqual(cpp_lexer.consume_quote('x = "unclosed', 4, 0), (4, 5, False))
        self.assertEqual(cpp_lexer.consume_quote("x = 'unclosed", 4, 0), (4, 5, False))


class ScanCppTests(unittest.TestCase):
    def test_comments_and_preserve_comments(self):
        text = 'int a = 1; // line\n/* block\ncomment */ auto s = "hi";\n'
        blanked = cpp_lexer.scan_cpp(text)
        self.assertEqual(blanked, "int a = 1;        \n        \n           auto s =     ;\n")
        preserved = cpp_lexer.scan_cpp(text, preserve_comments=True)
        self.assertEqual(preserved, "int a = 1; // line\n/* block\ncomment */ auto s =     ;\n")

    def test_unclosed_block_comment_matches_cpp_token(self):
        text = 'auto a = "x"; /* unclosed // line\nauto b = "y";'
        expected = cpp_lexer.CPP_TOKEN.sub(
            lambda m: m.group() if m.group("code") else cpp_lexer.blank_span(m.group()),
            text,
        )
        self.assertEqual(cpp_lexer.scan_cpp(text), expected)

    def test_selective_literal_blanking_skips_comment_markers_in_kept_literals(self):
        text = 'auto s = "// not comment"; auto r = u8R"d(/* raw */)d"; char c = \'/\'; // real\n'
        keep_strings = cpp_lexer.scan_cpp(text, blank_strings=False, blank_raw=True, blank_chars=True)
        self.assertIn('"// not comment"', keep_strings)
        self.assertNotIn("/* raw */", keep_strings)
        self.assertNotIn("'/'", keep_strings)
        self.assertNotIn("// real", keep_strings)

        keep_strings_and_chars = cpp_lexer.scan_cpp(text, blank_strings=False, blank_raw=True, blank_chars=False)
        self.assertIn('"// not comment"', keep_strings_and_chars)
        self.assertIn("'/'", keep_strings_and_chars)
        self.assertNotIn("/* raw */", keep_strings_and_chars)

        comments_only = cpp_lexer.scan_cpp(text, blank_strings=False, blank_raw=False, blank_chars=False)
        self.assertIn('"// not comment"', comments_only)
        self.assertIn('u8R"d(/* raw */)d"', comments_only)
        self.assertIn("'/'", comments_only)
        self.assertNotIn("// real", comments_only)

    def test_crlf_preserve_eol_and_keep_newlines(self):
        text = 'int a = 1; // c\r\n/* x\r\ny */ auto r = R"(1\r\n2)";\r\n'
        default_out = cpp_lexer.scan_cpp(text)
        self.assertEqual(default_out, "int a = 1;      \n     \n     auto r =      \n   ;\r\n")

        eol_out = cpp_lexer.scan_cpp(text, preserve_eol=True)
        self.assertEqual(eol_out, "int a = 1;     \r\n    \r\n     auto r =     \r\n   ;\r\n")

        flat_out = cpp_lexer.scan_cpp(text, keep_newlines=False)
        self.assertEqual(flat_out, "int a = 1;      \n           auto r =          ;\r\n")

    def test_splice_continuations(self):
        text = 'int x = 1; \\\n// comment\\\r\ncontinued\nint y = 2;\n'
        spliced = cpp_lexer.scan_cpp(text, splice_continuations=True)
        self.assertIn("int x = 1; ", spliced)
        self.assertNotIn("continued", spliced)
        self.assertIn("int y = 2;", spliced)

        unspliced = cpp_lexer.scan_cpp(text, splice_continuations=False)
        self.assertIn("continued", unspliced)

    def test_literal_modes(self):
        text = 'auto a = u8R"(line1\nline2)"; auto b = L"hi"; char c = \'x\';\n'
        self.assertEqual(
            cpp_lexer.scan_cpp(text, literal_mode="literal"),
            "auto a = LITERAL; auto b = LITERAL; char c = LITERAL;\n",
        )
        self.assertEqual(
            cpp_lexer.scan_cpp(text, literal_mode="literal_lines"),
            "auto a = LITERAL\n; auto b = LITERAL; char c = LITERAL;\n",
        )
        self.assertEqual(
            cpp_lexer.scan_cpp(text, literal_mode="empty_string"),
            'auto a = ""        \n       ; auto b = ""   ; char c = "" ;\n',
        )
        with self.assertRaises(ValueError):
            cpp_lexer.scan_cpp(text, literal_mode="invalid")

    def test_directive_triggers(self):
        directive_tail = re.compile(r'(?://[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\\n])*"|[^\n])*')
        all_directives = re.compile(r'^[ \t]*#|//|/\*|"|\'', re.M)
        non_define = re.compile(r'^[ \t]*#(?![ \t]*define\b)|//|/\*|"|\'', re.M)
        text = '#include "foo.h"\n#define FOO(x) int x()\nint ok = 1;\n'

        masked_all = cpp_lexer.scan_cpp(text, trigger_re=all_directives, directive_tail_re=directive_tail)
        self.assertNotIn("#include", masked_all)
        self.assertNotIn("#define", masked_all)
        self.assertIn("int ok = 1;", masked_all)

        masked_non_define = cpp_lexer.scan_cpp(text, trigger_re=non_define, directive_tail_re=directive_tail)
        self.assertNotIn("#include", masked_non_define)
        self.assertIn("#define FOO(x) int x()", masked_non_define)
        self.assertIn("int ok = 1;", masked_non_define)

    def test_zero_width_directive_trigger_raises(self):
        with self.assertRaises(ValueError):
            cpp_lexer.scan_cpp("#", trigger_re=re.compile(r"(?=#)"))
        with self.assertRaises(ValueError):
            cpp_lexer.scan_cpp("#", trigger_re=re.compile(r"(?=#)"), directive_tail_re=re.compile(r""))
        masked = cpp_lexer.scan_cpp("#define X 1\nint ok = 1;\n", trigger_re=re.compile(r"(?=#)"), directive_tail_re=re.compile(r"[^\n]+"))
        self.assertNotIn("#define", masked)
        self.assertIn("int ok = 1;", masked)

    def test_parity_with_cpp_token_on_digit_separators_and_raw_strings(self):
        samples = [
            'int n = 1\'000\'000; auto s = u8R"d(foo("bar"))d"; // c\r\nint k = 0x1\'2;\n',
            'char c = L\'x\'; /* block\nline */ auto w = u"wide\\"str";\n',
            'fooR"(not raw)" + R"(is raw)" + 123u"lit" + .5\'6;\n',
        ]
        for sample in samples:
            expected_blank = cpp_lexer.CPP_TOKEN.sub(
                lambda m: m.group() if m.group("code") else cpp_lexer.blank_span(m.group()),
                sample,
            )
            expected_empty = cpp_lexer.CPP_TOKEN.sub(
                lambda m: m.group()
                if m.group("code")
                else (cpp_lexer.blank_span(m.group()) if m.group("comment") else '""' + cpp_lexer.blank_span(m.group())[2:]),
                sample,
            )
            self.assertEqual(cpp_lexer.scan_cpp(sample), expected_blank)
            self.assertEqual(cpp_lexer.scan_cpp(sample, literal_mode="empty_string"), expected_empty)


if __name__ == "__main__":
    unittest.main()
