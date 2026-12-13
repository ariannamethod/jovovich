#include "review.h"
#include "json.h"

#include <math.h>
#include <string.h>

static int present(const char *s) { return s && *s; }

static int hash_string(const char *s) {
    if (!s || strlen(s) != 64) return 0;
    return strspn(s, "0123456789abcdef") == 64;
}

static int git_oid(const char *s) {
    if(!s || (strlen(s)!=40 && strlen(s)!=64))return 0;
    return strspn(s,"0123456789abcdef")==strlen(s);
}

int jov_fact_name_valid(const char *s) {
    return present(s) && strlen(s) <= 128 &&
        strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789./_-") == strlen(s);
}

static int digits(const char *s, int n) {
    int value = 0;
    for (int i = 0; i < n; i++) value = 10 * value + (s[i] - '0');
    return value;
}

int jov_fact_valid(const jov_fact *f) {
    if (!f || !jov_fact_name_valid(f->repository) || !jov_fact_name_valid(f->key) ||
        f->sequence < 1 || f->sequence > 256 || f->supersedes < 0 || f->supersedes >= f->sequence ||
        !git_oid(f->base) || !git_oid(f->head) || strlen(f->base) != strlen(f->head) ||
        !present(f->path) || !present(f->quote) || strlen(f->quote) > 16384 ||
        f->first < 1 || f->last < f->first || !f->recorded_at) return 0;
    const char *pattern = "dddd-dd-ddTdd:dd:dd.dddZ";
    if (strlen(f->recorded_at) != strlen(pattern)) return 0;
    for (size_t i = 0; pattern[i]; ++i) {
        char c = f->recorded_at[i];
        if (pattern[i] == 'd' ? (c < '0' || c > '9') : c != pattern[i]) return 0;
    }
    const char *t = f->recorded_at;
    int year = digits(t, 4), month = digits(t + 5, 2), day = digits(t + 8, 2);
    static const int days[] = {0,31,28,31,30,31,30,31,31,30,31,30,31};
    if (year < 1 || month < 1 || month > 12) return 0;
    int leap = month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return day > 0 && day <= days[month] + leap &&
        digits(t + 11, 2) < 24 && digits(t + 14, 2) < 60 && digits(t + 17, 2) < 60;
}

void jov_replay_ref_json(FILE *out, const jov_replay_ref *r) {
    fprintf(out, "{\"schema\":\"jovovich.replayed-mode/1\",\"mode\":%d,", r->mode);
    json_field(out, "base_commit", r->base); fputc(',', out);
    json_field(out, "head_commit", r->head); fputc(',', out);
    json_field(out, "input_sha256", r->source_sha); fputc(',', out);
    json_field(out, "harness_sha256", r->harness_sha); fputc('}', out);
}

void jov_replay_ref_markdown(FILE *out, const jov_replay_ref *r) {
    if (r->source_sha[0])
        fprintf(out, "\n**Replayed counterexample** Mode %d from review `%s` → `%s`. Original input `%s`.\n",
                r->mode, r->base, r->head, r->source_sha);
}

void jov_fact_origin_json(FILE *out, const jov_fact *f) {
    fputc('{', out);
    json_field(out, "base_commit", f->base);
    fputc(',', out);
    json_field(out, "head_commit", f->head);
    fputc(',', out);
    json_field(out, "rules_path", f->path);
    fprintf(out, ",\"rule_first_line\":%d,\"rule_last_line\":%d,", f->first, f->last);
    json_field(out, "rule_excerpt", f->quote);
    fputc('}', out);
}

void jov_fact_json(FILE *out, const jov_fact *f) {
    fputs("{\"schema\":\"jovovich.rule-fact/1\",", out);
    json_field(out, "repository", f->repository);
    fputc(',', out);
    json_field(out, "key", f->key);
    fprintf(out, ",\"sequence\":%d,\"supersedes\":%d,", f->sequence, f->supersedes);
    json_field(out, "recorded_at", f->recorded_at);
    fputs(",\"origin\":", out);
    jov_fact_origin_json(out, f);
    fputc('}', out);
}

