#include "emit_cpp.hpp"
#include "buf.hpp"
#include <cstdio>
#include <unordered_set>

namespace {

std::string cpp_escape(const std::string& s) {
    std::string r = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '\n': r += "\\n"; break;
            case '\t': r += "\\t"; break;
            case '\r': r += "\\r"; break;
            case '\\': r += "\\\\"; break;
            case '"': r += "\\\""; break;
            default: r.push_back(static_cast<char>(c)); break;
        }
    }
    r.push_back('"');
    return r;
}

std::string cpp_type(const Type& t) {
    switch (t.kind) {
        case TypeKind::Void: return "void";
        case TypeKind::Int: return "int64_t";
        case TypeKind::Float: return "double";
        case TypeKind::Bool: return "bool";
        case TypeKind::Str: return "std::string";
        case TypeKind::List:
            if (t.elem && t.elem->kind == TypeKind::Float) return "std::vector<double>";
            return "std::vector<int64_t>";
        case TypeKind::Struct: return t.name;
        default: return "int64_t";
    }
}

struct CppEmitter {
    const SemaInfo& info;
    Buf out;
    int ind = 0;
    int tmp_id = 0;
    std::unordered_set<std::string> declared;
    bool in_method = false;

    explicit CppEmitter(const SemaInfo& i) : info(i) {}

    void pad() { for (int i = 0; i < ind; i++) out << "    "; }
    std::string fresh() { return "_t" + std::to_string(tmp_id++); }

