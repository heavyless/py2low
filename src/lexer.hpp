#pragma once
#include <cstdint>
#include <string>
#include <vector>

enum class TokKind {
    Eof, Newline, Indent, Dedent,
    Ident, Int, Float, Str,

    KwDef, KwReturn, KwIf, KwElif, KwElse,
    KwWhile, KwFor, KwIn, KwBreak, KwContinue, KwPass,
    KwAnd, KwOr, KwNot, KwTrue, KwFalse, KwNone, KwClass,

    Plus, Minus, Star, Slash, SlashSlash, Percent, StarStar,
    Eq, EqEq, BangEq, Lt, LtEq, Gt, GtEq,
    PlusEq, MinusEq, StarEq, SlashEq, SlashSlashEq, PercentEq,
    Amp, Pipe, Caret, Tilde, LtLt, GtGt, Arrow,

    LParen, RParen, LBracket, RBracket, Comma, Colon, Dot
};

struct Tok {
    TokKind kind = TokKind::Eof;
    std::string text;
    int64_t ival = 0;
    double fval = 0.0;
    int line = 1;
    int col = 1;
};

struct LexError {
    int line;
    int col;
    std::string msg;
};

bool lex_source(const std::string& src, std::vector<Tok>& out, LexError& err);
const char* tok_name(TokKind k);
