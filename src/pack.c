#define _XOPEN_SOURCE 700
#include "git_context.h"
#include "json.h"
#include "hash.h"
#include "review.h"
#include "batch.h"
#include "review_profile.h"
#include "facts.h"
#include "git_snapshot.h"
#include "visual_batch.h"
#include "report_json.h"
#include "html_state.h"
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* Literal changed paths at two resolved commits. No shell or working-tree reads. */
#define CAP 262144
static const char *attr_commit;
static char *git_read(const char *repo,const char *const args[],size_t *length) {
    int code;
    char *data = jov_git_command(repo,attr_commit,args,CAP,length,&code);
    if (data && code) { free(data); return NULL; }
    return data;
}
static int oid(const char *s){size_t n=strlen(s);return (n==40 || n==64) && strspn(s,"0123456789abcdef")==n;}
static char *resolve(const char *repo,const char *ref) {
    size_t n=strlen(ref);if(!n || n>4096)return NULL;
    char *spec=malloc(n+10);if(!spec)return NULL;snprintf(spec,n+10,"%s^{commit}",ref);
    size_t len;char *out=git_read(repo,(const char*[]){"rev-parse","--verify","--end-of-options",spec,NULL},&len);free(spec);
    if(!out)return NULL;
    if(len && out[len-1]=='\n')out[--len]=0;
    if(memchr(out,0,len) || !oid(out)){free(out);return NULL;}return out;
}
/* Canonical Git tree paths have no empty, "." or ".." component. */
static int tree_path(const char *s) {
    /* The full path is emitted as JSON, even when it is only rules metadata. */
    AM_String *name=am_string_new(s);
    if (!name) return 0;
    am_string_free(name);
    return jov_git_path_valid(s, 0);
}

static int integer(const char*s,int*out){char*end;errno=0;long x=strtol(s,&end,10);if(errno || end==s || *end || x<1 || x>INT_MAX)return 1;*out=(int)x;return 0;}
static char *select_lines(const char *text,size_t n,int first,int *last) {
    int lines=0;for(size_t i=0;i<n;i++)if(text[i]=='\n')lines++;
    if(n && text[n-1]!='\n')lines++;
    if(*last==0)*last=lines;
    if(first<1 || *last<first || *last>lines)return NULL;
    int line=1;size_t start=0,end=n;
    for(size_t i=0;i<n;i++){if(line==first){start=i;break;}if(text[i]=='\n')line++;}
    line=first;for(size_t i=start;i<n;i++)if(text[i]=='\n' && line++==*last){end=i+1;break;}
    char*out=malloc(end-start+1);if(out){memcpy(out,text+start,end-start);out[end-start]=0;}return out;
}
typedef struct {
    char *file,*diff,*context;
    char id[65],diff_hash[65];
    jov_html_state html;
} packed;
/* Retain the historical seven-hex patch display, without allowing unrelated
 * objects added to the store to lengthen the two abbreviations. Only Git's
 * index headers match: hunk payload lines always start with a marker. */
static void abbreviate_index(char *patch,size_t width) {
    char *write=patch;
    for (const char *p=patch; *p;) {
        size_t len=strcspn(p,"\n");
        const char *old=p+((len>=6)?6:0);
        if(len>=6+2*width+2 && !memcmp(p,"index ",6) &&
           strspn(old,"0123456789abcdef")==width && !memcmp(old+width,"..",2) &&
           strspn(old+width+2,"0123456789abcdef")==width &&
           (len==6+2*width+2 || old[2*width+2]==' ')) {
            memmove(write,p,6+7); write+=6+7;
            memmove(write,old+width,2+7); write+=2+7;
            p=old+2*width+2;
            len=strcspn(p,"\n");
        }
        if(p[len]=='\n')len++;
        memmove(write,p,len); write+=len; p+=len;
    }
    *write=0;
}

