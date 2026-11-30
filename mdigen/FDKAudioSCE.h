/******************************************************************************\
 * British Broadcasting Corporation
 * Copyright (c) 2016
 *
 * Author(s):  Julian Cable
 *
 * Live DRM audio encoder service component, using the DRM object types of the
 * fdk-aac fork (https://github.com/rafael2k/fdk-aac): DRM AAC, HE-AAC (SBR) and
 * HE-AAC v2 (parametric stereo), and xHE-AAC (USAC, audio_coding 3, 48 kHz). The DRM audio super frame (frame borders,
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

#ifndef _FDKAUDIOSCE_H
#define _FDKAUDIOSCE_H

#include <ServiceComponentEncoder.h>
#include "XheAacEncoder.h"
#include <alsa/asoundlib.h>
#include <sndfile.h>
#include <samplerate.h>
#include <vector>
#include <string>

class FDKAudioSCE : public ServiceComponentEncoder
{
public:
    FDKAudioSCE();
    virtual ~FDKAudioSCE();
    virtual void ReConfigure(const ServiceComponent&);
    virtual void NextFrame(std::vector<uint8_t>& buf, size_t max, double stoptime=0);
protected:
    void Close();
    bool OpenEncoder(int bitrate);
    bool OpenSource();
    /* read n sample frames (interleaved, srcChannels each) at the source rate */
    bool ReadSource(std::vector<float>& pcm, size_t frames);
    /* one 400 ms block of 16 bit samples at the encoder rate, encChannels interleaved */
    bool GetBlock(std::vector<int16_t>& block);
    void BuildSuperFrame(std::vector<uint8_t>& out);

    void* hAacEncoder;
    snd_pcm_t* hAlsa;
    SNDFILE* hFile;
    SRC_STATE* hSrc;
    bool misconfigured;
    bool isFile;
    int srcRate;        /* sample rate of the source */
    int srcChannels;    /* channels delivered by the source */
    int encChannels;    /* channels fed to the encoder */
    int encRate;        /* encoder input rate (core rate, doubled for SBR) */
    int aot;
    int frameLength;    /* samples per channel in an encoder frame */
    int numFrames;      /* audio frames per 400 ms super frame */
    int headerBytes;
    int payloadBytes;   /* bytes for frames, excluding header and CRCs */
    int higherBytes;    /* bytes of each frame in the higher protected part */
    bool isXhe;
    XheEncoder* xhe;
    XHEAACSuperFrameEncoder xheMux;
    std::vector<uint8_t> encOut;
    std::vector<float> resampled;
    size_t resampledPos;
};
#endif
