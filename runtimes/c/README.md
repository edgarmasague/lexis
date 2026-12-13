# Lexis · C Runtime

Full API documentation for the C runtime.

## Installation

Lexis has **no external dependencies**. It needs a **C11** compiler, a POSIX system
(`stat`, `realpath`, `getcwd`) and a compiler with `unsigned __int128`
(GCC or Clang on a 64-bit target), which `%f` uses for exact rounding.

### Option 1: Direct File Copy (Zero Setup)

Copy `lexis.h` and `lexis.c` from `runtimes/c/` into your project and compile them with it:

```bash
cc -std=c11 -O2 -o app main.c lexis.c
```

### Option 2: From GitHub

Clone the repository and point your compiler at the runtime directory:

```bash
git clone https://github.com/edgarmasague/lexis.git
cc -std=c11 -O2 -I lexis/runtimes/c -o app main.c lexis/runtimes/c/lexis.c
```

## Loading Strategy

The C runtime uses an **eager + lazy** model:

| Phase     | When                         | What                                                                                     |
|-----------|------------------------------|------------------------------------------------------------------------------------------|
| **Eager** | On `lexis_load()` / `lexis_reload()` | Reads and validates the entire file — detects duplicates and malformed lines immediately |
| **Lazy**  | On first `lexis_get()` for a key     | Processes escape sequences and stores the result in cache                                |

> **Note:** The cache holds the value after escape processing and before placeholder formatting.  
> Formatting runs on every `lexis_get()`, because it depends on the arguments.

## Errors

C has no exceptions, so every operation that can fail returns a `LexStatus`.
The four error kinds of the template stay distinguishable:

| `LexStatus`                | Equivalent             | When                                                                                                                    |
|----------------------------|------------------------|-------------------------------------------------------------------------------------------------------------------------|
| `LEX_OK`                   | —                      | Success                                                                                                                 |
| `LEX_ERR_FILE_NOT_FOUND`   | `LexFileNotFoundError` | No `.lex` file for the locale or fallback, the file cannot be read, or `locale`, `fallback_locale` or `name` is invalid |
| `LEX_ERR_KEY_NOT_FOUND`    | `LexKeyNotFoundError`  | The key does not exist                                                                                                  |
| `LEX_ERR_PARSE`            | `LexParseError`        | The file has a malformed line, an empty key, a duplicate key, or invalid UTF-8                                          |
| `LEX_ERR_FORMAT`           | `LexFormatError`       | Missing placeholder argument, or an argument that is invalid for its specifier                                          |
| `LEX_ERR_NOMEM`            | —                      | `malloc` failed (the only addition to the template)                                                                     |

`lexis_error(lex)` returns the message of the last failed call on that instance, and
`lexis_status_name(status)` the name of a status (`"LexParseError"`, ...).

## Arguments

Placeholder arguments are an array of `LexArg` (a tag plus a value). Build them with:

| Constructor        | Type                                                                                  |
|--------------------|---------------------------------------------------------------------------------------|
| `lex_str(s)`       | NUL-terminated string, must be valid UTF-8                                            |
| `lex_int(i)`       | `int64_t`                                                                             |
| `lex_float(f)`     | `double`                                                                              |
| `lex_bool(b)`      | Exists only so Lexis can reject it (`%d`, `%s`, `%f` always raise `LEX_ERR_FORMAT`)   |
| `lex_null()`       | Same as above                                                                         |

`LEX_ARGS(...)` builds the `(args, nargs)` pair for one or more arguments. With no arguments pass `NULL, 0`.

```c
lexis_get(lex, "welcome", &out, LEX_ARGS(lex_str("Alice"), lex_int(3)));
lexis_get(lex, "app_name", &out, NULL, 0);
```

## API

### `Lexis *lexis_new(void)` / `void lexis_free(Lexis *lex)`

`lexis_new()` creates an empty instance (nothing loaded yet) and returns `NULL` on out of memory.
`lexis_free()` releases the instance and everything it owns; `NULL` is accepted.
Every instance is fully isolated from the others.

