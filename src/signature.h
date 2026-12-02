#ifndef JOV_SIGNATURE_H
#define JOV_SIGNATURE_H
#include <stdio.h>
#define JOV_SIGNATURE_MODEL "b587ecb42b7d022f782ea72c8b84e94b8292ae3f5aa67e1364851b4d4e32b7e6"
#define JOV_SIGNATURE_TOKENIZER "9bad2a5c9b99fe69916a6c4bd09f96e385030585b136ee256067e054ec755b8e"
#define JOV_SIGNATURE_ROWS "6602f8df50d0e656d47366daf9ea6b5197fd04f4c89685ae9af5af224112734c"
#define JOV_SIGNATURE_POLICY_SHA "0584f868e50a849fe6a6e7666a297a25d485abf5bc9c77374994cc301db344c7"
typedef struct {
    char text[2][257];
    int tokens[2][32],count[2],stop[2]; /* stop0 EOG,1 cap,2 invalid text */
    char prompt_hash[2][65];
} jov_signature;
/* Separate model/cache. Only the relation enters the two prompts. */
int jov_signature_generate(jov_signature *out,const char *model,const char *tokenizer,const char *rows);
void jov_signature_json(FILE *out,const jov_signature *signature);
#endif
