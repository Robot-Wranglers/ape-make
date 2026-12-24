/* The engine table and what runs a guest: the rows, the hooks and init chunks, the one-shot guest in a fork, the engine builtins, the sinks, and the ledger of what each engine gave make.  */

#include "makeint.h"
#include "filedef.h"
#include "variable.h"
#include "dep.h"
#include "job.h"
#include "os.h"
#include "commands.h"
#include "debug.h"
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include "amk.h"

/* The init of a state engine: the text runs in main, with print on stderr.  */
static int
amk_state_init (const struct amk_engine *e, const char *prog)
{
  void *state = amk_ns_state (e, "main", 1);
  return state != NULL ? e->state->exec (state, &amk_sink_stderr, prog) : 1;
}

/* A state engine whose command line runs an init ahead of its program, and one whose command line has no state to share.  */
static const struct amk_init_ops ahead_init UNUSED = { .run = amk_state_init, .ahead = 1 };
static const struct amk_init_ops main_init UNUSED = { .run = amk_state_init };

/* Each engine's interfaces, then its row: the builtin name, the multi-call names, and the interfaces it has.  */
#ifdef AMK_ENGINE_GAWK
static const struct amk_cli_ops awk_cli = { .main = gawk_main, .lead = "--", .argv = 1, .tool = 1 };
#endif
#ifdef AMK_ENGINE_JQ
static const struct amk_cli_ops jq_cli = { .main = jq_main, .argv = 1, .tool = 1 };
static const struct amk_workspace_ops jq_workspace = {
  .kept = { .create = jq_create },
  .get = jq_get, .update = jq_update, .load = jq_load, .dump = jq_dump, .filter = jq_filter,
};
#endif
#ifdef AMK_ENGINE_LUA
static const struct amk_cli_ops lua_cli = { .main = lua_run_main, .entry = 1 };
static const struct amk_state_ops lua_state = {
  .kept = { .create = lua_create }, .exec = lua_exec, .import = lua_import, .hook = lua_hook,
};
#endif
#ifdef AMK_ENGINE_S7
static const struct amk_cli_ops s7_cli = { .main = s7_run_main, .entry = 1 };
static const struct amk_state_ops s7_state = {
  .kept = { .create = s7_create }, .exec = s7_exec, .import = s7_import, .hook = s7_hook,
};
#endif
#ifdef AMK_ENGINE_TRILOG
static const struct amk_cli_ops trilog_cli = { .main = trilog_run_main, .entry = 1 };
static const struct amk_state_ops trilog_state = {
  .kept = { .create = trilog_create }, .exec = trilog_exec, .import = trilog_import,
};
static const struct amk_workspace_ops trilog_workspace = {
  .kept = { .create = trilog_create },
  .get = trilog_get, .update = trilog_update, .load = trilog_load, .dump = trilog_dump,
};
#endif
#ifdef AMK_ENGINE_MICROPY
static const struct amk_cli_ops micropy_cli = { .main = micropy_run_main, .entry = 1, .tool = 1, .tool_main = micropython_main };
static const struct amk_state_ops micropy_state = {
  .kept = { .create = micropy_create, .single = 1 }, .exec = micropy_exec, .import = micropy_import, .hook = micropy_hook,
};
#endif
#ifdef AMK_ENGINE_WASM3
static const struct amk_cli_ops wasm_cli = { .main = wasm3_main, .cmdline = 1, .argv = 1 };
static const struct amk_state_ops wasm_state = {
  .kept = { .create = wasm_create }, .exec = wasm_exec, .import = wasm_import, .module = 1,
};
#endif
#ifdef AMK_ENGINE_QUICKJS
static const struct amk_cli_ops js_cli = { .main = js_run_main, .entry = 1 };
static const struct amk_state_ops js_state = {
  .kept = { .create = js_create }, .exec = js_exec, .import = js_import, .hook = js_hook,
};
#endif
#ifdef AMK_ENGINE_TCC
static const struct amk_cli_ops tcc_cli = { .main = tcc_run_main, .entry = 1 };
static const struct amk_state_ops tcc_state = {
  .kept = { .create = tcc_create }, .exec = tcc_exec, .import = tcc_import, .hook = tcc_hook,
};
#endif
#ifdef AMK_ENGINE_CPYTHON
static const struct amk_cli_ops cpython_cli = { .main = cpython_run_main, .entry = 1, .tool = 1, .tool_main = cpython_tool_main };
static const struct amk_state_ops cpython_state = {
  .kept = { .create = cpython_create, .single = 1 }, .exec = cpython_exec, .import = cpython_import, .hook = cpython_hook,
};
#endif
#ifdef AMK_ENGINE_SQLITE
static const struct amk_cli_ops sqlite_cli = { .main = sqlite_main, .lead = "--", .argv = 1, .tool = 1 };
static const struct amk_workspace_ops sqlite_workspace = {
  .kept = { .create = sqlite_create },
  .get = sqlite_get, .update = sqlite_update, .load = sqlite_load, .dump = sqlite_dump, .open = sqlite_open,
};
#endif
#ifdef AMK_ENGINE_GRAPHQLITE
/* The sqlite shell again, under a name that is no upstream tool's, so it takes no place on PATH.  */
static const struct amk_cli_ops cypher_cli = { .main = sqlite_main, .lead = "--", .argv = 1 };
static const struct amk_workspace_ops cypher_workspace = {
  .kept = { .create = cypher_create },
  .get = cypher_get, .update = cypher_update, .load = cypher_load, .dump = cypher_dump, .open = cypher_open,
};
#endif

#ifdef __COSMOPOLITAN__
#include <cosmo.h>
#endif

