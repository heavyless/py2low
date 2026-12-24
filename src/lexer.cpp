#include "lexer.hpp"
#include <cctype>
#include <cstdlib>
#include <unordered_map>

static const std::unordered_map<std::string, TokKind> KEYWORDS = {
    {"def", TokKind::KwDef},
    {"return", TokKind::KwReturn},
    {"if", TokKind::KwIf},
    {"elif", TokKind::KwElif},
    {"else", TokKind::KwElse},
    {"while", TokKind::KwWhile},
    {"for", TokKind::KwFor},
    {"in", TokKind::KwIn},
    {"break", TokKind::KwBreak},
    {"continue", TokKind::KwContinue},
    {"pass", TokKind::KwPass},
    {"and", TokKind::KwAnd},
    {"or", TokKind::KwOr},
    {"not", TokKind::KwNot},
    {"True", TokKind::KwTrue},
    {"False", TokKind::KwFalse},
    {"None", TokKind::KwNone},
    {"class", TokKind::KwClass},
};

const char* tok_name(TokKind k) {
    switch (k) {
        case TokKind::Eof: return "EOF";
        case TokKind::Newline: return "NEWLINE";
        case TokKind::Indent: return "INDENT";
        case TokKind::Dedent: return "DEDENT";
        case TokKind::Ident: return "IDENT";
        case TokKind::Int: return "INT";
        case TokKind::Float: return "FLOAT";
        case TokKind::Str: return "STR";
        case TokKind::KwDef: return "def";
        case TokKind::KwReturn: return "return";
        case TokKind::KwIf: return "if";
        case TokKind::KwElif: return "elif";
        case TokKind::KwElse: return "else";
        case TokKind::KwWhile: return "while";
        case TokKind::KwFor: return "for";
        case TokKind::KwIn: return "in";
        case TokKind::KwBreak: return "break";
        case TokKind::KwContinue: return "continue";
        case TokKind::KwPass: return "pass";
        case TokKind::KwAnd: return "and";
        case TokKind::KwOr: return "or";
        case TokKind::KwNot: return "not";
        case TokKind::KwTrue: return "True";
        case TokKind::KwFalse: return "False";
        case TokKind::KwNone: return "None";
        case TokKind::KwClass: return "class";
        case TokKind::Plus: return "+";
        case TokKind::Minus: return "-";
        case TokKind::Star: return "*";
        case TokKind::Slash: return "/";
        case TokKind::SlashSlash: return "//";
        case TokKind::Percent: return "%";
        case TokKind::StarStar: return "**";
        case TokKind::Eq: return "=";
        case TokKind::EqEq: return "==";
        case TokKind::BangEq: return "!=";
        case TokKind::Lt: return "<";
        case TokKind::LtEq: return "<=";
        case TokKind::Gt: return ">";
        case TokKind::GtEq: return ">=";
        case TokKind::PlusEq: return "+=";
        case TokKind::MinusEq: return "-=";
        case TokKind::StarEq: return "*=";
        case TokKind::SlashEq: return "/=";
        case TokKind::SlashSlashEq: return "//=";
        case TokKind::PercentEq: return "%=";
        case TokKind::Amp: return "&";
        case TokKind::Pipe: return "|";
        case TokKind::Caret: return "^";
        case TokKind::Tilde: return "~";
        case TokKind::LtLt: return "<<";
        case TokKind::GtGt: return ">>";
        case TokKind::Arrow: return "->";
        case TokKind::LParen: return "(";
        case TokKind::RParen: return ")";
        case TokKind::LBracket: return "[";
        case TokKind::RBracket: return "]";
        case TokKind::Comma: return ",";
        case TokKind::Colon: return ":";
        case TokKind::Dot: return ".";
    }
    return "?";
}

