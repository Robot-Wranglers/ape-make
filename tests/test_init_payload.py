"""Pins the init of a payload: `__init__` under an engine's name or an alias, ahead of the main.

An init is a short program that may change the environment the rest of the run sees. bash runs
its own and the binary starts again in what it exported, once for a tree of processes; a state
engine runs its own in process, in the entry's state when the entry is the same engine. An init
that fails ends the run, and one no engine can run is refused where the bundle is made.
`--bundle-init` writes one from a file.
"""

import os

import pytest

from conftest import sh
from test_wasm import MODULE

show = "\n".join([
  "$(info make=$(origin FROM_INIT) $(FROM_INIT) level=$(MAKELEVEL))",
  "all: ; @echo \"recipe=$${FROM_INIT-unset} args=$(x)\"",
  "sub: ; @$(MAKE) -s all",
  "",
])


def bundle(amk, src, files, *names, flag="--bundle", out="prog"):
  """A bundle of the named files, written from their text; the failed run when it is refused."""
  for name, text in files.items():
    (src / name).write_text(text)
  dest = src / out
  r = sh(amk, [flag, *names, "--out", str(dest)], cwd=src)
  return dest if r.returncode == 0 else r


@pytest.mark.parametrize("name", ["__init__.bash", "__init__.sh"])
def test_a_bash_init_sets_what_make_and_recipes_see(amk, tmp_path, name):
  prog = bundle(amk, tmp_path, {"m.mk": show, name: "echo ran >&2\nexport FROM_INIT=yes\n"}, "m.mk", name)
  r = sh(prog, ["-s", "all", "x=1 2"])
  assert r.returncode == 0, r.stdout + r.stderr
  assert "make=environment yes level=0" in r.stdout and "recipe=yes args=1 2" in r.stdout, r.stdout
  assert r.stderr.count("ran") == 1, r.stderr


def test_a_bash_init_runs_once_for_the_tree(amk, tmp_path):
  prog = bundle(amk, tmp_path, {"m.mk": show, "__init__.bash": "echo ran >&2\nexport FROM_INIT=yes\n"},
                "m.mk", "__init__.bash")
  r = sh(prog, ["-s", "sub"])
  assert r.returncode == 0, r.stdout + r.stderr
  assert "level=1" in r.stdout and "recipe=yes" in r.stdout, r.stdout
  assert r.stderr.count("ran") == 1, r.stderr


def test_a_different_bundle_runs_its_own_init(amk, tmp_path):
  inner = bundle(amk, tmp_path, {"m.mk": show, "__init__.bash": "export FROM_INIT=inner\n"},
                 "m.mk", "__init__.bash", out="inner")
  outer = bundle(amk, tmp_path, {"o.mk": f"all: ; @{inner} -s\n", "__init__.bash": "export FROM_INIT=outer\n"},
                 "o.mk", "__init__.bash", out="outer")
  r = sh(outer, ["-s"])
  assert r.returncode == 0 and "recipe=inner" in r.stdout, r.stdout + r.stderr


def test_a_bash_init_turns_the_dialect_off(amk, tmp_path):
  prog = bundle(amk, tmp_path, {"m.mk": "all: ; @echo shell=$(SHELL) prelude=$(origin __file__)\n",
                                "__init__.bash": "export AMK_DIALECT=0\n"}, "m.mk", "__init__.bash")
  r = sh(prog, [])
  assert r.returncode == 0 and "shell=/bin/sh prelude=undefined" in r.stdout, r.stdout + r.stderr


def test_a_bash_init_runs_for_a_makefile_the_caller_names(amk, tmp_path):
  prog = bundle(amk, tmp_path, {"m.mk": show, "__init__.bash": "export FROM_INIT=yes\n"}, "m.mk", "__init__.bash")
  (tmp_path / "own.mk").write_text("all: ; @echo own=$(FROM_INIT)\n")
  r = sh(prog, ["-s", "-f", "own.mk"], cwd=tmp_path)
  assert r.returncode == 0 and r.stdout.strip() == "own=yes", r.stdout + r.stderr