#ifdef AMK_ENGINE_BASH
/* bash is the payload's tool, not a linked guest: its command line is that tool's, reached by exec in the caller's fork; a bash on PATH that is this binary under a link is passed over, so the name never calls itself.  */
static int
bash_main (int argc UNUSED, char **argv)
{
  const char *path, *p, *end;
  struct stat self, st;
  char file[PATH_MAX];
  int own = 0;

  /* The engine flag is settled before the tools reach PATH, so this run puts them there itself.  */
  amk_phase_environment ();
  path = getenv ("PATH");
#ifdef __COSMOPOLITAN__
  own = stat (GetProgramExecutableName (), &self) == 0;
#endif
  argv[0] = (char *) "bash";
  for (p = path != NULL ? path : ""; *p; p = *end ? end + 1 : end)
    {
      end = strchr (p, ':');
      if (end == NULL)
        end = p + strlen (p);
      if (end == p || (size_t) (end - p) + 6 > sizeof file)
        continue;
      sprintf (file, "%.*s/bash", (int) (end - p), p);
      if (stat (file, &st) < 0 || !S_ISREG (st.st_mode) || access (file, X_OK) < 0)
        continue;
      if (own && st.st_dev == self.st_dev && st.st_ino == self.st_ino)
        continue;
      execv (file, argv);
      fprintf (stderr, "bash: %s: %s\n", file, strerror (errno));
      return 126;
    }
  fprintf (stderr, "bash: no bash on PATH\n");
  return 127;
}

static const struct amk_cli_ops bash_cli = { .main = bash_main, .lead = "-euo pipefail -c", .argv = 1, .whole = 1, .file = 1, .entry = 1 };

/* The init of bash: what the program exports is the environment this binary starts again in; one that fails is named on stderr and nothing starts.  */
static int
bash_handoff (const char *prog, const char *name, int argc, char **argv)
{
  static const char head[] = "trap '[ $? = 0 ] || echo \"amk: the init $0 failed\" >&2' EXIT\n";
  static const char tail[] = "\nexec \"${COSMOPOLITAN_INIT_ZIPOS}\" \"$@\"\n";
  char *text = xmalloc (sizeof head + strlen (prog) + sizeof tail);
  char **av = xmalloc ((argc + 6) * sizeof *av);
  int i, n = 0;
  sprintf (text, "%s%s%s", head, prog, tail);
  av[n++] = (char *) "bash";
  av[n++] = (char *) "-euo";
  av[n++] = (char *) "pipefail";
  av[n++] = (char *) "-c";
  av[n++] = text;
  av[n++] = (char *) name;
  for (i = 1; i < argc; ++i)
    av[n++] = argv[i];
  av[n] = NULL;
  return bash_main (n, av);
}

static const struct amk_init_ops bash_init = { .handoff = bash_handoff };
#endif

#ifndef AMK_STR
# define AMK_STR_(x) #x
# define AMK_STR(x) AMK_STR_(x)
#endif

const struct amk_engine amk_engines[] =
  {
#ifdef AMK_ENGINE_GAWK
    { .name = "awk", .aliases = "gawk", .language = "awk", .implementation = "gawk",
      .version = AMK_STR (AMK_ENGINE_GAWK), .cli = &awk_cli },
#endif
#ifdef AMK_ENGINE_JQ
    { .name = "jq", .language = "jq", .implementation = "jq",
      .version = AMK_STR (AMK_ENGINE_JQ), .cli = &jq_cli, .workspace = &jq_workspace },
#endif
#ifdef AMK_ENGINE_LUA
    { .name = "lua", .language = "Lua", .implementation = "Lua",
      .version = AMK_STR (AMK_ENGINE_LUA), .cli = &lua_cli, .state = &lua_state, .init = &ahead_init,.deadline = "handle" },
#endif
#ifdef AMK_ENGINE_S7
    { .name = "s7", .aliases = "lisp", .language = "Scheme", .implementation = "s7",
      .version = AMK_STR (AMK_ENGINE_S7), .cli = &s7_cli, .state = &s7_state, .init = &ahead_init,.deadline = "handle" },
#endif
#ifdef AMK_ENGINE_TRILOG
    { .name = "trilog", .aliases = "prolog pl", .language = "Prolog", .implementation = "trilog",
      .version = AMK_STR (AMK_ENGINE_TRILOG), .cli = &trilog_cli, .state = &trilog_state,
      .workspace = &trilog_workspace, .init = &ahead_init },
#endif
#ifdef AMK_ENGINE_MICROPY
    { .name = "micropy", .aliases = "micropython", .language = "Python", .implementation = "MicroPython",
      .version = AMK_STR (AMK_ENGINE_MICROPY), .cli = &micropy_cli, .state = &micropy_state, .init = &ahead_init,.deadline = "handle" },
#endif
#ifdef AMK_ENGINE_WASM3
    { .name = "wasm", .aliases = "wasm3", .language = "WebAssembly", .implementation = "wasm3",
      .version = AMK_STR (AMK_ENGINE_WASM3), .cli = &wasm_cli, .state = &wasm_state, .init = &main_init,.deadline = "handle" },
#endif
#ifdef AMK_ENGINE_QUICKJS
    { .name = "js", .language = "JavaScript", .implementation = "QuickJS",
      .version = AMK_STR (AMK_ENGINE_QUICKJS), .cli = &js_cli, .state = &js_state, .init = &ahead_init,.deadline = "handle" },
#endif
#ifdef AMK_ENGINE_SQLITE
    { .name = "sqlite", .aliases = "sqlite3", .language = "SQL", .implementation = "SQLite",
      .version = AMK_STR (AMK_ENGINE_SQLITE), .cli = &sqlite_cli, .workspace = &sqlite_workspace, .deadline = "option" },
#endif
#ifdef AMK_ENGINE_GRAPHQLITE
    { .name = "cypher", .language = "Cypher", .implementation = "GraphQLite",
      .version = AMK_STR (AMK_ENGINE_GRAPHQLITE), .cli = &cypher_cli, .workspace = &cypher_workspace, .deadline = "option" },
#endif
#ifdef AMK_ENGINE_TCC
    { .name = "tcc", .aliases = "c", .language = "C", .implementation = "TinyCC",
      .version = AMK_STR (AMK_ENGINE_TCC), .cli = &tcc_cli, .state = &tcc_state, .init = &main_init },
#endif
#ifdef AMK_ENGINE_CPYTHON
    { .name = "cpython", .aliases = "python3", .language = "Python", .implementation = "CPython",
      .version = AMK_STR (AMK_ENGINE_CPYTHON), .cli = &cpython_cli, .state = &cpython_state, .init = &ahead_init },
#endif
#ifdef AMK_ENGINE_BASH
    { .name = "bash", .aliases = "sh", .language = "Bash", .implementation = "GNU bash",
      .version = AMK_STR (AMK_ENGINE_BASH), .cli = &bash_cli, .init = &bash_init },
#endif
    { .name = NULL }
  };

