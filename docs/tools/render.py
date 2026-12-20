# /// script
# requires-python = ">=3.10"
# dependencies = ["jinja2==3.1.6", "pyyaml==6.0.3"]
# ///
"""Render the docs for the mkdocs site, and check their permalinks.

Usage: uv run --script docs/tools/render.py REPO_ROOT OUT_DIR
       uv run --script docs/tools/render.py --check REPO_ROOT
The first stages the site: docs/<path>.md.j2, or docs/<path>.md without a twin, becomes OUT_DIR/<path>.md.
A link that leaves docs/ points at the repository on GitHub; one to the README or the overview, at the index.
The second fails on a heading in any source page that has no id.
Templates see `open`, reading from the repo root.
"""

import os
import posixpath
import re
import shutil
import sys

import yaml
from jinja2 import Environment, FileSystemLoader, StrictUndefined

SKIP = ("tools", "theme", "img", ".stage", "site")


class ConfigLoader(yaml.SafeLoader):
    """A safe loader that reads mkdocs's python tags as nothing."""


ConfigLoader.add_multi_constructor("tag:yaml.org,2002:python/", lambda loader, suffix, node: None)

MARKER = re.compile(
    r'^<!--\s*header\s+(?:(?P<level>#{1,6})\s+)?(?P<id>[a-z0-9][a-z0-9-]*)\s+"(?P<title>[^"]+)".*?-->\n'
    r"(?:.*\n)*?<!--\s*/header\s*-->$",
    re.M,
)
DARK_SOURCE = re.compile(r'<source media="\(prefers-color-scheme: dark\)"[^>]*>')
LINK = re.compile(r'(\]\(|href="|src=")(?![a-z]+:|#|/)([^)"\s]+)')
HEADING = re.compile(r"^#{1,6} ")
ANCHOR = re.compile(r'<a id="[^"]+"></a>')


def config(root):
    with open(os.path.join(root, "docs", "mkdocs.yml")) as handle:
        return yaml.load(handle, Loader=ConfigLoader)


def environment():
    env = Environment(loader=FileSystemLoader(["."]), undefined=StrictUndefined, keep_trailing_newline=True)
    env.globals.update(open=open)
    return env


def pages(root):
    """Each (source, staged) pair, both relative: the source to the repo root, the staged page to the stage."""
    docs = os.path.join(root, "docs")
    for base, dirs, files in os.walk(docs):
        dirs[:] = sorted(d for d in dirs if d not in SKIP)
        for name in sorted(files):
            rel = os.path.relpath(os.path.join(base, name), docs)
            if name.endswith(".md.j2"):
                yield "docs/" + rel, rel[: -len(".j2")]
            elif name.endswith(".md") and not os.path.exists(os.path.join(base, name + ".j2")):
                yield "docs/" + rel, rel


def site_link(repo, source):
    """Rewrite one page's relative links for the site, resolving each from the page's place in the repo."""
    here = posixpath.dirname(source)

    def link(m):
        path, _, anchor = m[2].partition("#")
        anchor = "#" + anchor if anchor else ""
        whole = posixpath.normpath(posixpath.join(here, path))
        if whole == "README.md":
            staged = "index.md"
        elif whole == "docs/overview.md":
            staged = "index.md"
        elif whole.startswith("docs/"):
            staged = whole[len("docs/") :]
        else:
            return "%s%s/blob/main/%s%s" % (m[1], repo, whole, anchor)
        page = posixpath.dirname(source[len("docs/") :])
        return "%s%s%s" % (m[1], posixpath.relpath(staged, page or "."), anchor)

    return link


def headers(body):
    return MARKER.sub(lambda m: "%s %s {#%s}" % (m["level"] or "##", m["title"], m["id"]), body)


def stage(root, out):
    repo = config(root)["repo_url"].rstrip("/")
    os.chdir(root)
    env = environment()
    shutil.rmtree(out, ignore_errors=True)
    shutil.copytree("docs/img", os.path.join(out, "img"), ignore=shutil.ignore_patterns("*.drawio"))
    failed = []
    for source, staged in pages(root):
        try:
            if source.endswith(".j2"):
                body = env.get_template(source).render()
            else:
                with open(source) as handle:
                    body = handle.read()
            body = DARK_SOURCE.sub("", headers(body))
            body = LINK.sub(site_link(repo, source), body)
        except Exception as exc:
            failed.append(source)
            sys.stderr.write("render: %s failed: %s: %s\n" % (source, type(exc).__name__, exc))
            continue
        dest = os.path.join(out, staged)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest, "w") as handle:
            handle.write(body)
    if failed:
        raise SystemExit("render: %d page(s) failed" % len(failed))
    print("render: staged the site in %s" % out)


def check(root):
    """Each heading outside a code fence needs an anchor line before it, blank lines aside, or a header marker."""
    os.chdir(root)
    missing = []
    for source, _ in pages(root):
        with open(source) as handle:
            lines = handle.read().splitlines()
        fenced, previous = False, ""
        for number, line in enumerate(lines, 1):
            if line.startswith("```"):
                fenced = not fenced
            elif not fenced and HEADING.match(line) and not ANCHOR.search(previous):
                missing.append("%s:%d: %s" % (source, number, line))
            if line.strip() and not fenced:
                previous = line
    for line in missing:
        sys.stderr.write("render: no permalink: %s\n" % line)
    if missing:
        raise SystemExit("render: %d heading(s) without a permalink" % len(missing))


if __name__ == "__main__":
    if sys.argv[1] == "--check":
        check(sys.argv[2])
    else:
        stage(*sys.argv[1:3])
