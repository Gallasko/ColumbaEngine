# columba

`columba` runs a PgScript program in a window, with no C++ and no CMake: the engine's ECS, renderer and input,
scripted.

```
columba path/to/main.pg                        run a program (or a folder with a main.pg)
```

## Export

An export writes the program so that it runs without columba, for any of the four targets, from Linux or Windows:

```
columba --export OUT main.pg                   a Linux or Windows folder, for the system columba runs on
columba --export OUT --target windows main.pg  a Windows folder (--target linux: a Linux one)
columba --export-web OUT main.pg               a web page, with threads
columba --export-web OUT --no-threads main.pg  a web page without threads, for any host and any frame
```

- The exports copy the runners of `runners/`, which this download brings for every target. Every `native fun` runs
  as bytecode: compiling them to C++ or wasm takes a build of the engine from its sources.
- A threaded page needs a server that sends `Cross-Origin-Opener-Policy: same-origin` and
  `Cross-Origin-Embedder-Policy: require-corp`. A page made with `--no-threads` runs on any static host.
- A Linux export made on Windows is written as `OUT.tar.gz`, which keeps the executable's permission.
- Keep `runners/` with the `columba` it came with: an export refuses runners of another build.

The language, the engine's API and every option: [examples/Columba/README.md](https://github.com/Gallasko/ColumbaEngine/blob/main/examples/Columba/README.md).
