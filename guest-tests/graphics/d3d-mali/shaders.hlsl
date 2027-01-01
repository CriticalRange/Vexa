// Compiled ahead of time by build.py, so that no D3D compiler is needed on the device.
// Each "//@ name profile" line declares an entry point.
struct VP { float4 pos : SV_Position; float4 c : COLOR0; };
cbuffer CB : register(b0) { float4 c0; float4 c1; float4 off; float4 misc; };

//@ vs_full vs_5_0
float4 vs_full(uint id : SV_VertexID) : SV_Position {
  return float4(float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0, 1);
}
//@ vs_pos vs_5_0
VP vs_pos(float4 pos : POSITION, float4 c : COLOR) { VP o; o.pos = float4(pos.xyz * off.w + off.xyz * pos.w, pos.w); o.c = c; return o; }
//@ ps_color ps_5_0
float4 ps_color(VP i) : SV_Target { return i.c; }
struct VF { float4 pos : SV_Position; nointerpolation float4 c : COLOR0; };
//@ vs_flat vs_5_0
VF vs_flat(float4 pos : POSITION, float4 c : COLOR) { VF o; o.pos = pos; o.c = c; return o; }
//@ ps_flat ps_5_0
float4 ps_flat(VF i, uint prim : SV_PrimitiveID) : SV_Target { return i.c + float4(0, 0, prim * 0.125, 0); }

// Dual-source blending. Colors vary over the target, and reach outside of 0..1.
struct Dual { float4 a : SV_Target0; float4 b : SV_Target1; };
//@ ps_dual ps_5_0
Dual ps_dual(float4 p : SV_Position) {
  Dual o; float2 t = p.xy / 32.0;
  o.a = c0 * float4(t.x, t.y, 1 - t.x, 0.25 + 0.5 * t.y);
  o.b = c1 * float4(t.y, 1 - t.x, t.x, 1 - 0.75 * t.y);
  return o;
}
//@ ps_const ps_5_0
float4 ps_const() : SV_Target { return c0; }

// Texture reads
Texture2DArray<float4> t2da : register(t0);
Texture3D<float4> t3d : register(t1);
SamplerState s0 : register(s0);
//@ ps_load2d ps_5_0
float4 ps_load2d(float4 p : SV_Position) : SV_Target { return t2da.Load(int4(p.xy - misc.yz, misc.w, misc.x)); }
//@ ps_load3d ps_5_0
float4 ps_load3d(float4 p : SV_Position) : SV_Target { return t3d.Load(int4(p.xy - misc.yz, misc.w, misc.x)); }
//@ ps_sample ps_5_0
float4 ps_sample(float4 p : SV_Position) : SV_Target { return t2da.SampleLevel(s0, float3(p.xy / 32.0 * misc.x - misc.y, misc.w), misc.z); }

// Unbound resources
Texture1D<float4> n1d : register(t10); Texture2D<float4> n2d : register(t11); Texture3D<float4> n3d : register(t12);
TextureCube<float4> ncube : register(t13); Texture2DMS<float4> nms : register(t14); Buffer<float4> nbuf : register(t15);
StructuredBuffer<float4> nstr : register(t16); ByteAddressBuffer nraw : register(t17); Texture2DArray<float4> n2da : register(t18);
Texture2D<uint4> nuint : register(t19); Texture1DArray<float4> n1da : register(t20); TextureCubeArray<float4> ncubea : register(t21);
Texture2D<float> ndepth : register(t22); Buffer<uint> nubuf : register(t23); Texture2DMSArray<float4> nmsa : register(t24);
SamplerComparisonState scmp : register(s5);
cbuffer NCB : register(b5) { float4 ncb[16]; };
float4 null_read(uint i) {
  switch (i) {
    case 0: return n1d.Load(int2(0, 0)); case 1: return n2d.Load(int3(0, 0, 0)); case 2: return n3d.Load(int4(0, 0, 0, 0));
    case 3: return ncube.SampleLevel(s0, float3(1, 0, 0), 0); case 4: return nms.Load(int2(0, 0), 0); case 5: return nbuf.Load(0);
    case 6: return nstr[3]; case 7: return asfloat(nraw.Load4(16)); case 8: return n2da.Load(int4(0, 0, 0, 0));
    case 9: return nuint.Load(int3(0, 0, 0)); case 10: return n1da.Load(int3(0, 0, 0)); case 11: return ncubea.SampleLevel(s0, float4(1, 0, 0, 0), 0);
    case 12: return ndepth.Load(int3(0, 0, 0)); case 13: return nubuf.Load(0); case 14: return ncb[i & 15];
    case 15: return n2d.SampleLevel(s0, float2(0.5, 0.5), 0); case 16: return nmsa.Load(int3(0, 0, 0), 0);
  }
  return 1;
}
//@ ps_null ps_5_0
float4 ps_null(float4 p : SV_Position) : SV_Target { return null_read(uint(p.x)) + float4(0, 0, 0, 0.5); }
RWTexture2D<float4> nu2d : register(u1); RWBuffer<uint> nubufw : register(u2); RWByteAddressBuffer nurw : register(u3);
RWTexture3D<float4> nu3d : register(u4); RWStructuredBuffer<float4> nustr : register(u5); RWTexture2DArray<float4> nu2da : register(u6);
RWTexture2D<uint> nuuint : register(u7);
RWStructuredBuffer<float4> result : register(u0);
//@ cs_null cs_5_0
[numthreads(1, 1, 1)] void cs_null() {
  nu2d[uint2(0, 0)] = 0.5; nubufw[0] = 77; nurw.Store4(0, uint4(1, 2, 3, 4)); nu3d[uint3(0, 0, 0)] = 0.25; nustr[0] = 3.0;
  nu2da[uint3(0, 0, 0)] = 0.75; nuuint[uint2(0, 0)] = 5;
  for (uint i = 0; i < 17; i++) result[i] = null_read(i) + float4(0, 0, 0, 0.5);
}

