#include "core/Host.h"

namespace rvf::host {

namespace {
Config g_cfg;
}

void Set(const Config& c) { g_cfg = c; }
const Config& Get() { return g_cfg; }
float UiScale() { return g_cfg.uiScale ? g_cfg.uiScale() : 1.f; }
uint64_t Generation() { return g_cfg.generation ? g_cfg.generation() : 0; }

} // namespace rvf::host
