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

// Never fails: malformed input still produces a best-effort token list.
std::vector<Token> lex(std::string_view source);

}  // namespace ruleweave
