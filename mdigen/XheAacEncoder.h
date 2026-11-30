/******************************************************************************\
 * xHE-AAC (USAC) encoding for DRM with the fdk-xhe-aac library of the fdk-aac fork
 * (https://github.com/rafael2k/fdk-aac).
 *
 * The library produces plain MPEG-D USAC access units plus an AudioSpecificConfig.
 * DRM (ETSI ES 201 980 clause 5.3) needs a different packaging, so this
 *  - converts the UsacConfig into the DRM xHEAACStaticConfig() for SDC type 9,
 *  - removes the extension elements which the DRM static config does not declare
 *    (audio pre-roll, uniDRC) from the start of every access unit,
 *  - adds the audio frame CRC and builds the audio super frame.
 * Derived from the Dream transmitter (src/sourcedecoders/xhe_aac_codec.cpp and
 * src/MSC/xheaacsuperframeenc.cpp, https://github.com/rafael2k/dream, main).
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free Software
 * Foundation; either version 2 of the License, or (at your option) any later
 * version.
\******************************************************************************/

#ifndef _XHEAACENCODER_H
#define _XHEAACENCODER_H

#include <cstdint>
#include <cstddef>
#include <deque>
#include <vector>

struct xheaacenc_instance_handle;

namespace XheDrm {
struct LeadingExt { bool hasDefault; unsigned defaultLen; bool frag; };
struct ConfigInfo {
    std::vector<LeadingExt> leading; /* extension elements ahead of the SCE/CPE */
    bool stereo;
    int coreSbrFrameLengthIndex;
    unsigned stripBitsEstimate;
};
/* Convert the bits of an AudioSpecificConfig (AOT 42) to DRM xHEAACStaticConfig().
   loudness is the program loudness in LKFS, or NaN to omit. */
bool AscToDrmStaticConfig(const std::vector<uint8_t>& asc, unsigned ascBits,
                          double loudness, std::vector<uint8_t>& drmConfig, ConfigInfo& info);
/* Remove the leading extension elements from a USAC access unit */
bool StripAccessUnit(const ConfigInfo& info, const uint8_t* au, size_t n, std::vector<uint8_t>& out);
}

/* xHE-AAC encoder at 48 kHz */
class XheEncoder
{
public:
    XheEncoder();
    ~XheEncoder();
    /* Open the encoder for a super frame of superFrameBytes. Returns the xHEAACStaticConfig()
       for the SDC audio entity. */
    bool Start(int channels, int superFrameBytes, std::vector<uint8_t>& staticConfig);
    /* Feed interleaved 16 bit samples at 48 kHz, returns the access units which are ready */
    bool Process(const int16_t* pcm, size_t numInterleaved, std::vector<std::vector<uint8_t> >& frames);
    void Close();
    /* Just the static config for this channel count and super frame size, nothing is kept open */
    static bool StaticConfig(int channels, int superFrameBytes, std::vector<uint8_t>& staticConfig);
private:
    bool OpenEncoder(int channels, int iBitRate, int& iFrameSamples, std::vector<uint8_t>& asc, unsigned& ascBits);
    bool OpenEncoderAtOrBelow(int channels, int& iBitRate, int iStep, int& iFrameSamples, std::vector<uint8_t>& asc, unsigned& ascBits);
    xheaacenc_instance_handle* hEncoder;
    int iChannels;
    XheDrm::ConfigInfo info;
    std::vector<float> pending;
    double dLoudness;
    bool quiet;
};

/* DRM xHE-AAC audio super frame builder (ETSI ES 201 980 clause 5.3.1) */
class XHEAACSuperFrameEncoder
{
public:
    XHEAACSuperFrameEncoder() : superFrameSize(0), delayedBorder(-1), frames() {}
    void init(unsigned superFrameBytes);
    /* Queue a USAC access unit (without the audio frame CRC) */
    void push(const std::vector<uint8_t>& accessUnit);
    /* Fill one constant size super frame from the queued audio frames */
    void build(std::vector<uint8_t>& superFrame, unsigned bitReservoirLevel = 15);
    size_t queuedFrames() const { return frames.size(); }
private:
    struct Frame {
        std::vector<uint8_t> au;
        std::vector<uint8_t> out; /* access unit + CRC */
        size_t sent;
    };
    static void finalize(Frame& f);
    unsigned superFrameSize;
    int delayedBorder; /* 0xFFE/0xFFF, or -1 */
    std::deque<Frame> frames;
};

#endif