> **Note:** An instance is **not thread-safe**: `lexis_get()` fills the escape cache lazily, so concurrent
> use of one instance needs external locking.

### `LexStatus lexis_load(lex, lang_dir, locale, fallback_locale, name)`

Loads a `.lex` file. Pass `NULL` for `locale` to auto-detect it from `$LANG`, for `fallback_locale` to use
`"en"`, and for `name` to use `"main"`.  
`lang_dir` is the directory that holds the `.lex` files. Unlike the other runtimes, `lexis_load()` is
**atomic**: if it fails, the instance keeps its previous state.

```c
Lexis *lex = lexis_new();
if (lexis_load(lex, "lang", NULL, NULL, NULL) != LEX_OK) { /* lexis_error(lex) */ }   // detects $LANG
lexis_load(lex, "lang", "fr", NULL, NULL);          // forces locale (falls back if not found)
lexis_load(lex, "lang", "fr", "pt", NULL);          // custom fallback
lexis_load(lex, "lang", "es_VE", NULL, NULL);       // regional locale
lexis_load(lex, "lang", "pt", NULL, "custom");      // custom entry-file name
```

> **Note:** `name` is the entry-file name used by the directory layout (`{locale}/{name}.lex`).  
> When it is `NULL`, `"main"` is used.

### `LexStatus lexis_get(lex, key, &out, args, nargs)`

Returns the translation with `printf`-style substitution in `*out`, a new NUL-terminated string that you
release with `free()`. On failure `*out` is `NULL`.  
Processes escape sequences on first access and caches the result.  
Returns `LEX_ERR_KEY_NOT_FOUND` if the key doesn't exist, and `LEX_ERR_FORMAT` if placeholder formatting fails
(e.g., missing argument, or an argument that is invalid for its specifier).

```c
char *out;

if (lexis_get(lex, "welcome", &out, LEX_ARGS(lex_str("Alice"), lex_int(3))) == LEX_OK) {
    puts(out);                                      // → "Welcome Alice to Lexis!"
    free(out);
}
lexis_get(lex, "progress", &out, LEX_ARGS(lex_int(42)));   // → "Progress: 42% completed"
```
> **Note:** See Placeholders for the formatting rules.

### `LexStatus lexis_get_or_default(lex, key, def, &out, args, nargs)`

Returns the translation or a copy of `def` if the key is not found.  
If the key exists it behaves exactly like `lexis_get()`, including `LEX_ERR_FORMAT`.  
`args` are applied to `def` only when the key is missing and `nargs > 0`.

```c
lexis_get_or_default(lex, "missing", "N/A", &out, NULL, 0);                    // → "N/A"
lexis_get_or_default(lex, "missing", "Hello %s", &out, LEX_ARGS(lex_str("Bob")));  // → "Hello Bob"
```

### `LexStatus lexis_reload(lex, locale, fallback_locale, name)`

Reloads translations from the same directory, optionally switching locale.  
Every argument left as `NULL` keeps its current value; `lexis_reload()` never triggers auto-detection.
> **Note:** Restores previous state if the reload fails.

```c
lexis_reload(lex, NULL, NULL, NULL);       // reloads current locale
lexis_reload(lex, "en", NULL, NULL);       // switches to en.lex and reloads
lexis_reload(lex, "en", "pt", NULL);       // switches locale and fallback
lexis_reload(lex, NULL, "pt", NULL);       // keeps locale, changes fallback
lexis_reload(lex, NULL, NULL, "custom");   // keeps locale, changes entry-file name
```

### `char **lexis_keys(lex, &count)` / `void lexis_keys_free(keys, count)`

Returns a snapshot of all loaded translation keys, in file order. It is a deep copy: release it with
`lexis_keys_free()`. With no keys it returns `NULL` and `count` is `0`.

