#include <gtk/gtk.h>

#include "gui.h"
#include "progress.h"
#include "progress_ui.h"
#include "settings.h"
#include "speech.h"
#include "wordlist.h"

static int range_start = 1;
static int range_number = -1;
static int reverse_percent = 25;
static int other_percent = 20;
static int new_percent = 25;

typedef enum {
    MODE_TRANSLATE,
    MODE_TYPE,
    MODE_HEAR_TRANSLATE,
    MODE_HEAR_TYPE,
    MODE_COUNT,
} Mode;

/* The statistics panel: rows of numbers for the current pair, the queue and all progress. */
enum { STATS_ROWS = 7, STATS_COLUMNS = 3 };

typedef struct {
    GtkWindow *window;
    GtkWidget *direction_box;
    GtkWidget *source_flag;
    GtkWidget *target_flag;
    GtkWidget *mode_badge;
    GtkWidget *mode_icon[2];
    GtkWidget *mode_name;
    GtkWidget *prompt_label;
    GtkWidget *word_label;
    GtkWidget *entry_flag;
    GtkWidget *entry;
    GtkWidget *feedback_label;
    GtkWidget *score_label;
    GtkWidget *mode_check[MODE_COUNT];
    Mode mode;
    WordList *list; /* the queue: the words that pass the language filter, not owned */
    WordList *all;  /* every loaded word, owns them */
    GHashTable *excluded_source;
    const char *typed_language; /* interned; the one typed language practised, NULL without words */
    GtkWidget *source_box;
    GtkWidget *target_box;
    Progress *progress;
    Settings *settings;
    guint save_timer;
    GtkWidget *session_label;
    GtkWidget *pair_label;
    GtkWidget *stats_cells[STATS_ROWS][STATS_COLUMNS];
    GPtrArray *list_keys; /* progress keys of the queue's words, NULL when out of date */
    guint session_answers;
    guint session_correct;
    GHashTable *session_words; /* languages and texts -> copy of each word asked this session */
    guint stats_idle;
    GtkWidget *selected_label;
    GtkWidget *score_chart;
    guint score_counts[9]; /* words in the queue per in-session score, 0 to 8 correct of 8 */
} App;

static const char *const mode_labels[MODE_COUNT] = {
    "Translate", "Type the word", "Hear and translate", "Hear and type",
};

/* The coloured badge for each mode: CSS class and up to two icons. */
static const struct {
    const char *css_class;
    const char *icons[2];
} mode_badges[MODE_COUNT] = {
    {"mode-translate", {"accessories-dictionary-symbolic", NULL}},
    {"mode-type", {"input-keyboard-symbolic", NULL}},
    {"mode-hear-translate", {"audio-volume-high-symbolic", "accessories-dictionary-symbolic"}},
    {"mode-hear-type", {"audio-volume-high-symbolic", "input-keyboard-symbolic"}},
};

static const char *const style_sheet =
    ".mode-badge { border-radius: 12px; padding: 8px 16px; color: white; }"
    ".mode-badge label { font-size: 1.4em; font-weight: bold; }"
    ".mode-translate { background-color: #26a269; }"
    ".mode-type { background-color: #1c71d8; }"
    ".mode-hear-translate { background-color: #c64600; }"
    ".mode-hear-type { background-color: #c01c28; }"
    ".flag-fallback { background-color: alpha(currentColor, 0.15); border-radius: 6px;"
    "  font-weight: bold; }"
    ".prompt { font-size: 1.2em; }"
    ".answer { font-size: 1.6em; }"
    ".feedback { font-size: 1.3em; }"
    ".score { font-size: 1.15em; }"
    ".stats-session { font-size: 1.1em; }"
    ".selected-count { font-size: 3em; font-weight: bold; }";

/* The language name as shown to the user: "esperanto" becomes "Esperanto". */
static char *language_title(const char *language)
{
    gunichar first = g_unichar_totitle(g_utf8_get_char(language));
    char buffer[8] = {0};
    g_unichar_to_utf8(first, buffer);
    return g_strconcat(buffer, g_utf8_next_char(language), NULL);
}

static GtkWidget *flag_new(int width)
{
    GtkWidget *holder = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_valign(holder, GTK_ALIGN_CENTER);
    g_object_set_data(G_OBJECT(holder), "width", GINT_TO_POINTER(width));
    return holder;
}

/* Shows the flag from data/flags for a language, or its first two letters when there is none. */
static void flag_set(GtkWidget *holder, const char *language)
{
    GtkWidget *child = gtk_widget_get_first_child(holder);
    if (child != NULL)
        gtk_box_remove(GTK_BOX(holder), child);

    static GHashTable *flags; /* resource path -> GtkSvg, or absent when there is no flag */
    if (flags == NULL)
        flags = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);

    int width = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(holder), "width"));
    char *path = g_strdup_printf("/yasvt-gui/flags/%s.svg", language);
    GtkSvg *svg = g_hash_table_lookup(flags, path);
    if (svg == NULL && g_resources_get_info(path, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL, NULL, NULL)) {
        svg = gtk_svg_new_from_resource(path);
        g_hash_table_insert(flags, g_strdup(path), svg);
    }
    if (svg != NULL) {
        child = gtk_image_new_from_paintable(GDK_PAINTABLE(svg));
        gtk_image_set_pixel_size(GTK_IMAGE(child), width);
    } else {
        char *letters = g_utf8_substring(language, 0, 2);
        char *code = g_utf8_strup(letters, -1);
        child = gtk_label_new(code);
        gtk_widget_add_css_class(child, "flag-fallback");
        gtk_widget_set_size_request(child, width, width * 3 / 4);
        g_free(code);
        g_free(letters);
    }
    g_free(path);

    char *title = language_title(language);
    gtk_widget_set_tooltip_text(child, title);
    g_free(title);
    gtk_box_append(GTK_BOX(holder), child);
}

/* Speaks the target word in "hear and type" mode, otherwise the source word. */
static void speak_current(App *app, gboolean replace)
{
    Word *word = wordlist_current(app->list);
    if (word == NULL)
        return;

    gboolean target = app->mode == MODE_HEAR_TYPE;
    const char *language = target ? word->target_language : word->source_language;
    const char *text = target ? word->target : word->source;
    if (!speech_has_language(language))
        return;

    if (!replace) {
        speech_append(text, language);
        return;
    }

    GError *error = NULL;
    if (!speech_say(text, language, &error)) {
        gtk_label_set_text(GTK_LABEL(app->feedback_label), error->message);
        g_error_free(error);
    }
}

/* Native languages are not read out automatically. */
static gboolean audible(const App *app, const char *language)
{
    return speech_has_language(language) && !settings_is_native(app->settings, language);
}

static ProgressSkill mode_skill(Mode mode)
{
    return mode == MODE_HEAR_TRANSLATE || mode == MODE_HEAR_TYPE ? PROGRESS_SKILL_LISTENING
                                                                 : PROGRESS_SKILL_READING;
}

/* A random enabled mode. Each mode weighs more the worse the word is known in its skill (reading
 * or listening) across sessions, a skill never practised weighing the most; the weight is shared
 * among the skill's modes, so that equally known skills come up equally often. */
static Mode pick_mode(const App *app, const Word *word)
{
    Mode candidates[MODE_COUNT];
    int count = 0;
    int per_skill[PROGRESS_SKILL_COUNT] = {0};

    for (int i = 0; i < MODE_COUNT; i++) {
        if (!gtk_check_button_get_active(GTK_CHECK_BUTTON(app->mode_check[i])))
            continue;
        if (i == MODE_HEAR_TRANSLATE && !audible(app, word->source_language))
            continue;
        if (i == MODE_HEAR_TYPE && !audible(app, word->target_language))
            continue;
        candidates[count++] = (Mode)i;
        per_skill[mode_skill(i)]++;
    }
    if (count == 0)
        return MODE_TRANSLATE;

    double weights[MODE_COUNT];
    double total = 0.0;
    for (int i = 0; i < count; i++) {
        ProgressSkill skill = mode_skill(candidates[i]);
        double accuracy = 0.0;
        progress_skill_accuracy(app->progress, word, skill, &accuracy);
        weights[i] = (0.25 + (1.0 - accuracy)) / per_skill[skill];
        total += weights[i];
    }
    double r = g_random_double() * total;
    for (int i = 0; i < count - 1; i++) {
        if (r < weights[i])
            return candidates[i];
        r -= weights[i];
    }
    return candidates[count - 1];
}

