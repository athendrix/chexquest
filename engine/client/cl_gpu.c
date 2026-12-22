/* WebGPU backend. One vertex buffer and one index buffer per frame, one atlas
 * texture array, one draw per pass. Colours go through Doom's own light tables. */
#include <stdlib.h>
#include "cl.h"
#include "valhalla_webgpu.h"

static WGPUDevice device;
static WGPUQueue queue;
static WGPUBindGroupLayout layout;
static WGPUBindGroup group;
static WGPUTexture atlas, lights, depth;
static WGPUTextureView depthview;
static WGPUBuffer vbuf, ibuf, ubuf;
static WGPURenderPipeline pipe[NPASSES];
static uint32_t depthw, depthh;
static int srgb;
enum { MAXINDEX = 3 * MAXVERTS };
static uint32_t indices[MAXINDEX];
static float uniforms[128];

static const char *const wgsl =
  "struct U { m: mat4x4f, tint: vec4f, p: vec4f };\n" /* p: fixed light row or -1, extra light, fixed distance or 0, see-through index */
  "@group(0) @binding(0) var<uniform> u: U;\n"
  "@group(0) @binding(1) var atlas: texture_2d_array<u32>;\n"
  "@group(0) @binding(2) var lut: texture_2d<f32>;\n"
  "struct V { @builtin(position) pos: vec4f, @location(0) uv: vec2f, @location(1) dist: f32,\n"
  "  @location(2) @interpolate(flat) rect: vec4f, @location(3) @interpolate(flat) misc: vec4f };\n"
  "@vertex fn vs(@location(0) p: vec3f, @location(1) uv: vec2f, @location(2) rect: vec4<i32>, @location(3) misc: vec4<u32>) -> V {\n"
  "  var o: V; o.pos = u.m * vec4f(p, 1.0); o.uv = uv; o.dist = o.pos.w; o.rect = vec4f(rect); o.misc = vec4f(misc); return o; }\n"
  "fn texel(i: V) -> u32 {\n"
  "  let t = floor(i.uv); let q = t - floor(t / i.rect.zw) * i.rect.zw;\n"
  "  return textureLoad(atlas, vec2<i32>(i.rect.xy + clamp(q, vec2f(0.0), i.rect.zw - 1.0)), i32(i.misc.x + 0.5), 0).r; }\n"
  "fn shade(i: V, raw: u32) -> vec4f {\n"
  "  var c = i32(raw); let f = i32(i.misc.z + 0.5); let tr = f & 3;\n"
  "  if (tr != 0) { var s = -1; if (c >= 192 && c < 208) { s = c - 192; } else if (c >= 240 && c < 247) { s = c - 232; }\n"
  "    if (s >= 0) { if (tr == 1) { c = 112 + s; } else if (tr == 2) { c = 176 + s; } else { c = 216 + s / 2; } } }\n"
  "  var row = 0;\n"
  "  if (u.p.x >= 0.0) { row = i32(u.p.x); } else if ((f & 4) == 0) {\n"
  "    let d = select(i.dist, u.p.z, u.p.z > 0.0);\n"
  "    let start = (15.0 - clamp(floor(i.misc.y / 16.0) + u.p.y, 0.0, 15.0)) * 4.0;\n"
  "    row = i32(clamp(start - 1280.0 / max(d, 1.0), 0.0, 31.0)); }\n"
  "  let k = textureLoad(lut, vec2<i32>(c, row), 0).rgb;\n"
  "  return vec4f(mix(k, u.tint.rgb, u.tint.a), i.misc.w / 255.0); }\n"
  "@fragment fn solid(i: V) -> @location(0) vec4f { return shade(i, texel(i)); }\n"
  "@fragment fn masked(i: V) -> @location(0) vec4f { let c = texel(i); if (c == u32(u.p.w)) { discard; } return shade(i, c); }\n";

static WGPUStringView sv(const char *s) { return (WGPUStringView){s, strlen(s)}; }