int jov_fact_same(const jov_fact *a, const jov_fact *b) {
    if (!a || !b) return a == b;
    return a->sequence == b->sequence && a->supersedes == b->supersedes &&
        a->first == b->first && a->last == b->last && !strcmp(a->repository, b->repository) &&
        !strcmp(a->key, b->key) && !strcmp(a->recorded_at, b->recorded_at) &&
        !strcmp(a->base, b->base) && !strcmp(a->head, b->head) &&
        !strcmp(a->path, b->path) && !strcmp(a->quote, b->quote);
}

int jov_source_validate(const jov_source *s) {
    return s && git_oid(s->base) && git_oid(s->head) && git_oid(s->rules_blob) &&
        strlen(s->base)==strlen(s->head) && strlen(s->base)==strlen(s->rules_blob) &&
        present(s->rules_path) && hash_string(s->rules_sha256) && hash_string(s->diff_sha256) &&
        s->first_line>=1 && s->last_line>=s->first_line ? JOV_OK : JOV_INVALID;
}

int jov_source_json(FILE *f,const jov_source *s) {
    if(!f || jov_source_validate(s))return JOV_INVALID;
    fputc('{',f);json_field(f,"kind","git");fputc(',',f);json_field(f,"base_commit",s->base);
    fputc(',',f);json_field(f,"head_commit",s->head);fputc(',',f);json_field(f,"rules_path",s->rules_path);
    fputc(',',f);json_field(f,"rules_blob",s->rules_blob);fputc(',',f);json_field(f,"rules_sha256",s->rules_sha256);
    fputc(',',f);json_field(f,"diff_sha256",s->diff_sha256);
    fprintf(f,",\"rule_first_line\":%d,\"rule_last_line\":%d}",s->first_line,s->last_line);
    return ferror(f)?JOV_IO_ERROR:JOV_OK;
}

int jov_pair_valid(const jov_rule_pair *pair) {
    if (!pair) return 0;
    for (int i=0; i<2; i++) {
        const jov_citation *c=&pair->items[i];
        const jov_source *s=&c->source;
        const jov_fact *f=c->fact;
        if (jov_source_validate(s) || !present(c->quote)) return 0;
        if (f && (!jov_fact_valid(f) || strcmp(f->quote,c->quote) ||
                  strcmp(f->path,s->rules_path) || f->first!=s->first_line || f->last!=s->last_line)) return 0;
    }
    const jov_source *a=&pair->items[0].source, *b=&pair->items[1].source;
    const jov_fact *x=pair->items[0].fact, *y=pair->items[1].fact;
    if ((!x)!=(!y) || (x && (strcmp(x->repository,y->repository) || !strcmp(x->key,y->key)))) return 0;
    return !strcmp(a->base,b->base) && !strcmp(a->head,b->head) &&
           !strcmp(a->diff_sha256,b->diff_sha256) &&
           (strcmp(a->rules_path,b->rules_path) ||
            (!strcmp(a->rules_blob,b->rules_blob) &&
             (a->first_line!=b->first_line || a->last_line!=b->last_line)));
}

int jov_pair_json(FILE *out, const jov_rule_pair *pair) {
    if (!out || !jov_pair_valid(pair)) return JOV_INVALID;
    const jov_source *s=&pair->items[0].source;
    fputs("{\"kind\":\"git-pair\",\"schema\":\"jovovich.rule-pair/1\",",out);
    json_field(out,"base_commit",s->base); fputc(',',out);
    json_field(out,"head_commit",s->head);
    for (int i=0; i<2; i++) {
        const jov_citation *c=&pair->items[i];
        fputs(i ? ",\"second\":{" : ",\"first\":{",out);
        json_field(out,"rule_excerpt",c->quote);
        fputs(",\"source\":",out);
        jov_source_json(out,&c->source);
        if (c->fact) { fputs(",\"fact\":",out); jov_fact_json(out,c->fact); }
        fputc('}',out);
    }
    fputc('}',out);
    return ferror(out) ? JOV_IO_ERROR : JOV_OK;
}

