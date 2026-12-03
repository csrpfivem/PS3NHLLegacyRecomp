/* Standalone Win32 close-confirmation test; no game assets or GPU required.
 * From a Visual Studio developer prompt:
 *   cl /nologo /W4 /WX test_win32_close.c /Fe:test_win32_close.exe
 *   test_win32_close.exe
 */
#include <windows.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int dialog_result;
static int dialog_calls;
static int reenter;
static HWND expected_owner;
static int WINAPI mock_message_box(HWND, LPCSTR, LPCSTR, UINT);

#define MessageBoxA mock_message_box
#include "../rsx_win32_close.h"
#undef MessageBoxA

static int WINAPI mock_message_box(HWND owner, LPCSTR text, LPCSTR title, UINT flags)
{
    ++dialog_calls;
    assert(owner == expected_owner);
    assert(strstr(text, "unsaved progress") != NULL);
    assert(strcmp(title, "Confirm exit") == 0);
    assert(flags == (MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2));
    if (reenter) {
        int calls = dialog_calls;
        assert(rsx_win32_confirm_close(owner) == 0);
        assert(dialog_calls == calls);
    }
    return dialog_result;
}

int main(void)
{
    expected_owner = (HWND)(UINT_PTR)1;
    dialog_result = IDCANCEL;
    assert(rsx_win32_confirm_close(expected_owner) == 0);
    dialog_result = 0; /* MessageBox failure must never authorize exit. */
    assert(rsx_win32_confirm_close(expected_owner) == 0);
    dialog_result = IDOK;
    reenter = 1;
    assert(rsx_win32_confirm_close(expected_owner) == 1);
    reenter = 0;
    /* A cancelled dialog must not suppress a later close request. */
    dialog_result = IDCANCEL;
    assert(rsx_win32_confirm_close(expected_owner) == 0);
    dialog_result = IDOK;
    assert(rsx_win32_confirm_close(expected_owner) == 1);
    assert(dialog_calls == 5);
    puts("Win32 close confirmation: all checks passed.");
    return 0;
}
