#define _POSIX_C_SOURCE 200809L
#include "batch.h"
#include "facts.h"
#include "pr_history.h"
#include "boundary_view.h"
#include "json.h"
#include "hash.h"
#include "report_json.h"
#include "model_manifest.h"
#include "tools/narrow_json.h"
#include "git_context.h"
#include "git_command.h"
#include "visual_batch.h"
#include "html_state.h"
#include "caption.h"
#include "signature.h"
#include "prompt_text.h"
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define ROW_LIMIT 1048576u
static const char *source_keys[]={"base_commit","head_commit","rules_path","rules_blob","rules_sha256","diff_sha256"};
typedef struct {
    char *row,*id,*file,*context,*rule,*change,*origin[6],*batch;
    char row_hash[65];int count,version;
    jov_trace_measurement measurement;
    jov_batch_item item;
    jov_fact *fact;
    jov_visual_batch visual;
    jov_html_state html;
    char *signature,*signature_observed,*signature_required;
    int signature_status,unreviewed_tokens;
} input;
#include "report_findings.h"
static int eq(const char*obj,const char*key,const char*want) {
    char*s=nj_string(nj_get(obj,key));int ok=s && want && !strcmp(s,want);free(s);return ok;
}
static int number(const char*obj,const char*key,int*value) {
    long long v;if(nj_int(nj_get(obj,key),&v) || v<INT_MIN || v>INT_MAX)return 1;
    *value=(int)v;return 0;
}
static int parse(input*p,int index,const report_options *opts) {
    p->id=nj_string(nj_get(p->row,"id"));p->file=nj_string(nj_get(p->row,"file"));
    p->context=nj_string(nj_get(p->row,"context"));p->rule=nj_string(nj_get(p->row,"rule_excerpt"));p->change=nj_string(nj_get(p->row,"change_excerpt"));
    const char*s=nj_get(p->row,"source"),*b=nj_get(p->row,"batch");
    for(int i=0;i<6;i++)p->origin[i]=nj_string(nj_get(s,source_keys[i]));
    int first,last,position;
    p->version=eq(b,"schema","jovovich.git-batch/4")?4:
               eq(b,"schema","jovovich.git-batch/3")?3:
               eq(b,"schema","jovovich.git-batch/2")?2:1;
    if(!eq(s,"kind","git") || number(s,"rule_first_line",&first) || number(s,"rule_last_line",&last) ||
       (p->version==1 && !eq(b,"schema","jovovich.git-batch/1")) || !eq(b,"scope","all_changed_paths") ||
       (p->version%2==0)!=!!opts->visual_memory ||
       number(b,"index",&position) || position!=index || number(b,"count",&p->count) || p->count<1 || p->count>JOV_BATCH_MAX_FILES)return 1;
    p->batch=nj_string(nj_get(b,"id"));
    p->item=(jov_batch_item){.file=p->file,.id=p->id,.source={p->origin[0],p->origin[1],p->origin[2],p->origin[3],p->origin[4],p->origin[5],first,last}};
    if (jov_fact_decode(nj_get(p->row, "fact"), &p->fact)) return 1;
    if(opts->visual_memory && p->fact && strcmp(p->fact->repository,opts->visual_scope))return 1;
    jov_review r={.fact=p->fact,.id=p->id,.model="input",.revision="input",.question="input",.file=p->file,.context=p->context,
        .rule_excerpt=p->rule,.change_excerpt=p->change,.concern=.5,.clean=.5,.source=&p->item.source};
    char h[65];
    if(!p->batch || jov_review_validate(&r) || !jov_git_context_matches(p->file,p->rule,p->change,p->context,p->id) ||
        hash_bytes(p->rule,strlen(p->rule),h) || strcmp(h,p->origin[4]) ||
        hash_bytes(p->change,strlen(p->change),h) || strcmp(h,p->origin[5]) || hash_bytes(p->row,strlen(p->row),p->row_hash))return 1;
    const char *request=nj_get(p->row,"visual_request");
    const char *html=nj_get(p->row,"html_state");
    if(html) {
        if(!opts->visual_memory || request || jov_html_decode(html,p->file,p->origin[1],&p->html))return 1;
        p->item.html=p->html.digest;
    }
    if(request) {
        if(!opts->visual_memory || nj_get(p->row,"trace_evidence") ||
           jov_visual_batch_load(&p->visual,opts->visual_memory,request,opts->visual_scope,opts->visual_pr,p->origin[0],p->origin[1]) ||
           strcmp(p->visual.file,p->file))return 1;
        if (p->version==4 && !jov_visual_rule_matches(&p->visual,p->origin[2],first,last,p->rule)) return 1;
        p->item.visual=p->visual.digest;
    }
    return 0;
}
static int same_policy(const input*a,const input*b) {
    if (!jov_fact_same(a->fact, b->fact)) return 0;
    for(int i=0;i<5;i++)if(strcmp(a->origin[i],b->origin[i]))return 0;
    return a->item.source.first_line==b->item.source.first_line && a->item.source.last_line==b->item.source.last_line;
}
static int answer(const char*j,input*p,const char*manifest,float*flag,int index,int *policy) {
    const char*model=nj_get(j,"model"),*choice=nj_get(j,"choice"),*prob=nj_get(choice,"probabilities"),*in=nj_get(j,"input");
    const char*src=nj_get(j,"source"),*e=nj_get(j,"execution"),*time=nj_get(e,"reviewed_at");
    int version,first,last,day,sec,ms;double concern,clean;char *model_id=nj_string(nj_get(manifest,"model_id")),*revision=nj_string(nj_get(manifest,"revision"));
    char *wh=nj_string(nj_get(manifest,"weights_sha256")),*th=nj_string(nj_get(manifest,"tokenizer_sha256"));int rc=1;
    jov_fact *fact = NULL;
    char *html_context=NULL;
    float html_probs[2]={0};
    if (jov_fact_decode(nj_get(j, "fact"), &fact) || !jov_fact_same(fact, p->fact)) goto done;
    if(!model_id || !revision || !wh || !th || number(j,"schema_version",&version) || version!=1 || !eq(j,"id",p->id) ||
       !eq(model,"id",model_id) || !eq(model,"revision",revision) || !eq(nj_get(j,"scope"),"file",p->file) ||
       !eq(in,"context",p->context) || !eq(in,"rule_excerpt",p->rule) || !eq(in,"change_excerpt",p->change) ||
       !eq(src,"kind","git") || number(src,"rule_first_line",&first) || number(src,"rule_last_line",&last) ||
       first!=p->item.source.first_line || last!=p->item.source.last_line)goto done;
    for(int i=0;i<6;i++)if(!eq(src,source_keys[i],p->origin[i]))goto done;
    const char *view=nj_get(e,"file_view");
    if(!!view!=!!p->html.content)goto done;
    if(view) {
        if(!eq(view,"policy","html-head-paired/1") || !eq(view,"head_blob",p->html.blob) || !eq(view,"head_sha256",p->html.sha256) ||
           nj_get(e,"boundary_view") || nj_get(e,"readout_sha256"))goto done;
        const char *ctx=jov_html_context(&p->html,p->file,p->rule);
        if(!ctx || !(html_context=strdup(ctx)) || jov_html_order(0))goto done;
    }
    if(jov_verify_boundary_view(j,p->row,p->id,html_context?html_context:p->context,p->rule,p->change,
        view?"aml/prepare-html.aml":"aml/prepare.aml",index,policy,&p->measurement) || !eq(j,"question",am_get_var_text("question")))goto done;
    if(view) {
        char ph[65];float logits[4];const char *orders[]={"concern_first","clean_first"};
        for(int i=0;i<2;i++) {
            if(i && (jov_html_order(1) || am_exec_file("aml/prepare-html.aml")))goto done;
            const char *prompt=am_get_var_text("prompt"),*o=nj_get(view,orders[i]);double a,b;
            if(!prompt || hash_bytes(prompt,strlen(prompt),ph) || !eq(o,"prompt_sha256",ph) ||
               nj_number(nj_get(o,"logit_a"),&a) || nj_number(nj_get(o,"logit_b"),&b) ||
               !isfinite(a) || !isfinite(b))goto done;
            logits[2*i]=(float)a;logits[2*i+1]=(float)b;
        }
        if(jov_html_scores(logits,html_probs))goto done;
    }
    if(nj_number(nj_get(prob,"CONCERN"),&concern) || nj_number(nj_get(prob,"CLEAN"),&clean) ||
       !isfinite(concern) || !isfinite(clean) || concern<0 || clean<0 || concern>1 || clean>1 || fabs(concern+clean-1)>1e-6 ||
       !eq(choice,"verdict",concern>=clean?"CONCERN":"CLEAN"))goto done;
    if(view && ((float)concern!=html_probs[0] || (float)clean!=html_probs[1] ||
       (concern>=clean)!=(html_probs[0]>=html_probs[1])))goto done;
    if(!eq(e,"engine","NoTorch") || !eq(e,"language","AML") || !eq(e,"arithmetic","float32") ||
       !eq(e,"input_sha256",p->row_hash) || !eq(e,"weights_sha256",wh) || !eq(e,"tokenizer_sha256",th) ||
       !eq(time,"schema","janus.instant/1") || !eq(time,"time_scale","posix") ||
       number(time,"unix_day",&day) || number(time,"second",&sec) || number(time,"millisecond",&ms) ||
       sec<0 || sec>=86400 || ms<0 || ms>=1000)goto done;
    *flag=concern>=clean?1:0;rc=0;
done:
    free(html_context);
    jov_fact_free(fact);
    free(model_id);free(revision);free(wh);free(th);return rc;
}

