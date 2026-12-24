#include "emit_c.hpp"
#include "buf.hpp"
#include <cstdio>
#include <unordered_set>

namespace {

std::string c_escape(const std::string& s) {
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

std::string c_type(const Type& t) {
    switch (t.kind) {
        case TypeKind::Void: return "void";
        case TypeKind::Int: return "int64_t";
        case TypeKind::Float: return "double";
        case TypeKind::Bool: return "bool";
        case TypeKind::Str: return "const char*";
        case TypeKind::List:
            if (t.elem && t.elem->kind == TypeKind::Float) return "VecF64";
            return "VecI64";
        case TypeKind::Struct: return t.name;
        default: return "int64_t";
    }
}

struct CEmitter {
    const SemaInfo& info;
    Buf out;
    int ind = 0;
    int tmp_id = 0;
    std::unordered_set<std::string> declared;
    const ClassInfo* cur_cls = nullptr;
    bool in_method = false;

    explicit CEmitter(const SemaInfo& i) : info(i) {}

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
                return c_escape(e->sval);
            case ExprKind::NoneLit:
                return "0";
            case ExprKind::Var:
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
                    case TokKind::Slash: return "((double)(" + l + ") / (double)(" + r + "))";
                    case TokKind::SlashSlash:
                        if (e->ty.kind == TypeKind::Float)
                            return "floor((double)(" + l + ") / (double)(" + r + "))";
                        return "py_floordiv(" + l + ", " + r + ")";
                    case TokKind::Percent:
                        if (e->ty.kind == TypeKind::Float)
                            return "fmod((double)(" + l + "), (double)(" + r + "))";
                        return "py_mod(" + l + ", " + r + ")";
                    case TokKind::StarStar:
                        if (e->ty.kind == TypeKind::Float)
                            return "pow((double)(" + l + "), (double)(" + r + "))";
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
                bool is_f = (e->ty.elem && e->ty.elem->kind == TypeKind::Float);
                if (e->args.empty()) return is_f ? "vec_f64_new()" : "vec_i64_new()";
                std::string s = is_f ? "vec_f64_from((double[]){" : "vec_i64_from((int64_t[]){";
                for (size_t i = 0; i < e->args.size(); i++) {
                    if (i > 0) s += ", ";
                    s += emit_expr(e->args[i]);
                }
                s += "}, " + std::to_string(e->args.size()) + ")";
                return s;
            }
            case ExprKind::Index: {
                bool is_f = (e->lhs->ty.kind == TypeKind::List && e->lhs->ty.elem &&
                             e->lhs->ty.elem->kind == TypeKind::Float);
                std::string b = emit_expr(e->lhs);
                std::string idx = emit_expr(e->rhs);
                return (is_f ? "(*vec_f64_at(&" : "(*vec_i64_at(&") + b + ", " + idx + "))";
            }
            case ExprKind::Attr: {
                std::string b = emit_expr(e->lhs);
                if (in_method && e->lhs->kind == ExprKind::Var && e->lhs->sval == "self") {
                    return "self->" + e->sval;
                }
                return b + "." + e->sval;
            }
            case ExprKind::Call: {
                if (e->lhs->kind == ExprKind::Var) {
                    const std::string& fn = e->lhs->sval;
                    if (fn == "len" && e->args.size() == 1) {
                        if (e->args[0]->ty.kind == TypeKind::Str)
                            return "(int64_t)strlen(" + emit_expr(e->args[0]) + ")";
                        return "(int64_t)(" + emit_expr(e->args[0]) + ").len";
                    }
                    if (fn == "int" && e->args.size() == 1)
                        return "(int64_t)(" + emit_expr(e->args[0]) + ")";
                    if (fn == "float" && e->args.size() == 1)
                        return "(double)(" + emit_expr(e->args[0]) + ")";
                    if (fn == "abs" && e->args.size() == 1) {
                        if (e->ty.kind == TypeKind::Float)
                            return "fabs(" + emit_expr(e->args[0]) + ")";
                        return "llabs(" + emit_expr(e->args[0]) + ")";
                    }
                    if (fn == "pow" && e->args.size() == 2) {
                        if (e->ty.kind == TypeKind::Float)
                            return "pow((double)(" + emit_expr(e->args[0]) + "), (double)(" + emit_expr(e->args[1]) + "))";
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
                    if (fn == "sum" && e->args.size() == 1) {
                        bool is_f = (e->ty.kind == TypeKind::Float);
                        return (is_f ? "vec_f64_sum(&" : "vec_i64_sum(&") + emit_expr(e->args[0]) + ")";
                    }
                    // Class constructor
                    if (info.classes.count(fn)) {
                        std::string s = fn + "_new(";
                        for (size_t i = 0; i < e->args.size(); i++) {
                            if (i > 0) s += ", ";
                            s += emit_expr(e->args[i]);
                        }
                        s += ")";
                        return s;
                    }
                    // Regular function call (fill defaults if omitted)
                    std::string s = fn + "(";
                    auto fit = info.funcs.find(fn);
                    size_t n_params = (fit != info.funcs.end()) ? fit->second.params.size() : e->args.size();
                    for (size_t i = 0; i < n_params; i++) {
                        if (i > 0) s += ", ";
                        if (i < e->args.size()) s += emit_expr(e->args[i]);
                        else if (fit != info.funcs.end() && fit->second.params[i].def_val)
                            s += emit_expr(fit->second.params[i].def_val);
                        else s += "0";
                    }
                    s += ")";
                    return s;
                }
                if (e->lhs->kind == ExprKind::Attr) {
                    const std::string& m = e->lhs->sval;
                    Type bt = e->lhs->lhs->ty;
                    if (bt.kind == TypeKind::List && m == "append" && e->args.size() == 1) {
                        bool is_f = (bt.elem && bt.elem->kind == TypeKind::Float);
                        return (is_f ? "vec_f64_push(&" : "vec_i64_push(&") +
                               emit_expr(e->lhs->lhs) + ", " + emit_expr(e->args[0]) + ")";
                    }
                    if (bt.kind == TypeKind::Struct) {
                        std::string recv = emit_expr(e->lhs->lhs);
                        bool is_self = (in_method && e->lhs->lhs->kind == ExprKind::Var && e->lhs->lhs->sval == "self");
                        std::string s = bt.name + "_" + m + "(" + (is_self ? recv : "&" + recv);
                        for (size_t i = 0; i < e->args.size(); i++) {
                            s += ", " + emit_expr(e->args[i]);
                        }
                        s += ")";
                        return s;
                    }
                }
                return "0";
            }
        }
        return "0";
    }

