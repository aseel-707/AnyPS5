import re

CPP_TOKEN = re.compile(
    r'(?P<comment>//[^\n]*|/\*[\s\S]*?\*/)'
    r'|(?P<raw>(?:u8|u|U|L)?R"(?P<delimiter>[^\s()\\]{0,16})\([\s\S]*?\)(?P=delimiter)")'
    r'|(?P<string>(?:u8|u|U|L)?"(?:\\[\s\S]|[^"\\])*")'
    r"|(?P<char>(?:u8|u|U|L)?'(?:\\[\s\S]|[^'\\])*')"
    r"|(?P<code>(?:[0-9]|\.[0-9])[A-Za-z0-9_.']*|[A-Za-z_][A-Za-z0-9_]*|\S)")
NON_CODE_TRIGGER = re.compile(r'//|/\*|"|\'')
RAW_BODY = re.compile(r'"(?P<delimiter>[^\s()\\]{0,16})\([\s\S]*?\)(?P=delimiter)"')
RAW_HEAD = re.compile(r'"(?P<delimiter>[^\s()\\]{0,16})\(')
STRING_BODY = re.compile(r'"(?:\\[\s\S]|[^"\\])*"')
CHAR_BODY = re.compile(r"'(?:\\[\s\S]|[^'\\])*'")
CODE_TOKEN = re.compile(r"(?:[0-9]|\.[0-9])[A-Za-z0-9_.']*|[A-Za-z_][A-Za-z0-9_]*|\S")
PRE_TOKEN_CHARS = frozenset("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.'")
STRING_PREFIXES = frozenset(("u8", "u", "U", "L"))
RAW_PREFIXES = frozenset(("R", "u8R", "uR", "UR", "LR"))
NON_EOL = re.compile(r"[^\r\n]")
_LITERAL_MODES = frozenset(("blank", "literal", "literal_lines", "empty_string"))


def blank_span(span, fill=" ", preserve_eol=False):
    if preserve_eol:
        if "\n" not in span and "\r" not in span:
            return fill * len(span)
        return NON_EOL.sub(lambda _: fill, span)
    if "\n" not in span:
        return fill * len(span)
    return "\n".join(fill * len(line) for line in span.split("\n"))


def token_before(text, index, floor):
    scan_start = index
    while scan_start > floor and text[scan_start - 1] in PRE_TOKEN_CHARS:
        scan_start -= 1
    if scan_start == index:
        return None, None, index
    for token in CODE_TOKEN.finditer(text, scan_start):
        if token.start() >= index:
            break
        if token.end() > index:
            return token.start(), token.group(), token.end()
        if token.end() == index:
            return token.start(), token.group(), index
    return None, None, index


def consume_quote(text, start, floor):
    tok_start, tok_text, tok_end = token_before(text, start, floor)
    if tok_end > start:
        return start, tok_end, False
    if text[start] == '"':
        if tok_text in RAW_PREFIXES:
            head = RAW_HEAD.match(text, start)
            if head is not None:
                closing = ")" + head.group("delimiter") + '"'
                close_pos = text.find(closing, head.end())
                if close_pos >= 0:
                    return tok_start, close_pos + len(closing), True
        str_match = STRING_BODY.match(text, start)
        if str_match is not None:
            lit_start = tok_start if tok_text in STRING_PREFIXES else start
            return lit_start, str_match.end(), True
        return start, start + 1, False
    char_match = CHAR_BODY.match(text, start)
    if char_match is not None:
        lit_start = tok_start if tok_text in STRING_PREFIXES else start
        return lit_start, char_match.end(), True
    return start, start + 1, False


def _replace_literal(text, start, end, literal_mode, preserve_eol, keep_newlines):
    if literal_mode == "blank":
        if not keep_newlines:
            return " " * (end - start)
        return blank_span(text[start:end], preserve_eol=preserve_eol)
    if literal_mode == "literal":
        return "LITERAL"
    if literal_mode == "literal_lines":
        return "LITERAL" + "\n" * text.count("\n", start, end)
    blanked = blank_span(text[start:end], preserve_eol=preserve_eol) if keep_newlines else " " * (end - start)
    return '""' + blanked[2:]


