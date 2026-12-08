#include "core/xml_reader.h"

#include <algorithm>
#include <array>
#include <optional>

#include "core/python_text.h"
#include "core/xml_encoding_tables.h"
#include "core/xml_name_tables.h"

namespace geolabeller {

namespace {

// What a byte is to the tokeniser (expat's byte types).
enum class BT : unsigned char {
    nonxml, malform, lt, amp, rsqb, lead2, lead3, lead4, trail, cr, lf, gt,
    quot, apos, equals, quest, excl, sol, semi, num, lsqb, s, nmstrt, colon,
    hex, digit, name, minus, other, percnt, lpar, rpar, ast, plus, comma,
    verbar,
};

constexpr std::array<BT, 128> kAsciiTypes = [] {
    std::array<BT, 128> types{};
    for (BT& type : types) type = BT::nonxml;
    const auto set = [&types](char c, BT type) {
        types[static_cast<size_t>(c)] = type;
    };
    for (char c = 0x20; c < 0x7F; ++c) set(c, BT::other);
    set(0x7F, BT::other);
    set('\t', BT::s);
    set('\n', BT::lf);
    set('\r', BT::cr);
    set(' ', BT::s);
    set('!', BT::excl);
    set('"', BT::quot);
    set('#', BT::num);
    set('%', BT::percnt);
    set('&', BT::amp);
    set('\'', BT::apos);
    set('(', BT::lpar);
    set(')', BT::rpar);
    set('*', BT::ast);
    set('+', BT::plus);
    set(',', BT::comma);
    set('-', BT::minus);
    set('.', BT::name);
    set('/', BT::sol);
    for (char c = '0'; c <= '9'; ++c) set(c, BT::digit);
    set(':', BT::colon);
    set(';', BT::semi);
    set('<', BT::lt);
    set('=', BT::equals);
    set('>', BT::gt);
    set('?', BT::quest);
    for (char c = 'A'; c <= 'Z'; ++c) set(c, c <= 'F' ? BT::hex : BT::nmstrt);
    for (char c = 'a'; c <= 'z'; ++c) set(c, c <= 'f' ? BT::hex : BT::nmstrt);
    set('[', BT::lsqb);
    set(']', BT::rsqb);
    set('_', BT::nmstrt);
    set('|', BT::verbar);
    return types;
}();

constexpr char32_t kNoCharacter = 0xFFFFFFFF;

template <size_t N>
bool in_ranges(const xml_tables::Range (&ranges)[N], char32_t c) {
    const auto found = std::upper_bound(
        std::begin(ranges), std::end(ranges), c,
        [](char32_t value, const xml_tables::Range& range) {
            return value < range.first;
        });
    return found != std::begin(ranges) && c <= (found - 1)->last;
}

// May a character past ASCII start a name, or continue one?
bool starts_name(char32_t c) { return in_ranges(xml_tables::kNameStart, c); }
bool continues_name(char32_t c) {
    return starts_name(c) || in_ranges(xml_tables::kNameOnly, c);
}

// A character a reference may stand for (expat's checkCharRefNumber).
bool referable(char32_t c) {
    if (c >= 0xD800 && c <= 0xDFFF) return false;
    if (c < 0x80) return kAsciiTypes[c] != BT::nonxml;
    return c != 0xFFFE && c != 0xFFFF;
}

enum class Tok {
    invalid, partial, partial_char, none, trailing_cr, trailing_rsqb,
    start_tag, empty_tag, end_tag, data_chars, data_newline, cdata_open,
    cdata_close, entity_ref, char_ref, pi, xml_decl, comment, prolog_s,
    decl_open, decl_close, name, nmtoken, prefixed_name, pound_name, or_bar,
    percent, open_paren, close_paren, close_paren_suffixed, open_bracket,
    close_bracket, literal, param_entity_ref, instance_start, name_suffixed,
    cond_sect_open, cond_sect_close, comma,
};

// A token: where the next one starts, or for an invalid one where the
// offending byte is. at_end: the token ran into the end of the data and
// might have gone on.
struct Scan {
    Tok tok;
    size_t next;
    bool at_end = false;
};

enum class Match { yes, no, invalid, partial_char };

std::optional<Scan> stopped(Match match, size_t at) {
    if (match == Match::partial_char) return Scan{Tok::partial_char, at};
    if (match == Match::invalid) return Scan{Tok::invalid, at};
    return std::nullopt;
}

constexpr const char* kInvalidToken = "not well-formed (invalid token)";
constexpr const char* kUnclosedToken = "unclosed token";
constexpr const char* kPartialCharacter = "partial character";
constexpr const char* kNoElements = "no element found";
constexpr const char* kSyntax = "syntax error";
constexpr const char* kDeclaration = "XML declaration not well-formed";
constexpr const char* kMisplacedDeclaration =
    "XML or text declaration not at start of entity";
constexpr const char* kUndefinedEntity = "undefined entity";
constexpr const char* kXmlNamespace = "http://www.w3.org/XML/1998/namespace";
constexpr const char* kXmlnsNamespace = "http://www.w3.org/2000/xmlns/";

bool same_ignoring_case(std::string_view text, std::string_view upper) {
    if (text.size() != upper.size()) return false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        if (c != upper[i]) return false;
    }
    return true;
}

// An encoding's name as Python files its codecs: lower case, any run of
// punctuation as one "_", none at either end.
std::string codec_name(std::string_view declared, bool dots_too) {
    std::string out;
    bool gap = false;
    for (char c : declared) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool digit = c >= '0' && c <= '9';
        if (letter || digit || (c == '.' && !dots_too)) {
            if (gap && !out.empty()) out += '_';
            gap = false;
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            out += c;
        } else {
            gap = true;
        }
    }
    return out;
}

class Parser {
public:
    Parser(std::string_view bytes, bool from_utf16, bool big_endian)
        : in_(bytes), end_(bytes.size()), from_utf16_(from_utf16),
          big_endian_(big_endian) {
        for (size_t i = 0; i < 256; ++i) {
            types_[i] = i < 0x80   ? kAsciiTypes[i]
                        : i < 0xC0 ? BT::trail
                        : i < 0xE0 ? BT::lead2
                        : i < 0xF0 ? BT::lead3
                        : i < 0xF5 ? BT::lead4
                        : i < 0xFE ? BT::nonxml
                                   : BT::malform;
        }
        bindings_.push_back({"xml", kXmlNamespace});
    }

    std::vector<XmlElement> run() {
        // One byte is never a document: the parser waits for the second
        // to tell the encoding by.
        if (end_ == 1) fail(kUnclosedToken, 0);
        epilog(content(prolog()));
        if (!deferred_.empty()) throw XmlUnsupported(deferred_);
        return std::move(elements_);
    }

private:
    // -- bytes ---------------------------------------------------------------

    unsigned char byte(size_t p) const {
        return static_cast<unsigned char>(in_[p]);
    }
    BT bt(size_t p) const { return types_[byte(p)]; }
    bool has(size_t p) const { return p < end_; }
    bool space(size_t p) const {
        const BT type = bt(p);
        return type == BT::s || type == BT::cr || type == BT::lf;
    }
    Scan partial() const { return {Tok::partial, end_}; }
    static Scan invalid(size_t at) { return {Tok::invalid, at}; }

    static size_t lead_size(BT type) {
        return type == BT::lead2 ? 2 : type == BT::lead3 ? 3 : 4;
    }

