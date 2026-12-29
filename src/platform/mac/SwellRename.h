#pragma once
// macOS : renomme les fonctions de SWELL en coordonnées écran (y vers le haut) avant d'inclure swell.h.
// WinCompat.h fournit sous les noms Win32 des versions en y vers le bas, qui appellent celles-ci.
// Aussi inclus (-include) pour swell-modstub.mm : ses pointeurs prennent les mêmes noms, et il les
// cherche dans REAPER sous le nom d'origine (#func ne développe pas la macro).
#define GetCursorPos    rvf_swell_GetCursorPos
#define ClientToScreen  rvf_swell_ClientToScreen
#define ScreenToClient  rvf_swell_ScreenToClient
#define GetWindowRect   rvf_swell_GetWindowRect
#define WindowFromPoint rvf_swell_WindowFromPoint
#define TrackPopupMenu  rvf_swell_TrackPopupMenu
#define SetWindowPos    rvf_swell_SetWindowPos
#define GetMonitorInfo  rvf_swell_GetMonitorInfo