static char *shown_text(Mode mode, const Word *word)
{
    switch (mode) {
    case MODE_TYPE:
        return word_display_target(word);
    case MODE_HEAR_TRANSLATE:
    case MODE_HEAR_TYPE:
        return g_strdup("🔊");
    default:
        return word_display_source(word);
    }
}

static void show_stats(App *app);

static void show_current_word(App *app)
{
    show_stats(app);
    Word *word = wordlist_current(app->list);

    if (word == NULL) {
        gtk_label_set_text(GTK_LABEL(app->prompt_label),
                           app->all->words->len > 0 ? "No words match the language filter"
                                                    : "Open a vocabulary file to start");
        gtk_label_set_text(GTK_LABEL(app->word_label), "");
        gtk_widget_set_visible(app->direction_box, FALSE);
        gtk_widget_set_visible(app->entry_flag, FALSE);
        gtk_entry_set_placeholder_text(GTK_ENTRY(app->entry), NULL);
        gtk_widget_set_sensitive(app->entry, FALSE);
        return;
    }

    app->mode = pick_mode(app, word);
    char *source = language_title(word->source_language);
    char *target = language_title(word->target_language);
    char *prompt;
    switch (app->mode) {
    case MODE_TYPE:
        prompt = g_strdup_printf("Type out the word in %s:", target);
        break;
    case MODE_HEAR_TRANSLATE:
        prompt = g_strdup_printf("Translate what you hear from %s to %s:", source, target);
        break;
    case MODE_HEAR_TYPE:
        prompt = g_strdup_printf("Type out the word you hear in %s:", target);
        break;
    default:
        prompt = g_strdup_printf("Translate from %s to %s:", source, target);
        break;
    }

    /* The direction and the kind of exercise, readable at a glance. */
    flag_set(app->source_flag, word->source_language);
    flag_set(app->target_flag, word->target_language);
    flag_set(app->entry_flag, word->target_language);
    for (int i = 0; i < MODE_COUNT; i++)
        gtk_widget_remove_css_class(app->mode_badge, mode_badges[i].css_class);
    gtk_widget_add_css_class(app->mode_badge, mode_badges[app->mode].css_class);
    for (int i = 0; i < 2; i++) {
        const char *icon = mode_badges[app->mode].icons[i];
        gtk_widget_set_visible(app->mode_icon[i], icon != NULL);
        if (icon != NULL)
            gtk_image_set_from_icon_name(GTK_IMAGE(app->mode_icon[i]), icon);
    }
    gtk_label_set_text(GTK_LABEL(app->mode_name), mode_labels[app->mode]);
    gtk_widget_set_visible(app->direction_box, TRUE);
    gtk_widget_set_visible(app->entry_flag, TRUE);

    char *placeholder = g_strdup_printf("Type in %s and press Enter", target);
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->entry), placeholder);
    g_free(placeholder);

    char *shown = shown_text(app->mode, word);
    gtk_label_set_text(GTK_LABEL(app->prompt_label), prompt);
    gtk_label_set_text(GTK_LABEL(app->word_label), shown);
    g_free(shown);
    gtk_widget_set_sensitive(app->entry, TRUE);
    gtk_editable_set_text(GTK_EDITABLE(app->entry), "");
    gtk_widget_grab_focus(app->entry);
    g_free(prompt);
    g_free(target);
    g_free(source);

    if (app->mode == MODE_HEAR_TRANSLATE || app->mode == MODE_HEAR_TYPE)
        speak_current(app, FALSE);
}

static void set_cell(GtkWidget *label, const char *format, guint value, gboolean known)
{
    if (!known) {
        gtk_label_set_text(GTK_LABEL(label), "–");
        return;
    }
    char *text = g_strdup_printf(format, value);
    gtk_label_set_text(GTK_LABEL(label), text);
    g_free(text);
}

/* The session's answers, and progress numbers for the current pair, the queue and everything. */
static gboolean update_stats(gpointer user_data)
{
    App *app = user_data;
    app->stats_idle = 0;

    if (app->session_answers == 0) {
        gtk_label_set_text(GTK_LABEL(app->session_label), "No answers yet");
    } else {
        /* How well the words asked are known: their last 8 answers, across sessions. */
        double sum = 0.0;
        guint known = 0;
        GHashTableIter iter;
        gpointer value;
        g_hash_table_iter_init(&iter, app->session_words);
        while (g_hash_table_iter_next(&iter, NULL, &value)) {
            double accuracy;
            if (progress_word_accuracy(app->progress, value, &accuracy)) {
                sum += accuracy;
                known++;
            }
        }
        guint words = g_hash_table_size(app->session_words);
        char *text = g_strdup_printf("%.0f%% correct of %u answer%s\n%u word%s asked, scoring %.0f%%",
                                     100.0 * app->session_correct / app->session_answers,
                                     app->session_answers, app->session_answers == 1 ? "" : "s",
                                     words, words == 1 ? "" : "s", known > 0 ? 100.0 * sum / known : 0.0);
        gtk_label_set_text(GTK_LABEL(app->session_label), text);
        g_free(text);
    }

    if (app->list_keys == NULL)
        app->list_keys = progress_list_keys(app->progress, app->list);
    GPtrArray *all = progress_pair_stats(app->progress, NULL);
    GPtrArray *queue = progress_pair_stats(app->progress, app->list_keys);
    const Word *word = wordlist_current(app->list);
    ProgressStats columns[STATS_COLUMNS];
    if (word != NULL)
        progress_stats_sum(all, word->source_language, word->target_language, &columns[0]);
    progress_stats_sum(queue, NULL, NULL, &columns[1]);
    progress_stats_sum(all, NULL, NULL, &columns[2]);
    g_ptr_array_unref(queue);
    g_ptr_array_unref(all);

    for (int c = 0; c < STATS_COLUMNS; c++) {
        const ProgressStats *s = &columns[c];
        gboolean known = c > 0 || word != NULL;
        const guint values[STATS_ROWS - 1] = {s->total, s->fresh, s->learning, s->known, s->due, s->today};
        for (int r = 0; r < STATS_ROWS - 1; r++)
            set_cell(app->stats_cells[r][c], "%u", values[r], known);
        set_cell(app->stats_cells[STATS_ROWS - 1][c], "%u%%", (guint)(s->accuracy * 100.0 + 0.5),
                 known && s->answered > 0);
    }

    if (word == NULL) {
        gtk_label_set_text(GTK_LABEL(app->pair_label), "");
        return G_SOURCE_REMOVE;
    }
    char *source = language_title(word->source_language);
    char *target = language_title(word->target_language);
    char *pair = g_strdup_printf("Pair: %s → %s", source, target);
    gtk_label_set_text(GTK_LABEL(app->pair_label), pair);
    g_free(pair);
    g_free(target);
    g_free(source);
    return G_SOURCE_REMOVE;
}

/* Counting takes tens of milliseconds with a large progress file, so it waits until the new word
 * has been drawn. */
static void show_stats(App *app)
{
    if (app->stats_idle == 0)
        app->stats_idle = g_idle_add(update_stats, app);
}

