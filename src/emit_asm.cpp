#include "emit_asm.hpp"
#include "buf.hpp"
#include <cstring>
#include <unordered_map>
#include <vector>

namespace {

std::string nasm_bytes(const std::string& s) {
    Buf os;
    bool in_str = false;
    bool first = true;
    for (unsigned char c : s) {
        if (c >= 32 && c <= 126 && c != '"' && c != '\\') {
            if (!in_str) {
                if (!first) os << ", ";
                os << '"';
                in_str = true;
                first = false;
            }
            os << static_cast<char>(c);
        } else {
            if (in_str) { os << '"'; in_str = false; }
            if (!first) os << ", ";
            os << static_cast<int>(c);
            first = false;
        }
    }
    if (in_str) os << '"';
    if (!first) os << ", ";
    os << "0";
    return os.s;
}

struct AsmEmitter {
    const SemaInfo& info;
    AsmAbi abi;
    Buf text;

    AsmEmitter(const SemaInfo& i, AsmAbi a) : info(i), abi(a) {}
    std::vector<std::pair<std::string, std::string>> ro_strs;
    std::vector<std::pair<std::string, uint64_t>> ro_f64s;
    std::unordered_map<std::string, std::string> str_pool;

    int lbl_id = 0;
    int pushed = 0; // number of 8-byte pushes currently on stack
    std::unordered_map<std::string, int> var_off; // positive offset from rbp: [rbp - off]
    std::unordered_map<std::string, Type> var_ty;
    int next_off = 0;
    std::string cur_epilogue;
    std::vector<std::pair<std::string, std::string>> loop_stack; // (continue_lbl, break_lbl)

    bool need_printf = false;
    bool need_putchar = false;
    bool need_malloc = false;
    bool need_realloc = false;
    bool need_strlen = false;
    bool need_pow = false;
    bool need_fmod = false;
    bool need_floor = false;
    bool need_print_f64 = false;
    bool need_bool_strs = false;
    bool need_neg_mask = false;
    bool need_abs_mask = false;
    bool need_vec = false;
    bool need_vec_sum_i = false;
    bool need_vec_sum_f = false;

    std::string fresh_lbl(const char* pfx = ".L") {
        return std::string(pfx) + std::to_string(lbl_id++);
    }

    std::string intern_str(const std::string& s) {
        auto it = str_pool.find(s);
        if (it != str_pool.end()) return it->second;
        std::string name = "_str_" + std::to_string(ro_strs.size());
        ro_strs.push_back({name, s});
        str_pool[s] = name;
        return name;
    }

    std::string intern_f64(double v) {
        uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        std::string name = "_flt_" + std::to_string(ro_f64s.size());
        ro_f64s.push_back({name, bits});
        return name;
    }

    int alloc_slot(const std::string& name, const Type& ty) {
        auto it = var_off.find(name);
        if (it != var_off.end()) return it->second;
        next_off += 8;
        var_off[name] = next_off;
        var_ty[name] = ty;
        return next_off;
    }

    int alloc_temp_slot() {
        next_off += 8;
        return next_off;
    }

    const char* ireg(int idx) const {
        if (abi == AsmAbi::Win64) {
            static const char* r[4] = {"rcx", "rdx", "r8", "r9"};
            return r[idx];
        } else {
            static const char* r[6] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
            return r[idx];
        }
    }

    const char* xreg(int idx) const {
        static const char* r[8] = {"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"};
        return r[idx];
    }

    void push_rax() {
        text << "    push rax\n";
        pushed++;
    }
    void pop_reg(const char* r) {
        text << "    pop " << r << "\n";
        pushed--;
    }
    void push_xmm0() {
        text << "    sub rsp, 8\n";
        text << "    movsd [rsp], xmm0\n";
        pushed++;
    }
    void pop_xmm(const char* r) {
        text << "    movsd " << r << ", [rsp]\n";
        text << "    add rsp, 8\n";
        pushed--;
    }

    // Reserve alignment + shadow space before call; returns bytes added to rsp
    int prep_call(int stack_arg_bytes = 0) {
        int shadow = (abi == AsmAbi::Win64) ? 32 : 0;
        int total = shadow + stack_arg_bytes;
        if (((pushed * 8 + total) % 16) != 0) total += 8;
        if (total > 0) text << "    sub rsp, " << total << "\n";
        return total;
    }
    void end_call(int bytes) {
        if (bytes > 0) text << "    add rsp, " << bytes << "\n";
    }

    void emit_call_name(const std::string& fn, const std::vector<std::pair<ExprPtr, Type>>& args, bool variadic = false) {
        // Evaluate all args right-to-left and push onto stack, then load registers
        int n = static_cast<int>(args.size());
        for (int i = n - 1; i >= 0; i--) {
            eval_as(args[i].first, args[i].second);
            if (args[i].second.kind == TypeKind::Float) push_xmm0();
            else push_rax();
        }

        if (abi == AsmAbi::Win64) {
            int extra = (n > 4) ? (n - 4) * 8 : 0;
            // Pop first min(n,4) into registers; leave remaining on stack
            int reg_n = (n < 4) ? n : 4;
            int pad = prep_call(extra);
            // Copy stack args (if any) into [rsp + 32 + ...]
            // Note: pushed args sit at [rsp + pad + 0], [rsp + pad + 8], ...
            for (int i = 0; i < reg_n; i++) {
                int off = pad + i * 8;
                if (args[i].second.kind == TypeKind::Float) {
                    text << "    movsd " << xreg(i) << ", [rsp + " << off << "]\n";
                    if (variadic) text << "    movq " << ireg(i) << ", " << xreg(i) << "\n";
                } else {
                    text << "    mov " << ireg(i) << ", [rsp + " << off << "]\n";
                }
            }
            for (int i = 4; i < n; i++) {
                int src_off = pad + i * 8;
                int dst_off = 32 + (i - 4) * 8;
                text << "    mov rax, [rsp + " << src_off << "]\n";
                text << "    mov [rsp + " << dst_off << "], rax\n";
            }
            text << "    call " << fn << "\n";
            end_call(pad);
            if (n > 0) {
                text << "    add rsp, " << (n * 8) << "\n";
                pushed -= n;
            }
        } else {
            int gi = 0, fi = 0;
            int stack_cnt = 0;
            for (int i = 0; i < n; i++) {
                if (args[i].second.kind == TypeKind::Float) {
                    if (fi < 8) fi++; else stack_cnt++;
                } else {
                    if (gi < 6) gi++; else stack_cnt++;
                }
            }
            int pad = prep_call(stack_cnt * 8);
            gi = 0; fi = 0;
            int si = 0;
            for (int i = 0; i < n; i++) {
                int off = pad + i * 8;
                if (args[i].second.kind == TypeKind::Float) {
                    if (fi < 8) {
                        text << "    movsd " << xreg(fi++) << ", [rsp + " << off << "]\n";
                    } else {
                        text << "    mov rax, [rsp + " << off << "]\n";
                        text << "    mov [rsp + " << (si++ * 8) << "], rax\n";
                    }
                } else {
                    if (gi < 6) {
                        text << "    mov " << ireg(gi++) << ", [rsp + " << off << "]\n";
                    } else {
                        text << "    mov rax, [rsp + " << off << "]\n";
                        text << "    mov [rsp + " << (si++ * 8) << "], rax\n";
                    }
                }
            }
            if (variadic) text << "    mov eax, " << fi << "\n";
            text << "    call " << fn << "\n";
            end_call(pad);
            if (n > 0) {
                text << "    add rsp, " << (n * 8) << "\n";
                pushed -= n;
            }
        }
    }

