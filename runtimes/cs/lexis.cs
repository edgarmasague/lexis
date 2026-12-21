// Lexis.cs - LEXIS Independent Translation Engine
// Official C# Runtime
//
// Needs .NET 8 or later. No dependencies: the base class library only.
// Every string operation is ordinal and every number is formatted with the
// invariant culture, so the result never depends on the machine's locale.

#nullable enable

using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;

/// <summary>Raised when no .lex file is found for the requested locale.</summary>
public class LexFileNotFoundError : Exception
{
    public LexFileNotFoundError(string message) : base(message) { }
    public LexFileNotFoundError(string message, Exception inner) : base(message, inner) { }
}

/// <summary>Raised when a key is not found in the loaded .lex file.</summary>
public class LexKeyNotFoundError : Exception
{
    public LexKeyNotFoundError(string message) : base(message) { }
}

/// <summary>Raised when the .lex file contains malformed lines.</summary>
public class LexParseError : Exception
{
    public LexParseError(string message) : base(message) { }
    public LexParseError(string message, Exception inner) : base(message, inner) { }
}

/// <summary>
/// Raised for placeholder errors: a missing argument, or an argument that is
/// invalid for its specifier (type, range, %c code point...).
/// </summary>
public class LexFormatError : Exception
{
    public LexFormatError(string message) : base(message) { }
}

/// <summary>Snapshot of the runtime state, see <see cref="Lexis.Info"/>.</summary>
public sealed record LexInfo(
    string Locale,
    string FallbackLocale,
    string LangDir,
    string Name,
    string FilePath,
    int Keys,
    int CachedKeys);

/// <summary>
/// Lexis Engine.
/// Loads .lex files and provides key based translation with printf-style
/// placeholder support.
/// Loading strategy:
///   Eager - the entire file is parsed and validated on Load().
///   Lazy  - escape sequences are processed only on first access.
/// </summary>
public sealed class Lexis
{
    private const string DefaultLocale = "en";
    private const string DefaultName = "main";

    // Placeholder limits
    private const int MaxWidth = 1024;
    private const int MaxPrecision = 15;
    private const int WidthDigits = 4;      // digits of MaxWidth
    private const int PrecisionDigits = 2;  // digits of MaxPrecision
    private const int DefaultPrecision = 6; // %f without a precision

    // %f accepts |value| below 2^63
    private const double FloatLimit = 9223372036854775808.0;
    private const int MaxCodePoint = 0x10FFFF;

    private static readonly ulong[] Pow10 =
    {
        1UL, 10UL, 100UL, 1000UL, 10000UL, 100000UL, 1000000UL, 10000000UL,
        100000000UL, 1000000000UL, 10000000000UL, 100000000000UL,
        1000000000000UL, 10000000000000UL, 100000000000000UL,
        1000000000000000UL,
    };

    private readonly object _sync = new();
    // Serializes Load and Reload so that partial reloads are not lost
    private readonly object _reloadSync = new();
    private string _langDir = "";
    private string _locale = "";
    private string _fallbackLocale = DefaultLocale;
    private string _name = DefaultName;
    private string _filepath = "";
    private Dictionary<string, string> _rawTranslations = new(StringComparer.Ordinal);
    private Dictionary<string, string> _cacheTranslations = new(StringComparer.Ordinal);

    /// <summary>
    /// Initialize Lexis with a language directory and optional locale.
    /// </summary>
    /// <param name="langDir">Directory containing .lex files.</param>
    /// <param name="locale">Locale code. Auto-detected from $LANG if null.</param>
    /// <param name="fallbackLocale">Fallback locale code. Default is "en".</param>
    /// <param name="name">Entry-file name for the directory layout. Default is "main".</param>
    public Lexis(
        string langDir,
        string? locale = null,
        string? fallbackLocale = null,
        string? name = null)
    {
        Load(langDir, locale, fallbackLocale, name);
    }

    // ------------- Internal functions -------------------------

    private static bool IsDigit(char c) => c >= '0' && c <= '9';

    private static bool IsAlnum(char c) =>
        IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');

    // The same set of whitespace as Python's str.strip(), which the
    // reference runtime uses.
    private static bool IsSpace(char c) =>
        (c >= '\u0009' && c <= '\u000D') || (c >= '\u001C' && c <= '\u0020')
        || c == '\u0085' || c == '\u00A0' || c == '\u1680'
        || (c >= '\u2000' && c <= '\u200A')
        || c == '\u2028' || c == '\u2029' || c == '\u202F' || c == '\u205F'
        || c == '\u3000';

