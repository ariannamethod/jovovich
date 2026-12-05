#ifndef JOV_REVIEW_RUN_H
#define JOV_REVIEW_RUN_H
#include "batch.h"
#define JOV_RUN_FILES (4 * JOV_BATCH_MAX_FILES + 32)
typedef struct {
    int lock, count;
    char *dir, *cwd;
    char names[JOV_RUN_FILES][80], hashes[JOV_RUN_FILES][65];
} jov_review_run;
int jov_run_begin(jov_review_run *run, const char *directory);
void jov_run_close(jov_review_run *run);
int jov_run_has(const jov_review_run *run, const char *name);
/* Seal files together only after a complete stage. Existing seals must match. */
int jov_run_mark(jov_review_run *run, const char *const names[]);
/* Copy verified checkpoints to a new attempt; return the saved ordinary argv. */
int jov_run_resume(jov_review_run *run, const char *source, const char *destination,
                   int *argc, char ***argv);
void jov_run_args_free(int argc, char **argv);
#endif
