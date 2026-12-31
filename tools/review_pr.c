#define _POSIX_C_SOURCE 200809L
#include "batch.h"
#include "pr_history.h"
#include "report_json.h"
#include "json.h"
#include "report_html.h"
#include "review_profile.h"
#include "review_run.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define REPORT_LIMIT (16u * JOV_BATCH_MAX_BYTES)
static volatile sig_atomic_t active, cancelled;
static jov_review_run run = {.lock = -1};

static void cancel(int sig) {
    cancelled = sig;
    if (active > 0) kill(-(pid_t)active, sig);
}

static char *path(const char *dir, const char *name) {
    size_t n = strlen(dir) + strlen(name) + 2;
    char *p = malloc(n);
    if (p) snprintf(p, n, "%s/%s", dir, name);
    return p;
}

static FILE *create(const char *name) {
    int fd = open(name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, "wb");
    if (!f) close(fd);
    return f;
}

static char *load(const char *name, size_t limit) {
    FILE *f = fopen(name, "rb");
    if (!f) return NULL;
    char *s = malloc(limit + 1);
    if (!s) { fclose(f); return NULL; }
    size_t n = fread(s, 1, limit + 1, f);
    int bad = ferror(f) || n > limit || memchr(s, 0, n);
    if (fclose(f)) bad = 1;
    if (bad) { free(s); return NULL; }
    s[n] = 0;
    return s;
}

static int save(const char *name, const char *data) {
    FILE *f = create(name);
    if (!f) return 1;
    int bad = fputs(data, f) == EOF || fflush(f) || fsync(fileno(f));
    if (fclose(f)) bad = 1;
    return bad;
}

static void args_json(FILE *f, const char *const args[]) {
    fputc('[', f);
    for (int i = 0; args[i]; i++) {
        if (i) fputc(',', f);
        json_string(f, args[i]);
    }
    fputc(']', f);
}

/* Preserve partial stdout on failure; only successful stages receive their final
 * filename. A separate process group also covers a driver's child processes. */
static int stage(const char *dir, const char *name, const char *input,
                 const char *const args[], size_t limit) {
    if (jov_run_has(&run, name)) {
        fprintf(stderr, "Review reused: %s\n", name); return 0;
    }
    char *final = path(dir, name), *partial = NULL, *err = NULL, *log = NULL;
    FILE *out = NULL, *record = NULL;
    int in = -1, errors = -1, pipefd[2] = {-1, -1}, status = -1, bad = 1;
    pid_t pid = -1;
    if (!final) goto done;
    size_t width = strlen(final) + 16;
    partial = malloc(width); err = malloc(width); log = malloc(width);
    if (!partial || !err || !log || cancelled) goto done;
    snprintf(partial, width, "%s.partial", final);
    snprintf(err, width, "%s.stderr", final);
    snprintf(log, width, "%s.command.json", final);
    out = create(partial); record = create(log);
    if (record) { fputs("{\"argv\":", record); args_json(record, args); }
    errors = open(err, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    in = open(input ? input : "/dev/null", O_RDONLY | O_CLOEXEC);
    if (!out || !record || errors < 0 || in < 0 || pipe(pipefd)) goto done;
    if (fflush(record)) goto done;
    fprintf(stderr, "Review stage: %s\n", name);
    pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        signal(SIGINT, SIG_DFL); signal(SIGTERM, SIG_DFL); signal(SIGHUP, SIG_DFL);
        if (dup2(in, STDIN_FILENO) < 0 || dup2(pipefd[1], STDOUT_FILENO) < 0 ||
            dup2(errors, STDERR_FILENO) < 0) _exit(126);
        close(pipefd[0]); close(pipefd[1]);
        execv(args[0], (char *const *)args);
        _exit(127);
    }
    if (pid < 0) goto done;
    setpgid(pid, pid); active = (sig_atomic_t)pid;
    close(pipefd[1]); pipefd[1] = -1;
    bad = 0;
    size_t total = 0;
    char block[8192];
    for (;;) {
        if (cancelled) { bad = 1; break; }
        ssize_t got = read(pipefd[0], block, sizeof(block));
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) { bad = 1; break; }
        if (!got) break;
        if ((size_t)got > limit - total || fwrite(block, 1, (size_t)got, out) != (size_t)got) {
            bad = 1; break;
        }
        total += (size_t)got;
    }
    if (bad) kill(-pid, SIGKILL);
    pid_t waited;
    do { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);
    active = 0;
    if (waited < 0 || !WIFEXITED(status) || WEXITSTATUS(status) || cancelled) bad = 1;
