// Test.cs - Official Test Suite for LEXIS C# Runtime
// Based on TESTS.md (T-001 to T-437). Retired IDs are not tested.
//
// Standalone: no test framework, no external files. Every fixture is written
// to a temporary directory by the suite itself, so the shared tests/fixtures/
// tree is not needed.
//
//   dotnet run --project tests/runtimes/csharp
//
// Not covered: T-414 (optional, white-box) and T-420 (JS/TS only).

#nullable enable

using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;

public static class Program
{
    private static int _pass;
    private static int _fail;
    private static string _root = "";

    // Harness

    private static void Report(string id, bool ok, string what)
    {
        if (ok) { _pass++; return; }
        _fail++;
        Console.WriteLine($"FAIL {id,-8} {what}");
    }

    private static void Put(string rel, string content) => PutBytes(rel, new UTF8Encoding(false).GetBytes(content));

    private static void PutBytes(string rel, byte[] data)
    {
        string path = Path.Combine(_root, rel);
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllBytes(path, data);
    }

    private static string Dir(string sub) => Path.Combine(_root, sub);

    private static Lexis Open(string sub, string? locale) => new Lexis(Dir(sub), locale);

    private static void ExpectGet(string id, Lexis lex, string key, object?[] args, string expected)
    {
        try
        {
            string got = lex.Get(key, args);
            Report(id, got == expected, $"Get(\"{key}\") -> \"{got}\", expected \"{expected}\"");
        }
        catch (Exception error)
        {
            Report(id, false, $"Get(\"{key}\") threw {error.GetType().Name}: {error.Message}");
        }
    }

    private static void ExpectThrows<T>(string id, Action action) where T : Exception
    {
        try
        {
            action();
            Report(id, false, $"expected {typeof(T).Name}, nothing thrown");
        }
        catch (T)
        {
            Report(id, true, "");
        }
        catch (Exception error)
        {
            Report(id, false, $"expected {typeof(T).Name}, got {error.GetType().Name}: {error.Message}");
        }
    }

    private static void ExpectWelcome(string id, Lexis lex, string expected) =>
        ExpectGet(id, lex, "welcome", Array.Empty<object?>(), expected);

    private static void ExpectLocale(string id, Lexis lex, string locale) =>
        Report(id, lex.Info().Locale == locale, $"Info().Locale = {lex.Info().Locale}, expected {locale}");

    private static void Check(string id, bool cond, string what = "condition") => Report(id, cond, what);

    private static object?[] A(params object?[] args) => args;
    private static readonly object?[] None = Array.Empty<object?>();
    private static readonly object?[] NullArg = new object?[] { null };

    // Parsing, escapes and special files