static int amk_engine_spelling_taken (const struct amk_engine *e);

/* A row is refused unless it has a command line and every member of each kept-state interface it has but the optional hook and filter; a row with both shares one create, so a namespace holds one state that both answer.  */
void
amk_engines_check (void)
{
  const struct amk_engine *e;
  for (e = amk_engines; e->name; ++e)
    {
      const char *missing = NULL;
      if (e->cli == NULL || e->cli->main == NULL)
        missing = "a command line";
      else if (e->language == NULL || e->implementation == NULL || e->version == NULL)
        missing = "a language, an implementation, and a version";
      else if (amk_engine_spelling_taken (e))
        missing = "names that no other engine has";
      else if (e->state != NULL && e->workspace != NULL
               && (e->state->kept.create != e->workspace->kept.create || e->state->kept.single != e->workspace->kept.single))
        missing = "one create shared by its state and workspace interfaces";
      else if (e->state != NULL && (e->state->kept.create == NULL || e->state->exec == NULL || e->state->import == NULL))
        missing = "every member of its state interface";
      else if (e->workspace != NULL
               && (e->workspace->kept.create == NULL || e->workspace->get == NULL || e->workspace->update == NULL
                   || e->workspace->load == NULL || e->workspace->dump == NULL))
        missing = "every member of its workspace interface";
      else if (e->init != NULL && ((e->init->run == NULL) == (e->init->handoff == NULL) || (e->init->run != NULL && e->state == NULL)))
        missing = "one way to run an init, with a state for one that runs in this process";
      if (missing != NULL)
        OSS (fatal, NILF, _("engine %s: needs %s"), e->name, missing);
    }
}

const struct amk_kept_ops *
amk_engine_kept (const struct amk_engine *e)
{
  if (e == NULL)
    return NULL;
  return e->state != NULL ? &e->state->kept : e->workspace != NULL ? &e->workspace->kept : NULL;
}

/* Every engine's version as a make variable, under its name and under each alias.  */
void
amk_engine_versions (void)
{
  const struct amk_engine *e;
  char var[128];
  for (e = amk_engines; e->name; ++e)
    {
      const char *p = e->aliases;
      snprintf (var, sizeof var, "%s.__version__", e->name);
      define_variable (var, strlen (var), e->version, o_default, 0);
      while (p != NULL && *p)
        {
          size_t n = strcspn (p, " ");
          snprintf (var, sizeof var, "%.*s.__version__", (int) n, p);
          define_variable (var, strlen (var), e->version, o_default, 0);
          p += n;
          while (*p == ' ')
            ++p;
        }
    }
}

/* The twin macro of a star builtin, the name with the star spelt as a suffix: it forwards the positionals it was given and no more, since a trailing empty argument is not an absent one to a builtin.  */
void
amk_star_macro (const char *star, int max_args)
{
  static const char *const shapes[] = {
    "$(%s $(1))",
    "$(if $(value 2),$(%s $(1),$(2)),$(%s $(1)))",
    "$(if $(value 3),$(%s $(1),$(2),$(3)),$(if $(value 2),$(%s $(1),$(2)),$(%s $(1))))",
  };
  size_t n = strlen (star) - 1;
  const char *shape = shapes[max_args == 1 ? 0 : max_args == 2 ? 1 : 2];
  char *name = xmalloc (n + 6);
  char *value = xmalloc (strlen (shape) + 3 * strlen (star) + 1);
  sprintf (name, "%.*s_star", (int) n, star);
  sprintf (value, shape, star, star, star);
  define_variable_global (name, strlen (name), value, o_default, 1, NILF);
  free (value);
  free (name);
}

static void
amk_json_bool (FILE *out, const char *key, int on, int last)
{
  fprintf (out, "        \"%s\": %s%s\n", key, on ? "true" : "false", last ? "" : ",");
}

/* --list-engines: every engine as a JSON object, its language and guest, its interface, and what it supports, each capability read from the row so the listing cannot drift from the build.  */
void
amk_engines_json (FILE *out)
{
  const struct amk_engine *e;
  fputs ("{\n  \"engines\": [\n", out);
  for (e = amk_engines; e->name; ++e)
    {
      const struct amk_kept_ops *kept = amk_engine_kept (e);
      const struct amk_state_ops *s = e->state;
      const struct amk_workspace_ops *w = e->workspace;
      const char *p = e->aliases;
      int first = 1;
      fprintf (out, "    {\n      \"name\": \"%s\",\n      \"aliases\": [", e->name);
      while (p != NULL && *p)
        {
          size_t alen = strcspn (p, " ");
          fprintf (out, "%s\"%.*s\"", first ? "" : ", ", (int) alen, p);
          first = 0;
          p += alen;
          while (*p == ' ')
            ++p;
        }
      fprintf (out, "],\n      \"language\": \"%s\",\n      \"implementation\": \"%s\",\n      \"version\": \"%s\",\n",
               e->language, e->implementation, e->version);
      fprintf (out, "      \"interface\": %s,\n", s != NULL ? "\"state\"" : w != NULL ? "\"workspace\"" : "null");
      fprintf (out, "      \"interfaces\": [%s%s%s],\n", s != NULL ? "\"state\"" : "", s != NULL && w != NULL ? ", " : "",
               w != NULL ? "\"workspace\"" : "");
      fprintf (out, "      \"namespaces\": %s,\n", kept == NULL ? "null" : kept->single ? "\"main\"" : "\"many\"");
      if (e->deadline != NULL)
        fprintf (out, "      \"deadline\": \"%s\",\n", e->deadline);
      else
        fputs ("      \"deadline\": null,\n", out);
      fputs ("      \"capabilities\": {\n", out);
      amk_json_bool (out, "builtin", 1, 0);
      amk_json_bool (out, "argv", e->cli->argv, 0);
      amk_json_bool (out, "stdin_program", !e->cli->argv, 0);
      amk_json_bool (out, "import_target", 1, 0);
      amk_json_bool (out, "exec", s != NULL, 0);
      amk_json_bool (out, "import_lift", s != NULL, 0);
      amk_json_bool (out, "entry", e->cli->entry, 0);
      amk_json_bool (out, "init", e->init != NULL, 0);
      amk_json_bool (out, "hook", s != NULL && s->hook != NULL, 0);
      amk_json_bool (out, "guest_handle", s != NULL, 0);
      amk_json_bool (out, "get", w != NULL, 0);
      amk_json_bool (out, "update", w != NULL, 0);
      amk_json_bool (out, "load", w != NULL, 0);
      amk_json_bool (out, "dump", w != NULL, 0);
      amk_json_bool (out, "import_seed", w != NULL, 0);
      amk_json_bool (out, "backing", w != NULL, 0);
      amk_json_bool (out, "channel", w != NULL, 0);
      amk_json_bool (out, "filter", w != NULL && w->filter != NULL, 1);
      fprintf (out, "      }\n    }%s\n", e[1].name != NULL ? "," : "");
    }
  fputs ("  ]\n}\n", out);
}

