/* The guest handle's make side: variable reads and writes, eval, the queue a forked guest's writes ride up, the collector, $(amk.goal), $(amk.stdin), the make functions guests define, and the deadline every guest shares.  */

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
#include <sys/wait.h>
#include <time.h>
#include "amk.h"

#include <setjmp.h>

/* Inside a forked guest, the pipe every write goes up as a record; anywhere else, none, and a write applies at once.  */
int amk_queue_fd = -1;

/* Whether make has built its variable tables: not yet under an engine flag, where the guest runs before any makefile.  */
int
amk_has_db (void)
{
  return current_variable_set_list != NULL && current_variable_set_list->set->table.ht_vec != NULL;
}

/* The value a guest reads through its variable proxy: expanded the way a reference would be, and null rather than empty for a name make has never seen.  */
char *
amk_var_get (const char *name)
{
  struct variable *v;
  if (!amk_has_db ())
    return NULL;
  v = lookup_variable (name, strlen (name));
  if (v == NULL)
    return NULL;
  return recursively_expand (v);
}

/* The value a guest reads through its raw variable proxy: the text as stored, never expanded, and null for a name make has never seen.  */
char *
amk_var_raw_get (const char *name)
{
  struct variable *v;
  if (!amk_has_db ())
    return NULL;
  v = lookup_variable (name, strlen (name));
  if (v == NULL)
    return NULL;
  return xstrdup (v->value);
}

static void
amk_queue_write (int fd, const char *s, size_t n)
{
  while (n > 0)
    {
      ssize_t w = write (fd, s, n);
      if (w < 0 && errno == EINTR)
        continue;
      if (w <= 0)
        return;
      s += w;
      n -= w;
    }
}

/* One record: the kind, the two lengths, then the two bodies back to back.  */
static void
amk_queue_record (char kind, const char *a, const char *b)
{
  char head[64];
  size_t la = strlen (a);
  size_t lb = b ? strlen (b) : 0;
  int n = snprintf (head, sizeof head, "%c %lu %lu\n", kind, (unsigned long) la, (unsigned long) lb);
  amk_queue_write (amk_queue_fd, head, (size_t) n);
  amk_queue_write (amk_queue_fd, a, la);
  if (lb > 0)
    amk_queue_write (amk_queue_fd, b, lb);
}

/* A simple variable with the literal value, at file origin so an override still wins; queued from a forked guest.  */
void
amk_var_set (const char *name, const char *value)
{
  if (amk_queue_fd >= 0)
    {
      amk_queue_record ('V', name, value);
      return;
    }
  if (!amk_has_db ())
    return;
  define_variable_global (name, strlen (name), value, o_file, 0, NILF);
}

/* A recursive variable with the text as written, as a define makes one, at file origin; queued from a forked guest.  */
void
amk_var_raw_set (const char *name, const char *value)
{
  if (amk_queue_fd >= 0)
    {
      amk_queue_record ('D', name, value);
      return;
    }
  if (!amk_has_db ())
    return;
  define_variable_global (name, strlen (name), value, o_file, 1, NILF);
}

/* Text read as makefile syntax; queued from a forked guest.  */
void
amk_eval (const char *text)
{
  if (amk_queue_fd >= 0)
    {
      amk_queue_record ('E', text, NULL);
      return;
    }
  if (!amk_has_db ())
    return;
  gmk_eval (text, NULL);
}

/* The parent's side of the queue: every whole record in the buffer applied in order, a partial one left for the next read; the bytes consumed are returned.  */
static size_t
amk_queue_apply (const char *buf, size_t len)
{
  size_t pos = 0;
  while (pos < len)
    {
      char kind;
      unsigned long la, lb;
      int used = 0;
      char *a, *b;
      if (memchr (buf + pos, '\n', len - pos) == NULL
          || sscanf (buf + pos, "%c %lu %lu\n%n", &kind, &la, &lb, &used) < 3 || used == 0)
        break;
      if (pos + (size_t) used + la + lb > len)
        break;
      pos += (size_t) used;
      a = xstrndup (buf + pos, la);
      b = xstrndup (buf + pos + la, lb);
      pos += la + lb;
      if (kind == 'V')
        amk_var_set (a, b);
      else if (kind == 'D')
        amk_var_raw_set (a, b);
      else if (kind == 'E')
        amk_eval (a);
      free (a);
      free (b);
    }
  return pos;
}