    private static void WriteMainFixture()
    {
        Put("fx/ts.lex",
            "simple::Hello World\n" +
            "empty_value::\n" +
            "key_trimmed ::Value with spaces around key\n" +
            "UPPERCASE_KEY::uppercase key test\n" +
            "mixed_Case_Key::mixed case key test\n" +
            "value_with_hash::#this value starts with hash\n" +
            "value_with_separator::value :: contains :: separators\n" +
            "value_leading_spaces::   leading spaces are trimmed\n" +
            "value_trailing_spaces::trailing spaces are preserved   \n" +
            "value_unicode::Hello \U0001F44B World\n" +
            "value_utf8::H\u00e9llo W\u00f6rld \u2014 \u00f1o\u00f1o\n" +
            "  # indented comment\n" +
            "key_space :: value_space\n" +
            "   \n" +
            "\t\n" +
            "emoji_sequence::Family: \U0001F468\u200D\U0001F469\u200D\U0001F467\u200D\U0001F466\n" +
            "# comment::with separator inside a comment\n" +
            "#hidden::comment that looks like an entry\n" +
            "colon_run:::tail\n" +
            "url:home::Home page\n" +
            "mid_bom::prefix_\uFEFF_suffix\n" +
            "triple_colon::key:::value with triple colon\n" +
            "KEY::value1\n" +
            "key::value2\n" +
            "escape_newline::Line 1\\nLine 2\n" +
            "escape_tab::Col1\\tCol2\n" +
            "escape_backslash::C:\\\\Program Files\\\\Lexis\n" +
            "escape_quote::She said \\\"hello\\\"\n" +
            "escape_carriage_return::before\\rafter\n" +
            "escape_backspace::before\\bafter\n" +
            "escape_vertical_tab::before\\vafter\n" +
            "escape_unknown::unknown \\q escape passes through\n" +
            "escape_trailing_backslash::trailing backslash is literal\\\n" +
            "escape_combined::Name:\\t%s\\nScore:\\t%d\n" +
            "escape_null::before\\0after\n" +
            "escape_escaped_n::literal \\\\n character\n" +
            "passthrough_arg::Hello %s\n" +
            "escape_then_percent::\\\\%s\n");
        // T-017: 10,000 trailing spaces
        Put("fx/hs.lex", "huge_spaces::correct string" + new string(' ', 10000) + "\n");
        Put("fx/cr.lex", "crlf_entry::value without trailing carriage return\r\nnext::x\r\n");
        Put("fx/ct.lex", "crlf_trailing::value  \r\n");
        Put("fx/ci.lex", "cr_inside::a\rb\n");
        PutBytes("fx/bm.lex", new byte[] { 0xEF, 0xBB, 0xBF }.Concat(Encoding.UTF8.GetBytes("first_key::first_value\n")).ToArray());
        Put("fx/nl.lex", "last_key::last_value");
        Put("fx/dk.lex", "hello::First\nhello::Second\n");
        Put("fx/ml.lex", "this line has no separator\n");
        Put("fx/ek.lex", "::value with no key\n");
        PutBytes("fx/iv.lex", new byte[] { (byte)'k', (byte)':', (byte)':', 0xC3, 0x28, (byte)'\n' });
        PutBytes("fx/em.lex", Array.Empty<byte>());
        Put("fx/cm.lex", "# only comments\n\n   \n  # and blanks\n");
    }

    private static void TestParsing()
    {
        var lex = Open("fx", "ts");
        var rows = new (string Id, string Key, string Expected)[]
        {
            ("T-001", "simple", "Hello World"),
            ("T-002", "empty_value", ""),
            ("T-003", "key_trimmed", "Value with spaces around key"),
            ("T-004", "UPPERCASE_KEY", "uppercase key test"),
            ("T-005", "mixed_Case_Key", "mixed case key test"),
            ("T-006", "value_with_hash", "#this value starts with hash"),
            ("T-007", "value_with_separator", "value :: contains :: separators"),
            ("T-008", "value_leading_spaces", "leading spaces are trimmed"),
            ("T-009", "value_trailing_spaces", "trailing spaces are preserved   "),
            ("T-010", "value_unicode", "Hello \U0001F44B World"),
            ("T-011", "value_utf8", "H\u00e9llo W\u00f6rld \u2014 \u00f1o\u00f1o"),
            ("T-014", "key_space", "value_space"),
            ("T-016", "emoji_sequence", "Family: \U0001F468\u200D\U0001F469\u200D\U0001F467\u200D\U0001F466"),
            ("T-020", "mid_bom", "prefix_\uFEFF_suffix"),
            ("T-023", "colon_run", ":tail"),
            ("T-024", "url:home", "Home page"),
            ("T-303", "triple_colon", "key:::value with triple colon"),
            ("T-417a", "KEY", "value1"),
            ("T-417b", "key", "value2"),
            ("T-101", "escape_newline", "Line 1\nLine 2"),
            ("T-102", "escape_tab", "Col1\tCol2"),
            ("T-103", "escape_backslash", "C:\\Program Files\\Lexis"),
            ("T-104", "escape_quote", "She said \"hello\""),
            ("T-105", "escape_carriage_return", "before\rafter"),
            ("T-106", "escape_backspace", "before\bafter"),
            ("T-107", "escape_vertical_tab", "before\vafter"),
            ("T-108", "escape_unknown", "unknown \\q escape passes through"),
            ("T-109", "escape_trailing_backslash", "trailing backslash is literal\\"),
            ("T-111", "escape_null", "before\\0after"),
            ("T-112", "escape_escaped_n", "literal \\n character"),
        };
        foreach (var row in rows) ExpectGet(row.Id, lex, row.Key, None, row.Expected);
        Check("T-021", !lex.Has("comment"));
        Check("T-022", !lex.Has("hidden") && !lex.Has("#hidden"));
        ExpectGet("T-110", lex, "escape_combined", A("Alice", 99), "Name:\tAlice\nScore:\t99");
        ExpectGet("T-113", lex, "passthrough_arg", A("a\\nb"), "Hello a\\nb");
        ExpectGet("T-114", lex, "escape_then_percent", A("x"), "\\x");

        string huge = Open("fx", "hs").Get("huge_spaces");
        Check("T-017", huge.Length == "correct string".Length + 10000 && huge.EndsWith(' '));

        ExpectGet("T-012", Open("fx", "cr"), "crlf_entry", None, "value without trailing carriage return");
        ExpectGet("T-018", Open("fx", "bm"), "first_key", None, "first_value");
        ExpectGet("T-019", Open("fx", "nl"), "last_key", None, "last_value");
        ExpectGet("T-025", Open("fx", "ct"), "crlf_trailing", None, "value  ");
        ExpectGet("T-026", Open("fx", "ci"), "cr_inside", None, "a\rb");
    }

