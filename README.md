# wscs
BBC World Service Content Server

## Live audio encoding (FDKAudioSCE, implementor `fdk`)

`mdigen` encodes DRM AAC, HE-AAC (SBR) and HE-AAC v2 (parametric stereo) itself with the DRM object
types of the fdk-aac fork <https://github.com/rafael2k/fdk-aac> (the plain upstream fdk-aac has no
DRM encoder). Build the fork and point the Makefile at it (`CXXINCS` and `LIBS`).
xHE-AAC (USAC, `audio_coding` 3) is supported too, with the fdk-xhe-aac library of the fork.

Examples: `mdigen/services-fdk-example.xml` (HE-AAC), `mdigen/services-xhe-example.xml` (xHE-AAC) and
`mdigen/services-two-audio-example.xml` (two xHE-AAC audio services in one 10 kHz mode B channel with
16-QAM MSC, 291 bytes each; tested on air 2026-11-30 with `dream --mdiin`).
In the audio component:

- `implementor="fdk"`, `audio_coding` 0 (AAC, HE-AAC) or 3 (xHE-AAC)
- `audio_mode`: 0 mono, 1 parametric stereo (needs `sbr` 1), 2 stereo
- `sampling_rate`: 12000 or 24000 (the AAC rate; with SBR the encoder runs at twice that); 48000 for xHE-AAC
- xHE-AAC: `audio_mode` 0 (mono) or 2 (stereo, parametric at low rates), `sbr` 0. The SDC audio entity
  carries the xHEAACStaticConfig() which `mdigen` gets from the encoder. The 4-QAM SDC does not have room
  for it on the narrow channels and in mode D: use `sdc_mode` 0 (16-QAM)
- `source_selector`: `file:/path/audio.wav` (any libsndfile format, looped, resampled) or
  `alsa:<device>` (live capture)

`bytes_per_frame` of the stream sets the bit rate, `bytes_better_protected` the size of the higher
protected part (header, CRCs and the first bytes of each frame).

Build (the library directories first, then `mdigen`):

    for d in common RSLib sdc sdixml dcp; do make -C $d; done
    make -C mdigen mdigen CXXINCS="-I<fork>/include/fdk-aac -I/usr/include/libxml2 -I. -I../sdixml -I../dcp -I../common -I../sdc -I../RSLib" \
        LIBS="-L../common -L../dcp -L../sdixml -L../sdc -L../RSLib -L<fork>/lib -lcommon -ldcp -lsdixml -lsdc -lrs -lstdc++ -lxml2 -lm -lrt -lz -lpcap"
(the Makefile links `-lfdk-xhe-aac -lfdk-aac`; add `-I<fork>/include` for `fdk-xhe-aac/xHEAACEnc.h`)

Tested by decoding the MDI file with `dream --rsiin dump.mdi` (https://github.com/rafael2k/dream, `main`) and with `dream --mdiin` (the modulator mode of the same Dream).
