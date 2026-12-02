#ifndef JOV_CAPTION_H
#define JOV_CAPTION_H
#include <stddef.h>
/* verdict0 CLEAN,1 CONCERN; status0 accepted,1 unfinished fallback,
 * 2 unsupported form/relation fallback. Values are UTF-8 with explicit lengths.
 * Return -1 on invalid input; output is then NULL. Caller frees output. */
int jov_caption_render(int verdict,const unsigned char *form,size_t form_size,int ended,
                       const unsigned char *observed,size_t observed_size,
                       const unsigned char *required,size_t required_size,
                       char **output,size_t *size,int *status);
void jov_caption_free(void *output);
#endif
