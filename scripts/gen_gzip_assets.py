#!/usr/bin/env python3
"""Pre-compress the web UI text assets (HTML/CSS/JS) into gzipped PROGMEM byte
arrays, so the scanner serves them with `Content-Encoding: gzip` (~70% smaller).

Runs as a PlatformIO `pre:` build hook. The readable source of truth stays in
src/*HTML.h / src/Shared*.h (edit those); this script parses each
`const char NAME[] PROGMEM = R"..."` declaration — reconstructing the
FIRMWARE_VERSION splices the same way the C compiler concatenates them — gzips
the result, and writes one generated header, src/gen/WebAssetsGz.h.

A declaration may wrap some of its literals in `#ifdef FLAG ... #endif` for a
flag listed in VARIANT_FLAGS. NAME_GZ then leaves the wrapped part out and a
second array, NAME_<suffix>_GZ, carries it; the firmware picks one with the
same #ifdef. Both are always generated, so the header is identical for every
env, and the array a build never references is not linked into it.

The generated header is git-ignored and rewritten only when its content
changes, so unchanged assets don't trigger a recompile.

Can also be run standalone for inspection:  python3 scripts/gen_gzip_assets.py
(reads the version from platformio.ini's -DFIRMWARE_VERSION flag).
"""

import gzip
import os
import re
import sys

# PlatformIO execs this via SCons without a __file__ binding; in that context
# the build's working directory is the project root.
try:
    PROJECT_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
except NameError:
    PROJECT_DIR = os.getcwd()
SRC_DIR = os.path.join(PROJECT_DIR, "src")
GEN_DIR = os.path.join(SRC_DIR, "gen")
OUT_HEADER = os.path.join(GEN_DIR, "WebAssetsGz.h")

# Only `const char NAME[] PROGMEM = R"..."` string assets are gzipped. The logo
# arrays are `static const uint8_t ... = { ... }` (already-compressed PNG/JPEG)
# and don't match this pattern, so they're left alone.
DECL_RE = re.compile(r"const\s+char\s+([A-Za-z_][A-Za-z0-9_]*)\s*\[\]\s*PROGMEM\s*=\s*")

# Build flag -> array name suffix for the copy of an asset that includes the
# literals wrapped in `#ifdef <flag>`. A flag that is not listed fails the
# build: silently dropping or keeping the wrapped part would be worse.
VARIANT_FLAGS = {"SPOOLSENSE_BAMBU": "BAMBU"}

IFDEF_RE = re.compile(r"#\s*ifdef\s+([A-Za-z_][A-Za-z0-9_]*)\s*$")
ENDIF_RE = re.compile(r"#\s*endif\s*$")


def parse_declaration(text, start, version):
    """Walk the C string-concatenation expression after `... = ` and return
    [(flag, string), ...]: raw-string literals contribute their inner content,
    bare `FIRMWARE_VERSION` tokens contribute the version string. flag is None,
    or the VARIANT_FLAGS name of the `#ifdef` block the piece sits in."""
    i = start
    n = len(text)
    parts = []
    flag = None
    while i < n:
        c = text[i]
        if c.isspace():
            i += 1
            continue
        if c == ";":
            if flag is not None:
                raise ValueError("#ifdef %s is not closed before the asset ends" % flag)
            return parts
        if c == "#":
            eol = text.find("\n", i)
            eol = n if eol < 0 else eol
            line = text[i:eol].rstrip()
            opened = IFDEF_RE.match(line)
            if opened and flag is None and opened.group(1) in VARIANT_FLAGS:
                flag = opened.group(1)
            elif ENDIF_RE.match(line) and flag is not None:
                flag = None
            else:
                raise ValueError("unsupported directive in asset: %r" % line)
            i = eol
            continue
        if text.startswith("FIRMWARE_VERSION", i):
            parts.append((flag, version))
            i += len("FIRMWARE_VERSION")
            continue
        if c == "R" and i + 1 < n and text[i + 1] == '"':
            open_paren = text.index("(", i + 2)
            delim = text[i + 2:open_paren]
            closer = ")" + delim + '"'
            end = text.index(closer, open_paren + 1)
            parts.append((flag, text[open_paren + 1:end]))
            i = end + len(closer)
            continue
        raise ValueError(
            "unexpected token building asset near: %r" % text[i:i + 24]
        )
    raise ValueError("asset declaration has no terminating ';'")