/* The pipe read once it is ready: whole records applied, a partial one kept in the buffer, and the descriptor closed and set to -1 at its end.  */
void
amk_queue_drain (int *fd, char **buf, size_t *len, size_t *cap)
{
  ssize_t r;
  if (*len == *cap)
    {
      *cap += 4096;
      *buf = xrealloc (*buf, *cap + 1);
    }
  r = read (*fd, *buf + *len, *cap - *len);
  if (r > 0)
    {
      size_t used;
      *len += r;
      (*buf)[*len] = '\0';
      used = amk_queue_apply (*buf, *len);
      memmove (*buf, *buf + used, *len - used);
      *len -= used;
    }
  else if (r == 0 || errno != EINTR)
    {
      close (*fd);
      *fd = -1;
    }
}

/* A child's output and its writes read until both end: the output into a buffer the caller frees, the writes applied by whole records as they come, and a feed, when one is given, written as the child takes it.  Every descriptor is closed and set to -1.  */
char *
amk_collect (int *out, size_t *outlen, int *q, int *in, const char *feed, size_t feedlen)
{
  char *buf = xmalloc (4097), *qbuf = NULL;
  size_t len = 0, cap = 4096, qlen = 0, qcap = 0;

  while (*out >= 0 || *q >= 0)
    {
      struct pollfd fds[3];
      int nfds = 0, iout = -1, iin = -1, iq = -1;
      ssize_t r;

      if (*out >= 0)
        {
          iout = nfds++;
          fds[iout].fd = *out;
          fds[iout].events = POLLIN;
          fds[iout].revents = 0;
        }
      if (in != NULL && *in >= 0)
        {
          iin = nfds++;
          fds[iin].fd = *in;
          fds[iin].events = POLLOUT;
          fds[iin].revents = 0;
        }
      if (*q >= 0)
        {
          iq = nfds++;
          fds[iq].fd = *q;
          fds[iq].events = POLLIN;
          fds[iq].revents = 0;
        }
      if (poll (fds, nfds, -1) < 0)
        {
          if (errno == EINTR)
            continue;
          break;
        }
      if (iin >= 0 && fds[iin].revents != 0)
        {
          ssize_t w = write (*in, feed, feedlen);
          if (w > 0)
            {
              feed += w;
              feedlen -= w;
            }
          else if (w < 0 && errno != EAGAIN && errno != EINTR)
            feedlen = 0;
          if (feedlen == 0)
            {
              close (*in);
              *in = -1;
            }
        }
      if (iq >= 0 && fds[iq].revents != 0)
        amk_queue_drain (q, &qbuf, &qlen, &qcap);
      if (iout < 0 || fds[iout].revents == 0)
        continue;
      if (len == cap)
        {
          cap += 4096;
          buf = xrealloc (buf, cap + 1);
        }
      r = read (*out, buf + len, cap - len);
      if (r < 0 && errno == EINTR)
        continue;
      if (r <= 0)
        {
          close (*out);
          *out = -1;
          continue;
        }
      len += r;
    }
  free (qbuf);
  if (*q >= 0)
    {
      close (*q);
      *q = -1;
    }
  if (*out >= 0)
    {
      close (*out);
      *out = -1;
    }
  if (in != NULL && *in >= 0)
    {
      close (*in);
      *in = -1;
    }
  buf[len] = '\0';
  *outlen = len;
  return buf;
}