    void eval_as(const ExprPtr& e, const Type& want) {
        eval_expr(e);
        if (want.kind == TypeKind::Float && e->ty.kind != TypeKind::Float) {
            text << "    cvtsi2sd xmm0, rax\n";
        } else if (want.kind != TypeKind::Float && e->ty.kind == TypeKind::Float) {
            text << "    cvttsd2si rax, xmm0\n";
        }
    }

    void eval_expr(const ExprPtr& e) {
        if (!e) { text << "    xor eax, eax\n"; return; }
        switch (e->kind) {
            case ExprKind::IntLit:
                if (e->ival == 0) text << "    xor eax, eax\n";
                else text << "    mov rax, " << e->ival << "\n";
                return;
            case ExprKind::FloatLit: {
                std::string lbl = intern_f64(e->fval);
                text << "    movsd xmm0, [rel " << lbl << "]\n";
                return;
            }
            case ExprKind::BoolLit:
                text << (e->bval ? "    mov eax, 1\n" : "    xor eax, eax\n");
                return;
            case ExprKind::NoneLit:
                text << "    xor eax, eax\n";
                return;
            case ExprKind::StrLit: {
                std::string lbl = intern_str(e->sval);
                text << "    lea rax, [rel " << lbl << "]\n";
                return;
            }
            case ExprKind::Var: {
                int off = var_off[e->sval];
                if (e->ty.kind == TypeKind::Float)
                    text << "    movsd xmm0, [rbp - " << off << "]\n";
                else
                    text << "    mov rax, [rbp - " << off << "]\n";
                return;
            }
            case ExprKind::Unary: {
                eval_expr(e->lhs);
                if (e->op == TokKind::Minus) {
                    if (e->ty.kind == TypeKind::Float) {
                        need_neg_mask = true;
                        text << "    xorpd xmm0, [rel _flt_neg_mask]\n";
                    } else {
                        text << "    neg rax\n";
                    }
                } else if (e->op == TokKind::Tilde) {
                    text << "    not rax\n";
                } else if (e->op == TokKind::KwNot) {
                    if (e->lhs->ty.kind == TypeKind::Float) {
                        text << "    pxor xmm1, xmm1\n";
                        text << "    ucomisd xmm0, xmm1\n";
                        text << "    sete al\n";
                        text << "    movzx rax, al\n";
                    } else {
                        text << "    test rax, rax\n";
                        text << "    sete al\n";
                        text << "    movzx rax, al\n";
                    }
                }
                return;
            }
            case ExprKind::Binary: {
                if (e->op == TokKind::KwAnd) {
                    std::string l_false = fresh_lbl();
                    std::string l_end = fresh_lbl();
                    eval_as(e->lhs, Type::int_t());
                    text << "    test rax, rax\n";
                    text << "    jz " << l_false << "\n";
                    eval_as(e->rhs, Type::int_t());
                    text << "    test rax, rax\n";
                    text << "    setne al\n";
                    text << "    movzx rax, al\n";
                    text << "    jmp " << l_end << "\n";
                    text << l_false << ":\n";
                    text << "    xor eax, eax\n";
                    text << l_end << ":\n";
                    return;
                }
                if (e->op == TokKind::KwOr) {
                    std::string l_true = fresh_lbl();
                    std::string l_end = fresh_lbl();
                    eval_as(e->lhs, Type::int_t());
                    text << "    test rax, rax\n";
                    text << "    jnz " << l_true << "\n";
                    eval_as(e->rhs, Type::int_t());
                    text << "    test rax, rax\n";
                    text << "    setne al\n";
                    text << "    movzx rax, al\n";
                    text << "    jmp " << l_end << "\n";
                    text << l_true << ":\n";
                    text << "    mov eax, 1\n";
                    text << l_end << ":\n";
                    return;
                }

                bool is_f = (e->ty.kind == TypeKind::Float || e->op == TokKind::Slash);
                if (is_f) {
                    if (e->op == TokKind::StarStar) {
                        need_pow = true;
                        emit_call_name("pow", {{e->lhs, Type::float_t()}, {e->rhs, Type::float_t()}});
                        return;
                    }
                    if (e->op == TokKind::Percent) {
                        need_fmod = true;
                        emit_call_name("fmod", {{e->lhs, Type::float_t()}, {e->rhs, Type::float_t()}});
                        return;
                    }
                    eval_as(e->lhs, Type::float_t());
                    push_xmm0();
                    eval_as(e->rhs, Type::float_t());
                    text << "    movapd xmm1, xmm0\n";
                    pop_xmm("xmm0");
                    switch (e->op) {
                        case TokKind::Plus: text << "    addsd xmm0, xmm1\n"; break;
                        case TokKind::Minus: text << "    subsd xmm0, xmm1\n"; break;
                        case TokKind::Star: text << "    mulsd xmm0, xmm1\n"; break;
                        case TokKind::Slash: text << "    divsd xmm0, xmm1\n"; break;
                        case TokKind::SlashSlash: {
                            need_floor = true;
                            text << "    divsd xmm0, xmm1\n";
                            int pad = prep_call();
                            text << "    call floor\n";
                            end_call(pad);
                            break;
                        }
                        default: break;
                    }
                    return;
                }

                // Integer binary ops
                if (e->op == TokKind::SlashSlash) {
                    emit_call_name("_py_floordiv", {{e->lhs, Type::int_t()}, {e->rhs, Type::int_t()}});
                    return;
                }
                if (e->op == TokKind::Percent) {
                    emit_call_name("_py_mod", {{e->lhs, Type::int_t()}, {e->rhs, Type::int_t()}});
                    return;
                }
                if (e->op == TokKind::StarStar) {
                    emit_call_name("_py_pow_i64", {{e->lhs, Type::int_t()}, {e->rhs, Type::int_t()}});
                    return;
                }

                eval_as(e->lhs, Type::int_t());
                push_rax();
                eval_as(e->rhs, Type::int_t());
                text << "    mov rcx, rax\n";
                pop_reg("rax");
                switch (e->op) {
                    case TokKind::Plus: text << "    add rax, rcx\n"; break;
                    case TokKind::Minus: text << "    sub rax, rcx\n"; break;
                    case TokKind::Star: text << "    imul rax, rcx\n"; break;
                    case TokKind::Amp: text << "    and rax, rcx\n"; break;
                    case TokKind::Pipe: text << "    or rax, rcx\n"; break;
                    case TokKind::Caret: text << "    xor rax, rcx\n"; break;
                    case TokKind::LtLt: text << "    shl rax, cl\n"; break;
                    case TokKind::GtGt: text << "    sar rax, cl\n"; break;
                    default: break;
                }
                return;
            }
            case ExprKind::Compare: {
                std::string l_false = fresh_lbl();
                std::string l_end = fresh_lbl();
                for (size_t i = 0; i < e->cmp_ops.size(); i++) {
                    auto& a = e->args[i];
                    auto& b = e->args[i + 1];
                    bool is_f = (a->ty.kind == TypeKind::Float || b->ty.kind == TypeKind::Float);
                    if (is_f) {
                        eval_as(a, Type::float_t());
                        push_xmm0();
                        eval_as(b, Type::float_t());
                        text << "    movapd xmm1, xmm0\n";
                        pop_xmm("xmm0");
                        text << "    ucomisd xmm0, xmm1\n";
                        const char* jcc = "jne";
                        switch (e->cmp_ops[i]) {
                            case TokKind::EqEq: jcc = "jne"; break;
                            case TokKind::BangEq: jcc = "je"; break;
                            case TokKind::Lt: jcc = "jae"; break;
                            case TokKind::LtEq: jcc = "ja"; break;
                            case TokKind::Gt: jcc = "jbe"; break;
                            case TokKind::GtEq: jcc = "jb"; break;
                            default: break;
                        }
                        text << "    " << jcc << " " << l_false << "\n";
                    } else {
                        eval_as(a, Type::int_t());
                        push_rax();
                        eval_as(b, Type::int_t());
                        text << "    mov rcx, rax\n";
                        pop_reg("rax");
                        text << "    cmp rax, rcx\n";
                        const char* jcc = "jne";
                        switch (e->cmp_ops[i]) {
                            case TokKind::EqEq: jcc = "jne"; break;
                            case TokKind::BangEq: jcc = "je"; break;
                            case TokKind::Lt: jcc = "jge"; break;
                            case TokKind::LtEq: jcc = "jg"; break;
                            case TokKind::Gt: jcc = "jle"; break;
                            case TokKind::GtEq: jcc = "jl"; break;
                            default: break;
                        }
                        text << "    " << jcc << " " << l_false << "\n";
                    }
                }
                text << "    mov eax, 1\n";
                text << "    jmp " << l_end << "\n";
                text << l_false << ":\n";
                text << "    xor eax, eax\n";
                text << l_end << ":\n";
                return;
            }
            case ExprKind::Ternary: {
                std::string l_else = fresh_lbl();
                std::string l_end = fresh_lbl();
                eval_as(e->cond, Type::int_t());
                text << "    test rax, rax\n";
                text << "    jz " << l_else << "\n";
                eval_as(e->lhs, e->ty);
                text << "    jmp " << l_end << "\n";
                text << l_else << ":\n";
                eval_as(e->rhs, e->ty);
                text << l_end << ":\n";
                return;
            }
            case ExprKind::ListLit: {
                need_vec = true;
                need_malloc = true;
                need_realloc = true;
                int pad = prep_call();
                text << "    call _vec_new\n";
                end_call(pad);
                push_rax(); // keep vec ptr on stack
                bool is_f = (e->ty.elem && e->ty.elem->kind == TypeKind::Float);
                for (auto& item : e->args) {
                    if (is_f) {
                        eval_as(item, Type::float_t());
                        text << "    movq rax, xmm0\n";
                    } else {
                        eval_as(item, Type::int_t());
                    }
                    // push(vec=[rsp], val=rax)
                    text << "    mov " << ireg(1) << ", rax\n";
                    text << "    mov " << ireg(0) << ", [rsp]\n";
                    int p2 = prep_call();
                    text << "    call _vec_push\n";
                    end_call(p2);
                }
                pop_reg("rax");
                return;
            }
            case ExprKind::Index: {
                eval_expr(e->lhs); // vec ptr in rax
                push_rax();
                eval_as(e->rhs, Type::int_t()); // idx in rax
                pop_reg("rcx"); // vec ptr in rcx
                // negative index handling
                std::string l_ok = fresh_lbl();
                text << "    test rax, rax\n";
                text << "    jns " << l_ok << "\n";
                text << "    add rax, [rcx + 8]\n";
                text << l_ok << ":\n";
                text << "    mov rdx, [rcx]\n"; // data ptr
                if (e->ty.kind == TypeKind::Float)
                    text << "    movsd xmm0, [rdx + rax * 8]\n";
                else
                    text << "    mov rax, [rdx + rax * 8]\n";
                return;
            }
            case ExprKind::Attr: {
                eval_expr(e->lhs); // struct ptr in rax
                auto cit = info.classes.find(e->lhs->ty.name);
                int foff = 0;
                if (cit != info.classes.end()) {
                    auto fit = cit->second.field_idx.find(e->sval);
                    if (fit != cit->second.field_idx.end()) foff = cit->second.fields[fit->second].offset;
                }
                if (e->ty.kind == TypeKind::Float)
                    text << "    movsd xmm0, [rax + " << foff << "]\n";
                else
                    text << "    mov rax, [rax + " << foff << "]\n";
                return;
            }
            case ExprKind::Call: {
                if (e->lhs->kind == ExprKind::Var) {
                    const std::string& fn = e->lhs->sval;
                    if (fn == "len" && e->args.size() == 1) {
                        if (e->args[0]->ty.kind == TypeKind::Str) {
                            need_strlen = true;
                            emit_call_name("strlen", {{e->args[0], Type::str_t()}});
                        } else {
                            eval_expr(e->args[0]);
                            text << "    mov rax, [rax + 8]\n";
                        }
                        return;
                    }
                    if (fn == "int" && e->args.size() == 1) {
                        eval_as(e->args[0], Type::int_t());
                        return;
                    }
                    if (fn == "float" && e->args.size() == 1) {
                        eval_as(e->args[0], Type::float_t());
                        return;
                    }
                    if (fn == "abs" && e->args.size() == 1) {
                        eval_expr(e->args[0]);
                        if (e->ty.kind == TypeKind::Float) {
                            need_abs_mask = true;
                            text << "    andpd xmm0, [rel _flt_abs_mask]\n";
                        } else {
                            text << "    mov rcx, rax\n";
                            text << "    sar rcx, 63\n";
                            text << "    xor rax, rcx\n";
                            text << "    sub rax, rcx\n";
                        }
                        return;
                    }
                    if (fn == "pow" && e->args.size() == 2) {
                        if (e->ty.kind == TypeKind::Float) {
                            need_pow = true;
                            emit_call_name("pow", {{e->args[0], Type::float_t()}, {e->args[1], Type::float_t()}});
                        } else {
                            emit_call_name("_py_pow_i64", {{e->args[0], Type::int_t()}, {e->args[1], Type::int_t()}});
                        }
                        return;
                    }
                    if ((fn == "min" || fn == "max") && e->args.size() == 2) {
                        bool is_f = (e->ty.kind == TypeKind::Float);
                        if (is_f) {
                            eval_as(e->args[0], Type::float_t());
                            push_xmm0();
                            eval_as(e->args[1], Type::float_t());
                            text << "    movapd xmm1, xmm0\n";
                            pop_xmm("xmm0");
                            text << (fn == "min" ? "    minsd xmm0, xmm1\n" : "    maxsd xmm0, xmm1\n");
                        } else {
                            eval_as(e->args[0], Type::int_t());
                            push_rax();
                            eval_as(e->args[1], Type::int_t());
                            text << "    mov rcx, rax\n";
                            pop_reg("rax");
                            text << "    cmp rax, rcx\n";
                            text << (fn == "min" ? "    cmovg rax, rcx\n" : "    cmovl rax, rcx\n");
                        }
                        return;
                    }
                    if (fn == "sum" && e->args.size() == 1) {
                        need_vec = true;
                        if (e->ty.kind == TypeKind::Float) {
                            need_vec_sum_f = true;
                            emit_call_name("_vec_sum_f64", {{e->args[0], Type::int_t()}});
                        } else {
                            need_vec_sum_i = true;
                            emit_call_name("_vec_sum_i64", {{e->args[0], Type::int_t()}});
                        }
                        return;
                    }
                    // Class constructor
                    auto cit = info.classes.find(fn);
                    if (cit != info.classes.end()) {
                        need_malloc = true;
                        int sz = cit->second.byte_size > 0 ? cit->second.byte_size : 8;
                        text << "    mov " << ireg(0) << ", " << sz << "\n";
                        int pad = prep_call();
                        text << "    call malloc\n";
                        end_call(pad);
                        push_rax(); // save obj ptr
                        auto mit = cit->second.methods.find("__init__");
                        if (mit != cit->second.methods.end()) {
                            // Build a dummy var expr isn't needed; call directly using obj ptr
                            auto& fi = mit->second;
                            int total_args = static_cast<int>(fi.params.size());
                            // Push args right-to-left: arg[total_args-1] .. arg[1], then self
                            for (int i = total_args - 1; i >= 1; i--) {
                                ExprPtr a = (i - 1 < static_cast<int>(e->args.size()))
                                                ? e->args[i - 1] : fi.params[i].def_val;
                                eval_as(a, fi.params[i].ty);
                                if (fi.params[i].ty.kind == TypeKind::Float) push_xmm0();
                                else push_rax();
                            }
                            // Push self (located at [rsp + (total_args - 1)*8])
                            text << "    mov rax, [rsp + " << ((total_args - 1) * 8) << "]\n";
                            push_rax();
                            // Dispatch
                            if (abi == AsmAbi::Win64) {
                                int extra = (total_args > 4) ? (total_args - 4) * 8 : 0;
                                int p2 = prep_call(extra);
                                int rn = total_args < 4 ? total_args : 4;
                                for (int i = 0; i < rn; i++) {
                                    int off = p2 + i * 8;
                                    if (i > 0 && fi.params[i].ty.kind == TypeKind::Float)
                                        text << "    movsd " << xreg(i) << ", [rsp + " << off << "]\n";
                                    else
                                        text << "    mov " << ireg(i) << ", [rsp + " << off << "]\n";
                                }
                                for (int i = 4; i < total_args; i++) {
                                    text << "    mov rax, [rsp + " << (p2 + i * 8) << "]\n";
                                    text << "    mov [rsp + " << (32 + (i - 4) * 8) << "], rax\n";
                                }
                                text << "    call " << fn << "___init__\n";
                                end_call(p2);
                            } else {
                                int p2 = prep_call();
                                int gi = 0, fi_r = 0;
                                for (int i = 0; i < total_args; i++) {
                                    int off = p2 + i * 8;
                                    if (i > 0 && fi.params[i].ty.kind == TypeKind::Float)
                                        text << "    movsd " << xreg(fi_r++) << ", [rsp + " << off << "]\n";
                                    else
                                        text << "    mov " << ireg(gi++) << ", [rsp + " << off << "]\n";
                                }
                                text << "    call " << fn << "___init__\n";
                                end_call(p2);
                            }
                            text << "    add rsp, " << (total_args * 8) << "\n";
                            pushed -= total_args;
                        }
                        pop_reg("rax"); // return obj ptr
                        return;
                    }
                    // User function
                    auto fit = info.funcs.find(fn);
                    std::vector<std::pair<ExprPtr, Type>> call_args;
                    if (fit != info.funcs.end()) {
                        for (size_t i = 0; i < fit->second.params.size(); i++) {
                            ExprPtr a = (i < e->args.size()) ? e->args[i] : fit->second.params[i].def_val;
                            call_args.push_back({a, fit->second.params[i].ty});
                        }
                    } else {
                        for (auto& a : e->args) call_args.push_back({a, a->ty});
                    }
                    emit_call_name("fn_" + fn, call_args);
                    return;
                }
                if (e->lhs->kind == ExprKind::Attr) {
                    const std::string& m = e->lhs->sval;
                    Type bt = e->lhs->lhs->ty;
                    if (bt.kind == TypeKind::List && m == "append" && e->args.size() == 1) {
                        need_vec = true;
                        need_malloc = true;
                        need_realloc = true;
                        bool is_f = (bt.elem && bt.elem->kind == TypeKind::Float);
                        eval_expr(e->lhs->lhs);
                        push_rax();
                        if (is_f) {
                            eval_as(e->args[0], Type::float_t());
                            text << "    movq rax, xmm0\n";
                        } else {
                            eval_as(e->args[0], Type::int_t());
                        }
                        text << "    mov " << ireg(1) << ", rax\n";
                        pop_reg(ireg(0));
                        int pad = prep_call();
                        text << "    call _vec_push\n";
                        end_call(pad);
                        return;
                    }
                    if (bt.kind == TypeKind::Struct) {
                        auto cit = info.classes.find(bt.name);
                        std::vector<std::pair<ExprPtr, Type>> call_args;
                        call_args.push_back({e->lhs->lhs, bt});
                        if (cit != info.classes.end()) {
                            auto mit = cit->second.methods.find(m);
                            if (mit != cit->second.methods.end()) {
                                for (size_t i = 1; i < mit->second.params.size(); i++) {
                                    ExprPtr a = (i - 1 < e->args.size()) ? e->args[i - 1] : mit->second.params[i].def_val;
                                    call_args.push_back({a, mit->second.params[i].ty});
                                }
                            }
                        }
                        emit_call_name(bt.name + "_" + m, call_args);
                        return;
                    }
                }
                return;
            }
        }
    }

