#define _XOPEN_SOURCE 700
#include "review_profile.h"
#include "report_json.h"
#include "git_snapshot.h"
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

static int read_rule(jov_profile_rule *rules, int i, const char *obj) {
    const char *allowed[] = {"scope", "key", "path", "first", "last", NULL};
    jov_profile_rule *r = rules + i;
    if (keys(obj, allowed + !i)) return 1;
    if (i) r->scope = string(obj, "scope");
    r->key = string(obj, "key");
    r->path = string(obj, "path");
    if ((i && !jov_git_path_valid(r->scope, 1)) || !jov_fact_name_valid(r->key) ||
        !jov_git_path_valid(r->path, 0) || number(obj, "first", 1, INT_MAX, &r->first) ||
        number(obj, "last", r->first, INT_MAX, &r->last)) return 1;
    for (int j = 0; j < i; j++) {
        const jov_profile_rule *other = rules + j;
        if (j && !strcmp(r->scope, other->scope)) return 1;
        if (!strcmp(r->key, other->key) && (strcmp(r->path, other->path) ||
            r->first != other->first || r->last != other->last)) return 1;
    }
    return 0;
}

jov_profile_rule *jov_match_rule(jov_profile_rule *rules, int count, const char *path) {
    jov_profile_rule *best = rules; /* The unscoped rule is the fallback. */
    size_t longest = 0;
    for (int i = 1; i < count; i++) {
        const char *scope = rules[i].scope;
        size_t n = strlen(scope);
        if (!strcmp(scope, path)) return rules + i;
        if (scope[n - 1] == '/' && n > longest && !strncmp(scope, path, n)) {
            best = rules + i;
            longest = n;
        }
    }
    return best;
}

/* Slot zero is the caller's validated fallback. */
int jov_rules_read(jov_profile_rule *rules, const char *list, int *count) {
    int bad = 0;
    *count = 1;
    if (!list || *list != '[') return 1;
    for (const char *v = nj_first(list, &bad); v && !bad; v = nj_next(v, ']', &bad)) {
        if (*count > JOV_BATCH_MAX_FILES || read_rule(rules, *count, v)) return 1;
        (*count)++;
    }
    return bad;
}

void jov_rules_free(jov_profile_rule *rules) {
    for (int i = 0; i <= JOV_BATCH_MAX_FILES; i++) {
        free(rules[i].scope); free(rules[i].key); free(rules[i].path);
    }
}

int jov_profile_select_rule(jov_review_profile *profile, const char *repo, const char *base,
                            const char *head, char **key, char **source) {
    const char *obj = nj_ws(profile->json), *list = nj_get(obj, "scoped_rules");
    if (!list) return 0;
    jov_profile_rule rules[1 + JOV_BATCH_MAX_FILES] = {0}, *selected = NULL;
    char *snapshot = NULL, *paths = NULL;
    size_t bytes = 0;
    int count, rc = 1;
    if (!source || read_rule(rules, 0, nj_get(obj, "rule")) ||
        jov_rules_read(rules, list, &count)) goto invalid;
    if (jov_git_snapshot(repo, base, &snapshot) ||
        !(paths = jov_git_changed_paths(snapshot, base, head, &bytes))) {
        fputs("Cannot select a rule from the Git diff.\n", stderr);
        goto done;
    }
    for (size_t at = 0; at < bytes; at += strlen(paths + at) + 1) {
        jov_profile_rule *r = jov_match_rule(rules, count, paths + at);
        if (selected && strcmp(selected->key, r->key)) {
            /* Keep the original fallback and the literal selectors in the
             * saved command. Pack resolves them against its own Git listing. */
            const char *end = report_json_end(list, 0);
            char *map = end ? strndup(list, (size_t)(end-list)) : NULL;
            rc = !map || push(profile, "--scoped-rules") || push(profile, map);
            if (!rc) profile->scopes = profile->argv[profile->argc-1];
            free(map);
            goto done;
        }
        selected = r;
    }
    /* Save the resolved command before packing. Resume uses these same four
     * arguments even when the original profile has since changed. */
    if (selected && selected != rules) {
        char first[32], last[32];
        snprintf(first, sizeof(first), "%lld", selected->first);
        snprintf(last, sizeof(last), "%lld", selected->last);
        free(*key); *key = selected->key; selected->key = NULL;
        free(source[0]); source[0] = selected->path; selected->path = NULL;
        free(source[1]); source[1] = strdup(first);
        free(source[2]); source[2] = strdup(last);
        if (!source[1] || !source[2]) goto done;
    }
    rc = 0;
    goto done;
invalid:
    fputs("Invalid scoped rule or conflicting definition.\n", stderr);
done:
    jov_rules_free(rules);
    free(paths);
    return jov_remove_git_snapshot(snapshot) || rc;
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
    const char *root_keys[] = {"schema", "repository", "checkout", "memory", "model", "tokenizer", "rule", "scoped_rules", "probes", "visual_memory", NULL};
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
    if (!parse_bad && !remembered && nj_get(obj, "scoped_rules"))
        parse_bad = push(p, "--require-rule") || field(p, rule, "path", NULL) ||
                    numeric_arg(p, first) || numeric_arg(p, last);
    bad = parse_bad;
done:
    free(file);
    if (bad) jov_profile_free(p);
    return bad;
}
