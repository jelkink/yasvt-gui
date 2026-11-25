#ifndef PROGRESS_H
#define PROGRESS_H

#include <glib.h>

#include "word.h"
#include "wordlist.h"

/* Learning progress kept across sessions in the user data directory. It only
 * influences the initial order of a freshly loaded list. */
typedef struct Progress Progress;

Progress *progress_new(void);
void progress_free(Progress *progress);

/* What an answer practised: reading a shown word, or listening to it. */
typedef enum {
    PROGRESS_SKILL_READING,   /* Translate, Type the word */
    PROGRESS_SKILL_LISTENING, /* Hear and translate, Hear and type */
    PROGRESS_SKILL_COUNT,
} ProgressSkill;

/* Records an answer. Saved by progress_flush(), which the caller runs now and then. */
void progress_record(Progress *progress, const Word *word, ProgressSkill skill, gboolean correct);

/* The share correct of the word's last 8 answers across sessions (answers missing count as wrong);
 * FALSE when it was never answered. */
gboolean progress_word_accuracy(const Progress *progress, const Word *word, double *accuracy);

/* The word's last 8 results across sessions, bit 0 the most recent (0 when never answered). */
guint8 progress_word_history(const Progress *progress, const Word *word);

/* The share correct of the word's last (up to 8) answers in the skill; FALSE when it was never
 * answered in that skill. */
gboolean progress_skill_accuracy(const Progress *progress, const Word *word, ProgressSkill skill,
                                 double *accuracy);

/* Writes the progress file if there are unsaved answers. */
void progress_flush(Progress *progress);

/* Records words not yet known so that they are available without the file; they still
 * count as new until answered. */
void progress_register(Progress *progress, const WordList *list);

/* Appends every word with recorded progress to the list; returns how many. */
guint progress_load_words(const Progress *progress, WordList *list);

/* Groups of the initial order, in priority order. */
typedef enum {
    PROGRESS_PRACTISED, /* answered in this direction */
    PROGRESS_REVERSE,   /* only answered in the opposite direction */
    PROGRESS_OTHER,     /* only shares a text with a word answered in another pair or direction */
    PROGRESS_NEW,       /* none of its texts was ever answered */
    PROGRESS_GROUP_COUNT,
} ProgressGroup;

/* Initial order: each group is ordered by itself, most due and least
 * known first (new words at random), and the groups are mixed at rates `fractions` (0..1). The practised group's own
 * fraction is ignored: it takes what the others leave. */
void progress_shuffle(const Progress *progress, WordList *list,
                      const double fractions[PROGRESS_GROUP_COUNT]);

/* Counts per language pair. Words never answered are "new"; answered words are "learning" until
 * their review interval reaches 8 days, then "known"; "due" words are ready for review again. */
typedef struct {
    guint total, fresh, learning, known, due, today, answered;
    double accuracy; /* mean share correct of the last 8 answers, over answered words */
    guint skill_answered[PROGRESS_SKILL_COUNT];  /* words answered in the skill */
    double skill_accuracy[PROGRESS_SKILL_COUNT]; /* mean share correct in the skill over those */
} ProgressStats;

typedef struct {
    const char *source_language; /* shown */
    const char *target_language; /* typed */
    ProgressStats stats;
} ProgressPairStats;

/* The progress keys of the words in the list that have an entry, each once, for
 * progress_pair_stats(). Computing them takes a while for long lists, so callers keep them while
 * the list stays the same. Free with g_ptr_array_unref(). */
GPtrArray *progress_list_keys(const Progress *progress, const WordList *list);

/* Array of ProgressPairStats, sorted by language, over all recorded words, or with `keys` over
 * those entries (from progress_list_keys(); keys removed since are skipped); free with
 * g_ptr_array_unref(). */
GPtrArray *progress_pair_stats(const Progress *progress, const GPtrArray *keys);

/* The stats of the pairs added up, of all of them when the languages are NULL, otherwise of that
 * pair only. Accuracies are weighted by the number of words answered. */
void progress_stats_sum(const GPtrArray *pairs, const char *source_language,
                        const char *target_language, ProgressStats *sum);

/* A copy of one progress entry, for the editor. */
typedef struct {
    char *key;
    char *source_language;
    char *target_language;
    char *source;
    char *target;
    char *note; /* may be NULL */
    guint8 history;
    guint8 skill_history[PROGRESS_SKILL_COUNT];
    guint8 skill_count[PROGRESS_SKILL_COUNT]; /* answers in skill_history, at most 8 */
    gint64 last_seen; /* 0 when never answered */
    double interval;
    double ease;
} ProgressItem;

void progress_item_free(ProgressItem *item);

/* Entries matching the query in any text field (all if empty), sorted, at most `limit` of them. */
GPtrArray *progress_search(const Progress *progress, const char *query, guint limit,
                           guint *total_matches);

/* Changes the texts of an entry and saves. Returns the updated entry, or NULL if a text is
 * empty or another entry already has these words. */
ProgressItem *progress_edit(Progress *progress, const char *key, const char *source,
                            const char *target, const char *note);

/* Both save immediately. Reset makes the word count as new again. */
void progress_remove(Progress *progress, const char *key);
void progress_reset(Progress *progress, const char *key);

#endif