int jov_review_validate(const jov_review *r) {
    if (!r || !present(r->id) || !present(r->model) || !present(r->revision) ||
        !present(r->question) || !present(r->file) || !present(r->context) ||
        !present(r->rule_excerpt) || !present(r->change_excerpt)) return JOV_INVALID;
    if (!isfinite(r->concern) || !isfinite(r->clean) ||
        r->concern < 0 || r->concern > 1 || r->clean < 0 || r->clean > 1 ||
        fabs(r->concern + r->clean - 1.0) > 1e-6) return JOV_INVALID;
    if (!strstr(r->context, r->file) || !strstr(r->context, r->rule_excerpt) ||
        !strstr(r->context, r->change_excerpt)) return JOV_INVALID;
    if(r->source && jov_source_validate(r->source))return JOV_INVALID;
    if (r->pair) {
        if (r->source || r->fact || !jov_pair_valid(r->pair)) return JOV_INVALID;
        const char *a=r->pair->items[0].quote, *b=r->pair->items[1].quote;
        size_t n=strlen(a);
        if (strncmp(r->rule_excerpt,a,n) || r->rule_excerpt[n]!='\n' ||
            strcmp(r->rule_excerpt+n+1,b)) return JOV_INVALID;
    }
    if (r->fact && (!jov_fact_valid(r->fact) || !r->source ||
        strcmp(r->fact->quote, r->rule_excerpt) || strcmp(r->fact->path, r->source->rules_path) ||
        r->fact->first != r->source->first_line || r->fact->last != r->source->last_line))
        return JOV_INVALID;
    if (r->execution) {
        const jov_execution *e = r->execution;
        if(e->html && (!r->source || e->boundary || e->readout_sha256 || !e->html->head_blob ||
            strlen(e->html->head_blob)!=strlen(r->source->head) ||
            strspn(e->html->head_blob,"0123456789abcdef")!=strlen(r->source->head) ||
            !hash_string(e->html->head_sha256) || !hash_string(e->html->prompt_sha256) ||
            !hash_string(e->html->reverse_prompt_sha256)))return JOV_INVALID;
        if(e->html)for(int i=0;i<4;i++)if(!isfinite(e->html->logits[i]))return JOV_INVALID;
        if (e->trace && (!hash_string(e->trace->prompt_sha256) || e->trace->runs<0 ||
            e->trace->differing<0 || e->trace->differing>e->trace->runs ||
            (e->trace->differing!=0)!=present(e->trace->observation)))return JOV_INVALID;
        if (e->boundary && (!hash_string(e->boundary->prompt_sha256) ||
            (e->boundary->code && !present(e->boundary->code))))return JOV_INVALID;
        if (!hash_string(e->input_sha256) || !hash_string(e->weights_sha256) ||
            !hash_string(e->tokenizer_sha256) || (e->readout_sha256 && !hash_string(e->readout_sha256)) || e->second < 0 || e->second >= 86400 ||
            e->millisecond < 0 || e->millisecond >= 1000) return JOV_INVALID;
    }
    return JOV_OK;
}

const char *jov_review_verdict(const jov_review *r) {
    if (jov_review_validate(r) != JOV_OK) return NULL;
    return r->concern >= r->clean ? "CONCERN" : "CLEAN";
}

