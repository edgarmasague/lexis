// Package lexis is the official Go runtime for the Lexis translation format.
//
// Lexis loads one .lex file per locale and offers key based translation with
// its own printf-style placeholders. The format is defined by
// LEX_FORMAT_SPEC.md and FORMAT_SPECIFIERS.md; this package never delegates
// formatting to the fmt package.
//
//	lx, err := lexis.New("lang", lexis.WithLocale("es_VE"))
//	if err != nil { ... }
//	text, err := lx.Get("welcome", "Edgar", 3)
//
// Loading strategy:
//
//	Eager - the whole file is parsed and validated on Load / Reload.
//	Lazy  - escape sequences are processed on the first Get of each key.
//
// A *Lexis is safe for concurrent use.
package lexis

import (
	"bytes"
	"fmt"
	"math"
	"math/bits"
	"os"
	"path/filepath"
	"reflect"
	"strconv"
	"strings"
	"sync"
	"unicode"
	"unicode/utf8"
)

const (
	defaultLocale = "en"
	defaultName   = "main"
)

// ---------------------------------------------------------------------------
// Errors
// ---------------------------------------------------------------------------

// LexFileNotFoundError is returned when no .lex file is found for the
// requested locale, or when an input (locale, fallback, name) is invalid.
type LexFileNotFoundError struct{ Msg string }

func (e *LexFileNotFoundError) Error() string { return e.Msg }

// LexKeyNotFoundError is returned when a key is not in the loaded file.
type LexKeyNotFoundError struct{ Msg string }

func (e *LexKeyNotFoundError) Error() string { return e.Msg }

// LexParseError is returned when a .lex file is malformed.
type LexParseError struct{ Msg string }

func (e *LexParseError) Error() string { return e.Msg }

// LexFormatError is returned for placeholder errors: a missing argument, or
// an argument that is invalid for its specifier.
type LexFormatError struct{ Msg string }

func (e *LexFormatError) Error() string { return e.Msg }

// ---------------------------------------------------------------------------
// Options
// ---------------------------------------------------------------------------

type options struct {
	locale, fallback, name *string
}

// Option configures New, Load and Reload. An option that is not given keeps
// its default (New, Load) or its current value (Reload).
type Option func(*options)

// WithLocale sets the locale code. Without it, New and Load detect the
// locale from the LANG environment variable, and Reload keeps the current one.
// An empty string is invalid, it never means "detect".
func WithLocale(locale string) Option {
	return func(o *options) { o.locale = &locale }
}

// WithFallback sets the fallback locale code (default "en").
func WithFallback(locale string) Option {
	return func(o *options) { o.fallback = &locale }
}

// WithName sets the entry-file name for the directory layout (default "main").
func WithName(name string) Option {
	return func(o *options) { o.name = &name }
}

func collect(opts []Option) options {
	var o options
	for _, opt := range opts {
		opt(&o)
	}
	return o
}

func orDefault(value *string, fallback string) string {
	if value == nil {
		return fallback
	}
	return *value
}

// ---------------------------------------------------------------------------
// Lexis
// ---------------------------------------------------------------------------

// Info is a snapshot of the runtime state.
type Info struct {
	Locale         string
	FallbackLocale string
	LangDir        string
	Name           string
	Filepath       string
	Keys           int
	CachedKeys     int
}

// Lexis is the translation engine. Create it with New.
type Lexis struct {
	mu sync.RWMutex
	// reloadMu serializes Load and Reload, so that a partial reload cannot
	// overwrite another one. Get is not blocked by it.
	reloadMu sync.Mutex

	langDir        string
	locale         string
	fallbackLocale string
	name           string
	filePath       string

	keys              []string          // keys in file order
	rawTranslations   map[string]string // key -> raw value, loaded eagerly
	cacheTranslations map[string]string // key -> unescaped value, lazy
}

// New creates a Lexis and loads the .lex file for the requested locale.
func New(langDir string, opts ...Option) (*Lexis, error) {
	l := &Lexis{}
	if err := l.Load(langDir, opts...); err != nil {
		return nil, err
	}
	return l, nil
}