/* A batch row the native input could not take. The batch digest still binds it;
 * the verdict leaves it out. ponytail: prompt_tokens is trusted like the model
 * probabilities are; re-measure with the pinned tokenizer if answers become untrusted. */
static int unreviewed(const char*j,input*p,const char*manifest) {
    const char*e=nj_get(j,"execution"),*model=nj_get(j,"model");int limit,tokens;
    char *model_id=nj_string(nj_get(manifest,"model_id")),*revision=nj_string(nj_get(manifest,"revision"));
    char *wh=nj_string(nj_get(manifest,"weights_sha256")),*th=nj_string(nj_get(manifest,"tokenizer_sha256"));
    int bad=!model_id || !revision || !wh || !th || !eq(j,"id",p->id) || !eq(nj_get(j,"scope"),"file",p->file) ||
        !eq(j,"reason","native_input_limit") || number(j,"limit",&limit) || limit!=JOV_PROMPT_LIMIT ||
        number(j,"prompt_tokens",&tokens) || tokens<=limit || !eq(model,"id",model_id) || !eq(model,"revision",revision) ||
        !eq(e,"engine","NoTorch") || !eq(e,"input_sha256",p->row_hash) || !eq(e,"weights_sha256",wh) ||
        !eq(e,"tokenizer_sha256",th) || p->html.content || p->visual.request || nj_get(p->row,"trace_evidence");
    if(!bad)p->unreviewed_tokens=tokens;
    free(model_id);free(revision);free(wh);free(th);return bad;
}
static void unreviewed_json(FILE *out,const input *list,int n) {
    fputs(",\"unreviewed\":[",out);
    for(int i=0;i<n;i++) {
        if(i)fputc(',',out);
        fputc('{',out);json_field(out,"file",list[i].file);fputc(',',out);json_field(out,"id",list[i].id);
        fprintf(out,",\"prompt_tokens\":%d,\"limit\":%d}",list[i].unreviewed_tokens,JOV_PROMPT_LIMIT);
    }
    fputc(']',out);
}

