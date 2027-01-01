// Offscreen D3D11 tests for features that mobile GPUs lack and DXVK has to emulate.
// Writes every result to a file that compare.py checks against real Direct3D.
// usage: d3d11test.exe <result file> [name filter] [warp]
#include <windows.h>
#include <d3d11_1.h>
#include <functional>
#include <string>
#include "results.h"
#include <cmath>
#include "shaders.h"

static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static ID3D11Buffer *cb;
static int errors;

#define CHECK(x) do { HRESULT hr_ = (x); if (FAILED(hr_)) { printf("FAILED 0x%08lx line %d: %s\n", (unsigned long)hr_, __LINE__, #x); fflush(stdout); errors++; } } while (0)
#define VS(name) ([]{ static ID3D11VertexShader *s; if (!s) CHECK(dev->CreateVertexShader(name, sizeof(name), nullptr, &s)); return s; }())
#define PS(name) ([]{ static ID3D11PixelShader *s; if (!s) CHECK(dev->CreatePixelShader(name, sizeof(name), nullptr, &s)); return s; }())
#define GS(name) ([]{ static ID3D11GeometryShader *s; if (!s) CHECK(dev->CreateGeometryShader(name, sizeof(name), nullptr, &s)); return s; }())

struct Constants { float c0[4], c1[4], off[4], misc[4]; };
struct Vertex { float pos[4], c[4]; };
static const Constants Default = { { 1, 1, 1, 1 }, { 1, 1, 1, 1 }, { 0, 0, 0, 1 }, { 0, 0, 0, 0 } };

static void constants(const Constants &c) { ctx->UpdateSubresource(cb, 0, nullptr, &c, 0, 0); }

struct Target {
  ID3D11Texture2D *tex = nullptr, *resolved = nullptr; ID3D11RenderTargetView *rtv = nullptr;
  UINT w, h, samples; DXGI_FORMAT format;
  Target(UINT w_, UINT h_, DXGI_FORMAT f, UINT s = 1, UINT layers = 1) : w(w_), h(h_), samples(s), format(f) {
    D3D11_TEXTURE2D_DESC d = { w, h, 1, layers, f, { s, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | (s == 1 ? D3D11_BIND_SHADER_RESOURCE : 0) };
    CHECK(dev->CreateTexture2D(&d, nullptr, &tex)); CHECK(dev->CreateRenderTargetView(tex, nullptr, &rtv));
    if (s > 1) { d.SampleDesc.Count = 1; CHECK(dev->CreateTexture2D(&d, nullptr, &resolved)); }
  }
  ~Target() { if (tex) tex->Release(); if (resolved) resolved->Release(); if (rtv) rtv->Release(); }
  void bind(ID3D11DepthStencilView *dsv = nullptr) {
    ctx->OMSetRenderTargets(1, &rtv, dsv);
    D3D11_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0, 1 }; ctx->RSSetViewports(1, &vp);
  }
  void clear(float r = 0, float g = 0, float b = 0, float a = 0) { float c[4] = { r, g, b, a }; ctx->ClearRenderTargetView(rtv, c); }
};

static float half(uint16_t h) {
  int e = (h >> 10) & 31, m = h & 1023; float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexpf((float)(m | 1024), e - 25);
  return h & 0x8000 ? -v : v;
}

static void decode(DXGI_FORMAT f, const uint8_t *p, float *o) {
  o[0] = o[1] = o[2] = 0; o[3] = 1; uint32_t v; memcpy(&v, p, 1); auto h = (const uint16_t *)p;
  switch (f) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: memcpy(o, p, 16); break;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: for (int i = 0; i < 4; i++) o[i] = half(h[i]); break;
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: for (int i = 0; i < 4; i++) o[i] = p[i] / 255.f; break;
    case DXGI_FORMAT_R8G8B8A8_SNORM: for (int i = 0; i < 4; i++) o[i] = fmaxf((int8_t)p[i] / 127.f, -1); break;
    case DXGI_FORMAT_B8G8R8A8_UNORM: o[0] = p[2] / 255.f; o[1] = p[1] / 255.f; o[2] = p[0] / 255.f; o[3] = p[3] / 255.f; break;
    case DXGI_FORMAT_R10G10B10A2_UNORM: memcpy(&v, p, 4); for (int i = 0; i < 3; i++) o[i] = ((v >> (10 * i)) & 1023) / 1023.f; o[3] = (v >> 30) / 3.f; break;
    case DXGI_FORMAT_R11G11B10_FLOAT: memcpy(&v, p, 4); o[0] = half((v & 2047) << 4); o[1] = half(((v >> 11) & 2047) << 4); o[2] = half((v >> 22) << 5); break;
    case DXGI_FORMAT_A8_UNORM: o[3] = p[0] / 255.f; break;
    case DXGI_FORMAT_R8_UNORM: o[0] = p[0] / 255.f; break;
    case DXGI_FORMAT_R32_FLOAT: memcpy(o, p, 4); break;
    default: printf("no decoder for format %d\n", f); errors++;
  }
}
static UINT pixel_size(DXGI_FORMAT f) {
  switch (f) { case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16; case DXGI_FORMAT_R16G16B16A16_FLOAT: return 8;
    case DXGI_FORMAT_A8_UNORM: case DXGI_FORMAT_R8_UNORM: return 1; default: return 4; }
}

static void read(Target &t, const char *name, float tolerance, float share = 0, UINT layer = 0) {
  ID3D11Texture2D *src = t.tex, *staging = nullptr;
  if (t.resolved) { ctx->ResolveSubresource(t.resolved, 0, t.tex, 0, t.format); src = t.resolved; }
  D3D11_TEXTURE2D_DESC d = { t.w, t.h, 1, 1, t.format, { 1, 0 }, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ };
  CHECK(dev->CreateTexture2D(&d, nullptr, &staging));
  ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, src, layer, nullptr);
  D3D11_MAPPED_SUBRESOURCE m = {}; CHECK(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m));
  std::vector<float> out(t.w * t.h * 4);
  if (m.pData) for (UINT y = 0; y < t.h; y++) for (UINT x = 0; x < t.w; x++)
    decode(t.format, (uint8_t *)m.pData + y * m.RowPitch + x * pixel_size(t.format), &out[(y * t.w + x) * 4]);
  ctx->Unmap(staging, 0); staging->Release();
  record(name, t.w, t.h, tolerance, share, out.data());
}

static ID3D11Buffer *buffer(const void *data, UINT size, UINT bind, UINT misc = 0, UINT stride = 0) {
  D3D11_BUFFER_DESC d = { size, D3D11_USAGE_DEFAULT, bind, 0, misc, stride }; D3D11_SUBRESOURCE_DATA s = { data };
  ID3D11Buffer *b = nullptr; CHECK(dev->CreateBuffer(&d, data ? &s : nullptr, &b)); return b;
}

