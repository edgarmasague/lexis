/* lexis.h - LEXIS Independent Translation Engine
 * Official C Runtime
 *
 * Public API. Implements RUNTIME_TEMPLATE.md (nine public operations).
 * No dependencies beyond the C standard library and POSIX. C11.
 */

#ifndef LEXIS_H
#define LEXIS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LEXIS_VERSION "1.0.0"

/* ------------------------------------------------------------------ */
/* Errors                                                             */
/* ------------------------------------------------------------------ */

/* C has no exceptions, so every operation that can fail returns a
 * LexStatus. The four error kinds of the template stay distinguishable;
 * LEX_ERR_NOMEM is the only addition (malloc failed).
 * The human-readable message of the last failure is in lexis_error().
 */
typedef enum {
    LEX_OK = 0,
    LEX_ERR_FILE_NOT_FOUND,  /* LexFileNotFoundError */
    LEX_ERR_KEY_NOT_FOUND,   /* LexKeyNotFoundError  */
    LEX_ERR_PARSE,           /* LexParseError        */
    LEX_ERR_FORMAT,          /* LexFormatError       */
    LEX_ERR_NOMEM            /* out of memory        */
} LexStatus;

/* "LexFileNotFoundError", "LexKeyNotFoundError", ... or "LexOk". */
const char *lexis_status_name(LexStatus status);

/* ------------------------------------------------------------------ */
/* Arguments                                                          */
/* ------------------------------------------------------------------ */

/* A placeholder argument: a tag plus a value. Booleans and NULL exist
 * only so that Lexis can reject them (T-209, T-210, T-266, T-267), as
 * the spec requires; C itself cannot tell a bool from an int.
 */
typedef enum {
    LEX_ARG_STR,
    LEX_ARG_INT,
    LEX_ARG_FLOAT,
    LEX_ARG_BOOL,
    LEX_ARG_NULL
} LexArgType;

typedef struct {
    LexArgType type;
    union {
        const char *s;   /* NUL-terminated, must be valid UTF-8 */
        int64_t     i;
        double      f;
        int         b;
    } as;
} LexArg;

static inline LexArg lex_str(const char *s)
{ LexArg a; a.type = LEX_ARG_STR;   a.as.s = s; return a; }

static inline LexArg lex_int(int64_t i)
{ LexArg a; a.type = LEX_ARG_INT;   a.as.i = i; return a; }

static inline LexArg lex_float(double f)
{ LexArg a; a.type = LEX_ARG_FLOAT; a.as.f = f; return a; }

static inline LexArg lex_bool(int b)
{ LexArg a; a.type = LEX_ARG_BOOL;  a.as.b = b != 0; return a; }

static inline LexArg lex_null(void)
{ LexArg a; a.type = LEX_ARG_NULL;  a.as.i = 0; return a; }

/* Builds the (args, nargs) pair for one or more arguments:
 *   lexis_get(lex, "welcome", &out, LEX_ARGS(lex_str("Alice"), lex_int(3)));
 * With no arguments, pass NULL, 0.
 */
#define LEX_ARGS(...) \
    ((const LexArg[]){ __VA_ARGS__ }), \
    (sizeof((const LexArg[]){ __VA_ARGS__ }) / sizeof(LexArg))

/* ------------------------------------------------------------------ */
/* Instance                                                           */
/* ------------------------------------------------------------------ */

/* Opaque. Every instance is fully isolated from the others (T-421).
 * An instance is NOT thread-safe: get() fills the escape cache lazily,
 * so concurrent use of one instance needs external locking.
 */
typedef struct Lexis Lexis;

/* Snapshot of the runtime state (see lexis_info). The strings belong 
 * to the instance and stay valid until the next load/reload/free.
 */
typedef struct {
    const char *locale;
    const char *fallback_locale;
    const char *lang_dir;
    const char *name;
    const char *filepath;
    size_t      keys;
    size_t      cached_keys;
} LexInfo;

/* Creates an empty instance (nothing loaded yet). NULL on out of memory.
 * Call lexis_load() next; this is the C counterpart of Lexis(lang_dir...).
 */
Lexis *lexis_new(void);

/* Frees the instance and everything it owns. NULL is accepted. */
void lexis_free(Lexis *lex);

/* Message of the last failed call on this instance ("" if none). */
const char *lexis_error(const Lexis *lex);

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */

/* Loads a .lex file. locale NULL -> auto-detect from $LANG;
 * fallback_locale NULL -> "en"; name NULL -> "main".
 * Atomic: on failure the previous state is left untouched.
 * Errors: LEX_ERR_FILE_NOT_FOUND, LEX_ERR_PARSE.
 */
LexStatus lexis_load(Lexis *lex, const char *lang_dir, const char *locale,
                     const char *fallback_locale, const char *name);

/* Translation of `key` with printf-style substitution.
 * On success *out is a new NUL-terminated string; release it with free().
 * Errors: LEX_ERR_KEY_NOT_FOUND, LEX_ERR_FORMAT.
 */
LexStatus lexis_get(Lexis *lex, const char *key, char **out,
                    const LexArg *args, size_t nargs);

/* Like lexis_get, but a missing key yields a copy of `def`. When the key
 * is missing and nargs > 0, the arguments are applied to `def`.
 */
LexStatus lexis_get_or_default(Lexis *lex, const char *key, const char *def,
                               char **out, const LexArg *args, size_t nargs);

/* Reloads from the same directory. A NULL argument keeps its current
 * value (it never triggers auto-detection). Atomic, like lexis_load.
 */
LexStatus lexis_reload(Lexis *lex, const char *locale,
                       const char *fallback_locale, const char *name);

/* 1 if the key exists, else 0. Never fails, never touches the cache. */
int lexis_has(const Lexis *lex, const char *key);

/* Snapshot of all keys, in file order. Deep copy: release it with
 * lexis_keys_free(). NULL on out of memory (or when there are no keys,
 * in which case *count is 0).
 */
char **lexis_keys(const Lexis *lex, size_t *count);
void   lexis_keys_free(char **keys, size_t count);

/* Number of loaded keys. An empty or comment-only file gives 0. */
size_t lexis_len(const Lexis *lex);

/* Snapshot of the runtime state. */
void lexis_info(const Lexis *lex, LexInfo *out);

/* Clears the escape cache. Translations and other state are kept. */
void lexis_clear(Lexis *lex);

#ifdef __cplusplus
}
#endif

#endif /* LEXIS_H */