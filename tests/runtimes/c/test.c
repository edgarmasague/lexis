/* test.c - Official Test Suite for LEXIS C Runtime
 * Based on TESTS.md (T-001 to T-437). Retired IDs are not tested.
 *
 * Standalone: no test framework, no external files. Every fixture is
 * written to a temporary directory by the suite itself, so the shared
 * tests/fixtures/ tree is not needed.
 *
 * Build and run:
 *   cc -std=c11 -Wall -Wextra -o test test.c lexis.c && ./test
 *
 * Not covered: T-414 (optional, white-box) and T-420 (JS/TS only).
 */

#define _XOPEN_SOURCE 700

#include "lexis.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_pass;
static int g_fail;
static char g_root[64];

/* ------------------------------------------------------------------ */
/* Harness                                                            */
/* ------------------------------------------------------------------ */

static void report(const char *id, int ok, const char *what)
{
    if (ok) {
        g_pass++;
    } else {
        g_fail++;
        printf("FAIL %-8s %s\n", id, what);
    }
}

#define CHECK(id, cond) report((id), (cond), #cond)

static int same(const char *a, const char *b)
{
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

/* Writes <root>/<rel>, creating the folders in between. */
static void put(const char *rel, const char *data, size_t n)
{
    char path[256];
    FILE *file;

    snprintf(path, sizeof path, "%s/%s", g_root, rel);
    for (char *p = path + strlen(g_root) + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(path, 0700);
            *p = '/';
        }
    }
    file = fopen(path, "wb");
    if (file == NULL) {
        perror(path);
        exit(2);
    }
    fwrite(data, 1, n, file);
    fclose(file);
}

#define PUT(rel, text) put((rel), (text), sizeof(text) - 1)

static char *dir_of(const char *sub)
{
    static char paths[8][256];
    static int next;
    char *path = paths[next++ % 8];

    snprintf(path, 256, "%s/%s", g_root, sub);
    return path;
}

static Lexis *open_lex(const char *sub, const char *locale)
{
    Lexis *lex = lexis_new();

    if (lex == NULL || lexis_load(lex, dir_of(sub), locale, NULL, NULL)
            != LEX_OK) {
        printf("cannot open %s (%s): %s\n", sub, locale ? locale : "auto",
               lex ? lexis_error(lex) : "out of memory");
        exit(2);
    }
    return lex;
}

/* get() must return `expected` */
static void expect_get(const char *id, Lexis *lex, const char *key,
                       const LexArg *args, size_t nargs, const char *expected)
{
    char *out = NULL;
    LexStatus status = lexis_get(lex, key, &out, args, nargs);
    char what[300];

    snprintf(what, sizeof what, "get(\"%s\") -> %s \"%s\", expected \"%s\"",
             key, lexis_status_name(status), out ? out : "", expected);
    report(id, status == LEX_OK && same(out, expected), what);
    free(out);
}

/* get() must fail with `expected` */
static void expect_fail(const char *id, Lexis *lex, const char *key,
                        const LexArg *args, size_t nargs, LexStatus expected)
{
    char *out = NULL;
    LexStatus status = lexis_get(lex, key, &out, args, nargs);
    char what[200];

    snprintf(what, sizeof what, "get(\"%s\") -> %s, expected %s", key,
             lexis_status_name(status), lexis_status_name(expected));
    report(id, status == expected && out == NULL, what);
    free(out);
}

/* get("welcome") must return `expected` */
static void expect_welcome(const char *id, Lexis *lex, const char *expected)
{
    expect_get(id, lex, "welcome", NULL, 0, expected);
}

static void expect_locale(const char *id, Lexis *lex, const char *locale)
{
    LexInfo info;

    lexis_info(lex, &info);
    report(id, same(info.locale, locale), "info().locale");
}

#define ARG1(a)    ((const LexArg[]){ a }), 1

/* ------------------------------------------------------------------ */
/* Parsing, escapes and special files                                 */
/* ------------------------------------------------------------------ */