/* The goal brought up to date by a fork of this image, then its value read by the value policy: a kept value from its file, a file target in place, and a target whose output is its value but keeps none from what its run printed; null with why set when it failed or left no value.  */
static char *
amk_goal_run (char *name, const char *funcname, char *why, size_t whylen)
{
  char *end, *path = NULL, *value, *words[1];
  struct file *f, ran;
  pid_t pid, got = 0;
  int code = 0, sig = 0, stopped = 0, printed, silent = run_silent, ran_ok;
  enum amk_value_kind kind;

  while (ISSPACE (*name))
    name++;
  end = name + strlen (name);
  while (end > name && ISSPACE (end[-1]))
    *--end = '\0';
  if (*name == '\0')
    OS (fatal, NILF, _("$(%s ...): no goal named"), funcname);
  f = lookup_file (name);
  kind = f != NULL && f->is_target ? amk_value_kind (f) : AMK_VALUE_FILE;
  printed = f != NULL && f->is_target && kind != AMK_VALUE_FILE && f->amk_value == NULL;
  if (printed)
    {
      /* The fork runs the target again even when this make already has, so its record of that is set aside for the fork; the fork echoes no recipe line, since what it prints is the value.  */
      ran = *f;
      f->updated = 0;
      f->command_state = cs_not_started;
      run_silent = 1;
      words[0] = name;
      ran_ok = amk_spawn_capture (NULL, 1, words, &value);
      f->updated = ran.updated;
      f->command_state = ran.command_state;
      run_silent = silent;
      if (ran_ok < 0)
        OSS (fatal, NILF, _("$(%s %s): cannot fork"), funcname, name);
      if (ran_ok > 0)
        snprintf (why, whylen, _("$(%s %s): the goal failed"), funcname, name);
      return value;
    }
  else if (f != NULL && f->is_target && kind == AMK_VALUE_FILE)
    path = xstrdup (name);
  else
    {
      char *dir = amk_goal_dir ();
      path = xmalloc (strlen (dir) + strlen (name) + 2);
      sprintf (path, "%s/%s", dir, name);
      free (dir);
    }

  words[0] = path;
  pid = amk_spawn_goals (1, words, 0, "/dev/null");
  if (pid < 0)
    OSS (fatal, NILF, _("$(%s %s): cannot fork"), funcname, name);
  do
    amk_wait_child (pid, 1, &got, &code, &sig, &stopped);
  while (stopped);
  if (code != 0 || sig != 0)
    {
      snprintf (why, whylen, _("$(%s %s): the goal failed"), funcname, name);
      free (path);
      return NULL;
    }

  value = amk_goal_value (path);
  if (value == NULL)
    snprintf (why, whylen, _("$(%s %s): the goal left no value"), funcname, name);
  free (path);
  return value;
}

/* $(amk.goal name): the goal's value; a failed goal fails the caller, fatal at an expansion and an error a guest can catch through amk.call.  */
char *
amk_func_goal (char *o, char **argv, const char *funcname)
{
  char why[256];
  char *value = amk_goal_run (argv[0], funcname, why, sizeof why);

  if (value == NULL)
    {
      amk_fail (why);
      return o;
    }
  o = variable_buffer_output (o, value, strlen (value));
  free (value);
  return o;
}

/* $(amk.goal.maybe name): the goal's value, or empty when it failed or left none, with amk.goal.maybe.status set to success or failed instead of the run stopping.  */
static char *
amk_func_goal_maybe (void *state UNUSED, const char *fn, unsigned int argc UNUSED, char **argv)
{
  char why[256];
  char *value = amk_goal_run (argv[0], fn, why, sizeof why);
  const char *status = value != NULL ? "success" : "failed";

  define_variable_global ("amk.goal.maybe.status", 21, status, o_file, 0, NILF);
  return value != NULL ? value : xstrdup ("");
}

void
amk_goal_init (void)
{
  amk_func_add ("amk.goal.maybe", NULL, amk_func_goal_maybe);
}

/* The pipes waiting for their recipe lines, each keyed by the target's variable set and the line's index; one is pending for the child about to start.  */
struct amk_stdin
{
  const struct variable_set_list *set;
  unsigned long line;
  int fd;
};
static struct amk_stdin amk_stdins[64];
static const void *amk_stdin_child;
static int amk_stdin_ready = -1;

