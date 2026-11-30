# wscs
BBC World Service Content Server

## Live audio encoding (FDKAudioSCE, implementor `fdk`)

`mdigen` encodes DRM AAC, HE-AAC (SBR) and HE-AAC v2 (parametric stereo) itself with the DRM object
types of the fdk-aac fork <https://github.com/rafael2k/fdk-aac> (the plain upstream fdk-aac has no
DRM encoder). Build the fork and point the Makefile at it (`CXXINCS` and `LIBS`).
xHE-AAC is not supported yet.

Example: `mdigen/services-fdk-example.xml`. In the audio component:

- `implementor="fdk"`, `audio_coding` 0
- `audio_mode`: 0 mono, 1 parametric stereo (needs `sbr` 1), 2 stereo
- `sampling_rate`: 12000 or 24000 (the AAC rate; with SBR the encoder runs at twice that)
- `source_selector`: `file:/path/audio.wav` (any libsndfile format, looped, resampled) or
  `alsa:<device>` (live capture)

`bytes_per_frame` of the stream sets the bit rate, `bytes_better_protected` the size of the higher
protected part (header, CRCs and the first bytes of each frame).

Build (the library directories first, then `mdigen`):

    for d in common RSLib sdc sdixml dcp; do make -C $d; done
    make -C mdigen mdigen CXXINCS="-I<fork>/include/fdk-aac -I/usr/include/libxml2 -I. -I../sdixml -I../dcp -I../common -I../sdc -I../RSLib" \
        LIBS="-L../common -L../dcp -L../sdixml -L../sdc -L../RSLib -L<fork>/lib -lcommon -ldcp -lsdixml -lsdc -lrs -lstdc++ -lxml2 -lm -lrt -lz -lpcap"

Tested by decoding the MDI file with `dream --rsiin dump.mdi` (Dream, branch xhe-aac-tx).