static void write_main_fixture(void)
{
    FILE *file;
    char path[256];

    PUT("fx/ts.lex",
        "simple::Hello World\n"
        "empty_value::\n"
        "key_trimmed ::Value with spaces around key\n"
        "UPPERCASE_KEY::uppercase key test\n"
        "mixed_Case_Key::mixed case key test\n"
        "value_with_hash::#this value starts with hash\n"
        "value_with_separator::value :: contains :: separators\n"
        "value_leading_spaces::   leading spaces are trimmed\n"
        "value_trailing_spaces::trailing spaces are preserved   \n"
        "value_unicode::Hello \U0001F44B World\n"
        "value_utf8::H\u00e9llo W\u00f6rld \u2014 \u00f1o\u00f1o\n"
        "  # indented comment\n"
        "key_space :: value_space\n"
        "   \n"
        "\t\n"
        "emoji_sequence::Family: \U0001F468\u200D\U0001F469\u200D\U0001F467"
        "\u200D\U0001F466\n"
        "# comment::with separator inside a comment\n"
        "#hidden::comment that looks like an entry\n"
        "colon_run:::tail\n"
        "url:home::Home page\n"
        "mid_bom::prefix_\xEF\xBB\xBF_suffix\n"
        "triple_colon::key:::value with triple colon\n"
        "KEY::value1\n"
        "key::value2\n"
        "escape_newline::Line 1\\nLine 2\n"
        "escape_tab::Col1\\tCol2\n"
        "escape_backslash::C:\\\\Program Files\\\\Lexis\n"
        "escape_quote::She said \\\"hello\\\"\n"
        "escape_carriage_return::before\\rafter\n"
        "escape_backspace::before\\bafter\n"
        "escape_vertical_tab::before\\vafter\n"
        "escape_unknown::unknown \\q escape passes through\n"
        "escape_trailing_backslash::trailing backslash is literal\\\n"
        "escape_combined::Name:\\t%s\\nScore:\\t%d\n"
        "escape_null::before\\0after\n"
        "escape_escaped_n::literal \\\\n character\n"
        "passthrough_arg::Hello %s\n"
        "escape_then_percent::\\\\%s\n");

    /* T-017: 10,000 trailing spaces */
    snprintf(path, sizeof path, "%s/fx/hs.lex", g_root);
    file = fopen(path, "wb");
    fputs("huge_spaces::correct string", file);
    for (int i = 0; i < 10000; i++) {
        fputc(' ', file);
    }
    fputc('\n', file);
    fclose(file);

    PUT("fx/cr.lex", "crlf_entry::value without trailing carriage return\r\n"
                     "next::x\r\n");
    PUT("fx/ct.lex", "crlf_trailing::value  \r\n");
    PUT("fx/ci.lex", "cr_inside::a\rb\n");
    PUT("fx/bm.lex", "\xEF\xBB\xBF" "first_key::first_value\n");
    PUT("fx/nl.lex", "last_key::last_value");
    PUT("fx/dk.lex", "hello::First\nhello::Second\n");
    PUT("fx/ml.lex", "this line has no separator\n");
    PUT("fx/ek.lex", "::value with no key\n");
    PUT("fx/iv.lex", "k::\xC3\x28\n");
    PUT("fx/em.lex", "");
    PUT("fx/cm.lex", "# only comments\n\n   \n  # and blanks\n");
}

static void test_parsing(void)
{
    Lexis *lex = open_lex("fx", "ts");
    static const struct { const char *id, *key, *expected; } rows[] = {
        {"T-001", "simple", "Hello World"},
        {"T-002", "empty_value", ""},
        {"T-003", "key_trimmed", "Value with spaces around key"},
        {"T-004", "UPPERCASE_KEY", "uppercase key test"},
        {"T-005", "mixed_Case_Key", "mixed case key test"},
        {"T-006", "value_with_hash", "#this value starts with hash"},
        {"T-007", "value_with_separator", "value :: contains :: separators"},
        {"T-008", "value_leading_spaces", "leading spaces are trimmed"},
        {"T-009", "value_trailing_spaces", "trailing spaces are preserved   "},
        {"T-010", "value_unicode", "Hello \U0001F44B World"},
        {"T-011", "value_utf8", "H\u00e9llo W\u00f6rld \u2014 \u00f1o\u00f1o"},
        {"T-014", "key_space", "value_space"},
        {"T-016", "emoji_sequence", "Family: \U0001F468\u200D\U0001F469\u200D"
                                    "\U0001F467\u200D\U0001F466"},
        {"T-020", "mid_bom", "prefix_\xEF\xBB\xBF_suffix"},
        {"T-023", "colon_run", ":tail"},
        {"T-024", "url:home", "Home page"},
        {"T-303", "triple_colon", "key:::value with triple colon"},
        {"T-417a", "KEY", "value1"},
        {"T-417b", "key", "value2"},
        /* escapes */
        {"T-101", "escape_newline", "Line 1\nLine 2"},
        {"T-102", "escape_tab", "Col1\tCol2"},
        {"T-103", "escape_backslash", "C:\\Program Files\\Lexis"},
        {"T-104", "escape_quote", "She said \"hello\""},
        {"T-105", "escape_carriage_return", "before\rafter"},
        {"T-106", "escape_backspace", "before\bafter"},
        {"T-107", "escape_vertical_tab", "before\vafter"},
        {"T-108", "escape_unknown", "unknown \\q escape passes through"},
        {"T-109", "escape_trailing_backslash", "trailing backslash is literal\\"},
        {"T-111", "escape_null", "before\\0after"},
        {"T-112", "escape_escaped_n", "literal \\n character"},
    };

    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        expect_get(rows[i].id, lex, rows[i].key, NULL, 0, rows[i].expected);
    }
    /* T-013, T-015, T-021, T-022: loaded without error (open_lex) */
    CHECK("T-021", !lexis_has(lex, "comment"));
    CHECK("T-022", !lexis_has(lex, "hidden") && !lexis_has(lex, "#hidden"));

    expect_get("T-110", lex, "escape_combined",
               LEX_ARGS(lex_str("Alice"), lex_int(99)),
               "Name:\tAlice\nScore:\t99");
    expect_get("T-113", lex, "passthrough_arg", ARG1(lex_str("a\\nb")),
               "Hello a\\nb");
    expect_get("T-114", lex, "escape_then_percent", ARG1(lex_str("x")), "\\x");
    lexis_free(lex);

    lex = open_lex("fx", "hs");
    {
        char *out = NULL;
        size_t n;

        CHECK("T-017", lexis_get(lex, "huge_spaces", &out, NULL, 0) == LEX_OK);
        n = out ? strlen(out) : 0;
        CHECK("T-017", n == strlen("correct string") + 10000
                       && out[n - 1] == ' ');
        free(out);
    }
    lexis_free(lex);

    lex = open_lex("fx", "cr");
    expect_get("T-012", lex, "crlf_entry", NULL, 0,
               "value without trailing carriage return");
    lexis_free(lex);
    lex = open_lex("fx", "bm");
    expect_get("T-018", lex, "first_key", NULL, 0, "first_value");
    lexis_free(lex);
    lex = open_lex("fx", "nl");
    expect_get("T-019", lex, "last_key", NULL, 0, "last_value");
    lexis_free(lex);
    lex = open_lex("fx", "ct");
    expect_get("T-025", lex, "crlf_trailing", NULL, 0, "value  ");
    lexis_free(lex);
    lex = open_lex("fx", "ci");
    expect_get("T-026", lex, "cr_inside", NULL, 0, "a\rb");
    lexis_free(lex);
}

