#pragma once
#include "ast.hpp"
#include <string>
#include <vector>

struct ParseError {
    int line;
    int col;
    std::string msg;
};

bool parse_tokens(const std::vector<Tok>& toks, Program& out, ParseError& err);
