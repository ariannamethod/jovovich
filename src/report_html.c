#define _POSIX_C_SOURCE 200809L
#include "report_html.h"
#include "report_json.h"
#include "report_style.h"
#include <math.h>
#include <strings.h>

#define FILES 64
typedef struct {
    const char *row, *signature, *execution, *rule_fact;
    char *file, *rule, *diff;
    double concern, clean;
    int flagged, visual;
} file_view;

static int equal(const char *value, const char *s) {
    char *v = nj_string(value);
    int same = v && s && !strcmp(v, s);
    free(v); return same;
}
static int document(const char *s) {
    const char *end = s ? report_json_end(s, 0) : NULL;
    return end && *nj_ws(s) == '{' && !*nj_ws(end);
}
static int array(const char *value, const char *items[], int max) {
    if (!value) return 0;
    if (*nj_ws(value) != '[') return -1;
    int bad = 0, count = 0;
    for (const char *v = nj_first(value, &bad); v; v = nj_next(v, ']', &bad)) {
        if (count == max) return -1;
        items[count++] = v;
    }
    return bad ? -1 : count;
}
static int number(const char *object, const char *key, long long expected) {
    long long n;
    return nj_int(nj_get(object, key), &n) || n != expected;
}
static int decision(const char *value) {
    return nj_is(value, "CONCERN") ? 1 : nj_is(value, "CLEAN") ? 0 : -1;
}
static int sha(const char *s) {
    size_t n = s ? strlen(s) : 0;
    return (n == 40 || n == 64) && strspn(s, "0123456789abcdef") == n;
}

/* Data is emitted only as text, never as HTML, CSS, URLs or JavaScript. */
static void escape_n(FILE *out, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '&') fputs("&amp;", out);
        else if (c == '<') fputs("&lt;", out);
        else if (c == '>') fputs("&gt;", out);
        else if (c == '"') fputs("&quot;", out);
        else if (c == '\'') fputs("&#39;", out);
        else if (c < 32 && c != '\n' && c != '\t') fprintf(out, "&#%u;", c);
        else fputc(c, out);
    }
}
static void escape(FILE *out, const char *s) { escape_n(out, s, strlen(s)); }
static int text(FILE *out, const char *value) {
    char *s = nj_string(value);
    if (!s) return 1;
    escape(out, s); free(s); return ferror(out);
}
static int raw(FILE *out, const char *value) {
    const char *end = value ? nj_skip(value, 0) : NULL;
    if (!end) return 1;
    escape_n(out, value, (size_t)(end - value)); return ferror(out);
}
static int same_repository(char **repository, const char *value) {
    if (!value) return 0;
    char *s = nj_string(value);
    if (!s || !*s) { free(s); return 1; }
    if (!*repository) { *repository = s; return 0; }
    int bad = strcasecmp(*repository, s); free(s); return bad;
}
static int find(file_view views[], int count, const char *path) {
    for (int i = 0; i < count; i++) if (equal(path, views[i].file)) return i;
    return -1;
}

static int parse_file(file_view *v, const char *row, const char *base, const char *head, char **repo) {
    v->row = row;
    v->visual = nj_is(nj_get(row, "schema"), "jovovich.visual-review/1");
    const char *source, *choice, *a, *b;
    if (v->visual) {
        const char *comparison = nj_get(row, "comparison");
        const char *before = nj_get(nj_get(comparison, "before"), "origin");
        const char *after = nj_get(nj_get(comparison, "after"), "origin");
        source = nj_get(after, "source");
        v->file = nj_string(nj_get(source, "path"));
        v->rule = nj_string(nj_get(nj_get(comparison, "rule"), "quote"));
        if (!equal(nj_get(source, "commit"), head) || !equal(nj_get(nj_get(before, "source"), "commit"), base) ||
            !equal(nj_get(nj_get(before, "source"), "path"), v->file) || same_repository(repo, nj_get(comparison, "repository"))) return 1;
        choice = nj_get(row, "verdict"); a = nj_get(row, "concern"); b = nj_get(row, "clean");
    } else {
        if (number(row, "schema_version", 1)) return 1;
        source = nj_get(row, "source");
        v->file = nj_string(nj_get(nj_get(row, "scope"), "file"));
        v->rule = nj_string(nj_get(nj_get(row, "input"), "rule_excerpt"));
        v->diff = nj_string(nj_get(nj_get(row, "input"), "change_excerpt"));
        if (!v->diff || !equal(nj_get(source, "base_commit"), base) || !equal(nj_get(source, "head_commit"), head) ||
            same_repository(repo, nj_get(nj_get(row, "fact"), "repository"))) return 1;
        const char *c = nj_get(row, "choice"), *p = nj_get(c, "probabilities");
        choice = nj_get(c, "verdict"); a = nj_get(p, "CONCERN"); b = nj_get(p, "CLEAN");
    }
    v->flagged = decision(choice);
    return !v->file || !*v->file || !v->rule || v->flagged < 0 || nj_number(a, &v->concern) || nj_number(b, &v->clean) ||
        !isfinite(v->concern) || !isfinite(v->clean) || v->concern < 0 || v->concern > 1 || v->clean < 0 || v->clean > 1 ||
        fabs(v->concern + v->clean - 1) > 1e-6 || (v->concern >= v->clean) != v->flagged;
}

