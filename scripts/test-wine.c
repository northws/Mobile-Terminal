/* Only run inside a disposable test prefix. No user data or external assets. */
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <xinput.h>
#include <stdio.h>
#include <GL/gl.h>

static int zink_readback(void)
{
    WNDCLASSA wc = { .style=CS_OWNDC, .lpfnWndProc=DefWindowProcA,
        .hInstance=GetModuleHandleA(NULL), .lpszClassName="WineGLProbe" };
    if (!RegisterClassA(&wc)) return 80;
    HWND window = CreateWindowA(wc.lpszClassName, "Wine OpenGL", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                0, 0, 384, 256, NULL, NULL, wc.hInstance, NULL);
    if (!window) return 81;
    for (int i = 0; i < 12; ++i) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        Sleep(40);
    }
    HDC dc = GetDC(window);
    PIXELFORMATDESCRIPTOR format = { .nSize=sizeof(format), .nVersion=1,
        .dwFlags=PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, .iPixelType=PFD_TYPE_RGBA, .cColorBits=24 };
    int id = ChoosePixelFormat(dc, &format);
    if (!id || !SetPixelFormat(dc, id, &format)) return 82;
    HGLRC context = wglCreateContext(dc);
    if (!context || !wglMakeCurrent(dc, context)) return 83;
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    if (!renderer || !strstr(renderer, "zink") || !strstr(renderer, "Adreno")) return 84;
    unsigned char rgba[4] = {0};
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glFinish();
    glReadPixels(4, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(context);
    ReleaseDC(window, dc);
    DestroyWindow(window);
    return rgba[1] == 255 && !rgba[0] && !rgba[2] ? 0 : 85;
}

