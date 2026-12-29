// Lexis.java - LEXIS Independent Translation Engine
// Official Java Runtime (Java 17+, no dependencies)

package lexis;

import java.io.IOException;
import java.math.BigDecimal;
import java.math.BigInteger;
import java.math.RoundingMode;
import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.InvalidPathException;
import java.nio.file.Path;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Loads .lex files and provides key based translation with printf-style
 * placeholders. Files are parsed eagerly on load(); escape sequences are
 * processed lazily on first access.
 */
public class Lexis {

    /** No .lex file for the locale or fallback, or an invalid input. */
    public static class LexFileNotFoundError extends RuntimeException {
        private static final long serialVersionUID = 1L;

        public LexFileNotFoundError(String message) { super(message); }
    }

    /** Key not in the loaded translations. */
    public static class LexKeyNotFoundError extends RuntimeException {
        private static final long serialVersionUID = 1L;

        public LexKeyNotFoundError(String message) { super(message); }
    }

    /** Malformed .lex file. */
    public static class LexParseError extends RuntimeException {
        private static final long serialVersionUID = 1L;

        public LexParseError(String message) { super(message); }
    }

    /** Missing argument, or an argument invalid for its specifier. */
    public static class LexFormatError extends RuntimeException {
        private static final long serialVersionUID = 1L;

        public LexFormatError(String message) { super(message); }
    }

    /** Snapshot of the runtime state. */
    public record Info(
            String locale,
            String fallbackLocale,
            String langDir,
            String name,
            String filepath,
            int keys,
            int cachedKeys
    ) {}

    private record Resolved(String locale, String filepath) {}

    // Swapped as a whole, so load() and reload() are atomic
    private record State(
            String langDir,
            String locale,
            String fallbackLocale,
            String name,
            String filepath,
            Map<String, String> rawTranslations,
            Map<String, String> cacheTranslations
    ) {}

    private static final String DEFAULT_LOCALE = "en";
    private static final String DEFAULT_NAME   = "main";

    private static final Pattern LOCALE_PATTERN = Pattern.compile("[A-Za-z0-9]+(?:[_-][A-Za-z0-9]+)?");
    private static final Pattern NAME_PATTERN   = Pattern.compile("[A-Za-z0-9_-]+");

    // %[-][0][width][.precision]specifier, or %%
    private static final Pattern PLACEHOLDER   = Pattern.compile("%(?:(%)|(-)?(0)?([0-9]+)?(?:\\.([0-9]+))?([sdifxoc]))");
    private static final Pattern PLAIN_INT     = Pattern.compile("-?[0-9]+");
    private static final Pattern PLAIN_DECIMAL = Pattern.compile("-?[0-9]+(?:\\.[0-9]+)?");

    private static final int MAX_WIDTH         = 1024;
    private static final int MAX_PRECISION     = 15;
    private static final int DEFAULT_PRECISION = 6;

    private static final BigInteger INT64_MIN = BigInteger.valueOf(Long.MIN_VALUE);
    private static final BigInteger INT64_MAX = BigInteger.valueOf(Long.MAX_VALUE);
    // %f accepts |value| below 2^63
    private static final BigDecimal FLOAT_LIMIT = new BigDecimal(BigInteger.ONE.shiftLeft(63));

    private volatile State state;

    public Lexis(String langDir) {
        this(langDir, null, null, null);
    }

    public Lexis(String langDir, String locale) {
        this(langDir, locale, null, null);
    }

    public Lexis(String langDir, String locale, String fallbackLocale) {
        this(langDir, locale, fallbackLocale, null);
    }

    public Lexis(
            String langDir,
            String locale,
            String fallbackLocale,
            String name
    ) {
        load(langDir, locale, fallbackLocale, name);
    }

    // ---------------------------------------------------------------- internal