    void emit_putchar(int ch) {
        need_putchar = true;
        text << "    mov " << ireg(0) << ", " << ch << "\n";
        int pad = prep_call();
        text << "    call putchar\n";
        end_call(pad);
    }

    void emit_print(const ExprPtr& call) {
        need_printf = true;
        need_putchar = true;
        for (size_t i = 0; i < call->args.size(); i++) {
            if (i > 0) emit_putchar(32);
            auto& a = call->args[i];
            if (a->ty.kind == TypeKind::Float) {
                need_print_f64 = true;
                eval_as(a, Type::float_t());
                int pad = prep_call();
                text << "    call _py_print_f64\n";
                end_call(pad);
            } else if (a->ty.kind == TypeKind::Bool) {
                need_bool_strs = true;
                std::string fmt = intern_str("%s");
                eval_as(a, Type::int_t());
                text << "    lea rcx, [rel _str_false]\n";
                text << "    lea rdx, [rel _str_true]\n";
                text << "    test rax, rax\n";
                text << "    cmovne rcx, rdx\n";
                text << "    mov " << ireg(1) << ", rcx\n";
                text << "    lea " << ireg(0) << ", [rel " << fmt << "]\n";
                int pad = prep_call();
                if (abi == AsmAbi::SysV) text << "    xor eax, eax\n";
                text << "    call printf\n";
                end_call(pad);
            } else if (a->ty.kind == TypeKind::Str) {
                std::string fmt = intern_str("%s");
                eval_expr(a);
                text << "    mov " << ireg(1) << ", rax\n";
                text << "    lea " << ireg(0) << ", [rel " << fmt << "]\n";
                int pad = prep_call();
                if (abi == AsmAbi::SysV) text << "    xor eax, eax\n";
                text << "    call printf\n";
                end_call(pad);
            } else {
                std::string fmt = intern_str("%lld");
                eval_as(a, Type::int_t());
                text << "    mov " << ireg(1) << ", rax\n";
                text << "    lea " << ireg(0) << ", [rel " << fmt << "]\n";
                int pad = prep_call();
                if (abi == AsmAbi::SysV) text << "    xor eax, eax\n";
                text << "    call printf\n";
                end_call(pad);
            }
        }
        emit_putchar(10);
    }