/* $(amk.stdin text): a pipe that carries the text, filled by a helper detached twice so no one waits on it, and kept for the recipe line being expanded.  */
char *
amk_func_stdin (char *o, char **argv, const char *funcname)
{
  int p[2];
  pid_t pid;
  unsigned int i;

  if (reading_file == NULL)
    OS (fatal, NILF, _("$(%s ...): only in a recipe"), funcname);
  for (i = 0; i < 64 && amk_stdins[i].fd > 0; ++i)
    ;
  if (i == 64 || pipe (p) < 0)
    OS (fatal, NILF, _("$(%s ...): cannot open a pipe"), funcname);
  fflush (NULL);
  pid = fork ();
  if (pid < 0)
    OS (fatal, NILF, _("$(%s ...): cannot fork"), funcname);
  if (pid == 0)
    {
      const char *s = argv[0];
      size_t n = strlen (s);
      if (fork () != 0)
        _exit (0);
      close (p[0]);
      signal (SIGPIPE, SIG_DFL);
      while (n > 0)
        {
          ssize_t w = write (p[1], s, n);
          if (w < 0 && errno == EINTR)
            continue;
          if (w <= 0)
            break;
          s += w;
          n -= w;
        }
      _exit (0);
    }
  waitpid (pid, NULL, 0);
  close (p[1]);
  amk_stdins[i].set = current_variable_set_list;
  amk_stdins[i].line = reading_file->offset;
  amk_stdins[i].fd = p[0];
  return o;
}

/* The child about to run a line: its pipe for that line, if one waits, becomes the ready descriptor.  */
void
amk_stdin_pending (struct child *child)
{
  unsigned int i;
  amk_stdin_child = child;
  amk_stdin_ready = -1;
  for (i = 0; i < 64; ++i)
    if (amk_stdins[i].fd > 0 && amk_stdins[i].set == child->file->variables
        && amk_stdins[i].line == child->command_line - 1)
      {
        amk_stdin_ready = amk_stdins[i].fd;
        amk_stdins[i].fd = 0;
        return;
      }
}

/* The ready pipe when this is the child it waits for, else -1 and make chooses as usual.  */
int
amk_stdin_fd (const void *child)
{
  if (child == amk_stdin_child && amk_stdin_ready >= 0)
    return amk_stdin_ready;
  return -1;
}

/* A finished child: the parent's end of the pipe its line read, and any pipe its lines never ran, go.  */
void
amk_stdin_drop (struct child *child)
{
  unsigned int i;
  if (child == amk_stdin_child)
    {
      if (amk_stdin_ready >= 0)
        close (amk_stdin_ready);
      amk_stdin_ready = -1;
      amk_stdin_child = NULL;
    }
  for (i = 0; i < 64; ++i)
    if (amk_stdins[i].fd > 0 && amk_stdins[i].set == child->file->variables)
      {
        close (amk_stdins[i].fd);
        amk_stdins[i].fd = 0;
      }
}

/* An engine flag followed by a lone dash or by the name of a file: the program is standard input or that file, read whole; any other word is the program itself.  */
void
amk_program_from_stdin (const struct amk_engine *e, int argc, char **argv)
{
  char *buf;
  size_t len = 0, cap = 4096;
  struct stat st;
  int fd = STDIN_FILENO;
  if (e->cli->argv || argc < 2 || (e->cli->tool_main != NULL && strcmp (argv[1], "--") == 0))
    return;
  if (strcmp (argv[1], "-") != 0
      && (stat (argv[1], &st) != 0 || !S_ISREG (st.st_mode) || (fd = open (argv[1], O_RDONLY)) < 0))
    return;
  buf = xmalloc (cap + 1);
  while (1)
    {
      ssize_t r;
      if (len == cap)
        buf = xrealloc (buf, (cap *= 2) + 1);
      r = read (fd, buf + len, cap - len);
      if (r < 0 && errno == EINTR)
        continue;
      if (r <= 0)
        break;
      len += r;
    }
  if (fd != STDIN_FILENO)
    close (fd);
  buf[len] = '\0';
  argv[1] = buf;
}

/* The functions guests defined, each with the state that answers it, so make's call lands in the namespace that made it.  */
struct amk_func
  {
    char *name;
    void *state;
    char *(*fn) (void *state, const char *name, unsigned int argc, char **argv);
  };