static int prepare(packed*p,const char*repo,const char*base,const char*head,const char*rules,int visual) {
    size_t n;char *stat=NULL;int rc=1;
    if(!tree_path(p->file))goto done;
    int before=jov_git_path_kind(repo,base,p->file),after=jov_git_path_kind(repo,head,p->file);
    if(before<0 || after<0 || ((before==0 || before==3) && (after==0 || after==3)))goto done;
    /* A tree-to-file change adds this exact leaf and deletes its descendants.
     * The reverse removes the leaf. Descendants get their own manifest rows. */
    const char *filter=before==3?"--diff-filter=A":after==3?"--diff-filter=D":"--diff-filter=ADMT";
    stat=git_read(repo,(const char*[]){"diff","--no-ext-diff","--no-textconv","--no-renames","--ignore-submodules=none",filter,"--numstat","-z",base,head,"--",p->file,NULL},&n);
    if(!stat || !n || stat[n-1] || strlen(stat)+1!=n)goto done;
    const char *first=strchr(stat,'\t'), *second=first?strchr(first+1,'\t'):NULL;
    if(!second || strcmp(second+1,p->file))goto done;
    int binary=stat[0]=='-' || first[1]=='-';
    if(binary!=visual){fprintf(stderr,binary?"Binary change: %s\n":"Visual comparison cannot replace text review: %s\n",p->file);goto done;}
    p->diff=git_read(repo,(const char*[]){"diff","--no-ext-diff","--no-textconv","--no-color","--no-renames","--ignore-submodules=none","--submodule=short",filter,"--full-index","--unified=8",base,head,"--",p->file,NULL},&n);
    if(!p->diff || !n || memchr(p->diff,0,n))goto done;
    abbreviate_index(p->diff,strlen(base));
    if(hash_bytes(p->diff,strlen(p->diff),p->diff_hash))goto done;
    const char *ctx=jov_git_context(p->file,rules,p->diff);
    if(!ctx || !strstr(ctx,p->file) || !strstr(ctx,rules) || !strstr(ctx,p->diff) || !(p->context=strdup(ctx)) || hash_bytes(ctx,strlen(ctx),p->id))goto done;
    rc=0;
done:
    free(stat);if(rc)fprintf(stderr,"Could not capture text change: %s\n",p->file);return rc;
}
static int usage(void) {
    fputs("Usage: jovovich-pack [--remember DIR REPOSITORY KEY [--supersedes N]] [--with-visual MEMORY OWNER/REPO PR REQUESTS] [--all] REPO BASE HEAD RULES_PATH [FILE] [FIRST LAST]\n"
          "       jovovich-pack --recall DIR REPOSITORY KEY [--as-of N] [--require-rule PATH FIRST LAST] [--all] REPO BASE HEAD [FILE]\n"
          "       For --remember or --recall with --require-rule, place --scoped-rules JSON_ARRAY before --all.\n"
          "       jovovich-pack --fact DIR REPOSITORY KEY [--as-of N]\n", stderr);
    return 2;
}

static int capture_html(packed *p,const char *repo,const char *head) {
    if(!jov_html_path(p->file))return 0;
    int kind=jov_git_path_kind(repo,head,p->file);
    if(kind<0)return 1;
    if(kind!=1)return 0; /* Deleted paths, trees and links retain their diff view. */
    size_t n=0;
    p->html.blob=jov_git_regular_blob(repo,head,p->file,NULL);
    if(!p->html.blob || !(p->html.content=git_read(repo,(const char*[]){"cat-file","blob",p->html.blob,NULL},&n)) ||
       memchr(p->html.content,0,n) || hash_bytes(p->html.content,n,p->html.sha256))return 1;
    AM_String *text=am_string_new(p->html.content);if(!text)return 1;
    am_string_free(text);return jov_html_hash(&p->html);
}

/* One binding per distinct key. Files sharing a key reuse the same fact,
 * including its clock, and the same base blob and selected bytes. */
typedef struct {
    const char *key, *path;
    int first, last;
    char *blob, *quote, hash[65];
    jov_fact *fact;
} binding;

