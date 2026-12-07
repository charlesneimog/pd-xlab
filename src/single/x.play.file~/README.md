# `x.play.file~`

`x.play.file~` is a Pure Data external for loading and playing audio files with automatic resampling.

## Features

- WAV, AIFF, FLAC, Ogg Vorbis, and MP3 playback
- Automatic sample-rate conversion
- Multichannel playback and a bang when the clip ends

## Building

```sh
cmake . -B build
cmake --build build
```

Native builds use libsndfile for decoding and SoXR for resampling when CMake
finds them through pkg-config. Bundled decoders and libsamplerate provide a
fallback.

## Dependencies

* [minimp3](https://github.com/lieff/minimp3)
* [AudioFile](https://github.com/adamstark/AudioFile)
* [libsamplerate](https://github.com/libsndfile/libsamplerate)

## Audio Example

* Example sound: [Piano loop: Sloka 3 - 90bpm 3/4](https://freesound.org/people/trader_one/sounds/683575/) by _trader_one_.
