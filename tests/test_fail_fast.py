"""Pins a failed engine call as a failure of the call that made it.

Pinned per engine: a one-shot call, an argv call, an exec in main or in a namespace, and an
import that raises stop the run at the expansion with the makefile's line; through amk.call
they raise in the caller; and a status the engine answers, such as jq's exit-status option,
does not stop make.
"""

import pytest

from conftest import sh

# Each engine's failing program, for a one-shot call and for an exec or import.
one_shot = {
  "lua": 'error("boom")',
  "s7": "(car 1)",
  "micropy": 'raise ValueError("boom")',
  "js": 'throw new Error("boom")',
  "jq": 'error("boom"), 1',
  "sqlite": "SELECT * FROM nope",
  "awk": "BEGIN { exit 3 }",
}
argv = {
  "awk": "-v x=1, BEGIN { exit 3 }",
  "jq": '-n, error("boom")',
  "sqlite": ":memory:, SELECT * FROM nope",
}
state = {k: one_shot[k] for k in ("lua", "s7", "micropy", "js")}
spaces = ("lua", "s7", "js")


def run(amk, tmp_path, lines):
  mk = tmp_path / "f.mk"
  mk.write_text("\n".join(lines + ["all:", "\t@echo ran", ""]))
  return sh(amk, ["-s", "-f", str(mk)], timeout=120)


def stopped(r, line, call):
  assert r.returncode != 0, r.stdout + r.stderr
  assert f"f.mk:{line}: *** {call}" in r.stderr, r.stderr
  assert "exited with status" in r.stderr, r.stderr
  assert "after" not in r.stdout and "ran" not in r.stdout, r.stdout


@pytest.mark.parametrize("engine", sorted(one_shot))
def test_a_failed_one_shot_call_stops_make(amk, engines, tmp_path, engine):
  if engine not in engines:
    pytest.skip(f"needs {engine}")
  r = run(amk, tmp_path, [f"x := $({engine} {one_shot[engine]})", "$(info after)"])
  stopped(r, 1, f"{engine}: {engine} exited with status")


@pytest.mark.parametrize("engine", sorted(argv))
def test_a_failed_argv_call_stops_make(amk, engines, tmp_path, engine):
  if engine not in engines:
    pytest.skip(f"needs {engine}")
  r = run(amk, tmp_path, [f"x := $({engine}.argv {argv[engine]})", "$(info after)"])
  stopped(r, 1, f"{engine}.argv: {engine} exited with status")


@pytest.mark.parametrize("engine", sorted(state))
@pytest.mark.parametrize("op", ["exec", "import"])
def test_a_failed_exec_or_import_in_main_stops_make(amk, engines, tmp_path, engine, op):
  if engine not in engines:
    pytest.skip(f"needs {engine}")
  r = run(amk, tmp_path, [f"x := $({engine}.{op} {state[engine]})", "$(info after)"])
  stopped(r, 1, f"{engine}.{op}: {engine} {op} exited with status")


@pytest.mark.parametrize("engine", spaces)
def test_a_failed_exec_through_a_handle_stops_make(amk, engines, tmp_path, engine):
  if engine not in engines:
    pytest.skip(f"needs {engine}")
  r = run(amk, tmp_path, [f"$({engine}.ns.create w)", f"x := $(w.exec {state[engine]})", "$(info after)"])
  stopped(r, 2, f"w.exec: {engine} exec exited with status")


@pytest.mark.parametrize("callee", ["s7", "sqlite"])
def test_a_failed_call_through_amk_call_raises_in_the_caller(amk, engines, tmp_path, callee):
  if callee not in engines or "lua" not in engines:
    pytest.skip(f"needs {callee} and lua")
  lines = ["define prog",
           f'  local ok, e = pcall(amk.call, "{callee}", {one_shot[callee]!r})',
           '  print(ok and "answered" or ("raised " .. e))',
           "endef",
           "$(info $(lua.exec* prog))"]
  r = run(amk, tmp_path, lines)
  assert r.returncode == 0, r.stdout + r.stderr
  assert f"raised amk.call: {callee}: {callee} exited with status" in r.stdout, r.stdout
  assert "ran" in r.stdout, r.stdout


