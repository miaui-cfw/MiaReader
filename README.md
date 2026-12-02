# NekoReader

Is a new project created from scratch for [MiaUI OS](https://github.com/miaui-cfw/MiaUI-GPU-RG35XX).

<img width="320" alt="captura" src="https://github.com/user-attachments/assets/83c1158b-2abd-40a1-ba40-b7aeda296e7d" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/cbdd68b6-c66d-4456-87ec-cf110be5698d" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/d095a32a-197a-41f7-ab7a-d1574e85b128" />

NekoReader is a small e-book reader for MiaUI on the RG35XX. With MinUI-style menus, a distraction-free page, and low CPU use while reading. Inspired by [eReaderDS](https://github.com/casualducko/eReaderDS).

## Formats: 

### `.epub`, `.txt`, `.md`, `.fb2`, `.html` / `.htm` / `.xhtml`

<img width="320" alt="captura" src="https://github.com/user-attachments/assets/3eb6c7bb-6f6d-4fa8-b712-3c266874ac7e" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/a3c068db-f47d-49e1-834c-73aff57906ab" /> 

### `.cyoa` gamebooks (with pictures)

<img width="320" alt="captura" src="https://github.com/user-attachments/assets/39bbb66b-0e57-463c-ab7a-a54c5e830138" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/fc4b7259-3927-48fe-a68c-1910916fbbe0" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/3086c267-bced-4901-b201-ef42c6814c96" />

A gamebook ("choose your own adventure") is a story where you decide what happens. Each page ends with a few choices, and each choice leads to a different page: open the door or run away, trust the stranger or not. Along the way you can pick up items that open new paths, find maps and notes that unlock as the story goes on, and reach one of several endings, some deadly and
some victorious, each with its own screen, picture and sound. Your score and the victories you have found are kept, so you can play again and try another path.

**You can write your own, right in the browser.**
[eVenture Studio](https://miaui-cfw.github.io/eVenture/studio/) needs no installation: write a page, add its choices, and play it at once exactly as NekoReader shows it, then save the `.cyoa` and copy it to the console. The [eVenture project](https://github.com/miaui-cfw/eVenture) has the tutorial, the example books, the format and the tools to convert printed gamebooks.


### `.cbz` comics (JPEG, PNG, WebP, GIF, BMP pages).

<img width="320" alt="captura" src="https://github.com/user-attachments/assets/bb9c31f4-1a9d-4cc6-9db4-4a10f8d4eddd" /> <img width="320" alt="captura" src="https://github.com/user-attachments/assets/82cead1d-4579-467a-9855-d195d685417b" />



## Launching (for the pak's launch.sh)

What the program needs:

| | |
|---|---|
| Working directory | any (it finds `fonts/` and `themes/` next to the executable) |
| Books | read from `/userdata/Media/Books` (sub-folders work). |
| Where | `/userdata/Media/Apps/NekoReader.pak`: MinUI's main list shows it under **Media**, in Kids Mode too |
| Libraries | system `libSDL2`, `libSDL2_ttf`, `libSDL2_image`, `libturbojpeg`, `libz`, and `libwebp.so.7` loaded at run time for WebP pages (all in the firmware) |

### What it writes, and when

It writes `nekoreader.cfg`, in the pak folder: the settings and the reading positions of the last 64 books (for a comic, its page). Each gamebook keeps its adventure in its own file instead, `/userdata/Saves/CYOA/<book>.sav`.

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
- A `.cyoa` is plain JSON, or a ZIP package with `book.json` plus the pictures its nodes name (`images/12.jpg`). A plain-JSON book finds its pictures relative to its own folder. More information about the format and books at the [eVenture project](https://github.com/miaui-cfw/eVenture).

- Gamebook progress lives in `Saves/CYOA/<book>.sav`: the place, unlocked special pages, the run's decisions and path, the best score, the victories found and the marks. Sound can be switched off in Options (Sound); the audio device is only open while a gamebook is.
- The save ends with a `check=` line, a signature of everything before it. A save edited by hand (or without the line) is ignored, as if the book had never been played.

**NekoBit** (MinUI's companion) hears about a gamebook's milestones, as it does about RetroAchievements:
- NekoReader reports facts to NekoBit's journal in `/tmp` (`nekobit_events.h`, in MinUI's `src/common`):
  - every victory reached;
  - the first death since the book was opened;
  - a special page or an item the book has never given before.
- It never computes XP or writes to the SD card for it. MinUI pays each milestone once, by its own ledger, when it starts again. Copying or renaming a book, editing its title or text, or deleting its save, earns nothing twice. A book is known by its structure (`book_fingerprint()`): the 4 story pages whose names hash lowest, with their events and where their choices lead.
- An ending pays more for the decisions taken after reading their page, and nothing with fewer than 2 (it can still pay when reached again, reading). A page counts as read when it stayed on screen 0.12 s per word (at least 2 s, at most 25 s). A decision taken faster is skimmed.
- Every report carries the book's size (`book_size()`: story pages and words). A book under 32 pages or 2,000 words is a draft and earns nothing; endings and the book's mastery earn in proportion up to 80 pages and 8,000 words (MinUI's rules, `NB_readerShare()`).
- Nothing extra shows on screen: the event screen's trophy pill is the feedback, and NekoBit's banner in MinUI shows what it was worth.
- The save's `read`, `seen` and `found` lines are this bookkeeping: decisions read in this run, special pages and items ever told to NekoBit.
- On exit, only when something changed, NekoReader writes `Profile/shared/NekoBit/nekoreader.txt`: each gamebook in the library with its size, victories and how many its save has reached. NekoBit uses it to offer "find a new ending in …" missions only for books that still have endings to find. A book already listed isn't opened again unless it changed.
- Desktop and test builds report to `/tmp/nekoreader-nekobit`, never the console's NekoBit.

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
