// Offscreen D3D9 tests, see d3d11test.cpp. Nothing is ever presented.
#include <windows.h>
#include <d3d9.h>
#include <functional>
#include "results.h"
#include "shaders.h"

static IDirect3DDevice9Ex *dev;
static int errors;
#define CHECK(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { printf("FAILED 0x%08lx line %d: %s\n", (unsigned long)hr_, __LINE__, #x); fflush(stdout); errors++; } } while (0)

struct Vertex { float x, y, z, w; DWORD c; float u, v; };
static IDirect3DVertexDeclaration9 *decl; static IDirect3DVertexShader9 *vs; static IDirect3DPixelShader9 *ps, *ps_tex, *ps_two; static IDirect3DSurface9 *rt, *sys;
enum { Size = 64 };

static void quad(float s, float z = 0) {
  Vertex v[4] = { { -s, s, z, 1, 0xffff0000, 0, 0 }, { s, s, z, 1, 0xff00ff80, 1, 0 }, { -s, -s, z, 1, 0xff0000ff, 0, 1 }, { s, -s, z, 1, 0xffffff40, 1, 1 } };
  CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vertex)));
}
static void reset() {
  CHECK(dev->SetRenderTarget(0, rt)); CHECK(dev->SetDepthStencilSurface(nullptr)); CHECK(dev->SetVertexDeclaration(decl)); CHECK(dev->SetVertexShader(vs)); CHECK(dev->SetPixelShader(ps)); dev->SetTexture(0, nullptr);
  static const DWORD s[][2] = { { D3DRS_ZENABLE, 0 }, { D3DRS_LIGHTING, 0 }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_FILLMODE, D3DFILL_SOLID }, { D3DRS_CLIPPLANEENABLE, 0 }, { D3DRS_ALPHABLENDENABLE, 0 }, { D3DRS_ALPHATESTENABLE, 0 }, { D3DRS_SHADEMODE, D3DSHADE_GOURAUD }, { D3DRS_SRCBLEND, D3DBLEND_ONE }, { D3DRS_DESTBLEND, D3DBLEND_ZERO } };
  for (auto &x : s) dev->SetRenderState((D3DRENDERSTATETYPE)x[0], x[1]);
  CHECK(dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff336699, 1, 0));
}
static void read(const char *name, float tolerance, float share = 0) {
  CHECK(dev->GetRenderTargetData(rt, sys)); D3DLOCKED_RECT l = {}; CHECK(sys->LockRect(&l, nullptr, D3DLOCK_READONLY)); std::vector<float> o(Size * Size * 4);
  if (l.pBits) for (int i = 0; i < Size * Size; i++) { auto p = (uint8_t *)l.pBits + i / Size * l.Pitch + i % Size * 4; o[i * 4] = p[2] / 255.f; o[i * 4 + 1] = p[1] / 255.f; o[i * 4 + 2] = p[0] / 255.f; o[i * 4 + 3] = p[3] / 255.f; }
  sys->UnlockRect(); record(name, Size, Size, tolerance, share, o.data());
}
static void test(const char *name, float tolerance, float share, const std::function<void()> &fn) { if (want(name)) { reset(); CHECK(dev->BeginScene()); fn(); CHECK(dev->EndScene()); read(name, tolerance, share); } }