void GpuInit(void) {
  device = vh_gpu_device();
  queue = wgpuDeviceGetQueue(device);
  WGPUTextureFormat format = vh_gpu_frame_format();
  srgb = format == WGPUTextureFormat_RGBA8UnormSrgb || format == WGPUTextureFormat_BGRA8UnormSrgb;
  vh_scratch(indices, sizeof indices);
  wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
  WGPUBufferDescriptor bd = {.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst, .size = sizeof verts};
  vbuf = wgpuDeviceCreateBuffer(device, &bd);
  bd = (WGPUBufferDescriptor){.usage = WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst, .size = sizeof indices};
  ibuf = wgpuDeviceCreateBuffer(device, &bd);
  bd = (WGPUBufferDescriptor){.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst, .size = 512};
  ubuf = wgpuDeviceCreateBuffer(device, &bd);
  WGPUBindGroupLayoutEntry le[3] = {
    {.binding = 0, .visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment, .buffer = {.type = WGPUBufferBindingType_Uniform, .hasDynamicOffset = 1, .minBindingSize = 96}},
    {.binding = 1, .visibility = WGPUShaderStage_Fragment, .texture = {.sampleType = WGPUTextureSampleType_Uint, .viewDimension = WGPUTextureViewDimension_2DArray}},
    {.binding = 2, .visibility = WGPUShaderStage_Fragment, .texture = {.sampleType = WGPUTextureSampleType_Float, .viewDimension = WGPUTextureViewDimension_2D}}};
  WGPUBindGroupLayoutDescriptor bld = {.entryCount = 3, .entries = le};
  layout = wgpuDeviceCreateBindGroupLayout(device, &bld);
  WGPUPipelineLayoutDescriptor pld = {.bindGroupLayoutCount = 1, .bindGroupLayouts = &layout};
  WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(device, &pld);
  WGPUShaderSourceWGSL src = {.chain = {.sType = WGPUSType_ShaderSourceWGSL}, .code = sv(wgsl)};
  WGPUShaderModuleDescriptor smd = {.nextInChain = &src.chain};
  WGPUShaderModule sm = wgpuDeviceCreateShaderModule(device, &smd);
  WGPUVertexAttribute at[4] = {
    {.format = WGPUVertexFormat_Float32x3, .offset = 0, .shaderLocation = 0}, {.format = WGPUVertexFormat_Float32x2, .offset = 12, .shaderLocation = 1},
    {.format = WGPUVertexFormat_Sint16x4, .offset = 20, .shaderLocation = 2}, {.format = WGPUVertexFormat_Uint8x4, .offset = 28, .shaderLocation = 3}};
  WGPUVertexBufferLayout vbl = {.stepMode = WGPUVertexStepMode_Vertex, .arrayStride = sizeof(vertex_t), .attributeCount = 4, .attributes = at};
  for (int i = 0; i < NPASSES; i++) {
    int in3d = i == PASS_SKYDEPTH || i == PASS_OPAQUE || i == PASS_MASKED || i == PASS_BLEND, see = i >= PASS_BLEND;
    WGPUBlendState blend = {.color = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_SrcAlpha, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha},
                            .alpha = {.operation = WGPUBlendOperation_Add, .srcFactor = WGPUBlendFactor_One, .dstFactor = WGPUBlendFactor_OneMinusSrcAlpha}};
    WGPUColorTargetState target = {.format = format, .blend = see ? &blend : NULL, .writeMask = i == PASS_SKYDEPTH ? WGPUColorWriteMask_None : WGPUColorWriteMask_All};
    WGPUFragmentState fs = {.module = sm, .entryPoint = sv(i <= PASS_OPAQUE ? "solid" : "masked"), .targetCount = 1, .targets = &target};
    WGPUDepthStencilState ds = {.format = WGPUTextureFormat_Depth24Plus, .depthWriteEnabled = in3d && i != PASS_BLEND ? WGPUOptionalBool_True : WGPUOptionalBool_False,
                                .depthCompare = in3d ? WGPUCompareFunction_LessEqual : WGPUCompareFunction_Always,
                                .stencilFront = {.compare = WGPUCompareFunction_Always}, .stencilBack = {.compare = WGPUCompareFunction_Always}};
    WGPURenderPipelineDescriptor rpd = {.layout = pl, .vertex = {.module = sm, .entryPoint = sv("vs"), .bufferCount = 1, .buffers = &vbl},
                                        .primitive = {.topology = WGPUPrimitiveTopology_TriangleList, .frontFace = WGPUFrontFace_CCW, .cullMode = WGPUCullMode_None},
                                        .depthStencil = &ds, .multisample = {.count = 1, .mask = 0xFFFFFFFF}, .fragment = &fs};
    pipe[i] = wgpuDeviceCreateRenderPipeline(device, &rpd);
  }
  wgpuShaderModuleRelease(sm);
  wgpuPipelineLayoutRelease(pl);
  char msg[512];
  size_t len = 0;
  if (vh_gpu_pop_error_scope(device, msg, sizeof msg - 1, &len) > WGPUErrorType_NoError) { msg[len < sizeof msg - 1 ? len : sizeof msg - 1] = 0; vh_log("GPU setup failed:"); vh_log(msg); }
}

