# /// script
# requires-python = ">=3.10"
# dependencies = ["jinja2==3.1.6", "pyyaml==6.0.3"]
# ///
"""Render the docs for the mkdocs site, and check their permalinks.

Usage: uv run --script docs/tools/render.py REPO_ROOT OUT_DIR
       uv run --script docs/tools/render.py --check REPO_ROOT
The first stages the site: docs/<path>.md.j2, or docs/<path>.md without a twin, becomes OUT_DIR/<path>.md.
A link that leaves docs/ points at the repository on GitHub; one to the README or the overview, at the index.
The second fails on a heading in any source page that has no id, or on front matter with an unknown kind.
A page whose front matter has a kind and a name gets them as a chip and a name in its first heading.
Templates see `open`, reading from the repo root, and `embed` from docs/macros/embed.j2.
"""

import os
import posixpath
import re
import shutil
import sys

import yaml
from jinja2 import Environment, FileSystemLoader, StrictUndefined

SKIP = ("tools", "theme", "img", "macros", ".stage", "site")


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
FRONT = re.compile(r"\A---\n(.*?)\n---\n", re.S)
KINDS = {"mod": "module", "concept": "concept", "engine": "engine"}


def front(body):
    """A page's front matter as a dict, and the body after it."""
    m = FRONT.match(body)
    return (yaml.safe_load(m[1]) or {}, body[m.end() :]) if m else ({}, body)


def config(root):
    with open(os.path.join(root, "docs", "mkdocs.yml")) as handle:
        return yaml.load(handle, Loader=ConfigLoader)


def environment():
    env = Environment(loader=FileSystemLoader(["."]), undefined=StrictUndefined, keep_trailing_newline=True)
    env.globals.update(open=open, catalogue=catalogue, amk_grammar=amk_grammar)
    env.globals.update(embed=env.get_template("docs/macros/embed.j2").module.embed)
    return env


AMK_GRAMMAR = re.compile(r"^@[A-Za-z_]|>>[A-Za-z0-9_./-]+<<|^define \S+ .* endef", re.M)


def amk_grammar(text):
    """Whether a makefile uses amk's own grammar: a decorator, a goal substitution, or a one-line define."""
    return bool(AMK_GRAMMAR.search(text))


def catalogue(kind):
    """The pages whose front matter has this kind, by name, each with its staged page and summary."""
    found = []
    for source, staged in pages("."):
        with open(source) as handle:
            meta, _ = front(handle.read())
        if meta.get("kind") == kind:
            found.append(dict(meta, page=staged))
    return sorted(found, key=lambda m: m["name"])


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
        if m[1] == "](":
            page = posixpath.dirname(source[len("docs/") :])
            return "%s%s%s" % (m[1], posixpath.relpath(staged, page or "."), anchor)
        # mkdocs leaves raw html alone, so it gets the served url, relative to the page's own directory
        target = served(staged) if staged.endswith(".md") else staged
        rel = posixpath.relpath(target or ".", served(source[len("docs/") :].removesuffix(".j2")) or ".")
        if staged.endswith(".md"):
            rel = "./" if rel == "." else rel + "/"
        return "%s%s%s" % (m[1], rel, anchor)

    return link


def served(page):
    """The directory a staged page is served from: index.md at the root, foo.md at foo/."""
    stem = page.removesuffix(".md")
    if stem == "index" or stem.endswith("/index"):
        return posixpath.dirname(stem)
    return stem


def headers(body, meta):
    def heading(m):
        level, title = m["level"] or "##", m["title"]
        if level == "#" and meta.get("kind"):
            title = '<span class="kind-chip kind-%s">%s</span> %s' % (meta["kind"], KINDS[meta["kind"]], meta["name"])
        return "%s %s {#%s}" % (level, title, m["id"])

    return MARKER.sub(heading, body)


ANCHOR_ID = re.compile(r'<a id="([^"]+)"></a>')


def permalinks(body):
    """A heading takes the first permalink of the anchor lines before it as its own id, so the toc and its links use the permalink."""
    lines, fenced, anchor = body.split("\n"), False, None
    for i, line in enumerate(lines):
        if line.startswith("```"):
            fenced = not fenced
        if fenced or not line.strip():
            continue
        heading = HEADING.match(line)
        if heading and anchor and "{#" not in line:
            at, name = anchor
            lines[at] = lines[at].replace('<a id="%s"></a>' % name, "", 1)
            text, label, rest = line.rstrip().partition(" {data-toc-label=")
            lines[i] = "%s {#%s%s" % (text, name, " data-toc-label=" + rest if label else "}")
        found = None if heading else ANCHOR_ID.search(line)
        anchor = (anchor or (i, found[1])) if found else None
    return "\n".join(lines)


