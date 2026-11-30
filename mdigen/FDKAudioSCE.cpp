/******************************************************************************\
 * British Broadcasting Corporation
 * Copyright (c) 2016
 *
 * Author(s):  Julian Cable
 *
 * Live DRM audio encoder service component, using the DRM object types of the
 * fdk-aac fork (https://github.com/rafael2k/fdk-aac): DRM AAC, HE-AAC (SBR) and
 * HE-AAC v2 (parametric stereo). The DRM audio super frame (frame borders,
 * higher protected part, CRCs, lower protected part) is built here.
 *
 * source_selector:
 *    file:<path>      any file libsndfile reads, looped
 *    alsa:<device>    ALSA capture device, for example alsa:default
 *    <device>         same as alsa:<device>
 *
 ******************************************************************************
 *
 * This program is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free Software
 * Foundation; either version 2 of the License, or (at your option) any later
 * version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the GNU General Public License along with
 * this program; if not, write to the Free Software Foundation, Inc.,
 * 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 *
\******************************************************************************/


#include "FDKAudioSCE.h"
#include <aacenc_lib.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <iostream>
#include <algorithm>

using namespace std;

/* DRM object types of the fdk-aac fork, AOT_DRM_AAC, AOT_DRM_SBR, AOT_DRM_MPEG_PS of FDK_audio.h */
enum { DRM_AAC = 143, DRM_SBR = 144, DRM_MPEG_PS = 145 };

namespace {
class BitWriter {
public:
    void put(unsigned v, int bits) {
        for (int i = bits - 1; i >= 0; i--) {
            if (nbits % 8 == 0) data.push_back(0);
            if ((v >> i) & 1) data.back() |= uint8_t(0x80 >> (nbits % 8));
            nbits++;
        }
    }
    vector<uint8_t> data;
    int nbits = 0;
};
}

FDKAudioSCE::FDKAudioSCE()
    : ServiceComponentEncoder(), hAacEncoder(NULL), hAlsa(NULL), hFile(NULL), hSrc(NULL),
      misconfigured(true), isFile(false), srcRate(0), srcChannels(0), encChannels(0), encRate(0),
      aot(DRM_AAC), frameLength(0), numFrames(0), headerBytes(0), payloadBytes(0), higherBytes(0),
      isXhe(false), xhe(NULL), xheMux(), encOut(), resampled(), resampledPos(0)
{
}

FDKAudioSCE::~FDKAudioSCE()
{
    Close();
}

void FDKAudioSCE::Close()
{
    if (hAacEncoder) {
        HANDLE_AACENCODER h = static_cast<HANDLE_AACENCODER>(hAacEncoder);
        aacEncClose(&h);
        hAacEncoder = NULL;
    }
    delete xhe;
    xhe = NULL;
    if (hAlsa) {
        snd_pcm_close(hAlsa);
        hAlsa = NULL;
    }
    if (hFile) {
        sf_close(hFile);
        hFile = NULL;
    }
    if (hSrc) {
        src_delete(hSrc);
        hSrc = NULL;
    }
    resampled.clear();
    resampledPos = 0;
}

bool FDKAudioSCE::OpenEncoder(int bitrate)
{
    if (hAacEncoder) {
        HANDLE_AACENCODER h = static_cast<HANDLE_AACENCODER>(hAacEncoder);
        aacEncClose(&h);
        hAacEncoder = NULL;
    }
    HANDLE_AACENCODER h = NULL;
    if (aacEncOpen(&h, 0x01 | 0x02 | 0x04 | 0x08, 2) != AACENC_OK)
        return false;
    AACENC_ERROR e = AACENC_OK;
#define SETP(p, v) do { e = aacEncoder_SetParam(h, p, UINT(v)); \
    if (e != AACENC_OK) { aacEncClose(&h); return false; } } while (0)
    SETP(AACENC_AOT, aot);
    SETP(AACENC_SAMPLERATE, encRate);
    SETP(AACENC_CHANNELMODE, encChannels == 1 ? MODE_1 : MODE_2);
    SETP(AACENC_BITRATE, bitrate);
    /* a DRM super frame has a fixed payload: no frame may be larger than the average */
    SETP(AACENC_PEAK_BITRATE, bitrate);
    SETP(AACENC_TRANSMUX, TT_MP4_RAW);
