# Cinematic RAW Studio — Decoder

**Every CRAW take, open in any editor.**

The Decoder is the gateway from CRAW to the rest of your pipeline. It's a fast C++20 reader library plus command-line tools that inspect a take, prove its integrity frame by frame, export CinemaDNG and WAV, and even **mount a take as a virtual CinemaDNG folder**. Your NLE or grading app opens it like ordinary DNGs, without unpacking anything or using gigabytes of scratch space.

- **Trust your footage.** Integrity checks catch damaged or truncated data before it reaches the edit.
- **Every codec.** Reads all CRAW frame codecs, including Dense and the live recorder codecs, with decode paths tuned for real-time use.
- **Drop-in delivery.** CinemaDNG + WAV export that any RAW-aware editor understands.
- **Built on an open spec.** Behaviour follows the public [CRAW specification](https://github.com/matthew777777/CinematicRAWStudio-Spec/blob/main/SPEC.md) and is checked against its shared test vectors.

To create recordings, use the [Encoder](https://github.com/matthew777777/CinematicRAWStudio-Encoder). The format and compatibility rules live in the [Spec](https://github.com/matthew777777/CinematicRAWStudio-Spec/blob/main/SPEC.md).

## Build

Requirements: CMake 3.20 or newer and a C++20 compiler. Ninja is optional.

For the full desktop toolset, check out the repositories side by side:

```
workspace/
  CinematicRAWStudio-Spec/
  CinematicRAWStudio-Encoder/
  CinematicRAWStudio-Decoder/
```

Build and run the tests:

```sh
cmake -S CinematicRAWStudio-Decoder -B build -G Ninja
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The build always provides the `CrawDecoder` library and, when tools are enabled, `craw_dec` and `craw2dng`. The optional `craw_mount` target is built only when the platform's filesystem driver development files are found.

Useful CMake options:

| Option | Default | Purpose |
|---|---:|---|
| `CRAW_SPEC_DIR` | sibling Spec checkout | Location of shared golden test vectors. |
| `CRAW_BUILD_TOOLS` | ON | Build command-line tools. |
| `CRAW_BUILD_MOUNT` | ON | Try to build the virtual filesystem mount. |
| `CRAW_REQUIRE_MOUNT` | OFF | Fail configuration if mount dependencies are missing. |
| `CRAW_BUILD_TESTS` | ON | Build conformance and export tests. |
| `CRAW_BUILD_COMPACT` | auto | Build desktop compaction when the sibling Encoder source is present. |
| `CRAW_FUZZ` | OFF | Build the libFuzzer decoder target (Clang). |

To build without a mount driver, use `-DCRAW_BUILD_MOUNT=OFF`. To require mount support, install the appropriate driver/development package and configure with `-DCRAW_REQUIRE_MOUNT=ON`.

## Inspect and verify a recording

`craw_dec` is the general-purpose inspection tool:

```sh
craw_dec info take.craw
craw_dec verify take.craw
craw_dec frames take.craw
```

- `info` reports container and recording information.
- `verify` checks the file's structure and available checksums.
- `frames` reports or exports frame data; consult `craw_dec --help` for the exact options in your build.

A recording that ended unexpectedly may be recoverable by scanning complete chunks. Recovery does not make missing or corrupt frame data reappear. Keep the original file before attempting repair or conversion.

## Export CinemaDNG and audio

Use `craw2dng` when you need ordinary files rather than a mounted view:

```sh
craw2dng take.craw exports/
```

The output contains a numbered CinemaDNG sequence and a WAV file. Optional arguments select a frame range, omit audio or control worker threads:

```sh
craw2dng take.craw exports/ --frames 0-99 --threads 4
```

The exporter writes the recorded RAW samples and capture calibration into DNG metadata. Bayer footage remains CFA data; the exporter does not apply a creative grade. A recorded noise model (SPEC.md §2.1) becomes the DNG `NoiseProfile`, and recorded hot pixels (§2.2) become an optional `FixBadPixelsList` opcode: the pixel values themselves are unchanged. `Clip::frameRaw` returns both as `RawFrame::noise` and `RawFrame::hotPixels`. Audio is written as integer PCM, preserving 16- and 24-bit integer source precision and converting float audio to 24-bit PCM. The WAV includes Broadcast Wave timecode.

In DaVinci Resolve, import the DNG sequence and WAV separately and place them at the same timeline start. Set the timeline frame rate to the recorded rate before editing. The [Getting started guide](https://github.com/matthew777777/CinematicRAWStudio-Spec/blob/main/GETTING_STARTED.md) walks through the workflow.

## Mount a take for an editor

When the mount target is available, `craw_mount` exposes the recording as a read-only virtual folder:

```sh
mkdir -p ~/CRAW
craw_mount ~/CRAW take.craw
```

The virtual folder contains numbered DNG frames and the take's WAV file. Frames are generated on demand and cached; the mount does not create a full second copy of the recording.

For several takes, pass multiple input files. The `--flat` option places a single take's files at the mount root. The `-f` option keeps the process in the foreground for debugging:

```sh
craw_mount ~/CRAW take-a.craw take-b.craw
craw_mount ~/CRAW take.craw --flat -f
```

Unmount using the operating system's normal unmount command. On Linux, this may be `fusermount -u MOUNTPOINT`; on macOS and Windows, use the platform's unmount operation or the desktop `craw unmount` helper installed by the shared installer.

Mount support depends on the operating system:
- macOS: fuse-t.
- Linux: FUSE 3 (FUSE 2 may be found by some existing builds).
- Windows: WinFsp with its development files.

If the mount driver is unavailable, `craw_dec` and `craw2dng` can still be built and used without it.

## Compact an existing recording

When built with the sibling Encoder checkout, the desktop compactor can rewrite a take using CRAW Dense:

```sh
craw_compact take.craw take-archive.craw
```

The compactor verifies the output and preserves the original RAW samples, frame metadata and ancillary chunks. It keeps an original frame payload when re-encoding would not make it smaller. The source is not overwritten.

Compaction requires a complete indexed input and an output filesystem that supports hard links for atomic publication. It is an offline archive operation, not a phone recording mode. Codec 6 recordings remain lossy; compaction cannot restore samples discarded during capture.

## C++ reader

The public API is in `include/craw/`. A reader can be opened from a file descriptor or a path:

```cpp
craw::Reader reader(fd, "take");
std::string_view jpeg = reader.thumbnail();
craw::RgbImage preview = reader.thumbnailRgb();
```

A take may contain a JPEG preview, a CRAW RGB preview, both or neither. See the public headers for exact overloads and ownership/lifetime rules. The full chunk layout and metadata definitions are in the [format specification](https://github.com/matthew777777/CinematicRAWStudio-Spec/blob/main/SPEC.md).

## Tests and fuzzing

```sh
ctest --test-dir build --output-on-failure
```

The test suite includes shared format vectors, WAV output, preview handling and RAW14 cases. The fuzz target is available with Clang:

```sh
cmake -S . -B build-fuzz -DCRAW_FUZZ=ON -DCMAKE_CXX_COMPILER=clang++
cmake --build build-fuzz --target craw_fuzz_decoder
```

For the macOS FSKit integration, see [tools/fskit/README.md](tools/fskit/README.md). It is a separate platform-specific mount path and requires Apple signing/provisioning setup.

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
