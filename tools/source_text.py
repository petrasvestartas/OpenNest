"""Source code as the checks read it: every call on one line, however the formatter breaks it."""

import re

TOKEN = re.compile(
    r'//[^\n]*|/\*.*?\*/|@?"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])\'|\s*\n\s*|[()]', re.S
)


def calls_on_one_line(text):
    """The text without the line breaks inside round brackets and before a dot. A line comment keeps its line break."""
    depth = 0
    after_comment = False

    def token(match):
        nonlocal depth, after_comment
        found = match[0]

        if found.isspace() and not after_comment:
            following = text[match.end() : match.end() + 1]

            if (
                following == "."
                or depth > 0
                and (following == ")" or text[match.start() - 1] == "(")
            ):
                return ""

            return " " if depth > 0 else found

        after_comment = found.startswith("//")

        if found == "(":
            depth += 1
        elif found == ")":
            depth -= 1

        return found

    return TOKEN.sub(token, text)
