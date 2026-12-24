#include "parser.hpp"

namespace {

struct Parser {
    const std::vector<Tok>& toks;
    size_t pos = 0;
    ParseError& err;
    bool failed = false;

    const Tok& cur() const { return toks[pos]; }
    const Tok& peek(size_t d = 1) const {
        return (pos + d < toks.size()) ? toks[pos + d] : toks.back();
    }
    bool at(TokKind k) const { return cur().kind == k; }
    bool match(TokKind k) {
        if (at(k)) { pos++; return true; }
        return false;
    }
    bool expect(TokKind k, const char* what) {
        if (at(k)) { pos++; return true; }
        fail(std::string("expected ") + what + ", got " + tok_name(cur().kind));
        return false;
    }
    void fail(const std::string& m) {
        if (!failed) {
            failed = true;
            err = {cur().line, cur().col, m};
        }
    }
    void skip_newlines() {
        while (at(TokKind::Newline)) pos++;
    }

    static bool is_aug_op(TokKind k) {
        switch (k) {
            case TokKind::PlusEq:
            case TokKind::MinusEq:
            case TokKind::StarEq:
            case TokKind::SlashEq:
            case TokKind::SlashSlashEq:
            case TokKind::PercentEq:
                return true;
            default:
                return false;
        }
    }

    static bool is_cmp_op(TokKind k) {
        switch (k) {
            case TokKind::EqEq:
            case TokKind::BangEq:
            case TokKind::Lt:
            case TokKind::LtEq:
            case TokKind::Gt:
            case TokKind::GtEq:
                return true;
            default:
                return false;
        }
    }

    std::string parse_type_ann() {
        if (!at(TokKind::Ident) && !at(TokKind::KwNone)) {
            fail("expected type annotation");
            return "";
        }
        std::string res = cur().text;
        pos++;
        if (match(TokKind::LBracket)) {
            res += "[";
            res += parse_type_ann();
            while (match(TokKind::Comma)) {
                res += ",";
                res += parse_type_ann();
            }
            expect(TokKind::RBracket, "']'");
            res += "]";
        }
        return res;
    }

    std::vector<StmtPtr> parse_block() {
        std::vector<StmtPtr> body;
        if (!at(TokKind::Newline)) {
            // single-line suite: `if cond: stmt`
            auto s = parse_simple_stmt();
            if (s) body.push_back(std::move(s));
            return body;
        }
        skip_newlines();
        if (!expect(TokKind::Indent, "indented block")) return body;
        skip_newlines();
        while (!at(TokKind::Dedent) && !at(TokKind::Eof) && !failed) {
            auto s = parse_stmt();
            if (s) body.push_back(std::move(s));
            skip_newlines();
        }
        expect(TokKind::Dedent, "dedent");
        return body;
    }

    StmtPtr parse_stmt() {
        skip_newlines();
        if (at(TokKind::KwDef)) return parse_def();
        if (at(TokKind::KwClass)) return parse_class();
        if (at(TokKind::KwIf)) return parse_if();
        if (at(TokKind::KwWhile)) return parse_while();
        if (at(TokKind::KwFor)) return parse_for();
        return parse_simple_stmt();
    }

    StmtPtr parse_def() {
        auto s = std::make_shared<Stmt>();
        s->kind = StmtKind::FnDef;
        s->line = cur().line;
        pos++; // def
        if (!at(TokKind::Ident)) { fail("expected function name"); return nullptr; }
        s->name = cur().text;
        pos++;
        if (!expect(TokKind::LParen, "'('")) return nullptr;
        if (!at(TokKind::RParen)) {
            while (!failed) {
                Param p;
                if (!at(TokKind::Ident)) { fail("expected parameter name"); return nullptr; }
                p.name = cur().text;
                pos++;
                if (match(TokKind::Colon)) {
                    p.type_ann = parse_type_ann();
                }
                if (match(TokKind::Eq)) {
                    p.def_val = parse_expr();
                }
                s->params.push_back(std::move(p));
                if (!match(TokKind::Comma)) break;
                if (at(TokKind::RParen)) break;
            }
        }
        if (!expect(TokKind::RParen, "')'")) return nullptr;
        if (match(TokKind::Arrow)) {
            s->ret_ann = parse_type_ann();
        }
        if (!expect(TokKind::Colon, "':'")) return nullptr;
        s->body = parse_block();
        return s;
    }