    // ------------------------------------------------------------------
    // Placeholders
    // ------------------------------------------------------------------

    private sealed record Row(string Id, string Tpl, object?[] Args, string? Expected);  // Expected null = LexFormatError

    private static Row R(string id, string tpl, object?[] args, string? expected) => new(id, tpl, args, expected);

    private static readonly Row[] Rows =
    {
        R("T-201", "Hello %s", A("Alice"), "Hello Alice"),
        R("T-202", "You have %d messages", A(3), "You have 3 messages"),
        R("T-203", "Rating: %f", A(3.75), "Rating: 3.75"),
        R("T-204", "Hex value: %x", A(255), "Hex value: ff"),
        R("T-205", "Octal value: %o", A(8), "Octal value: 10"),
        R("T-206", "Char: %c", A(65), "Char: A"),
        R("T-207", "100%% completed", None, "100% completed"),
        R("T-208", "User %s has %d points and rating %.2f", A("Alice", 10, 4.5), "User Alice has 10 points and rating 4.50"),
        R("T-209", "Active: %d, Blocked: %d", A(true, false), null),
        R("T-210", "Value: %s", NullArg, null),
        R("T-211", "%05d", A(-42), "-0042"),
        R("T-212", "%08.2f", A(3.14159), "00003.14"),
        R("T-213", "%x", A(-42), "-2a"),
        R("T-214", "%s %s", A("only_one_arg"), null),
        R("T-215", "Value: %q", A("test"), "Value: %q"),
        R("T-216a", "Rating: %f", A(double.NaN), null),
        R("T-216b", "Rating: %f", A(double.PositiveInfinity), null),
        R("T-217", "Rating: %f", A(1e18), "Rating: 1000000000000000000"),
        R("T-218", "You have %d messages", A(long.MaxValue), "You have 9223372036854775807 messages"),
        R("T-219", "%%%%s %s", A("Alice"), "%%s Alice"),
        R("T-220", "Hello %s", A("Alice", "extra_arg"), "Hello Alice"),
        R("T-221", "%f", A(3.1), "3.1"),
        R("T-222", "%.0f", A(2.5), "3"),
        R("T-223a", "%5s", A("Hi"), "   Hi"),
        R("T-223b", "%-5s", A("Hi"), "Hi   "),
        R("T-224", "%05s", A("Hi"), "   Hi"),
        R("T-225", "Hello %s, code %d", A("Alice", 10), "Hello Alice, code 10"),
        R("T-226", "Hello %s", A("%s%d"), "Hello %s%d"),
        R("T-227", "Value ends with %", None, "Value ends with %"),
        R("T-228", "You have %d messages", A("abc"), null),
        R("T-229", "Char: %c", A(8364), "Char: \u20ac"),
        R("T-230", "Count: %i", A(42), "Count: 42"),
        R("T-231", "%u %X %e %g %b %n %p", A("x"), "%u %X %e %g %b %n %p"),
        R("T-232", "Hello %1$s", A("Alice"), "Hello %1$s"),
        R("T-233", "%5s", A("\u00f1"), "    \u00f1"),
        R("T-234", "%d", A("42"), "42"),
        R("T-235", "Rating: %f", A(double.NegativeInfinity), null),
        R("T-236", "%.0f", A(-2.5), "-3"),
        R("T-237", "%.2f", A(1.005), "1.00"),
        R("T-238a", "Rating: %f", A(9223372036854775808.0), null),
        R("T-238b", "Rating: %f", A(1e19), null),
        R("T-238c", "Rating: %f", A(1e21), null),
        R("T-239", "Char: %c", A(1114112), null),
        R("T-240", "You have %d messages", A(3.0), "You have 3 messages"),
        R("T-241", "You have %d messages", A(3.7), null),
        R("T-242", "%+d|% d|%#x", A(5, 5, 255), "%+d|% d|%#x"),
        R("T-243", "%ld|%lld|%hd|%zu", A(5), "%ld|%lld|%hd|%zu"),
        R("T-244", "%*d|%.*f", A(5, 2, 3.14), "%*d|%.*f"),
        R("T-245", "%.3s|%.2d", A("abcdef", 5), "%.3s|%.2d"),
        R("T-246", "%.f", A(3.5), "%.f"),
        R("T-247", "%0-5d", A(5), "%0-5d"),
        R("T-248", "50% discount", None, "50% discount"),
        R("T-249a", "Width cut off %5", None, "Width cut off %5"),
        R("T-249b", "Flags cut off %-0", None, "Flags cut off %-0"),
        R("T-250", "%q%s", A("x"), "%qx"),
        R("T-252", "%1025d", A(1), "%1025d"),
        R("T-253", "%99999999999999999999d", A(1), "%99999999999999999999d"),
        R("T-254", "%.15f", A(0.1), "0.100000000000000"),
        R("T-255a", "%.16f", A(0.1), "%.16f"),
        R("T-255b", "%.99999999999999999999f", A(1), "%.99999999999999999999f"),
        R("T-256", "%-05d|", A(42), "42   |"),
        R("T-257", "%03c|", A(65), "  A|"),
        R("T-258", "%08.2f", A(-3.14159), "-0003.14"),
        R("T-259", "%05x", A(-42), "-002a"),
        R("T-260", "%-8.2f|", A(3.14159), "3.14    |"),
        R("T-261", "%2d", A(12345), "12345"),
        R("T-262", "%5s|", A("\U0001F44B"), "    \U0001F44B|"),
        R("T-263", "%5s|", A("e\u0301"), "   e\u0301|"),
        R("T-264a", "%s", A(-42), "-42"),
        R("T-264b", "%s", A(long.MinValue), "-9223372036854775808"),
        R("T-265a", "%s", A(3.14), "3.14"),
        R("T-265b", "%s", A(3.0), "3"),
        R("T-265c", "%s", A(0.0000004), "0"),
        R("T-266", "%s", A(true), null),
        R("T-267", "%s", NullArg, null),
        R("T-268", "%s", A("\uD800"), null),   // a lone surrogate is the C# form of invalid UTF-8
        R("T-269a", "%d", A("4.0"), null),
        R("T-269b", "%d", A("+5"), null),
        R("T-269c", "%d", A(" 5"), null),
        R("T-269d", "%d", A(""), null),
        R("T-270", "%d", A(long.MinValue), "-9223372036854775808"),
        R("T-271a", "%d", A(1e19), null),
        R("T-271b", "%d", A("9223372036854775808"), null),
        R("T-272a", "%d", A(double.NaN), null),
        R("T-272b", "%d", A(double.PositiveInfinity), null),
        R("T-273a", "%x", A(0), "0"),
        R("T-273b", "%x", A(long.MinValue), "-8000000000000000"),
        R("T-273c", "%o", A(-8), "-10"),
        R("T-274a", "%x", A(3.5), null),
        R("T-274b", "%x", A("zz"), null),
        R("T-275a", "%c", A(0), null),
        R("T-275b", "%c", A(-1), null),
        R("T-275c", "%c", A(55296), null),
        R("T-275d", "%c", A(57343), null),
        R("T-276a", "%c", A(128075), "\U0001F44B"),
        R("T-276b", "%c", A(1114111), "\U0010FFFF"),
        R("T-276c", "%c", A("65"), "A"),
        R("T-277", "%c", A("A"), null),
        R("T-278a", "%f", A(3.0), "3"),
        R("T-278b", "%f", A(100.0), "100"),
        R("T-278c", "%f", A(0.30000000000000004), "0.3"),
        R("T-278d", "%f", A(0.3333333333333333), "0.333333"),
        R("T-278e", "%f", A(1.23456789), "1.234568"),
        R("T-278f", "%f", A(1234567.891), "1234567.891"),
        R("T-278g", "%f", A(3), "3"),
        R("T-279a", "%f", A(0.0000004), "0"),
        R("T-279b", "%f", A(-0.0000004), "0"),
        R("T-279c", "%f", A(-0.0), "0"),
        R("T-279d", "%f", A(0.000001), "0.000001"),
        R("T-280a", "%.7f", A(0.0000004), "0.0000004"),
        R("T-280b", "%.2f", A(3.0), "3.00"),
        R("T-280c", "%.2f", A(1), "1.00"),
        R("T-280d", "%.2f", A(3.1), "3.10"),
        R("T-281a", "%.0f", A(0.5), "1"),
        R("T-281b", "%.0f", A(1.5), "2"),
        R("T-282", "%.2f", A(-0.001), "0.00"),
        R("T-283a", "%f", A("3.14"), "3.14"),
        R("T-283b", "%f", A("1e5"), null),
        R("T-283c", "%f", A("abc"), null),
        R("T-284", "%.2f", A(9e18), "9000000000000000000.00"),
        R("T-285", "%f", A(true), null),
        R("T-286", "%%s", None, "%s"),
        // extra: exactness of the rounding, not listed in TESTS.md
        R("X-001", "%.15f", A(0.3), "0.300000000000000"),
        R("X-002", "%.1f", A(0.25), "0.3"),
        R("X-003", "%.1f", A(0.35), "0.3"),
        R("X-004", "%.0f", A(0.49999999999999994), "0"),
        R("X-005", "%.2f", A(99.995), "100.00"),
        R("X-006", "%.2f", A(999999.999), "1000000.00"),
        R("X-007", "%f", A(5e-324), "0"),
        R("X-008", "%.15f", A(-123456789.123456789), "-123456789.123456791043282"),
        R("X-009", "%f", A(-9223372036854775807L), "-9223372036854775807"),
        R("X-010", "%f", A(long.MinValue), null),
        R("X-011", "%f", A("-0.0000004"), "0"),
        R("X-012", "%.3f", A("2.0005"), "2.001"),
        R("X-013", "%d", A("-9223372036854775808"), "-9223372036854775808"),
        R("X-014", "%d", A("0000000000000000000000042"), "42"),
        R("X-015", "%s|%s", A("a"), null),
        R("X-016", "%d", A(true), null),
        R("X-017", "%d", A(ulong.MaxValue), null),
        R("X-018", "%d", A((byte)7), "7"),
        R("X-019", "%f", A(2.5f), "2.5"),
    };