/* The visual comparison already resolves this repository and commit pair.
 * Reopen the text blob too: a self-consistent JSON hash is not a Git binding. */
static int verify_html(input *inputs,int count) {
    int any=0;char *checkout=NULL;
    for(int i=0;i<count;i++) {
        any+=inputs[i].html.content!=NULL;
        if(!checkout && inputs[i].visual.request)
            checkout=nj_string(nj_get(nj_get(inputs[i].visual.request,"compare"),"checkout"));
    }
    int bad=any && !checkout;
    for(int i=0;!bad && i<count;i++)if(inputs[i].html.content) {
        input *p=inputs+i;size_t n=0;int code=1;char *content=NULL;
        char *blob=jov_git_regular_blob(checkout,p->origin[1],p->file,NULL);
        if(!blob || strcmp(blob,p->html.blob))bad=1;
        else {
            content=jov_git_command(checkout,NULL,(const char*[]){"cat-file","blob",blob,NULL},262144,&n,&code);
            bad=!content || code || n!=strlen(p->html.content) || memcmp(content,p->html.content,n);
        }
        free(blob);free(content);
    }
    free(checkout);return bad;
}

/* The same receipt is stored for JSON and Markdown publication. Inputs retain
 * exact Git evidence; answers retain the actual model and observation clocks. */
