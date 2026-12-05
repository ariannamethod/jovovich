#define _XOPEN_SOURCE 700
#include "review_run.h"
#include "report_json.h"
#include "json.h"
#include "hash.h"
#include <fcntl.h>
#include <stdint.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define RUN_LIMIT (256u * 1024u * 1024u)
#define CHECKPOINT_LIMIT (128u * 1024u)

static char *join(const char *a, const char *b) {
    size_t n = strlen(a) + strlen(b) + 2;
    char *p = malloc(n);
    if (p) snprintf(p, n, "%s/%s", a, b);
    return p;
}

/* Read regular captured files; never follow a replaced artifact symlink. */
static char *read_file(const char *dir, const char *name, size_t limit, size_t *length) {
    char *p = join(dir, name), *data = NULL;
    int fd = p ? open(p, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC) : -1;
    free(p);
    struct stat st;
    if (fd < 0) return NULL;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || (uintmax_t)st.st_size > limit) goto done;
    size_t n = (size_t)st.st_size, used = 0;
    data = malloc(n + 1);
    if (!data) goto done;
    while (used < n) {
        ssize_t got = read(fd, data + used, n - used);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) { free(data); data = NULL; goto done; }
        used += (size_t)got;
    }
    char extra;
    ssize_t got;
    do { got = read(fd, &extra, 1); } while (got < 0 && errno == EINTR);
    if (got != 0) { free(data); data = NULL; goto done; }
    data[n] = 0; *length = n;
done:
    close(fd); return data;
}