#undef SETP
    if (aacEncEncode(h, NULL, NULL, NULL, NULL) != AACENC_OK) {
        aacEncClose(&h);
        return false;
    }
    AACENC_InfoStruct info;
    if (aacEncInfo(h, &info) != AACENC_OK) {
        aacEncClose(&h);
        return false;
    }
    frameLength = int(info.frameLength);
    encOut.assign(size_t(info.maxOutBufBytes) + 16, 0);
    hAacEncoder = h;
    return true;
}

bool FDKAudioSCE::OpenSource()
{
    string sel = current.source_selector;
    isFile = false;
    if (sel.compare(0, 5, "file:") == 0) {
        isFile = true;
        sel = sel.substr(5);
    } else if (sel.compare(0, 5, "alsa:") == 0) {
        sel = sel.substr(5);
    }
    if (isFile) {
        SF_INFO sfinfo;
        memset(&sfinfo, 0, sizeof(sfinfo));
        hFile = sf_open(sel.c_str(), SFM_READ, &sfinfo);
        if (hFile == NULL) {
            cerr << "FDKAudio: can't open " << sel << ": " << sf_strerror(NULL) << endl;
            return false;
        }
        srcRate = sfinfo.samplerate;
        srcChannels = sfinfo.channels;
    } else {
        int err = snd_pcm_open(&hAlsa, sel.c_str(), SND_PCM_STREAM_CAPTURE, 0);
        if (err < 0) {
            cerr << "FDKAudio: can't open audio device " << sel << ": " << snd_strerror(err) << endl;
            hAlsa = NULL;
            return false;
        }
        snd_pcm_hw_params_t* hw = NULL;
        snd_pcm_hw_params_alloca(&hw);
        srcChannels = 2;
        unsigned rate = 48000;
        if ((err = snd_pcm_hw_params_any(hAlsa, hw)) < 0
            || (err = snd_pcm_hw_params_set_access(hAlsa, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0
            || (err = snd_pcm_hw_params_set_format(hAlsa, hw, SND_PCM_FORMAT_S16_LE)) < 0
            || (err = snd_pcm_hw_params_set_channels(hAlsa, hw, 2)) < 0
            || (err = snd_pcm_hw_params_set_rate_near(hAlsa, hw, &rate, 0)) < 0
            || (err = snd_pcm_hw_params(hAlsa, hw)) < 0) {
            cerr << "FDKAudio: can't set up audio device " << sel << ": " << snd_strerror(err) << endl;
            snd_pcm_close(hAlsa);
            hAlsa = NULL;
            return false;
        }
        srcRate = int(rate);
        snd_pcm_prepare(hAlsa);
    }
    int error = 0;
    hSrc = src_new(SRC_SINC_MEDIUM_QUALITY, encChannels, &error);
    if (hSrc == NULL) {
        cerr << "FDKAudio: resampler: " << src_strerror(error) << endl;
        return false;
    }
    return true;
}

void FDKAudioSCE::ReConfigure(const ServiceComponent& config)
{
    ServiceComponentEncoder::ReConfigure(config);
    Close();
    misconfigured = true;
    current.misconfiguration = true;

    isXhe = config.audio_coding == ServiceComponent::AUDIO_CODING_XHE_AAC;
    if (config.audio_coding != 0 && !isXhe) {
        cerr << "FDKAudio: audio_coding must be 0 (AAC) or 3 (xHE-AAC)" << endl;
        return;
    }
    if (isXhe) {
        if (config.audio_mode != 0 && config.audio_mode != 2) {
            cerr << "FDKAudio: xHE-AAC audio_mode must be 0 (mono) or 2 (stereo)" << endl;
            return;
        }
        if (config.audio_sampling_rate != 48000) {
            cerr << "FDKAudio: xHE-AAC sampling_rate must be 48000" << endl;
            return;
        }
        encChannels = config.audio_mode == 0 ? 1 : 2;
        encRate = 48000;
        xhe = new XheEncoder();
        vector<uint8_t> staticConfig;
        if (!xhe->Start(encChannels, config.bytes_per_frame, staticConfig)) {
            cerr << "FDKAudio: can't open the xHE-AAC encoder for " << config.bytes_per_frame
                 << " bytes per super frame" << endl;
            Close();
            return;
        }
        current.audio_config = staticConfig;
        xheMux.init(unsigned(config.bytes_per_frame));
        if (!OpenSource()) {
            Close();
            return;
        }
        cerr << "FDKAudio: xHE-AAC, " << encChannels << " channel(s), 48000 Hz, super frame "
             << config.bytes_per_frame << " bytes, source " << current.source_selector
             << " at " << srcRate << " Hz" << endl;
        misconfigured = false;
        current.misconfiguration = false;
        return;
    }
    if (config.audio_mode < 0 || config.audio_mode > 2) {
        cerr << "FDKAudio: audio_mode must be 0 (mono), 1 (parametric stereo) or 2 (stereo)" << endl;
        return;
    }
    const int core = config.audio_sampling_rate;
    if (core != 12000 && core != 24000) {
        cerr << "FDKAudio: sampling rate must be 12000 or 24000" << endl;
        return;
    }
    const bool sbr = config.SBR == 1 || config.audio_mode == 1;
    if (config.audio_mode == 1 && config.SBR != 1)
        cerr << "FDKAudio: parametric stereo needs SBR, SBR flag should be 1" << endl;
    encChannels = config.audio_mode == 0 ? 1 : 2;
    encRate = sbr ? 2 * core : core;
    aot = config.audio_mode == 1 ? DRM_MPEG_PS : (sbr ? DRM_SBR : DRM_AAC);
    numFrames = core == 12000 ? 5 : 10;
    headerBytes = ((numFrames - 1) * 12 + 7) / 8;
    payloadBytes = config.bytes_per_frame - headerBytes - numFrames;
    if (payloadBytes <= 0) {
        cerr << "FDKAudio: bytes_per_frame " << config.bytes_per_frame << " too small" << endl;
        return;
    }
    const int hp = config.bytes_better_protected - headerBytes - numFrames;
    higherBytes = hp > 0 ? hp / numFrames : 0;

    /* the frame length does not depend on the bit rate, but the bit rate has to be one
       the encoder accepts to initialise, so find one first */
    static const int rates[] = { 64000, 48000, 32000, 24000, 16000, 12000, 8000 };
    bool ok = false;
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]) && !ok; i++)
        ok = OpenEncoder(rates[i]);
    if (!ok) {
        cerr << "FDKAudio: can't open the encoder" << endl;
        return;
    }
    const double frameSeconds = 0.4 / numFrames;
    const int bitrate = int(double(payloadBytes / numFrames) * 8.0 / frameSeconds);
    if (!OpenEncoder(bitrate)) {
        cerr << "FDKAudio: encoder refuses " << bitrate << " bit/s for this configuration" << endl;
        Close();
        return;
    }
    if (!OpenSource()) {
        Close();
        return;
    }
    cerr << "FDKAudio: " << (aot == DRM_MPEG_PS ? "HE-AAC v2" : aot == DRM_SBR ? "HE-AAC" : "AAC")
         << ", " << encChannels << " channel(s), " << encRate << " Hz, " << bitrate << " bit/s, "
         << numFrames << " frames/super frame, source " << current.source_selector
         << " at " << srcRate << " Hz" << endl;
    misconfigured = false;
    current.misconfiguration = false;
}

