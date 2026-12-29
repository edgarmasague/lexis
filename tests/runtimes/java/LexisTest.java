// LexisTest.java - Test suite for the LEXIS Java runtime (no dependencies)
// Based on TESTS.md. Run from the repository root.

import java.io.IOException;
import java.io.UncheckedIOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Objects;

import lexis.Lexis;
import lexis.Lexis.LexFileNotFoundError;
import lexis.Lexis.LexFormatError;
import lexis.Lexis.LexKeyNotFoundError;
import lexis.Lexis.LexParseError;

public class LexisTest {

    private static final String FIXTURES = "tests/fixtures";
    private static final String LOCALES = FIXTURES + "/locales";

    private static int passed;
    private static int failed;
    private static Path work;
    private static Lexis lex;

    private static final class Counting extends Lexis {
        int calls;

        Counting(String dir) { super(dir, "ts"); }

        @Override
        protected String unescape(String value) {
            calls++;
            return super.unescape(value);
        }
    }

    private static void check(String id, Object actual, Object expected) {
        if (Objects.equals(actual, expected)) {
            passed++;
        } else {
            failed++;
            System.out.println("FAIL " + id + ": expected <" + expected + "> got <" + actual + ">");
        }
    }

    private static void raises(
            String id, Class<? extends RuntimeException> type, Runnable action) {
        Object actual = "no error";
        try {
            action.run();
        } catch (RuntimeException error) {
            actual = error.getClass();
        }
        check(id, actual, type);
    }

    private static void fmt(String id, String key, String expected, Object[] args) {
        try {
            check(id, lex.get(key, args), expected);
        } catch (RuntimeException error) {
            check(id, error.toString(), expected);
        }
    }

    private static void badFormat(String id, String key, Object[] args) {
        raises(id, LexFormatError.class, () -> lex.get(key, args));
    }

    private static void write(String dir, String name, String content)
            throws IOException {
        Path path = work.resolve(dir);
        Files.createDirectories(path);
        Files.writeString(path.resolve(name + ".lex"), content,
                StandardCharsets.UTF_8);
    }

    private static void setUp() throws IOException {
        work = Files.createTempDirectory("lexis");
        try (var files = Files.list(Path.of(FIXTURES))) {
            for (Path file : files.filter(Files::isRegularFile).toList()) {
                Files.copy(file, work.resolve(file.getFileName()));
            }
        }
        // Names with "_" are not plain locale codes: copy under an alias
        String[][] aliases = {
            {"crlf", "cr"}, {"crlf_trailing", "ct"}, {"cr_inside", "ci"},
            {"duplicate_key", "dk"}, {"malformed_line", "ml"},
            {"empty_key", "ek"}, {"empty", "em"}, {"invalid_utf8", "iv"},
            {"reserved_keys", "rk"}, {"test", "ts"},
        };
        for (String[] alias : aliases) {
            Files.copy(work.resolve(alias[0] + ".lex"),
                    work.resolve(alias[1] + ".lex"));
        }
    }

    private static Lexis open(String locale) {
        return new Lexis(work.toString(), locale);
    }