done:
    if (in >= 0) close(in);
    if (errors >= 0) close(errors);
    if (pipefd[0] >= 0) close(pipefd[0]);
    if (pipefd[1] >= 0) close(pipefd[1]);
    if (out) {
        if (fflush(out) || fsync(fileno(out))) bad = 1;
        if (fclose(out)) bad = 1;
    }
    if (record) {
        fprintf(record, ",\"exit_code\":%d,\"signal\":%d,\"complete\":%s}\n",
                status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1,
                status >= 0 && WIFSIGNALED(status) ? WTERMSIG(status) : 0, bad ? "false" : "true");
        if (fclose(record)) bad = 1;
    }
    if (!bad && rename(partial, final)) bad = 1;
    if (!bad) {
        char command[80], errors_name[80];
        snprintf(command, sizeof(command), "%s.command.json", name);
        snprintf(errors_name, sizeof(errors_name), "%s.stderr", name);
        bad = jov_run_mark(&run, (const char *[]){name, command, errors_name, NULL});
    }
    if (bad) {
        fprintf(stderr, "Review stopped at %s. Files retained in %s.\n", name, dir);
        if (errors >= 0) fprintf(stderr, "Stage diagnostics saved in %s\n", err);
    }
    free(final); free(partial); free(err); free(log);
    return bad;
}

typedef struct { const char *file, *driver, *mode; int used; } probe;

/* Multi-rule and visual batches carry sibling-specific facts. Probe a text change as
 * a standalone Git input, then attach only its trace to the original batch row.
 * Packing and reporting retain the complete mixed-manifest validation. */
static char *probe_input(const char *row, int mixed) {
    if (!mixed) return strdup(row);
    const char *keys[] = {"id", "file", "context", "rule_excerpt", "change_excerpt", "source", "fact"};
    char *result = malloc(strlen(row) + 128), *p = result;
    if (!result) return NULL;
    *p++ = '{';
    for (int i = 0; i < 7; i++) {
        const char *value = nj_get(row, keys[i]), *end = value ? report_json_end(value, 0) : NULL;
        if (!end) { if (i == 6 && !value) continue; free(result); return NULL; }
        if (i) *p++ = ',';
        p += sprintf(p, "\"%s\":", keys[i]);
        size_t n = (size_t)(end - value); memcpy(p, value, n); p += n;
    }
    memcpy(p, "}\n", 3); return result;
}

static char *with_probe_trace(const char *row, const char *measured) {
    const char *end = report_json_end(row, 0), *trace = nj_get(measured, "trace_evidence");
    const char *stop = trace ? report_json_end(trace, 0) : NULL;
    const char key[] = ",\"trace_evidence\":";
    if (!end || nj_get(row, "trace_evidence") || !stop || *trace != '{') return NULL;
    size_t original = strlen(row), n = (size_t)(stop - trace), prefix = (size_t)(end - row - 1);
    if (n > 1048576u || original + n + sizeof(key) - 1 > 1048576u) return NULL;
    char *result = malloc(original + n + sizeof(key));
    if (!result) return NULL;
    memcpy(result, row, prefix); memcpy(result + prefix, key, sizeof(key) - 1);
    memcpy(result + prefix + sizeof(key) - 1, trace, n);
    strcpy(result + prefix + sizeof(key) - 1 + n, row + prefix);
    return result;
}