static int gpu11(void)
{
    ID3D11Device *dev = NULL;
    ID3D11DeviceContext *ctx = NULL;
    ID3D11Texture2D *target = NULL, *cpu = NULL;
    ID3D11RenderTargetView *view = NULL;
    D3D11_MAPPED_SUBRESOURCE pixels;
    D3D11_TEXTURE2D_DESC desc = { .Width=64, .Height=64, .MipLevels=1, .ArraySize=1,
        .Format=DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc.Count=1, .BindFlags=D3D11_BIND_RENDER_TARGET };
    float color[] = { 0, 1, 0, 1 };
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &dev, NULL, &ctx);
    printf("device11=%lx\n", hr);
    if (FAILED(hr)) return 11;
    IDXGIDevice *dxgi = NULL;
    IDXGIAdapter *adapter = NULL;
    DXGI_ADAPTER_DESC info;
    char config[512], hud[32];
    if (FAILED(ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice, (void **)&dxgi)) ||
        FAILED(IDXGIDevice_GetAdapter(dxgi, &adapter)) || FAILED(IDXGIAdapter_GetDesc(adapter, &info))) return 17;
    IDXGIAdapter_Release(adapter);
    IDXGIDevice_Release(dxgi);
    if (info.DedicatedVideoMemory != 512u * 1024 * 1024) return 18;
    DWORD len = GetEnvironmentVariableA("DXVK_CONFIG", config, sizeof(config));
    if (!len || len >= sizeof(config) || !strstr(config, "dxgi.maxFrameRate = 60") ||
        GetEnvironmentVariableA("DXVK_HUD", hud, sizeof(hud)) != 3 || strcmp(hud, "fps")) return 19;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &desc, NULL, &target))) return 12;
    if (FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)target, NULL, &view))) return 13;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &desc, NULL, &cpu))) return 14;
    /* Alternate clears to catch intermittent stale staging reads on Adreno 840. */
    for (int j = 0; j < 2048; ++j) {
        color[1] = j % 2 == 0;
        color[2] = j % 2;
        ID3D11DeviceContext_ClearRenderTargetView(ctx, view, color);
        ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)cpu, (ID3D11Resource *)target);
        if (FAILED(ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)cpu, 0, D3D11_MAP_READ, 0, &pixels))) return 15;
        DWORD result = ((DWORD *)pixels.pData)[28];
        ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)cpu, 0);
        if (result != (j % 2 ? 0xffff0000 : 0xff00ff00)) return 16;
    }
    return 0;
}
static int present(void)
{
    WNDCLASSW wc = { .lpfnWndProc = DefWindowProcW, .hInstance = GetModuleHandleW(NULL),
                     .lpszClassName = L"WineGpuProbe" };
    if (!RegisterClassW(&wc)) return 49;
    HWND window = CreateWindowW(wc.lpszClassName, L"Wine GPU", WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, NULL, NULL, wc.hInstance, NULL);
    if (!window) { printf("window error=%lu\n", GetLastError()); return 50; }
    ShowWindow(window, SW_SHOWNORMAL);
    UpdateWindow(window);
    DXGI_SWAP_CHAIN_DESC desc = { .BufferCount=2, .BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM,
        .BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT, .OutputWindow=window,
        .SampleDesc.Count=1, .Windowed=TRUE, .SwapEffect=DXGI_SWAP_EFFECT_DISCARD };
    IDXGISwapChain *swap = NULL;
    ID3D11Device *dev = NULL;
    ID3D11DeviceContext *ctx = NULL;
    ID3D11Texture2D *target = NULL;
    ID3D11RenderTargetView *view = NULL;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0,
        D3D11_SDK_VERSION, &desc, &swap, &dev, NULL, &ctx);
    printf("swapchain=%lx\n", hr);
    if (FAILED(hr)) return 51;
    if (FAILED(IDXGISwapChain_GetBuffer(swap, 0, &IID_ID3D11Texture2D, (void **)&target))) return 52;
    if (FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)target, NULL, &view))) return 53;
    for (int i = 0; i < 50; ++i) {
        MSG msg;
        for (int n = 0; n < 64 && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE); ++n) DispatchMessageW(&msg);
        float color[] = { 0, i < 25, i >= 25, 1 };
        ID3D11DeviceContext_ClearRenderTargetView(ctx, view, color);
        hr = IDXGISwapChain_Present(swap, 1, 0);
        if (FAILED(hr)) { printf("present=%lx\n", hr); return 54; }
        if (!(i % 5)) { printf("frame=%d\n", i); fflush(stdout); }
        Sleep(70);
    }
    printf("frames complete\n"); fflush(stdout);
    ID3D11RenderTargetView_Release(view);
    ID3D11Texture2D_Release(target);
    IDXGISwapChain_Release(swap);
    ID3D11DeviceContext_Release(ctx);
    ID3D11Device_Release(dev);
    DestroyWindow(window);
    printf("closed\n"); fflush(stdout);
    return 0;
}
static int gpu12(void)
{
    ID3D12Device *dev = NULL;
    HRESULT hr = D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dev);
    printf("device12=%lx\n", hr);
    if (FAILED(hr)) return 21;
    ID3D12CommandQueue *queue = NULL;
    D3D12_COMMAND_QUEUE_DESC desc = { .Type=D3D12_COMMAND_LIST_TYPE_DIRECT };
    if (FAILED(ID3D12Device_CreateCommandQueue(dev, &desc, &IID_ID3D12CommandQueue, (void **)&queue))) return 22;
    ID3D12Fence *fence = NULL;
    if (FAILED(ID3D12Device_CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence))) return 23;
    if (FAILED(ID3D12CommandQueue_Signal(queue, fence, 42))) return 24;
    for (int i = 0; i < 500 && ID3D12Fence_GetCompletedValue(fence) != 42; ++i) Sleep(10);
    return ID3D12Fence_GetCompletedValue(fence) == 42 ? 0 : 25;
}
static int audio(void)
{
    WAVEFORMATEX format = {WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
    HWAVEOUT handle;
    static char silence[48000];
    WAVEHDR header = { .lpData=silence, .dwBufferLength=sizeof(silence) };
    MMRESULT err = waveOutOpen(&handle, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL);
    printf("waveOpen=%u devices=%u\n", err, waveOutGetNumDevs());
    if (err) return 31;
    if (waveOutPrepareHeader(handle, &header, sizeof(header))) return 32;
    if (waveOutWrite(handle, &header, sizeof(header))) return 33;
    for (int i = 0; i < 500 && !(header.dwFlags & WHDR_DONE); i++) Sleep(10);
    waveOutUnprepareHeader(handle, &header, sizeof(header));
    waveOutClose(handle);
    return (header.dwFlags & WHDR_DONE) ? 0 : 34;
}
static LRESULT CALLBACK resize_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
        printf("wheel %c %d\n", msg == WM_MOUSEWHEEL ? 'v' : 'h', (int)GET_WHEEL_DELTA_WPARAM(wparam));
        fflush(stdout);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN) {
        RECT client;
        GetClientRect(hwnd, &client);
        printf("click %d\n", LOWORD(lparam) >= client.right * 3 / 4 && HIWORD(lparam) >= client.bottom * 3 / 4);
        fflush(stdout);
        return 0;
    }
    if (msg == WM_SIZE) {
        RECT rect, client;
        GetWindowRect(hwnd, &rect);
        GetClientRect(hwnd, &client);
        printf("size %ld %ld %ld %ld\n", rect.right - rect.left, rect.bottom - rect.top, client.right, client.bottom);
        printf("screen %d %d max %d %d\n", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
            GetSystemMetrics(SM_CXMAXTRACK), GetSystemMetrics(SM_CYMAXTRACK));
        fflush(stdout);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rect;
        GetClientRect(hwnd, &rect);
        FillRect(dc, &rect, (HBRUSH)GetStockObject(WHITE_BRUSH));
        rect.left = rect.right * 3 / 4;
        rect.top = rect.bottom * 3 / 4;
        FillRect(dc, &rect, (HBRUSH)GetStockObject(BLACK_BRUSH));
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static int resize_window(void)
{
    WNDCLASSW wc = { .lpfnWndProc=resize_proc, .hInstance=GetModuleHandleW(NULL), .lpszClassName=L"WineResize" };
    if (!RegisterClassW(&wc)) return 70;
    HWND window = CreateWindowW(wc.lpszClassName, L"Resize test", WS_OVERLAPPEDWINDOW,
                                 0, 0, 420, 300, NULL, NULL, wc.hInstance, NULL);
    if (!window) return 71;
    ShowWindow(window, SW_SHOWNORMAL);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) DispatchMessageW(&msg);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 1;
    if (!strcmp(argv[1], "audio")) return audio();
    if (!strcmp(argv[1], "present")) return present();
    if (!strcmp(argv[1], "gl")) return zink_readback();
    if (!strcmp(argv[1], "gpu11")) return gpu11();
    if (!strcmp(argv[1], "gpu12")) return gpu12();
    if (!strcmp(argv[1], "resize")) return resize_window();
    XINPUT_STATE state = {0};
    DWORD result = XInputGetState(0, &state);
    printf("pad=%lu mask=%x\n", result, state.Gamepad.wButtons);
    return result || state.Gamepad.wButtons != XINPUT_GAMEPAD_A || state.Gamepad.sThumbLX != 16384 ? 41 : 0;
}
