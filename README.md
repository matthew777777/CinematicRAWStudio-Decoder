# Cinematic RAW Studio — Decoder

C++20 clean-room decoder and container reader for `.CRAW`, written from
`../CinematicRAWStudio-Spec/SPEC.md`. Hardened for untrusted input
(bounds checks, CRC per chunk and per frame, crashed-file recovery).

```
cmake -S . -B build -G Ninja && ninja -C build
./build/craw_dec_conformance          # bit-exact + corruption rejection
./build/craw_dec info|verify|frames file.craw [out_dir]
cmake -B build-fuzz -DCRAW_FUZZ=ON -DCMAKE_CXX_COMPILER=$(brew --prefix llvm)/bin/clang++   # libFuzzer
scripts/build_android.sh              # Release arm64-v8a (NDK)
```
License: Apache-2.0.

## Easy install: Mac, Linux and Windows

Install the complete toolset once with the
[shared installer](https://github.com/matthew777777/CinematicRAWStudio-Spec/blob/main/GETTING_STARTED.md).
It fetches the sibling repos and dependencies automatically.

Mac/Linux:

```sh
curl -fsSL https://raw.githubusercontent.com/matthew777777/CinematicRAWStudio-Spec/main/scripts/install.sh | bash
```

Windows PowerShell:

```powershell
& ([scriptblock]::Create((irm https://raw.githubusercontent.com/matthew777777/CinematicRAWStudio-Spec/main/scripts/install.ps1)))
```

Open a new terminal, then use `craw` for the editor,
`craw mount "take.craw"` for Resolve, `craw unmount` to close mounts,
or `craw export "take.craw"` to save CinemaDNG and sound.


## DaVinci Resolve workflow

End users: see **GETTING_STARTED.md** in CinematicRAWStudio-Spec — the
installer sets up one-click mounting (`CRAW Mount.app`, `craw-mount`).

### craw_mount (FUSE: fuse-t on macOS, libfuse 2 on Linux, WinFsp on Windows)

```
craw_mount MOUNTPOINT take.craw --flat [-f]        # one take, files at the root
craw_mount MOUNTPOINT a.craw b.craw [-f]           # several takes, one folder each
umount MOUNTPOINT                                  # (Linux: fusermount -u)
```
- Read-only; every take shows `<name>_NNNNNN.dng` and `<name>.wav`.
- DNGs are built on demand with an LRU cache and 4-frame read-ahead; every
  frame of a take has the same size (pixel data at a fixed padded offset), so
  listings need no decoding.
- Without `-f` it daemonises; `-f` keeps it in the foreground (logs to stderr).

### craw2dng

```
craw2dng take.craw OUT_DIR [--frames FIRST-LAST] [--no-audio] [--threads N]
```
Writes `OUT_DIR/<name>/<name>_NNNNNN.dng` and `<name>.wav`.

### DNG contents (both tools)

CFA pixels bit-exact to the recording · CFAPattern · BlackLevel (2x2, dynamic
per frame when recorded) · WhiteLevel · ColorMatrix/ForwardMatrix/
CameraCalibration 1+2 with illuminants · AsShotNeutral · ISO · ExposureTime ·
CinemaDNG FrameRate + TimeCodes · lens-shading map as OpcodeList2 GainMap
(one per CFA phase) · orientation only from an explicit capture `orientation`
key (landscape video is never rotated by the sensor mount angle). Metadata is
read from the SPEC.md META layout or the flat RawLens keys.

### FSKit module (macOS 26+, no FUSE)

`tools/fskit` — `mount -F -t crawfs take.craw MOUNTPOINT`. Requires an Apple
Development certificate and provisioning profile; see `tools/fskit/README.md`.

### Verified (macOS)

8 real 4080x2040 frames: DNG pixels byte-identical to the source both exported
and mounted; LibRaw (`dcraw_emu`) develops them; exiftool shows all tags;
float32 stereo WAV reads correctly; sequential reads ~42 ms/frame through the
mount.

## Previews for galleries

```cpp
craw::Reader r(fd, "take");                          // or a path
std::string_view jpeg = r.thumbnail();               // embedded, upright sRGB; empty if none
craw::RgbImage image = r.thumbnailRgb();             // stored as CRAW RGB: width, height, 8-bit RGB
```

A take can hold either form or both; `image.width` is 0 when there is no CRAW one.

`craw_dec preview take.craw out.jpg` (or `out.ppm` for the CRAW form) does the same from
a terminal. An Android
app can copy the Spec's one-file
[CrawPreview.kt](https://github.com/matthew777777/CinematicRAWStudio-Spec/blob/main/examples/android/CrawPreview.kt)
and use no native code. For takes without a preview, decode a frame and draw it
yourself, for example with the Encoder's
[`examples/preview`](https://github.com/matthew777777/CinematicRAWStudio-Encoder/tree/main/examples/preview).

## Recording codec and audio compatibility

Codecs 1, 2 and 4 are deprecated and remain readable. Codec 6 is lossy: it decodes to samples rounded below the sensor noise. Existing IDs
are not reassigned to future codecs. “Fast” and “Compact” are historical names,
not a speed or compression ranking.
See the [shared evidence and benchmark guide](https://github.com/matthew777777/CinematicRAWStudio-Spec/blob/main/BENCHMARKS.md)
and [2026-10-30 comparison](https://github.com/matthew777777/CinematicRAWStudio-Spec/tree/main/results/comparison-20261030)
for identical-RAW CRAW/JPEG XL payload sizes, encode/decode CPU and wall time,
memory and sustained isolated device loops. Those tests do not establish
actual Resolve import, mount performance or sustained capture.

Both CRAW-Live (codec 2) and CRAW-Fast (codec 1) decode to the original RAW
samples. Payloads without a frame CRC rely on the container chunk CRC32C.
WAV exports use integer PCM, retaining 16/24-bit source precision and
converting float to 24-bit. They include Broadcast WAV timecode and RIFF
padding for odd-length audio. NaN float samples become silence; infinities
clip to full scale. `ctest --test-dir build-release --output-on-failure`
checks conformance and WAV output, including arbitrary partial reads used
by the virtual mount.

In Resolve, place the video and WAV at the same timeline start. See the
[sibling getting-started guide](../CinematicRAWStudio-Spec/GETTING_STARTED.md).

## Desktop recompression (`craw compact`)

With the sibling Encoder checkout present, the tools build also produces
`craw_compact in.craw out.craw`; the desktop wrapper exposes this as
`craw compact in.craw out.craw`. Set `-DCRAW_BUILD_COMPACT=ON` and, if needed,
`-DCRAW_ENCODER_DIR=/path/to/CinematicRAWStudio-Encoder` to require it.
Decoder-only and Android builds can use `-DCRAW_BUILD_COMPACT=OFF`; codec 4
decoding itself has no Encoder dependency.

Compaction decodes, re-encodes and checks every frame bit for bit. It keeps an
original payload if the new one is not smaller, copies frame records and ancillary
chunks exactly, and rebuilds the seek index. Output publication refuses existing
paths. It requires a complete indexed input, creates a temporary file beside the
output, and removes that file after errors. Publication uses a hard link, so the
output filesystem must support hard links. Repair incomplete recordings first.

The output codec is CRAW Dense (5). `craw_compact --codec 4` still writes the
deprecated CRAW Compact for readers without codec 5. Dense files were 11 %
smaller on 16 test frames, and Dense is faster both ways.

Codec 4 and mixed-codec takes work through the shared decoder in `craw_dec`,
`craw2dng`, `craw_mount`, FSKit and the TUI. Compact decode is slower than Live v2;
see the sibling Spec's `results/codec4-20261028/REPORT.md` for measured costs.


## Codec list for apps

`<craw/CodecNames.h>` has the codecs to offer as a name/ID array, fastest first.
Each lossless entry is slower than the one before it and makes smaller files.
Build menus from it and they follow the library:

```cpp
for (const craw::CodecInfo& c : craw::kCodecs)   // {"CRAW Live", 3}, {"CRAW Dense", 5}, ...
    menu.add(c.name, c.id);
craw::codecDisplayName(5);                       // "CRAW Dense"
```

Save the ID, not the name or the position. If a saved ID is no longer listed, use
`craw::kDefaultCodec`. `craw::kDeprecatedCodecs` holds codecs 1, 2 and 4: still
encoded and decoded, not for new recordings. An entry with `lossless == false`
(ID 6) needs a noise model (`craw::setNoiseSteps`).

## Codec display names

| ID | Display name | Historical names / aliases |
|---:|---|---|
| 1 | **CRAW Balanced — Legacy** (deprecated) | CRAW Balanced, CRAW-Fast, Fast |
| 2 | **CRAW Live v1 — Legacy** (deprecated) | CRAW-Live, CRAW-Live v1, Live v1 |
| 3 | **CRAW Live** | CRAW-Live v2, Live v2 |
| 4 | **CRAW Compact — Legacy** (deprecated) | CRAW-Compact, Compact — Offline, Desktop Compact |
| 5 | **CRAW Dense** | — |
| 6 | **CRAW Live VL — Visually Lossless** (lossy) | — |

These are display names. Codec IDs, encoded bytes, saved numeric preferences
and legacy metadata strings retain their existing meanings. Existing recordings
are not rewritten. Historical benchmark reports keep their original labels;
use the IDs to match them to this table. New recordings use Live, Dense or Live VL.
Deprecated codecs stay readable for good; another codec beats each of them (see
the Spec's BENCHMARKS.md).


### DCG/DSG RAW14

The payload header controls sample decoding; a static `whiteLevel: 1023` must
not turn a 14-bit payload into 10-bit pixels. Packed CinemaDNG output keeps at
least the encoded frame depth even when calibration metadata is lower. Valid
per-frame dynamic black/white levels continue to override container defaults for
development and DNG tags. No rescaling is needed to decode composed DCG samples.
Shared `dcg14_gbrg_codec*` fixtures verify exact 14-bit decoding for codecs 1–4.