const char *
amk_engine_ops (const struct amk_engine *e)
{
  if (e == NULL)
    return NULL;
  if (e->state != NULL && e->workspace != NULL)
    return "exec import get update load";
  return e->state != NULL ? "exec import" : e->workspace != NULL ? "get update load" : NULL;
}

int
amk_engine_has_op (const struct amk_engine *e, const char *word, size_t len)
{
  const char *p = amk_engine_ops (e), *w;
  size_t wlen;
  if (p == NULL)
    return 0;
  while ((w = find_next_token (&p, &wlen)) != NULL)
    if (wlen == len && memcmp (w, word, wlen) == 0)
      return 1;
  return 0;
}

int
amk_engine_is_workspace (const struct amk_engine *e)
{
  return e != NULL && e->workspace != NULL;
}

/* Whether an op goes up the ask channel to the workspaces' owner: a workspace op does, and a state op on a row with both stays in this process as it would on a state row.  */
int
amk_engine_forwards (const struct amk_engine *e, const char *op)
{
  return amk_engine_is_workspace (e) && !(e->state != NULL && (streq (op, "exec") || streq (op, "import")));
}

/* Whether the first len bytes of word are the row's name or one of its aliases.  */
static int
amk_engine_spelled (const struct amk_engine *e, const char *word, size_t len)
{
  const char *p = e->aliases;
  if (strlen (e->name) == len && memcmp (e->name, word, len) == 0)
    return 1;
  while (p && *p)
    {
      size_t n = strcspn (p, " ");
      if (n == len && memcmp (p, word, len) == 0)
        return 1;
      p += n;
      while (*p == ' ')
        ++p;
    }
  return 0;
}

/* Whether another row already answers to the row's name or one of its aliases.  */
static int
amk_engine_spelling_taken (const struct amk_engine *e)
{
  const struct amk_engine *o;
  const char *p = e->aliases;
  for (o = amk_engines; o < e; ++o)
    if (amk_engine_spelled (o, e->name, strlen (e->name)))
      return 1;
  while (p && *p)
    {
      size_t n = strcspn (p, " ");
      for (o = amk_engines; o->name; ++o)
        if (amk_engine_spelled (o, p, n) && (o != e || (strlen (o->name) == n && memcmp (o->name, p, n) == 0)))
          return 1;
      p += n;
      while (*p == ' ')
        ++p;
    }
  return 0;
}

/* The row for a builtin name, spelled with the engine's name or an alias, with or without a dotted suffix.  */
const struct amk_engine *
amk_engine_by_name (const char *name)
{
  const struct amk_engine *e;
  size_t n = strcspn (name, ".");
  for (e = amk_engines; e->name; ++e)
    if (amk_engine_spelled (e, name, n))
      return e;
  return NULL;
}

char *
func_refuse (char *o, char **argv, const char *funcname)
{
  const struct amk_engine *e = amk_engine_by_name (funcname);
  (void) argv;
  if (amk_engine_ops (e) == NULL)
    OSS (fatal, reading_file, _("%s: %s has no state or workspace interface"), funcname, e->name);
  OSSS (fatal, reading_file, _("%s: %s has no such operation; one of %s"), funcname, e->name, amk_engine_ops (e));
  return o;
}

/* The first colon outside single or double quotes, or null.  */
static char *
unquoted_colon (char *s)
{
  char q = '\0';
  for (; *s != '\0'; ++s)
    if (q != '\0')
      q = *s == q ? '\0' : q;
    else if (*s == '\'' || *s == '"')
      q = *s;
    else if (*s == ':')
      return s;
  return NULL;
}

/* $(name.import.target target,program[,flags[: prereqs]]): the program stored as the variable target, and the rules that run it, with the engine's flags ahead of the program, into a cached value and print it under the target's name; the text after an unquoted colon in the flags is the target's prerequisites.  */
char *
func_import_target (char *o, char **argv, const char *funcname)
{
  const struct amk_engine *e = amk_engine_by_name (funcname);
  char *name = amk_trim (argv[0]);
  const char *body = argv[1] != NULL ? argv[1] : "";
  char *flags = argv[1] != NULL && argv[2] != NULL ? amk_trim (argv[2]) : NULL;
  const char *prereqs = NULL;
  char *colon = flags != NULL ? unquoted_colon (flags) : NULL;

  if (*name == '\0')
    OS (fatal, reading_file, _("%s: no target named"), funcname);
  if (colon != NULL)
    {
      *colon = '\0';
      prereqs = amk_trim (colon + 1);
      flags = amk_trim (flags);
    }
  define_variable_global (name, strlen (name), body, o_file, 1, reading_file);
  amk_import_target (name, e->name, body, flags, prereqs, reading_file);
  return o;
}

/* One name per event, in enum order, so a guest can key its subscribers by it.  */
const char *const amk_event_names[] = { "goals", "recipe_start", "recipe_end", "settled", "job_start", "target_failed" };

