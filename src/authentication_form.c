#include "authentication_form.h"
#include "bounded_text.h"
#include <string.h>
void authentication_form_decode(const char *body, AuthenticationDecodedForm *out) {
    memset(out, 0, sizeof(*out));
    out->form.fields = out->fields;
    if (!bounded_text_copy(out->text, sizeof(out->text), body)) {
        return;
    }
    char *line = out->text;
    while (*line) {
        char *end = strchr(line, '\n');
        if (!end || out->form.count == AUTH_FORM_FIELDS) {
            return;
        }
        char *bar = memchr(line, '|', (size_t)(end - line));
        if (!bar) {
            return;
        }
        *end = 0;
        *bar++ = 0;
        int field = profile_field(line);
        if (field < 0) {
            field = !strcmp(line, "FROMBBS")     ? AUTH_FROM_BBS
                    : !strcmp(line, "SYSOPNOTE") ? AUTH_SYSOP_NOTE
                                                 : -1;
        }
        if (field < 0) {
            return;
        }
        AuthenticationField *f = &out->fields[out->form.count++];
        f->field = (unsigned)field;
        f->value = bar;
        line = end + 1;
    }
    out->form.valid = 1;
}
