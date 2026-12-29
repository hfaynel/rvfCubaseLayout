#include "core/Settings.h"
#include "core/ReaperApi.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace rvf::settings {

namespace { float g_uiScale = -1.f; }

float UiScale()
{
    if (g_uiScale < 0.f)
    {
        const char* v = GetExtState("rvfStudio", "ui_scale");
        g_uiScale = (v && *v) ? std::clamp((float)std::atof(v), 0.75f, 2.f) : 1.f;
    }
    return g_uiScale;
}

void SetUiScale(float scale)
{
    g_uiScale = std::clamp(scale, 0.75f, 2.f);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%.2f", g_uiScale);
    SetExtState("rvfStudio", "ui_scale", buf, true);
}

namespace { float g_mixScale = -1.f; }

float MixScale()
{
    if (g_mixScale < 0.f)
    {
        const char* v = GetExtState("rvfStudio", "mix_scale");
        g_mixScale = (v && *v) ? std::clamp((float)std::atof(v), 0.5f, 1.5f) : 0.75f;
    }
    return g_mixScale;
}

void SetMixScale(float scale)
{
    g_mixScale = std::clamp(scale, 0.5f, 1.5f);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%.2f", g_mixScale);
    SetExtState("rvfStudio", "mix_scale", buf, true);
}

namespace { int g_meterFollow = -1; }

bool MeterFollowsChannels()
{
    if (g_meterFollow < 0)
    {
        const char* v = GetExtState("rvfStudio", "meter_follow");
        g_meterFollow = (v && *v) ? (v[0] == '1' ? 1 : 0) : 1;
    }
    return g_meterFollow == 1;
}

void SetMeterFollowsChannels(bool on)
{
    g_meterFollow = on ? 1 : 0;
    SetExtState("rvfStudio", "meter_follow", on ? "1" : "0", true);
}

namespace { int g_waveOutline = -1; }

bool DoubleClickEdits()
{
    const char* v = GetExtState("rvfStudio", "dblclick_edits");
    return !(v && v[0] == '0');
}

void SetDoubleClickEdits(bool on) { SetExtState("rvfStudio", "dblclick_edits", on ? "1" : "0", true); }

bool WaveformOutline()
{
    if (g_waveOutline < 0)
    {
        const char* v = GetExtState("rvfStudio", "wave_style");   // ancienne clé : wave_outline (pleines par défaut)
        g_waveOutline = (v && v[0] == '0') ? 0 : 1;
    }
    return g_waveOutline == 1;
}

void SetWaveformOutline(bool on)
{
    g_waveOutline = on ? 1 : 0;
    SetExtState("rvfStudio", "wave_style", on ? "1" : "0", true);
}

} // namespace rvf::settings