static int measure(const char *dir, const char *repo, probe probes[], int count) {
    if (jov_run_has(&run, "batch.jsonl")) return 0;
    char *packed = path(dir, "packed.jsonl"), *batch = path(dir, "batch.jsonl");
    char *pending = path(dir, "batch.jsonl.partial");
    FILE *in = packed ? fopen(packed, "rb") : NULL;
    FILE *out = pending ? create(pending) : NULL;
    size_t total = 0, written = 0;
    int bad = !in || !out || !batch, rows = 0;
    while (!bad) {
        char *row = report_json_row(in, &total, &bad, 1048576u, JOV_BATCH_MAX_BYTES);
        if (!row) break;
        if (++rows > JOV_BATCH_MAX_FILES) bad = 1;
        for (int i = 0; !bad && i < count; i++) {
            if (!nj_is(nj_get(row, "file"), probes[i].file)) continue;
            if (nj_get(row, "visual_request")) {
                fputs("Execution probes require a text path.\n", stderr); bad = 1; break;
            }
            char stem[64], input_name[64];
            snprintf(stem, sizeof(stem), "probe-%02d.input.jsonl", i + 1);
            strcpy(input_name, stem);
            char *single = path(dir, stem);
            snprintf(stem, sizeof(stem), "probe-%02d.jsonl", i + 1);
            char *result = path(dir, stem);
            const char *args[] = {"./build/jovovich-replay", "probe", repo, probes[i].driver, probes[i].mode, NULL};
            int mixed = !nj_is(nj_get(nj_get(row, "batch"), "schema"), "jovovich.git-batch/1");
            char *input = probe_input(row, mixed);
            if (probes[i].used++ || !single || !result || !input) bad = 1;
            if (!bad && jov_run_has(&run, input_name)) {
                char *captured = load(single, 1048576u);
                bad = !captured || strcmp(input, captured); free(captured);
            } else if (!bad) {
                bad = save(single, input) || jov_run_mark(&run, (const char *[]){input_name, NULL});
            }
            if (!bad && stage(dir, stem, single, args, 1048576u)) bad = 1;
            if (!bad) {
                char *next = load(result, 1048576u);
                const char *end = next ? report_json_end(next, 0) : NULL;
                if (!end || *nj_ws(end)) { free(next); bad = 1; }
                else {
                    char *merged = mixed ? with_probe_trace(row, next) : next;
                    if (mixed) free(next);
                    if (!merged) bad = 1;
                    else { free(row); row = merged; }
                }
            }
            free(input); free(single); free(result);
        }
        size_t n = strlen(row);
        if (n > JOV_BATCH_MAX_BYTES - written || (!bad && fwrite(row, 1, n, out) != n)) bad = 1;
        written += n;
        free(row);
    }
    for (int i = 0; i < count; i++) if (probes[i].used != 1) bad = 1;
    if (!rows) bad = 1;
    if (in && fclose(in)) bad = 1;
    if (out) {
        if (fflush(out) || fsync(fileno(out))) bad = 1;
        if (fclose(out)) bad = 1;
    }
    if (!bad && rename(pending, batch)) bad = 1;
    if (!bad) bad = jov_run_mark(&run, (const char *[]){"batch.jsonl", NULL});
    free(packed); free(batch); free(pending);
    return bad;
}

static int show(const char *dir) {
    char *name = path(dir, "report.json");
    char *data = name ? load(name, REPORT_LIMIT) : NULL;
    free(name);
    if (!data) return 1;
    int bad = fputs(data, stdout) == EOF || fflush(stdout);
    free(data);
    return bad;
}

static int sha(const char *value) {
    size_t n = value ? strlen(value) : 0;
    return (n == 40 || n == 64) && strspn(value, "0123456789abcdef") == n;
}

static int integer(const char *s, long long *n) {
    char *end;
    errno = 0;
    *n = strtoll(s, &end, 10);
    return errno || end == s || *end;
}