// Load loads a .lex file from langDir.
//
// If no locale is given it is detected from the environment. If the requested
// locale is not found, the fallback locale (default "en") is used. On failure
// the previous state is left untouched.
//
// Errors: *LexFileNotFoundError, *LexParseError.
func (l *Lexis) Load(langDir string, opts ...Option) error {
	l.reloadMu.Lock()
	defer l.reloadMu.Unlock()

	o := collect(opts)
	locale := detectLocale()
	if o.locale != nil {
		locale = *o.locale
	}
	return l.apply(
		langDir, locale,
		orDefault(o.fallback, defaultLocale),
		orDefault(o.name, defaultName),
	)
}

// Reload reloads the translations, optionally switching locale, fallback or
// entry-file name. Omitted options keep their current value. On failure the
// previous state is preserved and the error is returned.
func (l *Lexis) Reload(opts ...Option) error {
	l.reloadMu.Lock()
	defer l.reloadMu.Unlock()

	o := collect(opts)
	l.mu.RLock()
	langDir := l.langDir
	locale := orDefault(o.locale, l.locale)
	fallback := orDefault(o.fallback, l.fallbackLocale)
	name := orDefault(o.name, l.name)
	l.mu.RUnlock()
	return l.apply(langDir, locale, fallback, name)
}

