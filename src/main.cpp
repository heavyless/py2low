#include "lexer.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "emit_c.hpp"
#include "emit_cpp.hpp"
#include "emit_asm.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
static void make_dir_one(const std::string& p) { _mkdir(p.c_str()); }
static bool stdin_is_tty() { return _isatty(_fileno(stdin)) != 0; }
#else
#include <unistd.h>
static void make_dir_one(const std::string& p) { mkdir(p.c_str(), 0755); }
static bool stdin_is_tty() { return isatty(fileno(stdin)) != 0; }
#endif

static void usage() {
    std::fputs(
        "usage: py2low <file.py | -> [options]\n"
        "       py2low -e \"<code>\" [options]\n"
        "       py2low                      (interactive mode)\n\n"
        "options:\n"
        "  -t <c|cpp|asm|all>   target output (default: all)\n"
        "  -o <path>            output directory (for all) or file (for single target)\n"
        "  --stdout             write generated code to stdout\n"
        "  --abi <win64|sysv>   x86-64 ABI for asm output (default: win64)\n"
        "  -e <code>            transpile inline python snippet\n"
        "  -h, --help           show this help\n",
        stderr
    );
}

static bool is_dir_path(const std::string& p) {
    struct stat st;
    if (stat(p.c_str(), &st) != 0) return false;
    return (st.st_mode & S_IFDIR) != 0;
}

static void ensure_dirs(const std::string& dir) {
    if (dir.empty()) return;
    std::string cur;
    for (size_t i = 0; i < dir.size(); i++) {
        char c = dir[i];
        cur.push_back(c);
        if (c == '/' || c == '\\') {
            if (cur.size() > 1 && cur[cur.size() - 2] != ':') make_dir_one(cur);
        }
    }
    make_dir_one(cur);
}

static std::string path_dir(const std::string& p) {
    size_t pos = p.find_last_of("/\\");
    return (pos == std::string::npos) ? "" : p.substr(0, pos);
}

static std::string path_stem(const std::string& p) {
    size_t sep = p.find_last_of("/\\");
    std::string base = (sep == std::string::npos) ? p : p.substr(sep + 1);
    size_t dot = base.find_last_of('.');
    return (dot == std::string::npos || dot == 0) ? base : base.substr(0, dot);
}

static std::string path_join(const std::string& dir, const std::string& name) {
    if (dir.empty() || dir == ".") return name;
    char last = dir.back();
    if (last == '/' || last == '\\') return dir + name;
    return dir + "/" + name;
}

static bool read_file(const std::string& path, std::string& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        out.append(buf, n);
    }
    std::fclose(f);
    return true;
}

static bool read_stdin(std::string& out) {
    out.clear();
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), stdin)) > 0) {
        out.append(buf, n);
    }
    return true;
}

static bool write_file(const std::string& path, const std::string& data) {
    std::string d = path_dir(path);
    if (!d.empty()) ensure_dirs(d);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    size_t w = std::fwrite(data.data(), 1, data.size(), f);
    std::fclose(f);
    return w == data.size();
}

static bool read_line(std::string& out) {
    out.clear();
    int ch;
    bool got = false;
    while ((ch = std::fgetc(stdin)) != EOF) {
        got = true;
        if (ch == '\n') break;
        if (ch != '\r') out.push_back(static_cast<char>(ch));
    }
    return got;
}

static std::string trim_quotes(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        s = s.substr(1, s.size() - 2);
    }
    return s;
}

static bool run_transpile(const std::string& src,
                          const std::string& target,
                          const std::string& base_dir,
                          const std::string& stem,
                          const std::string& out_path,
                          bool to_stdout,
                          AsmAbi abi,
                          bool verbose_files) {
    std::vector<Tok> toks;
    LexError lerr;
    if (!lex_source(src, toks, lerr)) {
        std::fprintf(stderr, "lex error (%d:%d): %s\n", lerr.line, lerr.col, lerr.msg.c_str());
        return false;
    }

    Program prog;
    ParseError perr;
    if (!parse_tokens(toks, prog, perr)) {
        std::fprintf(stderr, "parse error (%d:%d): %s\n", perr.line, perr.col, perr.msg.c_str());
        return false;
    }

    SemaInfo sema;
    analyze_program(prog, sema);

    bool do_c = (target == "c" || target == "all");
    bool do_cpp = (target == "cpp" || target == "all");
    bool do_asm = (target == "asm" || target == "all");

    auto emit_one = [&](const char* label, const char* ext, const std::string& code) -> bool {
        if (to_stdout) {
            if (target == "all") std::printf("/* ===== %s ===== */\n", label);
            std::fwrite(code.data(), 1, code.size(), stdout);
            if (target == "all") std::putchar('\n');
            return true;
        }
        std::string dst;
        if (out_path.empty()) {
            dst = path_join(base_dir, stem + ext);
        } else if (target == "all" || is_dir_path(out_path)) {
            dst = path_join(out_path, stem + ext);
        } else {
            dst = out_path;
        }
        if (!write_file(dst, code)) {
            std::fprintf(stderr, "py2low: failed to write '%s'\n", dst.c_str());
            return false;
        }
        if (verbose_files) std::printf("  wrote %s\n", dst.c_str());
        return true;
    };

    if (do_c && !emit_one("C", ".c", emit_c(prog, sema))) return false;
    if (do_cpp && !emit_one("C++", ".cpp", emit_cpp(prog, sema))) return false;
    if (do_asm && !emit_one("x86-64 ASM", ".asm", emit_asm(prog, sema, abi))) return false;
    return true;
}