int jov_review_json(FILE *out, const jov_review *r) {
    if (!out || jov_review_validate(r) != JOV_OK) return JOV_INVALID;
    fputs("{\"schema_version\":1,", out);
    json_field(out, "id", r->id);
    fputs(",\"model\":{", out);
    json_field(out, "id", r->model);
    fputc(',', out);
    json_field(out, "revision", r->revision);
    fputs("},", out);
    json_field(out, "question", r->question);
    fputs(",\"scope\":{", out);
    json_field(out, "file", r->file);
    fputs("},\"input\":{", out);
    json_field(out, "context", r->context);
    fputc(',', out);
    json_field(out, "rule_excerpt", r->rule_excerpt);
    fputc(',', out);
    json_field(out, "change_excerpt", r->change_excerpt);
    fputs("},\"choice\":{", out);
    json_field(out, "verdict", jov_review_verdict(r));
    fprintf(out, ",\"probabilities\":{\"CONCERN\":%.17g,\"CLEAN\":%.17g}}",
            r->concern, r->clean);
    if(r->source){fputs(",\"source\":",out);jov_source_json(out,r->source);}
    if(r->pair){fputs(",\"source\":",out);jov_pair_json(out,r->pair);}
    if (r->fact) {
        fputs(",\"fact\":", out);
        jov_fact_json(out, r->fact);
    }
    if (r->execution) {
        const jov_execution *e = r->execution;
        fputs(",\"execution\":{\"engine\":\"NoTorch\",\"language\":\"AML\",\"arithmetic\":\"float32\",", out);
        json_field(out, "input_sha256", e->input_sha256); fputc(',', out);
        json_field(out, "weights_sha256", e->weights_sha256); fputc(',', out);
        json_field(out, "tokenizer_sha256", e->tokenizer_sha256);
        if(e->html) {
            fputs(",\"file_view\":{\"policy\":\"html-head-paired/1\",",out);
            json_field(out,"head_blob",e->html->head_blob);fputc(',',out);
            json_field(out,"head_sha256",e->html->head_sha256);
            fputs(",\"concern_first\":{",out);json_field(out,"prompt_sha256",e->html->prompt_sha256);
            fprintf(out,",\"logit_a\":%.9g,\"logit_b\":%.9g},\"clean_first\":{",e->html->logits[0],e->html->logits[1]);
            json_field(out,"prompt_sha256",e->html->reverse_prompt_sha256);
            fprintf(out,",\"logit_a\":%.9g,\"logit_b\":%.9g}}",e->html->logits[2],e->html->logits[3]);
        }
        if(e->trace) {
            const jov_trace_receipt *t=e->trace;
            fprintf(out,",\"trace_witness\":{\"policy\":\"paired-trace-diff/1\",\"runs\":%d,\"differing\":%d,",
                    t->runs,t->differing);
            json_field(out,"prompt_sha256",t->prompt_sha256);
            if (t->replay.source_sha[0]) {
                fputs(",\"replayed_from\":", out); jov_replay_ref_json(out, &t->replay);
            }
            if (t->measurement.unchanged_replay) {
                fputc(',',out);
                json_field(out,"recheck_result",t->measurement.meets_requirement ? "met" : "failed");
            }
            if(t->differing) {
                fprintf(out,",\"selected_mode\":%d,",t->selected_mode);
                json_field(out,"observation",t->observation);
            }
            fputc('}',out);
        }
        if(e->boundary) {
            fputs(",\"boundary_view\":{\"policy\":\"signed-int-comparison/1\",",out);
            json_field(out,"prompt_sha256",e->boundary->prompt_sha256);
            if(e->boundary->code){fputc(',',out);json_field(out,"code",e->boundary->code);}
            fputc('}',out);
        }
        if(e->readout_sha256){fputc(',',out);json_field(out,"readout_sha256",e->readout_sha256);}
        fprintf(out, ",\"reviewed_at\":{\"schema\":\"janus.instant/1\",\"time_scale\":\"posix\",\"unix_day\":%d,\"second\":%d,\"millisecond\":%d}}",
                e->unix_day, e->second, e->millisecond);
    }
    fputs("}\n", out);
    return ferror(out) ? JOV_IO_ERROR : JOV_OK;
}

/* Keep supplied text literal in Markdown, including HTML and Markdown syntax. */
static void markdown_char(FILE *out, unsigned char c) {
    if (c == '&') fputs("&amp;", out);
    else if (c == '<') fputs("&lt;", out);
    else if (c == '>') fputs("&gt;", out);
    else {
        if (strchr("\\`*_{}[]()#+-.!|~", c)) fputc('\\', out);
        fputc(c, out);
    }
}

void jov_markdown_text(FILE *out, const char *s, int quote) {
    if (quote) fputs("> ", out);
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if (*p == '\n') {
            fputs(quote ? "\n>" : " ", out);
            if (quote && p[1] && p[1] != '\n' && p[1] != '\r') fputc(' ', out);
        }
        else if (*p != '\r') markdown_char(out, *p);
    }
}