// Size queries. Unbound resources must report zero for everything.
float4 null_size(uint i) {
  uint w = 0, h = 0, d = 0, n = 0;
  switch (i) {
    case 0: n1d.GetDimensions(0, w, n); break; case 1: n2d.GetDimensions(0, w, h, n); break; case 2: n3d.GetDimensions(0, w, h, d, n); break;
    case 3: ncube.GetDimensions(0, w, h, n); break; case 4: nms.GetDimensions(w, h, n); break; case 5: nbuf.GetDimensions(w); break;
    case 6: nstr.GetDimensions(w, h); break; case 7: nraw.GetDimensions(w); break; case 8: n2da.GetDimensions(0, w, h, d, n); break;
    case 9: nuint.GetDimensions(0, w, h, n); break; case 10: n1da.GetDimensions(0, w, d, n); break; case 11: ncubea.GetDimensions(0, w, h, d, n); break;
    case 12: ndepth.GetDimensions(1, w, h, n); break; case 13: nubuf.GetDimensions(w); break; case 14: nmsa.GetDimensions(w, h, d, n); break;
    case 15: t2da.GetDimensions(1, w, h, d, n); break;
  }
  return float4(w, h, d, n);
}
//@ ps_null_size ps_5_0
float4 ps_null_size(float4 p : SV_Position) : SV_Target { return null_size(uint(p.x)); }
RWStructuredBuffer<float4> sizes : register(u0);
//@ cs_null_size cs_5_0
[numthreads(1, 1, 1)] void cs_null_size() {
  uint w = 0, h = 0, d = 0; nu2d.GetDimensions(w, h); sizes[0] = float4(w, h, 0, 0); nubufw.GetDimensions(w); sizes[1] = float4(w, 0, 0, 0); nurw.GetDimensions(w); sizes[2] = float4(w, 0, 0, 0);
  nu3d.GetDimensions(w, h, d); sizes[3] = float4(w, h, d, 0); nustr.GetDimensions(w, h); sizes[4] = float4(w, h, 0, 0); nu2da.GetDimensions(w, h, d); sizes[5] = float4(w, h, d, 0);
  sizes.GetDimensions(w, h); sizes[6] = float4(w, h, 0, 0);
}