static void diff(FILE *out, const char *s) {
    fputs("<pre class=\"diff\"><code>", out);
    while (*s) {
        const char *end = strchr(s, '\n'); size_t n = end ? (size_t)(end - s) : strlen(s);
        const char *kind = *s == '+' && strncmp(s, "+++", 3) ? "add" : *s == '-' && strncmp(s, "---", 3) ? "del" : "hunk";
        fprintf(out, "<span class=\"%s\">", kind); escape_n(out, s, n);
        if (end) fputc('\n', out);
        fputs("</span>", out);
        s += n + (end != NULL);
    }
    fputs("</code></pre>", out);
}
static const char *transitions[] = {"concern_to_clean", "clean_to_concern", "unchanged_concern", "unchanged_clean", "first_review", "not_reviewed_after", "not_comparable"};
static const char *transition_labels[] = {"CONCERN → CLEAN", "CLEAN → CONCERN", "Unchanged CONCERN", "Unchanged CLEAN", "First review", "Not reviewed after", "Conditions changed"};

static int history(FILE *out, const char *comparison, file_view views[], int count) {
    if (!comparison) return 0;
    if (!strncmp(comparison, "null", 4)) {
        fputs("<p class=\"check\">First saved review in this PR.</p>", out); return 0;
    }
    if (!nj_is(nj_get(comparison, "schema"), "jovovich.mixed-review-comparison/1")) return 1;
    const char *rows[2 * FILES]; int states[2 * FILES], counts[7] = {0};
    int n = array(nj_get(comparison, "files"), rows, 2 * FILES), seen[FILES] = {0};
    if (n < 1) return 1;
    for (int i = 0; i < n; i++) {
        states[i] = -1;
        for (int k = 0; k < 7; k++) if (nj_is(nj_get(rows[i], "transition"), transitions[k])) states[i] = k;
        if (states[i] < 0) return 1;
        counts[states[i]]++;
        const char *sides[] = {"before", "after"};
        int votes[2] = {-1, -1};
        char *path = nj_string(nj_get(rows[i], "file"));
        if (!path || !*path) { free(path); return 1; }
        for (int j = 0; j < i; j++) if (equal(nj_get(rows[j], "file"), path)) { free(path); return 1; }
        free(path);
        for (int k = 0; k < 2; k++) {
            const char *side = nj_get(rows[i], sides[k]);
            if (!side) return 1;
            if (!strncmp(side, "null", 4)) continue;
            long long index;
            votes[k] = decision(nj_get(side, "verdict"));
            if (votes[k] < 0 || nj_int(nj_get(side, "file_index"), &index) || index < 0 || index >= FILES) return 1;
            if (k && (index >= count || seen[index]++ || !equal(nj_get(rows[i], "file"), views[index].file) || votes[k] != views[index].flagged)) return 1;
        }
        const char *reasons[8];
        int nr = array(nj_get(rows[i], "reasons"), reasons, 8);
        if (nr < 0 || (nr > 0) != (states[i] == 6)) return 1;
        int expected = votes[0] < 0 ? 4 : votes[1] < 0 ? 5 : nr ? 6 :
            votes[0] ? (votes[1] ? 2 : 0) : (votes[1] ? 1 : 3);
        if ((votes[0] < 0 && votes[1] < 0) || states[i] != expected) return 1;
    }
    for (int i = 0; i < count; i++) if (!seen[i]) return 1;
    for (int k = 0; k < 7; k++) if (number(nj_get(comparison, "summary"), transitions[k], counts[k])) return 1;
    fputs("<details class=\"history\"><summary>Previous review", out);
    if (counts[2] + counts[3]) fprintf(out, " · %d unchanged", counts[2] + counts[3]);
    if (counts[0] + counts[1]) fprintf(out, " · %d verdict changes", counts[0] + counts[1]);
    if (counts[4] + counts[5]) fprintf(out, " · %d coverage changes", counts[4] + counts[5]);
    if (counts[6]) fprintf(out, " · %d conditions changed", counts[6]);
    fputs("</summary><table><thead><tr><th>File</th><th>Before</th><th>Now</th><th>Change</th></tr></thead><tbody>", out);
    for (int i = 0; i < n; i++) {
        fputs("<tr><td>", out); if (text(out, nj_get(rows[i], "file"))) return 1;
        const char *sides[] = {"before", "after"};
        for (int k = 0; k < 2; k++) {
            fputs("</td><td>", out);
            const char *v = nj_get(nj_get(rows[i], sides[k]), "verdict");
            if (v) { if (decision(v) < 0 || text(out, v)) return 1; } else fputs("—", out);
        }
        fputs("</td><td>", out); escape(out, transition_labels[states[i]]);
        const char *reasons[8]; int nr = array(nj_get(rows[i], "reasons"), reasons, 8);
        if (nr < 0) return 1;
        for (int k = 0; k < nr; k++) {
            fputs("<span class=\"reason\">", out); if (text(out, reasons[k])) return 1; fputs("</span>", out);
        }
        fputs("</td></tr>", out);
    }
    fputs("</tbody></table></details>", out); return ferror(out);
}

