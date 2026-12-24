# amk

<p align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/img/icon-dark.svg"><img src="docs/img/icon.svg" width="60%" alt="amk"></picture></p>

**amk** is ape-make, an actually portable cosmopolitan <code>make</code>.  It's a drop in replacement forked from make-4.4.1, supporting a superset of Makefile with enough brand new superpowers that it's a distinct dialect.  Besides being an APE'd version of `make`, **amk also makes APEs**, using a process that works with a variety of languages, which is helpful for many kinds of packaging/distribution challenges.


**Documentation: <https://robot-wranglers.github.io/ape-make/>**

|                                                                            |                                         |
| -------------------------------------------------------------------------- | --------------------------------------- |
| [Overview](https://robot-wranglers.github.io/ape-make/)                    | features, engines, modules, the zygote  |
| [FFI](https://robot-wranglers.github.io/ape-make/FFI/)                     | engines and how guests and host talk    |
| [Runtime](https://robot-wranglers.github.io/ape-make/runtime/)             | concurrency, jobs, pools, actors        |
| [dsys](https://robot-wranglers.github.io/ape-make/dsys/)                   | state machines, petri nets, workflows   |
| [Developers](https://robot-wranglers.github.io/ape-make/dev/)              | building and testing from a clone       |

<a id="install"></a>

## Install

```bash
curl -fsSLO \
  https://github.com/Robot-Wranglers/ape-make/releases/latest/download/amk
chmod +x amk
mkdir -p ~/.local/bin && mv amk ~/.local/bin/
amk --version
```