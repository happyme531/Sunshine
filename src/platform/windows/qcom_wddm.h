/**
 * @file src/platform/windows/qcom_wddm.h
 * @brief Private, version-gated WDDM P010 surface for Adreno X1-85 AV1.
 * Only application-owned resources are used. No device or driver state is patched.
 */
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <d3d11_3.h>
#include <dxgi1_3.h>
#include <vector>
#include <windows.h>
#include <winternl.h>
#include <wrl/client.h>
#ifndef __MINGW32__
  #include <d3dkmthk.h>
#endif
namespace video::qcom::wddm {
  using Microsoft::WRL::ComPtr;
  using U32 = std::uint32_t;
#ifdef __MINGW32__
  // MinGW-w64 does not currently include the WDDM thunk declarations. Keep
  // the small Win64 subset used here local and verify sizes against the SDK.
  using D3DKMT_HANDLE = UINT;

  struct D3DKMT_OPENADAPTERFROMLUID {
    LUID AdapterLuid;
    UINT hAdapter;
  };

  struct alignas(8) D3DKMT_CREATEDEVICE {
    UINT hAdapter, pad, flags, hDevice;
    UINT64 unused[6];
  };

  struct D3DKMT_DESTROYDEVICE {
    UINT hDevice;
  };

  struct D3DKMT_CLOSEADAPTER {
    UINT hAdapter;
  };

  struct D3DKMT_QUERYRESOURCEINFOFROMNTHANDLE {
    UINT hDevice;
    HANDLE hNtHandle;
    void *pPrivateRuntimeData;
    UINT PrivateRuntimeDataSize, TotalPrivateDriverDataSize, ResourcePrivateDriverDataSize, NumAllocations;
  };

  struct alignas(8) D3DDDI_OPENALLOCATIONINFO2 {
    UINT64 unused[10];
  };

  struct D3DKMT_OPENRESOURCEFROMNTHANDLE {
    UINT hDevice;
    HANDLE hNtHandle;
    UINT NumAllocations;
    D3DDDI_OPENALLOCATIONINFO2 *pOpenAllocationInfo2;
    UINT PrivateRuntimeDataSize;
    void *pPrivateRuntimeData;
    UINT ResourcePrivateDriverDataSize;
    void *pResourcePrivateDriverData;
    UINT TotalPrivateDriverDataBufferSize;
    void *pTotalPrivateDriverDataBuffer;
    UINT hResource;
    UINT reserved[5];
  };

  struct D3DDDI_ALLOCATIONINFO2 {
    UINT hAllocation;
    void *pSystemMem;
    void *pPrivateDriverData;
    UINT PrivateDriverDataSize;
    UINT VidPnSourceId;
    UINT Flags;
    UINT64 GpuVirtualAddress, unused[6];
  };

  struct D3DKMT_CREATEALLOCATION {
    UINT hDevice, hResource, hGlobalShare;
    const void *pPrivateRuntimeData;
    UINT PrivateRuntimeDataSize;
    const void *pPrivateDriverData;
    UINT PrivateDriverDataSize, NumAllocations;
    D3DDDI_ALLOCATIONINFO2 *pAllocationInfo2;

    struct {
      UINT CreateResource : 1, CreateShared : 1, unused : 4, NtSecuritySharing : 1, rest : 25;
    } Flags;

    HANDLE hPrivateRuntimeResourceHandle;
  };

  struct D3DKMT_DESTROYALLOCATION2 {
    UINT hDevice, hResource;
    const UINT *phAllocationList;
    UINT AllocationCount, flags;
  };