static void vertices(const std::vector<Vertex> &v) {
  static ID3D11InputLayout *il;
  if (!il) {
    D3D11_INPUT_ELEMENT_DESC e[] = { { "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
                                     { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 } };
    CHECK(dev->CreateInputLayout(e, 2, vs_pos, sizeof(vs_pos), &il));
  }
  ID3D11Buffer *b = buffer(v.data(), v.size() * sizeof(Vertex), D3D11_BIND_VERTEX_BUFFER); UINT stride = sizeof(Vertex), offset = 0;
  ctx->IASetVertexBuffers(0, 1, &b, &stride, &offset); ctx->IASetInputLayout(il); b->Release();
}

static std::vector<Vertex> quad(float s = 1, float z = 0, float g = 0.5f) {
  Vertex a = { { -s, s, z, 1 }, { 1, 0, g, 1 } }, b = { { s, s, z, 1 }, { 0, 1, g, 1 } }, c = { { -s, -s, z, 1 }, { 0, 0, g, 1 } }, d = { { s, -s, z, 1 }, { 1, 1, g, 1 } };
  return { a, b, c, b, d, c };
}

static void reset() {
  ctx->ClearState(); constants(Default);
  ctx->VSSetConstantBuffers(0, 1, &cb); ctx->PSSetConstantBuffers(0, 1, &cb); ctx->GSSetConstantBuffers(0, 1, &cb); ctx->DSSetConstantBuffers(0, 1, &cb);
  ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  D3D11_RASTERIZER_DESC r = { D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, FALSE, TRUE, FALSE };
  ID3D11RasterizerState *rs; CHECK(dev->CreateRasterizerState(&r, &rs)); ctx->RSSetState(rs); rs->Release();
}

static void rasterizer(D3D11_FILL_MODE fill, D3D11_CULL_MODE cull, BOOL ccw = FALSE, BOOL clip = TRUE, int bias = 0) {
  D3D11_RASTERIZER_DESC r = { fill, cull, ccw, bias, 0, 0, clip, FALSE, TRUE, FALSE };
  ID3D11RasterizerState *rs; CHECK(dev->CreateRasterizerState(&r, &rs)); ctx->RSSetState(rs); rs->Release();
}

struct BlendCase { const char *name; D3D11_BLEND src, dst; D3D11_BLEND_OP op; D3D11_BLEND srca, dsta; D3D11_BLEND_OP opa; };

static void blend_state(const BlendCase &b, UINT8 mask = 15, bool a2c = false) {
  D3D11_BLEND_DESC d = {}; d.AlphaToCoverageEnable = a2c; d.RenderTarget[0] = { TRUE, b.src, b.dst, b.op, b.srca, b.dsta, b.opa, mask };
  ID3D11BlendState *s = nullptr; CHECK(dev->CreateBlendState(&d, &s)); float f[4] = { 0.25f, 0.5f, 0.75f, 0.6f };
  ctx->OMSetBlendState(s, f, ~0u); if (s) s->Release();
}

// D3D11 does not allow MIN and MAX together with the second source
static void test_dual() {
  #define B(x) D3D11_BLEND_##x
  #define O(x) D3D11_BLEND_OP_##x
  static const BlendCase cases[] = {
    { "one_invsrc1color",   B(ONE), B(INV_SRC1_COLOR), O(ADD), B(ONE), B(INV_SRC1_ALPHA), O(ADD) },
    { "one_src1color",      B(ONE), B(SRC1_COLOR), O(ADD), B(ZERO), B(ONE), O(ADD) },
    { "src1color_zero",     B(SRC1_COLOR), B(ZERO), O(ADD), B(ONE), B(ZERO), O(ADD) },
    { "src1color_one",      B(SRC1_COLOR), B(ONE), O(ADD), B(SRC1_ALPHA), B(ONE), O(ADD) },
    { "src1color_inv",      B(SRC1_COLOR), B(INV_SRC1_COLOR), O(ADD), B(SRC1_ALPHA), B(INV_SRC1_ALPHA), O(ADD) },
    { "src1alpha_inv",      B(SRC1_ALPHA), B(INV_SRC1_ALPHA), O(ADD), B(ONE), B(ZERO), O(ADD) },
    { "src1color_invsrca",  B(SRC1_COLOR), B(INV_SRC_ALPHA), O(ADD), B(SRC1_ALPHA), B(INV_SRC_ALPHA), O(ADD) },
    { "dest_src1",          B(DEST_COLOR), B(SRC1_COLOR), O(ADD), B(DEST_ALPHA), B(SRC1_ALPHA), O(ADD) },
    { "srcalphasat_src1",   B(SRC_ALPHA_SAT), B(SRC1_COLOR), O(ADD), B(ONE), B(SRC1_ALPHA), O(ADD) },
    { "subtract",           B(ONE), B(SRC1_COLOR), O(SUBTRACT), B(ONE), B(SRC1_ALPHA), O(SUBTRACT) },
    { "revsubtract",        B(SRC1_COLOR), B(ONE), O(REV_SUBTRACT), B(SRC1_ALPHA), B(SRC1_ALPHA), O(REV_SUBTRACT) },
    { "src1_factor",        B(SRC1_COLOR), B(BLEND_FACTOR), O(ADD), B(ONE), B(BLEND_FACTOR), O(ADD) },
    { "factor_src1",        B(BLEND_FACTOR), B(SRC1_COLOR), O(ADD), B(ONE), B(ZERO), O(ADD) },
  };
  static const struct { const char *name; DXGI_FORMAT f; float tolerance; } formats[] = {
    { "rgba8", DXGI_FORMAT_R8G8B8A8_UNORM, 3.1f / 255 }, { "srgb", DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 0.045f },
    { "snorm", DXGI_FORMAT_R8G8B8A8_SNORM, 3.1f / 127 }, { "bgra8", DXGI_FORMAT_B8G8R8A8_UNORM, 3.1f / 255 }, { "rgb10a2", DXGI_FORMAT_R10G10B10A2_UNORM, 3.1f / 1023 },
    { "rgba16f", DXGI_FORMAT_R16G16B16A16_FLOAT, 0.004f }, { "r11g11b10", DXGI_FORMAT_R11G11B10_FLOAT, 0.05f }, { "a8", DXGI_FORMAT_A8_UNORM, 2.1f / 255 },
  };
  auto run = [&](const char *name, DXGI_FORMAT f, const BlendCase &b, float tolerance, UINT samples, UINT8 mask, bool a2c) {
    if (!want(name)) return;
    reset(); Target t(32, 32, f, samples); t.bind(); t.clear(0.2f, 0.6f, 0.4f, 0.5f); blend_state(b, mask, a2c);
    ctx->VSSetShader(VS(vs_full), nullptr, 0); ctx->PSSetShader(PS(ps_dual), nullptr, 0);
    // Three overlapping draws in one pass: each has to see the previous one. Values go above 1.
    Constants c = Default; const float a[3][4] = { { 0.9f, 0.3f, 0.8f, 1 }, { 1.5f, 0.7f, 0.2f, 1.25f }, { 0.4f, 1, 0.6f, 0.5f } };
    for (int i = 0; i < 3; i++) { memcpy(c.c0, a[i], 16); memcpy(c.c1, a[2 - i], 16); constants(c); ctx->Draw(3, 0); }
    read(t, name, tolerance);
  };
  char name[64];
  for (auto &f : formats) for (auto &b : cases) { snprintf(name, 64, "dual_%s_%s", f.name, b.name); run(name, f.f, b, f.tolerance, 1, 15, false); }
  run("dual_msaa4_src1color_inv", DXGI_FORMAT_R8G8B8A8_UNORM, cases[4], 2.1f / 255, 4, 15, false);
  run("dual_msaa4_src1color_one", DXGI_FORMAT_R8G8B8A8_UNORM, cases[3], 3.1f / 255, 4, 15, false); // as far off as without MSAA, where each draw rounds as well
  run("dual_writemask", DXGI_FORMAT_R8G8B8A8_UNORM, cases[4], 2.1f / 255, 1, 5, false);
}

// Random blocks exercise every mode. For BC6H and BC7, reserved modes are replaced.
static std::vector<uint8_t> blocks(DXGI_FORMAT f, UINT size, UINT count, bool simple = false) {
  std::vector<uint8_t> v(size * count); for (auto &b : v) b = rnd() >> 11;
  for (UINT i = 0; i < count; i++) {
    uint8_t *p = &v[i * size];
    if (f == DXGI_FORMAT_BC7_UNORM || f == DXGI_FORMAT_BC7_UNORM_SRGB) { UINT m = simple ? 6 : i % 8; p[0] = (p[0] & ~((2u << m) - 1)) | (1u << m); }
    if (f == DXGI_FORMAT_BC6H_UF16 || f == DXGI_FORMAT_BC6H_SF16) { static const uint8_t m[14] = { 0, 1, 2, 6, 10, 14, 18, 22, 26, 30, 3, 7, 11, 15 }; UINT k = m[simple ? 10 : i % 14]; p[0] = k < 2 ? (p[0] & ~3) | k : (p[0] & ~31) | k; }
  }
  return v;
}
struct Bc { const char *name; DXGI_FORMAT f; UINT size; float tolerance; };
static const Bc bcs[] = {
  { "bc1", DXGI_FORMAT_BC1_UNORM, 8, 1.6f / 255 }, { "bc1_srgb", DXGI_FORMAT_BC1_UNORM_SRGB, 8, 0.01f }, { "bc2", DXGI_FORMAT_BC2_UNORM, 16, 1.6f / 255 },
  { "bc2_srgb", DXGI_FORMAT_BC2_UNORM_SRGB, 16, 0.01f }, { "bc3", DXGI_FORMAT_BC3_UNORM, 16, 1.6f / 255 }, { "bc3_srgb", DXGI_FORMAT_BC3_UNORM_SRGB, 16, 0.01f },
  { "bc4u", DXGI_FORMAT_BC4_UNORM, 8, 1.1f / 255 }, { "bc4s", DXGI_FORMAT_BC4_SNORM, 8, 1.1f / 127 }, { "bc5u", DXGI_FORMAT_BC5_UNORM, 16, 1.1f / 255 },
  { "bc5s", DXGI_FORMAT_BC5_SNORM, 16, 1.1f / 127 }, { "bc6h_uf", DXGI_FORMAT_BC6H_UF16, 16, 0.002f }, { "bc6h_sf", DXGI_FORMAT_BC6H_SF16, 16, 0.002f },
  { "bc7", DXGI_FORMAT_BC7_UNORM, 16, 0.6f / 255 }, { "bc7_srgb", DXGI_FORMAT_BC7_UNORM_SRGB, 16, 0.004f },
};
static UINT bw(UINT x) { return (x + 3) / 4; }
static UINT mip(UINT x, UINT m) { return x >> m ? x >> m : 1; }

static ID3D11Texture2D *bc_texture(const Bc &b, UINT w, UINT h, UINT mips, UINT layers, bool init, UINT misc = 0) {
  std::vector<std::vector<uint8_t>> data; std::vector<D3D11_SUBRESOURCE_DATA> sub;
  for (UINT l = 0; l < layers; l++) for (UINT m = 0; m < mips; m++) { data.push_back(blocks(b.f, b.size, bw(mip(w, m)) * bw(mip(h, m)))); sub.push_back({ data.back().data(), bw(mip(w, m)) * b.size }); }
  D3D11_TEXTURE2D_DESC d = { w, h, mips, layers, b.f, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, misc };
  ID3D11Texture2D *t = nullptr; CHECK(dev->CreateTexture2D(&d, init ? sub.data() : nullptr, &t));
  if (!init && t) for (UINT i = 0; i < sub.size(); i++) ctx->UpdateSubresource(t, i, nullptr, sub[i].pSysMem, sub[i].SysMemPitch, 0);
  return t;
}

// Draws every mip of every layer next to each other, one output pixel per texel
static void show(const char *name, ID3D11Texture2D *t, float tolerance, float share = 0) {
  D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); UINT w = 0; for (UINT m = 0; m < d.MipLevels; m++) w += mip(d.Width, m);
  D3D11_SHADER_RESOURCE_VIEW_DESC v = { d.Format, D3D11_SRV_DIMENSION_TEXTURE2DARRAY }; v.Texture2DArray = { 0, d.MipLevels, 0, d.ArraySize };
  ID3D11ShaderResourceView *srv = nullptr; CHECK(dev->CreateShaderResourceView(t, &v, &srv));
  Target rt(w, d.Height * d.ArraySize, DXGI_FORMAT_R32G32B32A32_FLOAT); rt.bind(); rt.clear();
  ctx->VSSetShader(VS(vs_full), nullptr, 0); ctx->PSSetShader(PS(ps_load2d), nullptr, 0); ctx->PSSetShaderResources(0, 1, &srv);
  for (UINT l = 0; l < d.ArraySize; l++) for (UINT m = 0, x = 0; m < d.MipLevels; x += mip(d.Width, m++)) {
    D3D11_VIEWPORT vp = { (float)x, (float)(l * d.Height), (float)mip(d.Width, m), (float)mip(d.Height, m), 0, 1 }; ctx->RSSetViewports(1, &vp);
    Constants c = Default; c.misc[0] = m; c.misc[1] = x; c.misc[2] = l * d.Height; c.misc[3] = l; constants(c); ctx->Draw(3, 0);
  }
  read(rt, name, tolerance, share); if (srv) srv->Release();
}