void GpuLoadAtlas(void) { /* in render: the only place the console allows it */
  if (group) wgpuBindGroupRelease(group);
  if (atlas) { wgpuTextureDestroy(atlas); wgpuTextureRelease(atlas); }
  if (lights) { wgpuTextureDestroy(lights); wgpuTextureRelease(lights); }
  WGPUTextureDescriptor td = {.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, .dimension = WGPUTextureDimension_2D,
                              .size = {PAGE, PAGE, (uint32_t)(numpages < 2 ? 2 : numpages)}, .format = WGPUTextureFormat_R8Uint, .mipLevelCount = 1, .sampleCount = 1};
  atlas = wgpuDeviceCreateTexture(device, &td);
  for (int i = 0; i < numpages; i++) {
    uint32_t rows = i == numpages - 1 ? (uint32_t)lastrows : PAGE;
    WGPUTexelCopyTextureInfo dst = {.texture = atlas, .origin = {0, 0, (uint32_t)i}, .aspect = WGPUTextureAspect_All};
    WGPUTexelCopyBufferLayout bl = {.bytesPerRow = PAGE, .rowsPerImage = rows};
    WGPUExtent3D ext = {PAGE, rows, 1};
    wgpuQueueWriteTexture(queue, &dst, pagedata + (size_t)i * PAGE * PAGE, (size_t)PAGE * rows, &bl, &ext);
  }
  static uint8_t rgba[LEVELS * 256 * 4];
  for (int i = 0; i < LEVELS * 256; i++) { memcpy(rgba + 4 * i, lut + 3 * i, 3); rgba[4 * i + 3] = 255; }
  td.size = (WGPUExtent3D){256, LEVELS, 1};
  td.format = srgb ? WGPUTextureFormat_RGBA8UnormSrgb : WGPUTextureFormat_RGBA8Unorm;
  lights = wgpuDeviceCreateTexture(device, &td);
  WGPUTexelCopyTextureInfo dst = {.texture = lights, .aspect = WGPUTextureAspect_All};
  WGPUTexelCopyBufferLayout bl = {.bytesPerRow = 1024, .rowsPerImage = LEVELS};
  wgpuQueueWriteTexture(queue, &dst, rgba, sizeof rgba, &bl, &td.size);
  WGPUTextureViewDescriptor vd = {.format = WGPUTextureFormat_R8Uint, .dimension = WGPUTextureViewDimension_2DArray, .mipLevelCount = 1,
                                  .arrayLayerCount = (uint32_t)(numpages < 2 ? 2 : numpages), .aspect = WGPUTextureAspect_All};
  WGPUTextureView av = wgpuTextureCreateView(atlas, &vd), lv = wgpuTextureCreateView(lights, NULL);
  WGPUBindGroupEntry be[3] = {{.binding = 0, .buffer = ubuf, .size = 96}, {.binding = 1, .textureView = av}, {.binding = 2, .textureView = lv}};
  WGPUBindGroupDescriptor bgd = {.layout = layout, .entryCount = 3, .entries = be};
  group = wgpuDeviceCreateBindGroup(device, &bgd);
  wgpuTextureViewRelease(av);
  wgpuTextureViewRelease(lv);
}