/* The statistics panel at the top right; filled by update_stats(). */
static GtkWidget *stats_panel(App *app)
{
    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);

    GtkWidget *heading = gtk_label_new("This session");
    gtk_widget_add_css_class(heading, "heading");
    gtk_label_set_xalign(GTK_LABEL(heading), 0.0f);
    gtk_box_append(GTK_BOX(panel), heading);
    app->session_label = gtk_label_new(NULL);
    gtk_widget_add_css_class(app->session_label, "stats-session");
    gtk_widget_set_tooltip_text(app->session_label,
                                "Scoring: the average, over the words asked this session, of the share "
                                "correct of their last 8 answers, including earlier sessions");
    gtk_label_set_xalign(GTK_LABEL(app->session_label), 0.0f);
    gtk_box_append(GTK_BOX(panel), app->session_label);

    GtkWidget *progress_heading = gtk_label_new("Progress");
    gtk_widget_add_css_class(progress_heading, "heading");
    gtk_label_set_xalign(GTK_LABEL(progress_heading), 0.0f);
    gtk_widget_set_margin_top(progress_heading, 6);
    gtk_box_append(GTK_BOX(panel), progress_heading);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
    static const char *const columns[STATS_COLUMNS][2] = {
        {"Pair", "All your words in the language pair of the current word"},
        {"Selected", "The words being practised now: the opened files, or everything, after the language filter"},
        {"All", "All words in your progress"},
    };
    static const char *const rows[STATS_ROWS][2] = {
        {"Words", NULL},
        {"New", "Never answered"},
        {"Learning", "Answered, review interval under 8 days"},
        {"Known", "Review interval of 8 days or more"},
        {"Due", "Ready to be reviewed again"},
        {"Today", "Answered today"},
        {"Accuracy", "Share correct of the last 8 answers, over the words answered"},
    };
    for (int c = 0; c < STATS_COLUMNS; c++) {
        GtkWidget *label = gtk_label_new(columns[c][0]);
        gtk_widget_add_css_class(label, "dim-label");
        gtk_widget_set_tooltip_text(label, columns[c][1]);
        gtk_label_set_xalign(GTK_LABEL(label), 1.0f);
        gtk_grid_attach(GTK_GRID(grid), label, c + 1, 0, 1, 1);
    }
    for (int r = 0; r < STATS_ROWS; r++) {
        GtkWidget *label = gtk_label_new(rows[r][0]);
        gtk_widget_set_tooltip_text(label, rows[r][1]);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
        gtk_grid_attach(GTK_GRID(grid), label, 0, r + 1, 1, 1);
        for (int c = 0; c < STATS_COLUMNS; c++) {
            app->stats_cells[r][c] = gtk_label_new(NULL);
            gtk_widget_add_css_class(app->stats_cells[r][c], "numeric");
            gtk_label_set_xalign(GTK_LABEL(app->stats_cells[r][c]), 1.0f);
            gtk_grid_attach(GTK_GRID(grid), app->stats_cells[r][c], c + 1, r + 1, 1, 1);
        }
    }
    gtk_box_append(GTK_BOX(panel), grid);

    app->pair_label = gtk_label_new(NULL);
    gtk_widget_add_css_class(app->pair_label, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(app->pair_label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(app->pair_label), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(panel), app->pair_label);
    return panel;
}

/* The queue changed: its progress keys must be computed again. */
static void queue_changed(App *app)
{
    g_clear_pointer(&app->list_keys, g_ptr_array_unref);
}

/* Horizontal bars, one per in-session score from 8/8 at the top to 0/8 at the bottom, red to
 * green, each with its number of words. */
static void draw_score_chart(GtkDrawingArea *area, cairo_t *cr, int width, int height,
                             gpointer user_data)
{
    App *app = user_data;
    GtkWidget *widget = GTK_WIDGET(area);
    guint max = 1;
    for (int k = 0; k <= 8; k++)
        max = MAX(max, app->score_counts[k]);

    GdkRGBA color;
    gtk_widget_get_color(widget, &color);
    PangoLayout *layout = gtk_widget_create_pango_layout(widget, "8/8");
    int label_width, text_height;
    pango_layout_get_pixel_size(layout, &label_width, &text_height);
    char count[16];
    g_snprintf(count, sizeof count, "%u", max);
    pango_layout_set_text(layout, count, -1);
    int count_width;
    pango_layout_get_pixel_size(layout, &count_width, NULL);

    double row = height / 9.0;
    double bar_x = label_width + 6.0;
    double bar_space = MAX(width - bar_x - count_width - 6.0, 0.0);
    for (int k = 8; k >= 0; k--) {
        double y = (8 - k) * row;
        double text_y = y + (row - text_height) / 2.0;
        char text[8];
        g_snprintf(text, sizeof text, "%d/8", k);
        pango_layout_set_text(layout, text, -1);
        int w;
        pango_layout_get_pixel_size(layout, &w, NULL);
        gdk_cairo_set_source_rgba(cr, &color);
        cairo_move_to(cr, label_width - w, text_y);
        pango_cairo_show_layout(cr, layout);

        double length = bar_space * app->score_counts[k] / max;
        float r, g, b;
        gtk_hsv_to_rgb(k / 24.0f, 0.7f, 0.8f, &r, &g, &b);
        cairo_set_source_rgb(cr, r, g, b);
        cairo_rectangle(cr, bar_x, y + row * 0.15, length, row * 0.7);
        cairo_fill(cr);

        g_snprintf(text, sizeof text, "%u", app->score_counts[k]);
        pango_layout_set_text(layout, text, -1);
        gdk_cairo_set_source_rgba(cr, &color);
        cairo_move_to(cr, bar_x + length + 4.0, text_y);
        pango_cairo_show_layout(cr, layout);
    }
    g_object_unref(layout);
}

static void show_score(App *app)
{
    memset(app->score_counts, 0, sizeof app->score_counts);
    for (guint i = 0; i < app->list->words->len; i++) {
        const Word *word = g_ptr_array_index(app->list->words, i);
        app->score_counts[(int)(word_average_score(word) * 8.0 + 0.5)]++;
    }
    char *count = g_strdup_printf("%u", app->list->words->len);
    gtk_label_set_text(GTK_LABEL(app->selected_label), count);
    g_free(count);
    gtk_widget_queue_draw(app->score_chart);

    char *text = g_strdup_printf("Score: %.1f%% (%.1f%% of those tested)",
                                 wordlist_score(app->list), wordlist_score_tested(app->list));
    gtk_label_set_text(GTK_LABEL(app->score_label), text);
    g_free(text);
}

static char *format_pair(const Word *word)
{
    char *source = word_format_source(word);
    char *target = word_format_target(word);
    char *pair = g_strdup_printf("%s --> %s", source, target);
    g_free(source);
    g_free(target);
    return pair;
}

static void speak_answer(const App *app, const Word *word, gboolean correct)
{
    speech_stop();
    if (correct) {
        if (audible(app, word->target_language))
            speech_append(word->target, word->target_language);
        else if (audible(app, word->source_language))
            speech_append(word->source, word->source_language);
        return;
    }
    speech_append_wrong();
    if (audible(app, word->source_language))
        speech_append(word->source, word->source_language);
    if (audible(app, word->target_language))
        speech_append(word->target, word->target_language);
}

static void on_answer(GtkEntry *entry, gpointer user_data)
{
    App *app = user_data;
    Word *word = wordlist_current(app->list);
    if (word == NULL)
        return;

    Word *found = wordlist_check(app->list, word->source, gtk_editable_get_text(GTK_EDITABLE(entry)));
    char *feedback;
    char *pair = format_pair(word);

    app->session_answers++;
    app->session_correct += found != NULL;
    char *asked = g_strjoin("\x1f", word->source_language, word->target_language, word->source,
                            word->target, NULL);
    if (g_hash_table_contains(app->session_words, asked))
        g_free(asked);
    else
        g_hash_table_insert(app->session_words, asked,
                            word_new(word->source_language, word->target_language, word->source,
                                     word->target, word->note));

    if (found == word) {
        feedback = g_strdup_printf("CORRECT! %s%s%s", pair, word->note ? "\nNote: " : "",
                                   word->note ? word->note : "");
        word_update_score(word, TRUE);
        progress_record(app->progress, word, mode_skill(app->mode), TRUE);
        speak_answer(app, word, TRUE);
    } else if (found != NULL) {
        feedback = g_strdup_printf("CORRECT! Although I was looking for: %s%s%s", pair,
                                   word->note ? "\nNote: " : "", word->note ? word->note : "");
        word_update_score(found, TRUE);
        progress_record(app->progress, found, mode_skill(app->mode), TRUE);
        speak_answer(app, found, TRUE);
    } else {
        feedback = g_strdup_printf("OOPS! %s%s%s", pair, word->note ? "\nNote: " : "",
                                   word->note ? word->note : "");
        word_update_score(word, FALSE);
        progress_record(app->progress, word, mode_skill(app->mode), FALSE);
        speak_answer(app, word, FALSE);
    }

    gtk_label_set_text(GTK_LABEL(app->feedback_label), feedback);
    g_free(feedback);
    g_free(pair);

    wordlist_reinsert_current(app->list);
    show_score(app);
    show_current_word(app);
}

