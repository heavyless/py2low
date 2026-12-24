#include "sema.hpp"

Type parse_type_name(const std::string& ann) {
    if (ann.empty()) return Type::unknown();
    if (ann == "int") return Type::int_t();
    if (ann == "float") return Type::float_t();
    if (ann == "bool") return Type::bool_t();
    if (ann == "str") return Type::str_t();
    if (ann == "None") return Type::void_t();
    if (ann.rfind("list[", 0) == 0 && ann.back() == ']') {
        return Type::list_of(parse_type_name(ann.substr(5, ann.size() - 6)));
    }
    if (ann == "list") return Type::list_of(Type::int_t());
    return Type::struct_t(ann);
}

namespace {

Type unify(const Type& a, const Type& b) {
    if (!a.is_known()) return b;
    if (!b.is_known()) return a;
    if (a.kind == b.kind) {
        if (a.kind == TypeKind::List && a.elem && b.elem) {
            return Type::list_of(unify(*a.elem, *b.elem));
        }
        return a;
    }
    if ((a.kind == TypeKind::Int && b.kind == TypeKind::Float) ||
        (a.kind == TypeKind::Float && b.kind == TypeKind::Int)) {
        return Type::float_t();
    }
    if ((a.kind == TypeKind::Bool && b.kind == TypeKind::Int) ||
        (a.kind == TypeKind::Int && b.kind == TypeKind::Bool)) {
        return Type::int_t();
    }
    return a;
}

struct Analyzer {
    SemaInfo& info;
    std::unordered_map<std::string, Type>* cur_locals = nullptr;
    std::vector<std::string>* cur_order = nullptr;
    FnInfo* cur_fn = nullptr;
    ClassInfo* cur_cls = nullptr;

    void declare_local(const std::string& name, const Type& ty) {
        if (!cur_locals) return;
        auto it = cur_locals->find(name);
        if (it == cur_locals->end()) {
            (*cur_locals)[name] = ty;
            if (cur_order) cur_order->push_back(name);
        } else {
            it->second = unify(it->second, ty);
        }
    }

    Type lookup_var(const std::string& name) {
        if (cur_fn) {
            for (auto& p : cur_fn->params) {
                if (p.name == name) return p.ty.is_known() ? p.ty : Type::int_t();
            }
        }
        if (cur_locals) {
            auto it = cur_locals->find(name);
            if (it != cur_locals->end()) return it->second;
        }
        auto mit = info.main_locals.find(name);
        if (mit != info.main_locals.end()) return mit->second;
        return Type::unknown();
    }

    void mark_list(const Type& t) {
        if (t.kind != TypeKind::List) return;
        if (t.elem && t.elem->kind == TypeKind::Float) info.uses_list_f64 = true;
        else info.uses_list_i64 = true;
    }

