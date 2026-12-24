# py2low

Small native Python transpiler that outputs C11, C++17, and x86-64 NASM assembly from the same source file (either one target or all three at once).

Written in plain C++17 with no external libraries.

## Build

Requires `g++` (MinGW-w64 on Windows or GCC/Clang on Linux):

```sh
# Windows
build.bat

# Linux / MSYS2
make
```

## Usage

```sh
# emit file.c, file.cpp, file.asm next to file.py
py2low script.py

# pick a specific target (c, cpp, asm, all)
py2low script.py -t asm --abi win64
py2low script.py -t c -o out.c
py2low script.py -t all -o build/

# inline snippet to stdout
py2low -e "print(2 ** 10)"
```

To assemble and link the `.asm` output on Windows:

```sh
nasm -f win64 script.asm -o script.obj
gcc script.obj -o script.exe
```

On Linux (`--abi sysv`):

```sh
nasm -f elf64 script.asm -o script.o
gcc -no-pie script.o -o script -lm
```

## Supported subset

- `int`, `float`, `bool`, `str`, `list` (int/float), simple `class` with `__init__` and methods
- `def`, recursion, default arguments, optional type annotations
- `if` / `elif` / `else`, `while`, `for i in range(...)`, `for x in arr`, `break`, `continue`
- arithmetic (`+`, `-`, `*`, `/`, `//`, `%`, `**`), bitwise ops, chained comparisons, ternary `a if c else b`, tuple swap `a, b = b, a`
- built-ins: `print`, `len`, `abs`, `min`, `max`, `int`, `float`, `pow`, `sum`

Not supported: dynamic dicts/sets, exceptions, closures, imports, runtime dynamic typing.
