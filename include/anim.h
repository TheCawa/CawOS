#ifndef ANIM_H
#define ANIM_H

typedef struct {
    const char* name;
    char short_name;
    int value;
} anim_scheme_option_t;

void anim_begin(void);
int anim_key_escape(void);
void anim_end(void);
int anim_parse_scheme(char* args, const anim_scheme_option_t* options,
                      int option_count, int scheme_count, int default_scheme);

#endif