    private static string Strip(string s) => StripEnd(StripStart(s));

    private static string StripStart(string s)
    {
        int i = 0;
        while (i < s.Length && IsSpace(s[i])) i++;
        return s.Substring(i);
    }

    private static string StripEnd(string s)
    {
        int n = s.Length;
        while (n > 0 && IsSpace(s[n - 1])) n--;
        return s.Substring(0, n);
    }

    /// <summary>
    /// Validates a locale code ({language} or {language}{-|_}{REGION}, letters
    /// and digits only) and returns it normalized as "language" or
    /// "language_REGION". Null when the code is invalid.
    /// </summary>
    private static string? NormalizeLocale(string? code)
    {
        if (code == null || code.Length == 0) return null;
        int sep = -1;
        for (int i = 0; i < code.Length; i++)
        {
            char c = code[i];
            if (c == '_' || c == '-')
            {
                // second separator, or nothing before / after it
                if (sep != -1 || i == 0 || i == code.Length - 1) return null;
                sep = i;
            }
            else if (!IsAlnum(c))
            {
                return null;
            }
        }
        if (sep == -1) return code.ToLowerInvariant();
        return code.Substring(0, sep).ToLowerInvariant() + "_"
             + code.Substring(sep + 1).ToUpperInvariant();
    }

    private static bool IsValidName(string? name)
    {
        if (string.IsNullOrEmpty(name)) return false;
        foreach (char c in name)
        {
            if (!IsAlnum(c) && c != '_' && c != '-') return false;
        }
        return true;
    }

    /// <summary>
    /// Safely detect the system locale from the LANG environment variable.
    /// </summary>
    /// <returns>"language" or "language_REGION" (e.g. "en", "es_VE").</returns>
    private static string DetectLocale()
    {
        string lang = Environment.GetEnvironmentVariable("LANG") ?? "";
        int cut = lang.IndexOfAny(new[] { '.', '@' });
        if (cut >= 0) lang = lang.Substring(0, cut);
        lang = Strip(lang);
        // Handle C, POSIX, or missing LANG
        if (lang.Length == 0 || lang == "C" || lang == "POSIX") return DefaultLocale;

        string[] parts = lang.Replace('-', '_').Split('_');
        if (parts.Length > 2)
        {
            // zh_Hans_CN -> zh_CN: keep only language and region
            parts = new[] { parts[0], parts[parts.Length - 1] };
        }
        foreach (string part in parts)
        {
            if (part.Length == 0) return DefaultLocale;  // a garbage LANG must not break loading
            foreach (char c in part)
            {
                if (!IsAlnum(c)) return DefaultLocale;
            }
        }
        if (parts.Length == 1) return parts[0].ToLowerInvariant();
        return parts[0].ToLowerInvariant() + "_" + parts[1].ToUpperInvariant();
    }

    /// <summary>
    /// Resolve the .lex file path after validating and normalizing the inputs.
    ///   Regional locale (es_VE):  es_VE.lex, es_VE/{name}.lex, es.lex, es/{name}.lex
    ///   Language-only (es):       es.lex, es/{name}.lex
    /// The same steps are then applied to fallbackLocale.
    /// </summary>
    /// <returns>The absolute path and the code of the file actually found.</returns>
    /// <exception cref="LexFileNotFoundError">
    /// If an input is invalid (before touching the filesystem) or no file is found.
    /// </exception>
    private static (string Path, string Locale) ResolveFilepath(
        string langDir, string? locale, string? fallbackLocale, string? name)
    {
        // Validate and normalize every input before touching the filesystem
        string? first = NormalizeLocale(locale);
        if (first == null)
            throw new LexFileNotFoundError($"Invalid locale code: '{locale}'");
        string? second = NormalizeLocale(fallbackLocale);
        if (second == null)
            throw new LexFileNotFoundError($"Invalid locale code: '{fallbackLocale}'");
        if (!IsValidName(name))
            throw new LexFileNotFoundError($"Invalid entry-file name: '{name}'");
        if (langDir == null)
            throw new LexFileNotFoundError("Invalid language directory: null");

        // Every place to look, in order: es_VE, then es, then the fallback
        foreach (string requested in new[] { first, second })
        {
            int under = requested.IndexOf('_');
            string language = under < 0 ? requested : requested.Substring(0, under);
            var codes = under < 0 ? new[] { requested } : new[] { requested, language };
            foreach (string code in codes)
            {
                foreach (string candidate in new[]
                {
                    System.IO.Path.Combine(langDir, code + ".lex"),
                    System.IO.Path.Combine(langDir, code, name + ".lex"),
                })
                {
                    if (File.Exists(candidate))
                        return (System.IO.Path.GetFullPath(candidate), code);
                }
            }
        }
        throw new LexFileNotFoundError(
            $"No .lex file found for locale '{first}' (fallback '{second}') in '{langDir}'");
    }

