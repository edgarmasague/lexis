/* lexis.c - LEXIS Independent Translation Engine
 * Official C Runtime
 *
 * Structure follows lexis.py (the reference runtime):
 *
 *   Python                C
 *   --------------------  ------------------------------------------
 *   _detect_locale        detect_locale
 *   _resolve_filepath     resolve_filepath
 *   _unescape             unescape
 *   _parse_line           parse_line
 *   _load_file            load_file
 *   _get_value            cache_fetch
 *   _format               format_template
 *
 * Needs: C11, POSIX (stat, realpath, getcwd) and a compiler with
 * unsigned __int128 (GCC / Clang, 64-bit), used by %f for exact rounding.
 */

#define _XOPEN_SOURCE 700

#include "lexis.h"

#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef __SIZEOF_INT128__
#error "lexis.c needs unsigned __int128 (GCC or Clang on a 64-bit target)"
#endif
__extension__ typedef unsigned __int128 u128;

/* ------------------------------------------------------------------ */
/* Constants                                                          */
/* ------------------------------------------------------------------ */

#define DEFAULT_LOCALE      "en"
#define DEFAULT_NAME        "main"
#define MAX_WIDTH           1024
#define MAX_PRECISION       15
#define DEFAULT_PRECISION   6
#define MAX_CODE_POINT      0x10FFFFu
#define ERROR_SIZE          256
#define NUM_BUFFER          64    /* largest numeric text is ~40 bytes */

/* %f accepts |value| below 2^63 */
#define FLOAT_LIMIT         9223372036854775808.0

static const uint64_t POW10[MAX_PRECISION + 1] = {
    1ULL, 10ULL, 100ULL, 1000ULL, 10000ULL, 100000ULL, 1000000ULL,
    10000000ULL, 100000000ULL, 1000000000ULL, 10000000000ULL,
    100000000000ULL, 1000000000000ULL, 10000000000000ULL,
    100000000000000ULL, 1000000000000000ULL
};

/* ------------------------------------------------------------------ */
/* Data structures                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    char *key;
    char *raw;     /* value as written in the file (escapes unprocessed) */
    char *cache;   /* value after escape processing, NULL until needed   */
} LexEntry;

/* Entries in file order + an open-addressing index (entry position + 1,
 * 0 = empty slot) so lookups and duplicate detection are O(1).
 */
typedef struct {
    LexEntry *items;
    size_t    count;
    size_t    cap;
    size_t   *index;
    size_t    index_cap;   /* power of two */
} LexTable;

struct Lexis {
    char    *lang_dir;
    char    *locale;
    char    *fallback_locale;
    char    *name;
    char    *filepath;
    LexTable table;        /* _raw_translations + _cache_translations */
    size_t   cached;       /* entries with a cache value              */
    char     error[ERROR_SIZE];
};

/* ------------------------------------------------------------------ */
/* Small helpers                                                      */
/* ------------------------------------------------------------------ */

static char *dup_n(const char *s, size_t n)
{
    char *copy = malloc(n + 1);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, s, n);
    copy[n] = '\0';
    return copy;
}

static char *dup_str(const char *s)
{
    return dup_n(s, strlen(s));
}

static void set_error(char *err, const char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    vsnprintf(err, ERROR_SIZE, fmt, args);
    va_end(args);
}

