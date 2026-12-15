#pragma once
// Groom expression language: a small, safe, deterministic per-strand expression evaluator for groom attributes
// (see docs/architecture/groom_expression_language.md).
//
//   value * rand(0.8, 1.2)
//   lerp(0.4, 0.9, smoothstep(0.2, 0.8, root_v)) + 0.1 * noise(root_u * 8, root_v * 8)
//   region_id == 2 ? 0.3 : clamp(rand(0.5, 0.9) * normalized_length, 0, 1)
//
// Text is compiled once into a flat stack program; evaluation reads only the per-strand context and the program,
// never the file system, the process or any host object. There are no loops, assignments or user functions, so
// an evaluation costs at most kMaxProgram steps. rand() and noise() are pure hashes of (strand, seed, attribute key,
// call site): the same groom rebuilds bit-identically. Invalid text is rejected at compile time with a position;
// it is never replaced by another value.

#include <glm/glm.hpp>

#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace fbh {

// what an expression can read for one strand
struct ExprContext {
    float strandId = 0.0f;        // strand index in its description
    float guideId = 0.0f;         // index of the guide with the largest interpolation weight
    float rootU = 0.5f;           // around the head: 0 = front (+z), 0.25 = model's left (+x), 0.5 = back, 0.75 = right
    float rootV = 0.5f;           // up the head: 0 = lowest root of the description (nape), 1 = highest (crown)
    float length = 0.0f;          // strand length (cm) after interpolation and length_scale, before modifiers
    float normalizedLength = 0.0f;// length / longest strand of the description
    float regionId = 0.0f;        // region map id at the root (0 when the description has no region map)
    float seed = 0.0f;            // the description's or modifier's seed
    float value = 0.0f;           // the attribute's plain (non-expression) value
};

struct ExprError {
    int pos = -1;                 // character offset in the text (-1: no error)
    std::string message;
    bool ok() const { return pos < 0; }
};

class Expr {
public:
    static constexpr size_t kMaxText = 512;
    static constexpr size_t kMaxTokens = 256;
    static constexpr int kMaxDepth = 32;
    static constexpr size_t kMaxProgram = 256;
    static constexpr int kMaxStack = 32;

    Expr() = default;

    // compile `text`; on failure returns false, leaves the expression empty and fills `err`
    bool compile(const std::string& text, ExprError& err) {
        prog_.clear();
        text_.clear();
        randSites_ = 0;
        err = {};
        if (text.size() > kMaxText) { err = {int(kMaxText), "expression longer than 512 characters"}; return false; }
        Parser p(text, *this);
        if (!p.tokenize(err) || !p.parse(err)) { prog_.clear(); return false; }
        int depth = 0, maxDepth = 0;   // validate the stack discipline once, so eval never checks it
        for (const Op& o : prog_) {
            depth += o.stackDelta();
            maxDepth = std::max(maxDepth, depth);
            if (depth < 1) { err = {0, "internal: malformed program"}; prog_.clear(); return false; }
        }
        if (depth != 1 || maxDepth > kMaxStack) {
            err = {0, maxDepth > kMaxStack ? "expression nests too deeply" : "internal: malformed program"};
            prog_.clear();
            return false;
        }
        text_ = text;
        return true;
    }

    bool empty() const { return prog_.empty(); }
    const std::string& text() const { return text_; }
    size_t size() const { return prog_.size(); }
    // true when the result depends on the strand (reads a variable or calls rand / noise)
    bool varies() const {
        for (const Op& o : prog_) if (o.code == OpCode::Var || o.code == OpCode::Rand || o.code == OpCode::Noise) return true;
        return false;
    }
    // a lone rand(lo, hi) with constant bounds: its range (what the old rand-only expressions were)
    bool isPlainRand(glm::vec2& range) const {
        if (prog_.size() != 3 || prog_[0].code != OpCode::Const || prog_[1].code != OpCode::Const || prog_[2].code != OpCode::Rand) return false;
        range = glm::vec2(std::min(prog_[0].k, prog_[1].k), std::max(prog_[0].k, prog_[1].k));
        return true;
    }

