# How words are spaced

yasvt-gui schedules words at two levels:

- **Within a session**, a queue decides which word comes next. It works on a short in-session score.
- **Between sessions**, a saved record per word decides how due the word is. It only affects the starting order and the starting in-session score.

```
progress.txt (H, I, e)  ──seed h + starting order──▶  queue (h)
        ▲                                               │
        └──────── every answer is recorded ─────────────┘
```

Each answer updates both levels. But once a word is in the queue, the saved record never moves it again.

## Within a session: the queue

Each word has an 8-bit history $h$ of its last 8 answers. The newest answer is the lowest bit, 1 means correct:

$$h \leftarrow (2h + c) \bmod 256, \qquad s = \frac{\text{number of 1-bits in } h}{8}$$

The head of the queue is the current word. After an answer, it is put back at position

$$
i = \begin{cases}
\lfloor s \cdot \min(w, n) \rfloor & \text{if } s < 1 \text{ or } n \le w\\
\text{random in } [w, n] & \text{if } s = 1 \text{ and } n > w
\end{cases}
$$

where $n$ is the number of other words and $w$ is the **Repeat spacing (words)** slider (8–80, default 40). At the default, with at least 40 other words, a word with score $k/8$ comes back after $5k$ other words, and a word at 8/8 goes somewhere into the back of the queue. Changing the slider affects the next answer, not the existing queue. (`wordlist_reinsert_current()` in `src/wordlist.c`.)

A 0 only stops counting once it has been shifted out, 8 answers later. So the score follows the recent answers rather than the overall ratio.

### The seed

When a word enters the queue, $h$ does not start at 0. It starts from the saved history $H$ (see below), with the three oldest bits cleared:

$$h_0 = H \mathbin{\&} 00011111$$

Words already answered in this session keep their $h$ when the filter changes. **Reverse** seeds again from the other direction's history. (`SEED_MASK` in `apply_filter()`, `src/gui.c`.)

| saved history $H$ | at the default spacing, the word comes back after … for each correct answer |
|---|---|
| 11111111, well known | 30, 35, then the back of the queue (3 answers) |
| 11101111, slip 4 answers ago | 25, 30, 35, then the back (4 answers) |
| 11111110, wrong last time | 25, 30, 35, 35, 35, 35, 35, then the back (8 answers) |
| 00000000, new | 5, 10, 15, …, 35, then the back (8 answers) |

In general, a word reaches the back after $\max(3,\ 8-p)$ correct answers, where $p$ is the position of the most recent 0 within its 5 newest saved answers (0 = the newest, no 0 counts as 3 answers). A word that's known well is cleared quickly, and a word that went wrong recently gets the full treatment.

A wrong answer during the session doesn't clear the seed. It's shifted in like any answer, and the bit that falls out is usually one of the cleared ones. So a typo on a well-known word hardly hurts: $00111111$ (6/8) becomes $01111110$, still 6/8. The 0 does stay in $h$ for the next 8 answers, so the word can't reach 8/8 until then.

The bar chart at the bottom right shows how the selected words are spread over $s = 0/8 \dots 8/8$.

## Between sessions: the saved record

`progress.txt` keeps one entry per word and direction (`src/progress.c`):

| | meaning |
|---|---|
| $H$ | last 8 results, like $h$ but kept across sessions |
| $I$ | interval: the number of days before the word is due again |
| $e$ | ease: how fast $I$ grows (starts at 2, between 1.3 and 3) |
| `last_seen` | time of the last answer |

### Updating the interval

$H$ is updated with every answer. $I$ and $e$ are judged per **period**: 8 hours from the first answer of that word in it. They're recomputed after each answer from their values at the start of the period, $I_0$ and $e_0$. With $n$ answers in the period, $k$ of them correct:

$$a = \frac{k+1}{n+1}$$

The $+1$ counts one extra correct answer, so a single typo is not a failure.

| period result | $I$ | $e$ |
|---|---|---|
| first period ever for this word | 1 | unchanged |
| $a \ge 0.75$ | $I_0 \cdot e_0$ (at most 365) if $I$ last changed ≥ 16 h ago, else $I_0$ | $+0.05$ if $I$ grew |
| $0.5 \le a < 0.75$ | $I_0$ | $-0.05$ |
| $a < 0.5$ | 1 | $-0.2$ |

Examples: a single wrong answer alone gives $a = ½$, so the interval is kept. Wrong and then right twice gives ¾, so it grows. Two wrong answers in a row give ⅓, so it resets.

The 16-hour rule lets the interval grow about once a day, whether you practise once or three times a day, and whatever the exact time. Practising every day, a word that's always right goes $1 \to 2 \to 4.1 \to 8.6 \to 18.5 \to 41 \to 92$ days. It counts as *known* (in Statistics) from 8 days on.

### The starting order

After opening a file, starting without one, **Reverse**, changing the filter, or pressing **Shuffle**, `progress_shuffle()` builds the queue from four groups:

1. **Practised**: answered in this direction.
2. **Reverse**: only answered in the opposite direction.
3. **Other**: only shares a word with an entry answered in another language pair.
4. **New**: none of the above.

They are mixed at rates controlled by the main-page sliders: by default 25% reverse, 20% other and 25% new (`--reverse`, `--other`, `--new`), with practised taking the rest. Within the practised group, each word gets the weight

$$w = \max\!\Big(0.1,\ \tfrac12\big[(1 - \bar H) + \min(1, \tfrac{\text{days since last\_seen}}{I})\big]\Big)$$

where $\bar H$ is the share of 1-bits in $H$. Poorly known and overdue words have high weights and tend to come first. Reverse and other words use $\tfrac12[(1-\bar H_\text{related}) + 1]$ of the related entry. New words are in random order. The weights get some noise, so the order is never quite the same.

## How the two levels connect

| | reads | writes |
|---|---|---|
| starting order | $H$, $I$, `last_seen` | queue order |
| seed | $H$ | $h$ |
| each answer | — | $h$ (queue), and $H$, $I$, $e$ (record) |
| re-insertion | $h$ only | queue position |

So $I$ and $e$ decide *which* words you get at the start of a session. $H$ decides *how quickly* a word clears in the session. After that, only $h$ moves the word. Answers in a session feed the record for the next session, but not the current queue.

The saved history per skill (reading or listening) only biases which test mode is chosen. It never affects the order.
