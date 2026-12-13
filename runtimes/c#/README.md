# Lexis · C# Runtime

Full API documentation for the C# runtime.

## Installation

Lexis has **no external dependencies** and requires **.NET 8+**.

### Option 1: Direct File Copy (Zero Setup)

Copy `Lexis.cs` from `runtimes/csharp/` directly into your project.

No package manager or installation step is required.

### Option 2: Project Reference (From GitHub)

Clone the official repository and reference the project:

```bash
git clone https://github.com/edgarmasague/lexis.git
dotnet add reference lexis/runtimes/csharp/Lexis.csproj
```

Or add it manually to your `.csproj`:

```xml
<ItemGroup>
  <ProjectReference Include="lexis/runtimes/csharp/Lexis.csproj" />
</ItemGroup>
```

> **Note:** The types live in the global namespace, so no `using` is needed.

## Loading Strategy

The C# runtime uses an **eager + lazy** model:

| Phase     | When                                    | What                                                                                     |
|-----------|-----------------------------------------|------------------------------------------------------------------------------------------|
| **Eager** | On `new Lexis()`, `Load()`, `Reload()`  | Reads and validates the entire file — detects duplicates and malformed lines immediately |
| **Lazy**  | On first `Get()` for a key              | Processes escape sequences and stores the result in cache                                |

> **Note:** The cache holds the value after escape processing and before placeholder formatting.  
> Formatting runs on every `Get()`, because it depends on the arguments.

## API

### `new Lexis(langDir, locale = null, fallbackLocale = null, name = null)`

Initializes the runtime. Auto-detects locale from `$LANG` when `locale` is `null`.  
Falls back to `fallbackLocale` (default `"en"`) if the requested one does not exist.

```csharp
var lex = new Lexis("lang");                                  // detects $LANG automatically
var lex = new Lexis("lang", "fr");                            // forces locale (falls back if not found)
var lex = new Lexis("lang", "fr", fallbackLocale: "pt");      // custom fallback
var lex = new Lexis("lang", "es_VE");                         // regional locale
var lex = new Lexis("lang", "pt", name: "custom");            // custom entry-file name
```

> **Note:** `name` is the entry-file name used by the directory layout (`{locale}/{name}.lex`).  
> When it is not given, `"main"` is used.

### `lex.Load(langDir, locale = null, fallbackLocale = null, name = null)`

Loads a `.lex` file from a new directory, optionally with a new locale.  
Useful when embedding Lexis in projects with multiple translation directories.  
Unlike the other runtimes, `Load()` is **atomic**: if it fails, the previous state is kept.

```csharp
lex.Load("other/lang", "fr");
lex.Load("other/lang", "fr", fallbackLocale: "pt");
lex.Load("other/lang", "fr", name: "custom");
```

### `lex.Get(key, params object?[] args)`

Returns the translation with `printf`-style substitution.  
Processes escape sequences on first access and caches the result.  
Throws `LexKeyNotFoundError` if the key doesn't exist, and `LexFormatError` if placeholder formatting fails (e.g., missing argument, or an argument that is invalid for its specifier).

```csharp
lex.Get("welcome", "Alice", 3);      // → "Welcome Alice to Lexis!"
lex.Get("error_file", "data.csv");   // → "File not found: data.csv"
lex.Get("progress", 42);             // → "Progress: 42% completed"
lex.Get("app_name");                 // → "Lexis"
```
> **Note:** See Placeholders for the formatting rules.  
> To pass a single `null` argument (which is always invalid), write `lex.Get("key", (object?)null)`: a bare `null` binds to the array itself and means "no arguments".

### `lex.GetOrDefault(key, defaultValue, params object?[] args)`

Returns the translation or a `defaultValue` if the key is not found.  
If the key exists it behaves exactly like `Get()`, including `LexFormatError`.  
`args` are applied to `defaultValue` only when the key is missing and `args` are given.

```csharp
lex.GetOrDefault("missing", "N/A");              // → "N/A"
lex.GetOrDefault("missing", "Hello %s", "Bob");  // → "Hello Bob"
```

### `lex.Reload(locale = null, fallbackLocale = null, name = null)`

Reloads translations from the same directory, optionally switching locale.  
Every argument left as `null` keeps its current value; `Reload()` never triggers auto-detection.
> **Note:** Restores previous state if the reload fails.

```csharp
lex.Reload();                          // reloads current locale
lex.Reload("en");                      // switches to en.lex and reloads
lex.Reload("en", "pt");                // switches locale and fallback
lex.Reload(fallbackLocale: "pt");      // keeps locale, changes fallback
lex.Reload(name: "custom");            // keeps locale, changes entry-file name
```