static gboolean passes_filter(const App *app, const Word *word)
{
    return !g_hash_table_contains(app->excluded_source, word->source_language) &&
           word->target_language == app->typed_language;
}

/* Words not answered yet this session start with their five most recent saved results as
 * in-session score, the three oldest bits cleared: a word known well goes to the back of the queue
 * after three correct answers, new words start from zero. */
#define SEED_MASK 0x1F

static void apply_filter(App *app)
{
    g_ptr_array_set_size(app->list->words, 0);
    for (guint i = 0; i < app->all->words->len; i++) {
        Word *word = g_ptr_array_index(app->all->words, i);
        if (!passes_filter(app, word))
            continue;
        if (!word->tested)
            word->history = progress_word_history(app->progress, word) & SEED_MASK;
        g_ptr_array_add(app->list->words, word);
    }
    queue_changed(app);
    const double fractions[PROGRESS_GROUP_COUNT] = {
        [PROGRESS_REVERSE] = reverse_percent / 100.0,
        [PROGRESS_OTHER] = other_percent / 100.0,
        [PROGRESS_NEW] = new_percent / 100.0,
    };
    progress_shuffle(app->progress, app->list, fractions);
    show_score(app);
    show_current_word(app);
}

static int compare_names(gconstpointer a, gconstpointer b)
{
    return g_strcmp0(*(const char *const *)a, *(const char *const *)b);
}

static void on_filter_toggled(GtkCheckButton *check, gpointer user_data)
{
    App *app = user_data;
    GHashTable *excluded = g_object_get_data(G_OBJECT(check), "excluded");
    const char *language = g_object_get_data(G_OBJECT(check), "language");

    if (gtk_check_button_get_active(check))
        g_hash_table_remove(excluded, language);
    else
        g_hash_table_add(excluded, g_strdup(language));
    apply_filter(app);
}

static void on_typed_toggled(GtkCheckButton *check, gpointer user_data)
{
    App *app = user_data;
    if (!gtk_check_button_get_active(check))
        return;
    app->typed_language = g_intern_string(g_object_get_data(G_OBJECT(check), "language"));
    settings_set_typed_language(app->settings, app->typed_language);
    apply_filter(app);
}

/* The typed language of the most words, or NULL without words. */
static const char *most_common_typed(const App *app)
{
    GHashTable *counts = g_hash_table_new(NULL, NULL);
    const char *best = NULL;
    guint best_count = 0;
    for (guint i = 0; i < app->all->words->len; i++) {
        const Word *word = g_ptr_array_index(app->all->words, i);
        guint count = GPOINTER_TO_UINT(g_hash_table_lookup(counts, word->target_language)) + 1;
        g_hash_table_insert(counts, (gpointer)word->target_language, GUINT_TO_POINTER(count));
        if (count > best_count) {
            best = word->target_language;
            best_count = count;
        }
    }
    g_hash_table_unref(counts);
    return best;
}

static gboolean is_typed_language(const App *app, const char *language)
{
    for (guint i = 0; i < app->all->words->len; i++)
        if (((const Word *)g_ptr_array_index(app->all->words, i))->target_language == language)
            return TRUE;
    return FALSE;
}

/* Keeps the typed language if some word has it, otherwise takes the one chosen last, otherwise
 * the one of the most words. */
static void choose_typed_language(App *app)
{
    if (app->typed_language != NULL && is_typed_language(app, app->typed_language))
        return;
    const char *saved = settings_get_typed_language(app->settings);
    app->typed_language = saved != NULL && is_typed_language(app, g_intern_string(saved))
                              ? g_intern_string(saved)
                              : most_common_typed(app);
}

static void fill_filter_box(App *app, GtkWidget *box, GHashTable *excluded, gboolean source)
{
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(box)) != NULL)
        gtk_box_remove(GTK_BOX(box), child);

    GPtrArray *names = g_ptr_array_new();
    for (guint i = 0; i < app->all->words->len; i++) {
        const Word *word = g_ptr_array_index(app->all->words, i);
        const char *language = source ? word->source_language : word->target_language;
        if (!g_ptr_array_find_with_equal_func(names, language, g_str_equal, NULL))
            g_ptr_array_add(names, (gpointer)language);
    }
    g_ptr_array_sort(names, compare_names);

    GtkWidget *group = NULL;
    for (guint i = 0; i < names->len; i++) {
        const char *name = g_ptr_array_index(names, i);
        char first[8] = {0};
        g_unichar_to_utf8(g_unichar_toupper(g_utf8_get_char(name)), first);
        char *label = g_strconcat(first, g_utf8_next_char(name), NULL);

        GtkWidget *check = gtk_check_button_new_with_label(label);
        g_free(label);
        g_object_set_data_full(G_OBJECT(check), "language", g_strdup(name), g_free);
        if (source) {
            g_object_set_data(G_OBJECT(check), "excluded", excluded);
            gtk_check_button_set_active(GTK_CHECK_BUTTON(check), !g_hash_table_contains(excluded, name));
            g_signal_connect(check, "toggled", G_CALLBACK(on_filter_toggled), app);
        } else {
            /* One typed language at a time. */
            if (group != NULL)
                gtk_check_button_set_group(GTK_CHECK_BUTTON(check), GTK_CHECK_BUTTON(group));
            else
                group = check;
            gtk_check_button_set_active(GTK_CHECK_BUTTON(check), name == app->typed_language);
            g_signal_connect(check, "toggled", G_CALLBACK(on_typed_toggled), app);
        }
        gtk_box_append(GTK_BOX(box), check);
    }
    g_ptr_array_free(names, TRUE);
}

static void rebuild_filter_panel(App *app)
{
    choose_typed_language(app);
    fill_filter_box(app, app->source_box, app->excluded_source, TRUE);
    fill_filter_box(app, app->target_box, NULL, FALSE);
}

/* Loading several files one by one, stopping to ask for the languages of files whose first row
 * does not name them. */
typedef struct {
    App *app;
    char **paths;
    guint index;
    guint loaded;      /* files loaded */
    GPtrArray *failed; /* "file: reason" for files skipped */
    GtkWidget *dialog; /* the open language question, if any */
    GtkWidget *target_drop;
    GtkWidget *source_drop;
    GtkWidget *header_check;
} LoadJob;

static void load_next(LoadJob *job);
static gboolean on_list_key(GtkEventControllerKey *controller, guint keyval, guint keycode,
                            GdkModifierType state, gpointer user_data);

/* Files that fail are skipped and named in the message; error stops loading altogether. */
static void finish_loading(LoadJob *job, const char *error)
{
    App *app = job->app;
    GString *message = g_string_new(error);
    if (error == NULL) {
        g_string_printf(message, "Loaded %u words", app->all->words->len);
        if (job->loaded > 1)
            g_string_append_printf(message, " from %u files", job->loaded);
        g_string_append_c(message, '.');
    }
    if (job->failed->len > 0) {
        g_string_append_printf(message, " Could not load %u file%s:", job->failed->len,
                               job->failed->len == 1 ? "" : "s");
        for (guint i = 0; i < job->failed->len && i < 3; i++)
            g_string_append_printf(message, "%s %s", i > 0 ? ";" : "",
                                   (char *)g_ptr_array_index(job->failed, i));
        if (job->failed->len > 3)
            g_string_append(message, "; …");
    }
    gtk_label_set_text(GTK_LABEL(app->feedback_label), message->str);
    g_string_free(message, TRUE);

    progress_register(app->progress, app->all);
    rebuild_filter_panel(app);
    apply_filter(app);
    g_strfreev(job->paths);
    g_ptr_array_unref(job->failed);
    g_free(job);
}

