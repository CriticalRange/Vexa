// Shows whether a Windows runtime of VEXA is whole: a D3D11 picture that moves, sound, keyboard, mouse
// and XInput. Every change of input is printed, and once in 2 s the frame rate.
//   clang --target=x86_64-w64-mingw32 -O2 window_test.c -o window_test64.exe \
//     -ld3d11 -ldxgi -ld3dcompiler -lwinmm -lxinput -lgdi32 -luser32     (i686-... for 32 bits)
// Arguments, or the same in VEXA_TEST_ARGS: seconds (20), sync interval (0), draws per frame (400),
// tone in Hz (440, 0 is silence). VEXA_TEST_LOG names a file for the output, since the x86 Proton drops it.
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <math.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <xinput.h>

#define CHECK(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { printf("FAIL line %d hr %08lx\n", __LINE__, hr_); return 1; } } while (0)

static const char shader[] =
    "cbuffer C : register(b0) { float4 o; float4 k; };"
    "struct V { float4 p : SV_Position; float4 c : COLOR; };"
    "V vs(uint i : SV_VertexID) { V v; float2 q = float2(i & 1, i >> 1); v.p = float4(o.xy + q * o.zw, 0, 1); v.c = k; return v; }"
    "float4 ps(V v) : SV_Target { return v.c; }";

static double now(void) {
    LARGE_INTEGER count, frequency;
    QueryPerformanceCounter(&count);
    QueryPerformanceFrequency(&frequency);
    return (double)count.QuadPart / frequency.QuadPart;
}

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_KEYDOWN: printf("key down %u\n", (unsigned)w); break;
    case WM_KEYUP: printf("key up %u\n", (unsigned)w); break;
    case WM_LBUTTONDOWN: printf("left button at %d,%d\n", (short)LOWORD(l), (short)HIWORD(l)); break;
    case WM_ACTIVATE: printf("active %u\n", LOWORD(w)); break;
    case WM_SIZE: printf("size %ux%u\n", LOWORD(l), HIWORD(l)); break;
    case WM_CLOSE: printf("close\n"); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window, message, w, l);
}

static volatile LONG played;
static WAVEHDR headers[4];
static void CALLBACK wave_proc(HWAVEOUT wave, UINT message, DWORD_PTR user, DWORD_PTR a, DWORD_PTR b) {
    if (message == WOM_DONE) InterlockedIncrement(&played);
}

static HWAVEOUT start_tone(int frequency) {
    static short samples[4][4800 * 2];
    WAVEFORMATEX format = {WAVE_FORMAT_PCM, 2, 48000, 48000 * 4, 4, 16, 0};
    HWAVEOUT wave = NULL;
    MMRESULT result = waveOutOpen(&wave, WAVE_MAPPER, &format, (DWORD_PTR)wave_proc, 0, CALLBACK_FUNCTION);
    printf("sound devices %u open %u\n", waveOutGetNumDevs(), result);
    if (result) return NULL;
    for (int i = 0; i < 4; i++) {
        for (int n = 0; n < 4800; n++)
            samples[i][n * 2] = samples[i][n * 2 + 1] = (short)(3000 * sin((i * 4800 + n) * 6.283185307 * frequency / 48000));
        headers[i].lpData = (char *)samples[i];
        headers[i].dwBufferLength = sizeof(samples[i]);
        waveOutPrepareHeader(wave, &headers[i], sizeof(headers[i]));
        waveOutWrite(wave, &headers[i], sizeof(headers[i]));
    }
    return wave;
}