    /// <summary>
    /// Process escape sequences in values: \n \t \\ \" \r \b \v.
    /// Unknown sequences and a trailing backslash stay literal.
    /// </summary>
    private static string Unescape(string value)
    {
        var result = new StringBuilder(value.Length);
        int i = 0;
        while (i < value.Length)
        {
            // Check for backslash followed by another character
            if (value[i] == '\\' && i + 1 < value.Length)
            {
                char mapped = value[i + 1] switch
                {
                    '\\' => '\\',
                    'n' => '\n',
                    't' => '\t',
                    'r' => '\r',
                    'b' => '\b',
                    'v' => '\v',
                    '"' => '"',
                    _ => '\0',
                };
                if (mapped != '\0')
                {
                    result.Append(mapped);
                    i += 2;
                    continue;
                }
            }
            result.Append(value[i]);
            i++;
        }
        return result.ToString();
    }

    /// <summary>
    /// Parse a single line from a .lex file and add it to <paramref name="table"/>.
    /// Empty lines and comments are skipped. Values are stored raw.
    /// </summary>
    /// <exception cref="LexParseError">On malformed lines or duplicates.</exception>
    private static void ParseLine(
        string rawLine, int lineNum, string filepath, Dictionary<string, string> table)
    {
        string line = rawLine;
        // Remove the line ending: an LF, and a CR directly before it
        if (line.EndsWith('\n'))
        {
            line = line.Substring(0, line.Length - 1);
            if (line.EndsWith('\r')) line = line.Substring(0, line.Length - 1);
        }
        // Skip empty lines or comments
        string trimmed = StripStart(line);
        if (trimmed.Length == 0 || trimmed[0] == '#') return;
        // Every valid entry must contain the separator
        int sep = line.IndexOf("::", StringComparison.Ordinal);
        if (sep < 0)
            throw new LexParseError(
                $"Malformed line {lineNum} in {filepath}: missing '::' separator");
        // Split on the first occurrence of the separator
        string key = Strip(line.Substring(0, sep));
        // Key cannot be empty after trimming
        if (key.Length == 0)
            throw new LexParseError($"Malformed line {lineNum} in {filepath}: empty key");
        // Duplicate keys are not allowed
        if (table.ContainsKey(key))
            throw new LexParseError($"Duplicate key '{key}' at line {lineNum} in {filepath}");
        table[key] = StripStart(line.Substring(sep + 2));
    }

    /// <summary>
    /// Load and parse the entire .lex file into a new table.
    /// </summary>
    /// <exception cref="LexFileNotFoundError">If the file disappears during load.</exception>
    /// <exception cref="LexParseError">If the file is not valid UTF-8 or is malformed.</exception>
    private static Dictionary<string, string> LoadFile(string filepath)
    {
        byte[] data;
        try
        {
            data = File.ReadAllBytes(filepath);
        }
        catch (Exception error) when (error is IOException || error is UnauthorizedAccessException)
        {
            // Race condition: file deleted after resolve but before open
            throw new LexFileNotFoundError($"File not found: {filepath}", error);
        }
        string text;
        try
        {
            text = new UTF8Encoding(false, true).GetString(data);
        }
        catch (DecoderFallbackException error)
        {
            throw new LexParseError($"Invalid UTF-8 in {filepath}: {error.Message}", error);
        }
        // A leading BOM is removed (and only a leading one)
        int start = (data.Length >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) ? 1 : 0;

        var table = new Dictionary<string, string>(StringComparer.Ordinal);
        int lineNum = 0;
        int pos = start;
        while (pos < text.Length)
        {
            // One line with its LF, or a last line without one. A lone CR is content.
            int nl = text.IndexOf('\n', pos);
            int end = nl < 0 ? text.Length : nl + 1;
            lineNum++;
            ParseLine(text.Substring(pos, end - pos), lineNum, filepath, table);
            pos = end;
        }
        return table;
    }