/* Every row with a hook entry hears the event in its main state, in table order, and the active mode hears it last; an engine whose main never opened hears nothing.  */
void
amk_hook_fire (enum amk_event event, const struct amk_event_info *info)
{
  const struct amk_engine *e;
  const struct amk_mode *mode = amk_mode_active ();
  for (e = amk_engines; e->name; ++e)
    if (e->state != NULL && e->state->hook != NULL)
      {
        void *state = amk_ns_state (e, "main", 0);
        if (state != NULL)
          {
            ++amk_guests;
            e->state->hook (state, amk_event_names[event], info->target, info->status, info->exit_code, info->exit_sig, (long) info->pid);
            --amk_guests;
          }
      }
  if (mode->hook != NULL)
    mode->hook (event, info);
}

/* Where a row's init comes from: the environment variable's name, then the text it holds, or the file it names after an @ or the payload's member.  */
struct amk_init_source
  {
    char var[64];
    char member[64];
    const char *text;
    const char *file;
  };

/* The init given for a row, the environment's ahead of the payload's member under the engine's name or an alias; zero when there is none.  */
static int
amk_init_find (const struct amk_engine *e, struct amk_init_source *src)
{
  const char *env, *w = e->name;
  struct stat st;
  char *p;

  src->text = src->file = NULL;
  snprintf (src->var, sizeof src->var, "AMK_%s_INIT", e->name);
  for (p = src->var + 4; *p != '_'; ++p)
    if (*p >= 'a' && *p <= 'z')
      *p -= 'a' - 'A';
  env = getenv (src->var);
  if (env != NULL && *env != '\0')
    {
      if (*env == '@')
        src->file = env + 1;
      else
        src->text = env;
      return 1;
    }
  while (w != NULL && *w)
    {
      size_t n = strcspn (w, " ");
      snprintf (src->member, sizeof src->member, "/zip/__init__.%.*s", (int) n, w);
      if (stat (src->member, &st) == 0 && S_ISREG (st.st_mode))
        {
          src->file = src->member;
          return 1;
        }
      w = w == e->name ? e->aliases : w + n + (w[n] == ' ');
    }
  return 0;
}

/* The text of an init, allocated, or the file's own name when it holds a wasm module, which that engine loads by path; null for a file that cannot be read, which is said and not fatal.  */
static char *
amk_init_chunk (const struct amk_init_source *src)
{
  char *chunk;
  FILE *f;
  size_t len = 0, cap = 4096;

  if (src->text != NULL)
    return xstrdup (src->text);
  f = fopen (src->file, "r");
  if (f == NULL)
    {
      fprintf (stderr, "amk: %s: cannot read %s\n", src->var, src->file);
      return NULL;
    }
  chunk = xmalloc (cap + 1);
  while (1)
    {
      len += fread (chunk + len, 1, cap - len, f);
      if (len < cap)
        break;
      cap *= 2;
      chunk = xrealloc (chunk, cap + 1);
    }
  chunk[len] = '\0';
  fclose (f);
  if (len >= 4 && memcmp (chunk, "\0asm", 4) == 0)
    {
      free (chunk);
      return xstrdup (src->file);
    }
  return chunk;
}

/* The init a command line runs ahead of its program, set only for a payload's entry.  */
const char *amk_init_text = NULL;

/* Every init that runs in this process, in table order; the entry's own waits for its command line when that shares its state; a row that takes no init is refused one, and an init that fails ends the run.  */
void
amk_init_run (const struct amk_engine *entry)
{
  const struct amk_engine *e;
  for (e = amk_engines; e->name; ++e)
    {
      struct amk_init_source src;
      char *chunk;
      if (!amk_init_find (e, &src))
        continue;
      if (e->init == NULL)
        {
          fprintf (stderr, "amk: %s has no init, and %s gives it one\n", e->name, src.file == src.member ? src.member : src.var);
          exit (MAKE_FAILURE);
        }
      if (e->init->run == NULL || (chunk = amk_init_chunk (&src)) == NULL)
        continue;
      if (e == entry && e->init->ahead)
        {
          amk_init_text = chunk;
          continue;
        }
      if (e->init->run (e, chunk) != 0)
        {
          fprintf (stderr, "amk: the init %s failed\n", src.file != NULL ? src.file : src.var);
          exit (MAKE_FAILURE);
        }
      free (chunk);
    }
}

/* Each init that hands off, ahead of everything the payload runs: the engine takes this process and starts the binary again in the environment it leaves. The accumulator names the ones this tree of processes has been through, by binary, so none runs twice and a different bundle still runs its own.  */
void
amk_phase_bash_init (int argc, char **argv)
{
#ifdef __COSMOPOLITAN__
  static const char acc[] = "_AMK_INIT_ACC";
  const struct amk_engine *e;
  struct stat self;

  if (stat (GetProgramExecutableName (), &self) != 0)
    return;
  for (e = amk_engines; e->name; ++e)
    {
      struct amk_init_source src;
      const char *had = getenv (acc);
      char mark[96], *next, *name;
      int rc;
      if (e->init == NULL || e->init->handoff == NULL || !amk_init_find (e, &src))
        continue;
      snprintf (mark, sizeof mark, "%llx-%llx-%s;", (unsigned long long) self.st_dev, (unsigned long long) self.st_ino, e->name);
      if (had != NULL && strstr (had, mark) != NULL)
        continue;
      next = xmalloc ((had != NULL ? strlen (had) : 0) + strlen (mark) + 1);
      sprintf (next, "%s%s", had != NULL ? had : "", mark);
      setenv (acc, next, 1);
      free (next);
      /* A shell searches PATH for a sourced name with no slash, so a bare one is spelled from here.  */
      name = xmalloc ((src.file != NULL ? strlen (src.file) : 0) + sizeof src.var + 3);
      sprintf (name, "%s%s", src.file != NULL && strchr (src.file, '/') == NULL ? "./" : "", src.file != NULL ? src.file : src.var);
      if (src.file == src.member && getenv ("AMK_NO_PATH"))
        amk_warn ("AMK_NO_PATH is set, and the init needs the payload's %s to read %s", e->name, name);
      rc = e->init->handoff (src.text != NULL ? src.text : ". \"$0\"", name, argc, argv);
      amk_warn ("the init %s did not run", name);
      exit (rc);
    }
#else
  (void) argc;
  (void) argv;
#endif
}