// Clip and cull distances. Everything is a full-screen quad made of two triangles.
struct VClip { float4 pos : SV_Position; float4 c : COLOR0; float2 clip : SV_ClipDistance; };
struct VClip6 { float4 pos : SV_Position; float4 c : COLOR0; float4 clip : SV_ClipDistance0; float2 clip1 : SV_ClipDistance1; };
struct VCull { float4 pos : SV_Position; float4 c : COLOR0; float cull : SV_CullDistance; };
//@ vs_clip vs_5_0
VClip vs_clip(float4 pos : POSITION, float4 c : COLOR) { VClip o; o.pos = pos; o.c = c; o.clip = float2(dot(pos, c0), dot(pos, c1)); return o; }
//@ vs_clip6 vs_5_0
VClip6 vs_clip6(float4 pos : POSITION, float4 c : COLOR) {
  VClip6 o; o.pos = pos; o.c = c;
  o.clip = float4(pos.x + 0.8, 0.8 - pos.x, pos.y + 0.7, 0.7 - pos.y); o.clip1 = float2(pos.x + pos.y + 1, 1 - pos.x - pos.y); return o;
}
//@ vs_cull vs_5_0
VCull vs_cull(float4 pos : POSITION, float4 c : COLOR) { VCull o; o.pos = pos; o.c = c; o.cull = dot(pos, c0); return o; }
//@ ps_clip ps_5_0
float4 ps_clip(VClip i) : SV_Target { return float4(i.clip * 0.5, i.c.z, 1); }
//@ gs_clip gs_5_0
[maxvertexcount(3)] void gs_clip(triangle VP i[3], inout TriangleStream<VClip> s) {
  for (uint n = 0; n < 3; n++) { VClip o; o.pos = i[n].pos; o.c = i[n].c; o.clip = float2(dot(i[n].pos, c0), dot(i[n].pos, c1)); s.Append(o); }
}
//@ gs_cull gs_5_0
[maxvertexcount(3)] void gs_cull(triangle VP i[3], inout TriangleStream<VCull> s) {
  for (uint n = 0; n < 3; n++) { VCull o; o.pos = i[n].pos; o.c = i[n].c; o.cull = dot(i[n].pos, c0); s.Append(o); }
}
// Strips with several triangles and restarts, cull distances that reject some of them, flat colors and primitive IDs
struct VStrip { float4 pos : SV_Position; nointerpolation float4 c : COLOR0; float2 t : TEXCOORD0; uint id : SV_PrimitiveID; float clip : SV_ClipDistance; float2 cull : SV_CullDistance; };
//@ gs_strip gs_5_0
[maxvertexcount(14)] void gs_strip(triangle VP i[3], uint id : SV_PrimitiveID, inout TriangleStream<VStrip> s) {
  for (uint n = 0; n < 14; n++) {
    VStrip o; uint k = n % 7; o.pos = float4(-0.9 + k * 0.3, (k & 1 ? 0.35 : -0.45) + (n < 7 ? 0.45 : -0.45) + id * 0.05, 0.5, 1); o.c = float4(k / 7.0, n / 14.0, id, 1); o.t = float2(k & 1, k * 0.16); o.id = n + id * 20;
    o.clip = 0.8 - o.pos.x; o.cull = float2(k >= 2 && k <= 4 ? -1 : 1, c0.x * (o.pos.y + 0.6)); s.Append(o); if (n == 6) s.RestartStrip();
  }
}
//@ gs_lines gs_5_0
[maxvertexcount(8)] void gs_lines(triangle VP i[3], inout LineStream<VStrip> s) {
  for (uint n = 0; n < 8; n++) { VStrip o; o.pos = float4(-0.85 + n * 0.24, n & 1 ? 0.5 : -0.55, 0.5, 1); o.c = float4(n / 8.0, 1, 0, 1); o.t = float2(n & 1, 0.5); o.id = n; o.clip = 1; o.cull = float2(n == 3 || n == 4 ? -1 : 1, 1); s.Append(o); }
}
//@ ps_strip ps_5_0
float4 ps_strip(VStrip i) : SV_Target { return float4(i.c.rg, i.t.x * 0.5 + i.t.y * 0.4, i.id / 40.0); }
struct VMany { float4 pos : SV_Position; float4 t[12] : TEXCOORD0; };
//@ gs_so_many gs_5_0
[maxvertexcount(3)] void gs_so_many(triangle VP i[3], uint id : SV_PrimitiveID, inout TriangleStream<VMany> s) {
  for (uint n = 0; n < 3; n++) { VMany o; o.pos = i[n].pos; for (uint k = 0; k < 12; k++) o.t[k] = i[n].c * (k + 1) + float4(0, k, n, id); s.Append(o); }
}
//@ ps_so_many ps_5_0
float4 ps_so_many(VMany i) : SV_Target { float4 r = 0; for (uint k = 0; k < 12; k++) r += i.t[k] * (k & 1 ? 1 : -0.5); return r; }
// Logic ops
struct PLogic { uint4 a : SV_Target0; uint4 b : SV_Target1; };
//@ ps_logic ps_5_0
PLogic ps_logic(float4 p : SV_Position) { uint x = uint(p.x), y = uint(p.y), s = uint(c0.x); PLogic o; o.a = (uint4(x * 37 + y * 11, x ^ y * 5, y * 29 + 7, x * y) * s + s) & 255; o.b = uint4(x * 7919 + y * 104729, y * 1299709, x * 15485863, x + y) * (s * 2654435u + 1) & 0xffff; return o; }
Texture2D<uint4> lt : register(t0); Texture2DMS<uint4> ltm : register(t1);
//@ ps_logic_show ps_5_0
float4 ps_logic_show(float4 p : SV_Position) : SV_Target { uint3 i = uint3(p.xy, 0); uint4 v = lt.Load(i); return float4((v ^ v >> 16) & 0xffff); }
//@ ps_logic_ms ps_5_0
float4 ps_logic_ms(float4 p : SV_Position) : SV_Target { uint4 r = 0; for (uint s = 0; s < 4; s++) r += ltm.Load(uint2(p.xy), s) * (s + 1); return float4(r); }

