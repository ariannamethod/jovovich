#include "caption.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CAPTION_VALUE_LIMIT=65536, CAPTION_TEMPLATE_LIMIT=256 };
static const char equal_form[]="{observed}. As required: {required}.";
static const char different_form[]="{observed}. Expected: {required}.";
static const char neutral_form[]="Observed: {observed}; required: {required}.";

/* Explicit lengths preserve embedded NUL. Reject malformed UTF-8 rather than
 * silently normalizing or replacing data. Unicode normalization is untouched. */
static int valid_utf8(const unsigned char *s,size_t n) {
    size_t i=0;
    while(i<n) {
        unsigned c=s[i++],v,min;int more;
        if(c<128)continue;
        if(c>=0xc2&&c<=0xdf){v=c&31;more=1;min=0x80;}
        else if(c>=0xe0&&c<=0xef){v=c&15;more=2;min=0x800;}
        else if(c>=0xf0&&c<=0xf4){v=c&7;more=3;min=0x10000;}
        else return 0;
        if((size_t)more>n-i)return 0;
        while(more--){c=s[i++];if((c&0xc0)!=0x80)return 0;v=(v<<6)|(c&63);}
        if(v<min||v>0x10ffff||(v>=0xd800&&v<=0xdfff))return 0;
    }
    return 1;
}
static char *quote_value(char *d,const unsigned char *s,size_t n) {
    static const char hex[]="0123456789abcdef";
    *d++='"';
    for(size_t i=0;i<n;i++) {
        unsigned c=s[i];
        if(c=='"'||c=='\\'){*d++='\\';*d++=(char)c;}
        else if(c<32){*d++='\\';*d++='u';*d++='0';*d++='0';*d++=hex[c>>4];*d++=hex[c&15];}
        else *d++=(char)c;
    }
    *d++='"';return d;
}
static int exact_form(const unsigned char *s,size_t n,const char *form) {
    return n==strlen(form)&&!memcmp(s,form,n);
}

/* verdict:0 CLEAN,1 CONCERN. status:0 accepted generated form,
 * 1 unfinished generation fallback,2 unsupported/incorrect relation fallback.
 * Returns -1 for invalid inputs with no output. Caller frees output.
 * The verdict is never inferred from equality or from generated words. */
int jov_caption_render(int verdict,const unsigned char *templ,size_t tn,int ended,
                   const unsigned char *observed,size_t on,
                   const unsigned char *required,size_t rn,
                   char **output,size_t *length,int *status) {
    if(!output||!length||!status)return -1;
    *output=NULL;*length=0;*status=-1;
    if((verdict!=0&&verdict!=1)||(ended!=0&&ended!=1)||
       !templ||!observed||!required||on>CAPTION_VALUE_LIMIT||rn>CAPTION_VALUE_LIMIT||
       !valid_utf8(observed,on)||!valid_utf8(required,rn))return -1;
    int eq=on==rn&&!memcmp(observed,required,on);
    const char *selected=neutral_form;*status=ended?2:1;
    if(ended&&tn<=CAPTION_TEMPLATE_LIMIT) {
        if(eq&&exact_form(templ,tn,equal_form)){selected=equal_form;*status=0;}
        else if(!eq&&exact_form(templ,tn,different_form)){selected=different_form;*status=0;}
        else if(exact_form(templ,tn,neutral_form)){selected=neutral_form;*status=0;}
    }
    /* Each of the two reviewed slots occurs once. Max six bytes per data byte
     * plus quotes, prefix, template and terminator fit this bounded allocation. */
    size_t capacity=6*(on+rn)+strlen(selected)+32;
    char *result=malloc(capacity);if(!result){*status=-1;return -1;}
    char *d=result;const char *v=verdict?"CONCERN: ":"CLEAN: ";size_t vn=strlen(v);
    memcpy(d,v,vn);d+=vn;
    for(const char *p=selected;*p;) {
        if(!strncmp(p,"{observed}",10)){d=quote_value(d,observed,on);p+=10;}
        else if(!strncmp(p,"{required}",10)){d=quote_value(d,required,rn);p+=10;}
        else *d++=*p++;
    }
    *d=0;*length=(size_t)(d-result);*output=result;return 0;
}
void jov_caption_free(void *p){free(p);}