static void load_failed(LoadJob *job, const GError *error)
{
    char *name = g_path_get_basename(job->paths[job->index]);
    /* Messages start with the path, which the name already gives. */
    const char *reason = error->message;
    if (g_str_has_prefix(reason, job->paths[job->index])) {
        reason += strlen(job->paths[job->index]);
        while (*reason == ':' || *reason == ' ')
            reason++;
    }
    g_ptr_array_add(job->failed, g_strdup_printf("%s (%s)", name, reason));
    g_free(name);
}

static void load_one(LoadJob *job, const char *target, const char *source, gboolean header)
{
    GError *error = NULL;
    if (wordlist_load_file(job->app->all, job->paths[job->index], range_start, range_number, target,
                           source, header, &error)) {
        job->loaded++;
    } else {
        load_failed(job, error);
        g_error_free(error);
    }
    job->index++;
}

static void on_languages_cancel(GtkButton *button, gpointer user_data)
{
    (void)button;
    gtk_window_destroy(GTK_WINDOW(((LoadJob *)user_data)->dialog));
}

/* Closing the question without answering cancels the remaining files. */
static void on_languages_destroyed(GtkWidget *dialog, gpointer user_data)
{
    (void)dialog;
    LoadJob *job = user_data;
    if (job->dialog == NULL)
        return;
    job->dialog = NULL;
    char *message = g_strdup_printf("Loading cancelled; kept the %u words loaded before.",
                                    job->app->all->words->len);
    finish_loading(job, message);
    g_free(message);
}

static void on_languages_chosen(GtkButton *button, gpointer user_data)
{
    (void)button;
    LoadJob *job = user_data;
    const char *const *names = wordlist_known_languages();
    const char *target = names[gtk_drop_down_get_selected(GTK_DROP_DOWN(job->target_drop))];
    const char *source = names[gtk_drop_down_get_selected(GTK_DROP_DOWN(job->source_drop))];
    gboolean header = gtk_check_button_get_active(GTK_CHECK_BUTTON(job->header_check));

    settings_set_file_languages(job->app->settings, job->paths[job->index], target, source, header);
    GtkWidget *dialog = job->dialog;
    job->dialog = NULL;
    gtk_window_destroy(GTK_WINDOW(dialog));
    load_one(job, target, source, header);
    load_next(job);
}

static GtkWidget *language_drop_down(const char *cell)
{
    const char *const *names = wordlist_known_languages();
    guint count = g_strv_length((char **)names);
    char **labels = g_new0(char *, count + 1);
    for (guint i = 0; i < count; i++) {
        labels[i] = g_strdup(names[i]);
        labels[i][0] = g_ascii_toupper(labels[i][0]);
    }
    GtkWidget *drop = gtk_drop_down_new_from_strings((const char *const *)labels);
    g_strfreev(labels);

    /* A known name in the cell wins, then a guess from the script, then English. */
    char *lower = g_utf8_strdown(cell, -1);
    const char *guess = wordlist_is_known_language(cell) ? g_strstrip(lower) : wordlist_guess_language(cell);
    for (guint i = 0; i < count; i++)
        if (g_strcmp0(names[i], guess != NULL ? guess : "english") == 0)
            gtk_drop_down_set_selected(GTK_DROP_DOWN(drop), i);
    g_free(lower);
    return drop;
}

static void ask_languages(LoadJob *job, char **row)
{
    const char *first = row[0];
    const char *second = row[1] != NULL ? row[1] : "";
    gboolean header = wordlist_is_known_language(first) || wordlist_is_known_language(second) ||
                      *first == '\0' || *second == '\0';

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_widget_set_margin_top(grid, 18);
    gtk_widget_set_margin_bottom(grid, 18);
    gtk_widget_set_margin_start(grid, 18);
    gtk_widget_set_margin_end(grid, 18);

    char *name = g_path_get_basename(job->paths[job->index]);
    char *text = g_strdup_printf("The first row of %s does not name two known languages:\n\n"
                                 "%s  |  %s\n\nWhich languages are in the file?",
                                 name, first, second);
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 2, 1);
    g_free(text);

    job->target_drop = language_drop_down(first);
    job->source_drop = language_drop_down(second);
    GtkWidget *target_label = gtk_label_new("First column (typed):");
    GtkWidget *source_label = gtk_label_new("Second column (shown):");
    gtk_label_set_xalign(GTK_LABEL(target_label), 0);
    gtk_label_set_xalign(GTK_LABEL(source_label), 0);
    gtk_grid_attach(GTK_GRID(grid), target_label, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), job->target_drop, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), source_label, 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), job->source_drop, 1, 2, 1, 1);

    job->header_check = gtk_check_button_new_with_label("The first row is a header, not a word");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(job->header_check), header);
    gtk_grid_attach(GTK_GRID(grid), job->header_check, 0, 3, 2, 1);

    GtkWidget *note = gtk_label_new("Your choice is remembered for this file.");
    gtk_widget_add_css_class(note, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(note), 0);
    gtk_grid_attach(GTK_GRID(grid), note, 0, 4, 2, 1);

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    GtkWidget *load = gtk_button_new_with_label("Load");
    gtk_widget_add_css_class(load, "suggested-action");
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), load);
    gtk_grid_attach(GTK_GRID(grid), buttons, 0, 5, 2, 1);

    job->dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(job->dialog), name);
    gtk_window_set_transient_for(GTK_WINDOW(job->dialog), job->app->window);
    gtk_window_set_modal(GTK_WINDOW(job->dialog), TRUE);
    gtk_window_set_child(GTK_WINDOW(job->dialog), grid);
    gtk_window_set_default_widget(GTK_WINDOW(job->dialog), load);
    g_free(name);

    g_signal_connect(cancel, "clicked", G_CALLBACK(on_languages_cancel), job);
    g_signal_connect(load, "clicked", G_CALLBACK(on_languages_chosen), job);
    g_signal_connect(job->dialog, "destroy", G_CALLBACK(on_languages_destroyed), job);
    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_list_key), job->dialog);
    gtk_widget_add_controller(job->dialog, keys);

    gtk_window_present(GTK_WINDOW(job->dialog));
}

static void load_next(LoadJob *job)
{
    while (job->paths[job->index] != NULL) {
        const char *path = job->paths[job->index];
        GError *error = NULL;
        char **row = wordlist_read_first_row(path, &error);
        if (row == NULL) {
            load_failed(job, error);
            g_error_free(error);
            job->index++;
            continue;
        }

        char *target = NULL;
        char *source = NULL;
        gboolean header = TRUE;
        if (g_strv_length(row) >= 2 && wordlist_is_known_language(row[0]) &&
            wordlist_is_known_language(row[1])) {
            load_one(job, NULL, NULL, TRUE);
        } else if (settings_get_file_languages(job->app->settings, path, &target, &source, &header)) {
            load_one(job, target, source, header);
            g_free(target);
            g_free(source);
        } else {
            ask_languages(job, row);
            g_strfreev(row);
            return;
        }
        g_strfreev(row);
    }
    finish_loading(job, NULL);
}

static void load_paths(App *app, const char *const *paths, guint count)
{
    g_ptr_array_set_size(app->list->words, 0);
    g_ptr_array_set_size(app->all->words, 0);
    g_hash_table_remove_all(app->excluded_source);

    LoadJob *job = g_new0(LoadJob, 1);
    job->app = app;
    job->paths = wordlist_expand_paths(paths, count);
    job->failed = g_ptr_array_new_with_free_func(g_free);
    if (job->paths[0] == NULL) {
        finish_loading(job, "No vocabulary files (.csv, .tsv, .txt, .lst) found.");
        return;
    }
    load_next(job);
}