    private static void parsingAndEscapes() throws IOException {
        String[][] values = {
            {"T-001", "simple", "Hello World"},
            {"T-002", "empty_value", ""},
            {"T-003", "key_trimmed", "Value with spaces around key"},
            {"T-004", "UPPERCASE_KEY", "uppercase key test"},
            {"T-005", "mixed_Case_Key", "mixed case key test"},
            {"T-006", "value_with_hash", "#this value starts with hash"},
            {"T-007", "value_with_separator", "value :: contains :: separators"},
            {"T-008", "value_leading_spaces", "leading spaces are trimmed"},
            {"T-009", "value_trailing_spaces", "trailing spaces are preserved   "},
            {"T-010", "value_unicode", "Hello \ud83d\udc4b World"},
            {"T-011", "value_utf8", "Héllo Wörld — ñoño"},
            {"T-014", "key_space", "value_space"},
            {"T-016", "emoji_sequence", "Family: \ud83d\udc68\u200d\ud83d\udc69"
                    + "\u200d\ud83d\udc67\u200d\ud83d\udc66"},
            {"T-017", "huge_spaces", "correct string" + " ".repeat(10000)},
            {"T-023", "colon_run", ":tail"},
            {"T-024", "url:home", "Home page"},
            {"T-101", "escape_newline", "Line 1\nLine 2"},
            {"T-102", "escape_tab", "Col1\tCol2"},
            {"T-103", "escape_backslash", "C:\\Program Files\\Lexis"},
            {"T-104", "escape_quote", "She said \"hello\""},
            {"T-105", "escape_carriage_return", "before\rafter"},
            {"T-106", "escape_backspace", "before\bafter"},
            {"T-107", "escape_vertical_tab", "before\u000Bafter"},
            {"T-108", "escape_unknown", "unknown \\q escape passes through"},
            {"T-109", "escape_trailing_backslash",
                    "trailing backslash is literal\\"},
            {"T-111", "escape_null", "before\\0after"},
            {"T-112", "escape_escaped_n", "literal \\n character"},
            {"T-303", "triple_colon", "key:::value with triple colon"},
        };
        for (String[] row : values) {
            check(row[0], lex.get(row[1]), row[2]);
        }
        check("T-110", lex.get("escape_combined", "Alice", 99),
                "Name:\tAlice\nScore:\t99");
        check("T-113", lex.get("passthrough_arg", "a\\nb"), "Hello a\\nb");
        check("T-114", lex.get("escape_then_percent", "x"), "\\x");

        check("T-012", open("cr").get("crlf_entry"),
                "value without trailing carriage return");
        write("t13", "en", "  # indented comment\nk::v\n");
        check("T-013", new Lexis(work + "/t13", "en").keys(), List.of("k"));
        write("t15", "en", "   \n\t\nk::v\n");
        check("T-015", new Lexis(work + "/t15", "en").keys(), List.of("k"));
        var bom = new Lexis(FIXTURES, "bom");
        check("T-018", bom.get("first_key"), "first_value");
        check("T-019", bom.get("last_key"), "last_value");
        check("T-020", bom.get("mid_bom"), "prefix_\uFEFF_suffix");
        check("T-021", lex.has("comment"), false);
        check("T-022", lex.has("hidden") || lex.has("#hidden"), false);
        check("T-025", open("ct").get("crlf_trailing"), "value  ");
        check("T-026", open("ci").get("cr_inside"), "a\rb");
    }

    private static void conformance() throws IOException {
        raises("T-401", LexKeyNotFoundError.class, () -> lex.get("nope"));
        check("T-402", lex.getOrDefault("nope", "fallback"), "fallback");
        check("T-403", lex.getOrDefault("nope", "Hello %s", "Alice"),
                "Hello Alice");
        var a = new Lexis(FIXTURES, "fr");
        check("T-404", a.info().locale() + "|" + a.get("welcome", "Alice"),
                "en|Welcome Alice");
        var b = new Lexis(FIXTURES, "fr", "pt");
        check("T-405", b.info().locale() + "|" + b.get("welcome", "Alice"),
                "pt|Bem-vindo Alice");
        var c = new Lexis(FIXTURES, "es");
        check("T-406a", c.get("welcome", "Alice"), "Bienvenido Alice");
        c.reload("en");
        check("T-406b", c.get("welcome", "Alice"), "Welcome Alice");
        var d = new Lexis(FIXTURES, "fr", "en");
        d.reload("fr", "es");
        check("T-407", d.info().locale() + d.info().fallbackLocale(), "eses");
        write("t8", "es", "welcome::Hola");
        var e = new Lexis(work + "/t8", "es");
        var before = e.info();
        raises("T-408a", LexFileNotFoundError.class, () -> e.reload("xyz"));
        check("T-408b", e.info(), before);
        raises("T-410", LexParseError.class, () -> open("dk"));
        raises("T-411", LexParseError.class, () -> open("ml"));
        raises("T-412", LexParseError.class, () -> open("ek"));
        Files.createDirectories(work.resolve("none"));
        raises("T-413", LexFileNotFoundError.class,
                () -> new Lexis(work + "/none", "en", "zz"));
        var counting = new Counting(work.toString());
        counting.get("escape_newline");
        counting.get("escape_newline");
        check("T-414", counting.calls, 1);
        write("t15b", "aa", "k1::A\n");
        write("t15b", "bb", "k2::B\n");
        var f = new Lexis(work + "/t15b", "aa");
        f.get("k1");
        f.reload("bb");
        raises("T-415a", LexKeyNotFoundError.class, () -> f.get("k1"));
        check("T-415b", f.get("k2"), "B");
        Files.copy(work.resolve("ml.lex"), work.resolve("xx.lex"));
        var g = open("en");
        var keys = g.keys();
        raises("T-416a", LexParseError.class, () -> g.reload("xx"));
        check("T-416b", g.keys(), keys);
        check("T-417", lex.get("KEY") + lex.get("key"), "value1value2");
        for (String raw : new String[] {"es-ES", "es_ES", "ES"}) {
            check("T-418 " + raw, new Lexis(FIXTURES, raw).info().locale(), "es");
        }
        raises("T-419", LexParseError.class, () -> open("iv"));
        var rk = open("rk");
        for (String key : new String[] {
                "toString", "valueOf", "__proto__", "constructor"}) {
            check("T-420 " + key, rk.get(key), "mapped " + key + " value");
        }
        var one = new Lexis(FIXTURES, "en");
        var two = new Lexis(FIXTURES, "es");
        check("T-421a", one.get("welcome", "A"), "Welcome A");
        check("T-421b", two.get("welcome", "A"), "Bienvenido A");
        two.reload("en");
        check("T-421c", one.info().cachedKeys(), 1);
        one.reload("es");
        check("T-421d", two.get("welcome", "A"), "Welcome A");
        check("T-422a", open("em").len(), 0);
        write("t22", "en", "# only\n\n  # comments\n");
        check("T-422b", new Lexis(work + "/t22", "en").len(), 0);
    }

