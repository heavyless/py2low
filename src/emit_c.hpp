#pragma once
#include "ast.hpp"
#include "sema.hpp"
#include <string>

std::string emit_c(const Program& prog, const SemaInfo& info);