    private static void TestPlaceholders()
    {
        var sb = new StringBuilder();
        for (int i = 0; i < Rows.Length; i++) sb.Append($"f{i}::{Rows[i].Tpl}\n");
        sb.Append("width_max::%1024d\n");
        Put("fx/fm.lex", sb.ToString());

        var lex = Open("fx", "fm");
        for (int i = 0; i < Rows.Length; i++)
        {
            Row row = Rows[i];
            if (row.Expected == null)
                ExpectThrows<LexFormatError>(row.Id, () => lex.Get($"f{i}", row.Args));
            else
                ExpectGet(row.Id, lex, $"f{i}", row.Args, row.Expected);
        }
        string wide = lex.Get("width_max", 1);
        Check("T-251", wide.Length == 1024 && wide.EndsWith('1') && wide.Substring(0, 1023).All(c => c == ' '));
    }

    // ------------------------------------------------------------------
    // Conformance
    // ------------------------------------------------------------------

    private static void WriteLocaleFixtures()
    {
        Put("locales/en.lex", "welcome::en\n");
        Put("locales/es.lex", "welcome::es\n");
        Put("locales/es_VE.lex", "welcome::es_VE\n");
        Put("locales/pt/main.lex", "welcome::pt (main)\n");
        Put("locales/pt/custom.lex", "welcome::pt (custom)\n");
        Put("locales/de.lex", "welcome::de (file)\n");
        Put("locales/de/main.lex", "welcome::de (dir)\n");
        Put("locales/fr_CA/main.lex", "welcome::fr_CA (dir)\n");
        Put("greet/en.lex", "welcome::Welcome %s\n");
        Put("greet/es.lex", "welcome::Bienvenida %s\n");
        Put("only_pt/pt.lex", "welcome::pt\n");
        Put("only_es/es.lex", "welcome::es\n");
        Put("evict/a.lex", "k1::from a\nk2::also a\n");
        Put("evict/b.lex", "k2::from b\n");
        Put("evict/en.lex", "k2::en\n");
    }