/* The environment as copied words, null at the end.  */
static char **
amk_env_copy (void)
{
  size_t n = 0, i;
  char **copy;
  while (environ[n] != NULL)
    ++n;
  copy = xmalloc ((n + 1) * sizeof *copy);
  for (i = 0; i < n; ++i)
    copy[i] = xstrdup (environ[i]);
  copy[n] = NULL;
  return copy;
}

/* The word of an environment that names what word names, or null.  */
static const char *
amk_env_find (char **env, const char *word)
{
  size_t n = strcspn (word, "=") + 1;
  for (; *env != NULL; ++env)
    if (strncmp (*env, word, n) == 0)
      return *env;
  return NULL;
}

/* What an init changed in the environment reaches make's own copy, read before it ran, so makefiles and recipes see it; the names make keeps for itself stay its own.  */
static void
amk_env_settle (char **was)
{
  static const char *const own[] = { "SHELL=", "MAKEFLAGS=", "MAKELEVEL=", "MAKE_RESTARTS=" };
  char **p;
  size_t i;
  for (p = environ; *p != NULL; ++p)
    {
      const char *had = amk_env_find (was, *p);
      size_t n = strcspn (*p, "=");
      if ((*p)[n] == '\0' || (had != NULL && streq (had, *p)))
        continue;
      for (i = 0; i < sizeof own / sizeof *own; ++i)
        if (strncmp (*p, own[i], n + 1) == 0)
          break;
      if (i == sizeof own / sizeof *own)
        define_variable_global (*p, n, *p + n + 1, o_env, 1, NILF)->export = v_export;
    }
  for (p = was; *p != NULL; ++p)
    {
      size_t n = strcspn (*p, "=");
      if ((*p)[n] == '=' && amk_env_find (environ, *p) == NULL)
        undefine_variable_global (*p, n, o_env);
      free (*p);
    }
  free (was);
}

/* What amk sets up before a makefile is read, the inits last.  */
void
amk_phase_engine_init (void)
{
  char **was;
  amk_mode_init ();
  amk_pool_init ();
  amk_spawn_init ();
  amk_goal_init ();
  amk_payload_init ();
  was = amk_env_copy ();
  amk_init_run (NULL);
  amk_env_settle (was);
}

/* The goal make chose for itself from the first rule, so a later value can be told from a makefile's own.  */
char *amk_goal_autofill = NULL;

/* A target named __main__ becomes the default goal when a makefile named none itself, ahead of make's own first-rule pick.  */
void
amk_default_goal_settle (void)
{
  struct file *f = lookup_file ("__main__");
  const char *v = default_goal_var->value;

  if (f == NULL || !f->is_target)
    return;
  if (v[0] == '\0' || (amk_goal_autofill != NULL && streq (v, amk_goal_autofill)))
    define_variable_global (".DEFAULT_GOAL", 13, "__main__", o_file, 0, NILF);
}

/* Whether word is one of the row's multi-call names: its own name or an alias.  */
int
amk_engine_called (const struct amk_engine *e, const char *word)
{
  return amk_engine_spelled (e, word, strlen (word));
}

/* Whether the line is a tool engine's own command line, by the name the binary runs under or by the engine's flag first, which a row with a tool main apart from main needs a double dash after; amk takes no option of its own from such a line.  */
int
amk_engine_tool_line (int argc, char **argv)
{
  const char *base = strrchr (argv[0], '/');
  const struct amk_engine *e;
  base = base ? base + 1 : argv[0];
  for (e = amk_engines; e->name; ++e)
    if (e->cli != NULL && e->cli->tool
        && (amk_engine_called (e, base)
            || (argc >= 2 && argv[1][0] == '-' && argv[1][1] == '-' && amk_engine_called (e, argv[1] + 2)
                && (e->cli->tool_main == NULL || (argc >= 3 && strcmp (argv[2], "--") == 0)))))
      return 1;
  return 0;
}

/* A row's tool main over a line: the names are settled before the payload reaches the environment, so this run puts it there itself, as bash does.  */
static int
amk_engine_run_tool (const struct amk_engine *e, int argc, char **argv)
{
  amk_phase_environment ();
  return e->cli->tool_main (argc, argv);
}

/* The binary run under one of the row's names, with the whole line.  */
int
amk_engine_run_name (const struct amk_engine *e, int argc, char **argv)
{
  return e->cli->tool_main != NULL ? amk_engine_run_tool (e, argc, argv) : e->cli->main (argc, argv);
}

/* The binary run by the row's flag, with the line from the engine's name on: a double dash next hands the words after it to the tool main.  */
int
amk_engine_run_flag (const struct amk_engine *e, int argc, char **argv)
{
  if (e->cli->tool_main != NULL && argc >= 2 && strcmp (argv[1], "--") == 0)
    {
      argv[1] = argv[0];
      return amk_engine_run_tool (e, argc - 1, argv + 1);
    }
  return e->cli->main (argc, argv);
}

/* The row that claims a file extension: the first in the table spelled that way, so registration order is preference order.  */
const struct amk_engine *
amk_engine_by_extension (const char *ext)
{
  const struct amk_engine *e;
  for (e = amk_engines; e->name; ++e)
    if (amk_engine_called (e, ext))
      return e;
  return NULL;
}

/* Every extension some row claims, dotted and space separated, for the error a load line gets when none does.  */
const char *
amk_engine_extensions (void)
{
  static char *all;
  const struct amk_engine *e;
  size_t len = 0;
  if (all != NULL)
    return all;
  for (e = amk_engines; e->name; ++e)
    len += strlen (e->name) + 2 * (e->aliases != NULL ? strlen (e->aliases) + 1 : 0) + 2;
  all = xmalloc (len + 1);
  *all = '\0';
  for (e = amk_engines; e->name; ++e)
    {
      const char *p = e->aliases;
      sprintf (all + strlen (all), "%s.%s", *all ? " " : "", e->name);
      while (p && *p)
        {
          size_t n = strcspn (p, " ");
          sprintf (all + strlen (all), " .%.*s", (int) n, p);
          p += n;
          while (*p == ' ')
            ++p;
        }
    }
  return all;
}