### `lex.Keys()`

Returns all loaded translation keys as a `string[]` snapshot, in file order.

```csharp
lex.Keys();   // → ["welcome", "error_file", "progress", ...]
```

### `lex.Has(key)`

Returns whether a key exists.  
Never throws and never touches the cache.

```csharp
lex.Has("welcome");   // → true
lex.Has("missing");   // → false
```

### `lex.Len()` / `lex.Count`

Returns the total number of loaded keys.  
An empty or comment-only file gives `0`.

```csharp
lex.Len();    // → 42
lex.Count;    // → 42
```

### `lex.Info()` / `lex.ToString()`

Returns a snapshot of the runtime state as a `LexInfo` record.  
`ToString()` shows the same data: `Lexis(LexInfo { Locale = en, ... })`.

```csharp
lex.Info();
// LexInfo {
//   Locale = "es_VE", FallbackLocale = "en", LangDir = "lang",
//   Name = "main", FilePath = "/abs/path/lang/es_VE.lex",
//   Keys = 42, CachedKeys = 3
// }
```

`Locale` is the locale of the file that was actually loaded, which may differ from the one requested (see [Locale Resolution](#locale-resolution)).

### `lex.Clear()`

Clears the escape cache. The loaded translations and all other state are kept, so the instance stays usable; the next `Get()` for a key processes its escapes again.  
To discard everything and reread the file, use `Reload()`.

```csharp
lex.Clear();
lex.Info().CachedKeys;   // → 0
```

## Locale Resolution

Locale codes are validated and normalized before any file is looked up. `locale`, `fallbackLocale` and `name` may only contain letters, digits, `_` or `-`, and cannot be empty.  
Any other value throws `LexFileNotFoundError` without touching the filesystem (this blocks path traversal such as `"../secret"`).

A locale is normalized to `language` or `language_REGION` (lowercase language,
uppercase region); `-` and `_` are both accepted:

| Input                      | Normalized |
|----------------------------|------------|
| `ES`                       | `es`       |
| `es-ve`, `es_ve`, `ES_VE`  | `es_VE`    |
| `es_VE_X`, `es VE`, `""`   | invalid    |

Files are searched in this order, and `Info().Locale` follows the file found:

| Requested          | Lookup order                                                   |
|--------------------|----------------------------------------------------------------|
| `es_VE` (regional) | `es_VE.lex` → `es_VE/{name}.lex` → `es.lex` → `es/{name}.lex`  |
| `es` (language)    | `es.lex` → `es/{name}.lex`                                     |

If nothing matches, the same steps are applied to `fallbackLocale`, following its own shape.  
The file layout (`es.lex`) always wins over the directory layout (`es/main.lex`).

### Auto-detection

When no locale is given, it is read from `$LANG`: the encoding (`.UTF-8`) and modifier (`@euro`) are ignored; `C`, `POSIX`, empty or missing give `en`; and `zh_Hans_CN` is reduced to `zh_CN`.

```csharp
// $LANG=es_VE.UTF-8 → es_VE.lex, else es.lex
var lex = new Lexis("lang");

// $LANG=fr_FR.UTF-8, no fr_FR / fr file → falls back to "en" (default)
var lex = new Lexis("lang");

// $LANG=C or empty → "en"
var lex = new Lexis("lang");

// $LANG=fr_FR.UTF-8, no fr file → falls back to "pt" (custom)
var lex = new Lexis("lang", fallbackLocale: "pt");

// Force an explicit locale
var lex = new Lexis("lang", "en");
```

## Placeholders

Supported specifiers: `%s %d %i %f %x %o %c %%`. The grammar is `%[-][0][width][.precision]specifier`.

| Rule      | Behavior                                                                                                                                                                                    |
|-----------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `%s`      | string, integer or float. Booleans and `null` throw `LexFormatError`                                                                                                                        |
| `%d` `%i` | integer, integral float (`3.0`) or a plain integer string (`"42"`). Booleans, `"4.0"`, `"+5"`, `" 5"`, `""`, NaN/Infinity and values outside the signed 64-bit range throw `LexFormatError` |
| `%x` `%o` | same coercion as `%d`; negatives are signed magnitude (`-2a`), never two's complement                                                                                                       |
| `%c`      | code point `1`–`0x10FFFF`, excluding surrogates; anything else throws `LexFormatError`                                                                                                      |
| `%f`      | int, float or decimal string. Without a precision: 6 decimals, then trailing zeros are removed (`3.0` → `3`). `%.2f` keeps the decimals. Rounds half away from zero against the exact binary value. NaN, Infinity, booleans and `abs(value) >= 2**63` throw `LexFormatError` |
| width     | counted in code points; a longer value is never truncated. Maximum `1024`                                                                                                                   |
| precision | only for `%f`. Maximum `15`                                                                                                                                                                 |
| flags     | `-` (left-align) and `0` (zero-pad, numeric only), in that order. `-` wins over `0`                                                                                                         |
| `%%`      | a literal `%`                                                                                                                                                                               |

Anything that does not match the grammar (`%q`, `%+d`, `%ld`, `%1$s`, `%.3s`, `%.f`, `%1025d`, a `%` at the end of the value...) stays as literal text and consumes **no** argument.  
More placeholders than arguments throws `LexFormatError`; extra arguments are ignored.  
Substituted arguments are never scanned again for escapes or placeholders.

C# argument types: every signed or unsigned integer type up to 64 bits (a `ulong` above `long.MaxValue` is invalid), `float`, `double` and `string`. `bool`, `char`, `decimal`, `null` and anything else are invalid for every specifier. A string with a lone surrogate counts as invalid UTF-8.

The formatter is Lexis' own: it never calls `string.Format` or any culture-aware API, so the output is the same on every machine and in every runtime.

## Exceptions

| Exception              | When thrown                                                                                                             |
|------------------------|-------------------------------------------------------------------------------------------------------------------------|
| `LexFileNotFoundError` | No `.lex` file for the locale or fallback, the file cannot be read, or `locale`, `fallbackLocale` or `name` is invalid |
| `LexKeyNotFoundError`  | The key does not exist                                                                                                  |
| `LexParseError`        | The file has a malformed line, an empty key, a duplicate key, or invalid UTF-8                                          |
| `LexFormatError`       | Missing placeholder argument, or an argument that is invalid for its specifier                                          |

```csharp
try
{
    var lex = new Lexis("lang");
    Console.WriteLine(lex.Get("welcome", "Alice"));
}
catch (LexFileNotFoundError error) { Console.WriteLine($"[ERROR] {error.Message}"); }
catch (LexKeyNotFoundError error)  { Console.WriteLine($"[ERROR] {error.Message}"); }
catch (LexParseError error)        { Console.WriteLine($"[ERROR] {error.Message}"); }
catch (LexFormatError error)       { Console.WriteLine($"[ERROR] {error.Message}"); }
```

## Thread safety

An instance can be shared between threads: reads of the cache and `Load()` / `Reload()` / `Clear()` are guarded by a lock. Each instance is fully isolated from the others.

## Full Example

```csharp
try
{
    var lex = new Lexis("lang");
    Console.WriteLine(lex.Info().CachedKeys);                  // → 0

    Console.WriteLine(lex.Get("welcome", "Alice", 3));         // → Welcome Alice to Lexis!
    Console.WriteLine(lex.Get("error_file", "data.csv"));      // → File not found: data.csv
    Console.WriteLine(lex.Get("progress", 42));                // → Progress: 42% completed
    Console.WriteLine(lex.Info().CachedKeys);                  // → 3

    Console.WriteLine(lex.GetOrDefault("missing", "N/A"));     // → N/A
    Console.WriteLine(lex.Has("welcome"));                     // → True
    Console.WriteLine(lex.Len());                              // → 42
    Console.WriteLine(lex.Info().Locale);                      // → en

    lex.Reload("es");
    Console.WriteLine(lex.Get("welcome", "Alice", 3));         // → Bienvenida Alice a Lexis!
}
catch (LexFileNotFoundError error) { Console.WriteLine($"[ERROR] {error.Message}"); }
catch (LexKeyNotFoundError error)  { Console.WriteLine($"[ERROR] {error.Message}"); }
catch (LexParseError error)        { Console.WriteLine($"[ERROR] {error.Message}"); }
catch (LexFormatError error)       { Console.WriteLine($"[ERROR] {error.Message}"); }
```

## Tests

`Test.cs` is the C# port of the conformance suite (`TESTS.md`). It has no dependencies (no xUnit or NUnit) and
writes its own fixtures to a temporary directory:

```bash
dotnet run --project tests/runtimes/csharp
```

## Requirements

- .NET 8+
- No external dependencies — base class library only

> *Lexis — Lex una, linguae multae.*