    Type infer_expr(ExprPtr e) {
        if (!e) return Type::void_t();
        switch (e->kind) {
            case ExprKind::IntLit:
                e->ty = Type::int_t();
                return e->ty;
            case ExprKind::FloatLit:
                e->ty = Type::float_t();
                return e->ty;
            case ExprKind::BoolLit:
                e->ty = Type::bool_t();
                return e->ty;
            case ExprKind::StrLit:
                info.uses_str = true;
                e->ty = Type::str_t();
                return e->ty;
            case ExprKind::NoneLit:
                e->ty = Type::void_t();
                return e->ty;
            case ExprKind::Var:
                if (e->sval == "self" && cur_cls) {
                    e->ty = Type::struct_t(cur_cls->name);
                    return e->ty;
                }
                e->ty = lookup_var(e->sval);
                if (!e->ty.is_known()) e->ty = Type::int_t();
                return e->ty;
            case ExprKind::Unary: {
                Type t = infer_expr(e->lhs);
                if (e->op == TokKind::KwNot) e->ty = Type::bool_t();
                else e->ty = t.is_known() ? t : Type::int_t();
                return e->ty;
            }
            case ExprKind::Binary: {
                Type lt = infer_expr(e->lhs);
                Type rt = infer_expr(e->rhs);
                if (e->op == TokKind::KwAnd || e->op == TokKind::KwOr) {
                    e->ty = Type::bool_t();
                    return e->ty;
                }
                if (e->op == TokKind::Slash) {
                    e->ty = Type::float_t();
                    return e->ty;
                }
                if (e->op == TokKind::SlashSlash) {
                    info.uses_floordiv = true;
                    e->ty = (lt.kind == TypeKind::Float || rt.kind == TypeKind::Float)
                                ? Type::float_t() : Type::int_t();
                    return e->ty;
                }
                if (e->op == TokKind::Percent) {
                    info.uses_mod = true;
                    e->ty = (lt.kind == TypeKind::Float || rt.kind == TypeKind::Float)
                                ? Type::float_t() : Type::int_t();
                    return e->ty;
                }
                if (e->op == TokKind::StarStar) {
                    if (lt.kind == TypeKind::Float || rt.kind == TypeKind::Float) {
                        info.uses_math = true;
                        e->ty = Type::float_t();
                    } else {
                        info.uses_pow_int = true;
                        e->ty = Type::int_t();
                    }
                    return e->ty;
                }
                if (e->op == TokKind::Plus && lt.kind == TypeKind::Str && rt.kind == TypeKind::Str) {
                    info.uses_str = true;
                    e->ty = Type::str_t();
                    return e->ty;
                }
                e->ty = unify(lt, rt);
                if (!e->ty.is_known()) e->ty = Type::int_t();
                return e->ty;
            }
            case ExprKind::Compare:
                for (auto& a : e->args) infer_expr(a);
                e->ty = Type::bool_t();
                return e->ty;
            case ExprKind::Ternary: {
                infer_expr(e->cond);
                Type lt = infer_expr(e->lhs);
                Type rt = infer_expr(e->rhs);
                e->ty = unify(lt, rt);
                if (!e->ty.is_known()) e->ty = Type::int_t();
                return e->ty;
            }
            case ExprKind::ListLit: {
                Type elem = Type::unknown();
                for (auto& a : e->args) elem = unify(elem, infer_expr(a));
                if (!elem.is_known()) elem = Type::int_t();
                e->ty = Type::list_of(elem);
                mark_list(e->ty);
                return e->ty;
            }
            case ExprKind::Index: {
                Type bt = infer_expr(e->lhs);
                infer_expr(e->rhs);
                if (bt.kind == TypeKind::List && bt.elem) e->ty = *bt.elem;
                else e->ty = Type::int_t();
                return e->ty;
            }
            case ExprKind::Attr: {
                Type bt = infer_expr(e->lhs);
                if (bt.kind == TypeKind::Struct) {
                    auto cit = info.classes.find(bt.name);
                    if (cit != info.classes.end()) {
                        auto fit = cit->second.field_idx.find(e->sval);
                        if (fit != cit->second.field_idx.end()) {
                            e->ty = cit->second.fields[fit->second].ty;
                            return e->ty;
                        }
                    }
                }
                e->ty = Type::int_t();
                return e->ty;
            }
            case ExprKind::Call: {
                std::vector<Type> arg_tys;
                for (auto& a : e->args) arg_tys.push_back(infer_expr(a));

                if (e->lhs->kind == ExprKind::Var) {
                    const std::string& fn = e->lhs->sval;
                    if (fn == "print") {
                        info.uses_print = true;
                        e->ty = Type::void_t();
                        return e->ty;
                    }
                    if (fn == "len") {
                        e->ty = Type::int_t();
                        return e->ty;
                    }
                    if (fn == "int") {
                        e->ty = Type::int_t();
                        return e->ty;
                    }
                    if (fn == "float") {
                        e->ty = Type::float_t();
                        return e->ty;
                    }
                    if (fn == "abs") {
                        e->ty = (!arg_tys.empty() && arg_tys[0].kind == TypeKind::Float)
                                    ? Type::float_t() : Type::int_t();
                        if (e->ty.kind == TypeKind::Float) info.uses_math = true;
                        return e->ty;
                    }
                    if (fn == "min" || fn == "max") {
                        Type t = Type::unknown();
                        for (auto& at : arg_tys) t = unify(t, at);
                        e->ty = t.is_known() ? t : Type::int_t();
                        return e->ty;
                    }
                    if (fn == "pow") {
                        if (arg_tys.size() >= 2 &&
                            (arg_tys[0].kind == TypeKind::Float || arg_tys[1].kind == TypeKind::Float)) {
                            info.uses_math = true;
                            e->ty = Type::float_t();
                        } else {
                            info.uses_pow_int = true;
                            e->ty = Type::int_t();
                        }
                        return e->ty;
                    }
                    if (fn == "sum") {
                        if (!arg_tys.empty() && arg_tys[0].kind == TypeKind::List && arg_tys[0].elem) {
                            e->ty = *arg_tys[0].elem;
                        } else {
                            e->ty = Type::int_t();
                        }
                        return e->ty;
                    }
                    // Class constructor
                    auto cit = info.classes.find(fn);
                    if (cit != info.classes.end()) {
                        auto mit = cit->second.methods.find("__init__");
                        if (mit != cit->second.methods.end()) {
                            for (size_t i = 0; i < arg_tys.size() && i + 1 < mit->second.params.size(); i++) {
                                if (!mit->second.params[i + 1].ty.is_known()) {
                                    mit->second.params[i + 1].ty = arg_tys[i];
                                }
                            }
                        }
                        e->ty = Type::struct_t(fn);
                        return e->ty;
                    }
                    // User function
                    auto fit = info.funcs.find(fn);
                    if (fit != info.funcs.end()) {
                        for (size_t i = 0; i < arg_tys.size() && i < fit->second.params.size(); i++) {
                            if (!fit->second.params[i].ty.is_known()) {
                                fit->second.params[i].ty = arg_tys[i];
                            }
                        }
                        e->ty = fit->second.ret_type.is_known() ? fit->second.ret_type : Type::int_t();
                        return e->ty;
                    }
                } else if (e->lhs->kind == ExprKind::Attr) {
                    Type bt = infer_expr(e->lhs->lhs);
                    const std::string& m = e->lhs->sval;
                    if (bt.kind == TypeKind::List && m == "append") {
                        e->ty = Type::void_t();
                        return e->ty;
                    }
                    if (bt.kind == TypeKind::Struct) {
                        auto cit = info.classes.find(bt.name);
                        if (cit != info.classes.end()) {
                            auto mit = cit->second.methods.find(m);
                            if (mit != cit->second.methods.end()) {
                                for (size_t i = 0; i < arg_tys.size() && i + 1 < mit->second.params.size(); i++) {
                                    if (!mit->second.params[i + 1].ty.is_known()) {
                                        mit->second.params[i + 1].ty = arg_tys[i];
                                    }
                                }
                                e->ty = mit->second.ret_type.is_known() ? mit->second.ret_type : Type::int_t();
                                return e->ty;
                            }
                        }
                    }
                }
                e->ty = Type::int_t();
                return e->ty;
            }
        }
        return Type::int_t();
    }