```c
size_t n;
char **keys = lexis_keys(lex, &n);   // → {"welcome", "error_file", "progress", ...}
lexis_keys_free(keys, n);
```

### `int lexis_has(lex, key)`

Returns `1` if a key exists, else `0`.  
Never fails and never touches the cache.

```c
lexis_has(lex, "welcome");   // → 1
lexis_has(lex, "missing");   // → 0
```

### `size_t lexis_len(lex)`

Returns the total number of loaded keys.  
An empty or comment-only file gives `0`.

### `void lexis_info(lex, &info)`

Fills a `LexInfo` snapshot of the runtime state. The strings belong to the instance and stay valid until the
next load, reload or free.

```c
LexInfo info;
lexis_info(lex, &info);
// info.locale = "es_VE", info.fallback_locale = "en", info.lang_dir = "lang",
// info.name = "main", info.filepath = "/abs/path/lang/es_VE.lex",
// info.keys = 42, info.cached_keys = 3
```

`locale` is the locale of the file that was actually loaded, which may differ from the one requested (see [Locale Resolution](#locale-resolution)).

### `void lexis_clear(lex)`

Clears the escape cache. The loaded translations and all other state are kept, so the instance stays usable;
the next `lexis_get()` for a key processes its escapes again.  
To discard everything and reread the file, use `lexis_reload()`.

## Locale Resolution

Locale codes are validated and normalized before any file is looked up. `locale`, `fallback_locale` and `name`
may only contain letters, digits, `_` or `-`, and cannot be empty.  
Any other value returns `LEX_ERR_FILE_NOT_FOUND` without touching the filesystem (this blocks path traversal
such as `"../secret"`).

A locale is normalized to `language` or `language_REGION` (lowercase language,
uppercase region); `-` and `_` are both accepted:

| Input                      | Normalized |
|----------------------------|------------|
| `ES`                       | `es`       |
| `es-ve`, `es_ve`, `ES_VE`  | `es_VE`    |
| `es_VE_X`, `es VE`, `""`   | invalid    |

Files are searched in this order, and `info.locale` follows the file found:

| Requested          | Lookup order                                                   |
|--------------------|----------------------------------------------------------------|
| `es_VE` (regional) | `es_VE.lex` → `es_VE/{name}.lex` → `es.lex` → `es/{name}.lex`  |
| `es` (language)    | `es.lex` → `es/{name}.lex`                                     |

If nothing matches, the same steps are applied to `fallback_locale`, following its own shape.  
The file layout (`es.lex`) always wins over the directory layout (`es/main.lex`).

### Auto-detection

When `locale` is `NULL`, it is read from `$LANG`: the encoding (`.UTF-8`) and modifier (`@euro`) are ignored;
`C`, `POSIX`, empty or missing give `en`; and `zh_Hans_CN` is reduced to `zh_CN`.

## Placeholders

Supported specifiers: `%s %d %i %f %x %o %c %%`. The grammar is `%[-][0][width][.precision]specifier`.

| Rule      | Behavior                                                                                                                                                                                    |
|-----------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `%s`      | string, integer or float. Booleans and `NULL` raise `LEX_ERR_FORMAT`                                                                                                                        |
| `%d` `%i` | integer, integral float (`3.0`) or a plain integer string (`"42"`). Booleans, `"4.0"`, `"+5"`, `" 5"`, `""`, NaN/Infinity and values outside the signed 64-bit range raise `LEX_ERR_FORMAT`  |
| `%x` `%o` | same coercion as `%d`; negatives are signed magnitude (`-2a`), never two's complement                                                                                                       |
| `%c`      | code point `1`–`0x10FFFF`, excluding surrogates; anything else raises `LEX_ERR_FORMAT`                                                                                                      |
| `%f`      | int, float or decimal string. Without a precision: 6 decimals, then trailing zeros are removed (`3.0` → `3`). `%.2f` keeps the decimals. Rounds half away from zero against the exact binary value. NaN, Infinity, booleans and `abs(value) >= 2**63` raise `LEX_ERR_FORMAT` |
| width     | counted in code points; a longer value is never truncated. Maximum `1024`                                                                                                                   |
| precision | only for `%f`. Maximum `15`                                                                                                                                                                 |
| flags     | `-` (left-align) and `0` (zero-pad, numeric only), in that order. `-` wins over `0`                                                                                                         |
| `%%`      | a literal `%`                                                                                                                                                                               |

Anything that does not match the grammar (`%q`, `%+d`, `%ld`, `%1$s`, `%.3s`, `%.f`, `%1025d`, a `%` at the end of the value...) stays as literal text and consumes **no** argument.  
More placeholders than arguments raises `LEX_ERR_FORMAT`; extra arguments are ignored.  
Substituted arguments are never scanned again for escapes or placeholders.

The formatter is Lexis' own: it never calls the `printf` family to interpret a template, so the output is
the same as in every other runtime and does not depend on the C library or on `LC_NUMERIC`.

## C-specific notes

- **NUL bytes.** A C string cannot hold a NUL byte, so a `.lex` file that contains one returns `LEX_ERR_PARSE`.
- **Strings are bytes in UTF-8.** `.lex` files and `lex_str()` arguments must be valid UTF-8 (strict: no overlong
  forms, no surrogates, nothing above U+10FFFF).
- **Whitespace.** Trimming (keys, left side of values, empty lines, indented comments) uses the same set of
  Unicode whitespace as Python's `str.strip()`, so both runtimes accept and reject the same files.
- **Memory.** Everything returned by `lexis_get()` / `lexis_get_or_default()` is owned by the caller (`free()`).
  The `LexInfo` strings are owned by the instance.

## Full Example

```c
#include <stdio.h>
#include <stdlib.h>
#include "lexis.h"

int main(void)
{
    Lexis *lex = lexis_new();
    LexInfo info;
    char *out;

    if (lex == NULL || lexis_load(lex, "lang", NULL, NULL, NULL) != LEX_OK) {
        fprintf(stderr, "[ERROR] %s\n", lex ? lexis_error(lex) : "out of memory");
        lexis_free(lex);
        return 1;
    }
    lexis_info(lex, &info);
    printf("%zu\n", info.cached_keys);                                   // → 0

    if (lexis_get(lex, "welcome", &out, LEX_ARGS(lex_str("Alice"), lex_int(3))) == LEX_OK) {
        puts(out);                                                       // → Welcome Alice to Lexis!
        free(out);
    }
    if (lexis_get(lex, "progress", &out, LEX_ARGS(lex_int(42))) == LEX_OK) {
        puts(out);                                                       // → Progress: 42% completed
        free(out);
    }
    if (lexis_get_or_default(lex, "missing", "N/A", &out, NULL, 0) == LEX_OK) {
        puts(out);                                                       // → N/A
        free(out);
    }

    if (lexis_get(lex, "nope", &out, NULL, 0) == LEX_ERR_KEY_NOT_FOUND) {
        fprintf(stderr, "[ERROR] %s\n", lexis_error(lex));
    }

    lexis_reload(lex, "es", NULL, NULL);
    if (lexis_get(lex, "welcome", &out, LEX_ARGS(lex_str("Alice"), lex_int(3))) == LEX_OK) {
        puts(out);                                                       // → Bienvenida Alice a Lexis!
        free(out);
    }

    lexis_free(lex);
    return 0;
}
```

## Tests

`test.c` is the C port of the conformance suite (`TESTS.md`). It has no dependencies and writes its own
fixtures to a temporary directory:

```bash
cc -std=c11 -Wall -Wextra -o test tests/runtimes/c/test.c runtimes/c/lexis.c -I runtimes/c && ./test
```

## Requirements

- C11, POSIX
- GCC or Clang (64-bit) for `unsigned __int128`
- No external dependencies — standard library only

> *Lexis — Lex una, linguae multae.*