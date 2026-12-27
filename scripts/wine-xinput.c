/* One read-only XInput slot per Wine prefix. The writer publishes an even
 * generation only after committing the entire 12-byte little-endian gamepad. */
#include <windows.h>
#include <xinput.h>

static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static const volatile LONG *pad;
static volatile LONG enabled = TRUE;

static BOOL CALLBACK connect_pad(INIT_ONCE *init, void *param, void **ctx)
{
    HANDLE file = CreateFileW(L"C:\\windows\\mt-pad.bin", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    HANDLE map = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
    CloseHandle(file);
    if (!map) return FALSE;
    pad = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 20);
    CloseHandle(map);
    return pad != NULL;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    if (reason == DLL_PROCESS_DETACH && !reserved && pad) UnmapViewOfFile((const void *)pad);
    return TRUE;
}

DWORD WINAPI XInputGetState(DWORD index, XINPUT_STATE *state)
{
    if (!state) return ERROR_BAD_ARGUMENTS;
    if (index || !InitOnceExecuteOnce(&once, connect_pad, NULL, NULL)) return ERROR_DEVICE_NOT_CONNECTED;
    for (int attempt = 0; attempt < 16; ++attempt) {
        LONG seq = pad[0];
        MemoryBarrier();
        LONG connected = pad[1];
        XINPUT_GAMEPAD data;
        memcpy(&data, (const void *)(pad + 2), sizeof(data));
        MemoryBarrier();
        if ((seq & 1) || seq != pad[0]) continue;
        if (!connected) return ERROR_DEVICE_NOT_CONNECTED;
        state->dwPacketNumber = (DWORD)seq / 2;
        if (enabled) state->Gamepad = data;
        else ZeroMemory(&state->Gamepad, sizeof(data));
        return ERROR_SUCCESS;
    }
    return ERROR_RETRY;
}

DWORD WINAPI XInputGetStateEx(DWORD i, XINPUT_STATE *s) { return XInputGetState(i, s); }
void WINAPI XInputEnable(BOOL enable) { InterlockedExchange(&enabled, enable); }
DWORD WINAPI XInputGetCapabilities(DWORD i, DWORD flags, XINPUT_CAPABILITIES *caps)
{
    XINPUT_STATE s;
    DWORD result = XInputGetState(i, &s);
    if (result) return result;
    if (!caps) return ERROR_BAD_ARGUMENTS;
    ZeroMemory(caps, sizeof(*caps));
    caps->Type = XINPUT_DEVTYPE_GAMEPAD;
    caps->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
    caps->Gamepad.wButtons = 0xf3ff;
    caps->Gamepad.bLeftTrigger = caps->Gamepad.bRightTrigger = 255;
    caps->Gamepad.sThumbLX = caps->Gamepad.sThumbLY = 32767;
    caps->Gamepad.sThumbRX = caps->Gamepad.sThumbRY = 32767;
    return ERROR_SUCCESS;
}
DWORD WINAPI XInputSetState(DWORD i, XINPUT_VIBRATION *v)
{
    XINPUT_STATE s;
    DWORD result = XInputGetState(i, &s);
    return result ? result : ERROR_NOT_SUPPORTED;
}
DWORD WINAPI XInputGetBatteryInformation(DWORD i, BYTE type, XINPUT_BATTERY_INFORMATION *out)
{
    XINPUT_STATE s;
    DWORD result = XInputGetState(i, &s);
    if (result) return result;
    if (!out) return ERROR_BAD_ARGUMENTS;
    out->BatteryType = BATTERY_TYPE_UNKNOWN;
    out->BatteryLevel = BATTERY_LEVEL_EMPTY;
    return ERROR_SUCCESS;
}
DWORD WINAPI XInputGetKeystroke(DWORD i, DWORD flags, XINPUT_KEYSTROKE *out) { return ERROR_EMPTY; }
DWORD WINAPI XInputGetDSoundAudioDeviceGuids(DWORD i, GUID *a, GUID *b) { return ERROR_NOT_SUPPORTED; }
DWORD WINAPI XInputGetAudioDeviceIds(DWORD i, WCHAR *a, UINT *na, WCHAR *b, UINT *nb) { return ERROR_NOT_SUPPORTED; }