bool lex_source(const std::string& src, std::vector<Tok>& out, LexError& err) {
    out.clear();
    size_t n = src.size();
    size_t i = 0;
    int line = 1;
    int col = 1;
    int paren_depth = 0;
    bool at_line_start = true;
    std::vector<int> indents = {0};

    auto push = [&](TokKind k, const std::string& t, int ln, int cl) {
        Tok tk;
        tk.kind = k;
        tk.text = t;
        tk.line = ln;
        tk.col = cl;
        out.push_back(std::move(tk));
    };

    while (i < n) {
        if (at_line_start) {
            int indent = 0;
            size_t j = i;
            while (j < n && (src[j] == ' ' || src[j] == '\t')) {
                indent += (src[j] == '\t') ? 4 : 1;
                j++;
            }
            if (j >= n) {
                i = j;
                break;
            }
            if (src[j] == '\r' || src[j] == '\n') {
                if (src[j] == '\r' && j + 1 < n && src[j + 1] == '\n') j++;
                i = j + 1;
                line++;
                col = 1;
                continue;
            }
            if (src[j] == '#') {
                while (j < n && src[j] != '\n') j++;
                if (j < n) j++;
                i = j;
                line++;
                col = 1;
                continue;
            }
            col += static_cast<int>(j - i);
            i = j;
            at_line_start = false;

            if (paren_depth == 0) {
                if (indent > indents.back()) {
                    indents.push_back(indent);
                    push(TokKind::Indent, "", line, 1);
                } else {
                    while (indent < indents.back()) {
                        indents.pop_back();
                        push(TokKind::Dedent, "", line, 1);
                    }
                    if (indent != indents.back()) {
                        err = {line, col, "inconsistent indentation"};
                        return false;
                    }
                }
            }
        }

        char c = src[i];
        if (c == ' ' || c == '\t') {
            i++;
            col++;
            continue;
        }
        if (c == '#') {
            while (i < n && src[i] != '\n') i++;
            continue;
        }
        if (c == '\\' && i + 1 < n && (src[i + 1] == '\n' || (src[i + 1] == '\r' && i + 2 < n && src[i + 2] == '\n'))) {
            i++;
            if (src[i] == '\r') i++;
            i++;
            line++;
            col = 1;
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < n && src[i + 1] == '\n') i++;
            i++;
            if (paren_depth == 0) {
                if (!out.empty() && out.back().kind != TokKind::Newline &&
                    out.back().kind != TokKind::Indent && out.back().kind != TokKind::Dedent) {
                    push(TokKind::Newline, "\\n", line, col);
                }
                at_line_start = true;
            }
            line++;
            col = 1;
            continue;
        }

        int sl = line, sc = col;

        // string literal
        if (c == '"' || c == '\'') {
            char quote = c;
            i++;
            col++;
            std::string val;
            bool closed = false;
            while (i < n) {
                char ch = src[i++];
                col++;
                if (ch == quote) {
                    closed = true;
                    break;
                }
                if (ch == '\n') {
                    err = {sl, sc, "unterminated string literal"};
                    return false;
                }
                if (ch == '\\' && i < n) {
                    char esc = src[i++];
                    col++;
                    switch (esc) {
                        case 'n': val.push_back('\n'); break;
                        case 't': val.push_back('\t'); break;
                        case 'r': val.push_back('\r'); break;
                        case '\\': val.push_back('\\'); break;
                        case '"': val.push_back('"'); break;
                        case '\'': val.push_back('\''); break;
                        case '0': val.push_back('\0'); break;
                        default: val.push_back(esc); break;
                    }
                } else {
                    val.push_back(ch);
                }
            }
            if (!closed) {
                err = {sl, sc, "unterminated string literal"};
                return false;
            }
            push(TokKind::Str, val, sl, sc);
            continue;
        }

        // number
        if (std::isdigit(static_cast<unsigned char>(c)) ||
            (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(src[i + 1])))) {
            size_t start = i;
            bool is_float = false;
            if (c == '0' && i + 1 < n && (src[i + 1] == 'x' || src[i + 1] == 'X')) {
                i += 2;
                col += 2;
                while (i < n && std::isxdigit(static_cast<unsigned char>(src[i]))) { i++; col++; }
                std::string raw = src.substr(start, i - start);
                Tok tk{TokKind::Int, raw, std::strtoll(raw.c_str(), nullptr, 16), 0.0, sl, sc};
                out.push_back(std::move(tk));
                continue;
            }
            while (i < n && (std::isdigit(static_cast<unsigned char>(src[i])) || src[i] == '_')) { i++; col++; }
            if (i < n && src[i] == '.' && !(i + 1 < n && src[i + 1] == '.')) {
                is_float = true;
                i++; col++;
                while (i < n && (std::isdigit(static_cast<unsigned char>(src[i])) || src[i] == '_')) { i++; col++; }
            }
            if (i < n && (src[i] == 'e' || src[i] == 'E')) {
                is_float = true;
                i++; col++;
                if (i < n && (src[i] == '+' || src[i] == '-')) { i++; col++; }
                while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) { i++; col++; }
            }
            std::string raw;
            for (size_t k = start; k < i; k++) if (src[k] != '_') raw.push_back(src[k]);
            Tok tk;
            tk.text = raw;
            tk.line = sl;
            tk.col = sc;
            if (is_float) {
                tk.kind = TokKind::Float;
                tk.fval = std::strtod(raw.c_str(), nullptr);
            } else {
                tk.kind = TokKind::Int;
                tk.ival = std::strtoll(raw.c_str(), nullptr, 10);
            }
            out.push_back(std::move(tk));
            continue;
        }

        // identifier / keyword
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            size_t start = i;
            while (i < n && (std::isalnum(static_cast<unsigned char>(src[i])) || src[i] == '_')) {
                i++; col++;
            }
            std::string word = src.substr(start, i - start);
            auto it = KEYWORDS.find(word);
            push(it != KEYWORDS.end() ? it->second : TokKind::Ident, word, sl, sc);
            continue;
        }

        // 3-char operator
        if (i + 2 < n && src[i] == '/' && src[i + 1] == '/' && src[i + 2] == '=') {
            push(TokKind::SlashSlashEq, "//=", sl, sc);
            i += 3; col += 3;
            continue;
        }

        // 2-char operators
        if (i + 1 < n) {
            char c2 = src[i + 1];
            TokKind k2 = TokKind::Eof;
            if (c == '/' && c2 == '/') k2 = TokKind::SlashSlash;
            else if (c == '*' && c2 == '*') k2 = TokKind::StarStar;
            else if (c == '=' && c2 == '=') k2 = TokKind::EqEq;
            else if (c == '!' && c2 == '=') k2 = TokKind::BangEq;
            else if (c == '<' && c2 == '=') k2 = TokKind::LtEq;
            else if (c == '>' && c2 == '=') k2 = TokKind::GtEq;
            else if (c == '+' && c2 == '=') k2 = TokKind::PlusEq;
            else if (c == '-' && c2 == '=') k2 = TokKind::MinusEq;
            else if (c == '*' && c2 == '=') k2 = TokKind::StarEq;
            else if (c == '/' && c2 == '=') k2 = TokKind::SlashEq;
            else if (c == '%' && c2 == '=') k2 = TokKind::PercentEq;
            else if (c == '<' && c2 == '<') k2 = TokKind::LtLt;
            else if (c == '>' && c2 == '>') k2 = TokKind::GtGt;
            else if (c == '-' && c2 == '>') k2 = TokKind::Arrow;
            if (k2 != TokKind::Eof) {
                push(k2, src.substr(i, 2), sl, sc);
                i += 2; col += 2;
                continue;
            }
        }

        // 1-char operators & punctuation
        TokKind k1 = TokKind::Eof;
        switch (c) {
            case '+': k1 = TokKind::Plus; break;
            case '-': k1 = TokKind::Minus; break;
            case '*': k1 = TokKind::Star; break;
            case '/': k1 = TokKind::Slash; break;
            case '%': k1 = TokKind::Percent; break;
            case '=': k1 = TokKind::Eq; break;
            case '<': k1 = TokKind::Lt; break;
            case '>': k1 = TokKind::Gt; break;
            case '&': k1 = TokKind::Amp; break;
            case '|': k1 = TokKind::Pipe; break;
            case '^': k1 = TokKind::Caret; break;
            case '~': k1 = TokKind::Tilde; break;
            case '(': k1 = TokKind::LParen; paren_depth++; break;
            case ')': k1 = TokKind::RParen; if (paren_depth > 0) paren_depth--; break;
            case '[': k1 = TokKind::LBracket; paren_depth++; break;
            case ']': k1 = TokKind::RBracket; if (paren_depth > 0) paren_depth--; break;
            case ',': k1 = TokKind::Comma; break;
            case ':': k1 = TokKind::Colon; break;
            case '.': k1 = TokKind::Dot; break;
            default:
                err = {sl, sc, std::string("unexpected character: ") + c};
                return false;
        }
        push(k1, std::string(1, c), sl, sc);
        i++; col++;
    }

    if (!out.empty() && out.back().kind != TokKind::Newline && out.back().kind != TokKind::Dedent) {
        push(TokKind::Newline, "\\n", line, col);
    }
    while (indents.size() > 1) {
        indents.pop_back();
        push(TokKind::Dedent, "", line, 1);
    }
    push(TokKind::Eof, "", line, col);
    return true;
}