    private String detectLocale() {
        String env = System.getenv("LANG");
        String lang = env == null ? "" : env.split("[.@]", 2)[0].strip();
        if (lang.isEmpty() || lang.equals("C") || lang.equals("POSIX")) {
            return DEFAULT_LOCALE;
        }
        String[] parts = lang.replace('-', '_').split("_", -1);
        if (parts.length > 2) {
            // zh_Hans_CN -> zh_CN: keep only language and region
            parts = new String[] {parts[0], parts[parts.length - 1]};
        }
        String code = String.join("_", parts);
        // A garbage LANG must not break loading
        return LOCALE_PATTERN.matcher(code).matches()
                ? normalize(code)
                : DEFAULT_LOCALE;
    }

    private static String normalize(String code) {
        String[] parts = code.replace('-', '_').split("_");
        String language = lower(parts[0]);
        return parts.length == 1 ? language : language + "_" + upper(parts[1]);
    }

    // Locale.ROOT: a Turkish system locale must not turn "I" into "ı"
    private static String lower(String text) {
        return text.toLowerCase(java.util.Locale.ROOT);
    }

    private static String upper(String text) {
        return text.toUpperCase(java.util.Locale.ROOT);
    }

    private Resolved resolveFilepath(
            String langDir,
            String locale,
            String fallbackLocale,
            String name
    ) {
        // Validate every input before touching the filesystem
        for (String code : new String[] {locale, fallbackLocale}) {
            if (code == null || !LOCALE_PATTERN.matcher(code).matches()) {
                throw new LexFileNotFoundError("Invalid locale code: " + code);
            }
        }
        if (!NAME_PATTERN.matcher(name).matches()) {
            throw new LexFileNotFoundError("Invalid entry-file name: " + name);
        }
        if (langDir == null) {
            throw new LexFileNotFoundError("Invalid language directory: null");
        }

        // In order: es_VE, then es, then the same for the fallback
        var codes = new LinkedHashSet<String>();
        for (String requested : new String[] {locale, fallbackLocale}) {
            String code = normalize(requested);
            codes.add(code);
            codes.add(code.split("_")[0]);
        }
        try {
            Path dir = Path.of(langDir);
            for (String code : codes) {
                for (Path path : List.of(
                        dir.resolve(code + ".lex"),
                        dir.resolve(code).resolve(name + ".lex"))) {
                    if (Files.isRegularFile(path)) {
                        return new Resolved(
                                code, path.toAbsolutePath().toString());
                    }
                }
            }
        } catch (InvalidPathException error) {
            throw new LexFileNotFoundError("Invalid language directory: " + langDir);
        }
        throw new LexFileNotFoundError(
                "No .lex file found for locale '" + locale + "' (fallback '" + fallbackLocale + "') in '" + langDir + "'");
    }

    /** Process escape sequences in a single left-to-right pass. */
    protected String unescape(String value) {
        var result = new StringBuilder(value.length());
        for (int i = 0; i < value.length(); i++) {
            char current = value.charAt(i);
            if (current == '\\' && i + 1 < value.length()) {
                String replacement = switch (value.charAt(i + 1)) {
                    case '\\' -> "\\";
                    case 'n'  -> "\n";
                    case 't'  -> "\t";
                    case 'r'  -> "\r";
                    case 'b'  -> "\b";
                    case 'v'  -> "\u000B";
                    case '"'  -> "\"";
                    default   -> null;
                };
                if (replacement != null) {
                    result.append(replacement);
                    i++;
                    continue;
                }
            }
            result.append(current);
        }
        return result.toString();
    }

    // Unicode whitespace, including no-break spaces
    private static boolean isSpace(char c) {
        return Character.isWhitespace(c) || Character.isSpaceChar(c) || c == '\u0085';
    }

    private static String trimLeft(String text) {
        int start = 0;
        while (start < text.length() && isSpace(text.charAt(start))) {
            start++;
        }
        return text.substring(start);
    }

