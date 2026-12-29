# Lexis — Java Runtime

Single file, no dependencies. Requires Java 17+.

## Install

Copy `Lexis.java` into your source tree under a `lexis/` folder (`src/main/java/lexis/Lexis.java`).

## Usage

```java
import lexis.Lexis;

var lex = new Lexis("lang");                       // locale from LANG
var es  = new Lexis("lang", "es_VE", "en", "main");

lex.get("welcome", "Ana");
lex.getOrDefault("missing", "Hello %s", "Ana");
```

## API

| Lexis operation | Java |
| --- | --- |
| `load` | `load(langDir, locale?, fallbackLocale?, name?)` |
| `get` | `get(key, args...)` |
| `get_or_default` | `getOrDefault(key, defaultValue, args...)` |
| `reload` | `reload(locale?, fallbackLocale?, name?)` |
| `has` / `keys` / `len` | `has(key)` / `keys()` / `len()` |
| `info` | `info()` returns the record `Lexis.Info` |
| `clear` | `clear()` |

A `null` argument in `load` means "use the default"; in `reload`, "keep the current value".

## Errors

`Lexis.LexFileNotFoundError`, `Lexis.LexKeyNotFoundError`, `Lexis.LexParseError` and `Lexis.LexFormatError`, all unchecked.

## Argument types

- `%s`: `String`, `Character`, integers, `Float`, `Double`.
- `%d %i %x %o %c`: `Byte`, `Short`, `Integer`, `Long`, `BigInteger` (within 64 bits), integral floats, or a string of digits.
- `%f`: any of the numbers above, or a plain decimal string.

`boolean`, `null` and any other type (including `BigDecimal`) raise `LexFormatError`. A Java `char` is text, so for `%c` pass the code point: `(int) 'A'`.

## Thread safety

`load` and `reload` swap the whole state at once, so readers never see a half-loaded file.

## Tests

From the repository root:

```sh
javac -encoding UTF-8 -d build runtimes/java/Lexis.java tests/runtimes/java/LexisTest.java
java -cp build LexisTest
```