/* ------------------------------------------------------------------ */
/* Placeholders                                                       */
/* ------------------------------------------------------------------ */

#define S(x) { LEX_ARG_STR,   { .s = (x) } }
#define I(x) { LEX_ARG_INT,   { .i = (x) } }
#define F(x) { LEX_ARG_FLOAT, { .f = (x) } }
#define B(x) { LEX_ARG_BOOL,  { .b = (x) } }
#define N    { LEX_ARG_NULL,  { .i = 0 } }
#define E_FORMAT NULL        /* expected: LexFormatError */

typedef struct {
    const char *id;
    const char *tpl;
    size_t      nargs;
    LexArg      args[3];
    const char *expected;    /* NULL = raises LexFormatError */
} Row;

static const Row ROWS[] = {
    {"T-201", "Hello %s", 1, {S("Alice")}, "Hello Alice"},
    {"T-202", "You have %d messages", 1, {I(3)}, "You have 3 messages"},
    {"T-203", "Rating: %f", 1, {F(3.75)}, "Rating: 3.75"},
    {"T-204", "Hex value: %x", 1, {I(255)}, "Hex value: ff"},
    {"T-205", "Octal value: %o", 1, {I(8)}, "Octal value: 10"},
    {"T-206", "Char: %c", 1, {I(65)}, "Char: A"},
    {"T-207", "100%% completed", 0, {N}, "100% completed"},
    {"T-208", "User %s has %d points and rating %.2f", 3,
     {S("Alice"), I(10), F(4.5)}, "User Alice has 10 points and rating 4.50"},
    {"T-209", "Active: %d, Blocked: %d", 2, {B(1), B(0)}, E_FORMAT},
    {"T-210", "Value: %s", 1, {N}, E_FORMAT},
    {"T-211", "%05d", 1, {I(-42)}, "-0042"},
    {"T-212", "%08.2f", 1, {F(3.14159)}, "00003.14"},
    {"T-213", "%x", 1, {I(-42)}, "-2a"},
    {"T-214", "%s %s", 1, {S("only_one_arg")}, E_FORMAT},
    {"T-215", "Value: %q", 1, {S("test")}, "Value: %q"},
    {"T-216a", "Rating: %f", 1, {F(NAN)}, E_FORMAT},
    {"T-216b", "Rating: %f", 1, {F(INFINITY)}, E_FORMAT},
    {"T-217", "Rating: %f", 1, {F(1e18)}, "Rating: 1000000000000000000"},
    {"T-218", "You have %d messages", 1, {I(INT64_MAX)},
     "You have 9223372036854775807 messages"},
    {"T-219", "%%%%s %s", 1, {S("Alice")}, "%%s Alice"},
    {"T-220", "Hello %s", 2, {S("Alice"), S("extra_arg")}, "Hello Alice"},
    {"T-221", "%f", 1, {F(3.1)}, "3.1"},
    {"T-222", "%.0f", 1, {F(2.5)}, "3"},
    {"T-223a", "%5s", 1, {S("Hi")}, "   Hi"},
    {"T-223b", "%-5s", 1, {S("Hi")}, "Hi   "},
    {"T-224", "%05s", 1, {S("Hi")}, "   Hi"},
    {"T-225", "Hello %s, code %d", 2, {S("Alice"), I(10)},
     "Hello Alice, code 10"},
    {"T-226", "Hello %s", 1, {S("%s%d")}, "Hello %s%d"},
    {"T-227", "Value ends with %", 0, {N}, "Value ends with %"},
    {"T-228", "You have %d messages", 1, {S("abc")}, E_FORMAT},
    {"T-229", "Char: %c", 1, {I(8364)}, "Char: \u20ac"},
    {"T-230", "Count: %i", 1, {I(42)}, "Count: 42"},
    {"T-231", "%u %X %e %g %b %n %p", 1, {S("x")}, "%u %X %e %g %b %n %p"},
    {"T-232", "Hello %1$s", 1, {S("Alice")}, "Hello %1$s"},
    {"T-233", "%5s", 1, {S("\u00f1")}, "    \u00f1"},
    {"T-234", "%d", 1, {S("42")}, "42"},
    {"T-235", "Rating: %f", 1, {F(-INFINITY)}, E_FORMAT},
    {"T-236", "%.0f", 1, {F(-2.5)}, "-3"},
    {"T-237", "%.2f", 1, {F(1.005)}, "1.00"},
    {"T-238a", "Rating: %f", 1, {F(9223372036854775808.0)}, E_FORMAT},
    {"T-238b", "Rating: %f", 1, {F(1e19)}, E_FORMAT},
    {"T-238c", "Rating: %f", 1, {F(1e21)}, E_FORMAT},
    {"T-239", "Char: %c", 1, {I(1114112)}, E_FORMAT},
    {"T-240", "You have %d messages", 1, {F(3.0)}, "You have 3 messages"},
    {"T-241", "You have %d messages", 1, {F(3.7)}, E_FORMAT},
    {"T-242", "%+d|% d|%#x", 3, {I(5), I(5), I(255)}, "%+d|% d|%#x"},
    {"T-243", "%ld|%lld|%hd|%zu", 1, {I(5)}, "%ld|%lld|%hd|%zu"},
    {"T-244", "%*d|%.*f", 3, {I(5), I(2), F(3.14)}, "%*d|%.*f"},
    {"T-245", "%.3s|%.2d", 2, {S("abcdef"), I(5)}, "%.3s|%.2d"},
    {"T-246", "%.f", 1, {F(3.5)}, "%.f"},
    {"T-247", "%0-5d", 1, {I(5)}, "%0-5d"},
    {"T-248", "50% discount", 0, {N}, "50% discount"},
    {"T-249a", "Width cut off %5", 0, {N}, "Width cut off %5"},
    {"T-249b", "Flags cut off %-0", 0, {N}, "Flags cut off %-0"},
    {"T-250", "%q%s", 1, {S("x")}, "%qx"},
    {"T-252", "%1025d", 1, {I(1)}, "%1025d"},
    {"T-253", "%99999999999999999999d", 1, {I(1)}, "%99999999999999999999d"},
    {"T-254", "%.15f", 1, {F(0.1)}, "0.100000000000000"},
    {"T-255a", "%.16f", 1, {F(0.1)}, "%.16f"},
    {"T-255b", "%.99999999999999999999f", 1, {I(1)},
     "%.99999999999999999999f"},
    {"T-256", "%-05d|", 1, {I(42)}, "42   |"},
    {"T-257", "%03c|", 1, {I(65)}, "  A|"},
    {"T-258", "%08.2f", 1, {F(-3.14159)}, "-0003.14"},
    {"T-259", "%05x", 1, {I(-42)}, "-002a"},
    {"T-260", "%-8.2f|", 1, {F(3.14159)}, "3.14    |"},
    {"T-261", "%2d", 1, {I(12345)}, "12345"},
    {"T-262", "%5s|", 1, {S("\U0001F44B")}, "    \U0001F44B|"},
    {"T-263", "%5s|", 1, {S("e\u0301")}, "   e\u0301|"},
    {"T-264a", "%s", 1, {I(-42)}, "-42"},
    {"T-264b", "%s", 1, {I(INT64_MIN)}, "-9223372036854775808"},
    {"T-265a", "%s", 1, {F(3.14)}, "3.14"},
    {"T-265b", "%s", 1, {F(3.0)}, "3"},
    {"T-265c", "%s", 1, {F(0.0000004)}, "0"},
    {"T-266", "%s", 1, {B(1)}, E_FORMAT},
    {"T-267", "%s", 1, {N}, E_FORMAT},
    {"T-268", "%s", 1, {S("\xC3\x28")}, E_FORMAT},
    {"T-269a", "%d", 1, {S("4.0")}, E_FORMAT},
    {"T-269b", "%d", 1, {S("+5")}, E_FORMAT},
    {"T-269c", "%d", 1, {S(" 5")}, E_FORMAT},
    {"T-269d", "%d", 1, {S("")}, E_FORMAT},
    {"T-270", "%d", 1, {I(INT64_MIN)}, "-9223372036854775808"},
    {"T-271a", "%d", 1, {F(1e19)}, E_FORMAT},
    {"T-271b", "%d", 1, {S("9223372036854775808")}, E_FORMAT},
    {"T-272a", "%d", 1, {F(NAN)}, E_FORMAT},
    {"T-272b", "%d", 1, {F(INFINITY)}, E_FORMAT},
    {"T-273a", "%x", 1, {I(0)}, "0"},
    {"T-273b", "%x", 1, {I(INT64_MIN)}, "-8000000000000000"},
    {"T-273c", "%o", 1, {I(-8)}, "-10"},
    {"T-274a", "%x", 1, {F(3.5)}, E_FORMAT},
    {"T-274b", "%x", 1, {S("zz")}, E_FORMAT},
    {"T-275a", "%c", 1, {I(0)}, E_FORMAT},
    {"T-275b", "%c", 1, {I(-1)}, E_FORMAT},
    {"T-275c", "%c", 1, {I(55296)}, E_FORMAT},
    {"T-275d", "%c", 1, {I(57343)}, E_FORMAT},
    {"T-276a", "%c", 1, {I(128075)}, "\U0001F44B"},
    {"T-276b", "%c", 1, {I(1114111)}, "\xF4\x8F\xBF\xBF"},
    {"T-276c", "%c", 1, {S("65")}, "A"},
    {"T-277", "%c", 1, {S("A")}, E_FORMAT},
    {"T-278a", "%f", 1, {F(3.0)}, "3"},
    {"T-278b", "%f", 1, {F(100.0)}, "100"},
    {"T-278c", "%f", 1, {F(0.30000000000000004)}, "0.3"},
    {"T-278d", "%f", 1, {F(0.3333333333333333)}, "0.333333"},
    {"T-278e", "%f", 1, {F(1.23456789)}, "1.234568"},
    {"T-278f", "%f", 1, {F(1234567.891)}, "1234567.891"},
    {"T-278g", "%f", 1, {I(3)}, "3"},
    {"T-279a", "%f", 1, {F(0.0000004)}, "0"},
    {"T-279b", "%f", 1, {F(-0.0000004)}, "0"},
    {"T-279c", "%f", 1, {F(-0.0)}, "0"},
    {"T-279d", "%f", 1, {F(0.000001)}, "0.000001"},
    {"T-280a", "%.7f", 1, {F(0.0000004)}, "0.0000004"},
    {"T-280b", "%.2f", 1, {F(3.0)}, "3.00"},
    {"T-280c", "%.2f", 1, {I(1)}, "1.00"},
    {"T-280d", "%.2f", 1, {F(3.1)}, "3.10"},
    {"T-281a", "%.0f", 1, {F(0.5)}, "1"},
    {"T-281b", "%.0f", 1, {F(1.5)}, "2"},
    {"T-282", "%.2f", 1, {F(-0.001)}, "0.00"},
    {"T-283a", "%f", 1, {S("3.14")}, "3.14"},
    {"T-283b", "%f", 1, {S("1e5")}, E_FORMAT},
    {"T-283c", "%f", 1, {S("abc")}, E_FORMAT},
    {"T-284", "%.2f", 1, {F(9e18)}, "9000000000000000000.00"},
    {"T-285", "%f", 1, {B(1)}, E_FORMAT},
    {"T-286", "%%s", 0, {N}, "%s"},
    /* extra: exactness of the rounding, not listed in TESTS.md */
    {"X-001", "%.15f", 1, {F(0.3)}, "0.300000000000000"},
    {"X-002", "%.1f", 1, {F(0.25)}, "0.3"},
    {"X-003", "%.1f", 1, {F(0.35)}, "0.3"},
    {"X-004", "%.0f", 1, {F(0.49999999999999994)}, "0"},
    {"X-005", "%.2f", 1, {F(99.995)}, "100.00"},
    {"X-006", "%.2f", 1, {F(999999.999)}, "1000000.00"},
    {"X-007", "%f", 1, {F(5e-324)}, "0"},
    {"X-008", "%.15f", 1, {F(-123456789.123456789)}, "-123456789.123456791043282"},
    {"X-009", "%f", 1, {I(-9223372036854775807LL)}, "-9223372036854775807"},
    {"X-010", "%f", 1, {I(INT64_MIN)}, E_FORMAT},
    {"X-011", "%f", 1, {S("-0.0000004")}, "0"},
    {"X-012", "%.3f", 1, {S("2.0005")}, "2.001"},
    {"X-013", "%d", 1, {S("-9223372036854775808")}, "-9223372036854775808"},
    {"X-014", "%d", 1, {S("0000000000000000000000042")}, "42"},
    {"X-015", "%s|%s", 1, {S("a")}, E_FORMAT},
};