static void test_bc() {
  char name[64];
  for (auto &b : bcs) {
    snprintf(name, 64, "bc_init_%s", b.name);
    if (want(name)) { g_seed = 77; reset(); auto t = bc_texture(b, 64, 32, 7, 1, true); show(name, t, b.tolerance); t->Release(); }
    // 20x12 has mips of 10x6, 5x3, 2x1 and 1x1, none of which are a multiple of four
    snprintf(name, 64, "bc_oddmips_%s", b.name);
    if (want(name)) { g_seed = 99; reset(); auto t = bc_texture(b, 20, 12, 5, 2, false); show(name, t, b.tolerance); t->Release(); }
  }
  // Blocks that went through different kinds of copies must come back unchanged, down to the last bit
  for (auto &b : bcs) {
    snprintf(name, 64, "bc_exact_%s", b.name); if (!want(name)) continue;
    g_seed = 21; reset(); auto a = bc_texture(b, 36, 20, 4, 2, true), t = bc_texture(b, 36, 20, 4, 2, false); auto u = blocks(b.f, b.size, 15);
    D3D11_BOX box = { 4, 8, 0, 16, 20, 1 }; ctx->CopySubresourceRegion(t, 0, 20, 4, 0, a, 4, &box); ctx->CopySubresourceRegion(t, 5, 0, 0, 0, a, 1, nullptr); ctx->CopySubresourceRegion(t, 4, 24, 0, 0, t, 4, &box);
    D3D11_TEXTURE2D_DESC d = { 5, 3, 1, 1, b.size == 8 ? DXGI_FORMAT_R32G32_UINT : DXGI_FORMAT_R32G32B32A32_UINT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE }; D3D11_SUBRESOURCE_DATA sd = { u.data(), 5 * b.size }; ID3D11Texture2D *s = nullptr;
    CHECK(dev->CreateTexture2D(&d, &sd, &s)); ctx->CopySubresourceRegion(t, 0, 0, 8, 0, s, 0, nullptr); s->Release(); D3D11_BOX box2 = { 12, 4, 0, 20, 12, 1 }; ctx->UpdateSubresource(t, 4, &box2, u.data(), 3 * b.size, 0);
    t->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; CHECK(dev->CreateTexture2D(&d, nullptr, &s)); ctx->CopyResource(s, t); std::vector<float> out;
    for (UINT i = 0; i < 8; i++) { D3D11_MAPPED_SUBRESOURCE m = {}; CHECK(ctx->Map(s, i, D3D11_MAP_READ, 0, &m)); for (UINT y = 0; m.pData && y < bw(mip(20, i % 4)); y++) for (UINT x = 0; x < bw(mip(36, i % 4)) * b.size; x++) out.push_back(((uint8_t *)m.pData)[y * m.RowPitch + x]); ctx->Unmap(s, i); }
    record(name, out.size() / 4, 1, 0, 0, out.data()); a->Release(); t->Release(); s->Release();
  }
  for (int i : { 0, 4, 8, 10, 12 }) {
    const Bc &b = bcs[i];
    snprintf(name, 64, "bc_partial_%s", b.name);
    if (want(name)) {
      g_seed = 5; reset(); auto t = bc_texture(b, 32, 32, 3, 1, true); auto u = blocks(b.f, b.size, 6);
      D3D11_BOX box = { 8, 4, 0, 20, 12, 1 }; ctx->UpdateSubresource(t, 0, &box, u.data(), 3 * b.size, 0);
      D3D11_BOX box2 = { 4, 4, 0, 8, 8, 1 }; ctx->UpdateSubresource(t, 2, &box2, u.data(), b.size, 0); show(name, t, b.tolerance); t->Release();
    }
    snprintf(name, 64, "bc_copy_%s", b.name);
    if (want(name)) {
      g_seed = 6; reset(); auto s = bc_texture(b, 32, 32, 3, 1, true), t = bc_texture(b, 32, 32, 3, 1, true);
      D3D11_BOX box = { 4, 8, 0, 16, 20, 1 }; ctx->CopySubresourceRegion(t, 0, 16, 4, 0, s, 0, &box); ctx->CopySubresourceRegion(t, 1, 0, 0, 0, s, 1, nullptr);
      show(name, t, b.tolerance); t->Release(); s->Release();
    }
    // Written by the CPU through a staging texture, and by a deferred context
    snprintf(name, 64, "bc_staging_%s", b.name);
    if (want(name)) {
      g_seed = 8; reset(); auto t = bc_texture(b, 32, 32, 1, 1, true); auto u = blocks(b.f, b.size, 64);
      D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      ID3D11Texture2D *s = nullptr; CHECK(dev->CreateTexture2D(&d, nullptr, &s)); D3D11_MAPPED_SUBRESOURCE m = {}; CHECK(ctx->Map(s, 0, D3D11_MAP_WRITE, 0, &m));
      if (m.pData) for (int y = 0; y < 8; y++) memcpy((uint8_t *)m.pData + y * m.RowPitch, &u[y * 8 * b.size], 8 * b.size);
      ctx->Unmap(s, 0); ctx->CopyResource(t, s); show(name, t, b.tolerance); s->Release(); t->Release();
    }
    // Reads compressed blocks back, either through a staging texture or an uncompressed one, and shows
    // the result. Emulated formats get compressed again, so only blocks of a simple mode are used.
    for (int way = 0; way < 2; way++) {
      snprintf(name, 64, way ? "bc_touint_%s" : "bc_readback_%s", b.name); if (!want(name)) continue;
      g_seed = 9; reset(); auto u = blocks(b.f, b.size, 64, true); D3D11_TEXTURE2D_DESC d = { 32, 32, 1, 1, b.f, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE }; D3D11_SUBRESOURCE_DATA sd = { u.data(), 8 * b.size };
      ID3D11Texture2D *t = nullptr, *t2 = nullptr, *s = nullptr; CHECK(dev->CreateTexture2D(&d, &sd, &t)); CHECK(dev->CreateTexture2D(&d, nullptr, &t2));
      if (way) { d.Width = d.Height = 8; d.Format = b.size == 8 ? DXGI_FORMAT_R32G32_UINT : DXGI_FORMAT_R32G32B32A32_UINT; d.BindFlags |= D3D11_BIND_RENDER_TARGET; } else { d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; }
      CHECK(dev->CreateTexture2D(&d, nullptr, &s)); ctx->CopySubresourceRegion(s, 0, 0, 0, 0, t, 0, nullptr);
      if (way) ctx->CopySubresourceRegion(t2, 0, 0, 0, 0, s, 0, nullptr);
      else { D3D11_MAPPED_SUBRESOURCE m = {}; CHECK(ctx->Map(s, 0, D3D11_MAP_READ, 0, &m)); if (m.pData) ctx->UpdateSubresource(t2, 0, nullptr, m.pData, m.RowPitch, 0); ctx->Unmap(s, 0); }
      show(name, t2, 0.04f, 0.02f); t->Release(); t2->Release(); s->Release();
    }
    // Blocks produced by the GPU: uncompressed integer texture to compressed texture
    snprintf(name, 64, "bc_fromuint_%s", b.name);
    if (want(name)) {
      g_seed = 10; reset(); auto t = bc_texture(b, 32, 32, 1, 1, true); auto u = blocks(b.f, b.size, 64);
      D3D11_TEXTURE2D_DESC d = { 8, 8, 1, 1, b.size == 8 ? DXGI_FORMAT_R32G32_UINT : DXGI_FORMAT_R32G32B32A32_UINT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET };
      D3D11_SUBRESOURCE_DATA sd = { u.data(), 8 * b.size }; ID3D11Texture2D *s = nullptr; CHECK(dev->CreateTexture2D(&d, &sd, &s));
      ctx->CopySubresourceRegion(t, 0, 0, 0, 0, s, 0, nullptr); show(name, t, b.tolerance); s->Release(); t->Release();
    }
    snprintf(name, 64, "bc_3d_%s", b.name);
    if (want(name)) {
      g_seed = 11; reset(); auto u = blocks(b.f, b.size, 16 * 8); D3D11_TEXTURE3D_DESC d = { 16, 16, 8, 1, b.f, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
      D3D11_SUBRESOURCE_DATA sd = { u.data(), 4 * b.size, 16 * b.size }; ID3D11Texture3D *t = nullptr; CHECK(dev->CreateTexture3D(&d, &sd, &t)); ID3D11ShaderResourceView *v = nullptr;
      if (t) CHECK(dev->CreateShaderResourceView(t, nullptr, &v)); Target rt(16, 128, DXGI_FORMAT_R32G32B32A32_FLOAT); rt.bind(); rt.clear();
      ctx->VSSetShader(VS(vs_full), nullptr, 0); ctx->PSSetShader(PS(ps_load3d), nullptr, 0); ctx->PSSetShaderResources(1, 1, &v);
      for (int z = 0; z < 8; z++) { D3D11_VIEWPORT vp = { 0, z * 16.f, 16, 16, 0, 1 }; ctx->RSSetViewports(1, &vp); Constants c = Default; c.misc[2] = z * 16; c.misc[3] = z; constants(c); ctx->Draw(3, 0); }
      read(rt, name, b.tolerance); if (v) v->Release(); if (t) t->Release();
    }
  }
}

static void test_null() {
  if (want("null_pixel")) {
    reset(); Target t(17, 1, DXGI_FORMAT_R32G32B32A32_FLOAT); t.bind(); t.clear(9, 9, 9, 9); ctx->VSSetShader(VS(vs_full), nullptr, 0); ctx->PSSetShader(PS(ps_null), nullptr, 0);
    ctx->Draw(3, 0); read(t, "null_pixel", 0);
  }
  // Writes to unbound UAVs must not show up in any unbound resource
  if (want("null_compute")) {
    reset(); static ID3D11ComputeShader *cs; if (!cs) CHECK(dev->CreateComputeShader(cs_null, sizeof(cs_null), nullptr, &cs));
    ID3D11Buffer *b = buffer(nullptr, 17 * 16, D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16); ID3D11UnorderedAccessView *u; CHECK(dev->CreateUnorderedAccessView(b, nullptr, &u));
    ctx->CSSetShader(cs, nullptr, 0); ctx->CSSetUnorderedAccessViews(0, 1, &u, nullptr); for (int i = 0; i < 3; i++) ctx->Dispatch(1, 1, 1);
    D3D11_BUFFER_DESC d = { 17 * 16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ }; ID3D11Buffer *s; CHECK(dev->CreateBuffer(&d, nullptr, &s)); ctx->CopyResource(s, b);
    D3D11_MAPPED_SUBRESOURCE m = {}; CHECK(ctx->Map(s, 0, D3D11_MAP_READ, 0, &m)); if (m.pData) record("null_compute", 17, 1, 0, 0, (float *)m.pData); ctx->Unmap(s, 0); s->Release(); b->Release(); u->Release();
    reset(); Target t(17, 1, DXGI_FORMAT_R32G32B32A32_FLOAT); t.bind(); t.clear(9, 9, 9, 9); ctx->VSSetShader(VS(vs_full), nullptr, 0); ctx->PSSetShader(PS(ps_null), nullptr, 0);
    ctx->Draw(3, 0); read(t, "null_after_write", 0);
  }
  if (want("null_size_pixel")) {
    reset(); Target t(16, 1, DXGI_FORMAT_R32G32B32A32_FLOAT); t.bind(); t.clear(9, 9, 9, 9); D3D11_TEXTURE2D_DESC d = { 7, 5, 3, 2, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
    ID3D11Texture2D *tex; CHECK(dev->CreateTexture2D(&d, nullptr, &tex)); ID3D11ShaderResourceView *srv; CHECK(dev->CreateShaderResourceView(tex, nullptr, &srv)); ctx->PSSetShaderResources(0, 1, &srv);
    ctx->VSSetShader(VS(vs_full), nullptr, 0); ctx->PSSetShader(PS(ps_null_size), nullptr, 0); ctx->Draw(3, 0); read(t, "null_size_pixel", 0); tex->Release(); srv->Release();
  }
  if (want("null_size_compute")) {
    reset(); static ID3D11ComputeShader *cs; if (!cs) CHECK(dev->CreateComputeShader(cs_null_size, sizeof(cs_null_size), nullptr, &cs));
    ID3D11Buffer *b = buffer(nullptr, 7 * 16, D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16); ID3D11UnorderedAccessView *u; CHECK(dev->CreateUnorderedAccessView(b, nullptr, &u));
    ctx->CSSetShader(cs, nullptr, 0); ctx->CSSetUnorderedAccessViews(0, 1, &u, nullptr); ctx->Dispatch(1, 1, 1); D3D11_BUFFER_DESC d = { 7 * 16, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ }; ID3D11Buffer *s; CHECK(dev->CreateBuffer(&d, nullptr, &s)); ctx->CopyResource(s, b);
    D3D11_MAPPED_SUBRESOURCE m = {}; CHECK(ctx->Map(s, 0, D3D11_MAP_READ, 0, &m)); if (m.pData) record("null_size_compute", 7, 1, 0, 0, (float *)m.pData); ctx->Unmap(s, 0); s->Release(); b->Release(); u->Release();
  }
  // No vertex buffer: all attributes are zero, so nothing is drawn. No index buffer: all indices are zero.
  if (want("null_vertexbuffer")) {
    reset(); Target t(16, 16, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(0.2f, 0.4f, 0.6f, 1); vertices(quad()); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0);
    ctx->DrawIndexed(6, 0, 0); ID3D11Buffer *n = nullptr; UINT z = 0; ctx->IASetVertexBuffers(0, 1, &n, &z, &z); ctx->Draw(6, 0); read(t, "null_vertexbuffer", 0.002f);
  }
}

static void test_clip() {
  Constants c = Default; const float p0[4] = { 1, 0.5f, 0, 0.3f }, p1[4] = { -1, 0.7f, 0, 0.6f }; memcpy(c.c0, p0, 16); memcpy(c.c1, p1, 16);
  // Edge pixels may round differently, so a small share of them is allowed to be wrong
  auto run = [&](const char *name, ID3D11VertexShader *vs, ID3D11GeometryShader *gs, ID3D11PixelShader *ps, float w, UINT samples = 1, float share = 0.004f, float tolerance = 0.01f) {
    if (!want(name)) return;
    reset(); constants(c); Target t(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, samples); t.bind(); t.clear(0.1f, 0.1f, 0.1f, 0); auto q = quad();
    for (size_t i = 0; i < q.size(); i++) if (i == 1 || i == 3) for (auto &x : q[i].pos) x *= w; // perspective
    vertices(q); ctx->VSSetShader(vs, nullptr, 0); ctx->GSSetShader(gs, nullptr, 0); ctx->PSSetShader(ps, nullptr, 0); ctx->Draw(6, 0); read(t, name, tolerance, share);
  };
  run("clip_vs_undeclared", VS(vs_clip), nullptr, PS(ps_color), 1);
  run("clip_vs_declared", VS(vs_clip), nullptr, PS(ps_clip), 1);
  run("clip_vs_perspective", VS(vs_clip), nullptr, PS(ps_color), 3);
  run("clip_vs_six", VS(vs_clip6), nullptr, PS(ps_color), 1);
  run("clip_gs", VS(vs_pos), GS(gs_clip), PS(ps_color), 1);
  run("clip_msaa4", VS(vs_clip), nullptr, PS(ps_color), 1, 4, 0.05f, 0.02f);
  if (want("clip_tess")) {
    reset(); constants(c); static ID3D11HullShader *hs; static ID3D11DomainShader *ds; if (!hs) { CHECK(dev->CreateHullShader(hs_tri, sizeof(hs_tri), nullptr, &hs)); CHECK(dev->CreateDomainShader(ds_clip, sizeof(ds_clip), nullptr, &ds)); }
    Target t(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(0.1f, 0.1f, 0.1f, 0); vertices(quad()); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->HSSetShader(hs, nullptr, 0); ctx->DSSetShader(ds, nullptr, 0);
    ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST); ctx->Draw(6, 0); read(t, "clip_tess", 0.01f, 0.004f);
  }
  // No pixel shader at all: depth must only be written where the quad is not clipped
  if (want("clip_depthonly")) {
    reset(); constants(c); Target t(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM); D3D11_TEXTURE2D_DESC d = { 64, 64, 1, 1, DXGI_FORMAT_D32_FLOAT, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL };
    ID3D11Texture2D *z; ID3D11DepthStencilView *dsv; CHECK(dev->CreateTexture2D(&d, nullptr, &z)); CHECK(dev->CreateDepthStencilView(z, nullptr, &dsv)); ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1, 0);
    t.bind(dsv); t.clear(0.1f, 0.1f, 0.1f, 0); ctx->OMSetRenderTargets(0, nullptr, dsv); vertices(quad(1, 0.25f)); ctx->VSSetShader(VS(vs_clip), nullptr, 0); ctx->Draw(6, 0);
    t.bind(dsv); vertices(quad(1, 0.5f)); ctx->VSSetShader(VS(vs_pos), nullptr, 0); constants(Default); ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->Draw(6, 0); read(t, "clip_depthonly", 0.01f, 0.004f); z->Release(); dsv->Release();
  }
  // Triangles that are only partly behind a cull plane must be drawn completely
  static const struct { const char *name; float p[4]; } culls[] = { { "none", { 0, 0, 0, 1 } }, { "all", { 0, 0, 0, -1 } }, { "partial", { 1, 0, 0, 0.5f } }, { "one", { 1, -1, 0, -0.5f } } };
  char name[64];
  for (auto &k : culls) {
    memcpy(c.c0, k.p, 16); snprintf(name, 64, "cull_vs_%s", k.name); run(name, VS(vs_cull), nullptr, PS(ps_color), 1, 1, 0);
    snprintf(name, 64, "cull_gs_%s", k.name); run(name, VS(vs_pos), GS(gs_cull), PS(ps_color), 1, 1, 0);
  }
}

// Logic ops for integer render targets, with two targets of different formats
static void test_logic() {
  char name[64]; ID3D11Device1 *dev1 = nullptr; CHECK(dev->QueryInterface(&dev1)); if (!dev1) return;
  for (int op = 0; op < 19; op++) {
    int samples = op == 18 ? 4 : 1; if (op < 16) snprintf(name, 64, "logic_op%d", op); else snprintf(name, 64, "%s", op == 16 ? "logic_writemask" : op == 17 ? "logic_overlap" : "logic_msaa4"); if (!want(name)) continue;
    reset(); D3D11_BLEND_DESC1 b = {}; auto &r = b.RenderTarget[0]; r.LogicOpEnable = TRUE; r.LogicOp = op < 16 ? D3D11_LOGIC_OP(op) : D3D11_LOGIC_OP_XOR; r.RenderTargetWriteMask = op == 16 ? 10 : 15; r.SrcBlend = r.SrcBlendAlpha = D3D11_BLEND_ONE; r.DestBlend = r.DestBlendAlpha = D3D11_BLEND_ZERO; r.BlendOp = r.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    ID3D11BlendState1 *bs = nullptr; CHECK(dev1->CreateBlendState1(&b, &bs)); Target t0(32, 32, DXGI_FORMAT_R8G8B8A8_UINT), t1(32, 32, op & 1 ? DXGI_FORMAT_R32G32B32A32_UINT : DXGI_FORMAT_R16G16_UINT);
    ID3D11Texture2D *ms = nullptr; ID3D11RenderTargetView *msv = nullptr; if (samples > 1) { D3D11_TEXTURE2D_DESC d = { 32, 32, 1, 1, DXGI_FORMAT_R8G8B8A8_UINT, { 4, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE }; CHECK(dev->CreateTexture2D(&d, nullptr, &ms)); CHECK(dev->CreateRenderTargetView(ms, nullptr, &msv)); }
    t0.bind(); t0.clear(170, 85, 15, 240); t1.clear(43690, 21845, 255, 1); if (msv) { float c[4] = { 170, 85, 15, 240 }; ctx->ClearRenderTargetView(msv, c); } ID3D11RenderTargetView *v[2] = { msv ? msv : t0.rtv, msv ? nullptr : t1.rtv };
    ctx->OMSetRenderTargets(2, v, nullptr); ctx->OMSetBlendState(bs, nullptr, ~0u); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->PSSetShader(PS(ps_logic), nullptr, 0);
    if (op == 17) { auto m = quad(1); for (auto &k : quad(0.5f)) m.push_back(k); for (auto &k : quad(0.77f)) m.push_back(k); vertices(m); Constants c = Default; c.c0[0] = 3; constants(c); ctx->Draw(18, 0); }
    else for (int i = 0; i < 3; i++) { auto m = quad(1 - i * 0.3f); m[0].pos[0] += i * 0.17f; vertices(m); Constants c = Default; c.c0[0] = i * 2 + 3; constants(c); ctx->Draw(6, 0); }
    // Shown with a shader since these formats cannot be read directly
    ID3D11RenderTargetView *none = nullptr; ctx->OMSetRenderTargets(1, &none, nullptr); ctx->OMSetBlendState(nullptr, nullptr, ~0u); Target out(64, 32, DXGI_FORMAT_R32G32B32A32_FLOAT); out.bind(); out.clear();
    for (int i = 0; i < (ms ? 1 : 2); i++) { ID3D11ShaderResourceView *s = nullptr; CHECK(dev->CreateShaderResourceView(ms ? ms : i ? t1.tex : t0.tex, nullptr, &s)); D3D11_VIEWPORT vp = { i * 32.f, 0, 32, 32, 0, 1 }; ctx->RSSetViewports(1, &vp);
      // Position includes the viewport offset, so use a separate target for each half instead
      Target half(32, 32, DXGI_FORMAT_R32G32B32A32_FLOAT); half.bind(); half.clear(); ctx->VSSetShader(VS(vs_full), nullptr, 0); ctx->PSSetShader(ms ? PS(ps_logic_ms) : PS(ps_logic_show), nullptr, 0); ctx->PSSetShaderResources(ms ? 1 : 0, 1, &s); ctx->Draw(3, 0); ctx->CopySubresourceRegion(out.tex, 0, i * 32, 0, 0, half.tex, 0, nullptr); s->Release(); ID3D11ShaderResourceView *e = nullptr; ctx->PSSetShaderResources(ms ? 1 : 0, 1, &e); }
    read(out, name, 0); if (bs) bs->Release(); if (ms) { ms->Release(); msv->Release(); }
  }
  dev1->Release();
}

// Depth bounds are an extension that real drivers only expose through vendor libraries. The
// expected result is produced by drawing each stripe of constant depth separately.
struct __declspec(uuid("fd0bca13-5cb6-4c3a-987e-4750de2ca791")) VkExtContext : IUnknown {
  virtual void STDMETHODCALLTYPE f0() = 0; virtual void STDMETHODCALLTYPE f1() = 0; virtual void STDMETHODCALLTYPE f2() = 0; virtual void STDMETHODCALLTYPE f3() = 0;
  virtual void STDMETHODCALLTYPE SetDepthBoundsTest(BOOL enable, FLOAT lo, FLOAT hi) = 0;
};
static void test_depth_bounds() {
  const GUID iid = { 0xfd0bca13, 0x5cb6, 0x4c3a, { 0x98, 0x7e, 0x47, 0x50, 0xde, 0x2c, 0xa7, 0x91 } }; VkExtContext *ext = nullptr; ctx->QueryInterface(iid, (void **)&ext);
  for (int mode = 0; mode < 4; mode++) {
    static const char *names[] = { "depth_bounds", "depth_bounds_write", "depth_bounds_msaa4", "depth_bounds_d24s8" }; if (!want(names[mode])) continue;
    reset(); Target t(64, 32, DXGI_FORMAT_R8G8B8A8_UNORM, mode == 2 ? 4 : 1); D3D11_TEXTURE2D_DESC d = { 64, 32, 1, 1, mode == 3 ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_D32_FLOAT, { t.samples, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL };
    ID3D11Texture2D *z; ID3D11DepthStencilView *dsv; CHECK(dev->CreateTexture2D(&d, nullptr, &z)); CHECK(dev->CreateDepthStencilView(z, nullptr, &dsv)); ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1, 0); t.bind(dsv); t.clear(0.1f, 0.1f, 0.1f, 0);
    D3D11_DEPTH_STENCIL_DESC ds = { TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_ALWAYS }; ID3D11DepthStencilState *s0, *s1; CHECK(dev->CreateDepthStencilState(&ds, &s0)); ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK(mode == 1); CHECK(dev->CreateDepthStencilState(&ds, &s1));
    ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->OMSetDepthStencilState(s0, 0);
    for (int i = 0; i < 8; i++) { D3D11_VIEWPORT vp = { i * 8.f, 0, 8, 32, 0, 1 }; ctx->RSSetViewports(1, &vp); auto q = quad(1, i / 8.f + 0.05f, 0.5f); vertices(q); ctx->Draw(6, 0); }
    // The second draw sees depth values written by the first one
    ctx->OMSetDepthStencilState(s1, 0); const float bounds[3][3] = { { 0.2f, 0.7f, 0.9f }, { 0.5f, 0.95f, 0.1f }, { 0, 0.3f, 0.4f } }; float depth[8]; for (int i = 0; i < 8; i++) depth[i] = i / 8.f + 0.05f;
    for (int k = 0; k < 3; k++) {
      auto q = quad(1, bounds[k][2], 0.25f * k + 0.25f); vertices(q); auto y = [&](float h) { D3D11_VIEWPORT vp = { 0, k * 6.f, 64, h, 0, 1 }; ctx->RSSetViewports(1, &vp); };
      if (ext) { y(20); ext->SetDepthBoundsTest(TRUE, bounds[k][0], bounds[k][1]); ctx->Draw(6, 0); ext->SetDepthBoundsTest(FALSE, 0, 1); }
      else { D3D11_RASTERIZER_DESC r = { D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0, 0, TRUE, TRUE, TRUE, FALSE }; ID3D11RasterizerState *rs; CHECK(dev->CreateRasterizerState(&r, &rs)); ctx->RSSetState(rs); rs->Release(); y(20);
        for (int i = 0; i < 8; i++) for (int row = 0; row < 32; row++) { static float stored[8][32]; if (!k) stored[i][row] = depth[i]; if (stored[i][row] < bounds[k][0] || stored[i][row] > bounds[k][1]) continue;
          if (row < k * 6 || row >= k * 6 + 20) continue; D3D11_RECT sc = { i * 8, row, i * 8 + 8, row + 1 }; ctx->RSSetScissorRects(1, &sc); ctx->Draw(6, 0); if (mode == 1) stored[i][row] = bounds[k][2]; } rasterizer(D3D11_FILL_SOLID, D3D11_CULL_NONE); }
    }
    { D3D11_VIEWPORT vp = { 0, 30, 64, 2, 0, 1 }; ctx->RSSetViewports(1, &vp); auto q = quad(1, 0.5f, 1); vertices(q); ctx->Draw(6, 0); }
    read(t, names[mode], 0.012f); z->Release(); dsv->Release(); s0->Release(); s1->Release();
  }
  if (ext) ext->Release();
}

// Expected results, and the results of devices without support for doubles
static uint64_t bits(double v) { uint64_t r; memcpy(&r, &v, 8); return v != v ? 0x7ff8000000000000ull : r; }
static double real(uint64_t v) { double r; memcpy(&r, &v, 8); return r; }
static void cpu_double(const uint64_t *in, uint64_t *o) {
  double a = real(in[0]), b = real(in[1]), c = real(in[2]); uint32_t fb = uint32_t(in[3]), ib = uint32_t(in[3] >> 32); float f, g = float(a); memcpy(&f, &fb, 4); uint32_t gb; memcpy(&gb, &g, 4);
  o[0] = bits(a + b); o[1] = bits(a - b); o[2] = bits(a * b); o[3] = bits(a / b); double m = std::fma(a, b, c); if (m == 0 && c == 0 && a != 0 && b != 0) m = std::signbit(a) != std::signbit(b) ? -0.0 : 0.0; /* x87 loses the sign */ o[4] = bits(m); o[5] = bits(1.0 / a); o[6] = bits(a != a || b < a ? b : a); o[7] = bits(a != a || a < b ? b : a);
  o[8] = uint64_t(a < b) | uint64_t(a <= b) << 1 | uint64_t(a > b) << 2 | uint64_t(a >= b) << 3 | uint64_t(a == b) << 4 | uint64_t(a != b) << 5 | uint64_t(gb) << 32; o[9] = bits(f);
  o[10] = uint32_t(c != c ? 0 : c <= -2147483648.0 ? INT32_MIN : c >= 2147483647.0 ? INT32_MAX : int32_t(c)) | uint64_t(!(c > 0) ? 0 : c >= 4294967295.0 ? ~0u : uint32_t(c)) << 32;
  o[11] = bits(int32_t(ib)); o[12] = bits(ib); o[13] = bits(a < b ? -a : fabs(c)); o[14] = bits(a + c); o[15] = bits(b + a);
}
static void test_double() {
  D3D11_FEATURE_DATA_DOUBLES dbl = {}; dev->CheckFeatureSupport(D3D11_FEATURE_DOUBLES, &dbl, sizeof(dbl)); bool gpu = dbl.DoublePrecisionFloatShaderOps;
  if (want("double_math")) {
    reset(); const int n = 16384; std::vector<uint64_t> in(n * 4), out(n * 16), ref(n * 16); uint64_t s = 88172645463325252ull; auto rnd = [&] { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; };
    static const uint64_t special[] = { 0, 1ull << 63, 0x3ff0000000000000, 0xbff0000000000000, 0x7ff0000000000000, 0xfff0000000000000, 0x7ff8000000000000, 1, 0xfffffffffffff, 0x10000000000000, 0x7fefffffffffffff, 0x8000000000000001, 0x41dfffffffc00000, 0x41efffffffe00000, 0xc1e0000000000000, 0x4330000000000001 };
    auto make = [&](int i) -> uint64_t { uint64_t r = rnd(), m = r & 0xfffffffffffff, g = r & (1ull << 63); switch (i) { case 0: return r; case 1: return g | (1013 + (r >> 52) % 20) << 52 | m; case 2: return g | (1020 + (r >> 52) % 4) << 52 | (m & ~0ull << (r >> 54) % 53); case 3: return g | m >> (r >> 52) % 53; case 4: return g | (r >> 52) % 60 << 52 | m; default: return g | (1023 + (r >> 52) % 34) << 52 | m; } };
    for (int i = 0; i < n; i++) { if (i < 256) { in[i * 4] = special[i & 15]; in[i * 4 + 1] = special[i >> 4]; in[i * 4 + 2] = special[(i * 7 + 3 + (i >> 4)) & 15]; } else { for (int k = 0; k < 3; k++) in[i * 4 + k] = make((i / (k == 2 ? 36 : k ? 6 : 1)) % 6); if (i % 5 == 0) in[i * 4 + 2] = bits(-real(in[i * 4]) * real(in[i * 4 + 1])); if (i % 11 == 0) in[i * 4 + 1] = in[i * 4] ^ 1ull << 63 ^ (rnd() & 3); }
      uint64_t r = rnd(); if (!(r & 0x7f800000)) r |= 0x3f800000; in[i * 4 + 3] = r; cpu_double(&in[i * 4], &ref[i * 16]); }
    if (gpu) {
      static ID3D11ComputeShader *cs; if (!cs) CHECK(dev->CreateComputeShader(cs_double, sizeof(cs_double), nullptr, &cs)); ctx->CSSetShader(cs, nullptr, 0);
      ID3D11Buffer *ib = buffer(in.data(), UINT(in.size() * 8), D3D11_BIND_SHADER_RESOURCE, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS), *ob = buffer(nullptr, UINT(out.size() * 8), D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS), *rb;
      D3D11_SHADER_RESOURCE_VIEW_DESC sd = { DXGI_FORMAT_R32_TYPELESS, D3D11_SRV_DIMENSION_BUFFEREX }; sd.BufferEx = { 0, UINT(in.size() * 2), D3D11_BUFFEREX_SRV_FLAG_RAW }; D3D11_UNORDERED_ACCESS_VIEW_DESC ud = { DXGI_FORMAT_R32_TYPELESS, D3D11_UAV_DIMENSION_BUFFER }; ud.Buffer = { 0, UINT(out.size() * 2), D3D11_BUFFER_UAV_FLAG_RAW };
      ID3D11ShaderResourceView *sv; ID3D11UnorderedAccessView *uv; CHECK(dev->CreateShaderResourceView(ib, &sd, &sv)); CHECK(dev->CreateUnorderedAccessView(ob, &ud, &uv)); ctx->CSSetShaderResources(0, 1, &sv); ctx->CSSetUnorderedAccessViews(0, 1, &uv, nullptr); ctx->Dispatch(n / 64, 1, 1);
      D3D11_BUFFER_DESC bd = { UINT(out.size() * 8), D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ }; CHECK(dev->CreateBuffer(&bd, nullptr, &rb)); ctx->CopyResource(rb, ob); D3D11_MAPPED_SUBRESOURCE m; CHECK(ctx->Map(rb, 0, D3D11_MAP_READ, 0, &m)); memcpy(out.data(), m.pData, out.size() * 8); ctx->Unmap(rb, 0);
      ctx->ClearState(); ib->Release(); ob->Release(); rb->Release(); sv->Release(); uv->Release();
    } else out = ref;
    std::vector<float> rec(n * 16); int bad[16] = {};
    for (int i = 0; i < n * 16; i++) { auto fix = [&](uint64_t v) { if (i % 16 == 8) { uint32_t f = uint32_t(v >> 32); if ((f & 0x7fffffff) > 0x7f800000) f = 0x7fc00000; if (!(f & 0x7f800000)) f &= 0x80000000; return (v & 0xffffffff) | uint64_t(f) << 32; } if (i % 16 == 10) return v; if ((i % 16 == 6 || i % 16 == 7) && !(v << 1)) return uint64_t(0); return (v & ~(1ull << 63)) > 0x7ff0000000000000ull ? 0x7ff8000000000000ull : v; };
      uint64_t v = fix(out[i]), e = fix(ref[i]); if (v != e && bad[i % 16]++ < 2) printf("double op %d of %llx %llx %llx %llx: %llx, expected %llx\n", i % 16, (long long)in[i / 16 * 4], (long long)in[i / 16 * 4 + 1], (long long)in[i / 16 * 4 + 2], (long long)in[i / 16 * 4 + 3], (long long)v, (long long)e); rec[i] = v == e; }
    int total = 0; for (int k : bad) total += k; printf("doubles on the %s: %d of %d results wrong\n", gpu ? "GPU" : "CPU", total, n * 16); record("double_math", 16 * 32, n / 128, 0, 0, rec.data());
  }
  if (want("double_pixel")) {
    reset(); Target t(32, 32, DXGI_FORMAT_R32G32B32A32_FLOAT); t.bind(); t.clear();
    if (gpu) { ctx->VSSetShader(VS(vs_full), nullptr, 0); ctx->PSSetShader(PS(ps_double), nullptr, 0); ctx->Draw(3, 0); read(t, "double_pixel", 0.0001f); }
    else { std::vector<float> o(32 * 32 * 4); for (int i = 0; i < 1024; i++) { double cx = -0.743643887037151 + double(i % 32 + 0.5f - 16) * 1e-12, cy = 0.131825904205330 + double(i / 32 + 0.5f - 16) * 1e-12, zx = 0, zy = 0; unsigned k = 0; for (; k < 400; k++) { double x = zx * zx, y = zy * zy; if (x + y > 4) break; double ny = 2 * zx * zy + cy; zx = x - y + cx; zy = ny; } o[i * 4] = k / 400.f; o[i * 4 + 1] = float(zx - cx); o[i * 4 + 3] = 1; } record("double_pixel", 32, 32, 0.0001f, 0, o.data()); }
  }
}

static void test_gs_strip() {
  char name[64]; const float c[2][4] = { { 1, 0, 0, 0 }, { 0, 0, 0, 0 } };
  for (int mode = 0; mode < 7; mode++) {
    static const char *names[] = { "gs_strip_fill", "gs_strip_cullback", "gs_strip_cullfront", "gs_strip_wire", "gs_strip_wire_cullback", "gs_strip_wire_cullfront", "gs_strip_lines" };
    snprintf(name, 64, "%s", names[mode]); if (!want(name)) continue;
    bool wire = mode >= 3 && mode < 6; D3D11_CULL_MODE cull = mode == 6 || mode % 3 == 0 ? D3D11_CULL_NONE : mode % 3 == 1 ? D3D11_CULL_BACK : D3D11_CULL_FRONT;
    reset(); rasterizer(wire ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID, cull); Target t(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(0.1f, 0.1f, 0.1f, 0); vertices(quad(0.8f)); ID3D11Buffer *b = buffer(c[wire], 16, D3D11_BIND_CONSTANT_BUFFER);
    ctx->GSSetConstantBuffers(0, 1, &b); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->GSSetShader(mode == 6 ? GS(gs_lines) : GS(gs_strip), nullptr, 0); ctx->PSSetShader(PS(ps_strip), nullptr, 0); ctx->Draw(6, 0);
    read(t, name, 0.03f, wire ? 0.08f : mode == 6 ? 0.03f : 0.004f); b->Release(); // lines may differ by one pixel, like native wireframe
  }
}

static void test_raster() {
  char name[64]; static const char *cn[] = { "", "none", "front", "back" };
  auto mesh = quad(0.8f); mesh.push_back({ { -0.1f, 0.5f, 0, 1 }, { 1, 1, 1, 1 } }); mesh.push_back({ { -0.5f, -0.3f, 0, 1 }, { 1, 1, 1, 1 } }); mesh.push_back({ { 0.4f, -0.1f, 0, 1 }, { 1, 1, 1, 1 } });
  for (int cull = 1; cull <= 3; cull++) for (int ccw = 0; ccw < 2; ccw++) for (int fill = 2; fill <= 3; fill++) {
    snprintf(name, 64, "%s_cull%s_%s", fill == 2 ? "wire" : "solid", cn[cull], ccw ? "ccw" : "cw"); if (!want(name)) continue;
    reset(); rasterizer((D3D11_FILL_MODE)fill, (D3D11_CULL_MODE)cull, ccw); Target t(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(0.1f, 0.1f, 0.1f, 0); vertices(mesh);
    ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->Draw(9, 0); read(t, name, 0.05f, fill == 2 ? 0.02f : 0.002f);
  }
  if (want("wire_flat_primid")) {
    reset(); rasterizer(D3D11_FILL_WIREFRAME, D3D11_CULL_NONE); Target t(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(0.1f, 0.1f, 0.1f, 0); vertices(quad(0.8f));
    ctx->VSSetShader(VS(vs_flat), nullptr, 0); ctx->PSSetShader(PS(ps_flat), nullptr, 0); ctx->Draw(6, 0); read(t, "wire_flat_primid", 0.02f, 0.02f);
  }
  if (want("wire_clip")) {
    reset(); Constants c = Default; const float p0[4] = { 1, 0.5f, 0, 0.3f }; memcpy(c.c0, p0, 16); constants(c); rasterizer(D3D11_FILL_WIREFRAME, D3D11_CULL_NONE); Target t(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(0.1f, 0.1f, 0.1f, 0); vertices(quad(0.8f));
    ctx->VSSetShader(VS(vs_clip), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->Draw(6, 0); read(t, "wire_clip", 0.05f, 0.02f);
  }
  if (want("depthclip_off")) for (int clip = 0; clip < 2; clip++) {
    reset(); rasterizer(D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, clip); Target t(16, 16, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(0.1f, 0.1f, 0.1f, 0); vertices(quad(0.8f, 1.5f));
    ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->Draw(6, 0); read(t, clip ? "depthclip_on" : "depthclip_off", 0.01f);
  }
  if (want("viewport_gs")) {
    reset(); Target t(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(0.1f, 0.1f, 0.1f, 0); vertices(quad(0.8f)); D3D11_VIEWPORT vp[4]; for (int i = 0; i < 4; i++) vp[i] = { (i & 1) * 32.f, (i >> 1) * 32.f, 32, 32, 0, 1 };
    ctx->RSSetViewports(4, vp); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->GSSetShader(GS(gs_viewport), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->Draw(6, 0); read(t, "viewport_gs", 0.01f);
  }
  // Overlapping viewports with different sizes, scissor rects and depth ranges. Number 5 is not set, number 6 is out of range.
  for (int mode = 0; mode < 5; mode++) {
    static const char *names[] = { "viewport_index", "viewport_scissor", "viewport_depth", "viewport_msaa4", "viewport_shadow" }; if (!want(names[mode])) continue;
    reset(); Target t(64, 64, DXGI_FORMAT_R8G8B8A8_UNORM, mode == 3 ? 4 : 1); D3D11_TEXTURE2D_DESC d = { 64, 64, 1, 1, DXGI_FORMAT_D32_FLOAT, { t.samples, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL };
    ID3D11Texture2D *z; ID3D11DepthStencilView *dsv; CHECK(dev->CreateTexture2D(&d, nullptr, &z)); CHECK(dev->CreateDepthStencilView(z, nullptr, &dsv)); ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1, 0);
    t.bind(dsv); t.clear(0.1f, 0.1f, 0.1f, 0); auto q = quad(0.9f, 0.3f); q[1].pos[2] = q[3].pos[2] = mode == 2 ? 1.4f : 0.8f; q[2].pos[2] = q[5].pos[2] = mode == 2 ? -0.3f : 0.1f; vertices(q);
    D3D11_VIEWPORT vp[5] = { { 2, 3, 30, 20, 0, 1 }, { 20, 10, 40, 50, 0.2f, 0.6f }, { 40, -8, 40, 30, 0, 0.5f }, { 5, 30, 17, 31, 0.5f, 1 }, { 10.5f, 20.25f, 24.5f, 12.5f, 0.1f, 0.2f } }; ctx->RSSetViewports(5, vp);
    D3D11_RASTERIZER_DESC r = { D3D11_FILL_SOLID, D3D11_CULL_BACK, FALSE, 0, 0, 0, TRUE, mode == 1, TRUE, FALSE }; ID3D11RasterizerState *rs; CHECK(dev->CreateRasterizerState(&r, &rs)); ctx->RSSetState(rs); rs->Release();
    D3D11_RECT sc[5] = { { 4, 8, 20, 40 }, { 0, 0, 64, 64 }, { 50, 2, 60, 12 }, { 0, 0, 10, 64 }, { 0, 0, 0, 0 } }; if (mode == 1) ctx->RSSetScissorRects(5, sc);
    ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->GSSetShader(GS(gs_viewport_index), nullptr, 0); ctx->PSSetShader(mode == 4 ? nullptr : PS(ps_viewport_index), nullptr, 0); if (mode == 4) ctx->OMSetRenderTargets(0, nullptr, dsv); ctx->Draw(6, 0);
    if (mode == 4) { t.bind(dsv); ctx->GSSetShader(nullptr, nullptr, 0); for (int i = 0; i < 8; i++) { auto f = quad(1, 0.9f - i * 0.1f, i / 8.f); vertices(f); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->Draw(6, 0); } }
    read(t, names[mode], 0.012f, mode == 3 ? 0.012f : 0.004f); z->Release(); dsv->Release();
  }
  if (want("layer_gs")) {
    reset(); Target t(32, 32, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 2); t.bind(); t.clear(0.1f, 0.1f, 0.1f, 0); vertices(quad(0.8f));
    ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->GSSetShader(GS(gs_layer), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->Draw(6, 0); read(t, "layer_gs_0", 0.01f); read(t, "layer_gs_1", 0.01f, 0, 1);
  }
}

static void test_input() {
  char name[64];
  for (UINT step = 0; step < 4; step++) {
    snprintf(name, 64, "instance_step%u", step); if (!want(name)) continue;
    reset(); D3D11_INPUT_ELEMENT_DESC e = { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, step }; ID3D11InputLayout *il = nullptr; CHECK(dev->CreateInputLayout(&e, 1, vs_inst, sizeof(vs_inst), &il));
    float col[8][4]; for (int i = 0; i < 8; i++) { col[i][0] = (i & 1); col[i][1] = (i >> 1 & 1); col[i][2] = (i >> 2 & 1); col[i][3] = (i + 1) / 8.f; }
    ID3D11Buffer *b = buffer(col, sizeof(col), D3D11_BIND_VERTEX_BUFFER); UINT stride = 16, offset = 0; ctx->IASetVertexBuffers(0, 1, &b, &stride, &offset); ctx->IASetInputLayout(il); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    Target t(32, 4, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(); ctx->VSSetShader(VS(vs_inst), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->DrawInstanced(4, 8, 0, 0); read(t, name, 0.01f); b->Release(); if (il) il->Release();
  }
  // The start instance selects the first element before the step rate is applied. Variant 3 uses an indirect draw.
  for (UINT step = 0; step < 4; step++) for (int variant = 1; variant < 4; variant++) {
    snprintf(name, 64, "instance_step%u_%s", step, variant == 1 ? "start" : variant == 2 ? "formats" : "indirect"); if (!want(name)) continue;
    reset(); ID3D11InputLayout *il = nullptr; uint8_t data[1024]; g_seed = 5; for (auto &x : data) x = uint8_t(rnd() >> 9); for (int i = 0; i < 12; i++) { float f[4] = { (i & 1) * 1.f, (i >> 1 & 1) * 1.f, (i >> 2 & 1) * 1.f, (i + 1) / 16.f }; memcpy(data + 16 + i * 48, f, 16); }
    if (variant == 2) {
      auto el = [&](const char *n, DXGI_FORMAT f, UINT o) { return D3D11_INPUT_ELEMENT_DESC { n, 0, f, 1, o, D3D11_INPUT_PER_INSTANCE_DATA, step }; };
      D3D11_INPUT_ELEMENT_DESC e[] = { el("A", DXGI_FORMAT_R8G8B8A8_UNORM, 16), el("B", DXGI_FORMAT_R16G16B16A16_SNORM, 20), el("C", DXGI_FORMAT_R16G16_UNORM, 28), el("D", DXGI_FORMAT_R8G8B8A8_UINT, 32), el("E", DXGI_FORMAT_R32G32B32_FLOAT, 0), el("F", DXGI_FORMAT_R10G10B10A2_UNORM, 36), el("G", DXGI_FORMAT_R16G16_SINT, 40), el("H", DXGI_FORMAT_B8G8R8A8_UNORM, 44), el("I", DXGI_FORMAT_R16_UNORM, 46) };
      CHECK(dev->CreateInputLayout(e, 9, vs_inst_formats, sizeof(vs_inst_formats), &il));
    } else { D3D11_INPUT_ELEMENT_DESC e = { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, step }; CHECK(dev->CreateInputLayout(&e, 1, vs_inst, sizeof(vs_inst), &il)); }
    // The buffer ends early, so that the last instances read zero
    ID3D11Buffer *b = buffer(data, 48 * 9, D3D11_BIND_VERTEX_BUFFER); UINT stride = 48, offset = variant == 2 ? 48 : 0; ctx->IASetVertexBuffers(1, 1, &b, &stride, &offset); ctx->IASetInputLayout(il); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    for (int i = 0; variant == 2 && i < 9; i++) { float f[3] = { i * 0.3f, i * 0.07f, -i * 0.11f }; D3D11_BOX box = { UINT(i * 48), 0, 0, UINT(i * 48 + 12), 1, 1 }; ctx->UpdateSubresource(b, 0, &box, f, 0, 0); }
    Target t(32, 4, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(); ctx->VSSetShader(variant == 2 ? VS(vs_inst_formats) : VS(vs_inst), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0);
    if (variant == 3) { UINT args[] = { 4, 8, 0, 2 }; ID3D11Buffer *a = buffer(args, 16, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS); ctx->DrawInstancedIndirect(a, 0); a->Release(); } else ctx->DrawInstanced(4, 8, 0, step ? 7 : 2);
    read(t, name, 0.015f); b->Release(); if (il) il->Release();
  }
  static const struct { const char *name; float c[4]; } borders[] = { { "black", { 0, 0, 0, 1 } }, { "clear", { 0, 0, 0, 0 } }, { "white", { 1, 1, 1, 1 } }, { "custom", { 0.2f, 0.5f, 0.8f, 0.6f } } };
  for (auto &k : borders) {
    snprintf(name, 64, "border_%s", k.name); if (!want(name)) continue;
    reset(); uint32_t px[16]; for (auto &p : px) p = 0xff4080c0; D3D11_TEXTURE2D_DESC d = { 4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE }; D3D11_SUBRESOURCE_DATA sd = { px, 16 };
    ID3D11Texture2D *t; CHECK(dev->CreateTexture2D(&d, &sd, &t)); D3D11_SHADER_RESOURCE_VIEW_DESC v = { d.Format, D3D11_SRV_DIMENSION_TEXTURE2DARRAY }; v.Texture2DArray = { 0, 1, 0, 1 }; ID3D11ShaderResourceView *srv; CHECK(dev->CreateShaderResourceView(t, &v, &srv));
    D3D11_SAMPLER_DESC s = { D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_BORDER, D3D11_TEXTURE_ADDRESS_BORDER, D3D11_TEXTURE_ADDRESS_BORDER, 0, 1, D3D11_COMPARISON_NEVER, { k.c[0], k.c[1], k.c[2], k.c[3] }, 0, 1000 }; ID3D11SamplerState *ss; CHECK(dev->CreateSamplerState(&s, &ss));
    Target rt(32, 32, DXGI_FORMAT_R8G8B8A8_UNORM); rt.bind(); rt.clear(); Constants c = Default; c.misc[0] = 2; c.misc[1] = 0.5f; constants(c); ctx->VSSetShader(VS(vs_full), nullptr, 0); ctx->PSSetShader(PS(ps_sample), nullptr, 0);
    ctx->PSSetShaderResources(0, 1, &srv); ctx->PSSetSamplers(0, 1, &ss); ctx->Draw(3, 0); read(rt, name, 0.01f); srv->Release(); t->Release(); ss->Release();
  }
  if (want("streamout")) {
    reset(); D3D11_SO_DECLARATION_ENTRY so[] = { { 0, "SV_Position", 0, 0, 4, 0 }, { 0, "COLOR", 0, 0, 4, 0 } }; UINT stride = 32, offset = 0; ID3D11GeometryShader *gs = nullptr; CHECK(dev->CreateGeometryShaderWithStreamOutput(gs_so, sizeof(gs_so), so, 2, &stride, 1, 0, nullptr, &gs));
    ID3D11Buffer *b = buffer(nullptr, 6 * 32, D3D11_BIND_STREAM_OUTPUT); Target t(16, 16, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(); vertices(quad(0.25f)); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->GSSetShader(gs, nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0);
    ctx->SOSetTargets(1, &b, &offset); ctx->Draw(6, 0); ID3D11Buffer *n = nullptr; ctx->SOSetTargets(1, &n, &offset); D3D11_BUFFER_DESC d = { 6 * 32, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ }; ID3D11Buffer *s; CHECK(dev->CreateBuffer(&d, nullptr, &s)); ctx->CopyResource(s, b);
    D3D11_MAPPED_SUBRESOURCE m = {}; CHECK(ctx->Map(s, 0, D3D11_MAP_READ, 0, &m)); if (m.pData) record("streamout", 12, 1, 1e-5f, 0, (float *)m.pData); ctx->Unmap(s, 0); read(t, "streamout_raster", 0.01f); s->Release(); b->Release(); if (gs) gs->Release();
  }
  // Vertex shader output that gets captured without a geometry shader
  for (int raster = 0; raster < 2; raster++) {
    snprintf(name, 64, "streamout_vs%s", raster ? "_raster" : ""); if (!want(name)) continue;
    reset(); D3D11_SO_DECLARATION_ENTRY so[] = { { 0, "COLOR", 0, 1, 2, 0 }, { 0, "SV_Position", 0, 0, 3, 0 } }; UINT stride = 20, offset = 0; ID3D11GeometryShader *gs = nullptr; CHECK(dev->CreateGeometryShaderWithStreamOutput(vs_pos, sizeof(vs_pos), so, 2, &stride, 1, raster ? 0 : D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &gs));
    ID3D11Buffer *b = buffer(nullptr, 240, D3D11_BIND_STREAM_OUTPUT); Target t(16, 16, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(); decltype(quad(1)) v; for (int i = 0; i < 12; i++) v.push_back({ { (i * 5 % 16 + 0.5f) / 8 - 1, (i + 2.5f) / 8 - 1, 0.5f, 1 }, { i / 12.f, 1 - i / 12.f, 0.5f, 1 } });
    vertices(v); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->GSSetShader(gs, nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0); ctx->SOSetTargets(1, &b, &offset);
    ctx->Draw(12, 0); ID3D11Buffer *n = nullptr; ctx->SOSetTargets(1, &n, &offset); D3D11_BUFFER_DESC d = { 240, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ }; ID3D11Buffer *s; CHECK(dev->CreateBuffer(&d, nullptr, &s)); ctx->CopyResource(s, b);
    D3D11_MAPPED_SUBRESOURCE m = {}; CHECK(ctx->Map(s, 0, D3D11_MAP_READ, 0, &m)); if (m.pData) record(name, 15, 1, 1e-5f, 0, (float *)m.pData); ctx->Unmap(s, 0); snprintf(name, 64, "streamout_vs%s_image", raster ? "_raster" : ""); read(t, name, 0.01f); s->Release(); b->Release(); if (gs) gs->Release();
  }
  // Two streams without rasterization, and one stream with many varyings
  if (want("streamout_varyings")) {
    reset(); D3D11_SO_DECLARATION_ENTRY so[12]; UINT stride = 0, offset = 0; for (UINT i = 0; i < 12; i++) { so[i] = { 0, "TEXCOORD", i, BYTE(i % 3), BYTE(1 + i % 2), 0 }; stride += 4 + i % 2 * 4; }
    ID3D11GeometryShader *gs = nullptr; CHECK(dev->CreateGeometryShaderWithStreamOutput(gs_so_many, sizeof(gs_so_many), so, 12, &stride, 1, 0, nullptr, &gs)); ID3D11Buffer *b = buffer(nullptr, 6 * stride, D3D11_BIND_STREAM_OUTPUT); Target t(16, 16, DXGI_FORMAT_R32G32B32A32_FLOAT); t.bind(); t.clear();
    vertices(quad(0.75f)); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->GSSetShader(gs, nullptr, 0); ctx->PSSetShader(PS(ps_so_many), nullptr, 0); ctx->SOSetTargets(1, &b, &offset); ctx->Draw(6, 0); ID3D11Buffer *n = nullptr; ctx->SOSetTargets(1, &n, &offset);
    D3D11_BUFFER_DESC d = { 6 * stride, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ }; ID3D11Buffer *s; CHECK(dev->CreateBuffer(&d, nullptr, &s)); ctx->CopyResource(s, b); D3D11_MAPPED_SUBRESOURCE m = {}; CHECK(ctx->Map(s, 0, D3D11_MAP_READ, 0, &m)); if (m.pData) record("streamout_varyings", 6 * stride / 16, 1, 1e-4f, 0, (float *)m.pData);
    ctx->Unmap(s, 0); read(t, "streamout_varyings_image", 1e-3f, 0.02f); s->Release(); b->Release(); if (gs) gs->Release();
  }
  // Only values that do not depend on vertex caches or clipping. The vertex shader count is clamped for that reason.
  if (want("query_statistics")) {
    reset(); D3D11_QUERY_DESC q = { D3D11_QUERY_PIPELINE_STATISTICS, 0 }; ID3D11Query *o; CHECK(dev->CreateQuery(&q, &o)); Target t(32, 32, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(); vertices(quad(0.5f)); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0);
    static ID3D11ComputeShader *cs; if (!cs) CHECK(dev->CreateComputeShader(cs_count, sizeof(cs_count), nullptr, &cs)); ctx->CSSetShader(cs, nullptr, 0); ID3D11Buffer *ub = buffer(nullptr, 64, D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16); ID3D11UnorderedAccessView *u; CHECK(dev->CreateUnorderedAccessView(ub, nullptr, &u)); ctx->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
    ctx->Draw(6, 0); ctx->Begin(o); ctx->Draw(6, 0); ctx->DrawInstanced(3, 5, 0, 0); ctx->GSSetShader(GS(gs_so), nullptr, 0); ctx->Draw(6, 0); ctx->GSSetShader(nullptr, nullptr, 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); ctx->Draw(5, 0); ctx->Dispatch(3, 2, 1); ctx->End(o); ctx->Draw(6, 0); ctx->Dispatch(1, 1, 1);
    D3D11_QUERY_DATA_PIPELINE_STATISTICS n = {}; while (ctx->GetData(o, &n, sizeof(n), 0) == S_FALSE) Sleep(1); printf("statistics: ia %d/%d vs %d gs %d/%d c %d/%d ps %d cs %d\n", (int)n.IAVertices, (int)n.IAPrimitives, (int)n.VSInvocations, (int)n.GSInvocations, (int)n.GSPrimitives, (int)n.CInvocations, (int)n.CPrimitives, (int)n.PSInvocations, (int)n.CSInvocations);
    float r[8] = { (float)n.IAVertices, (float)n.IAPrimitives, n.VSInvocations > 0 && n.VSInvocations <= n.IAVertices, (float)n.GSInvocations, (float)n.CInvocations, (float)n.CSInvocations }; record("query_statistics", 2, 1, 0, 0, r); o->Release(); ub->Release(); u->Release();
  }
  if (want("query_occlusion")) {
    reset(); D3D11_QUERY_DESC q = { D3D11_QUERY_OCCLUSION, 0 }; ID3D11Query *o; CHECK(dev->CreateQuery(&q, &o)); Target t(32, 32, DXGI_FORMAT_R8G8B8A8_UNORM); t.bind(); t.clear(); vertices(quad(0.5f)); ctx->VSSetShader(VS(vs_pos), nullptr, 0); ctx->PSSetShader(PS(ps_color), nullptr, 0);
    ctx->Begin(o); ctx->Draw(6, 0); ctx->End(o); UINT64 n = 0; while (ctx->GetData(o, &n, 8, 0) == S_FALSE) Sleep(1); float r[4] = { (float)n }; record("query_occlusion", 1, 1, 0, 0, r); o->Release();
  }
}

int main(int argc, char **argv) {
  if (!open_results(argc, argv)) return 2;
  // Load the display driver first. Some Wine builds deadlock if that happens while they initialize Vulkan.
  GetDesktopWindow(); GetSystemMetrics(SM_CXSCREEN);
  bool warp = argc > 3 && !strcmp(argv[3], "warp"); if (g_filter && !*g_filter) g_filter = nullptr;
  D3D_FEATURE_LEVEL want_fl = D3D_FEATURE_LEVEL_11_0, fl = {};
  HRESULT hr = D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &want_fl, 1, D3D11_SDK_VERSION, &dev, &fl, &ctx);
  if (FAILED(hr)) { printf("D3D11CreateDevice failed: 0x%08lx\n", (unsigned long)hr); return 1; }
  D3D11_FEATURE_DATA_D3D11_OPTIONS opt = {}; dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &opt, sizeof(opt)); D3D11_FEATURE_DATA_DOUBLES dbl = {}; dev->CheckFeatureSupport(D3D11_FEATURE_DOUBLES, &dbl, sizeof(dbl));
  printf("feature level %x, logic op %d, doubles %d\n", fl, opt.OutputMergerLogicOp, dbl.DoublePrecisionFloatShaderOps);
  cb = buffer(&Default, sizeof(Constants), D3D11_BIND_CONSTANT_BUFFER);
  test_dual(); test_null(); test_clip(); test_gs_strip(); test_logic(); test_depth_bounds(); test_double(); test_raster(); test_input(); test_bc();
  printf("%d results, %d failed calls\n", g_count, errors); fclose(g_file); fflush(stdout);
  ExitProcess(errors ? 1 : 0);
}