    void walk_stmts(std::vector<StmtPtr>& stmts) {
        for (auto& s : stmts) walk_stmt(s);
    }

    void walk_stmt(StmtPtr s) {
        if (!s) return;
        switch (s->kind) {
            case StmtKind::Assign: {
                Type vt = s->value ? infer_expr(s->value) : Type::unknown();
                Type at = parse_type_name(s->type_ann);
                Type ft = at.is_known() ? at : vt;
                if (!ft.is_known()) ft = Type::int_t();
                mark_list(ft);
                if (s->target->kind == ExprKind::Var) {
                    bool is_param = false;
                    if (cur_fn) {
                        for (auto& p : cur_fn->params) {
                            if (p.name == s->target->sval) { is_param = true; break; }
                        }
                    }
                    if (!is_param) declare_local(s->target->sval, ft);
                    s->target->ty = ft;
                } else if (s->target->kind == ExprKind::Attr) {
                    infer_expr(s->target->lhs);
                    if (cur_cls && s->target->lhs->kind == ExprKind::Var &&
                        s->target->lhs->sval == "self") {
                        auto fit = cur_cls->field_idx.find(s->target->sval);
                        if (fit == cur_cls->field_idx.end()) {
                            int idx = static_cast<int>(cur_cls->fields.size());
                            cur_cls->field_idx[s->target->sval] = idx;
                            cur_cls->fields.push_back({s->target->sval, ft, idx * 8});
                            cur_cls->byte_size = static_cast<int>(cur_cls->fields.size()) * 8;
                        } else {
                            cur_cls->fields[fit->second].ty = unify(cur_cls->fields[fit->second].ty, ft);
                        }
                    }
                    s->target->ty = ft;
                } else {
                    infer_expr(s->target);
                }
                break;
            }
            case StmtKind::MultiAssign: {
                for (size_t i = 0; i < s->targets.size(); i++) {
                    Type vt = infer_expr(s->values[i]);
                    if (!vt.is_known()) vt = Type::int_t();
                    declare_local(s->targets[i], vt);
                }
                break;
            }
            case StmtKind::ExprStmt:
                infer_expr(s->value);
                break;
            case StmtKind::If:
                for (auto& br : s->branches) {
                    infer_expr(br.first);
                    walk_stmts(br.second);
                }
                walk_stmts(s->else_body);
                break;
            case StmtKind::While:
                infer_expr(s->cond);
                walk_stmts(s->body);
                break;
            case StmtKind::ForRange:
                infer_expr(s->range_start);
                infer_expr(s->range_stop);
                if (s->range_step) infer_expr(s->range_step);
                declare_local(s->loop_var, Type::int_t());
                walk_stmts(s->body);
                break;
            case StmtKind::ForEach: {
                Type it = infer_expr(s->iter_expr);
                Type et = (it.kind == TypeKind::List && it.elem) ? *it.elem : Type::int_t();
                declare_local(s->loop_var, et);
                walk_stmts(s->body);
                break;
            }
            case StmtKind::Return:
                if (s->value) {
                    Type rt = infer_expr(s->value);
                    if (cur_fn) {
                        cur_fn->has_return_val = true;
                        cur_fn->ret_type = cur_fn->ret_type.is_known()
                                               ? unify(cur_fn->ret_type, rt) : rt;
                    }
                }
                break;
            case StmtKind::FnDef:
            case StmtKind::ClassDef:
            case StmtKind::Break:
            case StmtKind::Continue:
            case StmtKind::Pass:
                break;
        }
    }
};

} // namespace