    void emit_stmts(const std::vector<StmtPtr>& stmts) {
        for (auto& s : stmts) emit_stmt(s);
    }

    void emit_stmt(const StmtPtr& s) {
        switch (s->kind) {
            case StmtKind::Pass:
            case StmtKind::FnDef:
            case StmtKind::ClassDef:
                break;
            case StmtKind::Break:
                if (!loop_stack.empty()) text << "    jmp " << loop_stack.back().second << "\n";
                break;
            case StmtKind::Continue:
                if (!loop_stack.empty()) text << "    jmp " << loop_stack.back().first << "\n";
                break;
            case StmtKind::Return:
                if (s->value) eval_expr(s->value);
                text << "    jmp " << cur_epilogue << "\n";
                break;
            case StmtKind::ExprStmt:
                if (s->value->kind == ExprKind::Call && s->value->lhs->kind == ExprKind::Var &&
                    s->value->lhs->sval == "print") {
                    emit_print(s->value);
                } else {
                    eval_expr(s->value);
                }
                break;
            case StmtKind::Assign: {
                ExprPtr rhs = s->value;
                if (s->aug_op != TokKind::Eof) {
                    auto bin = std::make_shared<Expr>();
                    bin->kind = ExprKind::Binary;
                    bin->lhs = s->target;
                    bin->rhs = s->value;
                    bin->ty = s->target->ty;
                    switch (s->aug_op) {
                        case TokKind::PlusEq: bin->op = TokKind::Plus; break;
                        case TokKind::MinusEq: bin->op = TokKind::Minus; break;
                        case TokKind::StarEq: bin->op = TokKind::Star; break;
                        case TokKind::SlashEq: bin->op = TokKind::Slash; bin->ty = Type::float_t(); break;
                        case TokKind::SlashSlashEq: bin->op = TokKind::SlashSlash; break;
                        case TokKind::PercentEq: bin->op = TokKind::Percent; break;
                        default: break;
                    }
                    rhs = bin;
                }
                if (s->target->kind == ExprKind::Var) {
                    int off = alloc_slot(s->target->sval, s->target->ty);
                    Type dst_ty = var_ty[s->target->sval];
                    if (rhs) {
                        eval_as(rhs, dst_ty);
                        if (dst_ty.kind == TypeKind::Float)
                            text << "    movsd [rbp - " << off << "], xmm0\n";
                        else
                            text << "    mov [rbp - " << off << "], rax\n";
                    }
                } else if (s->target->kind == ExprKind::Index) {
                    eval_expr(s->target->lhs); // vec ptr
                    push_rax();
                    eval_as(s->target->rhs, Type::int_t()); // idx
                    push_rax();
                    bool is_f = (s->target->ty.kind == TypeKind::Float);
                    if (is_f) eval_as(rhs, Type::float_t());
                    else eval_as(rhs, Type::int_t());
                    pop_reg("rcx"); // idx
                    pop_reg("rdx"); // vec ptr
                    std::string l_ok = fresh_lbl();
                    text << "    test rcx, rcx\n";
                    text << "    jns " << l_ok << "\n";
                    text << "    add rcx, [rdx + 8]\n";
                    text << l_ok << ":\n";
                    text << "    mov r8, [rdx]\n";
                    if (is_f) text << "    movsd [r8 + rcx * 8], xmm0\n";
                    else text << "    mov [r8 + rcx * 8], rax\n";
                } else if (s->target->kind == ExprKind::Attr) {
                    eval_expr(s->target->lhs); // obj ptr
                    push_rax();
                    auto cit = info.classes.find(s->target->lhs->ty.name);
                    int foff = 0;
                    Type fty = s->target->ty;
                    if (cit != info.classes.end()) {
                        auto fit = cit->second.field_idx.find(s->target->sval);
                        if (fit != cit->second.field_idx.end()) {
                            foff = cit->second.fields[fit->second].offset;
                            fty = cit->second.fields[fit->second].ty;
                        }
                    }
                    eval_as(rhs, fty);
                    pop_reg("rcx");
                    if (fty.kind == TypeKind::Float)
                        text << "    movsd [rcx + " << foff << "], xmm0\n";
                    else
                        text << "    mov [rcx + " << foff << "], rax\n";
                }
                break;
            }
            case StmtKind::MultiAssign: {
                for (size_t i = 0; i < s->values.size(); i++) {
                    eval_expr(s->values[i]);
                    if (s->values[i]->ty.kind == TypeKind::Float) push_xmm0();
                    else push_rax();
                }
                for (int i = static_cast<int>(s->targets.size()) - 1; i >= 0; i--) {
                    int off = alloc_slot(s->targets[i], s->values[i]->ty);
                    if (s->values[i]->ty.kind == TypeKind::Float) {
                        pop_xmm("xmm0");
                        text << "    movsd [rbp - " << off << "], xmm0\n";
                    } else {
                        pop_reg("rax");
                        text << "    mov [rbp - " << off << "], rax\n";
                    }
                }
                break;
            }
            case StmtKind::If: {
                std::string l_end = fresh_lbl();
                for (auto& br : s->branches) {
                    std::string l_next = fresh_lbl();
                    eval_as(br.first, Type::int_t());
                    text << "    test rax, rax\n";
                    text << "    jz " << l_next << "\n";
                    emit_stmts(br.second);
                    text << "    jmp " << l_end << "\n";
                    text << l_next << ":\n";
                }
                emit_stmts(s->else_body);
                text << l_end << ":\n";
                break;
            }
            case StmtKind::While: {
                std::string l_top = fresh_lbl();
                std::string l_end = fresh_lbl();
                loop_stack.push_back({l_top, l_end});
                text << l_top << ":\n";
                eval_as(s->cond, Type::int_t());
                text << "    test rax, rax\n";
                text << "    jz " << l_end << "\n";
                emit_stmts(s->body);
                text << "    jmp " << l_top << "\n";
                text << l_end << ":\n";
                loop_stack.pop_back();
                break;
            }
            case StmtKind::ForRange: {
                int v_off = alloc_slot(s->loop_var, Type::int_t());
                int stop_off = alloc_temp_slot();
                int step_off = s->range_step ? alloc_temp_slot() : 0;

                eval_as(s->range_start, Type::int_t());
                text << "    mov [rbp - " << v_off << "], rax\n";
                eval_as(s->range_stop, Type::int_t());
                text << "    mov [rbp - " << stop_off << "], rax\n";
                if (s->range_step) {
                    eval_as(s->range_step, Type::int_t());
                    text << "    mov [rbp - " << step_off << "], rax\n";
                }

                std::string l_top = fresh_lbl();
                std::string l_step = fresh_lbl();
                std::string l_end = fresh_lbl();
                loop_stack.push_back({l_step, l_end});

                text << l_top << ":\n";
                text << "    mov rax, [rbp - " << v_off << "]\n";
                text << "    cmp rax, [rbp - " << stop_off << "]\n";
                if (!s->range_step) {
                    text << "    jge " << l_end << "\n";
                } else {
                    std::string l_neg = fresh_lbl();
                    std::string l_body = fresh_lbl();
                    text << "    cmp qword [rbp - " << step_off << "], 0\n";
                    text << "    jl " << l_neg << "\n";
                    text << "    cmp rax, [rbp - " << stop_off << "]\n";
                    text << "    jge " << l_end << "\n";
                    text << "    jmp " << l_body << "\n";
                    text << l_neg << ":\n";
                    text << "    cmp rax, [rbp - " << stop_off << "]\n";
                    text << "    jle " << l_end << "\n";
                    text << l_body << ":\n";
                }
                emit_stmts(s->body);
                text << l_step << ":\n";
                if (!s->range_step) {
                    text << "    inc qword [rbp - " << v_off << "]\n";
                } else {
                    text << "    mov rax, [rbp - " << step_off << "]\n";
                    text << "    add [rbp - " << v_off << "], rax\n";
                }
                text << "    jmp " << l_top << "\n";
                text << l_end << ":\n";
                loop_stack.pop_back();
                break;
            }
            case StmtKind::ForEach: {
                Type et = (s->iter_expr->ty.kind == TypeKind::List && s->iter_expr->ty.elem)
                              ? *s->iter_expr->ty.elem : Type::int_t();
                int vec_off = alloc_temp_slot();
                int idx_off = alloc_temp_slot();
                int v_off = alloc_slot(s->loop_var, et);

                eval_expr(s->iter_expr);
                text << "    mov [rbp - " << vec_off << "], rax\n";
                text << "    mov qword [rbp - " << idx_off << "], 0\n";

                std::string l_top = fresh_lbl();
                std::string l_step = fresh_lbl();
                std::string l_end = fresh_lbl();
                loop_stack.push_back({l_step, l_end});

                text << l_top << ":\n";
                text << "    mov rcx, [rbp - " << vec_off << "]\n";
                text << "    mov rax, [rbp - " << idx_off << "]\n";
                text << "    cmp rax, [rcx + 8]\n";
                text << "    jge " << l_end << "\n";
                text << "    mov rdx, [rcx]\n";
                text << "    mov rax, [rdx + rax * 8]\n";
                text << "    mov [rbp - " << v_off << "], rax\n";
                emit_stmts(s->body);
                text << l_step << ":\n";
                text << "    inc qword [rbp - " << idx_off << "]\n";
                text << "    jmp " << l_top << "\n";
                text << l_end << ":\n";
                loop_stack.pop_back();
                break;
            }
        }
    }

