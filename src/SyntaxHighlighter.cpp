#include "SyntaxHighlighter.hpp"

#include <cctype>
#include <string>
#include <unordered_set>

namespace {

bool isWordStart(unsigned char c) {
    return std::isalpha(c) != 0 || c == '_';
}

bool isWordChar(unsigned char c) {
    return std::isalnum(c) != 0 || c == '_';
}

bool isOperatorChar(unsigned char c) {
    switch (c) {
        case '+':
        case '-':
        case '*':
        case '/':
        case '%':
        case '=':
        case '<':
        case '>':
        case '!':
        case '&':
        case '|':
        case '^':
        case '~':
            return true;
        default:
            return false;
    }
}

bool isTypeWord(std::string_view word) {
    static const std::unordered_set<std::string_view> types = {
        "void",   "bool",   "char",     "char8_t", "char16_t", "char32_t",
        "wchar_t","short",  "int",      "long",    "float",    "double",
        "signed", "unsigned","auto",    "size_t"};
    return types.contains(word);
}

bool isKeywordWord(std::string_view word) {
    static const std::unordered_set<std::string_view> keywords = {
        "alignas",   "alignof",   "and",        "and_eq",     "asm",
        "bitand",    "bitor",     "break",      "case",       "catch",
        "class",     "compl",     "concept",    "const",      "consteval",
        "constexpr", "constinit", "const_cast", "continue",   "co_await",
        "co_return", "co_yield",  "decltype",   "default",    "delete",
        "do",        "dynamic_cast", "else",    "enum",       "explicit",
        "export",    "extern",    "false",      "final",      "for",
        "friend",    "goto",      "if",         "inline",     "mutable",
        "namespace", "new",       "noexcept",   "not",        "not_eq",
        "nullptr",   "operator",  "or",         "or_eq",      "override",
        "private",   "protected", "public",     "register",   "reinterpret_cast",
        "requires",  "return",    "sizeof",     "static",     "static_assert",
        "static_cast","struct",   "switch",     "template",   "this",
        "thread_local","throw",   "true",       "try",        "typedef",
        "typeid",    "typename",  "union",      "using",      "virtual",
        "volatile",  "while",     "xor",        "xor_eq"};
    return keywords.contains(word);
}

}  // namespace