static int render_file(FILE *out, file_view *v, int shared_rule) {
    const char *label = v->flagged ? "CONCERN" : "CLEAN", *color = v->flagged ? "concern" : "clean";
    fputs("<article><div class=\"file-heading\"><h2><code>", out); escape(out, v->file);
    fprintf(out, "</code></h2><span class=\"verdict %s\">%s%s</span></div>", color, v->visual ? "VISUAL · " : "", label);
    if (v->signature) {
        fputs("<p class=\"signature\">", out); if (text(out, nj_get(v->signature, "text"))) return 1; fputs("</p>", out);
        if (!nj_is(nj_get(v->signature, "status"), "generated")) fputs("<p class=\"fallback\">Factual fallback</p>", out);
    }
    if (v->rule_fact) {
        const char *source=nj_get(v->rule_fact,"origin");
        long long first,last;
        fputs("<p class=\"context\">",out);
        if (text(out,nj_get(v->rule_fact,"key"))) return 1;
        fputs(" · ",out);
        if (text(out,nj_get(source,"rules_path")) || nj_int(nj_get(source,"rule_first_line"),&first) ||
            nj_int(nj_get(source,"rule_last_line"),&last)) return 1;
        fprintf(out,":%lld–%lld</p>",first,last);
    }
    if (!shared_rule) { fputs("<div class=\"rule\"><p class=\"eyebrow\">Rule</p><blockquote>", out); escape(out, v->rule); fputs("</blockquote></div>", out); }
    fputs("<details><summary>Change &amp; evidence</summary>", out);
    if (v->diff) {
        diff(out, v->diff);
    } else {
        fputs("<p class=\"eyebrow\">Image observations</p>", out);
        const char *sides[] = {"before", "after"};
        for (int k = 0; k < 2; k++) {
            const char *obs = nj_get(nj_get(nj_get(nj_get(v->row, "comparison"), sides[k]), "origin"), "observation");
            if (!nj_is(nj_get(obs, "letter"), "A") && !nj_is(nj_get(obs, "letter"), "B")) return 1;
            fprintf(out, "<p class=\"eyebrow\">%s</p><pre><code>", k ? "After" : "Before");
            if (text(out, nj_get(obs, nj_is(nj_get(obs, "letter"), "A") ? "choice_a" : "choice_b"))) return 1;
            fputs("</code></pre>", out);
        }
    }
    if (v->execution) {
        const char *e = v->execution, *matched = nj_get(e, "head_matches_required");
        if (!matched || (strncmp(matched, "true", 4) && strncmp(matched, "false", 5))) return 1;
        fprintf(out, "<p class=\"eyebrow\">Execution · %s</p><pre><code>", *matched == 't' ? "requirement met" : "requirement differs");
        const char *keys[] = {"base", "head", "required"}, *labels[] = {"Before:   ", "Observed: ", "Required: "};
        for (int k = 0; k < 3; k++) { fputs(labels[k], out); if (raw(out, nj_get(e, keys[k]))) return 1; fputc('\n', out); }
        fputs("</code></pre>", out);
    }
    fputs("<p class=\"eyebrow\">Probabilities</p><div class=\"probabilities\">", out);
    fprintf(out, "<span>CONCERN<strong>%.1f%%</strong></span><span>CLEAN<strong>%.1f%%</strong></span></div><details><summary>Original answer</summary><pre class=\"raw\"><code>", v->concern * 100, v->clean * 100);
    if (raw(out, v->row)) return 1;
    fputs("</code></pre></details></details></article>", out); return ferror(out);
}

