# Formal model

TLA+ model of concurrent `reload()` calls. It checks the design, not the code.

| Config             | Expected result                          |
| ------------------ | ---------------------------------------- |
| `Lexis.cfg`        | passes (reloads serialized by a mutex)   |
| `LexisNoMutex.cfg` | fails: one reload overwrites the other   |

Run from this directory, with Java and `tla2tools.jar`:

    java -cp tla2tools.jar tlc2.TLC -config Lexis.cfg Lexis.tla