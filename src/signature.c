#define _POSIX_C_SOURCE 200809L
#include "signature.h"
#include "harness/arch.h"
#include "examples/bpe.h"
#include "model_bytes.h"
#include "report_json.h"
#include "json.h"
#include "ariannamethod.h"
#include <float.h>
#include <math.h>

enum { ROWS=11, WIDTH=1024, VOCAB=248320, ROW_BYTES=ROWS*WIDTH*4 };
static const int row_ids[ROWS]={25,90,313,1577,2483,2683,5308,6081,7563,30003,248046};
_Static_assert(sizeof(float)==4 && FLT_RADIX==2 && FLT_MANT_DIG==24,"F32 required");

static int load_rows(const char *path,float *out) {
    int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);struct stat st;
    if(fd<0)return 1;
    unsigned char raw[ROW_BYTES+1];size_t used=0;int failed=1;
    if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size!=ROW_BYTES)goto done;
    while(used<sizeof(raw)) {
        ssize_t n=read(fd,raw+used,sizeof(raw)-used);
        if(n<0 && errno==EINTR)continue;
        if(n<0)goto done;
        if(!n)break;
        used+=(size_t)n;
    }
    char digest[65];
    if(used!=ROW_BYTES || hash_bytes(raw,used,digest) || strcmp(digest,JOV_SIGNATURE_ROWS))goto done;
    for(size_t i=0;i<ROWS*WIDTH;i++) {
        uint32_t bits=(uint32_t)raw[4*i]|(uint32_t)raw[4*i+1]<<8|
                      (uint32_t)raw[4*i+2]<<16|(uint32_t)raw[4*i+3]<<24;
        memcpy(out+i,&bits,4);if(!isfinite(out[i]))goto done;
    }
    failed=0;
done:
    if(close(fd))failed=1;
    return failed;
}

/* No model weight is written. Replace just the eleven output logits in this
 * caption's private buffer, using the native normalized hidden vector. */
static int caption_step(void *m,kv_cache *kv,const int *ids,int n,int pos,
                        float *logits,const float *rows) {
    float hidden[WIDTH],selected[ROWS];
    int rc=nt_arch_qwen35.forward_embd(m,kv,ids,NULL,n,pos,logits,hidden);
    if(rc)return rc;
    mm_t(selected,hidden,rows,1,WIDTH,ROWS);
    for(int k=0;k<ROWS;k++){if(!isfinite(selected[k]))return 1;logits[row_ids[k]]=selected[k];}
    return 0;
}

static int generate(jov_signature *out,int relation,void *m,bpe_tokenizer *tok,
                    float *logits,const float *rows,const char *policy) {
    const char *state=relation?"The observed and required values are different.":"The observed and required values are equal.";
    if(am_set_var_text("voice_state",state) || am_exec_source(policy,"aml/signature-prompt.aml"))return 1;
    const char *prompt=am_get_var_text("voice_prompt");int ids[512];
    int n=prompt?bpe_encode_special(tok,prompt,ids,512):0;
    if(n<1 || n>=512 || hash_bytes(prompt,strlen(prompt),out->prompt_hash[relation]))return 1;
    kv_cache *kv=nt_arch_qwen35.kv_new(m,n+32);if(!kv)return 1;
    int failed=1,position=n;size_t used=0;out->stop[relation]=1;
    for(int at=0;at<n;at+=32) {
        int take=n-at<32?n-at:32;
        int rc=at+take==n?caption_step(m,kv,ids+at,take,at,logits,rows):
            nt_arch_qwen35.forward(m,kv,ids+at,take,at,NULL);
        if(rc)goto done;
    }
    for(int step=0;step<32;step++) {
        int token=0;
        for(int j=0;j<VOCAB;j++) {
            if(!isfinite(logits[j]))goto done;
            if(logits[j]>logits[token])token=j;
        }
        out->tokens[relation][out->count[relation]++]=token;
        if(token==bpe_token_id(tok,"<|im_end|>") || token==bpe_token_id(tok,"<|endoftext|>")) {out->stop[relation]=0;break;}
        int capacity=bpe_decode_token_capacity(tok,token);
        if(capacity<1 || capacity>65536)goto done;
        char *piece=malloc((size_t)capacity);if(!piece)goto done;
        int size=bpe_decode_token(tok,token,piece,capacity),valid=size>=0 && used+(size_t)size<=256;
        for(int j=0;valid && j<size;j++)if((unsigned char)piece[j]<32 || (unsigned char)piece[j]>126)valid=0;
        if(valid){memcpy(out->text[relation]+used,piece,(size_t)size);used+=(size_t)size;out->text[relation][used]=0;}
        free(piece);
        if(!valid){out->text[relation][0]=0;out->stop[relation]=2;break;}
        if(step+1<32 && caption_step(m,kv,&token,1,position++,logits,rows))goto done;
    }
    failed=0;
done:
    nt_arch_qwen35.kv_free(m,kv);return failed;
}

int jov_signature_generate(jov_signature *out,const char *model,const char *tokenizer,const char *path) {
    *out=(jov_signature){0};
    float rows[ROWS*WIDTH],*logits=NULL;gguf_file *g=NULL;bpe_tokenizer *tok=NULL;void *m=NULL;
    nt_dims dims={0};char wh[65],th[65],ph[65];size_t length;int failed=1;
    char *policy=nj_load("aml/signature-prompt.aml",&length);
    if(!policy || load_rows(path,rows) || hash_bytes(policy,length,ph) ||
       strcmp(ph,JOV_SIGNATURE_POLICY_SHA) ||
       jov_model_verified_pair(model,tokenizer,JOV_SIGNATURE_MODEL,JOV_SIGNATURE_TOKENIZER,wh,th,&g,&tok))goto done;
    m=nt_arch_qwen35.load(g,&dims);
    if(!m || dims.vocab!=VOCAB || dims.n_layers!=24 || !nt_arch_qwen35.forward_embd ||
       bpe_token_id(tok,"A")!=32 || bpe_token_id(tok,"B")!=33)goto done;
    logits=malloc(VOCAB*sizeof(float));if(!logits)goto done;
    if(generate(out,0,m,tok,logits,rows,policy) || generate(out,1,m,tok,logits,rows,policy))goto done;
    failed=0;
done:
    free(logits);if(m)nt_arch_qwen35.free(m);bpe_free(tok);gguf_close(g);free(policy);
    return failed;
}

void jov_signature_json(FILE *out,const jov_signature *s) {
    fprintf(out,"{\"schema\":\"jovovich.signature/1\",\"weights_sha256\":\"%s\",\"tokenizer_sha256\":\"%s\",\"rows_sha256\":\"%s\",\"policy_sha256\":\"%s\",\"forms\":[",JOV_SIGNATURE_MODEL,JOV_SIGNATURE_TOKENIZER,JOV_SIGNATURE_ROWS,JOV_SIGNATURE_POLICY_SHA);
    const char *stops[]={"eog","cap","invalid_text"};
    for(int i=0;i<2;i++) {
        if(i)fputc(',',out);
        fprintf(out,"{\"relation\":\"%s\",\"prompt_sha256\":\"%s\",\"stop\":\"%s\",",i?"different":"equal",s->prompt_hash[i],stops[s->stop[i]]);
        json_field(out,"text",s->text[i]);fputs(",\"token_ids\":[",out);
        for(int j=0;j<s->count[i];j++)fprintf(out,j?",%d":"%d",s->tokens[i][j]);
        fputs("]}",out);
    }
    fputs("]}",out);
}
