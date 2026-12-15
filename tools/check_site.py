#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check that the website works under any path: the built files, or a served copy.

    python3 tools/check_site.py build/site
    python3 tools/check_site.py https://maj7.ch/trrs-midi-pedal/

The built files (make site): every link is relative and reaches a file of the
site; a page is linked as its directory, with the '/', never as an .html file
(hosts that hide '.html' redirect those); a link to a heading finds it. A link
to the site's own address, written out in full, is refused. Every page loads
https://maj7.ch/maj7.js in its <head> as a classic script, starts its body with
<maj7-header project="trrs-midi-pedal"> (the last breadcrumb marked as the
current page) and ends it with <maj7-footer>. Every file in a
firmware/manifest.json exists, and each .bin has the size and CRC-32 listed.

A served copy, given its address with the trailing '/': fetches every page and
file the site links to, without following redirects, and checks that each
answers 200 and that no relative link leaves the address. It also fetches the
firmware listed in the settings page's manifest, and asks for the address and
each directory without the '/': those must redirect to the same address with it.

Links to other sites are not followed. Standard library only.
"""

from html.parser import HTMLParser
import json
from pathlib import Path
import posixpath
import re
import sys
import urllib.error
import urllib.parse
import urllib.request
import zlib

PROJECT = "trrs-midi-pedal"
OWN_URL = "https://maj7.ch/trrs-midi-pedal"  # where the site is served
MAJ7_JS = "https://maj7.ch/maj7.js"
ATTRS = {"a": "href", "link": "href", "script": "src", "img": "src", "source": "src",
         "iframe": "src", "form": "action"}
VOID = {"area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "source",
        "track", "wbr"}
# String literals in a script naming a JSON file it fetches, such as 'firmware/manifest.json'.
JS_JSON = re.compile(r"""["']([\w./-]+\.json)["']""")


class Page(HTMLParser):
    """The links, ids and the shape of one page."""

    def __init__(self, text):
        super().__init__(convert_charrefs=True)
        self.links, self.ids, self.body_children, self.problems = [], set(), [], []
        self.in_head = self.in_body = False
        self.depth = 0  # element depth inside <body>
        self.maj7_js = False
        self.current_crumbs = 0
        self.in_header = False
        self.feed(text)
        self.close()

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if attrs.get("id"):
            self.ids.add(attrs["id"])
        if tag in ATTRS and attrs.get(ATTRS[tag]):
            self.links.append(attrs[ATTRS[tag]])
        if tag == "head":
            self.in_head = True
        elif tag == "script" and attrs.get("src") == MAJ7_JS:
            if not self.in_head:
                self.problems.append(f"{MAJ7_JS} is not in <head>")
            elif attrs.get("type") == "module" or "defer" in attrs or "async" in attrs:
                self.problems.append(f"{MAJ7_JS} must be a classic script (no type=module, defer or async)")
            self.maj7_js = True
        if tag == "body":
            self.in_body = True
            return
        if self.in_body:
            if self.depth == 0:
                self.body_children.append((tag, attrs))
                self.in_header = tag == "maj7-header"
            elif self.depth == 1 and self.in_header and tag == "a" and attrs.get("aria-current") == "page":
                self.current_crumbs += 1
            if tag not in VOID:
                self.depth += 1

    def handle_endtag(self, tag):
        if tag == "head":
            self.in_head = False
        elif tag == "body":
            self.in_body = False
        elif self.in_body and tag not in VOID:
            self.depth -= 1

    def shape(self):
        """What the component contract asks of the page, as a list of problems."""
        problems = list(self.problems)
        if not self.maj7_js:
            problems.append(f"does not load {MAJ7_JS}")
        tags = [t for t, _ in self.body_children]
        if not tags or tags[0] != "maj7-header":
            problems.append("<maj7-header> is not the first element in <body>")
        elif self.body_children[0][1].get("project") != PROJECT:
            problems.append(f'<maj7-header> lacks project="{PROJECT}"')
        elif self.current_crumbs != 1:
            problems.append('<maj7-header> needs exactly one breadcrumb with aria-current="page"')
        if not tags or tags[-1] != "maj7-footer":
            problems.append("<maj7-footer> is not the last element in <body>")
        return problems


def external(path):
    return bool(re.match(r"[a-z][a-z0-9+.-]*:|//", path))


def check_manifest(root, manifest, errors):
    """Every image in a firmware/manifest.json, relative to the page beside firmware/."""
    page_dir = manifest.parent.parent
    data = json.loads(manifest.read_text())
    for key, entry in data.items():
        for kind in ("bin", "uf2"):
            f = page_dir / entry[kind]
            if not f.is_file():
                errors.append(f"{manifest.relative_to(root)}: {key}.{kind} {entry[kind]} not found")
            elif kind == "bin":
                b = f.read_bytes()
                if len(b) != entry["size"] or format(zlib.crc32(b), "08x") != entry["crc32"]:
                    errors.append(f"{manifest.relative_to(root)}: {entry[kind]} does not match its size or CRC-32")


def check_files(root):
    errors, refs, others = [], 0, set()
    files = sorted(f.relative_to(root).as_posix() for f in root.rglob("*") if f.is_file())
    pages = {rel: Page((root / rel).read_text()) for rel in files if rel.endswith(".html")}
    if "index.html" not in pages:
        errors.append("no index.html at the top")
    for rel, page in pages.items():
        if posixpath.basename(rel) != "index.html":
            errors.append(f"{rel}: a page must be a directory's index.html")
        errors.extend(f"{rel}: {p}" for p in page.shape())
        for ref in page.links:
            refs += 1
            path, _, frag = ref.partition("#")
            if external(path):
                if path == OWN_URL or path.startswith(OWN_URL + "/"):
                    errors.append(f"{rel}: {ref} is the site's own address; use a relative link")
                else:
                    others.add(path)
                continue
            if path.startswith("/"):
                errors.append(f"{rel}: {ref} starts at the server's root")
                continue
            if path.endswith(".html"):
                errors.append(f"{rel}: {ref} names an .html file; link the page's directory")
                continue
            target = posixpath.normpath(posixpath.join(posixpath.dirname(rel), path or posixpath.basename(rel)))
            if target == ".." or target.startswith("../"):
                errors.append(f"{rel}: {ref} leaves the site")
                continue
            target = "" if target == "." else target
            if (root / target).is_dir():
                if path and not path.endswith("/"):
                    errors.append(f"{rel}: {ref} is a directory without its '/' (a redirect)")
                    continue
                target = posixpath.join(target, "index.html")
            if not (root / target).is_file():
                errors.append(f"{rel}: {ref} not found ({target})")
            elif frag and target in pages and frag not in pages[target].ids:
                errors.append(f"{rel}: {ref}: no id {frag!r} in {target}")
    manifests = sorted(root.rglob("firmware/manifest.json"))
    if not manifests:
        errors.append("no firmware/manifest.json")
    for manifest in manifests:
        check_manifest(root, manifest, errors)
    print(f"{len(files)} files, {len(pages)} pages, {refs} references, "
          f"{len(others)} other sites (not followed)")
    return errors


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args):
        return None