# Each engine's exit with a status, in a kept state.
exits = {
  "lua": "os.exit({})",
  "s7": "(exit {})",
  "micropy": "import sys; sys.exit({})",
  "cpython": "import sys; sys.exit({})",
  "js": "std.exit({})",
}


@pytest.mark.parametrize("status", [3, 4])
@pytest.mark.parametrize("engine", sorted(exits))
def test_an_exit_in_an_exec_is_its_status(amk, engines, tmp_path, engine, status):
  if engine not in engines:
    pytest.skip(f"needs {engine}")
  r = run(amk, tmp_path, [f"x := $({engine}.exec {exits[engine].format(status)})", "$(info after)"])
  stopped(r, 1, f"{engine}.exec: {engine} exec exited with status {status}")


@pytest.mark.parametrize("engine", sorted(exits))
def test_an_exit_with_success_ends_the_chunk_only(amk, engines, tmp_path, engine):
  if engine not in engines:
    pytest.skip(f"needs {engine}")
  r = run(amk, tmp_path, [f"x := $({engine}.exec {exits[engine].format(0)})", "$(info after x=[$(x)])"])
  assert r.returncode == 0, r.stdout + r.stderr
  assert "after x=[]" in r.stdout and "ran" in r.stdout, r.stdout


@pytest.mark.parametrize("engine", sorted(exits))
def test_an_exit_in_an_engine_target_is_the_jobs(amk, engines, tmp_path, engine):
  if engine not in engines:
    pytest.skip(f"needs {engine}")
  mk = tmp_path / "f.mk"
  mk.write_text(f"@{engine}.target\ndefine t\n{exits[engine].format(4)}\nendef\n")
  r = sh(amk, ["-f", str(mk), "t"], timeout=120)
  assert r.returncode != 0 and "Error 4" in r.stderr, r.stdout + r.stderr


@pytest.mark.engines("lua", "s7")
def test_a_caught_exit_is_still_the_chunks_status(amk, tmp_path):
  r = run(amk, tmp_path, ["x := $(lua.exec pcall(os.exit, 5))"])
  stopped(r, 1, "lua.exec: lua exec exited with status 5")
  r = run(amk, tmp_path, ["x := $(s7.exec (catch #t (lambda () (exit 5)) (lambda args 1)))".replace("#", "\\#")])
  assert "exited with status" in r.stderr, r.stdout + r.stderr


@pytest.mark.engines("js")
@pytest.mark.parametrize("prog, why", [
  ("try { std.exit(5) } catch (e) { print('caught') }", "exited with status 5"),
  ("await null; std.exit(5)", "exited with status 5"),
  ("const f = async () => { await null; std.exit(5) }; await f()", "exited with status 5"),
  ("import * as s from 'std'; s.exit(5)", "exited with status 5"),
  ("os.setTimeout(() => std.exit(5), 1)", "std.exit(5) in a callback"),
  ("os.setTimeout(() => std.exit(0), 1); await new Promise(() => {})", "std.exit(0) in a callback"),
  ("(async () => { std.exit(5) })()", "exited with status 5"),
])
def test_an_exit_in_async_js_never_ends_make_silently(amk, tmp_path, prog, why):
  r = run(amk, tmp_path, ["define prog", prog, "endef", "x := $(js.exec* prog)", "$(info after)"])
  assert r.returncode != 0 and why in r.stderr and "f.mk:4: ***" in r.stderr, r.stdout + r.stderr
  assert "caught" not in r.stdout and "after" not in r.stdout, r.stdout


@pytest.mark.engines("js")
def test_a_chunk_runs_after_an_earlier_one_exited(amk, tmp_path):
  r = run(amk, tmp_path, ["x := $(js.exec (async () => { std.exit(0) })())",
                          "$(info [$(js.exec await null; print(42))])"])
  assert r.returncode == 0 and "[42]" in r.stdout, r.stdout + r.stderr