static char *model_review(const input inputs[],char *const answers[],int count,int concern,
                          int visual_count,int visual_concerns,const char *verdict,int unreviewed_count) {
    char *data=NULL;size_t size=0;FILE *out=open_memstream(&data,&size);if(!out)return NULL;
    fprintf(out,"{\"schema\":\"jovovich.%s-review/1\",\"summary\":{",visual_count?"mixed":"text");json_field(out,"verdict",verdict);
    fprintf(out,",\"reviewed_files\":%d,\"concern_files\":%d,\"clean_files\":%d},"
                "\"visual_summary\":{\"reviewed_files\":%d,\"concern_files\":%d,\"clean_files\":%d},\"files\":[",
            count,concern,count-concern,visual_count,visual_concerns,visual_count-visual_concerns);
    int bad=0;
    for(int i=0;i<count;i++) {
        if(i)fputc(',',out);
        fputc('{',out);json_field(out,"file",inputs[i].file);
        fprintf(out,",\"input\":%s,\"answer\":%s}",inputs[i].row,answers[i]);
        long n=ftell(out);if(n<0 || n>AM_MAX_STRING_BYTES){bad=1;break;}
    }
    fputc(']',out);
    if(unreviewed_count)unreviewed_json(out,inputs+count,unreviewed_count);
    fputc('}',out);
    if(fclose(out) || bad || size>AM_MAX_STRING_BYTES){free(data);return NULL;}
    return data;
}
int main(int argc,char **argv) {
    const char *manifest_path = jov_manifest_option(&argc, argv);
    report_options opts={0};
    if (!manifest_path || report_arguments(argc,argv,&opts)) {
        fprintf(stderr,"Usage: %s [--model onejev|onejev-ascii|onejev1.6] BATCH ANSWERS [--json] [--signature MODEL.gguf TOKENIZER.gguf] [--with-visual MEMORY OWNER/REPO PR | --locate REPO DRIVER] [--memory DIR] [--snapshot REPO DRIVER FILE | --auto-snapshots REPO DRIVER ROUTES.json] [--record-pr OWNER/REPO PR.json] [--compare-previous]\n",argv[0]);
        return 2;
    }
    jov_pr pr={0};
    int json=opts.json;
    int rc=1,count=0,bad=0,policy=0,visual_count=0,text_count=0,visual_concerns=0;size_t total=0;FILE*batch=fopen(argv[1],"rb"),*answers=fopen(argv[2],"rb"),*out=NULL;
    char*manifest=nj_load(manifest_path,NULL),*extra=NULL,*results[JOV_BATCH_MAX_FILES]={0};
    const jov_fact *facts[JOV_BATCH_MAX_FILES]={0};
    input inputs[JOV_BATCH_MAX_FILES]={{0}};jov_batch_item items[JOV_BATCH_MAX_FILES];float flags[JOV_BATCH_MAX_FILES];char digest[65], readout[65]={0};
    am_init();am_persistent_mode(1);
    if(!batch || !answers || !manifest)goto done;
    for(;;) {
        char*s=report_json_row(batch,&total,&bad,ROW_LIMIT,JOV_BATCH_MAX_BYTES);if(!s)break;
        if(count==JOV_BATCH_MAX_FILES){free(s);bad=1;break;}
        input*p=inputs+count;p->row=s;
        if(parse(p,count,&opts))goto done;
        if(count && (p->version!=inputs[0].version || p->count!=inputs[0].count || strcmp(p->batch,inputs[0].batch) || (p->version<=2 && !same_policy(p,inputs))))goto done;
        for(int i=0;i<count;i++)if(!strcmp(p->file,inputs[i].file) || (p->visual.id && inputs[i].visual.id && !strcmp(p->visual.id,inputs[i].visual.id)))goto done;
        visual_count+=p->visual.request!=NULL;
        facts[count]=p->fact;items[count]=p->item;count++;
    }
    int per_file=inputs[0].version>2;
    if(bad || !count || (!!visual_count)!=!!opts.visual_memory || count!=inputs[0].count ||
       (per_file ? jov_batch_digest_rules(items,count,facts,digest) :
                   jov_batch_digest_fact(items,count,facts[0],digest)) || strcmp(digest,inputs[0].batch))goto done;
    if (per_file && opts.count) {
        fputs("Standalone replay findings require one shared rule.\n",stderr);
        goto done;
    }
    if(verify_html(inputs,count))goto done;
    if (opts.pr_metadata) {
        if (jov_pr_read(&pr,opts.pr_scope,opts.pr_metadata,inputs[0].origin[0],inputs[0].origin[1],inputs[0].fact,NULL))goto done;
        if(visual_count) {
            if(strcasecmp(pr.repository,opts.visual_scope) || atoi(pr.number)!=opts.visual_pr)goto done;
        } else if(opts.count && (!(opts.archive=tmpfile()) || fcntl(fileno(opts.archive),F_SETFD,FD_CLOEXEC)<0))goto done;
    }
    total=0;
    int checked_runs=0,failed_runs=0;
    for(int i=0;i<count;i++) {
        results[i]=report_json_row(answers,&total,&bad,ROW_LIMIT,JOV_BATCH_MAX_BYTES);
        if(bad || !results[i])goto done;
        if(inputs[i].visual.request) {
            if(jov_visual_batch_answer(&inputs[i].visual,results[i],manifest,flags+i))goto done;
            visual_concerns+=(int)flags[i];
        } else if(nj_is(nj_get(results[i],"schema"),"jovovich.unreviewed/1")) {
            if(unreviewed(results[i],inputs+i,manifest))goto done;
        } else {
            if(report_readout(results[i],text_count,readout) || answer(results[i],inputs+i,manifest,flags+i,text_count,&policy))goto done;
            text_count++;
        }
        if (inputs[i].measurement.run) {
            checked_runs++;
            failed_runs+=!inputs[i].measurement.meets_requirement;
        }
    }
    extra=report_json_row(answers,&total,&bad,ROW_LIMIT,JOV_BATCH_MAX_BYTES);if(extra || bad)goto done;
    /* Reviewed rows first, unreviewed after, each in batch order. */
    int unreviewed_count=0;
    for(int i=0,k=0;i<count;i++) {
        if(inputs[i].unreviewed_tokens){unreviewed_count++;continue;}
        input moved=inputs[i];char *result=results[i];float flag=flags[i];
        memmove(inputs+k+1,inputs+k,(size_t)(i-k)*sizeof(*inputs));
        memmove(results+k+1,results+k,(size_t)(i-k)*sizeof(*results));
        memmove(flags+k+1,flags+k,(size_t)(i-k)*sizeof(*flags));
        inputs[k]=moved;results[k]=result;flags[k++]=flag;
    }
    count-=unreviewed_count;
    if(!count)goto done;
    if(am_set_var_array("file_concerns",flags,count) || am_exec_file("aml/report.aml"))goto done;
    const char*verdict=am_get_var_text("report_verdict");float raw_concern=am_get_var_float("concern_files");
    if(!isfinite(raw_concern) || raw_concern<0 || raw_concern>count || raw_concern!=truncf(raw_concern))goto done;
    int concern=(int)raw_concern;
    if(!verdict || (strcmp(verdict,"CLEAN") && strcmp(verdict,"CONCERN")) || am_get_var_float("reviewed_files")!=count || concern<0 || concern>count)goto done;
    /* Further AML programs may replace the variable holding this verdict. */
    verdict = !strcmp(verdict,"CLEAN") ? "CLEAN" : "CONCERN";
    jov_signature signatures={0};
    if(opts.signature_model) {
        if(!eq(manifest,"weights_sha256",JOV_SIGNATURE_MODEL) ||
           !eq(manifest,"tokenizer_sha256",JOV_SIGNATURE_TOKENIZER)) {
            fputs("Signature rows require the original OneJev model\n",stderr);goto done;
        }
        if(checked_runs && jov_signature_generate(&signatures,opts.signature_model,opts.signature_tokenizer,"models/signature-head.f32")) {
            fputs("Cannot verify or generate signature forms\n",stderr);goto done;
        }
        for(int i=0;i<count;i++) {
            input *p=inputs+i;if(!p->measurement.run)continue;
            if(jov_trace_values(nj_get(p->row,"trace_evidence"),&p->measurement,&p->signature_observed,&p->signature_required))goto done;
            int relation=strcmp(p->signature_observed,p->signature_required)!=0;size_t size;
            if(jov_caption_render((int)flags[i],(const unsigned char*)signatures.text[relation],strlen(signatures.text[relation]),
                signatures.stop[relation]==0,(const unsigned char*)p->signature_observed,strlen(p->signature_observed),
                (const unsigned char*)p->signature_required,strlen(p->signature_required),&p->signature,&size,&p->signature_status))goto done;
        }
    }
    out=tmpfile();if(!out || fcntl(fileno(out),F_SETFD,FD_CLOEXEC)<0)goto done;
    if(json) {
    fprintf(out,"{\"schema\":\"jovovich.review-report/%d\",\"scope\":\"all_changed_paths\",",visual_count?2:1);json_field(out,"batch_id",digest);
    fputc(',',out);json_field(out,"base_commit",inputs[0].origin[0]);fputc(',',out);json_field(out,"head_commit",inputs[0].origin[1]);
    if(per_file) fputs(",\"rule_scope\":\"per_file\"",out);
    if(visual_count) {
        fputc(',',out);json_field(out,"repository",opts.visual_scope);fprintf(out,",\"pull_request\":%d,\"visual_summary\":{\"reviewed_files\":%d,\"concern_files\":%d,\"clean_files\":%d}",opts.visual_pr,visual_count,visual_concerns,visual_count-visual_concerns);
        if (per_file) {
            /* Visual answers carry the comparison rule, but no AML fact key. */
            fputs(",\"visual_facts\":[",out);
            int emitted=0;
            for (int i=0;i<count;i++) if (inputs[i].visual.request) {
                if (emitted++) fputc(',',out);
                fputc('{',out); json_field(out,"file",inputs[i].file);
                fputs(",\"fact\":",out); jov_fact_json(out,inputs[i].fact); fputc('}',out);
            }
            fputc(']',out);
        }
        if(!per_file && inputs[0].fact){fputs(",\"fact\":",out);jov_fact_json(out,inputs[0].fact);}
    }
    if(report_findings(out,&opts,inputs,count,&pr))goto done;
    if(policy){fputc(',',out);json_field(out,"boundary_policy","signed-int-comparison/1");}
    if(*readout){fputc(',',out);json_field(out,"readout_sha256",readout);}
    fputs(",\"summary\":{",out);json_field(out,"verdict",verdict);
    fprintf(out,",\"reviewed_files\":%d,\"concern_files\":%d,\"clean_files\":%d",count,concern,count-concern);
    if(unreviewed_count)fprintf(out,",\"unreviewed_files\":%d",unreviewed_count);
    fputs("},\"reviews\":[",out);
    for(int i=0;i<count;i++){if(i)fputc(',',out);fputs(results[i],out);}fputc(']',out);
    if(unreviewed_count)unreviewed_json(out,inputs+count,unreviewed_count);
    if(opts.signature_model) {
        fputs(",\"signature_generation\":",out);
        if(checked_runs)jov_signature_json(out,&signatures);else fputs("null",out);
        fputs(",\"signatures\":[",out);int listed=0;
        const char *statuses[]={"generated","fallback_unfinished","fallback_form"};
        for(int i=0;i<count;i++) {
            input *p=inputs+i;if(!p->signature)continue;
            if(listed++)fputc(',',out);
            fputc('{',out);json_field(out,"file",p->file);fputc(',',out);json_field(out,"verdict",flags[i]?"CONCERN":"CLEAN");
            fputc(',',out);json_field(out,"observed",p->signature_observed);fputc(',',out);json_field(out,"required",p->signature_required);
            fputc(',',out);json_field(out,"text",p->signature);fputc(',',out);json_field(out,"status",statuses[p->signature_status]);fputc('}',out);
        }
        fputc(']',out);
    }
    const char *groups[] = {"execution_changes","execution_rechecks"};
    for (int recheck=0; recheck<=1; recheck++) {
        int started=0;
        for(int i=0;i<count;i++) {
            input *p=&inputs[i];
            if (!p->measurement.run || p->measurement.unchanged_replay!=recheck) continue;
            if (started) fputc(',',out);
            else fprintf(out,",\"%s\":[",groups[recheck]);
            started=1;
            if(jov_trace_write_change(out,nj_get(p->row,"trace_evidence"),&p->measurement,p->file,1))goto done;
        }
        if (started) fputc(']',out);
    }
    if(checked_runs)fprintf(out,",\"execution_summary\":{\"selected_runs\":%d,\"met\":%d,\"failed\":%d}",
                        checked_runs,checked_runs-failed_runs,failed_runs);
    if(!opts.compare_previous)fputs("}\n",out);
    }else {
        char partial[64]="";
        if(unreviewed_count)snprintf(partial,sizeof(partial)," over the reviewed files · %d not reviewed",unreviewed_count);
        fprintf(out,"**JOVOVICH · %s**%s%s\n\nReviewed files: %d · CONCERN: %d · CLEAN: %d\n\nBatch: `%s`\n",
                verdict,(checked_runs || opts.count)?" (model vote)":"",partial,count,concern,count-concern,digest);
        if(unreviewed_count) {
            fprintf(out,"\nNot reviewed: %d file%s over the %d-token native input:",unreviewed_count,unreviewed_count==1?"":"s",JOV_PROMPT_LIMIT);
            for(int i=count;i<count+unreviewed_count;i++) {
                fputs(i>count?", ":" ",out);jov_markdown_text(out,inputs[i].file,0);
                fprintf(out," (%d tokens)",inputs[i].unreviewed_tokens);
            }
            fputc('\n',out);
        }
        if(visual_count)fprintf(out,"\nVisual files: %d · CONCERN: %d · CLEAN: %d\n",visual_count,visual_concerns,visual_count-visual_concerns);
        if(!per_file && visual_count && !text_count && inputs[0].fact) {
            const jov_fact *f=inputs[0].fact;
            fputs("\nRemembered rule: ",out);jov_markdown_text(out,f->repository,0);
            fputs(" / ",out);jov_markdown_text(out,f->key,0);
            fprintf(out," · receipt %d · supersedes %d · recorded %s\n",f->sequence,f->supersedes,f->recorded_at);
        }
        if (checked_runs) fprintf(out,"\n**Execution checks:** %d met, %d failed across %d selected run%s.\n",
                                  checked_runs-failed_runs,failed_runs,checked_runs,checked_runs==1?"":"s");
        if(report_findings(out,&opts,inputs,count,&pr))goto done;
        if (opts.count) fputs("\n<details><summary>Model votes and reviewed diffs</summary>\n",out);
        for(int i=0;i<count;i++) {
            if(inputs[i].visual.request) {
                if(jov_visual_batch_markdown(out,&inputs[i].visual,results[i]))goto done;
                continue;
            }
            input*p=inputs+i;const char*prob=nj_get(nj_get(results[i],"choice"),"probabilities");double a,b;
            char*model_id=nj_string(nj_get(manifest,"model_id")),*revision=nj_string(nj_get(manifest,"revision")),*question=nj_string(nj_get(results[i],"question"));
            int failed=!model_id || !revision || !question || nj_number(nj_get(prob,"CONCERN"),&a) || nj_number(nj_get(prob,"CLEAN"),&b);
            if(!failed) {
                jov_review r={.fact=p->fact,.id=p->id,.model=model_id,.revision=revision,.question=question,.file=p->file,.context=p->context,
                    .rule_excerpt=p->rule,.change_excerpt=p->change,.concern=a,.clean=b,.source=&p->item.source};
                const char *view=nj_get(nj_get(results[i],"execution"),"boundary_view");
                const char *listed=nj_get(view,"code");
                char *code=nj_string(listed);
                const char *trace=nj_get(nj_get(results[i],"execution"),"trace_witness");
                const char *raw_obs=nj_get(trace,"observation");
                char *obs=nj_string(raw_obs);
                fputs("\n---\n\n",out);failed=(listed && !code) || (raw_obs && !obs) ||
                    jov_review_markdown_evidence(out,&r,code,obs);
                if(!failed && p->html.content) {
                    fputs("\nModel file view: complete HTML at the head commit; both option orders, averaged by meaning.\n\nHTML SHA-256: ",out);
                    jov_markdown_text(out,p->html.sha256,0);fputc('\n',out);
                }
                if(!failed && p->measurement.run)
                    failed=jov_trace_write_change(out,nj_get(p->row,"trace_evidence"),&p->measurement,p->file,0);
                if(!failed && p->signature)fprintf(out,"\n**Signature%s**\n\n```text\n%s\n```\n",p->signature_status?" (factual fallback)":"",p->signature);
                jov_replay_ref prior;
                if (jov_replay_ref_read(nj_get(trace, "replayed_from"), &prior)) failed = 1;
                else jov_replay_ref_markdown(out, &prior);
                free(code);free(obs);
            }
            free(model_id);free(revision);free(question);if(failed)goto done;
        }
        if (opts.count) fputs("\n</details>\n",out);
    }
    if(ferror(out) || (!opts.compare_previous && fseek(out,0,SEEK_SET)))goto done;
    if (opts.archive && (!opts.coverage || ferror(opts.archive) ||
        jov_pr_record(opts.memory,&pr,inputs[0].fact,digest,inputs[0].origin[0],inputs[0].origin[1],opts.archive,opts.coverage))) goto done;
    if(!opts.count && opts.pr_metadata) {
        char *saved=model_review(inputs,results,count,concern,visual_count,visual_concerns,verdict,unreviewed_count);
        int failed=!saved || (opts.compare_previous ?
            jov_pr_record_review_report(opts.memory,&pr,per_file?NULL:inputs[0].fact,digest,
                                       inputs[0].origin[0],inputs[0].origin[1],saved,out,json) :
            jov_pr_record_review(opts.memory,&pr,per_file?NULL:inputs[0].fact,digest,inputs[0].origin[0],inputs[0].origin[1],saved));
        free(saved);if(failed)goto done;
    }
    char buf[8192];size_t n;while((n=fread(buf,1,sizeof(buf),out)))if(fwrite(buf,1,n,stdout)!=n)break;
    rc=ferror(out) || ferror(stdout) || fflush(stdout);
done:
    if(rc)fprintf(stderr,"Incomplete or inconsistent batch: no review report published\n");
    if(opts.archive)fclose(opts.archive);
    free(opts.coverage);
    if(batch)fclose(batch);
    if(answers)fclose(answers);
    if(out && fclose(out))rc=1;
    for(int i=0;i<JOV_BATCH_MAX_FILES;i++){input*p=inputs+i;jov_fact_free(p->fact);jov_visual_batch_free(&p->visual);jov_html_free(&p->html);free(p->signature);free(p->signature_observed);free(p->signature_required);free(p->row);free(p->id);free(p->file);free(p->context);free(p->rule);free(p->change);free(p->batch);for(int j=0;j<6;j++)free(p->origin[j]);free(results[i]);}
    free(manifest);free(extra);am_persistent_mode(0);return rc?1:0;
}