    // A UTF-8 sequence of n bytes that is no character (expat's
    // UTF8_INVALID2, 3 and 4: overlong forms, surrogates, U+FFFE, U+FFFF
    // and everything past U+10FFFF).
    bool invalid_character(size_t p, size_t n) const {
        const unsigned b0 = byte(p);
        const unsigned b1 = byte(p + 1);
        const auto trail = [](unsigned b) { return (b & 0xC0) == 0x80; };
        if (n == 2) return b0 < 0xC2 || !trail(b1);
        const unsigned b2 = byte(p + 2);
        if (n == 3) {
            if (!trail(b2)) return true;
            if (b0 == 0xEF && b1 == 0xBF && b2 > 0xBD) return true;
            if (b0 == 0xE0) return b1 < 0xA0 || !trail(b1);
            return !trail(b1) || (b0 == 0xED && b1 > 0x9F);
        }
        const unsigned b3 = byte(p + 3);
        if (!trail(b3) || !trail(b2)) return true;
        if (b0 == 0xF0) return b1 < 0x90 || !trail(b1);
        return !trail(b1) || (b0 == 0xF4 && b1 > 0x8F);
    }

    char32_t character(size_t p, size_t n) const {
        if (n == 2) return ((byte(p) & 0x1Fu) << 6) | (byte(p + 1) & 0x3Fu);
        return ((byte(p) & 0x0Fu) << 12) | ((byte(p + 1) & 0x3Fu) << 6) |
               (byte(p + 2) & 0x3Fu);
    }

    // May the multi-byte character at p start (or continue) a name? None
    // of four bytes may. In UTF-16 the parser reads the characters below
    // U+0100 from its Latin-1 table, which has three letters more.
    bool names(size_t p, size_t n, bool first) const {
        if (n == 4) return false;
        const char32_t c = character(p, n);
        if (from_utf16_ && (c == 0xAA || c == 0xB5 || c == 0xBA)) return true;
        return first ? starts_name(c) : continues_name(c);
    }

    // One character of a name, consumed (expat's CHECK_NMSTRT_CASES and
    // CHECK_NAME_CASES); "no" for a byte that is something else.
    Match name_character(size_t& p, bool first) const {
        const BT type = bt(p);
        switch (type) {
        case BT::nmstrt:
        case BT::hex:
            ++p;
            return Match::yes;
        case BT::digit:
        case BT::name:
        case BT::minus:
            if (first) return Match::no;
            ++p;
            return Match::yes;
        case BT::lead2:
        case BT::lead3:
        case BT::lead4: {
            const size_t n = lead_size(type);
            if (end_ - p < n) return Match::partial_char;
            if (invalid_character(p, n) || !names(p, n, first)) {
                return Match::invalid;
            }
            p += n;
            return Match::yes;
        }
        default:
            return Match::no;
        }
    }

    // A multi-byte character consumed, or a byte that is no character
    // refused (expat's INVALID_CASES); "no" for any other byte.
    Match any_character(size_t& p) const {
        const BT type = bt(p);
        switch (type) {
        case BT::lead2:
        case BT::lead3:
        case BT::lead4: {
            const size_t n = lead_size(type);
            if (end_ - p < n) return Match::partial_char;
            if (invalid_character(p, n)) return Match::invalid;
            p += n;
            return Match::yes;
        }
        case BT::nonxml:
        case BT::malform:
        case BT::trail:
            return Match::invalid;
        default:
            return Match::no;
        }
    }

    // -- where an error is ---------------------------------------------------

    [[noreturn]] void fail(std::string_view message, size_t at) const {
        size_t line = 1;
        size_t column = 0;
        size_t p = 0;
        while (p < at) {
            switch (bt(p)) {
            case BT::lead2: p += 2; ++column; break;
            case BT::lead3: p += 3; ++column; break;
            case BT::lead4: p += 4; ++column; break;
            case BT::lf:
                column = 0;
                ++line;
                ++p;
                break;
            case BT::cr:
                ++line;
                ++p;
                if (p < at && bt(p) == BT::lf) ++p;
                column = 0;
                break;
            default:
                ++p;
                ++column;
                break;
            }
        }
        throw XmlParseError(std::string(message) + ": line " +
                            std::to_string(line) + ", column " +
                            std::to_string(column));
    }

    // -- tokens inside the root element --------------------------------------

