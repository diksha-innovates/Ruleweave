#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ruleweave {

// Literal marks where a string or character literal was. Its text is always
// empty, so no pattern can match the contents.
enum class TokenKind { Identifier, Number, Punct, Literal };

struct Token {
    TokenKind kind;
    std::string text;
    std::size_t line;    // 1-based
    std::size_t column;  // 1-based, in bytes
};

struct Comment {
    std::string text;      // without the // or /* */ markers
    std::size_t line;      // where it starts
    std::size_t column;
    std::size_t end_line;  // where it ends; differs from line only for block comments
};

// Never fails: malformed input still produces a best-effort token list.
// If comments is given, every comment is also appended to it.
std::vector<Token> lex(std::string_view source, std::vector<Comment>* comments = nullptr);

}  // namespace ruleweave
