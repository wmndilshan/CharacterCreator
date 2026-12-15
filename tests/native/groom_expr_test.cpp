// Groom expression language: grammar, functions, context variables, determinism, errors and limits.
#include "fbhair/GroomExpr.hpp"

#include <cmath>
#include <cstdio>
#include <set>
#include <string>

static int gFails = 0;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::printf("FAIL %s:%d  %s  ", __FILE__, __LINE__, #cond);    \
            std::printf(__VA_ARGS__);                                      \
            std::printf("\n");                                             \
            ++gFails;                                                      \
        }                                                                  \
    } while (0)

using fbh::Expr;
using fbh::ExprContext;
using fbh::ExprError;

static float ev(const std::string& t, const ExprContext& c = {}, uint32_t key = 7u) {
    Expr e;
    ExprError err;
    if (!e.compile(t, err)) { std::printf("FAIL compile '%s': %s at %d\n", t.c_str(), err.message.c_str(), err.pos); ++gFails; return std::nanf(""); }
    float v = std::nanf("");
    if (!e.eval(c, key, v)) { std::printf("FAIL eval '%s' non-finite\n", t.c_str()); ++gFails; }
    return v;
}
static bool near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }
static ExprError compileErr(const std::string& t) {
    Expr e;
    ExprError err;
    if (e.compile(t, err)) err = {-1, "compiled"};
    CHECK(e.empty(), "a failed compile leaves the expression empty: '%s'", t.c_str());
    return err;
}