    Scan content_tok(size_t p) const {
        if (p >= end_) return {Tok::none, p};
        switch (bt(p)) {
        case BT::lt: return scan_lt(p + 1);
        case BT::amp: return scan_ref(p + 1);
        case BT::cr:
            ++p;
            if (!has(p)) return {Tok::trailing_cr, p};
            if (bt(p) == BT::lf) ++p;
            return {Tok::data_newline, p};
        case BT::lf: return {Tok::data_newline, p + 1};
        case BT::rsqb:
            ++p;
            if (!has(p)) return {Tok::trailing_rsqb, p};
            if (byte(p) != ']') break;
            ++p;
            if (!has(p)) return {Tok::trailing_rsqb, p};
            if (byte(p) != '>') {
                --p;
                break;
            }
            return invalid(p);
        default: {
            const Match match = any_character(p);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::no) ++p;
            break;
        }
        }
        while (has(p)) {
            const BT type = bt(p);
            switch (type) {
            case BT::lead2:
            case BT::lead3:
            case BT::lead4: {
                const size_t n = lead_size(type);
                if (end_ - p < n || invalid_character(p, n)) {
                    return {Tok::data_chars, p};
                }
                p += n;
                break;
            }
            case BT::rsqb:
                if (end_ - p >= 2) {
                    if (byte(p + 1) != ']') {
                        ++p;
                        break;
                    }
                    if (end_ - p >= 3) {
                        if (byte(p + 2) != '>') {
                            ++p;
                            break;
                        }
                        return invalid(p + 2);
                    }
                }
                return {Tok::data_chars, p};
            case BT::amp:
            case BT::lt:
            case BT::nonxml:
            case BT::malform:
            case BT::trail:
            case BT::cr:
            case BT::lf:
                return {Tok::data_chars, p};
            default:
                ++p;
                break;
            }
        }
        return {Tok::data_chars, p};
    }

    // p: after "<".
    Scan scan_lt(size_t p) const {
        if (!has(p)) return partial();
        Match match = name_character(p, true);
        if (auto stop = stopped(match, p)) return *stop;
        if (match == Match::no) {
            switch (bt(p)) {
            case BT::excl:
                ++p;
                if (!has(p)) return partial();
                if (bt(p) == BT::minus) return scan_comment(p + 1);
                if (bt(p) == BT::lsqb) return scan_cdata_open(p + 1);
                return invalid(p);
            case BT::quest: return scan_pi(p + 1);
            case BT::sol: return scan_end_tag(p + 1);
            default: return invalid(p);
            }
        }
        bool had_colon = false;
        while (has(p)) {
            match = name_character(p, false);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::yes) continue;
            switch (bt(p)) {
            case BT::colon:
                if (had_colon) return invalid(p);
                had_colon = true;
                ++p;
                if (!has(p)) return partial();
                match = name_character(p, true);
                if (auto stop = stopped(match, p)) return *stop;
                if (match == Match::no) return invalid(p);
                break;
            case BT::s:
            case BT::cr:
            case BT::lf:
                ++p;
                while (has(p)) {
                    match = name_character(p, true);
                    if (auto stop = stopped(match, p)) return *stop;
                    if (match == Match::yes) return scan_attributes(p);
                    switch (bt(p)) {
                    case BT::gt: return {Tok::start_tag, p + 1};
                    case BT::sol: return close_empty(p);
                    case BT::s:
                    case BT::cr:
                    case BT::lf:
                        ++p;
                        continue;
                    default: return invalid(p);
                    }
                }
                return partial();
            case BT::gt: return {Tok::start_tag, p + 1};
            case BT::sol: return close_empty(p);
            default: return invalid(p);
            }
        }
        return partial();
    }

    // p: at the "/" of "/>".
    Scan close_empty(size_t p) const {
        ++p;
        if (!has(p)) return partial();
        if (byte(p) != '>') return invalid(p);
        return {Tok::empty_tag, p + 1};
    }

    // p: after the first character of an attribute's name.
    Scan scan_attributes(size_t p) const {
        bool had_colon = false;
        while (has(p)) {
            Match match = name_character(p, false);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::yes) continue;
            BT type = bt(p);
            if (type == BT::colon) {
                if (had_colon) return invalid(p);
                had_colon = true;
                ++p;
                if (!has(p)) return partial();
                match = name_character(p, true);
                if (auto stop = stopped(match, p)) return *stop;
                if (match == Match::no) return invalid(p);
                continue;
            }
            if (type == BT::s || type == BT::cr || type == BT::lf) {
                for (;;) {
                    ++p;
                    if (!has(p)) return partial();
                    if (bt(p) == BT::equals) break;
                    if (!space(p)) return invalid(p);
                }
            } else if (type != BT::equals) {
                return invalid(p);
            }
            had_colon = false;
            BT open;
            for (;;) {
                ++p;
                if (!has(p)) return partial();
                open = bt(p);
                if (open == BT::quot || open == BT::apos) break;
                if (!space(p)) return invalid(p);
            }
            ++p;
            // The value.
            for (;;) {
                if (!has(p)) return partial();
                type = bt(p);
                if (type == open) break;
                match = any_character(p);
                if (auto stop = stopped(match, p)) return *stop;
                if (match == Match::yes) continue;
                if (type == BT::amp) {
                    const Scan reference = scan_ref(p + 1);
                    if (reference.tok != Tok::entity_ref &&
                        reference.tok != Tok::char_ref) {
                        return reference;
                    }
                    p = reference.next;
                } else if (type == BT::lt) {
                    return invalid(p);
                } else {
                    ++p;
                }
            }
            ++p;
            if (!has(p)) return partial();
            switch (bt(p)) {
            case BT::s:
            case BT::cr:
            case BT::lf:
                break;
            case BT::sol: return close_empty(p);
            case BT::gt: return {Tok::start_tag, p + 1};
            default: return invalid(p);
            }
            // White space, then another attribute or the end of the tag.
            for (;;) {
                ++p;
                if (!has(p)) return partial();
                match = name_character(p, true);
                if (auto stop = stopped(match, p)) return *stop;
                if (match == Match::yes) break;
                if (space(p)) continue;
                if (bt(p) == BT::gt) return {Tok::start_tag, p + 1};
                if (bt(p) == BT::sol) return close_empty(p);
                return invalid(p);
            }
        }
        return partial();
    }

    // p: after "&".
    Scan scan_ref(size_t p) const {
        if (!has(p)) return partial();
        Match match = name_character(p, true);
        if (auto stop = stopped(match, p)) return *stop;
        if (match == Match::no) {
            if (bt(p) == BT::num) return scan_char_ref(p + 1);
            return invalid(p);
        }
        while (has(p)) {
            match = name_character(p, false);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::yes) continue;
            if (bt(p) == BT::semi) return {Tok::entity_ref, p + 1};
            return invalid(p);
        }
        return partial();
    }

    // p: after "&#".
    Scan scan_char_ref(size_t p) const {
        if (!has(p)) return partial();
        const bool hexadecimal = byte(p) == 'x';
        if (hexadecimal) {
            ++p;
            if (!has(p)) return partial();
        }
        const auto digit = [&](size_t at) {
            return bt(at) == BT::digit || (hexadecimal && bt(at) == BT::hex);
        };
        if (!digit(p)) return invalid(p);
        for (++p; has(p); ++p) {
            if (digit(p)) continue;
            if (bt(p) == BT::semi) return {Tok::char_ref, p + 1};
            return invalid(p);
        }
        return partial();
    }

    // p: after "</".
    Scan scan_end_tag(size_t p) const {
        if (!has(p)) return partial();
        Match match = name_character(p, true);
        if (auto stop = stopped(match, p)) return *stop;
        if (match == Match::no) return invalid(p);
        while (has(p)) {
            match = name_character(p, false);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::yes) continue;
            switch (bt(p)) {
            case BT::s:
            case BT::cr:
            case BT::lf:
                for (++p; has(p); ++p) {
                    if (space(p)) continue;
                    if (bt(p) == BT::gt) return {Tok::end_tag, p + 1};
                    return invalid(p);
                }
                return partial();
            case BT::colon:
                ++p;
                break;
            case BT::gt: return {Tok::end_tag, p + 1};
            default: return invalid(p);
            }
        }
        return partial();
    }

    // p: after "<!-".
    Scan scan_comment(size_t p) const {
        if (!has(p)) return partial();
        if (byte(p) != '-') return invalid(p);
        ++p;
        while (has(p)) {
            const Match match = any_character(p);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::yes) continue;
            if (bt(p) != BT::minus) {
                ++p;
                continue;
            }
            ++p;
            if (!has(p)) return partial();
            if (byte(p) != '-') continue;
            ++p;
            if (!has(p)) return partial();
            if (byte(p) != '>') return invalid(p);
            return {Tok::comment, p + 1};
        }
        return partial();
    }

    // The target "xml" makes the instruction the XML declaration; in
    // any other letter case it is no target at all.
    bool pi_target(size_t from, size_t to, Tok& tok) const {
        tok = Tok::pi;
        if (to - from != 3) return true;
        const std::string_view target = in_.substr(from, 3);
        if (!same_ignoring_case(target, "XML")) return true;
        if (target != "xml") return false;
        tok = Tok::xml_decl;
        return true;
    }

    // p: after "<?".
    Scan scan_pi(size_t p) const {
        const size_t target = p;
        if (!has(p)) return partial();
        Match match = name_character(p, true);
        if (auto stop = stopped(match, p)) return *stop;
        if (match == Match::no) return invalid(p);
        Tok tok = Tok::pi;
        while (has(p)) {
            match = name_character(p, false);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::yes) continue;
            switch (bt(p)) {
            case BT::s:
            case BT::cr:
            case BT::lf:
                if (!pi_target(target, p, tok)) return invalid(p);
                ++p;
                while (has(p)) {
                    match = any_character(p);
                    if (auto stop = stopped(match, p)) return *stop;
                    if (match == Match::yes) continue;
                    if (bt(p) != BT::quest) {
                        ++p;
                        continue;
                    }
                    ++p;
                    if (!has(p)) return partial();
                    if (byte(p) == '>') return {tok, p + 1};
                }
                return partial();
            case BT::quest:
                if (!pi_target(target, p, tok)) return invalid(p);
                ++p;
                if (!has(p)) return partial();
                if (byte(p) == '>') return {tok, p + 1};
                return invalid(p);
            default: return invalid(p);
            }
        }
        return partial();
    }

    // p: after "<![".
    Scan scan_cdata_open(size_t p) const {
        constexpr std::string_view kOpen = "CDATA[";
        if (end_ - p < kOpen.size()) return partial();
        for (const char c : kOpen) {
            if (in_[p] != c) return invalid(p);
            ++p;
        }
        return {Tok::cdata_open, p};
    }

    Scan cdata_tok(size_t p) const {
        if (p >= end_) return {Tok::none, p};
        switch (bt(p)) {
        case BT::rsqb:
            ++p;
            if (!has(p)) return partial();
            if (byte(p) != ']') break;
            ++p;
            if (!has(p)) return partial();
            if (byte(p) != '>') {
                --p;
                break;
            }
            return {Tok::cdata_close, p + 1};
        case BT::cr:
            ++p;
            if (!has(p)) return partial();
            if (bt(p) == BT::lf) ++p;
            return {Tok::data_newline, p};
        case BT::lf: return {Tok::data_newline, p + 1};
        default: {
            const Match match = any_character(p);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::no) ++p;
            break;
        }
        }
        while (has(p)) {
            const BT type = bt(p);
            switch (type) {
            case BT::lead2:
            case BT::lead3:
            case BT::lead4: {
                const size_t n = lead_size(type);
                if (end_ - p < n || invalid_character(p, n)) {
                    return {Tok::data_chars, p};
                }
                p += n;
                break;
            }
            case BT::nonxml:
            case BT::malform:
            case BT::trail:
            case BT::cr:
            case BT::lf:
            case BT::rsqb:
                return {Tok::data_chars, p};
            default:
                ++p;
                break;
            }
        }
        return {Tok::data_chars, p};
    }

    // -- tokens outside the root element -------------------------------------

    Scan prolog_tok(size_t p) const {
        if (p >= end_) return {Tok::none, p};
        Tok tok = Tok::name;
        const BT first = bt(p);
        switch (first) {
        case BT::quot: return scan_literal(BT::quot, p + 1);
        case BT::apos: return scan_literal(BT::apos, p + 1);
        case BT::lt:
            ++p;
            if (!has(p)) return partial();
            switch (bt(p)) {
            case BT::excl: return scan_declaration(p + 1);
            case BT::quest: return scan_pi(p + 1);
            case BT::nmstrt:
            case BT::hex:
            case BT::lead2:
            case BT::lead3:
            case BT::lead4:
                return {Tok::instance_start, p - 1};
            default: return invalid(p);
            }
        case BT::cr:
            // A carriage return at the very end may be half a line end.
            if (p + 1 == end_) return {Tok::prolog_s, end_, true};
            [[fallthrough]];
        case BT::s:
        case BT::lf:
            for (;;) {
                ++p;
                if (!has(p)) break;
                const BT type = bt(p);
                if (type == BT::s || type == BT::lf) continue;
                if (type == BT::cr && p + 1 != end_) continue;
                break;
            }
            return {Tok::prolog_s, p};
        case BT::percnt: return scan_percent(p + 1);
        case BT::comma: return {Tok::comma, p + 1};
        case BT::lsqb: return {Tok::open_bracket, p + 1};
        case BT::rsqb:
            ++p;
            if (!has(p)) return {Tok::close_bracket, end_, true};
            if (byte(p) == ']') {
                if (end_ - p < 2) return partial();
                if (byte(p + 1) == '>') return {Tok::cond_sect_close, p + 2};
            }
            return {Tok::close_bracket, p};
        case BT::lpar: return {Tok::open_paren, p + 1};
        case BT::rpar:
            ++p;
            if (!has(p)) return {Tok::close_paren, end_, true};
            switch (bt(p)) {
            case BT::ast:
            case BT::quest:
            case BT::plus:
                return {Tok::close_paren_suffixed, p + 1};
            case BT::cr:
            case BT::lf:
            case BT::s:
            case BT::gt:
            case BT::comma:
            case BT::verbar:
            case BT::rpar:
                return {Tok::close_paren, p};
            default: return invalid(p);
            }
        case BT::verbar: return {Tok::or_bar, p + 1};
        case BT::gt: return {Tok::decl_close, p + 1};
        case BT::num: return scan_pound_name(p + 1);
        case BT::lead2:
        case BT::lead3:
        case BT::lead4: {
            const size_t n = lead_size(first);
            if (end_ - p < n) return {Tok::partial_char, p};
            if (invalid_character(p, n)) return invalid(p);
            if (names(p, n, true)) {
                tok = Tok::name;
            } else if (names(p, n, false)) {
                tok = Tok::nmtoken;
            } else {
                return invalid(p);
            }
            p += n;
            break;
        }
        case BT::nmstrt:
        case BT::hex:
            tok = Tok::name;
            ++p;
            break;
        case BT::digit:
        case BT::name:
        case BT::minus:
        case BT::colon:
            tok = Tok::nmtoken;
            ++p;
            break;
        default: return invalid(p);
        }
        while (has(p)) {
            const Match match = name_character(p, false);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::yes) continue;
            switch (bt(p)) {
            case BT::gt:
            case BT::rpar:
            case BT::comma:
            case BT::verbar:
            case BT::lsqb:
            case BT::percnt:
            case BT::s:
            case BT::cr:
            case BT::lf:
                return {tok, p};
            case BT::colon:
                ++p;
                if (tok == Tok::name) {
                    if (!has(p)) return partial();
                    tok = Tok::prefixed_name;
                    const Match after = name_character(p, false);
                    if (auto stop = stopped(after, p)) return *stop;
                    if (after == Match::no) tok = Tok::nmtoken;
                } else if (tok == Tok::prefixed_name) {
                    tok = Tok::nmtoken;
                }
                break;
            case BT::plus:
            case BT::ast:
            case BT::quest:
                if (tok == Tok::nmtoken) return invalid(p);
                return {Tok::name_suffixed, p + 1};
            default: return invalid(p);
            }
        }
        return {tok, end_, true};
    }

    // p: after the opening quote.
    Scan scan_literal(BT open, size_t p) const {
        while (has(p)) {
            const Match match = any_character(p);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::yes) continue;
            const BT type = bt(p);
            ++p;
            if (type != open) continue;
            if (!has(p)) return {Tok::literal, end_, true};
            switch (bt(p)) {
            case BT::s:
            case BT::cr:
            case BT::lf:
            case BT::gt:
            case BT::percnt:
            case BT::lsqb:
                return {Tok::literal, p};
            default: return invalid(p);
            }
        }
        return partial();
    }

    // p: after "<!".
    Scan scan_declaration(size_t p) const {
        if (!has(p)) return partial();
        switch (bt(p)) {
        case BT::minus: return scan_comment(p + 1);
        case BT::lsqb: return {Tok::cond_sect_open, p + 1};
        case BT::nmstrt:
        case BT::hex:
            ++p;
            break;
        default: return invalid(p);
        }
        while (has(p)) {
            switch (bt(p)) {
            case BT::percnt:
                if (end_ - p < 2) return partial();
                // "<!ENTITY% name" is not allowed.
                if (space(p + 1) || bt(p + 1) == BT::percnt) return invalid(p);
                return {Tok::decl_open, p};
            case BT::s:
            case BT::cr:
            case BT::lf:
                return {Tok::decl_open, p};
            case BT::nmstrt:
            case BT::hex:
                ++p;
                break;
            default: return invalid(p);
            }
        }
        return partial();
    }

    // p: after "%".
    Scan scan_percent(size_t p) const {
        if (!has(p)) return partial();
        Match match = name_character(p, true);
        if (auto stop = stopped(match, p)) return *stop;
        if (match == Match::no) {
            if (space(p) || bt(p) == BT::percnt) return {Tok::percent, p};
            return invalid(p);
        }
        while (has(p)) {
            match = name_character(p, false);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::yes) continue;
            if (bt(p) == BT::semi) return {Tok::param_entity_ref, p + 1};
            return invalid(p);
        }
        return partial();
    }

    // p: after "#".
    Scan scan_pound_name(size_t p) const {
        if (!has(p)) return partial();
        Match match = name_character(p, true);
        if (auto stop = stopped(match, p)) return *stop;
        if (match == Match::no) return invalid(p);
        while (has(p)) {
            match = name_character(p, false);
            if (auto stop = stopped(match, p)) return *stop;
            if (match == Match::yes) continue;
            switch (bt(p)) {
            case BT::cr:
            case BT::lf:
            case BT::s:
            case BT::rpar:
            case BT::gt:
            case BT::percnt:
            case BT::verbar:
                return {Tok::pound_name, p};
            default: return invalid(p);
            }
        }
        return {Tok::pound_name, end_, true};
    }

    // -- text ----------------------------------------------------------------

    // The length of the name at p (expat's nameLength).
    size_t name_length(size_t p) const {
        const size_t start = p;
        while (has(p)) {
            const BT type = bt(p);
            if (type == BT::lead2 || type == BT::lead3 || type == BT::lead4) {
                p += lead_size(type);
            } else if (type == BT::nmstrt || type == BT::colon ||
                       type == BT::hex || type == BT::digit ||
                       type == BT::name || type == BT::minus) {
                ++p;
            } else {
                break;
            }
        }
        return std::min(p, end_) - start;
    }

    // The bytes from..to as UTF-8.
    void append_text(std::string& out, size_t from, size_t to) const {
        if (!single_byte_) {
            out.append(in_.substr(from, to - from));
            return;
        }
        for (size_t p = from; p < to; ++p) append_utf8(out, map_[byte(p)]);
    }

    std::string text(size_t from, size_t to) const {
        std::string out;
        append_text(out, from, to);
        return out;
    }

    // The character "&#...;" at p stands for, or nullopt for one no
    // reference may name.
    std::optional<char32_t> referenced_character(size_t p) const {
        p += 2;
        char32_t value = 0;
        const bool hexadecimal = byte(p) == 'x';
        if (hexadecimal) ++p;
        for (; byte(p) != ';'; ++p) {
            const unsigned char c = byte(p);
            const char32_t digit = c <= '9'   ? c - '0'
                                   : c <= 'F' ? c - 'A' + 10
                                              : c - 'a' + 10;
            value = value * (hexadecimal ? 16 : 10) + digit;
            if (value >= 0x110000) return std::nullopt;
        }
        if (!referable(value)) return std::nullopt;
        return value;
    }

    // The character of one of the five entities XML itself defines.
    static char predefined_entity(std::string_view name) {
        if (name == "lt") return '<';
        if (name == "gt") return '>';
        if (name == "amp") return '&';
        if (name == "quot") return '"';
        if (name == "apos") return '\'';
        return '\0';
    }

    [[noreturn]] void declared_entity(const std::string& name) const {
        throw XmlUnsupported("uses the entity &" + name +
                             "; that its own DOCTYPE declares, which is "
                             "not read here");
    }

    // Is a reference to an entity nobody declared an error? Not once the
    // DOCTYPE has pointed at declarations kept elsewhere, which are not
    // fetched - unless the document says it stands alone.
    bool entities_must_be_declared() const {
        return !has_param_entity_refs_ || standalone_;
    }

    // -- the XML declaration -------------------------------------------------

    // The byte at p as ASCII, or -1 for the end or anything past ASCII.
    int ascii_at(size_t p, size_t end) const {
        if (p >= end || byte(p) >= 0x80) return -1;
        return single_byte_ ? static_cast<int>(map_[byte(p)]) : byte(p);
    }

    static bool decl_space(int c) {
        return c == ' ' || c == '\r' || c == '\n' || c == '\t';
    }

    struct Pseudo {
        bool found = false;
        size_t name = 0;
        size_t name_end = 0;
        size_t value = 0;
    };

    // One name="value" of the declaration (expat's parsePseudoAttribute).
    // False for a malformed one, with ``at`` on the offending byte; as in
    // expat, ``at`` stays where it was when nothing but white space is
    // left.
    bool pseudo_attribute(size_t& at, size_t end, Pseudo& out) const {
        out = Pseudo{};
        size_t p = at;
        const auto bad = [&] {
            at = p;
            return false;
        };
        if (p == end) return true;
        if (!decl_space(ascii_at(p, end))) return bad();
        do {
            ++p;
        } while (decl_space(ascii_at(p, end)));
        if (p == end) return true;
        out.found = true;
        out.name = p;
        for (;;) {
            int c = ascii_at(p, end);
            if (c == -1) return bad();
            if (c == '=') {
                out.name_end = p;
                break;
            }
            if (decl_space(c)) {
                out.name_end = p;
                do {
                    ++p;
                    c = ascii_at(p, end);
                } while (decl_space(c));
                if (c != '=') return bad();
                break;
            }
            ++p;
        }
        if (p == out.name) return bad();
        ++p;
        int c = ascii_at(p, end);
        while (decl_space(c)) {
            ++p;
            c = ascii_at(p, end);
        }
        if (c != '"' && c != '\'') return bad();
        const int open = c;
        ++p;
        out.value = p;
        for (;; ++p) {
            c = ascii_at(p, end);
            if (c == open) break;
            const bool letter =
                (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            const bool digit = c >= '0' && c <= '9';
            if (!letter && !digit && c != '.' && c != '-' && c != '_') {
                return bad();
            }
        }
        at = p + 1;
        return true;
    }

    // "<?xml ...?>" from s to next: the version, the encoding, standalone.
    void xml_declaration(size_t s, size_t next) {
        const size_t end = next - 2;
        size_t p = s + 5;
        Pseudo found;
        const auto name_is = [&](std::string_view name) {
            return in_.substr(found.name, found.name_end - found.name) == name;
        };
        if (!pseudo_attribute(p, end, found) || !found.found) {
            fail(kDeclaration, p);
        }
        if (!name_is("version")) fail(kDeclaration, found.name);
        // The version is "1." and digits.
        const std::string_view version =
            in_.substr(found.value, p - 1 - found.value);
        const bool known =
            version.size() > 2 && version.substr(0, 2) == "1." &&
            std::all_of(version.begin() + 2, version.end(),
                        [](char c) { return c >= '0' && c <= '9'; });
        if (!known) fail(kDeclaration, found.value);
        if (!pseudo_attribute(p, end, found)) fail(kDeclaration, p);
        std::string_view encoding;
        size_t encoding_at = 0;
        if (found.found && name_is("encoding")) {
            const int c = ascii_at(found.value, end);
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
                fail(kDeclaration, found.value);
            }
            encoding_at = found.value;
            encoding = in_.substr(found.value, p - 1 - found.value);
            if (!pseudo_attribute(p, end, found)) fail(kDeclaration, p);
        }
        bool standalone = false;
        if (found.found) {
            if (!name_is("standalone")) fail(kDeclaration, found.name);
            const std::string_view value =
                in_.substr(found.value, p - 1 - found.value);
            if (value == "yes") {
                standalone = true;
            } else if (value != "no") {
                fail(kDeclaration, found.value);
            }
            while (decl_space(ascii_at(p, end))) ++p;
            if (p != end) fail(kDeclaration, p);
        }
        standalone_ = standalone;
        if (!encoding.empty()) declared_encoding(encoding, encoding_at);
    }

    // The encoding the declaration names, taken up from here on.
    void declared_encoding(std::string_view name, size_t at) {
        constexpr const char* kIncorrect =
            "encoding specified in XML declaration is incorrect";
        const bool utf16 = same_ignoring_case(name, "UTF-16");
        const bool utf16_big = same_ignoring_case(name, "UTF-16BE");
        const bool utf16_little = same_ignoring_case(name, "UTF-16LE");
        const bool utf8 = same_ignoring_case(name, "UTF-8");
        const bool latin1 = same_ignoring_case(name, "ISO-8859-1");
        const bool ascii = same_ignoring_case(name, "US-ASCII");
        if (from_utf16_) {
            if (utf16 || (utf16_big && big_endian_) ||
                (utf16_little && !big_endian_)) {
                return;
            }
            if (utf16_big || utf16_little || utf8 || latin1 || ascii) {
                fail(kIncorrect, at);
            }
            throw XmlUnsupported("is UTF-16 text that declares the "
                                 "encoding " + std::string(name) +
                                 ", which is not read here");
        }
        if (utf8) return;
        if (utf16 || utf16_big || utf16_little) fail(kIncorrect, at);
        std::array<char32_t, 256> map{};
        for (size_t i = 0; i < 256; ++i) map[i] = static_cast<char32_t>(i);
        if (ascii) {
            for (size_t i = 0x80; i < 256; ++i) map[i] = kNoCharacter;
        } else if (!latin1) {
            const xml_tables::CodePageName* page = nullptr;
            for (const bool dots_too : {false, true}) {
                const std::string filed = codec_name(name, dots_too);
                for (const auto& entry : xml_tables::kCodePageNames) {
                    if (page == nullptr && filed == entry.name) page = &entry;
                }
            }
            if (page == nullptr) {
                throw XmlUnsupported("is in the encoding " +
                                     std::string(name) +
                                     ", which is not read here");
            }
            if (page->page < 0) fail("unknown encoding", at);
            const auto& high = xml_tables::kCodePages[page->page].high;
            for (size_t i = 0; i < 128; ++i) {
                map[0x80 + i] = high[i] == 0xFFFF ? kNoCharacter : high[i];
            }
        }
        single_byte_ = true;
        map_ = map;
        for (size_t i = 0x80; i < 256; ++i) {
            const char32_t c = map[i];
            // The parser's own Latin-1 table has three letters that its
            // table of name characters has not.
            const bool letter =
                latin1 && (c == 0xAA || c == 0xB5 || c == 0xBA);
            types_[i] = c == kNoCharacter           ? BT::malform
                        : c < 0x80                  ? kAsciiTypes[c]
                        : !referable(c)             ? BT::nonxml
                        : letter || starts_name(c)  ? BT::nmstrt
                        : continues_name(c)         ? BT::name
                                                    : BT::other;
        }
    }

    // -- before the root element ---------------------------------------------

    std::string_view raw(size_t from, size_t to) const {
        return in_.substr(from, to - from);
    }

    // A public identifier may hold few characters (expat's isPublicId).
    void check_public_id(size_t s, size_t next) const {
        for (size_t p = s + 1; p + 1 < next; ++p) {
            const unsigned char c = byte(p);
            switch (bt(p)) {
            case BT::digit:
            case BT::hex:
            case BT::minus:
            case BT::apos:
            case BT::lpar:
            case BT::rpar:
            case BT::plus:
            case BT::comma:
            case BT::sol:
            case BT::equals:
            case BT::quest:
            case BT::cr:
            case BT::lf:
            case BT::semi:
            case BT::excl:
            case BT::ast:
            case BT::percnt:
            case BT::num:
            case BT::colon:
                continue;
            case BT::s:
                if (c == '\t') break;
                continue;
            case BT::name:
            case BT::nmstrt:
                if (c < 0x80) continue;
                break;
            default:
                if (c == '$' || c == '@') continue;
                break;
            }
            fail("illegal character(s) in public id", p);
        }
    }

    // Everything up to the root element; returns where its "<" is.
    size_t prolog() {
        enum class State {
            prolog0, prolog1, prolog2, doctype0, doctype1, doctype2,
            doctype3, doctype4, doctype5, subset, declaration,
        };
        State state = State::prolog0;
        size_t s = 0;
        if (!from_utf16_ && end_ >= 2 && byte(0) == 0xEF && byte(1) == 0xBB) {
            // A byte order mark, once its third byte is there to tell.
            if (end_ == 2) fail(kUnclosedToken, 0);
            if (byte(2) == 0xBF) s = 3;
        } else if (from_utf16_ && in_.substr(0, 3) == "\xEF\xBB\xBF") {
            s = 3;
        }
        // Inside a declaration of the internal subset: which kind, and
        // whether its first word has been seen.
        bool entity = false;
        bool attlist = false;
        bool first_word = false;
        // Declarations after a reference to a parameter entity are not
        // taken in (what the entity holds might have changed them).
        bool keep = true;
        for (;;) {
            const Scan t = prolog_tok(s);
            switch (t.tok) {
            case Tok::invalid: fail(kInvalidToken, t.next);
            case Tok::partial: fail(kUnclosedToken, s);
            case Tok::partial_char: fail(kPartialCharacter, s);
            case Tok::none: fail(kNoElements, s);
            default: break;
            }
            const Tok tok = t.tok;
            const std::string_view word = raw(s, t.next);
            bool fits = false;
            switch (state) {
            case State::prolog0:
            case State::prolog1:
            case State::prolog2:
                if (tok == Tok::instance_start) return s;
                if (tok == Tok::xml_decl && state == State::prolog0) {
                    xml_declaration(s, t.next);
                    state = State::prolog1;
                    fits = true;
                } else if (tok == Tok::prolog_s || tok == Tok::pi ||
                           tok == Tok::comment) {
                    if (state == State::prolog0) state = State::prolog1;
                    fits = true;
                } else if (tok == Tok::decl_open && word == "<!DOCTYPE" &&
                           state != State::prolog2) {
                    state = State::doctype0;
                    fits = true;
                }
                break;
            case State::doctype0:
                fits = tok == Tok::prolog_s;
                if (tok == Tok::name || tok == Tok::prefixed_name) {
                    state = State::doctype1;
                    fits = true;
                }
                break;
            case State::doctype1:
            case State::doctype4:
                fits = tok == Tok::prolog_s;
                if (tok == Tok::open_bracket) {
                    state = State::subset;
                    fits = true;
                } else if (tok == Tok::decl_close) {
                    state = State::prolog2;
                    fits = true;
                } else if (state == State::doctype1 && tok == Tok::name &&
                           word == "SYSTEM") {
                    state = State::doctype3;
                    fits = true;
                } else if (state == State::doctype1 && tok == Tok::name &&
                           word == "PUBLIC") {
                    state = State::doctype2;
                    fits = true;
                }
                break;
            case State::doctype2:
            case State::doctype3:
                fits = tok == Tok::prolog_s;
                if (tok == Tok::literal) {
                    has_param_entity_refs_ = true;
                    if (state == State::doctype2) {
                        check_public_id(s, t.next);
                        state = State::doctype3;
                    } else {
                        state = State::doctype4;
                    }
                    fits = true;
                }
                break;
            case State::doctype5:
                fits = tok == Tok::prolog_s;
                if (tok == Tok::decl_close) {
                    state = State::prolog2;
                    fits = true;
                }
                break;
            case State::subset:
                fits = tok == Tok::prolog_s || tok == Tok::pi ||
                       tok == Tok::comment;
                if (tok == Tok::param_entity_ref) {
                    has_param_entity_refs_ = true;
                    keep = standalone_;
                    fits = true;
                } else if (tok == Tok::decl_open) {
                    entity = word == "<!ENTITY";
                    attlist = word == "<!ATTLIST";
                    fits = entity || attlist || word == "<!ELEMENT" ||
                           word == "<!NOTATION";
                    first_word = true;
                    if (fits) state = State::declaration;
                } else if (tok == Tok::close_bracket) {
                    state = State::doctype5;
                    fits = true;
                }
                break;
            case State::declaration:
                switch (tok) {
                case Tok::decl_close:
                    state = State::subset;
                    fits = true;
                    break;
                case Tok::prolog_s:
                    fits = true;
                    break;
                case Tok::name:
                case Tok::prefixed_name:
                case Tok::nmtoken:
                case Tok::literal:
                case Tok::pound_name:
                case Tok::percent:
                case Tok::open_paren:
                case Tok::close_paren:
                case Tok::close_paren_suffixed:
                case Tok::name_suffixed:
                case Tok::or_bar:
                case Tok::comma:
                    // Stepped over, not checked: only what the rest of
                    // the document may turn on is noted.
                    if (entity && first_word && tok == Tok::name && keep) {
                        declared_entities_.push_back(std::string(word));
                    }
                    if (attlist && tok == Tok::literal && keep &&
                        deferred_.empty()) {
                        deferred_ = "declares a default for an attribute "
                                    "in its own DOCTYPE, which is not "
                                    "read here";
                    }
                    first_word = false;
                    fits = true;
                    break;
                default:
                    break;
                }
                break;
            }
            if (!fits) {
                if (tok == Tok::param_entity_ref) {
                    fail("illegal parameter entity reference", s);
                }
                if (tok == Tok::xml_decl) fail(kMisplacedDeclaration, s);
                fail(kSyntax, s);
            }
            s = t.next;
        }
    }

    // -- the root element ----------------------------------------------------

    struct Binding {
        std::string prefix;     // empty: the default namespace
        std::string uri;        // empty: none
    };

    struct Open {
        std::string_view name;  // as written, prefix and all
        int element;
        size_t bindings;        // how many were in force before it
        bool has_child = false;
    };

    const std::string* bound(std::string_view prefix) const {
        for (auto b = bindings_.rbegin(); b != bindings_.rend(); ++b) {
            if (b->prefix == prefix) return b->uri.empty() ? nullptr : &b->uri;
        }
        return nullptr;
    }

    // An xmlns declaration (expat's addBinding).
    void bind(std::string_view prefix, const std::string& uri, size_t tag) {
        if (uri.empty() && !prefix.empty()) {
            fail("must not undeclare prefix", tag);
        }
        if (prefix == "xmlns") {
            fail("reserved prefix (xmlns) must not be declared or "
                 "undeclared", tag);
        }
        // The separator the parser hands names back with must not be in
        // a namespace's own name.
        if (uri.find('}') != std::string::npos) fail(kSyntax, tag);
        const bool must_be_xml = prefix == "xml";
        const bool is_xml = uri == kXmlNamespace;
        if (must_be_xml != is_xml) {
            fail(must_be_xml
                     ? "reserved prefix (xml) must not be undeclared or "
                       "bound to another namespace name"
                     : "prefix must not be bound to one of the reserved "
                       "namespace names",
                 tag);
        }
        if (uri == kXmlnsNamespace) {
            fail("prefix must not be bound to one of the reserved "
                 "namespace names", tag);
        }
        bindings_.push_back({std::string(prefix), uri});
    }

    // An attribute's value from..to as the parser hands it over: the
    // references resolved, each white-space character a space.
    std::string attribute_value(size_t from, size_t to, size_t tag) const {
        std::string out;
        size_t p = from;
        while (p < to) {
            const unsigned char c = byte(p);
            const BT type = bt(p);
            if (type == BT::amp) {
                const size_t semi = in_.find(';', p);
                if (byte(p + 1) == '#') {
                    const auto character = referenced_character(p);
                    if (!character) {
                        fail("reference to invalid character number", p);
                    }
                    append_utf8(out, *character);
                } else {
                    const std::string_view name = raw(p + 1, semi);
                    const char known = predefined_entity(name);
                    if (known != '\0') {
                        out += known;
                    } else {
                        const std::string spelled = text(p + 1, semi);
                        if (declared(name)) declared_entity(spelled);
                        if (entities_must_be_declared()) {
                            fail(kUndefinedEntity, tag);
                        }
                    }
                }
                p = semi + 1;
            } else if (type == BT::cr) {
                out += ' ';
                ++p;
                if (p < to && bt(p) == BT::lf) ++p;
            } else if (type == BT::lf || type == BT::s) {
                out += ' ';
                ++p;
            } else if (single_byte_) {
                append_utf8(out, map_[c]);
                ++p;
            } else {
                out += static_cast<char>(c);
                ++p;
            }
        }
        return out;
    }

    bool declared(std::string_view name) const {
        return std::find(declared_entities_.begin(), declared_entities_.end(),
                         name) != declared_entities_.end();
    }

    // "{namespace}local" for a name in a namespace.
    static std::string universal(const std::string& uri,
                                 const std::string& local) {
        return "{" + uri + "}" + local;
    }

    // A start tag from s to next: the element and its attributes (expat's
    // storeAtts, in its order, which decides which error is told first).
    void start_element(size_t s, size_t next, bool empty,
                       std::vector<Open>& open) {
        const size_t name_at = s + 1;
        const size_t name_size = name_length(name_at);
        const std::string_view raw_name = raw(name_at, name_at + name_size);
        const size_t bindings_before = bindings_.size();

        struct Attribute {
            std::string name;
            std::string value;
            bool prefixed = false;
        };
        std::vector<Attribute> attributes;
        std::vector<std::string_view> seen;
        const size_t tag_end = next - (empty ? 2 : 1);
        size_t p = name_at + name_size;
        for (;;) {
            while (p < tag_end && space(p)) ++p;
            if (p >= tag_end) break;
            const size_t at = p;
            const std::string_view written = raw(at, at + name_length(at));
            p = at + written.size();
            while (byte(p) != '=') ++p;
            ++p;
            while (byte(p) != '"' && byte(p) != '\'') ++p;
            const size_t value_at = p + 1;
            const size_t value_end = in_.find(in_[p], value_at);
            p = value_end + 1;

            if (std::find(seen.begin(), seen.end(), written) != seen.end()) {
                fail("duplicate attribute", at);
            }
            seen.push_back(written);
            std::string value = attribute_value(value_at, value_end, s);
            if (written == "xmlns") {
                bind({}, value, s);
            } else if (written.substr(0, 6) == "xmlns:") {
                bind(written.substr(6), value, s);
            } else {
                attributes.push_back(
                    {text(at, at + written.size()), std::move(value),
                     written.find(':') != std::string_view::npos});
            }
        }

        XmlElement element;
        element.parent = open.empty() ? -1 : open.back().element;
        std::vector<std::string> expanded;
        for (Attribute& attribute : attributes) {
            if (attribute.prefixed) {
                const size_t colon = attribute.name.find(':');
                const std::string* uri =
                    bound(std::string_view(attribute.name).substr(0, colon));
                if (uri == nullptr) fail("unbound prefix", s);
                attribute.name =
                    universal(*uri, attribute.name.substr(colon + 1));
                if (std::find(expanded.begin(), expanded.end(),
                              attribute.name) != expanded.end()) {
                    fail("duplicate attribute", s);
                }
                expanded.push_back(attribute.name);
            }
            element.attributes.emplace_back(std::move(attribute.name),
                                            std::move(attribute.value));
        }
        const std::string name = text(name_at, name_at + name_size);
        const size_t colon = name.find(':');
        if (colon != std::string::npos) {
            const std::string* uri =
                bound(std::string_view(name).substr(0, colon));
            if (uri == nullptr) fail("unbound prefix", s);
            element.tag = universal(*uri, name.substr(colon + 1));
        } else if (const std::string* uri = bound({})) {
            element.tag = universal(*uri, name);
        } else {
            element.tag = name;
        }

        if (!open.empty()) open.back().has_child = true;
        elements_.push_back(std::move(element));
        if (empty) {
            bindings_.resize(bindings_before);
        } else {
            open.push_back({raw_name, static_cast<int>(elements_.size()) - 1,
                            bindings_before});
        }
    }

    // The root element from its "<" at s; returns where it ends.
    size_t content(size_t s) {
        std::vector<Open> open;
        // Character data belongs to the innermost open element until that
        // element has a child (after one it is the child's tail, which
        // nothing here asks for).
        const auto data = [&]() -> std::string* {
            if (open.empty() || open.back().has_child) return nullptr;
            return &elements_[static_cast<size_t>(open.back().element)].text;
        };
        for (;;) {
            const Scan t = content_tok(s);
            switch (t.tok) {
            case Tok::trailing_cr:
            case Tok::none:
                fail(kNoElements, s);
            case Tok::trailing_rsqb: fail(kNoElements, end_);
            case Tok::invalid: fail(kInvalidToken, t.next);
            case Tok::partial: fail(kUnclosedToken, s);
            case Tok::partial_char: fail(kPartialCharacter, s);
            case Tok::xml_decl: fail(kMisplacedDeclaration, s);
            case Tok::start_tag:
            case Tok::empty_tag:
                start_element(s, t.next, t.tok == Tok::empty_tag, open);
                if (open.empty()) return t.next;
                break;
            case Tok::end_tag: {
                const size_t name_at = s + 2;
                const std::string_view name =
                    raw(name_at, name_at + name_length(name_at));
                if (name != open.back().name) fail("mismatched tag", name_at);
                bindings_.resize(open.back().bindings);
                open.pop_back();
                if (open.empty()) return t.next;
                break;
            }
            case Tok::entity_ref: {
                const std::string_view name = raw(s + 1, t.next - 1);
                const char known = predefined_entity(name);
                if (known != '\0') {
                    if (std::string* out = data()) *out += known;
                    break;
                }
                const std::string spelled = text(s + 1, t.next - 1);
                if (declared(name)) declared_entity(spelled);
                if (entities_must_be_declared()) fail(kUndefinedEntity, s);
                // ElementTree's own complaint about an entity it was
                // handed and has no value for; it keeps the first hundred
                // bytes of the reference.
                std::string shown = "&" + spelled + ";";
                if (shown.size() > 100) {
                    size_t cut = 100;
                    while ((static_cast<unsigned char>(shown[cut]) & 0xC0) ==
                           0x80) {
                        --cut;
                    }
                    const bool whole = cut == 100;
                    shown.resize(cut);
                    if (!whole) shown += "\xEF\xBF\xBD";
                }
                fail(kUndefinedEntity + (" " + shown), s);
            }
            case Tok::char_ref: {
                const auto character = referenced_character(s);
                if (!character) {
                    fail("reference to invalid character number", s);
                }
                if (std::string* out = data()) append_utf8(*out, *character);
                break;
            }
            case Tok::data_newline:
                if (std::string* out = data()) *out += '\n';
                break;
            case Tok::data_chars:
                if (std::string* out = data()) append_text(*out, s, t.next);
                break;
            case Tok::cdata_open:
                s = cdata_section(t.next, data());
                continue;
            default:
                // A comment or a processing instruction: nothing.
                break;
            }
            s = t.next;
        }
    }

    // A CDATA section from just inside it; returns where it ends.
    size_t cdata_section(size_t s, std::string* out) const {
        for (;;) {
            const Scan t = cdata_tok(s);
            switch (t.tok) {
            case Tok::cdata_close: return t.next;
            case Tok::data_newline:
                if (out != nullptr) *out += '\n';
                break;
            case Tok::data_chars:
                if (out != nullptr) append_text(*out, s, t.next);
                break;
            case Tok::invalid: fail(kInvalidToken, t.next);
            case Tok::partial_char: fail(kPartialCharacter, s);
            default: fail("unclosed CDATA section", s);
            }
            s = t.next;
        }
    }

    // -- after the root element ----------------------------------------------

    void epilog(size_t s) const {
        for (;;) {
            const Scan t = prolog_tok(s);
            switch (t.tok) {
            case Tok::none: return;
            case Tok::prolog_s:
                if (t.at_end) return;
                break;
            case Tok::pi:
            case Tok::comment:
                break;
            case Tok::invalid: fail(kInvalidToken, t.next);
            case Tok::partial: fail(kUnclosedToken, s);
            case Tok::partial_char: fail(kPartialCharacter, s);
            default: fail("junk after document element", s);
            }
            s = t.next;
        }
    }

    std::string_view in_;
    size_t end_;
    bool from_utf16_;
    bool big_endian_;
    bool single_byte_ = false;
    std::array<BT, 256> types_{};
    std::array<char32_t, 256> map_{};
    bool standalone_ = false;
    bool has_param_entity_refs_ = false;
    std::vector<std::string> declared_entities_;
    std::string deferred_;
    std::vector<Binding> bindings_;
    std::vector<XmlElement> elements_;
};