static int review(int argc, char **argv, jov_review_profile *profile, char **original, int resumed) {
    if (argc == 3 && !strcmp(argv[1], "--show")) return show(argv[2]);
    if (argc == 4 && !strcmp(argv[1], "--show") && !strcmp(argv[3], "--html")) {
        char *report = path(argv[2], "report.json"), *metadata = path(argv[2], "pr.json");
        int bad = !report || !metadata || jov_report_html_file(stdout, report, metadata);
        free(report); free(metadata); return bad;
    }
    if (argc < 9) goto usage;
    probe probes[JOV_BATCH_MAX_FILES] = {{0}};
    int count = 0;
    const char *visual_memory = NULL, *visual_requests = NULL;
    char **source = NULL;
    const char *scopes = NULL;
    int remember = 0;
    for (int i = 9; i < argc;) {
        if (!strcmp(argv[i], "--with-visual") && !visual_memory && i + 2 < argc) {
            visual_memory = argv[i+1]; visual_requests = argv[i+2]; i += 3; continue;
        }
        if (!strcmp(argv[i], "--scoped-rules") && !scopes && i + 1 < argc) {
            scopes = argv[i+1]; i += 2; continue;
        }
        if (i + 3 >= argc) goto usage;
        if (!source && (!strcmp(argv[i], "--remember") || !strcmp(argv[i], "--require-rule"))) {
            remember = !strcmp(argv[i], "--remember");
            source = argv + i + 1;
            long long a, b;
            if (integer(source[1], &a) || integer(source[2], &b) || a < 1 || b < a || b > 2147483647) goto usage;
        } else if (!strcmp(argv[i], "--probe") && count < JOV_BATCH_MAX_FILES) {
            long long mode;
            if (integer(argv[i+3], &mode) || mode < -2147483647LL-1 || mode > 2147483647 || (!resumed && access(argv[i+2], X_OK))) goto usage;
            for (int j = 0; j < count; j++) if (!strcmp(probes[j].file, argv[i+1])) goto usage;
            probes[count++] = (probe){argv[i+1], argv[i+2], argv[i+3], 0};
        } else goto usage;
        i += 4;
    }
    const char *repo = argv[1], *scope = argv[2], *memory = argv[4], *dir = argv[8];
    char *metadata = path(dir, "pr.json"), *batch = path(dir, "batch.jsonl"), *answers = path(dir, "answers.jsonl");
    char *meta = metadata ? load(resumed ? metadata : argv[3], 8192) : NULL, *base = NULL, *head = NULL;
    char *requests = visual_memory ? path(dir, "visual-requests.jsonl") : NULL;
    int bad = 1;
    const char *end = meta ? report_json_end(meta, 0) : NULL;
    if (!end || *nj_ws(end) || !metadata || !batch || !answers) goto done;
    base = nj_string(nj_get(meta, "baseRefOid")); head = nj_string(nj_get(meta, "headRefOid"));
    if (!sha(base) || !sha(head) || strlen(base) != strlen(head) ||
        (!resumed && (access(argv[6], R_OK) || access(argv[7], R_OK)))) goto done;
    if (!resumed) {
        if (mkdir(dir, 0700)) { fputs("Run directory must be new. Use --show to read a completed run.\n", stderr); goto done; }
        if (jov_run_begin(&run, dir) || save(metadata, meta)) goto done;
    }
    jov_pr pr = {0}; jov_fact fact = {.repository = argv[2]};
    if (jov_pr_read(&pr, scope, metadata, base, head, &fact, NULL)) {
        fputs("Invalid PR metadata or repository scope.\n", stderr); goto done;
    }
    if (profile && !resumed) {
        if (jov_profile_select_rule(profile, repo, base, head, argv + 5, source)) goto done;
        scopes = profile->scopes;
        char *copy = path(dir, "profile.json"), *invocation = path(dir, "profile-request.json");
        int invalid = !copy || !invocation || save(copy, profile->json);
        FILE *record = invalid ? NULL : create(invocation);
        if (!record) invalid = 1;
        else {
            args_json(record, (const char *const *)original); fputc('\n', record);
            if (ferror(record) || fflush(record)) invalid = 1;
            if (fclose(record)) invalid = 1;
        }
        free(copy); free(invocation);
        if (invalid) goto done;
    }
    if (visual_memory && !resumed) {
        char *data = load(visual_requests, JOV_BATCH_MAX_BYTES);
        int invalid = !requests || !data || save(requests, data);
        free(data); if (invalid) goto done;
    }
    if (!resumed) {
        char *request = path(dir, "request.json");
        FILE *f = request ? create(request) : NULL;
        free(request);
        if (!f) goto done;
        args_json(f, (const char *const *)argv); fputc('\n', f);
        if (fclose(f)) goto done;
        const char *files[6] = {"pr.json", "request.json"}; int n = 2;
        if (profile) { files[n++] = "profile.json"; files[n++] = "profile-request.json"; }
        if (visual_memory) files[n++] = "visual-requests.jsonl";
        files[n] = NULL;
        if (jov_run_mark(&run, files)) goto done;
    }
    struct sigaction action = {0}; action.sa_handler = cancel; sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) || sigaction(SIGTERM, &action, NULL) || sigaction(SIGHUP, &action, NULL)) goto done;
    const char *pack[21] = {"./build/jovovich-pack", remember ? "--remember" : "--recall", memory, scope, argv[5]};
    int np = 5;
    if (source && !remember) {
        pack[np++] = "--require-rule";
        for (int i = 0; i < 3; i++) pack[np++] = source[i];
    }
    if (scopes) { pack[np++] = "--scoped-rules"; pack[np++] = scopes; }
    if (visual_memory) {
        pack[np++] = "--with-visual"; pack[np++] = visual_memory;
        pack[np++] = scope; pack[np++] = pr.number; pack[np++] = requests;
    }
    pack[np++] = "--all"; pack[np++] = repo; pack[np++] = base; pack[np++] = head;
    if (remember) for (int i = 0; i < 3; i++) pack[np++] = source[i];
    pack[np] = NULL;
    if (stage(dir, "packed.jsonl", NULL, pack, JOV_BATCH_MAX_BYTES) || measure(dir, repo, probes, count)) goto done;
    const char *judge[7] = {"./build/jovovich", argv[6], argv[7], "--json"};
    int nj = 4;
    if (visual_memory) { judge[nj++] = "--with-visual"; judge[nj++] = visual_memory; }
    judge[nj++] = "--skip-oversized"; judge[nj] = NULL;
    if (stage(dir, "answers.jsonl", batch, judge, JOV_BATCH_MAX_BYTES)) goto done;
    const char *report[] = {"./build/jovovich-report", batch, answers, "--json", "--signature", argv[6], argv[7],
                           "--memory", memory, "--record-pr", scope, metadata, "--compare-previous",
                           visual_memory ? "--with-visual" : NULL, visual_memory, scope, pr.number, NULL};
    if (stage(dir, "report.json", NULL, report, REPORT_LIMIT)) goto done;
    bad = cancelled || show(dir);