  extern "C" {
    NTSTATUS APIENTRY D3DKMTOpenAdapterFromLuid(D3DKMT_OPENADAPTERFROMLUID *);
    NTSTATUS APIENTRY D3DKMTCreateDevice(D3DKMT_CREATEDEVICE *);
    NTSTATUS APIENTRY D3DKMTDestroyDevice(const D3DKMT_DESTROYDEVICE *);
    NTSTATUS APIENTRY D3DKMTCloseAdapter(const D3DKMT_CLOSEADAPTER *);
    NTSTATUS APIENTRY D3DKMTQueryResourceInfoFromNtHandle(D3DKMT_QUERYRESOURCEINFOFROMNTHANDLE *);
    NTSTATUS APIENTRY D3DKMTOpenResourceFromNtHandle(D3DKMT_OPENRESOURCEFROMNTHANDLE *);
    NTSTATUS APIENTRY D3DKMTCreateAllocation2(D3DKMT_CREATEALLOCATION *);
    NTSTATUS APIENTRY D3DKMTDestroyAllocation2(const D3DKMT_DESTROYALLOCATION2 *);
    NTSTATUS APIENTRY D3DKMTShareObjects(UINT, const UINT *, POBJECT_ATTRIBUTES, DWORD, HANDLE *);
  }

#endif
  static_assert(sizeof(void *) == 8 && sizeof(D3DKMT_CREATEDEVICE) == 64 && offsetof(D3DKMT_CREATEDEVICE, hDevice) == 12);
  static_assert(sizeof(D3DKMT_OPENADAPTERFROMLUID) == 12 && sizeof(OBJECT_ATTRIBUTES) == 48);
  static_assert(sizeof(D3DKMT_CREATEALLOCATION) == 72 && offsetof(D3DKMT_CREATEALLOCATION, Flags) == 56);
  static_assert(sizeof(D3DDDI_ALLOCATIONINFO2) == 96 && sizeof(D3DDDI_OPENALLOCATIONINFO2) == 80);
  static_assert(sizeof(D3DKMT_QUERYRESOURCEINFOFROMNTHANDLE) == 40 && sizeof(D3DKMT_OPENRESOURCEFROMNTHANDLE) == 104);
  static_assert(offsetof(D3DKMT_OPENRESOURCEFROMNTHANDLE, hResource) == 80 && sizeof(D3DKMT_DESTROYALLOCATION2) == 24);
#define QCOM_NT_OK(expr) \
  do { \
    if ((expr) < 0) \
      return false; \
  } while (0)
#define QCOM_HR_OK(expr) \
  do { \
    if (FAILED(expr)) \
      return false; \
  } while (0)

  struct Handle {
    HANDLE h = nullptr;
    Handle() = default;

    ~Handle() {
      if (h && h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
      }
    }

    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
  };

  struct Device {
    D3DKMT_HANDLE adapter = 0, device = 0;
    Device() = default;
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;

    // Both D3D11 and GDI32 import libraries define these names on MinGW.
    // WDDM resource ownership requires the GDI32 thunks.
    decltype(&D3DKMTCreateDevice) D3DKMTCreateDeviceFn = nullptr;
    decltype(&D3DKMTDestroyDevice) D3DKMTDestroyDeviceFn = nullptr;
    decltype(&D3DKMTCloseAdapter) D3DKMTCloseAdapterFn = nullptr;

    bool init(ID3D11Device *d) {
      const auto mod = GetModuleHandleW(L"gdi32.dll");
      if (!mod) {
        return false;
      }
      D3DKMTCreateDeviceFn = reinterpret_cast<decltype(D3DKMTCreateDeviceFn)>(GetProcAddress(mod, "D3DKMTCreateDevice"));
      D3DKMTDestroyDeviceFn = reinterpret_cast<decltype(D3DKMTDestroyDeviceFn)>(GetProcAddress(mod, "D3DKMTDestroyDevice"));
      D3DKMTCloseAdapterFn = reinterpret_cast<decltype(D3DKMTCloseAdapterFn)>(GetProcAddress(mod, "D3DKMTCloseAdapter"));
      if (!D3DKMTCreateDeviceFn || !D3DKMTDestroyDeviceFn || !D3DKMTCloseAdapterFn) {
        return false;
      }
      ComPtr<IDXGIDevice> dx;
      QCOM_HR_OK(d->QueryInterface(IID_PPV_ARGS(&dx)));
      ComPtr<IDXGIAdapter> a;
      QCOM_HR_OK(dx->GetAdapter(&a));
      DXGI_ADAPTER_DESC desc {};
      QCOM_HR_OK(a->GetDesc(&desc));
      if (desc.VendorId != 0x4d4f4351 || desc.DeviceId != 0x36334330) {
        return false;
      }
      D3DKMT_OPENADAPTERFROMLUID open {};
      open.AdapterLuid = desc.AdapterLuid;
      QCOM_NT_OK(D3DKMTOpenAdapterFromLuid(&open));
      adapter = open.hAdapter;
      D3DKMT_CREATEDEVICE dev {};
      dev.hAdapter = adapter;
      QCOM_NT_OK(D3DKMTCreateDeviceFn(&dev));
      device = dev.hDevice;
      return device != 0;
    }

    ~Device() {
      if (device) {
        D3DKMT_DESTROYDEVICE d {};
        d.hDevice = device;
        D3DKMTDestroyDeviceFn(&d);
      }
      if (adapter) {
        D3DKMT_CLOSEADAPTER a {};
        a.hAdapter = adapter;
        D3DKMTCloseAdapterFn(&a);
      }
    }
  };

  struct Resource {
    D3DKMT_HANDLE device = 0, resource = 0;
    Resource() = default;
    Resource(const Resource &) = delete;
    Resource &operator=(const Resource &) = delete;

    ~Resource() {
      if (device && resource) {
        D3DKMT_DESTROYALLOCATION2 end {};
        end.hDevice = device;
        end.hResource = resource;
        const auto result = D3DKMTDestroyAllocation2(&end);
        (void) result;
      }
    }
  };