def test_a_bash_init_goes_ahead_of_a_shell_entry(amk, tmp_path):
  prog = bundle(amk, tmp_path, {"t.sh": 'echo "zero=$0 got=$FROM_INIT args=$*"\n',
                                "__init__.bash": "export FROM_INIT=yes\n"},
                "t.sh", "__init__.bash", flag="--bundle-main")
  r = sh(prog, ["one", "two"])
  assert r.returncode == 0, r.stdout + r.stderr
  assert r.stdout.strip() == "zero=/zip/__main__.sh got=yes args=one two", r.stdout


@pytest.mark.parametrize("body, code", [("exit 7", 7), ("false\necho reached", 1), ("echo $nothing_here", 1)])
def test_a_bash_init_that_fails_ends_the_run(amk, tmp_path, body, code):
  prog = bundle(amk, tmp_path, {"m.mk": show, "__init__.bash": body + "\n"}, "m.mk", "__init__.bash")
  r = sh(prog, ["-s"])
  assert r.returncode == code, (r.returncode, r.stdout + r.stderr)
  assert "the init /zip/__init__.bash failed" in r.stderr, r.stderr
  assert "recipe=" not in r.stdout and "reached" not in r.stdout, r.stdout


def test_a_parse_runs_the_bash_init_once(amk, tmp_path):
  if "usr/share/amk-builtins/mkparse.mk" not in sh(amk, ["--ape-list"]).stdout:
    pytest.skip("this build has no parser")
  prog = bundle(amk, tmp_path, {"m.mk": show, "__init__.bash": "echo ran >&2\n"}, "m.mk", "__init__.bash")
  r = sh(prog, ["--parse", "m.mk"], cwd=tmp_path)
  assert r.returncode == 0 and r.stderr.split().count("ran") == 1, r.stdout + r.stderr


def test_the_environment_gives_bash_an_init(amk, tmp_path):
  (tmp_path / "m.mk").write_text(show)
  r = sh(amk, ["-s", "-f", "m.mk"], cwd=tmp_path, env={"AMK_BASH_INIT": "export FROM_INIT=text"})
  assert r.returncode == 0 and "recipe=text" in r.stdout, r.stdout + r.stderr
  (tmp_path / "i.bash").write_text("export FROM_INIT=file\n")
  r = sh(amk, ["-s", "-f", "m.mk"], cwd=tmp_path, env={"AMK_BASH_INIT": "@i.bash"})
  assert r.returncode == 0 and "recipe=file" in r.stdout, r.stdout + r.stderr


@pytest.mark.engines("js")
def test_a_js_init_sets_what_make_and_recipes_see(amk, tmp_path):
  prog = bundle(amk, tmp_path, {"m.mk": show, "__init__.js": "std.setenv('FROM_INIT', 'js')\n"}, "m.mk", "__init__.js")
  r = sh(prog, ["-s"])
  assert r.returncode == 0, r.stdout + r.stderr
  assert "make=environment js" in r.stdout and "recipe=js" in r.stdout, r.stdout


@pytest.mark.engines("js")
def test_a_js_init_takes_a_name_out_of_the_environment(amk, tmp_path):
  prog = bundle(amk, tmp_path, {"m.mk": "all: ; @echo \"make=$(origin GONE) recipe=$${GONE-unset}\"\n",
                                "__init__.js": "std.unsetenv('GONE')\n"}, "m.mk", "__init__.js")
  r = sh(prog, ["-s"], env={"GONE": "here"})
  assert r.returncode == 0 and "make=undefined recipe=unset" in r.stdout, r.stdout + r.stderr


@pytest.mark.engines("js")
def test_a_state_init_goes_ahead_of_another_engines_entry(amk, tmp_path):
  prog = bundle(amk, tmp_path, {"t.sh": "echo got=$FROM_INIT\n", "__init__.js": "std.setenv('FROM_INIT', 'js')\n"},
                "t.sh", "__init__.js", flag="--bundle-main")
  r = sh(prog, [])
  assert r.returncode == 0 and r.stdout.strip() == "got=js", r.stdout + r.stderr


