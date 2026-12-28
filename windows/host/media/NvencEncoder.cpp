#include "NvencEncoder.h"
#include "../../../linux/src/encoder/tr_nvenc_abi.h"
#include <algorithm>
#include <chrono>

namespace tv {
namespace {
// tr_nvenc_abi.h is shared with the Linux host; these sizes come from NVIDIA's nvEncodeAPI.h 12.0.
static_assert(sizeof(void*) == 8, "NVENC ABI definitions are 64-bit only");
static_assert(sizeof(NV_ENC_CONFIG) == 3584);
static_assert(sizeof(NV_ENC_INITIALIZE_PARAMS) == 1808);
static_assert(sizeof(NV_ENC_RECONFIGURE_PARAMS) == 1824);
static_assert(sizeof(NV_ENC_PRESET_CONFIG) == 5128);
static_assert(sizeof(NV_ENC_PIC_PARAMS) == 3360);
static_assert(sizeof(NV_ENC_LOCK_BITSTREAM) == 1544);
static_assert(sizeof(NV_ENC_REGISTER_RESOURCE) == 1536);
static_assert(sizeof(NV_ENC_MAP_INPUT_RESOURCE) == 1544);
static_assert(sizeof(NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS) == 1552);
static_assert(sizeof(NV_ENCODE_API_FUNCTION_LIST) == 2552);

constexpr UINT kNvidiaVendor = 0x10DE;
constexpr uint32_t kCapsWidthMax = 16;
constexpr uint32_t kCapsHeightMax = 17;
constexpr uint32_t kCapsYuv444Encode = 33;
constexpr NV_ENC_GUID kProfileHigh444 = {
    0x7ac663cb, 0xa598, 0x4960, {0xb8, 0x44, 0x33, 0x9b, 0x26, 0x1a, 0x7d, 0x52}};
constexpr NV_ENC_GUID kPresetP4 = {
    0x90a7b826, 0xdf06, 0x4862, {0xb9, 0xd2, 0xcd, 0x6d, 0x73, 0xa0, 0x86, 0x81}};
using GetEncodeCaps = NVENCSTATUS (*)(void*, NV_ENC_GUID, NV_ENC_CAPS_PARAM*, int*);

// The driver library stays loaded for the life of the process.
const NV_ENCODE_API_FUNCTION_LIST* nvencApi() {
    static const NV_ENCODE_API_FUNCTION_LIST* const api = []() -> const NV_ENCODE_API_FUNCTION_LIST* {
        static NV_ENCODE_API_FUNCTION_LIST list{};
        HMODULE lib = LoadLibraryExW(L"nvEncodeAPI64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) return nullptr;
        auto maxVersion = reinterpret_cast<PFN_NvEncodeAPIGetMaxSupportedVersion>(
            GetProcAddress(lib, "NvEncodeAPIGetMaxSupportedVersion"));
        auto createInstance = reinterpret_cast<PFN_NvEncodeAPICreateInstance>(
            GetProcAddress(lib, "NvEncodeAPICreateInstance"));
        uint32_t supported = 0;
        list.version = NV_ENCODE_API_FUNCTION_LIST_VER;
        if (!maxVersion || !createInstance || maxVersion(&supported) != NV_ENC_SUCCESS ||
            supported < ((NVENCAPI_MAJOR_VERSION << 4) | NVENCAPI_MINOR_VERSION) ||
            createInstance(&list) != NV_ENC_SUCCESS)
            return nullptr;
        return &list;
    }();
    return api;
}

void* openSession(const NV_ENCODE_API_FUNCTION_LIST& api, ID3D11Device* device, NVENCSTATUS& status) {
    NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS params{};
    params.version = NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER;
    params.deviceType = NV_ENC_DEVICE_TYPE_DIRECTX;
    params.device = device;
    params.apiVersion = NVENCAPI_VERSION;
    void* session = nullptr;
    status = api.nvEncOpenEncodeSessionEx(&params, &session);
    if (status != NV_ENC_SUCCESS && session) {
        api.nvEncDestroyEncoder(session);
        session = nullptr;
    }
    return session;
}

int queryCap(const NV_ENCODE_API_FUNCTION_LIST& api, void* session, uint32_t cap) {
    NV_ENC_CAPS_PARAM param{};
    param.version = NV_ENC_CAPS_PARAM_VER;
    param.capsToQuery = cap;
    int value = 0;
    auto query = reinterpret_cast<GetEncodeCaps>(api.nvEncGetEncodeCaps);
    return query && query(session, NV_ENC_CODEC_H264_GUID, &param, &value) == NV_ENC_SUCCESS ? value : 0;
}

void applyRate(NV_ENC_RC_PARAMS& rc, int bitrate) {
    const uint32_t bps = static_cast<uint32_t>(std::max(300000, bitrate));
    rc.averageBitRate = rc.maxBitRate = bps;
    rc.vbvBufferSize = rc.vbvInitialDelay = std::max(bps / 4u, 65536u);
}
} // namespace

struct NvencEncoder::State {
    const NV_ENCODE_API_FUNCTION_LIST* api = nullptr;
    void* session = nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Texture2D> texture;
    NV_ENC_REGISTERED_PTR registered = nullptr;
    NV_ENC_OUTPUT_PTR bitstream = nullptr;
    NV_ENC_CONFIG config{};
    NV_ENC_INITIALIZE_PARAMS init{};
    uint32_t frame = 0;

