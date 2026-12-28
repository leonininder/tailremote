// H.264 4:4:4: stream detection, the AYUV colour pass, and NVENC when this PC has a capable NVIDIA GPU.
// Usage: test_chroma444 [output-prefix]   With a prefix each NVIDIA adapter writes <prefix><index>.h264.
#include "../host/media/EncoderSelection.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

using namespace tv;

static void testProfile() {
    CHECK(h264ProfileFromLevelId("f40034") == H264Profile::High444);
    CHECK(h264ProfileFromLevelId("F40034") == H264Profile::High444);
    CHECK(h264ProfileFromLevelId("640034") == H264Profile::High);
    CHECK(h264ProfileFromLevelId("42e01f") == H264Profile::Baseline);
}

static void testStreamDetection() {
    auto detect = [](std::vector<uint8_t> v) { return h264StreamIsChroma444(v.data(), v.size()); };
    CHECK(detect({0, 0, 0, 1, 0x67, 0xF4, 0, 0x33, 0x91, 0, 0, 0}) == true);
    CHECK(detect({0, 0, 0, 1, 0x09, 0x10, 0, 0, 1, 0x67, 0xF4, 0, 0x33, 0x91, 0, 0, 0}) == true);
    // High 4:4:4 Predictive that carries 4:2:0, and plain High.
    CHECK(detect({0, 0, 0, 1, 0x67, 0xF4, 0, 0x33, 0xA6, 0, 0, 0}) == false);
    CHECK(detect({0, 0, 0, 1, 0x67, 0x64, 0, 0x33, 0xAC, 0, 0, 0}) == false);
    // No parameter set ahead of the slice.
    CHECK(!detect({0, 0, 0, 1, 0x65, 0x88, 0, 0, 1, 0x67, 0xF4, 0, 0x33, 0x91, 0, 0, 0}).has_value());
    CHECK(!detect({}).has_value());
    CHECK(!detect({0, 0, 1, 0x67, 0xF4}).has_value());
}

#ifdef _WIN32
#include "../host/media/NvencEncoder.h"
#include <chrono>
#include <cmath>

namespace tv {
struct DesktopTestAccess {
    static std::unique_ptr<Desktop> make(ID3D11Device* device, int width, int height,
                                         DXGI_FORMAT format = DXGI_FORMAT_AYUV) {
        std::unique_ptr<Desktop> d(new Desktop());
        d->device_ = device;
        device->GetImmediateContext(&d->context_);
        d->width_ = width;
        d->height_ = height;
        d->chroma444_ = true;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = format;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &d->surface_))) {
            desc.BindFlags = D3D11_BIND_RENDER_TARGET;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &d->surface_))) return nullptr;
        }
        CHECK(d->initNv12Shader());
        return d;
    }
    static bool convert(Desktop& d, ID3D11Texture2D* source, std::string* err) { return d.convert(source, err); }
};
} // namespace tv

static const uint8_t kColors[][3] = {{255, 0, 0}, {0, 0, 255}, {0, 255, 0}, {255, 255, 255},
                                     {0, 0, 0},   {128, 128, 128}, {255, 0, 255}, {30, 200, 90}};

static ComPtr<ID3D11Texture2D> pattern(ID3D11Device* device, int width, int height, int colors) {
    std::vector<uint8_t> bgra(size_t(width) * height * 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const uint8_t* c = kColors[x % colors];
            uint8_t* p = &bgra[(size_t(y) * width + x) * 4];
            p[0] = c[2]; p[1] = c[1]; p[2] = c[0]; p[3] = 255;
        }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{bgra.data(), UINT(width * 4), 0};
    ComPtr<ID3D11Texture2D> texture;
    CHECK(SUCCEEDED(device->CreateTexture2D(&desc, &data, &texture)));
    return texture;
}

static bool testColors(ID3D11Device* device, DXGI_FORMAT format) {
    constexpr int kSize = 16;
    UINT support = 0;
    if (FAILED(device->CheckFormatSupport(format, &support)) || !(support & D3D11_FORMAT_SUPPORT_TEXTURE2D))
        return false;
    auto desktop = DesktopTestAccess::make(device, kSize, kSize, format);
    if (!desktop) return false;
    std::string err;
    CHECK(DesktopTestAccess::convert(*desktop, pattern(device, kSize, kSize, 8).Get(), &err));

    D3D11_TEXTURE2D_DESC desc{};
    desktop->texture()->GetDesc(&desc);
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    CHECK(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)));
    context->CopyResource(staging.Get(), desktop->texture());
    D3D11_MAPPED_SUBRESOURCE map{};
    CHECK(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)));
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            const uint8_t* c = kColors[x % 8];
            const double r = c[0] / 255.0, g = c[1] / 255.0, b = c[2] / 255.0;
            const double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
            const double want[4] = {128 + 224 * (r - luma) / 1.5748, 128 + 224 * (b - luma) / 1.8556, 16 + 219 * luma, 255};
            const uint8_t* got = static_cast<const uint8_t*>(map.pData) + size_t(y) * map.RowPitch + size_t(x) * 4;
            for (int i = 0; i < 4; ++i)
                if (std::fabs(got[i] - want[i]) > 1.01) {
                    std::fprintf(stderr, "pixel %d,%d channel %d: got %d want %.1f\n", x, y, i, got[i], want[i]);
                    std::exit(1);
                }
        }
    context->Unmap(staging.Get(), 0);
    return true;
}