static struct amk_func *amk_funcs;
static unsigned int amk_funcs_len;

static struct amk_func *
amk_func_find (const char *name)
{
  unsigned int i;
  for (i = 0; i < amk_funcs_len; ++i)
    if (streq (amk_funcs[i].name, name))
      return &amk_funcs[i];
  return NULL;
}

/* A guest function's raise, recorded by its engine's wrapper with a message naming the engine and the function, until the call that made it takes it; and how many amk_call frames are open to take one.  */
static char amk_raised[1024];
static int amk_raised_set;
static unsigned int amk_call_depth;

/* An eval a guest can catch: where it stands, the process and guest it stands in, and make's state as it was.  */
struct amk_eval_open
  {
    jmp_buf at;
    struct amk_eval_open *outer;
    pid_t pid;
    unsigned int guests;
    char why[sizeof amk_raised];
    char raised[sizeof amk_raised];
    int raised_set;
    unsigned int call_depth;
    const floc *reading;
    const floc **expanding_at;
    struct amk_expanding *expanding;
    struct variable_set_list *vars, *globals;
    struct conditionals *conditionals;
    unsigned long long env;
    char *buffer;
    size_t buffer_len;
    struct amk_lhs lhs;
    int lhs_depth;
    struct amk_prof_frame *prof;
    const char *binding;
    unsigned int call_args;
  };
static struct amk_eval_open *amk_eval_now;
struct amk_expanding *amk_expanding;

/* Whether an eval is open in this process, and whether only make's own frames stand above it, which is when it may be jumped to.  */
static int
amk_eval_is_open (void)
{
  return amk_eval_now != NULL && amk_eval_now->pid == getpid ();
}

static int
amk_eval_may_end (void)
{
  return amk_eval_is_open () && amk_eval_now->guests == amk_guests;
}

/* The frames above the eval are still there while make's state is put back, and gone after the jump.  */
void
amk_eval_fatal (const char *fmt, va_list args)
{
  struct amk_eval_open *t = amk_eval_now;
  struct amk_expanding *x;
  if (!amk_eval_may_end ())
    return;
  vsnprintf (t->why, sizeof t->why, fmt, args);
  for (x = amk_expanding; x != t->expanding; x = x->outer)
    {
      x->v->expanding = 0;
      x->v->exp_count = 0;
    }
  amk_expanding = t->expanding;
  amk_scope_end (t->vars, t->globals);
  reading_file = t->reading;
  expanding_var = t->expanding_at;
  amk_conditionals (t->conditionals);
  env_recursion = t->env;
  amk_lhs = t->lhs;
  amk_lhs_depth = t->lhs_depth;
  amk_prof_top = t->prof;
  amk_binding_engine = t->binding;
  amk_call_args = t->call_args;
  longjmp (t->at, 1);
}

/* A queued eval is read once the guest has ended, so only one read here can answer; a raise a guest inside the text left behind fails it too.  */
const char *
amk_eval_try (const char *text)
{
  static char why[sizeof amk_raised];
  struct amk_eval_open t;
  int failed;
  if (amk_queue_fd >= 0 || !amk_has_db ())
    {
      amk_eval (text);
      return NULL;
    }
  t.outer = amk_eval_now;
  t.pid = getpid ();
  t.guests = amk_guests;
  t.raised_set = amk_raised_set;
  memcpy (t.raised, amk_raised, sizeof t.raised);
  t.call_depth = amk_call_depth;
  t.reading = reading_file;
  t.expanding_at = expanding_var;
  t.expanding = amk_expanding;
  t.vars = current_variable_set_list;
  t.globals = amk_scope_globals ();
  t.conditionals = amk_conditionals (NULL);
  t.env = env_recursion;
  t.lhs = amk_lhs;
  t.lhs_depth = amk_lhs_depth;
  t.prof = amk_prof_top;
  t.binding = amk_binding_engine;
  t.call_args = amk_call_args;
  amk_raised_set = 0;
  amk_call_depth = 0;
  amk_eval_now = &t;
  install_variable_buffer (&t.buffer, &t.buffer_len);
  if (setjmp (t.at) == 0)
    {
      gmk_eval (text, NULL);
      failed = amk_raised_set;
      memcpy (why, amk_raised, sizeof why);
    }
  else
    {
      failed = 1;
      memcpy (why, t.why, sizeof why);
    }
  restore_variable_buffer (t.buffer, t.buffer_len);
  amk_eval_now = t.outer;
  amk_call_depth = t.call_depth;
  amk_raised_set = t.raised_set;
  memcpy (amk_raised, t.raised, sizeof amk_raised);
  return failed ? why : NULL;
}

