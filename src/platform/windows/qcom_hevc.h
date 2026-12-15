/**
 * @file src/platform/windows/qcom_hevc.h
 * @brief HEVC and AV1 hardware encoding for Adreno X1-85. Private D3D11 Video ABI observed
 * on 31.0.178.0 only. The regular D3D11 runtime owns both the device and video driver.
 * Single submitter and one outstanding picture per instance.
 */
#pragma once
#include "qcom_wddm.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <d3d11.h>
#include <dxgi.h>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include <wrl/client.h>

namespace video::qcom {
  using Microsoft::WRL::ComPtr;
  using U32 = std::uint32_t;
  static_assert(sizeof(void *) == 8);
  enum class Codec {
    hevc,
    av1
  };
  inline constexpr GUID av1Session {0x4b3a8728, 0x6585, 0x4675, {0x95, 0x5e, 0xd6, 0x92, 0xac, 0x71, 0xee, 0x07}};
  inline constexpr GUID hevcSession {0x886348bd, 0xb400, 0x4378, {0xa5, 0xae, 0x65, 0x4a, 0xdc, 0x09, 0x47, 0xdc}};
  inline constexpr GUID nv12Input {0xfb8d8600, 0x25c3, 0x435e, {0x94, 0xc5, 0xa4, 0xb5, 0x03, 0x97, 0xec, 0x46}};
  inline constexpr GUID p010Input {0x493b9231, 0x738b, 0x48af, {0xa9, 0xfe, 0x07, 0xb5, 0x18, 0x0c, 0xab, 0xd7}};

  struct Frame {
    void *inToken;
    void *outToken;
    int64_t reserved = 0, pts = 0;
    U32 id = 0, zero[7] {}, width = 0, height = 0, reserved48[25] {}, force_idr = 0;
  };

  static_assert(sizeof(Frame) == 0xb0 && offsetof(Frame, width) == 0x40 && offsetof(Frame, force_idr) == 0xac);

  struct Completion {
    std::mutex mx;
    std::condition_variable signal;
    void *input = nullptr, *output = nullptr;
    U32 id = 0, offset = 0, length = 0, flags = 0, status = 0;
    U32 flush_status = 0;
    bool frame_done = false, header_done = false, flushed = false;
    std::array<BYTE, 256> header {};
    U32 header_size = 0;
  };

  /**
   * @brief Route callbacks by a unique, opaque cookie, never by an object address.
   * A callback holds the registry lock until its last access to the completion.
   * Removing a cookie therefore also joins any callback already in progress.
   */
  struct Callbacks {
    std::mutex lock;
    std::uintptr_t next = 1;
    std::unordered_map<void *, Completion *> entries;

    /// Register before configuring the driver. Cookies are never recycled.
    void *add(Completion &state) {
      std::lock_guard guard(lock);
      auto key = reinterpret_cast<void *>(next++);
      entries.emplace(key, &state);
      return key;
    }

    /// Revoke callbacks even if the driver delivers a late event after teardown.
    void remove(void *key) {
      std::lock_guard guard(lock);
      entries.erase(key);
    }
  };

  /// Keep the registry alive through process shutdown, including late UMD callbacks.
  inline Callbacks &callbacks() {
    static auto *registry = new Callbacks;
    return *registry;
  }

  /// Deliver only the three events used by this revision of the video driver.
  inline HRESULT CALLBACK onEvent(const U32 *event) {
    if (!event) {
      return E_POINTER;
    }
    if (*event != 0 && *event != 1 && *event != 5) {
      return S_OK;
    }
    void *key = nullptr;
    memcpy(&key, event + 0x238 / 4, sizeof(key));
    auto &registry = callbacks();
    std::lock_guard registry_guard(registry.lock);
    auto it = registry.entries.find(key);
    if (it == registry.entries.end()) {
      return S_OK;
    }
    auto *c = it->second;
    std::lock_guard<std::mutex> guard(c->mx);
    if (*event == 5) {
      c->flush_status = event[1];
      c->flushed = true;
    } else if (*event == 0) {
      c->header_done = true;
      if (!event[1] && event[2] <= c->header.size()) {
        c->header_size = event[2];
        memcpy(c->header.data(), event + 3, c->header_size);
      }
    } else {
      c->status = event[1];
      c->frame_done = true;
      c->flags = event[15];
      memcpy(&c->input, event + 4, sizeof(void *));
      memcpy(&c->output, event + 8, sizeof(void *));
      c->offset = event[12];
      c->length = event[13];
      c->id = event[20];
    }
    c->signal.notify_one();
    return S_OK;
  }