bool FDKAudioSCE::ReadSource(vector<float>& pcm, size_t frames)
{
    pcm.assign(frames * size_t(encChannels), 0.0f);
    if (isFile) {
        vector<float> in(frames * size_t(srcChannels));
        size_t got = 0;
        int rewinds = 0;
        while (got < frames) {
            sf_count_t n = sf_readf_float(hFile, &in[got * size_t(srcChannels)], sf_count_t(frames - got));
            if (n <= 0) {
                if (++rewinds > 2)
                    return false;
                sf_seek(hFile, 0, SEEK_SET); /* loop */
                continue;
            }
            got += size_t(n);
        }
        for (size_t i = 0; i < frames; i++)
            for (int c = 0; c < encChannels; c++)
                pcm[i * size_t(encChannels) + size_t(c)] = in[i * size_t(srcChannels) + size_t(min(c, srcChannels - 1))];
        return true;
    }
    vector<int16_t> in(frames * size_t(srcChannels));
    size_t got = 0;
    while (got < frames) {
        snd_pcm_sframes_t n = snd_pcm_readi(hAlsa, &in[got * size_t(srcChannels)], snd_pcm_uframes_t(frames - got));
        if (n < 0) {
            n = snd_pcm_recover(hAlsa, int(n), 1);
            if (n < 0)
                return false;
            continue;
        }
        got += size_t(n);
    }
    for (size_t i = 0; i < frames; i++)
        for (int c = 0; c < encChannels; c++)
            pcm[i * size_t(encChannels) + size_t(c)] = float(in[i * size_t(srcChannels) + size_t(min(c, srcChannels - 1))]) / 32768.0f;
    return true;
}