void
amk_raise (const char *msg)
{
  if (amk_raised_set)
    return;
  snprintf (amk_raised, sizeof amk_raised, "%s", msg);
  amk_raised_set = 1;
}

void
amk_func_raise (const char *engine, const char *name, const char *msg)
{
  char why[sizeof amk_raised];
  snprintf (why, sizeof why, "%s $(%s ...): %s", engine, name, msg != NULL ? msg : "unknown error");
  amk_raise (why);
}

int
amk_call_open (void)
{
  return amk_call_depth > 0;
}

/* Whether make has the name at all, and as which kind: a make function first, since a promoted define is both, else a macro; 0 when neither.  */
static int
amk_kind_of (const char *name)
{
  if (amk_function_exists (name))
    return AMK_AS_FXN;
  if (lookup_variable (name, strlen (name)) != NULL)
    return AMK_AS_MACRO;
  return 0;
}

/* What a guest's name resolves to: the kind for amk_call_as and, in full, the name to call, the name itself or the name under amk.; -1 with the reason in err when neither spelling answers or both do.  */
int
amk_resolve (const char *name, char *full, size_t len, const char **err)
{
  static char why[1024];
  char under[512];
  int bare, prefixed;
  if (!amk_has_db ())
    {
      *err = "no make database, running outside a makefile";
      return -1;
    }
  snprintf (under, sizeof under, "amk.%s", name);
  bare = amk_kind_of (name);
  prefixed = strncmp (name, "amk.", 4) == 0 ? 0 : amk_kind_of (under);
  if (bare == 0 && prefixed == 0)
    {
      snprintf (why, sizeof why, "no function or macro named '%s' or '%s'", name, under);
      *err = why;
      return -1;
    }
  if (bare != 0 && prefixed != 0)
    {
      snprintf (why, sizeof why, "'%s' is ambiguous: both '%s' and '%s' exist; call one by its full name with amk.fxn or amk.macro", name, name, under);
      *err = why;
      return -1;
    }
  snprintf (full, len, "%s", bare != 0 ? name : under);
  return bare != 0 ? bare : prefixed;
}

/* The cascade: the name resolved, then that one layer called.  */
char *
amk_call (const char *name, unsigned int argc, const char **args, const char **err)
{
  char full[512];
  int kind;
  if (!amk_has_db ())
    {
      *err = "no make database, running outside a makefile";
      return NULL;
    }
  kind = amk_resolve (name, full, sizeof full, err);
  if (kind < 0)
    return NULL;
  return amk_call_as (kind, full, argc, args, err);
}

/* A call by kind: the cascade for any, else that layer by the name given.  */
char *
amk_call_kind (int kind, const char *name, unsigned int argc, const char **args, const char **err)
{
  return kind == AMK_AS_ANY ? amk_call (name, argc, args, err) : amk_call_as (kind, name, argc, args, err);
}

/* A failed call fails whoever made it: the error of the open amk_call, or of an open eval once the guests above it return, or fatal at the expansion with the makefile's line.  */
void
amk_fail (const char *why)
{
  if (amk_call_depth > 0 || (amk_eval_is_open () && !amk_eval_may_end ()))
    amk_raise (why);
  else
    OS (fatal, reading_file, "%s", why);
}

/* For a guest that can neither go on nor raise: fatal whoever is waiting.  */
void
amk_end (const char *why)
{
  OS (fatal, reading_file, "%s", why);
}

void
amk_call_enter (void)
{
  ++amk_call_depth;
}

