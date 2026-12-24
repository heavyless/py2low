#pragma once
#include "lexer.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

enum class TypeKind {
    Unknown,
    Void,
    Int,
    Float,
    Bool,
    Str,
    List,
    Struct
};

struct Type {
    TypeKind kind = TypeKind::Unknown;
    std::shared_ptr<Type> elem;
    std::string name;

    static Type unknown() { return {TypeKind::Unknown, nullptr, ""}; }
    static Type void_t() { return {TypeKind::Void, nullptr, ""}; }
    static Type int_t() { return {TypeKind::Int, nullptr, ""}; }
    static Type float_t() { return {TypeKind::Float, nullptr, ""}; }
    static Type bool_t() { return {TypeKind::Bool, nullptr, ""}; }
    static Type str_t() { return {TypeKind::Str, nullptr, ""}; }
    static Type list_of(const Type& e) { return {TypeKind::List, std::make_shared<Type>(e), ""}; }
    static Type struct_t(const std::string& n) { return {TypeKind::Struct, nullptr, n}; }

    bool is_num() const { return kind == TypeKind::Int || kind == TypeKind::Float || kind == TypeKind::Bool; }
    bool is_known() const { return kind != TypeKind::Unknown; }
};

struct Expr;
struct Stmt;
using ExprPtr = std::shared_ptr<Expr>;
using StmtPtr = std::shared_ptr<Stmt>;

enum class ExprKind {
    IntLit, FloatLit, BoolLit, StrLit, NoneLit,
    Var, Unary, Binary, Compare, Ternary,
    Call, Index, Attr, ListLit
};

struct Expr {
    ExprKind kind;
    int line = 1;
    Type ty = Type::unknown();

    int64_t ival = 0;
    double fval = 0.0;
    bool bval = false;
    std::string sval;

    TokKind op = TokKind::Eof;
    ExprPtr lhs;
    ExprPtr rhs;
    ExprPtr cond;

    std::vector<ExprPtr> args;
    std::vector<TokKind> cmp_ops;
};

struct Param {
    std::string name;
    std::string type_ann;
    ExprPtr def_val;
    Type ty = Type::unknown();
};

enum class StmtKind {
    Assign,
    MultiAssign,
    ExprStmt,
    If,
    While,
    ForRange,
    ForEach,
    Return,
    Break,
    Continue,
    Pass,
    FnDef,
    ClassDef
};

struct Stmt {
    StmtKind kind;
    int line = 1;

    // Assign
    ExprPtr target;
    std::string type_ann;
    ExprPtr value;
    TokKind aug_op = TokKind::Eof;

    // MultiAssign
    std::vector<std::string> targets;
    std::vector<ExprPtr> values;

    // If
    std::vector<std::pair<ExprPtr, std::vector<StmtPtr>>> branches;
    std::vector<StmtPtr> else_body;

    // While / For
    ExprPtr cond;
    std::string loop_var;
    ExprPtr range_start;
    ExprPtr range_stop;
    ExprPtr range_step;
    ExprPtr iter_expr;
    std::vector<StmtPtr> body;

    // FnDef / ClassDef
    std::string name;
    std::vector<Param> params;
    std::string ret_ann;
    Type ret_type = Type::unknown();
    std::vector<StmtPtr> methods;
};

struct Program {
    std::vector<StmtPtr> stmts;
};