    void emit_print(const ExprPtr& call) {
        if (call->args.empty()) {
            pad(); out << "putchar('\\n');\n";
            return;
        }
        for (size_t i = 0; i < call->args.size(); i++) {
            if (i > 0) { pad(); out << "putchar(' ');\n"; }
            auto& a = call->args[i];
            pad();
            switch (a->ty.kind) {
                case TypeKind::Float:
                    out << "py_print_f64(" << emit_expr(a) << ");\n";
                    break;
                case TypeKind::Bool:
                    out << "fputs((" << emit_expr(a) << ") ? \"True\" : \"False\", stdout);\n";
                    break;
                case TypeKind::Str:
                    out << "fputs(" << emit_expr(a) << ", stdout);\n";
                    break;
                default:
                    out << "printf(\"%lld\", (long long)(" << emit_expr(a) << "));\n";
                    break;
            }
        }
        pad(); out << "putchar('\\n');\n";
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
                    emit_print(s->value);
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
                    if (is_new) out << c_type(s->target->ty) << " ";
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
                    pad(); out << c_type(s->values[i]->ty) << " " << t << " = " << emit_expr(s->values[i]) << ";\n";
                }
                for (size_t i = 0; i < s->targets.size(); i++) {
                    const std::string& v = s->targets[i];
                    bool is_new = (declared.find(v) == declared.end());
                    if (is_new) declared.insert(v);
                    pad();
                    if (is_new) out << c_type(s->values[i]->ty) << " ";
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
            case StmtKind::ForEach: {
                std::string it_v = fresh();
                std::string idx_v = fresh();
                Type et = (s->iter_expr->ty.kind == TypeKind::List && s->iter_expr->ty.elem)
                              ? *s->iter_expr->ty.elem : Type::int_t();
                pad(); out << c_type(s->iter_expr->ty) << " " << it_v << " = " << emit_expr(s->iter_expr) << ";\n";
                pad(); out << "for (size_t " << idx_v << " = 0; " << idx_v << " < " << it_v << ".len; " << idx_v << "++) {\n";
                ind++;
                pad(); out << c_type(et) << " " << s->loop_var << " = " << it_v << ".data[" << idx_v << "];\n";
                declared.insert(s->loop_var);
                emit_stmts(s->body);
                ind--;
                pad(); out << "}\n";
                break;
            }
            case StmtKind::FnDef:
            case StmtKind::ClassDef:
                break;
        }
    }
};

} // namespace

