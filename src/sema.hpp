#pragma once
#include "ast.hpp"
#include <string>
#include <unordered_map>
#include <vector>

struct FnInfo {
    std::string name;
    std::string owner_class; // empty for free functions
    std::vector<Param> params;
    Type ret_type = Type::void_t();
    std::unordered_map<std::string, Type> locals;
    std::vector<std::string> local_order;
    bool has_return_val = false;
};

struct FieldInfo {
    std::string name;
    Type ty = Type::int_t();
    int offset = 0;
};

struct ClassInfo {
    std::string name;
    std::vector<FieldInfo> fields;
    std::unordered_map<std::string, int> field_idx;
    std::unordered_map<std::string, FnInfo> methods;
    int byte_size = 0;
};

struct SemaInfo {
    std::unordered_map<std::string, FnInfo> funcs;
    std::unordered_map<std::string, ClassInfo> classes;
    std::unordered_map<std::string, Type> main_locals;
    std::vector<std::string> main_local_order;

    bool uses_print = false;
    bool uses_math = false;
    bool uses_floordiv = false;
    bool uses_mod = false;
    bool uses_pow_int = false;
    bool uses_list_i64 = false;
    bool uses_list_f64 = false;
    bool uses_str = false;
};

Type parse_type_name(const std::string& ann);
void analyze_program(Program& prog, SemaInfo& info);
