/* The parser front end: --parser picks a parser, and every word after --parse goes to it unread.  */

#include "makeint.h"

#include "amk.h"

/* A name with a slash is a path; any other is amk/<name>.mk under the first library root that has it, else the binary's own among its builtins.  */
static char *
parse_resolve (const char *name)
{
  const char **roots;
  size_t n, i;
  struct stat st;
  char *p;
  if (strchr (name, '/'))
    return xstrdup (name);
  roots = amk_load_roots (&n);
  for (i = 0; i < n; ++i)
    {
      p = xmalloc (strlen (roots[i]) + strlen (name) + 9);
      sprintf (p, "%s/amk/%s.mk", roots[i], name);
      if (stat (p, &st) == 0)
        return p;
      free (p);
    }
  p = xmalloc (strlen (name) + 32);
  sprintf (p, "/zip/usr/share/amk-builtins/%s.mk", name);
  if (stat (p, &st) == 0)
    return p;
  free (p);
  fprintf (stderr, "amk: --parser: no parser %s\n", name);
  exit (MAKE_FAILURE);
}

void
amk_phase_cli_dispatch (int *argcp, char ***argvp)
{
  int argc = *argcp, i = 1, j;
  char **argv = *argvp, **av, *parser, var[48];
  const char *name = "mkparse";
  size_t len;

  if (argc >= 3 && strcmp (argv[1], "--parser") == 0)
    name = argv[2], i = 3;
  else if (argc >= 2 && strncmp (argv[1], "--parser=", 9) == 0)
    name = argv[1] + 9, i = 2;
  if (i >= argc || strcmp (argv[i], "--parse") != 0)
    {
      if (i == 1)
        return;
      fputs ("amk: --parser needs --parse\n", stderr);
      exit (MAKE_FAILURE);
    }
  parser = parse_resolve (name);
  ++i;
  len = strlen (parser);
  if (len < 3 || strcmp (parser + len - 3, ".mk") != 0)
    {
      argv[i - 1] = parser;
      execv (parser, argv + i - 1);
      fprintf (stderr, "amk: --parser: cannot run %s\n", parser);
      exit (MAKE_FAILURE);
    }
  /* A parser run is a make run, so a bundle's entry stays out of it as it does for any booted run.  */
  setenv ("AMK_BOOTED", "1", 1);
  sprintf (var, "%d", argc - i);
  setenv ("AMK_PARSE_ARGC", var, 1);
  for (j = i; j < argc; ++j)
    {
      sprintf (var, "AMK_PARSE_ARG_%d", j - i + 1);
      setenv (var, argv[j], 1);
    }
  av = xmalloc (7 * sizeof *av);
  av[0] = argv[0];
  av[1] = (char *) "-s";
  av[2] = (char *) "--no-print-directory";
  av[3] = (char *) "-f";
  av[4] = parser;
  av[5] = (char *) "amk.parse";
  av[6] = NULL;
  *argcp = 6;
  *argvp = av;
}
