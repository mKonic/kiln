/* kiln bridge in C: NoteStore, which Kotlin calls, and Platform, which Kotlin implements
 * (src/main/kotlin/.../Bridge.kt declares both; tools/gen-jvm writes kiln_bridge_c.h from it). */
#include <kiln/kiln_m3.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kiln_bridge_c.h"

#define MAX_NOTES 64
#define MAX_TAGS 8

/* Kotlin calls from any thread. */
static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static bridge_note g_notes[MAX_NOTES];
static size_t g_count;
static int64_t g_next = 1;
static int32_t g_cancelled;

static void free_note(bridge_note* n) {
    for (size_t i = 0; i < n->tags.count; ++i) free((void*)n->tags.items[i]);
    free((void*)n->tags.items);
    free((void*)n->title);
    free((void*)n->body);
}

static void language(void* user, bridge_answer* answer) { (void)user; bridge_note_store_language_answer(answer, "C"); }
static void add(void* user, const char* title, bridge_list_text tags, const char* body, bridge_answer* answer) {
    (void)user;
    pthread_mutex_lock(&g_mutex);
    if (g_count == MAX_NOTES || tags.count > MAX_TAGS) {
        pthread_mutex_unlock(&g_mutex);
        bridge_answer_fail(answer, "too many");
        return;
    }
    const char** kept = calloc(tags.count + 1, sizeof *kept);
    for (size_t i = 0; i < tags.count; ++i) kept[i] = strdup(tags.items[i]);
    bridge_note* n = &g_notes[g_count++];
    *n = (bridge_note){ .id = g_next++, .title = strdup(title), .tags = { kept, tags.count }, .body = body ? strdup(body) : NULL };
    const int64_t id = n->id;
    pthread_mutex_unlock(&g_mutex);
    bridge_note_store_add_answer(answer, id);
}
static void find(void* user, int64_t id, bridge_answer* answer) {
    (void)user;
    const bridge_note* found = NULL;
    pthread_mutex_lock(&g_mutex);
    for (size_t i = 0; i < g_count; ++i) if (g_notes[i].id == id) found = &g_notes[i];
    bridge_note_store_find_answer(answer, found);   /* copied here */
    pthread_mutex_unlock(&g_mutex);
}
static void all(void* user, bridge_answer* answer) {
    (void)user;
    pthread_mutex_lock(&g_mutex);
    bridge_note_store_all_answer(answer, (bridge_list_note){ g_notes, g_count });
    pthread_mutex_unlock(&g_mutex);
}
static void remove_note(void* user, int64_t id, bridge_answer* answer) {
    (void)user;
    bool found = false;
    pthread_mutex_lock(&g_mutex);
    for (size_t i = 0; i < g_count && !found; ++i) {
        if (g_notes[i].id != id) continue;
        free_note(&g_notes[i]);
        memmove(&g_notes[i], &g_notes[i + 1], (--g_count - i) * sizeof *g_notes);
        found = true;
    }
    pthread_mutex_unlock(&g_mutex);
    if (!found) bridge_answer_fail(answer, "no note of this id");
}
static void clear(void* user, bridge_answer* answer) {
    (void)user, (void)answer;
    pthread_mutex_lock(&g_mutex);
    while (g_count) free_note(&g_notes[--g_count]);
    pthread_mutex_unlock(&g_mutex);
}

/* A suspend function: the answer comes from a task, a while later. */
typedef struct { bridge_answer* answer; int64_t delay_ms, task; } Summarizing;
static int by_tag(const void* a, const void* b) { return strcmp(((const bridge_tag_count*)a)->tag, ((const bridge_tag_count*)b)->tag); }
static void summarized(void* user, kiln_task* task) {
    (void)task;
    Summarizing* s = user;
    bridge_tag_count tags[MAX_NOTES * MAX_TAGS];
    bridge_summary out = { .tags.items = tags };
    pthread_mutex_lock(&g_mutex);
    out.count = (int32_t)g_count;
    out.mood = g_count < 5 ? BRIDGE_MOOD_CALM : BRIDGE_MOOD_BUSY;
    for (size_t i = 0; i < g_count; ++i) {
        if (!out.longest || strlen(g_notes[i].title) > strlen(out.longest->title)) out.longest = &g_notes[i];
        for (size_t t = 0; t < g_notes[i].tags.count; ++t) {
            size_t at = 0;
            while (at < out.tags.count && strcmp(tags[at].tag, g_notes[i].tags.items[t])) ++at;
            if (at == out.tags.count) tags[out.tags.count++] = (bridge_tag_count){ g_notes[i].tags.items[t], 0 };
            ++tags[at].count;
        }
    }
    qsort(tags, out.tags.count, sizeof *tags, by_tag);
    bridge_note_store_summarize_answer(s->answer, &out);
    pthread_mutex_unlock(&g_mutex);
    free(s);
}
static void wait_to_summarize(void* user, kiln_task* task) { kiln_task_delay(task, ((Summarizing*)user)->delay_ms, (kiln_fn_task){ summarized, user, NULL }); }
static void stop_summarizing(void* user) {
    Summarizing* s = user;
    ++g_cancelled;
    kiln_task_stop(s->task);
    bridge_answer_fail(s->answer, "cancelled");   /* nobody waits, but the answer is still owed */
    free(s);
}
static void summarize(void* user, int64_t delay_ms, bridge_answer* answer) {
    (void)user;
    Summarizing* s = malloc(sizeof *s);
    *s = (Summarizing){ .answer = answer, .delay_ms = delay_ms };
    bridge_answer_on_cancel(answer, stop_summarizing, s);
    s->task = kiln_task_start((kiln_fn_task){ wait_to_summarize, s, NULL });
}
static void cancelled_summaries(void* user, bridge_answer* answer) { (void)user; bridge_note_store_cancelled_summaries_answer(answer, g_cancelled); }
static void relay_failure(void* user, const char* message, bridge_answer* answer) {
    (void)user;
    if (!bridge_platform_fail(message)) bridge_answer_fail(answer, bridge_error());
}