    /// <summary>
    /// Fetch the unescaped value, processing escapes on the first access.
    /// </summary>
    /// <exception cref="LexKeyNotFoundError">If the key is not found.</exception>
    private string CacheFetch(string key)
    {
        lock (_sync)
        {
            if (key == null || !_rawTranslations.TryGetValue(key, out string? raw))
                throw new LexKeyNotFoundError($"Key not found: '{key}'");
            if (!_cacheTranslations.TryGetValue(key, out string? value))
            {
                value = Unescape(raw);
                _cacheTranslations[key] = value;
            }
            return value;
        }
    }

    // ----------------- Argument conversion --------------------

    private enum Kind { Invalid, Str, Int, Float }

    // Booleans, null, char, decimal and integers beyond 64 bits are never valid.
    private static Kind Classify(object? arg, out long integer, out double number)
    {
        integer = 0;
        number = 0;
        switch (arg)
        {
            case string:
                return Kind.Str;
            case sbyte or byte or short or ushort or int or uint or long:
                integer = Convert.ToInt64(arg, CultureInfo.InvariantCulture);
                return Kind.Int;
            case ulong big when big <= long.MaxValue:
                integer = (long)big;
                return Kind.Int;
            case float f:
                number = f;
                return Kind.Float;
            case double d:
                number = d;
                return Kind.Float;
            default:
                return Kind.Invalid;
        }
    }

    // Strict plain integer: -?[0-9]+ that fits a signed 64-bit integer.
    private static bool ParsePlainInt(string s, out long value)
    {
        value = 0;
        int i = 0;
        bool negative = s.Length > 0 && s[0] == '-';
        if (negative) i++;
        if (i >= s.Length) return false;
        ulong limit = negative ? 9223372036854775808UL : 9223372036854775807UL;
        ulong magnitude = 0;
        for (; i < s.Length; i++)
        {
            if (!IsDigit(s[i])) return false;
            ulong digit = (ulong)(s[i] - '0');
            if (magnitude > (limit - digit) / 10) return false;  // outside the 64-bit range
            magnitude = magnitude * 10 + digit;
        }
        value = negative ? (long)(0UL - magnitude) : (long)magnitude;
        return true;
    }

    // Strict decimal string: -?[0-9]+(\.[0-9]+)?
    private static bool IsPlainDecimal(string s)
    {
        int i = 0;
        if (i < s.Length && s[i] == '-') i++;
        int digits = 0;
        while (i < s.Length && IsDigit(s[i])) { i++; digits++; }
        if (digits == 0) return false;
        if (i < s.Length && s[i] == '.')
        {
            i++;
            digits = 0;
            while (i < s.Length && IsDigit(s[i])) { i++; digits++; }
            if (digits == 0) return false;
        }
        return i == s.Length;
    }

    // Any argument -> 64-bit integer, with the %d rules.
    private static bool ToInt64(object? arg, out long value)
    {
        value = 0;
        switch (Classify(arg, out long integer, out double number))
        {
            case Kind.Int:
                value = integer;
                return true;
            case Kind.Float:
                // NaN fails the comparisons; the range keeps the cast defined
                if (!(number >= -FloatLimit && number < FloatLimit)) return false;
                if ((double)(long)number != number) return false;  // not integral
                value = (long)number;
                return true;
            case Kind.Str:
                return ParsePlainInt((string)arg!, out value);
            default:
                return false;
        }
    }

