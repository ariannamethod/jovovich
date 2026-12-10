/* Real CLI, AML and BPE; only weight loading and forward arithmetic are spies. */
#define _POSIX_C_SOURCE 200809L
#include "model_bytes.h"
#include "harness/arch.h"
#include "prompt_text.h"
#include "ariannamethod.h"

static int spy_pair(const char *weights,const char *tokenizer,const char *want_w,const char *want_t,
                    char wh[65],char th[65],gguf_file **g,bpe_tokenizer **tok) {
    (void)weights;*g=NULL;*tok=bpe_load(tokenizer);
    memcpy(wh,want_w,65);memcpy(th,want_t,65);return !*tok;
}
static void *spy_load(gguf_file *g,nt_dims *dims) {
    (void)g;*dims=(nt_dims){.n_layers=1,.vocab=256};return (void *)dims;
}
static void spy_free(void *m) { (void)m; }
static kv_cache *spy_cache(void *m,int n) {
    (void)m;fprintf(stderr,"SPY_CACHE %d\n",n);return calloc(1,sizeof(kv_cache));
}
static void spy_cache_free(void *m,kv_cache *kv) { (void)m;free(kv); }
static int spy_forward(void *m,kv_cache *kv,const int *ids,int n,int pos,float *logits) {
    (void)m;(void)kv;(void)pos;
    char digest[65];if(hash_bytes(ids,(size_t)n*sizeof(*ids),digest))return 1;
    fprintf(stderr,"SPY_FORWARD %s\n",digest);
    if(logits){memset(logits,0,256*sizeof(float));logits[32]=1;logits[33]=2;}
    return 0;
}
static const nt_arch spy_arch={.load=spy_load,.free=spy_free,.kv_new=spy_cache,
    .kv_free=spy_cache_free,.forward=spy_forward};
#define jov_model_verified_pair spy_pair
#define nt_arch_qwen35 spy_arch
#define main live_main
#include "../src/live.c"
#undef main
#include "../src/visual.c"

int main(int argc,char **argv) {
    if(argc==3 && !strcmp(argv[1],"--overhead")) {
        bpe_tokenizer *tok=bpe_load(argv[2]);int ids[2048];
        am_init();am_persistent_mode(1);
        if(!tok || am_set_var_text("review_context","x") || am_exec_file("aml/prepare.aml"))return 1;
        int n=jov_framed_prompt_ids(tok,am_get_var_text("prompt"),"x",ids,2048);
        bpe_free(tok);am_persistent_clear();am_persistent_mode(0);
        if(n<2)return 1;
        printf("%d\n",n-1);return 0;
    }
    return live_main(argc,argv);
}
