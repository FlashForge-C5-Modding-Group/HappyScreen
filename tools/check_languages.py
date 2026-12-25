#!/usr/bin/env python3
"""Checks every language file against the English keys in it.json:
same keys and same {} placeholders."""
import json
import pathlib
import re
import sys

LANGUAGES = pathlib.Path(__file__).resolve().parent.parent / "languages"
NAME_KEY = "_language"


def placeholders(text):
    return re.findall(r"\{[^}]*\}", text)


def main():
    source = json.loads((LANGUAGES / "it.json").read_text(encoding="utf-8"))
    english = {k: k for k in source if k != NAME_KEY}

    problems = []
    for path in sorted(LANGUAGES.glob("*.json")):
        table = json.loads(path.read_text(encoding="utf-8"))
        if NAME_KEY not in table:
            problems.append(f"{path.name}: missing {NAME_KEY}")
        table.pop(NAME_KEY, None)
        for key in english.keys() - table.keys():
            problems.append(f"{path.name}: missing {key!r}")
        for key in table.keys() - english.keys():
            problems.append(f"{path.name}: unknown {key!r}")
        for key, value in table.items():
            if placeholders(key) != placeholders(value):
                problems.append(f"{path.name}: placeholders differ in {key!r}")

    # the text in the code is English for neither country until i18n.cpp says so
    spelt = (LANGUAGES.parent / "src/i18n.cpp").read_text(encoding="utf-8")
    for key in english:
        if re.search(r"colou?r|gr[ea]y|cent(er|re)|cancell?ed", key, re.I) and f'{{"{key}", ' not in spelt:
            problems.append(f"i18n.cpp: no American or Canadian spelling of {key!r}")
    for key in re.findall(r'^  \{"([^"]+)", "[^"]+"\},$', spelt, re.M):
        if key not in english:
            problems.append(f"i18n.cpp: unknown {key!r}")

    print("\n".join(problems) or f"{len(english)} strings OK")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
