# Sound decoders

The desktop decodes sound with these single-file libraries, kept as their
authors publish them. `desktop/audio_mp3.c`, `desktop/audio_ogg.c` and
`desktop/audio_flac.c` include them; Opus comes from TikuOS's `third_party/opus`.

| File | Source | Revision | License |
|------|--------|----------|---------|
| `minimp3.h` | [lieff/minimp3](https://github.com/lieff/minimp3) | `a86cb039a949337a271c7a342a73b3392628a882` | CC0 1.0 |
| `stb_vorbis.c` | [nothings/stb](https://github.com/nothings/stb) | `033efa1bcb750136ac98e997d53833b758e0089b` | MIT or public domain |
| `dr_flac.h` | [mackron/dr_libs](https://github.com/mackron/dr_libs) | `09e1d68709127b32e74c0029e04198df6ee0b4b2` | Public domain or MIT No Attribution |

`sha256sum -c SHA256SUMS` in this directory compares the files with those
revisions. The license texts stand at the end of `stb_vorbis.c` and
`dr_flac.h` and at the start of `minimp3.h`.