    // evaluate for one strand; keyHash separates attributes so two attributes' rand() draws are independent.
    // Returns false (out untouched) when the result is not a finite number.
    bool eval(const ExprContext& c, uint32_t keyHash, float& out) const {
        if (prog_.empty()) return false;
        float st[kMaxStack];
        int sp = 0;
        for (const Op& o : prog_) {
            switch (o.code) {
                case OpCode::Const: st[sp++] = o.k; break;
                case OpCode::Var: st[sp++] = var(c, o.arg); break;
                case OpCode::Neg: st[sp - 1] = -st[sp - 1]; break;
                case OpCode::Not: st[sp - 1] = st[sp - 1] == 0.0f ? 1.0f : 0.0f; break;
                case OpCode::Add: --sp; st[sp - 1] += st[sp]; break;
                case OpCode::Sub: --sp; st[sp - 1] -= st[sp]; break;
                case OpCode::Mul: --sp; st[sp - 1] *= st[sp]; break;
                case OpCode::Div: --sp; st[sp - 1] /= st[sp]; break;   // x/0 -> inf/nan -> rejected below
                case OpCode::Lt: --sp; st[sp - 1] = st[sp - 1] < st[sp] ? 1.0f : 0.0f; break;
                case OpCode::Le: --sp; st[sp - 1] = st[sp - 1] <= st[sp] ? 1.0f : 0.0f; break;
                case OpCode::Gt: --sp; st[sp - 1] = st[sp - 1] > st[sp] ? 1.0f : 0.0f; break;
                case OpCode::Ge: --sp; st[sp - 1] = st[sp - 1] >= st[sp] ? 1.0f : 0.0f; break;
                case OpCode::Eq: --sp; st[sp - 1] = st[sp - 1] == st[sp] ? 1.0f : 0.0f; break;
                case OpCode::Ne: --sp; st[sp - 1] = st[sp - 1] != st[sp] ? 1.0f : 0.0f; break;
                case OpCode::And: --sp; st[sp - 1] = (st[sp - 1] != 0.0f && st[sp] != 0.0f) ? 1.0f : 0.0f; break;
                case OpCode::Or: --sp; st[sp - 1] = (st[sp - 1] != 0.0f || st[sp] != 0.0f) ? 1.0f : 0.0f; break;
                case OpCode::Select: sp -= 2; st[sp - 1] = st[sp - 1] != 0.0f ? st[sp] : st[sp + 1]; break;
                case OpCode::Rand: {
                    --sp;
                    const float t = hash01(uint32_t(c.strandId) * 2654435761u ^ keyHash ^ (uint32_t(c.seed) * 374761393u) ^
                                           (uint32_t(o.arg + 1) * 0x27d4eb2fu));
                    st[sp - 1] = st[sp - 1] + (st[sp] - st[sp - 1]) * t;
                    break;
                }
                case OpCode::Noise: {
                    const int n = o.arg;   // 1..3 coordinates
                    sp -= n - 1;
                    const float x = st[sp - 1], y = n > 1 ? st[sp] : 0.0f, z = n > 2 ? st[sp + 1] : 0.0f;
                    st[sp - 1] = valueNoise(x, y, z, uint32_t(c.seed) * 0x9e3779b9u ^ keyHash);
                    break;
                }
                case OpCode::Abs: st[sp - 1] = std::fabs(st[sp - 1]); break;
                case OpCode::Sin: st[sp - 1] = std::sin(st[sp - 1]); break;
                case OpCode::Cos: st[sp - 1] = std::cos(st[sp - 1]); break;
                case OpCode::Floor: st[sp - 1] = std::floor(st[sp - 1]); break;
                case OpCode::Sqrt: st[sp - 1] = std::sqrt(st[sp - 1]); break;   // negative -> nan -> rejected
                case OpCode::Min: --sp; st[sp - 1] = std::min(st[sp - 1], st[sp]); break;
                case OpCode::Max: --sp; st[sp - 1] = std::max(st[sp - 1], st[sp]); break;
                case OpCode::Pow: --sp; st[sp - 1] = std::pow(st[sp - 1], st[sp]); break;
                case OpCode::Clamp: sp -= 2; st[sp - 1] = std::min(std::max(st[sp - 1], st[sp]), st[sp + 1]); break;
                case OpCode::Lerp: sp -= 2; st[sp - 1] = st[sp - 1] + (st[sp] - st[sp - 1]) * st[sp + 1]; break;
                case OpCode::Smoothstep: {
                    sp -= 2;
                    const float e0 = st[sp - 1], e1 = st[sp], x = st[sp + 1];
                    if (e1 == e0) { st[sp - 1] = x < e0 ? 0.0f : 1.0f; break; }
                    const float t = std::min(1.0f, std::max(0.0f, (x - e0) / (e1 - e0)));
                    st[sp - 1] = t * t * (3.0f - 2.0f * t);
                    break;
                }
            }
        }
        if (!std::isfinite(st[0])) return false;
        out = st[0];
        return true;
    }