@pytest.mark.engines("lua", "js")
@pytest.mark.parametrize("flag, main, body", [
  ("--bundle", "t.mk", "all: ; @echo main >&2\n"),
  ("--bundle-main", "t.sh", "echo main >&2\n"),
  ("--bundle-main", "t.lua", "io.stderr:write('main\\n')\n"),
])
def test_every_init_goes_ahead_of_the_main_and_bash_is_first(amk, tmp_path, flag, main, body):
  inits = {"__init__.js": "print('js')\n", "__init__.lua": "print('lua')\n", "__init__.bash": "echo bash >&2\n"}
  prog = bundle(amk, tmp_path, {main: body, **inits}, main, *inits, flag=flag)
  r = sh(prog, [])
  ran = r.stderr.split()
  assert r.returncode == 0 and sorted(ran) == ["bash", "js", "lua", "main"], r.stdout + r.stderr
  assert ran[0] == "bash" and ran[-1] == "main", ran


own_state = {
  "lua": ("seen = 7 print('noise')", "print('saw ' .. seen)"),
  "js": ("var seen = 7; print('noise')", "print('saw ' + seen)"),
  "s7": ("(define seen 7) (display \"noise\")", "(display \"saw \") (display seen)"),
  "micropy": ("seen = 7\nprint('noise')", "print('saw', seen)"),
  "trilog": (":- assertz(seen(7)), write(noise), nl.", ":- seen(X), write('saw '), write(X), nl."),
}


@pytest.mark.parametrize("engine", [pytest.param(e, marks=pytest.mark.engines(e)) for e in own_state])
def test_an_entry_sees_its_own_engines_init(amk, tmp_path, engine):
  init, main = own_state[engine]
  prog = bundle(amk, tmp_path, {f"t.{engine}": main + "\n", f"__init__.{engine}": init + "\n"},
                f"t.{engine}", f"__init__.{engine}", flag="--bundle-main")
  r = sh(prog, [])
  assert r.returncode == 0, r.stdout + r.stderr
  assert r.stdout.strip() == "saw 7" and "noise" in r.stderr, (r.stdout, r.stderr)


@pytest.mark.engines("lua")
@pytest.mark.parametrize("flag, main", [("--bundle", "t.mk"), ("--bundle-main", "t.lua")])
def test_a_state_init_that_fails_ends_the_run(amk, tmp_path, flag, main):
  files = {"t.mk": "all: ; @echo reached\n", "t.lua": "print('reached')\n", "__init__.lua": "error('refused')\n"}
  prog = bundle(amk, tmp_path, files, main, "__init__.lua", flag=flag)
  r = sh(prog, [])
  assert r.returncode != 0 and "refused" in r.stderr and "reached" not in r.stdout, r.stdout + r.stderr


@pytest.mark.engines("s7")
def test_an_alias_names_an_init(amk, tmp_path):
  prog = bundle(amk, tmp_path, {"m.mk": "$(info seen=$(s7.exec (display seen)))\nall: ; @true\n",
                                "__init__.lisp": "(define seen 7)\n"}, "m.mk", "__init__.lisp")
  r = sh(prog, ["-s"])
  assert r.returncode == 0 and "seen=7" in r.stdout, r.stdout + r.stderr


@pytest.mark.parametrize("name", ["__init__.jq", "__init__.mk", "__init__.txt"])
def test_a_bundle_refuses_an_init_no_engine_takes(amk, tmp_path, name):
  r = bundle(amk, tmp_path, {"m.mk": show, name: ".\n"}, "m.mk", name)
  assert not isinstance(r, os.PathLike), "the bundle was made"
  assert r.returncode == 2 and f"{name}: no engine takes an init of this name" in r.stderr, r.stderr
  assert not (tmp_path / "prog").exists()
  r = sh(amk, ["--bundle-cp", name, f"/zip/{name}", "--out", str(tmp_path / "prog")], cwd=tmp_path)
  assert r.returncode == 2 and "no engine takes an init" in r.stderr, r.stderr


