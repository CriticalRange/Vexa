// What loading block compressed textures costs while a game draws: time until the GPU has the texture, the
// longest frames when one is loaded every 8th frame, drawing speed with many of them, and memory. The last
// part keeps loading without releasing any: set VEXA_BCN_EXACT_MB to what a few textures take (22 MB each when
// decoded) to see the layer go over to compressed ones.
// Every texture is new to the disk cache of VEXA's texture layer, except in the "again" lines.
// clang -O2 texture_stream.c -o texture_stream.exe -ld3d11 -ldxguid -ld3dcompiler_47
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { printf("FAIL line %d hr %08lx\n", __LINE__, hr_); exit(1); } } while (0)
enum { EDGE = 2048, MIPS = 12, COUNT = 24, MANY = 48, STEP = 12 };

static ID3D11Device *device;
static ID3D11DeviceContext *context;
static ID3D11Query *event;

static double now(void) {
    LARGE_INTEGER time, rate;
    QueryPerformanceCounter(&time);
    QueryPerformanceFrequency(&rate);
    return 1000.0 * time.QuadPart / rate.QuadPart;
}
static void finish(void) {
    ID3D11DeviceContext_End(context, (ID3D11Asynchronous *)event);
    BOOL done = FALSE;
    while (ID3D11DeviceContext_GetData(context, (ID3D11Asynchronous *)event, &done, sizeof(done), 0) != S_OK) Sleep(0);
}
static uint32_t seed;
static uint32_t noise(void) { seed ^= seed << 13; seed ^= seed >> 17; return seed ^= seed << 5; }