void analyze_program(Program& prog, SemaInfo& info) {
    // Pass 1: register functions & classes
    for (auto& s : prog.stmts) {
        if (s->kind == StmtKind::FnDef) {
            FnInfo fi;
            fi.name = s->name;
            fi.params = s->params;
            for (auto& p : fi.params) {
                p.ty = parse_type_name(p.type_ann);
                if (!p.ty.is_known() && p.def_val) {
                    if (p.def_val->kind == ExprKind::FloatLit) p.ty = Type::float_t();
                    else if (p.def_val->kind == ExprKind::IntLit) p.ty = Type::int_t();
                    else if (p.def_val->kind == ExprKind::BoolLit) p.ty = Type::bool_t();
                    else if (p.def_val->kind == ExprKind::StrLit) p.ty = Type::str_t();
                }
            }
            fi.ret_type = parse_type_name(s->ret_ann);
            info.funcs[s->name] = std::move(fi);
        } else if (s->kind == StmtKind::ClassDef) {
            ClassInfo ci;
            ci.name = s->name;
            for (auto& m : s->methods) {
                FnInfo fi;
                fi.name = m->name;
                fi.owner_class = s->name;
                fi.params = m->params;
                for (size_t i = 0; i < fi.params.size(); i++) {
                    if (i == 0 && fi.params[i].name == "self") {
                        fi.params[i].ty = Type::struct_t(s->name);
                    } else {
                        fi.params[i].ty = parse_type_name(fi.params[i].type_ann);
                    }
                }
                fi.ret_type = parse_type_name(m->ret_ann);
                ci.methods[m->name] = std::move(fi);
            }
            info.classes[s->name] = std::move(ci);
        }
    }

    Analyzer an{info, nullptr, nullptr, nullptr, nullptr};

    // Run 2 inference iterations so call sites propagate param types into function bodies
    for (int iter = 0; iter < 2; iter++) {
        // Analyze top-level statements
        an.cur_fn = nullptr;
        an.cur_cls = nullptr;
        an.cur_locals = &info.main_locals;
        an.cur_order = &info.main_local_order;
        for (auto& s : prog.stmts) {
            if (s->kind != StmtKind::FnDef && s->kind != StmtKind::ClassDef) {
                an.walk_stmt(s);
            }
        }

        // Analyze classes
        for (auto& s : prog.stmts) {
            if (s->kind != StmtKind::ClassDef) continue;
            auto& ci = info.classes[s->name];
            an.cur_cls = &ci;
            // Analyze __init__ first so fields are discovered
            for (auto& m : s->methods) {
                if (m->name != "__init__") continue;
                auto& fi = ci.methods[m->name];
                for (auto& p : fi.params) {
                    if (!p.ty.is_known() && iter == 1) p.ty = Type::int_t();
                }
                an.cur_fn = &fi;
                an.cur_locals = &fi.locals;
                an.cur_order = &fi.local_order;
                an.walk_stmts(m->body);
            }
            for (auto& m : s->methods) {
                if (m->name == "__init__") continue;
                auto& fi = ci.methods[m->name];
                for (auto& p : fi.params) {
                    if (!p.ty.is_known() && iter == 1) p.ty = Type::int_t();
                }
                an.cur_fn = &fi;
                an.cur_locals = &fi.locals;
                an.cur_order = &fi.local_order;
                an.walk_stmts(m->body);
                if (!fi.ret_type.is_known()) {
                    fi.ret_type = fi.has_return_val ? Type::int_t() : Type::void_t();
                }
            }
            an.cur_cls = nullptr;
        }

        // Analyze free functions
        for (auto& s : prog.stmts) {
            if (s->kind != StmtKind::FnDef) continue;
            auto& fi = info.funcs[s->name];
            for (auto& p : fi.params) {
                if (!p.ty.is_known() && iter == 1) p.ty = Type::int_t();
            }
            an.cur_fn = &fi;
            an.cur_cls = nullptr;
            an.cur_locals = &fi.locals;
            an.cur_order = &fi.local_order;
            an.walk_stmts(s->body);
            if (!fi.ret_type.is_known()) {
                fi.ret_type = fi.has_return_val ? Type::int_t() : Type::void_t();
            }
            s->ret_type = fi.ret_type;
            s->params = fi.params;
        }
    }

    // Finalize defaults
    for (auto& kv : info.funcs) {
        for (auto& p : kv.second.params) {
            if (!p.ty.is_known()) p.ty = Type::int_t();
        }
        if (!kv.second.ret_type.is_known()) {
            kv.second.ret_type = kv.second.has_return_val ? Type::int_t() : Type::void_t();
        }
    }
    for (auto& kv : info.classes) {
        for (auto& mkv : kv.second.methods) {
            for (auto& p : mkv.second.params) {
                if (!p.ty.is_known()) p.ty = Type::int_t();
            }
            if (!mkv.second.ret_type.is_known()) {
                mkv.second.ret_type = mkv.second.has_return_val ? Type::int_t() : Type::void_t();
            }
        }
    }
}