// apply resolves and parses first, and commits only if both succeed, so a
// failure can never leave the engine half-loaded.
func (l *Lexis) apply(langDir, locale, fallback, name string) error {
	path, resolved, err := resolveFilepath(langDir, locale, fallback, name)
	if err != nil {
		return err
	}
	keys, raw, err := loadFile(path)
	if err != nil {
		return err
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	l.langDir = langDir
	l.locale = resolved
	l.fallbackLocale = fallback
	l.name = name
	l.filePath = path
	l.keys = keys
	l.rawTranslations = raw
	l.cacheTranslations = make(map[string]string)
	return nil
}

// Get returns the translation for key, formatted with args.
//
// Errors: *LexKeyNotFoundError, *LexFormatError.
func (l *Lexis) Get(key string, args ...any) (string, error) {
	template, found := l.cacheFetch(key)
	if !found {
		return "", &LexKeyNotFoundError{fmt.Sprintf("Key not found: '%s'", key)}
	}
	return format(template, args)
}

// GetOrDefault behaves like Get when the key exists. Otherwise it returns
// def, formatted with args when args are given.
func (l *Lexis) GetOrDefault(key, def string, args ...any) (string, error) {
	template, found := l.cacheFetch(key)
	if found {
		return format(template, args)
	}
	if len(args) > 0 {
		return format(def, args)
	}
	return def, nil
}

// Has reports whether key exists. It never touches the cache.
func (l *Lexis) Has(key string) bool {
	l.mu.RLock()
	defer l.mu.RUnlock()
	_, ok := l.rawTranslations[key]
	return ok
}

// Keys returns a snapshot of all keys, in file order.
func (l *Lexis) Keys() []string {
	l.mu.RLock()
	defer l.mu.RUnlock()
	return append([]string(nil), l.keys...)
}

// Len returns the number of keys. An empty or comment-only file gives 0.
func (l *Lexis) Len() int {
	l.mu.RLock()
	defer l.mu.RUnlock()
	return len(l.rawTranslations)
}

// Info returns a snapshot of the runtime state.
func (l *Lexis) Info() Info {
	l.mu.RLock()
	defer l.mu.RUnlock()
	return Info{
		Locale:         l.locale,
		FallbackLocale: l.fallbackLocale,
		LangDir:        l.langDir,
		Name:           l.name,
		Filepath:       l.filePath,
		Keys:           len(l.rawTranslations),
		CachedKeys:     len(l.cacheTranslations),
	}
}

// Clear empties the cache only. Use Reload to reread the file.
func (l *Lexis) Clear() {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.cacheTranslations = make(map[string]string)
}

// String implements fmt.Stringer for debugging.
func (l *Lexis) String() string { return fmt.Sprintf("Lexis(%+v)", l.Info()) }

// cacheFetch returns the unescaped value of key. The first access unescapes
// the raw value and stores it. The cache holds the value before formatting.
func (l *Lexis) cacheFetch(key string) (string, bool) {
	l.mu.RLock()
	value, ok := l.cacheTranslations[key]
	l.mu.RUnlock()
	if ok {
		return value, true
	}
	l.mu.Lock()
	defer l.mu.Unlock()
	// Re-check: another goroutine may have filled it, or reloaded.
	if value, ok = l.cacheTranslations[key]; ok {
		return value, true
	}
	raw, ok := l.rawTranslations[key]
	if !ok {
		return "", false
	}
	value = unescape(raw)
	l.cacheTranslations[key] = value
	return value, true
}

// ---------------------------------------------------------------------------
// Locale detection and file resolution
// ---------------------------------------------------------------------------

func isAlnum(s string) bool {
	if s == "" {
		return false
	}
	for i := 0; i < len(s); i++ {
		c := s[i]
		if !(c >= '0' && c <= '9' || c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z') {
			return false
		}
	}
	return true
}

func isName(s string) bool {
	if s == "" {
		return false
	}
	for i := 0; i < len(s); i++ {
		c := s[i]
		if !(c >= '0' && c <= '9' || c >= 'a' && c <= 'z' ||
			c >= 'A' && c <= 'Z' || c == '_' || c == '-') {
			return false
		}
	}
	return true
}

// normalizeLocale validates a code as {language} or {language}_{REGION}
// (either separator accepted) and returns its canonical form.
func normalizeLocale(code string) (string, bool) {
	i := strings.IndexAny(code, "_-")
	if i < 0 {
		if !isAlnum(code) {
			return "", false
		}
		return strings.ToLower(code), true
	}
	language, region := code[:i], code[i+1:]
	if !isAlnum(language) || !isAlnum(region) {
		return "", false // also rejects a second separator
	}
	return strings.ToLower(language) + "_" + strings.ToUpper(region), true
}

// detectLocale reads the system locale from LANG. It returns "en" for C,
// POSIX, empty, missing or garbage values.
func detectLocale() string {
	lang := os.Getenv("LANG")
	if i := strings.IndexAny(lang, ".@"); i >= 0 {
		lang = lang[:i]
	}
	lang = strings.TrimSpace(lang)
	if lang == "" || lang == "C" || lang == "POSIX" {
		return defaultLocale
	}
	parts := strings.Split(strings.ReplaceAll(lang, "-", "_"), "_")
	if len(parts) > 2 {
		// zh_Hans_CN -> zh_CN: keep only language and region
		parts = []string{parts[0], parts[len(parts)-1]}
	}
	locale, ok := normalizeLocale(strings.Join(parts, "_"))
	if !ok {
		return defaultLocale // a garbage LANG must not break loading
	}
	return locale
}

func isFile(path string) bool {
	info, err := os.Stat(path)
	return err == nil && info.Mode().IsRegular()
}

// resolveFilepath validates every input before touching the filesystem, then
// walks the resolution chain and stops at the first match:
//
//	es_VE.lex, es_VE/{name}.lex, es.lex, es/{name}.lex
//
// followed by the same steps for the fallback locale. It returns the absolute
// path and the code of the file actually found.
func resolveFilepath(langDir, locale, fallback, name string) (string, string, error) {
	var codes [2]string
	for i, code := range [2]string{locale, fallback} {
		normalized, ok := normalizeLocale(code)
		if !ok {
			return "", "", &LexFileNotFoundError{fmt.Sprintf("Invalid locale code: %q", code)}
		}
		codes[i] = normalized
	}
	if !isName(name) {
		return "", "", &LexFileNotFoundError{fmt.Sprintf("Invalid entry-file name: %q", name)}
	}

	for _, requested := range codes {
		candidates := []string{requested}
		if language, _, regional := strings.Cut(requested, "_"); regional {
			candidates = append(candidates, language)
		}
		for _, code := range candidates {
			for _, path := range [2]string{
				filepath.Join(langDir, code+".lex"),
				filepath.Join(langDir, code, name+".lex"),
			} {
				if !isFile(path) {
					continue
				}
				abs, err := filepath.Abs(path)
				if err != nil {
					return "", "", &LexFileNotFoundError{err.Error()}
				}
				return abs, code, nil
			}
		}
	}
	return "", "", &LexFileNotFoundError{fmt.Sprintf(
		"No .lex file found for locale '%s' (fallback '%s') in '%s'",
		codes[0], codes[1], langDir,
	)}
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------

var utf8BOM = []byte{0xEF, 0xBB, 0xBF}

// loadFile reads and validates the whole file. Escapes are NOT processed.
func loadFile(path string) ([]string, map[string]string, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		// Race condition: file deleted after resolve but before open
		return nil, nil, &LexFileNotFoundError{fmt.Sprintf("File not found: %s", path)}
	}
	data = bytes.TrimPrefix(data, utf8BOM) // only a leading BOM
	if !utf8.Valid(data) {
		return nil, nil, &LexParseError{fmt.Sprintf("Invalid UTF-8 in %s", path)}
	}

	text := string(data)
	raw := make(map[string]string)
	var keys []string
	for lineNum, rest := 1, text; rest != ""; lineNum++ {
		// One line with its LF, or a last line without one.
		// A lone CR is content.
		end := len(rest)
		if i := strings.IndexByte(rest, '\n'); i >= 0 {
			end = i + 1
		}
		line := rest[:end]
		rest = rest[end:]

		key, value, ok, err := parseLine(path, line, lineNum, raw)
		if err != nil {
			return nil, nil, err
		}
		if ok {
			raw[key] = value
			keys = append(keys, key)
		}
	}
	return keys, raw, nil
}

// parseLine parses one raw line (line ending included). It returns ok=false
// for empty lines and comments. Values are returned raw, without escapes.
func parseLine(
	path, rawLine string, lineNum int, seen map[string]string,
) (key, value string, ok bool, err error) {
	line := rawLine
	if strings.HasSuffix(line, "\n") {
		line = strings.TrimSuffix(line, "\n")
		line = strings.TrimSuffix(line, "\r") // only a CR directly before LF
	}
	trimmed := strings.TrimLeftFunc(line, unicode.IsSpace)
	if trimmed == "" || trimmed[0] == '#' {
		return "", "", false, nil
	}
	sep := strings.Index(line, "::")
	if sep < 0 {
		return "", "", false, &LexParseError{fmt.Sprintf(
			"Malformed line %d in %s: missing '::' separator", lineNum, path)}
	}
	key = strings.TrimSpace(line[:sep])
	if key == "" {
		return "", "", false, &LexParseError{fmt.Sprintf(
			"Malformed line %d in %s: empty key", lineNum, path)}
	}
	if _, dup := seen[key]; dup {
		return "", "", false, &LexParseError{fmt.Sprintf(
			"Duplicate key '%s' at line %d in %s", key, lineNum, path)}
	}
	// Left-trim only: trailing whitespace is part of the value.
	return key, strings.TrimLeftFunc(line[sep+2:], unicode.IsSpace), true, nil
}

// unescape processes escape sequences in one left-to-right pass. Replacement
// output is never scanned again, unknown sequences and a trailing backslash
// stay literal.
func unescape(value string) string {
	if strings.IndexByte(value, '\\') < 0 {
		return value
	}
	var out strings.Builder
	out.Grow(len(value))
	for i := 0; i < len(value); i++ {
		c := value[i]
		if c == '\\' && i+1 < len(value) {
			if r, ok := escapeOf(value[i+1]); ok {
				out.WriteByte(r)
				i++
				continue
			}
		}
		out.WriteByte(c)
	}
	return out.String()
}

func escapeOf(c byte) (byte, bool) {
	switch c {
	case '\\':
		return '\\', true
	case 'n':
		return '\n', true
	case 't':
		return '\t', true
	case 'r':
		return '\r', true
	case 'b':
		return '\b', true
	case 'v':
		return '\v', true
	case '"':
		return '"', true
	}
	return 0, false
}

// ---------------------------------------------------------------------------
// Lexis' own printf. It implements FORMAT_SPECIFIERS.md and never uses the
// fmt package to format values, because fmt differs in rounding, negative
// hexadecimal and float-to-string conversion.

// Placeholder limits (LEX_FORMAT_SPEC.md, section 7.7)
const (
	maxWidth         = 1024
	maxPrecision     = 15
	defaultPrecision = 6 // %f without a precision
	maxCodePoint     = 0x10FFFF
	float63          = 9223372036854775808.0 // 2^63, as a float64
)

// ---------------------------------------------------------------------------
// Placeholder grammar:  %[-][0][width][.precision]specifier
// ---------------------------------------------------------------------------

type placeholder struct {
	spec  byte // one of s d i f x o c, or '%' for "%%"
	left  bool
	zero  bool
	width int
	prec  int // -1 when absent
	end   int // index just after the placeholder
}

func at(s string, j int) byte {
	if j < len(s) {
		return s[j]
	}
	return 0 // past the end: matches nothing in the grammar
}

func isDigit(c byte) bool { return c >= '0' && c <= '9' }

// parsePlaceholder parses the placeholder that starts at format[i] == '%'.
// It reports false when the text does not match the grammar exactly, in
// which case the '%' is literal. Limits are checked while reading the digits,
// so a long digit sequence can never overflow.
func parsePlaceholder(f string, i int) (placeholder, bool) {
	j := i + 1
	if at(f, j) == '%' {
		return placeholder{spec: '%', end: j + 1}, true
	}
	p := placeholder{prec: -1}
	if at(f, j) == '-' {
		p.left = true
		j++
	}
	if at(f, j) == '0' {
		p.zero = true
		j++
	}
	for isDigit(at(f, j)) {
		p.width = p.width*10 + int(f[j]-'0')
		if p.width > maxWidth {
			return p, false
		}
		j++
	}
	if at(f, j) == '.' {
		j++
		if !isDigit(at(f, j)) {
			return p, false
		}
		p.prec = 0
		for isDigit(at(f, j)) {
			p.prec = p.prec*10 + int(f[j]-'0')
			if p.prec > maxPrecision {
				return p, false
			}
			j++
		}
	}
	spec := at(f, j)
	if strings.IndexByte("sdifxoc", spec) < 0 {
		return p, false
	}
	if p.prec >= 0 && spec != 'f' {
		return p, false // precision is valid only with f
	}
	if p.left {
		p.zero = false // "-" wins over "0"
	}
	p.spec = spec
	p.end = j + 1
	return p, true
}

// format applies the placeholders of an already unescaped template.
// Anything that is not a valid placeholder stays literal and consumes no
// argument. A substituted argument is never scanned again.
func format(template string, args []any) (string, error) {
	if strings.IndexByte(template, '%') < 0 {
		return template, nil
	}
	var out strings.Builder
	out.Grow(len(template) + 16)
	used := 0
	for i := 0; i < len(template); {
		next := strings.IndexByte(template[i:], '%')
		if next < 0 {
			out.WriteString(template[i:])
			break
		}
		out.WriteString(template[i : i+next])
		i += next

		ph, ok := parsePlaceholder(template, i)
		if !ok {
			out.WriteByte('%')
			i++
			continue
		}
		if ph.spec == '%' { // "%%" never consumes an argument
			out.WriteByte('%')
			i = ph.end
			continue
		}
		if used >= len(args) {
			return "", &LexFormatError{fmt.Sprintf("Missing argument for '%%%c'", ph.spec)}
		}
		text, err := render(ph, args[used])
		if err != nil {
			return "", err
		}
		used++
		out.WriteString(text)
		i = ph.end
	}
	return out.String(), nil
}

// ---------------------------------------------------------------------------
// Arguments
// ---------------------------------------------------------------------------

type kind uint8

const (
	kString kind = iota + 1
	kInt
	kFloat
)

// value is an argument reduced to the three types Lexis understands.
type value struct {
	kind kind
	i    int64
	f    float64
	s    string
}

// classify reduces an argument to a value. Booleans, nil, and every other
// type are rejected for every specifier, and so are unsigned integers that
// do not fit in a signed 64-bit integer.
func classify(arg any) (value, bool) {
	switch v := arg.(type) {
	case string:
		return value{kind: kString, s: v}, true
	case int:
		return value{kind: kInt, i: int64(v)}, true
	case int64:
		return value{kind: kInt, i: v}, true
	case float64:
		return value{kind: kFloat, f: v}, true
	case int8, int16, int32, uint8, uint16, uint32, float32, uint, uint64, uintptr:
		return classifyReflect(reflect.ValueOf(v))
	case nil, bool:
		return value{}, false
	}
	// Named types (type Count int, ...)
	return classifyReflect(reflect.ValueOf(arg))
}

func classifyReflect(rv reflect.Value) (value, bool) {
	switch rv.Kind() {
	case reflect.String:
		return value{kind: kString, s: rv.String()}, true
	case reflect.Int, reflect.Int8, reflect.Int16, reflect.Int32, reflect.Int64:
		return value{kind: kInt, i: rv.Int()}, true
	case reflect.Uint, reflect.Uint8, reflect.Uint16, reflect.Uint32,
		reflect.Uint64, reflect.Uintptr:
		if u := rv.Uint(); u <= math.MaxInt64 {
			return value{kind: kInt, i: int64(u)}, true
		}
	case reflect.Float32, reflect.Float64:
		return value{kind: kFloat, f: rv.Float()}, true
	}
	return value{}, false
}

func isPlainInt(s string) bool {
	if strings.HasPrefix(s, "-") {
		s = s[1:]
	}
	return s != "" && allDigits(s)
}

func allDigits(s string) bool {
	for i := 0; i < len(s); i++ {
		if !isDigit(s[i]) {
			return false
		}
	}
	return true
}

func isPlainDecimal(s string) bool {
	if strings.HasPrefix(s, "-") {
		s = s[1:]
	}
	whole, frac, hasFrac := strings.Cut(s, ".")
	if whole == "" || !allDigits(whole) {
		return false
	}
	return !hasFrac || (frac != "" && allDigits(frac))
}

// toInt converts to a signed 64-bit integer. The range is checked before
// converting, never after.
func toInt(v value) (int64, bool) {
	switch v.kind {
	case kInt:
		return v.i, true
	case kFloat:
		f := v.f
		if math.IsNaN(f) || math.IsInf(f, 0) || f != math.Trunc(f) ||
			f < -float63 || f >= float63 {
			return 0, false
		}
		return int64(f), true
	case kString:
		if !isPlainInt(v.s) {
			return 0, false
		}
		n, err := strconv.ParseInt(v.s, 10, 64) // fails on overflow
		return n, err == nil
	}
	return 0, false
}

// toFloat converts to a double. NaN, infinities and |x| >= 2^63 are errors.
func toFloat(v value) (float64, bool) {
	var x float64
	switch v.kind {
	case kInt:
		x = float64(v.i) // nearest double, ties to even
	case kFloat:
		x = v.f
	case kString:
		if !isPlainDecimal(v.s) {
			return 0, false
		}
		var err error
		if x, err = strconv.ParseFloat(v.s, 64); err != nil { // correctly rounded
			return 0, false
		}
	default:
		return 0, false
	}
	if math.IsNaN(x) || math.IsInf(x, 0) || math.Abs(x) >= float63 {
		return 0, false
	}
	return x, true
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

func render(ph placeholder, arg any) (string, error) {
	invalid := func() (string, error) {
		return "", &LexFormatError{fmt.Sprintf("Invalid argument %v for '%%%c'", arg, ph.spec)}
	}
	v, ok := classify(arg)
	if !ok {
		return invalid()
	}

	switch ph.spec {
	case 's':
		var text string
		switch v.kind {
		case kString:
			if !utf8.ValidString(v.s) {
				return invalid()
			}
			text = v.s
		case kInt:
			text = strconv.FormatInt(v.i, 10)
		default:
			x, ok := toFloat(v)
			if !ok {
				return invalid()
			}
			text = formatFloat(x, -1)
		}
		return pad(text, ph, false), nil

	case 'f':
		x, ok := toFloat(v)
		if !ok {
			return invalid()
		}
		return pad(formatFloat(x, ph.prec), ph, true), nil
	}

	// d i x o c share the same integer conversion
	n, ok := toInt(v)
	if !ok {
		return invalid()
	}
	switch ph.spec {
	case 'c':
		if n < 1 || n > maxCodePoint || (n >= 0xD800 && n <= 0xDFFF) {
			return invalid()
		}
		return pad(string(rune(n)), ph, false), nil
	case 'x':
		return pad(formatSigned(n, 16), ph, true), nil
	case 'o':
		return pad(formatSigned(n, 8), ph, true), nil
	}
	return pad(strconv.FormatInt(n, 10), ph, true), nil
}

// formatSigned writes sign and magnitude, lowercase, never two's complement.
func formatSigned(n int64, base int) string {
	if n < 0 {
		// uint64(-n) is also right for math.MinInt64
		return "-" + strconv.FormatUint(uint64(-n), base)
	}
	return strconv.FormatUint(uint64(n), base)
}

// pad pads to the minimum width, measured in code points. "-" left-aligns,
// "0" pads numbers with zeros after the sign, and nothing is ever truncated.
func pad(text string, ph placeholder, numeric bool) string {
	n := ph.width - utf8.RuneCountInString(text)
	switch {
	case n <= 0:
		return text
	case ph.left:
		return text + strings.Repeat(" ", n)
	case ph.zero && numeric:
		if text[0] == '-' {
			return "-" + strings.Repeat("0", n) + text[1:]
		}
		return strings.Repeat("0", n) + text
	}
	return strings.Repeat(" ", n) + text
}

// ---------------------------------------------------------------------------
// %f: exact fixed-point from the bits of the double
// ---------------------------------------------------------------------------

// u128 is an unsigned 128-bit integer. The largest intermediate value of %f
// is below 2^113.
type u128 struct{ hi, lo uint64 }

func (u u128) isZero() bool { return u.hi == 0 && u.lo == 0 }

func (u u128) inc() u128 {
	lo, carry := bits.Add64(u.lo, 1, 0)
	return u128{u.hi + carry, lo}
}

// shr shifts right by k, 0 < k < 128.
func (u u128) shr(k uint) u128 {
	if k >= 64 {
		return u128{0, u.hi >> (k - 64)}
	}
	return u128{u.hi >> k, u.lo>>k | u.hi<<(64-k)}
}

// bit returns bit n (0 or 1).
func (u u128) bit(n uint) uint64 {
	if n >= 64 {
		return u.hi >> (n - 64) & 1
	}
	return u.lo >> n & 1
}

func (u u128) divmod(d uint64) (u128, uint64) {
	qhi, rem := u.hi/d, u.hi%d
	qlo, rem := bits.Div64(rem, u.lo, d)
	return u128{qhi, qlo}, rem
}

// String writes the decimal digits.
func (u u128) String() string {
	if u.isZero() {
		return "0"
	}
	const chunk = 10_000_000_000_000_000_000 // 10^19
	var parts []uint64
	for !u.isZero() {
		var rem uint64
		u, rem = u.divmod(chunk)
		parts = append(parts, rem)
	}
	var b strings.Builder
	b.WriteString(strconv.FormatUint(parts[len(parts)-1], 10))
	for i := len(parts) - 2; i >= 0; i-- {
		digits := strconv.FormatUint(parts[i], 10)
		b.WriteString(strings.Repeat("0", 19-len(digits)))
		b.WriteString(digits)
	}
	return b.String()
}

var pow10 = [maxPrecision + 1]uint64{
	1, 10, 100, 1_000, 10_000, 100_000, 1_000_000, 10_000_000,
	100_000_000, 1_000_000_000, 10_000_000_000, 100_000_000_000,
	1_000_000_000_000, 10_000_000_000_000, 100_000_000_000_000,
	1_000_000_000_000_000,
}

// formatFloat writes x with exactly prec decimals. With prec < 0 it rounds to
// 6 decimals and strips trailing zeros and a trailing '.'.
func formatFloat(x float64, prec int) string {
	if prec >= 0 {
		return formatFixed(x, prec)
	}
	text := formatFixed(x, defaultPrecision)
	if strings.IndexByte(text, '.') >= 0 {
		text = strings.TrimRight(text, "0")
		text = strings.TrimSuffix(text, ".")
	}
	return text
}

// formatFixed rounds the exact binary value of x, ties away from zero, and
// never writes "-0". |x| must be below 2^63 and p at most maxPrecision.
func formatFixed(x float64, p int) string {
	b := math.Float64bits(x)
	negative := b>>63 != 0
	exponent := int(b >> 52 & 0x7FF)
	fraction := b & (1<<52 - 1)

	// |x| = m * 2^e, exactly
	m, e := fraction, -1074 // subnormal
	if exponent != 0 {
		m, e = fraction|1<<52, exponent-1075
	}

	var q u128 // |x| * 10^p, rounded
	scale := pow10[p]
	if e >= 0 {
		q.hi, q.lo = bits.Mul64(m<<uint(e), scale) // already an integer
	} else if k := uint(-e); k <= 110 { // beyond that q is 0
		hi, lo := bits.Mul64(m, scale)
		scaled := u128{hi, lo}
		q = scaled.shr(k)
		if scaled.bit(k-1) == 1 { // remainder >= half: a tie rounds up
			q = q.inc()
		}
	}

	digits := q.String()
	if len(digits) < p+1 {
		digits = strings.Repeat("0", p+1-len(digits)) + digits
	}
	body := digits
	if p > 0 {
		body = digits[:len(digits)-p] + "." + digits[len(digits)-p:]
	}
	if negative && !q.isZero() {
		return "-" + body
	}
	return body
}