static int write_file(const char *dir, const char *name, const char *data, size_t length) {
    char *p = join(dir, name);
    int fd = p ? open(p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600) : -1;
    free(p);
    if (fd < 0) return 1;
    size_t used = 0;
    int bad = 0;
    while (used < length) {
        ssize_t n = write(fd, data + used, length - used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { bad = 1; break; }
        used += (size_t)n;
    }
    if (fsync(fd)) bad = 1;
    if (close(fd)) bad = 1;
    return bad;
}

static int valid_name(const char *name) {
    const char *fixed[] = {"pr.json", "request.json", "profile.json", "profile-request.json", "visual-requests.jsonl", "batch.jsonl", NULL};
    for (int i = 0; fixed[i]; i++) if (!strcmp(name, fixed[i])) return 1;
    const char *stems[] = {"packed.jsonl", "answers.jsonl", "report.json", NULL};
    const char *suffixes[] = {"", ".command.json", ".stderr", NULL};
    char want[80];
    for (int i = 0; stems[i]; i++) for (int j = 0; suffixes[j]; j++) {
        snprintf(want, sizeof(want), "%s%s", stems[i], suffixes[j]);
        if (!strcmp(name, want)) return 1;
    }
    for (int i = 1; i <= JOV_BATCH_MAX_FILES; i++) {
        snprintf(want, sizeof(want), "probe-%02d.input.jsonl", i);
        if (!strcmp(name, want)) return 1;
        for (int j = 0; suffixes[j]; j++) {
            snprintf(want, sizeof(want), "probe-%02d.jsonl%s", i, suffixes[j]);
            if (!strcmp(name, want)) return 1;
        }
    }
    return 0;
}

int jov_run_has(const jov_review_run *r, const char *name) {
    for (int i = 0; i < r->count; i++) if (!strcmp(r->names[i], name)) return 1;
    return 0;
}

void jov_run_close(jov_review_run *r) {
    if (r->lock >= 0) close(r->lock);
    free(r->dir); free(r->cwd);
    *r = (jov_review_run){.lock = -1};
}

int jov_run_begin(jov_review_run *r, const char *dir) {
    *r = (jov_review_run){.lock = -1};
    r->dir = realpath(dir, NULL); r->cwd = getcwd(NULL, 0);
    char *p = r->dir ? join(r->dir, "run.lock") : NULL;
    /* Inherit the lock into stage children: an orphaned model/driver still owns
     * the attempt after a SIGKILL of the command process. */
    r->lock = p ? open(p, O_RDWR | O_CREAT | O_EXCL, 0600) : -1;
    free(p);
    if (!r->dir || !r->cwd || r->lock < 0 || flock(r->lock, LOCK_EX | LOCK_NB)) {
        jov_run_close(r); return 1;
    }
    return 0;
}

static int verify(const jov_review_run *r) {
    for (int i = 0; i < r->count; i++) {
        size_t n; char digest[65];
        char *data = read_file(r->dir, r->names[i], RUN_LIMIT, &n);
        int bad = !data || hash_bytes(data, n, digest) || strcmp(digest, r->hashes[i]);
        free(data); if (bad) return 1;
    }
    return 0;
}

static int checkpoint(jov_review_run *r) {
    char *data = NULL; size_t length = 0;
    FILE *f = open_memstream(&data, &length);
    if (!f) return 1;
    fputs("{\"schema\":\"jovovich.review-run/1\",", f);
    json_field(f, "directory", r->dir); fputc(',', f); json_field(f, "cwd", r->cwd);
    fputs(",\"files\":[", f);
    for (int i = 0; i < r->count; i++) {
        if (i) fputc(',', f);
        fputc('{', f); json_field(f, "name", r->names[i]); fputc(',', f);
        json_field(f, "sha256", r->hashes[i]); fputc('}', f);
    }
    fputs("]}\n", f);
    int bad = fclose(f);
    char *pending = join(r->dir, "resume.json.partial"), *final = join(r->dir, "resume.json");
    if (!pending || !final || bad || write_file(r->dir, "resume.json.partial", data, length) || rename(pending, final)) bad = 1;
    if (!bad) {
        int fd = open(r->dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0 || fsync(fd)) bad = 1;
        if (fd >= 0) close(fd);
    }
    free(data); free(pending); free(final); return bad;
}

int jov_run_mark(jov_review_run *r, const char *const names[]) {
    if (verify(r)) return 1;
    for (int i = 0; names[i]; i++) {
        if (jov_run_has(r, names[i])) continue;
        size_t n;
        if (r->count == JOV_RUN_FILES || !valid_name(names[i])) return 1;
        char *data = read_file(r->dir, names[i], RUN_LIMIT, &n);
        int bad = !data || hash_bytes(data, n, r->hashes[r->count]);
        free(data); if (bad) return 1;
        strcpy(r->names[r->count++], names[i]);
    }
    return checkpoint(r);
}

void jov_run_args_free(int argc, char **argv) {
    for (int i = 0; i < argc; i++) free(argv[i]);
    free(argv);
}

int jov_run_resume(jov_review_run *r, const char *source, const char *dest, int *argc, char ***argv) {
    jov_review_run *old = calloc(1, sizeof(*old));
    if (!old) return 1;
    old->lock = -1; *argc = 0; *argv = NULL;
    old->dir = realpath(source, NULL); old->cwd = getcwd(NULL, 0);
    char *lock = old->dir ? join(old->dir, "run.lock") : NULL, *json = NULL, *request = NULL;
    int bad = 1, parse_bad = 0; size_t n = 0;
    old->lock = lock ? open(lock, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC) : -1; free(lock);
    struct stat lock_stat;
    if (!old->dir || !old->cwd || old->lock < 0 || fstat(old->lock, &lock_stat) ||
        !S_ISREG(lock_stat.st_mode) || flock(old->lock, LOCK_SH | LOCK_NB)) goto done;
    json = read_file(old->dir, "resume.json", CHECKPOINT_LIMIT, &n);
    if (!json || memchr(json, 0, n)) goto done;
    const char *end = report_json_end(json, 0);
    char *dir = nj_string(nj_get(json, "directory")), *cwd = nj_string(nj_get(json, "cwd"));
    int invalid = !end || *nj_ws(end) || !nj_is(nj_get(json, "schema"), "jovovich.review-run/1") ||
                  !dir || !cwd || strcmp(dir, old->dir) || strcmp(cwd, old->cwd);
    free(dir); free(cwd); if (invalid) goto done;
    const char *files = nj_get(json, "files");
    if (!files || *files != '[') goto done;
    for (const char *v = nj_first(files, &parse_bad); v && !parse_bad; v = nj_next(v, ']', &parse_bad)) {
        char *name = nj_string(nj_get(v, "name")), *hash = nj_string(nj_get(v, "sha256"));
        invalid = old->count == JOV_RUN_FILES || !name || !hash || !valid_name(name) ||
                  strlen(hash) != 64 || strspn(hash, "0123456789abcdef") != 64 || jov_run_has(old, name);
        if (!invalid) { strcpy(old->names[old->count], name); strcpy(old->hashes[old->count++], hash); }
        free(name); free(hash); if (invalid) goto done;
    }
    if (parse_bad || !jov_run_has(old, "request.json") || !jov_run_has(old, "pr.json") || verify(old) ||
        (jov_run_has(old, "batch.jsonl") && !jov_run_has(old, "packed.jsonl")) ||
        (jov_run_has(old, "answers.jsonl") && !jov_run_has(old, "batch.jsonl")) ||
        (jov_run_has(old, "report.json") && !jov_run_has(old, "answers.jsonl"))) goto done;
    request = read_file(old->dir, "request.json", JOV_BATCH_MAX_BYTES, &n);
    end = request && !memchr(request, 0, n) ? report_json_end(request, 0) : NULL;
    if (!end || *nj_ws(end) || *nj_ws(request) != '[') goto done;
    *argv = calloc(17 + 4 * JOV_BATCH_MAX_FILES, sizeof(**argv));
    if (!*argv) goto done;
    for (const char *v = nj_first(request, &parse_bad); v && !parse_bad; v = nj_next(v, ']', &parse_bad)) {
        if (*argc == 16 + 4 * JOV_BATCH_MAX_FILES) goto done;
        char *s = nj_string(v); if (!s) goto done;
        (*argv)[(*argc)++] = s;
    }
    if (parse_bad || *argc < 9 || mkdir(dest, 0700) || jov_run_begin(r, dest)) goto done;
    for (int i = 0; i < old->count; i++) {
        char digest[65];
        char *data = read_file(old->dir, old->names[i], RUN_LIMIT, &n);
        invalid = !data || hash_bytes(data, n, digest) || strcmp(digest, old->hashes[i]) || write_file(dest, old->names[i], data, n);
        free(data); if (invalid) goto done;
        strcpy(r->names[r->count], old->names[i]); strcpy(r->hashes[r->count++], old->hashes[i]);
    }
    char *output = strdup(dest);
    if (!output) goto done;
    free((*argv)[8]); (*argv)[8] = output;
    bad = checkpoint(r);
done:
    free(json); free(request); jov_run_close(old); free(old);
    if (bad) { jov_run_args_free(*argc, *argv); *argv = NULL; *argc = 0; }
    return bad;
}
