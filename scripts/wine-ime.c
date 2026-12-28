/* Input is a private UTF-16LE pipe. Never put committed text on the command
 * line, in a log, or on the Android or Wine clipboard. */
#include <windows.h>

int main(int argc, char **argv)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    WCHAR unit;
    DWORD n;
    INPUT keys[2] = {0};
    /* SendInput is confined to the caller's desktop. Join the Office desktop
     * before creating any windows, without switching the foreground desktop. */
    if (argc == 2) {
        HDESK desktop = OpenDesktopA(argv[1], 0, FALSE, DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS);
        if (!desktop || !SetThreadDesktop(desktop)) return 1;
    }
    keys[0].type = keys[1].type = INPUT_KEYBOARD;
    while (ReadFile(in, &unit, sizeof(unit), &n, NULL) && n) {
        if (n == 1 && (!ReadFile(in, (BYTE *)&unit + 1, 1, &n, NULL) || !n)) break;
        WORD vk = unit == '\n' ? VK_RETURN : unit == '\b' ? VK_BACK : unit == '\t' ? VK_TAB : 0;
        keys[0].ki.wVk = vk;
        keys[0].ki.wScan = vk ? 0 : unit;
        keys[0].ki.dwFlags = vk ? 0 : KEYEVENTF_UNICODE;
        keys[1].ki = keys[0].ki;
        keys[1].ki.dwFlags |= KEYEVENTF_KEYUP;
        if (SendInput(2, keys, sizeof(INPUT)) != 2) return 1;
    }
    return 0;
}