static int bind_rule(binding *r, const char *repo, const char *base, const char *head,
                     const char *directory, const char *repository, int remember, int recall,
                     int horizon, int parent, int continuing, int *writer) {
    size_t n;
    if (recall) {
        if (jov_memory_select(continuing,directory,repository,r->key,horizon,0,NULL,&r->fact,writer)) return 1;
        const jov_fact *f = r->fact;
        if (r->path && (strcmp(r->path, f->path) || r->first != f->first || r->last != f->last)) {
            fputs("Remembered rule has a different source path or line range.\n", stderr);
            return 1;
        }
        r->path=f->path; r->first=f->first; r->last=f->last;
        char *ancestor=git_read(repo,(const char *[]){"merge-base","--is-ancestor",f->base,base,NULL},&n);
        if (!ancestor) { fputs("Remembered rule comes from a different Git history.\n",stderr); return 1; }
        free(ancestor);
    }
    if (!r->path || !tree_path(r->path) || !(r->blob=jov_git_rule_blob(repo,base,r->path))) return 1;
    char *text=git_read(repo,(const char*[]){"cat-file","blob",r->blob,NULL},&n);
    if (text && n && !memchr(text,0,n)) r->quote=select_lines(text,n,r->first,&r->last);
    free(text);
    if (!r->quote || hash_bytes(r->quote,strlen(r->quote),r->hash)) return 1;
    if (recall && strcmp(r->quote,r->fact->quote)) {
        fputs("Remembered rule differs at the selected Git base. Record its correction explicitly.\n",stderr);
        return 1;
    }
    if (remember) {
        jov_fact origin={.base=(char *)base,.head=(char *)head,.path=(char *)r->path,
                         .quote=r->quote,.first=r->first,.last=r->last};
        return jov_memory_select(continuing,directory,repository,r->key,-1,parent,&origin,&r->fact,writer);
    }
    return 0;
}