#define NROWS (sizeof ROWS / sizeof ROWS[0])

static void test_placeholders(void)
{
    FILE *file;
    char path[256], key[32];
    Lexis *lex;

    snprintf(path, sizeof path, "%s/fx/fm.lex", g_root);
    file = fopen(path, "wb");
    for (size_t i = 0; i < NROWS; i++) {
        fprintf(file, "f%zu::%s\n", i, ROWS[i].tpl);
    }
    /* T-251 / T-252 boundary: the width limit, written separately */
    fputs("width_max::%1024d\n", file);
    fclose(file);

    lex = open_lex("fx", "fm");
    for (size_t i = 0; i < NROWS; i++) {
        snprintf(key, sizeof key, "f%zu", i);
        if (ROWS[i].expected == E_FORMAT) {
            expect_fail(ROWS[i].id, lex, key, ROWS[i].args, ROWS[i].nargs,
                        LEX_ERR_FORMAT);
        } else {
            expect_get(ROWS[i].id, lex, key, ROWS[i].args, ROWS[i].nargs,
                       ROWS[i].expected);
        }
    }
    {
        char *out = NULL;
        size_t n;

        CHECK("T-251", lexis_get(lex, "width_max", &out, ARG1(lex_int(1)))
                       == LEX_OK);
        n = out ? strlen(out) : 0;
        CHECK("T-251", n == 1024 && out[1023] == '1'
                       && strspn(out, " ") == 1023);
        free(out);
    }
    lexis_free(lex);
}