# Each engine's catch around an eval make refuses and a function name it cannot call.
catches = {
  "lua": ['print("E", select(2, pcall(amk.eval, "foo bar baz")))',
          'print("F", select(2, pcall(amk.func, "bad name", print)))'],
  "js": ['try { amk.eval("foo bar baz") } catch (e) { print("E", e.message) }',
         'try { amk.func("bad name", print) } catch (e) { print("F", e.message) }'],
  "micropy": ["import amk", "try:", '  amk.eval("foo bar baz")', "except Exception as e:", '  print("E", e)',
              "try:", '  amk.func("bad name", print)', "except Exception as e:", '  print("F", e)'],
  "s7": ['(catch #t (lambda () (amk-eval "foo bar baz")) (lambda (t i) (format #t "E ~A~%" i)))',
         '(catch #t (lambda () (amk-func "bad name" list)) (lambda (t i) (format #t "F ~A~%" i)))'],
}
catches["cpython"] = catches["micropy"]


@pytest.mark.parametrize("engine", sorted(catches))
def test_an_eval_or_a_func_make_refuses_is_the_guests_to_catch(amk, engines, tmp_path, engine):
  if engine not in engines:
    pytest.skip(f"needs {engine}")
  r = run(amk, tmp_path, ["define prog", *catches[engine], "endef", f"$(info $({engine}.exec* prog))"])
  assert r.returncode == 0 and "ran" in r.stdout, r.stdout + r.stderr
  assert "missing separator" in r.stdout, r.stdout + r.stderr
  assert "is not a name make can call" in r.stdout, r.stdout + r.stderr


@pytest.mark.engines("lua")
def test_an_eval_nobody_catches_stops_make(amk, tmp_path):
  r = run(amk, tmp_path, ['x := $(lua.exec amk.eval("foo bar baz"))', "$(info after)"])
  stopped(r, 1, "lua.exec: lua exec exited with status 1")
  assert "missing separator" in r.stderr, r.stderr


@pytest.mark.engines("lua")
@pytest.mark.parametrize("text, why", [
  ("$(error stop here)", "stop here"),
  ("$(call outer,a,b)", "deep in outer"),
  ("$(loops)", "references itself"),
  ("all: private y := $(error in a target)", "in a target"),
  ("ifdef MAKE\\n$(error in a branch)\\nendif", "in a branch"),
  ("ifdef MAKE", "missing"),
  ("got := $(outer)", "deep in outer"),
  ("$(lua.exec error([[inner]]))", "exited with status 1"),
  ("$(lua.exec amk.eval([[foo bar baz]]))", "exited with status 1"),
])
def test_make_goes_on_after_a_caught_eval(amk, tmp_path, text, why):
  lines = ["inner = $(error deep in $(if $(stop),nothing,outer))",
           "outer = $(if $(ok),fine $(1),$(inner))",
           "loops = $(loops)",
           "define prog",
           "for i = 1, 3 do",
           f'  local ok, e = pcall(amk.eval, "{text}")',
           '  print(ok, e)',
           "end",
           'amk.eval("set := by eval")',
           "endef",
           "wrap = $(info $(lua.exec* prog))$(info arg=[$(1)] args=[$(amk.args)])",
           "ifdef MAKE",
           "$(call wrap,here)",
           "$(info set=[$(set)])",
           "ok := 1",
           "$(info outer=[$(call outer,now)])",
           "else",
           "$(info wrong branch)",
           "endif"]
  r = run(amk, tmp_path, lines)
  assert r.returncode == 0, r.stdout + r.stderr
  assert r.stdout.count("false") == 3 and r.stdout.count(why) == 3, r.stdout
  assert 'arg=[here] args=[["here"]]' in r.stdout and "set=[by eval]" in r.stdout, r.stdout
  assert "outer=[fine now]" in r.stdout and "wrong branch" not in r.stdout, r.stdout
  assert "ran" in r.stdout, r.stdout


@pytest.mark.engines("jq", "lua")
def test_a_call_that_succeeds_still_answers(amk, tmp_path):
  r = run(amk, tmp_path, ['x := $(jq -e .a, {"a": false})',
                          "y := $(lua print(41 + 1))",
                          "z := $(lua.exec x = 1)",
                          "$(info after x=[$(x)] y=[$(y)] z=[$(z)])"])
  assert r.returncode == 0, r.stdout + r.stderr
  assert "after x=[false] y=[42] z=[]" in r.stdout, r.stdout
  assert "ran" in r.stdout, r.stdout