static void put(uint64_t block[2], int *at, uint64_t value, int bits) {
    for (int i = 0; i < bits; i++, ++*at) block[*at / 64] |= (value >> i & 1) << (*at % 64);
}
// Blocks like those of a picture: endpoints that change slowly, and a step between them per texel.
// "two" makes those of BC7 with two pairs of ends (mode 1), which have no simple equivalent in ASTC.
static void fill(uint8_t *data, int blocks, DXGI_FORMAT format, int two, uint32_t start) {
    seed = start | 1;
    const uint32_t shift = noise();
    for (int y = 0; y < blocks; y++) for (int x = 0; x < blocks; x++) {
        const uint32_t r = (x + shift) / 4 & 127, g = (y + shift / 128) / 4 & 127, b = (x + y) / 8 & 127, d = noise() % 24;
        uint64_t block[2] = {0};
        if (two) {
            int at = 0;
            put(block, &at, 2, 2);
            put(block, &at, noise() & 63, 6);
            const uint32_t ends[3] = {r / 2, g / 2, b / 2};
            for (int i = 0; i < 3; i++) for (int k = 0; k < 4; k++) put(block, &at, (ends[i] + k * (d / 2)) & 63, 6);
            put(block, &at, noise() & 3, 2);
            put(block, &at, (uint64_t)noise() << 31 ^ noise(), 46);
            memcpy(data, block, 16);
            data += 16;
            continue;
        }
        if (format == DXGI_FORMAT_BC7_UNORM) {
            int at = 0;
            put(block, &at, 64, 7);
            const uint32_t ends[4] = {r, g, b, 127 - (x / 16 & 31)};
            for (int i = 0; i < 4; i++) { put(block, &at, ends[i], 7); put(block, &at, ends[i] > d ? ends[i] - d : ends[i] + d, 7); }
            put(block, &at, 1, 2);
            put(block, &at, (uint64_t)noise() << 31 ^ noise(), 63);
            memcpy(data, block, 16);
            data += 16;
            continue;
        }
        const uint16_t high = (uint16_t)((r >> 2) << 11 | (g >> 1) << 5 | b >> 2 | 0x0821), low = high - 0x0821;
        const uint32_t steps = noise();
        if (format == DXGI_FORMAT_BC3_UNORM) {
            block[0] = (255 - (x & 63)) | (uint64_t)(180 - (y & 63)) << 8 | (uint64_t)noise() << 16 | (uint64_t)(noise() & 0xffff) << 48;
            memcpy(data, block, 8);
            data += 8;
        }
        memcpy(data, &high, 2); memcpy(data + 2, &low, 2); memcpy(data + 4, &steps, 4);
        data += 8;
    }
}
static ID3D11ShaderResourceView *load(DXGI_FORMAT format, uint8_t *data[MIPS], ID3D11Texture2D **texture) {
    const int bytes = format == DXGI_FORMAT_BC1_UNORM ? 8 : 16;
    const D3D11_TEXTURE2D_DESC desc = {EDGE, EDGE, MIPS, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    CHECK(ID3D11Device_CreateTexture2D(device, &desc, NULL, texture));
    for (int mip = 0; mip < MIPS; mip++) {
        const int blocks = ((EDGE >> mip) + 3) / 4;
        ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)*texture, mip, NULL, data[mip], blocks * bytes, 0);
    }
    ID3D11ShaderResourceView *view;
    CHECK(ID3D11Device_CreateShaderResourceView(device, (ID3D11Resource *)*texture, NULL, &view));
    return view;
}
static int order(const void *a, const void *b) { const double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static double free_mb(void) { MEMORYSTATUSEX m = {sizeof(m)}; GlobalMemoryStatusEx(&m); return m.ullAvailPhys / 1048576.0; }

static const char shader[] =
    "Texture2D t; SamplerState s; struct V { float4 p : SV_Position; float2 u : U; };"
    "V vs(uint i : SV_VertexID) { V v; v.u = float2(i & 1, i >> 1); v.p = float4(v.u * 4 - 1, 0, 1); v.u *= 2; return v; }"
    "float4 ps(V v) : SV_Target { return t.Sample(s, v.u) * .2; }";

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    D3D_FEATURE_LEVEL level;
    CHECK(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, &level, &context));
    const D3D11_QUERY_DESC query = {D3D11_QUERY_EVENT, 0};
    CHECK(ID3D11Device_CreateQuery(device, &query, &event));
    ID3DBlob *code;
    ID3D11VertexShader *vertex;
    ID3D11PixelShader *pixel;
    CHECK(D3DCompile(shader, sizeof(shader) - 1, NULL, NULL, NULL, "vs", "vs_4_0", 0, 0, &code, NULL));
    CHECK(ID3D11Device_CreateVertexShader(device, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &vertex));
    CHECK(D3DCompile(shader, sizeof(shader) - 1, NULL, NULL, NULL, "ps", "ps_4_0", 0, 0, &code, NULL));
    CHECK(ID3D11Device_CreatePixelShader(device, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &pixel));
    const D3D11_TEXTURE2D_DESC screen = {1280, 720, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *back;
    ID3D11RenderTargetView *target;
    CHECK(ID3D11Device_CreateTexture2D(device, &screen, NULL, &back));
    CHECK(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)back, NULL, &target));
    D3D11_SAMPLER_DESC sampling = {D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP};
    sampling.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState *sampler;
    CHECK(ID3D11Device_CreateSamplerState(device, &sampling, &sampler));
    const D3D11_VIEWPORT viewport = {0, 0, 1280, 720, 0, 1};
    ID3D11DeviceContext_OMSetRenderTargets(context, 1, &target, NULL);
    ID3D11DeviceContext_RSSetViewports(context, 1, &viewport);
    ID3D11DeviceContext_IASetPrimitiveTopology(context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(context, vertex, NULL, 0);
    ID3D11DeviceContext_PSSetShader(context, pixel, NULL, 0);
    ID3D11DeviceContext_PSSetSamplers(context, 0, 1, &sampler);

    const DXGI_FORMAT formats[] = {DXGI_FORMAT_BC1_UNORM, DXGI_FORMAT_BC3_UNORM, DXGI_FORMAT_BC7_UNORM, DXGI_FORMAT_BC7_UNORM};
    const char *const names[] = {"BC1", "BC3", "BC7", "BC7 two ends"};
    uint8_t *data[COUNT][MIPS];
    for (int i = 0; i < COUNT; i++) for (int mip = 0; mip < MIPS; mip++) {
        const int blocks = ((EDGE >> mip) + 3) / 4;
        data[i][mip] = malloc(blocks * blocks * 16);
    }
    const uint32_t start = GetTickCount() * 2654435761u;
    for (int f = 0; f < 4; f++) {
        for (int i = 0; i < COUNT; i++) for (int mip = 0; mip < MIPS; mip++)
            fill(data[i][mip], ((EDGE >> mip) + 3) / 4, formats[f], f == 3, start + f * 4096 + i * 64 + mip * 2);
        ID3D11Texture2D *textures[COUNT];
        ID3D11ShaderResourceView *views[COUNT];
        finish();
        const double memory = free_mb();
        double times[COUNT];
        // One at a time, until the GPU is done with it. The first warms up the pipelines.
        for (int i = 0; i < COUNT / 2; i++) {
            const double begin = now();
            views[i] = load(formats[f], data[i], &textures[i]);
            finish();
            times[i] = now() - begin;
        }
        const double first = times[0];
        qsort(times + 1, COUNT / 2 - 1, sizeof(double), order);
        printf("%s load: first %.1f median %.1f worst %.1f ms\n", names[f], first, times[COUNT / 4], times[COUNT / 2 - 1]);
        // While drawing, as a game does when it enters a new area.
        enum { FRAMES = (COUNT - COUNT / 2) * 8 };
        double frames[FRAMES];
        for (int i = 0; i < FRAMES; i++) {
            const double begin = now();
            if (i % 8 == 0) views[COUNT / 2 + i / 8] = load(formats[f], data[COUNT / 2 + i / 8], &textures[COUNT / 2 + i / 8]);
            for (int k = 0; k < 8; k++) {
                ID3D11DeviceContext_PSSetShaderResources(context, 0, 1, &views[(i + k) % (COUNT / 2 + i / 8 + 1)]);
                ID3D11DeviceContext_Draw(context, 3, 0);
            }
            finish();
            frames[i] = now() - begin;
        }
        qsort(frames, FRAMES, sizeof(double), order);
        printf("%s frames while loading: median %.1f, with a load %.1f, worst %.1f ms\n", names[f], frames[FRAMES / 2],
               frames[FRAMES - COUNT / 4], frames[FRAMES - 1]);
        Sleep(500);
        printf("%s memory: %.1f MB per texture\n", names[f], (memory - free_mb()) / COUNT);
        const double begin = now();
        for (int i = 0; i < 200; i++) {
            for (int k = 0; k < 8; k++) {
                ID3D11DeviceContext_PSSetShaderResources(context, 0, 1, &views[(i + k) % COUNT]);
                ID3D11DeviceContext_Draw(context, 3, 0);
            }
            finish();
        }
        printf("%s drawing: %.2f ms a frame\n", names[f], (now() - begin) / 200);
        for (int i = 0; i < COUNT; i++) { ID3D11ShaderResourceView_Release(views[i]); ID3D11Texture2D_Release(textures[i]); }
        finish();
        Sleep(1500); // the disk cache is written in the background
        for (int i = 0; i < COUNT / 2; i++) {
            const double again = now();
            views[i] = load(formats[f], data[i], &textures[i]);
            finish();
            times[i] = now() - again;
        }
        qsort(times, COUNT / 2, sizeof(double), order);
        printf("%s load again: median %.1f worst %.1f ms\n", names[f], times[COUNT / 4], times[COUNT / 2 - 1]);
        for (int i = 0; i < COUNT / 2; i++) { ID3D11ShaderResourceView_Release(views[i]); ID3D11Texture2D_Release(textures[i]); }
        ID3D11DeviceContext_ClearState(context);
        ID3D11DeviceContext_OMSetRenderTargets(context, 1, &target, NULL);
        ID3D11DeviceContext_RSSetViewports(context, 1, &viewport);
        ID3D11DeviceContext_IASetPrimitiveTopology(context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11DeviceContext_VSSetShader(context, vertex, NULL, 0);
        ID3D11DeviceContext_PSSetShader(context, pixel, NULL, 0);
        ID3D11DeviceContext_PSSetSamplers(context, 0, 1, &sampler);
        finish();
    }
    // The data of BC7, which is still there
    ID3D11ShaderResourceView *views[MANY];
    ID3D11Texture2D *textures[MANY];
    const double memory = free_mb();
    for (int i = 0; i < MANY; i += STEP) {
        double frames[STEP];
        for (int k = 0; k < STEP; k++) {
            const double begin = now();
            views[i + k] = load(formats[2], data[(i + k) % COUNT], &textures[i + k]);
            for (int n = 0; n < 8; n++) {
                ID3D11DeviceContext_PSSetShaderResources(context, 0, 1, &views[(i + k) * n / 7]);
                ID3D11DeviceContext_Draw(context, 3, 0);
            }
            finish();
            frames[k] = now() - begin;
        }
        qsort(frames, STEP, sizeof(double), order);
        Sleep(300);
        printf("many: textures %d to %d: a load and a frame take median %.1f worst %.1f ms, all take %.0f MB\n",
               i + 1, i + STEP, frames[STEP / 2], frames[STEP - 1], memory - free_mb());
    }
    for (int i = 0; i < MANY; i++) { ID3D11ShaderResourceView_Release(views[i]); ID3D11Texture2D_Release(textures[i]); }
    finish();
    printf("done\n");
    return 0;
}