int main(int argc, char **argv) {
  if (!open_results(argc, argv)) return 2;
  HWND wnd = CreateWindowExA(0, "STATIC", "d3d9test", WS_POPUP, 0, 0, Size, Size, nullptr, nullptr, nullptr, nullptr);
  IDirect3D9Ex *d3d = nullptr; HRESULT hr = Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d); if (FAILED(hr)) { printf("Direct3DCreate9Ex failed: 0x%08lx\n", (unsigned long)hr); return 1; }
  D3DPRESENT_PARAMETERS pp = { Size, Size, D3DFMT_X8R8G8B8, 1, D3DMULTISAMPLE_NONE, 0, D3DSWAPEFFECT_DISCARD, wnd, TRUE };
  hr = d3d->CreateDeviceEx(0, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, nullptr, &dev); if (FAILED(hr)) { printf("CreateDeviceEx failed: 0x%08lx (window %p)\n", (unsigned long)hr, wnd); return 1; }
  CHECK(dev->CreateRenderTarget(Size, Size, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr)); CHECK(dev->CreateOffscreenPlainSurface(Size, Size, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr));
  D3DVERTEXELEMENT9 e[] = { { 0, 0, D3DDECLTYPE_FLOAT4, 0, D3DDECLUSAGE_POSITION, 0 }, { 0, 16, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0 }, { 0, 20, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0 }, D3DDECL_END() };
  CHECK(dev->CreateVertexDeclaration(e, &decl)); CHECK(dev->CreateVertexShader((const DWORD *)vs9, &vs)); CHECK(dev->CreatePixelShader((const DWORD *)ps9, &ps)); CHECK(dev->CreatePixelShader((const DWORD *)ps9_tex, &ps_tex)); CHECK(dev->CreatePixelShader((const DWORD *)ps9_dual, &ps_two));

  const float p0[4] = { 1, 0.5f, 0, 0.3f }, p1[4] = { -1, 0.7f, 0, 0.6f };
  test("d3d9_plain", 0.01f, 0, [] { quad(0.8f); });
  test("d3d9_clip_shader", 0.01f, 0.004f, [&] { dev->SetClipPlane(0, p0); dev->SetClipPlane(3, p1); dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 9); quad(0.9f); });
  test("d3d9_clip_fixed", 0.01f, 0.004f, [&] { dev->SetVertexShader(nullptr); dev->SetPixelShader(nullptr); dev->SetClipPlane(0, p0); dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 1);
    Vertex v[4] = { { -0.9f, 0.9f, 0, 1, 0xffff0000 }, { 0.9f, 0.9f, 0, 1, 0xff00ff80 }, { -0.9f, -0.9f, 0, 1, 0xff0000ff }, { 0.9f, -0.9f, 0, 1, 0xffffff40 } }; struct F { float x, y, z; DWORD c; } f[4]; for (int i = 0; i < 4; i++) f[i] = { v[i].x, v[i].y, 0, v[i].c };
    dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE); dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1); dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE); dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1); dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE); CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, f, sizeof(F))); });
  test("d3d9_wire", 0.05f, 0.02f, [] { dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_WIREFRAME); quad(0.8f); });
  test("d3d9_point", 0.05f, 0.002f, [] { dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_POINT); quad(0.8f); });
  test("d3d9_wire_cullcw", 0.05f, 0.02f, [] { dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_WIREFRAME); dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CW); quad(0.8f); });
  test("d3d9_wire_cullccw", 0.05f, 0.02f, [] { dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_WIREFRAME); dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_CCW); quad(0.8f); });
  test("d3d9_flatshade", 0.01f, 0, [] { dev->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_FLAT); quad(0.8f); });

  static const struct { const char *name; DWORD f; UINT size; } formats[] = { { "dxt1", D3DFMT_DXT1, 8 }, { "dxt3", D3DFMT_DXT3, 16 }, { "dxt5", D3DFMT_DXT5, 16 }, { "ati1", MAKEFOURCC('A', 'T', 'I', '1'), 8 }, { "ati2", MAKEFOURCC('A', 'T', 'I', '2'), 16 } };
  for (auto &f : formats) for (int mode = 0; mode < 3; mode++) {
    char name[64]; snprintf(name, 64, "d3d9_%s_%s", f.name, mode == 0 ? "dynamic" : mode == 1 ? "updatetexture" : "updatesurface"); if (!want(name)) continue;
    if (FAILED(d3d->CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, (D3DFORMAT)f.f))) { printf("%s not supported\n", f.name); continue; }
    reset(); g_seed = 33; UINT mips = 5; IDirect3DTexture9 *t = nullptr, *s = nullptr; // 32x16 down to 2x1
    CHECK(dev->CreateTexture(32, 16, mips, mode ? 0 : D3DUSAGE_DYNAMIC, (D3DFORMAT)f.f, D3DPOOL_DEFAULT, &t, nullptr)); if (mode) CHECK(dev->CreateTexture(32, 16, mips, 0, (D3DFORMAT)f.f, D3DPOOL_SYSTEMMEM, &s, nullptr));
    for (UINT m = 0; m < mips; m++) { D3DLOCKED_RECT l = {}; auto x = mode ? s : t; CHECK(x->LockRect(m, &l, nullptr, 0)); UINT bw = (32u >> m) > 4 ? (32u >> m) / 4 : 1, bh = (16u >> m) > 4 ? (16u >> m) / 4 : 1;
      if (l.pBits) for (UINT y = 0; y < bh; y++) for (UINT i = 0; i < bw * f.size; i++) ((uint8_t *)l.pBits)[y * l.Pitch + i] = rnd() >> 11; CHECK(x->UnlockRect(m)); }
    if (mode == 1) CHECK(dev->UpdateTexture(s, t));
    if (mode == 2) for (UINT m = 0; m < mips; m++) { IDirect3DSurface9 *a, *b; CHECK(s->GetSurfaceLevel(m, &a)); CHECK(t->GetSurfaceLevel(m, &b)); CHECK(dev->UpdateSurface(a, nullptr, b, nullptr)); a->Release(); b->Release(); }
    CHECK(dev->BeginScene()); dev->SetPixelShader(ps_tex); dev->SetTexture(0, t); dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_POINT); dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT); dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    for (UINT m = 0, x = 0; m < mips; x += 32u >> m++) { dev->SetSamplerState(0, D3DSAMP_MAXMIPLEVEL, m); D3DVIEWPORT9 vp = { x, 0, 32u >> m, (16u >> m) ? 16u >> m : 1, 0, 1 }; if (x + vp.Width > Size) break; dev->SetViewport(&vp);
      // D3D9 pixel centers are at integer coordinates
      float ox = -1.f / vp.Width, oy = 1.f / vp.Height; Vertex v[4] = { { -1 + ox, 1 + oy, 0, 1, 0, 0, 0 }, { 1 + ox, 1 + oy, 0, 1, 0, 1, 0 }, { -1 + ox, -1 + oy, 0, 1, 0, 0, 1 }, { 1 + ox, -1 + oy, 0, 1, 0, 1, 1 } }; CHECK(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vertex))); }
    CHECK(dev->EndScene()); read(name, 1.6f / 255); t->Release(); if (s) s->Release();
  }
  // Last, because the system D3D9 on some drivers refuses other draws once this was used
  D3DCAPS9 caps = {}; dev->GetDeviceCaps(&caps); printf("dual-source caps %d\n", !!(caps.DestBlendCaps & D3DPBLENDCAPS_INVSRCCOLOR2));
  if (caps.DestBlendCaps & D3DPBLENDCAPS_INVSRCCOLOR2)
    test("d3d9_dual", 2.1f / 255, 0, [] { dev->SetPixelShader(ps_two); dev->SetRenderState(D3DRS_ALPHABLENDENABLE, 1); dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCCOLOR2); dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCCOLOR2); quad(0.8f); quad(0.6f); });
  printf("%d results, %d failed calls\n", g_count, errors); fclose(g_file); fflush(stdout); ExitProcess(errors ? 1 : 0);
}
