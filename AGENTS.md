# AGENTS.md

GTK 4 vocabulary trainer in C, ported from yasvt-python. See [README.md](README.md) for behaviour.

## Build and test

- `make` builds `build/yasvt-gui`. The code must compile without warnings (`-Wall -Wextra`).
- No test suite. To test the GUI offscreen, run `gtk4-broadwayd :5`, then a small harness that `#include`s `src/gui.c` with `GDK_BACKEND=broadway BROADWAY_DISPLAY=:5`.
- The app is single-instance (`org.yasvt.gui`): if the user's yasvt-gui is running, a harness silently hands its files to it over D-Bus, which loads them there and registers them in the user's real progress. A harness must include `<gtk/gtk.h>` and then `#define gtk_application_new(id, flags) gtk_application_new(id, (flags) | G_APPLICATION_NON_UNIQUE)` before including `src/gui.c`.
- Point `XDG_DATA_HOME`, `XDG_CONFIG_HOME` and `XDG_CACHE_HOME` at temporary directories so the user's real progress, settings and audio cache are never touched.

## Do not change the in-session sequencing

The order of words during a session works exactly as the user wants. Do not modify it, or anything it depends on, without being explicitly asked:

- `wordlist_reinsert_current()` in `src/wordlist.c` (re-insert window, score-based position, `REINSERT_WINDOW`).
- `word_average_score()`, `word_update_score()` and the 8-bit `Word.history`, which feed it.
- The rule that the head of the queue is the current word, and that each answer re-inserts it.

Keep the two kinds of history separate:

- **In-session score** (`Word.history`): drives the queue. In `apply_filter()`, each word not yet answered this session (`!tested`) is seeded with its saved history with the three oldest bits cleared (`SEED_MASK`), so a well-known word goes to the tail after three correct answers and a new word starts at 0. Answers in the session update it only through `word_update_score()`; a wrong answer does not clear the seed.
- **Persistent progress** (`src/progress.c`, `progress.txt`): only used for the *initial* order and that seed, after opening a file, starting without a file, **Reverse**, or a filter change. It must never influence the order once the session is running.
- That initial order (`progress_shuffle`) mixes four groups at fixed rates (`--reverse`, `--other`, `--new`; practised takes the rest): practised in this direction, practised only in the reverse direction, sharing a text with an answered entry in another pair (`practised_texts`), and new.
- Editor **Bump** only moves the word to the head of the queue (loading it if needed). It must not mark the entry or affect the initial order: answering it records progress like any answer, which is enough.
- Progress entries also keep a history per skill (reading or listening, `ProgressSkill`), recorded with each answer. It only biases which test mode `pick_mode()` chooses, never the order.
- **Shuffle** is a plain random shuffle (`wordlist_shuffle`). It must not use progress.

## Data model

- `app->all` owns every loaded `Word`. `app->list` is the queue: the words passing the language filter, **not owned** (its array has no free function). To delete a word, steal it from the queue and remove it from `app->all`.
- Languages are lowercase names from the CSV header, or chosen in a dialog when the header does not name two known languages (`wordlist_is_known_language`: the speech languages plus `extra_languages`); the choice is stored per file path in settings.ini. Loading files is therefore asynchronous (`LoadJob` in gui.c). The first CSV column is the language the user types (`target`), the second is the one shown (`source`).
- Chinese (language exactly `chinese`) is stored as simplified. Typed answers are converted to simplified before comparing; traditional is only a display option (`word_set_traditional`).
- Answers are checked by `word_answer_matches()`. For Arabic it ignores vowel marks and tatweel on both sides; the stored and displayed word keeps them.
- Progress entries are keyed by an MD5 of both languages and both words, per direction. A word with `last_seen == 0` is registered but still counts as new.
- Progress is only written by `progress_flush()` (30 s timer, closing the app) and by the editor and registration; `progress_record()` just marks it dirty. Per-word `ease` only affects the persistent interval, never the in-session score.
- The language filter is a set of excluded shown languages (`excluded_source`) and exactly one typed language (`typed_language`, interned, compared by pointer; chosen by `choose_typed_language()` and remembered in settings.ini).
- `show_score()` also updates the bottom-right count and in-session score chart (`draw_score_chart`); call it whenever the queue or its scores change.
- The statistics and progress editor windows live in `src/progress_ui.c`; the editor reports edits and deletions through hooks so that `app->all` and the queue stay in sync.

## Conventions

- Audio plays through `curl` and `mpv`, with clips cached in `~/.cache/yasvt-gui/`. Native languages (settings) get no automatic audio.
- Flags are `data/flags/<language>.svg`, compiled into the program as resources (`build/resources.o`, generated by the Makefile) and drawn with `GtkSvg`. A test harness must link `build/resources.o` too.
- `src/pinyin_table.c` and `src/hanzi_table.c` are generated by the scripts in `tools/`. Do not edit them by hand.
- Keep changes small and in the existing style. Update README.md when behaviour visible to users changes.
