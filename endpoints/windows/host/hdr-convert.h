#pragma once
#include "virtual-mode.h"
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <vector>
#include <stdexcept>

namespace capture_color {
// WGC FP16 surfaces are linear scRGB. 1.0 means 80 nits, including on an
// indirect display. Use the SDR white level for the viewing transform only.
// Some indirect displays have no corresponding IDXGIOutput. Ask the active
// target for its actual color mode. A WCG desktop is not a PQ source.
inline void targetColor(const wchar_t *device, Capture::Display &result, bool dxgi) {
  UINT32 count{}, modes{};
  if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &count, &modes) != ERROR_SUCCESS ||
      !count || count > 512 || modes > 2048)
    return;
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(count);
  std::vector<DISPLAYCONFIG_MODE_INFO> info(modes);
  if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &count, paths.data(), &modes,
                         info.data(), nullptr) != ERROR_SUCCESS)
    return;
  const DISPLAYCONFIG_PATH_INFO *match = nullptr;
  for (UINT32 i = 0; i < count; ++i) {
    auto &p = paths[i];
    DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
    name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(name),
                   p.sourceInfo.adapterId, p.sourceInfo.id};
    if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS ||
        _wcsicmp(name.viewGdiDeviceName, device))
      continue;
    if (match)
      return; // Cloned targets may advertise different capabilities.
    match = &p;
  }
  if (!match)
    return;
  const auto &target = match->targetInfo;
#if defined(NTDDI_WIN11_GA) && NTDDI_VERSION >= NTDDI_WIN11_GA
  DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 color{};
  color.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2, sizeof(color),
                  target.adapterId, target.id};
  if (DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS) {
    result.hdrKnown = true;
    result.hdr = color.activeColorMode == DISPLAYCONFIG_ADVANCED_COLOR_MODE_HDR;
    result.hdrSupported = result.hdr || color.highDynamicRangeSupported;
    if (color.bitsPerColorChannel)
      result.bits = color.bitsPerColorChannel;
  } else
#endif
  {
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO legacy{};
    legacy.header = {DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, sizeof(legacy),
                     target.adapterId, target.id};
    if (DisplayConfigGetDeviceInfo(&legacy.header) == ERROR_SUCCESS) {
      if (!dxgi) {
        result.hdr = legacy.advancedColorEnabled && !legacy.wideColorEnforced &&
                     legacy.bitsPerColorChannel >= 10;
        result.bits = legacy.bitsPerColorChannel;
      }
      // Legacy advancedColorSupported alone cannot distinguish WCG from HDR.
      result.hdrKnown = result.hdr || !legacy.advancedColorSupported;
      result.hdrSupported = result.hdr;
    }
  }
  if (!result.hdr)
    return;
  DISPLAYCONFIG_SDR_WHITE_LEVEL value{};
  value.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, sizeof(value),
                  target.adapterId, target.id};
  if (DisplayConfigGetDeviceInfo(&value.header) == ERROR_SUCCESS)
    result.white = std::clamp(float(value.SDRWhiteLevel) / 1000.f, 1.f, 12.5f);
}
inline Capture::Display display(HMONITOR monitor) {
  Capture::Display result;
  result.monitor = monitor;
  MONITORINFOEXW info{};
  info.cbSize = sizeof(info);
  DEVMODEW mode{};
  mode.dmSize = sizeof(mode);
  if (!monitor || !GetMonitorInfoW(monitor, &info))
    return result;
  if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) &&
      mode.dmDisplayFrequency >= 10 && mode.dmDisplayFrequency <= 1000) {
    // Some drivers enumerate fractional 59.94 and 119.88 modes as integers.
    result.hz = zeph::hd::reportedHz(mode.dmDisplayFrequency);
  }
  winrt::com_ptr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())))) {
    targetColor(info.szDevice, result, false);
    return result;
  }
  for (UINT i = 0; i < 32; ++i) {
    winrt::com_ptr<IDXGIAdapter1> adapter;
    if (FAILED(factory->EnumAdapters1(i, adapter.put())))
      break;
    for (UINT j = 0; j < 32; ++j) {
      winrt::com_ptr<IDXGIOutput> output;
      if (FAILED(adapter->EnumOutputs(j, output.put())))
        break;
      auto current = output.try_as<IDXGIOutput6>();
      DXGI_OUTPUT_DESC1 d{};
      if (current && SUCCEEDED(current->GetDesc1(&d)) && d.Monitor == monitor) {
        result.hdr = d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
        result.bits = d.BitsPerColor;
        result.peak = d.MaxLuminance;
        result.full = d.MaxFullFrameLuminance;
        result.hdrKnown = result.hdrSupported = result.hdr;
        targetColor(info.szDevice, result, true);
        return result;
      }
    }
  }
  targetColor(info.szDevice, result, false);
  return result;
}

