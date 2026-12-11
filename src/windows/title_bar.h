#pragma once

#include <windows.h>

#define KAPSEL_TITLE_BG RGB(15, 15, 15)
#define KAPSEL_SHOW_LAUNCHER (WM_APP + 2)
#define KAPSEL_GUEST_COMMAND (WM_APP + 3)
#define KAPSEL_ACTIVATE_SESSION (WM_APP + 5)

enum KapselCommand {
    KAPSEL_OPEN = 0x100,
    KAPSEL_SETTINGS = 0x110,
    KAPSEL_LOGS = 0x120,
    KAPSEL_SHUTDOWN = 0x130,
    KAPSEL_FONT_IN = 0x140,
    KAPSEL_FONT_OUT = 0x150,
    KAPSEL_FONT_RESET = 0x160,
    KAPSEL_SESSION_MENU = 0x170,
};

#ifdef __cplusplus
extern "C" {
#endif

BOOL kapsel_install_title_bar(HWND window, BOOL label);
void kapsel_show_session_menu(HWND window);

#ifdef __cplusplus
}
#endif