    StmtPtr parse_class() {
        auto s = std::make_shared<Stmt>();
        s->kind = StmtKind::ClassDef;
        s->line = cur().line;
        pos++; // class
        if (!at(TokKind::Ident)) { fail("expected class name"); return nullptr; }
        s->name = cur().text;
        pos++;
        if (match(TokKind::LParen)) {
            // ignore base class list for now
            while (!at(TokKind::RParen) && !at(TokKind::Eof)) pos++;
            expect(TokKind::RParen, "')'");
        }
        if (!expect(TokKind::Colon, "':'")) return nullptr;
        auto blk = parse_block();
        for (auto& m : blk) {
            if (m->kind == StmtKind::FnDef) s->methods.push_back(m);
        }
        return s;
    }

    StmtPtr parse_if() {
        auto s = std::make_shared<Stmt>();
        s->kind = StmtKind::If;
        s->line = cur().line;
        pos++; // if
        auto cond = parse_expr();
        if (!expect(TokKind::Colon, "':'")) return nullptr;
        auto body = parse_block();
        s->branches.push_back({cond, std::move(body)});
        skip_newlines();
        while (at(TokKind::KwElif) && !failed) {
            pos++;
            auto c = parse_expr();
            if (!expect(TokKind::Colon, "':'")) return nullptr;
            auto b = parse_block();
            s->branches.push_back({c, std::move(b)});
            skip_newlines();
        }
        if (match(TokKind::KwElse)) {
            if (!expect(TokKind::Colon, "':'")) return nullptr;
            s->else_body = parse_block();
        }
        return s;
    }

    StmtPtr parse_while() {
        auto s = std::make_shared<Stmt>();
        s->kind = StmtKind::While;
        s->line = cur().line;
        pos++; // while
        s->cond = parse_expr();
        if (!expect(TokKind::Colon, "':'")) return nullptr;
        s->body = parse_block();
        return s;
    }

    StmtPtr parse_for() {
        int ln = cur().line;
        pos++; // for
        if (!at(TokKind::Ident)) { fail("expected loop variable"); return nullptr; }
        std::string var = cur().text;
        pos++;
        if (!expect(TokKind::KwIn, "'in'")) return nullptr;
        auto iter = parse_expr();
        if (!expect(TokKind::Colon, "':'")) return nullptr;
        auto body = parse_block();

        if (iter && iter->kind == ExprKind::Call && iter->lhs &&
            iter->lhs->kind == ExprKind::Var && iter->lhs->sval == "range" &&
            !iter->args.empty() && iter->args.size() <= 3) {
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::ForRange;
            s->line = ln;
            s->loop_var = var;
            if (iter->args.size() == 1) {
                auto z = std::make_shared<Expr>();
                z->kind = ExprKind::IntLit;
                z->ival = 0;
                z->line = ln;
                s->range_start = z;
                s->range_stop = iter->args[0];
            } else if (iter->args.size() == 2) {
                s->range_start = iter->args[0];
                s->range_stop = iter->args[1];
            } else {
                s->range_start = iter->args[0];
                s->range_stop = iter->args[1];
                s->range_step = iter->args[2];
            }
            s->body = std::move(body);
            return s;
        }

        auto s = std::make_shared<Stmt>();
        s->kind = StmtKind::ForEach;
        s->line = ln;
        s->loop_var = var;
        s->iter_expr = iter;
        s->body = std::move(body);
        return s;
    }