  struct Details {
    std::vector<BYTE> runtime, driver, allocation;

    bool read(D3DKMT_HANDLE device, HANDLE shared) {
      D3DKMT_QUERYRESOURCEINFOFROMNTHANDLE q {};
      q.hDevice = device;
      q.hNtHandle = shared;
      QCOM_NT_OK(D3DKMTQueryResourceInfoFromNtHandle(&q));
      if (q.NumAllocations != 1 || q.PrivateRuntimeDataSize > 65536 || q.ResourcePrivateDriverDataSize > 65536 || q.TotalPrivateDriverDataSize > 65536) {
        return false;
      }
      runtime.resize(q.PrivateRuntimeDataSize);
      driver.resize(q.ResourcePrivateDriverDataSize);
      allocation.resize(q.TotalPrivateDriverDataSize);
      D3DDDI_OPENALLOCATIONINFO2 item {};
      D3DKMT_OPENRESOURCEFROMNTHANDLE o {};
      o.hDevice = device;
      o.hNtHandle = shared;
      o.NumAllocations = 1;
      o.pOpenAllocationInfo2 = &item;
      o.PrivateRuntimeDataSize = q.PrivateRuntimeDataSize;
      o.pPrivateRuntimeData = runtime.data();
      o.ResourcePrivateDriverDataSize = q.ResourcePrivateDriverDataSize;
      o.pResourcePrivateDriverData = driver.data();
      o.TotalPrivateDriverDataBufferSize = q.TotalPrivateDriverDataSize;
      o.pTotalPrivateDriverDataBuffer = allocation.data();
      QCOM_NT_OK(D3DKMTOpenResourceFromNtHandle(&o));
      Resource ref;
      ref.device = device;
      ref.resource = o.hResource;
      return true;
    }
  };