FENCE = re.compile(r"^(?P<indent>\s*)(?P<ticks>`{3,})(?P<lang>[^\s{`]*)\s*(?:\{(?P<attrs>[^}]*)\})?\s*$")
HEADING_ID = re.compile(r"\{#([^\s}]+)[^}]*\}\s*$")
UNLINKED = ("mermaid",)


def fence_body(lines, start, ticks):
    """The lines of the fence opened at start, up to its closing ticks."""
    body = []
    for line in lines[start + 1 :]:
        if line.strip().startswith(ticks) and not line.strip().strip("`"):
            break
        body.append(line)
    return "\n".join(body)


def code_ids(body):
    """Each code sample gets an id for its permalink: its own when it names one, else its section's id and its place there.
    An inline makefile in amk's grammar is marked a snippet, as code shown and not run."""
    lines, section, count, close = body.split("\n"), "top", 0, None
    for i, line in enumerate(lines):
        if close:
            if line.strip().startswith(close) and not line.strip().strip("`"):
                close = None
            continue
        if HEADING.match(line):
            found = HEADING_ID.search(line)
            section, count = (found[1] if found else section), 0
            continue
        m = FENCE.match(line)
        if not m:
            continue
        close = m["ticks"]
        attrs = (m["attrs"] or "").strip()
        if m["lang"] in UNLINKED or "#" in attrs:
            continue
        count += 1
        if m["lang"] in ("Makefile", "make") and amk_grammar(fence_body(lines, i, close)):
            attrs = (attrs + " .amk-snippet").strip()
        attrs = ("#%s-code-%d %s" % (section, count, attrs)).strip()
        lines[i] = "%s%s%s {%s}" % (m["indent"], m["ticks"], m["lang"], attrs)
    return "\n".join(lines)


CODE_LIST = re.compile(r"\s*`[^`]+`(?:,\s*`[^`]+`)+\s*")


def stack_first_cells(body):
    """In a markdown table, a first cell that is only code spans listed by commas gets one span a line instead."""
    lines, fenced = body.split("\n"), False
    for i, line in enumerate(lines):
        if line.startswith("```"):
            fenced = not fenced
        if fenced or not line.startswith("|") or "`, `" not in line:
            continue
        ticks, end = False, None
        for j in range(1, len(line)):
            if line[j] == "`":
                ticks = not ticks
            elif line[j] == "|" and not ticks:
                end = j
                break
        if end and CODE_LIST.fullmatch(line[1:end]):
            lines[i] = line[:end].replace("`, `", "`<br>`") + line[end:]
    return "\n".join(lines)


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
            meta, body = front(body)
            body = code_ids(permalinks(DARK_SOURCE.sub("", headers(body, meta))))
            body = LINK.sub(site_link(repo, source), body)
            body = stack_first_cells(body)
            if meta:
                meta.setdefault("title", meta.get("name"))
                meta["kind_label"] = KINDS.get(meta.get("kind"))
                body = "---\n%s---\n%s" % (yaml.safe_dump(meta, sort_keys=False), body)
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
            text = handle.read()
        meta, _ = front(text)
        if meta and (meta.get("kind") not in KINDS or not meta.get("name")):
            missing.append("%s: front matter needs a kind of %s and a name" % (source, " or ".join(KINDS)))
        lines = text.splitlines()
        fenced, previous = False, ""
        for number, line in enumerate(lines, 1):
            if line.startswith("```"):
                fenced = not fenced
            elif not fenced and HEADING.match(line) and not ANCHOR.search(previous):
                missing.append("%s:%d: no permalink: %s" % (source, number, line))
            if line.strip() and not fenced:
                previous = line
    for line in missing:
        sys.stderr.write("render: %s\n" % line)
    if missing:
        raise SystemExit("render: %d page problem(s)" % len(missing))


if __name__ == "__main__":
    if sys.argv[1] == "--check":
        check(sys.argv[2])
    else:
        stage(*sys.argv[1:3])