std::string emit_c(const Program& prog, const SemaInfo& info) {
    CEmitter em(info);
    em.out << "#include <stdint.h>\n#include <stdbool.h>\n";
    if (info.uses_print) em.out << "#include <stdio.h>\n";
    if (info.uses_list_i64 || info.uses_list_f64 || true) em.out << "#include <stdlib.h>\n";
    if (info.uses_str) em.out << "#include <string.h>\n";
    if (info.uses_math || info.uses_floordiv || info.uses_mod) em.out << "#include <math.h>\n";
    em.out << "\n";

    if (info.uses_print) {
        em.out << "static void py_print_f64(double x) {\n"
               << "    if (x == (double)(int64_t)x && x > -1e15 && x < 1e15) printf(\"%.1f\", x);\n"
               << "    else printf(\"%.15g\", x);\n"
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
    if (info.uses_list_i64) {
        em.out << "typedef struct { int64_t *data; size_t len, cap; } VecI64;\n"
               << "static VecI64 vec_i64_new(void) { VecI64 v = {NULL, 0, 0}; return v; }\n"
               << "static void vec_i64_push(VecI64 *v, int64_t x) {\n"
               << "    if (v->len == v->cap) { v->cap = v->cap ? v->cap * 2 : 8; v->data = (int64_t*)realloc(v->data, v->cap * sizeof(int64_t)); }\n"
               << "    v->data[v->len++] = x;\n"
               << "}\n"
               << "static VecI64 vec_i64_from(const int64_t *arr, size_t n) {\n"
               << "    VecI64 v = vec_i64_new(); for (size_t i = 0; i < n; i++) vec_i64_push(&v, arr[i]); return v;\n"
               << "}\n"
               << "static int64_t* vec_i64_at(VecI64 *v, int64_t i) { if (i < 0) i += (int64_t)v->len; return &v->data[i]; }\n"
               << "static int64_t vec_i64_sum(const VecI64 *v) { int64_t s = 0; for (size_t i = 0; i < v->len; i++) s += v->data[i]; return s; }\n\n";
    }
    if (info.uses_list_f64) {
        em.out << "typedef struct { double *data; size_t len, cap; } VecF64;\n"
               << "static VecF64 vec_f64_new(void) { VecF64 v = {NULL, 0, 0}; return v; }\n"
               << "static void vec_f64_push(VecF64 *v, double x) {\n"
               << "    if (v->len == v->cap) { v->cap = v->cap ? v->cap * 2 : 8; v->data = (double*)realloc(v->data, v->cap * sizeof(double)); }\n"
               << "    v->data[v->len++] = x;\n"
               << "}\n"
               << "static VecF64 vec_f64_from(const double *arr, size_t n) {\n"
               << "    VecF64 v = vec_f64_new(); for (size_t i = 0; i < n; i++) vec_f64_push(&v, arr[i]); return v;\n"
               << "}\n"
               << "static double* vec_f64_at(VecF64 *v, int64_t i) { if (i < 0) i += (int64_t)v->len; return &v->data[i]; }\n"
               << "static double vec_f64_sum(const VecF64 *v) { double s = 0; for (size_t i = 0; i < v->len; i++) s += v->data[i]; return s; }\n\n";
    }

    // Classes
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::ClassDef) continue;
        const auto& ci = info.classes.at(s->name);
        em.out << "typedef struct {\n";
        for (auto& f : ci.fields) {
            em.out << "    " << c_type(f.ty) << " " << f.name << ";\n";
        }
        if (ci.fields.empty()) em.out << "    int _dummy;\n";
        em.out << "} " << ci.name << ";\n\n";

        em.cur_cls = &ci;
        em.in_method = true;
        for (auto& m : s->methods) {
            const auto& fi = ci.methods.at(m->name);
            em.declared.clear();
            if (m->name == "__init__") {
                em.out << "static " << ci.name << " " << ci.name << "_new(";
                for (size_t i = 1; i < fi.params.size(); i++) {
                    if (i > 1) em.out << ", ";
                    em.out << c_type(fi.params[i].ty) << " " << fi.params[i].name;
                    em.declared.insert(fi.params[i].name);
                }
                if (fi.params.size() <= 1) em.out << "void";
                em.out << ") {\n";
                em.ind = 1;
                em.out << "    " << ci.name << " _self = {0};\n";
                em.out << "    " << ci.name << " *self = &_self;\n";
                em.declared.insert("self");
                em.emit_stmts(m->body);
                em.out << "    return _self;\n}\n\n";
            } else {
                em.out << "static " << c_type(fi.ret_type) << " " << ci.name << "_" << m->name << "(" << ci.name << " *self";
                em.declared.insert("self");
                for (size_t i = 1; i < fi.params.size(); i++) {
                    em.out << ", " << c_type(fi.params[i].ty) << " " << fi.params[i].name;
                    em.declared.insert(fi.params[i].name);
                }
                em.out << ") {\n";
                em.ind = 1;
                em.emit_stmts(m->body);
                em.out << "}\n\n";
            }
        }
        em.in_method = false;
        em.cur_cls = nullptr;
    }

    // Forward declarations for free functions
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::FnDef) continue;
        const auto& fi = info.funcs.at(s->name);
        em.out << "static " << c_type(fi.ret_type) << " " << fi.name << "(";
        for (size_t i = 0; i < fi.params.size(); i++) {
            if (i > 0) em.out << ", ";
            em.out << c_type(fi.params[i].ty) << " " << fi.params[i].name;
        }
        if (fi.params.empty()) em.out << "void";
        em.out << ");\n";
    }
    if (!info.funcs.empty()) em.out << "\n";

    // Free function bodies
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::FnDef) continue;
        const auto& fi = info.funcs.at(s->name);
        em.declared.clear();
        em.out << "static " << c_type(fi.ret_type) << " " << fi.name << "(";
        for (size_t i = 0; i < fi.params.size(); i++) {
            if (i > 0) em.out << ", ";
            em.out << c_type(fi.params[i].ty) << " " << fi.params[i].name;
            em.declared.insert(fi.params[i].name);
        }
        if (fi.params.empty()) em.out << "void";
        em.out << ") {\n";
        em.ind = 1;
        em.emit_stmts(s->body);
        em.out << "}\n\n";
    }

    // main
    em.declared.clear();
    em.out << "int main(void) {\n";
    em.ind = 1;
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::FnDef && s->kind != StmtKind::ClassDef) {
            em.emit_stmt(s);
        }
    }
    em.out << "    return 0;\n}\n";
    return em.out.s;
}