//@ cs_count cs_5_0
[numthreads(4, 3, 2)] void cs_count(uint i : SV_GroupIndex) { sizes[i & 3] = i; }
// Double precision. Every thread runs all operations on a set of inputs, results are raw bits.
ByteAddressBuffer dpi : register(t0); RWByteAddressBuffer dpo : register(u0);
void dput(uint i, uint n, uint2 v) { dpo.Store2((i * 16 + n) * 8, v); }
void dput(uint i, uint n, double v) { uint l, h; asuint(v, l, h); dput(i, n, uint2(l, h)); }
//@ cs_double cs_5_0
[numthreads(64, 1, 1)] void cs_double(uint i : SV_DispatchThreadID) {
  uint4 r = dpi.Load4(i * 32), s = dpi.Load4(i * 32 + 16); double a = asdouble(r.x, r.y), b = asdouble(r.z, r.w), c = asdouble(s.x, s.y); float f = asfloat(s.z);
  dput(i, 0, a + b); dput(i, 1, a - b); dput(i, 2, a * b); dput(i, 3, a / b); dput(i, 4, fma(a, b, c)); dput(i, 5, rcp(a)); dput(i, 6, min(a, b)); dput(i, 7, max(a, b));
  dput(i, 8, uint2((a < b) | (a <= b) << 1 | (a > b) << 2 | (a >= b) << 3 | (a == b) << 4 | (a != b) << 5, asuint((float)a))); dput(i, 9, (double)f); dput(i, 10, uint2(asuint((int)c), (uint)c)); dput(i, 11, (double)asint(s.w)); dput(i, 12, (double)s.w);
  dput(i, 13, a < b ? -a : abs(c)); double2 v = double2(a, b) + double2(c, a); dput(i, 14, v.x); dput(i, 15, v.y);
}
//@ ps_double ps_5_0
float4 ps_double(float4 p : SV_Position) : SV_Target {
  // Escape time of a small region that single precision cannot resolve
  double2 c = double2(-0.743643887037151, 0.131825904205330) + double2(p.xy - 16) * 1e-12, z = 0; uint n = 0;
  [loop] for (; n < 400; n++) { double x = z.x * z.x, y = z.y * z.y; if (x + y > 4) break; z = double2(x - y + c.x, 2 * z.x * z.y + c.y); } return float4(n / 400.0, (float)(z.x - c.x), 0, 1);
}