static void on_files_chosen(GObject *source, GAsyncResult *result, gpointer user_data)
{
    App *app = user_data;
    GListModel *files = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(source), result, NULL);
    if (files == NULL)
        return;

    guint count = g_list_model_get_n_items(files);
    char **paths = g_new0(char *, count + 1);
    for (guint i = 0; i < count; i++) {
        GFile *file = g_list_model_get_item(files, i);
        paths[i] = g_file_get_path(file);
        g_object_unref(file);
    }

    load_paths(app, (const char *const *)paths, count);
    g_strfreev(paths);
    g_object_unref(files);
}

static void refresh_word_label(App *app)
{
    Word *word = wordlist_current(app->list);
    if (word == NULL)
        return;
    char *shown = shown_text(app->mode, word);
    gtk_label_set_text(GTK_LABEL(app->word_label), shown);
    g_free(shown);
}

static void on_script_toggled(GtkCheckButton *check, gpointer user_data)
{
    App *app = user_data;
    if (!gtk_check_button_get_active(check))
        return;

    gboolean traditional = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(check), "traditional"));
    settings_set_traditional(app->settings, traditional);
    word_set_traditional(traditional);
    refresh_word_label(app);
}

static void on_speak_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    speak_current(user_data, TRUE);
}

static gboolean is_shown(const App *app, const char *language)
{
    return !g_hash_table_contains(app->excluded_source, language);
}

/* Before reversing: the shown language, among those ticked, of the most words typed in the
 * current typed language. */
static const char *most_common_typed_shown(const App *app)
{
    GHashTable *counts = g_hash_table_new(NULL, NULL);
    const char *best = NULL;
    guint best_count = 0;
    for (guint i = 0; i < app->all->words->len; i++) {
        const Word *word = g_ptr_array_index(app->all->words, i);
        if (!is_shown(app, word->source_language) || word->target_language != app->typed_language)
            continue;
        guint count = GPOINTER_TO_UINT(g_hash_table_lookup(counts, word->source_language)) + 1;
        g_hash_table_insert(counts, (gpointer)word->source_language, GUINT_TO_POINTER(count));
        if (count > best_count) {
            best = word->source_language;
            best_count = count;
        }
    }
    g_hash_table_unref(counts);
    return best;
}

static void on_reverse_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    /* The typed language becomes the only shown one, and the shown language with the most words
     * becomes the typed one, so that roughly the same words stay selected. */
    const char *shown = app->typed_language;
    const char *typed = most_common_typed_shown(app);
    for (guint i = 0; i < app->all->words->len; i++) {
        Word *word = g_ptr_array_index(app->all->words, i);
        word_reverse(word);
        word_reset_score(word);
        word->tested = FALSE;
    }
    g_hash_table_remove_all(app->excluded_source);
    for (guint i = 0; i < app->all->words->len; i++) {
        const Word *word = g_ptr_array_index(app->all->words, i);
        if (word->source_language != shown)
            g_hash_table_add(app->excluded_source, g_strdup(word->source_language));
    }
    app->typed_language = typed;
    progress_register(app->progress, app->all);
    rebuild_filter_panel(app);
    apply_filter(app);
}

static void on_shuffle_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    wordlist_shuffle(app->list);
    show_current_word(app);
}

static void on_clear_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    Word *word = wordlist_current(app->list);
    if (word == NULL)
        return;
    word_reset_score(word);
    show_score(app);
}

static void on_delete_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    if (app->list->words->len == 0)
        return;
    Word *word = g_ptr_array_steal_index(app->list->words, 0);
    g_ptr_array_remove(app->all->words, word);
    queue_changed(app);
    show_score(app);
    show_current_word(app);
}

static gboolean on_list_key(GtkEventControllerKey *controller, guint keyval, guint keycode,
                            GdkModifierType state, gpointer user_data)
{
    (void)controller;
    (void)keycode;
    (void)state;
    if (keyval != GDK_KEY_Escape)
        return FALSE;
    gtk_window_destroy(GTK_WINDOW(user_data));
    return TRUE;
}

static void on_print_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    GString *text = g_string_new(NULL);

    for (guint i = 0; i < app->list->words->len; i++) {
        Word *word = g_ptr_array_index(app->list->words, i);
        char *pair = format_pair(word);
        g_string_append_printf(text, "%3.0f%% %s\n", word_average_score(word) * 100.0, pair);
        g_free(pair);
    }

    GtkWidget *view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), text->str, -1);
    g_string_free(text, TRUE);

    GtkWidget *scrolled = gtk_scrolled_window_new();
    gtk_widget_set_vexpand(scrolled, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), view);

    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window), "Word list");
    gtk_window_set_default_size(GTK_WINDOW(window), 500, 500);
    gtk_window_set_transient_for(GTK_WINDOW(window), app->window);

    GtkWidget *close = gtk_button_new_with_label("Close");
    gtk_widget_set_halign(close, GTK_ALIGN_END);
    gtk_widget_set_margin_top(close, 6);
    gtk_widget_set_margin_bottom(close, 6);
    gtk_widget_set_margin_end(close, 6);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy), window);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(box), scrolled);
    gtk_box_append(GTK_BOX(box), close);
    gtk_window_set_child(GTK_WINDOW(window), box);

    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_list_key), window);
    gtk_widget_add_controller(window, keys);

    gtk_window_present(GTK_WINDOW(window));
}

static void on_native_toggled(GtkCheckButton *check, gpointer user_data)
{
    App *app = user_data;
    const char *language = g_object_get_data(G_OBJECT(check), "language");
    settings_set_native(app->settings, language, gtk_check_button_get_active(check));
}

static void on_settings_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(box, 18);
    gtk_widget_set_margin_bottom(box, 18);
    gtk_widget_set_margin_start(box, 18);
    gtk_widget_set_margin_end(box, 18);
    gtk_box_append(GTK_BOX(box), gtk_label_new("Native languages (not read out automatically):"));

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 18);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    for (guint i = 0; i < speech_language_count(); i++) {
        const char *name = speech_language_name(i);
        char *label = g_strdup(name);
        label[0] = g_ascii_toupper(label[0]);

        GtkWidget *check = gtk_check_button_new_with_label(label);
        g_free(label);
        g_object_set_data(G_OBJECT(check), "language", (gpointer)name);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(check), settings_is_native(app->settings, name));
        g_signal_connect(check, "toggled", G_CALLBACK(on_native_toggled), app);
        gtk_grid_attach(GTK_GRID(grid), check, (int)(i % 3), (int)(i / 3), 1, 1);
    }
    gtk_box_append(GTK_BOX(box), grid);

    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window), "Settings");
    gtk_window_set_transient_for(GTK_WINDOW(window), app->window);
    gtk_window_set_modal(GTK_WINDOW(window), TRUE);
    gtk_window_set_child(GTK_WINDOW(window), box);

    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_list_key), window);
    gtk_widget_add_controller(window, keys);

    gtk_window_present(GTK_WINDOW(window));
}

static Word *find_word(const App *app, const ProgressItem *item)
{
    for (guint i = 0; i < app->all->words->len; i++) {
        Word *word = g_ptr_array_index(app->all->words, i);
        if (g_strcmp0(word->source_language, item->source_language) == 0 &&
            g_strcmp0(word->target_language, item->target_language) == 0 &&
            g_strcmp0(word->source, item->source) == 0 && g_strcmp0(word->target, item->target) == 0)
            return word;
    }
    return NULL;
}

static void on_progress_edited(gpointer data, const ProgressItem *before, const ProgressItem *after)
{
    App *app = data;
    Word *word = find_word(app, before);
    if (word == NULL)
        return;
    word_set_text(word, after->source, after->target, after->note);
    queue_changed(app);
    refresh_word_label(app);
}

