# Reading fonts for Books

Font files (`.sbf`) the setup app puts on a board's microSD card, in `/fonts`,
for the Books app (`firmware/sticky-os/bookfontpack.h` has the format). Made by
`firmware/tools/bookfont/make.sh` from their makers' files; don't edit.

| File | Name on the board | Made from | Licence |
|---|---|---|---|
| `literata.sbf` | Literata | [Literata](https://github.com/googlefonts/literata), © The Literata Project Authors (TypeTogether for Google) | SIL OFL 1.1, `LICENSES/Literata-OFL.txt` |
| `sturdy-serif.sbf` | Sturdy Serif | [Charis SIL](https://software.sil.org/charis/), © SIL International | SIL OFL 1.1, `LICENSES/CharisSIL-OFL.txt` |
| `atkinson-hyperlegible.sbf` | Atkinson Hyperlegible | [Atkinson Hyperlegible](https://github.com/googlefonts/atkinson-hyperlegible), © Braille Institute of America | SIL OFL 1.1, `LICENSES/AtkinsonHyperlegible-OFL.txt` |
| `weighted-sans.sbf` | Weighted Sans | [OpenDyslexic](https://github.com/antijingoist/opendyslexic), © Abbie Gonzalez | SIL OFL 1.1, `LICENSES/OpenDyslexic-OFL.txt` |

Each is a modified version under the OFL: the letters are drawn as black and
white bitmaps at the board's sizes. Charis SIL ("Charis", "SIL") and
OpenDyslexic ("OpenDyslexic") reserve their names, which a modified version may
not use, so those two go by other names here. They are offered under the same
licence; the originals are at the links above.