    private static String trim(String text) {
        String result = trimLeft(text);
        int end = result.length();
        while (end > 0 && isSpace(result.charAt(end - 1))) {
            end--;
        }
        return result.substring(0, end);
    }

    // The line arrives without its line ending. Returns null when skipped
    private Map.Entry<String, String> parseLine(
            String line,
            int lineNum,
            String filepath,
            Map<String, String> rawTranslations
    ) {
        String content = trimLeft(line);
        if (content.isEmpty() || content.startsWith("#")) {
            return null;
        }
        String where = "line " + lineNum + " in " + filepath;
        int separator = line.indexOf("::");
        if (separator < 0) {
            throw new LexParseError(
                    "Malformed " + where + ": missing '::' separator");
        }
        String key = trim(line.substring(0, separator));
        if (key.isEmpty()) {
            throw new LexParseError("Malformed " + where + ": empty key");
        }
        if (rawTranslations.containsKey(key)) {
            throw new LexParseError("Duplicate key '" + key + "' at " + where);
        }
        return Map.entry(key, trimLeft(line.substring(separator + 2)));
    }

    private Map<String, String> loadFile(String filepath) {
        byte[] data;
        try {
            data = Files.readAllBytes(Path.of(filepath));
        } catch (IOException error) {
            throw new LexFileNotFoundError("File not found: " + filepath);
        }
        String text;
        try {
            // A new decoder reports invalid input instead of replacing it
            text = StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(data)).toString();
        } catch (CharacterCodingException error) {
            throw new LexParseError("Invalid UTF-8 in " + filepath);
        }
        if (text.startsWith("\uFEFF")) {
            text = text.substring(1);
        }
        var rawTranslations = new LinkedHashMap<String, String>();
        int start = 0;
        for (int lineNum = 1; start < text.length(); lineNum++) {
            int lf = text.indexOf('\n', start);
            int end = lf < 0 ? text.length() : lf;
            // A CR is removed only when it is directly before the LF
            if (lf > start && text.charAt(lf - 1) == '\r') {
                end--;
            }
            var entry = parseLine(text.substring(start, end), lineNum,
                    filepath, rawTranslations);
            if (entry != null) {
                rawTranslations.put(entry.getKey(), entry.getValue());
            }
            start = lf < 0 ? text.length() : lf + 1;
        }
        return rawTranslations;
    }

    private String cacheFetch(String key) {
        State current = state;
        if (key == null || !current.rawTranslations().containsKey(key)) {
            throw new LexKeyNotFoundError("Key not found: '" + key + "'");
        }
        return current.cacheTranslations().computeIfAbsent(
                key, k -> unescape(current.rawTranslations().get(k)));
    }

    // Lexis' own printf. Arguments are never scanned again
    private String format(String template, Object[] args) {
        var out         = new StringBuilder();
        Matcher matcher = PLACEHOLDER.matcher(template);
        int cursor      = 0;
        int used        = 0;
        int start;
        while ((start = template.indexOf('%', cursor)) >= 0) {
            out.append(template, cursor, start);
            // "%%", or a "%" that starts nothing valid, is a literal "%"
            if (!matcher.region(start, template.length()).lookingAt()) {
                out.append('%');
                cursor = start + 1;
                continue;
            }
            cursor = matcher.end();
            if (matcher.group(1) != null) {
                out.append('%');
                continue;
            }
            char spec = matcher.group(6).charAt(0);
            String precision = matcher.group(5);
            int width = bounded(matcher.group(4), MAX_WIDTH);
            int decimals = precision == null
                    ? DEFAULT_PRECISION
                    : bounded(precision, MAX_PRECISION);
            // Out of limits: stays literal and uses no argument
            if (width < 0 || decimals < 0 || (precision != null && spec != 'f')) {
                out.append(matcher.group());
                continue;
            }
            if (used >= args.length) {
                throw new LexFormatError("Missing argument for '%" + spec + "'");
            }
            String text = convert(
                    args[used++], spec, decimals, precision == null);
            pad(out, text, spec, matcher.group(2) != null,
                    matcher.group(3) != null, width);
        }
        return out.append(template.substring(cursor)).toString();
    }

    // Value of a digit run (null is 0), or -1 when it is above max
    private static int bounded(String digits, int max) {
        int value = 0;
        for (int i = 0; digits != null && i < digits.length(); i++) {
            value = value * 10 + (digits.charAt(i) - '0');
            if (value > max) {
                return -1;
            }
        }
        return value;
    }

    private static String convert(
            Object arg,
            char spec,
            int decimals,
            boolean stripZeros
    ) {
        if (spec == 's' && (arg instanceof String || arg instanceof Character)) {
            String text = arg.toString();
            // Unpaired surrogates cannot be encoded as UTF-8
            if (!StandardCharsets.UTF_8.newEncoder().canEncode(text)) {
                throw invalid(arg, spec);
            }
            return text;
        }
        boolean isFloat = arg instanceof Double || arg instanceof Float;
        if (spec == 'f' || (spec == 's' && isFloat)) {
            return formatFloat(arg, spec, decimals, stripZeros);
        }
        return formatInteger(arg, spec);
    }

    private static boolean isInteger(Object arg) {
        return arg instanceof Integer || arg instanceof Long
                || arg instanceof Short || arg instanceof Byte
                || arg instanceof BigInteger;
    }

    // The exact value of a supported argument. Booleans and null never are
    private static BigDecimal number(Object arg, char spec, Pattern strings) {
        if (isInteger(arg)) {
            return new BigDecimal(arg.toString());
        }
        if (arg instanceof Double || arg instanceof Float) {
            double value = ((Number) arg).doubleValue();
            if (Double.isFinite(value)) {
                return new BigDecimal(value);
            }
        }
        if (arg instanceof String text && strings.matcher(text).matches()) {
            return new BigDecimal(text);
        }
        throw invalid(arg, spec);
    }

    private static String formatFloat(
            Object arg,
            char spec,
            int decimals,
            boolean stripZeros
    ) {
        BigDecimal value = number(arg, spec, PLAIN_DECIMAL);
        // A decimal string is first rounded to the nearest double
        if (arg instanceof String text) {
            double parsed = Double.parseDouble(text);
            if (!Double.isFinite(parsed)) {
                throw invalid(arg, spec);
            }
            value = new BigDecimal(parsed);
        }
        if (value.abs().compareTo(FLOAT_LIMIT) >= 0) {
            throw invalid(arg, spec);
        }
        // BigDecimal has no negative zero, so "-0.00" cannot happen
        String text = value.setScale(decimals, RoundingMode.HALF_UP)
                .toPlainString();
        if (stripZeros && text.indexOf('.') >= 0) {
            int end = text.length();
            while (text.charAt(end - 1) == '0') {
                end--;
            }
            if (text.charAt(end - 1) == '.') {
                end--;
            }
            text = text.substring(0, end);
        }
        return text;
    }

    private static String formatInteger(Object arg, char spec) {
        BigDecimal value = number(arg, spec, PLAIN_INT);
        BigInteger integer;
        try {
            integer = value.toBigIntegerExact();
        } catch (ArithmeticException error) {
            throw invalid(arg, spec);
        }
        if (integer.compareTo(INT64_MIN) < 0 || integer.compareTo(INT64_MAX) > 0) {
            throw invalid(arg, spec);
        }
        long number = integer.longValue();
        if (spec == 'c') {
            if (number < 1 || number > Character.MAX_CODE_POINT || (number >= 0xD800 && number <= 0xDFFF)) {
                throw invalid(arg, spec);
            }
            return Character.toString((int) number);
        }
        // Long.toString keeps the sign: -42 in hex is "-2a"
        int radix = spec == 'x' ? 16 : spec == 'o' ? 8 : 10;
        return Long.toString(number, radix);
    }

    private static LexFormatError invalid(Object arg, char spec) {
        return new LexFormatError(
                "Invalid argument '" + arg + "' for '%" + spec + "'");
    }

    // Width counts code points. "-" wins over "0"; "0" is only for numbers
    private static void pad(
            StringBuilder out,
            String text,
            char spec,
            boolean left,
            boolean zero,
            int width
    ) {
        int missing = Math.max(0, width - text.codePointCount(0, text.length()));
        if (left) {
            out.append(text).append(" ".repeat(missing));
        } else if (zero && "dixof".indexOf(spec) >= 0) {
            int sign = text.startsWith("-") ? 1 : 0;
            out.append(text, 0, sign)
                    .append("0".repeat(missing))
                    .append(text.substring(sign));
        } else {
            out.append(" ".repeat(missing)).append(text);
        }
    }

    // ------------------------------------------------------------------ public

    /**
     * Load translations. A null locale is detected from LANG; a null
     * fallbackLocale is "en"; a null name is "main". On failure the previous
     * state is left untouched.
     */
    public synchronized void load(
            String langDir,
            String locale,
            String fallbackLocale,
            String name
    ) {
        String fallback = fallbackLocale == null ? DEFAULT_LOCALE : fallbackLocale;
        String entry = name == null ? DEFAULT_NAME : name;
        Resolved found = resolveFilepath(
                langDir,
                locale == null ? detectLocale() : locale,
                fallback,
                entry);
        state = new State(
                langDir,
                found.locale(),
                fallback,
                entry,
                found.filepath(),
                loadFile(found.filepath()),
                new ConcurrentHashMap<>());
    }

    public void load(String langDir) {
        load(langDir, null, null, null);
    }

    public void load(String langDir, String locale) {
        load(langDir, locale, null, null);
    }

    public void load(String langDir, String locale, String fallbackLocale) {
        load(langDir, locale, fallbackLocale, null);
    }

    /** Translation for key, with placeholders filled from args. */
    public String get(String key, Object... args) {
        // get("k", null) means one null argument
        return format(cacheFetch(key),
                args == null ? new Object[] {null} : args);
    }

    /** Like get(), or defaultValue when the key does not exist. */
    public String getOrDefault(String key, String defaultValue, Object... args) {
        Object[] values = args == null ? new Object[] {null} : args;
        String template;
        try {
            template = cacheFetch(key);
        } catch (LexKeyNotFoundError error) {
            return values.length == 0
                    ? defaultValue
                    : format(defaultValue, values);
        }
        return format(template, values);
    }

    /** Reload, keeping the current value of every null argument. */
    public synchronized void reload(
            String locale,
            String fallbackLocale,
            String name
    ) {
        State current = state;
        load(
                current.langDir(),
                locale == null ? current.locale() : locale,
                fallbackLocale == null
                        ? current.fallbackLocale()
                        : fallbackLocale,
                name == null ? current.name() : name);
    }

    public void reload() {
        reload(null, null, null);
    }

    public void reload(String locale) {
        reload(locale, null, null);
    }

    public void reload(String locale, String fallbackLocale) {
        reload(locale, fallbackLocale, null);
    }

    public boolean has(String key) {
        return key != null && state.rawTranslations().containsKey(key);
    }

    /** Snapshot of the keys, in file order. */
    public List<String> keys() {
        return List.copyOf(state.rawTranslations().keySet());
    }

    public int len() {
        return state.rawTranslations().size();
    }

    public Info info() {
        State current = state;
        return new Info(
                current.locale(),
                current.fallbackLocale(),
                current.langDir(),
                current.name(),
                current.filepath(),
                current.rawTranslations().size(),
                current.cacheTranslations().size());
    }

    /** Empty the cache of processed values. */
    public void clear() {
        state.cacheTranslations().clear();
    }

    @Override
    public String toString() {
        return "Lexis(" + info() + ")";
    }
}