    private static void locales() {
        for (String bad : new String[] {
                "../secret", "es/..", "es\\x", "es.x", "", "es_VE_X", "es VE"}) {
            raises("T-423 " + bad, LexFileNotFoundError.class,
                    () -> new Lexis(FIXTURES, bad));
        }
        raises("T-425a", LexFileNotFoundError.class,
                () -> new Lexis(LOCALES, "es", "../x"));
        for (String bad : new String[] {"../main", "", "a/b"}) {
            raises("T-425 " + bad, LexFileNotFoundError.class,
                    () -> new Lexis(LOCALES, "es", null, bad));
        }
        String[][] rows = {
            {"T-426a", "es-VE", "es_VE", "es_VE"},
            {"T-426b", "es_ve", "es_VE", "es_VE"},
            {"T-427", "es_VE", "es_VE", "es_VE"},
            {"T-428", "es_AR", "es", "es"},
            {"T-429", "pt", "pt (main)", "pt"},
            {"T-431", "de", "de (file)", "de"},
            {"T-432", "fr_CA", "fr_CA (dir)", "fr_CA"},
            {"T-434", "ja", "en", "en"},
        };
        for (String[] row : rows) {
            var l = new Lexis(LOCALES, row[1]);
            check(row[0], l.get("welcome") + "|" + l.info().locale(),
                    row[2] + "|" + row[3]);
        }
        var custom = new Lexis(LOCALES, "pt", null, "custom");
        check("T-430", custom.get("welcome"), "pt (custom)");
        check("T-433", new Lexis(LOCALES, "ja", "es_VE").info().locale(), "es_VE");
        custom.reload("pt");
        raises("T-435a", LexFileNotFoundError.class, () -> custom.reload("../x"));
        check("T-435b", custom.get("welcome") + custom.info().name(),
                "pt (custom)custom");
        var ve = new Lexis(LOCALES, "es_VE");
        ve.reload(null, "en");
        check("T-436", ve.info().locale(), "es_VE");
    }

    // LANG cannot be changed inside a JVM, so each case runs in a child
    private static void detection() throws IOException, InterruptedException {
        String[][] rows = {
            {"es_VE.UTF-8", "es_VE"}, {"es_VE@euro", "es_VE"},
            {"C.UTF-8", "en"}, {"POSIX", "en"}, {"", "en"},
            {"zh_Hans_CN.UTF-8", "en"},
        };
        for (String[] row : rows) {
            var builder = new ProcessBuilder(
                    System.getProperty("java.home") + "/bin/java",
                    "-cp", System.getProperty("java.class.path"),
                    "LexisTest", "detect").redirectErrorStream(true);
            builder.environment().put("LANG", row[0]);
            var child = builder.start();
            String out = new String(child.getInputStream().readAllBytes(),
                    StandardCharsets.UTF_8);
            child.waitFor();
            check("T-437 " + row[0], out, row[1]);
        }
    }