static void testNvenc(const char* prefix) {
    const bool supported = supportsChroma444();
    int encoded = 0;
    ComPtr<IDXGIFactory1> factory;
    CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT index = 0; factory->EnumAdapters1(index, adapter.ReleaseAndGetAddressOf()) == S_OK; ++index) {
        DXGI_ADAPTER_DESC1 desc{};
        ComPtr<ID3D11Device> device;
        if (!supported || FAILED(adapter->GetDesc1(&desc)) || desc.VendorId != 0x10DE ||
            FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                     D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0,
                                     D3D11_SDK_VERSION, &device, nullptr, nullptr)))
            continue;
        CHECK(testColors(device.Get(), DXGI_FORMAT_AYUV));
        std::FILE* file = nullptr;
        if (prefix) fopen_s(&file, (std::string(prefix) + std::to_string(index) + ".h264").c_str(), "wb");
        for (const auto [width, height] : {std::pair{2560, 1440}, std::pair{3840, 2160}}) {
            auto desktop = DesktopTestAccess::make(device.Get(), width, height);
            CHECK(desktop);
            std::string err, implementation;
            CHECK(DesktopTestAccess::convert(*desktop, pattern(device.Get(), width, height, 2).Get(), &err));
            auto encoder = selectEncoder(desktop->texture(), desc.VendorId, VideoCodec::H264, 60, 40000000,
                                         implementation, {}, &err, H264Profile::High);
            if (!encoder) std::fprintf(stderr, "%s\n", err.c_str());
            CHECK(encoder && implementation == kNvencChroma444);
            constexpr int kFrames = 120;
            int packets = 0, keys = 0;
            encoder->setPacketCallback([&](const EncodedPacket& p) {
                ++packets;
                CHECK(p.key == (packets == 1 || packets == 61));
                if (p.key) {
                    ++keys;
                    CHECK(h264StreamIsChroma444(p.data, p.size) == true);
                }
                if (file && width == 2560) std::fwrite(p.data, 1, p.size, file);
            });
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < kFrames; ++i) {
                if (i == 30) encoder->setBitrate(20000000);
                if (!encoder->encode(desktop->texture(), i * 1500, i == 0 || i == 60, &err)) {
                    std::fprintf(stderr, "%s\n", err.c_str());
                    CHECK(false);
                }
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            CHECK(packets == kFrames && keys == 2);
            std::printf("NVENC 4:4:4 adapter %u (%ls) %dx%d: %.2f ms per frame\n", index, desc.Description, width, height,
                        ms / kFrames);
            // An excluded encoder must report failure so the session can go back to 4:2:0.
            CHECK(!selectEncoder(desktop->texture(), desc.VendorId, VideoCodec::H264, 60, 40000000, implementation,
                                 {std::string(kNvencChroma444)}, &err));
        }
        if (file) std::fclose(file);
        ++encoded;
    }
    if (!encoded) std::printf("SKIP NVENC: no NVIDIA GPU with H.264 4:4:4 here\n");
}
#endif

int main(int argc, char** argv) {
    testProfile();
    testStreamDetection();
#ifdef _WIN32
    ComPtr<ID3D11Device> warp;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                      D3D11_SDK_VERSION, &warp, nullptr, nullptr)));
    // The shader sees an AYUV target as R8G8B8A8, so that format checks the same colours where AYUV is missing.
    const bool ayuv = testColors(warp.Get(), DXGI_FORMAT_AYUV);
    CHECK(testColors(warp.Get(), DXGI_FORMAT_R8G8B8A8_UNORM));
    std::printf("BT.709 4:4:4 colours correct on WARP (AYUV target: %s)\n", ayuv ? "yes" : "not supported");
    testNvenc(argc > 1 ? argv[1] : nullptr);
#else
    (void)argc; (void)argv;
#endif
    std::puts("test_chroma444: passed");
    return 0;
}