static void on_progress_removed(gpointer data, const ProgressItem *item)
{
    App *app = data;
    Word *word = find_word(app, item);
    if (word == NULL)
        return;

    gboolean was_current = wordlist_current(app->list) == word;
    g_ptr_array_remove(app->list->words, word);
    g_ptr_array_remove(app->all->words, word);
    queue_changed(app);
    show_score(app);
    if (was_current)
        show_current_word(app);
    else
        show_stats(app);
}

/* Makes the word the current one, loading it first and switching the language filter to it if
 * needed. */
static void on_progress_bumped(gpointer data, const ProgressItem *item)
{
    App *app = data;
    Word *word = find_word(app, item);
    if (word == NULL) {
        word = word_new(item->source_language, item->target_language, item->source, item->target,
                        item->note);
        g_ptr_array_add(app->all->words, word);
        rebuild_filter_panel(app);
    }
    if (!passes_filter(app, word)) {
        app->typed_language = word->target_language;
        g_hash_table_remove(app->excluded_source, word->source_language);
        rebuild_filter_panel(app);
        apply_filter(app);
    }

    g_ptr_array_remove(app->list->words, word);
    g_ptr_array_insert(app->list->words, 0, word);
    queue_changed(app);
    show_score(app);
    show_current_word(app);
}

static void on_editor_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    ProgressEditorHooks hooks = {on_progress_edited, on_progress_removed, on_progress_bumped, app};
    progress_editor_open(app->window, app->progress, &hooks);
}

static void on_stats_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    progress_flush(app->progress);
    progress_stats_open(app->window, app->progress, app->list);
}

static gboolean on_save_timer(gpointer user_data)
{
    App *app = user_data;
    progress_flush(app->progress);
    return G_SOURCE_CONTINUE;
}

static GtkWidget *add_button(GtkWidget *box, const char *label, GCallback callback, App *app)
{
    GtkWidget *button = gtk_button_new_with_label(label);
    g_signal_connect(button, "clicked", callback, app);
    gtk_box_append(GTK_BOX(box), button);
    return button;
}

static void on_open_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Open vocabulary files");
    gtk_file_dialog_open_multiple(dialog, app->window, NULL, on_files_chosen, app);
    g_object_unref(dialog);
}

static void on_folder_chosen(GObject *source, GAsyncResult *result, gpointer user_data)
{
    GFile *folder = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, NULL);
    if (folder == NULL)
        return;

    char *path = g_file_get_path(folder);
    const char *paths[] = {path};
    load_paths(user_data, paths, 1);
    g_free(path);
    g_object_unref(folder);
}

static void on_open_folder_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    App *app = user_data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, "Open a folder of vocabulary files");
    gtk_file_dialog_select_folder(dialog, app->window, NULL, on_folder_chosen, app);
    g_object_unref(dialog);
}

static void app_free(gpointer data)
{
    App *app = data;
    if (app->save_timer != 0)
        g_source_remove(app->save_timer);
    if (app->stats_idle != 0)
        g_source_remove(app->stats_idle);
    wordlist_free(app->list);
    wordlist_free(app->all);
    g_hash_table_unref(app->excluded_source);
    g_hash_table_unref(app->session_words);
    queue_changed(app);
    progress_free(app->progress);
    settings_free(app->settings);
    g_free(app);
}