/* A guest's exit inside the forked child: any pool token it still holds goes back, its profile table under its own pid, flush its own output, and leave without libc's stream cleanup, which would seek the parent's open makefile. */
void
amk_exit (int status)
{
  amk_pool_release_all ();
  amk_profile_report ();
  fflush (stdout);
  fflush (stderr);
  _exit (status);
}

/* Run a linked-in guest's main over the argv in a forked child, no exec: input, if any, becomes its stdin through a pipe the parent feeds between reads of the child's stdout, which is appended to o with its lines intact, less one trailing newline; the exit status lands in status when asked for. */
static char *
func_guest (char *o, const char *funcname, int (*guest_main) (int, char **),
            int ac, char **av, const char *input, int *status)
{
  int out[2], in[2] = { -1, -1 }, q[2] = { -1, -1 };
  const char *s = input;
  size_t n = input != NULL ? strlen (input) : 0;
  void (*pipe_handler) (int) = SIG_DFL;
  pid_t pid;
  char *buffer;
  size_t i = 0;
  int st = 0;

  if (pipe (out) < 0 || pipe (q) < 0 || (n > 0 && pipe (in) < 0))
    OSS (fatal, NILF, _("$(%s ...): pipe: %s"), funcname, strerror (errno));

  fflush (stdout);
  fflush (stderr);
  pid = fork ();
  if (pid < 0)
    OSS (fatal, NILF, _("$(%s ...): fork: %s"), funcname, strerror (errno));
  if (pid == 0)
    {
      if (in[0] >= 0)
        {
          dup2 (in[0], 0);
          close (in[0]);
          close (in[1]);
        }
      else
        {
          int nul = open ("/dev/null", O_RDONLY);
          if (nul >= 0)
            dup2 (nul, 0);
        }
      dup2 (out[1], 1);
      close (out[0]);
      close (out[1]);
      close (q[0]);
      amk_queue_fd = q[1];
      optind = 0;
      amk_pool_forget_held ();
      amk_exit (guest_main (ac, av));
    }

  close (out[1]);
  close (q[1]);
  if (in[0] >= 0)
    close (in[0]);
  /* A guest that stops reading early answers the next write with EPIPE, which must not end make; the feed just ends.  */
  if (in[1] >= 0)
    {
      fcntl (in[1], F_SETFL, fcntl (in[1], F_GETFL) | O_NONBLOCK);
      pipe_handler = signal (SIGPIPE, SIG_IGN);
    }

  buffer = amk_collect (&out[0], &i, &q[0], &in[1], s, n);
  if (input != NULL && strlen (input) > 0)
    signal (SIGPIPE, pipe_handler);
  waitpid (pid, &st, 0);
  if (status != NULL)
    *status = WIFEXITED (st) ? WEXITSTATUS (st) : 127;
  else
    shell_completed (WIFEXITED (st) ? WEXITSTATUS (st) : 127, WIFSIGNALED (st) ? WTERMSIG (st) : 0);

  /* One trailing newline goes, as $(file <) drops it; any before it stay.  */
  if (i > 0 && buffer[i - 1] == '\n')
    {
      --i;
      if (i > 0 && buffer[i - 1] == '\r')
        --i;
    }
  if (i > 0)
    o = variable_buffer_output (o, buffer, i);
  free (buffer);
  return o;
}

/* Split a list in place into av as a shell would, honoring quotes and backslashes and expanding nothing; returns the count, and the buffer stays the caller's. */
int
amk_split_argv (char *args, char **av, int max)
{
  int ac = 0;
  char *p = args;
  char *w = args;
  while (ac < max)
    {
      char quote = 0;
      while (*p == ' ' || *p == '\t')
        ++p;
      if (!*p)
        break;
      av[ac++] = w;
      while (*p && (quote || (*p != ' ' && *p != '\t')))
        {
          if (!quote && (*p == '\'' || *p == '"'))
            quote = *p++;
          else if (*p == quote)
            {
              quote = 0;
              ++p;
            }
          else
            {
              if (*p == '\\' && p[1] && (!quote || (quote == '"' && (p[1] == '"' || p[1] == '\\'))))
                ++p;
              *w++ = *p++;
            }
        }
      if (*p)
        ++p;
      *w++ = '\0';
    }
  return ac;
}

static char *amk_filter_expand (char *o, const struct amk_engine *e, const char *prog, const char *input, const char *funcname);

/* A call's nonzero status as the failure of that call, through amk_fail.  */
static void
amk_engine_failed (const struct amk_engine *e, const char *funcname, int status)
{
  char why[256];
  snprintf (why, sizeof why, "%s: %s exited with status %d", funcname, e->name, status);
  amk_fail (why);
}

/* Every engine builtin: $(name program[,input]) and $(name.argv options,program[,input]), the argv built the way the row says; a row with a filter runs the plain form in this process; a nonzero status fails the call. */
char *
func_engine (char *o, char **argv, const char *funcname)
{
  const struct amk_engine *e = amk_engine_by_name (funcname);
  char *av[64];
  char *opts = NULL;
  char *lead = NULL;
  char *args = NULL;
  int ac = 1, status = 0;
  if (e->workspace != NULL && e->workspace->filter != NULL && strchr (funcname, '.') == NULL)
    return amk_filter_expand (o, e, argv[0], argv[1], funcname);
  av[0] = (char *) e->name;
  if (strchr (funcname, '.'))
    {
      opts = xstrdup (*argv++);
      ac += amk_split_argv (opts, av + ac, 30);
    }
  if (e->cli->lead != NULL)
    {
      lead = xstrdup (e->cli->lead);
      ac += amk_split_argv (lead, av + ac, 8);
    }
  if (e->cli->cmdline)
    {
      args = xstrdup (argv[0]);
      ac += amk_split_argv (args, av + ac, 62 - ac);
    }
  else
    av[ac++] = argv[0];
  av[ac] = NULL;
  o = func_guest (o, funcname, e->cli->main, ac, av, argv[1], &status);
  shell_completed (status, 0);
  free (opts);
  free (lead);
  free (args);
  if (status != 0)
    amk_engine_failed (e, funcname, status);
  return o;
}