    /// <summary>
    /// Text for %f, and %s with a float. Rounds half away from zero against
    /// the exact binary value. Null for an invalid argument.
    /// </summary>
    private static string? FormatFloat(object? arg, int decimals, bool stripZeros)
    {
        bool negative;
        ulong ip;           // integer part
        ulong frac = 0;     // fraction digits, `decimals` of them
        Kind kind = Classify(arg, out long integer, out double number);

        if (kind == Kind.Int)
        {
            if (integer == long.MinValue) return null;  // |value| must be below 2^63
            negative = integer < 0;
            ip = negative ? (ulong)(-integer) : (ulong)integer;
        }
        else
        {
            if (kind == Kind.Str)
            {
                string s = (string)arg!;
                if (!IsPlainDecimal(s)) return null;
                number = double.Parse(s, NumberStyles.Float, CultureInfo.InvariantCulture);
            }
            else if (kind != Kind.Float)
            {
                return null;
            }
            if (!(number > -FloatLimit && number < FloatLimit)) return null;  // NaN, Infinity, too big

            ulong bits = BitConverter.DoubleToUInt64Bits(number);
            negative = (bits >> 63) != 0;
            int exp2 = (int)((bits >> 52) & 0x7FF);
            ulong mant = bits & 0xFFFFFFFFFFFFFUL;
            if (exp2 == 0)
            {
                exp2 = -1074;  // subnormal
            }
            else
            {
                mant |= 1UL << 52;
                exp2 -= 1075;
            }
            if (exp2 >= 0)
            {
                ip = mant << exp2;  // below 2^63, no fraction
            }
            else
            {
                int shift = -exp2;
                ip = shift >= 64 ? 0 : mant >> shift;
                if (shift < 104)
                {
                    ulong part = shift >= 64 ? mant : mant & ((1UL << shift) - 1);
                    UInt128 scaled = (UInt128)part * Pow10[decimals];
                    UInt128 rest = scaled & ((UInt128.One << shift) - 1);
                    frac = (ulong)(scaled >> shift);
                    if (rest >= (UInt128.One << (shift - 1))) frac++;  // half away from zero
                }  // else: below 0.5 -> 0
            }
            if (frac >= Pow10[decimals])
            {
                frac -= Pow10[decimals];
                ip++;
            }
        }

        // A negative value that rounds to zero has no minus sign
        if (negative && ip == 0 && frac == 0) negative = false;
        var text = new StringBuilder();
        if (negative) text.Append('-');
        text.Append(ip.ToString(CultureInfo.InvariantCulture));
        if (decimals > 0)
        {
            text.Append('.');
            text.Append(frac.ToString(CultureInfo.InvariantCulture).PadLeft(decimals, '0'));
            if (stripZeros)
            {
                string stripped = text.ToString().TrimEnd('0');
                if (stripped.EndsWith('.')) stripped = stripped.Substring(0, stripped.Length - 1);
                return stripped;
            }
        }
        return text.ToString();
    }

    /// <summary>
    /// Text for %d %i %x %o %c, and %s with an integer. Null for an invalid argument.
    /// </summary>
    private static string? FormatInteger(object? arg, char spec)
    {
        if (!ToInt64(arg, out long value)) return null;
        if (spec == 'c')
        {
            if (value < 1 || value > MaxCodePoint || (value >= 0xD800 && value <= 0xDFFF))
                return null;  // invalid code point
            return char.ConvertFromUtf32((int)value);
        }
        ulong magnitude = value < 0 ? 0UL - (ulong)value : (ulong)value;  // safe for long.MinValue
        string digits;
        if (spec == 'x')
        {
            digits = magnitude.ToString("x", CultureInfo.InvariantCulture);
        }
        else if (spec == 'o')
        {
            var octal = new StringBuilder();
            do { octal.Insert(0, (char)('0' + (int)(magnitude & 7))); magnitude >>= 3; }
            while (magnitude != 0);
            digits = octal.ToString();
        }
        else
        {
            digits = magnitude.ToString(CultureInfo.InvariantCulture);
        }
        // %x and %o are signed magnitude, never two's complement
        return value < 0 ? "-" + digits : digits;
    }

    // True when the string is valid text: no lone surrogates (the C# way to
    // say "not valid UTF-8").
    private static bool IsValidText(string s)
    {
        for (int i = 0; i < s.Length; i++)
        {
            if (char.IsHighSurrogate(s[i]))
            {
                if (i + 1 >= s.Length || !char.IsLowSurrogate(s[i + 1])) return false;
                i++;
            }
            else if (char.IsLowSurrogate(s[i]))
            {
                return false;
            }
        }
        return true;
    }

    // Width counts code points, not UTF-16 units or grapheme clusters.
    private static int CountCodePoints(string s)
    {
        int count = 0;
        for (int i = 0; i < s.Length; i++)
        {
            if (char.IsHighSurrogate(s[i]) && i + 1 < s.Length && char.IsLowSurrogate(s[i + 1])) i++;
            count++;
        }
        return count;
    }

