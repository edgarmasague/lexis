# Lexis · Go runtime

Official Go runtime for the [Lexis](../../docs/LEX_FORMAT_SPEC.md) translation format.

- Standard library only, no dependencies. Go 1.22 or newer.
- Implements the nine public operations of `RUNTIME_TEMPLATE.md`.
- Own `printf` (`format.go`): it never uses `fmt` to format values. `%f` is computed from the bits of the double with 128-bit integers, so rounding is exact.
- Safe for concurrent use (`sync.RWMutex`); `Reload` is atomic, a failed reload keeps the previous state.

## Install

Copy `runtimes/go/` into your project, or use it as a module (adjust the module path in `go.mod` to wherever you publish it):

```go
import lexis "github.com/edgarmasague/lexis/runtimes/go"
```

## Usage

```go
lx, err := lexis.New("lang", lexis.WithLocale("es_VE"), lexis.WithFallback("en"))
if err != nil {
    log.Fatal(err)
}

text, err := lx.Get("welcome", "Edgar", 3)        // formatted with "Edgar" and 3
text, err = lx.GetOrDefault("missing", "Hi %s", "Edgar")

lx.Has("welcome")      // bool
lx.Keys()              // []string, snapshot in file order
lx.Len()               // int
lx.Info()              // lexis.Info{Locale, FallbackLocale, LangDir, Name, Filepath, Keys, CachedKeys}
lx.Clear()             // empties the cache only

err = lx.Reload(lexis.WithLocale("en"))            // omitted options keep their value
```

Without `WithLocale`, `New` and `Load` detect the locale from `LANG`.

## API

| Operation | Go |
| --- | --- |
| `load` | `New(langDir, opts...)` / `(*Lexis).Load(langDir, opts...)` |
| `get` | `Get(key, args...) (string, error)` |
| `get_or_default` | `GetOrDefault(key, def, args...) (string, error)` |
| `reload` | `Reload(opts...) error` |
| `has` / `keys` / `len` / `info` / `clear` | `Has` / `Keys` / `Len` / `Info` / `Clear` |

Options: `WithLocale`, `WithFallback`, `WithName`.

## Errors

The four error kinds are distinct pointer types, use `errors.As`:

```go
var parseErr *lexis.LexParseError
if errors.As(err, &parseErr) { ... }
```

| Type | When |
| --- | --- |
| `*LexFileNotFoundError` | No `.lex` file, or an invalid locale / fallback / name |
| `*LexKeyNotFoundError` | Key not in the loaded file |
| `*LexParseError` | Malformed line, duplicate key, empty key, invalid UTF-8 |
| `*LexFormatError` | Missing argument, or an argument invalid for its specifier |

## Arguments

| Go type | Treated as |
| --- | --- |
| `string` | string |
| `int`, `int8` … `int64`, `uint8` … `uint32`, `rune`, `byte` | integer |
| `uint`, `uint64` | integer, error if above `math.MaxInt64` |
| `float32`, `float64` | float |
| `bool`, `nil`, slices, maps, structs, pointers | always `*LexFormatError` |

Named types (`type Count int`) are accepted by their underlying kind.

## Tests

```bash
# Conformance suite (T-001 to T-437), from the repository root
cd tests/runtimes/go && go test -race -v ./...

# White-box test for T-414
cd runtimes/go && go test -race ./...
```

> *Lex una, linguae multae.*