    StmtPtr parse_simple_stmt() {
        int ln = cur().line;
        if (match(TokKind::KwPass)) {
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::Pass;
            s->line = ln;
            match(TokKind::Newline);
            return s;
        }
        if (match(TokKind::KwBreak)) {
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::Break;
            s->line = ln;
            match(TokKind::Newline);
            return s;
        }
        if (match(TokKind::KwContinue)) {
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::Continue;
            s->line = ln;
            match(TokKind::Newline);
            return s;
        }
        if (match(TokKind::KwReturn)) {
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::Return;
            s->line = ln;
            if (!at(TokKind::Newline) && !at(TokKind::Dedent) && !at(TokKind::Eof)) {
                s->value = parse_expr();
            }
            match(TokKind::Newline);
            return s;
        }

        auto lhs = parse_expr();
        if (failed) return nullptr;

        // Multi-target assignment: a, b = x, y
        if (at(TokKind::Comma) && lhs->kind == ExprKind::Var) {
            std::vector<std::string> names = {lhs->sval};
            while (match(TokKind::Comma)) {
                if (!at(TokKind::Ident)) { fail("expected identifier in tuple assignment"); return nullptr; }
                names.push_back(cur().text);
                pos++;
            }
            if (!expect(TokKind::Eq, "'='")) return nullptr;
            std::vector<ExprPtr> vals;
            vals.push_back(parse_expr());
            while (match(TokKind::Comma)) {
                vals.push_back(parse_expr());
            }
            if (vals.size() != names.size()) {
                fail("mismatched tuple assignment count");
                return nullptr;
            }
            match(TokKind::Newline);
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::MultiAssign;
            s->line = ln;
            s->targets = std::move(names);
            s->values = std::move(vals);
            return s;
        }

        // Annotated assignment: x: int = 5
        if (at(TokKind::Colon) && lhs->kind == ExprKind::Var) {
            pos++;
            std::string ann = parse_type_ann();
            ExprPtr val;
            if (match(TokKind::Eq)) {
                val = parse_expr();
            }
            match(TokKind::Newline);
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::Assign;
            s->line = ln;
            s->target = lhs;
            s->type_ann = ann;
            s->value = val;
            return s;
        }

        // Plain or augmented assignment
        if (at(TokKind::Eq) || is_aug_op(cur().kind)) {
            TokKind op = (cur().kind == TokKind::Eq) ? TokKind::Eof : cur().kind;
            pos++;
            auto rhs = parse_expr();
            match(TokKind::Newline);
            auto s = std::make_shared<Stmt>();
            s->kind = StmtKind::Assign;
            s->line = ln;
            s->target = lhs;
            s->value = rhs;
            s->aug_op = op;
            return s;
        }

        match(TokKind::Newline);
        auto s = std::make_shared<Stmt>();
        s->kind = StmtKind::ExprStmt;
        s->line = ln;
        s->value = lhs;
        return s;
    }

    ExprPtr parse_expr() {
        auto e = parse_or();
        if (match(TokKind::KwIf)) {
            auto cond = parse_or();
            if (!expect(TokKind::KwElse, "'else'")) return e;
            auto els = parse_expr();
            auto t = std::make_shared<Expr>();
            t->kind = ExprKind::Ternary;
            t->line = e->line;
            t->cond = cond;
            t->lhs = e;
            t->rhs = els;
            return t;
        }
        return e;
    }

    ExprPtr parse_or() {
        auto left = parse_and();
        while (match(TokKind::KwOr)) {
            auto right = parse_and();
            auto b = std::make_shared<Expr>();
            b->kind = ExprKind::Binary;
            b->line = left->line;
            b->op = TokKind::KwOr;
            b->lhs = left;
            b->rhs = right;
            left = b;
        }
        return left;
    }

    ExprPtr parse_and() {
        auto left = parse_not();
        while (match(TokKind::KwAnd)) {
            auto right = parse_not();
            auto b = std::make_shared<Expr>();
            b->kind = ExprKind::Binary;
            b->line = left->line;
            b->op = TokKind::KwAnd;
            b->lhs = left;
            b->rhs = right;
            left = b;
        }
        return left;
    }