def render_parts(parts, flags=()):
    """The asset text a build with these flags defined would compile."""
    return "".join(s for flag, s in parts if flag is None or flag in flags)


def gzip_text(content):
    return gzip.compress(content.encode("utf-8"), compresslevel=9, mtime=0)


def assets_from_text(text, version):
    """[(NAME, gzipped_bytes), ...] for the string assets declared in one file:
    the plain asset, then one NAME_<suffix> copy per flag it uses."""
    assets = []
    for m in DECL_RE.finditer(text):
        name = m.group(1)
        parts = parse_declaration(text, m.end(), version)
        assets.append((name, gzip_text(render_parts(parts))))
        for flag in sorted({f for f, _ in parts if f is not None}):
            assets.append(("%s_%s" % (name, VARIANT_FLAGS[flag]),
                           gzip_text(render_parts(parts, (flag,)))))
    return assets


def collect_assets(version):
    """Return [(NAME, gzipped_bytes), ...] for every string asset in src/*.h."""
    assets = []
    for fname in sorted(os.listdir(SRC_DIR)):
        if not fname.endswith(".h"):
            continue
        path = os.path.join(SRC_DIR, fname)
        with open(path, "r", encoding="utf-8") as fh:
            text = fh.read()
        assets.extend(assets_from_text(text, version))
    names = [name for name, _ in assets]
    for name in names:
        if names.count(name) > 1:
            raise ValueError("asset %s is generated twice" % name)
    return assets


def render_header(assets, version):
    lines = [
        "#pragma once",
        "// AUTO-GENERATED by scripts/gen_gzip_assets.py — DO NOT EDIT.",
        "// Source of truth: the src/*HTML.h / src/Shared*.h string assets.",
        "// FIRMWARE_VERSION baked in at generation: %s" % version,
        "#include <Arduino.h>",
        "#include <pgmspace.h>",
        "",
    ]
    for name, gz in assets:
        body = ",".join("0x%02x" % b for b in gz)
        # 16 bytes per line for readability
        chunks = [",".join("0x%02x" % b for b in gz[i:i + 16])
                  for i in range(0, len(gz), 16)]
        arr = ",\n  ".join(chunks)
        lines.append("static const uint8_t %s_GZ[] PROGMEM = {" % name)
        lines.append("  %s" % arr)
        lines.append("};")
        lines.append("static const size_t %s_GZ_LEN = %d;" % (name, len(gz)))
        lines.append("")
    return "\n".join(lines) + "\n"


def write_if_changed(path, content):
    if os.path.exists(path):
        with open(path, "r", encoding="utf-8") as fh:
            if fh.read() == content:
                return False
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as fh:
        fh.write(content)
    return True


def generate(version):
    assets = collect_assets(version)
    header = render_header(assets, version)
    changed = write_if_changed(OUT_HEADER, header)
    total_gz = sum(len(gz) for _, gz in assets)
    status = "regenerated" if changed else "unchanged"
    print("gzip-assets: %d assets, %d B compressed, v%s (%s)"
          % (len(assets), total_gz, version, status))
    return changed


def version_from_platformio_ini():
    ini = os.path.join(PROJECT_DIR, "platformio.ini")
    with open(ini, "r", encoding="utf-8") as fh:
        m = re.search(r'-DFIRMWARE_VERSION=\\?"([^"\\]+)\\?"', fh.read())
    return m.group(1) if m else "0.0.0-dev"


def version_from_env(env):
    for d in env.get("CPPDEFINES", []):
        if isinstance(d, (list, tuple)) and len(d) == 2 and d[0] == "FIRMWARE_VERSION":
            return str(d[1]).strip().strip('\\"').strip('"')
    return version_from_platformio_ini()


# --- entry points ----------------------------------------------------------
# `Import` is injected into globals by PlatformIO/SCons when this runs as a
# build hook; it's undefined when the file is run directly.
try:
    Import("env")  # noqa: F821
    _UNDER_PLATFORMIO = True
except NameError:
    _UNDER_PLATFORMIO = False

if _UNDER_PLATFORMIO:
    generate(version_from_env(env))  # noqa: F821 — parse errors intentionally fail the build
elif __name__ == "__main__":
    generate(version_from_platformio_ini())