/* ------------------------------------------------------------------ */
/* Conformance                                                        */
/* ------------------------------------------------------------------ */

static void write_locale_fixtures(void)
{
    PUT("locales/en.lex", "welcome::en\n");
    PUT("locales/es.lex", "welcome::es\n");
    PUT("locales/es_VE.lex", "welcome::es_VE\n");
    PUT("locales/pt/main.lex", "welcome::pt (main)\n");
    PUT("locales/pt/custom.lex", "welcome::pt (custom)\n");
    PUT("locales/de.lex", "welcome::de (file)\n");
    PUT("locales/de/main.lex", "welcome::de (dir)\n");
    PUT("locales/fr_CA/main.lex", "welcome::fr_CA (dir)\n");

    PUT("greet/en.lex", "welcome::Welcome %s\n");
    PUT("greet/es.lex", "welcome::Bienvenida %s\n");
    PUT("only_pt/pt.lex", "welcome::pt\n");
    PUT("only_es/es.lex", "welcome::es\n");
    PUT("evict/a.lex", "k1::from a\nk2::also a\n");
    PUT("evict/b.lex", "k2::from b\n");
    PUT("evict/en.lex", "k2::en\n");
}

static void test_basics_and_fallback(void)
{
    Lexis *lex = open_lex("fx", "ts");
    char *out = NULL;
    char **keys;
    size_t n;
    LexInfo info;

    expect_fail("T-401", lex, "nonexistent_key", NULL, 0, LEX_ERR_KEY_NOT_FOUND);

    CHECK("T-402", lexis_get_or_default(lex, "nonexistent_key", "fallback",
                                        &out, NULL, 0) == LEX_OK
                   && same(out, "fallback"));
    free(out);
    CHECK("T-403", lexis_get_or_default(lex, "nonexistent_key", "Hello %s",
                                        &out, ARG1(lex_str("Alice"))) == LEX_OK
                   && same(out, "Hello Alice"));
    free(out);
    /* an existing key ignores the default */
    CHECK("T-402", lexis_get_or_default(lex, "simple", "x", &out, NULL, 0)
                   == LEX_OK && same(out, "Hello World"));
    free(out);

    /* has / keys / len / info / clear */
    CHECK("API-has", lexis_has(lex, "simple") && !lexis_has(lex, "nope"));
    keys = lexis_keys(lex, &n);
    CHECK("API-keys", keys != NULL && n == lexis_len(lex) && n > 0
                      && same(keys[0], "simple"));
    lexis_keys_free(keys, n);
    lexis_info(lex, &info);
    CHECK("API-info", same(info.name, "main") && info.keys == lexis_len(lex)
                      && info.filepath[0] == '/');
    {
        char *a = NULL, *b = NULL;

        lexis_get(lex, "simple", &a, NULL, 0);
        lexis_get(lex, "simple", &b, NULL, 0);
        lexis_info(lex, &info);
        CHECK("API-cache", info.cached_keys == 1 && same(a, b));
        free(a);
        free(b);
        lexis_clear(lex);
        lexis_info(lex, &info);
        CHECK("API-clear", info.cached_keys == 0 && lexis_has(lex, "simple"));
        expect_get("API-clear", lex, "simple", NULL, 0, "Hello World");
    }
    lexis_free(lex);

    /* T-404, T-405, T-407 */
    lex = open_lex("locales", "fr");
    expect_welcome("T-404", lex, "en");
    lexis_free(lex);

    lex = lexis_new();
    CHECK("T-405", lexis_load(lex, dir_of("only_pt"), "fr", "pt", NULL)
                   == LEX_OK);
    lexis_info(lex, &info);
    CHECK("T-405", same(info.fallback_locale, "pt") && same(info.locale, "pt"));
    expect_welcome("T-405", lex, "pt");
    lexis_free(lex);

    lex = lexis_new();
    CHECK("T-413", lexis_load(lex, "nonexistent/path", "en", NULL, NULL)
                   == LEX_ERR_FILE_NOT_FOUND);
    lexis_free(lex);
}

