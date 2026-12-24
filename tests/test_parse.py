"""Pins `amk [--parser name] --parse words...`: amk picks the parser and hands it every word
after --parse untouched; mkparse reads the first word as the file.

Pinned: mkparse's file rules (named, `-` for stdin, `./Makefile` by default, missing), mkparse
as the default and its views, the shallow scan that reads the source without make, pass-through order and quoting, parser lookup by path and
AMK_PATH ahead of the binary's own mkparse, which a strip keeps, a non-makefile parser exec'd directly, and the refusals.
"""

import json

import pytest

from conftest import sh

pytestmark = pytest.mark.engines("awk", "jq")

source = "## doc for build\nbuild: dep\n\t@true\n\ndep:\n\t@true\n\n.hidden:\n\t@true\n"

echo_parser = (
  "amk.parse:\n"
  "\t@printf 'argc=%s\\n' \"$$AMK_PARSE_ARGC\"\n"
  "\t@i=1; while [ $$i -le $$AMK_PARSE_ARGC ]; do eval \"a=\\$$AMK_PARSE_ARG_$$i\"; printf 'arg=[%s]\\n' \"$$a\"; i=$$((i+1)); done\n"
)


def write(tmp_path, name="Makefile", text=source):
  p = tmp_path / name
  p.write_text(text)
  return p


def parse(amk, tmp_path, *args, **kw):
  return sh(amk, list(args), cwd=tmp_path, timeout=120, **kw)


def names(r):
  return set(json.loads(r.stdout))


def echoed(r):
  return [l[5:-1] for l in r.stdout.splitlines() if l.startswith("arg=[")]


def test_a_named_file_parses_to_targets_json(amk, tmp_path):
  f = write(tmp_path, "build.mk")
  r = parse(amk, tmp_path, "--parse", str(f))
  assert r.returncode == 0, r.stderr
  assert {"build", "dep"} <= names(r), r.stdout


def test_no_file_reads_the_makefile_here(amk, tmp_path):
  write(tmp_path)
  r = parse(amk, tmp_path, "--parse")
  assert r.returncode == 0, r.stderr
  assert {"build", "dep"} <= names(r), r.stdout


def test_an_option_after_parse_is_not_taken_as_the_file(amk, tmp_path):
  write(tmp_path)
  r = parse(amk, tmp_path, "--parse", "--names-only")
  assert r.returncode == 0, r.stderr
  assert "build" in r.stdout.split(), r.stdout


def test_dash_reads_stdin(amk, tmp_path):
  r = parse(amk, tmp_path, "--parse", "-", stdin=source)
  assert r.returncode == 0, r.stderr
  assert {"build", "dep"} <= names(r), r.stdout


def test_no_makefile_and_no_file_is_refused(amk, tmp_path):
  r = parse(amk, tmp_path, "--parse")
  assert r.returncode == 2, r.stdout + r.stderr
  assert "--parse: no file" in r.stderr, r.stderr


def test_a_missing_file_is_refused(amk, tmp_path):
  r = parse(amk, tmp_path, "--parse", "nope.mk")
  assert r.returncode == 2, r.stdout + r.stderr
  assert "nope.mk" in r.stderr, r.stderr


def test_mkparse_is_the_default_parser(amk, tmp_path):
  f = write(tmp_path)
  a = parse(amk, tmp_path, "--parse", str(f), "--names-only")
  b = parse(amk, tmp_path, "--parser", "mkparse", "--parse", str(f), "--names-only")
  c = parse(amk, tmp_path, "--parser=mkparse", "--parse", str(f), "--names-only")
  assert a.returncode == b.returncode == c.returncode == 0, a.stderr + b.stderr + c.stderr
  assert a.stdout == b.stdout == c.stdout, a.stdout + b.stdout + c.stdout


def test_public_drops_dotted_targets(amk, tmp_path):
  f = write(tmp_path)
  r = parse(amk, tmp_path, "--parse", str(f), "--public", "--names-only")
  assert r.returncode == 0, r.stderr
  got = r.stdout.split()
  assert "build" in got and ".hidden" not in got, r.stdout


def test_a_target_with_a_target_specific_variable_parses(amk, tmp_path):
  f = write(tmp_path, text="one: what := first\n\none:\n\t@# the doc\n\techo $(what)\n")
  r = parse(amk, tmp_path, "--parse", str(f))
  assert r.returncode == 0, r.stderr
  got = json.loads(r.stdout)
  assert got["one"]["docs"] == ["the doc"] and got["one"]["lineno"] == 4, r.stdout