bool FDKAudioSCE::GetBlock(vector<int16_t>& block)
{
    const size_t want = size_t(encRate) * 4 / 10 * size_t(encChannels);
    const double ratio = double(encRate) / double(srcRate);
    const size_t chunk = size_t(srcRate / 10);
    while (resampled.size() - resampledPos < want) {
        vector<float> in;
        if (!ReadSource(in, chunk))
            return false;
        vector<float> out(size_t(double(chunk) * ratio) + 64 * size_t(encChannels));
        SRC_DATA d;
        memset(&d, 0, sizeof(d));
        d.data_in = &in[0];
        d.input_frames = long(chunk);
        d.data_out = &out[0];
        d.output_frames = long(out.size() / size_t(encChannels));
        d.src_ratio = ratio;
        d.end_of_input = 0;
        int err = src_process(hSrc, &d);
        if (err) {
            cerr << "FDKAudio: resampler: " << src_strerror(err) << endl;
            return false;
        }
        if (resampledPos > 0) {
            resampled.erase(resampled.begin(), resampled.begin() + long(resampledPos));
            resampledPos = 0;
        }
        resampled.insert(resampled.end(), out.begin(), out.begin() + long(d.output_frames_gen) * encChannels);
    }
    block.resize(want);
    for (size_t i = 0; i < want; i++) {
        float v = resampled[resampledPos + i] * 32768.0f;
        block[i] = int16_t(max(-32768.0f, min(32767.0f, v)));
    }
    resampledPos += want;
    return true;
}

