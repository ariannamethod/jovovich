/* Host/report tests use these explicit fixtures. No inference takes place. */
#include "signature.h"
#include <stdlib.h>
#include <string.h>
int jov_signature_generate(jov_signature *s,const char *model,const char *tokenizer,const char *rows) {
    (void)model;(void)tokenizer;(void)rows;*s=(jov_signature){0};
    const char *fault=getenv("JOV_SIGNATURE_TEST_FAULT");
    if(fault && !strcmp(fault,"failure"))return 1;
    strcpy(s->text[0],"{observed}. As required: {required}.");
    strcpy(s->text[1],"{observed}. Expected: {required}.");
    if(fault && !strcmp(fault,"swapped"))strcpy(s->text[1],"{required}. Expected: {observed}.");
    if(fault && !strcmp(fault,"relation"))strcpy(s->text[1],s->text[0]);
    if(fault && !strcmp(fault,"cap"))s->stop[0]=s->stop[1]=1;
    return 0;
}
void jov_signature_json(FILE *out,const jov_signature *s) {
    (void)s;fputs("{\"test_fixture\":true}",out);
}