    void emit_function(const std::string& asm_name,
                       const std::vector<Param>& params,
                       const std::unordered_map<std::string, Type>& locals,
                       const std::vector<std::string>& local_order,
                       const std::vector<StmtPtr>& body,
                       bool is_main = false) {
        var_off.clear();
        var_ty.clear();
        next_off = 0;
        pushed = 0;
        cur_epilogue = asm_name + "_ret";

        for (auto& p : params) alloc_slot(p.name, p.ty);
        for (auto& ln : local_order) {
            auto it = locals.find(ln);
            if (it != locals.end()) alloc_slot(ln, it->second);
        }

        // Emit body into temporary buffer first so we know total frame size (including loop temps)
        Buf saved;
        saved.s.swap(text.s);

        // Save incoming params from ABI registers into stack slots
        if (abi == AsmAbi::Win64) {
            for (size_t i = 0; i < params.size(); i++) {
                int off = var_off[params[i].name];
                if (i < 4) {
                    if (params[i].ty.kind == TypeKind::Float)
                        text << "    movsd [rbp - " << off << "], " << xreg(static_cast<int>(i)) << "\n";
                    else
                        text << "    mov [rbp - " << off << "], " << ireg(static_cast<int>(i)) << "\n";
                } else {
                    int src = 48 + static_cast<int>(i - 4) * 8;
                    text << "    mov rax, [rbp + " << src << "]\n";
                    text << "    mov [rbp - " << off << "], rax\n";
                }
            }
        } else {
            int gi = 0, fi = 0, si = 0;
            for (size_t i = 0; i < params.size(); i++) {
                int off = var_off[params[i].name];
                if (params[i].ty.kind == TypeKind::Float) {
                    if (fi < 8) {
                        text << "    movsd [rbp - " << off << "], " << xreg(fi++) << "\n";
                    } else {
                        text << "    mov rax, [rbp + " << (16 + si++ * 8) << "]\n";
                        text << "    mov [rbp - " << off << "], rax\n";
                    }
                } else {
                    if (gi < 6) {
                        text << "    mov [rbp - " << off << "], " << ireg(gi++) << "\n";
                    } else {
                        text << "    mov rax, [rbp + " << (16 + si++ * 8) << "]\n";
                        text << "    mov [rbp - " << off << "], rax\n";
                    }
                }
            }
        }

        emit_stmts(body);
        if (is_main) text << "    xor eax, eax\n";

        std::string body_str = text.s;
        saved.s.swap(text.s);

        int frame = ((next_off + 15) / 16) * 16;
        if (frame < 16) frame = 16;

        text << asm_name << ":\n";
        text << "    push rbp\n";
        text << "    mov rbp, rsp\n";
        text << "    sub rsp, " << frame << "\n";
        text << body_str;
        text << cur_epilogue << ":\n";
        text << "    mov rsp, rbp\n";
        text << "    pop rbp\n";
        text << "    ret\n\n";
    }
};

} // namespace

