#pragma once
// P11: GPU timestamp profiler (FBH_PASS_TIMERS=1). mark("name") closes the segment that ends there; the bench's
// GPU-timing pass calls frameBegin()/frameEnd() and reports the per-segment mean. Off by default: no queries issued.
#include <GL/glew.h>

#include <map>
#include <string>
#include <vector>

namespace fbprof {

struct State {
    bool on = false;
    std::vector<GLuint> q;
    std::vector<std::string> names;
    size_t n = 0;
    std::map<std::string, double> sumMs;
    int frames = 0;
};
inline State& st() { static State s; return s; }

inline void mark(const char* name) {
    State& s = st();
    if (!s.on) return;
    if (s.n >= s.q.size()) { GLuint id = 0; glGenQueries(1, &id); s.q.push_back(id); s.names.emplace_back(); }
    s.names[s.n] = name;
    glQueryCounter(s.q[s.n], GL_TIMESTAMP);
    s.n++;
}
inline void frameBegin() { State& s = st(); if (!s.on) return; s.n = 0; mark("begin"); }
inline void frameEnd() {
    State& s = st();
    if (!s.on || s.n < 2) return;
    mark("end");
    glFinish();
    GLuint64 prev = 0;
    for (size_t i = 0; i < s.n; ++i) {
        GLuint64 t = 0;
        glGetQueryObjectui64v(s.q[i], GL_QUERY_RESULT, &t);
        if (i > 0 && t >= prev) s.sumMs[s.names[i]] += double(t - prev) * 1e-6;
        prev = t;
    }
    s.frames++;
}
inline void reset() { State& s = st(); s.sumMs.clear(); s.frames = 0; }

} // namespace fbprof
