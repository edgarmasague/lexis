// Official test suite for the LEXIS Go runtime.
// Based on TESTS.md (T-001 to T-437). Retired IDs are not tested.
//
//	cd tests/runtimes/go && go test -v ./...
package lexistests

import (
	"bytes"
	"errors"
	"io/fs"
	"math"
	"os"
	"path/filepath"
	"strings"
	"testing"

	lexis "github.com/edgarmasague/lexis/runtimes/go"
)

var (
	fixturesDir = mustAbs("../../fixtures")
	localesDir  = filepath.Join(fixturesDir, "locales")
)

// Fixture names with "_" are not plain locale codes (cr_inside would be
// normalized to cr_INSIDE), so they are copied under a short alias.
var fileAliases = [][2]string{
	{"crlf", "cr"},
	{"crlf_trailing", "ct"},
	{"cr_inside", "ci"},
	{"duplicate_key", "dk"},
	{"malformed_line", "ml"},
	{"empty_key", "ek"},
	{"empty", "em"},
	{"invalid_utf8", "iv"},
	{"reserved_keys", "rk"},
	{"test", "ts"},
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

func mustAbs(path string) string {
	abs, err := filepath.Abs(path)
	if err != nil {
		panic(err)
	}
	return abs
}

// writeLex writes the bytes exactly as given: CR / CRLF are kept.
func writeLex(t *testing.T, dir, name, content string) {
	t.Helper()
	if err := os.WriteFile(filepath.Join(dir, name+".lex"), []byte(content), 0o644); err != nil {
		t.Fatal(err)
	}
}

func copyFile(t *testing.T, src, dst string) {
	t.Helper()
	data, err := os.ReadFile(src)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(dst, data, 0o644); err != nil {
		t.Fatal(err)
	}
}

// standaloneDir is a private copy of the fixtures plus the short aliases.
func standaloneDir(t *testing.T) string {
	t.Helper()
	dst := filepath.Join(t.TempDir(), "fixtures")
	err := filepath.WalkDir(fixturesDir, func(path string, d fs.DirEntry, err error) error {
		if err != nil || d.IsDir() {
			return err
		}
		rel, _ := filepath.Rel(fixturesDir, path)
		copyFile(t, path, filepath.Join(dst, rel))
		return nil
	})
	if err != nil {
		t.Fatal(err)
	}
	for _, alias := range fileAliases {
		src := filepath.Join(dst, alias[0]+".lex")
		if _, err := os.Stat(src); err == nil {
			copyFile(t, src, filepath.Join(dst, alias[1]+".lex"))
		}
	}
	return dst
}

func newLexis(t *testing.T, dir string, opts ...lexis.Option) *lexis.Lexis {
	t.Helper()
	lx, err := lexis.New(dir, opts...)
	if err != nil {
		t.Fatalf("New(%q): %v", dir, err)
	}
	return lx
}

// ts is a Lexis loaded with test.lex
func ts(t *testing.T) *lexis.Lexis {
	return newLexis(t, standaloneDir(t), lexis.WithLocale("ts"))
}

func mustGet(t *testing.T, lx *lexis.Lexis, key string, args ...any) string {
	t.Helper()
	got, err := lx.Get(key, args...)
	if err != nil {
		t.Fatalf("Get(%q): %v", key, err)
	}
	return got
}

func expectGet(t *testing.T, lx *lexis.Lexis, want, key string, args ...any) {
	t.Helper()
	if got := mustGet(t, lx, key, args...); got != want {
		t.Errorf("Get(%q) = %q, want %q", key, got, want)
	}
}

func expectLoc(t *testing.T, lx *lexis.Lexis, wantWelcome, wantLocale string) {
	t.Helper()
	expectGet(t, lx, wantWelcome, "welcome")
	if got := lx.Info().Locale; got != wantLocale {
		t.Errorf("locale = %q, want %q", got, wantLocale)
	}
}

// The four error kinds must stay distinguishable.
func isFileNotFound(err error) bool {
	var e *lexis.LexFileNotFoundError
	return errors.As(err, &e)
}
func isKeyNotFound(err error) bool {
	var e *lexis.LexKeyNotFoundError
	return errors.As(err, &e)
}
func isParse(err error) bool {
	var e *lexis.LexParseError
	return errors.As(err, &e)
}
func isFormat(err error) bool {
	var e *lexis.LexFormatError
	return errors.As(err, &e)
}

func eq(t *testing.T, got, want []string) {
	t.Helper()
	if strings.Join(got, "\x00") != strings.Join(want, "\x00") {
		t.Errorf("got %q, want %q", got, want)
	}
}

type row struct {
	id   string
	key  string
	args []any
	want string
}

type errRow struct {
	id   string
	key  string
	args []any
}

var (
	nan  = math.NaN()
	inf  = math.Inf(1)
	ninf = math.Inf(-1)
	min  = int64(math.MinInt64)
)

// ---------------------------------------------------------------------------
// Parsing T-001 to T-026
// ---------------------------------------------------------------------------

func TestParsing(t *testing.T) {
	family := "\U0001F468\u200D\U0001F469\u200D\U0001F467\u200D\U0001F466"
	rows := []row{
		{"T-001", "simple", nil, "Hello World"},
		{"T-002", "empty_value", nil, ""},
		{"T-003", "key_trimmed", nil, "Value with spaces around key"},
		{"T-004", "UPPERCASE_KEY", nil, "uppercase key test"},
		{"T-005", "mixed_Case_Key", nil, "mixed case key test"},
		{"T-006", "value_with_hash", nil, "#this value starts with hash"},
		{"T-007", "value_with_separator", nil, "value :: contains :: separators"},
		{"T-008", "value_leading_spaces", nil, "leading spaces are trimmed"},
		{"T-009", "value_trailing_spaces", nil, "trailing spaces are preserved   "},
		{"T-010", "value_unicode", nil, "Hello \U0001F44B World"},
		{"T-011", "value_utf8", nil, "Héllo Wörld — ñoño"},
		{"T-014", "key_space", nil, "value_space"},
		{"T-016", "emoji_sequence", nil, "Family: " + family},
		{"T-017", "huge_spaces", nil, "correct string" + strings.Repeat(" ", 10000)},
		{"T-023", "colon_run", nil, ":tail"},
		{"T-024", "url:home", nil, "Home page"},
		{"T-303", "triple_colon", nil, "key:::value with triple colon"},
	}
	lx := ts(t)
	for _, r := range rows {
		t.Run(r.id, func(t *testing.T) { expectGet(t, lx, r.want, r.key, r.args...) })
	}

	t.Run("T-012", func(t *testing.T) {
		// Guard: the fixture must really use CRLF (git can normalize it)
		data, _ := os.ReadFile(filepath.Join(fixturesDir, "crlf.lex"))
		if !bytes.Contains(data, []byte("\r\n")) {
			t.Fatal("crlf.lex does not contain CRLF")
		}
		lx := newLexis(t, standaloneDir(t), lexis.WithLocale("cr"))
		expectGet(t, lx, "value without trailing carriage return", "crlf_entry")
	})
	t.Run("T-013", func(t *testing.T) {
		dir := t.TempDir()
		writeLex(t, dir, "en", "  # indented comment\nk::v\n")
		eq(t, newLexis(t, dir, lexis.WithLocale("en")).Keys(), []string{"k"})
	})
	t.Run("T-015", func(t *testing.T) {
		dir := t.TempDir()
		writeLex(t, dir, "en", "   \n\t\nk::v\n")
		eq(t, newLexis(t, dir, lexis.WithLocale("en")).Keys(), []string{"k"})
	})
	t.Run("T-018", func(t *testing.T) {
		lx := newLexis(t, fixturesDir, lexis.WithLocale("bom"))
		expectGet(t, lx, "first_value", "first_key")
	})
	t.Run("T-019", func(t *testing.T) {
		lx := newLexis(t, fixturesDir, lexis.WithLocale("bom"))
		expectGet(t, lx, "last_value", "last_key")
	})
	t.Run("T-020", func(t *testing.T) {
		lx := newLexis(t, fixturesDir, lexis.WithLocale("bom"))
		expectGet(t, lx, "prefix_\ufeff_suffix", "mid_bom")
	})
	t.Run("T-021", func(t *testing.T) {
		if lx.Has("comment") {
			t.Error("a comment became an entry")
		}
	})
	t.Run("T-022", func(t *testing.T) {
		if lx.Has("hidden") || lx.Has("#hidden") {
			t.Error("a '#' line became an entry")
		}
	})
	t.Run("T-025", func(t *testing.T) {
		data, _ := os.ReadFile(filepath.Join(fixturesDir, "crlf_trailing.lex"))
		if !bytes.Contains(data, []byte("\r\n")) {
			t.Fatal("crlf_trailing.lex does not contain CRLF")
		}
		lx := newLexis(t, standaloneDir(t), lexis.WithLocale("ct"))
		expectGet(t, lx, "value  ", "crlf_trailing")
	})
	t.Run("T-026", func(t *testing.T) {
		lx := newLexis(t, standaloneDir(t), lexis.WithLocale("ci"))
		expectGet(t, lx, "a\rb", "cr_inside")
	})
	t.Run("lone-CR-on-last-line-without-LF", func(t *testing.T) {
		// A CR is only part of the line ending when it is directly before LF
		dir := t.TempDir()
		writeLex(t, dir, "en", "k::v\r")
		expectGet(t, newLexis(t, dir, lexis.WithLocale("en")), "v\r", "k")
	})
}

// ---------------------------------------------------------------------------
// Escapes T-101 to T-114
// ---------------------------------------------------------------------------

func TestEscapes(t *testing.T) {
	rows := []row{
		{"T-101", "escape_newline", nil, "Line 1\nLine 2"},
		{"T-102", "escape_tab", nil, "Col1\tCol2"},
		{"T-103", "escape_backslash", nil, `C:\Program Files\Lexis`},
		{"T-104", "escape_quote", nil, `She said "hello"`},
		{"T-105", "escape_carriage_return", nil, "before\rafter"},
		{"T-106", "escape_backspace", nil, "before\bafter"},
		{"T-107", "escape_vertical_tab", nil, "before\vafter"},
		{"T-108", "escape_unknown", nil, `unknown \q escape passes through`},
		{"T-109", "escape_trailing_backslash", nil, `trailing backslash is literal\`},
		{"T-110", "escape_combined", []any{"Alice", 99}, "Name:\tAlice\nScore:\t99"},
		{"T-111", "escape_null", nil, `before\0after`},
		{"T-112", "escape_escaped_n", nil, `literal \n character`},
		{"T-113", "passthrough_arg", []any{`a\nb`}, `Hello a\nb`},
		{"T-114", "escape_then_percent", []any{"x"}, `\x`},
	}
	lx := ts(t)
	for _, r := range rows {
		t.Run(r.id, func(t *testing.T) { expectGet(t, lx, r.want, r.key, r.args...) })
	}
}

// ---------------------------------------------------------------------------
// Placeholders T-201 to T-286
// ---------------------------------------------------------------------------

var placeholders = []row{
	{"T-201", "placeholder_string", []any{"Alice"}, "Hello Alice"},
	{"T-202", "placeholder_integer", []any{3}, "You have 3 messages"},
	{"T-203", "placeholder_float", []any{3.75}, "Rating: 3.75"},
	{"T-204", "placeholder_hex", []any{255}, "Hex value: ff"},
	{"T-205", "placeholder_octal", []any{8}, "Octal value: 10"},
	{"T-206", "placeholder_char", []any{65}, "Char: A"},
	{"T-207", "placeholder_percent", nil, "100% completed"},
	{"T-208", "placeholder_multiple", []any{"Alice", 10, 4.5}, "User Alice has 10 points and rating 4.50"},
	{"T-211", "pad_neg_int", []any{-42}, "-0042"},
	{"T-212", "float_prec", []any{3.14159}, "00003.14"},
	{"T-213", "neg_hex", []any{-42}, "-2a"},
	{"T-215", "invalid_specifier", []any{"test"}, "Value: %q"},
	{"T-217", "placeholder_float", []any{1e18}, "Rating: 1000000000000000000"},
	{"T-218", "placeholder_integer", []any{int64(math.MaxInt64)}, "You have 9223372036854775807 messages"},
	{"T-219", "adjacent_percent", []any{"Alice"}, "%%s Alice"},
	{"T-220", "one_placeholder", []any{"Alice", "extra_arg"}, "Hello Alice"},
	{"T-221", "float_default_prec", []any{3.1}, "3.1"},
	{"T-222", "float_zero_prec", []any{2.5}, "3"},
	{"T-223a", "string_width_right", []any{"Hi"}, "   Hi"},
	{"T-223b", "string_width_left", []any{"Hi"}, "Hi   "},
	{"T-224", "string_zero_pad", []any{"Hi"}, "   Hi"},
	{"T-225", "pos_test", []any{"Alice", 10}, "Hello Alice, code 10"},
	{"T-226", "placeholder_string", []any{"%s%d"}, "Hello %s%d"},
	{"T-227", "trailing_percent", nil, "Value ends with %"},
	{"T-229", "placeholder_char", []any{8364}, "Char: \u20ac"},
	{"T-230", "i_spec", []any{42}, "Count: 42"},
	{"T-231", "unknown_specs", []any{"x"}, "%u %X %e %g %b %n %p"},
	{"T-232", "positional_attempt_2", []any{"Alice"}, "Hello %1$s"},
	{"T-233", "width_codepoint", []any{"ñ"}, "    ñ"},
	{"T-234", "numeric_string", []any{"42"}, "42"},
	{"T-236", "float_zero_prec", []any{-2.5}, "-3"},
	{"T-237", "float_two_prec", []any{1.005}, "1.00"},
	{"T-240", "placeholder_integer", []any{3.0}, "You have 3 messages"},
	{"T-242", "lit_flags", []any{5, 5, 255}, "%+d|% d|%#x"},
	{"T-243", "lit_length", []any{5}, "%ld|%lld|%hd|%zu"},
	{"T-244", "lit_star", []any{5, 2, 3.14}, "%*d|%.*f"},
	{"T-245", "lit_prec_s", []any{"abcdef", 5}, "%.3s|%.2d"},
	{"T-246", "lit_prec_empty", []any{3.5}, "%.f"},
	{"T-247", "lit_flag_order", []any{5}, "%0-5d"},
	{"T-248", "lit_percent_space", nil, "50% discount"},
	{"T-249a", "lit_cut_off_width", nil, "Width cut off %5"},
	{"T-249b", "lit_cut_off_flags", nil, "Flags cut off %-0"},
	{"T-250", "lit_then_real", []any{"x"}, "%qx"},
	{"T-251", "width_max", []any{1}, strings.Repeat(" ", 1023) + "1"},
	{"T-252", "width_over", []any{1}, "%1025d"},
	{"T-253", "width_overflow", []any{1}, "%99999999999999999999d"},
	{"T-254", "prec_max", []any{0.1}, "0.100000000000000"},
	{"T-255a", "prec_over", []any{0.1}, "%.16f"},
	{"T-255b", "prec_overflow", []any{1}, "%.99999999999999999999f"},
	{"T-256", "pad_left_zero", []any{42}, "42   |"},
	{"T-257", "pad_char_zero", []any{65}, "  A|"},
	{"T-258", "pad_neg_float", []any{-3.14159}, "-0003.14"},
	{"T-259", "pad_neg_hex", []any{-42}, "-002a"},
	{"T-260", "pad_left_float", []any{3.14159}, "3.14    |"},
	{"T-261", "pad_no_truncate", []any{12345}, "12345"},
	{"T-262", "width_emoji", []any{"\U0001F44B"}, "    \U0001F44B|"},
	{"T-263", "width_combining", []any{"e\u0301"}, "   e\u0301|"},
	{"T-264a", "s_int", []any{-42}, "-42"},
	{"T-264b", "s_int_min", []any{min}, "-9223372036854775808"},
	{"T-265a", "s_float", []any{3.14}, "3.14"},
	{"T-265b", "s_float_int", []any{3.0}, "3"},
	{"T-265c", "s_float_tiny", []any{0.0000004}, "0"},
	{"T-270", "d_int_min", []any{min}, "-9223372036854775808"},
	{"T-273a", "hex_zero", []any{0}, "0"},
	{"T-273b", "hex_int_min", []any{min}, "-8000000000000000"},
	{"T-273c", "oct_neg", []any{-8}, "-10"},
	{"T-276a", "char_astral", []any{128075}, "\U0001F44B"},
	{"T-276b", "char_max", []any{1114111}, "\U0010FFFF"},
	{"T-276c", "char_numstr", []any{"65"}, "A"},
	{"T-278a", "f_def_int_valued", []any{3.0}, "3"},
	{"T-278b", "f_def_hundred", []any{100.0}, "100"},
	{"T-278c", "f_def_sum", []any{0.30000000000000004}, "0.3"},
	{"T-278d", "f_def_third", []any{0.3333333333333333}, "0.333333"},
	{"T-278e", "f_def_round", []any{1.23456789}, "1.234568"},
	{"T-278f", "f_def_big", []any{1234567.891}, "1234567.891"},
	{"T-278g", "f_def_intarg", []any{3}, "3"},
	{"T-279a", "f_def_tiny", []any{0.0000004}, "0"},
	{"T-279b", "f_def_tiny_neg", []any{-0.0000004}, "0"},
	{"T-279c", "f_def_negzero", []any{math.Copysign(0, -1)}, "0"},
	{"T-279d", "f_def_edge", []any{0.000001}, "0.000001"},
	{"T-280a", "f_prec_small", []any{0.0000004}, "0.0000004"},
	{"T-280b", "f_prec_pad", []any{3.0}, "3.00"},
	{"T-280c", "f_prec_intarg", []any{1}, "1.00"},
	{"T-280d", "f_prec_one", []any{3.1}, "3.10"},
	{"T-281a", "f_tie_half", []any{0.5}, "1"},
	{"T-281b", "f_tie_onehalf", []any{1.5}, "2"},
	{"T-282", "f_neg_tiny", []any{-0.001}, "0.00"},
	{"T-283", "f_str", []any{"3.14"}, "3.14"},
	{"T-284", "f_big_prec", []any{9e18}, "9000000000000000000.00"},
	{"T-286", "pct_pct_s", nil, "%s"},
}

var formatErrors = []errRow{
	{"T-209", "bool_spec", []any{true, false}},
	{"T-210", "null_spec", []any{nil}},
	{"T-214", "two_placeholders", []any{"only_one_arg"}},
	{"T-216a", "placeholder_float", []any{nan}},
	{"T-216b", "placeholder_float", []any{inf}},
	{"T-228", "placeholder_integer", []any{"abc"}},
	{"T-235", "placeholder_float", []any{ninf}},
	{"T-238a", "placeholder_float", []any{9223372036854775808.0}},
	{"T-238b", "placeholder_float", []any{1e19}},
	{"T-238c", "placeholder_float", []any{1e21}},
	{"T-239", "placeholder_char", []any{1114112}},
	{"T-241", "placeholder_integer", []any{3.7}},
	{"T-266", "s_bool", []any{true}},
	{"T-267", "s_null", []any{nil}},
	{"T-268", "s_bad_utf8", []any{"\xc3("}},
	{"T-269a", "d_str_float", []any{"4.0"}},
	{"T-269b", "d_str_plus", []any{"+5"}},
	{"T-269c", "d_str_space", []any{" 5"}},
	{"T-269d", "d_str_empty", []any{""}},
	{"T-271a", "d_float_big", []any{1e19}},
	{"T-271b", "d_str_big", []any{"9223372036854775808"}},
	{"T-272a", "d_nan", []any{nan}},
	{"T-272b", "d_inf", []any{inf}},
	{"T-274a", "hex_frac", []any{3.5}},
	{"T-274b", "hex_bad_str", []any{"zz"}},
	{"T-275a", "char_zero", []any{0}},
	{"T-275b", "char_neg", []any{-1}},
	{"T-275c", "char_surr_lo", []any{55296}},
	{"T-275d", "char_surr_hi", []any{57343}},
	{"T-277", "char_str", []any{"A"}},
	{"T-283a", "f_str_exp", []any{"1e5"}},
	{"T-283b", "f_str_bad", []any{"abc"}},
	{"T-285", "f_bool", []any{true}},
}

func TestPlaceholders(t *testing.T) {
	lx := ts(t)
	for _, r := range placeholders {
		t.Run(r.id, func(t *testing.T) { expectGet(t, lx, r.want, r.key, r.args...) })
	}
}

func TestFormatErrors(t *testing.T) {
	lx := ts(t)
	for _, r := range formatErrors {
		t.Run(r.id, func(t *testing.T) {
			got, err := lx.Get(r.key, r.args...)
			if !isFormat(err) {
				t.Errorf("Get(%q) = %q, %v; want LexFormatError", r.key, got, err)
			}
		})
	}
}

// Go specific: every integer type, named types, and the %f rules for large
// integers that follow FORMAT_SPECIFIERS.md (convert to the nearest double).
func TestGoArgumentTypes(t *testing.T) {
	type count int
	type label string
	lx := ts(t)
	for name, arg := range map[string]any{
		"int8": int8(7), "int16": int16(7), "int32": int32(7), "int64": int64(7),
		"uint": uint(7), "uint8": uint8(7), "uint16": uint16(7), "uint32": uint32(7),
		"uint64": uint64(7), "float32": float32(7), "named": count(7),
	} {
		t.Run(name, func(t *testing.T) {
			expectGet(t, lx, "You have 7 messages", "placeholder_integer", arg)
		})
	}
	t.Run("named-string", func(t *testing.T) {
		expectGet(t, lx, "Hello Alice", "placeholder_string", label("Alice"))
	})
	t.Run("rune-as-code-point", func(t *testing.T) {
		expectGet(t, lx, "Char: €", "placeholder_char", '€')
	})
	for name, arg := range map[string]any{
		"uint64-over-int64": uint64(math.MaxUint64),
		"slice":             []int{1},
		"map":               map[string]int{},
		"struct":            struct{}{},
		"pointer":           new(int),
		"named-bool":        func() any { type b bool; return b(true) }(),
	} {
		t.Run("rejected-"+name, func(t *testing.T) {
			if _, err := lx.Get("placeholder_integer", arg); !isFormat(err) {
				t.Errorf("err = %v, want LexFormatError", err)
			}
		})
	}
	t.Run("float-rounds-to-nearest-double", func(t *testing.T) {
		// 2^53 + 1 is not a double: the nearest one (ties to even) is 2^53
		expectGet(t, lx, "9007199254740992.00", "f_prec_intarg", int64(9007199254740993))
	})
}

// ---------------------------------------------------------------------------
// Conformance T-401 to T-437
// ---------------------------------------------------------------------------

func TestConformance(t *testing.T) {
	t.Run("T-401", func(t *testing.T) {
		_, err := ts(t).Get("nonexistent_key")
		if !isKeyNotFound(err) {
			t.Errorf("err = %v, want LexKeyNotFoundError", err)
		}
	})
	t.Run("T-402", func(t *testing.T) {
		got, err := ts(t).GetOrDefault("nonexistent_key", "fallback")
		if err != nil || got != "fallback" {
			t.Errorf("got %q, %v", got, err)
		}
	})
	t.Run("T-403", func(t *testing.T) {
		got, err := ts(t).GetOrDefault("nonexistent_key", "Hello %s", "Alice")
		if err != nil || got != "Hello Alice" {
			t.Errorf("got %q, %v", got, err)
		}
	})
	t.Run("get-or-default-existing-key-ignores-default", func(t *testing.T) {
		got, err := ts(t).GetOrDefault("placeholder_string", "ignored", "Alice")
		if err != nil || got != "Hello Alice" {
			t.Errorf("got %q, %v", got, err)
		}
		if _, err := ts(t).GetOrDefault("placeholder_string", "ignored"); !isFormat(err) {
			t.Errorf("err = %v, want LexFormatError for an existing key", err)
		}
	})
	t.Run("T-404", func(t *testing.T) {
		lx := newLexis(t, fixturesDir, lexis.WithLocale("fr"))
		if lx.Info().Locale != "en" {
			t.Errorf("locale = %q", lx.Info().Locale)
		}
		expectGet(t, lx, "Welcome Alice", "welcome", "Alice")
	})
	t.Run("T-405", func(t *testing.T) {
		lx := newLexis(t, fixturesDir, lexis.WithLocale("fr"), lexis.WithFallback("pt"))
		info := lx.Info()
		if info.FallbackLocale != "pt" || info.Locale != "pt" {
			t.Errorf("info = %+v", info)
		}
		expectGet(t, lx, "Bem-vindo Alice", "welcome", "Alice")
	})
	t.Run("T-406", func(t *testing.T) {
		lx := newLexis(t, fixturesDir, lexis.WithLocale("es"))
		expectGet(t, lx, "Bienvenido Alice", "welcome", "Alice")
		if err := lx.Reload(lexis.WithLocale("en")); err != nil {
			t.Fatal(err)
		}
		expectGet(t, lx, "Welcome Alice", "welcome", "Alice")
	})
	t.Run("T-407", func(t *testing.T) {
		lx := newLexis(t, fixturesDir, lexis.WithLocale("fr"), lexis.WithFallback("en"))
		if lx.Info().FallbackLocale != "en" {
			t.Errorf("fallback = %q", lx.Info().FallbackLocale)
		}
		if err := lx.Reload(lexis.WithLocale("fr"), lexis.WithFallback("es")); err != nil {
			t.Fatal(err)
		}
		if info := lx.Info(); info.FallbackLocale != "es" || info.Locale != "es" {
			t.Errorf("info = %+v", info)
		}
		expectGet(t, lx, "Bienvenido Alice", "welcome", "Alice")
	})
	t.Run("T-408", func(t *testing.T) {
		dir := t.TempDir()
		writeLex(t, dir, "es", "welcome::Hola")
		lx := newLexis(t, dir, lexis.WithLocale("es"))
		before := lx.Info()
		if err := lx.Reload(lexis.WithLocale("xyz")); !isFileNotFound(err) {
			t.Errorf("err = %v, want LexFileNotFoundError", err)
		}
		if lx.Info() != before {
			t.Errorf("state changed: %+v != %+v", lx.Info(), before)
		}
		expectGet(t, lx, "Hola", "welcome")
	})
	for id, locale := range map[string]string{"T-410": "dk", "T-411": "ml", "T-412": "ek", "T-419": "iv"} {
		t.Run(id, func(t *testing.T) {
			_, err := lexis.New(standaloneDir(t), lexis.WithLocale(locale))
			if !isParse(err) {
				t.Errorf("err = %v, want LexParseError", err)
			}
		})
	}
	t.Run("T-413", func(t *testing.T) {
		_, err := lexis.New(t.TempDir(), lexis.WithLocale("en"), lexis.WithFallback("zz"))
		if !isFileNotFound(err) {
			t.Errorf("err = %v, want LexFileNotFoundError", err)
		}
	})
	t.Run("T-414", func(t *testing.T) {
		// Black box: nothing is cached until the first Get, and a second Get
		// does not add or change anything. See lexis_internal_test.go in
		// runtimes/go for the white-box check that unescape runs once.
		lx := ts(t)
		if lx.Info().CachedKeys != 0 {
			t.Fatal("cache must start empty")
		}
		first := mustGet(t, lx, "escape_newline")
		second := mustGet(t, lx, "escape_newline")
		if first != second || lx.Info().CachedKeys != 1 {
			t.Errorf("first=%q second=%q cached=%d", first, second, lx.Info().CachedKeys)
		}
	})
	t.Run("T-415", func(t *testing.T) {
		dir := t.TempDir()
		writeLex(t, dir, "aa", "k1::value from locale A\n")
		writeLex(t, dir, "bb", "k2::value from locale B\n")
		lx := newLexis(t, dir, lexis.WithLocale("aa"))
		expectGet(t, lx, "value from locale A", "k1")
		if err := lx.Reload(lexis.WithLocale("bb")); err != nil {
			t.Fatal(err)
		}
		if _, err := lx.Get("k1"); !isKeyNotFound(err) {
			t.Errorf("err = %v, want LexKeyNotFoundError", err)
		}
		expectGet(t, lx, "value from locale B", "k2")
	})
	t.Run("T-416", func(t *testing.T) {
		dir := standaloneDir(t)
		copyFile(t, filepath.Join(dir, "ml.lex"), filepath.Join(dir, "xx.lex"))
		lx := newLexis(t, dir, lexis.WithLocale("en"))
		before := lx.Keys()
		if err := lx.Reload(lexis.WithLocale("xx")); !isParse(err) {
			t.Errorf("err = %v, want LexParseError", err)
		}
		eq(t, lx.Keys(), before)
		if lx.Info().Locale != "en" {
			t.Errorf("locale = %q", lx.Info().Locale)
		}
	})
	t.Run("T-417", func(t *testing.T) {
		lx := ts(t)
		expectGet(t, lx, "value1", "KEY")
		expectGet(t, lx, "value2", "key")
	})
	for _, raw := range []string{"es-ES", "es_ES", "ES"} {
		t.Run("T-418/"+raw, func(t *testing.T) {
			lx := newLexis(t, fixturesDir, lexis.WithLocale(raw))
			if lx.Info().Locale != "es" {
				t.Errorf("locale = %q", lx.Info().Locale)
			}
		})
	}
	t.Run("T-420", func(t *testing.T) {
		lx := newLexis(t, standaloneDir(t), lexis.WithLocale("rk"))
		for _, key := range []string{"toString", "valueOf", "__proto__", "constructor"} {
			expectGet(t, lx, "mapped "+key+" value", key)
		}
	})
	t.Run("T-421", func(t *testing.T) {
		c1 := newLexis(t, fixturesDir, lexis.WithLocale("en"))
		c2 := newLexis(t, fixturesDir, lexis.WithLocale("es"))
		expectGet(t, c1, "Welcome A", "welcome", "A")
		expectGet(t, c2, "Bienvenido A", "welcome", "A")
		if c1.Info().CachedKeys != 1 || c2.Info().CachedKeys != 1 {
			t.Fatal("each instance must cache its own key")
		}
		_ = c2.Reload(lexis.WithLocale("en"))
		if c1.Info().CachedKeys != 1 {
			t.Error("reloading c2 touched the cache of c1")
		}
		_ = c1.Reload(lexis.WithLocale("es"))
		if c2.Info().Locale != "en" {
			t.Error("reloading c1 changed the locale of c2")
		}
		expectGet(t, c2, "Welcome A", "welcome", "A")
	})
	t.Run("T-422/empty-file", func(t *testing.T) {
		if n := newLexis(t, standaloneDir(t), lexis.WithLocale("em")).Len(); n != 0 {
			t.Errorf("len = %d", n)
		}
	})
	t.Run("T-422/comment-only", func(t *testing.T) {
		dir := t.TempDir()
		writeLex(t, dir, "en", "# only\n\n  # comments\n")
		if n := newLexis(t, dir, lexis.WithLocale("en")).Len(); n != 0 {
			t.Errorf("len = %d", n)
		}
	})
	for _, locale := range []string{"../secret", "es/..", `es\x`, "es.x", "", "es_VE_X", "es VE"} {
		t.Run("T-423/invalid-locale/"+locale, func(t *testing.T) {
			if _, err := lexis.New(fixturesDir, lexis.WithLocale(locale)); !isFileNotFound(err) {
				t.Errorf("err = %v, want LexFileNotFoundError", err)
			}
		})
	}
	invalid := map[string][]lexis.Option{
		"fallback":       {lexis.WithFallback("../x")},
		"name-traversal": {lexis.WithName("../main")},
		"name-empty":     {lexis.WithName("")},
		"name-slash":     {lexis.WithName("a/b")},
	}
	for id, opts := range invalid {
		t.Run("T-425/"+id, func(t *testing.T) {
			opts = append([]lexis.Option{lexis.WithLocale("es")}, opts...)
			if _, err := lexis.New(localesDir, opts...); !isFileNotFound(err) {
				t.Errorf("err = %v, want LexFileNotFoundError", err)
			}
		})
	}
	for _, raw := range []string{"es-VE", "es_ve", "ES_VE"} {
		t.Run("T-426/"+raw, func(t *testing.T) {
			expectLoc(t, newLexis(t, localesDir, lexis.WithLocale(raw)), "es_VE", "es_VE")
		})
	}
	t.Run("T-427", func(t *testing.T) {
		expectLoc(t, newLexis(t, localesDir, lexis.WithLocale("es_VE")), "es_VE", "es_VE")
	})
	t.Run("T-428", func(t *testing.T) {
		expectLoc(t, newLexis(t, localesDir, lexis.WithLocale("es_AR")), "es", "es")
	})
	t.Run("T-429", func(t *testing.T) {
		expectGet(t, newLexis(t, localesDir, lexis.WithLocale("pt")), "pt (main)", "welcome")
	})
	t.Run("T-430", func(t *testing.T) {
		lx := newLexis(t, localesDir, lexis.WithLocale("pt"), lexis.WithName("custom"))
		expectGet(t, lx, "pt (custom)", "welcome")
		if lx.Info().Name != "custom" {
			t.Errorf("name = %q", lx.Info().Name)
		}
	})
	t.Run("T-431", func(t *testing.T) {
		expectGet(t, newLexis(t, localesDir, lexis.WithLocale("de")), "de (file)", "welcome")
	})
	t.Run("T-432", func(t *testing.T) {
		expectGet(t, newLexis(t, localesDir, lexis.WithLocale("fr_CA")), "fr_CA (dir)", "welcome")
	})
	t.Run("T-433", func(t *testing.T) {
		lx := newLexis(t, localesDir, lexis.WithLocale("ja"), lexis.WithFallback("es_VE"))
		expectLoc(t, lx, "es_VE", "es_VE")
	})
	t.Run("T-434", func(t *testing.T) {
		expectLoc(t, newLexis(t, localesDir, lexis.WithLocale("ja")), "en", "en")
	})
	t.Run("T-435", func(t *testing.T) {
		lx := newLexis(t, localesDir, lexis.WithLocale("pt"), lexis.WithName("custom"))
		if err := lx.Reload(lexis.WithLocale("pt")); err != nil {
			t.Fatal(err)
		}
		expectGet(t, lx, "pt (custom)", "welcome")
		if err := lx.Reload(lexis.WithLocale("../x")); !isFileNotFound(err) {
			t.Errorf("err = %v, want LexFileNotFoundError", err)
		}
		expectGet(t, lx, "pt (custom)", "welcome")
		if lx.Info().Name != "custom" {
			t.Errorf("name = %q", lx.Info().Name)
		}
	})
	t.Run("T-436", func(t *testing.T) {
		lx := newLexis(t, localesDir, lexis.WithLocale("es_VE"))
		if err := lx.Reload(lexis.WithFallback("en")); err != nil {
			t.Fatal(err)
		}
		expectLoc(t, lx, "es_VE", "es_VE")
	})
	detect := []struct{ lang, locale string }{
		{"es_VE.UTF-8", "es_VE"},
		{"es_VE@euro", "es_VE"},
		{"C.UTF-8", "en"},
		{"POSIX", "en"},
		{"", "en"},
		{"zh_Hans_CN.UTF-8", "en"},
	}
	for _, c := range detect {
		t.Run("T-437/"+c.lang, func(t *testing.T) {
			t.Setenv("LANG", c.lang)
			expectLoc(t, newLexis(t, localesDir), c.locale, c.locale)
		})
	}
	t.Run("T-437/pt-BR-normalized", func(t *testing.T) {
		t.Setenv("LANG", "es-VE.UTF-8")
		expectLoc(t, newLexis(t, localesDir), "es_VE", "es_VE")
	})
	t.Run("T-437/LANG-unset", func(t *testing.T) {
		t.Setenv("LANG", "")
		os.Unsetenv("LANG")
		expectLoc(t, newLexis(t, localesDir), "en", "en")
	})
}

// ---------------------------------------------------------------------------
// Additional tests
// ---------------------------------------------------------------------------

func TestAdditional(t *testing.T) {
	t.Run("keys-in-file-order-and-snapshot", func(t *testing.T) {
		dir := t.TempDir()
		writeLex(t, dir, "en", "b::1\na::2\nc::3\n")
		lx := newLexis(t, dir, lexis.WithLocale("en"))
		keys := lx.Keys()
		eq(t, keys, []string{"b", "a", "c"})
		keys[0] = "mutated"
		eq(t, lx.Keys(), []string{"b", "a", "c"})
	})
	t.Run("len-and-has", func(t *testing.T) {
		lx := ts(t)
		if lx.Len() != len(lx.Keys()) || lx.Len() == 0 {
			t.Errorf("len = %d, keys = %d", lx.Len(), len(lx.Keys()))
		}
		if !lx.Has("simple") || lx.Has("nonexistent") {
			t.Error("has() is wrong")
		}
		if lx.Info().CachedKeys != 0 {
			t.Error("has() touched the cache")
		}
	})
	t.Run("info-snapshot", func(t *testing.T) {
		lx := ts(t)
		info := lx.Info()
		if info.Keys != lx.Len() || info.Locale != "ts" || info.Name != "main" ||
			info.FallbackLocale != "en" || !filepath.IsAbs(info.Filepath) {
			t.Errorf("info = %+v", info)
		}
	})
	t.Run("clear-empties-cache-only", func(t *testing.T) {
		lx := ts(t)
		mustGet(t, lx, "simple")
		if lx.Info().CachedKeys != 1 {
			t.Fatal("expected one cached key")
		}
		keys := lx.Len()
		lx.Clear()
		if lx.Info().CachedKeys != 0 || lx.Len() != keys {
			t.Errorf("info = %+v", lx.Info())
		}
		expectGet(t, lx, "Hello World", "simple")
	})
	t.Run("string", func(t *testing.T) {
		if s := ts(t).String(); !strings.HasPrefix(s, "Lexis(") {
			t.Errorf("String() = %q", s)
		}
	})
	t.Run("concurrent-get-and-reload", func(t *testing.T) {
		// Run with -race
		lx := newLexis(t, fixturesDir, lexis.WithLocale("en"))
		done := make(chan struct{})
		for i := 0; i < 8; i++ {
			go func() {
				defer func() { done <- struct{}{} }()
				for j := 0; j < 200; j++ {
					_, _ = lx.Get("welcome", "A")
					_ = lx.Info()
					if j%50 == 0 {
						_ = lx.Reload(lexis.WithLocale("es"))
					}
				}
			}()
		}
		for i := 0; i < 8; i++ {
			<-done
		}
	})
}
