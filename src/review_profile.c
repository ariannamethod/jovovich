#define _XOPEN_SOURCE 700
#include "review_profile.h"
#include "report_json.h"
#include <limits.h>

#define PROFILE_LIMIT 65536u

void jov_profile_free(jov_review_profile *p) {
    for (int i = 0; i < p->argc; i++) free(p->argv[i]);
    free(p->json);
    *p = (jov_review_profile){0};
}

static int push(jov_review_profile *p, const char *s) {
    if (!s || p->argc >= (int)(sizeof(p->argv) / sizeof(*p->argv)) - 1) return 1;
    char *copy = strdup(s);
    if (!copy) return 1;
    p->argv[p->argc++] = copy;
    return 0;
}

/* Reject misspelled options instead of silently running different settings. */
static int keys(const char *obj, const char *const allowed[]) {
    if (!obj || *obj != '{') return 1;
    int bad = 0;
    for (const char *k = nj_first(obj, &bad); k && !bad;) {
        int known = 0;
        for (int i = 0; allowed[i]; i++) if (nj_is(k, allowed[i])) known = 1;
        if (!known) return 1;
        const char *v = nj_value(k, &bad);
        if (!v) return 1;
        k = nj_next(v, '}', &bad);
    }
    return bad;
}

static char *string(const char *obj, const char *key) {
    char *s = nj_string(nj_get(obj, key));
    if (s && !*s) { free(s); s = NULL; }
    return s;
}

static int field(jov_review_profile *p, const char *obj, const char *key, const char *dir) {
    char *s = string(obj, key), *resolved = NULL;
    if (s && dir && s[0] != '/') {
        size_t n = strlen(dir) + strlen(s) + 2;
        resolved = malloc(n);
        if (resolved) snprintf(resolved, n, "%s/%s", dir, s);
    }
    int bad = !s || (dir && s[0] != '/' && !resolved) || push(p, resolved ? resolved : s);
    free(resolved); free(s);
    return bad;
}

static int number(const char *obj, const char *key, long long lo, long long hi, long long *n) {
    return nj_int(nj_get(obj, key), n) || *n < lo || *n > hi;
}

static int numeric_arg(jov_review_profile *p, long long n) {
    char text[32]; snprintf(text, sizeof(text), "%lld", n);
    return push(p, text);
}

int jov_profile_expand(jov_review_profile *p, int argc, char **argv) {
    *p = (jov_review_profile){0};
    if (argc < 5) return 1;
    char *file = realpath(argv[2], NULL);
    FILE *in = file ? fopen(file, "rb") : NULL;
    int bad = 1;
    if (!in) goto done;
    p->json = malloc(PROFILE_LIMIT + 1);
    if (!p->json) { fclose(in); goto done; }
    size_t n = fread(p->json, 1, PROFILE_LIMIT + 1, in);
    int invalid = ferror(in) || n > PROFILE_LIMIT || memchr(p->json, 0, n);
    if (fclose(in)) invalid = 1;
    if (invalid) goto done;
    p->json[n] = 0;
    const char *end = report_json_end(p->json, 0), *obj = nj_ws(p->json);
    const char *root_keys[] = {"schema", "repository", "checkout", "memory", "model", "tokenizer", "rule", "probes", "visual_memory", NULL};
    const char *rule_keys[] = {"key", "path", "first", "last", NULL};
    const char *probe_keys[] = {"file", "driver", "mode", NULL};
    if (!end || *nj_ws(end) || keys(obj, root_keys) ||
        !nj_is(nj_get(obj, "schema"), "jovovich.repository-profile/1")) goto done;
    const char *rule = nj_get(obj, "rule");
    long long first, last;
    if (keys(rule, rule_keys) || number(rule, "first", 1, INT_MAX, &first) ||
        number(rule, "last", first, INT_MAX, &last)) goto done;
    char *rule_path = string(rule, "path");
    if (!rule_path) goto done;
    free(rule_path);
    /* Resolve filesystem paths from the actual profile, including symlinks.
     * Git paths (rule and probe file) keep their exact bytes. */
    char *slash = strrchr(file, '/');
    if (!slash) goto done;
    if (slash == file) slash[1] = 0; else *slash = 0;
    if (push(p, argv[0]) || field(p, obj, "checkout", file) || field(p, obj, "repository", NULL) ||
        push(p, argv[3]) || field(p, obj, "memory", file) || field(p, rule, "key", NULL) ||
        field(p, obj, "model", file) || field(p, obj, "tokenizer", file) || push(p, argv[4])) goto done;
    const char *probes[JOV_BATCH_MAX_FILES];
    char *names[JOV_BATCH_MAX_FILES] = {0};
    int count = 0, parse_bad = 0, selected[JOV_BATCH_MAX_FILES] = {0};
    const char *list = nj_get(obj, "probes");
    if (list && *list != '[') goto done;
    for (const char *v = list ? nj_first(list, &parse_bad) : NULL; v && !parse_bad; v = nj_next(v, ']', &parse_bad)) {
        long long mode;
        if (count == JOV_BATCH_MAX_FILES || keys(v, probe_keys) ||
            number(v, "mode", INT_MIN, INT_MAX, &mode)) { parse_bad = 1; break; }
        char *name = string(v, "file"), *driver = string(v, "driver");
        if (!name || !driver) parse_bad = 1;
        for (int i = 0; name && i < count; i++) if (!strcmp(name, names[i])) parse_bad = 1;
        free(driver);
        if (parse_bad) { free(name); break; }
        probes[count] = v; names[count++] = name;
    }
    const char *visual = nj_get(obj, "visual_memory");
    char *visual_name = visual ? string(obj, "visual_memory") : NULL;
    if (visual && !visual_name) parse_bad = 1;
    free(visual_name);
    int remembered = 0, with_visual = 0;
    for (int i = 5; i < argc && !parse_bad; i++) {
        if (!strcmp(argv[i], "--remember") && !remembered++) {
            parse_bad = push(p, "--remember") || field(p, rule, "path", NULL) ||
                        numeric_arg(p, first) || numeric_arg(p, last);
        } else if (!strcmp(argv[i], "--with-visual") && !with_visual++ && i + 1 < argc && visual) {
            parse_bad = push(p, "--with-visual") || field(p, obj, "visual_memory", file) || push(p, argv[++i]);
        } else if (!strcmp(argv[i], "--probe") && i + 1 < argc) {
            const char *name = argv[++i];
            int found = -1;
            for (int j = 0; j < count; j++) if (!strcmp(names[j], name)) found = j;
            if (found < 0 || selected[found]++) { parse_bad = 1; break; }
            long long mode;
            parse_bad = number(probes[found], "mode", INT_MIN, INT_MAX, &mode) ||
                        push(p, "--probe") || push(p, name) || field(p, probes[found], "driver", file) || numeric_arg(p, mode);
        } else parse_bad = 1;
    }
    for (int i = 0; i < count; i++) free(names[i]);
    bad = parse_bad;
done:
    free(file);
    if (bad) jov_profile_free(p);
    return bad;
}