    std::string emit_expr(const ExprPtr& e) {
        if (!e) return "0";
        switch (e->kind) {
            case ExprKind::IntLit:
                return std::to_string(e->ival) + "LL";
            case ExprKind::FloatLit: {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.17g", e->fval);
                std::string s(buf);
                if (s.find('.') == std::string::npos && s.find('e') == std::string::npos) s += ".0";
                return s;
            }
            case ExprKind::BoolLit:
                return e->bval ? "true" : "false";
            case ExprKind::StrLit:
                return "std::string(" + cpp_escape(e->sval) + ")";
            case ExprKind::NoneLit:
                return "0";
            case ExprKind::Var:
                if (in_method && e->sval == "self") return "(*this)";
                return e->sval;
            case ExprKind::Unary: {
                std::string x = emit_expr(e->lhs);
                if (e->op == TokKind::Minus) return "(-" + x + ")";
                if (e->op == TokKind::Plus) return "(+" + x + ")";
                if (e->op == TokKind::Tilde) return "(~" + x + ")";
                if (e->op == TokKind::KwNot) return "(!" + x + ")";
                return x;
            }
            case ExprKind::Binary: {
                std::string l = emit_expr(e->lhs);
                std::string r = emit_expr(e->rhs);
                switch (e->op) {
                    case TokKind::Plus: return "(" + l + " + " + r + ")";
                    case TokKind::Minus: return "(" + l + " - " + r + ")";
                    case TokKind::Star: return "(" + l + " * " + r + ")";
                    case TokKind::Slash: return "(static_cast<double>(" + l + ") / static_cast<double>(" + r + "))";
                    case TokKind::SlashSlash:
                        if (e->ty.kind == TypeKind::Float)
                            return "std::floor(static_cast<double>(" + l + ") / static_cast<double>(" + r + "))";
                        return "py_floordiv(" + l + ", " + r + ")";
                    case TokKind::Percent:
                        if (e->ty.kind == TypeKind::Float)
                            return "std::fmod(static_cast<double>(" + l + "), static_cast<double>(" + r + "))";
                        return "py_mod(" + l + ", " + r + ")";
                    case TokKind::StarStar:
                        if (e->ty.kind == TypeKind::Float)
                            return "std::pow(static_cast<double>(" + l + "), static_cast<double>(" + r + "))";
                        return "py_pow_i64(" + l + ", " + r + ")";
                    case TokKind::KwAnd: return "(" + l + " && " + r + ")";
                    case TokKind::KwOr: return "(" + l + " || " + r + ")";
                    case TokKind::Amp: return "(" + l + " & " + r + ")";
                    case TokKind::Pipe: return "(" + l + " | " + r + ")";
                    case TokKind::Caret: return "(" + l + " ^ " + r + ")";
                    case TokKind::LtLt: return "(" + l + " << " + r + ")";
                    case TokKind::GtGt: return "(" + l + " >> " + r + ")";
                    default: return "(" + l + " + " + r + ")";
                }
            }
            case ExprKind::Compare: {
                std::string res = "(";
                for (size_t i = 0; i < e->cmp_ops.size(); i++) {
                    if (i > 0) res += " && ";
                    std::string op;
                    switch (e->cmp_ops[i]) {
                        case TokKind::EqEq: op = "=="; break;
                        case TokKind::BangEq: op = "!="; break;
                        case TokKind::Lt: op = "<"; break;
                        case TokKind::LtEq: op = "<="; break;
                        case TokKind::Gt: op = ">"; break;
                        case TokKind::GtEq: op = ">="; break;
                        default: op = "=="; break;
                    }
                    res += "(" + emit_expr(e->args[i]) + " " + op + " " + emit_expr(e->args[i + 1]) + ")";
                }
                res += ")";
                return res;
            }
            case ExprKind::Ternary:
                return "(" + emit_expr(e->cond) + " ? " + emit_expr(e->lhs) + " : " + emit_expr(e->rhs) + ")";
            case ExprKind::ListLit: {
                std::string s = cpp_type(e->ty) + "{";
                for (size_t i = 0; i < e->args.size(); i++) {
                    if (i > 0) s += ", ";
                    s += emit_expr(e->args[i]);
                }
                s += "}";
                return s;
            }
            case ExprKind::Index:
                return "py_at(" + emit_expr(e->lhs) + ", " + emit_expr(e->rhs) + ")";
            case ExprKind::Attr:
                if (in_method && e->lhs->kind == ExprKind::Var && e->lhs->sval == "self") {
                    return "this->" + e->sval;
                }
                return emit_expr(e->lhs) + "." + e->sval;
            case ExprKind::Call: {
                if (e->lhs->kind == ExprKind::Var) {
                    const std::string& fn = e->lhs->sval;
                    if (fn == "len" && e->args.size() == 1)
                        return "static_cast<int64_t>((" + emit_expr(e->args[0]) + ").size())";
                    if (fn == "int" && e->args.size() == 1)
                        return "static_cast<int64_t>(" + emit_expr(e->args[0]) + ")";
                    if (fn == "float" && e->args.size() == 1)
                        return "static_cast<double>(" + emit_expr(e->args[0]) + ")";
                    if (fn == "abs" && e->args.size() == 1)
                        return "std::abs(" + emit_expr(e->args[0]) + ")";
                    if (fn == "pow" && e->args.size() == 2) {
                        if (e->ty.kind == TypeKind::Float)
                            return "std::pow(static_cast<double>(" + emit_expr(e->args[0]) + "), static_cast<double>(" + emit_expr(e->args[1]) + "))";
                        return "py_pow_i64(" + emit_expr(e->args[0]) + ", " + emit_expr(e->args[1]) + ")";
                    }
                    if (fn == "min" && e->args.size() == 2) {
                        std::string a = emit_expr(e->args[0]);
                        std::string b = emit_expr(e->args[1]);
                        return "((" + a + ") < (" + b + ") ? (" + a + ") : (" + b + "))";
                    }
                    if (fn == "max" && e->args.size() == 2) {
                        std::string a = emit_expr(e->args[0]);
                        std::string b = emit_expr(e->args[1]);
                        return "((" + a + ") > (" + b + ") ? (" + a + ") : (" + b + "))";
                    }
                    if (fn == "sum" && e->args.size() == 1)
                        return "py_sum(" + emit_expr(e->args[0]) + ")";
                    std::string s = fn + "(";
                    for (size_t i = 0; i < e->args.size(); i++) {
                        if (i > 0) s += ", ";
                        s += emit_expr(e->args[i]);
                    }
                    s += ")";
                    return s;
                }
                if (e->lhs->kind == ExprKind::Attr) {
                    const std::string& m = e->lhs->sval;
                    if (e->lhs->lhs->ty.kind == TypeKind::List && m == "append" && e->args.size() == 1) {
                        return emit_expr(e->lhs->lhs) + ".push_back(" + emit_expr(e->args[0]) + ")";
                    }
                    std::string recv = (in_method && e->lhs->lhs->kind == ExprKind::Var && e->lhs->lhs->sval == "self")
                                           ? "this->" : (emit_expr(e->lhs->lhs) + ".");
                    std::string s = recv + m + "(";
                    for (size_t i = 0; i < e->args.size(); i++) {
                        if (i > 0) s += ", ";
                        s += emit_expr(e->args[i]);
                    }
                    s += ")";
                    return s;
                }
                return "0";
            }
        }
        return "0";
    }

