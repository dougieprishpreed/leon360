#!/usr/bin/env python3
"""Lists the fixed GameCube MEM1 addresses in code (comments and strings left out) of a prepared tree.

    mem1_sites.py TREE [EXTRA_DIR ...] > sites.txt

Each line: file:line value context. The MEM1 relocation (tools/prepare.py) rewrites the reviewed ones
(tools/mem1_rules.json)."""
import re
import sys
from pathlib import Path

CONST = re.compile(r"\b0[xX](8[0-2]|[cC][0-2])[0-9a-fA-F]{6}[uUlL]*\b")


def code_only(text):
    """The text with comments and string/char literals blanked (same length, newlines kept)."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:j]))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            out.append("".join(ch if ch == "\n" else " " for ch in text[i:j]))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def sites(root):
    for path in sorted(root.rglob("*")):
        if path.suffix not in (".c", ".cpp", ".h", ".inc", ".hpp") or not path.is_file():
            continue
        text = path.read_text(encoding="utf-8", errors="surrogateescape")
        code = code_only(text)
        lines, codelines = text.split("\n"), code.split("\n")
        for no, line in enumerate(codelines, 1):
            for m in CONST.finditer(line):
                yield path, no, m.group(0), lines[no - 1].strip()


def main():
    for d in sys.argv[1:]:
        root = Path(d)
        for path, no, value, context in sites(root):
            print(f"{path.relative_to(root)}:{no}\t{value}\t{context[:160]}")


if __name__ == "__main__":
    main()