    ExprPtr parse_not() {
        if (at(TokKind::KwNot)) {
            int ln = cur().line;
            pos++;
            auto u = std::make_shared<Expr>();
            u->kind = ExprKind::Unary;
            u->line = ln;
            u->op = TokKind::KwNot;
            u->lhs = parse_not();
            return u;
        }
        return parse_cmp();
    }

    ExprPtr parse_cmp() {
        auto first = parse_bitor();
        if (!is_cmp_op(cur().kind)) return first;
        auto c = std::make_shared<Expr>();
        c->kind = ExprKind::Compare;
        c->line = first->line;
        c->args.push_back(first);
        while (is_cmp_op(cur().kind)) {
            c->cmp_ops.push_back(cur().kind);
            pos++;
            c->args.push_back(parse_bitor());
        }
        return c;
    }

    ExprPtr parse_bitor() {
        auto left = parse_bitxor();
        while (match(TokKind::Pipe)) {
            auto b = std::make_shared<Expr>();
            b->kind = ExprKind::Binary;
            b->line = left->line;
            b->op = TokKind::Pipe;
            b->lhs = left;
            b->rhs = parse_bitxor();
            left = b;
        }
        return left;
    }

    ExprPtr parse_bitxor() {
        auto left = parse_bitand();
        while (match(TokKind::Caret)) {
            auto b = std::make_shared<Expr>();
            b->kind = ExprKind::Binary;
            b->line = left->line;
            b->op = TokKind::Caret;
            b->lhs = left;
            b->rhs = parse_bitand();
            left = b;
        }
        return left;
    }

    ExprPtr parse_bitand() {
        auto left = parse_shift();
        while (match(TokKind::Amp)) {
            auto b = std::make_shared<Expr>();
            b->kind = ExprKind::Binary;
            b->line = left->line;
            b->op = TokKind::Amp;
            b->lhs = left;
            b->rhs = parse_shift();
            left = b;
        }
        return left;
    }

    ExprPtr parse_shift() {
        auto left = parse_add();
        while (at(TokKind::LtLt) || at(TokKind::GtGt)) {
            TokKind op = cur().kind;
            pos++;
            auto b = std::make_shared<Expr>();
            b->kind = ExprKind::Binary;
            b->line = left->line;
            b->op = op;
            b->lhs = left;
            b->rhs = parse_add();
            left = b;
        }
        return left;
    }

    ExprPtr parse_add() {
        auto left = parse_mul();
        while (at(TokKind::Plus) || at(TokKind::Minus)) {
            TokKind op = cur().kind;
            pos++;
            auto b = std::make_shared<Expr>();
            b->kind = ExprKind::Binary;
            b->line = left->line;
            b->op = op;
            b->lhs = left;
            b->rhs = parse_mul();
            left = b;
        }
        return left;
    }

    ExprPtr parse_mul() {
        auto left = parse_unary();
        while (at(TokKind::Star) || at(TokKind::Slash) ||
               at(TokKind::SlashSlash) || at(TokKind::Percent)) {
            TokKind op = cur().kind;
            pos++;
            auto b = std::make_shared<Expr>();
            b->kind = ExprKind::Binary;
            b->line = left->line;
            b->op = op;
            b->lhs = left;
            b->rhs = parse_unary();
            left = b;
        }
        return left;
    }

    ExprPtr parse_unary() {
        if (at(TokKind::Minus) || at(TokKind::Plus) || at(TokKind::Tilde)) {
            int ln = cur().line;
            TokKind op = cur().kind;
            pos++;
            auto u = std::make_shared<Expr>();
            u->kind = ExprKind::Unary;
            u->line = ln;
            u->op = op;
            u->lhs = parse_unary();
            return u;
        }
        return parse_pow();
    }

    ExprPtr parse_pow() {
        auto base = parse_postfix();
        if (match(TokKind::StarStar)) {
            auto b = std::make_shared<Expr>();
            b->kind = ExprKind::Binary;
            b->line = base->line;
            b->op = TokKind::StarStar;
            b->lhs = base;
            b->rhs = parse_unary();
            return b;
        }
        return base;
    }