    static uint32_t keyHash(const char* key) {
        uint32_t h = 2166136261u;
        for (const char* c = key; *c; ++c) h = (h ^ uint32_t(uint8_t(*c))) * 16777619u;
        return h;
    }
    static const char* const* variableNames() {
        static const char* const names[] = {"strand_id", "guide_id", "root_u", "root_v", "length", "normalized_length",
                                            "region_id", "seed", "value", nullptr};
        return names;
    }
    static const char* const* functionNames() {
        static const char* const names[] = {"rand", "clamp", "lerp", "min", "max", "abs", "sin", "cos", "pow", "noise",
                                            "smoothstep", "floor", "sqrt", nullptr};
        return names;
    }

private:
    enum class OpCode : uint8_t {
        Const, Var, Neg, Not, Add, Sub, Mul, Div, Lt, Le, Gt, Ge, Eq, Ne, And, Or, Select,
        Rand, Noise, Abs, Sin, Cos, Floor, Sqrt, Min, Max, Pow, Clamp, Lerp, Smoothstep
    };
    struct Op {
        OpCode code = OpCode::Const;
        int arg = 0;      // variable index / rand call site / noise arity
        float k = 0.0f;   // constant
        int stackDelta() const {
            switch (code) {
                case OpCode::Const: case OpCode::Var: return 1;
                case OpCode::Neg: case OpCode::Not: case OpCode::Abs: case OpCode::Sin: case OpCode::Cos:
                case OpCode::Floor: case OpCode::Sqrt: return 0;
                case OpCode::Select: case OpCode::Clamp: case OpCode::Lerp: case OpCode::Smoothstep: return -2;
                case OpCode::Noise: return -(arg - 1);
                default: return -1;   // binary operators, rand, min, max, pow
            }
        }
    };

    static float var(const ExprContext& c, int i) {
        switch (i) {
            case 0: return c.strandId;
            case 1: return c.guideId;
            case 2: return c.rootU;
            case 3: return c.rootV;
            case 4: return c.length;
            case 5: return c.normalizedLength;
            case 6: return c.regionId;
            case 7: return c.seed;
            default: return c.value;
        }
    }
    static uint32_t mix32(uint32_t h) {
        h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
        return h;
    }
    static float hash01(uint32_t h) { return float(mix32(h) >> 8) * (1.0f / 16777216.0f); }
    // smooth 3D value noise in [0, 1] (trilinear over hashed lattice values, smoothstep-faded)
    static float valueNoise(float x, float y, float z, uint32_t salt) {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return std::nanf("");
        const float fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
        const int ix = int(std::fmod(fx, 1048576.0f)), iy = int(std::fmod(fy, 1048576.0f)), iz = int(std::fmod(fz, 1048576.0f));
        float tx = x - fx, ty = y - fy, tz = z - fz;
        tx = tx * tx * (3.0f - 2.0f * tx); ty = ty * ty * (3.0f - 2.0f * ty); tz = tz * tz * (3.0f - 2.0f * tz);
        auto L = [&](int a, int b, int c) {
            return hash01(uint32_t(a) * 73856093u ^ uint32_t(b) * 19349663u ^ uint32_t(c) * 83492791u ^ salt);
        };
        const float x00 = L(ix, iy, iz) + (L(ix + 1, iy, iz) - L(ix, iy, iz)) * tx;
        const float x10 = L(ix, iy + 1, iz) + (L(ix + 1, iy + 1, iz) - L(ix, iy + 1, iz)) * tx;
        const float x01 = L(ix, iy, iz + 1) + (L(ix + 1, iy, iz + 1) - L(ix, iy, iz + 1)) * tx;
        const float x11 = L(ix, iy + 1, iz + 1) + (L(ix + 1, iy + 1, iz + 1) - L(ix, iy + 1, iz + 1)) * tx;
        const float y0 = x00 + (x10 - x00) * ty, y1 = x01 + (x11 - x01) * ty;
        return y0 + (y1 - y0) * tz;
    }

    // recursive-descent parser over a token list; emits postfix ops into the Expr
    struct Parser {
        enum class T { Num, Ident, Op, LParen, RParen, Comma, Question, Colon, End };
        struct Tok { T t; std::string s; float v = 0.0f; int pos = 0; };
        const std::string& src;
        Expr& out;
        std::vector<Tok> toks;
        size_t i = 0;
        int depth = 0;
        Parser(const std::string& s, Expr& e) : src(s), out(e) {}

