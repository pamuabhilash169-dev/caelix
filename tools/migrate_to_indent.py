#!/usr/bin/env python3
"""Convert Caelix programs written with 'end' (versions before 3.0) to the indentation-based syntax.

    python3 tools/migrate_to_indent.py old.clx            # prints the converted program
    python3 tools/migrate_to_indent.py -w a.clx b.clx     # rewrites the files in place (keeps a.clx.bak)

What it does: removes 'end' lines, re-indents every block with 2 spaces per level, renames 'loop' to 'forever',
turns 'else if' into 'elif', and writes 'pass' into blocks that were empty. Strings, comments and multi-line
expressions are left alone. It does not change 'say' (renamed to 'display' in 1.3.1); do that first with
    sed -i 's/^\\(\\s*\\)say\\b/\\1display/' file.clx
"""
import re
import sys

OPENERS = {"if", "while", "for", "repeat", "loop", "forever", "function", "class", "try"}
MIDDLES = {"elif", "else", "catch"}
INDENT = "  "


def scan(line, state):
    """Advance the multi-line state (in block comment / string / bracket depth) over one physical line."""
    in_comment, quote, depth = state
    i, n = 0, len(line)
    while i < n:
        c = line[i]
        if in_comment:
            if line.startswith("*/", i):
                in_comment = False
                i += 2
                continue
            i += 1
            continue
        if quote:
            if c == "\\":
                i += 2
                continue
            if c == quote:
                quote = None
            i += 1
            continue
        if line.startswith("//", i):
            break
        if line.startswith("/*", i):
            in_comment = True
            i += 2
            continue
        if c in "\"'":
            quote = c
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            depth = max(0, depth - 1)
        i += 1
    return (in_comment, quote, depth)


def leading_width(line):
    width = 0
    for ch in line:
        if ch == " ":
            width += 1
        elif ch == "\t":
            width += 4
        else:
            break
    return width


END_LINE = re.compile(r"(?m)^[ \t]*end[ \t]*(//.*)?$")


def is_old_style(text):
    """Old-style programs close every block with an 'end' line; new-style ones never contain one."""
    return END_LINE.search(text) is not None


def convert(text):
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    if not is_old_style(text):
        return text                     # nothing to do: already indentation-based (or has no blocks)
    lines = text.split("\n")
    trailing_newline = text.endswith("\n")
    if trailing_newline:
        lines = lines[:-1]

    out = []
    depth = 0                # open blocks
    state = (False, None, 0)
    stmt_old_indent = 0      # original indentation of the statement being continued
    stmt_new_indent = 0
    pending_empty = False    # the last statement emitted was a block header with nothing under it yet

    for raw in lines:
        in_comment, quote, brackets = state
        if in_comment or quote or brackets > 0:           # continuation of a multi-line construct
            extra = max(0, leading_width(raw) - stmt_old_indent)
            if quote:                                      # inside a multi-line string: keep the text exactly
                out.append(raw)
            else:
                out.append(" " * (stmt_new_indent + extra) + raw.strip() if raw.strip() else "")
            state = scan(raw, state)
            continue

        stripped = raw.strip()
        if not stripped:
            out.append("")
            continue
        if stripped.startswith("//"):
            out.append(INDENT * depth + stripped)
            continue

        m = re.match(r"[A-Za-z_][A-Za-z0-9_]*", stripped)
        word = m.group(0) if m else ""
        rest_is_empty = stripped[len(word):].strip() == "" or stripped[len(word):].strip().startswith("//")

        if word == "end" and rest_is_empty:
            if pending_empty:
                out.append(INDENT * depth + "pass")
            depth = max(0, depth - 1)
            pending_empty = False
            state = scan(raw, state)
            continue

        if word == "loop" and rest_is_empty:
            stripped = "forever" + stripped[len("loop"):]
            word = "forever"
        if word == "else" and re.match(r"else\s+if\b", stripped):
            stripped = "elif" + stripped[len("else"):].lstrip()[len("if"):]
            word = "elif"

        if word in MIDDLES:
            if pending_empty:
                out.append(INDENT * depth + "pass")
            level = max(0, depth - 1)
            pending_empty = True
        elif word in OPENERS:
            level = depth
            depth += 1
            pending_empty = True
        else:
            level = depth
            pending_empty = False

        stmt_old_indent = leading_width(raw)
        stmt_new_indent = len(INDENT) * level
        out.append(INDENT * level + stripped)
        state = scan(raw, state)

    result = "\n".join(out)
    if trailing_newline:
        result += "\n"
    return result


def main(argv):
    write = False
    files = []
    for a in argv[1:]:
        if a in ("-w", "--write"):
            write = True
        elif a in ("-h", "--help"):
            print(__doc__)
            return 0
        else:
            files.append(a)
    if not files:
        sys.stdout.write(convert(sys.stdin.read()))
        return 0
    for path in files:
        with open(path, encoding="utf-8") as f:
            original = f.read()
        converted = convert(original)
        if write and converted == original.replace("\r\n", "\n").replace("\r", "\n"):
            print("unchanged", path, "(no 'end' lines: already in the new syntax)")
            continue
        if write:
            with open(path + ".bak", "w", encoding="utf-8", newline="\n") as f:
                f.write(original)
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(converted)
            print("converted", path)
        else:
            sys.stdout.write(converted)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