    // Pad the text to its width. "-" wins over "0", and "0" only applies to numbers.
    private static string PadText(string text, char spec, bool left, bool zero, int width)
    {
        int pad = width - CountCodePoints(text);
        if (pad <= 0) return text;
        if (left) return text + new string(' ', pad);
        if (zero && "dixof".IndexOf(spec) >= 0)
        {
            int sign = text.StartsWith('-') ? 1 : 0;
            return text.Substring(0, sign) + new string('0', pad) + text.Substring(sign);
        }
        return new string(' ', pad) + text;
    }

    // Digits read as a limited number: false when longer than maxDigits once
    // leading zeros are dropped, or above max (never overflows).
    private static bool LimitedNumber(string digits, int maxDigits, int max, out int value)
    {
        value = 0;
        string significant = digits.TrimStart('0');
        if (significant.Length > maxDigits) return false;
        foreach (char c in significant) value = value * 10 + (c - '0');
        return value <= max;
    }

    /// <summary>
    /// Lexis' own printf: apply placeholders to an unescaped template.
    /// Anything that is not a valid placeholder stays literal and uses no
    /// argument. Arguments are never scanned again.
    /// </summary>
    /// <exception cref="LexFormatError">If an argument is missing or invalid for its specifier.</exception>
    private static string Format(string template, object?[] args)
    {
        var output = new StringBuilder(template.Length + 16);
        int cursor = 0;
        int used = 0;
        while (true)
        {
            // Copy everything up to the next "%"
            int start = template.IndexOf('%', cursor);
            if (start < 0)
            {
                output.Append(template, cursor, template.Length - cursor);
                return output.ToString();
            }
            output.Append(template, cursor, start - cursor);

            // %[-][0][width][.precision]specifier, or %%
            int p = start + 1;
            if (p < template.Length && template[p] == '%')
            {
                output.Append('%');
                cursor = p + 1;
                continue;
            }
            bool left = p < template.Length && template[p] == '-';
            if (left) p++;
            bool zero = p < template.Length && template[p] == '0';
            if (zero) p++;
            int widthStart = p;
            while (p < template.Length && IsDigit(template[p])) p++;
            string widthDigits = template.Substring(widthStart, p - widthStart);
            bool hasPrecision = false;
            string precisionDigits = "";
            if (p + 1 < template.Length && template[p] == '.' && IsDigit(template[p + 1]))
            {
                hasPrecision = true;
                int precisionStart = ++p;
                while (p < template.Length && IsDigit(template[p])) p++;
                precisionDigits = template.Substring(precisionStart, p - precisionStart);
            }
            char spec = p < template.Length ? template[p] : '\0';
            if (spec == '\0' || "sdifxoc".IndexOf(spec) < 0)
            {
                // A "%" that starts nothing valid is a literal "%"
                output.Append('%');
                cursor = start + 1;
                continue;
            }
            cursor = p + 1;

            // Out of limits: stays literal and uses no argument
            bool tooWide = !LimitedNumber(widthDigits, WidthDigits, MaxWidth, out int width);
            int precision = DefaultPrecision;
            bool badPrecision = hasPrecision && (spec != 'f'
                || !LimitedNumber(precisionDigits, PrecisionDigits, MaxPrecision, out precision));
            if (tooWide || badPrecision)
            {
                output.Append(template, start, cursor - start);
                continue;
            }

            // The argument
            if (used >= args.Length)
                throw new LexFormatError($"Missing argument for '%{spec}'");
            object? arg = args[used++];

            // Convert it to text. Null means "invalid argument for this specifier"
            string? text;
            Kind kind = Classify(arg, out _, out _);
            if (kind == Kind.Invalid)
            {
                text = null;                      // bool, null and unsupported types
            }
            else if (spec == 's' && kind == Kind.Str)
            {
                text = IsValidText((string)arg!) ? (string)arg! : null;
            }
            else if (spec == 'f' || (spec == 's' && kind == Kind.Float))
            {
                text = FormatFloat(arg, precision, !hasPrecision);
            }
            else
            {
                text = FormatInteger(arg, spec);  // %d %i %x %o %c, and %s with an integer
            }
            if (text == null)
                throw new LexFormatError($"Invalid argument {used} ({arg ?? "null"}) for '%{spec}'");
            output.Append(PadText(text, spec, left, zero, width));
        }
    }

    // ------------------ Public API --------------------