static void test_reload(void)
{
    Lexis *lex = open_lex("greet", "es");
    LexInfo info;

    expect_get("T-406", lex, "welcome", ARG1(lex_str("Alice")),
               "Bienvenida Alice");
    CHECK("T-406", lexis_reload(lex, "en", NULL, NULL) == LEX_OK);
    expect_get("T-406", lex, "welcome", ARG1(lex_str("Alice")),
               "Welcome Alice");

    CHECK("T-407", lexis_reload(lex, NULL, "es", NULL) == LEX_OK);
    lexis_info(lex, &info);
    CHECK("T-407", same(info.fallback_locale, "es") && same(info.locale, "en"));

    CHECK("T-408", lexis_reload(lex, "nonexistent_locale_xyz", NULL, NULL)
                   == LEX_ERR_FILE_NOT_FOUND);
    expect_get("T-408", lex, "welcome", ARG1(lex_str("Bob")), "Welcome Bob");
    lexis_free(lex);

    /* T-415: no stale entries after a reload */
    lex = open_lex("evict", "a");
    CHECK("T-415", lexis_has(lex, "k1"));
    CHECK("T-415", lexis_reload(lex, "b", NULL, NULL) == LEX_OK);
    expect_fail("T-415", lex, "k1", NULL, 0, LEX_ERR_KEY_NOT_FOUND);
    lexis_free(lex);

    /* T-416: a failed reload leaves everything intact */
    lex = open_lex("fx", "ts");
    expect_get("T-416", lex, "simple", NULL, 0, "Hello World");
    lexis_info(lex, &info);
    {
        size_t keys = info.keys, cached = info.cached_keys;

        CHECK("T-416", lexis_reload(lex, "dk", NULL, NULL) == LEX_ERR_PARSE);
        lexis_info(lex, &info);
        CHECK("T-416", info.keys == keys && info.cached_keys == cached
                       && same(info.locale, "ts"));
        expect_get("T-416", lex, "simple", NULL, 0, "Hello World");
    }
    lexis_free(lex);
}