// Viewport arrays and layers
struct VPV { float4 pos : SV_Position; float4 c : COLOR0; uint vp : SV_ViewportArrayIndex; };
struct VPL { float4 pos : SV_Position; float4 c : COLOR0; uint layer : SV_RenderTargetArrayIndex; };
//@ gs_viewport gs_5_0
[maxvertexcount(12)] void gs_viewport(triangle VP i[3], inout TriangleStream<VPV> s) {
  for (uint v = 0; v < 4; v++) {
    for (uint n = 0; n < 3; n++) { VPV o; o.pos = i[n].pos; o.c = i[n].c * float4(1, 0.25 * (v + 1), 1, 1); o.vp = v; s.Append(o); }
    s.RestartStrip();
  }
}
// Six viewports that overlap, including one that is not set and one that is out of range
//@ gs_viewport_index gs_5_0
[maxvertexcount(21)] void gs_viewport_index(triangle VP i[3], inout TriangleStream<VPV> s) {
  for (uint v = 0; v < 7; v++) {
    for (uint n = 0; n < 3; n++) { VPV o; o.pos = i[n].pos; o.pos.xy *= 1.5; o.c = float4(v & 1, (v >> 1) & 1, (v >> 2) & 1, 1) * 0.5 + i[n].c * 0.25; o.vp = v == 6 ? 77 : v; s.Append(o); }
    s.RestartStrip();
  }
}
//@ ps_viewport_index ps_5_0
float4 ps_viewport_index(VPV i, float4 p : SV_Position) : SV_Target { return float4(i.c.rg, i.vp / 8.0, p.z); }
//@ gs_layer gs_5_0
[maxvertexcount(6)] void gs_layer(triangle VP i[3], inout TriangleStream<VPL> s) {
  for (uint v = 0; v < 2; v++) {
    for (uint n = 0; n < 3; n++) { VPL o; o.pos = i[n].pos; o.c = i[n].c * float4(1, 0.5 * (v + 1), 1, 1); o.layer = v; s.Append(o); }
    s.RestartStrip();
  }
}
// Stream output
struct SO { float4 pos : SV_Position; float4 c : COLOR0; };
//@ gs_so gs_5_0
[maxvertexcount(3)] void gs_so(triangle VP i[3], inout TriangleStream<SO> s) {
  for (uint n = 0; n < 3; n++) { SO o; o.pos = i[n].pos * 2; o.c = i[n].c + 1; s.Append(o); }
}
// Instancing
//@ vs_inst vs_5_0
VP vs_inst(uint id : SV_VertexID, uint inst : SV_InstanceID, float4 c : COLOR) {
  float2 q = float2(id & 1, id >> 1); VP o;
  o.pos = float4((inst + q.x) * 0.25 - 1, q.y * 2 - 1, 0, 1); o.c = c; return o;
}
//@ vs_inst_formats vs_5_0
VP vs_inst_formats(uint id : SV_VertexID, uint inst : SV_InstanceID, float4 a : A, float4 b : B, float2 c : C, uint4 d : D, float3 e : E, float4 f : F, int2 g : G, float4 h : H, float i : I) {
  float2 q = float2(id & 1, id >> 1); VP o; o.pos = float4((inst + q.x) * 0.25 - 1, q.y * 2 - 1, 0, 1);
  float4 v[9] = { a, b, float4(c, 0, 1), d / 255.0, float4(e, 1), f, float4(g / 32767.0, 0, 1), h, float4(i, 0, 0, 1) };
  o.c = float4(frac(dot(v[0], 1) + dot(v[1], 3)), frac(dot(v[2], 1) + dot(v[3], 3) + dot(v[4], 5)), frac(dot(v[5], 1) + dot(v[6], 3)), frac(dot(v[7], 1) + dot(v[8], 3))); return o;
}
// Tessellation
struct HC { float e[3] : SV_TessFactor; float i : SV_InsideTessFactor; };
HC hs_c(InputPatch<VP, 3> p) { HC o; o.e[0] = o.e[1] = o.e[2] = 4; o.i = 4; return o; }
//@ hs_tri hs_5_0
[domain("tri")] [partitioning("integer")] [outputtopology("triangle_cw")] [outputcontrolpoints(3)] [patchconstantfunc("hs_c")]
VP hs_tri(InputPatch<VP, 3> p, uint i : SV_OutputControlPointID) { return p[i]; }
//@ ds_clip ds_5_0
[domain("tri")] VClip ds_clip(HC h, float3 b : SV_DomainLocation, const OutputPatch<VP, 3> p) {
  VClip o; o.pos = p[0].pos * b.x + p[1].pos * b.y + p[2].pos * b.z; o.c = p[0].c * b.x + p[1].c * b.y + p[2].c * b.z;
  o.clip = float2(dot(o.pos, c0), dot(o.pos, c1)); return o;
}
// D3D9
//@ vs9 vs_3_0
struct V9 { float4 pos : POSITION; float4 c : COLOR0; float2 uv : TEXCOORD0; };
V9 vs9(float4 pos : POSITION, float4 c : COLOR0, float2 uv : TEXCOORD0) { V9 o; o.pos = pos; o.c = c; o.uv = uv; return o; }
sampler2D s9 : register(s0);
//@ ps9 ps_3_0
float4 ps9(float4 c : COLOR0) : COLOR0 { return c; }
//@ ps9_tex ps_3_0
float4 ps9_tex(float2 uv : TEXCOORD0) : COLOR0 { return tex2D(s9, uv); }
struct D9 { float4 a : COLOR0; float4 b : COLOR1; };
//@ ps9_dual ps_3_0
D9 ps9_dual(float4 c : COLOR0) { D9 o; o.a = c * 0.5; o.b = c.zxyw * 0.75; return o; }