static void fence(FILE *out, size_t length) {
    for (size_t i = 0; i < length; ++i) fputc('`', out);
}

static void code_block(FILE *out, const char *s) {
    size_t longest = 0, run = 0;
    for (const char *p = s; *p; ++p) {
        run = *p == '`' ? run + 1 : 0;
        if (run > longest) longest = run;
    }
    size_t length = longest >= 3 ? longest + 1 : 3;
    fence(out, length);
    fputs("text\n", out);
    fputs(s, out);
    if (s[strlen(s) - 1] != '\n') fputc('\n', out);
    fence(out, length);
    fputc('\n', out);
}

int jov_review_markdown(FILE *out, const jov_review *r) {
    const char *code = r && r->execution && r->execution->boundary ? r->execution->boundary->code : NULL;
    return jov_review_markdown_view(out,r,code);
}

int jov_review_markdown_view(FILE *out, const jov_review *r, const char *code) {
    const char *obs = r && r->execution && r->execution->trace ? r->execution->trace->observation : NULL;
    return jov_review_markdown_evidence(out,r,code,obs);
}

int jov_review_markdown_evidence(FILE *out, const jov_review *r, const char *code, const char *observation) {
    if (!out || jov_review_validate(r) != JOV_OK) return JOV_INVALID;
    fprintf(out, "**JOVOVICH · %s**%s\n\n**Reviewed file:** ", jov_review_verdict(r),
            r->fact || (observation && *observation) ? " (model vote)" : "");
    jov_markdown_text(out, r->file, 0);
    if (r->pair) {
        const jov_source *p=&r->pair->items[0].source;
        fprintf(out,"\n\n**Git scope:** `%s` → `%s`",p->base,p->head);
        for (int i=0; i<2; i++) {
            const jov_citation *c=&r->pair->items[i];
            fprintf(out,"\n\n**Rule %d:** ",i+1);
            jov_markdown_text(out,c->source.rules_path,0);
            fprintf(out," (lines %d–%d)",c->source.first_line,c->source.last_line);
            if (c->fact) {
                fputs(" · ",out);
                jov_markdown_text(out,c->fact->key,0);
                fprintf(out," (receipt %d)",c->fact->sequence);
            }
        }
    }
    if(r->source) {
        const jov_source *s=r->source;
        fprintf(out,"\n\n**Git scope:** `%s` → `%s`\n\n**Rules source:** ",s->base,s->head);
        jov_markdown_text(out,s->rules_path,0);
        fprintf(out," (lines %d–%d)",s->first_line,s->last_line);
    }
    if (r->fact) {
        const jov_fact *f = r->fact;
        fputs("\n\n**Remembered rule** ", out);
        jov_markdown_text(out, f->repository, 0);
        fputs(" / ", out);
        jov_markdown_text(out, f->key, 0);
        fprintf(out, " (receipt %d", f->sequence);
        if (f->supersedes) fprintf(out, ", supersedes %d", f->supersedes);
        fprintf(out, "). Recorded %s from review `%s` → `%s`.", f->recorded_at, f->base, f->head);
    }
    fputs("\n\n**Rule supplied for review**\n\n", out);
    jov_markdown_text(out, r->rule_excerpt, 1);
    fputs("\n\n**Change under review**\n\n", out);
    code_block(out, r->change_excerpt);
    if(code && strcmp(code,r->change_excerpt)) {
        fputs("\n**Comparison supplied to the model**\n\n",out);
        code_block(out,code);
    }
    if (r->execution && r->execution->trace) jov_replay_ref_markdown(out, &r->execution->trace->replay);
    if(observation && *observation) {
        fputs("\n**Execution supplied to the model**\n\n",out);
        jov_markdown_text(out,observation,1);fputc('\n',out);
    }
    fprintf(out, "\n**Choice probabilities:** CONCERN %.1f%% · CLEAN %.1f%%\n",
            100 * r->concern, 100 * r->clean);
    return ferror(out) ? JOV_IO_ERROR : JOV_OK;
}
