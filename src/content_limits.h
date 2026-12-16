#ifndef CONTENT_LIMITS_H
#define CONTENT_LIMITS_H
/* Bit 31 tags compact article records. Reserve one ID for end cursors. */
#define CONTENT_ID_MAX 0x7ffffffeu
/* UTF-8 bytes, including CRLF; wire input remains bounded per line. */
#define CONTENT_BODY 262144
#define CONTENT_DISPLAY (CONTENT_BODY * 8 + 8192)
#endif
