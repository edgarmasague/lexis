<p align="center">
  <img src="assets/lexis-logo.jpeg" alt="Lexis — Independent Translation Engine" width="600">
</p>

# Lexis · Independent Translation Engine

> *"Lex una, linguae multae."*
> *One law, many languages.*

**Lexis** (from the Greek *Léxis*: word / from the Latin *Lex*: law) is an agnostic, minimalist and lightweight translation system designed under the **Unix** philosophy.

It separates human text from source code using a lightweight `.lex` format based on `key::value` entries and printf-style placeholders.  
Most translation systems are tied to a framework, a programming language, or a complex file format.  
Lexis solves a simpler problem store translations in a portable, human-readable, runtime-agnostic format that works the same way everywhere.

Designed to work everywhere:

| Runtime | Status     |
| ------- | ---------- |
| [Python](runtimes/python/README.md)  | ✅ stable  |
| [Bash](runtimes/bash/README.md)    | ✅ stable  |
| [PHP](runtimes/php/README.md)     | ✅ stable  |
| [TypeScript](runtimes/ts/README.md)| ✅ stable  |
| C       | 🔜 planned |
| Lua     | 🔜 planned |
| JS      | 🔜 planned |

---

## Demo

<p align="center">
  <img src="assets/lexis-demo.gif" alt="Lexis demo" width="700">
</p>

---


## Philosophy

Lexis follows a small and strict philosophy:

| Principle           | Description                                   |
| ------------------- | --------------------------------------------- |
| **Minimalism**      | No JSON, YAML, XML or complex parsing         |
| **Portability**     | Same format across all languages              |
| **Predictability**  | Flat structure, deterministic behavior        |
| **Unix Philosophy** | Small format, simple rules                    |
| **Performance**     | Fast parsing with lightweight implementations |

Lexis intentionally avoids complexity.

No nesting.
No logic.
No imports.
No namespaces.
No magic.

---

## Why Lexis?

JSON:
- Requires parsers
- Nested structures
- Language-specific tooling

YAML:
- Complex grammar
- Easy to break with indentation

gettext:
- Powerful but heavyweight

Lexis:
- One separator
- Flat structure
- Portable
- Predictable

---

## The `.lex` Format

Lexis uses a simple separator:

```text
key::value
```

Example:

```
# lang/es.lex
welcome::Bienvenido a %s
modules_available::Módulos Disponibles
modules_available_list::Lista de Módulos Disponibles
error_file::No se encontró el archivo: %s
```

## Features

- UTF-8 support
- printf-style placeholders
- escape sequences
- automatic locale detection
- fallback locale support
- lazy runtime caching
- runtime agnostic
- zero external dependencies

## Placeholders

Lexis uses printf-style placeholders.

| Placeholder | Type                 |
| ----------- | -------------------- |
| `%s`        | String               |
| `%d` or `i` | Integer              |
| `%f`        | Float                |
| `%x`        | Hexadecimal          |
| `%o`        | Octal                |
| `%c`        | Character            |
| `%%`        | Literal percent sign |

> **Note:** Placeholders follow a small closed grammar: `%[-][0][width][.precision]specifier`. See `docs/FORMAT_SPECIFIERS.md`.

Example:

```text
welcome::Welcome %s
progress::Progress: %d%%
```

---

## Escapes

Lexis supports lightweight escape sequences inside values.

| Sequence | Result          |
| -------- | --------------- |
| `\n`     | Newline         |
| `\t`     | Tab             |
| `\\`     | Backslash       |
| `\"`     | Double quote    |
| `\r`     | Carriage return |
| `\b`     | Backspace       |
| `\v`     | Vertical tab    |

Unknown escape sequences remain unchanged.  
Example:

```text
multiline::Line 1\nLine 2

path::C:\\Program Files\\Lexis

quote::\"Lex una, linguae multae.\"
```

## Example Usage

### Translation File

```text
# lang/en.lex

welcome::Welcome %s
modules_available::Modules Available
error_file::File not found: %s
progress::Progress: %d%%
```
---

## Generic Runtime Usage

Load the `.lex` file using any compatible Lexis runtime.

```text
get("welcome", "Lexis")
→ Welcome Lexis
```

```text
get("modules_available")
→ Modules Available
```

