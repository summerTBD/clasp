# player

A small command-line music player used as a real third-party C ABI exercise.
It links `third_party/miniaudio` (miniaudio 0.11.26) and passes a struct by
value through the C ABI.

Build the miniaudio objects and player:

```powershell
pwsh examples\player\build.ps1
```

Run:

```powershell
work\player.exe <audio-file> [volume 0-100] [loop 0|1]
```

miniaudio decodes WAV, FLAC, MP3 and Ogg Vorbis by itself; FFmpeg is not needed
for this player.
