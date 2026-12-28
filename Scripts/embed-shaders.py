#!/usr/bin/env python3
"""Embeds WGSL or GLSL shader files into a C++ translation unit, optionally stripping comments and whitespace."""

import argparse
import pathlib
import re


def strip_wgsl_comments(source: str) -> str:
    out = []
    index = 0
    length = len(source)
    depth = 0
    while index < length:
        pair = source[index:index + 2]
        if depth == 0:
            if pair == "//":
                index += 2
                while index < length and source[index] != "\n":
                    index += 1
                continue
            if pair == "/*":
                depth = 1
                index += 2
                out.append(" ")
                continue
            out.append(source[index])
            index += 1
        else:
            if pair == "/*":
                depth += 1
                index += 2
            elif pair == "*/":
                depth -= 1
                index += 2
            else:
                if source[index] == "\n":
                    out.append("\n")
                index += 1
    if depth != 0:
        raise ValueError("unterminated block comment in shader")
    return "".join(out)


def minify_wgsl(source: str) -> str:
    uncommented = strip_wgsl_comments(source)
    lines = []
    for raw_line in uncommented.splitlines():
        collapsed = re.sub(r"[ \t]+", " ", raw_line).strip()
        if not collapsed:
            continue
        if not collapsed.startswith("#"):
            collapsed = re.sub(r" ?([{}()\[\],;:]) ?", r"\1", collapsed)
        lines.append(collapsed)
    return ("\n".join(lines) + "\n") if lines else ""


def raw_string_literal(text: str, delimiter: str = "IPR_WGSL", chunk: int = 16000) -> str:
    """A raw string literal, split into concatenated pieces MSVC accepts (its literal limit is 64 KiB)."""
    if len(text) <= chunk:
        return f'R"{delimiter}({text}){delimiter}"'
    pieces = []
    buffer = ""
    for line in text.splitlines(keepends=True):
        while len(line) > chunk:
            if buffer:
                pieces.append(buffer)
                buffer = ""
            pieces.append(line[:chunk])
            line = line[chunk:]
        if buffer and len(buffer) + len(line) > chunk:
            pieces.append(buffer)
            buffer = ""
        buffer += line
    if buffer:
        pieces.append(buffer)
    return " ".join(f'R"{delimiter}({piece}){delimiter}"' for piece in pieces)


def write_if_changed(path: pathlib.Path, content: str) -> None:
    encoded = content.encode("utf-8")
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.is_file() or path.read_bytes() != encoded:
        path.write_bytes(encoded)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--header", required=True, help="header path to #include")
    parser.add_argument("--namespace", required=True, help="enclosing C++ namespace")
    parser.add_argument("--output", type=pathlib.Path, required=True, help="generated .cpp path")
    parser.add_argument("--strip", action="store_true", help="strip comments and redundant whitespace")
    parser.add_argument("shaders", nargs="+", help="<variable>=<shader-path> pairs")
    arguments = parser.parse_args()

    definitions = []
    for item in arguments.shaders:
        separator = item.find("=")
        if separator <= 0:
            raise SystemExit(f"embed-shaders.py: invalid shader specification {item!r}")
        variable = item[:separator]
        shader_path = pathlib.Path(item[separator + 1:])
        text = shader_path.read_text(encoding="utf-8")
        if arguments.strip:
            text = minify_wgsl(text)
        definitions.append(f"const char *const {variable} = {raw_string_literal(text)};\n")

    body = (
        f'#include "{arguments.header}"\n\n'
        f"namespace {arguments.namespace} {{\n\n"
        + "\n".join(definitions)
        + f"\n}} // namespace {arguments.namespace}\n"
    )
    write_if_changed(arguments.output, body)


if __name__ == "__main__":
    main()
