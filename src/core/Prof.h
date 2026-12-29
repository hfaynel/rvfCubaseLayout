#pragma once
// Mini profileur par section (mesure des performances, voir rvf_PerfReport) : temps cumulé et
// nombre de passages de chaque section marquée RVF_PROF("nom"). Coût : deux lectures de
// QueryPerformanceCounter par passage. Thread de l'interface seulement.

#include <windows.h>
#include <cstdio>
#include <vector>

namespace rvf::prof {

struct Slot { const char* name; double ms = 0.0; unsigned long long calls = 0; };

inline std::vector<Slot*>& All() { static std::vector<Slot*> v; return v; }

inline Slot& Register(const char* name)
{
    Slot* s = new Slot{ name };   // gardé jusqu'à la fin du processus (une fois par section)
    All().push_back(s);
    return *s;
}

inline double QpcToMs()
{
    static const double k = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1000.0 / (double)f.QuadPart; }();
    return k;
}

struct Scope
{
    Slot& slot;
    LARGE_INTEGER t0;
    explicit Scope(Slot& s) : slot(s) { QueryPerformanceCounter(&t0); }
    ~Scope()
    {
        LARGE_INTEGER t1;
        QueryPerformanceCounter(&t1);
        slot.ms += double(t1.QuadPart - t0.QuadPart) * QpcToMs();
        ++slot.calls;
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

inline void Reset() { for (Slot* s : All()) { s->ms = 0.0; s->calls = 0; } }

inline void Write(FILE* f, double seconds)
{
    std::fprintf(f, "section\tcalls\tms_per_s\tus_per_call\n");
    for (const Slot* s : All())
        if (s->calls)
            std::fprintf(f, "%s\t%llu\t%.3f\t%.2f\n", s->name, s->calls, s->ms / seconds, s->ms * 1000.0 / (double)s->calls);
}

} // namespace rvf::prof

#define RVF_PROF_CAT2(a, b) a##b
#define RVF_PROF_CAT(a, b) RVF_PROF_CAT2(a, b)
#define RVF_PROF(name) \
    static rvf::prof::Slot& RVF_PROF_CAT(rvfProfSlot_, __LINE__) = rvf::prof::Register(name); \
    rvf::prof::Scope RVF_PROF_CAT(rvfProfScope_, __LINE__)(RVF_PROF_CAT(rvfProfSlot_, __LINE__))