OPENER = urllib.request.build_opener(NoRedirect)


def fetch(url):
    request = urllib.request.Request(url, headers={"User-Agent": "check_site.py"})
    try:
        with OPENER.open(request, timeout=30) as r:
            return r.status, r.headers, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.headers, e.read()


def redirects_to_slash(url, errors):
    status, headers, _ = fetch(url.rstrip("/"))
    to = urllib.parse.urljoin(url.rstrip("/"), headers.get("Location", ""))
    if status not in (301, 302, 307, 308) or to != url:
        errors.append(f"{url.rstrip('/')}: {status}, Location {headers.get('Location')!r}; want a redirect to {url}")


def check_served(base):
    errors, seen, queue, dirs, others = [], set(), [base], set(), set()
    origin = urllib.parse.urlsplit(base)[:2]
    redirects_to_slash(base, errors)
    while queue:
        url = queue.pop(0)
        if url in seen:
            continue
        seen.add(url)
        status, headers, body = fetch(url)
        if status != 200:
            errors.append(f"{url}: {status} {headers.get('Location') or ''}".rstrip())
            continue
        ctype = headers.get("Content-Type", "")
        if "html" in ctype:
            refs = Page(body.decode("utf-8", "replace")).links
        elif "javascript" in ctype or url.endswith(".js"):
            refs = JS_JSON.findall(body.decode("utf-8", "replace"))
        elif url.endswith("/manifest.json"):
            # Listed relative to the settings page, which is beside firmware/.
            page = urllib.parse.urljoin(url, "../")
            refs = [urllib.parse.urljoin(page, e[k]) for e in json.loads(body).values() for k in ("bin", "uf2")]
        else:
            continue
        for ref in refs:
            target = urllib.parse.urljoin(url, ref)
            parts = urllib.parse.urlsplit(target)
            if parts.scheme not in ("http", "https"):
                continue
            clean = urllib.parse.urlunsplit(parts._replace(fragment=""))
            if parts[:2] != origin or not clean.startswith(base):
                if external(ref):
                    others.add(clean)  # written out in full, such as https://maj7.ch/maj7.css
                else:
                    errors.append(f"{url}: {ref} leaves {base} ({clean})")
                continue
            if clean.endswith("/") and clean != base:
                dirs.add(clean)
            queue.append(clean)
    for d in sorted(dirs):
        redirects_to_slash(d, errors)
    print(f"{len(seen)} addresses fetched, {len(dirs) + 1} asked without '/', "
          f"{len(others)} links to other sites (not followed)")
    return errors


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    where = sys.argv[1]
    if re.match(r"https?://", where):
        if not where.endswith("/"):
            sys.exit("give the address with its trailing '/'")
        errors = check_served(where)
    else:
        errors = check_files(Path(where))
    if errors:
        print(f"{len(errors)} problems:")
        print("\n".join("  " + e for e in errors))
        sys.exit(1)
    print("No problems.")


if __name__ == "__main__":
    main()