    ExprPtr parse_postfix() {
        auto e = parse_primary();
        while (!failed) {
            if (match(TokKind::LParen)) {
                auto call = std::make_shared<Expr>();
                call->kind = ExprKind::Call;
                call->line = e->line;
                call->lhs = e;
                if (!at(TokKind::RParen)) {
                    while (!failed) {
                        call->args.push_back(parse_expr());
                        if (!match(TokKind::Comma)) break;
                        if (at(TokKind::RParen)) break;
                    }
                }
                expect(TokKind::RParen, "')'");
                e = call;
            } else if (match(TokKind::LBracket)) {
                auto idx = std::make_shared<Expr>();
                idx->kind = ExprKind::Index;
                idx->line = e->line;
                idx->lhs = e;
                idx->rhs = parse_expr();
                expect(TokKind::RBracket, "']'");
                e = idx;
            } else if (match(TokKind::Dot)) {
                if (!at(TokKind::Ident)) { fail("expected attribute name"); return e; }
                auto attr = std::make_shared<Expr>();
                attr->kind = ExprKind::Attr;
                attr->line = e->line;
                attr->lhs = e;
                attr->sval = cur().text;
                pos++;
                e = attr;
            } else {
                break;
            }
        }
        return e;
    }

    ExprPtr parse_primary() {
        const Tok& t = cur();
        if (t.kind == TokKind::Int) {
            pos++;
            auto e = std::make_shared<Expr>();
            e->kind = ExprKind::IntLit;
            e->line = t.line;
            e->ival = t.ival;
            return e;
        }
        if (t.kind == TokKind::Float) {
            pos++;
            auto e = std::make_shared<Expr>();
            e->kind = ExprKind::FloatLit;
            e->line = t.line;
            e->fval = t.fval;
            return e;
        }
        if (t.kind == TokKind::KwTrue || t.kind == TokKind::KwFalse) {
            pos++;
            auto e = std::make_shared<Expr>();
            e->kind = ExprKind::BoolLit;
            e->line = t.line;
            e->bval = (t.kind == TokKind::KwTrue);
            return e;
        }
        if (t.kind == TokKind::Str) {
            pos++;
            auto e = std::make_shared<Expr>();
            e->kind = ExprKind::StrLit;
            e->line = t.line;
            e->sval = t.text;
            return e;
        }
        if (t.kind == TokKind::KwNone) {
            pos++;
            auto e = std::make_shared<Expr>();
            e->kind = ExprKind::NoneLit;
            e->line = t.line;
            return e;
        }
        if (t.kind == TokKind::Ident) {
            pos++;
            auto e = std::make_shared<Expr>();
            e->kind = ExprKind::Var;
            e->line = t.line;
            e->sval = t.text;
            return e;
        }
        if (match(TokKind::LParen)) {
            auto e = parse_expr();
            expect(TokKind::RParen, "')'");
            return e;
        }
        if (match(TokKind::LBracket)) {
            auto e = std::make_shared<Expr>();
            e->kind = ExprKind::ListLit;
            e->line = t.line;
            if (!at(TokKind::RBracket)) {
                while (!failed) {
                    e->args.push_back(parse_expr());
                    if (!match(TokKind::Comma)) break;
                    if (at(TokKind::RBracket)) break;
                }
            }
            expect(TokKind::RBracket, "']'");
            return e;
        }
        fail(std::string("unexpected token: ") + tok_name(t.kind));
        auto dummy = std::make_shared<Expr>();
        dummy->kind = ExprKind::IntLit;
        dummy->line = t.line;
        return dummy;
    }
};

} // namespace

bool parse_tokens(const std::vector<Tok>& toks, Program& out, ParseError& err) {
    out.stmts.clear();
    Parser p{toks, 0, err, false};
    p.skip_newlines();
    while (!p.at(TokKind::Eof) && !p.failed) {
        auto s = p.parse_stmt();
        if (s) out.stmts.push_back(std::move(s));
        p.skip_newlines();
    }
    return !p.failed;
}