int jov_report_html(FILE *destination, const char *report, const char *metadata) {
    file_view views[FILES] = {{0}};
    char *base = NULL, *head = NULL, *repository = NULL;
    FILE *out = NULL; int failed = 1, publishing = 0, count = 0, concerns = 0, visuals = 0, visual_concerns = 0, shared_rule = 1;
    long long pr = 0;
    if (!document(report) || (!nj_is(nj_get(report, "schema"), "jovovich.review-report/1") &&
        !nj_is(nj_get(report, "schema"), "jovovich.review-report/2")) || !nj_is(nj_get(report, "scope"), "all_changed_paths")) goto done;
    base = nj_string(nj_get(report, "base_commit")); head = nj_string(nj_get(report, "head_commit"));
    if (!sha(base) || !sha(head) || strlen(base) != strlen(head) || same_repository(&repository, nj_get(report, "repository"))) goto done;
    int per_file=nj_is(nj_get(report,"rule_scope"),"per_file");
    const char *image_facts[FILES];
    int images=array(nj_get(report,"visual_facts"),image_facts,FILES);
    if (images<0 || (!per_file && images)) goto done;
    if (per_file) shared_rule=0;
    const char *rows[FILES]; count = array(nj_get(report, "reviews"), rows, FILES);
    if (count < 1) goto done;
    for (int i = 0; i < count; i++) {
        if (parse_file(views + i, rows[i], base, head, &repository)) goto done;
        if (per_file) {
            const char *entry=rows[i];
            if (views[i].visual) {
                if (visuals>=images || !equal(nj_get(image_facts[visuals],"file"),views[i].file)) goto done;
                entry=image_facts[visuals];
            }
            views[i].rule_fact=nj_get(entry,"fact");
            if (!equal(nj_get(nj_get(views[i].rule_fact,"origin"),"rule_excerpt"),views[i].rule) ||
                same_repository(&repository,nj_get(views[i].rule_fact,"repository"))) goto done;
        }
        concerns += views[i].flagged; visuals += views[i].visual; visual_concerns += views[i].visual && views[i].flagged;
        if (strcmp(views[0].rule, views[i].rule)) shared_rule = 0;
        for (int j = 0; j < i; j++) if (!strcmp(views[i].file, views[j].file)) goto done;
    }
    if (per_file && visuals!=images) goto done;
    const char *summary = nj_get(report, "summary");
    if (number(summary, "reviewed_files", count) || number(summary, "concern_files", concerns) ||
        number(summary, "clean_files", count - concerns) || decision(nj_get(summary, "verdict")) != (concerns > 0) ||
        (visuals > 0) != nj_is(nj_get(report, "schema"), "jovovich.review-report/2")) goto done;
    const char *skipped[FILES]; int unreviewed = array(nj_get(report, "unreviewed"), skipped, FILES);
    if (unreviewed < 0 || count + unreviewed > FILES ||
        (unreviewed ? number(summary, "unreviewed_files", unreviewed) : nj_get(summary, "unreviewed_files") != NULL)) goto done;
    for (int i = 0; i < unreviewed; i++) {
        long long tokens, limit; char *path = nj_string(nj_get(skipped[i], "file"));
        int bad = !path || !*path || find(views, count, nj_get(skipped[i], "file")) >= 0 ||
                  nj_int(nj_get(skipped[i], "prompt_tokens"), &tokens) || nj_int(nj_get(skipped[i], "limit"), &limit) ||
                  limit < 1 || tokens <= limit;
        for (int j = 0; !bad && j < i; j++) bad = equal(nj_get(skipped[j], "file"), path);
        free(path); if (bad) goto done;
    }
    if (visuals &&(number(nj_get(report, "visual_summary"), "reviewed_files", visuals) ||
        number(nj_get(report, "visual_summary"), "concern_files", visual_concerns) ||
        number(nj_get(report, "visual_summary"), "clean_files", visuals - visual_concerns))) goto done;
    const char *comparison = nj_get(report, "review_comparison"), *number_value = nj_get(report, "pull_request");
    if (number_value && (nj_int(number_value, &pr) || pr < 1 || pr > 2147483647)) goto done;
    if (comparison && *comparison == '{') {
        long long other;
        if (same_repository(&repository, nj_get(comparison, "repository")) ||
            nj_int(nj_get(comparison, "number"), &other) || other < 1 || other > 2147483647 || (pr && pr != other)) goto done;
        pr = other;
    }
    if (metadata) {
        long long other; char expected[256];
        if (!document(metadata) || !repository || strlen(repository) > 141 || nj_int(nj_get(metadata, "number"), &other) ||
            other < 1 || other > 2147483647 || (pr && pr != other) ||
            !equal(nj_get(metadata, "baseRefOid"), base) || !equal(nj_get(metadata, "headRefOid"), head)) goto done;
        snprintf(expected, sizeof(expected), "https://github.com/%s/pull/%lld", repository, other);
        char *url = nj_string(nj_get(metadata, "url"));
        int bad = !url || strcasecmp(url, expected); free(url); if (bad) goto done;
        pr = other;
    }
    const char *groups[] = {"signatures", "execution_changes", "execution_rechecks"};
    int selected = 0, requirements_met = 0;
    for (int g = 0; g < 3; g++) {
        int n = array(nj_get(report, groups[g]), rows, FILES); if (n < 0) goto done;
        for (int j = 0; j < n; j++) {
            int i = find(views, count, nj_get(rows[j], "file")); if (i < 0 || views[i].visual) goto done;
            if (g == 0) {
                if (views[i].signature || decision(nj_get(rows[j], "verdict")) != views[i].flagged ||
                    (!nj_is(nj_get(rows[j], "status"), "generated") && !nj_is(nj_get(rows[j], "status"), "fallback_form") && !nj_is(nj_get(rows[j], "status"), "fallback_unfinished"))) goto done;
                views[i].signature = rows[j];
            } else {
                const char *met = nj_get(rows[j], "head_matches_required");
                if (views[i].execution || !met || (strncmp(met, "true", 4) && strncmp(met, "false", 5))) goto done;
                views[i].execution = rows[j]; selected++; requirements_met += *met == 't';
            }
        }
    }
    const char *checks = nj_get(report, "execution_summary");
    if ((checks || selected) && (number(checks, "selected_runs", selected) || number(checks, "met", requirements_met) ||
        number(checks, "failed", selected - requirements_met))) goto done;
    out = tmpfile(); if (!out) goto done;
    fputs("<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
          "<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; style-src 'unsafe-inline'; base-uri 'none'; form-action 'none'\">"
          "<title>JOVOVICH · Saved review</title><style>", out);
    fputs(report_style, out); fputs("</style></head><body><main><header><span class=\"brand\">JOVOVICH</span><span class=\"context\">", out);
    if (repository) escape(out, repository); else fputs("Code review", out);
    if (pr) fprintf(out, " · PR #%lld", pr);
    fprintf(out, "</span><span class=\"saved\">Saved review</span></header><section class=\"hero\"><p class=\"eyebrow\">Model verdict%s</p>", unreviewed ? " over the reviewed files" : "");
    fprintf(out, "<h1 class=\"%s\">%s</h1><p class=\"counts\">%d files reviewed · %d concern · %d clean", concerns ? "concern" : "clean", concerns ? "CONCERN" : "CLEAN", count, concerns, count - concerns);
    if (unreviewed) fprintf(out, " · %d not reviewed", unreviewed);
    fputs("</p>", out);
    fprintf(out, "<p class=\"commits\"><code>%.12s → %.12s</code></p>", base, head);
    if (checks) {
        fprintf(out, "<p class=\"check %s\">Execution checks · %d met · %d failed</p>", selected != requirements_met ? "concern" : "clean", requirements_met, selected - requirements_met);
    }
    if (unreviewed) {
        fputs("<p class=\"check concern\">Not reviewed, over the native input limit:", out);
        for (int i = 0; i < unreviewed; i++) {
            long long tokens = 0; nj_int(nj_get(skipped[i], "prompt_tokens"), &tokens);
            fputs(i ? ", <code>" : " <code>", out);
            if (text(out, nj_get(skipped[i], "file"))) goto done;
            fprintf(out, "</code> (%lld tokens)", tokens);
        }
        fputs("</p>", out);
    }
    fputs("</section>", out);
    if (shared_rule) { fputs("<section class=\"rule\"><p class=\"eyebrow\">The rule</p><blockquote>", out); escape(out, views[0].rule); fputs("</blockquote></section>", out); }
    if (history(out, comparison, views, count)) goto done;
    const char *extras[] = {"verified_findings", "snapshot_coverage"};
    for (int i = 0; i < 2; i++) {
        const char *extra = nj_get(report, extras[i]);
        if (extra) {
            fprintf(out, "<details class=\"extra\" open><summary>%s</summary><pre><code>", i ? "Snapshot coverage" : "Verified execution checks");
            if (raw(out, extra)) goto done;
            fputs("</code></pre></details>", out);
        }
    }
    for (int i = 0; i < count; i++) if (render_file(out, views + i, shared_rule)) goto done;
    fputs("<details id=\"source-record\"><summary>Complete source record</summary><pre class=\"raw\" id=\"source-json\"><code>", out);
    escape(out, report);
    fputs("</code></pre></details><footer class=\"footer\"><span>Arianna Method</span><span>Dependency tree questioned. Freckles intact.</span></footer></main></body></html>\n", out);
    if (ferror(out) || fseek(out, 0, SEEK_SET)) goto done;
    publishing = 1;
    char block[8192]; size_t n;
    while ((n = fread(block, 1, sizeof(block), out))) if (fwrite(block, 1, n, destination) != n) goto done;
    failed = ferror(out) || fflush(destination);
done:
    if (out && fclose(out)) failed = 1;
    for (int i = 0; i < FILES; i++) { free(views[i].file); free(views[i].rule); free(views[i].diff); }
    free(base); free(head); free(repository);
    if (failed) fputs(publishing ? "Cannot write saved HTML view.\n" : "Invalid or inconsistent saved review: no HTML view published.\n", stderr);
    return failed;
}

static char *load(const char *name, size_t limit) {
    FILE *f = fopen(name, "rb"); if (!f) return NULL;
    char *s = malloc(limit + 1); if (!s) { fclose(f); return NULL; }
    size_t n = fread(s, 1, limit + 1, f);
    int bad = ferror(f) || n > limit || memchr(s, 0, n);
    if (fclose(f)) bad = 1;
    if (bad) { free(s); return NULL; }
    s[n] = 0; return s;
}
int jov_report_html_file(FILE *out, const char *report_path, const char *metadata_path) {
    char *report = load(report_path, JOV_REPORT_VIEW_LIMIT);
    char *metadata = metadata_path ? load(metadata_path, 8192) : NULL;
    int bad = !report || (metadata_path && !metadata);
    if (!bad) bad = jov_report_html(out, report, metadata);
    else fputs("Cannot read saved report or PR metadata.\n", stderr);
    free(report); free(metadata); return bad;
}
