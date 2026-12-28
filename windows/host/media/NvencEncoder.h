#pragma once
#include "Encoder.h"
#include <memory>
#include <string>

namespace tv {

// H.264 High 4:4:4 Predictive through the NVIDIA driver. Media Foundation has no 4:4:4 H.264 type, so this
// is the only encoder that takes the AYUV surface Desktop produces for full-chroma sessions.
class NvencEncoder {
public:
    static std::unique_ptr<NvencEncoder> create(ID3D11Device* device, int width, int height, int fps, int bitrate,
                                                std::string* err);
    ~NvencEncoder();
    NvencEncoder(const NvencEncoder&) = delete;

    // Synchronous: the packet callback runs before this returns, so the caller may reuse the texture.
    bool encode(ID3D11Texture2D* texture, int64_t pts, bool key, std::string* err);
    void setBitrate(int bitrate);

    Encoder::Packet packetCallback;

private:
    NvencEncoder() = default;
    struct State;
    std::unique_ptr<State> s_;
};

// True when an NVIDIA adapter in this PC can encode H.264 4:4:4.
bool supportsChroma444();
} // namespace tv