    private static void TestBasicsAndFallback()
    {
        var lex = Open("fx", "ts");
        ExpectThrows<LexKeyNotFoundError>("T-401", () => lex.Get("nonexistent_key"));
        Check("T-402", lex.GetOrDefault("nonexistent_key", "fallback") == "fallback");
        Check("T-403", lex.GetOrDefault("nonexistent_key", "Hello %s", "Alice") == "Hello Alice");
        Check("T-402", lex.GetOrDefault("simple", "x") == "Hello World");
        ExpectThrows<LexFormatError>("T-403", () => lex.GetOrDefault("nonexistent_key", "%s %s", 1));

        Check("API-has", lex.Has("simple") && !lex.Has("nope"));
        string[] keys = lex.Keys();
        Check("API-keys", keys.Length == lex.Len() && keys[0] == "simple" && keys.Length == lex.Count);
        LexInfo info = lex.Info();
        Check("API-info", info.Name == "main" && info.Keys == lex.Len() && Path.IsPathRooted(info.FilePath));
        string a = lex.Get("simple"), b = lex.Get("simple");
        Check("API-cache", lex.Info().CachedKeys == 1 && a == b);
        lex.Clear();
        Check("API-clear", lex.Info().CachedKeys == 0 && lex.Has("simple") && lex.Get("simple") == "Hello World");

        var fr = Open("locales", "fr");                                   // T-404
        ExpectWelcome("T-404", fr, "en");

        var pt = new Lexis(Dir("only_pt"), "fr", fallbackLocale: "pt");   // T-405
        Check("T-405", pt.Info().FallbackLocale == "pt" && pt.Info().Locale == "pt");
        ExpectWelcome("T-405", pt, "pt");

        ExpectThrows<LexFileNotFoundError>("T-413", () => new Lexis("nonexistent/path", "en"));
    }

