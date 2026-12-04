#ifndef JOV_REVIEW_PROFILE_H
#define JOV_REVIEW_PROFILE_H
#include "batch.h"

typedef struct {
    char *json;
    int argc;
    char *argv[17 + 4 * JOV_BATCH_MAX_FILES];
} jov_review_profile;

/* Expand an explicit profile invocation into the existing command's argv.
 * Owns every returned string, including the captured profile bytes. */
int jov_profile_expand(jov_review_profile *profile, int argc, char **argv);
void jov_profile_free(jov_review_profile *profile);
#endif
