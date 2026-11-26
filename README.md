# MiaReader

Is a new project created from scratch for [MiaUI OS](https://github.com/miaui-cfw/MiaUI-GPU-RG35XX).

<img width="320" alt="captura" src="https://github.com/user-attachments/assets/841e4999-0813-4000-9db6-0677f085bed4" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/cbdd68b6-c66d-4456-87ec-cf110be5698d" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/d095a32a-197a-41f7-ab7a-d1574e85b128" />

MiaReader is a small e-book reader for MiaUI on the RG35XX. With MinUI-style menus, a distraction-free page, and low CPU use while reading. Inspired by [eReaderDS](https://github.com/casualducko/eReaderDS).

## Formats: 

### `.epub`, `.txt`, `.md`, `.fb2`, `.html` / `.htm` / `.xhtml`

<img width="320" alt="captura" src="https://github.com/user-attachments/assets/3eb6c7bb-6f6d-4fa8-b712-3c266874ac7e" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/a3c068db-f47d-49e1-834c-73aff57906ab" /> 

### `.cyoa` gamebooks (with pictures)

<img width="320" alt="captura" src="https://github.com/user-attachments/assets/39bbb66b-0e57-463c-ab7a-a54c5e830138" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/fc4b7259-3927-48fe-a68c-1910916fbbe0" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/3086c267-bced-4901-b201-ef42c6814c96" />


### `.cbz` comics (JPEG, PNG, WebP, GIF, BMP pages).

<img width="320" alt="captura" src="https://github.com/user-attachments/assets/bb9c31f4-1a9d-4cc6-9db4-4a10f8d4eddd" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/82cead1d-4579-467a-9855-d195d685417b" />



## Launching (for the pak's launch.sh)

What the program needs:

| | |
|---|---|
| Working directory | any (it finds `fonts/` and `themes/` next to the executable) |
| Books | read from `/userdata/Media/Books` (sub-folders work). |
| Libraries | system `libSDL2`, `libSDL2_ttf`, `libSDL2_image`, `libturbojpeg`, `libz`, and `libwebp.so.7` loaded at run time for WebP pages (all in the firmware) |

### What it writes, and when

It writes `miareader.cfg`, in the pak folder: the settings and the reading positions of the last 64 books (for a comic, its page). Each gamebook keeps its adventure in its own file instead, `/userdata/Saves/CYOA/<book>.sav`.

Page turns never write to the SD card. EPUB/ZIP chapters are inflated in RAM:
there are no temporary files.

### Power key

Hold POWER for 1 s, as in minarch to powering off and runs `shutdown`.

## Interface

**Main menu**
- Complete Library (every supported file), eBooks (.epub .txt .md .fb2 .html), Comics (.cbz), eVenture (.cyoa gamebooks), Options, Quit.
- Each library list shows only folders that contain something of its kind (searched up to 3 levels deep).

**Library**
- D-pad up/down: move. Left/right or L1/R1: jump 6 rows.
- A: open the book or folder.
- B: go up a folder, or back to the main menu.
- Each row shows how far you've read ("37%"); a gamebook, the victory endings found out of its total and its full score ("1/6 · 140" and a trophy). Scores always show with a trophy (MinUI's achievements trophy, drawn as vectors).

**Reading a book** (only the text on screen: no clock, battery or progress)
- A / D-pad right: next page. At the end of a chapter it moves to the next one; covers with no text are skipped.
- B / D-pad left: previous page.
- D-pad up/down: scroll one line.
- L1 / R1: half a page back / forward, or the previous / next chapter (option).
- SELECT, held: the page number ("114 / 320") slides up in a small pill at the bottom. It slides away when you let go.
- START: contents.
- MENU: pause menu.

**Reading a comic** (`.cbz`)
- A / B: next / previous page.
- D-pad left/right: turn the page; with "Right to Left" (manga) they swap. On a page wider than the screen (1.5x Zoom) they first pan that way while held, and turn the page only from the edge.
- D-pad up/down, held: smooth vertical pan when the page is taller than the screen (Fit Width, 1.5x Zoom). The pan eases in and glides to a stop; its speed is the "Scroll Speed" option.
- L1 / R1: cycle the fit mode (Fit Screen, Fit Width, 1.5x Zoom) for this reading only. The setting doesn't change, and every comic opens with the Fit Mode chosen in Options.
- SELECT, held: the page pill ("14 / 120").
- START: page selector.
- MENU: pause menu.

**Pause menu**
- The book title is at the top left and its format ("EPUB", "CBZ") at the top right.
- Rows: Continue, Contents (books), Go to Page, Options, Back to Library.
- A selects; B or MENU closes it.


**Options**
- Books: Text Size (Small / Medium / Large), Line Spacing (Compact / Normal / Relaxed), Theme, Font, L1/R1 (Half page / Chapter).
- Gamebooks: Pictures Paper (Soft / Medium / Normal), remembered per theme; L1/R1 is not shown.
- Comics: Fit Mode, Reading Direction (Left to Right / Right to Left), Scroll Speed (Slow / Normal / Fast).
- Both: Brightness (0-10, MinUI's setting).
- The main menu shows all of them.


**Gamebooks** (`.cyoa`):
- A `.cyoa` is plain JSON, or a ZIP package with `book.json` plus the pictures its nodes name (`images/12.jpg`). A plain-JSON book finds its pictures relative to its own folder. More information about the format and books at eVenture Project.

- Gamebook progress lives in `Saves/CYOA/<book>.sav`: the place, unlocked special pages, the run's decisions and path, the best score, the victories found and the marks. Sound can be switched off in Options (Sound); the audio device is only open while a gamebook is.

The menus are in English or Spanish, following MinUI's `Profile/language.conf`.

## Themes and fonts

**Themes** are JSON files in `themes/`. Every file shows up in the menu, sorted by name:

```json
{ "name": "Nord", "background": "#2E3440", "text": "#D8DEE9", "accent": "#7B88A1" }
```

- `accent` colours the scene-break rules and list bullets.
- `pictures_paper` (`soft` 40 %, `medium` 50 %, `normal` = text colour, the default): how light a converted gamebook picture's paper is on a dark theme. Options > Pictures Paper changes it for the theme in use.
- Included: **Nord** (the default) and **Sepia**, both with eReaderDS's colours, and **Charcoal** (`#222222` / `#D8D4CC` / `#888888`, Pictures Paper Soft).

**Fonts** are `.ttf` / `.otf` files in `fonts/`.
- Faces are grouped by file name: `Family-Regular`, `-Italic`, `-Bold`, `-BoldItalic` (also `-It` and `-BoldIt`). `CamelCase` names become words ("CrimsonPro" → "Crimson Pro").
- A family with only one file still works: italic and bold are synthesised.
- Included (SIL OFL, licences next to the fonts): **Crimson Pro** (the default, as in eReaderDS), **Literata**, **Atkinson Hyperlegible Next**.


## Limits

- FB2 pictures (embedded base64) are not shown.
- No hyphenation: justified lines with long words can have wide gaps.
- FB2 in Windows-1251 (Cyrillic) is read as Windows-1252.
- `.cbr` (RAR) comics are not supported: only `.cbz`.
- Comic pages aren't decoded ahead, so each page turn waits for its decode.