    bool check(NVENCSTATUS status, const char* op, std::string* err) const {
        if (status == NV_ENC_SUCCESS) return true;
        if (err) {
            *err = std::string("NVENC ") + op + " failed (" + std::to_string(static_cast<int>(status)) + ")";
            const char* detail = session && api->nvEncGetLastErrorString ? api->nvEncGetLastErrorString(session) : nullptr;
            if (detail && *detail) *err += std::string(": ") + detail;
        }
        return false;
    }

    void releaseTexture() {
        if (registered) api->nvEncUnregisterResource(session, registered);
        registered = nullptr;
        texture.Reset();
    }

    bool useTexture(ID3D11Texture2D* next, std::string* err) {
        if (registered && texture.Get() == next) return true;
        releaseTexture();
        NV_ENC_REGISTER_RESOURCE reg{};
        reg.version = NV_ENC_REGISTER_RESOURCE_VER;
        reg.resourceType = NV_ENC_INPUT_RESOURCE_TYPE_DIRECTX;
        reg.width = init.encodeWidth;
        reg.height = init.encodeHeight;
        reg.resourceToRegister = next;
        reg.bufferFormat = NV_ENC_BUFFER_FORMAT_AYUV;
        reg.bufferUsage = NV_ENC_INPUT_IMAGE;
        if (!check(api->nvEncRegisterResource(session, &reg), "register texture", err)) return false;
        registered = reg.registeredResource;
        texture = next;
        return true;
    }

