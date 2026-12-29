#include "bounded_text.h"
#include <assert.h>
#include <stdio.h>

static void copy_bounds(void) {
    char out[5];
    const char data[4] = {'a', 'b', 'c', 'd'};
    memset(out, 'x', sizeof(out));
    for (size_t n = 0; n <= sizeof(data); n++) {
        assert(bounded_text_length(NULL, n) == n);
        assert(bounded_text_length(data, n) == n);
        assert(!bounded_text_copy(out, n, NULL));
        assert(!bounded_text_copy(out, n, data));
        assert(!memcmp(out, "xxxxx", sizeof(out)));
    }
    assert(bounded_text_copy(out, 1, ""));
    assert(!memcmp(out, "\0xxxx", sizeof(out)));
    assert(bounded_text_copy(out, 4, "abc"));
    assert(!memcmp(out, "abc\0x", sizeof(out)));
    assert(bounded_text_copy(out, 2, "z\0after"));
    assert(!memcmp(out, "z\0c\0x", sizeof(out)));
}

static void line_bounds(void) {
    assert(!bounded_text_fits(NULL, 0) && !bounded_text_line(NULL, 0));
    assert(bounded_text_fits("", 0) && bounded_text_line("", 0));
    assert(!bounded_text_fits("a", 0) && !bounded_text_line("a", 0));
    assert(!bounded_text_pipe_field(NULL, 0));
    assert(bounded_text_pipe_field("", 0));
    assert(!bounded_text_pipe_field("a|b", 3));
    assert(!bounded_text_multiline(NULL, 0));
    assert(bounded_text_multiline("", 0));
    assert(bounded_text_multiline("A\r\nB\t", 5));
    assert(!bounded_text_multiline("A\r\nB\t", 4));
    for (unsigned byte = 1; byte <= 255; byte++) {
        char pair[3] = {'x', (char)byte, 0};
        assert(!bounded_text_fits(pair, 1) && !bounded_text_line(pair, 1));
        assert(bounded_text_fits(pair, 2));
        int allowed = byte == '\r' || byte == '\n' || byte == '\t' || (byte >= 32 && byte != 127);
        assert(!bounded_text_multiline(pair, 1));
        assert(bounded_text_multiline(pair, 2) == allowed);
        assert(bounded_text_line(pair, 2) == (byte >= 32 && byte != 127));
        assert(!bounded_text_pipe_field(pair, 1));
        assert(bounded_text_pipe_field(pair, 2) == (byte >= 32 && byte != 127 && byte != '|'));
    }
}

int main(void) {
    copy_bounds();
    line_bounds();
    puts("PASS: bounded byte copies, unchanged failure buffers and ASCII line controls");
    return 0;
}
