# Stand-in faces

TikuPDF draws the text of a document that embeds no fonts with these faces.
They are cut from the Liberation fonts: the Latin, Greek and Cyrillic letters
and the signs the PDF encodings name, without hinting or kerning.

| File | Cut from |
|------|----------|
| `sans.ttf`, `sans-bold.ttf` | Liberation Sans |
| `serif.ttf`, `serif-bold.ttf` | Liberation Serif |
| `fixed.ttf`, `fixed-bold.ttf` | Liberation Mono |

The faces are under the SIL Open Font License 1.1 in [LICENSE](LICENSE), which
reserves the original names; these call themselves Surface Sans, Surface Serif
and Surface Fixed. [provenance.json](provenance.json) records the hash of each
input and output.

`python3 tools/pdf_faces.py` makes the files from the TrueType files in
`/usr/share/fonts/truetype/liberation`, or the folder `--source` names. Add
`--check` to compare the checked-in faces instead of writing them. The desktop
build turns them into a C header and needs neither the originals nor a font
library.