static void test_errors(void)
{
    Lexis *lex = lexis_new();
    LexStatus status;

    CHECK("T-410", lexis_load(lex, dir_of("fx"), "dk", NULL, NULL)
                   == LEX_ERR_PARSE);
    CHECK("T-411", lexis_load(lex, dir_of("fx"), "ml", NULL, NULL)
                   == LEX_ERR_PARSE);
    CHECK("T-412", lexis_load(lex, dir_of("fx"), "ek", NULL, NULL)
                   == LEX_ERR_PARSE);
    CHECK("T-419", lexis_load(lex, dir_of("fx"), "iv", NULL, NULL)
                   == LEX_ERR_PARSE);
    CHECK("T-419", lexis_error(lex)[0] != '\0');

    status = lexis_load(lex, dir_of("fx"), "em", NULL, NULL);
    CHECK("T-422", status == LEX_OK && lexis_len(lex) == 0);
    status = lexis_load(lex, dir_of("fx"), "cm", NULL, NULL);
    CHECK("T-422", status == LEX_OK && lexis_len(lex) == 0);
    {
        size_t n = 1;
        char **keys = lexis_keys(lex, &n);

        CHECK("T-422", keys == NULL && n == 0);
    }
    lexis_free(lex);

    /* T-423, T-424: invalid locale codes */
    {
        static const char *const bad[] = {
            "../secret", "es/..", "es\\x", "es.x", "", "es_VE_X", "es VE",
            "-es", "es-", "_", "es__VE", "es\n"
        };

        lex = lexis_new();
        for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
            char id[16];

            snprintf(id, sizeof id, "T-424.%zu", i);
            report(id, lexis_load(lex, dir_of("locales"), bad[i], NULL, NULL)
                       == LEX_ERR_FILE_NOT_FOUND, bad[i]);
        }
        CHECK("T-423", lexis_load(lex, dir_of("locales"), "../secret", NULL,
                                  NULL) == LEX_ERR_FILE_NOT_FOUND);
        /* T-425: invalid fallback and name, even though es.lex exists */
        CHECK("T-425", lexis_load(lex, dir_of("locales"), "es", "../x", NULL)
                       == LEX_ERR_FILE_NOT_FOUND);
        CHECK("T-425", lexis_load(lex, dir_of("locales"), "es", NULL, "../main")
                       == LEX_ERR_FILE_NOT_FOUND);
        CHECK("T-425", lexis_load(lex, dir_of("locales"), "es", NULL, "")
                       == LEX_ERR_FILE_NOT_FOUND);
        CHECK("T-425", lexis_load(lex, dir_of("locales"), "es", NULL, "a/b")
                       == LEX_ERR_FILE_NOT_FOUND);
        CHECK("API-null", lexis_load(lex, NULL, "es", NULL, NULL)
                          == LEX_ERR_FILE_NOT_FOUND);
        lexis_free(lex);
    }
}

