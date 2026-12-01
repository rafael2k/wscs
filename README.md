# wscs
BBC World Service Content Server

`mdigen` builds a DRM multiplex (FAC, SDC and the MSC streams: audio, text messages, data) from an
XML description and sends it as MDI (DCP/AF packets, ETSI TS 102 820 and TS 102 821) over UDP or to
a file. A DRM modulator takes it from there: Dream (<https://github.com/rafael2k/dream>, `main`)
with `--mdiin`. Dream can also decode the MDI directly, without a modulator, with `--rsiin`.

What is new in this fork, all tested with Dream `main`:

- live audio encoding in `mdigen` itself: AAC, HE-AAC, HE-AAC v2 and xHE-AAC (below);
- several services in one channel (two xHE-AAC audio services on air on 2026-11-30);
- data services: MOT slideshow and Journaline (below). This needed two fixes in `mdigen`: the MOT
  input directory is scanned again (the FAM monitor it relied on is gone, so no file was ever sent),
  and a packet-mode stream with spare room no longer hangs `mdigen` (the filler packet replaced the
  frame instead of being added to it);
- on air through Dream's modulator into an sBitx (radiod), locked to the content server's clock
  (below);
- the fdk-aac fork as a submodule, built by `make` (below);
- builds with current compilers.

## Examples

The examples are in [`examples/`](examples). Each is a complete services file; change the
`source_selector` of the audio to your own file and the `mdi_destination` to your modulator.

| File | Channel | Services |
|---|---|---|
| `services-fdk-example.xml` | mode B, 10 kHz, 64-QAM | HE-AAC mono (776 bytes/frame) with a slideshow (272 bytes) |
| `services-xhe-example.xml` | mode B, 10 kHz, 64-QAM | xHE-AAC mono, 1048 bytes/frame |
| `services-two-audio-example.xml` | mode B, 10 kHz, 16-QAM | two xHE-AAC audio services, 291 bytes each (on air 2026-11-30) |
| `services-slideshow-example.xml` | mode B, 10 kHz, 16-QAM | xHE-AAC audio (291 bytes) with a slideshow, and a Journaline news service (sharing 291 bytes) |

`examples/slides/` holds three test images, and `examples/mdigen.conf` runs the slideshow example:

    cd examples && ../mdigen/mdigen mdigen.conf

Relative paths, in `mdigen.conf` and in the services file, are taken from the current directory.
`mdigen` also writes `processed.xml` and `test.xml` (the configuration as it read it) there.

## Live audio encoding (FDKAudioSCE, implementor `fdk`)

`mdigen` encodes DRM AAC, HE-AAC (SBR) and HE-AAC v2 (parametric stereo) itself with the DRM object
types of the fdk-aac fork <https://github.com/rafael2k/fdk-aac> (the plain upstream fdk-aac has no
DRM encoder). xHE-AAC (USAC, `audio_coding` 3) uses the fdk-xhe-aac library of the same fork.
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
protected part (header, CRCs and the first bytes of each frame). The streams of a channel must add
up to the MSC capacity; `mdigen` prints "MSC Capacity OK n available and m requested".

A second component in the audio stream, `implementor="FixedText"`, sends its `source_selector` as
the text message.

## Data services

A data stream is a stream with `xsi:type="data_packet_mode"`, with one component of
`xsi:type="data_packet"` per sub-stream (packet id 0, 1, ... in order). `packet_length` (1 to 255)
is the data field of each packet; a packet is 3 bytes longer, and `bytes_per_frame` should be a
multiple of it. A component can ask for a `target_bitrate` (bit/s); the others share the rest.

A service refers to a component by its `id`. A `<data_ref>` in a service which has an `<audio_ref>`
makes it programme associated data (the slideshow of that audio service); a service with only a
`<data_ref>` is a data service.

- **MOT slideshow** (ETSI TS 101 499): `implementor="MOT"`, `directory_mode` 0 (header mode),
  `application_domain` 1, `application_data` `0002`. `source_selector` is a directory, and every file
  in it is sent in turn under its file name: JPEG or PNG, 320x240, a few kB (at 4.5 kbit/s a 10 kB
  image takes 18 s). The directory is scanned every 2 s: new files are added, changed ones are sent
  again under a new transport id, deleted ones are dropped. Names starting with a dot are skipped, so
  write a new image under a dot name and rename it when it is complete.
- **MOT broadcast website**: the same with `directory_mode` 1, `application_data` `0003` and the
  index page in `<profiles>`; files in subdirectories are sent too. See `mdigen/services.xml` (not
  tested here: Dream needs Qt WebEngine to show it).
- **Journaline** (ETSI TS 102 979): `implementor="JML"`, `application_domain` 1, `application_data`
  `044A00000000`. It sends a fixed demonstration carousel of five news pages built into `mdigen`
  (`JMLSCE.cpp`); `source_selector` must be present but is not read yet.

In Dream, the slideshow is under View, Multimedia Dialog (Alt+U), and Journaline opens when its
service is selected. Dream hands each slide to the viewer only once, so open the viewer before the
slides come in.

The other implementors in `BBCSceFactory.cpp` (`TextFile`, `DUFile`, `PacketFile`, `TimedText`,
`TickerText`, `udpText`, `CTAudioFile`, `CTAudioMem`) come from the BBC code and have not been tested
here.

## Sending to a modulator

`mdi_destination` in the services file is `dcp.udp://<host>:<port>?interface=<local address>` or
`dcp.file://<path>`.

On the transmitter, `dream -t --mdiin <port>` modulates it. For radiod on the sBitx, which feeds
Dream's input and takes its I/Q output, add `-I -mono -O -`. The transmitter keeps 1.2 s of frames
in hand and resamples its output to follow the content server's clock. It settles at the offset of
the radio's sample clock from the clock of the PC running `mdigen`: about +300 ppm for the sBitx on
the bench on 2026-12-01, 15 minutes on air with no frame lost. Keep that PC on NTP, and have it slew
its clock rather than step it while running. See `docs/MDI-INPUT-DESIGN.md` in Dream.

To check a multiplex without a modulator, write it to a file and decode it with
`dream --rsiin dump.mdi`.

## Build

Dependencies (Debian names): `cmake libxml2-dev zlib1g-dev libpcap-dev libsndfile1-dev
libsamplerate0-dev libasound2-dev`.

The fdk-aac fork <https://github.com/rafael2k/fdk-aac> (`master`: the DRM AAC / HE-AAC encoder in
libfdk-aac, the xHE-AAC encoder in libfdk-xhe-aac) is a git submodule in `fdk-aac/`, the same code
Dream vendors in `libs/fdk-aac`. Clone with it and build everything:

    git clone --recurse-submodules https://github.com/rafael2k/wscs.git
    cd wscs && make -j4

(in an existing clone: `git submodule update --init`). `make` builds fdk-aac static with cmake into
`fdk-aac-build/prefix`, then the library directories, then `mdigen/mdigen`, linked statically
against it. To use a fork installed elsewhere instead: `make FDK_PREFIX=/usr/local` (or
`make -C mdigen mdigen FDK_PREFIX=...` once the library directories are built).
`git submodule update --remote fdk-aac` moves the submodule to the fork's latest `master`.

Licence: fdk-aac is under the Fraunhofer FDK AAC licence (`fdk-aac/NOTICE`), which is not GPL
compatible for binary distribution and gives no patent licence.

The CI build (GitHub Actions, Ubuntu) keeps the binary as the `mdigen-ubuntu-latest` artifact of
each run, with fdk-aac's `NOTICE`.