int main() {
    // ---- arithmetic, precedence, unary, comparison, logic, choice
    CHECK(near(ev("1 + 2 * 3"), 7.0f), "precedence");
    CHECK(near(ev("(1 + 2) * 3"), 9.0f), "parentheses");
    CHECK(near(ev("-2 * -3"), 6.0f), "unary minus");
    CHECK(near(ev("10 / 4 - 1"), 1.5f), "division");
    CHECK(near(ev("2 < 3"), 1.0f) && near(ev("3 <= 2"), 0.0f) && near(ev("2 == 2"), 1.0f) && near(ev("2 != 2"), 0.0f), "comparison");
    CHECK(near(ev("1 && 0"), 0.0f) && near(ev("1 || 0"), 1.0f) && near(ev("!0"), 1.0f), "logic");
    CHECK(near(ev("1 ? 5 : 6"), 5.0f) && near(ev("0 ? 5 : 6"), 6.0f), "choice");
    CHECK(near(ev("0 ? 1 : 1 ? 2 : 3"), 2.0f), "nested choice (right-associative)");
    CHECK(near(ev(".5 + 1e-1"), 0.6f), "number forms");
    CHECK(near(ev("pi"), 3.14159265f), "pi");

    // ---- functions
    CHECK(near(ev("clamp(5, 0, 1)"), 1.0f) && near(ev("clamp(-5, 0, 1)"), 0.0f) && near(ev("clamp(0.3, 0, 1)"), 0.3f), "clamp");
    CHECK(near(ev("lerp(2, 4, 0.25)"), 2.5f), "lerp");
    CHECK(near(ev("min(3, 2)"), 2.0f) && near(ev("max(3, 2)"), 3.0f), "min/max");
    CHECK(near(ev("abs(-3)"), 3.0f), "abs");
    CHECK(near(ev("sin(0)"), 0.0f) && near(ev("cos(0)"), 1.0f), "sin/cos");
    CHECK(near(ev("pow(2, 10)"), 1024.0f), "pow");
    CHECK(near(ev("smoothstep(0, 1, 0.5)"), 0.5f) && near(ev("smoothstep(0, 1, -1)"), 0.0f) && near(ev("smoothstep(0, 1, 2)"), 1.0f), "smoothstep");
    CHECK(near(ev("smoothstep(0, 1, 0.25)"), 0.15625f), "smoothstep curve");
    CHECK(near(ev("floor(2.7)"), 2.0f) && near(ev("sqrt(9)"), 3.0f), "floor/sqrt");

    // ---- context variables
    ExprContext c;
    c.strandId = 12; c.guideId = 3; c.rootU = 0.25f; c.rootV = 0.75f; c.length = 30.0f; c.normalizedLength = 0.6f;
    c.regionId = 2; c.seed = 9; c.value = 0.4f;
    CHECK(near(ev("strand_id", c), 12.0f) && near(ev("guide_id", c), 3.0f), "ids");
    CHECK(near(ev("root_u + root_v", c), 1.0f), "root uv");
    CHECK(near(ev("length", c), 30.0f) && near(ev("normalized_length", c), 0.6f), "lengths");
    CHECK(near(ev("region_id", c), 2.0f) && near(ev("seed", c), 9.0f) && near(ev("value", c), 0.4f), "region, seed, value");
    CHECK(near(ev("region_id == 2 ? value * 2 : value", c), 0.8f), "region switch");

    // ---- rand: range, determinism, independence of strands / keys / seeds / call sites
    {
        Expr e;
        ExprError err;
        CHECK(e.compile("rand(0.2, 0.6)", err), "rand compiles");
        glm::vec2 r;
        CHECK(e.isPlainRand(r) && near(r.x, 0.2f) && near(r.y, 0.6f), "plain rand range");
        float lo = 1e9f, hi = -1e9f, sum = 0.0f;
        std::set<float> distinct;
        for (int i = 0; i < 4000; ++i) {
            ExprContext k;
            k.strandId = float(i);
            float v = 0.0f;
            CHECK(e.eval(k, 11u, v), "rand eval");
            lo = std::min(lo, v); hi = std::max(hi, v); sum += v;
            distinct.insert(v);
        }
        CHECK(lo >= 0.2f && hi <= 0.6f, "rand in range [%f, %f]", lo, hi);
        CHECK(lo < 0.21f && hi > 0.59f, "rand covers the range [%f, %f]", lo, hi);
        CHECK(std::fabs(sum / 4000.0f - 0.4f) < 0.01f, "rand mean %f", sum / 4000.0f);
        CHECK(distinct.size() > 3900, "rand varies per strand (%zu distinct)", distinct.size());
        ExprContext a;
        a.strandId = 5;
        float v1 = 0, v2 = 0, v3 = 0, v4 = 0;
        e.eval(a, 11u, v1); e.eval(a, 11u, v2);
        CHECK(v1 == v2, "rand is deterministic");
        e.eval(a, 12u, v3);
        CHECK(v1 != v3, "different attribute keys draw independently");
        a.seed = 1; e.eval(a, 11u, v4);
        CHECK(v1 != v4, "the seed changes the draw");
        Expr two;
        CHECK(two.compile("rand(0, 1) - rand(0, 1)", err), "two rand sites");
        float d = 0.0f;
        two.eval(a, 11u, d);
        CHECK(d != 0.0f, "two rand() calls in one expression are independent");
        CHECK(e.varies(), "rand varies");
    }

    // ---- noise: range, smoothness, determinism
    {
        Expr e;
        ExprError err;
        CHECK(e.compile("noise(root_u * 8, root_v * 8)", err), "noise compiles");
        float lo = 1e9f, hi = -1e9f, maxStep = 0.0f, prev = 0.0f;
        for (int i = 0; i <= 2000; ++i) {
            ExprContext k;
            k.rootU = float(i) / 2000.0f; k.rootV = 0.3f;
            float v = 0.0f;
            CHECK(e.eval(k, 3u, v), "noise eval");
            lo = std::min(lo, v); hi = std::max(hi, v);
            if (i) maxStep = std::max(maxStep, std::fabs(v - prev));
            prev = v;
        }
        CHECK(lo >= 0.0f && hi <= 1.0f && hi - lo > 0.3f, "noise in [0,1] and varies [%f, %f]", lo, hi);
        CHECK(maxStep < 0.05f, "noise is smooth (max step %f over 1/250 lattice cell)", maxStep);
        CHECK(near(ev("noise(1.5)"), ev("noise(1.5)")), "noise deterministic");
        CHECK(near(ev("noise(1.5, 0, 0)"), ev("noise(1.5)")), "noise arity defaults");
    }

    // ---- constant expressions
    {
        Expr e;
        ExprError err;
        e.compile("clamp(2 * 0.3, 0, 1)", err);
        CHECK(!e.varies(), "constant expression does not vary");
        e.compile("value * 1.1", err);
        CHECK(e.varies(), "a variable makes it vary");
    }

    // ---- errors: rejected with a position, never replaced
    {
        ExprError e;
        e = compileErr("");
        CHECK(!e.ok() && e.message.find("empty") != std::string::npos, "empty: %s", e.message.c_str());
        e = compileErr("1 +");
        CHECK(!e.ok() && e.pos == 3, "ends early: %s @%d", e.message.c_str(), e.pos);
        e = compileErr("rand(1)");
        CHECK(!e.ok() && e.message.find("rand() takes 2") != std::string::npos, "arity: %s", e.message.c_str());
        e = compileErr("noise()");
        CHECK(!e.ok() && e.message.find("1 to 3") != std::string::npos, "noise arity: %s", e.message.c_str());
        e = compileErr("foo(1)");
        CHECK(!e.ok() && e.message.find("unknown function 'foo'") != std::string::npos && e.pos == 0, "unknown function: %s", e.message.c_str());
        e = compileErr("strand + 1");
        CHECK(!e.ok() && e.message.find("unknown name 'strand'") != std::string::npos, "unknown name: %s", e.message.c_str());
        e = compileErr("system(\"rm\")");
        CHECK(!e.ok(), "no host calls: %s", e.message.c_str());
        e = compileErr("value = 3");
        CHECK(!e.ok() && e.pos == 6, "no assignment: %s @%d", e.message.c_str(), e.pos);
        e = compileErr("(1 + 2");
        CHECK(!e.ok() && e.message.find("')'") != std::string::npos, "unbalanced: %s", e.message.c_str());
        e = compileErr("1 ? 2");
        CHECK(!e.ok() && e.message.find("':'") != std::string::npos, "incomplete choice: %s", e.message.c_str());
        e = compileErr("2x");
        CHECK(!e.ok(), "number glued to a name: %s", e.message.c_str());
        e = compileErr("1 $ 2");
        CHECK(!e.ok() && e.pos == 2, "bad character: %s", e.message.c_str());
        e = compileErr("1e999");
        CHECK(!e.ok(), "overflowing literal: %s", e.message.c_str());
    }

    // ---- limits
    {
        CHECK(!compileErr(std::string(600, '1')).ok(), "text length limit");
        std::string deep;
        for (int i = 0; i < 40; ++i) deep += "(";
        deep += "1";
        for (int i = 0; i < 40; ++i) deep += ")";
        ExprError e = compileErr(deep);
        CHECK(!e.ok() && e.message.find("nests") != std::string::npos, "nesting limit: %s", e.message.c_str());
        std::string many = "1";
        for (int i = 0; i < 200; ++i) many += "+1";
        e = compileErr(many);
        CHECK(!e.ok(), "token / program limit: %s", e.message.c_str());
        std::string ok = "1";
        for (int i = 0; i < 60; ++i) ok += "+1";
        CHECK(near(ev(ok), 61.0f), "long but within limits");
    }

    // ---- non-finite results are reported, not replaced
    {
        Expr e;
        ExprError err;
        float v = 42.0f;
        e.compile("1 / (value - value)", err);
        CHECK(!e.eval(ExprContext{}, 1u, v) && v == 42.0f, "division by zero reports failure and leaves the output");
        e.compile("sqrt(-1)", err);
        CHECK(!e.eval(ExprContext{}, 1u, v), "sqrt of a negative reports failure");
    }

    // ---- throughput sanity: a typical expression over 200k strands
    {
        Expr e;
        ExprError err;
        e.compile("lerp(0.4, 0.9, smoothstep(0.2, 0.8, root_v)) * rand(0.85, 1.15) + 0.05 * noise(root_u * 8, root_v * 8)", err);
        double acc = 0.0;
        for (int i = 0; i < 200000; ++i) {
            ExprContext k;
            k.strandId = float(i); k.rootU = float(i % 997) / 997.0f; k.rootV = float(i % 991) / 991.0f;
            float v = 0.0f;
            e.eval(k, 5u, v);
            acc += v;
        }
        CHECK(acc > 0.0, "evaluated");
    }

    if (gFails) { std::printf("groom_expr: %d failure(s)\n", gFails); return 1; }
    std::printf("groom_expr: all checks passed\n");
    return 0;
}
