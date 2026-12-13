#ifndef JOV_REVIEW_PROFILE_H
#define JOV_REVIEW_PROFILE_H
#include "batch.h"

typedef struct {
    char *json;
    int argc;
    const char *scopes; /* Borrows the serialized selectors in argv when needed. */
    char *argv[19 + 4 * JOV_BATCH_MAX_FILES];
} jov_review_profile;

/* Expand an explicit profile invocation into the existing command's argv.
 * Owns every returned string, including the captured profile bytes. */
int jov_profile_expand(jov_review_profile *profile, int argc, char **argv);
/* Resolve the owned key and source arguments after validating PR metadata. */
int jov_profile_select_rule(jov_review_profile *profile, const char *repo, const char *base,
                            const char *head, char **key, char **source);
typedef struct {
    char *scope, *key, *path;
    long long first, last;
} jov_profile_rule;

int jov_rules_read(jov_profile_rule *rules, const char *list, int *count);
void jov_rules_free(jov_profile_rule *rules);
jov_profile_rule *jov_match_rule(jov_profile_rule *rules, int count, const char *path);
void jov_profile_free(jov_review_profile *profile);
#endif