static int run_interactive() {
    std::fputs(
        "py2low (Python -> C / C++ / x86-64 NASM)\n"
        "Drag a .py file here and press Enter, type 'code' to paste Python, or 'q' to quit.\n\n",
        stdout
    );
    std::string line;
    while (true) {
        std::fputs("file.py (or 'code' / 'q')> ", stdout);
        std::fflush(stdout);
        if (!read_line(line)) break;
        std::string cmd = trim_quotes(line);
        if (cmd.empty()) continue;
        if (cmd == "q" || cmd == "quit" || cmd == "exit") break;

        std::string src;
        std::string stem = "out";
        std::string base_dir = ".";
        bool to_stdout = false;

        if (cmd == "code") {
            std::fputs("Enter Python code (type END on its own line to finish):\n", stdout);
            std::string cl;
            while (read_line(cl)) {
                if (cl == "END") break;
                src += cl;
                src.push_back('\n');
            }
            to_stdout = true;
        } else {
            if (!read_file(cmd, src)) {
                std::fprintf(stderr, "cannot read '%s'\n\n", cmd.c_str());
                continue;
            }
            stem = path_stem(cmd);
            base_dir = path_dir(cmd);
        }

        std::fputs("target [all/c/cpp/asm] (default: all)> ", stdout);
        std::fflush(stdout);
        std::string target = "all";
        if (read_line(line)) {
            std::string t = trim_quotes(line);
            if (!t.empty()) target = t;
        }
        if (target != "c" && target != "cpp" && target != "asm" && target != "all") {
            std::fprintf(stderr, "unknown target '%s'\n\n", target.c_str());
            continue;
        }

        if (run_transpile(src, target, base_dir, stem, "", to_stdout, AsmAbi::Win64, !to_stdout)) {
            std::fputs("done.\n\n", stdout);
        } else {
            std::fputs("\n", stdout);
        }
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 1 && stdin_is_tty()) {
        return run_interactive();
    }

    std::string input_path;
    std::string inline_code;
    std::string target = "all";
    std::string out_path;
    bool to_stdout = false;
    AsmAbi abi = AsmAbi::Win64;

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            usage();
            return 0;
        } else if (arg == "-t" && i + 1 < argc) {
            target = argv[++i];
        } else if (arg == "-o" && i + 1 < argc) {
            out_path = argv[++i];
        } else if (arg == "--stdout") {
            to_stdout = true;
        } else if (arg == "--abi" && i + 1 < argc) {
            std::string a = argv[++i];
            if (a == "win64") abi = AsmAbi::Win64;
            else if (a == "sysv") abi = AsmAbi::SysV;
            else {
                std::fprintf(stderr, "py2low: unknown abi '%s' (expected win64 or sysv)\n", a.c_str());
                return 1;
            }
        } else if (arg == "-e" && i + 1 < argc) {
            inline_code = argv[++i];
        } else if (!arg.empty() && arg[0] == '-' && arg != "-") {
            std::fprintf(stderr, "py2low: unknown option '%s'\n", arg.c_str());
            return 1;
        } else {
            input_path = arg;
        }
    }

    if (target != "c" && target != "cpp" && target != "asm" && target != "all") {
        std::fprintf(stderr, "py2low: unknown target '%s'\n", target.c_str());
        return 1;
    }

    std::string src;
    std::string stem = "out";
    std::string base_dir = ".";

    if (!inline_code.empty()) {
        src = inline_code;
        if (out_path.empty()) to_stdout = true;
    } else if (input_path == "-") {
        read_stdin(src);
        if (out_path.empty()) to_stdout = true;
    } else if (!input_path.empty()) {
        if (!read_file(input_path, src)) {
            std::fprintf(stderr, "py2low: cannot read '%s'\n", input_path.c_str());
            return 1;
        }
        stem = path_stem(input_path);
        base_dir = path_dir(input_path);
    } else {
        usage();
        return 1;
    }

    return run_transpile(src, target, base_dir, stem, out_path, to_stdout, abi, false) ? 0 : 1;
}