// Store two adjacent pixels per DWORD. Each thread owns a 2x2 block, so
// the P010 chroma plane can be written without atomics or a second pass.
inline constexpr char convertShader[] = R"shader(
Texture2D<float4> sc : register(t0);
RWByteAddressBuffer dest : register(u0);
cbuffer Settings : register(b0) { uint w; uint h; float white; uint pq; };
float3 toPq(float3 rgb) {
  float3 wide = mul(float3x3(.627404,.329282,.043314,
                             .069097,.919540,.011363,
                             .016391,.088013,.895596),rgb);
  float3 x = pow(saturate(wide * .008), 2610. / 16384.);
  return pow((3424./4096. + (2413./128.) * x) / (1. + (2392./128.) * x), 2523./32.);
}
float3 yuv(float3 pixel) {
  float3 c = toPq(pixel);
  float y = dot(c,float3(.2627,.6780,.0593));
  return float3(y, (c.b-y)/1.8814, (c.r-y)/1.4746);
}
uint pair10(float2 value) {
  uint2 words = (uint2)clamp(round(value), 0., 1023.);
  return (words.x << 6) | (words.y << 22);
}
uint sdr(float4 px) {
  float3 rgb = max(px.rgb / max(white, 1.), 0.);
  float peak = max(rgb.r, max(rgb.g, rgb.b));
  if (peak > .72)
    rgb *= (.72 + .28 * (1. - exp(- (peak-.72)/.28))) / peak;
  float3 encoded = lerp(12.92*rgb, 1.055*pow(saturate(rgb),1./2.4)-.055, step(.0031308, rgb));
  uint4 p = (uint4)round(255. * saturate(float4(encoded, px.a)));
  return p.b | p.g << 8 | p.r << 16 | p.a << 24;
}
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) {
  uint2 p = 2*id.xy;
  if (p.x >= w || p.y >= h) return;
  if (pq == 0) {
    [unroll] for (uint j=0; j<2; ++j)
      [unroll] for (uint i=0; i<2; ++i) {
        uint2 q=p+uint2(i,j);
        if (q.x<w && q.y<h) dest.Store(4*(q.y*w+q.x), sdr(sc[q]));
      }
    return;
  }
  // Keep the WGC texture and input grid exact. Duplicate an odd edge in
  // the final 2x2 chroma block, never sample outside the captured window.
  uint2 last = uint2(w-1, h-1);
  uint pitch = w + (w&1), rows = h + (h&1);
  float3 a = yuv(sc[p].rgb), b = yuv(sc[min(last,p+uint2(1,0))].rgb);
  float3 c = yuv(sc[min(last,p+uint2(0,1))].rgb), d = yuv(sc[min(last,p+uint2(1,1))].rgb);
  dest.Store(2*(p.y*pitch+p.x), pair10(64.+876.*float2(a.x,b.x)));
  dest.Store(2*((p.y+1)*pitch+p.x), pair10(64.+876.*float2(c.x,d.x)));
  dest.Store(2*((rows+id.y)*pitch+p.x), pair10(512.+224.*(a.yz+b.yz+c.yz+d.yz)));
}
)shader";

