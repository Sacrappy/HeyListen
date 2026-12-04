# dav1d

The AV1 decoder of VideoLAN, BSD-2-Clause (COPYING). Not vendored: only its licence text is here, shipped with the release
as FFmpeg's is. The Windows build links dav1d inside the static FFmpeg of the cpm folder (libavcodec's libdav1d wrapper, for the
AV1 movies); engine/scripts/build_ffmpeg_win.py makes that folder from the official release source.

- Release: dav1d 1.5.5 (https://downloads.videolan.org/pub/videolan/dav1d/1.5.5/dav1d-1.5.5.tar.xz)
- sha256: ca96b1d0ba3f01f55de7231d775892b64994ba061aaeeaaa4f662a390b3abf9e (the one VideoLAN publishes beside it)
- Built from its C sources with llvm-mingw, without its assembly (no NASM in the builder), for 8 and 16 bits.
