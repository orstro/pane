#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

// Token categories understood by the renderer.
enum class TokenKind {
    Default,
    Keyword,
    Type,
    String,
    CharLiteral,
    Number,
    Comment,
    Preprocessor,
    Function,
    Operator
};

// A contiguous span of a single line that shares one TokenKind.
struct Token {
    TokenKind type = TokenKind::Default;
    std::size_t start = 0;
    std::size_t length = 0;
};

// Lightweight, stateless C++ tokenizer inspired by antirez/kilo. It works one
// line at a time; the only state carried between lines is whether a /* */
// block comment is still open, which is passed in by reference.
class SyntaxHighlighter {
public:
    SyntaxHighlighter() = default;

    // Produces tokens that cover the entire line without gaps.
    // `inBlockComment` is read and updated to reflect the end-of-line state.
    std::vector<Token> tokenizeLine(std::string_view line, bool& inBlockComment) const;

    // ANSI 24-bit color escape for a token type, or an empty view for default.
    static std::string_view colorFor(TokenKind type);
};
