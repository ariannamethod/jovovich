#include "batch.h"
#include "hash.h"
#include "json.h"
#include <stdlib.h>
#include <string.h>
static int digest(const jov_batch_item *items,int count,const jov_fact *fact,const jov_fact *const *facts,char out[65]) {
    if(!items || !out || count<1 || count>JOV_BATCH_MAX_FILES)return 1;
    FILE*f=tmpfile();if(!f)return 1;int rc=1;
    int visual=0;for(int i=0;i<count;i++)visual+=items[i].visual!=NULL;
    fprintf(f,"{\"schema\":\"jovovich.git-batch/%d\",\"scope\":\"all_changed_paths\",\"items\":[",(visual?2:1)+(facts?2:0));
    for(int i=0;i<count;i++) {
        const jov_batch_item*p=items+i;
        if(!p->file || !*p->file || !p->id || strlen(p->id)!=64 || strspn(p->id,"0123456789abcdef")!=64 || jov_source_validate(&p->source))goto done;
        if(i)fputc(',',f);
        fputc('{',f);json_field(f,"file",p->file);fputc(',',f);json_field(f,"id",p->id);
        fputs(",\"source\":",f);if(jov_source_json(f,&p->source))goto done;
        if (facts) {
            if (!jov_fact_valid(facts[i]) || strcmp(facts[0]->repository, facts[i]->repository) ||
                strcmp(items[0].source.base, p->source.base) || strcmp(items[0].source.head, p->source.head)) goto done;
            for (int j=0; j<i; j++) {
                if (!strcmp(facts[i]->key, facts[j]->key)) {
                    if (!jov_fact_same(facts[i],facts[j])) goto done;
                } else if (facts[i]->sequence == facts[j]->sequence) goto done;
            }
            fputs(",\"fact\":", f); jov_fact_json(f, facts[i]);
        }
        if(p->visual) {
            if(strlen(p->visual)!=64 || strspn(p->visual,"0123456789abcdef")!=64)goto done;
            fputc(',',f);json_field(f,"visual_comparison_sha256",p->visual);
        }
        if(p->html) {
            if(!visual || p->visual || strlen(p->html)!=64 || strspn(p->html,"0123456789abcdef")!=64)goto done;
            fputc(',',f);json_field(f,"html_state_sha256",p->html);
        }
        fputc('}',f);
    }
    fputc(']', f);
    if (fact) { fputs(",\"fact\":", f); jov_fact_json(f, fact); }
    fputc('}', f);
    long n=ftell(f);
    if(ferror(f) || n<1 || (unsigned long)n>JOV_BATCH_MAX_BYTES || fseek(f,0,SEEK_SET))goto done;
    char*p=malloc((size_t)n);if(!p)goto done;
    if(fread(p,1,(size_t)n,f)==(size_t)n)rc=hash_bytes(p,(size_t)n,out);
    free(p);
done:
    if(fclose(f))rc=1;
    return rc;
}

int jov_batch_digest_fact(const jov_batch_item *items,int count,const jov_fact *fact,char out[65]) {
    return digest(items,count,fact,NULL,out);
}

int jov_batch_digest_rules(const jov_batch_item *items,int count,const jov_fact *const *facts,char out[65]) {
    return !facts || digest(items,count,NULL,facts,out);
}

int jov_batch_digest(const jov_batch_item *items,int count,char out[65]) {
    return jov_batch_digest_fact(items, count, NULL, out);
}