def test_a_shared_rule_with_target_specific_variables_keeps_both_targets(amk, tmp_path):
  text = "one: what := first\ntwo: what := second\n\none two:\n\t@# the doc\n\techo $(what)\n\nother:\n\t@true\n"
  f = write(tmp_path, text=text)
  r = parse(amk, tmp_path, "--parse", str(f))
  assert r.returncode == 0, r.stderr
  got = json.loads(r.stdout)
  assert {"one", "two", "other"} <= set(got), r.stdout
  assert got["one"]["docs"] == got["two"]["docs"] == ["the doc"], r.stdout


def test_a_file_with_no_targets_parses_to_an_empty_object(amk, tmp_path):
  f = write(tmp_path, text="x := 1\n")
  r = parse(amk, tmp_path, "--parse", str(f))
  assert r.returncode == 0, r.stderr
  assert json.loads(r.stdout) == {}, r.stdout


def test_a_rule_without_a_recipe_keeps_its_file_and_line(amk, tmp_path):
  text = ".PHONY: all b\nall: what := x\nall: b\nb:\n\t@echo b\n"
  f = write(tmp_path, text=text)
  r = parse(amk, tmp_path, "--parse", str(f))
  assert r.returncode == 0, r.stderr
  got = json.loads(r.stdout)["all"]
  assert got["lineno"] == 3 and got["file"].endswith("Makefile") and got["local"], r.stdout


def test_graph_view_passes_through(amk, tmp_path):
  f = write(tmp_path)
  r = parse(amk, tmp_path, "--parse", str(f), "graph", "--dot")
  assert r.returncode == 0, r.stderr
  assert "digraph" in r.stdout and "build" in r.stdout and "dep" in r.stdout, r.stdout


def test_cblocks_view_passes_through(amk, tmp_path):
  f = write(tmp_path)
  r = parse(amk, tmp_path, "--parse", str(f), "cblocks")
  assert r.returncode == 0, r.stderr
  assert isinstance(json.loads(r.stdout), dict), r.stdout


def test_shallow_lists_public_names(amk, tmp_path):
  f = write(tmp_path)
  r = parse(amk, tmp_path, "--parse", str(f), "--shallow")
  assert r.returncode == 0, r.stderr
  got = json.loads(r.stdout)
  assert "build" in got and "dep" in got and ".hidden" not in got, r.stdout


def test_shallow_never_runs_make(amk, tmp_path):
  f = write(tmp_path, text="$(error parsed)\n" + source)
  r = parse(amk, tmp_path, "--parse", str(f), "--shallow")
  assert r.returncode == 0, r.stderr
  assert "build" in json.loads(r.stdout), r.stdout


def test_shallow_skips_define_bodies(amk, tmp_path):
  f = write(tmp_path, text=source + "define body\nfake: thing\nendef\n")
  r = parse(amk, tmp_path, "--parse", str(f), "--shallow")
  assert r.returncode == 0, r.stderr
  assert "fake" not in json.loads(r.stdout), r.stdout


def test_a_parser_by_path_gets_every_word_verbatim(amk, tmp_path):
  p = write(tmp_path, "echo.mk", echo_parser)
  words = ["build.mk", "view", "--x=a b", "", "-", "'q'", "--help"]
  r = parse(amk, tmp_path, "--parser", str(p), "--parse", *words)
  assert r.returncode == 0, r.stderr
  assert echoed(r) == words, r.stdout


def test_no_words_reach_the_parser_as_none(amk, tmp_path):
  p = write(tmp_path, "echo.mk", echo_parser)
  r = parse(amk, tmp_path, "--parser", str(p), "--parse")
  assert r.returncode == 0, r.stderr
  assert "argc=0" in r.stdout and echoed(r) == [], r.stdout


def test_stdin_reaches_the_parser(amk, tmp_path):
  p = write(tmp_path, "echo.mk", echo_parser + "\t@cat\n")
  r = parse(amk, tmp_path, "--parser", str(p), "--parse", "-", stdin="hello\n")
  assert r.returncode == 0, r.stderr
  assert echoed(r) == ["-"] and "hello" in r.stdout.splitlines(), r.stdout