/* For amk_call: a raise inside the call answers null with the raise's message, then a passed deadline with its own.  */
int
amk_call_leave (const char **err)
{
  static char why[sizeof amk_raised];
  --amk_call_depth;
  if (amk_raised_set)
    {
      amk_raised_set = 0;
      memcpy (why, amk_raised, sizeof why);
      *err = why;
      return 1;
    }
  return amk_deadline_check (err);
}

/* Every guest function enters make as this one, which hands the call to the state that defined the name; a raise with no amk_call open is fatal at the expansion.  */
static char *
amk_func_dispatch (const char *name, unsigned int argc, char **argv)
{
  struct amk_func *f = amk_func_find (name);
  char *s;
  if (f == NULL)
    return NULL;
  ++amk_guests;
  s = f->fn (f->state, name, argc, argv);
  --amk_guests;
  if (amk_raised_set && amk_call_depth == 0)
    {
      amk_raised_set = 0;
      amk_fail (amk_raised);
    }
  return s;
}

/* Registered or replaced, else -1 for a name make has from elsewhere and -2 for one it cannot spell, which define_new_function would end the run over.  */
int
amk_func_add (const char *name, void *state, char *(*fn) (void *state, const char *name, unsigned int argc, char **argv))
{
  struct amk_func *f = amk_func_find (name);
  const char *end = name;
  while (STOP_SET (*end, MAP_USERFUNC))
    ++end;
  if (*name == '.' || *end != '\0' || end == name || end - name > 255)
    return -2;
  if (f != NULL)
    {
      if (f->state != state)
        return -1;
      f->fn = fn;
      return 1;
    }
  if (amk_function_exists (name))
    return -1;
  amk_funcs = xrealloc (amk_funcs, (amk_funcs_len + 1) * sizeof *amk_funcs);
  amk_funcs[amk_funcs_len].name = xstrdup (name);
  amk_funcs[amk_funcs_len].state = state;
  amk_funcs[amk_funcs_len].fn = fn;
  amk_funcs_len++;
  define_new_function (NILF, name, 0, 0, 0, amk_func_dispatch);
  if (name[strlen (name) - 1] == '*')
    amk_star_macro (name, 3);
  return 0;
}

/* The deadline in force for the whole process, as monotonic milliseconds and the budget it came from, so a deadline set in one guest bounds a callee in any other; zero when none is.  */
static struct amk_deadline amk_deadline_now;

static double
amk_deadline_clock (void)
{
  struct timespec t;
  clock_gettime (CLOCK_MONOTONIC, &t);
  return (double) t.tv_sec * 1e3 + (double) t.tv_nsec / 1e6;
}

/* The tighter of ms from now and the deadline in force takes effect, and the one it replaced is kept in saved for amk_deadline_pop.  */
void
amk_deadline_push (long ms, struct amk_deadline *saved)
{
  double at = amk_deadline_clock () + (double) ms;
  *saved = amk_deadline_now;
  if (amk_deadline_now.at == 0 || at < amk_deadline_now.at)
    {
      amk_deadline_now.at = at;
      amk_deadline_now.ms = ms;
    }
}

/* The deadline before the push back in force, answering the budget that had run out, or -1.  */
long
amk_deadline_pop (const struct amk_deadline *saved)
{
  long hit = amk_deadline_expired () ? amk_deadline_now.ms : -1;
  amk_deadline_now = *saved;
  return hit;
}

int
amk_deadline_active (void)
{
  return amk_deadline_now.at > 0;
}

long
amk_deadline_budget (void)
{
  return amk_deadline_now.ms;
}

int
amk_deadline_expired (void)
{
  return amk_deadline_now.at > 0 && amk_deadline_clock () >= amk_deadline_now.at;
}

/* For amk_call: once the deadline has passed, the call answers null with the deadline's message, whatever its callee returned.  */
int
amk_deadline_check (const char **err)
{
  static char why[64];
  if (!amk_deadline_expired ())
    return 0;
  snprintf (why, sizeof why, "deadline: %ld ms", amk_deadline_now.ms);
  *err = why;
  return 1;
}
