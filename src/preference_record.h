#ifndef LINER_PREFERENCE_RECORD_H
#define LINER_PREFERENCE_RECORD_H

/* Unpacked settings shared with the member journal. Never persist the C layout. */
typedef struct {
    int language, pager, editor;
    unsigned columns, rows, aux;
} PreferenceRecord;

#endif