    private static void TestReload()
    {
        var lex = Open("greet", "es");
        ExpectGet("T-406", lex, "welcome", A("Alice"), "Bienvenida Alice");
        lex.Reload("en");
        ExpectGet("T-406", lex, "welcome", A("Alice"), "Welcome Alice");

        lex.Reload(fallbackLocale: "es");                                  // T-407
        Check("T-407", lex.Info().FallbackLocale == "es" && lex.Info().Locale == "en");

        ExpectThrows<LexFileNotFoundError>("T-408", () => lex.Reload("nonexistent_locale_xyz"));
        ExpectGet("T-408", lex, "welcome", A("Bob"), "Welcome Bob");

        var evict = Open("evict", "a");                                    // T-415
        Check("T-415", evict.Has("k1"));
        evict.Reload("b");
        ExpectThrows<LexKeyNotFoundError>("T-415", () => evict.Get("k1"));

        var ts = Open("fx", "ts");                                         // T-416
        ExpectGet("T-416", ts, "simple", None, "Hello World");
        LexInfo before = ts.Info();
        ExpectThrows<LexParseError>("T-416", () => ts.Reload("dk"));
        LexInfo after = ts.Info();
        Check("T-416", after.Keys == before.Keys && after.CachedKeys == before.CachedKeys && after.Locale == "ts");
        ExpectGet("T-416", ts, "simple", None, "Hello World");
    }

