#include "form_flow_core.h"
#include "bounded_text.h"
#include "member_fields.h"
#include <string.h>
static const char *application_fields[] = {
    "REALNAME", "KANA",       "ADDRESS",   "PHONE",   "BIRTHDAY", "MACHINE", "HANDLE",
    "LOCATION", "OCCUPATION", "INTERESTS", "WEBSITE", "CONTACT",  "FROMBBS", "SYSOPNOTE"};
static const char *profile_fields[] = {"HANDLE",  "BIO",     "LOCATION", "OCCUPATION", "INTERESTS",
                                       "WEBSITE", "CONTACT", "MACHINE",  "BIRTHDAY",   "REALNAME",
                                       "KANA",    "ADDRESS", "PHONE",    "GROUP"};
_Static_assert(sizeof(application_fields) / sizeof(*application_fields) == APPLICATION_FORM_FIELDS,
               "application fields");
void application_form_begin(ApplicationForm *f) {
    f->step = 1;
    f->body[0] = 0;
}
void application_form_clear(ApplicationForm *f) {
    volatile unsigned char *p = (volatile unsigned char *)f;
    for (size_t n = 0; n < sizeof(*f); n++) {
        p[n] = 0;
    }
}
const char *application_form_field(const ApplicationForm *f) {
    return f->step >= 1 && (unsigned)f->step <= APPLICATION_FORM_FIELDS
               ? application_fields[f->step - 1]
               : NULL;
}

/* Keep the staged form unchanged unless the entire FIELD|value record,
 * newline and terminator fit. Only the first pipe separates the field. */
static int append_answer(ApplicationForm *f, const char *field, const char *value) {
    if (!bounded_text_line(value, 320)) {
        return 0;
    }
    size_t used = bounded_text_length(f->body, sizeof(f->body));
    size_t key_size = strlen(field), value_size = strlen(value);
    size_t required = key_size + value_size + 2;
    if (used >= sizeof(f->body) || required >= sizeof(f->body) - used) {
        return 0;
    }
    char *out = f->body + used;
    memcpy(out, field, key_size);
    out += key_size;
    *out++ = '|';
    memcpy(out, value, value_size);
    out += value_size;
    *out++ = '\n';
    *out = 0;
    return 1;
}

ApplicationEffect application_form_input(ApplicationForm *f, ApplicationInput input,
                                         const char *value, int valid) {
    if (!f->step) {
        return APPLICATION_INACTIVE;
    }
    if (input == APPLICATION_CANCEL) {
        application_form_clear(f);
        return APPLICATION_ABORTED;
    }
    if (f->step == (int)APPLICATION_FORM_FIELDS + 1) {
        if (input == APPLICATION_CONFIRM) {
            f->step = 0;
            return APPLICATION_PASSWORD;
        }
        if (input == APPLICATION_RESTART) {
            application_form_begin(f);
            return APPLICATION_PROMPT;
        }
        return APPLICATION_CONFIRM_PROMPT;
    }
    const char *field = application_form_field(f);
    if (!field || !valid || !append_answer(f, field, value)) {
        return APPLICATION_INVALID;
    }
    return ++f->step > (int)APPLICATION_FORM_FIELDS ? APPLICATION_REVIEW : APPLICATION_PROMPT;
}

ApplicationEffect application_form_answer(ApplicationForm *form, ApplicationInput action,
                                          const char *text) {
    const char *key = application_form_field(form);
    int field = key ? profile_field(key) : -1;
    /* FROMBBS and SYSOPNOTE only use the form's own line and size checks. */
    int valid = field < 0 || profile_text_valid((unsigned)field, text);
    return application_form_input(form, action, text, valid);
}

unsigned profile_form_count(int search) {
    return search ? 14u : 13u;
}
const char *profile_form_field(unsigned index) {
    return index < 14 ? profile_fields[index] : NULL;
}
void profile_form_target(ProfileForm *f, uint32_t target) {
    f->target = target;
}
int profile_form_select(ProfileForm *f, int search, uint32_t selection) {
    if (!selection || selection > profile_form_count(search)) {
        return 0;
    }
    f->field = selection - 1;
    return 1;
}
ProfileFormRequest profile_form_request(const ProfileForm *f, int search) {
    ProfileFormRequest q = {search      ? PROFILE_FORM_SEARCH
                            : f->target ? PROFILE_FORM_MEMBER
                                        : PROFILE_FORM_SELF,
                            search ? 0 : f->target, profile_form_field(f->field)};
    return q;
}
