/* Shared close confirmation for the Win32 RSX backends. */
#ifndef PS3RECOMP_RSX_WIN32_CLOSE_H
#define PS3RECOMP_RSX_WIN32_CLOSE_H

#ifdef _WIN32
#include <windows.h>

static inline int rsx_win32_confirm_close(HWND hwnd)
{
    /* MessageBox runs a nested message loop: reject reentrant close requests. */
    static int confirming = 0;
    int result;
    if (confirming) return 0;
    confirming = 1;
    result = MessageBoxA(hwnd,
        "Quit the game?\n\nAny unsaved progress will be lost.",
        "Confirm exit",
        MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2);
    confirming = 0;
    /* Cancel, Escape, closing the dialog, or an API failure keeps the game open. */
    return result == IDOK;
}
#endif

#endif /* PS3RECOMP_RSX_WIN32_CLOSE_H */