/* An imported target's job, inside its fork: a state engine runs the program in main, the state the module's imports and execs left, with its output on the job's stdout; a target with flags, the word fresh or the engine's own options, runs the engine's entry point over them instead, as every engine without a state does.  Handle writes have no queue, so they end with the job.  */
void
amk_engine_program (const struct amk_engine *e, const char *flags, const char *program)
{
  char *av[64];
  char *args = NULL;
  int ac = 1;
  if (flags != NULL && streq (flags, "fresh"))
    flags = NULL;
  else if (flags == NULL && e->state != NULL)
    {
      void *state = amk_ns_state (e, "main", 1);
      int rc;
      amk_in_engine_job = 1;
      ++amk_guests;
      rc = e->state->exec (state, &amk_sink_stdout, program);
      fflush (stdout);
      amk_exit (rc);
    }
  av[0] = (char *) e->name;
  if (flags != NULL)
    ac += amk_split_argv (xstrdup (flags), av + ac, 30);
  if (e->cli->lead != NULL)
    ac += amk_split_argv (xstrdup (e->cli->lead), av + ac, 8);
  if (e->cli->cmdline)
    {
      args = xstrdup (program);
      ac += amk_split_argv (args, av + ac, 62 - ac);
    }
  else
    av[ac++] = (char *) program;
  av[ac] = NULL;
  amk_queue_fd = -1;
  optind = 0;
  amk_exit (e->cli->main (ac, av));
}

/* The expansion being built, as a sink: what an engine writes lands in make's own buffer at the call's place, with no copy between.  */
extern char *variable_buffer;

void
amk_expand_write (struct amk_sink *s, const char *p, size_t n)
{
  struct amk_expand_sink *e = (struct amk_expand_sink *) s;
  e->o = variable_buffer_output (e->o, p, n);
}

/* A cli engine's main over argv with input on its stdin: its stdout as a new string with its newlines intact, and its exit status.  The expansion in progress, if any, is set aside for the run.  */
char *
amk_engine_filter (const struct amk_engine *e, int ac, char **av, const char *input, int *status)
{
  char *saved, *o, *out;
  size_t saved_len, n;
  install_variable_buffer (&saved, &saved_len);
  o = func_guest (variable_buffer, e->name, e->cli->main, ac, av, input, status);
  n = o - variable_buffer;
  out = xmalloc (n + 2);
  memcpy (out, variable_buffer, n);
  out[n] = '\n';
  out[n + 1] = '\0';
  restore_variable_buffer (saved, saved_len);
  return out;
}

static void
amk_stderr_write (struct amk_sink *s, const char *p, size_t n)
{
  (void) s;
  fwrite (p, 1, n, stderr);
}

struct amk_sink amk_sink_stderr = { amk_stderr_write };

static void
amk_stdout_write (struct amk_sink *s, const char *p, size_t n)
{
  (void) s;
  fwrite (p, 1, n, stdout);
  fflush (stdout);
}

struct amk_sink amk_sink_stdout = { amk_stdout_write };

/* The stateless filter of a row that has one, run in this process over the input text, its output at the call's place less one trailing newline; a status the engine did not answer with fails the call.  */
static char *
amk_filter_expand (char *o, const struct amk_engine *e, const char *prog, const char *input, const char *funcname)
{
  struct amk_expand_sink sink;
  size_t start = o - variable_buffer;
  int rc;

  sink.base.write = amk_expand_write;
  sink.o = o;
  amk_ns_answered_take ();
  rc = e->workspace->filter (&sink.base, prog, input != NULL ? input : "");
  shell_completed (rc, 0);
  o = sink.o;
  if (rc != 0 && !amk_ns_answered_take ())
    amk_engine_failed (e, funcname, rc);
  if ((size_t) (o - variable_buffer) > start && o[-1] == '\n')
    {
      --o;
      if ((size_t) (o - variable_buffer) > start && o[-1] == '\r')
        --o;
    }
  return o;
}

/* The engine whose kept-state call is running, so a function registered during it is credited to that engine.  */
const char *amk_binding_engine;
unsigned int amk_guests;
int amk_in_engine_job;

/* A name appended once to an engine's ledger of what it gave make, its fxns or its vars.  */
void
amk_binding_add (const char *engine, const char *kind, const char *name, size_t len)
{
  char var[96];
  struct variable *v;
  const char *old, *p, *w;
  size_t wlen;
  char *val;

  snprintf (var, sizeof var, "%s.__%s__", engine, kind);
  v = lookup_variable (var, strlen (var));
  old = v != NULL ? v->value : "";
  p = old;
  while ((w = find_next_token (&p, &wlen)) != NULL)
    if (wlen == len && memcmp (w, name, len) == 0)
      return;
  val = xmalloc (strlen (old) + len + 2);
  sprintf (val, "%s%s%.*s", old, *old ? " " : "", (int) len, name);
  define_variable_global (var, strlen (var), val, o_file, 0, NILF);
  free (val);
}

/* An import's printed names that are not functions, each into the engine's ledger as a variable it gave make.  */
void
amk_binding_vars (const char *engine, const char *text, size_t len)
{
  char *names = xstrndup (text, len);
  const char *p = names, *w;
  size_t wlen;

  while ((w = find_next_token (&p, &wlen)) != NULL)
    {
      char *name = xstrndup (w, wlen);
      if (!amk_function_exists (name))
        amk_binding_add (engine, "vars", w, wlen);
      free (name);
    }
  free (names);
}

/* $(amk.fxns? engines...) and $(amk.vars? engines...): what each named engine gave make, its functions or its variables, in order; commas and spaces both separate names.  */
char *
func_bindings (char *o, char **argv, const char *funcname)
{
  const char *kind = strstr (funcname, "fxns") != NULL ? "fxns" : "vars";
  const char *p, *w;
  size_t wlen;
  int first = 1;

  for (; *argv != NULL; ++argv)
    for (p = *argv; (w = find_next_token (&p, &wlen)) != NULL;)
      {
        char var[96];
        struct variable *v;

        snprintf (var, sizeof var, "%.*s.__%s__", (int) wlen, w, kind);
        v = lookup_variable (var, strlen (var));
        if (v != NULL && *v->value != '\0')
          {
            if (!first)
              o = variable_buffer_output (o, " ", 1);
            o = variable_buffer_output (o, v->value, strlen (v->value));
            first = 0;
          }
      }
  return o;
}