    void emit_stmts(const std::vector<StmtPtr>& stmts) {
        for (auto& s : stmts) emit_stmt(s);
    }

    void emit_stmt(const StmtPtr& s) {
        switch (s->kind) {
            case StmtKind::Pass:
                break;
            case StmtKind::Break:
                pad(); out << "break;\n";
                break;
            case StmtKind::Continue:
                pad(); out << "continue;\n";
                break;
            case StmtKind::Return:
                pad();
                if (s->value) out << "return " << emit_expr(s->value) << ";\n";
                else out << "return;\n";
                break;
            case StmtKind::ExprStmt:
                if (s->value->kind == ExprKind::Call && s->value->lhs->kind == ExprKind::Var &&
                    s->value->lhs->sval == "print") {
                    pad();
                    out << "py_print(";
                    for (size_t i = 0; i < s->value->args.size(); i++) {
                        if (i > 0) out << ", ";
                        out << emit_expr(s->value->args[i]);
                    }
                    out << ");\n";
                } else {
                    pad(); out << emit_expr(s->value) << ";\n";
                }
                break;
            case StmtKind::Assign: {
                if (s->target->kind == ExprKind::Var && s->aug_op == TokKind::Eof) {
                    const std::string& v = s->target->sval;
                    bool is_new = (declared.find(v) == declared.end());
                    if (is_new) declared.insert(v);
                    pad();
                    if (is_new) out << cpp_type(s->target->ty) << " ";
                    out << v;
                    if (s->value) out << " = " << emit_expr(s->value);
                    out << ";\n";
                } else if (s->aug_op == TokKind::SlashSlashEq) {
                    std::string t = emit_expr(s->target);
                    pad(); out << t << " = py_floordiv(" << t << ", " << emit_expr(s->value) << ");\n";
                } else if (s->aug_op == TokKind::PercentEq) {
                    std::string t = emit_expr(s->target);
                    pad(); out << t << " = py_mod(" << t << ", " << emit_expr(s->value) << ");\n";
                } else {
                    std::string op = "=";
                    if (s->aug_op == TokKind::PlusEq) op = "+=";
                    else if (s->aug_op == TokKind::MinusEq) op = "-=";
                    else if (s->aug_op == TokKind::StarEq) op = "*=";
                    else if (s->aug_op == TokKind::SlashEq) op = "/=";
                    pad(); out << emit_expr(s->target) << " " << op << " " << emit_expr(s->value) << ";\n";
                }
                break;
            }
            case StmtKind::MultiAssign: {
                std::vector<std::string> tmps;
                for (size_t i = 0; i < s->values.size(); i++) {
                    std::string t = fresh();
                    tmps.push_back(t);
                    pad(); out << "auto " << t << " = " << emit_expr(s->values[i]) << ";\n";
                }
                for (size_t i = 0; i < s->targets.size(); i++) {
                    const std::string& v = s->targets[i];
                    bool is_new = (declared.find(v) == declared.end());
                    if (is_new) declared.insert(v);
                    pad();
                    if (is_new) out << cpp_type(s->values[i]->ty) << " ";
                    out << v << " = " << tmps[i] << ";\n";
                }
                break;
            }
            case StmtKind::If:
                for (size_t i = 0; i < s->branches.size(); i++) {
                    pad();
                    out << (i == 0 ? "if (" : "else if (") << emit_expr(s->branches[i].first) << ") {\n";
                    ind++;
                    emit_stmts(s->branches[i].second);
                    ind--;
                    pad(); out << "}\n";
                }
                if (!s->else_body.empty()) {
                    pad(); out << "else {\n";
                    ind++;
                    emit_stmts(s->else_body);
                    ind--;
                    pad(); out << "}\n";
                }
                break;
            case StmtKind::While:
                pad(); out << "while (" << emit_expr(s->cond) << ") {\n";
                ind++;
                emit_stmts(s->body);
                ind--;
                pad(); out << "}\n";
                break;
            case StmtKind::ForRange: {
                std::string start = emit_expr(s->range_start);
                std::string stop = emit_expr(s->range_stop);
                std::string v = s->loop_var;
                bool is_new = (declared.find(v) == declared.end());
                if (is_new) declared.insert(v);
                if (!s->range_step) {
                    pad();
                    out << "for (" << (is_new ? "int64_t " : "") << v << " = " << start
                        << "; " << v << " < " << stop << "; " << v << "++) {\n";
                } else {
                    std::string step_var = fresh();
                    pad(); out << "int64_t " << step_var << " = " << emit_expr(s->range_step) << ";\n";
                    pad();
                    out << "for (" << (is_new ? "int64_t " : "") << v << " = " << start
                        << "; (" << step_var << " > 0 ? " << v << " < " << stop
                        << " : " << v << " > " << stop << "); " << v << " += " << step_var << ") {\n";
                }
                ind++;
                emit_stmts(s->body);
                ind--;
                pad(); out << "}\n";
                break;
            }
            case StmtKind::ForEach:
                pad(); out << "for (auto " << s->loop_var << " : " << emit_expr(s->iter_expr) << ") {\n";
                declared.insert(s->loop_var);
                ind++;
                emit_stmts(s->body);
                ind--;
                pad(); out << "}\n";
                break;
            case StmtKind::FnDef:
            case StmtKind::ClassDef:
                break;
        }
    }
};

} // namespace