void FDKAudioSCE::BuildSuperFrame(vector<uint8_t>& out)
{
    vector<int16_t> block;
    out.assign(size_t(current.bytes_per_frame), 0);
    if (!GetBlock(block)) {
        cerr << "FDKAudio: no audio" << endl;
        return;
    }
    if (isXhe) {
        vector< vector<uint8_t> > frames;
        xhe->Process(&block[0], block.size(), frames);
        for (size_t i = 0; i < frames.size(); i++)
            xheMux.push(frames[i]);
        xheMux.build(out);
        if (out.size() != size_t(current.bytes_per_frame))
            out.resize(size_t(current.bytes_per_frame), 0);
        return;
    }
    vector< vector<uint8_t> > frame;
    frame.resize(size_t(numFrames));
    vector<uint8_t> crc(size_t(numFrames), 0);
    HANDLE_AACENCODER h = static_cast<HANDLE_AACENCODER>(hAacEncoder);
    for (int j = 0; j < numFrames; j++) {
        void* inPtr[] = { &block[size_t(j) * size_t(frameLength) * size_t(encChannels)] };
        INT inId[] = { IN_AUDIO_DATA };
        INT inSize[] = { INT(size_t(frameLength) * size_t(encChannels) * sizeof(int16_t)) };
        INT inElSize[] = { INT(sizeof(int16_t)) };
        void* outPtr[] = { &encOut[0] };
        INT outId[] = { OUT_BITSTREAM_DATA };
        INT outSize[] = { INT(encOut.size()) };
        INT outElSize[] = { 1 };
        AACENC_BufDesc inDesc = { 1, inPtr, inId, inSize, inElSize };
        AACENC_BufDesc outDesc = { 1, outPtr, outId, outSize, outElSize };
        AACENC_InArgs inArgs = { INT(size_t(frameLength) * size_t(encChannels)), 0 };
        AACENC_OutArgs outArgs;
        AACENC_ERROR e = aacEncEncode(h, &inDesc, &outDesc, &inArgs, &outArgs);
        if (e != AACENC_OK) {
            cerr << "FDKAudio: encoder error " << hex << int(e) << dec << endl;
            continue;
        }
        if (outArgs.numOutBytes <= 1)
            continue; /* start up delay */
        crc[size_t(j)] = encOut[0];
        frame[size_t(j)].assign(encOut.begin() + 1, encOut.begin() + outArgs.numOutBytes);
    }
    /* if the frames do not fit, drop whole frames from the end: cutting bytes would corrupt the
       frames after the cut, the borders in the header would no longer match */
    size_t total = 0;
    for (int j = 0; j < numFrames; j++)
        total += frame[size_t(j)].size();
    static bool warned = false;
    if (total > size_t(payloadBytes)) {
        if (!warned) {
            warned = true;
            cerr << "FDKAudio: " << total << " bytes of audio do not fit the " << payloadBytes
                 << " byte payload: the bit rate is below what the encoder can do, frames are dropped" << endl;
        }
        for (int j = numFrames - 1; j >= 0 && total > size_t(payloadBytes); j--) {
            total -= frame[size_t(j)].size();
            frame[size_t(j)].clear();
        }
    }
    BitWriter bw;
    unsigned border = 0;
    for (int j = 0; j < numFrames - 1; j++) {
        border += unsigned(frame[size_t(j)].size());
        bw.put(border, 12);
    }
    if ((numFrames - 1) & 1)
        bw.put(0, 4);
    /* higher protected part: the first bytes of each frame, then its CRC */
    for (int j = 0; j < numFrames; j++) {
        for (int i = 0; i < higherBytes; i++)
            bw.put(size_t(i) < frame[size_t(j)].size() ? frame[size_t(j)][size_t(i)] : 0, 8);
        bw.put(crc[size_t(j)], 8);
    }
    /* lower protected part */
    for (int j = 0; j < numFrames; j++)
        for (size_t i = size_t(higherBytes); i < frame[size_t(j)].size(); i++)
            bw.put(frame[size_t(j)][i], 8);
    if (bw.data.size() > out.size())
        bw.data.resize(out.size());
    copy(bw.data.begin(), bw.data.end(), out.begin());
}

void FDKAudioSCE::NextFrame(vector<uint8_t>& buf, size_t max, double)
{
    const size_t n = current.bytes_per_frame > 0 ? size_t(current.bytes_per_frame) : 0;
    if (n > max || n == 0)
        return;
    if (misconfigured) {
        buf.insert(buf.end(), n, 0);
        return;
    }
    vector<uint8_t> sf;
    BuildSuperFrame(sf);
    buf.insert(buf.end(), sf.begin(), sf.end());
}
