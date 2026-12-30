/* Is a window's screen showing HDR? Asked of Windows, for the launcher's help and the game (hdr_output.cpp). */
#ifndef RR_HDR_SCREEN_H
#define RR_HDR_SCREEN_H
enum { RR_HDR_NONE = 0, RR_HDR_OFF = 1, RR_HDR_ON = 2, RR_HDR_FAILED = 3, RR_HDR_TIGHT = 4 };   /* no HDR screen, off in Windows, on, the graphics card can't, on but ordinary white is as bright as the screen goes */
typedef struct RrHdrScreen { int state; float white; } RrHdrScreen;   /* white: how bright Windows shows ordinary white, in nits */
#ifdef _WIN32
#include <windows.h>
#include <string.h>
#include <wchar.h>
/* DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 (Windows 11 24H2): tells an HDR screen from a wide-colour one. */
typedef struct RrColorInfo2 { DISPLAYCONFIG_DEVICE_INFO_HEADER header; UINT32 value, encoding, bits, mode; } RrColorInfo2;
static inline RrHdrScreen rr_hdr_screen_of(HWND window) {
    RrHdrScreen out = { RR_HDR_NONE, 80.0f };
    MONITORINFOEXW where; DISPLAYCONFIG_PATH_INFO paths[16]; DISPLAYCONFIG_MODE_INFO modes[48]; UINT32 np = 16, nm = 48;
    memset(&where, 0, sizeof where); where.cbSize = sizeof where;
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), (MONITORINFO *)&where)) return out;
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths, &nm, modes, NULL) != ERROR_SUCCESS) return out;
    for (UINT32 i = 0; i < np; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME name; RrColorInfo2 two; DISPLAYCONFIG_SDR_WHITE_LEVEL level; int state;
        memset(&name, 0, sizeof name); name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME; name.header.size = sizeof name;
        name.header.adapterId = paths[i].sourceInfo.adapterId; name.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS || wcscmp(name.viewGdiDeviceName, where.szDevice)) continue;
        memset(&two, 0, sizeof two); two.header.type = (DISPLAYCONFIG_DEVICE_INFO_TYPE)15; two.header.size = sizeof two;
        two.header.adapterId = paths[i].targetInfo.adapterId; two.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&two.header) == ERROR_SUCCESS) state = two.mode == 2 ? RR_HDR_ON : (two.value & 16u) && !(two.value & 8u) ? RR_HDR_OFF : RR_HDR_NONE;
        else {
            DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO one; memset(&one, 0, sizeof one);
            one.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO; one.header.size = sizeof one; one.header.adapterId = paths[i].targetInfo.adapterId; one.header.id = paths[i].targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&one.header) != ERROR_SUCCESS) continue;
            state = one.advancedColorEnabled && !one.wideColorEnforced ? RR_HDR_ON : one.advancedColorSupported && !one.advancedColorForceDisabled ? RR_HDR_OFF : RR_HDR_NONE;   /* wideColorEnforced: automatic colour management, not HDR */
        }
        if (state > out.state) out.state = state;
        if (state != RR_HDR_ON) continue;
        memset(&level, 0, sizeof level); level.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL; level.header.size = sizeof level;
        level.header.adapterId = paths[i].targetInfo.adapterId; level.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&level.header) == ERROR_SUCCESS && level.SDRWhiteLevel) out.white = (float)level.SDRWhiteLevel * 80.0f / 1000.0f;
    }
    return out;
}
#endif
#endif