int main(int argc, char **argv) {
    int seconds = 20, sync = 0, draws = 400, tone = 440, *const options[] = {&seconds, &sync, &draws, &tone};
    const char *line = getenv("VEXA_TEST_ARGS");
    if (line) sscanf(line, "%d %d %d %d", &seconds, &sync, &draws, &tone);
    for (int i = 1; i < argc && i <= 4; i++) *options[i - 1] = atoi(argv[i]);
    if (getenv("VEXA_TEST_LOG")) freopen(getenv("VEXA_TEST_LOG"), "w", stdout);
    setvbuf(stdout, NULL, _IONBF, 0);
    WNDCLASSW type = {0};
    type.lpfnWndProc = window_proc;
    type.hInstance = GetModuleHandleW(NULL);
    type.lpszClassName = L"vexa-window-test";
    RegisterClassW(&type);
    HWND window = CreateWindowW(type.lpszClassName, L"VEXA window test", WS_POPUP | WS_VISIBLE, 0, 0,
                                GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), NULL, NULL, type.hInstance, NULL);
    SetForegroundWindow(window);
    RECT area;
    GetClientRect(window, &area);
    DXGI_SWAP_CHAIN_DESC desc = {0};
    desc.BufferCount = 2;
    desc.BufferDesc.Width = area.right;
    desc.BufferDesc.Height = area.bottom;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain *chain;
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    D3D_FEATURE_LEVEL level;
    CHECK(D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &desc, &chain,
                                        &device, &level, &context));
    printf("bits %u window %ldx%ld feature level %x\n", (unsigned)sizeof(void *) * 8, area.right, area.bottom, level);
    ID3DBlob *vertex_code, *pixel_code;
    CHECK(D3DCompile(shader, sizeof(shader) - 1, NULL, NULL, NULL, "vs", "vs_4_0", 0, 0, &vertex_code, NULL));
    CHECK(D3DCompile(shader, sizeof(shader) - 1, NULL, NULL, NULL, "ps", "ps_4_0", 0, 0, &pixel_code, NULL));
    ID3D11VertexShader *vertex;
    ID3D11PixelShader *pixel;
    CHECK(ID3D11Device_CreateVertexShader(device, ID3D10Blob_GetBufferPointer(vertex_code), ID3D10Blob_GetBufferSize(vertex_code), NULL, &vertex));
    CHECK(ID3D11Device_CreatePixelShader(device, ID3D10Blob_GetBufferPointer(pixel_code), ID3D10Blob_GetBufferSize(pixel_code), NULL, &pixel));
    D3D11_BUFFER_DESC constants = {32, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Buffer *buffer;
    CHECK(ID3D11Device_CreateBuffer(device, &constants, NULL, &buffer));
    D3D11_RASTERIZER_DESC raster = {D3D11_FILL_SOLID, D3D11_CULL_NONE};
    raster.DepthClipEnable = TRUE;
    ID3D11RasterizerState *state;
    CHECK(ID3D11Device_CreateRasterizerState(device, &raster, &state));
    ID3D11Texture2D *back;
    ID3D11RenderTargetView *target;
    CHECK(IDXGISwapChain_GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&back));
    CHECK(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)back, NULL, &target));
    HWAVEOUT wave = tone ? start_tone(tone) : NULL;

    const D3D11_VIEWPORT viewport = {0, 0, (float)area.right, (float)area.bottom, 0, 1};
    const double start = now();
    double reported = start;
    int frames = 0, running = 1;
    DWORD packets[4] = {0}, connected[4] = {0};
    while (running && now() - start < seconds) {
        MSG message;
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) running = 0;
            DispatchMessageW(&message);
        }
        for (int i = 0; wave && i < 4; i++)
            if (headers[i].dwFlags & WHDR_DONE) waveOutWrite(wave, &headers[i], sizeof(headers[i]));
        for (DWORD i = 0; i < 4; i++) {
            XINPUT_STATE pad;
            if (!connected[i] && frames % 60) continue;  // Asking for a missing controller is slow.
            const DWORD result = XInputGetState(i, &pad);
            if ((result == ERROR_SUCCESS) != connected[i]) {
                connected[i] = result == ERROR_SUCCESS;
                printf("pad %lu %s\n", i, connected[i] ? "connected" : "gone");
            }
            if (!connected[i] || pad.dwPacketNumber == packets[i]) continue;
            packets[i] = pad.dwPacketNumber;
            printf("pad %lu buttons %04x left %d,%d right %d,%d triggers %u,%u\n", i, pad.Gamepad.wButtons, pad.Gamepad.sThumbLX,
                   pad.Gamepad.sThumbLY, pad.Gamepad.sThumbRX, pad.Gamepad.sThumbRY, pad.Gamepad.bLeftTrigger, pad.Gamepad.bRightTrigger);
        }
        const float time = (float)(now() - start), clear[4] = {.05f, .05f, .25f, 1};
        ID3D11DeviceContext_OMSetRenderTargets(context, 1, &target, NULL);
        ID3D11DeviceContext_RSSetViewports(context, 1, &viewport);
        ID3D11DeviceContext_RSSetState(context, state);
        ID3D11DeviceContext_ClearRenderTargetView(context, target, clear);
        ID3D11DeviceContext_IASetPrimitiveTopology(context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ID3D11DeviceContext_VSSetShader(context, vertex, NULL, 0);
        ID3D11DeviceContext_PSSetShader(context, pixel, NULL, 0);
        ID3D11DeviceContext_VSSetConstantBuffers(context, 0, 1, &buffer);
        for (int i = 0; i < draws; i++) {
            D3D11_MAPPED_SUBRESOURCE mapped;
            CHECK(ID3D11DeviceContext_Map(context, (ID3D11Resource *)buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped));
            const float angle = i * 6.2831853f / draws, hue = (float)i / draws;
            const float values[8] = {.7f * cosf(angle + time) - .03f, .7f * sinf(angle + time) - .05f, .06f, .1f,
                                     hue, 1 - hue, .5f + .5f * sinf(time * 3), 1};
            memcpy(mapped.pData, values, sizeof(values));
            ID3D11DeviceContext_Unmap(context, (ID3D11Resource *)buffer, 0);
            ID3D11DeviceContext_Draw(context, 4, 0);
        }
        CHECK(IDXGISwapChain_Present(chain, sync, 0));
        frames++;
        if (now() - reported >= 2) {
            printf("fps %.1f sound buffers %ld\n", frames / (now() - reported), played);
            reported = now();
            frames = 0;
        }
    }
    printf("done\n");
    if (wave) { waveOutReset(wave); waveOutClose(wave); }
    return 0;
}