void GpuFrame(void) {
  uint32_t w, h;
  vh_gpu_frame_size(&w, &h);
  if (w != depthw || h != depthh) {
    if (depthview) wgpuTextureViewRelease(depthview);
    if (depth) { wgpuTextureDestroy(depth); wgpuTextureRelease(depth); }
    WGPUTextureDescriptor td = {.usage = WGPUTextureUsage_RenderAttachment, .dimension = WGPUTextureDimension_2D, .size = {w, h, 1},
                                .format = WGPUTextureFormat_Depth24Plus, .mipLevelCount = 1, .sampleCount = 1};
    depth = wgpuDeviceCreateTexture(device, &td);
    depthview = wgpuTextureCreateView(depth, NULL);
    depthw = w; depthh = h;
  }
  uint32_t start[NPASSES + 1], n = 0;
  for (int pass = 0; pass < NPASSES; pass++) {
    start[pass] = n;
    int back = pass == PASS_BLEND; /* farthest first */
    for (int k = 0; k < npolys; k++) {
      const poly_t *p = &polys[back ? npolys - 1 - k : k];
      if (p->pass != pass) continue;
      for (uint32_t i = 2; i < p->n && n + 3 <= MAXINDEX; i++) { indices[n++] = p->first; indices[n++] = p->first + i - 1; indices[n++] = p->first + i; }
    }
  }
  start[NPASSES] = n;
  float *a = uniforms, *b = uniforms + 64;
  memset(uniforms, 0, sizeof uniforms);
  memcpy(a, cam.m, 64);
  for (int i = 0; i < 4; i++) a[16 + i] = b[16 + i] = srgb && i < 3 ? powf(cam.tint[i], 2.2f) : cam.tint[i];
  a[20] = b[20] = cam.fixedmap > 0 && cam.fixedmap < LEVELS ? (float)cam.fixedmap : -1;
  a[21] = b[21] = (float)cam.extralight; a[23] = b[23] = (float)hole;
  b[0] = 2 / (float)screenw; b[5] = -2 / (float)screenh; b[10] = 1; b[12] = -1; b[13] = 1; b[14] = .5f; b[15] = 1; b[22] = 55; /* weapons are lit as if this near */
  if (n) {
    wgpuQueueWriteBuffer(queue, vbuf, 0, verts, (size_t)nverts * sizeof *verts);
    wgpuQueueWriteBuffer(queue, ibuf, 0, indices, n * sizeof *indices);
  }
  wgpuQueueWriteBuffer(queue, ubuf, 0, uniforms, sizeof uniforms);
  WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(device, NULL);
  WGPURenderPassColorAttachment color = {.view = vh_gpu_frame_view(), .depthSlice = WGPU_DEPTH_SLICE_UNDEFINED, .loadOp = WGPULoadOp_Clear, .storeOp = WGPUStoreOp_Store, .clearValue = {0, 0, 0, 1}};
  WGPURenderPassDepthStencilAttachment da = {.view = depthview, .depthLoadOp = WGPULoadOp_Clear, .depthStoreOp = WGPUStoreOp_Discard, .depthClearValue = 1};
  WGPURenderPassDescriptor rp = {.colorAttachmentCount = 1, .colorAttachments = &color, .depthStencilAttachment = &da};
  WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(enc, &rp);
  if (n && group) {
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vbuf, 0, WGPU_WHOLE_SIZE);
    wgpuRenderPassEncoderSetIndexBuffer(pass, ibuf, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
    for (int i = 0; i < NPASSES; i++) {
      if (start[i + 1] == start[i]) continue;
      uint32_t offset = i >= PASS_WEAPON ? 256 : 0;
      wgpuRenderPassEncoderSetPipeline(pass, pipe[i]);
      wgpuRenderPassEncoderSetBindGroup(pass, 0, group, 1, &offset);
      wgpuRenderPassEncoderDrawIndexed(pass, start[i + 1] - start[i], 1, start[i], 0, 0);
    }
  }
  wgpuRenderPassEncoderEnd(pass);
  wgpuRenderPassEncoderRelease(pass);
  WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, NULL);
  wgpuQueueSubmit(queue, 1, &cmd);
  wgpuCommandBufferRelease(cmd);
  wgpuCommandEncoderRelease(enc);
}
