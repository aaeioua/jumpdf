#!/usr/bin/env python3
"""Check jumpdf's version and print its release notes.

  release_info.py check [TAG]  fail unless meson.build, the newest metainfo
                               release, jumpdf.spec, its newest changelog
                               entry and TAG, if given, name one version
  release_info.py notes        print the newest metainfo release as Markdown
"""

import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def meson_version():
    text = (ROOT / "meson.build").read_text(encoding="utf-8")
    match = re.search(r"^\s*version\s*:\s*'([^']+)'", text, re.MULTILINE)
    if match is None:
        sys.exit("error: no project version in meson.build")
    return match.group(1)


def spec_versions():
    text = (ROOT / "jumpdf.spec").read_text(encoding="utf-8")
    version = re.search(r"^Version:\s*(\S+)", text, re.MULTILINE)
    if version is None:
        sys.exit("error: no Version in jumpdf.spec")
    # RPM wants entries ordered from newest to oldest, each starting with
    # "* DATE NAME <EMAIL> - VERSION-RELEASE"
    entry = re.search(r"^%changelog\n\* .* - (\S+)-\S+$", text, re.MULTILINE)
    if entry is None:
        sys.exit("error: no changelog entry with a version in jumpdf.spec")
    return version.group(1), entry.group(1)


def newest_release():
    # AppStream wants releases ordered from newest to oldest
    release = ET.parse(ROOT / "data/app.metainfo.xml.in").find("releases/release")
    if release is None:
        sys.exit("error: no release in data/app.metainfo.xml.in")
    return release


def text_of(element):
    return " ".join("".join(element.itertext()).split())


def check(tag):
    spec_version, changelog_version = spec_versions()
    versions = {
        "meson.build": meson_version(),
        "data/app.metainfo.xml.in": newest_release().get("version"),
        "jumpdf.spec": spec_version,
        "jumpdf.spec changelog": changelog_version,
    }
    if tag is not None:
        versions["the tag"] = tag.removeprefix("v")

    for source, version in versions.items():
        print(f"{source}: {version}")
    if len(set(versions.values())) != 1:
        sys.exit("error: the versions differ")


def notes():
    blocks = []
    for element in newest_release().findall("description/*"):
        if element.tag == "p":
            blocks.append(text_of(element))
        elif element.tag in ("ul", "ol"):
            marker = "-" if element.tag == "ul" else "1."
            blocks.append("\n".join(f"{marker} {text_of(li)}" for li in element))
        else:
            sys.exit(f"error: unexpected <{element.tag}> in the release description")
    if not blocks:
        sys.exit("error: the newest release has no description")
    print("\n\n".join(blocks))


def main(args):
    if args[:1] == ["check"] and len(args) <= 2:
        check(args[1] if len(args) == 2 else None)
    elif args == ["notes"]:
        notes()
    else:
        sys.exit(__doc__)


main(sys.argv[1:])