std::vector<Token> SyntaxHighlighter::tokenizeLine(std::string_view line,
                                                   bool& inBlockComment) const {
    std::vector<Token> tokens;
    const std::size_t n = line.size();
    std::size_t i = 0;

    auto add = [&tokens](TokenKind type, std::size_t start, std::size_t length) {
        if (length == 0) {
            return;
        }
        if (!tokens.empty()) {
            Token& last = tokens.back();
            if (last.type == type && last.start + last.length == start) {
                last.length += length;
                return;
            }
        }
        tokens.push_back(Token{type, start, length});
    };

    const bool startedInBlock = inBlockComment;

    if (inBlockComment) {
        const std::size_t end = line.find("*/");
        if (end == std::string_view::npos) {
            add(TokenKind::Comment, 0, n);
            return tokens;
        }
        add(TokenKind::Comment, 0, end + 2);
        i = end + 2;
        inBlockComment = false;
    }

    // A preprocessor directive is a '#' that is the first non-whitespace char.
    if (!startedInBlock) {
        const std::size_t firstNonSpace = line.find_first_not_of(" \t");
        if (firstNonSpace != std::string_view::npos && line[firstNonSpace] == '#') {
            if (firstNonSpace > i) {
                add(TokenKind::Default, i, firstNonSpace - i);
            }
            add(TokenKind::Preprocessor, firstNonSpace, n - firstNonSpace);
            return tokens;
        }
    }

    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(line[i]);

        if (std::isspace(c) != 0) {
            std::size_t j = i + 1;
            while (j < n && std::isspace(static_cast<unsigned char>(line[j])) != 0) {
                ++j;
            }
            add(TokenKind::Default, i, j - i);
            i = j;
            continue;
        }

        if (c == '/' && i + 1 < n && line[i + 1] == '*') {
            const std::size_t end = line.find("*/", i + 2);
            if (end == std::string_view::npos) {
                add(TokenKind::Comment, i, n - i);
                inBlockComment = true;
                i = n;
            } else {
                add(TokenKind::Comment, i, end + 2 - i);
                i = end + 2;
            }
            continue;
        }

        if (c == '/' && i + 1 < n && line[i + 1] == '/') {
            add(TokenKind::Comment, i, n - i);
            i = n;
            continue;
        }

        if (c == '"') {
            std::size_t j = i + 1;
            while (j < n) {
                if (line[j] == '\\' && j + 1 < n) {
                    j += 2;
                    continue;
                }
                if (line[j] == '"') {
                    ++j;
                    break;
                }
                ++j;
            }
            add(TokenKind::String, i, j - i);
            i = j;
            continue;
        }

        if (c == '\'') {
            std::size_t j = i + 1;
            while (j < n) {
                if (line[j] == '\\' && j + 1 < n) {
                    j += 2;
                    continue;
                }
                if (line[j] == '\'') {
                    ++j;
                    break;
                }
                ++j;
            }
            add(TokenKind::CharLiteral, i, j - i);
            i = j;
            continue;
        }

        if (std::isdigit(c) != 0 ||
            (c == '.' && i + 1 < n &&
             std::isdigit(static_cast<unsigned char>(line[i + 1])) != 0)) {
            std::size_t j = i;
            while (j < n) {
                const unsigned char ch = static_cast<unsigned char>(line[j]);
                if (std::isalnum(ch) != 0 || ch == '.' || ch == '_' || ch == '\'') {
                    ++j;
                    continue;
                }
                if ((ch == '+' || ch == '-') && j > i) {
                    const char prev = line[j - 1];
                    if (prev == 'e' || prev == 'E' || prev == 'p' || prev == 'P') {
                        ++j;
                        continue;
                    }
                }
                break;
            }
            add(TokenKind::Number, i, j - i);
            i = j;
            continue;
        }

        if (isWordStart(c)) {
            std::size_t j = i + 1;
            while (j < n && isWordChar(static_cast<unsigned char>(line[j]))) {
                ++j;
            }
            const std::string_view word = line.substr(i, j - i);
            TokenKind type = TokenKind::Default;
            if (isTypeWord(word)) {
                type = TokenKind::Type;
            } else if (isKeywordWord(word)) {
                type = TokenKind::Keyword;
            } else {
                std::size_t k = j;
                while (k < n && std::isspace(static_cast<unsigned char>(line[k])) != 0) {
                    ++k;
                }
                if (k < n && line[k] == '(') {
                    type = TokenKind::Function;
                }
            }
            add(type, i, j - i);
            i = j;
            continue;
        }

        if (isOperatorChar(c)) {
            std::size_t j = i + 1;
            while (j < n && isOperatorChar(static_cast<unsigned char>(line[j]))) {
                ++j;
            }
            add(TokenKind::Operator, i, j - i);
            i = j;
            continue;
        }

        add(TokenKind::Default, i, 1);
        ++i;
    }

    return tokens;
}

std::string_view SyntaxHighlighter::colorFor(TokenKind type) {
    switch (type) {
        case TokenKind::Keyword:
            return "\x1b[38;2;198;120;221m";
        case TokenKind::Type:
            return "\x1b[38;2;229;192;123m";
        case TokenKind::String:
        case TokenKind::CharLiteral:
            return "\x1b[38;2;152;195;121m";
        case TokenKind::Number:
            return "\x1b[38;2;209;154;102m";
        case TokenKind::Comment:
            return "\x1b[38;2;128;132;142m";
        case TokenKind::Preprocessor:
        case TokenKind::Function:
            return "\x1b[38;2;97;175;239m";
        case TokenKind::Operator:
            return "\x1b[38;2;171;178;191m";
        case TokenKind::Default:
            return {};
    }
    return {};
}