std::string emit_asm(const Program& prog, const SemaInfo& info, AsmAbi abi) {
    AsmEmitter em(info, abi);

    // Emit class methods
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::ClassDef) continue;
        const auto& ci = info.classes.at(s->name);
        for (auto& m : s->methods) {
            const auto& fi = ci.methods.at(m->name);
            em.emit_function(ci.name + "_" + m->name, fi.params, fi.locals, fi.local_order, m->body);
        }
    }

    // Emit free functions
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::FnDef) continue;
        const auto& fi = info.funcs.at(s->name);
        em.emit_function("fn_" + fi.name, fi.params, fi.locals, fi.local_order, s->body);
    }

    // Emit main
    std::vector<StmtPtr> top_stmts;
    for (auto& s : prog.stmts) {
        if (s->kind != StmtKind::FnDef && s->kind != StmtKind::ClassDef) top_stmts.push_back(s);
    }
    em.emit_function("main", {}, info.main_locals, info.main_local_order, top_stmts, true);

    // Runtime helpers (only what's used)
    if (info.uses_floordiv) {
        const char* a = em.ireg(0);
        const char* b = em.ireg(1);
        em.text << "_py_floordiv:\n"
                << "    mov rax, " << a << "\n"
                << "    mov r9, " << b << "\n"
                << "    cqo\n"
                << "    idiv r9\n"
                << "    test rdx, rdx\n"
                << "    jz .fd_done\n"
                << "    xor rdx, r9\n"
                << "    jns .fd_done\n"
                << "    dec rax\n"
                << ".fd_done:\n"
                << "    ret\n\n";
    }
    if (info.uses_mod) {
        const char* a = em.ireg(0);
        const char* b = em.ireg(1);
        em.text << "_py_mod:\n"
                << "    mov rax, " << a << "\n"
                << "    mov r9, " << b << "\n"
                << "    cqo\n"
                << "    idiv r9\n"
                << "    mov rax, rdx\n"
                << "    test rax, rax\n"
                << "    jz .mod_done\n"
                << "    mov r8, rax\n"
                << "    xor r8, r9\n"
                << "    jns .mod_done\n"
                << "    add rax, r9\n"
                << ".mod_done:\n"
                << "    ret\n\n";
    }
    if (info.uses_pow_int) {
        const char* b = em.ireg(0);
        const char* e = em.ireg(1);
        em.text << "_py_pow_i64:\n"
                << "    mov rax, 1\n"
                << "    mov r8, " << b << "\n"
                << "    mov r9, " << e << "\n"
                << ".pw_loop:\n"
                << "    test r9, r9\n"
                << "    jle .pw_done\n"
                << "    test r9, 1\n"
                << "    jz .pw_even\n"
                << "    imul rax, r8\n"
                << ".pw_even:\n"
                << "    imul r8, r8\n"
                << "    shr r9, 1\n"
                << "    jmp .pw_loop\n"
                << ".pw_done:\n"
                << "    ret\n\n";
    }
    if (em.need_print_f64) {
        std::string f1 = em.intern_str("%.1f");
        std::string fg = em.intern_str("%.15g");
        em.text << "_py_print_f64:\n"
                << "    push rbp\n"
                << "    mov rbp, rsp\n"
                << "    sub rsp, 48\n"
                << "    movsd [rbp - 8], xmm0\n"
                << "    cvttsd2si rax, xmm0\n"
                << "    cvtsi2sd xmm1, rax\n"
                << "    ucomisd xmm0, xmm1\n"
                << "    jne .pf_gen\n"
                << "    jp .pf_gen\n"
                << "    lea " << em.ireg(0) << ", [rel " << f1 << "]\n"
                << "    jmp .pf_go\n"
                << ".pf_gen:\n"
                << "    lea " << em.ireg(0) << ", [rel " << fg << "]\n"
                << ".pf_go:\n";
        if (abi == AsmAbi::Win64) {
            em.text << "    movsd xmm1, [rbp - 8]\n"
                    << "    movq rdx, xmm1\n";
        } else {
            em.text << "    movsd xmm0, [rbp - 8]\n"
                    << "    mov eax, 1\n";
        }
        em.text << "    call printf\n"
                << "    mov rsp, rbp\n"
                << "    pop rbp\n"
                << "    ret\n\n";
    }
    if (em.need_vec) {
        em.text << "_vec_new:\n"
                << "    push rbp\n"
                << "    mov rbp, rsp\n"
                << "    sub rsp, 32\n"
                << "    mov " << em.ireg(0) << ", 24\n"
                << "    call malloc\n"
                << "    mov qword [rax], 0\n"
                << "    mov qword [rax + 8], 0\n"
                << "    mov qword [rax + 16], 0\n"
                << "    mov rsp, rbp\n"
                << "    pop rbp\n"
                << "    ret\n\n";

        em.text << "_vec_push:\n"
                << "    push rbp\n"
                << "    mov rbp, rsp\n"
                << "    sub rsp, 48\n"
                << "    mov [rbp - 8], " << em.ireg(0) << "\n"
                << "    mov [rbp - 16], " << em.ireg(1) << "\n"
                << "    mov r8, [rbp - 8]\n"
                << "    mov rax, [r8 + 8]\n"
                << "    cmp rax, [r8 + 16]\n"
                << "    jl .vp_store\n"
                << "    mov rax, [r8 + 16]\n"
                << "    test rax, rax\n"
                << "    jnz .vp_dbl\n"
                << "    mov rax, 8\n"
                << "    jmp .vp_grow\n"
                << ".vp_dbl:\n"
                << "    shl rax, 1\n"
                << ".vp_grow:\n"
                << "    mov [r8 + 16], rax\n"
                << "    shl rax, 3\n"
                << "    mov " << em.ireg(0) << ", [r8]\n"
                << "    mov " << em.ireg(1) << ", rax\n"
                << "    call realloc\n"
                << "    mov r8, [rbp - 8]\n"
                << "    mov [r8], rax\n"
                << ".vp_store:\n"
                << "    mov r8, [rbp - 8]\n"
                << "    mov r9, [r8]\n"
                << "    mov rax, [r8 + 8]\n"
                << "    mov r10, [rbp - 16]\n"
                << "    mov [r9 + rax * 8], r10\n"
                << "    inc qword [r8 + 8]\n"
                << "    mov rsp, rbp\n"
                << "    pop rbp\n"
                << "    ret\n\n";
    }
    if (em.need_vec_sum_i) {
        em.text << "_vec_sum_i64:\n"
                << "    xor eax, eax\n"
                << "    mov r8, [" << em.ireg(0) << "]\n"
                << "    mov r9, [" << em.ireg(0) << " + 8]\n"
                << "    xor r10d, r10d\n"
                << ".vsi_l:\n"
                << "    cmp r10, r9\n"
                << "    jge .vsi_d\n"
                << "    add rax, [r8 + r10 * 8]\n"
                << "    inc r10\n"
                << "    jmp .vsi_l\n"
                << ".vsi_d:\n"
                << "    ret\n\n";
    }
    if (em.need_vec_sum_f) {
        em.text << "_vec_sum_f64:\n"
                << "    pxor xmm0, xmm0\n"
                << "    mov r8, [" << em.ireg(0) << "]\n"
                << "    mov r9, [" << em.ireg(0) << " + 8]\n"
                << "    xor r10d, r10d\n"
                << ".vsf_l:\n"
                << "    cmp r10, r9\n"
                << "    jge .vsf_d\n"
                << "    addsd xmm0, [r8 + r10 * 8]\n"
                << "    inc r10\n"
                << "    jmp .vsf_l\n"
                << ".vsf_d:\n"
                << "    ret\n\n";
    }

    // Assemble final file
    Buf out;
    out << "bits 64\ndefault rel\n\n";
    if (em.need_printf) out << "extern printf\n";
    if (em.need_putchar) out << "extern putchar\n";
    if (em.need_malloc) out << "extern malloc\n";
    if (em.need_realloc) out << "extern realloc\n";
    if (em.need_strlen) out << "extern strlen\n";
    if (em.need_pow) out << "extern pow\n";
    if (em.need_fmod) out << "extern fmod\n";
    if (em.need_floor) out << "extern floor\n";
    out << "global main\n\n";

    if (!em.ro_strs.empty() || !em.ro_f64s.empty() || em.need_bool_strs || em.need_neg_mask || em.need_abs_mask) {
        out << "section .rodata\n";
        for (auto& kv : em.ro_strs) {
            out << kv.first << ": db " << nasm_bytes(kv.second) << "\n";
        }
        if (em.need_bool_strs) {
            out << "_str_true: db \"True\", 0\n";
            out << "_str_false: db \"False\", 0\n";
        }
        if (!em.ro_f64s.empty() || em.need_neg_mask || em.need_abs_mask) {
            out << "align 16\n";
            for (auto& kv : em.ro_f64s) {
                out << kv.first << ": dq ";
                out.hex64(kv.second);
                out << "\n";
            }
            if (em.need_neg_mask) out << "_flt_neg_mask: dq 0x8000000000000000, 0\n";
            if (em.need_abs_mask) out << "_flt_abs_mask: dq 0x7fffffffffffffff, 0\n";
        }
        out << "\n";
    }

    out << "section .text\n" << em.text.s;
    return out.s;
}