        bool tokenize(ExprError& err) {
            size_t p = 0;
            while (p < src.size()) {
                const char c = src[p];
                if (std::isspace(static_cast<unsigned char>(c))) { ++p; continue; }
                if (toks.size() >= kMaxTokens) { err = {int(p), "expression has more than 256 tokens"}; return false; }
                if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && p + 1 < src.size() && std::isdigit(static_cast<unsigned char>(src[p + 1])))) {
                    const char* b = src.c_str() + p;
                    char* e = nullptr;
                    const float v = std::strtof(b, &e);
                    if (e == b || !std::isfinite(v)) { err = {int(p), "invalid number"}; return false; }
                    toks.push_back({T::Num, std::string(b, size_t(e - b)), v, int(p)});
                    p += size_t(e - b);
                    if (p < src.size() && (std::isalpha(static_cast<unsigned char>(src[p])) || src[p] == '_')) { err = {int(p), "unexpected character after a number"}; return false; }
                    continue;
                }
                if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                    size_t q = p;
                    while (q < src.size() && (std::isalnum(static_cast<unsigned char>(src[q])) || src[q] == '_')) ++q;
                    toks.push_back({T::Ident, src.substr(p, q - p), 0.0f, int(p)});
                    p = q;
                    continue;
                }
                const std::string two = src.substr(p, 2);
                if (two == "<=" || two == ">=" || two == "==" || two == "!=" || two == "&&" || two == "||") {
                    toks.push_back({T::Op, two, 0.0f, int(p)}); p += 2; continue;
                }
                switch (c) {
                    case '+': case '-': case '*': case '/': case '<': case '>': case '!':
                        toks.push_back({T::Op, std::string(1, c), 0.0f, int(p)}); break;
                    case '(': toks.push_back({T::LParen, "(", 0.0f, int(p)}); break;
                    case ')': toks.push_back({T::RParen, ")", 0.0f, int(p)}); break;
                    case ',': toks.push_back({T::Comma, ",", 0.0f, int(p)}); break;
                    case '?': toks.push_back({T::Question, "?", 0.0f, int(p)}); break;
                    case ':': toks.push_back({T::Colon, ":", 0.0f, int(p)}); break;
                    default: {
                        char m[64];
                        std::snprintf(m, sizeof m, "unexpected character '%c'", c);
                        err = {int(p), m};
                        return false;
                    }
                }
                ++p;
            }
            if (toks.empty()) { err = {0, "empty expression"}; return false; }
            toks.push_back({T::End, "", 0.0f, int(src.size())});
            return true;
        }

        const Tok& peek() const { return toks[i]; }
        bool isOp(const char* s) const { return peek().t == T::Op && peek().s == s; }
        bool emit(Op o, ExprError& err) {
            if (out.prog_.size() >= kMaxProgram) { err = {peek().pos, "expression is too long (more than 256 operations)"}; return false; }
            out.prog_.push_back(o);
            return true;
        }
        bool fail(ExprError& err, const std::string& m) { err = {peek().pos, m}; return false; }

        bool parse(ExprError& err) {
            if (!ternary(err)) return false;
            if (peek().t != T::End) return fail(err, "unexpected '" + peek().s + "'");
            return true;
        }
        bool enter(ExprError& err) {
            if (++depth > kMaxDepth) return fail(err, "expression nests more than 32 levels");
            return true;
        }
        bool ternary(ExprError& err) {
            if (!enter(err) || !logicalOr(err)) return false;
            if (peek().t == T::Question) {
                ++i;
                if (!ternary(err)) return false;
                if (peek().t != T::Colon) return fail(err, "expected ':' of a '? :' choice");
                ++i;
                if (!ternary(err) || !emit({OpCode::Select}, err)) return false;
            }
            --depth;
            return true;
        }
        bool logicalOr(ExprError& err) {
            if (!logicalAnd(err)) return false;
            while (isOp("||")) { ++i; if (!logicalAnd(err) || !emit({OpCode::Or}, err)) return false; }
            return true;
        }
        bool logicalAnd(ExprError& err) {
            if (!comparison(err)) return false;
            while (isOp("&&")) { ++i; if (!comparison(err) || !emit({OpCode::And}, err)) return false; }
            return true;
        }
        bool comparison(ExprError& err) {
            if (!additive(err)) return false;
            for (;;) {
                OpCode c;
                if (isOp("<")) c = OpCode::Lt; else if (isOp("<=")) c = OpCode::Le; else if (isOp(">")) c = OpCode::Gt;
                else if (isOp(">=")) c = OpCode::Ge; else if (isOp("==")) c = OpCode::Eq; else if (isOp("!=")) c = OpCode::Ne;
                else return true;
                ++i;
                if (!additive(err) || !emit({c}, err)) return false;
            }
        }
        bool additive(ExprError& err) {
            if (!term(err)) return false;
            for (;;) {
                if (isOp("+")) { ++i; if (!term(err) || !emit({OpCode::Add}, err)) return false; }
                else if (isOp("-")) { ++i; if (!term(err) || !emit({OpCode::Sub}, err)) return false; }
                else return true;
            }
        }
        bool term(ExprError& err) {
            if (!unary(err)) return false;
            for (;;) {
                if (isOp("*")) { ++i; if (!unary(err) || !emit({OpCode::Mul}, err)) return false; }
                else if (isOp("/")) { ++i; if (!unary(err) || !emit({OpCode::Div}, err)) return false; }
                else return true;
            }
        }
        bool unary(ExprError& err) {
            if (isOp("-")) { ++i; if (!enter(err) || !unary(err) || !emit({OpCode::Neg}, err)) return false; --depth; return true; }
            if (isOp("+")) { ++i; if (!enter(err) || !unary(err)) return false; --depth; return true; }
            if (isOp("!")) { ++i; if (!enter(err) || !unary(err) || !emit({OpCode::Not}, err)) return false; --depth; return true; }
            return primary(err);
        }
        bool primary(ExprError& err) {
            const Tok t = peek();
            if (t.t == T::Num) { ++i; return emit({OpCode::Const, 0, t.v}, err); }
            if (t.t == T::LParen) {
                ++i;
                if (!ternary(err)) return false;
                if (peek().t != T::RParen) return fail(err, "expected ')'");
                ++i;
                return true;
            }
            if (t.t == T::Ident) {
                ++i;
                if (peek().t == T::LParen) return call(t, err);
                const char* const* vn = variableNames();
                for (int k = 0; vn[k]; ++k)
                    if (t.s == vn[k]) return emit({OpCode::Var, k}, err);
                if (t.s == "pi") return emit({OpCode::Const, 0, 3.14159265f}, err);
                err = {t.pos, "unknown name '" + t.s + "' (variables: strand_id, guide_id, root_u, root_v, length, "
                              "normalized_length, region_id, seed, value)"};
                return false;
            }
            if (t.t == T::End) return fail(err, "expression ends early");
            return fail(err, "unexpected '" + t.s + "'");
        }
        bool call(const Tok& name, ExprError& err) {
            struct Fn { const char* n; int minA, maxA; OpCode c; };
            static const Fn fns[] = {
                {"rand", 2, 2, OpCode::Rand}, {"clamp", 3, 3, OpCode::Clamp}, {"lerp", 3, 3, OpCode::Lerp},
                {"min", 2, 2, OpCode::Min}, {"max", 2, 2, OpCode::Max}, {"abs", 1, 1, OpCode::Abs},
                {"sin", 1, 1, OpCode::Sin}, {"cos", 1, 1, OpCode::Cos}, {"pow", 2, 2, OpCode::Pow},
                {"noise", 1, 3, OpCode::Noise}, {"smoothstep", 3, 3, OpCode::Smoothstep},
                {"floor", 1, 1, OpCode::Floor}, {"sqrt", 1, 1, OpCode::Sqrt}};
            const Fn* f = nullptr;
            for (const Fn& c : fns) if (name.s == c.n) { f = &c; break; }
            if (!f) {
                err = {name.pos, "unknown function '" + name.s + "' (functions: rand, clamp, lerp, min, max, abs, sin, "
                                 "cos, pow, noise, smoothstep, floor, sqrt)"};
                return false;
            }
            if (!enter(err)) return false;
            ++i;   // '('
            int argc = 0;
            if (peek().t != T::RParen) {
                for (;;) {
                    if (!ternary(err)) return false;
                    ++argc;
                    if (peek().t == T::Comma) { ++i; continue; }
                    break;
                }
            }
            if (peek().t != T::RParen) return fail(err, std::string("expected ')' to close ") + f->n + "(");
            if (argc < f->minA || argc > f->maxA) {
                char m[96];
                if (f->minA == f->maxA) std::snprintf(m, sizeof m, "%s() takes %d argument%s, got %d", f->n, f->minA, f->minA == 1 ? "" : "s", argc);
                else std::snprintf(m, sizeof m, "%s() takes %d to %d arguments, got %d", f->n, f->minA, f->maxA, argc);
                err = {name.pos, m};
                return false;
            }
            ++i;   // ')'
            Op o{f->c};
            if (f->c == OpCode::Rand) o.arg = out.randSites_++;
            if (f->c == OpCode::Noise) o.arg = argc;
            if (!emit(o, err)) return false;
            --depth;
            return true;
        }
    };

    std::vector<Op> prog_;
    std::string text_;
    int randSites_ = 0;
};

}  // namespace fbh
