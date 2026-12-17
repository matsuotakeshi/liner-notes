#ifndef LINER_UI_FORMAT_INTERNAL_H
#define LINER_UI_FORMAT_INTERNAL_H

#include "ui.h"

/* One output buffer per call. A failed write or callback is final. Do not
 * try the compatibility formatter after a renderer has claimed a message. */
typedef struct {
    char *p;
    size_t size, used;
    int ok;
    UiReplyRenderer render;
    void *context;
} UiOutput;

void ui_append(UiOutput *out, const char *format, ...);
int ui_render_reply(UiOutput *out, MessageId message, const UiReplyData *data);
void ui_reply(UiOutput *out, const Ui *ui, MessageId message, uint32_t item, uint32_t related);
void ui_guide(UiOutput *out, const Ui *ui, MessageId message);

/* Return nonzero for a recognized response. The caller reads out->ok for
 * output success. The wire string and its first line are borrowed. */
int ui_format_member_row(const Ui *ui, const char *row, UiOutput *out);
int ui_format_report(const Ui *ui, const char *wire, UiOutput *out);
int ui_format_list(Ui *ui, const char *first, const char *wire, UiOutput *out);

#endif