/* C calling Kotlin: 8 checks (SelfTest counts them), the failed ones given back. */
typedef struct {
    bridge_answer* answer;
    const char* failed[8];
    size_t count;
    char device[128], there[128];
    int64_t forever;
    int32_t before;
} Checks;
static void check(Checks* c, const char* name, bool ok) { if (!ok) c->failed[c->count++] = name; }
static void ask_there(void* user) {
    Checks* c = user;
    const char* name = NULL;
    if (bridge_platform_device_name(&name)) snprintf(c->there, sizeof c->there, "%s", name);
}
static void finish(void* user) {
    Checks* c = user;
    check(c, "device_name from another thread", !strcmp(c->device, c->there));
    bridge_note_store_check_platform_answer(c->answer, (bridge_list_text){ c->failed, c->count });
    free(c);
}
static void pinged(void* user, const char* error) {
    check(user, "ping", !error);
    kiln_background_start(KILN_FN(ask_there, user), KILN_FN(finish, user));
}
static void after_stop(void* user, kiln_task* task) {
    (void)task;
    Checks* c = user;
    int32_t now = 0;
    check(c, "a stopped fetch cancels the Kotlin coroutine", bridge_platform_cancelled_fetches(&now) && now == c->before + 1);
    bridge_platform_ping(pinged, c);
}
static void stop_fetch(void* user, kiln_task* task) {
    bridge_stop(((Checks*)user)->forever);
    kiln_task_delay(task, 200, (kiln_fn_task){ after_stop, user, NULL });
}
static void wait_a_little(void* user, kiln_task* task) { kiln_task_delay(task, 50, (kiln_fn_task){ stop_fetch, user, NULL }); }
static void fetched(void* user, const char* error, bridge_bytes b) {
    Checks* c = user;
    const char* sent = "h\xC3\xA9llo";
    check(c, "fetch", !error && b.count == strlen(sent) && !memcmp(b.items, sent, b.count));
    bridge_platform_cancelled_fetches(&c->before);
    c->forever = bridge_platform_fetch("never", 60000, NULL, NULL);
    kiln_task_start((kiln_fn_task){ wait_a_little, c, NULL });
}
static void check_platform(void* user, bridge_answer* answer) {
    (void)user;
    Checks* c = calloc(1, sizeof *c);
    c->answer = answer;
    if (!bridge_platform_is_registered()) {
        check(c, "Platform is registered", false);
        bridge_note_store_check_platform_answer(answer, (bridge_list_text){ c->failed, c->count });
        free(c);
        return;
    }
    const char* device = NULL;
    check(c, "device_name", bridge_platform_device_name(&device) && *device);
    if (device) snprintf(c->device, sizeof c->device, "%s", device);
    const double values[] = { 1.5, -2 };
    bridge_list_f64 scaled = { 0 };
    check(c, "scale", bridge_platform_scale((bridge_list_f64){ values, 2 }, 2, &scaled) && scaled.count == 2 && scaled.items[0] == 3 && scaled.items[1] == -4);
    check(c, "fail is an error", !bridge_platform_fail("boom") && strstr(bridge_error(), "IllegalStateException") && strstr(bridge_error(), "boom"));
    bridge_platform_fetch("h\xC3\xA9llo", 10, fetched, c);
}

void bridge_make_note_store(bridge_note_store* f) {
    *f = (bridge_note_store){ .language = language, .add = add, .find = find, .all = all, .remove = remove_note, .clear = clear,
                              .summarize = summarize, .cancelled_summaries = cancelled_summaries, .relay_failure = relay_failure,
                              .check_platform = check_platform };
}

static void notes(void* user) {
    (void)user;
    char line[256];
    const char* device = NULL;
    snprintf(line, sizeof line, "Device (from Kotlin): %s", bridge_platform_device_name(&device) ? device : bridge_error());
    kiln_m3_text(KILN_HERE, line, NULL, NULL);
    kiln_m3_text(KILN_HERE, "Notes in C, added from Kotlin:", NULL, NULL);
    pthread_mutex_lock(&g_mutex);
    for (size_t i = 0; i < g_count; ++i) kiln_m3_text(kiln_key_at(__FILE__, __LINE__, g_notes[i].id), g_notes[i].title, NULL, NULL);
    pthread_mutex_unlock(&g_mutex);
}
static void screen(void* user) {
    (void)user;
    kiln_column(KILN_HERE, kiln_mod_padding(kiln_mod_system_bars_padding(NULL), 16, 16, 16, 16), NULL, KILN_FN(notes, NULL));
}
static void themed(void* user) { (void)user; kiln_m3_material_theme(KILN_HERE, NULL, KILN_FN(screen, NULL)); }

void kiln_main(kiln_app* app) { kiln_app_set_content(app, KILN_FN(themed, NULL)); }