def test_a_parser_name_is_found_under_amk_path(amk, tmp_path):
  f = write(tmp_path)
  lib = tmp_path / "lib" / "amk"
  lib.mkdir(parents=True)
  (lib / "echo.mk").write_text(echo_parser)
  r = parse(amk, tmp_path, "--parser", "echo", "--parse", str(f), "x", env={"AMK_PATH": str(tmp_path / "lib")})
  assert r.returncode == 0, r.stderr
  assert echoed(r) == [str(f), "x"], r.stdout


def test_mkparse_is_the_binarys_own(amk, tmp_path):
  listed = sh(amk, ["--bundle-ls"]).stdout.split()
  assert "/zip/usr/share/amk-builtins/mkparse.mk" in listed, listed
  assert "/zip/lib/amk/mkparse.mk" not in listed and "/zip/usr/share/amk/mkparse.mk" not in listed, listed
  r = sh(amk, ["--bundle-rm", "/zip/usr/share/amk-builtins/mkparse.mk", "--out", str(tmp_path / "u.amk")])
  assert r.returncode == 2 and "belongs to the program itself" in r.stderr, r.stderr


def test_a_stripped_binary_still_parses(amk, tmp_path):
  bare = tmp_path / "bare.amk"
  r = sh(amk, ["--bundle-strip", "--out", str(bare)])
  assert r.returncode == 0, r.stderr
  f = write(tmp_path)
  r = parse(bare, tmp_path, "--parse", str(f))
  assert r.returncode == 0, r.stderr
  assert {"build", "dep"} <= names(r), r.stdout


def test_a_library_root_parser_comes_before_the_binarys_own(amk, tmp_path):
  f = write(tmp_path)
  lib = tmp_path / "lib" / "amk"
  lib.mkdir(parents=True)
  (lib / "mkparse.mk").write_text(echo_parser)
  r = parse(amk, tmp_path, "--parse", str(f), "x", env={"AMK_PATH": str(tmp_path / "lib")})
  assert r.returncode == 0, r.stderr
  assert echoed(r) == [str(f), "x"], r.stdout


def test_a_non_makefile_parser_is_execd_with_the_words(amk, tmp_path):
  p = tmp_path / "echo.sh"
  p.write_text('#!/bin/sh\nfor a in "$@"; do printf "[%s]\\n" "$a"; done\n')
  p.chmod(0o755)
  r = parse(amk, tmp_path, "--parser", str(p), "--parse", "build.mk", "a b", "--help")
  assert r.returncode == 0, r.stderr
  assert r.stdout.splitlines() == ["[build.mk]", "[a b]", "[--help]"], r.stdout


@pytest.fixture(scope="module")
def bundled(amk, tmp_path_factory):
  src = tmp_path_factory.mktemp("bundled")
  (src / "main.sh").write_text('echo "entry ran: $*"\n')
  out = src / "app"
  r = sh(amk, ["--bundle-main", "main.sh", "--out", str(out)], cwd=src)
  assert r.returncode == 0, r.stderr
  return out


def test_parse_skips_a_bundled_entry(bundled, tmp_path):
  f = write(tmp_path)
  r = parse(bundled, tmp_path, "--parse", str(f), "--names-only")
  assert r.returncode == 0, r.stdout + r.stderr
  assert "entry ran" not in r.stdout and "build" in r.stdout.split(), r.stdout


def test_a_parser_run_in_a_bundle_skips_the_entry(bundled, tmp_path):
  p = write(tmp_path, "echo.mk", echo_parser)
  r = parse(bundled, tmp_path, "--parser", str(p), "--parse", "x")
  assert r.returncode == 0, r.stdout + r.stderr
  assert echoed(r) == ["x"], r.stdout


def test_a_bundled_entry_still_runs_without_parse(bundled, tmp_path):
  r = parse(bundled, tmp_path, "one")
  assert r.stdout.strip() == "entry ran: one", r.stdout + r.stderr


def test_an_unknown_parser_is_refused(amk, tmp_path):
  f = write(tmp_path)
  r = parse(amk, tmp_path, "--parser", "no-such-parser", "--parse", str(f))
  assert r.returncode == 2, r.stdout + r.stderr
  assert "no parser no-such-parser" in r.stderr, r.stderr


def test_parser_without_parse_is_refused(amk, tmp_path):
  write(tmp_path)
  r = parse(amk, tmp_path, "--parser", "mkparse")
  assert r.returncode == 2, r.stdout + r.stderr
  assert "--parser needs --parse" in r.stderr, r.stderr