class Converter {
  winrt::com_ptr<ID3D11Texture2D> input;
  winrt::com_ptr<ID3D11ShaderResourceView> view;
  winrt::com_ptr<ID3D11Buffer> output, mapping, config;
  winrt::com_ptr<ID3D11UnorderedAccessView> uav;
  winrt::com_ptr<ID3D11ComputeShader> shader;
  const UINT width, height;
  const bool ten;
public:
  Converter(ID3D11Device *device, UINT w, UINT h, bool pq, float white)
      : width(w), height(h), ten(pq) {
    if (!w || !h || w > 16384 || h > 16384 || uint64_t(w) * h > 16777216)
      throw std::runtime_error("unsupported HDR size");
    using winrt::check_hresult;
    static const auto code = [] {
      winrt::com_ptr<ID3DBlob> blob;
      check_hresult(D3DCompile(convertShader, sizeof(convertShader) - 1, "hdr-convert",
          nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
          blob.put(), nullptr));
      return blob;
    }();
    check_hresult(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(),
                                               nullptr, shader.put()));
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    check_hresult(device->CreateTexture2D(&desc, nullptr, input.put()));
    check_hresult(device->CreateShaderResourceView(input.get(), nullptr, view.put()));
    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = pq ? (w + (w & 1)) * (h + (h & 1)) * 3u : w * h * 4u;
    buffer.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    buffer.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    check_hresult(device->CreateBuffer(&buffer, nullptr, output.put()));
    D3D11_UNORDERED_ACCESS_VIEW_DESC target{};
    target.Format = DXGI_FORMAT_R32_TYPELESS;
    target.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    target.Buffer.NumElements = buffer.ByteWidth / 4;
    target.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    check_hresult(device->CreateUnorderedAccessView(output.get(), &target, uav.put()));
    buffer.BindFlags = buffer.MiscFlags = 0;
    buffer.Usage = D3D11_USAGE_STAGING;
    buffer.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check_hresult(device->CreateBuffer(&buffer, nullptr, mapping.put()));
    struct Params { UINT w, h; float white; UINT pq; } params{w, h, white, UINT(pq)};
    D3D11_SUBRESOURCE_DATA initial{&params};
    buffer = {};
    buffer.ByteWidth = sizeof(params);
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    check_hresult(device->CreateBuffer(&buffer, &initial, config.put()));
  }
  ID3D11Buffer *staging() const { return mapping.get(); }
  UINT pitch() const { return ten ? (width + (width & 1)) * 2 : width * 4; }
  void submit(ID3D11DeviceContext *ctx, ID3D11Texture2D *src) {
    D3D11_BOX area{0, 0, 0, width, height, 1};
    ctx->CopySubresourceRegion(input.get(), 0, 0, 0, 0, src, 0, &area);
    auto constants = config.get();
    auto srv = view.get();
    auto target = uav.get();
    ctx->CSSetShader(shader.get(), nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, &constants);
    ctx->CSSetShaderResources(0, 1, &srv);
    ctx->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
    ctx->Dispatch((width + 15) / 16, (height + 15) / 16, 1);
    target = nullptr;
    srv = nullptr;
    constants = nullptr;
    ctx->CSSetUnorderedAccessViews(0, 1, &target, nullptr);
    ctx->CSSetShaderResources(0, 1, &srv);
    ctx->CSSetConstantBuffers(0, 1, &constants);
    ctx->CSSetShader(nullptr, nullptr, 0);
    ctx->CopyResource(mapping.get(), output.get());
  }
  void convert(ID3D11DeviceContext *ctx, ID3D11Texture2D *src,
               const std::function<void(const uint8_t *, int)> &consume) {
    using winrt::check_hresult;
    submit(ctx, src);
    D3D11_MAPPED_SUBRESOURCE map{};
    check_hresult(ctx->Map(mapping.get(), 0, D3D11_MAP_READ, 0, &map));
    try {
      consume(static_cast<const uint8_t *>(map.pData), pitch());
    } catch (...) {
      ctx->Unmap(mapping.get(), 0);
      throw;
    }
    ctx->Unmap(mapping.get(), 0);
  }
};
} // namespace capture_color