int main(int argc,char **argv) {
    int remember = 0, recall = 0, fact_only = 0, horizon = -1, parent = 0;
    const char *directory = NULL, *repository = NULL, *key = NULL;
    const char *expected_path = NULL;
    int expected_first = 0, expected_last = 0;
    const char *visual_memory=NULL,*visual_scope=NULL,*visual_requests=NULL;int visual_pr=0;
    char **args = argv + 1;
    int nargs = argc - 1;
    if (nargs > 0) {
        remember = !strcmp(args[0], "--remember");
        recall = !strcmp(args[0], "--recall");
        fact_only = !strcmp(args[0], "--fact");
    }
    if (remember || recall || fact_only) {
        if (nargs < 4) return usage();
        directory = args[1]; repository = args[2]; key = args[3];
        args += 4; nargs -= 4;
        if (nargs >= 2 && !strcmp(args[0], remember ? "--supersedes" : "--as-of")) {
            int value;
            if (integer(args[1], &value) || value > 256) return usage();
            if (remember) parent = value;
            else horizon = value;
            args += 2; nargs -= 2;
        }
    }
    if (recall && nargs > 0 && !strcmp(args[0], "--require-rule")) {
        if (nargs < 4 || integer(args[2], &expected_first) || integer(args[3], &expected_last) ||
            expected_first > expected_last) return usage();
        expected_path = args[1]; args += 4; nargs -= 4;
    }
    const char *scopes = NULL;
    if (nargs >= 2 && !strcmp(args[0],"--scoped-rules")) {
        scopes=args[1]; args+=2; nargs-=2;
    }
    if(nargs>0 && !strcmp(args[0],"--with-visual")) {
        if(nargs<5 || integer(args[3],&visual_pr))return usage();
        visual_memory=args[1];visual_scope=args[2];visual_requests=args[4];args+=5;nargs-=5;
    }
    int all = nargs > 0 && !strcmp(args[0], "--all");
    if(visual_memory && (!all || fact_only))return usage();
    if(scopes && (!all || (!remember && !expected_path) || parent))return usage();
    if (all) { args++; nargs--; }
    int required = 3 + !recall + !all;
    if (fact_only ? (all || nargs != 0) :
        (nargs != required && (recall || nargs != required + 2))) return usage();

    int rc=1,first=1,last=0,count=0,writer=-1;size_t n=0;
    const char *repo = fact_only ? NULL : args[0];
    const char *rules_path = recall || fact_only ? expected_path : args[3];
    char *private_repo=NULL,*base=NULL,*head=NULL,*list=NULL;
    packed records[JOV_BATCH_MAX_FILES]={{0}};jov_batch_item items[JOV_BATCH_MAX_FILES]={{0}};FILE*out=NULL;
    binding bindings[JOV_BATCH_MAX_FILES]={0}, *row_rule[JOV_BATCH_MAX_FILES];
    const jov_fact *facts[JOV_BATCH_MAX_FILES]={0};
    jov_profile_rule rules[1+JOV_BATCH_MAX_FILES]={0};
    int rule_count=0, used=0;
    jov_visual_batch visual[JOV_BATCH_MAX_FILES]={{0}};
    int visual_count=0,visual_index[JOV_BATCH_MAX_FILES],visual_used[JOV_BATCH_MAX_FILES]={0};
    for(int i=0;i<JOV_BATCH_MAX_FILES;i++)visual_index[i]=-1;
    am_init(); am_persistent_mode(1);
    if (fact_only) {
        if (jov_memory_select(0,directory,repository,key,horizon,0,NULL,&bindings[0].fact,&writer)) goto done;
        jov_fact_json(stdout,bindings[0].fact);
        rc = fputc('\n', stdout) == EOF || fflush(stdout);
        goto done;
    }
    if (recall) { first=expected_first; last=expected_last; }
    if(nargs == required + 2 && (integer(args[required],&first) || integer(args[required+1],&last)))goto done;
    if(scopes) {
        const char *end=report_json_end(scopes,0);
        if (!end || *nj_ws(end) || !jov_fact_name_valid(key) || !jov_git_path_valid(rules_path,0) ||
            first<1 || last<first || strlen(scopes)>65536) goto done;
        rules[0]=(jov_profile_rule){.key=strdup(key),.path=strdup(rules_path),.first=first,.last=last};
        if (!rules[0].key || !rules[0].path || jov_rules_read(rules,nj_ws(scopes),&rule_count)) goto done;
    }
    if(!(base=resolve(repo,args[1])) || !(head=resolve(repo,args[2])))goto done;
    if(visual_memory) {
        FILE *requests=fopen(visual_requests,"rb");if(!requests)goto done;
        size_t bytes=0;int bad=0;char *row;
        while((row=report_json_row(requests,&bytes,&bad,65536,JOV_BATCH_MAX_BYTES))) {
            if(visual_count==JOV_BATCH_MAX_FILES || jov_visual_batch_load(visual+visual_count,visual_memory,row,visual_scope,visual_pr,base,head))bad=1;
            free(row);if(bad)break;
            for(int i=0;i<visual_count;i++)if(!strcmp(visual[i].file,visual[visual_count].file) || !strcmp(visual[i].id,visual[visual_count].id))bad=1;
            if(bad)break;
            visual_count++;
        }
        if(fclose(requests))bad=1;
        if(bad || !visual_count)goto done;
    }
    if(jov_git_snapshot(repo,base,&private_repo))goto done;
    repo=private_repo; attr_commit=base;
    if(all) {
        list=jov_git_changed_paths(repo,base,head,&n);
        if(!list)goto done;
        for(size_t at=0;at<n;) {
            const char*end=memchr(list+at,0,n-at);if(!end || end==list+at || count==JOV_BATCH_MAX_FILES)goto done;
            records[count].file=strdup(list+at);if(!records[count].file)goto done;count++;at=(size_t)(end-list)+1;
        }
    }else {
        const char *file = args[recall ? 3 : 4];
        if(!*file || !(records[0].file=strdup(file)))goto done;
        count=1;
    }
    char batch_id[65];
    size_t total=0;
    for(int i=0;i<count;i++) {
        const jov_profile_rule *match=scopes?jov_match_rule(rules,rule_count,records[i].file):NULL;
        const char *chosen=match?match->key:key;
        int j=0;
        while (j<used && scopes && strcmp(bindings[j].key,chosen)) j++;
        if (j==used) {
            bindings[j]=(binding){.key=chosen,.path=match?match->path:rules_path,
                .first=match?(int)match->first:first,.last=match?(int)match->last:last};
            if (bind_rule(bindings+j,repo,base,head,directory,repository,remember,recall,
                          horizon,parent,j!=0,&writer)) goto done;
            used++;
        }
        binding *r=row_rule[i]=bindings+j;
        facts[i]=r->fact;
        for(int j=0;j<visual_count;j++)if(!strcmp(records[i].file,visual[j].file)){visual_index[i]=j;visual_used[j]=1;}
        if (scopes && visual_index[i]>=0 &&
            !jov_visual_rule_matches(visual+visual_index[i],r->path,r->first,r->last,r->quote)) {
            fputs("Visual comparison uses a different scoped rule.\n",stderr);
            goto done;
        }
        if(prepare(records+i,repo,base,head,r->quote,visual_index[i]>=0))goto done;
        if(visual_memory && visual_index[i]<0 && capture_html(records+i,repo,head))goto done;
        total+=strlen(records[i].context)+strlen(records[i].diff);
        if(records[i].html.content)total+=strlen(records[i].html.content);
        if(total>JOV_BATCH_MAX_BYTES)goto done;
        items[i]=(jov_batch_item){.file=records[i].file,.id=records[i].id,.source={base,head,r->path,r->blob,r->hash,records[i].diff_hash,r->first,r->last},
            .visual=visual_index[i]>=0?visual[visual_index[i]].digest:NULL,
            .html=records[i].html.content?records[i].html.digest:NULL};
        if(jov_source_validate(&items[i].source))goto done;
    }
    for(int j=0;j<visual_count;j++)if(!visual_used[j])goto done;
    if (visual_memory && facts[0] && strcmp(facts[0]->repository,visual_scope)) goto done;
    if (all && (used>1 ? jov_batch_digest_rules(items,count,facts,batch_id) :
                          jov_batch_digest_fact(items,count,facts[0],batch_id))) goto done;
    out=tmpfile();if(!out)goto done;
    for(int i=0;i<count;i++) {
        packed*p=records+i;long start=ftell(out);
        fputc('{',out);json_field(out,"id",p->id);fputc(',',out);json_field(out,"file",p->file);fputc(',',out);
        json_field(out,"context",p->context);fputc(',',out);json_field(out,"rule_excerpt",row_rule[i]->quote);fputc(',',out);
        json_field(out,"change_excerpt",p->diff);fputs(",\"source\":",out);jov_source_json(out,&items[i].source);
        if (facts[i]) { fputs(",\"fact\":", out); jov_fact_json(out, facts[i]); }
        if(visual_index[i]>=0)fprintf(out,",\"visual_request\":%s",visual[visual_index[i]].request);
        if(p->html.content){fputs(",\"html_state\":",out);jov_html_json(out,&p->html);}
        if(all){fprintf(out,",\"batch\":{\"schema\":\"jovovich.git-batch/%d\",\"scope\":\"all_changed_paths\",",(visual_memory?2:1)+(used>1?2:0));json_field(out,"id",batch_id);fprintf(out,",\"index\":%d,\"count\":%d}",i,count);}
        fputs("}\n",out);long end=ftell(out);
        if(start<0 || end<start || end-start>1048576 || (unsigned long)end>JOV_BATCH_MAX_BYTES || ferror(out))goto done;
    }
    if(fseek(out,0,SEEK_SET))goto done;
    if (remember) {
        if (jov_memory_commit()) goto done;
        close(writer);
        writer = -1;
    }
    char chunk[8192];size_t got;while((got=fread(chunk,1,sizeof(chunk),out)))if(fwrite(chunk,1,got,stdout)!=got)break;
    rc=ferror(out) || ferror(stdout) || fflush(stdout);
done:
    if(rc && !fact_only)fprintf(stderr,"Could not pack Git review (256 KiB per Git read, 64 paths, 16 MiB total)\n");
    if (jov_remove_git_snapshot(private_repo))rc=1;
    if (writer >= 0) close(writer);
    jov_rules_free(rules);
    for (int i=0;i<JOV_BATCH_MAX_FILES;i++) {
        jov_fact_free(bindings[i].fact);free(bindings[i].blob);free(bindings[i].quote);
    }
    if(out && fclose(out))rc=1;
    for(int i=0;i<JOV_BATCH_MAX_FILES;i++){free(records[i].file);free(records[i].diff);free(records[i].context);jov_html_free(&records[i].html);jov_visual_batch_free(visual+i);}
    am_persistent_mode(0);free(base);free(head);free(list);return rc?1:0;
}
