# Yet Another Simple Vocabulary Trainer

Yet Another Simple Vocabulary Trainer: a GTK 4 graphical vocabulary trainer written in C. It is a port of [yasvt-python](https://github.com/) with the same scoring and test ideas.

While lead by Jos Dornschneider-Elkink, the code is written by AI.

## Features

- Load one or more vocabulary files (comma, semicolon or tab separated), or whole folders of them, and practise them.
- Four test modes, each switchable on or off in the panel on the right (only **Translate** is ticked at start; all modes that are ticked are mixed randomly, see [Reading and listening](#reading-and-listening)):
  - **Translate**: see the word, type the translation.
  - **Type the word**: see the word you have to type, and type it out.
  - **Hear and translate**: hear the shown word, type the translation.
  - **Hear and type**: hear the word you have to type, and type it out.
- Above the word, flags show the direction (shown language → typed language) and a coloured badge shows the test mode: green for **Translate**, blue for **Type the word**, orange for **Hear and translate**, red for **Hear and type**. The flag of the language to type is also shown next to the answer field. A language without a flag in `data/flags/` gets its first two letters instead.
- Language filter in the panel on the left: choose which shown languages to practise, several at once (by default all), and the one language to type. The typed language you choose is remembered; at first, or when no word has it, the language most words are typed in is used. **Reverse** makes the typed language the only shown one, and the shown language with the most of those words the typed one. **Bump** switches the filter to the bumped word's languages when needed.
- Progress is remembered between sessions (see [Progress and word order](#progress-and-word-order)). Without opening a file, the program continues with every word you have loaded before.
- Spoken words (English, Russian, Chinese, Cantonese, Italian, Arabic, Dutch, Latin, Indonesian, French, German, Spanish, Portuguese, Japanese, Korean, Turkish, Polish, Hindi, Greek, Swedish) via Google TTS, cached locally. The word is read out after every answer, except for your native languages (default English and Dutch), which you can change under **Settings**.
- Pinyin shown automatically for Chinese words.
- Chinese is stored as simplified characters, so files may freely mix simplified and traditional. Use the **Chinese characters** switch on the right to display simplified or traditional (remembered between sessions). Typed answers are accepted in either script.
- Arabic answers are accepted with or without vowel marks (harakat, shadda, sukun), whether or not the word in the file has them. The word is still shown with the marks the file gives it.
- Buttons: **Speak** (play the current word), **Reverse**, **Shuffle**, **Print list** (with scores), **Clear score** (current word), **Skip previous** (leave out the word you just answered for the rest of this run; it stays in your files and progress).

## Requirements

- A C compiler, `make`, `pkg-config`
- GTK 4.22 or newer, with development files
- `curl` and `mpv` (only for audio)

## Build and install

```bash
make                           # build into build/yasvt-gui
make run                       # build and run
sudo make install              # install to /usr/local, with a desktop entry
make install PREFIX=$HOME/.local   # per-user install, no sudo
make uninstall                 # remove (use the same PREFIX)
```

## Usage

```bash
yasvt-gui [--start N] [--number N] [--reverse PCT] [--other PCT] [--new PCT] [FILE|FOLDER...]
```

- `--start N`, `-s N`: first word to use from each file, counted from 1 (default 1)
- `--number N`, `-n N`: number of words to use from each file (default: all)
- `--reverse PCT`, `-R PCT`: share of words practised only in the other direction in the initial order (default 25)
- `--other PCT`, `-O PCT`: share of words practised only with another language in the initial order (default 20)
- `--new PCT`, `-N PCT`: share of never-seen words in the initial order (default 25)

The three shares are percentages that together may not exceed 100; words practised in their own direction take the rest (30% by default). The sliders on the main page start at these values and can change the mix for **Shuffle** and subsequent initial orders. See [Progress and word order](#progress-and-word-order).

A folder stands for all vocabulary files (`.csv`, `.tsv`, `.txt`, `.lst`) in it and its subfolders, so a folder can serve as a set of lists to practise together; hidden files and folders are skipped. Files can also be opened with the **Open…** and **Open folder…** buttons. Opening files replaces the current word list. A file that cannot be loaded is skipped, adds no words, and is named in the message. Started without files, the program continues with all words from the files you have opened before.

## Vocabulary files

CSV with a header row naming the two languages, then one word per row. The delimiter, `,`, `;` or tab, is detected per file. By default the **first** column is the language you type and the **second** is the one you are shown; **Reverse** swaps them. An optional third column holds a note shown after each answer. Blank lines and lines starting with `//` or `#` are ignored.

```csv
Russian,English
возможно,maybe
вероятно,probably
```

In this example you are shown "maybe" and type "возможно". Answers must match exactly (apart from surrounding spaces). Language names (case-insensitive) decide whether audio and pinyin are available. See [examples/](examples/).

If the first row does not name two known languages (for example a file without a header), the program asks which languages the two columns hold, and whether the first row is a header or already a word. It guesses from the script where it can (Chinese, Russian, Arabic, ...). The answer is remembered for that file.

In tab-separated files, empty fields (from double tabs) are skipped and quotes are ordinary text. Rows of the form word, romanisation, meaning, as exported by Pleco (`愛	ai4{oi3}	love`) or with jyutping, are read as word, meaning, and the romanisation as the note.

## Progress and word order

Every word you open is recorded in `~/.local/share/yasvt-gui/progress.txt`, together with your last 8 results for it, when you last answered it, and how many days it takes to become due again. The record is separate for each direction (for example Russian→English and English→Russian); pressing **Reverse** records the loaded words in the other direction too, so that both directions are available when you start without a file. It is saved every 30 seconds and when you close the program.

This record decides the **initial order** after opening a file, starting without a file, or pressing **Reverse** or changing the language filter, and the order when pressing **Shuffle**:

- The words are split into four groups, in order of priority:
  1. **Practised**: answered before in this direction.
  2. **Reverse**: only answered in the opposite direction (Esperanto→English *domo / house* after English→Esperanto *house / domo*).
  3. **Other language**: only the same word with another language was answered (Russian→Esperanto *дом / domo* after English→Esperanto *house / domo*).
  4. **New**: none of its words was ever answered, in any direction or language pair.
- The groups are mixed at rates set by the three sliders: by default 30% practised, 25% reverse, 20% other language and 25% new (`--reverse`, `--other`, `--new`). The sliders cannot add up to more than 100%; lower one to make room for another. Practised takes the remainder. Moving a slider does not reorder the current queue until **Shuffle** or another initial ordering action. When a group runs out, the next group in priority order fills in.
- Within the practised group, words come first when they are poorly known or due again; well-known words that were seen recently go to the back. The interval before a word is due is judged per period of 8 hours (from the first answer in it), on all answers in that period together, counting one extra correct answer so that a single typo does no harm. With at least 75% correct, the interval grows (at most once in 16 hours, up to a year) by a per-word ease factor that starts at 2; between 50% and 75%, it stays the same and the ease drops a little; below 50%, the interval is reset to a day and the ease drops more, so difficult words are reviewed more often. After the first period in which a word is answered, it is always due again the next day. In the reverse and other-language groups, words come sooner the worse you know the related word. New words come in random order. Some randomness keeps the order from being predictable.

After that, the order during the session follows the in-session score: a word you answer comes back later when it is well known and sooner when it is not. The in-session score is your last 8 results for the word, but it starts from your 5 most recent saved results, with the 3 before them counted as wrong: a word you got right the last 5 times goes to the back of the queue after 3 correct answers, while a new word needs 8. **Reverse** starts the scores again from the saved results in the other direction.

The **Repeat spacing (words)** slider controls how far answered words move back during the session. Its default is 40; lower it for more frequent repetition or raise it for less. The new value applies to the next answer without rearranging the current queue. Perfect-score words are placed randomly at or beyond this distance, or at the end if the queue is shorter. The setting lasts until the program closes and does not change the initial-order mix.

The progress file is plain text, one word per line. Deleting it resets all progress.

[docs/spacing.md](docs/spacing.md) explains both levels of spacing, within and between sessions, in more detail and how they work together.

### Reading and listening

Besides the overall record, each word keeps your last 8 results separately for **reading** (the word is shown: **Translate**, **Type the word**) and **listening** (the word is heard: **Hear and translate**, **Hear and type**). When a word comes up, the mode is chosen at random among the ticked ones, but the skill you know worse for that word comes up more often, and a skill you have never practised for it the most. Two equally known skills come up equally often.

### Notes

The progress file also keeps the note of each word, but this note follows your practice rather than any one file:

- **While you practise a list, you see that list's note.** The note shown after an answer comes from the word as it was loaded, not from the progress file.
- **The stored note is the note from where you last practised the word.** When a word is first loaded, its note is stored. Opening another file with the same word pair does not change it, but each time you answer the word, the stored note is replaced by the note in the list you are practising. If that list has no note for the word, the stored note is removed.
- **The stored note only appears in Edit progress, and when you practise without opening a file** (the words then come from the progress file). Editing a note in Edit progress also changes it for the loaded word in the running session, but not in the file it came from.

### Statistics and editing

- At the bottom right, a large percentage shows the average progress of the selected words (after the language filter). Each word contributes 20% per correct result in its in-session score, up to 100% at five correct results; this accounts for the three initially cleared bits. The bar chart shows how the words spread over the full in-session score, from 0/8 to 8/8 correct of their last 8 answers (counting the seed from your saved results, see [Progress and word order](#progress-and-word-order)). Words at 8/8 have gone to the back of the queue, so you can watch the bars move up as you practise.
- **Statistics** shows, for the words loaded now that pass the language filter and for everything in your progress, per language pair and in total, how many words are new, learning (review interval under 8 days) or known (8 days or more), how many are due for review, how many you answered today, and your accuracy over the last 8 answers, overall and separately for reading and listening.
- **Edit progress** opens a list of everything in the progress file that you can search. Change a word, its translation or its note and press Enter to save, **Bump** a word to make it the current word right away (adding it to the session if it is not loaded and passes the language filter), **Reset** a word so that it counts as new again, or **Delete** it from your progress. Changes also apply to the words in the running session.

## Audio

Clips are downloaded from Google Translate TTS with `curl` and played with `mpv`. They are cached in `~/.cache/yasvt-gui/`, so each word is only downloaded once. Audio needs an internet connection the first time a word is played. After a correct answer the word you typed is read out; after a wrong answer a short low beep plays first, then both words are read out, one after the other. Languages marked as native under **Settings** are not read out automatically, and the hear modes are not used for them. The **Speak** button always plays the current word.

## Files

| Path | Contents |
|---|---|
| `~/.local/share/yasvt-gui/progress.txt` | learning progress and the words you have loaded |
| `~/.config/yasvt-gui/settings.ini` | native languages, the typed language, and the languages you chose for files without a header |
| `~/.cache/yasvt-gui/` | downloaded audio clips (safe to delete) |

## Development

`src/pinyin_table.c` is generated by `tools/gen_pinyin.py`, which needs the `pypinyin` Python package:

```bash
python3 tools/gen_pinyin.py > src/pinyin_table.c
```

`src/hanzi_table.c` (traditional ↔ simplified, character by character) is generated by `tools/gen_hanzi.py`, which needs the `opencc` Python package:

```bash
python3 tools/gen_hanzi.py > src/hanzi_table.c
```

The conversion works per character, so a few simplified characters that stand for several traditional ones are shown with the most common one (for example 发 as 發, even in 头发, which is 頭髮 in traditional).

## License

GNU General Public License v3.0, see [LICENSE](LICENSE).