    /// <summary>
    /// Load a .lex file from the given directory. Atomic: if it fails, the
    /// previous state is kept.
    /// </summary>
    /// <param name="langDir">Directory containing .lex files.</param>
    /// <param name="locale">Locale code. Auto-detected if null ("" is invalid).</param>
    /// <param name="fallbackLocale">Fallback locale code. Default is "en".</param>
    /// <param name="name">Entry-file name for the directory layout. Default is "main".</param>
    /// <exception cref="LexFileNotFoundError">If no suitable file is found or an input is invalid.</exception>
    /// <exception cref="LexParseError">If the file is malformed.</exception>
    public void Load(
        string langDir, string? locale = null, string? fallbackLocale = null, string? name = null)
    {
        lock (_reloadSync)
        {
            fallbackLocale ??= DefaultLocale;
            name ??= DefaultName;
            locale ??= DetectLocale();  // only null auto-detects; "" is invalid
            var (filepath, resolved) = ResolveFilepath(langDir, locale, fallbackLocale, name);
            Dictionary<string, string> table = LoadFile(filepath);
            lock (_sync)
            {
                _langDir = langDir;
                _locale = resolved;
                _fallbackLocale = fallbackLocale;
                _name = name;
                _filepath = filepath;
                _rawTranslations = table;
                _cacheTranslations = new Dictionary<string, string>(StringComparer.Ordinal);
            }
        }
    }

    /// <summary>
    /// Get a translation by key with optional printf style format.
    /// </summary>
    /// <param name="key">Translation key.</param>
    /// <param name="args">Values for placeholders (%s, %d, etc.).</param>
    /// <exception cref="LexKeyNotFoundError">If the key doesn't exist.</exception>
    /// <exception cref="LexFormatError">
    /// If an argument is missing or can't be coerced to the type its placeholder needs.
    /// </exception>
    public string Get(string key, params object?[] args) =>
        Format(CacheFetch(key), args ?? Array.Empty<object?>());

    /// <summary>
    /// Get a translation or return a default value if the key is not found.
    /// The arguments are applied to <paramref name="defaultValue"/> only when the
    /// key is missing and there are arguments.
    /// </summary>
    public string GetOrDefault(string key, string defaultValue, params object?[] args)
    {
        args ??= Array.Empty<object?>();
        string template;
        try { template = CacheFetch(key); }
        catch (LexKeyNotFoundError)
        {
            return args.Length > 0 ? Format(defaultValue, args) : defaultValue;
        }
        return Format(template, args);
    }

    /// <summary>
    /// Reload translations, optionally switching locale. Preserves the
    /// previous state on failure.
    /// </summary>
    /// <param name="locale">New locale code. Null keeps the current one (it does NOT trigger auto-detection).</param>
    /// <param name="fallbackLocale">New fallback locale code, or null to keep the previous.</param>
    /// <param name="name">New entry-file name, or null to keep the current one.</param>
    public void Reload(string? locale = null, string? fallbackLocale = null, string? name = null)
    {
        // Load is atomic, so a failure leaves the previous state untouched
        lock (_reloadSync)
            Load(_langDir, locale ?? _locale, fallbackLocale ?? _fallbackLocale, name ?? _name);
    }

    /// <summary>
    /// Whether the key exists. Never throws and never touches the cache.
    /// </summary>
    public bool Has(string key)
    {
        lock (_sync) return key != null && _rawTranslations.ContainsKey(key);
    }

    /// <summary>All available translation keys, as a snapshot (in file order).</summary>
    public string[] Keys()
    {
        lock (_sync)
        {
            var keys = new string[_rawTranslations.Count];
            _rawTranslations.Keys.CopyTo(keys, 0);
            return keys;
        }
    }

    /// <summary>The number of loaded keys. An empty or comment-only file gives 0.</summary>
    public int Len() => Count;

    /// <summary>The number of loaded keys.</summary>
    public int Count
    {
        get { lock (_sync) return _rawTranslations.Count; }
    }

    /// <summary>A snapshot of the runtime state.</summary>
    public LexInfo Info()
    {
        lock (_sync)
        {
            return new LexInfo(
                _locale, _fallbackLocale, _langDir, _name, _filepath,
                _rawTranslations.Count, _cacheTranslations.Count);
        }
    }

    /// <summary>
    /// Clear the escape cache. Translations and all other state are kept;
    /// use Reload() to reread the file.
    /// </summary>
    public void Clear()
    {
        lock (_sync) _cacheTranslations = new Dictionary<string, string>(StringComparer.Ordinal);
    }

    public override string ToString() => $"Lexis({Info()})";
}