```text
get("error_file", "config.txt")
→ File not found: config.txt
```

```text
get("progress", 80)
→ Progress: 80%
```

```text
get_or_default("missing", "Hello %s", "Alice")
→ Hello Alice
```

### Locale Detection

Lexis automatically detects the system locale from `$LANG`.

```text
$LANG=es_ES.UTF-8
→ tries es_ES.lex, es_ES/main.lex, es.lex, es/main.lex in order, then fallback
```

If the requested locale resolution chain fails, it falls back to `en` by default.

## Runtime Behavior

Lexis runtimes follow a strongly recommended hybrid loading strategy:

| Phase  | Strategy                           |
| ------ | ---------------------------------- |
| Load   | Eager parsing and validation       |
| Access | Lazy escape processing and caching |

This ensures:

- malformed files fail immediately
- duplicate keys are detected on load
- runtime lookups remain fast

## Project Structure

```text
lexis/
├── .github/
│   ├── workflows/
│   │   ├── bash.yml
│   │   ├── c.yml
│   │   ├── cs.yml
│   │   ├── go.yml
│   │   ├── php.yml
│   │   ├── python.yml
│   │   └── ts.yml
├── assets/
│   ├── lexis-demo.gif
│   ├── lexis-logo.jpeg
│   └── lexis.cast
├── docs/
│   ├── LEX_FORMAT_SPEC.md
│   ├── FORMAT_SPECIFIERS.md
│   ├── RUNTIME_TEMPLATE.md
│   ├── FAQ.md
│   └── DESIGN_DECISIONS.md
│
├── lang/
│   ├── en.lex
│   └── es.lex
│
├── runtimes/
│   ├── bash/
│   │   ├── README.md
│   │   └── lexis.sh
│   ├── c/
│   │   ├── README.md
│   │   ├── lexis.c
│   │   └── lexis.h
│   ├── cs/
│   │   ├── README.md
│   │   ├── lexis.csproj
│   │   └── lexis.cs
│   ├── go/
│   │   ├── README.md
│   │   ├── go.mod
│   │   └── lexis.go
│   ├── php/
│   │   ├── README.md
│   │   ├── lexis.php
│   │   └── LexisServiceProvider.php
│   ├── python/
│   │   ├── README.md
│   │   └── lexis.py
│   └── ts/
│       ├── README.md
│       └── lexis.ts
│
├── tests/
│   ├── README.md
│   ├── TESTS.md
│   ├── fixtures/
│   │   ├── test.lex
│   │   ├── en.lex
│   │   ├── es.lex
│   │   ├── empty.lex
│   │   ├── duplicate_key.lex
│   │   ├── malformed_line.lex
│   │   └── empty_key.lex
│   └── runtimes/
│       ├── bash/
│       │   └── test.sh
│       ├── c/
│       │   └── test.c
│       ├── cs/
│       │   ├── test.csproj
│       │   └── test.cs
│       ├── go/
│       │   ├── go.mod
│       │   └── test.go
│       ├── php/
│       │   └── test.php
│       ├── python/
│       │   └── test.py
│       └── ts/
│           └── test.ts
│
├── README.md
├── WORKFLOW.md
├── CHANGELOG.md
└── CONTRIBUTING.md
```

---

## Specification

Official documents:

| Document                  | Description                          |
| ------------------------- | ------------------------------------ |
| `LEX_FORMAT_SPEC.md`      | Official `.lex` format specification |
| `FORMAT_SPECIFIERS.md`    | Normative behavior and grammar of all placeholders    |
| `RUNTIME_TEMPLATE.md`     | Runtime implementation guidelines    |
| `TESTS.md`                | Formal conformance test suite        |

## What Lexis Is Not

Lexis deliberately excludes:

- nesting
- imports
- multiline blocks
- logic
- conditionals
- pluralization systems
- namespaces
- heavy serialization formats

Use `\n` for multiline text.

## Versioning

| Version | Meaning                                        |
| ------- | ---------------------------------------------- |
| `0.x`   | Development                                    |
| `1.0`   | Stable core specification                      |
| `1.x`   | Revisions that keep every valid 1.0 file valid |

## Goal

Lexis is designed to remain understandable without external tooling or complex parsing logic.  
The format is the law.  
The implementation is free.

## License

MIT License

> *Lex una, linguae multae.*