    private static void TestErrors()
    {
        ExpectThrows<LexParseError>("T-410", () => Open("fx", "dk"));
        ExpectThrows<LexParseError>("T-411", () => Open("fx", "ml"));
        ExpectThrows<LexParseError>("T-412", () => Open("fx", "ek"));
        ExpectThrows<LexParseError>("T-419", () => Open("fx", "iv"));
        Check("T-422", Open("fx", "em").Len() == 0);
        var comments = Open("fx", "cm");
        Check("T-422", comments.Len() == 0 && comments.Keys().Length == 0);

        string?[] bad = { "../secret", "es/..", "es\\x", "es.x", "", "es_VE_X", "es VE", "-es", "es-", "_", "es__VE", "es\n", null };
        for (int i = 0; i < bad.Length; i++)
        {
            string? code = bad[i];
            ExpectThrows<LexFileNotFoundError>($"T-424.{i}", () => new Lexis(Dir("locales"), code == null ? "\0" : code));
        }
        ExpectThrows<LexFileNotFoundError>("T-423", () => new Lexis(Dir("locales"), "../secret"));
        ExpectThrows<LexFileNotFoundError>("T-425", () => new Lexis(Dir("locales"), "es", "../x"));
        ExpectThrows<LexFileNotFoundError>("T-425", () => new Lexis(Dir("locales"), "es", null, "../main"));
        ExpectThrows<LexFileNotFoundError>("T-425", () => new Lexis(Dir("locales"), "es", null, ""));
        ExpectThrows<LexFileNotFoundError>("T-425", () => new Lexis(Dir("locales"), "es", null, "a/b"));
    }