// UTF-16 as UTF-8, a byte order mark kept as the character it is.
std::string from_utf16(std::string_view bytes, bool big_endian) {
    if (bytes.size() % 2 != 0) {
        throw XmlUnsupported("is UTF-16 text that stops in the middle of "
                             "a character");
    }
    const auto unit = [&](size_t i) {
        const auto first = static_cast<unsigned char>(bytes[i]);
        const auto second = static_cast<unsigned char>(bytes[i + 1]);
        return static_cast<char32_t>(big_endian ? (first << 8) | second
                                                : (second << 8) | first);
    };
    std::string out;
    out.reserve(bytes.size());
    for (size_t i = 0; i < bytes.size(); i += 2) {
        char32_t c = unit(i);
        if (c >= 0xD800 && c <= 0xDFFF) {
            const bool paired = c <= 0xDBFF && i + 3 < bytes.size() &&
                                unit(i + 2) >= 0xDC00 && unit(i + 2) <= 0xDFFF;
            if (!paired) {
                throw XmlUnsupported("is UTF-16 text with half a character "
                                     "in it");
            }
            c = 0x10000 + ((c - 0xD800) << 10) + (unit(i + 2) - 0xDC00);
            i += 2;
        }
        if (c == 0) {
            out += '\0';
        } else {
            append_utf8(out, c);
        }
    }
    return out;
}

}  // namespace

const std::string* XmlElement::attribute(std::string_view key) const {
    for (const auto& [name, value] : attributes) {
        if (name == key) return &value;
    }
    return nullptr;
}

std::vector<XmlElement> parse_xml(std::string_view bytes) {
    // The parser tells UTF-16 by the first two bytes: a byte order mark,
    // or the zero half of an ASCII character.
    if (bytes.size() >= 2) {
        const auto first = static_cast<unsigned char>(bytes[0]);
        const auto second = static_cast<unsigned char>(bytes[1]);
        const bool big = (first == 0xFE && second == 0xFF) || first == 0x00;
        const bool little =
            !big && ((first == 0xFF && second == 0xFE) || second == 0x00);
        if (big || little) {
            const std::string text = from_utf16(bytes, big);
            return Parser(text, true, big).run();
        }
    }
    return Parser(bytes, false, false).run();
}

std::string_view xml_local_name(std::string_view tag) {
    const size_t brace = tag.rfind('}');
    return brace == std::string_view::npos ? tag : tag.substr(brace + 1);
}

}  // namespace geolabeller