  /// Opaque fields keep the values observed for 1080p60, 12 Mbit/s, display remoting.
  struct Config {
    U32 width = 1920, height = 1080, width2 = 1920, height2 = 1080, flags = 0x800;
    GUID codec {};
    U32 fpsNum = 60, fpsDen = 1, profile = 0, opaque30 = 0, opaque34 = 0, opaque38 = 60;
    U32 opaque3c = 26, opaque40 = 16, opaque44 = 40, bitrate = 12000000, peak = 12000000, opaque50 = 1,
        opaque54 = 0;
    decltype(&onEvent) callback = onEvent;
    void *context = nullptr;
    U32 opaque68[10] = {0x21, 0, 0xff, 1, 1, 0x18011};
    U32 layoutFlags = 0x20400;
    U32 opaque94[11] = {0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0};
  };

  static_assert(sizeof(Config) == 0xc0 && offsetof(Config, profile) == 0x2c && offsetof(Config, callback) == 0x58 && offsetof(Config, layoutFlags) == 0x90);

  /// Check the loaded file version before using vendor-specific requests.
  inline bool versionIs(const wchar_t *module, DWORD ms, DWORD ls) {
    HMODULE handle = GetModuleHandleW(module);
    wchar_t path[MAX_PATH] {};
    if (!handle || !GetModuleFileNameW(handle, path, MAX_PATH)) {
      return false;
    }
    const DWORD len = GetFileVersionInfoSizeW(path, nullptr);
    if (!len) {
      return false;
    }
    std::vector<BYTE> bytes(len);
    if (!GetFileVersionInfoW(path, 0, len, bytes.data())) {
      return false;
    }
    VS_FIXEDFILEINFO *info = nullptr;
    UINT size = 0;
    if (!VerQueryValueW(bytes.data(), L"\\", reinterpret_cast<void **>(&info), &size) || size < sizeof(*info)) {
      return false;
    }
    return info->dwFileVersionMS == ms && info->dwFileVersionLS == ls;
  }

#define QCOM_CHECK(expr) \
  do { \
    const HRESULT hr_ = (expr); \
    if (hr_ != S_OK) \
      return FAILED(hr_) ? hr_ : E_FAIL; \
  } while (0)

  /// Validate active dimensions separately from the padded driver allocation.
  inline bool valid_mode(U32 w, U32 h, U32 fps_num, U32 fps_den) {
    return w >= 128 && h >= 128 && w <= 3840 && h <= 2160 && !((w | h) & 1) &&
           fps_num && fps_den && fps_num <= 240ull * fps_den;
  }

  /// Resources are owned together so an unresponsive device can be isolated as one unit.
  class Session {
    // Retain the completion state and buffers through the final session release.
    Completion completion;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11VideoContext> video;
    wddm::Surface10 shared_image;
    wddm::Handle copied;
    ComPtr<IDXGIDevice2> dxgi;
    ComPtr<ID3D11Texture2D> input;
    ComPtr<ID3D11Buffer> output, readback;
    ComPtr<ID3D11VideoDecoder> session;
    Config config;
    U32 capacity = 0, submitted = 0;
    bool av1 = false, key_picture = false;
    std::vector<BYTE> sequence;
    bool initialized = false, started = false, ready = false;

    HRESULT call(UINT op, void *in = nullptr, UINT in_size = 0, void *out = nullptr, UINT out_size = 0, UINT count = 0, ID3D11Resource **resources = nullptr) {
      D3D11_VIDEO_DECODER_EXTENSION ext {op, in, in_size, out, out_size, count, resources};
      return video->DecoderExtension(session.Get(), &ext);
    }

    bool gpu_pending = false;

    /// Bound both copies. Flush alone does not signal GPU completion.
    HRESULT finish_copy() {
      gpu_pending = true;
      QCOM_CHECK(dxgi->EnqueueSetEvent(copied.h));
      auto status = WaitForSingleObject(copied.h, 1000);
      if (status != WAIT_OBJECT_0) {
        return HRESULT_FROM_WIN32(status == WAIT_FAILED ? GetLastError() : WAIT_TIMEOUT);
      }
      gpu_pending = false;
      ComPtr<ID3D11Device> device;
      ctx->GetDevice(&device);
      return device->GetDeviceRemovedReason();
    }