    private static void placeholders() {
        fmt("T-201", "placeholder_string", "Hello Alice",
                new Object[] {"Alice"});
        fmt("T-202", "placeholder_integer", "You have 3 messages",
                new Object[] {3L});
        fmt("T-203", "placeholder_float", "Rating: 3.75",
                new Object[] {3.75});
        fmt("T-204", "placeholder_hex", "Hex value: ff",
                new Object[] {255L});
        fmt("T-205", "placeholder_octal", "Octal value: 10",
                new Object[] {8L});
        fmt("T-206", "placeholder_char", "Char: A",
                new Object[] {65L});
        fmt("T-207", "placeholder_percent", "100% completed",
                new Object[] {});
        fmt("T-208", "placeholder_multiple", "User Alice has 10 points and rating 4.50",
                new Object[] {"Alice", 10L, 4.5});
        fmt("T-211", "pad_neg_int", "-0042",
                new Object[] {-42L});
        fmt("T-212", "float_prec", "00003.14",
                new Object[] {3.14159});
        fmt("T-213", "neg_hex", "-2a",
                new Object[] {-42L});
        fmt("T-215", "invalid_specifier", "Value: %q",
                new Object[] {"test"});
        fmt("T-217", "placeholder_float", "Rating: 1000000000000000000",
                new Object[] {1e+18});
        fmt("T-218", "placeholder_integer", "You have 9223372036854775807 messages",
                new Object[] {9223372036854775807L});
        fmt("T-219", "adjacent_percent", "%%s Alice",
                new Object[] {"Alice"});
        fmt("T-220", "one_placeholder", "Hello Alice",
                new Object[] {"Alice", "extra_arg"});
        fmt("T-221", "float_default_prec", "3.1",
                new Object[] {3.1});
        fmt("T-222", "float_zero_prec", "3",
                new Object[] {2.5});
        fmt("T-223a", "string_width_right", "   Hi",
                new Object[] {"Hi"});
        fmt("T-223b", "string_width_left", "Hi   ",
                new Object[] {"Hi"});
        fmt("T-224", "string_zero_pad", "   Hi",
                new Object[] {"Hi"});
        fmt("T-225", "pos_test", "Hello Alice, code 10",
                new Object[] {"Alice", 10L});
        fmt("T-226", "placeholder_string", "Hello %s%d",
                new Object[] {"%s%d"});
        fmt("T-227", "trailing_percent", "Value ends with %",
                new Object[] {});
        fmt("T-229", "placeholder_char", "Char: €",
                new Object[] {8364L});
        fmt("T-230", "i_spec", "Count: 42",
                new Object[] {42L});
        fmt("T-231", "unknown_specs", "%u %X %e %g %b %n %p",
                new Object[] {"x"});
        fmt("T-232", "positional_attempt_2", "Hello %1$s",
                new Object[] {"Alice"});
        fmt("T-233", "width_codepoint", "    ñ",
                new Object[] {"ñ"});
        fmt("T-234", "numeric_string", "42",
                new Object[] {"42"});
        fmt("T-236", "float_zero_prec", "-3",
                new Object[] {-2.5});
        fmt("T-237", "float_two_prec", "1.00",
                new Object[] {1.005});
        fmt("T-240", "placeholder_integer", "You have 3 messages",
                new Object[] {3.0});
        fmt("T-242", "lit_flags", "%+d|% d|%#x",
                new Object[] {5L, 5L, 255L});
        fmt("T-243", "lit_length", "%ld|%lld|%hd|%zu",
                new Object[] {5L});
        fmt("T-244", "lit_star", "%*d|%.*f",
                new Object[] {5L, 2L, 3.14});
        fmt("T-245", "lit_prec_s", "%.3s|%.2d",
                new Object[] {"abcdef", 5L});
        fmt("T-246", "lit_prec_empty", "%.f",
                new Object[] {3.5});
        fmt("T-247", "lit_flag_order", "%0-5d",
                new Object[] {5L});
        fmt("T-248", "lit_percent_space", "50% discount",
                new Object[] {});
        fmt("T-249a", "lit_cut_off_width", "Width cut off %5",
                new Object[] {});
        fmt("T-249b", "lit_cut_off_flags", "Flags cut off %-0",
                new Object[] {});
        fmt("T-250", "lit_then_real", "%qx",
                new Object[] {"x"});
        fmt("T-251", "width_max", " ".repeat(1023) + "1",
                new Object[] {1L});
        fmt("T-252", "width_over", "%1025d",
                new Object[] {1L});
        fmt("T-253", "width_overflow", "%99999999999999999999d",
                new Object[] {1L});
        fmt("T-254", "prec_max", "0.100000000000000",
                new Object[] {0.1});
        fmt("T-255a", "prec_over", "%.16f",
                new Object[] {0.1});
        fmt("T-255b", "prec_overflow", "%.99999999999999999999f",
                new Object[] {1L});
        fmt("T-256", "pad_left_zero", "42   |",
                new Object[] {42L});
        fmt("T-257", "pad_char_zero", "  A|",
                new Object[] {65L});
        fmt("T-258", "pad_neg_float", "-0003.14",
                new Object[] {-3.14159});
        fmt("T-259", "pad_neg_hex", "-002a",
                new Object[] {-42L});
        fmt("T-260", "pad_left_float", "3.14    |",
                new Object[] {3.14159});
        fmt("T-261", "pad_no_truncate", "12345",
                new Object[] {12345L});
        fmt("T-262", "width_emoji", "    \ud83d\udc4b|",
                new Object[] {"\ud83d\udc4b"});
        fmt("T-263", "width_combining", "   e\u0301|",
                new Object[] {"e\u0301"});
        fmt("T-264a", "s_int", "-42",
                new Object[] {-42L});
        fmt("T-264b", "s_int_min", "-9223372036854775808",
                new Object[] {Long.MIN_VALUE});
        fmt("T-265a", "s_float", "3.14",
                new Object[] {3.14});
        fmt("T-265b", "s_float_int", "3",
                new Object[] {3.0});
        fmt("T-265c", "s_float_tiny", "0",
                new Object[] {4e-07});
        fmt("T-270", "d_int_min", "-9223372036854775808",
                new Object[] {Long.MIN_VALUE});
        fmt("T-273a", "hex_zero", "0",
                new Object[] {0L});
        fmt("T-273b", "hex_int_min", "-8000000000000000",
                new Object[] {Long.MIN_VALUE});
        fmt("T-273c", "oct_neg", "-10",
                new Object[] {-8L});
        fmt("T-276a", "char_astral", "\ud83d\udc4b",
                new Object[] {128075L});
        fmt("T-276b", "char_max", "\udbff\udfff",
                new Object[] {1114111L});
        fmt("T-276c", "char_numstr", "A",
                new Object[] {"65"});
        fmt("T-278a", "f_def_int_valued", "3",
                new Object[] {3.0});
        fmt("T-278b", "f_def_hundred", "100",
                new Object[] {100.0});
        fmt("T-278c", "f_def_sum", "0.3",
                new Object[] {0.30000000000000004});
        fmt("T-278d", "f_def_third", "0.333333",
                new Object[] {0.3333333333333333});
        fmt("T-278e", "f_def_round", "1.234568",
                new Object[] {1.23456789});
        fmt("T-278f", "f_def_big", "1234567.891",
                new Object[] {1234567.891});
        fmt("T-278g", "f_def_intarg", "3",
                new Object[] {3L});
        fmt("T-279a", "f_def_tiny", "0",
                new Object[] {4e-07});
        fmt("T-279b", "f_def_tiny_neg", "0",
                new Object[] {-4e-07});
        fmt("T-279c", "f_def_negzero", "0",
                new Object[] {-0.0});
        fmt("T-279d", "f_def_edge", "0.000001",
                new Object[] {1e-06});
        fmt("T-280a", "f_prec_small", "0.0000004",
                new Object[] {4e-07});
        fmt("T-280b", "f_prec_pad", "3.00",
                new Object[] {3.0});
        fmt("T-280c", "f_prec_intarg", "1.00",
                new Object[] {1L});
        fmt("T-280d", "f_prec_one", "3.10",
                new Object[] {3.1});
        fmt("T-281a", "f_tie_half", "1",
                new Object[] {0.5});
        fmt("T-281b", "f_tie_onehalf", "2",
                new Object[] {1.5});
        fmt("T-282", "f_neg_tiny", "0.00",
                new Object[] {-0.001});
        fmt("T-283", "f_str", "3.14",
                new Object[] {"3.14"});
        fmt("T-284", "f_big_prec", "9000000000000000000.00",
                new Object[] {9e+18});
        fmt("T-286", "pct_pct_s", "%s",
                new Object[] {});
        badFormat("T-209", "bool_spec", new Object[] {true, false});
        badFormat("T-210", "null_spec", new Object[] {null});
        badFormat("T-214", "two_placeholders", new Object[] {"only_one_arg"});
        badFormat("T-216a", "placeholder_float", new Object[] {Double.NaN});
        badFormat("T-216b", "placeholder_float", new Object[] {Double.POSITIVE_INFINITY});
        badFormat("T-228", "placeholder_integer", new Object[] {"abc"});
        badFormat("T-235", "placeholder_float", new Object[] {Double.NEGATIVE_INFINITY});
        badFormat("T-238a", "placeholder_float", new Object[] {9.223372036854776e+18});
        badFormat("T-238b", "placeholder_float", new Object[] {1e+19});
        badFormat("T-238c", "placeholder_float", new Object[] {1e+21});
        badFormat("T-239", "placeholder_char", new Object[] {1114112L});
        badFormat("T-241", "placeholder_integer", new Object[] {3.7});
        badFormat("T-266", "s_bool", new Object[] {true});
        badFormat("T-267", "s_null", new Object[] {null});
        badFormat("T-268", "s_bad_utf8", new Object[] {"\udcc3("});
        badFormat("T-269a", "d_str_float", new Object[] {"4.0"});
        badFormat("T-269b", "d_str_plus", new Object[] {"+5"});
        badFormat("T-269c", "d_str_space", new Object[] {" 5"});
        badFormat("T-269d", "d_str_empty", new Object[] {""});
        badFormat("T-271a", "d_float_big", new Object[] {1e+19});
        badFormat("T-271b", "d_str_big", new Object[] {"9223372036854775808"});
        badFormat("T-272a", "d_nan", new Object[] {Double.NaN});
        badFormat("T-272b", "d_inf", new Object[] {Double.POSITIVE_INFINITY});
        badFormat("T-274a", "hex_frac", new Object[] {3.5});
        badFormat("T-274b", "hex_bad_str", new Object[] {"zz"});
        badFormat("T-275a", "char_zero", new Object[] {0L});
        badFormat("T-275b", "char_neg", new Object[] {-1L});
        badFormat("T-275c", "char_surr_lo", new Object[] {55296L});
        badFormat("T-275d", "char_surr_hi", new Object[] {57343L});
        badFormat("T-277", "char_str", new Object[] {"A"});
        badFormat("T-283a", "f_str_exp", new Object[] {"1e5"});
        badFormat("T-283b", "f_str_bad", new Object[] {"abc"});
        badFormat("T-285", "f_bool", new Object[] {true});
    }

    private static void api() {
        var fresh = open("ts");
        fresh.get("simple");
        check("info", fresh.info().cachedKeys(), 1);
        fresh.clear();
        check("clear", fresh.info().cachedKeys(), 0);
        check("len", fresh.len(), fresh.keys().size());
    }

    public static void main(String[] args) throws Exception {
        if (args.length > 0) {
            System.out.print(new Lexis(LOCALES).info().locale());
            return;
        }
        setUp();
        lex = open("ts");
        parsingAndEscapes();
        placeholders();
        conformance();
        locales();
        detection();
        api();
        try (var paths = Files.walk(work)) {
            paths.sorted(java.util.Comparator.reverseOrder()).forEach(path -> path.toFile().delete());
        } catch (UncheckedIOException ignored) {
            // Leftover temporary files do not affect the result
        }
        System.out.println(passed + " passed, " + failed + " failed");
        System.exit(failed == 0 ? 0 : 1);
    }
}