done:
    if (bad) fprintf(stderr, "Review incomplete. Existing artifacts are retained in %s.\n", dir);
    free(meta); free(base); free(head); free(metadata); free(batch); free(answers); free(requests);
    return bad ? 1 : 0;
usage:
    fputs("Usage: jovovich-review CHECKOUT OWNER/REPO PR.json MEMORY RULE_KEY MODEL TOKENIZER NEW_RUN_DIR\n"
          "       [--remember RULES_PATH FIRST LAST | --require-rule RULES_PATH FIRST LAST]\n"
          "       [--scoped-rules JSON_ARRAY] [--probe FILE DRIVER MODE]...\n"
          "       [--with-visual VISUAL_MEMORY COMPARISONS.jsonl]\n"
          "       jovovich-review --profile PROFILE.json PR.json NEW_RUN_DIR\n"
          "       [--remember] [--probe FILE]... [--with-visual COMPARISONS.jsonl]\n"
          "       jovovich-review --resume RUN_DIR NEW_RUN_DIR\n"
          "       jovovich-review --show RUN_DIR [--html]\n"
          "Run from the Jovovich root. Without --remember, recall the named rule. Output is JSON.\n", stderr);
    return 2;
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "--resume")) {
        int saved_count = 0; char **saved = NULL;
        int rc = jov_run_resume(&run, argv[2], argv[3], &saved_count, &saved);
        if (rc) fputs("Cannot resume: checkpoint changed, incomplete, busy, or from another working directory.\n", stderr);
        else rc = review(saved_count, saved, NULL, NULL, 1);
        jov_run_args_free(saved_count, saved); jov_run_close(&run);
        return rc ? 1 : 0;
    }
    if (argc > 1 && !strcmp(argv[1], "--profile")) {
        jov_review_profile profile;
        if (jov_profile_expand(&profile, argc, argv)) {
            fputs("Invalid repository profile or profile options.\n", stderr);
            return 2;
        }
        int rc = review(profile.argc, profile.argv, &profile, argv, 0);
        jov_profile_free(&profile);
        jov_run_close(&run);
        return rc;
    }
    int rc = review(argc, argv, NULL, NULL, 0);
    jov_run_close(&run); return rc;
}