const char *lexis_status_name(LexStatus status)
{
    switch (status) {
    case LEX_OK:                 return "LexOk";
    case LEX_ERR_FILE_NOT_FOUND: return "LexFileNotFoundError";
    case LEX_ERR_KEY_NOT_FOUND:  return "LexKeyNotFoundError";
    case LEX_ERR_PARSE:          return "LexParseError";
    case LEX_ERR_FORMAT:         return "LexFormatError";
    case LEX_ERR_NOMEM:          return "LexOutOfMemory";
    }
    return "LexUnknown";
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int is_alnum(char c)
{
    return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* ------------------------------------------------------------------ */
/* UTF-8                                                              */
/* ------------------------------------------------------------------ */

static int is_cont(unsigned char c)
{
    return (c & 0xC0) == 0x80;
}

/* Strict validation: rejects overlong forms, surrogates, > U+10FFFF. */
static int utf8_valid(const unsigned char *s, size_t n)
{
    size_t i = 0;

    while (i < n) {
        unsigned char c = s[i];

        if (c < 0x80) {
            i++;
        } else if (c >= 0xC2 && c <= 0xDF) {
            if (i + 1 >= n || !is_cont(s[i + 1])) return 0;
            i += 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            unsigned char lo = (c == 0xE0) ? 0xA0 : 0x80;
            unsigned char hi = (c == 0xED) ? 0x9F : 0xBF;

            if (i + 2 >= n) return 0;
            if (s[i + 1] < lo || s[i + 1] > hi) return 0;
            if (!is_cont(s[i + 2])) return 0;
            i += 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            unsigned char lo = (c == 0xF0) ? 0x90 : 0x80;
            unsigned char hi = (c == 0xF4) ? 0x8F : 0xBF;

            if (i + 3 >= n) return 0;
            if (s[i + 1] < lo || s[i + 1] > hi) return 0;
            if (!is_cont(s[i + 2]) || !is_cont(s[i + 3])) return 0;
            i += 4;
        } else {
            return 0;
        }
    }
    return 1;
}

/* Code points in a valid UTF-8 string (width counts code points). */
static size_t utf8_count(const char *s, size_t n)
{
    size_t count = 0;

    for (size_t i = 0; i < n; i++) {
        if (!is_cont((unsigned char)s[i])) {
            count++;
        }
    }
    return count;
}

/* Decodes one code point of already-validated UTF-8. Returns its length. */
static size_t utf8_decode(const unsigned char *p, uint32_t *cp)
{
    if (p[0] < 0x80) {
        *cp = p[0];
        return 1;
    }
    if (p[0] < 0xE0) {
        *cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return 2;
    }
    if (p[0] < 0xF0) {
        *cp = ((uint32_t)(p[0] & 0x0F) << 12)
            | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return 3;
    }
    *cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12)
        | ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
    return 4;
}

/* Encodes one valid code point. Returns the number of bytes written. */
static size_t utf8_encode(uint32_t cp, char *out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* Same set as Python's str.strip(), which the reference runtime uses. */
static int is_space_cp(uint32_t c)
{
    return (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x20)
        || c == 0x85 || c == 0xA0 || c == 0x1680
        || (c >= 0x2000 && c <= 0x200A)
        || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F
        || c == 0x3000;
}

static const char *lstrip(const char *p, const char *end)
{
    while (p < end) {
        uint32_t cp;
        size_t n = utf8_decode((const unsigned char *)p, &cp);

        if (!is_space_cp(cp)) {
            break;
        }
        p += n;
    }
    return p;
}

static const char *rstrip(const char *start, const char *end)
{
    while (end > start) {
        const char *p = end - 1;
        uint32_t cp;

        while (p > start && is_cont((unsigned char)*p)) {
            p--;
        }
        utf8_decode((const unsigned char *)p, &cp);
        if (!is_space_cp(cp)) {
            break;
        }
        end = p;
    }
    return end;
}

/* ------------------------------------------------------------------ */
/* Growable output buffer                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    char  *data;
    size_t len;
    size_t cap;
    int    oom;
} StrBuf;

static void sb_put(StrBuf *sb, const char *s, size_t n)
{
    if (sb->oom) {
        return;
    }
    if (sb->len + n + 1 > sb->cap) {
        size_t cap = sb->cap ? sb->cap : 64;
        char  *grown;

        while (cap < sb->len + n + 1) {
            cap *= 2;
        }
        grown = realloc(sb->data, cap);
        if (grown == NULL) {
            sb->oom = 1;
            return;
        }
        sb->data = grown;
        sb->cap = cap;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_fill(StrBuf *sb, char c, size_t n)
{
    char chunk[64];

    memset(chunk, c, sizeof chunk);
    while (n > 0 && !sb->oom) {
        size_t step = n < sizeof chunk ? n : sizeof chunk;

        sb_put(sb, chunk, step);
        n -= step;
    }
}

/* ------------------------------------------------------------------ */
/* Table (_raw_translations)                                          */
/* ------------------------------------------------------------------ */

static uint64_t hash_key(const char *key, size_t n)
{
    uint64_t h = 1469598103934665603ULL;   /* FNV-1a */

    for (size_t i = 0; i < n; i++) {
        h ^= (unsigned char)key[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void table_free(LexTable *t)
{
    for (size_t i = 0; i < t->count; i++) {
        free(t->items[i].key);
        free(t->items[i].raw);
        free(t->items[i].cache);
    }
    free(t->items);
    free(t->index);
    memset(t, 0, sizeof *t);
}

static LexEntry *table_find(const LexTable *t, const char *key, size_t klen)
{
    size_t slot;

    if (t->index_cap == 0) {
        return NULL;
    }
    slot = (size_t)(hash_key(key, klen) & (t->index_cap - 1));
    while (t->index[slot] != 0) {
        LexEntry *entry = &t->items[t->index[slot] - 1];

        if (strlen(entry->key) == klen && memcmp(entry->key, key, klen) == 0) {
            return entry;
        }
        slot = (slot + 1) & (t->index_cap - 1);
    }
    return NULL;
}

static int table_rehash(LexTable *t, size_t index_cap)
{
    size_t *index = calloc(index_cap, sizeof *index);

    if (index == NULL) {
        return 0;
    }
    for (size_t i = 0; i < t->count; i++) {
        const char *key = t->items[i].key;
        size_t slot = (size_t)(hash_key(key, strlen(key)) & (index_cap - 1));

        while (index[slot] != 0) {
            slot = (slot + 1) & (index_cap - 1);
        }
        index[slot] = i + 1;
    }
    free(t->index);
    t->index = index;
    t->index_cap = index_cap;
    return 1;
}

/* Adds a key that is known not to exist yet. Copies key and raw. */
static LexStatus table_add(LexTable *t, const char *key, size_t klen,
                           const char *raw, size_t rlen)
{
    LexEntry entry;
    size_t slot;

    if (t->count == t->cap) {
        size_t cap = t->cap ? t->cap * 2 : 16;
        LexEntry *grown = realloc(t->items, cap * sizeof *grown);

        if (grown == NULL) {
            return LEX_ERR_NOMEM;
        }
        t->items = grown;
        t->cap = cap;
    }
    if ((t->count + 1) * 2 > t->index_cap) {
        size_t cap = t->index_cap ? t->index_cap * 2 : 32;

        if (!table_rehash(t, cap)) {
            return LEX_ERR_NOMEM;
        }
    }
    entry.key = dup_n(key, klen);
    entry.raw = dup_n(raw, rlen);
    entry.cache = NULL;
    if (entry.key == NULL || entry.raw == NULL) {
        free(entry.key);
        free(entry.raw);
        return LEX_ERR_NOMEM;
    }
    t->items[t->count++] = entry;
    slot = (size_t)(hash_key(key, klen) & (t->index_cap - 1));
    while (t->index[slot] != 0) {
        slot = (slot + 1) & (t->index_cap - 1);
    }
    t->index[slot] = t->count;
    return LEX_OK;
}

/* ------------------------------------------------------------------ */
/* Locale codes                                                       */
/* ------------------------------------------------------------------ */

/* Validates a locale code ({language} or {language}{-|_}{REGION}, made of
 * letters and digits only) and returns it normalized as `language` or
 * `language_REGION`. NULL when the code is invalid or out of memory.
 */
static char *normalize_locale(const char *code, int *invalid)
{
    size_t n, sep = 0;
    char *out;

    *invalid = 1;
    if (code == NULL) {
        return NULL;
    }
    n = strlen(code);
    if (n == 0) {
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        if (code[i] == '_' || code[i] == '-') {
            if (sep != 0 || i == 0 || i == n - 1) {
                return NULL;     /* second separator, or nothing around it */
            }
            sep = i;
        } else if (!is_alnum(code[i])) {
            return NULL;
        }
    }
    *invalid = 0;
    out = dup_n(code, n);
    if (out == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        char c = out[i];

        if (sep != 0 && i == sep) {
            out[i] = '_';
        } else if (sep != 0 && i > sep) {
            out[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
        } else {
            out[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
        }
    }
    return out;
}

static int valid_name(const char *name)
{
    size_t n;

    if (name == NULL || (n = strlen(name)) == 0) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        if (!is_alnum(name[i]) && name[i] != '_' && name[i] != '-') {
            return 0;
        }
    }
    return 1;
}

/* Detects the system locale from $LANG: "language" or "language_REGION".
 * Writes at most `size` bytes (always NUL-terminated).
 */
static void detect_locale(char *out, size_t size)
{
    const char *env = getenv("LANG");
    char buf[128];
    const char *parts[8];
    size_t plen[8];
    size_t nparts = 0, n = 0, start, end;
    const char *first, *last;

    if (env == NULL) {
        env = "";
    }
    /* Ignore the encoding and the modifier: everything after "." or "@" */
    while (env[n] != '\0' && env[n] != '.' && env[n] != '@') {
        n++;
    }
    if (n >= sizeof buf) {
        goto use_default;
    }
    memcpy(buf, env, n);
    buf[n] = '\0';
    start = 0;
    end = n;
    while (start < end && (buf[start] == ' ' || buf[start] == '\t')) start++;
    while (end > start && (buf[end - 1] == ' ' || buf[end - 1] == '\t')) end--;
    buf[end] = '\0';
    if (start == end || strcmp(buf + start, "C") == 0
            || strcmp(buf + start, "POSIX") == 0) {
        goto use_default;
    }
    /* Split on "-" and "_" */
    for (size_t i = start, from = start; i <= end; i++) {
        if (i == end || buf[i] == '_' || buf[i] == '-') {
            if (nparts == 8) {
                goto use_default;
            }
            parts[nparts] = buf + from;
            plen[nparts] = i - from;
            nparts++;
            from = i + 1;
        }
    }
    /* zh_Hans_CN -> zh_CN: keep only language and region */
    first = parts[0];
    last = parts[nparts - 1];
    {
        size_t flen = plen[0];
        size_t llen = plen[nparts - 1];
        size_t pos = 0;

        if (nparts > 2) {
            nparts = 2;
        }
        if (flen == 0 || flen + llen + 2 > size) {
            goto use_default;
        }
        for (size_t i = 0; i < flen; i++) {
            if (!is_alnum(first[i])) goto use_default;
            out[pos++] = (first[i] >= 'A' && first[i] <= 'Z')
                       ? (char)(first[i] + 32) : first[i];
        }
        if (nparts == 2) {
            if (llen == 0) goto use_default;
            out[pos++] = '_';
            for (size_t i = 0; i < llen; i++) {
                if (!is_alnum(last[i])) goto use_default;
                out[pos++] = (last[i] >= 'a' && last[i] <= 'z')
                           ? (char)(last[i] - 32) : last[i];
            }
        }
        out[pos] = '\0';
        return;
    }

use_default:
    snprintf(out, size, "%s", DEFAULT_LOCALE);
}

/* ------------------------------------------------------------------ */
/* File resolution                                                    */
/* ------------------------------------------------------------------ */

static int is_file(const char *path)
{
    struct stat st;

    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* "{dir}/{a}{b}" -> new string. An empty dir means the current one. */
static char *join_path(const char *dir, const char *a, const char *b)
{
    size_t dlen = strlen(dir);
    int slash = dlen > 0 && dir[dlen - 1] != '/';
    size_t total = dlen + (size_t)slash + strlen(a) + strlen(b) + 1;
    char *path = malloc(total);

    if (path != NULL) {
        snprintf(path, total, "%s%s%s%s", dir, slash ? "/" : "", a, b);
    }
    return path;
}

static char *absolute_path(const char *path)
{
    char *resolved = realpath(path, NULL);
    char cwd[4096];

    if (resolved != NULL) {
        return resolved;
    }
    if (path[0] == '/' || getcwd(cwd, sizeof cwd) == NULL) {
        return dup_str(path);
    }
    return join_path(cwd, path, "");
}

/* Resolves the .lex file after validating and normalizing every input.
 *   Regional locale (es_VE):  es_VE.lex, es_VE/{name}.lex, es.lex, es/{name}.lex
 *   Language-only (es):       es.lex, es/{name}.lex
 * The same steps are then applied to fallback_locale.
 * On success *filepath_out is the absolute path and *locale_out the code of
 * the file actually found (both malloc'd).
 */
static LexStatus resolve_filepath(char *err, const char *lang_dir,
                                  const char *locale,
                                  const char *fallback_locale,
                                  const char *name,
                                  char **filepath_out, char **locale_out)
{
    char *codes[2] = { NULL, NULL };
    const char *given[2];
    LexStatus status = LEX_ERR_FILE_NOT_FOUND;
    int invalid;

    given[0] = locale;
    given[1] = fallback_locale;
    *filepath_out = NULL;
    *locale_out = NULL;

    /* Validate and normalize every input before touching the filesystem */
    for (int i = 0; i < 2; i++) {
        codes[i] = normalize_locale(given[i], &invalid);
        if (codes[i] == NULL) {
            if (invalid) {
                set_error(err, "Invalid locale code: '%s'",
                          given[i] ? given[i] : "(null)");
            } else {
                status = LEX_ERR_NOMEM;
            }
            goto done;
        }
    }
    if (!valid_name(name)) {
        set_error(err, "Invalid entry-file name: '%s'", name ? name : "(null)");
        goto done;
    }
    if (lang_dir == NULL) {
        set_error(err, "Invalid language directory: (null)");
        goto done;
    }

    /* Every place to look, in order: es_VE, then es, then the fallback */
    for (int i = 0; i < 2; i++) {
        const char *requested = codes[i];
        const char *under = strchr(requested, '_');
        size_t lang_len = under ? (size_t)(under - requested) : strlen(requested);

        for (int step = 0; step < 2; step++) {
            char *code;

            if (step == 1 && under == NULL) {
                break;                      /* same code as step 0 */
            }
            code = step == 0 ? dup_str(requested) : dup_n(requested, lang_len);
            if (code == NULL) {
                status = LEX_ERR_NOMEM;
                goto done;
            }
            for (int layout = 0; layout < 2; layout++) {
                char *path;
                char *suffix;

                if (layout == 0) {
                    path = join_path(lang_dir, code, ".lex");
                } else {
                    suffix = join_path(code, name, "");      /* code/name */
                    path = suffix ? join_path(lang_dir, suffix, ".lex") : NULL;
                    free(suffix);
                }
                if (path == NULL) {
                    free(code);
                    status = LEX_ERR_NOMEM;
                    goto done;
                }
                if (is_file(path)) {
                    *filepath_out = absolute_path(path);
                    *locale_out = dup_str(code);
                    free(path);
                    free(code);
                    if (*filepath_out == NULL || *locale_out == NULL) {
                        free(*filepath_out);
                        free(*locale_out);
                        *filepath_out = *locale_out = NULL;
                        status = LEX_ERR_NOMEM;
                    } else {
                        status = LEX_OK;
                    }
                    goto done;
                }
                free(path);
            }
            free(code);
        }
    }
    set_error(err, "No .lex file found for locale '%s' (fallback '%s') in '%s'",
              codes[0], codes[1], lang_dir);

done:
    free(codes[0]);
    free(codes[1]);
    return status;
}

/* ------------------------------------------------------------------ */
/* Escapes                                                            */
/* ------------------------------------------------------------------ */

/* Processes escape sequences in one left-to-right pass: \n \t \\ \" \r \b \v.
 * Unknown sequences and a trailing backslash stay literal.
 * Returns a new string, or NULL on out of memory.
 */
static char *unescape(const char *value)
{
    size_t n = strlen(value), len = 0;
    char *out = malloc(n + 1);

    if (out == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < n; ) {
        if (value[i] == '\\' && i + 1 < n) {
            char mapped = 0;

            switch (value[i + 1]) {
            case '\\': mapped = '\\'; break;
            case 'n':  mapped = '\n'; break;
            case 't':  mapped = '\t'; break;
            case 'r':  mapped = '\r'; break;
            case 'b':  mapped = '\b'; break;
            case 'v':  mapped = '\v'; break;
            case '"':  mapped = '"';  break;
            default:   break;
            }
            if (mapped != 0) {
                out[len++] = mapped;
                i += 2;
                continue;
            }
        }
        out[len++] = value[i++];
    }
    out[len] = '\0';
    return out;
}

/* ------------------------------------------------------------------ */
/* Parsing                                                            */
/* ------------------------------------------------------------------ */

/* Parses one raw line (with its line ending, if any) and adds the entry.
 * Empty lines and comments are skipped. Values are stored raw.
 */
static LexStatus parse_line(LexTable *table, const char *filepath,
                            const char *line, size_t len, size_t line_num,
                            char *err)
{
    const char *start = line, *end = line + len, *sep, *key_start, *key_end;
    const char *value;

    /* Remove the line ending: an LF, and a CR directly before it */
    if (end > start && end[-1] == '\n') {
        end--;
        if (end > start && end[-1] == '\r') {
            end--;
        }
    }
    /* Skip empty lines or comments */
    start = lstrip(start, end);
    if (start == end || *start == '#') {
        return LEX_OK;
    }
    /* Every valid entry must contain the separator; split on the first */
    sep = NULL;
    for (const char *p = start; p + 1 < end; p++) {
        if (p[0] == ':' && p[1] == ':') {
            sep = p;
            break;
        }
    }
    if (sep == NULL) {
        set_error(err, "Malformed line %zu in %s: missing '::' separator",
                  line_num, filepath);
        return LEX_ERR_PARSE;
    }
    key_start = start;                   /* already left-trimmed */
    key_end = rstrip(key_start, sep);
    if (key_start == key_end) {
        set_error(err, "Malformed line %zu in %s: empty key",
                  line_num, filepath);
        return LEX_ERR_PARSE;
    }
    if (table_find(table, key_start, (size_t)(key_end - key_start)) != NULL) {
        set_error(err, "Duplicate key '%.*s' at line %zu in %s",
                  (int)(key_end - key_start), key_start, line_num, filepath);
        return LEX_ERR_PARSE;
    }
    value = lstrip(sep + 2, end);        /* left-trim only */
    return table_add(table, key_start, (size_t)(key_end - key_start),
                     value, (size_t)(end - value));
}

/* Loads and parses the entire file into a new table. */
static LexStatus load_file(const char *filepath, LexTable *table, char *err)
{
    FILE *file = fopen(filepath, "rb");
    char *data = NULL;
    size_t len = 0, cap = 0;
    LexStatus status = LEX_OK;
    const char *p, *end;
    size_t line_num = 0;

    memset(table, 0, sizeof *table);
    if (file == NULL) {
        /* Race condition: file deleted after resolve but before open */
        set_error(err, "File not found: %s", filepath);
        return LEX_ERR_FILE_NOT_FOUND;
    }
    for (;;) {
        size_t got;

        if (len + 4096 + 1 > cap) {
            size_t ncap = cap ? cap * 2 : 8192;
            char *grown = realloc(data, ncap);

            if (grown == NULL) {
                status = LEX_ERR_NOMEM;
                goto done;
            }
            data = grown;
            cap = ncap;
        }
        got = fread(data + len, 1, cap - len - 1, file);
        len += got;
        if (got == 0) {
            break;
        }
    }
    if (ferror(file)) {
        set_error(err, "File not found: %s", filepath);
        status = LEX_ERR_FILE_NOT_FOUND;
        goto done;
    }
    data[len] = '\0';

    if (!utf8_valid((const unsigned char *)data, len)) {
        set_error(err, "Invalid UTF-8 in %s", filepath);
        status = LEX_ERR_PARSE;
        goto done;
    }
    /* C strings cannot hold a NUL byte, so a file that has one is refused */
    if (memchr(data, '\0', len) != NULL) {
        set_error(err, "NUL byte in %s (not supported by the C runtime)",
                  filepath);
        status = LEX_ERR_PARSE;
        goto done;
    }
    p = data;
    end = data + len;
    /* A leading BOM is removed (and only a leading one) */
    if (len >= 3 && (unsigned char)p[0] == 0xEF
            && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) {
        p += 3;
    }
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t line_len = nl ? (size_t)(nl - p) + 1 : (size_t)(end - p);

        line_num++;
        status = parse_line(table, filepath, p, line_len, line_num, err);
        if (status != LEX_OK) {
            goto done;
        }
        p += line_len;
    }

done:
    free(data);
    fclose(file);
    if (status != LEX_OK) {
        table_free(table);
    }
    return status;
}

/* Fetches the unescaped value; processes escapes on the first access. */
static LexStatus cache_fetch(Lexis *lex, const char *key, const char **value)
{
    LexEntry *entry = key ? table_find(&lex->table, key, strlen(key)) : NULL;

    if (entry == NULL) {
        set_error(lex->error, "Key not found: '%s'", key ? key : "(null)");
        return LEX_ERR_KEY_NOT_FOUND;
    }
    if (entry->cache == NULL) {
        entry->cache = unescape(entry->raw);
        if (entry->cache == NULL) {
            return LEX_ERR_NOMEM;
        }
        lex->cached++;
    }
    *value = entry->cache;
    return LEX_OK;
}

/* ------------------------------------------------------------------ */
/* Argument conversion                                                */
/* ------------------------------------------------------------------ */

/* Digits of an unsigned number in base 10, 16 or 8, lowercase.
 * Returns the length; `out` must hold NUM_BUFFER bytes. Not NUL-terminated.
 */
static size_t u64_text(uint64_t value, unsigned base, char *out)
{
    char tmp[NUM_BUFFER];
    size_t n = 0;

    do {
        tmp[n++] = "0123456789abcdef"[value % base];
        value /= base;
    } while (value != 0);
    for (size_t i = 0; i < n; i++) {
        out[i] = tmp[n - 1 - i];
    }
    return n;
}

/* Strict plain integer: -?[0-9]+ that fits a signed 64-bit integer. */
static int parse_plain_int(const char *s, int64_t *out)
{
    int negative = 0;
    uint64_t magnitude = 0;
    uint64_t limit;

    if (*s == '-') {
        negative = 1;
        s++;
    }
    if (!is_digit(*s)) {
        return 0;
    }
    limit = negative ? 9223372036854775808ULL : 9223372036854775807ULL;
    for (; *s != '\0'; s++) {
        unsigned digit;

        if (!is_digit(*s)) {
            return 0;
        }
        digit = (unsigned)(*s - '0');
        if (magnitude > (limit - digit) / 10) {
            return 0;                       /* outside the 64-bit range */
        }
        magnitude = magnitude * 10 + digit;
    }
    *out = negative ? (int64_t)(0 - magnitude) : (int64_t)magnitude;
    return 1;
}

/* Strict decimal string: -?[0-9]+(\.[0-9]+)? converted to the nearest double. */
static int parse_plain_decimal(const char *s, double *out)
{
    const char *p = s;
    char *copy, *end;
    const char *point = localeconv()->decimal_point;
    size_t plen = strlen(point), n = strlen(s);
    size_t dot = n;

    if (*p == '-') p++;
    if (!is_digit(*p)) return 0;
    while (is_digit(*p)) p++;
    if (*p == '.') {
        dot = (size_t)(p - s);
        p++;
        if (!is_digit(*p)) return 0;
        while (is_digit(*p)) p++;
    }
    if (*p != '\0') {
        return 0;
    }
    /* strtod follows LC_NUMERIC: write the decimal point it expects */
    copy = malloc(n + plen + 1);
    if (copy == NULL) {
        return 0;
    }
    memcpy(copy, s, dot);
    if (dot < n) {
        memcpy(copy + dot, point, plen);
        memcpy(copy + dot + plen, s + dot + 1, n - dot - 1);
        copy[n - 1 + plen] = '\0';
    } else {
        copy[n] = '\0';
    }
    *out = strtod(copy, &end);
    free(copy);
    return 1;
}

/* Any argument -> 64-bit integer, with the %d rules. 0 = invalid. */
static int arg_to_int64(const LexArg *arg, int64_t *out)
{
    switch (arg->type) {
    case LEX_ARG_INT:
        *out = arg->as.i;
        return 1;
    case LEX_ARG_FLOAT: {
        double f = arg->as.f;

        /* NaN fails the comparisons; the range keeps the cast defined */
        if (!(f >= -FLOAT_LIMIT && f < FLOAT_LIMIT)) {
            return 0;
        }
        if ((double)(int64_t)f != f) {
            return 0;                       /* not integral */
        }
        *out = (int64_t)f;
        return 1;
    }
    case LEX_ARG_STR:
        return arg->as.s != NULL && parse_plain_int(arg->as.s, out);
    default:
        return 0;                           /* bool and NULL */
    }
}

/* Text for %f, and %s with a float, into buf (NUM_BUFFER bytes).
 * Rounds half away from zero against the exact binary value.
 * Returns the length, or -1 for an invalid argument.
 */
static int format_float(const LexArg *arg, unsigned decimals, int strip_zeros,
                        char *buf)
{
    int negative = 0;
    uint64_t ip;          /* integer part   */
    uint64_t frac = 0;    /* fraction digits, `decimals` of them */
    double f = 0.0;
    size_t n = 0;

    if (arg->type == LEX_ARG_INT) {
        if (arg->as.i == INT64_MIN) {
            return -1;                      /* |value| must be below 2^63 */
        }
        negative = arg->as.i < 0;
        ip = negative ? (uint64_t)(-arg->as.i) : (uint64_t)arg->as.i;
    } else {
        if (arg->type == LEX_ARG_FLOAT) {
            f = arg->as.f;
        } else if (arg->type != LEX_ARG_STR || arg->as.s == NULL
                   || !parse_plain_decimal(arg->as.s, &f)) {
            return -1;
        }
        if (!(f > -FLOAT_LIMIT && f < FLOAT_LIMIT)) {
            return -1;                      /* NaN, Infinity or too big */
        }
        {
            uint64_t bits, mant;
            int exp2;

            memcpy(&bits, &f, sizeof bits);
            negative = (int)(bits >> 63);
            exp2 = (int)((bits >> 52) & 0x7FF);
            mant = bits & 0xFFFFFFFFFFFFFULL;
            if (exp2 == 0) {
                exp2 = -1074;               /* subnormal */
            } else {
                mant |= 1ULL << 52;
                exp2 -= 1075;
            }
            if (exp2 >= 0) {
                ip = mant << exp2;          /* below 2^63, no fraction */
            } else {
                unsigned shift = (unsigned)(-exp2);

                ip = shift >= 64 ? 0 : mant >> shift;
                if (shift < 104) {
                    uint64_t part = shift >= 64
                                  ? mant : mant & ((1ULL << shift) - 1);
                    u128 scaled = (u128)part * POW10[decimals];
                    u128 rest = scaled & (((u128)1 << shift) - 1);

                    frac = (uint64_t)(scaled >> shift);
                    if (rest >= ((u128)1 << (shift - 1))) {
                        frac++;             /* half away from zero */
                    }
                }                           /* else: below 0.5 -> 0 */
            }
        }
        if (frac >= POW10[decimals]) {
            frac -= POW10[decimals];
            ip++;
        }
    }

    /* A negative value that rounds to zero has no minus sign */
    if (negative && ip == 0 && frac == 0) {
        negative = 0;
    }
    if (negative) {
        buf[n++] = '-';
    }
    n += u64_text(ip, 10, buf + n);
    if (decimals > 0) {
        char digits[NUM_BUFFER];
        size_t dlen = u64_text(frac, 10, digits);

        buf[n++] = '.';
        for (size_t i = dlen; i < decimals; i++) {
            buf[n++] = '0';
        }
        memcpy(buf + n, digits, dlen);
        n += dlen;
        if (strip_zeros) {
            while (buf[n - 1] == '0') {
                n--;
            }
            if (buf[n - 1] == '.') {
                n--;
            }
        }
    }
    return (int)n;
}

/* Text for %d %i %x %o %c, and %s with an integer. Returns the length,
 * or -1 for an invalid argument. A %c result may hold up to 4 bytes.
 */
static int format_integer(const LexArg *arg, char spec, char *buf)
{
    int64_t value;
    size_t n = 0;
    uint64_t magnitude;

    if (!arg_to_int64(arg, &value)) {
        return -1;
    }
    if (spec == 'c') {
        if (value < 1 || value > (int64_t)MAX_CODE_POINT
                || (value >= 0xD800 && value <= 0xDFFF)) {
            return -1;                      /* invalid code point */
        }
        return (int)utf8_encode((uint32_t)value, buf);
    }
    if (value < 0) {
        buf[n++] = '-';
        magnitude = 0 - (uint64_t)value;    /* safe for INT64_MIN */
    } else {
        magnitude = (uint64_t)value;
    }
    /* %x and %o are signed magnitude, never two's complement */
    n += u64_text(magnitude, spec == 'x' ? 16 : spec == 'o' ? 8 : 10, buf + n);
    return (int)n;
}

/* ------------------------------------------------------------------ */
/* Formatting                                                         */
/* ------------------------------------------------------------------ */

/* Appends `text` padded to `width` code points. "-" wins over "0", and "0"
 * only applies to numbers. A longer text is never truncated.
 */
static void put_padded(StrBuf *sb, const char *text, size_t len, char spec,
                       int left, int zero, size_t width)
{
    size_t cps = utf8_count(text, len);
    size_t pad = width > cps ? width - cps : 0;

    if (left) {
        sb_put(sb, text, len);
        sb_fill(sb, ' ', pad);
    } else if (zero && strchr("dixof", spec) != NULL) {
        size_t sign = (len > 0 && text[0] == '-') ? 1 : 0;

        sb_put(sb, text, sign);
        sb_fill(sb, '0', pad);
        sb_put(sb, text + sign, len - sign);
    } else {
        sb_fill(sb, ' ', pad);
        sb_put(sb, text, len);
    }
}

/* Reads a run of digits as a limited number. Returns 0 when it is longer
 * than `max_digits` once leading zeros are dropped, or above `max`
 * (checked while reading, so a huge run never overflows).
 */
static int limited_number(const char *digits, size_t len, size_t max_digits,
                          unsigned max, unsigned *value)
{
    size_t i = 0;

    while (i < len && digits[i] == '0') {
        i++;
    }
    if (len - i > max_digits) {
        return 0;
    }
    *value = 0;
    for (; i < len; i++) {
        *value = *value * 10 + (unsigned)(digits[i] - '0');
    }
    return *value <= max;
}

/* Lexis' own printf: applies placeholders to an unescaped template.
 * Anything that is not a valid placeholder stays literal and uses no
 * argument. Arguments are never scanned again.
 */
static LexStatus format_template(const char *tpl, const LexArg *args,
                                 size_t nargs, char **out, char *err)
{
    StrBuf sb = { NULL, 0, 0, 0 };
    const char *cursor = tpl;
    size_t used = 0;
    LexStatus status = LEX_OK;

    for (;;) {
        const char *start = strchr(cursor, '%');
        const char *p;
        int left, zero, has_precision;
        const char *wdigits, *pdigits;
        size_t wlen, plen;
        char spec;
        unsigned width, precision = 0;
        const LexArg *arg;
        char num[NUM_BUFFER];
        const char *text;
        int tlen;

        /* Copy everything up to the next "%" */
        if (start == NULL) {
            sb_put(&sb, cursor, strlen(cursor));
            break;
        }
        sb_put(&sb, cursor, (size_t)(start - cursor));

        /* %[-][0][width][.precision]specifier, or %% */
        p = start + 1;
        if (*p == '%') {
            sb_put(&sb, "%", 1);
            cursor = p + 1;
            continue;
        }
        left = *p == '-';
        p += left;
        zero = *p == '0';
        p += zero;
        wdigits = p;
        while (is_digit(*p)) p++;
        wlen = (size_t)(p - wdigits);
        has_precision = 0;
        pdigits = NULL;
        plen = 0;
        if (*p == '.' && is_digit(p[1])) {
            has_precision = 1;
            pdigits = ++p;
            while (is_digit(*p)) p++;
            plen = (size_t)(p - pdigits);
        }
        spec = *p;
        if (spec == '\0' || strchr("sdifxoc", spec) == NULL) {
            /* A "%" that starts nothing valid is a literal "%" */
            sb_put(&sb, "%", 1);
            cursor = start + 1;
            continue;
        }
        cursor = p + 1;

        /* Out of limits: stays literal and uses no argument */
        if (!limited_number(wdigits, wlen, 4, MAX_WIDTH, &width)
                || (has_precision
                    && (spec != 'f'
                        || !limited_number(pdigits, plen, 2, MAX_PRECISION,
                                           &precision)))) {
            sb_put(&sb, start, (size_t)(cursor - start));
            continue;
        }
        if (!has_precision) {
            precision = DEFAULT_PRECISION;
        }

        /* The argument */
        if (used >= nargs) {
            set_error(err, "Missing argument for '%%%c'", spec);
            status = LEX_ERR_FORMAT;
            break;
        }
        arg = &args[used++];

        /* Convert it to text. -1 means "invalid argument for this specifier" */
        tlen = -1;
        text = num;
        if (arg->type == LEX_ARG_BOOL || arg->type == LEX_ARG_NULL) {
            tlen = -1;
        } else if (spec == 's' && arg->type == LEX_ARG_STR) {
            if (arg->as.s != NULL
                    && utf8_valid((const unsigned char *)arg->as.s,
                                  strlen(arg->as.s))) {
                text = arg->as.s;
                tlen = (int)strlen(arg->as.s);
            }
        } else if (spec == 'f' || (spec == 's' && arg->type == LEX_ARG_FLOAT)) {
            tlen = format_float(arg, precision, !has_precision, num);
        } else {            /* %d %i %x %o %c, and %s with an integer */
            tlen = format_integer(arg, spec, num);
        }
        if (tlen < 0) {
            set_error(err, "Invalid argument %zu for '%%%c'", used, spec);
            status = LEX_ERR_FORMAT;
            break;
        }
        put_padded(&sb, text, (size_t)tlen, spec, left, zero, width);
    }

    if (status == LEX_OK && sb.oom) {
        status = LEX_ERR_NOMEM;
    }
    if (status != LEX_OK) {
        free(sb.data);
        *out = NULL;
        return status;
    }
    if (sb.data == NULL) {
        sb.data = dup_n("", 0);
        if (sb.data == NULL) {
            return LEX_ERR_NOMEM;
        }
    }
    *out = sb.data;
    return LEX_OK;
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */

Lexis *lexis_new(void)
{
    return calloc(1, sizeof(Lexis));
}

void lexis_free(Lexis *lex)
{
    if (lex == NULL) {
        return;
    }
    table_free(&lex->table);
    free(lex->lang_dir);
    free(lex->locale);
    free(lex->fallback_locale);
    free(lex->name);
    free(lex->filepath);
    free(lex);
}

const char *lexis_error(const Lexis *lex)
{
    return lex ? lex->error : "";
}

LexStatus lexis_load(Lexis *lex, const char *lang_dir, const char *locale,
                     const char *fallback_locale, const char *name)
{
    char detected[128];
    char *filepath = NULL, *resolved = NULL;
    char *new_dir = NULL, *new_fallback = NULL, *new_name = NULL;
    LexTable table;
    LexStatus status;

    lex->error[0] = '\0';
    if (fallback_locale == NULL) {
        fallback_locale = DEFAULT_LOCALE;
    }
    if (name == NULL) {
        name = DEFAULT_NAME;
    }
    if (locale == NULL) {            /* only NULL auto-detects; "" is invalid */
        detect_locale(detected, sizeof detected);
        locale = detected;
    }
    status = resolve_filepath(lex->error, lang_dir, locale, fallback_locale,
                              name, &filepath, &resolved);
    if (status != LEX_OK) {
        return status;
    }
    status = load_file(filepath, &table, lex->error);
    if (status != LEX_OK) {
        free(filepath);
        free(resolved);
        return status;               /* the previous state is untouched */
    }
    new_dir = dup_str(lang_dir);
    new_fallback = dup_str(fallback_locale);
    new_name = dup_str(name);
    if (new_dir == NULL || new_fallback == NULL || new_name == NULL) {
        free(new_dir);
        free(new_fallback);
        free(new_name);
        free(filepath);
        free(resolved);
        table_free(&table);
        return LEX_ERR_NOMEM;
    }

    /* Commit */
    table_free(&lex->table);
    free(lex->lang_dir);
    free(lex->locale);
    free(lex->fallback_locale);
    free(lex->name);
    free(lex->filepath);
    lex->table = table;
    lex->cached = 0;
    lex->lang_dir = new_dir;
    lex->locale = resolved;
    lex->fallback_locale = new_fallback;
    lex->name = new_name;
    lex->filepath = filepath;
    return LEX_OK;
}

LexStatus lexis_get(Lexis *lex, const char *key, char **out,
                    const LexArg *args, size_t nargs)
{
    const char *value;
    LexStatus status;

    *out = NULL;
    lex->error[0] = '\0';
    status = cache_fetch(lex, key, &value);
    if (status != LEX_OK) {
        return status;
    }
    return format_template(value, args, nargs, out, lex->error);
}

LexStatus lexis_get_or_default(Lexis *lex, const char *key, const char *def,
                               char **out, const LexArg *args, size_t nargs)
{
    if (key != NULL && table_find(&lex->table, key, strlen(key)) != NULL) {
        return lexis_get(lex, key, out, args, nargs);
    }
    *out = NULL;
    lex->error[0] = '\0';
    if (nargs > 0) {
        return format_template(def, args, nargs, out, lex->error);
    }
    *out = dup_str(def);
    return *out ? LEX_OK : LEX_ERR_NOMEM;
}

LexStatus lexis_reload(Lexis *lex, const char *locale,
                       const char *fallback_locale, const char *name)
{
    /* lexis_load is atomic, so a failure keeps the previous state */
    if (lex->lang_dir == NULL) {
        set_error(lex->error, "Nothing loaded yet");
        return LEX_ERR_FILE_NOT_FOUND;
    }
    return lexis_load(lex, lex->lang_dir,
                      locale ? locale : lex->locale,
                      fallback_locale ? fallback_locale : lex->fallback_locale,
                      name ? name : lex->name);
}

int lexis_has(const Lexis *lex, const char *key)
{
    return key != NULL && table_find(&lex->table, key, strlen(key)) != NULL;
}

char **lexis_keys(const Lexis *lex, size_t *count)
{
    char **keys;

    *count = 0;
    if (lex->table.count == 0) {
        return NULL;
    }
    keys = calloc(lex->table.count, sizeof *keys);
    if (keys == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < lex->table.count; i++) {
        keys[i] = dup_str(lex->table.items[i].key);
        if (keys[i] == NULL) {
            lexis_keys_free(keys, lex->table.count);
            return NULL;
        }
    }
    *count = lex->table.count;
    return keys;
}

void lexis_keys_free(char **keys, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        free(keys[i]);
    }
    free(keys);
}

size_t lexis_len(const Lexis *lex)
{
    return lex->table.count;
}

void lexis_info(const Lexis *lex, LexInfo *out)
{
    out->locale = lex->locale ? lex->locale : "";
    out->fallback_locale = lex->fallback_locale ? lex->fallback_locale : "";
    out->lang_dir = lex->lang_dir ? lex->lang_dir : "";
    out->name = lex->name ? lex->name : "";
    out->filepath = lex->filepath ? lex->filepath : "";
    out->keys = lex->table.count;
    out->cached_keys = lex->cached;
}

void lexis_clear(Lexis *lex)
{
    for (size_t i = 0; i < lex->table.count; i++) {
        free(lex->table.items[i].cache);
        lex->table.items[i].cache = NULL;
    }
    lex->cached = 0;
}