    ~State() {
        if (!session) return;
        releaseTexture();
        if (bitstream) api->nvEncDestroyBitstreamBuffer(session, bitstream);
        api->nvEncDestroyEncoder(session);
    }
};

NvencEncoder::~NvencEncoder() = default;

std::unique_ptr<NvencEncoder> NvencEncoder::create(ID3D11Device* device, int width, int height, int fps, int bitrate,
                                                   std::string* err) {
    const auto* api = nvencApi();
    if (!device || !api) {
        if (err) *err = "NVIDIA encoder driver is unavailable";
        return nullptr;
    }
    std::unique_ptr<NvencEncoder> encoder(new NvencEncoder());
    encoder->s_ = std::make_unique<State>();
    State& s = *encoder->s_;
    s.api = api;
    s.device = device;
    NVENCSTATUS status = NV_ENC_SUCCESS;
    s.session = openSession(*api, device, status);
    if (!s.session) {
        s.check(status == NV_ENC_SUCCESS ? NV_ENC_ERR_GENERIC : status, "open session", err);
        return nullptr;
    }
    if (!queryCap(*api, s.session, kCapsYuv444Encode) || queryCap(*api, s.session, kCapsWidthMax) < width ||
        queryCap(*api, s.session, kCapsHeightMax) < height) {
        if (err) *err = "This NVIDIA GPU cannot encode H.264 4:4:4 at this size";
        return nullptr;
    }

    NV_ENC_PRESET_CONFIG preset{};
    preset.version = NV_ENC_PRESET_CONFIG_VER;
    preset.presetCfg.version = NV_ENC_CONFIG_VER;
    if (!s.check(api->nvEncGetEncodePresetConfigEx(s.session, NV_ENC_CODEC_H264_GUID, kPresetP4,
                                                   NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY, &preset),
                 "read preset", err))
        return nullptr;

    s.config = preset.presetCfg;
    s.config.version = NV_ENC_CONFIG_VER;
    s.config.profileGUID = kProfileHigh444;
    s.config.gopLength = NVENC_INFINITE_GOPLENGTH;
    s.config.frameIntervalP = 1;
    s.config.frameFieldMode = NV_ENC_PARAMS_FRAME_FIELD_MODE_FRAME;
    auto& rc = s.config.rcParams;
    rc.version = NV_ENC_RC_PARAMS_VER;
    rc.rateControlMode = NV_ENC_PARAMS_RC_CBR;
    rc.enableLookahead = 0;
    rc.zeroReorderDelay = 1;
    rc.multiPass = NV_ENC_MULTI_PASS_DISABLED;
    rc.lowDelayKeyFrameScale = 1;
    applyRate(rc, bitrate);
    auto& h264 = s.config.encodeCodecConfig.h264Config;
    h264.chromaFormatIDC = 3;
    h264.entropyCodingMode = NV_ENC_H264_ENTROPY_CODING_MODE_CAVLC; // NVENC has no CABAC for 4:4:4
    h264.level = NV_ENC_LEVEL_AUTOSELECT;
    h264.idrPeriod = NVENC_INFINITE_GOPLENGTH;
    h264.repeatSPSPPS = 1;
    h264.disableSPSPPS = 0;
    // Desktop writes BT.709 limited-range samples with the sRGB transfer, as for 4:2:0.
    auto& vui = h264.h264VUIParameters;
    vui.videoSignalTypePresentFlag = 1;
    vui.videoFormat = 5;
    vui.videoFullRangeFlag = 0;
    vui.colourDescriptionPresentFlag = 1;
    vui.colourPrimaries = 1;
    vui.transferCharacteristics = 13;
    vui.colourMatrix = 1;

    s.init.version = NV_ENC_INITIALIZE_PARAMS_VER;
    s.init.encodeGUID = NV_ENC_CODEC_H264_GUID;
    s.init.presetGUID = kPresetP4;
    s.init.tuningInfo = NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY;
    s.init.encodeWidth = s.init.darWidth = s.init.maxEncodeWidth = static_cast<uint32_t>(width);
    s.init.encodeHeight = s.init.darHeight = s.init.maxEncodeHeight = static_cast<uint32_t>(height);
    s.init.frameRateNum = static_cast<uint32_t>(std::max(1, fps));
    s.init.frameRateDen = 1;
    s.init.enablePTD = 1;
    s.init.encodeConfig = &s.config;
    if (!s.check(api->nvEncInitializeEncoder(s.session, &s.init), "initialize", err)) return nullptr;

    NV_ENC_CREATE_BITSTREAM_BUFFER buffer{};
    buffer.version = NV_ENC_CREATE_BITSTREAM_BUFFER_VER;
    if (!s.check(api->nvEncCreateBitstreamBuffer(s.session, &buffer), "create output buffer", err)) return nullptr;
    s.bitstream = buffer.bitstreamBuffer;
    return encoder;
}

bool NvencEncoder::encode(ID3D11Texture2D* texture, int64_t pts, bool key, std::string* err) {
    State& s = *s_;
    if (!texture) {
        if (err) *err = "NVENC input texture is missing";
        return false;
    }
    if (!s.useTexture(texture, err)) return false;
    const auto start = std::chrono::steady_clock::now();

    NV_ENC_MAP_INPUT_RESOURCE map{};
    map.version = NV_ENC_MAP_INPUT_RESOURCE_VER;
    map.registeredResource = s.registered;
    if (!s.check(s.api->nvEncMapInputResource(s.session, &map), "map texture", err)) return false;

    NV_ENC_PIC_PARAMS pic{};
    pic.version = NV_ENC_PIC_PARAMS_VER;
    pic.inputWidth = s.init.encodeWidth;
    pic.inputHeight = s.init.encodeHeight;
    pic.inputBuffer = map.mappedResource;
    pic.bufferFmt = map.mappedBufferFmt;
    pic.pictureStruct = NV_ENC_PIC_STRUCT_FRAME;
    pic.outputBitstream = s.bitstream;
    pic.frameIdx = s.frame++;
    pic.inputTimeStamp = static_cast<uint64_t>(pts);
    if (key) pic.encodePicFlags = NV_ENC_PIC_FLAG_FORCEIDR | NV_ENC_PIC_FLAG_OUTPUT_SPSPPS;

    bool ok = s.check(s.api->nvEncEncodePicture(s.session, &pic), "encode", err);
    if (ok) {
        NV_ENC_LOCK_BITSTREAM lock{};
        lock.version = NV_ENC_LOCK_BITSTREAM_VER;
        lock.outputBitstream = s.bitstream;
        ok = s.check(s.api->nvEncLockBitstream(s.session, &lock), "read output", err);
        if (ok) {
            if (packetCallback && lock.bitstreamBufferPtr && lock.bitstreamSizeInBytes > 0) {
                EncodedPacket packet;
                packet.data = static_cast<const uint8_t*>(lock.bitstreamBufferPtr);
                packet.size = lock.bitstreamSizeInBytes;
                packet.pts = pts;
                packet.key = lock.pictureType == NV_ENC_PIC_TYPE_IDR;
                packet.encodeSeconds =
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                packetCallback(packet);
            }
            ok = s.check(s.api->nvEncUnlockBitstream(s.session, s.bitstream), "release output", err);
        }
    }
    return s.check(s.api->nvEncUnmapInputResource(s.session, map.mappedResource), "unmap texture", ok ? err : nullptr) && ok;
}

void NvencEncoder::setBitrate(int bitrate) {
    State& s = *s_;
    const NV_ENC_RC_PARAMS previous = s.config.rcParams;
    applyRate(s.config.rcParams, bitrate);
    NV_ENC_RECONFIGURE_PARAMS params{};
    params.version = NV_ENC_RECONFIGURE_PARAMS_VER;
    params.reInitEncodeParams = s.init;
    if (s.api->nvEncReconfigureEncoder(s.session, &params) != NV_ENC_SUCCESS) s.config.rcParams = previous;
}

bool supportsChroma444() {
    const auto* api = nvencApi();
    ComPtr<IDXGIFactory1> factory;
    if (!api || FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        ComPtr<ID3D11Device> device;
        if (FAILED(adapter->GetDesc1(&desc)) || desc.VendorId != kNvidiaVendor ||
            FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                     nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)))
            continue;
        NVENCSTATUS status = NV_ENC_SUCCESS;
        if (void* session = openSession(*api, device.Get(), status)) {
            const bool supported = queryCap(*api, session, kCapsYuv444Encode) != 0;
            api->nvEncDestroyEncoder(session);
            if (supported) return true;
        }
    }
    return false;
}
} // namespace tv