  public:
    Session() = default;
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    /// Refuse to tear down allocations until the driver acknowledges completion.
    HRESULT close() {
      ready = false;
      if (gpu_pending) {
        return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
      }
      if (started) {
        QCOM_CHECK(call(0xa));
        {
          std::unique_lock guard(completion.mx);
          if (!completion.signal.wait_for(guard, std::chrono::seconds(2), [this] {
                return completion.flushed;
              })) {
            return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
          }
          if (completion.flush_status) {
            return E_FAIL;
          }
        }
        QCOM_CHECK(call(3));
        started = false;
      }
      if (initialized) {
        QCOM_CHECK(call(0xc));
        initialized = false;
      }
      session.Reset();
      // Drop deferred D3D references while the WDDM allocation is still alive.
      if (ctx) {
        video.Reset();
        input.Reset();
        shared_image.texture.Reset();
        output.Reset();
        readback.Reset();
        ctx->Flush();
      }
      return S_OK;
    }

    /// Wait out active callbacks before destroying or quarantining this state.
    void detach() {
      callbacks().remove(config.context);
    }

    bool is_av1() const {
      return av1;
    }

    bool is_key_picture() const {
      return key_picture;
    }

    const std::vector<BYTE> &sequence_header() const {
      return sequence;
    }

    /// Identify X1-85 for the public MF sample lifetime workaround independently of the private ABI.
    static bool is_x1(ID3D11Device *device) {
      ComPtr<IDXGIDevice> dxgi;
      ComPtr<IDXGIAdapter> adapter;
      DXGI_ADAPTER_DESC ad {};
      return device && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) &&
             SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&ad)) &&
             ad.VendorId == 0x4d4f4351 && ad.DeviceId == 0x36334330;
    }

    /// Only allow the private video path on the exact driver version tested.
    static bool supported(ID3D11Device *device) {
      return is_x1(device) && versionIs(L"qcdx11arm64xum.dll", MAKELONG(0, 31), MAKELONG(0, 178));
    }

    HRESULT open(ID3D11Device *device, U32 w, U32 h, U32 fps_num, U32 fps_den, U32 bitrate, bool ten = true, Codec codec = Codec::hevc) {
      if (session || !supported(device)) {
        return DXGI_ERROR_UNSUPPORTED;
      }
      if (!valid_mode(w, h, fps_num, fps_den) || !bitrate) {
        return E_INVALIDARG;
      }
      config.width = config.width2 = w;
      config.height = config.height2 = h;
      config.fpsNum = fps_num;
      config.fpsDen = fps_den;
      config.bitrate = config.peak = bitrate;
      config.codec = ten ? p010Input : nv12Input;
      av1 = codec == Codec::av1;
      if (av1 && !ten) {
        return E_INVALIDARG;
      }
      // AV1 uses Main with P010. The Windows AV1 10-bit enum value 2
      // is not the profile selector used by this private video interface.
      config.profile = av1 ? 1u : (ten ? 2u : 1u);
      if (av1) {
        config.opaque30 = 1;
        config.opaque3c = 30;
        config.opaque54 = 0;
        config.opaque68[5] = 0x18015;
        config.layoutFlags = 0x400;
      }
      config.context = callbacks().add(completion);
      device->GetImmediateContext(&ctx);
      ComPtr<ID3D11VideoDevice> vd;
      QCOM_CHECK(device->QueryInterface(IID_PPV_ARGS(&vd)));
      QCOM_CHECK(ctx.As(&video));
      D3D11_VIDEO_DECODER_DESC desc {av1 ? av1Session : hevcSession, 1280, 720, DXGI_FORMAT_NV12};
      D3D11_VIDEO_DECODER_CONFIG boot {};
      QCOM_CHECK(vd->CreateVideoDecoder(&desc, &boot, &session));
      if (!versionIs(L"qcvidencarm64xum.dll", MAKELONG(0, 1), MAKELONG(8, 4000))) {
        return DXGI_ERROR_UNSUPPORTED;
      }
      U32 version[2] {};
      QCOM_CHECK(call(0x19, nullptr, 0, version, sizeof(version)));
      if (version[0] != 2 || version[1] != 5) {
        return DXGI_ERROR_UNSUPPORTED;
      }
      U32 caps_in[36] = {w, h, 0, 0, 0, 0, av1 ? 1u : 0u, 0, 0, av1 ? 64u : 32u}, caps_out[40] {};
      QCOM_CHECK(call(0x18, caps_in, sizeof(caps_in), caps_out, sizeof(caps_out)));
      QCOM_CHECK(call(0x19, nullptr, 0, version, sizeof(version)));
      QCOM_CHECK(call(0));
      initialized = true;
      U32 layout[50] {};
      QCOM_CHECK(call(0x14, &config, sizeof(config), layout, sizeof(layout)));
      QCOM_CHECK(call(2));
      started = true;
      if (!av1) {
        // Switch from the initial compressed layout to linear P010/NV12. The
        // second request keeps the callback installed by the first configuration.
        config.callback = nullptr;
        config.layoutFlags = 0x400;
        memset(layout, 0, sizeof(layout));
        QCOM_CHECK(call(0x14, &config, sizeof(config), layout, sizeof(layout)));
      }
      const U32 align = av1 ? 512u : 256u;
      const U32 stride = (w * (ten ? 2u : 1u) + align - 1u) & ~(align - 1u);
      const U32 rows = av1 ? (h + 63u) & ~63u : (h + 31u) & ~31u;
      const U32 uv_rows = av1 ? (h / 2u + 63u) & ~63u : rows / 2u;
      capacity = layout[21];
      if (layout[5] != stride || layout[6] != stride || layout[7] != rows || layout[8] != uv_rows || layout[1] != stride * rows || layout[2] != stride * uv_rows || !capacity || capacity > 32u * 1024 * 1024) {
        return DXGI_ERROR_UNSUPPORTED;
      }
      if (av1) {
        {
          std::unique_lock<std::mutex> guard(completion.mx);
          if (!completion.signal.wait_for(guard, std::chrono::seconds(1), [this] {
                return completion.header_done;
              })) {
            return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
          }
          if (completion.header_size < 6 || completion.header[0] != 0x12 || completion.header[1] != 0 || (completion.header[2] >> 3) != 1) {
            return E_UNEXPECTED;
          }
          sequence.assign(completion.header.begin(), completion.header.begin() + completion.header_size);
        }
        if (!shared_image.create(device, stride, rows, uv_rows)) {
          return DXGI_ERROR_UNSUPPORTED;
        }
        input = shared_image.texture;
      } else {
        // This D3D11 driver rejects P010 + VIDEO_ENCODER. A decoder surface has
        // the required video allocation, while a plain render target does not.
        D3D11_TEXTURE2D_DESC tex {stride / (ten ? 2u : 1u), rows, 1, 1, ten ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12, {1, 0}, D3D11_USAGE_DEFAULT, UINT(ten ? D3D11_BIND_DECODER : D3D11_BIND_VIDEO_ENCODER), 0, 0};
        // The Main control test needs a dynamic NV12 video surface. Default
        // NV12 allocations returned class 1 and produced incorrect pixels with
        // the linear layout. Sunshine continues to use MF for 8-bit encoding.
        if (!ten) {
          tex.Usage = D3D11_USAGE_DYNAMIC;
          tex.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        }
        QCOM_CHECK(device->CreateTexture2D(&tex, nullptr, &input));
      }
      QCOM_CHECK(device->QueryInterface(IID_PPV_ARGS(&dxgi)));
      copied.h = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      if (!copied.h) {
        return HRESULT_FROM_WIN32(GetLastError());
      }
      D3D11_BUFFER_DESC buf {capacity, D3D11_USAGE_DEFAULT, D3D11_BIND_VIDEO_ENCODER, 0, 0, 1};
      QCOM_CHECK(device->CreateBuffer(&buf, nullptr, &output));
      buf.Usage = D3D11_USAGE_STAGING;
      buf.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      buf.BindFlags = buf.StructureByteStride = 0;
      QCOM_CHECK(device->CreateBuffer(&buf, nullptr, &readback));
      U32 in[10] {}, attrs[8] {};
      ID3D11Resource *resource = input.Get();
      QCOM_CHECK(call(0x1a, in, sizeof(in), attrs, sizeof(attrs), 1, &resource));
      // Class 2 matched linear allocations for both formats on this driver.
      if (attrs[0] != 2) {
        return DXGI_ERROR_UNSUPPORTED;
      }
      ready = true;
      return S_OK;
    }

    HRESULT encode(ID3D11Texture2D *source, U32 slice, bool key, std::vector<BYTE> &bytes) {
      bytes.clear();
      if (!source || !ready) {
        return E_UNEXPECTED;
      }
      D3D11_TEXTURE2D_DESC tex {};
      source->GetDesc(&tex);
      if (tex.Width < config.width || tex.Height < config.height || tex.MipLevels != 1 || tex.ArraySize <= slice || tex.SampleDesc.Count != 1 || tex.Format != (config.codec == p010Input ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12)) {
        return E_INVALIDARG;
      }
      // Any failure after submission retires this session. Never reuse an
      // allocation potentially still owned by the video engine after timeout.
      ready = false;
      D3D11_BOX area {0, 0, 0, config.width, config.height, 1};
      ctx->CopySubresourceRegion(input.Get(), 0, 0, 0, 0, source, slice, &area);
      QCOM_CHECK(finish_copy());
      Frame f {input.Get(), output.Get()};
      f.id = ++submitted;
      f.width = config.width;
      f.height = config.height;
      f.pts = static_cast<int64_t>((f.id - 1) * 10000000.0 * config.fpsDen / config.fpsNum + 0.5);
      f.force_idr = key && f.id > 1;
      ID3D11Resource *resources[] {input.Get(), output.Get()};
      QCOM_CHECK(call(4, &f, sizeof(f), nullptr, 0, 2, resources));
      std::unique_lock<std::mutex> guard(completion.mx);
      if (!completion.signal.wait_for(guard, std::chrono::seconds(2), [&] {
            return completion.frame_done;
          })) {
        return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
      }
      const U32 size = completion.length, offset = completion.offset;
      if (completion.status || completion.id != f.id || completion.input != input.Get() || completion.output != output.Get() || !size || offset >= capacity || size > capacity - offset) {
        return E_UNEXPECTED;
      }
      key_picture = av1 && (completion.flags & 1u);
      if (av1 && (key || f.id == 1) && !key_picture) {
        return E_UNEXPECTED;
      }
      completion.frame_done = false;
      guard.unlock();

      // Only copy the compressed bytes back, never the uncompressed image.
      D3D11_BOX range {offset, 0, 0, offset + size, 1, 1};
      ctx->CopySubresourceRegion(readback.Get(), 0, 0, 0, 0, output.Get(), 0, &range);
      bytes.resize(size);
      D3D11_MAPPED_SUBRESOURCE map {};
      QCOM_CHECK(finish_copy());
      QCOM_CHECK(ctx->Map(readback.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map));
      memcpy(bytes.data(), map.pData, size);
      ctx->Unmap(readback.Get(), 0);

      // This UMD sends a sequence header on explicitly requested keyframes,
      // but its periodic keyframes can start with a frame OBU immediately
      // after the temporal delimiter. Restore the session header in that case
      // so each keyframe can start a decoder and carry the HDR color metadata.
      if (av1 && key_picture && bytes.size() > 2 && bytes[0] == 0x12 && bytes[1] == 0) {
        const auto type = bytes[2] >> 3;
        if (type == 3 || type == 6) {  // OBU_FRAME_HEADER or OBU_FRAME
          bytes.insert(bytes.begin() + 2, sequence.begin() + 2, sequence.end());
        }
      }
      ready = true;
      return S_OK;
    }
  };

  /**
   * @brief Own one hardware session. If shutdown fails, pin its outstanding
   * resources until process exit and refuse new submissions on this backend.
   */
  class Encoder {
    inline static std::atomic_bool blocked = false;
    std::unique_ptr<Session> state = std::make_unique<Session>();

  public:
    ~Encoder() {
      close();
    }

    /// Close exactly once. A failed release requires a Sunshine restart.
    HRESULT close() {
      if (!state) {
        return S_OK;
      }
      const auto hr = state->close();
      state->detach();
      if (FAILED(hr)) {
        blocked = true;
        (void) state.release();
      } else {
        state.reset();
      }
      return hr;
    }

    /// Test the vendor, adapter and driver version before any private requests.
    static bool supported(ID3D11Device *device) {
      return Session::supported(device);
    }

    /// Open the validated encoder unless a previous session failed to stop.
    HRESULT open(ID3D11Device *device, U32 w, U32 h, U32 num, U32 den, U32 bitrate, bool ten = true, Codec codec = Codec::hevc) {
      return blocked || !state ? DXGI_ERROR_DEVICE_HUNG : state->open(device, w, h, num, den, bitrate, ten, codec);
    }

    /// Submit one frame and collect the associated compressed packet.
    HRESULT encode(ID3D11Texture2D *texture, U32 slice, bool idr, std::vector<BYTE> &bytes) {
      return blocked || !state ? DXGI_ERROR_DEVICE_HUNG : state->encode(texture, slice, idr, bytes);
    }

    /// Identify AV1 sessions.
    bool is_av1() const {
      return state->is_av1();
    }

    /// Return the driver's random access indication.
    bool is_key_picture() const {
      return state->is_key_picture();
    }

    /// Return the AV1 sequence header provided at initialization.
    const std::vector<BYTE> &sequence_header() const {
      return state->sequence_header();
    }
  };

#undef QCOM_CHECK
}  // namespace video::qcom