    private static void TestLocales()
    {
        foreach (string code in new[] { "es-ES", "es_ES", "ES" })          // T-418
        {
            var lex = Open("only_es", code);
            Check("T-418", lex.Info().Locale == "es" && lex.Info().FilePath.EndsWith("es.lex"));
        }
        foreach (string code in new[] { "es-VE", "es_ve", "ES_VE", "es_VE" })   // T-426, T-427
        {
            var lex = Open("locales", code);
            ExpectWelcome("T-426", lex, "es_VE");
            ExpectLocale("T-426", lex, "es_VE");
        }
        var ar = Open("locales", "es_AR");                                  // T-428
        ExpectWelcome("T-428", ar, "es");
        ExpectLocale("T-428", ar, "es");
        ExpectWelcome("T-429", Open("locales", "pt"), "pt (main)");
        var custom = new Lexis(Dir("locales"), "pt", name: "custom");       // T-430
        ExpectWelcome("T-430", custom, "pt (custom)");
        Check("T-430", custom.Info().Name == "custom");
        ExpectWelcome("T-431", Open("locales", "de"), "de (file)");
        ExpectWelcome("T-432", Open("locales", "fr_CA"), "fr_CA (dir)");
        var ja = new Lexis(Dir("locales"), "ja", fallbackLocale: "es_VE");  // T-433
        ExpectWelcome("T-433", ja, "es_VE");
        ExpectLocale("T-433", ja, "es_VE");
        var ja2 = Open("locales", "ja");                                    // T-434
        ExpectWelcome("T-434", ja2, "en");
        ExpectLocale("T-434", ja2, "en");

        var keep = new Lexis(Dir("locales"), "pt", name: "custom");         // T-435
        keep.Reload("pt");
        ExpectWelcome("T-435", keep, "pt (custom)");
        ExpectThrows<LexFileNotFoundError>("T-435", () => keep.Reload("../x"));
        ExpectWelcome("T-435", keep, "pt (custom)");
        Check("T-435", keep.Info().Name == "custom");

        var fb = Open("locales", "es_VE");                                  // T-436
        fb.Reload(fallbackLocale: "en");
        ExpectWelcome("T-436", fb, "es_VE");
        ExpectLocale("T-436", fb, "es_VE");
    }

    private static void TestDetectLocale()
    {
        var rows = new (string Lang, string Locale)[]
        {
            ("es_VE.UTF-8", "es_VE"), ("es_VE@euro", "es_VE"), ("C.UTF-8", "en"), ("POSIX", "en"),
            ("", "en"), ("zh_Hans_CN.UTF-8", "en"), ("es-ve", "es_VE"), ("es.UTF-8", "es"),
            ("  es_VE  ", "es_VE"), ("../x", "en"),
        };
        string? saved = Environment.GetEnvironmentVariable("LANG");
        for (int i = 0; i < rows.Length; i++)
        {
            Environment.SetEnvironmentVariable("LANG", rows[i].Lang);
            var lex = Open("locales", null);
            ExpectLocale($"T-437.{i}", lex, rows[i].Locale);
            ExpectWelcome($"T-437.{i}", lex, rows[i].Locale);
        }
        Environment.SetEnvironmentVariable("LANG", null);
        ExpectLocale("T-437.unset", Open("locales", null), "en");
        Environment.SetEnvironmentVariable("LANG", saved);
    }

    private static void TestIsolation()
    {
        var one = Open("greet", "en");
        var two = Open("greet", "es");
        ExpectGet("T-421", one, "welcome", A("A"), "Welcome A");
        ExpectGet("T-421", two, "welcome", A("A"), "Bienvenida A");
        one.Clear();
        Check("T-421", one.Info().CachedKeys == 0 && two.Info().CachedKeys == 1);
        one.Reload("es");
        ExpectGet("T-421", two, "welcome", A("B"), "Bienvenida B");
    }

    private static void TestCultureIndependence()
    {
        // Output must not depend on the machine's culture
        var previous = System.Globalization.CultureInfo.CurrentCulture;
        try
        {
            System.Globalization.CultureInfo.CurrentCulture = new System.Globalization.CultureInfo("de-DE");
            var lex = Open("fx", "fm");
            Check("X-culture", lex.GetOrDefault("nope", "%.2f|%f|%s", 1.5, "3.14", 2.5) == "1.50|3.14|2.5");
        }
        finally
        {
            System.Globalization.CultureInfo.CurrentCulture = previous;
        }
    }

    public static int Main()
    {
        _root = Path.Combine(Path.GetTempPath(), "lexis_test_" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(_root);
        try
        {
            WriteMainFixture();
            WriteLocaleFixtures();
            TestParsing();
            TestPlaceholders();
            TestBasicsAndFallback();
            TestReload();
            TestErrors();
            TestLocales();
            TestDetectLocale();
            TestIsolation();
            TestCultureIndependence();
        }
        finally
        {
            Directory.Delete(_root, true);
        }
        Console.WriteLine($"{_pass} passed, {_fail} failed");
        return _fail == 0 ? 0 : 1;
    }
}