static void test_locales(void)
{
    Lexis *lex;
    LexInfo info;
    static const char *const regional[] = { "es-VE", "es_ve", "ES_VE" };

    /* T-417 is checked in test_parsing; T-418 */
    {
        static const char *const codes[] = { "es-ES", "es_ES", "ES" };

        for (size_t i = 0; i < 3; i++) {
            lex = open_lex("only_es", codes[i]);
            lexis_info(lex, &info);
            CHECK("T-418", same(info.locale, "es")
                           && strstr(info.filepath, "es.lex") != NULL);
            lexis_free(lex);
        }
    }
    for (size_t i = 0; i < 3; i++) {                       /* T-426 */
        lex = open_lex("locales", regional[i]);
        expect_welcome("T-426", lex, "es_VE");
        expect_locale("T-426", lex, "es_VE");
        lexis_free(lex);
    }
    lex = open_lex("locales", "es_VE");                    /* T-427 */
    expect_welcome("T-427", lex, "es_VE");
    expect_locale("T-427", lex, "es_VE");
    lexis_free(lex);

    lex = open_lex("locales", "es_AR");                    /* T-428 */
    expect_welcome("T-428", lex, "es");
    expect_locale("T-428", lex, "es");
    lexis_free(lex);

    lex = open_lex("locales", "pt");                       /* T-429 */
    expect_welcome("T-429", lex, "pt (main)");
    lexis_free(lex);

    lex = lexis_new();                                     /* T-430 */
    CHECK("T-430", lexis_load(lex, dir_of("locales"), "pt", NULL, "custom")
                   == LEX_OK);
    expect_welcome("T-430", lex, "pt (custom)");
    lexis_info(lex, &info);
    CHECK("T-430", same(info.name, "custom"));
    lexis_free(lex);

    lex = open_lex("locales", "de");                       /* T-431 */
    expect_welcome("T-431", lex, "de (file)");
    lexis_free(lex);

    lex = open_lex("locales", "fr_CA");                    /* T-432 */
    expect_welcome("T-432", lex, "fr_CA (dir)");
    lexis_free(lex);

    lex = lexis_new();                                     /* T-433 */
    CHECK("T-433", lexis_load(lex, dir_of("locales"), "ja", "es_VE", NULL)
                   == LEX_OK);
    expect_welcome("T-433", lex, "es_VE");
    expect_locale("T-433", lex, "es_VE");
    lexis_free(lex);

    lex = open_lex("locales", "ja");                       /* T-434 */
    expect_welcome("T-434", lex, "en");
    expect_locale("T-434", lex, "en");
    lexis_free(lex);

    lex = lexis_new();                                     /* T-435 */
    CHECK("T-435", lexis_load(lex, dir_of("locales"), "pt", NULL, "custom")
                   == LEX_OK);
    CHECK("T-435", lexis_reload(lex, "pt", NULL, NULL) == LEX_OK);
    expect_welcome("T-435", lex, "pt (custom)");
    CHECK("T-435", lexis_reload(lex, "../x", NULL, NULL)
                   == LEX_ERR_FILE_NOT_FOUND);
    expect_welcome("T-435", lex, "pt (custom)");
    lexis_info(lex, &info);
    CHECK("T-435", same(info.name, "custom"));
    lexis_free(lex);

    lex = open_lex("locales", "es_VE");                    /* T-436 */
    CHECK("T-436", lexis_reload(lex, NULL, "en", NULL) == LEX_OK);
    expect_welcome("T-436", lex, "es_VE");
    expect_locale("T-436", lex, "es_VE");
    lexis_free(lex);
}

static void test_detect_locale(void)
{
    static const struct { const char *lang, *locale, *welcome; } rows[] = {
        {"es_VE.UTF-8",     "es_VE", "es_VE"},
        {"es_VE@euro",      "es_VE", "es_VE"},
        {"C.UTF-8",         "en",    "en"},
        {"POSIX",           "en",    "en"},
        {"",                "en",    "en"},
        {"zh_Hans_CN.UTF-8", "en",   "en"},
        {"es-ve",           "es_VE", "es_VE"},
        {"es.UTF-8",        "es",    "es"},
        {"  es_VE  ",       "es_VE", "es_VE"},
        {"../x",            "en",    "en"},
    };
    char *saved = getenv("LANG") ? strdup(getenv("LANG")) : NULL;
    Lexis *lex;

    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        char id[24];

        setenv("LANG", rows[i].lang, 1);
        lex = open_lex("locales", NULL);
        snprintf(id, sizeof id, "T-437.%zu", i);
        expect_locale(id, lex, rows[i].locale);
        expect_welcome(id, lex, rows[i].welcome);
        lexis_free(lex);
    }
    unsetenv("LANG");
    lex = open_lex("locales", NULL);
    expect_locale("T-437.unset", lex, "en");
    lexis_free(lex);
    if (saved != NULL) {
        setenv("LANG", saved, 1);
        free(saved);
    }
}

static void test_isolation(void)
{
    Lexis *one = open_lex("greet", "en");
    Lexis *two = open_lex("greet", "es");
    LexInfo info;

    expect_get("T-421", one, "welcome", ARG1(lex_str("A")), "Welcome A");
    expect_get("T-421", two, "welcome", ARG1(lex_str("A")), "Bienvenida A");
    lexis_clear(one);
    lexis_info(one, &info);
    CHECK("T-421", info.cached_keys == 0);
    lexis_info(two, &info);
    CHECK("T-421", info.cached_keys == 1);
    CHECK("T-421", lexis_reload(one, "es", NULL, NULL) == LEX_OK);
    expect_get("T-421", two, "welcome", ARG1(lex_str("B")), "Bienvenida B");
    lexis_free(one);
    lexis_free(two);
}

int main(void)
{
    char cmd[128];

    snprintf(g_root, sizeof g_root, "/tmp/lexis_test_XXXXXX");
    if (mkdtemp(g_root) == NULL) {
        perror("mkdtemp");
        return 2;
    }
    write_main_fixture();
    write_locale_fixtures();

    test_parsing();
    test_placeholders();
    test_basics_and_fallback();
    test_reload();
    test_errors();
    test_locales();
    test_detect_locale();
    test_isolation();

    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_root);
    if (system(cmd) != 0) {
        fprintf(stderr, "could not remove %s\n", g_root);
    }
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}