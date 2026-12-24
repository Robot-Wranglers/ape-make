# usr/share/amk

The amk dialect, the binary's own payload members: under `usr/`, a strip keeps them and
no bundle verb removes or replaces them. The engine reads them from the zip by path.

| Path | Holds |
| --- | --- |
| `init.dialect` | the prelude make reads before every makefile |
| `m5.mk` | the templating substrate the prelude includes |
| `awklib/` | libraries: shared definitions (grammar symbols, helpers, common lowerings) loaded ahead of a program with `-f`, never run alone |
| `comp/` | programs: one rewrite per file, reading make source on stdin and writing it on stdout |

The awk sources are the preprocessor, the pass that rewrites a makefile before make parses it.

A program's header comment says what it rewrites and which libraries it runs behind.
Every program loads `awklib/globals.awk` first, then `awklib/functions.awk`, for example:

```sh
awk -f awklib/globals.awk -f awklib/functions.awk -f awklib/callforms.awk -f comp/targetdecorators.awk
```
