#define REAPERAPI_IMPLEMENT
#include "core/ReaperApi.h"
#include <cstdarg>
#include <cstdio>

namespace rvf {

BOOL (*CoolSB_GetScrollInfoFn)(HWND, int, LPSCROLLINFO) = nullptr;
int  (*CoolSB_SetScrollPosFn)(HWND, int, int, BOOL) = nullptr;

bool LoadReaperApi(reaper_plugin_info_t* rec)
{
    CoolSB_GetScrollInfoFn = (BOOL (*)(HWND, int, LPSCROLLINFO))rec->GetFunc("CoolSB_GetScrollInfo");
    CoolSB_SetScrollPosFn = (int (*)(HWND, int, int, BOOL))rec->GetFunc("CoolSB_SetScrollPos");
    // REAPERAPI_LoadAPI renvoie le nombre de fonctions introuvables (0 = OK).
    return REAPERAPI_LoadAPI(rec->GetFunc) == 0;
}

void Log(const char* fmt, ...)
{
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    ShowConsoleMsg(buf);
}

} // namespace rvf