def test_bundle_init_writes_the_first_file_as_the_init(amk, tmp_path):
  prog = bundle(amk, tmp_path, {"m.mk": show, "setup.sh": "export FROM_INIT=yes\n", "extra.txt": "x\n"}, "m.mk")
  r = sh(prog, ["--bundle-init", "setup.sh", "extra.txt", "--in-place"], cwd=tmp_path)
  assert r.returncode == 0 and r.stdout.strip() == str(prog), r.stdout + r.stderr
  held = sh(prog, ["--ape-list"]).stdout.split()
  assert {"__init__.sh", "__main__.mk", "extra.txt"} <= set(held) and "setup.sh" not in held, held
  r = sh(prog, ["-s"])
  assert r.returncode == 0 and "recipe=yes" in r.stdout, r.stdout + r.stderr
  (tmp_path / "setup.sh").write_text("export FROM_INIT=again\n")
  assert sh(prog, ["--bundle-init", "setup.sh", "--in-place"], cwd=tmp_path).returncode == 0
  assert "recipe=again" in sh(prog, ["-s"]).stdout


@pytest.mark.parametrize("args, said", [
  (["setup.jq"], "setup.jq: no engine runs this extension as an init"),
  (["setup.mk"], "setup.mk: no engine runs this extension as an init"),
  (["folder.sh"], "the init must be a file"),
  ([], "names no init"),
])
def test_bundle_init_refuses_what_is_no_init(amk, tmp_path, args, said):
  for name in ("setup.jq", "setup.mk"):
    (tmp_path / name).write_text(".\n")
  (tmp_path / "folder.sh").mkdir()
  r = sh(amk, ["--bundle-init", *args, "--out", str(tmp_path / "prog")], cwd=tmp_path)
  assert r.returncode == 2 and said in r.stderr, r.stdout + r.stderr
  assert not (tmp_path / "prog").exists()


def test_a_refusal_lists_only_the_extensions_that_fit(amk, tmp_path):
  (tmp_path / "t.jq").write_text(".\n")
  for flag in ("--bundle-main", "--bundle-init"):
    r = sh(amk, [flag, "t.jq", "--out", str(tmp_path / "prog")], cwd=tmp_path)
    listed = r.stderr.split("the extensions are")[1].split()
    assert ".sh" in listed and ".jq" not in listed and ".awk" not in listed, r.stderr


def test_a_bundle_refuses_a_main_no_engine_runs(amk, tmp_path):
  (tmp_path / "t.jq").write_text(".\n")
  r = sh(amk, ["--bundle-cp", "t.jq", "/zip/__main__.jq", "--out", str(tmp_path / "prog")], cwd=tmp_path)
  assert r.returncode == 2 and "__main__.jq: no engine takes an entry of this name" in r.stderr, r.stderr


@pytest.mark.engines("wasm")
def test_a_wasm_init_is_the_module_itself(amk, tmp_path):
  (tmp_path / "setup.wasm").write_bytes(MODULE)
  prog = bundle(amk, tmp_path, {"m.mk": "$(info add=$(add 20 22))\nall: ; @true\n"}, "m.mk")
  r = sh(prog, ["--bundle-init", "setup.wasm", "--in-place"], cwd=tmp_path)
  assert r.returncode == 0, r.stderr
  r = sh(prog, ["-s"])
  assert r.returncode == 0 and "add=42" in r.stdout, r.stdout + r.stderr


def test_a_bundle_refuses_two_inits_for_one_engine(amk, tmp_path):
  files = {"m.mk": show, "__init__.sh": "true\n", "__init__.bash": "true\n"}
  r = bundle(amk, tmp_path, files, "m.mk", "__init__.sh", "__init__.bash")
  assert not isinstance(r, os.PathLike), "the bundle was made"
  assert r.returncode == 2 and "would give bash two" in r.stderr, r.stderr
  prog = bundle(amk, tmp_path, files, "m.mk", "__init__.sh")
  r = sh(prog, ["--bundle-cp", "__init__.bash", "/zip/", "--out", str(tmp_path / "both")], cwd=tmp_path)
  assert r.returncode == 2 and "would give bash two" in r.stderr, r.stderr


def test_an_init_name_in_a_folder_is_an_ordinary_member(amk, tmp_path):
  (tmp_path / "pkg").mkdir()
  prog = bundle(amk, tmp_path, {"m.mk": show, "pkg/__init__.txt": "x\n"}, "m.mk", "pkg")
  assert isinstance(prog, os.PathLike), prog.stderr