def scan_cpp(
    text,
    *,
    preserve_comments=False,
    blank_strings=True,
    blank_raw=True,
    blank_chars=True,
    preserve_eol=False,
    keep_newlines=True,
    splice_continuations=False,
    literal_mode="blank",
    trigger_re=None,
    directive_tail_re=None,
):
    if literal_mode not in _LITERAL_MODES:
        raise ValueError(f"unknown literal_mode: {literal_mode!r}")
    if splice_continuations:
        if "\\\n" in text:
            text = text.replace("\\\n", "")
        if "\\\r\n" in text:
            text = text.replace("\\\r\n", "")
    active_trigger = NON_CODE_TRIGGER if trigger_re is None else trigger_re
    if trigger_re is None and "/" not in text and '"' not in text and "'" not in text:
        return text
    out = []
    pos = 0
    cursor = 0
    floor = 0
    no_block_close = False
    length = len(text)
    search = active_trigger.search
    while cursor < length:
        trigger = search(text, cursor)
        if trigger is None:
            break
        index = trigger.start()
        token = trigger.group()
        if token == "//":
            end = text.find("\n", index + 2)
            if end == -1:
                end = length
            if not preserve_comments:
                out.append(text[pos:index])
                if keep_newlines and preserve_eol:
                    out.append(blank_span(text[index:end], preserve_eol=True))
                else:
                    out.append(" " * (end - index))
                pos = end
            cursor = floor = end
        elif token == "/*":
            if no_block_close:
                cursor = floor = index + 2
                continue
            close = text.find("*/", index + 2)
            if close == -1:
                no_block_close = True
                cursor = floor = index + 2
                continue
            end = close + 2
            if not preserve_comments:
                out.append(text[pos:index])
                if keep_newlines:
                    out.append(blank_span(text[index:end], preserve_eol=preserve_eol))
                else:
                    out.append(" " * (end - index))
                pos = end
            cursor = floor = end
        elif token == '"':
            tok_start, tok_text, tok_end = token_before(text, index, floor)
            if tok_end > index:
                cursor = floor = tok_end
                continue
            if tok_text in RAW_PREFIXES:
                head = RAW_HEAD.match(text, index)
                if head is not None:
                    closing = ")" + head.group("delimiter") + '"'
                    close_pos = text.find(closing, head.end())
                    if close_pos >= 0:
                        end = close_pos + len(closing)
                        if blank_raw:
                            out.append(text[pos:tok_start])
                            out.append(_replace_literal(text, tok_start, end, literal_mode, preserve_eol, keep_newlines))
                            pos = end
                        cursor = floor = end
                        continue
            str_match = STRING_BODY.match(text, index)
            if str_match is not None:
                start = tok_start if tok_text in STRING_PREFIXES else index
                end = str_match.end()
                if blank_strings:
                    out.append(text[pos:start])
                    out.append(_replace_literal(text, start, end, literal_mode, preserve_eol, keep_newlines))
                    pos = end
                cursor = floor = end
            else:
                cursor = floor = index + 1
        elif token == "'":
            tok_start, tok_text, tok_end = token_before(text, index, floor)
            if tok_end > index:
                cursor = floor = tok_end
                continue
            char_match = CHAR_BODY.match(text, index)
            if char_match is not None:
                start = tok_start if tok_text in STRING_PREFIXES else index
                end = char_match.end()
                if blank_chars:
                    out.append(text[pos:start])
                    out.append(_replace_literal(text, start, end, literal_mode, preserve_eol, keep_newlines))
                    pos = end
                cursor = floor = end
            else:
                cursor = floor = index + 1
        else:
            tail = directive_tail_re.match(text, trigger.end()) if directive_tail_re is not None else None
            end = tail.end() if tail is not None else trigger.end()
            if end <= index:
                raise ValueError("trigger_re matched zero-width directive span")
            out.append(text[pos:index])
            if keep_newlines:
                out.append(blank_span(text[index:end], preserve_eol=preserve_eol))
            else:
                out.append(" " * (end - index))
            pos = cursor = floor = end
    if not out:
        return text
    out.append(text[pos:])
    return "".join(out)
