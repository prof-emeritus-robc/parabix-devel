# Utilities

Parabix versions of common text utilities.

| Tool | Purpose |
|---|---|
| `wc [options] <input file ...>` | Count lines, words and characters (`wc`) |
| `hexlines [options] <input file>` | Write each line in hexadecimal, keeping the line feeds |

## Word Count

The Parabix wc is an implementation of the system wc command.  Counting options:


```
      -l - Report the number of lines in each input file.
      -w - Report the number of words in each input file.
      -m - Report the number of characters in each input file (override -c).
      -c - Report the number of bytes in each input file (override -m).
```

It also supports recursive file traversal and control.

```
  -D=<value>                       - Processing mode for devices:
    =read                          -   Treat devices as files to be searched.
    =skip                          -   Silently skip devices.
  -d=<value>                       - Processing mode for directories:
    =read                          -   Print an error message for any listed directories.
    =skip                          -   Silently skip directories.
    =recurse                       -   Recursive process directories, equivalent to -r.
  --exclude=<string>               - Exclude files matching the given filename GLOB pattern.
  --exclude-dir=<string>           - Exclude directories matching the given pattern.
  --exclude-from=<string>          - Exclude files matching filename GLOB patterns from the given file.
  --exclude-per-directory=<string> - File in each directory specifying files to exclude while recursing (default .gitignore; used by default only by icgrep).  Empty for none.
  --include=<string>               - Include only files matching the given filename GLOB pattern(s).
  --include-dir=<string>           - Include directories matching the given pattern.
  -R                               - Recursively process files within directories, following symlinks at all levels.
  -r                               - Recursively process files within directories, (but follow only top-level symlinks unless -R).
```


## Hexlines

hexlines generates a hexadecimal print out of each line of a given `<input file>`.


## Building and installing

`wc` is built and installed under its own name (`make wc`, `make install-wc`), so it hides
the system command when the installation directory comes first on the `PATH`;
see the [README](README.md) and [doc/install.md](doc/install.md).
