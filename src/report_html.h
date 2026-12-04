#ifndef JOVOVICH_REPORT_HTML_H
#define JOVOVICH_REPORT_HTML_H
#include <stdio.h>
#define JOV_REPORT_VIEW_LIMIT (256u * 1024u * 1024u)
/* Render saved report data. No model, Git, journal, network or script execution. */
int jov_report_html(FILE *out, const char *report, const char *metadata);
int jov_report_html_file(FILE *out, const char *report_path, const char *metadata_path);
#endif
