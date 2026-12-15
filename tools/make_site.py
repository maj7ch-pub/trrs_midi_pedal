#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build the website: an overview made from README.md, the settings page, and
the firmware the settings page installs.

    OUT/index.html            the overview: README.md in site/overview.html, with
                              the firmware download and a way into the settings page
    OUT/site.css              the layout both pages share (site/site.css)
    OUT/settings/             the settings page (the files of web/)
    OUT/settings/firmware/    both firmware images (.bin, which the page sends to
                              the board, and .uf2, for installing by hand) and
                              manifest.json, which tells the page what it carries

Every page is a directory's index.html and every link the site makes to itself
is relative, so the site works under any path; it is served at SITE_URL
(https://maj7.ch/trrs-midi-pedal/). In README.md, links to SITE_URL become
relative links, links to the repository's own files go to REPO_URL on GitHub,
and a link to a file that does not exist stops the build.

Needs markdown-it-py (make setup installs the pinned version in .tools/venv).

Usage: make_site.py --web DIR --site DIR --readme README.md --out DIR --config-h PATH
                    --pedal-bin BIN --pedal-uf2 UF2
                    --factory-bin BIN --factory-uf2 UF2 --factory-version TEXT --factory-source URL
                    --site-url URL --repo-url URL
"""

import argparse
import html
import json
import posixpath
import re
import shutil
import sys
import zlib
from pathlib import Path

try:
    from markdown_it import MarkdownIt
except ImportError:
    sys.exit("make_site.py needs markdown-it-py: run `make setup`, then `make site`")


class LinkError(Exception):
    pass


def image(bin_path, uf2_path, name, slug, version, **extra):
    data = Path(bin_path).read_bytes()
    return {
        "name": name,
        "version": version,
        # Relative to the settings page, which loads firmware/manifest.json.
        "bin": f"firmware/{slug}.bin",
        "uf2": f"firmware/{slug}.uf2",
        "size": len(data),
        "crc32": format(zlib.crc32(data), "08x"),
        **extra,
    }


def site_link(href, out, site_url):
    """The relative link from the overview (OUT/index.html) for a link to SITE_URL/..."""
    path, hash_, frag = href.partition("#")
    target = path[len(site_url):].lstrip("/")  # '', 'settings/' or a file
    fs = out / target
    if target == "":
        return "./" + hash_ + frag  # the overview itself, still being written
    if target.endswith("/"):
        if not (fs / "index.html").is_file():
            raise LinkError(f"{href}: the site has no page {target}")
        return target + hash_ + frag
    if fs.is_dir():
        raise LinkError(f"{href}: a directory without its '/' (a redirect); add the '/'")
    if target.endswith(".html"):
        raise LinkError(f"{href}: link the page's directory, not an .html file")
    if not fs.is_file():
        raise LinkError(f"{href}: the site has no file {target}")
    return target + hash_ + frag


def readme_link(href, root, out, site_url, repo_url):
    """The URL for a link in README.md (at the top of the repository) on the overview."""
    path = href.partition("#")[0]
    if path == site_url or path.startswith(site_url + "/"):
        return site_link(href, out, site_url)
    if not path or re.match(r"[a-z][a-z0-9+.-]*:", path):
        return href  # a fragment only, or another site
    if path.startswith("/"):
        raise LinkError(f"{href} starts at the server's root")
    joined = posixpath.normpath(path)
    if joined.startswith(".."):
        raise LinkError(f"{href} leaves the repository")
    if not (root / joined).exists():
        raise LinkError(f"{href} does not exist in the repository")
    kind = "tree" if (root / joined).is_dir() else "blob"
    return f"{repo_url}/{kind}/main/{'' if joined == '.' else joined}".rstrip("/") + href[len(path):]


def slug(text, seen):
    """GitHub's id for a heading, so that README.md's #links work on the site too."""
    base = re.sub(r"[^\w\- ]", "", text.strip().lower()).replace(" ", "-")
    n, s = 0, base
    while s in seen:
        n += 1
        s = f"{base}-{n}"
    seen.add(s)
    return s


def render_readme(readme, out, site_url, repo_url):
    md = MarkdownIt("commonmark", {"html": False}).enable("table")
    tokens = md.parse(readme.read_text())
    seen = set()
    for i, token in enumerate(tokens):
        if token.type == "heading_open":
            inline = tokens[i + 1]
            text = "".join(c.content for c in inline.children or [] if c.type in ("text", "code_inline"))
            token.attrSet("id", slug(text, seen))
        if token.type == "inline":
            for child in token.children or []:
                if child.type == "link_open":
                    child.attrSet("href", readme_link(child.attrGet("href"), readme.parent, out,
                                                      site_url, repo_url))
                elif child.type == "image":
                    child.attrSet("src", readme_link(child.attrGet("src"), readme.parent, out,
                                                     site_url, repo_url))
    return md.renderer.render(tokens, md.options, {})


def get_box(manifest, out):
    """The firmware download and the way into the settings page."""
    pedal = manifest["pedal"]
    uf2 = "settings/" + pedal["uf2"]
    kb = round((out / uf2).stat().st_size / 1024)
    name = html.escape(posixpath.basename(uf2))
    return f"""<div class="get">
<div class="actions">
<a class="button" href="{html.escape(uf2)}" download>Download firmware {html.escape(pedal["version"])}</a>
<a class="button secondary" href="settings/">Open the settings page</a>
</div>
<p><code>{name}</code>, {kb} KB, for the first install by hand (see <a href="#quick-start">Quick start</a>).
After that, the settings page installs updates over MIDI and changes the pedal’s settings.</p>
</div>
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for arg in ("web", "site", "readme", "out", "config-h", "pedal-bin", "pedal-uf2", "factory-bin",
                "factory-uf2", "factory-version", "factory-source", "site-url", "repo-url"):
        ap.add_argument(f"--{arg}", required=True)
    a = ap.parse_args()
    site_url, repo_url = a.site_url.rstrip("/"), a.repo_url.rstrip("/")

    match = re.search(r'#define\s+FW_VERSION\s+"([^"]+)"', Path(a.config_h).read_text())
    if not match:
        sys.exit(f"FW_VERSION not found in {a.config_h}")

    out = Path(a.out)
    if out.exists():
        shutil.rmtree(out)
    settings = out / "settings"
    shutil.copytree(a.web, settings)
    fw = settings / "firmware"
    fw.mkdir()

    manifest = {
        "pedal": image(a.pedal_bin, a.pedal_uf2, "TRRS MIDI Pedal", "trrs-midi-pedal", match.group(1)),
        "factory": image(a.factory_bin, a.factory_uf2, "Adafruit factory test", "adafruit-factory-test",
                         a.factory_version, source=a.factory_source),
    }
    for key, src_bin, src_uf2 in (("pedal", a.pedal_bin, a.pedal_uf2),
                                  ("factory", a.factory_bin, a.factory_uf2)):
        shutil.copyfile(src_bin, settings / manifest[key]["bin"])
        shutil.copyfile(src_uf2, settings / manifest[key]["uf2"])
    (fw / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

    site = Path(a.site)
    shutil.copyfile(site / "site.css", out / "site.css")
    try:
        body = render_readme(Path(a.readme), out, site_url, repo_url)
    except LinkError as e:
        sys.exit(f"README.md: broken link: {e}")
    # The download box goes after the first paragraph, the one that says what this is.
    first = body.index("</p>\n") + len("</p>\n")
    body = body[:first] + get_box(manifest, out) + body[first:]
    template = (site / "overview.html").read_text()
    if template.count("{{README}}") != 1:
        sys.exit(f"{site / 'overview.html'}: needs exactly one {{{{README}}}}")
    (out / "index.html").write_text(template.replace("{{README}}", body))

    print(f"Wrote {out}: overview, settings page, firmware {manifest['pedal']['version']} "
          f"({manifest['pedal']['size']} bytes), factory test {manifest['factory']['version']} "
          f"({manifest['factory']['size']} bytes)")


if __name__ == "__main__":
    main()