  inline bool read11(ID3D11Device *owner, Device &reader, DXGI_FORMAT fmt, UINT bind, Details &info, UINT width = 1280, UINT height = 1024) {
    D3D11_TEXTURE2D_DESC d {width, height, 1, 1, fmt, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED};
    ComPtr<ID3D11Texture2D> texture;
    QCOM_HR_OK(owner->CreateTexture2D(&d, nullptr, &texture));
    ComPtr<IDXGIResource1> dx;
    QCOM_HR_OK(texture.As(&dx));
    Handle h;
    QCOM_HR_OK(dx->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &h.h));
    return info.read(reader.device, h.h);
  }

  inline uint32_t field(const std::vector<BYTE> &data, size_t i) {
    uint32_t result = 0;
    if (i + sizeof(result) <= data.size()) {
      memcpy(&result, data.data() + i, sizeof(result));
    }
    return result;
  }

  // Adreno X1-85 Windows ARM64, version 31.0.178.0 only. P010 pixels and plane
  // offsets remain P010 all the way through the exported surface.
  struct Surface10 {
    Device device;
    Resource resource;
    Handle shared;
    ComPtr<ID3D11Texture2D> texture;
    UINT sampleWidth = 0, sampleHeight = 0;
    static constexpr UINT sharedFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED;
    static constexpr UINT readVideo = 4, encodeVideo = 8;

    struct RuntimeLayout {
      U32 size = sizeof(RuntimeLayout), version = 4, width, height, format = DXGI_FORMAT_P010;
      U32 base[10] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 3};
      D3D11_TEXTURE2D_DESC desc {};

      RuntimeLayout(UINT w, UINT h, UINT bind):
          width(w),
          height(h),
          desc {w, h, 1, 1, DXGI_FORMAT_P010, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, sharedFlags} {}
    };

    static_assert(sizeof(RuntimeLayout) == 0x68);
    using Image = std::array<U32, 76>;

    static bool versionOK() {
      wchar_t file[MAX_PATH] {};
      auto dll = GetModuleHandleW(L"qcdx11arm64xum.dll");
      if (!dll || !GetModuleFileNameW(dll, file, MAX_PATH)) {
        return false;
      }
      auto n = GetFileVersionInfoSizeW(file, nullptr);
      if (!n) {
        return false;
      }
      std::vector<BYTE> buf(n);
      if (!GetFileVersionInfoW(file, 0, n, buf.data())) {
        return false;
      }
      VS_FIXEDFILEINFO *fi = nullptr;
      UINT bytes = 0;
      return VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void **>(&fi), &bytes) && bytes >= sizeof(*fi) &&
             fi->dwFileVersionMS == MAKELONG(0, 31) && fi->dwFileVersionLS == MAKELONG(0, 178);
    }

    // Build a description for a 16-bit plane pair with the vendor's linear
    // pitch and allocation-size alignment. Compare with D3D11 before creating it.
    Image image(UINT usage) const {
      const UINT pitch = sampleWidth * 2;
      const UINT uv = pitch * sampleHeight, size = uv + uv / 2;
      Image a {};
      a[0] = sizeof(Image);
      a[2] = 1;
      a[4] = size + 64;
      a[6] = 256;
      a[14] = 1;
      a[15] = 0x290 | usage;
      a[16] = 2;
      a[17] = DXGI_FORMAT_P010;
      a[36] = a[37] = a[38] = 1;
      a[40] = 3;
      a[52] = 1;
      a[57] = sampleWidth;
      a[58] = sampleHeight;
      a[59] = pitch;
      a[60] = sampleWidth;
      a[61] = sampleHeight;
      a[62] = 1;
      a[63] = size;
      a[65] = size;
      a[66] = pitch;
      a[67] = uv;
      return a;
    }

    bool reference(ID3D11Device *d) {
      // Require a matching D3D11-created P010 layout and the same device's
      // encoding usage on the NV12 reference. Do not copy back output handles.
      Details ref, video;
      if (!read11(d, device, DXGI_FORMAT_P010, D3D11_BIND_DECODER, ref, sampleWidth, sampleHeight) || !read11(d, device, DXGI_FORMAT_NV12, D3D11_BIND_VIDEO_ENCODER, video)) {
        return false;
      }
      RuntimeLayout r(sampleWidth, sampleHeight, D3D11_BIND_DECODER);
      if (ref.runtime.size() != sizeof(r) || memcmp(&r, ref.runtime.data(), sizeof(r)) || !ref.driver.empty() || ref.allocation.size() != sizeof(Image) || video.allocation.size() != sizeof(Image)) {
        return false;
      }
      auto a = image(readVideo);
      for (size_t i = 0; i < a.size(); ++i) {
        // Byte counts, driver-assigned mappings and allocation IDs are
        // outputs and are always zero-initialized on a new request.
        if (i == 8 || i == 9 || i == 10 || i == 11 || i == 12 || i == 13 || i == 46 || i == 47 || i == 50 || i == 51 || i == 54 || i == 55) {
          continue;
        }
        if (field(ref.allocation, 4 * i) != a[i]) {
          return false;
        }
      }
      return field(video.allocation, 60) == (0x290 | encodeVideo) &&
             field(video.allocation, 68) == DXGI_FORMAT_NV12 && field(video.allocation, 216) != 0;
    }

    bool create(ID3D11Device *d, UINT stride, UINT rows, UINT uvRows) {
      if (!d || texture || !stride || stride > 7680 || (stride % 512) || !rows || rows > 2176 || (rows % 64) || uvRows != ((rows / 2 + 63u) & ~63u)) {
        return false;
      }
      sampleWidth = stride / 2;
      sampleHeight = rows;
      if (!versionOK() || !device.init(d) || !reference(d)) {
        return false;
      }
      // The runtime sees a copy-only DXGI_FORMAT_P010 texture. The WDDM
      // allocation owns the two video mappings. Keep the D3D11 plane sizes
      // unchanged, with any extra chroma padding at the end of the allocation.
      RuntimeLayout rt(sampleWidth, sampleHeight, 0);
      alignas(8) Image layout = image(encodeVideo);
      layout[4] = stride * (rows + uvRows) + 64;
      D3DDDI_ALLOCATIONINFO2 ai {};
      ai.pPrivateDriverData = layout.data();
      ai.PrivateDriverDataSize = UINT(sizeof(layout));
      D3DKMT_CREATEALLOCATION ca {};
      ca.hDevice = device.device;
      ca.NumAllocations = 1;
      ca.pAllocationInfo2 = &ai;
      ca.pPrivateRuntimeData = &rt;
      ca.PrivateRuntimeDataSize = sizeof(rt);
      ca.Flags.CreateResource = 1;
      ca.Flags.CreateShared = 1;
      ca.Flags.NtSecuritySharing = 1;
      QCOM_NT_OK(D3DKMTCreateAllocation2(&ca));
      resource.device = device.device;
      resource.resource = ca.hResource;
      if (!ca.hResource || !ai.hAllocation || !layout[10] || layout[12] < layout[4] || !layout[54]) {
        return false;
      }
      OBJECT_ATTRIBUTES oa {};
      oa.Length = sizeof(oa);
      QCOM_NT_OK(D3DKMTShareObjects(1, &resource.resource, &oa, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, &shared.h));
      ComPtr<ID3D11Device1> importer;
      QCOM_HR_OK(d->QueryInterface(IID_PPV_ARGS(&importer)));
      QCOM_HR_OK(importer->OpenSharedResource1(shared.h, IID_PPV_ARGS(&texture)));
      D3D11_TEXTURE2D_DESC desc {};
      texture->GetDesc(&desc);
      return !memcmp(&desc, &rt.desc, sizeof(desc));
    }
  };

#undef QCOM_NT_OK
#undef QCOM_HR_OK
}  // namespace video::qcom::wddm