static App *build_window(GtkApplication *gtk_app)
{
    App *app = g_new0(App, 1);
    app->list = wordlist_new();
    g_ptr_array_unref(app->list->words);
    app->list->words = g_ptr_array_new();
    app->all = wordlist_new();
    app->excluded_source = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    app->session_words = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)word_free);
    app->progress = progress_new();
    app->save_timer = g_timeout_add_seconds(30, on_save_timer, app);
    app->settings = settings_new();
    word_set_traditional(settings_get_traditional(app->settings));

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, style_sheet);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    app->window = GTK_WINDOW(gtk_application_window_new(gtk_app));
    gtk_window_set_title(app->window, "yasvt-gui");
    gtk_window_set_default_size(app->window, 640, 360);
    g_object_set_data_full(G_OBJECT(app->window), "app", app, app_free);

    GtkWidget *open_button = gtk_button_new_with_label("Open…");
    g_signal_connect(open_button, "clicked", G_CALLBACK(on_open_clicked), app);
    GtkWidget *folder_button = gtk_button_new_with_label("Open folder…");
    g_signal_connect(folder_button, "clicked", G_CALLBACK(on_open_folder_clicked), app);
    GtkWidget *header = gtk_header_bar_new();
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), open_button);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(header), folder_button);
    GtkWidget *settings_button = gtk_button_new_with_label("Settings");
    g_signal_connect(settings_button, "clicked", G_CALLBACK(on_settings_clicked), app);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), settings_button);
    GtkWidget *editor_button = gtk_button_new_with_label("Edit progress");
    g_signal_connect(editor_button, "clicked", G_CALLBACK(on_editor_clicked), app);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), editor_button);
    GtkWidget *stats_button = gtk_button_new_with_label("Statistics");
    g_signal_connect(stats_button, "clicked", G_CALLBACK(on_stats_clicked), app);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(header), stats_button);
    gtk_window_set_titlebar(app->window, header);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(box, 24);
    gtk_widget_set_margin_bottom(box, 24);
    gtk_widget_set_margin_start(box, 24);
    gtk_widget_set_margin_end(box, 24);

    GtkWidget *modes = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(modes, 24);
    gtk_widget_set_margin_bottom(modes, 24);
    gtk_box_append(GTK_BOX(modes), stats_panel(app));
    gtk_box_append(GTK_BOX(modes), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(modes), gtk_label_new("Test modes"));
    for (int i = 0; i < MODE_COUNT; i++) {
        app->mode_check[i] = gtk_check_button_new_with_label(mode_labels[i]);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(app->mode_check[i]), i == MODE_TRANSLATE);
        gtk_box_append(GTK_BOX(modes), app->mode_check[i]);
    }

    gtk_box_append(GTK_BOX(modes), gtk_label_new("Chinese characters"));
    GtkWidget *simplified = gtk_check_button_new_with_label("Simplified");
    GtkWidget *traditional = gtk_check_button_new_with_label("Traditional");
    gtk_check_button_set_group(GTK_CHECK_BUTTON(traditional), GTK_CHECK_BUTTON(simplified));
    g_object_set_data(G_OBJECT(traditional), "traditional", GINT_TO_POINTER(1));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(settings_get_traditional(app->settings) ? traditional
                                                                                      : simplified),
                                TRUE);
    g_signal_connect(simplified, "toggled", G_CALLBACK(on_script_toggled), app);
    g_signal_connect(traditional, "toggled", G_CALLBACK(on_script_toggled), app);
    gtk_box_append(GTK_BOX(modes), simplified);
    gtk_box_append(GTK_BOX(modes), traditional);

    /* At the bottom: the number of words selected and how their in-session scores are spread. */
    GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(spacer, TRUE);
    gtk_box_append(GTK_BOX(modes), spacer);
    gtk_box_append(GTK_BOX(modes), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    app->selected_label = gtk_label_new(NULL);
    gtk_widget_add_css_class(app->selected_label, "selected-count");
    gtk_widget_add_css_class(app->selected_label, "numeric");
    gtk_widget_set_tooltip_text(app->selected_label,
                                "Words being practised now, after the language filter");
    gtk_box_append(GTK_BOX(modes), app->selected_label);
    GtkWidget *selected_caption = gtk_label_new("words selected");
    gtk_widget_add_css_class(selected_caption, "dim-label");
    gtk_box_append(GTK_BOX(modes), selected_caption);
    app->score_chart = gtk_drawing_area_new();
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(app->score_chart), 9 * 18);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(app->score_chart), draw_score_chart, app, NULL);
    gtk_widget_set_margin_top(app->score_chart, 6);
    gtk_widget_set_tooltip_text(app->score_chart,
                                "Selected words by in-session score: correct of the last 8 answers, "
                                "starting from your saved results. Words at 8/8 have gone to the "
                                "back of the queue.");
    gtk_box_append(GTK_BOX(modes), app->score_chart);

    /* Shown flag → typed flag, and a coloured badge for the kind of exercise. */
    app->source_flag = flag_new(72);
    app->target_flag = flag_new(72);
    GtkWidget *arrow = gtk_image_new_from_icon_name("go-next-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(arrow), 32);
    app->mode_badge = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(app->mode_badge, "mode-badge");
    gtk_widget_set_valign(app->mode_badge, GTK_ALIGN_CENTER);
    for (int i = 0; i < 2; i++) {
        app->mode_icon[i] = gtk_image_new();
        gtk_image_set_pixel_size(GTK_IMAGE(app->mode_icon[i]), 32);
        gtk_box_append(GTK_BOX(app->mode_badge), app->mode_icon[i]);
    }
    app->mode_name = gtk_label_new(NULL);
    gtk_box_append(GTK_BOX(app->mode_badge), app->mode_name);
    app->direction_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_halign(app->direction_box, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(app->direction_box), app->source_flag);
    gtk_box_append(GTK_BOX(app->direction_box), arrow);
    gtk_box_append(GTK_BOX(app->direction_box), app->target_flag);
    gtk_widget_set_margin_start(app->mode_badge, 24);
    gtk_box_append(GTK_BOX(app->direction_box), app->mode_badge);

    app->prompt_label = gtk_label_new(NULL);
    gtk_widget_add_css_class(app->prompt_label, "prompt");

    app->word_label = gtk_label_new(NULL);
    gtk_widget_set_vexpand(app->word_label, TRUE);
    gtk_label_set_wrap(GTK_LABEL(app->word_label), TRUE);
    PangoAttrList *attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_scale_new(4.0));
    pango_attr_list_insert(attrs, pango_attr_weight_new(PANGO_WEIGHT_BOLD));
    gtk_label_set_attributes(GTK_LABEL(app->word_label), attrs);
    pango_attr_list_unref(attrs);

    /* The typed language's flag next to where you type. */
    app->entry_flag = flag_new(44);
    app->entry = gtk_entry_new();
    gtk_widget_add_css_class(app->entry, "answer");
    gtk_widget_set_hexpand(app->entry, TRUE);
    g_signal_connect(app->entry, "activate", G_CALLBACK(on_answer), app);
    GtkWidget *answer_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_box_append(GTK_BOX(answer_row), app->entry_flag);
    gtk_box_append(GTK_BOX(answer_row), app->entry);

    app->feedback_label = gtk_label_new(NULL);
    gtk_label_set_wrap(GTK_LABEL(app->feedback_label), TRUE);
    gtk_widget_add_css_class(app->feedback_label, "feedback");
    app->score_label = gtk_label_new(NULL);
    gtk_widget_add_css_class(app->score_label, "score");

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(buttons, GTK_ALIGN_CENTER);
    add_button(buttons, "Speak", G_CALLBACK(on_speak_clicked), app);
    add_button(buttons, "Reverse", G_CALLBACK(on_reverse_clicked), app);
    add_button(buttons, "Shuffle", G_CALLBACK(on_shuffle_clicked), app);
    add_button(buttons, "Print list", G_CALLBACK(on_print_clicked), app);
    add_button(buttons, "Clear score", G_CALLBACK(on_clear_clicked), app);
    add_button(buttons, "Delete word", G_CALLBACK(on_delete_clicked), app);

    gtk_box_append(GTK_BOX(box), app->direction_box);
    gtk_box_append(GTK_BOX(box), app->prompt_label);
    gtk_box_append(GTK_BOX(box), app->word_label);
    gtk_box_append(GTK_BOX(box), answer_row);
    gtk_box_append(GTK_BOX(box), app->feedback_label);
    gtk_box_append(GTK_BOX(box), app->score_label);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_widget_set_hexpand(box, TRUE);

    GtkWidget *filters = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(filters, 24);
    gtk_widget_set_margin_bottom(filters, 24);
    gtk_widget_set_margin_start(filters, 18);
    gtk_box_append(GTK_BOX(filters), gtk_label_new("Shown language"));
    app->source_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_box_append(GTK_BOX(filters), app->source_box);
    gtk_box_append(GTK_BOX(filters), gtk_label_new("Typed language"));
    app->target_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_box_append(GTK_BOX(filters), app->target_box);

    GtkWidget *filters_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(filters_scroll), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(filters_scroll), TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(filters_scroll), filters);

    GtkWidget *layout = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_end(layout, 24);
    gtk_box_append(GTK_BOX(layout), filters_scroll);
    gtk_box_append(GTK_BOX(layout), box);
    gtk_box_append(GTK_BOX(layout), modes);
    gtk_window_set_child(app->window, layout);

    show_score(app);
    show_current_word(app);
    gtk_window_present(app->window);
    return app;
}

static void on_activate(GApplication *gtk_app, gpointer user_data)
{
    (void)user_data;
    App *app = build_window(GTK_APPLICATION(gtk_app));

    if (progress_load_words(app->progress, app->all) == 0)
        return;
    rebuild_filter_panel(app);
    char *message = g_strdup_printf("Loaded %u words from your progress. Open a file to use a different set.",
                                    app->all->words->len);
    gtk_label_set_text(GTK_LABEL(app->feedback_label), message);
    g_free(message);
    apply_filter(app);
}

static void on_open(GApplication *gtk_app, GFile **files, gint n_files, const char *hint,
                    gpointer user_data)
{
    (void)hint;
    (void)user_data;
    App *app = build_window(GTK_APPLICATION(gtk_app));

    char **paths = g_new0(char *, (gsize)n_files + 1);
    for (gint i = 0; i < n_files; i++)
        paths[i] = g_file_get_path(files[i]);
    load_paths(app, (const char *const *)paths, (guint)n_files);
    g_strfreev(paths);
}

static gint on_local_options(GApplication *gtk_app, GVariantDict *options, gpointer user_data)
{
    (void)gtk_app;
    (void)user_data;
    g_variant_dict_lookup(options, "start", "i", &range_start);
    g_variant_dict_lookup(options, "number", "i", &range_number);
    g_variant_dict_lookup(options, "reverse", "i", &reverse_percent);
    g_variant_dict_lookup(options, "other", "i", &other_percent);
    g_variant_dict_lookup(options, "new", "i", &new_percent);

    if (reverse_percent < 0 || other_percent < 0 || new_percent < 0 ||
        reverse_percent + other_percent + new_percent > 100) {
        g_printerr("--reverse, --other and --new must be at least 0 and add up to at most 100\n");
        return 1;
    }
    if (range_start < 1) {
        g_printerr("--start must be at least 1\n");
        return 1;
    }
    return -1;
}

int gui_run(int argc, char **argv)
{
    GtkApplication *app = gtk_application_new("org.yasvt.gui", G_APPLICATION_HANDLES_OPEN);

    const GOptionEntry entries[] = {
        {"start", 's', 0, G_OPTION_ARG_INT, NULL, "First word to use, counted from 1 (default 1)", "N"},
        {"number", 'n', 0, G_OPTION_ARG_INT, NULL, "Number of words to use (default: all)", "N"},
        {"reverse", 'R', 0, G_OPTION_ARG_INT, NULL,
         "Percentage of words practised only in the other direction in the initial order (default 25)", "PCT"},
        {"other", 'O', 0, G_OPTION_ARG_INT, NULL,
         "Percentage of words practised only with another language in the initial order (default 20)", "PCT"},
        {"new", 'N', 0, G_OPTION_ARG_INT, NULL, "Percentage of new words in the initial order (default 25)", "PCT"},
        {NULL, 0, 0, 0, NULL, NULL, NULL},
    };
    g_application_add_main_option_entries(G_APPLICATION(app), entries);
    g_signal_connect(app, "handle-local-options", G_CALLBACK(on_local_options), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
