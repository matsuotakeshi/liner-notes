#ifndef TERMINAL_CHARSET_H
#define TERMINAL_CHARSET_H
#include <stddef.h>
#if !defined(__OpenBSD__) || defined(LINER_ICONV)
#define TERMINAL_HAS_ICONV 1
#include <iconv.h>
typedef iconv_t TerminalConversion;
#else
typedef void *TerminalConversion;
#endif

typedef enum {
    CHARSET_UTF8, CHARSET_CP932, CHARSET_SHIFT_JIS, CHARSET_EUC_JP, CHARSET_COUNT
} TerminalEncoding;

typedef struct {
    TerminalEncoding encoding;
    TerminalConversion input,output;
    unsigned char pending[3];
    unsigned used,needed;
    int rejected;
} TerminalCharset;

const char *terminal_encoding_name(TerminalEncoding);
int terminal_encoding_parse(const char *,TerminalEncoding *);
int terminal_charset_set(TerminalCharset *,TerminalEncoding);
void terminal_charset_reset(TerminalCharset *);
void terminal_charset_close(TerminalCharset *);
/* Return UTF-8 length (possibly zero while assembling one character), or -1. */
int terminal_charset_byte(TerminalCharset *,unsigned char,unsigned char out[8]);
/* Convert one non-ASCII UTF-8 character, advancing past the consumed bytes. */
size_t terminal_charset_print(TerminalCharset *,const unsigned char **,size_t *,unsigned char out[8]);
#endif