std::string emit_cpp(const Program& prog, const SemaInfo& info) {
    CppEmitter em(info);
    em.out << "#include <cstdint>\n";
    if (info.uses_print) em.out << "#include <cstdio>\n#include <iostream>\n";
    if (info.uses_list_i64 || info.uses_list_f64) em.out << "#include <vector>\n";
    if (info.uses_str) em.out << "#include <string>\n";
    if (info.uses_math || info.uses_floordiv || info.uses_mod) em.out << "#include <cmath>\n";
    em.out << "#include <cstdlib>\n\n";

    if (info.uses_print) {
        em.out << "static void py_put(int64_t x) { std::printf(\"%lld\", (long long)x); }\n"
               << "static void py_put(double x) {\n"
               << "    if (x == (double)(int64_t)x && x > -1e15 && x < 1e15) std::printf(\"%.1f\", x);\n"
               << "    else std::printf(\"%.15g\", x);\n"
               << "}\n"
               << "static void py_put(bool x) { std::fputs(x ? \"True\" : \"False\", stdout); }\n"
               << "static void py_put(const char* x) { std::fputs(x, stdout); }\n";
        if (info.uses_str)
            em.out << "static void py_put(const std::string& x) { std::fputs(x.c_str(), stdout); }\n";
        em.out << "static void py_print() { std::putchar('\\n'); }\n"
               << "template <typename T, typename... Ts>\n"
               << "static void py_print(const T& first, const Ts&... rest) {\n"
               << "    py_put(first);\n"
               << "    if constexpr (sizeof...(rest) > 0) { std::putchar(' '); py_print(rest...); }\n"
               << "    else std::putchar('\\n');\n"
               << "}\n\n";
    }
    if (info.uses_floordiv) {
        em.out << "static int64_t py_floordiv(int64_t a, int64_t b) {\n"
               << "    int64_t q = a / b, r = a % b;\n"
               << "    if (r != 0 && ((r < 0) != (b < 0))) q--;\n"
               << "    return q;\n"
               << "}\n\n";
    }
    if (info.uses_mod) {
        em.out << "static int64_t py_mod(int64_t a, int64_t b) {\n"
               << "    int64_t r = a % b;\n"
               << "    if (r != 0 && ((r < 0) != (b < 0))) r += b;\n"
               << "    return r;\n"
               << "}\n\n";
    }
    if (info.uses_pow_int) {
        em.out << "static int64_t py_pow_i64(int64_t b, int64_t e) {\n"
               << "    int64_t r = 1;\n"
               << "    while (e > 0) { if (e & 1) r *= b; b *= b; e >>= 1; }\n"
               << "    return r;\n"
               << "}\n\n";
    }
    if (info.uses_list_i64 || info.uses_list_f64) {
        em.out << "template <typename T>\n"
               << "static T& py_at(std::vector<T>& v, int64_t i) { if (i < 0) i += (int64_t)v.size(); return v[i]; }\n"
               << "template <typename T>\n"
               << "static T py_sum(const std::vector<T>& v) { T s = 0; for (auto x : v) s += x; return s; }\n\n";
    }

    // Classes
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::ClassDef) continue;
        const auto& ci = info.classes.at(s->name);
        em.out << "struct " << ci.name << " {\n";
        for (auto& f : ci.fields) {
            em.out << "    " << cpp_type(f.ty) << " " << f.name << "{};\n";
        }
        em.in_method = true;
        for (auto& m : s->methods) {
            const auto& fi = ci.methods.at(m->name);
            em.declared.clear();
            if (m->name == "__init__") {
                em.out << "    " << ci.name << "(";
                for (size_t i = 1; i < fi.params.size(); i++) {
                    if (i > 1) em.out << ", ";
                    em.out << cpp_type(fi.params[i].ty) << " " << fi.params[i].name;
                    if (fi.params[i].def_val) em.out << " = " << em.emit_expr(fi.params[i].def_val);
                    em.declared.insert(fi.params[i].name);
                }
                em.out << ") {\n";
                em.ind = 2;
                em.emit_stmts(m->body);
                em.out << "    }\n";
            } else {
                em.out << "    " << cpp_type(fi.ret_type) << " " << m->name << "(";
                for (size_t i = 1; i < fi.params.size(); i++) {
                    if (i > 1) em.out << ", ";
                    em.out << cpp_type(fi.params[i].ty) << " " << fi.params[i].name;
                    if (fi.params[i].def_val) em.out << " = " << em.emit_expr(fi.params[i].def_val);
                    em.declared.insert(fi.params[i].name);
                }
                em.out << ") {\n";
                em.ind = 2;
                em.emit_stmts(m->body);
                em.out << "    }\n";
            }
        }
        em.in_method = false;
        em.out << "};\n\n";
    }

    // Forward declarations for free functions
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::FnDef) continue;
        const auto& fi = info.funcs.at(s->name);
        em.out << "static " << cpp_type(fi.ret_type) << " " << fi.name << "(";
        for (size_t i = 0; i < fi.params.size(); i++) {
            if (i > 0) em.out << ", ";
            em.out << cpp_type(fi.params[i].ty) << " " << fi.params[i].name;
            if (fi.params[i].def_val) em.out << " = " << em.emit_expr(fi.params[i].def_val);
        }
        em.out << ");\n";
    }
    if (!info.funcs.empty()) em.out << "\n";

    // Free function bodies
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::FnDef) continue;
        const auto& fi = info.funcs.at(s->name);
        em.declared.clear();
        em.out << "static " << cpp_type(fi.ret_type) << " " << fi.name << "(";
        for (size_t i = 0; i < fi.params.size(); i++) {
            if (i > 0) em.out << ", ";
            em.out << cpp_type(fi.params[i].ty) << " " << fi.params[i].name;
            em.declared.insert(fi.params[i].name);
        }
        em.out << ") {\n";
        em.ind = 1;
        em.emit_stmts(s->body);
        em.out << "}\n\n";
    }

    // main
    em.declared.clear();
    em.out << "int main() {\n";
    em.ind = 1;
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::FnDef && s->kind != StmtKind::ClassDef) {
            em.emit_stmt(s);
        }
    }
    em.out << "    return 0;\n}\n";
    return em.out.s;
}
