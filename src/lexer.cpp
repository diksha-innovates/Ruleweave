#include "ruleweave/lexer.hpp"

#include <utility>

namespace ruleweave {
namespace {

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_ident_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' ||
           static_cast<unsigned char>(c) >= 0x80;  // UTF-8 identifiers
}
bool is_ident(char c) { return is_ident_start(c) || is_digit(c); }

// Walks the source while hiding backslash-newline splices, so that a call or
// a comment continued over a line break is seen the way a compiler sees it.
class Cursor {
public:
    explicit Cursor(std::string_view s) : s_(s) {
        if (s_.substr(0, 3) == "\xEF\xBB\xBF") s_.remove_prefix(3);  // UTF-8 BOM
        skip_splices();
    }

    bool done() const { return pos_ >= s_.size(); }
    std::size_t line() const { return line_; }
    std::size_t column() const { return col_; }

    // Character n places ahead, or '\0' past the end.
    char peek(std::size_t n = 0) const {
        std::size_t p = pos_;
        for (; n > 0 && p < s_.size(); --n) {
            ++p;
            while (std::size_t len = splice_at(p)) p += len;
        }
        return p < s_.size() ? s_[p] : '\0';
    }

    char next() {
        const char c = s_[pos_];
        step();
        skip_splices();
        return c;
    }

    // Called with the cursor on the opening quote of R"delim( ... )delim".
    // Splices are not processed inside raw strings. Returns false, without
    // moving, if the delimiter is malformed.
    bool skip_raw_string() {
        const std::size_t open = s_.find('(', pos_);
        if (open == std::string_view::npos || open - pos_ - 1 > 16) return false;
        const std::string_view delim = s_.substr(pos_ + 1, open - pos_ - 1);
        if (delim.find_first_of(" \t\r\n\v\f\\)\"") != std::string_view::npos) return false;
        const std::string close = ")" + std::string(delim) + "\"";
        const std::size_t at = s_.find(close, open + 1);
        const std::size_t end = at == std::string_view::npos ? s_.size() : at + close.size();
        while (pos_ < end) step();
        skip_splices();
        return true;
    }

private:
    std::size_t splice_at(std::size_t p) const {
        if (p >= s_.size() || s_[p] != '\\') return 0;
        if (s_.substr(p + 1, 1) == "\n") return 2;
        if (s_.substr(p + 1, 2) == "\r\n") return 3;
        return 0;
    }
    void step() {
        if (s_[pos_++] == '\n') {
            ++line_;
            col_ = 1;
        } else {
            ++col_;
        }
    }
    void skip_splices() {
        while (std::size_t len = splice_at(pos_)) {
            while (len-- > 0) step();
        }
    }

    std::string_view s_;
    std::size_t pos_ = 0;
    std::size_t line_ = 1;
    std::size_t col_ = 1;
};

// An unterminated literal ends at the newline, so a stray quote (for example
// the apostrophe in "#error don't") cannot hide the rest of the file.
void skip_quoted(Cursor& c) {
    const char quote = c.next();
    while (!c.done() && c.peek() != '\n') {
        const char ch = c.next();
        if (ch == quote) return;
        if (ch == '\\' && !c.done() && c.peek() != '\n') c.next();
    }
}

bool is_encoding_prefix(const std::string& t) {
    return t == "L" || t == "u" || t == "U" || t == "u8";
}

std::string read_number(Cursor& c) {
    std::string t(1, c.next());
    while (!c.done()) {
        const char ch = c.peek();
        const char last = t.back();
        const bool exponent_sign = (ch == '+' || ch == '-') &&
                                   (last == 'e' || last == 'E' || last == 'p' || last == 'P');
        const bool separator = ch == '\'' && is_ident(c.peek(1));  // 1'000'000
        if (!is_ident(ch) && ch != '.' && !exponent_sign && !separator) break;
        t += c.next();
    }
    return t;
}

std::string read_punct(Cursor& c) {
    static const char* const kOperators[] = {
        "<<=", ">>=", "...", "->*", "<=>", "->", "::", "++", "--", "<<", ">>", "<=", ">=", "==",
        "!=",  "&&",  "||",  "+=",  "-=",  "*=", "/=", "%=", "&=", "|=", "^=", "##", ".*"};
    for (const std::string_view op : kOperators) {
        std::size_t i = 0;
        while (i < op.size() && c.peek(i) == op[i]) ++i;
        if (i < op.size()) continue;
        while (i-- > 0) c.next();
        return std::string(op);
    }
    return std::string(1, c.next());
}

}  // namespace

std::vector<Token> lex(std::string_view source, std::vector<Comment>* comments) {
    std::vector<Token> out;
    Cursor c(source);
    while (!c.done()) {
        const char ch = c.peek();
        if (ch == ' ' || (ch >= '\t' && ch <= '\r')) {
            c.next();
            continue;
        }
        if (ch == '/' && (c.peek(1) == '/' || c.peek(1) == '*')) {
            Comment cm{"", c.line(), c.column(), c.line()};
            c.next();
            const bool block = c.next() == '*';
            if (block) {
                while (!c.done() && !(c.peek() == '*' && c.peek(1) == '/')) cm.text += c.next();
                if (!c.done()) {
                    c.next();
                    c.next();
                }
            } else {
                while (!c.done() && c.peek() != '\n') cm.text += c.next();
            }
            cm.end_line = c.line();
            if (comments) comments->push_back(std::move(cm));
            continue;
        }

        Token tok{TokenKind::Punct, "", c.line(), c.column()};
        if (ch == '"' || ch == '\'') {
            skip_quoted(c);
            tok.kind = TokenKind::Literal;
        } else if (is_ident_start(ch)) {
            while (!c.done() && is_ident(c.peek())) tok.text += c.next();
            tok.kind = TokenKind::Identifier;
            const char q = c.peek();
            if (q == '"' || q == '\'') {
                const bool raw = q == '"' && tok.text.back() == 'R' &&
                                 (tok.text.size() == 1 ||
                                  is_encoding_prefix(tok.text.substr(0, tok.text.size() - 1)));
                if (raw || is_encoding_prefix(tok.text)) {
                    if (!raw || !c.skip_raw_string()) skip_quoted(c);
                    tok.kind = TokenKind::Literal;
                    tok.text.clear();
                }
            }
        } else if (is_digit(ch) || (ch == '.' && is_digit(c.peek(1)))) {
            tok.text = read_number(c);
            tok.kind = TokenKind::Number;
        } else {
            tok.text = read_punct(c);
        }
        out.push_back(std::move(tok));
    }
    return out;
}

}  // namespace ruleweave
