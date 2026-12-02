#include "../src/signature.c"
#include "caption.h"
#include <assert.h>
static void check(int verdict,const char *form,int ended,const char *o,size_t on,const char *r,size_t rn,int want) {
    char *text=NULL;size_t n=0;int status=-1;
    assert(!jov_caption_render(verdict,(const unsigned char*)form,strlen(form),ended,
        (const unsigned char*)o,on,(const unsigned char*)r,rn,&text,&n,&status));
    assert(status==want && n==strlen(text));jov_caption_free(text);
}
int main(int argc,char **argv) {
    if(argc==3) {
        jov_signature s;am_init();am_persistent_mode(1);
        int rc=jov_signature_generate(&s,argv[1],argv[2],"models/signature-head.f32");
        if(!rc){jov_signature_json(stdout,&s);fputc('\n',stdout);}
        am_persistent_clear();am_persistent_mode(0);return rc;
    }
    assert(argc==1);
    float data[ROWS*WIDTH];assert(!load_rows("models/signature-head.f32",data));
    char path[]="/tmp/jov-signature-XXXXXX";int fd=mkstemp(path);assert(fd>=0);
    FILE *f=fdopen(fd,"wb");assert(f);assert(fwrite(data,1,13,f)==13 && !fclose(f));
    assert(load_rows(path,data));assert(!unlink(path));
    /* A full-length mutation must also fail the pinned digest. */
    assert(!load_rows("models/signature-head.f32",data));
    data[0]+=1.0f;f=fopen(path,"wb");assert(f);
    assert(fwrite(data,1,sizeof(data),f)==sizeof(data) && !fclose(f));
    assert(load_rows(path,data));assert(!unlink(path));
    const char *same="{observed}. As required: {required}.",*diff="{observed}. Expected: {required}.";
    for(int v=0;v<2;v++) {
        check(v,same,1," x ",3," x ",3,0);check(v,diff,1," x",2,"x ",2,0);
        check(v,same,1,"x",1,"y",1,2);check(v,diff,1,"x",1,"x",1,2);
        check(v,diff,0,"x",1,"y",1,1);
        check(v,"{required}. Expected: {observed}.",1,"x",1,"y",1,2);
        check(v,diff,1,"{required}\0\"",12,"{observed}",10,0);
    }
    char *out=NULL;size_t n;int status;
    assert(jov_caption_render(2,(const unsigned char*)same,strlen(same),1,(const unsigned char*)"x",1,(const unsigned char*)"x",1,&out,&n,&status)==-1 && !out);
    assert(jov_caption_render(0,(const unsigned char*)same,strlen(same),1,(const unsigned char*)"\xff",1,(const unsigned char*)"x",1,&out,&n,&status)==-1 && !out);
    puts("Signature: pinned rows, truncation/mutation refusal, exact slots, relation/verdict separation and fallbacks");return 0;
}
