# miniaudio

`miniaudio.h` is **miniaudio 0.11.26** by David Reid (public domain / MIT-0).
`stb_vorbis.c` is **stb_vorbis 1.25** by Sean Barrett (public domain / MIT).
Both files carry their license texts at the end.

The implementation translation unit is `miniaudio.c`; `clasp_miniaudio.c` is a
small C ABI wrapper used by `std/miniaudio.clsp`. The wrapper hides the large
`ma_engine` / `ma_sound` structs from clasp.

Build the objects yourself, for example:

```powershell
clang -O2 -c third_party\miniaudio\miniaudio.c -o work\miniaudio.obj
clang -O2 -c third_party\miniaudio\clasp_miniaudio.c -o work\miniaudio_wrap.obj
clasp examples\player -o work\player.exe --link '"work\miniaudio.obj" "work\miniaudio_wrap.obj"'
```

Then run `work\player.exe <audio-file> [volume 0..100] [loop 0|1]`.

The wrapper exposes `clasp_ma_play(path, options)` and calls the real
`ma_version_string()` / `ma_result_description()` symbols from miniaudio.
