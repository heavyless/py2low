#pragma once
#include "ast.hpp"
#include "sema.hpp"
#include <string>

enum class AsmAbi {
    Win64,
    SysV
};

std::string emit_asm(const Program& prog, const SemaInfo& info, AsmAbi abi = AsmAbi::Win64);
